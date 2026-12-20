#include "web.h"

#include "esp_http_server.h"
#include "esp_log.h"
#include "output.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

static esp_err_t root_get_handler(httpd_req_t *req) {
  const size_t index_html_size = (index_html_end - index_html_start) - 1;
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_send(req, index_html_start, index_html_size);
  return ESP_OK;
}

static const httpd_uri_t uri_root = {
    .uri = "/",
    .method = HTTP_GET,
    .handler = root_get_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t uri_led = {
    .uri = "/led",
    .method = HTTP_GET,
    .handler = led_get_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t uri_pwm = {
    .uri = "/pwm",
    .method = HTTP_GET,
    .handler = pwm_get_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t uri_frequency = {
    .uri = "/frequency",
    .method = HTTP_GET,
    .handler = frequency_get_handler,
    .user_ctx = NULL,
};

static const httpd_uri_t uri_mode = {
    .uri = "/mode",
    .method = HTTP_GET,
    .handler = mode_get_handler,
    .user_ctx = NULL,
};


httpd_handle_t start_webserver(void) {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  httpd_handle_t server = NULL;

  if (httpd_start(&server, &config) == ESP_OK) {
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri_root));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri_led));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri_pwm));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri_frequency));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uri_mode));
    ESP_LOGI("HTTP", "Веб-сервер запущен");
    return server;
  }

  ESP_LOGE("HTTP", "Не удалось запустить веб-сервер");
  return NULL;
}
