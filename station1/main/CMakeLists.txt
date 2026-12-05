idf_component_register(SRCS "station1.cpp"
                       INCLUDE_DIRS "." "../../weather/firmware/common"
                       PRIV_REQUIRES esp_driver_uart esp_event esp_netif esp_wifi esp_timer nvs_flash espnow_protocol)
