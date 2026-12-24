idf_component_register(SRCS "main.c" "capture.c" "stream.c"
                       PRIV_REQUIRES esp_phy esp_wifi nvs_flash esp_timer esp_event esp_driver_usb_serial_jtag)
target_link_options(${COMPONENT_LIB} INTERFACE "-T${CMAKE_CURRENT_LIST_DIR}/sram_guard.ld")
