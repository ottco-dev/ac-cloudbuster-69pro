idf_component_register(
    SRCS "net.c" "net_parse.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "priv_include"
    PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash mqtt esp_timer esp_hw_support log)
