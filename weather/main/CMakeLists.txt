idf_component_register(SRCS "gateway.cpp" INCLUDE_DIRS "." "../firmware/common"
 PRIV_REQUIRES esp_driver_uart esp_driver_gpio esp_partition spi_flash esp_event esp_netif esp_wifi esp_timer mqtt nvs_flash json mbedtls)
