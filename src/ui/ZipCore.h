#pragma once
#include "UtilityCore.h"
#include <cstdint>
#include <cstring>
namespace bothy::utility {
struct ZipEntry{std::string name;uint32_t local=0,packed=0,size=0,crc=0;uint16_t method=0,flags=0;};
inline uint16_t z16(const uint8_t* b){return uint16_t(b[0])|(uint16_t(b[1])<<8);}
inline uint32_t z32(const uint8_t* b){return uint32_t(z16(b))|(uint32_t(z16(b+2))<<16);}
// Single-disk ZIP, standard central directory, no ZIP64, no encrypted files.
// Bound enumeration and decompression. No archive filename is ever used as a path.
template<class Read> bool zipList(uint32_t size,Read read,std::vector<ZipEntry>& entries){
 entries.clear();if(size<22||size>32*1024*1024)return false;
 const unsigned tail=std::min<uint32_t>(size,65557);std::vector<uint8_t> b(tail);
 if(!read(size-tail,b.data(),tail))return false;
 size_t end=tail-22;
 for(;;){if(z32(b.data()+end)==0x06054b50&&end+22+z16(b.data()+end+20)==tail)break;if(!end)return false;--end;}
 const auto* e=b.data()+end;unsigned count=z16(e+10);uint32_t len=z32(e+12),off=z32(e+16);
 if(z16(e+4)||z16(e+6)||z16(e+8)!=count||count>256||off>size-tail+end||len>size-tail+end-off)return false;
 uint32_t limit=off+len;
 for(unsigned i=0;i<count;i++){
  uint8_t h[46];if(off>limit||limit-off<46||!read(off,h,46)||z32(h)!=0x02014b50)return false;
  unsigned n=z16(h+28),x=z16(h+30),c=z16(h+32);if(!n||n>240||n+x+c>limit-off-46||z16(h+34))return false;
  std::string name(n,'\0');if(!read(off+46,reinterpret_cast<uint8_t*>(&name[0]),n))return false;
  ZipEntry z{name,z32(h+42),z32(h+20),z32(h+24),z32(h+16),z16(h+10),z16(h+8)};
  // Directory, encrypted, symlink and unsupported member entries are omitted.
  unsigned unixType=(z32(h+38)>>16)&0170000;
  if((z.flags&1)==0&&(z.method==0||z.method==8)&&z.size<=8192&&z.packed<=16384&&z.local<size&&unixType!=0120000&&name.back()!='/'&&name.find('\0')==std::string::npos)entries.push_back(std::move(z));
  off+=46+n+x+c;
 }
 return off==limit;
}
template<class Read> bool zipData(uint32_t size,Read read,const ZipEntry& e,std::vector<uint8_t>& packed){
 uint8_t h[30];if(e.local>size||size-e.local<30||!read(e.local,h,30)||z32(h)!=0x04034b50||z16(h+6)!=e.flags||z16(h+8)!=e.method||z16(h+26)!=e.name.size())return false;
 uint32_t off=e.local+30,n=z16(h+26),x=z16(h+28);if(n+x>size-off||e.packed>size-off-n-x||e.packed>16384||e.size>8192)return false;
 std::string name(n,'\0');if(!read(off,reinterpret_cast<uint8_t*>(&name[0]),n)||name!=e.name)return false;
 packed.resize(e.packed);return packed.empty()||read(off+n+x,packed.data(),packed.size());
}
}
