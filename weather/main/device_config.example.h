#pragma once

#define WEATHER_WIFI_SSID "Le Sang"
#define WEATHER_WIFI_PASSWORD ""
#define WEATHER_MQTT_URI ""
#define WEATHER_MQTT_USERNAME ""
#define WEATHER_MQTT_PASSWORD ""

// Stable ESP node ID; the config-only web account is bound to edge_001.
#define WEATHER_NODE_ID "edge_001"
// EMQX endpoint: mqtts://<hostname>:8883 (TLS hostname verified).
// MQTT host and credentials are provisioned by USB and not changed from the web.
