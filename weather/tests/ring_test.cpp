#include "firmware/common/protocol.h"
#include <vector>
#include <cassert>
#include <cstdio>
struct Fake:wn::Flash{
    std::vector<uint8_t>b;
    int fail=-1;
    Fake():b(8192,255){

    }
    bool read(uint32_t a,void*p,size_t n){
        memcpy(p,&b.at(a),n);
        return true;
    }
    bool write(uint32_t a,const void*p,size_t n){
        auto v=(const uint8_t*)p;
        for(size_t i=0;i<n;i++){
            if(fail==0) return false;if(fail>0)fail--;b.at(a+i)&=v[i];}return true;}bool erase(uint32_t a){for(int i=0;i<4096;i++)b[a+i]=255;return true;}};
int main(){Fake f;wn::Ring q(f,8192);assert(q.begin());wn::Record r{};r.version=1;r.seq=1;strcpy(r.node,"nano_001");assert(q.append(r));assert(q.append(r));wn::Record got;uint32_t slot;assert(q.peek(got,slot)&&got.seq==1);wn::Ring reboot(f,8192);assert(reboot.begin());assert(reboot.peek(got,slot)&&got.seq==1);assert(reboot.ack(slot));assert(!reboot.peek(got,slot));for(int i=2;i<=32;i++){r.seq=i;assert(reboot.append(r));}r.seq=33;assert(!reboot.append(r));while(reboot.peek(got,slot))assert(reboot.ack(slot));assert(reboot.append(r));
for(int torn=0;torn<(int)sizeof(wn::Stored);torn++){Fake p;wn::Ring a(p,8192);assert(a.begin());p.fail=torn;a.append(r);p.fail=-1;wn::Ring b(p,8192);assert(b.begin());if(b.peek(got,slot))assert(wn::same(got,r));}
wn::Parser parser;wn::Header h{0x4e57,wn::DATA,sizeof(r),wn::crc32(&r,sizeof(r))};bool parsed=false;for(auto v:std::vector<uint8_t>((uint8_t*)&h,(uint8_t*)&h+sizeof(h)))parser.feed(v);for(auto v:std::vector<uint8_t>((uint8_t*)&r,(uint8_t*)&r+sizeof(r)))parsed|=parser.feed(v);assert(parsed);puts("ring recovery, torn writes, full ring, retry, UART CRC passed");}
