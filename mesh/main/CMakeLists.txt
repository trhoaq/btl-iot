idf_component_register(SRCS "mesh.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES sensor_drivers esp_event esp_netif esp_timer esp_wifi nvs_flash espnow_protocol)
