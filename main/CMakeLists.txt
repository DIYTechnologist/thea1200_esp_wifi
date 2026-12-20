idf_component_register(
    SRCS
        "main.c"
        "configuration.c"
        "serial_transport.c"
        "serial_transport_usb.c"
        "wifi_manager.c"
        "ppp_server.c"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_driver_uart
        esp_driver_usb_serial_jtag
        lwip
)
