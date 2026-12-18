#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#ifdef ESP_PLATFORM
#include "../core/util/InflateAsset.h"
#endif

namespace bothy::i18n {
// Stable persisted values. Any unknown/corrupt language falls back to English.
enum class Language : uint8_t { English=0, Italian=1, Spanish=2 };
inline Language valid(uint8_t n) { return n<3?static_cast<Language>(n):Language::English; }
inline std::atomic<uint8_t> selected{0};
inline void select(Language l) { selected.store(static_cast<uint8_t>(valid(static_cast<uint8_t>(l))),std::memory_order_relaxed); }
inline Language current() { return valid(selected.load(std::memory_order_relaxed)); }
inline const char* name(Language l) { switch(l){case Language::Italian:return "Italiano";case Language::Spanish:return "Español";default:return "English";} }
#ifdef ESP_PLATFORM
#include "i18n/CatalogPacked.inc"
inline constexpr size_t count=sizeof(packedOffsets)/sizeof(packedOffsets[0]);
inline const char* catalogArena(){
 static const char* const data=reinterpret_cast<const char*>(bothy::assets::inflate(packedData,sizeof(packedData),packedRawSize));
 return data;
}
#else
struct Entry { const char* en; const char* it; const char* es; };
inline constexpr Entry catalog[]={
#include "i18n/Catalog.inc"
};
inline constexpr size_t count=sizeof catalog/sizeof catalog[0];
inline const Entry* find(const char* key) {
 if(!key)return nullptr;
 size_t a=0,b=count;
 while(a<b){size_t m=a+(b-a)/2;int c=std::strcmp(key,catalog[m].en);if(c==0)return &catalog[m];if(c<0)b=m;else a=m+1;}
 return nullptr;
}
#endif
// Use only on authored literal strings and trusted internal status tokens,
// never on messages, SSIDs, contacts, room names, protocol/security tokens.
inline const char* tr(const char* key,Language l) {
 if(!key)return "";
 if(l==Language::English)return key;
#ifdef ESP_PLATFORM
 const char* arena=catalogArena();if(!arena)return key;
 size_t a=0,b=count;
 while(a<b){size_t m=a+(b-a)/2;const char* en=arena+packedOffsets[m];int c=std::strcmp(key,en);
  if(!c){const char* it=en+std::strlen(en)+1;return l==Language::Italian?it:it+std::strlen(it)+1;}
  if(c<0)b=m;else a=m+1;}
#else
 if(auto* e=find(key))return l==Language::Italian?e->it:l==Language::Spanish?e->es:e->en;
#endif
 return key;
}
inline const char* tr(const char* key){return tr(key,current());}
inline const char* weekday(int n,bool abbreviated) {
 static constexpr const char* full[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
 static constexpr const char* shortNames[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
 return n>=0&&n<7?tr(abbreviated?shortNames[n]:full[n]):"";
}
inline const char* month(int n) {
 static constexpr const char* names[]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
 return n>=0&&n<12?tr(names[n]):"";
}
inline std::string searchFold(const std::string& value) {
 std::string out;out.reserve(value.size());
 for(size_t n=0;n<value.size();++n) {
  unsigned char c=value[n];
  if(c==0xc3&&n+1<value.size()) {
   unsigned char x=value[n+1];
   if(x>=0x80&&x<=0xbf) {
    ++n;if(x<0xa0)x+=0x20;
    if(x>=0xa0&&x<=0xa5)c='a';else if(x==0xa7)c='c';
    else if(x>=0xa8&&x<=0xab)c='e';else if(x>=0xac&&x<=0xaf)c='i';
    else if(x==0xb1)c='n';else if(x>=0xb2&&x<=0xb6)c='o';
    else if(x>=0xb9&&x<=0xbc)c='u';else if(x==0xbd||x==0xbf)c='y';
    else {out+=char(0xc3);out+=char(x);continue;}
   }
  }
  out+=char(c>='A'&&c<='Z'?c+32:c);
 }
 return out;
}
inline std::string date(const std::tm& tm,bool withWeekday) {
 std::string s=withWeekday?std::string(weekday(tm.tm_wday,false))+" ":"";
 return s+std::to_string(tm.tm_mday)+" "+month(tm.tm_mon);
}
} // namespace bothy::i18n
#define TR(key) (::bothy::i18n::tr(key))
