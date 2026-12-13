#include "web.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "output.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

// Обработчик главной страницы (GET )
static esp_err_t root_get_handler(httpd_req_t *req) {
  const size_t index_html_size = (index_html_end - index_html_start) - 1;
  httpd_resp_set_type(req, "text/html");
  httpd_resp_send(req, index_html_start, index_html_size);
  return ESP_OK;
}

// Регистрация маршрутов (URI)
static const httpd_uri_t uri_root = {.uri = "/",
                                     .method = HTTP_GET,
                                     .handler = root_get_handler,
                                     .user_ctx = NULL};

static const httpd_uri_t uri_led = {.uri = "/led",
                                    .method = HTTP_GET,
                                    .handler = led_get_handler,
                                    .user_ctx = NULL};

// Функция запуска веб-сервера
httpd_handle_t start_webserver(void) {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  httpd_handle_t server = NULL;

  if (httpd_start(&server, &config) == ESP_OK) {
    httpd_register_uri_handler(server, &uri_root);
    httpd_register_uri_handler(server, &uri_led);
    ESP_LOGI("HTTP", "Сервер запущен!");
    return server;
  }

  ESP_LOGE("HTTP", "Не удалось запустить сервер");
  return NULL;
}
