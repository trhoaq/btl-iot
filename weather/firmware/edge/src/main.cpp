#include <Arduino.h>
#include <SPI.h>
#include "protocol.h"
using namespace wn;
#ifdef WN_STM32
#define LINK Serial1
const int CS=PA4, WAKE=PB0;
const char NODE[]="stm32_001";
#else
#define LINK Serial
const int CS=10, WAKE=4;
const char NODE[]="nano_001";
#endif
class Nor:public Flash {
 void select(){SPI.beginTransaction(SPISettings(4000000,MSBFIRST,SPI_MODE0));digitalWrite(CS,LOW);}void done(){digitalWrite(CS,HIGH);SPI.endTransaction();}
 void address(uint32_t a){SPI.transfer(a>>16);SPI.transfer(a>>8);SPI.transfer(a);}
 bool ready(){uint32_t t=millis();uint8_t s;do{select();SPI.transfer(5);s=SPI.transfer(0);done();if(millis()-t>3000)return false;}while(s&1);return true;}
 void enable(){select();SPI.transfer(6);done();}
 public:
 bool read(uint32_t a,void*p,size_t n)override{if(!ready())return false;select();SPI.transfer(3);address(a);uint8_t*b=(uint8_t*)p;while(n--)*b++=SPI.transfer(0);done();return true;}
 bool write(uint32_t a,const void*p,size_t n)override{const uint8_t*b=(const uint8_t*)p;while(n){if(!ready())return false;size_t k=min(n,(size_t)(256-a%256));enable();select();SPI.transfer(2);address(a);for(size_t i=0;i<k;i++)SPI.transfer(*b++);done();a+=k;n-=k;}return ready();}
 bool erase(uint32_t a)override{if(!ready())return false;enable();select();SPI.transfer(0x20);address(a);done();return ready();}
} flash;
Ring ring(flash);Parser parser;Record pending{};uint32_t slot=0,seq=0,lost=0,period=30000,lastSample=0,lastSend=0,lastWake=0;uint64_t boot=0;bool waiting=false,awake=false,readyStorage=false;int64_t utcBase=0;uint32_t clockBase=0;uint32_t configVersion=0;Settings queued{};bool haveConfig=false;float sums[7]={};uint16_t counts[7]={};uint32_t lastAcquisition=0;
void send(Type type,const void*p=nullptr,size_t n=0){Header h{0x4e57,(uint8_t)type,(uint16_t)n,crc32(p,n)};LINK.write((uint8_t*)&h,sizeof(h));if(n)LINK.write((const uint8_t*)p,n);}
// Replace this adapter with the actual sensor drivers. No fabricated readings.
void sampleSensors(float* values,uint16_t& valid){for(int i=0;i<7;i++)values[i]=0;valid=0;}
void setup(){pinMode(CS,OUTPUT);digitalWrite(CS,HIGH);pinMode(WAKE,OUTPUT);digitalWrite(WAKE,LOW);SPI.begin();LINK.begin(9600);readyStorage=ring.begin();boot=ring.generation()+1;lastWake=millis()-30000;}
void loop(){uint32_t now=millis();if(!readyStorage)return;
 if(now-lastAcquisition>=5000){lastAcquisition=now;float v[7];uint16_t valid;sampleSensors(v,valid);for(int i=0;i<7;i++)if(valid&(1<<i)){sums[i]+=v[i];counts[i]++;}}
 if(now-lastSample>=period){lastSample=now;Record r{};r.version=1;strncpy(r.node,NODE,sizeof(r.node)-1);r.boot=boot;r.seq=++seq;r.uptime_ms=now;r.sampled_ms=utcBase?utcBase+(uint32_t)(now-clockBase):0;r.lost=lost;for(int i=0;i<7;i++){if(counts[i]){r.values[i]=sums[i]/counts[i];r.valid|=1<<i;}sums[i]=0;counts[i]=0;}if(!ring.append(r))lost++;if(haveConfig){period=queued.period_ms;configVersion=queued.version;send(CONFIG_RESULT,&queued,sizeof(queued));haveConfig=false;}}
 while(LINK.available()){if(!parser.feed(LINK.read()))continue;
 if(parser.header.type==READY){awake=true;lastSend=now-2000;}
 if(parser.header.type==ACK&&waiting&&parser.header.length==sizeof(Record)){Record a;memcpy(&a,parser.payload,sizeof(a));if(same(a,pending)){if(ring.ack(slot))waiting=false;}}
 if(parser.header.type==BUSY){awake=false;waiting=false;}
 if(parser.header.type==SLEEP){awake=false;waiting=false;digitalWrite(WAKE,LOW);}
 if(parser.header.type==CONFIG&&parser.header.length==sizeof(Settings)){Settings s;memcpy(&s,parser.payload,sizeof(s));if(s.utc_ms>0){utcBase=s.utc_ms;clockBase=now;}if(s.version>=configVersion&&s.period_ms>=30000&&s.period_ms<=300000){if(s.version==configVersion){send(CONFIG_RESULT,&s,sizeof(s));}else{queued=s;haveConfig=true;}}}
 }
 if(!awake&&now-lastWake>=30000){lastWake=now;Record r;uint32_t index;if(ring.peek(r,index)){digitalWrite(WAKE,HIGH);lastWake=now;}}
 if(awake&&now-lastSend>=1000){if(!waiting)waiting=ring.peek(pending,slot);if(waiting){send(DATA,&pending,sizeof(pending));lastSend=now;}}
}
