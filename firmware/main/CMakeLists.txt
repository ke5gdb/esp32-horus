idf_component_register(SRCS "main.c" "battery.c" "drift.c" "gps.c" "pps.c" "radio_c5.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES horus esp_adc esp_phy bt nvs_flash console esp_timer
                                     esp_driver_tsens esp_driver_uart esp_driver_gpio esp_driver_mcpwm)
