idf_component_register(
    SRCS "cb_nimble.c" "proto/cb_core.c" "proto/cb_json.c" "proto/cb_ggs.c" "proto/cb_dimbox.c" "proto/cb_vivosun.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "proto"
    REQUIRES bt
    PRIV_REQUIRES nvs_flash mbedtls esp_timer)
