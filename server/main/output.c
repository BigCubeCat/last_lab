#include "output.h"

#include "driver/ledc.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define PWM_TIMER LEDC_TIMER_0
#define PWM_MIN_FREQUENCY_HZ 10u
#define PWM_MAX_FREQUENCY_HZ 9000u
#define PWM_DUTY_MAX ((1u << 13) - 1u)

static const char *TAG = "PWM";
static bool s_timer_initialized = false;

// Инициализация общего таймера и PWM-канала.
// Оба канала используют один таймер, поэтому частота у них общая.
void pwm_init(int pin, ledc_channel_t channel) {
  if (!s_timer_initialized) {
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_13_BIT,
        .timer_num = PWM_TIMER,
        .freq_hz = 100,
        .clk_cfg = LEDC_USE_APB_CLK,
    };

    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    s_timer_initialized = true;
  }

  ledc_channel_config_t ch_config = {
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .channel = channel,
      .timer_sel = PWM_TIMER,
      .intr_type = LEDC_INTR_DISABLE,
      .gpio_num = pin,
      .duty = 0,
      .hpoint = 0,
  };

  ESP_ERROR_CHECK(ledc_channel_config(&ch_config));
}

// Преобразует старое значение интерфейса (0..255) в диапазон 13-битного LEDC.
static uint32_t scale_duty_8_to_13(int duty_8bit) {
  if (duty_8bit < 0) {
    duty_8bit = 0;
  } else if (duty_8bit > 255) {
    duty_8bit = 255;
  }

  return ((uint32_t)duty_8bit * PWM_DUTY_MAX + 127u) / 255u;
}

static esp_err_t set_channel_duty_from_request(httpd_req_t *req,
                                               ledc_channel_t channel,
                                               const char *log_tag) {
  char query[32];
  char param[8];

  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "val", param, sizeof(param)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing val parameter");
    return ESP_OK;
  }

  char *end = NULL;
  long value = strtol(param, &end, 10);
  if (end == param || *end != '\0' || value < 0 || value > 255) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "val must be 0..255");
    return ESP_OK;
  }

  // Сохраняем прежнюю инверсию выходов из исходного проекта.
  // Если светодиод подключён по схеме active-high, здесь можно убрать инверсию.
  int inverted_value = 255 - (int)value;
  uint32_t duty = scale_duty_8_to_13(inverted_value);

  ESP_LOGI(log_tag, "Установка ШИМ: input=%ld, duty=%lu/8191", value,
           (unsigned long)duty);

  esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty);
  if (err == ESP_OK) {
    err = ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
  }

  if (err != ESP_OK) {
    ESP_LOGE(log_tag, "Не удалось установить duty: %s", esp_err_to_name(err));
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "Failed to update PWM duty");
    return ESP_OK;
  }

  httpd_resp_sendstr(req, "OK");
  return ESP_OK;
}

// Обработчик первого канала (GPIO3).
esp_err_t led_get_handler(httpd_req_t *req) {
  return set_channel_duty_from_request(req, LEDC_CHANNEL_0, "PWM0");
}

// Обработчик второго канала (GPIO10).
esp_err_t pwm_get_handler(httpd_req_t *req) {
  return set_channel_duty_from_request(req, LEDC_CHANNEL_1, "PWM1");
}

// Обработчик изменения частоты общего таймера обоих PWM-каналов.
esp_err_t frequency_get_handler(httpd_req_t *req) {
  char query[40];
  char param[12];

  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "freq", param, sizeof(param)) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing freq parameter");
    return ESP_OK;
  }

  char *end = NULL;
  unsigned long frequency = strtoul(param, &end, 10);
  if (end == param || *end != '\0' || frequency < PWM_MIN_FREQUENCY_HZ ||
      frequency > PWM_MAX_FREQUENCY_HZ) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "freq must be between 10 and 9000 Hz");
    return ESP_OK;
  }

  esp_err_t err =
      ledc_set_freq(LEDC_LOW_SPEED_MODE, PWM_TIMER, (uint32_t)frequency);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Не удалось установить частоту %lu Гц: %s", frequency,
             esp_err_to_name(err));
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "LEDC rejected requested frequency");
    return ESP_OK;
  }

  uint32_t actual_frequency = ledc_get_freq(LEDC_LOW_SPEED_MODE, PWM_TIMER);
  ESP_LOGI(TAG, "Частота PWM установлена: requested=%lu Hz, actual=%lu Hz",
           frequency, (unsigned long)actual_frequency);

  httpd_resp_sendstr(req, "OK");
  return ESP_OK;
}
