idf_component_register(SRCS "ports.c" "port_logic.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "priv_include"
                       REQUIRES hal
                       PRIV_REQUIRES driver esp_timer esp_adc)
