idf_component_register(
    SRCS "ui.c" "ui_core.c" "ui_model.c" "ui_draw.c" "ui_web.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES fw_hal ports cloudbuster net web nvs_flash)
