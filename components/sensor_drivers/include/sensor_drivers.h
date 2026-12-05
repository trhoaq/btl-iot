#pragma once

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SENSOR_VAL_TEMPERATURE  (1u << 0)
#define SENSOR_VAL_HUMIDITY     (1u << 1)
#define SENSOR_VAL_ILLUMINANCE  (1u << 2)
#define SENSOR_VAL_DUST         (1u << 3)
#define SENSOR_VAL_VOLTAGE      (1u << 4)
#define SENSOR_VAL_CURRENT      (1u << 5)
#define SENSOR_VAL_POWER        (1u << 6)
#define SENSOR_ALL_VALUES_MASK  ((1u << 7) - 1u)

typedef struct {
    float temperature_c;
    float humidity_pct;
    float illuminance_lux;
    float dust_ug_m3;

    float voltage_v;
    float current_a;
    float power_w;

    uint16_t valid;

    int dust_raw;
    float dust_voltage_v;
    float ina_bus_v;
    float ina_shunt_mv;

    esp_err_t dust_err;
    esp_err_t dht_err;
    esp_err_t ina_err;
    esp_err_t light_err;
} sensor_sample_t;

esp_err_t sensor_drivers_init(void);
esp_err_t sensor_drivers_read(sensor_sample_t *out);

#ifdef __cplusplus
}
#endif
