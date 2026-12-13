#include "driver/ledc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include <stdlib.h>

void pwm_init(int pin) {
  ledc_timer_config_t timer = {
      .speed_mode =
          LEDC_LOW_SPEED_MODE, // На ESP32-C3 доступен только LOW_SPEED_MODE
      .duty_resolution =
          LEDC_TIMER_8_BIT, // Диапазон 0–255, как в HTML-ползунке
      .timer_num = LEDC_TIMER_0,
      .freq_hz = 5000,
      .clk_cfg = LEDC_AUTO_CLK};
  ledc_timer_config(&timer);

  ledc_channel_config_t channel = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                   .channel = LEDC_CHANNEL_0,
                                   .timer_sel = LEDC_TIMER_0,
                                   .intr_type = LEDC_INTR_DISABLE,
                                   .gpio_num = pin,
                                   .duty = 0,
                                   .hpoint = 0};
  ledc_channel_config(&channel);
}

esp_err_t led_get_handler(httpd_req_t *req) {
  char query[32];
  char param[4];

  // Читаем строку запроса (всё, что идёт после знака '?')
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
    // Ищем значение параметра "val"
    if (httpd_query_key_value(query, "val", param, sizeof(param)) == ESP_OK) {
      int duty = atoi(param);
      if (duty < 0) {
        duty = 0;
      }
      if (duty > 255) {
        duty = 255;
      }
      ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 255 - duty);
      ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
  }

  // Отвечаем браузеру "200 OK", чтобы fetch() корректно завершил запрос
  httpd_resp_send(req, "OK", HTTPD_RESP_USE_STRLEN);
  return ESP_OK;
}
