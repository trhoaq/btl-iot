#include "gateway_config.h"
#include "protocol.h"
#include "driver/uart.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_event.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <sys/time.h>

using namespace wn;
namespace {
constexpr char TAG[] = "gateway";
constexpr uart_port_t UART = UART_NUM_1;
Parser parser;
esp_mqtt_client_handle_t mqtt = nullptr;
std::atomic<bool> have_ip{false}, wifi_connecting{false}, synced{false}, mqtt_online{false};
std::atomic<bool> wifi_associated{false};
std::atomic<unsigned> wifi_reason{0};
char telemetry_topic[100], broker_uri[256];
uint64_t boot_id = 0;
uint32_t published = 0;
QueueHandle_t uart_events = nullptr;
int64_t last_uart_byte = 0;

int64_t utc_ms() {
  timeval t{};
  gettimeofday(&t, nullptr);
  return t.tv_sec >= 1700000000 ? static_cast<int64_t>(t.tv_sec) * 1000 + t.tv_usec / 1000 : 0;
}

void wifi_event(void*, esp_event_base_t base, int32_t id, void* arg) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    wifi_connecting = false;
    ESP_LOGI(TAG, "Wi-Fi station started; connecting to configured 2.4 GHz network");
  }
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
    wifi_associated = true;
    ESP_LOGI(TAG, "Wi-Fi associated; waiting for DHCP IP");
  }
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    have_ip = false;
    wifi_associated = false;
    wifi_connecting = false;
    auto event = static_cast<wifi_event_sta_disconnected_t*>(arg);
    if (event) wifi_reason = event->reason;
    ESP_LOGW(TAG, "Wi-Fi disconnected reason=%u; retrying", wifi_reason.load());
  }
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    have_ip = true;
    wifi_connecting = false;
    ESP_LOGI(TAG, "Wi-Fi has IP");
  }
}

void time_sync(timeval*) {
  synced = true;
  ESP_LOGI(TAG, "NTP time synchronized");
}

void mqtt_event(void*, esp_event_base_t, int32_t id, void* arg) {
  if (id == MQTT_EVENT_CONNECTED) {
    mqtt_online = true;
    ESP_LOGI(TAG, "EMQX connected");
  } else if (id == MQTT_EVENT_DISCONNECTED) {
    mqtt_online = false;
    ESP_LOGW(TAG, "MQTT disconnected; client will reconnect");
  } else if (id == MQTT_EVENT_ERROR) {
    auto event = static_cast<esp_mqtt_event_handle_t>(arg);
    auto error = event->error_handle;
    if (error) {
      ESP_LOGE(TAG, "MQTT error type=%d connack=%d tls_esp=0x%x tls_stack=0x%x cert_flags=0x%x socket_errno=%d",
               (int)error->error_type, (int)error->connect_return_code,
               (unsigned)error->esp_tls_last_esp_err, (unsigned)error->esp_tls_stack_err,
               (unsigned)error->esp_tls_cert_verify_flags, error->esp_transport_sock_errno);
    } else ESP_LOGW(TAG, "MQTT error without transport details");
  } else if (id == MQTT_EVENT_PUBLISHED) {
    auto event = static_cast<esp_mqtt_event_handle_t>(arg);
    ESP_LOGI(TAG, "Broker confirmed QoS 2 packet=%d", event->msg_id);
  }
}

bool prepare_uri() {
  const char* source = WEATHER_MQTT_URI;
  if (!source[0]) return false;
  int length = strstr(source, "://") ? snprintf(broker_uri, sizeof(broker_uri), "%s", source)
                                     : snprintf(broker_uri, sizeof(broker_uri), "mqtts://%s", source);
  if (length < 0 || length >= (int)sizeof(broker_uri) || strncmp(broker_uri, "mqtts://", 8) || strchr(broker_uri, '@')) return false;
  return WEATHER_MQTT_USERNAME[0] && WEATHER_MQTT_PASSWORD[0];
}

void start_wifi() {
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  if (!esp_netif_create_default_wifi_sta()) abort();
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, nullptr));
  wifi_config_t config{};
  size_t ssid_size = strlen(WEATHER_WIFI_SSID), password_size = strlen(WEATHER_WIFI_PASSWORD);
  if (!ssid_size || ssid_size > sizeof(config.sta.ssid) || password_size > sizeof(config.sta.password)) {
    ESP_LOGE(TAG, "Invalid Wi-Fi configuration");
    abort();
  }
  memcpy(config.sta.ssid, WEATHER_WIFI_SSID, ssid_size);
  memcpy(config.sta.password, WEATHER_WIFI_PASSWORD, password_size);
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  ESP_ERROR_CHECK(esp_wifi_start());
}

void start_mqtt() {
  esp_mqtt_client_config_t config{};
  config.broker.address.uri = broker_uri;
  config.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
  config.credentials.username = WEATHER_MQTT_USERNAME;
  config.credentials.authentication.password = WEATHER_MQTT_PASSWORD;
  config.credentials.client_id = WEATHER_NODE_ID;
  config.session.disable_clean_session = false;
  config.session.keepalive = 30;
  config.network.timeout_ms = 10000;
  config.network.reconnect_timeout_ms = 2000;
  config.buffer.size = 1024;
  config.buffer.out_size = 1024;
  config.outbox.limit = 32768; // Bound volatile MQTT retries; no flash backlog.
  mqtt = esp_mqtt_client_init(&config);
  if (!mqtt) {
    ESP_LOGE(TAG, "MQTT client allocation failed");
    return;
  }
  ESP_ERROR_CHECK(esp_mqtt_client_register_event(mqtt, MQTT_EVENT_ANY, mqtt_event, nullptr));
  ESP_LOGI(TAG, "Starting MQTT over verified TLS, client_id=%s", WEATHER_NODE_ID);
  esp_err_t result = esp_mqtt_client_start(mqtt);
  if (result != ESP_OK) {
    ESP_LOGE(TAG, "MQTT start failed: %s", esp_err_to_name(result));
    esp_mqtt_client_destroy(mqtt);
    mqtt = nullptr;
  }
}

bool valid_record(const Record& record) {
  if (record.version != 1 || !memchr(record.node, 0, sizeof(record.node)) || strcmp(record.node, WEATHER_NODE_ID) || (record.valid & ~0x7fu)) return false;
  for (unsigned i = 0; i < 7; i++) if ((record.valid & (1u << i)) && !std::isfinite(record.values[i])) return false;
  return true;
}

void publish_record(const Record& record) {
  if (!have_ip) {
    ESP_LOGW(TAG, "No Wi-Fi/DHCP IP; record dropped (last reason=%u)", wifi_reason.load());
    return;
  }
  if (!synced) {
    ESP_LOGW(TAG, "Waiting for NTP time; MQTT has not started; record dropped");
    return;
  }
  if (!mqtt_online) {
    ESP_LOGW(TAG, "MQTT offline; record dropped");
    return;
  }
  int64_t sampled = utc_ms(); // Reception UTC: this simple Nano has no RTC.
  if (!sampled) {
    ESP_LOGW(TAG, "NTP not synced; record dropped");
    return;
  }
  auto json = cJSON_CreateObject();
  if (!json) return;
  char identity[26];
  snprintf(identity, sizeof(identity), "%016llx-%08lx", (unsigned long long)boot_id, (unsigned long)++published);
  cJSON_AddNumberToObject(json, "version", 1);
  cJSON_AddStringToObject(json, "node_id", record.node);
  cJSON_AddStringToObject(json, "id", identity);
  cJSON_AddNumberToObject(json, "sampled_at", static_cast<double>(sampled));
  cJSON_AddNumberToObject(json, "uptime_ms", record.uptime_ms);
  cJSON_AddNumberToObject(json, "lost_count", record.lost);
  auto data = cJSON_AddObjectToObject(json, "data");
  if (!data) {
    cJSON_Delete(json);
    return;
  }
  const char* keys[] = {"temperature", "humidity", "illuminance", "dust_density", "voltage", "current", "power"};
  for (unsigned i = 0; i < 7; i++) {
    if (record.valid & (1u << i)) cJSON_AddNumberToObject(data, keys[i], record.values[i]);
    else cJSON_AddNullToObject(data, keys[i]);
  }
  char* body = cJSON_PrintUnformatted(json);
  if (body) {
    // Enqueue avoids blocking UART reception during a slow network write.
    int id = esp_mqtt_client_enqueue(mqtt, telemetry_topic, body, 0, 2, 0, true);
    if (id < 0) ESP_LOGE(TAG, "MQTT publish failed; record dropped");
    else ESP_LOGI(TAG, "Queued %s MQTT packet=%d", identity, id);
    cJSON_free(body);
  }
  cJSON_Delete(json);
}

void handle_uart() {
  uart_event_t event;
  while (xQueueReceive(uart_events, &event, 0) == pdTRUE) {
    if (event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL) {
      uart_flush_input(UART);
      parser.reset();
      ESP_LOGW(TAG, "UART overflow; dropped incomplete frame");
    } else if (event.type == UART_FRAME_ERR || event.type == UART_PARITY_ERR) {
      parser.reset();
    }
  }
  if (last_uart_byte && esp_timer_get_time() - last_uart_byte > 250000) parser.reset();
  uint8_t bytes[128];
  int length;
  while ((length = uart_read_bytes(UART, bytes, sizeof(bytes), 0)) > 0) {
    last_uart_byte = esp_timer_get_time();
    for (int i = 0; i < length; i++) {
      if (!parser.feed(bytes[i])) continue;
      if (parser.header.type != DATA || parser.header.length != sizeof(Record)) continue;
      Record record;
      memcpy(&record, parser.payload, sizeof(record));
      // Validate the terminator before passing the node field to a %s logger.
      if (!valid_record(record)) {
        ESP_LOGW(TAG, "Rejected invalid UART record or node ID");
        continue;
      }
      ESP_LOGI(TAG, "UART DATA node=%s seq=%lu boot=%016llx uptime=%lu valid=0x%02x temp=%.2f hum=%.2f lux=%.2f dust=%.2f volt=%.2f curr=%.2f power=%.2f",
               record.node, (unsigned long)record.seq, (unsigned long long)record.boot, (unsigned long)record.uptime_ms, (unsigned)record.valid,
               record.values[0], record.values[1], record.values[2], record.values[3], record.values[4], record.values[5], record.values[6]);
      publish_record(record);
    }
  }
}
} // namespace

extern "C" void app_main() {
  // Wi-Fi requires initialized NVS even when credentials use WIFI_STORAGE_RAM.
  ESP_ERROR_CHECK(nvs_flash_init());
  if (strlen(WEATHER_NODE_ID) < 1 || strlen(WEATHER_NODE_ID) > 23) abort();
  for (const char* p = WEATHER_NODE_ID; *p; p++) if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) abort();
  snprintf(telemetry_topic, sizeof(telemetry_topic), "weathernet/v3/nodes/%s/telemetry", WEATHER_NODE_ID);
  uart_config_t uart{};
  uart.baud_rate = WEATHER_UART_BAUD;
  uart.data_bits = UART_DATA_8_BITS;
  uart.parity = UART_PARITY_DISABLE;
  uart.stop_bits = UART_STOP_BITS_1;
  uart.source_clk = UART_SCLK_DEFAULT;
  uart.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  ESP_ERROR_CHECK(uart_param_config(UART, &uart));
  ESP_ERROR_CHECK(uart_set_pin(UART, WEATHER_UART_TX, WEATHER_UART_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
  ESP_ERROR_CHECK(uart_driver_install(UART, 4096, 0, 16, &uart_events, 0));
  bool broker_valid = prepare_uri();
  if (!broker_valid) ESP_LOGE(TAG, "Configure MQTT TLS endpoint and credentials");
  ESP_LOGI(TAG, "Node=%s UART TX=%d RX=%d baud=%d", WEATHER_NODE_ID, WEATHER_UART_TX, WEATHER_UART_RX, WEATHER_UART_BAUD);
  start_wifi();
  // Wi-Fi is active here, providing entropy for per-boot message identities.
  boot_id = ((uint64_t)esp_random() << 32) | esp_random();
  int64_t last_wifi = 0, last_mqtt = 0, last_ntp = 0, last_status = 0;
  bool sntp_started = false;
  unsigned ntp_attempt = 0;
  const char* ntp_servers[] = { WEATHER_NTP_SERVER, "time.google.com" };
  for (;;) {
    handle_uart();
    int64_t now = esp_timer_get_time();
    if (!have_ip && !wifi_connecting && now - last_wifi > 3000000) {
      // Set before the call: a rapid disconnect event must not be overwritten.
      wifi_connecting = true;
      esp_err_t result = esp_wifi_connect();
      if (result != ESP_OK) {
        wifi_connecting = false;
        ESP_LOGW(TAG, "Wi-Fi connect failed: %s", esp_err_to_name(result));
      }
      last_wifi = now;
    }
    if (!have_ip && wifi_connecting && now - last_wifi > 30000000) {
      ESP_LOGW(TAG, "Wi-Fi/DHCP connection timed out; reconnecting");
      esp_wifi_disconnect();
      wifi_connecting = false;
      last_wifi = now;
    }
    if (have_ip && !synced && (!last_ntp || now - last_ntp > 30000000)) {
      if (sntp_started) {
        esp_netif_sntp_deinit();
        sntp_started = false;
      }
      const char* server = ntp_servers[ntp_attempt++ % 2];
      ESP_LOGI(TAG, "Requesting NTP time from %s (DNS + UDP 123)", server);
      esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(server);
      ntp.sync_cb = time_sync;
      esp_err_t result = esp_netif_sntp_init(&ntp);
      if (result == ESP_OK) sntp_started = true;
      else ESP_LOGE(TAG, "NTP init failed: %s", esp_err_to_name(result));
      last_ntp = now;
    }
    if (have_ip && synced && broker_valid && !mqtt && now - last_mqtt > 2000000) {
      start_mqtt();
      last_mqtt = now;
    }
    if (now - last_status > 10000000) {
      const char* phase = !have_ip ? (wifi_associated ? "WAIT_DHCP" : "WAIT_WIFI") :
                          !synced ? "WAIT_NTP" : !broker_valid ? "INVALID_MQTT_CONFIG" :
                          mqtt_online ? "ONLINE" : "WAIT_MQTT_TLS";
      ESP_LOGI(TAG, "Network status=%s ip=%d ntp=%d mqtt_started=%d mqtt_online=%d wifi_reason=%u",
               phase, (int)have_ip.load(), (int)synced.load(), mqtt != nullptr,
               (int)mqtt_online.load(), wifi_reason.load());
      last_status = now;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
