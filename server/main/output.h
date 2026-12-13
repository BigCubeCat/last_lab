#pragma once

#include "esp_http_server.h"

void pwm_init(int pin);

esp_err_t led_get_handler(httpd_req_t *req);
