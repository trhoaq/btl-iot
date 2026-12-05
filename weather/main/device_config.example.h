#pragma once

#define WEATHER_WIFI_SSID "Le Sang"
#define WEATHER_WIFI_PASSWORD ""
#define WEATHER_MQTT_URI ""
#define WEATHER_MQTT_USERNAME ""
#define WEATHER_MQTT_PASSWORD ""

// Must match NODE_ID in nano/nano.ino.
#define WEATHER_NODE_ID "edge_001"
// EMQX endpoint: mqtts://<hostname>:8883 (TLS hostname verified).
// Simple continuous gateway: no deep sleep, flash backlog or remote config.
