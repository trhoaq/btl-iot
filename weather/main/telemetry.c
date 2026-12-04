#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "telemetry.h"

#if __has_include("device_config.h")
#include "device_config.h"
#else
#include "device_config.example.h"
#endif

#define MQTT_TOPIC "weather/supermini/uart"
#define PUBLISH_INTERVAL_MS 10000
#define UART_IDLE_MS 150
#define BATCH_CAPACITY 720
#define FRAME_CAPACITY 512
#define WIFI_READY BIT0
#define MQTT_READY BIT1
#define WIFI_RETRY BIT2

static const char *const TAG = "telemetry";
static EventGroupHandle_t connections;
static SemaphoreHandle_t batch_lock;
static uint8_t batch[BATCH_CAPACITY];
static size_t batch_length;

static void append_frame(const uint8_t *frame, size_t length)
{
    xSemaphoreTake(batch_lock, portMAX_DELAY);
    while (batch_length + length + 1 > sizeof(batch)) {
        const uint8_t *separator = memchr(batch, '\n', batch_length);
        const size_t discard = separator - batch + 1;
        batch_length -= discard;
        memmove(batch, batch + discard, batch_length);
    }
    memcpy(batch + batch_length, frame, length);
    batch_length += length;
    batch[batch_length++] = '\n';
    xSemaphoreGive(batch_lock);
}

void telemetry_receive(const uint8_t *data, size_t length)
{
    static uint8_t frame[FRAME_CAPACITY];
    static size_t frame_length;
    static TickType_t last_read;

    if (!batch_lock) {
        return;
    }

    if (length == 0 && frame_length &&
            xTaskGetTickCount() - last_read >= pdMS_TO_TICKS(UART_IDLE_MS)) {
        append_frame(frame, frame_length);
        frame_length = 0;
    }

    for (size_t i = 0; i < length; ++i) {
        if (data[i] == '\n' || frame_length == sizeof(frame)) {
            if (frame_length && frame[frame_length - 1] == '\r') {
                --frame_length;
            }
            if (frame_length) {
                append_frame(frame, frame_length);
                frame_length = 0;
            }
        }
        if (data[i] != '\n') {
            frame[frame_length++] = data[i];
        }
    }
    if (length) {
        last_read = xTaskGetTickCount();
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    if (base == WIFI_EVENT && event == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(connections, WIFI_RETRY);
    } else if (base == WIFI_EVENT && event == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(connections, WIFI_READY);
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason %u)",
                 (unsigned)((wifi_event_sta_disconnected_t *)data)->reason);
        xEventGroupSetBits(connections, WIFI_RETRY);
    } else if (base == IP_EVENT && event == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(connections, WIFI_READY);
        ESP_LOGI(TAG, "Wi-Fi connected");
    }
}

static void on_mqtt(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    if (event == MQTT_EVENT_CONNECTED) {
        xEventGroupSetBits(connections, MQTT_READY);
        ESP_LOGI(TAG, "MQTT connected");
    } else if (event == MQTT_EVENT_DISCONNECTED) {
        xEventGroupClearBits(connections, MQTT_READY);
    } else if (event == MQTT_EVENT_ERROR) {
        ESP_LOGW(TAG, "MQTT connection error");
    }
}

static void wifi_maintenance(void *arg)
{
    while (true) {
        xEventGroupWaitBits(connections, WIFI_RETRY, pdTRUE, pdTRUE, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(2500));
        const esp_err_t result = esp_wifi_connect();
        if (result != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi connect failed: %s", esp_err_to_name(result));
            xEventGroupSetBits(connections, WIFI_RETRY);
        }
    }
}

static void publish_telemetry(void *arg)
{
    xEventGroupWaitBits(connections, WIFI_READY, pdFALSE, pdTRUE, portMAX_DELAY);
    esp_sntp_config_t sntp_config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp_config));
    while (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000)) != ESP_OK) {
        ESP_LOGW(TAG, "Waiting for time sync before MQTT TLS");
    }

    const esp_mqtt_client_config_t mqtt_config = {
        .broker.address.uri = WEATHER_MQTT_URI,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.username = WEATHER_MQTT_USERNAME,
        .credentials.authentication.password = WEATHER_MQTT_PASSWORD,
        .outbox.limit = 4096,
    };
    esp_mqtt_client_handle_t mqtt = esp_mqtt_client_init(&mqtt_config);
    ESP_ERROR_CHECK(mqtt ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, on_mqtt, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(mqtt));

    uint8_t snapshot[BATCH_CAPACITY];
    unsigned char encoded[4 * ((BATCH_CAPACITY + 2) / 3) + 1];
    char payload[1025];
    const uint32_t boot_id_high = esp_random();
    const uint32_t boot_id_low = esp_random();
    uint32_t sequence = 0;

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(PUBLISH_INTERVAL_MS));
        const EventBits_t ready = WIFI_READY | MQTT_READY;
        if ((xEventGroupGetBits(connections) & ready) != ready) {
            continue;
        }

        xSemaphoreTake(batch_lock, portMAX_DELAY);
        const size_t length = batch_length;
        memcpy(snapshot, batch, length);
        batch_length = 0;
        xSemaphoreGive(batch_lock);
        if (!length) {
            continue;
        }

        size_t encoded_length;
        ESP_ERROR_CHECK(mbedtls_base64_encode(encoded, sizeof(encoded), &encoded_length,
                                              snapshot, length) == 0 ? ESP_OK : ESP_FAIL);
        const int payload_length = snprintf(payload, sizeof(payload),
            "{\"id\":\"%08" PRIx32 "%08" PRIx32 "-%08" PRIx32 "\",\"data\":\"%.*s\"}",
            boot_id_high, boot_id_low, ++sequence, (int)encoded_length, (const char *)encoded);
        if (payload_length < 0 || (size_t)payload_length >= sizeof(payload) ||
                esp_mqtt_client_enqueue(mqtt, MQTT_TOPIC, payload, payload_length, 1, 0, true) < 0) {
            ESP_LOGW(TAG, "UART batch could not be queued");
        }
    }
}

void telemetry_start(void)
{
    if (!WEATHER_WIFI_SSID[0] || !WEATHER_WIFI_PASSWORD[0]) {
        ESP_LOGW(TAG, "Wi-Fi settings missing in device_config.h; web telemetry idle");
        return;
    }
    const bool mqtt_configured = strncmp(WEATHER_MQTT_URI, "mqtts://", 8) == 0 &&
                                  WEATHER_MQTT_USERNAME[0] && WEATHER_MQTT_PASSWORD[0];

    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta() ? ESP_OK : ESP_ERR_NO_MEM);
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));

    connections = xEventGroupCreate();
    ESP_ERROR_CHECK(connections ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WEATHER_WIFI_SSID,
            .password = WEATHER_WIFI_PASSWORD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(xTaskCreate(wifi_maintenance, "wifi_retry", 3072, NULL, 4, NULL) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    if (!mqtt_configured) {
        ESP_LOGW(TAG, "MQTT requires an mqtts:// endpoint and broker credentials in device_config.h");
        return;
    }
    batch_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(batch_lock ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(publish_telemetry, "mqtt_publish", 6144, NULL, 4, NULL) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
}
