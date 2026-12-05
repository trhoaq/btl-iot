#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WN_ESPNOW_CHANNEL 6
#define WN_PACKET_MAGIC 0x574F4E57u /* "WNOW" */
#define WN_PACKET_VERSION 1

enum wn_station_id {
    WN_STATION_UART = 1,
    WN_STATION_SENSORS = 2,
};

enum wn_value_index {
    WN_VALUE_TEMPERATURE = 0,
    WN_VALUE_HUMIDITY,
    WN_VALUE_ILLUMINANCE,
    WN_VALUE_DUST,
    WN_VALUE_VOLTAGE,
    WN_VALUE_CURRENT,
    WN_VALUE_POWER,
    WN_VALUE_COUNT,
};

#define WN_ALL_VALUES_MASK ((1u << WN_VALUE_COUNT) - 1u)

/*
 * Values are always sent in this order and these units:
 *   temperature C, humidity %, illuminance lux, dust ug/m3,
 *   voltage V, current A, power W.
 * A set bit in "valid" means the matching values[] entry is usable.
 */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t station_id;
    uint16_t valid;
    uint32_t seq;
    uint32_t boot_id;
    uint32_t uptime_ms;
    float values[WN_VALUE_COUNT];
    uint32_t crc;
} wn_packet_t;
#pragma pack(pop)

#if defined(__cplusplus)
static_assert(sizeof(wn_packet_t) == 52, "wn_packet_t must be 52 bytes");
#else
_Static_assert(sizeof(wn_packet_t) == 52, "wn_packet_t must be 52 bytes");
#endif

static inline bool wn_finite(float value)
{
    return value == value && value <= 3.402823466e+38f && value >= -3.402823466e+38f;
}

static inline uint32_t wn_crc32(const void *data, size_t length)
{
    uint32_t crc = ~0u;
    const uint8_t *bytes = (const uint8_t *)data;
    while (length--) {
        crc ^= *bytes++;
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1u));
        }
    }
    return ~crc;
}

static inline uint32_t wn_packet_crc(const wn_packet_t *packet)
{
    return wn_crc32(packet, offsetof(wn_packet_t, crc));
}

static inline bool wn_packet_is_valid(const wn_packet_t *packet)
{
    if (packet == NULL || packet->magic != WN_PACKET_MAGIC ||
        packet->version != WN_PACKET_VERSION ||
        (packet->station_id != WN_STATION_UART &&
         packet->station_id != WN_STATION_SENSORS) ||
        (packet->valid & ~WN_ALL_VALUES_MASK) != 0 ||
        packet->crc != wn_packet_crc(packet)) {
        return false;
    }

    for (unsigned i = 0; i < WN_VALUE_COUNT; i++) {
        if ((packet->valid & (1u << i)) && !wn_finite(packet->values[i])) {
            return false;
        }
    }
    return true;
}
