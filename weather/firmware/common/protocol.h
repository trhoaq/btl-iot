#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace wn {
static const uint32_t FLASH_BYTES=2*1024*1024, SECTOR=4096, SLOT=256;
static const uint32_t MAGIC=0x33524e57;
enum Type:uint8_t { READY=1,DATA,ACK,BUSY,CONFIG,CONFIG_RESULT,SLEEP,DRAINED };
#pragma pack(push,1)
struct Record { uint8_t version; char node[24]; uint64_t boot; uint32_t seq; int64_t sampled_ms; uint32_t uptime_ms, lost; uint16_t valid; float values[7]; };
struct Settings { uint32_t version, period_ms; int64_t utc_ms; };
struct Header { uint16_t magic; uint8_t type; uint16_t length; uint32_t crc; };
struct Stored { uint32_t magic; uint8_t state; uint8_t padding[3]; uint64_t order; uint32_t crc; Record record; };
#pragma pack(pop)
static_assert(sizeof(Stored)<=SLOT,"Record must fit a flash slot");
inline uint32_t crc32(const void* data,size_t n) { uint32_t c=~0u; const uint8_t* p=(const uint8_t*)data; while(n--){c^=*p++;for(int i=0;i<8;i++)c=(c>>1)^(0xedb88320u&-(int32_t)(c&1));}return ~c; }
inline bool same(const Record&a,const Record&b){return a.boot==b.boot&&a.seq==b.seq&&!memcmp(a.node,b.node,sizeof(a.node));}
struct Flash { virtual bool read(uint32_t,void*,size_t)=0; virtual bool write(uint32_t,const void*,size_t)=0; virtual bool erase(uint32_t)=0; virtual ~Flash(){} };
class Ring {
 Flash& f;
 uint32_t bytes, next=0, last=UINT32_MAX, head=UINT32_MAX, pending=0;
 uint64_t order=0;
 bool good=true;
 bool get(uint32_t i,Stored&s){if(!f.read(i*SLOT,&s,sizeof(s))){good=false;return false;}return true;}
 bool valid(const Stored&s)const{return s.magic==MAGIC&&(s.state==0x7f||s.state==0x3f)&&s.crc==crc32(&s.record,sizeof(Record));}
 bool reclaim(uint32_t address){
  Stored s;uint32_t base=address/SECTOR*SECTOR;
  for(uint32_t a=base;a<base+SECTOR;a+=SLOT){if(!get(a/SLOT,s))return false;if(s.magic==MAGIC&&s.state==0x7f)return false;}
  if(!f.erase(base)){good=false;return false;}return true;
 }
 public:
 explicit Ring(Flash& flash,uint32_t capacity=FLASH_BYTES):f(flash),bytes(capacity){}
 bool begin(){
  good=bytes>=SECTOR&&bytes%SECTOR==0;next=0;last=head=UINT32_MAX;pending=0;order=0;
  if(!good)return false;
  Stored s;uint64_t oldest=UINT64_MAX;
  for(uint32_t i=0;i<bytes/SLOT;i++){
   if(!get(i,s))return false;
   // Committed unreadable records must never be silently erased.
   if(s.magic==MAGIC&&!valid(s)){good=false;return false;}
   if(!valid(s))continue;
   if(s.order>=order){order=s.order;last=i;next=(i+1)%(bytes/SLOT);}
   if(s.state==0x7f){pending++;if(s.order<oldest){oldest=s.order;head=i;}}
  }
  return true;
 }
 bool healthy()const{return good;}
 uint32_t count()const{return pending;}
 uint64_t generation()const{return order;}
 bool append(const Record&r){
  if(!good)return false;
  Stored s;
  if(last!=UINT32_MAX){if(!get(last,s))return false;if(valid(s)&&same(s.record,r))return !memcmp(&s.record,&r,sizeof(r));}
  uint8_t raw[SLOT];
  for(uint32_t tried=0;tried<bytes/SLOT;tried++){
   if(!f.read(next*SLOT,raw,SLOT)){good=false;return false;}
   bool empty=true;for(auto v:raw)empty&=v==255;
   if(empty)break;
   memcpy(&s,raw,sizeof(s));
   if(s.magic==MAGIC){if(!reclaim(next*SLOT))return false;break;}
   // Skip an interrupted, uncommitted write without erasing neighbours.
   // At the sector boundary it can be reclaimed if no pending record exists.
   if(next%(SECTOR/SLOT)==0&&reclaim(next*SLOT))break;
   if(!good)return false;
   next=(next+1)%(bytes/SLOT);
   if(tried+1==bytes/SLOT)return false;
  }
  if(order==UINT64_MAX){good=false;return false;}
  memset(&s,255,sizeof(s));s.magic=MAGIC;s.state=0x7f;s.order=order+1;s.record=r;s.crc=crc32(&r,sizeof(r));
  uint32_t addr=next*SLOT;
  if(!f.write(addr+4,((uint8_t*)&s)+4,sizeof(s)-4)||!f.write(addr,&s.magic,4)){good=false;return false;}
  Stored check;if(!get(next,check)||!valid(check)||memcmp(&check,&s,sizeof(s))){good=false;return false;}
  if(!pending)head=next;
  pending++;order=s.order;last=next;next=(next+1)%(bytes/SLOT);return true;
 }
 bool peek(Record&r,uint32_t& slot){
  if(!good||!pending)return false;
  Stored s;
  if(head==UINT32_MAX){
   uint64_t oldest=UINT64_MAX;
   for(uint32_t i=0;i<bytes/SLOT;i++){
    if(!get(i,s))return false;
    if(valid(s)&&s.state==0x7f&&s.order<oldest){oldest=s.order;head=i;}
   }
  }
  if(head==UINT32_MAX||!get(head,s)||!valid(s)||s.state!=0x7f){good=false;return false;}
  r=s.record;slot=head;return true;
 }
 bool ack(uint32_t slot){
  if(!good||slot>=bytes/SLOT)return false;
  Stored s;if(!get(slot,s)||!valid(s))return false;
  if(s.state==0x3f)return true;
  uint8_t state=0x3f,check=0;
  if(!f.write(slot*SLOT+4,&state,1)||!f.read(slot*SLOT+4,&check,1)||check!=state){good=false;return false;}
  pending--;
  if(slot==head){
   head=UINT32_MAX;
   // The append order follows physical slots, including wrap and torn slots.
   for(uint32_t step=1;pending&&step<bytes/SLOT;step++){
    uint32_t i=(slot+step)%(bytes/SLOT);if(!get(i,s))return false;
    if(valid(s)&&s.state==0x7f){head=i;break;}
   }
  }
  return true;
 }
};
class Parser { uint8_t buf[sizeof(Header)+sizeof(Record)];size_t count=0;
 public: Header header{}; uint8_t payload[sizeof(Record)];
 void reset(){count=0;}
 bool feed(uint8_t b){if(count==0&&b!=0x57)return false;if(count==1&&b!=0x4e){count=b==0x57?1:0;return false;}buf[count++]=b;if(count<sizeof(Header))return false;memcpy(&header,buf,sizeof(header));if(header.length>sizeof(Record)){reset();return false;}if(count<sizeof(Header)+header.length)return false;memcpy(payload,buf+sizeof(Header),header.length);reset();return header.crc==crc32(payload,header.length);}
};
}
