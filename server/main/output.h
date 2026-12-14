#pragma once
#include "driver/ledc.h"
#include "esp_http_server.h"

// Инициализация ШИМ (принимает пин и номер канала)
void pwm_init(int pin, ledc_channel_t channel);

// Обработчики HTTP запросов
esp_err_t led_get_handler(httpd_req_t *req);
esp_err_t pwm_get_handler(httpd_req_t *req);
