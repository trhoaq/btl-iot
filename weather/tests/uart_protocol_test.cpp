#include "firmware/common/protocol.h"
#include <cassert>
#include <cstdio>
#include <vector>

static_assert(sizeof(wn::Record)==83,"Nano/ESP wire record layout changed");
static_assert(sizeof(wn::Header)==9,"Nano/ESP header layout changed");
int main(){
 wn::Record r{};r.version=1;r.seq=42;strcpy(r.node,"edge_001");r.valid=3;r.values[0]=26.5f;r.values[1]=70;
 wn::Header h{0x4e57,wn::DATA,sizeof(r),0};
 std::vector<uint8_t> frame(sizeof(h)+sizeof(r));memcpy(frame.data(),&h,sizeof(h));memcpy(frame.data()+sizeof(h),&r,sizeof(r));
 wn::Parser parser;unsigned received=0;
 for(uint8_t byte:std::vector<uint8_t>{0,0x57,0x57,0,0xff})assert(!parser.feed(byte));
 for(unsigned repeat=0;repeat<3;repeat++){
  for(auto byte:frame)if(parser.feed(byte))received++;
  assert(parser.header.type==wn::DATA&&parser.header.length==sizeof(r));
  assert(!memcmp(parser.payload,&r,sizeof(r)));
 }
 assert(received==3);
 // Reset after a timed-out partial frame; the next complete frame recovers.
 for(unsigned i=0;i<20;i++)parser.feed(frame[i]);
 parser.reset();
 for(auto byte:frame)if(parser.feed(byte))received++;
 assert(received==4);
 h.length=65535;
 for(size_t i=0;i<sizeof(h);i++)assert(!parser.feed(((uint8_t*)&h)[i]));
 for(auto byte:frame)if(parser.feed(byte))received++;
 assert(received==5);
 puts("PASS: 83-byte Record, 9-byte header, CRC-free Nano frames, noise, oversized length, timeout recovery");
}
