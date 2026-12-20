#pragma once

#include "driver/ledc.h"
#include "esp_http_server.h"

// Инициализация PWM-канала.
void pwm_init(int pin, ledc_channel_t channel);

// HTTP-обработчики управления PWM.
esp_err_t led_get_handler(httpd_req_t *req);
esp_err_t pwm_get_handler(httpd_req_t *req);
esp_err_t frequency_get_handler(httpd_req_t *req);
esp_err_t mode_get_handler(httpd_req_t *req);