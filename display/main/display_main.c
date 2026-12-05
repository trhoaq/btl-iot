#include <string.h>

#include "device_config.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "espnow_protocol.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "ili9341.h"
#include "nvs_flash.h"
#include "ui.h"

static const char *TAG = "display";

typedef struct {
    wn_packet_t packet;
    int64_t rx_us;
} rx_item_t;

static QueueHandle_t s_rx_queue;

static void recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len != (int)sizeof(wn_packet_t)) {
        return;
    }

    wn_packet_t packet;
    memcpy(&packet, data, sizeof(packet));
    if (!wn_packet_is_valid(&packet)) {
        ESP_LOGW(TAG, "invalid packet");
        return;
    }
    if (packet.station_id != WN_STATION_UART &&
        packet.station_id != WN_STATION_SENSORS) {
        return;
    }

    rx_item_t item = {
        .packet = packet,
        .rx_us = esp_timer_get_time(),
    };
    if (xQueueSend(s_rx_queue, &item, 0) != pdTRUE) {
        ESP_LOGW(TAG, "queue full, station %u seq %lu dropped",
                 packet.station_id, (unsigned long)packet.seq);
        return;
    }

    ESP_LOGI(TAG, "RX station=%u seq=%lu rssi=%d",
             packet.station_id, (unsigned long)packet.seq,
             info != NULL ? info->rx_ctrl->rssi : 0);
}

static void wifi_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(WN_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));
}

static void display_task(void *arg)
{
    (void)arg;

    for (;;) {
        rx_item_t item;
        if (xQueueReceive(s_rx_queue, &item, pdMS_TO_TICKS(200)) == pdTRUE) {
            ui_update_packet(&item.packet, item.rx_us);
        }
        ui_tick();
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    wifi_init();

    s_rx_queue = xQueueCreate(8, sizeof(rx_item_t));
    if (s_rx_queue == NULL) {
        ESP_LOGE(TAG, "queue allocation failed");
        return;
    }

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));

    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA, mac));
    ESP_LOGI(TAG, "receiver %02X:%02X:%02X:%02X:%02X:%02X channel %d",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             WN_ESPNOW_CHANNEL);

    ESP_ERROR_CHECK(lcd_init());
    ui_show_boot(mac, WN_ESPNOW_CHANNEL);
    vTaskDelay(pdMS_TO_TICKS(2500));

    ui_init();
    if (xTaskCreate(display_task, "display", DISPLAY_TASK_STACK, NULL,
                    DISPLAY_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "display task creation failed");
    }
}
