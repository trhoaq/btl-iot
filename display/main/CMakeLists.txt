idf_component_register(SRCS "display_main.c" "ili9341.c" "ui.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_lcd esp_driver_spi esp_driver_gpio esp_event esp_netif esp_timer esp_wifi nvs_flash espnow_protocol)
