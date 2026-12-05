#include <Wire.h>
#include <BH1750.h>
#include <DHT.h>
#include <Adafruit_INA219.h>
#include <SoftwareSerial.h>
#include <EEPROM.h>
#include "src/weather_protocol.h"

using namespace wn;
SoftwareSerial nodeSerial(3, 2); // RX D2 <- ESP TX7; TX D3 -> level shifter -> ESP RX8
BH1750 lightMeter;
Adafruit_INA219 ina219;
DHT dht(4, DHT22);
const uint8_t WAKE_PIN=6, LED_POWER=5, MEASURE_PIN=A1;
const char NODE_ID[]="edge_001"; // Must match WEATHER_NODE_ID on ESP.
const uint8_t RAM_SLOTS=8;
const uint32_t DEFAULT_PERIOD=10000;
const float CLEAN_AIR_VOLTAGE=0.6f;
bool bhReady=false, inaReady=false, storageReady=false;

// EEPROM is only for boot identity and settings, not a high-rate measurement log.
struct __attribute__((packed)) Journal {
 uint32_t generation;
 uint64_t boot;
 uint32_t configVersion, period;
 uint32_t crc;
 uint8_t committed;
};
const uint8_t JOURNAL_SLOTS=16;
Journal metadata{};
uint8_t journalSlot=0;
bool validJournal(const Journal& j);
void sendFrame(Type type,const void* payload,size_t size);
bool validJournal(const Journal& j){
 return j.committed==0xa5&&j.period>=30000&&j.period<=300000&&j.crc==crc32(&j,offsetof(Journal,crc));
}
bool saveJournal(){
 Journal next=metadata;next.generation++;next.committed=0;
 next.crc=crc32(&next,offsetof(Journal,crc));
 uint8_t slot=(journalSlot+1)%JOURNAL_SLOTS;int address=slot*sizeof(Journal);
 EEPROM.update(address+offsetof(Journal,committed),0);
 EEPROM.put(address,next);EEPROM.update(address+offsetof(Journal,committed),0xa5);
 Journal check;EEPROM.get(address,check);
 if(!validJournal(check)||check.generation!=next.generation)return false;
 metadata=check;journalSlot=slot;return true;
}
bool beginJournal(){
 bool found=false;Journal entry;
 for(uint8_t i=0;i<JOURNAL_SLOTS;i++){
  EEPROM.get(i*sizeof(Journal),entry);
  if(validJournal(entry)&&(!found||entry.generation>metadata.generation)){metadata=entry;journalSlot=i;found=true;}
 }
 if(!found){metadata={};metadata.period=DEFAULT_PERIOD;}
 if(metadata.boot==UINT64_MAX||metadata.generation==UINT32_MAX)return false;
 metadata.boot++;
 return saveJournal();
}

Record records[RAM_SLOTS];
uint8_t head=0,count=0;
Parser parser;
Settings queued{};
bool haveConfig=false,replyDue=true,awake=false,waiting=false,headAttempted=false;
bool clockValid=false,drainedSent=false;
uint32_t seq=0,lost=0,lastSample=0,windowStart=0,lastSend=0,lastWake=0,wakeStarted=0,lastByte=0;
uint32_t clockTick=0;
int64_t clockUtc=0;
float sums[7]={};uint16_t counts[7]={};

void sendFrame(Type type,const void* payload=nullptr,size_t size=0){
 Header header{0x4e57,(uint8_t)type,(uint16_t)size,crc32(payload,size)};
 nodeSerial.write((const uint8_t*)&header,sizeof(header));
 if(size)nodeSerial.write((const uint8_t*)payload,size);
}
void wakeEsp(uint32_t now){
 digitalWrite(WAKE_PIN,HIGH);lastWake=now;wakeStarted=now;drainedSent=false;
}
void readSensors(){
 float values[7];
 values[0]=dht.readTemperature();values[1]=dht.readHumidity();
 values[2]=bhReady?lightMeter.readLightLevel():NAN;if(values[2]<0)values[2]=NAN;
 digitalWrite(LED_POWER,LOW);delayMicroseconds(280);
 int raw=analogRead(MEASURE_PIN);delayMicroseconds(40);digitalWrite(LED_POWER,HIGH);delayMicroseconds(9680);
 values[3]=max(0.0f,170.0f*(raw*(5.0f/1024.0f)-CLEAN_AIR_VOLTAGE));
 if(inaReady){
  values[4]=ina219.getBusVoltage_V()+ina219.getShuntVoltage_mV()/1000.0f;
  values[5]=ina219.getCurrent_mA()/1000.0f; // Backend uses A, not mA.
  values[6]=ina219.getPower_mW()/1000.0f;   // Backend uses W, not mW.
 }else values[4]=values[5]=values[6]=NAN;
 for(uint8_t i=0;i<7;i++)if(!isnan(values[i])&&!isinf(values[i])){sums[i]+=values[i];counts[i]++;}
}
void finishWindow(uint32_t now){
 if(count<RAM_SLOTS){
  Record& record=records[(head+count)%RAM_SLOTS];memset(&record,0,sizeof(record));
  record.version=1;strncpy(record.node,NODE_ID,sizeof(record.node)-1);record.boot=metadata.boot;
  record.seq=++seq;record.uptime_ms=now;record.sampled_ms=clockValid?clockUtc:0;record.lost=lost;
  for(uint8_t i=0;i<7;i++)if(counts[i]){record.valid|=1u<<i;record.values[i]=sums[i]/counts[i];}
  count++;drainedSent=false;
 }else{seq++;lost++;Serial.println(F("RAM ring full; newest window dropped"));}
 memset(sums,0,sizeof(sums));memset(counts,0,sizeof(counts));windowStart=now;
 if(haveConfig){
  Journal previous=metadata;metadata.configVersion=queued.version;metadata.period=queued.period_ms;
  if(saveJournal()){haveConfig=false;replyDue=true;}
  else{metadata=previous;Serial.println(F("EEPROM config failed; retrying at next boundary"));}
 }
 if(!awake)wakeEsp(now);
}
void applyClock(int64_t utc,uint32_t now){
 if(utc<1700000000000LL)return;
 // Approximate serial transfer time for the CONFIG frame at 9600 8N1.
 clockUtc=utc+(sizeof(Header)+sizeof(Settings))*10000UL/9600;clockTick=now;clockValid=true;
 for(uint8_t i=0;i<count;i++){
  Record& record=records[(head+i)%RAM_SLOTS];
  // Never mutate a record after its first DATA attempt: ACK may have been lost.
  if(!record.sampled_ms&&!(i==0&&headAttempted))record.sampled_ms=clockUtc-(uint32_t)(now-record.uptime_ms);
 }
}
void receiveFrames(uint32_t now){
 if(lastByte&&now-lastByte>250)parser.reset();
 while(nodeSerial.available()){
  lastByte=now;if(!parser.feed((uint8_t)nodeSerial.read()))continue;
  Serial.print(F("frame=")); Serial.println(parser.header.type);
  if(parser.header.type==READY&&parser.header.length==0){
   if(!awake){awake=true;wakeStarted=now;replyDue=true;drainedSent=false;}
  }else if(parser.header.type==ACK&&waiting&&count&&parser.header.length==sizeof(Record)){
   Record ack;memcpy(&ack,parser.payload,sizeof(ack));
   if(!memcmp(&ack,&records[head],sizeof(ack))){head=(head+1)%RAM_SLOTS;count--;waiting=false;headAttempted=false;lastSend=now-1000;}
  }else if(parser.header.type==BUSY){waiting=false;lastSend=now;}
  else if(parser.header.type==SLEEP){awake=false;waiting=false;digitalWrite(WAKE_PIN,LOW);lastWake=now;}
  else if(parser.header.type==CONFIG&&parser.header.length==sizeof(Settings)){
   Settings settings;memcpy(&settings,parser.payload,sizeof(settings));applyClock(settings.utc_ms,now);
   if(settings.period_ms<30000||settings.period_ms>300000)continue;
   if(settings.version>metadata.configVersion&&(!haveConfig||settings.version>=queued.version)){queued=settings;haveConfig=true;}
   if(settings.version==metadata.configVersion&&settings.period_ms==metadata.period)replyDue=true;
  }
 }
}
void setup(){
 Serial.begin(9600);nodeSerial.begin(9600);Wire.begin();
 #if defined(WIRE_HAS_TIMEOUT)
 Wire.setWireTimeout(25000,true);
 #endif
 pinMode(WAKE_PIN,OUTPUT);digitalWrite(WAKE_PIN,LOW);
 pinMode(LED_POWER,OUTPUT);digitalWrite(LED_POWER,HIGH);pinMode(MEASURE_PIN,INPUT);
 bhReady=lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);inaReady=ina219.begin();dht.begin();
 storageReady=beginJournal();clockTick=millis();windowStart=lastSample=clockTick;
 if(!storageReady){Serial.println(F("EEPROM identity failure; stopped to prevent duplicate IDs"));return;}
 Serial.println(F("Nano edge_001: 30s aggregation, UART CRC/ACK, 8-record RAM ring"));wakeEsp(millis());
}
void loop(){
  Serial.println(millis());
 if(!storageReady)return;
 uint32_t now=millis();if(clockValid)clockUtc+=(uint32_t)(now-clockTick);clockTick=now;
 receiveFrames(now);
 if(now-lastSample>=2000&&!waiting){lastSample=now;readSensors();}
 if(now-windowStart>=metadata.period)finishWindow(now);
 if(!awake&&now-lastWake>=30000&&(count||replyDue||!clockValid))wakeEsp(now);
 if(awake&&replyDue){Settings settings{metadata.configVersion,metadata.period,clockValid?clockUtc:0};sendFrame(CONFIG_RESULT,&settings,sizeof(settings));replyDue=false;}
 if(awake&&count&&(!waiting||now-lastSend>=1000)){
  // Give cold-boot NTP a chance before persisting an unknown timestamp.
  if(records[head].sampled_ms||now-wakeStarted>=40000||headAttempted){
   sendFrame(DATA,&records[head],sizeof(Record));waiting=true;headAttempted=true;lastSend=now;
  }
 }
 if(awake&&!count&&!drainedSent){sendFrame(DRAINED);drainedSent=true;}
 // A crashed ESP must not leave the edge permanently in the awake state.
 if(awake&&now-lastByte>60000){awake=false;waiting=false;digitalWrite(WAKE_PIN,LOW);lastWake=now;}
}
