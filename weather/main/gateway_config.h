#pragma once
#if __has_include("device_config.h")
#include "device_config.h"
#else
#include "device_config.example.h"
#endif

#ifndef WEATHER_NODE_ID
#define WEATHER_NODE_ID "edge_001"
#endif
#ifndef WEATHER_UART_BAUD
#define WEATHER_UART_BAUD 9600
#endif
#ifndef WEATHER_UART_TX
#define WEATHER_UART_TX 7
#endif
#ifndef WEATHER_UART_RX
#define WEATHER_UART_RX 8
#endif
#ifndef WEATHER_WAKE_GPIO
#define WEATHER_WAKE_GPIO 3
#endif
#ifndef WEATHER_AWAKE_MS
#define WEATHER_AWAKE_MS 15000
#endif
#ifndef WEATHER_COLD_AWAKE_MS
#define WEATHER_COLD_AWAKE_MS 45000
#endif
#ifndef WEATHER_SLEEP_MS
#define WEATHER_SLEEP_MS 30000
#endif
#ifndef WEATHER_DEEP_SLEEP
#define WEATHER_DEEP_SLEEP 1
#endif
#ifndef WEATHER_NTP_SERVER
#define WEATHER_NTP_SERVER "pool.ntp.org"
#endif
static_assert(WEATHER_WAKE_GPIO>=0 && WEATHER_WAKE_GPIO<=5,"C3 deep sleep wake pin must be GPIO0..5");
