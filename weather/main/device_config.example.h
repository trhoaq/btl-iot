#pragma once

#define WEATHER_WIFI_SSID "Le Sang"
#define WEATHER_WIFI_PASSWORD ""
#define WEATHER_MQTT_URI ""
#define WEATHER_MQTT_USERNAME ""
#define WEATHER_MQTT_PASSWORD ""

// Set separately on each gateway: nano_001 or stm32_001.
#define WEATHER_NODE_ID "edge_001"
// EMQX endpoint: mqtts://<hostname>:8883 (TLS hostname verified).
// Ring buffer uses the onboard flash partition; board must have >=4 MiB flash.
