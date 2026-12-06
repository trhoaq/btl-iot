idf_component_register(SRCS "gateway.cpp" INCLUDE_DIRS "."
 PRIV_REQUIRES esp_event esp_netif esp_wifi esp_timer mqtt nvs_flash json mbedtls app_update esp_http_client)
