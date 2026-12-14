#include "output.h"
#include "driver/ledc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include <stdlib.h>

// Инициализация ШИМ для конкретного канала и пина
void pwm_init(int pin, ledc_channel_t channel) {
  ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                               .duty_resolution = LEDC_TIMER_8_BIT,
                               .timer_num = LEDC_TIMER_0,
                               .freq_hz = 5000,
                               .clk_cfg = LEDC_AUTO_CLK};
  ledc_timer_config(&timer);

  ledc_channel_config_t ch_config = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                     .channel = channel,
                                     .timer_sel = LEDC_TIMER_0,
                                     .intr_type = LEDC_INTR_DISABLE,
                                     .gpio_num = pin,
                                     .duty = 0,
                                     .hpoint = 0};
  ledc_channel_config(&ch_config);
}

// Обработчик для первого ползунка (Канал 0)
esp_err_t led_get_handler(httpd_req_t *req) {
  char query[32];
  char param[4];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
    if (httpd_query_key_value(query, "val", param, sizeof(param)) == ESP_OK) {
      int duty = atoi(param);
      if (duty < 0)
        duty = 0;
      if (duty > 255)
        duty = 255;

      // Оставляем инверсию (255 - duty), как было в первом варианте
      ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 255 - duty);
      ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
  }
  httpd_resp_send(req, "OK", HTTPD_RESP_USE_STRLEN);
  return ESP_OK;
}

// Обработчик для второго ползунка (Канал 1)
esp_err_t pwm_get_handler(httpd_req_t *req) {
  char query[32];
  char param[4];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
    if (httpd_query_key_value(query, "val", param, sizeof(param)) == ESP_OK) {
      int duty = atoi(param);
      if (duty < 0) {
        duty = 0;
      }
      if (duty > 255) {
        duty = 255;
      }

      // Для второго канала ставим прямое значение duty
      // (если нужна инверсия, замените на 255 - duty)
      ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, duty);
      ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
    }
  }
  httpd_resp_send(req, "OK", HTTPD_RESP_USE_STRLEN);
  return ESP_OK;
}
