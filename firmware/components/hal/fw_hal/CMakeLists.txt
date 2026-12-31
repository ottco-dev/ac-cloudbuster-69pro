idf_component_register(
    SRCS "hal.c"
    INCLUDE_DIRS "../include"
    PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_rom esp_timer log soc)
