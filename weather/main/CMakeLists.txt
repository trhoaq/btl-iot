idf_component_register(SRCS "weather.c" "telemetry.c"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES esp_driver_uart esp_event esp_netif esp_wifi mbedtls mqtt nvs_flash)
