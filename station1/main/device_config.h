#pragma once

/*
 * MAC of the ESP-NOW receiver (display). Broadcast is used by default so the
 * gateway works without configuration. Replace it with the display's STA MAC
 * (printed by the display at boot) to send only to that device.
 */
#ifndef STATION1_DISPLAY_MAC
#define STATION1_DISPLAY_MAC {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}
#endif

#define STATION1_UART_BAUD 9600
#define STATION1_UART_TX_GPIO 7
#define STATION1_UART_RX_GPIO 8
#define STATION1_UART_IDLE_RESET_US 250000
