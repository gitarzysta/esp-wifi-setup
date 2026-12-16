idf_component_register(SRCS "src/wifi_setup.c" "src/portal.c" "src/catchall.c" "src/https.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "src"
                       EMBED_TXTFILES "src/portal.html"
                       REQUIRES esp_wifi
                       PRIV_REQUIRES esp_netif esp_event esp_timer esp_http_server esp_https_server
                                     esp_driver_gpio json lwip mbedtls nvs_flash)
