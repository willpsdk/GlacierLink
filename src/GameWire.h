#pragma once
#include <array>
#include <vector>
#include <cstdint>
#include <cstring>

namespace GL::GameWire {
struct Header { uint32_t sequence, bytes, offset; };
static_assert(sizeof(Header)==12);
constexpr size_t payload=1170-sizeof(Header), limit=65536;
using Bytes=std::vector<uint8_t>;
template<class Send> bool split(const Bytes& src,uint32_t seq,Send send){
    if(src.empty()||src.size()>limit)return false;
    uint8_t buf[1170];
    for(size_t p=0;p<src.size();p+=payload){
        Header h{seq,uint32_t(src.size()),uint32_t(p)};
        size_t n=src.size()-p;
        if(n>payload)n=payload;
        memcpy(buf,&h,sizeof h);memcpy(buf+sizeof h,src.data()+p,n);
        if(!send(buf,n+sizeof h))return false;
    }
    return true;
}
class Receiver {
    struct Slot { uint32_t seq{}; uint64_t mask{},expires{}; Bytes bytes; };
    std::array<Slot,32> slots{};
public:
    Bytes receive(const uint8_t* d,size_t n,uint64_t now){
        if(n<=sizeof(Header)||n>1170)return {};
        Header h; memcpy(&h,d,sizeof h);
        if(h.bytes>limit||h.offset>=h.bytes||h.offset%payload)return {};
        size_t len=h.bytes-h.offset;
        if(len>payload)len=payload;
        if(n!=len+sizeof h)return {};
        auto& s=slots[h.sequence%slots.size()];
        if(s.seq!=h.sequence||now>=s.expires){
            s.seq=h.sequence;s.expires=now+10000;s.mask=0;s.bytes.resize(h.bytes);
        }
        if(s.bytes.size()!=h.bytes)return {};
        uint64_t bit=uint64_t(1)<<(h.offset/payload);
        if(s.mask&bit)return {};
        memcpy(s.bytes.data()+h.offset,d+sizeof h,len);
        s.mask|=bit;
        if(s.mask!=(uint64_t(1)<<((h.bytes+payload-1)/payload))-1)return {};
        Bytes out;out.swap(s.bytes);return out;
    }
};
struct Message { Bytes bytes; bool reliable; };
}
namespace GL::LocalGhost {
bool EosActive();
void EosRoute(bool active,bool owner);
bool EosTake(GameWire::Message&);
void EosDeliver(GameWire::Bytes&);
bool EosFast(GameWire::Bytes&);
}
