idf_component_register(
                    SRCS "server.c" "web.c" "output.c"
                    INCLUDE_DIRS "." 
                    REQUIRES esp_wifi esp_event nvs_flash esp_netif esp_http_server esp_driver_ledc esp_timer
                    EMBED_TXTFILES "index.html"
)
