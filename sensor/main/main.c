#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "sensor_drivers.h"

static const char *TAG = "MAIN";

void app_main(void)
{
    esp_err_t err = sensor_drivers_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "One or more sensors did not initialize");
    }

    vTaskDelay(pdMS_TO_TICKS(2000));

    for (;;) {
        sensor_sample_t sample;
        sensor_drivers_read(&sample);

        if (sample.dust_err == ESP_OK) {
            printf("[DUST]   raw=%d | Vo=%.3f V | density=%.1f ug/m3\n",
                   sample.dust_raw, sample.dust_voltage_v, sample.dust_ug_m3);
        } else {
            printf("[DUST]   Unavailable: %s\n", esp_err_to_name(sample.dust_err));
        }

        if (sample.dht_err == ESP_OK) {
            printf("[DHT22]  Temp=%.1f C | Humidity=%.1f %%\n",
                   sample.temperature_c, sample.humidity_pct);
        } else {
            printf("[DHT22]  Read error: %s\n", esp_err_to_name(sample.dht_err));
        }

        if (sample.ina_err == ESP_OK) {
            printf("[INA219] Bus=%.3f V | Shunt=%.2f mV | Load=%.3f V | I=%.1f mA | P=%.1f mW\n",
                   sample.ina_bus_v, sample.ina_shunt_mv, sample.voltage_v,
                   sample.current_a * 1000.0f, sample.power_w * 1000.0f);
        } else {
            printf("[INA219] Unavailable: %s; retrying next cycle\n",
                   esp_err_to_name(sample.ina_err));
        }

        if (sample.light_err == ESP_OK) {
            printf("[BH1750] Light=%.1f lux\n", sample.illuminance_lux);
        } else {
            printf("[BH1750] Unavailable: %s; retrying next cycle\n",
                   esp_err_to_name(sample.light_err));
        }

        printf("--------------------------------------------------------------\n");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
