# Die HAL heisst fw_hal (ein Name "hal" wuerde die IDF-Komponente verdraengen).
idf_component_register(SRCS "web.c" "web_logic.c" "web_hooks.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       EMBED_TXTFILES "page/index.html"
                       PRIV_REQUIRES esp_wifi esp_http_server esp_netif esp_timer esp_hw_support nvs_flash mbedtls lwip log
                                     fw_hal ports cloudbuster net ui)
