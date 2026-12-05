#include "device_config.h"
#include "espnow_protocol.h"
#include "sensor_drivers.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

static const char *TAG = "mesh";

static uint8_t s_display_mac[6] = MESH_DISPLAY_MAC;
static uint32_t s_boot_id;
static uint32_t s_tx_seq;

static bool mac_is_zero(const uint8_t mac[6])
{
    for (unsigned i = 0; i < 6; i++) {
        if (mac[i] != 0) {
            return false;
        }
    }
    return true;
}

static void log_mac(const char *label, const uint8_t mac[6])
{
    ESP_LOGI(TAG, "%s %02X:%02X:%02X:%02X:%02X:%02X", label,
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

static void init_wifi(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (esp_netif_create_default_wifi_sta() == NULL) {
        ESP_LOGE(TAG, "Cannot create default Wi-Fi station");
        abort();
    }

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(WN_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
}

static void send_callback(const uint8_t *mac, esp_now_send_status_t status)
{
    if (status != ESP_NOW_SEND_SUCCESS) {
        ESP_LOGW(TAG, "ESP-NOW send failed to %02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}

static void init_espnow(void)
{
    if (mac_is_zero(s_display_mac)) {
        ESP_LOGW(TAG, "Display MAC is all zero; using broadcast instead");
        memset(s_display_mac, 0xFF, sizeof(s_display_mac));
    }

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(send_callback));

    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, s_display_mac, sizeof(peer.peer_addr));
    peer.channel = WN_ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;

    esp_err_t err = esp_now_add_peer(&peer);
    if (err != ESP_OK && err != ESP_ERR_ESPNOW_EXIST) {
        ESP_LOGE(TAG, "Cannot add ESP-NOW peer: %s", esp_err_to_name(err));
        abort();
    }
    log_mac("ESP-NOW peer:", s_display_mac);
}

static void set_value(wn_packet_t *packet, unsigned index, bool present, float value)
{
    if (!present) {
        return;
    }
    packet->valid |= (uint16_t)(1u << index);
    packet->values[index] = value;
}

static void send_sample(const sensor_sample_t *sample)
{
    wn_packet_t packet = {0};
    packet.magic = WN_PACKET_MAGIC;
    packet.version = WN_PACKET_VERSION;
    packet.station_id = WN_STATION_SENSORS;
    packet.seq = ++s_tx_seq;
    packet.boot_id = s_boot_id;
    packet.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);

    set_value(&packet, WN_VALUE_TEMPERATURE,
              (sample->valid & SENSOR_VAL_TEMPERATURE) != 0, sample->temperature_c);
    set_value(&packet, WN_VALUE_HUMIDITY,
              (sample->valid & SENSOR_VAL_HUMIDITY) != 0, sample->humidity_pct);
    set_value(&packet, WN_VALUE_ILLUMINANCE,
              (sample->valid & SENSOR_VAL_ILLUMINANCE) != 0, sample->illuminance_lux);
    set_value(&packet, WN_VALUE_DUST,
              (sample->valid & SENSOR_VAL_DUST) != 0, sample->dust_ug_m3);
    set_value(&packet, WN_VALUE_VOLTAGE,
              (sample->valid & SENSOR_VAL_VOLTAGE) != 0, sample->voltage_v);
    set_value(&packet, WN_VALUE_CURRENT,
              (sample->valid & SENSOR_VAL_CURRENT) != 0, sample->current_a);
    set_value(&packet, WN_VALUE_POWER,
              (sample->valid & SENSOR_VAL_POWER) != 0, sample->power_w);

    packet.crc = wn_packet_crc(&packet);
    if (!wn_packet_is_valid(&packet)) {
        ESP_LOGE(TAG, "Internal packet validation failed");
        return;
    }

    esp_err_t err = esp_now_send(s_display_mac, (const uint8_t *)&packet, sizeof(packet));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_now_send failed: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Sent seq=%lu valid=0x%02x T=%.2f H=%.2f lux=%.2f dust=%.2f "
                  "V=%.2f A=%.3f W=%.2f",
             (unsigned long)packet.seq, (unsigned)packet.valid,
             packet.values[WN_VALUE_TEMPERATURE], packet.values[WN_VALUE_HUMIDITY],
             packet.values[WN_VALUE_ILLUMINANCE], packet.values[WN_VALUE_DUST],
             packet.values[WN_VALUE_VOLTAGE], packet.values[WN_VALUE_CURRENT],
             packet.values[WN_VALUE_POWER]);
}

void app_main(void)
{
    init_nvs();
    init_wifi();
    init_espnow();

    s_boot_id = esp_random();
    if (s_boot_id == 0) {
        s_boot_id = 1;
    }

    uint8_t own_mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, own_mac) == ESP_OK) {
        log_mac("Sensor station MAC:", own_mac);
    }
    ESP_LOGI(TAG, "Channel=%d boot_id=%08lx period=%d ms",
             WN_ESPNOW_CHANNEL, (unsigned long)s_boot_id, MESH_SEND_PERIOD_MS);

    esp_err_t err = sensor_drivers_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "One or more sensors did not initialize");
    }

    vTaskDelay(pdMS_TO_TICKS(2000));

    for (;;) {
        sensor_sample_t sample;
        sensor_drivers_read(&sample);
        send_sample(&sample);
        vTaskDelay(pdMS_TO_TICKS(MESH_SEND_PERIOD_MS));
    }
}
