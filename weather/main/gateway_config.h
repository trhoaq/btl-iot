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
#ifndef WEATHER_NTP_SERVER
#define WEATHER_NTP_SERVER "pool.ntp.org"
#endif
