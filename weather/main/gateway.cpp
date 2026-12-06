#include "gateway_config.h"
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
#include "nvs.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_system.h"
#include "mbedtls/sha256.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <sys/time.h>

namespace {
constexpr char TAG[] = "gateway";
esp_mqtt_client_handle_t mqtt = nullptr;
std::atomic<bool> have_ip{false}, wifi_connecting{false}, synced{false}, mqtt_online{false};
std::atomic<bool> wifi_associated{false};
std::atomic<unsigned> wifi_reason{0};
char telemetry_topic[100], broker_uri[256];
char config_topic[100], ota_topic[100], reported_topic[100];
char wifi_ssid[33] = WEATHER_WIFI_SSID, wifi_password[64] = WEATHER_WIFI_PASSWORD;
char ntp_server[121] = WEATHER_NTP_SERVER;
struct DeviceSettings { uint32_t version, period_ms; };
DeviceSettings device_settings{0, 5000};
std::atomic<uint32_t> current_config_version{0};
struct RemoteConfig { DeviceSettings settings; char ssid[33], password[64], ntp[121]; bool change_wifi, change_ntp; };
struct OtaRequest { char url[300], token[129], sha256[65]; };
QueueHandle_t config_events = nullptr;
std::atomic<bool> ota_busy{false};
bool ota_pending_verify = false;
std::atomic<bool> wifi_trial{false};
std::atomic<bool> wifi_trial_ip_seen{false};
std::atomic<bool> wifi_trial_mqtt_seen{false};
char old_ssid[33], old_password[64];
char old_ntp[121];
DeviceSettings old_settings{};
int64_t wifi_trial_deadline = 0;
std::atomic<uint32_t> active_config_version{0};
uint32_t failed_config_version = 0;
std::atomic<bool> report_rollback_on_connect{false};
uint64_t boot_id = 0;
uint32_t published = 0;

int64_t utc_ms() {
  timeval t{};
  gettimeofday(&t, nullptr);
  return t.tv_sec >= 1700000000 ? static_cast<int64_t>(t.tv_sec) * 1000 + t.tv_usec / 1000 : 0;
}

bool save_settings() {
  nvs_handle_t store;
  if (nvs_open("remote", NVS_READWRITE, &store) != ESP_OK) return false;
  esp_err_t result = nvs_set_blob(store, "settings", &device_settings, sizeof(device_settings));
  if (result == ESP_OK) result = nvs_set_str(store, "ssid", wifi_ssid);
  if (result == ESP_OK) result = nvs_set_str(store, "pass", wifi_password);
  if (result == ESP_OK) result = nvs_set_str(store, "ntp", ntp_server);
  if (result == ESP_OK) result = nvs_commit(store);
  nvs_close(store);
  if (result != ESP_OK) ESP_LOGE(TAG, "Saving remote settings failed: %s", esp_err_to_name(result));
  return result == ESP_OK;
}

void load_settings() {
  nvs_handle_t store;
  if (nvs_open("remote", NVS_READONLY, &store) != ESP_OK) return;
  size_t size = sizeof(device_settings);
  DeviceSettings saved{};
  if (nvs_get_blob(store, "settings", &saved, &size) == ESP_OK && size == sizeof(saved) &&
      saved.period_ms >= 1000 && saved.period_ms <= 300000) device_settings = saved;
  size = sizeof(wifi_ssid); nvs_get_str(store, "ssid", wifi_ssid, &size);
  size = sizeof(wifi_password); nvs_get_str(store, "pass", wifi_password, &size);
  size = sizeof(ntp_server); nvs_get_str(store, "ntp", ntp_server, &size);
  nvs_get_u32(store, "failed", &failed_config_version);
  nvs_close(store);
}

void report_config(const char* status) {
  if (!mqtt_online || !mqtt) return;
  char body[240];
  snprintf(body, sizeof(body), "{\"version\":%lu,\"status\":\"%s\",\"period_ms\":%lu,\"wifi_connected\":%s}",
           (unsigned long)active_config_version.load(), status, (unsigned long)device_settings.period_ms,
           have_ip ? "true" : "false");
  esp_mqtt_client_enqueue(mqtt, reported_topic, body, 0, 2, 0, true);
}

void configure_wifi(const char* ssid, const char* password) {
  wifi_config_t config{};
  memcpy(config.sta.ssid, ssid, strlen(ssid));
  memcpy(config.sta.password, password, strlen(password));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  esp_wifi_disconnect();
  wifi_connecting = false;
}

void apply_remote(const RemoteConfig& change, int64_t now) {
  if (change.settings.version <= failed_config_version) { report_config("rolled_back"); return; }
  if (change.settings.version < device_settings.version) return;
  if (change.settings.version == device_settings.version) {
    report_config(wifi_trial ? "testing_wifi" : "applied");
    return;
  }
  old_settings = device_settings;
  snprintf(old_ssid, sizeof(old_ssid), "%s", wifi_ssid);
  snprintf(old_password, sizeof(old_password), "%s", wifi_password);
  snprintf(old_ntp, sizeof(old_ntp), "%s", ntp_server);
  device_settings = change.settings;
  current_config_version = device_settings.version;
  active_config_version = device_settings.version;
  if (change.change_ntp) snprintf(ntp_server, sizeof(ntp_server), "%s", change.ntp);
  if (change.change_wifi && (strcmp(change.ssid, wifi_ssid) || strcmp(change.password, wifi_password))) {
    snprintf(wifi_ssid, sizeof(wifi_ssid), "%s", change.ssid);
    snprintf(wifi_password, sizeof(wifi_password), "%s", change.password);
    wifi_trial_ip_seen = false;
    wifi_trial_mqtt_seen = false;
    wifi_trial = true;
    wifi_trial_deadline = now + 120000000;
    report_config("testing_wifi");
    mqtt_online = false;
    have_ip = false;
    configure_wifi(wifi_ssid, wifi_password);
  } else if (save_settings()) report_config("applied");
  else {
    device_settings = old_settings;
    current_config_version = old_settings.version;
    snprintf(ntp_server, sizeof(ntp_server), "%s", old_ntp);
    report_config("failed");
  }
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
    wifi_trial_ip_seen = false;
    wifi_trial_mqtt_seen = false;
    wifi_associated = false;
    wifi_connecting = false;
    auto event = static_cast<wifi_event_sta_disconnected_t*>(arg);
    if (event) wifi_reason = event->reason;
    ESP_LOGW(TAG, "Wi-Fi disconnected reason=%u; retrying", wifi_reason.load());
  }
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    have_ip = true;
    wifi_connecting = false;
    if (wifi_trial) {
      wifi_ap_record_t ap{};
      wifi_config_t target{};
      if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
          esp_wifi_get_config(WIFI_IF_STA, &target) == ESP_OK &&
          strncmp(reinterpret_cast<const char*>(ap.ssid),
                  reinterpret_cast<const char*>(target.sta.ssid),
                  sizeof(target.sta.ssid)) == 0) {
        wifi_trial_ip_seen = true;
      }
    }
    ESP_LOGI(TAG, "Wi-Fi has IP");
  }
}

void time_sync(timeval*) {
  synced = true;
  ESP_LOGI(TAG, "NTP time synchronized");
}

void report_ota(const char* status) {
  if (!mqtt_online || !mqtt) return;
  char body[100];
  snprintf(body, sizeof(body), "{\"version\":%lu,\"ota_status\":\"%s\"}", (unsigned long)active_config_version.load(), status);
  esp_mqtt_client_enqueue(mqtt, reported_topic, body, 0, 2, 0, true);
}

void ota_worker(void* arg) {
  auto job = static_cast<OtaRequest*>(arg);
  report_ota("downloading");
  esp_http_client_config_t http{};
  http.url = job->url;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.timeout_ms = 15000;
  esp_http_client_handle_t client = esp_http_client_init(&http);
  esp_ota_handle_t handle = 0;
  bool started = false, success = false;
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  if (client && target) {
    char authorization[136];
    snprintf(authorization, sizeof(authorization), "Bearer %s", job->token);
    esp_http_client_set_header(client, "Authorization", authorization);
    if (esp_http_client_open(client, 0) == ESP_OK) {
      int length = esp_http_client_fetch_headers(client);
      if (esp_http_client_get_status_code(client) == 200 && length > 0 && length <= (int)target->size &&
          esp_ota_begin(target, length, &handle) == ESP_OK) {
        started = true;
        mbedtls_sha256_context digest;
        mbedtls_sha256_init(&digest);
        mbedtls_sha256_starts(&digest, 0);
        int total = 0;
        char buffer[1024];
        bool okay = true;
        while (total < length) {
          int got = esp_http_client_read(client, buffer, sizeof(buffer));
          if (got <= 0) { okay = false; break; }
          total += got;
          if (total > length || esp_ota_write(handle, buffer, got) != ESP_OK) { okay = false; break; }
          mbedtls_sha256_update(&digest, reinterpret_cast<const unsigned char*>(buffer), got);
        }
        unsigned char hash[32];
        mbedtls_sha256_finish(&digest, hash);
        mbedtls_sha256_free(&digest);
        char hex[65];
        for (int i = 0; i < 32; i++) snprintf(hex + 2*i, 3, "%02x", hash[i]);
        if (okay && total == length && strcmp(hex, job->sha256) == 0) {
          success = esp_ota_end(handle) == ESP_OK && esp_ota_set_boot_partition(target) == ESP_OK;
          started = false;
        }
      }
    }
  }
  if (started) esp_ota_abort(handle);
  if (client) { esp_http_client_close(client); esp_http_client_cleanup(client); }
  free(job);
  if (success) {
    report_ota("restarting");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
  }
  report_ota("failed");
  ota_busy = false;
  vTaskDelete(nullptr);
}

void incoming_mqtt(esp_mqtt_event_handle_t event) {
  if (event->current_data_offset || event->data_len != event->total_data_len || event->data_len > 1024) return;
  auto json = cJSON_ParseWithLength(event->data, event->data_len);
  if (!json) return;
  if (event->topic_len == (int)strlen(config_topic) && !memcmp(event->topic, config_topic, event->topic_len)) {
    RemoteConfig change{};
    auto version = cJSON_GetObjectItemCaseSensitive(json, "version");
    auto period = cJSON_GetObjectItemCaseSensitive(json, "period_ms");
    auto ssid = cJSON_GetObjectItemCaseSensitive(json, "wifi_ssid");
    auto pass = cJSON_GetObjectItemCaseSensitive(json, "wifi_password");
    auto ntp = cJSON_GetObjectItemCaseSensitive(json, "ntp_server");
    if (cJSON_IsNumber(version) && version->valuedouble >= current_config_version.load() &&
        version->valuedouble <= UINT32_MAX && cJSON_IsNumber(period) && period->valuedouble >= 1000 && period->valuedouble <= 300000) {
      change.settings.version = static_cast<uint32_t>(version->valuedouble);
      change.settings.period_ms = static_cast<uint32_t>(period->valuedouble);
      if (cJSON_IsString(ssid) && strlen(ssid->valuestring) >= 1 && strlen(ssid->valuestring) <= 32 &&
          cJSON_IsString(pass) && strlen(pass->valuestring) <= 63) {
        snprintf(change.ssid, sizeof(change.ssid), "%s", ssid->valuestring);
        snprintf(change.password, sizeof(change.password), "%s", pass->valuestring);
        change.change_wifi = true;
      }
      if (cJSON_IsString(ntp) && strlen(ntp->valuestring) >= 1 && strlen(ntp->valuestring) <= 120) {
        snprintf(change.ntp, sizeof(change.ntp), "%s", ntp->valuestring);
        change.change_ntp = true;
      }
      xQueueOverwrite(config_events, &change);
    }
  } else if (event->topic_len == (int)strlen(ota_topic) && !memcmp(event->topic, ota_topic, event->topic_len) && !ota_busy.exchange(true)) {
    auto url = cJSON_GetObjectItemCaseSensitive(json, "url");
    auto token = cJSON_GetObjectItemCaseSensitive(json, "token");
    auto hash = cJSON_GetObjectItemCaseSensitive(json, "sha256");
    if (cJSON_IsString(url) && cJSON_IsString(token) && cJSON_IsString(hash) &&
        strncmp(url->valuestring, "https://", 8) == 0 && strlen(url->valuestring) < 300 &&
        strlen(token->valuestring) <= 128 && strlen(hash->valuestring) == 64) {
      auto job = static_cast<OtaRequest*>(calloc(1, sizeof(OtaRequest)));
      if (job) {
        snprintf(job->url, sizeof(job->url), "%s", url->valuestring);
        snprintf(job->token, sizeof(job->token), "%s", token->valuestring);
        snprintf(job->sha256, sizeof(job->sha256), "%s", hash->valuestring);
        if (xTaskCreate(ota_worker, "ota", 8192, job, 5, nullptr) != pdPASS) { free(job); ota_busy = false; }
      } else ota_busy = false;
    } else ota_busy = false;
  }
  cJSON_Delete(json);
}

void mqtt_event(void*, esp_event_base_t, int32_t id, void* arg) {
  if (id == MQTT_EVENT_CONNECTED) {
    mqtt_online = true;
    if (wifi_trial && wifi_trial_ip_seen && have_ip) wifi_trial_mqtt_seen = true;
    ESP_LOGI(TAG, "EMQX connected");
    if (report_rollback_on_connect.exchange(false)) report_config("rolled_back");
    esp_mqtt_client_subscribe(mqtt, config_topic, 2);
    esp_mqtt_client_subscribe(mqtt, ota_topic, 2);
  } else if (id == MQTT_EVENT_DISCONNECTED) {
    mqtt_online = false;
    wifi_trial_mqtt_seen = false;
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
  } else if (id == MQTT_EVENT_DATA) {
    incoming_mqtt(static_cast<esp_mqtt_event_handle_t>(arg));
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
  size_t ssid_size = strlen(wifi_ssid), password_size = strlen(wifi_password);
  if (!ssid_size || ssid_size > sizeof(config.sta.ssid) || password_size > sizeof(config.sta.password)) {
    ESP_LOGE(TAG, "Invalid Wi-Fi configuration");
    abort();
  }
  memcpy(config.sta.ssid, wifi_ssid, ssid_size);
  memcpy(config.sta.password, wifi_password, password_size);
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

void publish_diagnostic() {
  if (!have_ip || !synced || !mqtt_online || !mqtt) return;
  const int64_t sampled = utc_ms();
  if (!sampled) return;
  wifi_ap_record_t access_point{};
  const bool have_access_point = esp_wifi_sta_get_ap_info(&access_point) == ESP_OK;
  auto json = cJSON_CreateObject();
  if (!json) return;
  char identity[26];
  snprintf(identity, sizeof(identity), "%016llx-%08lx", (unsigned long long)boot_id, (unsigned long)++published);
  cJSON_AddNumberToObject(json, "version", 1);
  cJSON_AddStringToObject(json, "source", "esp32c3");
  cJSON_AddStringToObject(json, "schema", "weathernet.esp.v1");
  cJSON_AddStringToObject(json, "node_id", WEATHER_NODE_ID);
  cJSON_AddStringToObject(json, "id", identity);
  cJSON_AddNumberToObject(json, "sampled_at", static_cast<double>(sampled));
  cJSON_AddNumberToObject(json, "uptime_ms", esp_timer_get_time() / 1000);
  cJSON_AddNumberToObject(json, "lost_count", 0);
  cJSON_AddNumberToObject(json, "config_version", device_settings.version);
  auto data = cJSON_AddObjectToObject(json, "data");
  if (data) {
    // TODO: Read sensors after assigning WEATHER_SENSOR_*_GPIO in device_config.h.
    // Append numeric readings here once the sensor models and wiring are known.
    if (have_access_point) cJSON_AddNumberToObject(data, "wifi_rssi", access_point.rssi);
    cJSON_AddNumberToObject(data, "free_heap", esp_get_free_heap_size());
  }
  char* body = cJSON_PrintUnformatted(json);
  if (body) {
    int packet = esp_mqtt_client_enqueue(mqtt, telemetry_topic, body, 0, 2, 0, true);
    if (packet < 0) ESP_LOGE(TAG, "ESP diagnostic publish failed");
    else ESP_LOGI(TAG, "Queued ESP diagnostic id=%s packet=%d", identity, packet);
    cJSON_free(body);
  }
  cJSON_Delete(json);
}
} // namespace

extern "C" void app_main() {
  // Wi-Fi requires initialized NVS even when credentials use WIFI_STORAGE_RAM.
  ESP_ERROR_CHECK(nvs_flash_init());
  load_settings();
  current_config_version = device_settings.version;
  active_config_version = device_settings.version;
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state;
  if (running && esp_ota_get_state_partition(running, &ota_state) == ESP_OK && ota_state == ESP_OTA_IMG_PENDING_VERIFY)
    ota_pending_verify = true;
  if (strlen(WEATHER_NODE_ID) < 1 || strlen(WEATHER_NODE_ID) > 23) abort();
  for (const char* p = WEATHER_NODE_ID; *p; p++) if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) abort();
  snprintf(telemetry_topic, sizeof(telemetry_topic), "weathernet/v3/nodes/%s/telemetry", WEATHER_NODE_ID);
  snprintf(config_topic, sizeof(config_topic), "weathernet/v3/nodes/%s/config/desired", WEATHER_NODE_ID);
  snprintf(reported_topic, sizeof(reported_topic), "weathernet/v3/nodes/%s/config/reported", WEATHER_NODE_ID);
  snprintf(ota_topic, sizeof(ota_topic), "weathernet/v3/nodes/%s/ota/request", WEATHER_NODE_ID);
  config_events = xQueueCreate(1, sizeof(RemoteConfig));
  if (!config_events) abort();
  bool broker_valid = prepare_uri();
  if (!broker_valid) ESP_LOGE(TAG, "Configure MQTT TLS endpoint and credentials");
  ESP_LOGI(TAG, "ESP diagnostic node=%s", WEATHER_NODE_ID);
  start_wifi();
  // Wi-Fi is active here, providing entropy for per-boot message identities.
  boot_id = ((uint64_t)esp_random() << 32) | esp_random();
  int64_t last_wifi = 0, last_mqtt = 0, last_ntp = 0, last_status = 0;
  bool sntp_started = false;
  unsigned ntp_attempt = 0;
  const char* ntp_servers[] = { ntp_server, "time.google.com" };
  int64_t last_sample = 0;
  RemoteConfig deferred_change{};
  bool have_deferred_change = false;
  int64_t last_save_attempt = 0;
  for (;;) {
    int64_t now = esp_timer_get_time();
    RemoteConfig change;
    if (xQueueReceive(config_events, &change, 0) == pdTRUE) {
      if (wifi_trial && change.settings.version > device_settings.version) {
        deferred_change = change;
        have_deferred_change = true;
      } else {
        apply_remote(change, now);
        if (change.change_ntp) { synced = false; last_ntp = 0; }
      }
    }
    if (wifi_trial && now > wifi_trial_deadline) {
      wifi_trial = false;
      wifi_trial_ip_seen = false;
      wifi_trial_mqtt_seen = false;
      failed_config_version = active_config_version.load();
      nvs_handle_t store;
      if (nvs_open("remote", NVS_READWRITE, &store) == ESP_OK) {
        nvs_set_u32(store, "failed", failed_config_version); nvs_commit(store); nvs_close(store);
      }
      report_rollback_on_connect = true;
      device_settings = old_settings;
      current_config_version = device_settings.version;
      snprintf(wifi_ssid, sizeof(wifi_ssid), "%s", old_ssid);
      snprintf(wifi_password, sizeof(wifi_password), "%s", old_password);
      snprintf(ntp_server, sizeof(ntp_server), "%s", old_ntp);
      mqtt_online = false;
      have_ip = false;
      configure_wifi(wifi_ssid, wifi_password);
    }
    if (wifi_trial && have_ip && mqtt_online && wifi_trial_mqtt_seen &&
        (!last_save_attempt || now - last_save_attempt >= 2000000)) {
      last_save_attempt = now;
      if (save_settings()) {
        wifi_trial = false;
        report_config("applied");
      }
    }
    if (!wifi_trial && mqtt_online && have_deferred_change) {
      have_deferred_change = false;
      apply_remote(deferred_change, now);
      if (deferred_change.change_ntp) { synced = false; last_ntp = 0; }
    }
    if (ota_pending_verify && mqtt_online && now > 30000000) {
      if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ota_pending_verify = false;
        report_ota("applied");
      }
    }
    if (ota_pending_verify && now > 120000000) esp_restart();
    if (mqtt_online && (!last_sample || now - last_sample >= (int64_t)device_settings.period_ms * 1000)) {
      publish_diagnostic();
      last_sample = now;
    }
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
