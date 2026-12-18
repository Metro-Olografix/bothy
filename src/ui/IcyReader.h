#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <memory>
#include <new>
#include <cstring>
namespace bothy::utility {
// Parse only well-delimited ICY fields. Apostrophes within names are valid.
inline std::string icyField(const std::string& data,const char* key){
 size_t i=0;while(i<data.size()){
  auto eq=data.find("='",i);if(eq==std::string::npos)break;
  auto end=data.find("';",eq+2);if(end==std::string::npos)break;
  if(data.compare(i,eq-i,key)==0)return data.substr(eq+2,std::min<size_t>(end-eq-2,512));
  i=end+2;while(i<data.size()&&data[i]==' ')++i;
 }return {};
}

// Strip optional ICY metadata without buffering the audio or trusting
// metadata contents. The one-byte length is in 16-byte units.
class IcyReader{
 uint32_t interval_,audioLeft_;
public:
 explicit IcyReader(uint32_t interval):interval_(interval),audioLeft_(interval){}
 template<class Read> int read(uint8_t* out,unsigned n,Read raw){return read(out,n,raw,[](const std::string&){});}
 template<class Read,class Metadata> int read(uint8_t* out,unsigned n,Read raw,Metadata metadata){
  if(!n)return 0;
  if(!interval_)return raw(out,n);
  if(!audioLeft_){
   uint8_t len=0;int got=raw(&len,1);if(got!=1)return got<0?got:-1;
   unsigned remaining=unsigned(len)*16;uint8_t scratch[128];std::string block;
   // Collect only a complete record; skip zero padding and consume every byte.
   while(remaining){unsigned ask=std::min<unsigned>(remaining,sizeof scratch);got=raw(scratch,ask);if(got<=0||unsigned(got)>ask)return -1;block.append(reinterpret_cast<const char*>(scratch),got);remaining-=unsigned(got);}
   if(len){auto end=block.find('\0');if(end!=std::string::npos)block.resize(end);metadata(block);}
   audioLeft_=interval_;
  }
  unsigned ask=std::min<uint32_t>(n,audioLeft_);int got=raw(out,ask);
  if(got>0){if(unsigned(got)>ask)return -1;audioLeft_-=unsigned(got);}
  return got;
 }
};
}
