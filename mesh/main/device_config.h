#pragma once

/*
 * MAC of the ESP-NOW receiver (display). Broadcast is used by default so the
 * sensor station works without configuration. Replace it with the display's
 * STA MAC (printed by the display at boot) to send only to that device.
 */
#ifndef MESH_DISPLAY_MAC
#define MESH_DISPLAY_MAC {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}
#endif

#define MESH_SEND_PERIOD_MS 5000
