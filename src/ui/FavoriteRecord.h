#pragma once
#include <cstdint>
#include <string>
namespace bothy::utility {
// Bounded versioned records. CRC-like FNV-1a is for torn-write detection,
// not authentication; SD input is always untrusted and URL-validated.
constexpr size_t favoriteMax=16*513;
inline bool validFavoriteUrl(const std::string& u){
 if(u.empty()||u.size()>512||(u.rfind("https://",0)!=0&&u.rfind("http://",0)!=0))return false;
 const auto start=u.find("://")+3; if(start>=u.size()||u[start]=='/'||u[start]=='?'||u[start]=='#')return false;
 for(unsigned char c:u)if(c<=32||c==127||c=='@'||c=='\\')return false;
 return true;
}
inline bool validFavorites(const std::string& data){
 if(data.size()>favoriteMax)return false;
 size_t pos=0;unsigned count=0;
 while(pos<data.size()){
  auto e=data.find('\n',pos);if(e==std::string::npos)e=data.size();
  if(++count>16||!validFavoriteUrl(data.substr(pos,e-pos)))return false;
  pos=e+1;
 }
 return true;
}
struct FavoriteRecord{uint64_t revision=0;std::string data;bool valid=false;};
inline uint32_t favoriteChecksum(const std::string& s){uint32_t h=2166136261u;for(unsigned char c:s){h^=c;h*=16777619u;}return h;}
inline std::string favoriteEncode(uint64_t revision,const std::string& data){
 if(!revision||!validFavorites(data))return {};
 std::string out="BFV1";for(unsigned i=0;i<8;i++)out+=char(revision>>(i*8));out+=data;
 auto h=favoriteChecksum(out);for(unsigned i=0;i<4;i++)out+=char(h>>(i*8));return out;
}
inline FavoriteRecord favoriteDecode(const std::string& bytes){
 FavoriteRecord r;if(bytes.size()<16||bytes.size()>favoriteMax+16||bytes.compare(0,4,"BFV1"))return r;
 uint32_t h=0;for(unsigned i=0;i<4;i++)h|=uint32_t(uint8_t(bytes[bytes.size()-4+i]))<<(i*8);
 if(h!=favoriteChecksum(bytes.substr(0,bytes.size()-4)))return r;
 for(unsigned i=0;i<8;i++)r.revision|=uint64_t(uint8_t(bytes[4+i]))<<(i*8);
 r.data=bytes.substr(12,bytes.size()-16);r.valid=r.revision&&r.revision<UINT64_MAX&&validFavorites(r.data);return r;
}
}
