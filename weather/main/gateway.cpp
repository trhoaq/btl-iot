#include "gateway_config.h"
#include "protocol.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_partition.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_event.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "nvs.h"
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
constexpr char TAG[]="gateway";
constexpr uart_port_t UART=UART_NUM_1;
constexpr gpio_num_t WAKE=static_cast<gpio_num_t>(WEATHER_WAKE_GPIO);
const esp_partition_t* storage=nullptr;
class PartitionFlash final:public Flash {
 public:
 bool read(uint32_t a,void*p,size_t n)override{return esp_partition_read(storage,a,p,n)==ESP_OK;}
 bool write(uint32_t a,const void*p,size_t n)override{return esp_partition_write(storage,a,p,n)==ESP_OK;}
 bool erase(uint32_t a)override{return esp_partition_erase_range(storage,a,SECTOR)==ESP_OK;}
} flash;
Ring ring(flash);
Parser parser;
QueueHandle_t uart_events=nullptr, mqtt_events=nullptr, config_queue=nullptr;
nvs_handle_t nvs=0;
Settings desired{0,30000,0}, applied{0,30000,0};
bool have_applied=false, edge_drained=false, mqtt_online=false, subscribed=false;
bool report_dirty=false, network_started=false, sntp_started=false, wifi_started=false;
std::atomic<bool> have_ip{false}, wifi_connecting{false}, synced{false};
esp_mqtt_client_handle_t mqtt=nullptr;
char desired_topic[100], telemetry_topic[100], reported_topic[100], broker_uri[256];
int inflight=-1, report_mid=-1;
uint32_t inflight_slot=0, sent_this_wake=0, received_this_wake=0;
int64_t last_rx=0, last_config=0, last_activity=0;
enum EventKind { CONNECTED, DISCONNECTED, PUBLISHED, SUBSCRIBED, DELETED };
struct NetworkEvent { EventKind kind; int id; };

int64_t utc_ms(){
 timeval t{};gettimeofday(&t,nullptr);
 return t.tv_sec>=1700000000?static_cast<int64_t>(t.tv_sec)*1000+t.tv_usec/1000:0;
}
bool save_settings(const char* key,const Settings& settings){
 Settings value=settings;value.utc_ms=0;
 esp_err_t err=nvs_set_blob(nvs,key,&value,sizeof(value));
 if(err==ESP_OK)err=nvs_commit(nvs);
 if(err!=ESP_OK)ESP_LOGE(TAG,"NVS %s failed: %s",key,esp_err_to_name(err));
 return err==ESP_OK;
}
bool load_settings(const char* key,Settings& value){
 size_t size=sizeof(value);Settings read{};
 if(nvs_get_blob(nvs,key,&read,&size)!=ESP_OK||size!=sizeof(read)||read.period_ms<30000||read.period_ms>300000)return false;
 read.utc_ms=0;value=read;return true;
}
void send_frame(Type type,const void* data=nullptr,size_t size=0){
 Header header{0x4e57,static_cast<uint8_t>(type),static_cast<uint16_t>(size),crc32(data,size)};
 uart_write_bytes(UART,&header,sizeof(header));if(size)uart_write_bytes(UART,data,size);
}
void send_settings(){
 Settings message=desired;message.utc_ms=utc_ms();
 send_frame(CONFIG,&message,sizeof(message));last_config=esp_timer_get_time();
}
bool valid_record(const Record& record){
 if(record.version!=1||!memchr(record.node,0,sizeof(record.node))||strcmp(record.node,WEATHER_NODE_ID)||record.sampled_ms<0||(record.valid&~0x7fu))return false;
 for(unsigned i=0;i<7;i++)if((record.valid&(1u<<i))&&!std::isfinite(record.values[i]))return false;
 return true;
}
void handle_uart(){
 uart_event_t event;
 while(xQueueReceive(uart_events,&event,0)==pdTRUE){
  if(event.type==UART_FIFO_OVF||event.type==UART_BUFFER_FULL){
   uart_flush_input(UART);parser.reset();ESP_LOGW(TAG,"UART overflow; MCU will retry");
  }else if(event.type==UART_PARITY_ERR||event.type==UART_FRAME_ERR)parser.reset();
 }
 if(last_rx&&esp_timer_get_time()-last_rx>250000)parser.reset();
 uint8_t bytes[128];int length;
 while((length=uart_read_bytes(UART,bytes,sizeof(bytes),0))>0){
  last_rx=esp_timer_get_time();
   for(int i=0;i<length;i++){
    if(!parser.feed(bytes[i]))continue;
    last_activity=esp_timer_get_time();
    ESP_LOGD(TAG,"UART RX frame type=%u length=%u crc=0x%08lx",(unsigned)parser.header.type,(unsigned)parser.header.length,(unsigned long)parser.header.crc);
    if(parser.header.type==DATA&&parser.header.length==sizeof(Record)){
     Record record;memcpy(&record,parser.payload,sizeof(record));edge_drained=false;
     ESP_LOGI(TAG,"UART DATA node=%s seq=%lu boot=%016llx sampled=%lld valid=0x%02x temp=%.2f hum=%.2f lux=%.2f dust=%.2f volt=%.2f curr=%.2f power=%.2f",record.node,(unsigned long)record.seq,(unsigned long long)record.boot,(long long)record.sampled_ms,(unsigned)record.valid,record.values[0],record.values[1],record.values[2],record.values[3],record.values[4],record.values[5],record.values[6]);
     if(!valid_record(record)){ESP_LOGW(TAG,"Rejected invalid UART record or node ID");send_frame(wn::BUSY);continue;}
     if(ring.append(record)){
     // ACK only after the commit marker and full read-back verification.
     send_frame(ACK,&record,sizeof(record));received_this_wake++;
     ESP_LOGI(TAG,"UART durable seq=%lu pending=%lu",(unsigned long)record.seq,(unsigned long)ring.count());
    }else{send_frame(wn::BUSY);ESP_LOGW(TAG,"Ring full/fault; MCU retains record");}
   }else if(parser.header.type==CONFIG_RESULT&&parser.header.length==sizeof(Settings)){
    Settings result;memcpy(&result,parser.payload,sizeof(result));
    ESP_LOGI(TAG,"UART CONFIG_RESULT v%lu period=%lu ms",(unsigned long)result.version,(unsigned long)result.period_ms);
    if(result.version==desired.version&&result.period_ms==desired.period_ms&&
       (!have_applied||applied.version!=result.version||applied.period_ms!=result.period_ms)){
     if(save_settings("applied",result)){applied=result;applied.utc_ms=0;have_applied=true;report_dirty=true;}
    }
   }else if(parser.header.type==DRAINED&&parser.header.length==0){ESP_LOGI(TAG,"UART DRAINED: MCU queue empty");edge_drained=true;}
  }
 }
}
void wifi_event(void*,esp_event_base_t base,int32_t id,void*){
 if(base==WIFI_EVENT&&id==WIFI_EVENT_STA_START)wifi_connecting=false;
 if(base==WIFI_EVENT&&id==WIFI_EVENT_STA_DISCONNECTED){have_ip=false;wifi_connecting=false;}
 if(base==IP_EVENT&&id==IP_EVENT_STA_GOT_IP){have_ip=true;wifi_connecting=false;ESP_LOGI(TAG,"Wi-Fi has IP");}
}
void time_sync(timeval*){synced=true;ESP_LOGI(TAG,"NTP time synchronized");}
void network_event(void*,esp_event_base_t,int32_t id,void* arg){
 auto event=static_cast<esp_mqtt_event_handle_t>(arg);
 NetworkEvent message{};bool emit=true;
 switch(id){
  case MQTT_EVENT_CONNECTED:message={CONNECTED,0};break;
  case MQTT_EVENT_DISCONNECTED:message={DISCONNECTED,0};break;
  case MQTT_EVENT_PUBLISHED:message={PUBLISHED,event->msg_id};break;
  case MQTT_EVENT_SUBSCRIBED:message={SUBSCRIBED,event->msg_id};break;
  case MQTT_EVENT_DELETED:message={DELETED,event->msg_id};break;
  case MQTT_EVENT_ERROR:ESP_LOGW(TAG,"MQTT transport/auth error; flash retained");emit=false;break;
  case MQTT_EVENT_DATA:{
   static char data[512];static int expected=0,used=0;
   if(event->current_data_offset==0){
    used=expected=0;
    if(event->topic_len==(int)strlen(desired_topic)&&!memcmp(event->topic,desired_topic,event->topic_len)&&event->total_data_len>0&&event->total_data_len<(int)sizeof(data))expected=event->total_data_len;
   }
   if(!expected||event->current_data_offset!=used||event->data_len<=0||used+event->data_len>expected){expected=used=0;return;}
   memcpy(data+used,event->data,event->data_len);used+=event->data_len;
   if(used==expected){
    data[used]=0;auto json=cJSON_ParseWithLength(data,used+1);
    if(json){
     auto version=cJSON_GetObjectItemCaseSensitive(json,"version");auto period=cJSON_GetObjectItemCaseSensitive(json,"period_ms");
     if(cJSON_IsNumber(version)&&cJSON_IsNumber(period)&&std::isfinite(version->valuedouble)&&std::isfinite(period->valuedouble)&&
        version->valuedouble>=1&&version->valuedouble<=UINT32_MAX&&floor(version->valuedouble)==version->valuedouble&&
        period->valuedouble>=30000&&period->valuedouble<=300000&&floor(period->valuedouble)==period->valuedouble){
      Settings settings{static_cast<uint32_t>(version->valuedouble),static_cast<uint32_t>(period->valuedouble),0};xQueueOverwrite(config_queue,&settings);
     }
     cJSON_Delete(json);
    }
    expected=used=0;
   }
   return;
  }
  default:emit=false;break;
 }
 if(emit&&xQueueSend(mqtt_events,&message,0)!=pdTRUE)ESP_LOGE(TAG,"MQTT event queue full; flash retained");
}
bool prepare_uri(){
 const char* source=WEATHER_MQTT_URI;if(!source[0])return false;
 int length=strstr(source,"://")?snprintf(broker_uri,sizeof(broker_uri),"%s",source):snprintf(broker_uri,sizeof(broker_uri),"mqtts://%s",source);
 if(length<0||length>=(int)sizeof(broker_uri)||strncmp(broker_uri,"mqtts://",8)||strchr(broker_uri,'@'))return false;
 return WEATHER_MQTT_USERNAME[0]&&WEATHER_MQTT_PASSWORD[0];
}
void start_wifi(){
 ESP_ERROR_CHECK(esp_netif_init());ESP_ERROR_CHECK(esp_event_loop_create_default());
 if(!esp_netif_create_default_wifi_sta())abort();
 wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();ESP_ERROR_CHECK(esp_wifi_init(&init));
 ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,nullptr));
 ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,wifi_event,nullptr));
 wifi_config_t config{};size_t ssid_size=strlen(WEATHER_WIFI_SSID),password_size=strlen(WEATHER_WIFI_PASSWORD);
 if(!ssid_size||ssid_size>sizeof(config.sta.ssid)||password_size>sizeof(config.sta.password)){
  ESP_LOGE(TAG,"Invalid Wi-Fi configuration; UART storage available");return;
 }
 memcpy(config.sta.ssid,WEATHER_WIFI_SSID,ssid_size);memcpy(config.sta.password,WEATHER_WIFI_PASSWORD,password_size);
 ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
 ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&config));ESP_ERROR_CHECK(esp_wifi_start());wifi_started=true;
}
void start_mqtt(){
 esp_mqtt_client_config_t config{};config.broker.address.uri=broker_uri;
 config.broker.verification.crt_bundle_attach=esp_crt_bundle_attach;
 config.credentials.username=WEATHER_MQTT_USERNAME;config.credentials.authentication.password=WEATHER_MQTT_PASSWORD;
 config.credentials.client_id=WEATHER_NODE_ID;
 // MQTT RAM state resets on deep sleep. Stable application IDs deduplicate retries.
 config.session.disable_clean_session=false;config.session.keepalive=30;
 config.network.timeout_ms=3000;config.network.reconnect_timeout_ms=2000;config.buffer.size=1024;config.buffer.out_size=1024;
 mqtt=esp_mqtt_client_init(&config);if(!mqtt)return;
 ESP_ERROR_CHECK(esp_mqtt_client_register_event(mqtt,MQTT_EVENT_ANY,network_event,nullptr));
 if(esp_mqtt_client_start(mqtt)==ESP_OK)network_started=true;
 else{esp_mqtt_client_destroy(mqtt);mqtt=nullptr;}
}
void process_network(){
 NetworkEvent event;
 while(xQueueReceive(mqtt_events,&event,0)==pdTRUE){
  switch(event.kind){
   case CONNECTED:mqtt_online=true;subscribed=false;report_dirty=have_applied;
    esp_mqtt_client_subscribe(mqtt,desired_topic,2);ESP_LOGI(TAG,"EMQX connected");break;
   case DISCONNECTED:mqtt_online=false;subscribed=false;break;
   case SUBSCRIBED:subscribed=true;break;
   case PUBLISHED:
    if(event.id==inflight){
     if(ring.ack(inflight_slot)){sent_this_wake++;inflight=-1;last_activity=esp_timer_get_time();}
     else ESP_LOGE(TAG,"Local ACK write failed; record kept for safe retry");
    }
    if(event.id==report_mid)report_mid=-1;
    break;
   case DELETED:if(event.id==inflight)inflight=-1;if(event.id==report_mid){report_mid=-1;report_dirty=true;}break;
  }
 }
 Settings settings;
 if(xQueueReceive(config_queue,&settings,0)==pdTRUE){
  if(settings.version>desired.version&&save_settings("desired",settings)){
   desired=settings;edge_drained=false;last_config=0;ESP_LOGI(TAG,"Saved desired config v%lu",(unsigned long)desired.version);
  }else if(settings.version==desired.version&&settings.period_ms!=desired.period_ms)ESP_LOGW(TAG,"Rejected conflicting config version");
 }
}
void publish_pending(){
 if(!mqtt_online)return;
 if(have_applied&&report_dirty&&report_mid<0){
  char body[120];snprintf(body,sizeof(body),"{\"version\":%lu,\"period_ms\":%lu,\"status\":\"applied\"}",(unsigned long)applied.version,(unsigned long)applied.period_ms);
  report_mid=esp_mqtt_client_enqueue(mqtt,reported_topic,body,0,2,1,true);if(report_mid>=0)report_dirty=false;
 }
 if(inflight>=0)return;
 Record record{};uint32_t slot;if(!ring.peek(record,slot))return;
 auto json=cJSON_CreateObject();if(!json)return;
 char identity[26];snprintf(identity,sizeof(identity),"%016llx-%08lx",(unsigned long long)record.boot,(unsigned long)record.seq);
 cJSON_AddNumberToObject(json,"version",1);cJSON_AddStringToObject(json,"node_id",record.node);cJSON_AddStringToObject(json,"id",identity);
 if(record.sampled_ms)cJSON_AddNumberToObject(json,"sampled_at",static_cast<double>(record.sampled_ms));else cJSON_AddNullToObject(json,"sampled_at");
 cJSON_AddNumberToObject(json,"uptime_ms",record.uptime_ms);cJSON_AddNumberToObject(json,"lost_count",record.lost);
 auto data=cJSON_AddObjectToObject(json,"data");if(!data){cJSON_Delete(json);return;}
 const char* keys[]={"temperature","humidity","illuminance","dust_density","voltage","current","power"};
 for(unsigned i=0;i<7;i++){
  if(record.valid&(1u<<i))cJSON_AddNumberToObject(data,keys[i],record.values[i]);else cJSON_AddNullToObject(data,keys[i]);
 }
 char* body=cJSON_PrintUnformatted(json);
 if(body){int id=esp_mqtt_client_enqueue(mqtt,telemetry_topic,body,0,2,0,true);if(id>=0){inflight=id;inflight_slot=slot;}cJSON_free(body);}
 cJSON_Delete(json);
}
[[noreturn]] void sleep_now(){
 send_frame(SLEEP);uart_wait_tx_done(UART,pdMS_TO_TICKS(300));
 if(mqtt){esp_mqtt_client_stop(mqtt);esp_mqtt_client_destroy(mqtt);}
 if(sntp_started)esp_netif_sntp_deinit();
 if(wifi_started)esp_wifi_stop();
 int64_t deadline=esp_timer_get_time()+500000;
 while(gpio_get_level(WAKE)&&esp_timer_get_time()<deadline)vTaskDelay(pdMS_TO_TICKS(10));
 ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(WEATHER_SLEEP_MS)*1000));
 if(!gpio_get_level(WAKE))ESP_ERROR_CHECK(esp_deep_sleep_enable_gpio_wakeup(1ULL<<WEATHER_WAKE_GPIO,ESP_GPIO_WAKEUP_GPIO_HIGH));
 else ESP_LOGW(TAG,"Wake line HIGH; using timer to avoid reboot loop");
 ESP_LOGI(TAG,"Sleep pending=%lu UART=%lu published=%lu",(unsigned long)ring.count(),(unsigned long)received_this_wake,(unsigned long)sent_this_wake);
 nvs_close(nvs);esp_deep_sleep_start();
}
} // namespace

extern "C" void app_main(){
 // Do not automatically erase NVS or queued measurements on a storage error.
 ESP_ERROR_CHECK(nvs_flash_init());ESP_ERROR_CHECK(nvs_open("gateway",NVS_READWRITE,&nvs));
 load_settings("desired",desired);have_applied=load_settings("applied",applied);
 if(have_applied&&applied.version>desired.version)desired=applied;
 if(strlen(WEATHER_NODE_ID)<1||strlen(WEATHER_NODE_ID)>23)abort();
 for(const char*p=WEATHER_NODE_ID;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_'||*p=='-'||*p=='.'))abort();
 snprintf(desired_topic,sizeof(desired_topic),"weathernet/v3/nodes/%s/config/desired",WEATHER_NODE_ID);
 snprintf(reported_topic,sizeof(reported_topic),"weathernet/v3/nodes/%s/config/reported",WEATHER_NODE_ID);
 snprintf(telemetry_topic,sizeof(telemetry_topic),"weathernet/v3/nodes/%s/telemetry",WEATHER_NODE_ID);
 mqtt_events=xQueueCreate(16,sizeof(NetworkEvent));config_queue=xQueueCreate(1,sizeof(Settings));if(!mqtt_events||!config_queue)abort();
 uart_config_t uart{};uart.baud_rate=WEATHER_UART_BAUD;uart.data_bits=UART_DATA_8_BITS;uart.parity=UART_PARITY_DISABLE;
 uart.stop_bits=UART_STOP_BITS_1;uart.source_clk=UART_SCLK_DEFAULT;uart.flow_ctrl=UART_HW_FLOWCTRL_DISABLE;
 ESP_ERROR_CHECK(uart_param_config(UART,&uart));ESP_ERROR_CHECK(uart_set_pin(UART,WEATHER_UART_TX,WEATHER_UART_RX,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE));
 ESP_ERROR_CHECK(uart_driver_install(UART,4096,0,16,&uart_events,0));
 ESP_ERROR_CHECK(gpio_set_direction(WAKE,GPIO_MODE_INPUT));ESP_ERROR_CHECK(gpio_set_pull_mode(WAKE,GPIO_PULLDOWN_ONLY));
 storage=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,static_cast<esp_partition_subtype_t>(0x40),"weather_ring");
 if(!storage||storage->size<FLASH_BYTES){ESP_LOGE(TAG,"Missing 2 MiB weather_ring partition; requires supplied table and 4 MiB flash");send_frame(wn::BUSY);sleep_now();}
 if(!ring.begin()){ESP_LOGE(TAG,"Ring recovery failed; preserving flash and refusing ACK");send_frame(wn::BUSY);sleep_now();}
 ESP_LOGI(TAG,"Node=%s wake=%d pending=%lu",WEATHER_NODE_ID,(int)esp_sleep_get_wakeup_cause(),(unsigned long)ring.count());
 bool cold=!utc_ms(),broker_valid=prepare_uri();if(!broker_valid)ESP_LOGE(TAG,"Configure MQTT TLS endpoint and credentials");
 int64_t start=esp_timer_get_time(),deadline=WEATHER_DEEP_SLEEP?start+static_cast<int64_t>(cold?WEATHER_COLD_AWAKE_MS:WEATHER_AWAKE_MS)*1000:INT64_MAX;
 last_activity=start;send_frame(READY);send_settings();start_wifi();
 int64_t last_ready=start,last_wifi=0,last_mqtt=0;
 while(esp_timer_get_time()<deadline){
  int64_t now=esp_timer_get_time();handle_uart();process_network();
  if(wifi_started&&!have_ip&&!wifi_connecting&&now-last_wifi>3000000){wifi_connecting=esp_wifi_connect()==ESP_OK;last_wifi=now;}
  if(have_ip&&!sntp_started){
   esp_sntp_config_t ntp=ESP_NETIF_SNTP_DEFAULT_CONFIG(WEATHER_NTP_SERVER);ntp.sync_cb=time_sync;
   if(esp_netif_sntp_init(&ntp)==ESP_OK)sntp_started=true;
  }
  if(have_ip&&utc_ms()&&broker_valid&&!network_started&&now-last_mqtt>2000000){start_mqtt();last_mqtt=now;}
  if(now-last_ready>1000000){send_frame(READY);last_ready=now;}
  if(now-last_config>2000000)send_settings();
  publish_pending();
  bool config_done=have_applied&&applied.version==desired.version&&applied.period_ms==desired.period_ms;
   if(WEATHER_DEEP_SLEEP&&now-start>5000000&&mqtt_online&&subscribed&&synced&&edge_drained&&config_done&&ring.count()==0&&inflight<0&&report_mid<0&&!report_dirty&&now-last_activity>1000000)break;
  if(!ring.healthy()){send_frame(wn::BUSY);break;}
  vTaskDelay(pdMS_TO_TICKS(10));
 }
 if(WEATHER_DEEP_SLEEP)sleep_now();
 ESP_LOGW(TAG,"Deep sleep disabled; staying awake for debugging");
 for(;;){handle_uart();process_network();publish_pending();vTaskDelay(pdMS_TO_TICKS(10));}
}
