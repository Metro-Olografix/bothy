#pragma once
#include <cstdint>
#include <cstring>
namespace bothy::notify {
inline uint16_t le16(const uint8_t* p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
inline uint32_t le32(const uint8_t* p){return uint32_t(le16(p))|(uint32_t(le16(p+2))<<16);}
struct Wav {uint32_t offset=0,bytes=0,rate=0;uint16_t channels=0;};
// Reader must read exactly n bytes at offset. Bounded header/chunk scan.
template<class Read> bool wavHeader(uint32_t size,Read read,Wav& w){
    w={};uint8_t b[24];if(size<44||!read(0,b,12)||std::memcmp(b,"RIFF",4)||std::memcmp(b+8,"WAVE",4))return false;
    const uint32_t riff=le32(b+4);if(riff<36||riff>size-8)return false;
    uint32_t pos=12,end=riff+8;bool fmt=false;
    for(unsigned chunks=0;chunks<32&&pos<=end&&end-pos>=8;++chunks){
      if(!read(pos,b,8))return false;uint32_t n=le32(b+4);pos+=8;if(n>end-pos)return false;
      if(!std::memcmp(b,"fmt ",4)){
        if(fmt||n<16||!read(pos,b,16)||le16(b)!=1||le16(b+14)!=16)return false;
        w.channels=le16(b+2);w.rate=le32(b+4);
        if((w.channels!=1&&w.channels!=2)||(w.rate<8000||w.rate>48000)||le16(b+12)!=w.channels*2||le32(b+8)!=w.rate*w.channels*2)return false;
        fmt=true;
      }else if(!std::memcmp(b,"data",4)){
        if(!fmt||n<w.channels*2||n%(w.channels*2))return false;
        w.offset=pos;w.bytes=n;return true;
      }
      pos+=n;if(n&1){if(pos==end)return false;++pos;}
    }return false;
}
}
