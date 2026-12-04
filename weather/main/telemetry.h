#pragma once

#include <stddef.h>
#include <stdint.h>

void telemetry_start(void);
void telemetry_receive(const uint8_t *data, size_t length);
