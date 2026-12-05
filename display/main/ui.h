#pragma once

#include <stdint.h>

#include "espnow_protocol.h"

void ui_init(void);
void ui_show_boot(const uint8_t mac[6], uint8_t channel);
void ui_update_packet(const wn_packet_t *packet, int64_t rx_us);
void ui_tick(void);
