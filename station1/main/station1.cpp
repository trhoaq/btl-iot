#include "device_config.h"
#include "espnow_protocol.h"
#include "protocol.h"

#include "driver/uart.h"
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

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

constexpr char TAG[] = "station1";
constexpr uart_port_t UART = UART_NUM_1;

wn::Parser s_parser;
uint8_t s_display_mac[6] = STATION1_DISPLAY_MAC;
uint32_t s_boot_id = 0;
uint32_t s_tx_seq = 0;
int64_t s_last_uart_byte = 0;

bool mac_is_zero(const uint8_t mac[6])
{
    for (unsigned i = 0; i < 6; i++) {
        if (mac[i] != 0) return false;
    }
    return true;
}

void log_mac(const char *label, const uint8_t mac[6])
{
    ESP_LOGI(TAG, "%s %02X:%02X:%02X:%02X:%02X:%02X", label,
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void init_nvs()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void init_wifi()
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (esp_netif_create_default_wifi_sta() == nullptr) {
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

void send_callback(const uint8_t *mac, esp_now_send_status_t status)
{
    if (status == ESP_NOW_SEND_SUCCESS) {
        ESP_LOGI(TAG, "ESP-NOW packet sent to %02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        ESP_LOGW(TAG, "ESP-NOW send failed");
    }
}

void init_espnow()
{
    if (mac_is_zero(s_display_mac)) {
        ESP_LOGW(TAG, "Display MAC is all zero; using broadcast instead");
        memset(s_display_mac, 0xFF, sizeof(s_display_mac));
    }

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(send_callback));

    esp_now_peer_info_t peer{};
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

void init_uart()
{
    uart_config_t config{};
    config.baud_rate = STATION1_UART_BAUD;
    config.data_bits = UART_DATA_8_BITS;
    config.parity = UART_PARITY_DISABLE;
    config.stop_bits = UART_STOP_BITS_1;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;

    ESP_ERROR_CHECK(uart_param_config(UART, &config));
    ESP_ERROR_CHECK(uart_set_pin(UART, STATION1_UART_TX_GPIO, STATION1_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART, 4096, 0, 0, nullptr, 0));

    ESP_LOGI(TAG, "UART%d TX=%d RX=%d baud=%d", (int)UART,
             STATION1_UART_TX_GPIO, STATION1_UART_RX_GPIO, STATION1_UART_BAUD);
}

bool valid_record(const wn::Record &record)
{
    if (record.version != 1 || record.node[0] == '\0' ||
        memchr(record.node, 0, sizeof(record.node)) == nullptr ||
        (record.valid & ~WN_ALL_VALUES_MASK) != 0) {
        return false;
    }

    for (unsigned i = 0; i < WN_VALUE_COUNT; i++) {
        if ((record.valid & (1u << i)) && !wn_finite(record.values[i])) {
            return false;
        }
    }
    return true;
}

void forward_record(const wn::Record &record)
{
    wn_packet_t packet{};
    packet.magic = WN_PACKET_MAGIC;
    packet.version = WN_PACKET_VERSION;
    packet.station_id = WN_STATION_UART;
    packet.valid = record.valid & WN_ALL_VALUES_MASK;
    packet.seq = ++s_tx_seq;
    packet.boot_id = s_boot_id;
    packet.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);
    memcpy(packet.values, record.values, sizeof(packet.values));
    packet.crc = wn_packet_crc(&packet);

    if (!wn_packet_is_valid(&packet)) {
        ESP_LOGE(TAG, "Internal packet validation failed");
        return;
    }

    esp_err_t err = esp_now_send(s_display_mac, reinterpret_cast<const uint8_t *>(&packet),
                                 sizeof(packet));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_now_send failed: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Forwarded node=%s seq=%lu valid=0x%02x T=%.2f H=%.2f lux=%.2f "
                  "dust=%.2f V=%.2f A=%.3f W=%.2f",
             record.node, (unsigned long)packet.seq, (unsigned)packet.valid,
             packet.values[WN_VALUE_TEMPERATURE], packet.values[WN_VALUE_HUMIDITY],
             packet.values[WN_VALUE_ILLUMINANCE], packet.values[WN_VALUE_DUST],
             packet.values[WN_VALUE_VOLTAGE], packet.values[WN_VALUE_CURRENT],
             packet.values[WN_VALUE_POWER]);
}

void handle_uart()
{
    int64_t now = esp_timer_get_time();
    if (s_last_uart_byte != 0 &&
        now - s_last_uart_byte > STATION1_UART_IDLE_RESET_US) {
        s_parser.reset();
    }

    uint8_t bytes[128];
    int length;
    while ((length = uart_read_bytes(UART, bytes, sizeof(bytes), 0)) > 0) {
        s_last_uart_byte = esp_timer_get_time();
        for (int i = 0; i < length; i++) {
            if (!s_parser.feed(bytes[i])) continue;
            if (s_parser.header.type != wn::DATA ||
                s_parser.header.length != sizeof(wn::Record)) {
                continue;
            }

            wn::Record record;
            memcpy(&record, s_parser.payload, sizeof(record));
            if (!valid_record(record)) {
                ESP_LOGW(TAG, "Rejected invalid UART record");
                continue;
            }
            forward_record(record);
        }
    }
}

} // namespace

extern "C" void app_main()
{
    init_nvs();
    init_wifi();
    init_uart();
    init_espnow();

    s_boot_id = esp_random();
    if (s_boot_id == 0) s_boot_id = 1;

    uint8_t own_mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, own_mac) == ESP_OK) {
        log_mac("Gateway MAC:", own_mac);
    }
    ESP_LOGI(TAG, "Channel=%d boot_id=%08lx", WN_ESPNOW_CHANNEL,
             (unsigned long)s_boot_id);

    for (;;) {
        handle_uart();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
