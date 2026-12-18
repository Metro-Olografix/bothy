#pragma once
#include <array>
#include <cstdint>
#include <ctime>
#include <cstring>
#include <cstdio>
#include "UtilityCore.h"
namespace bothy::alarm {
constexpr unsigned slots=8;
constexpr uint32_t snoozeSeconds=540;
inline bool validTime(int64_t t){return t>=1700000000&&t<4102444800LL;}
inline bool audioPath(const std::string& path){
 if(!utility::userPath(path)||path.size()<5)return false;
 auto ext=path.substr(path.size()-4);for(auto& c:ext)c=char(std::tolower((unsigned char)c));
 return ext==".wav"||ext==".mp3";
}
struct Entry {
 int64_t next=0,snooze=0;
 uint8_t used=0,enabled=0,daily=0,hour=7,minute=0,tone=0;
 char path[241]{};
 bool valid()const{return used<=1&&enabled<=1&&daily<=1&&hour<24&&minute<60&&tone<3&&path[240]==0&&(!path[0]||audioPath(path))&&(!next||validTime(next))&&(!snooze||snooze==1||validTime(snooze));}
 std::string clock()const{char b[6];std::snprintf(b,sizeof b,"%02u:%02u",unsigned(hour),unsigned(minute));return b;}
};
inline int64_t nextTime(int64_t now,unsigned hour,unsigned minute,bool tomorrow=false){
 if(!validTime(now)||hour>23||minute>59)return 0;
 time_t t=time_t(now);tm local{};if(!localtime_r(&t,&local))return 0;
 if(tomorrow)++local.tm_mday;local.tm_hour=hour;local.tm_min=minute;local.tm_sec=0;local.tm_isdst=-1;
 auto due=int64_t(mktime(&local));if(due<=now){localtime_r(&t,&local);++local.tm_mday;local.tm_hour=hour;local.tm_min=minute;local.tm_sec=0;local.tm_isdst=-1;due=int64_t(mktime(&local));}
 return validTime(due)&&due>now?due:0;
}
inline bool sameDay(int64_t a,int64_t b){time_t x=a,y=b;tm tx{},ty{};return localtime_r(&x,&tx)&&localtime_r(&y,&ty)&&tx.tm_year==ty.tm_year&&tx.tm_yday==ty.tm_yday;}
struct Book {
 uint32_t version=1;int32_t active=-1;
 std::array<Entry,slots> entries{};
 bool valid()const{if(version!=1||active<-1||active>=int(slots)||(active>=0&&!entries[active].used))return false;for(auto& e:entries)if(!e.valid()||(e.enabled&&!e.next)||(!e.used&&(e.enabled||e.next||e.snooze)))return false;return true;}
 bool ring()const{return active>=0;}
 bool save(unsigned n,Entry e,int64_t now){
  if(n>=slots||int(n)==active||!validTime(now)||!e.valid()||!e.used)return false;
  e.snooze=0;e.next=e.enabled?nextTime(now,e.hour,e.minute):0;if(e.enabled&&!e.next)return false;entries[n]=e;return true;
 }
 bool erase(unsigned n){if(n>=slots||int(n)==active)return false;entries[n]={};return true;}
 // Due time is an absolute epoch; repeated alarms are rescheduled in local time,
 // not by adding 24h. Overdue events are recovered after boot/time sync.
 bool poll(int64_t now,uint8_t ignoreSnooze=0,uint8_t forceSnooze=0){
  if(ring())return false;
  for(unsigned i=0;i<slots;i++){auto& e=entries[i];if(!e.used)continue;
   if(e.snooze&&((forceSnooze&(1u<<i))||(!(ignoreSnooze&(1u<<i))&&(e.snooze==1||(validTime(now)&&now>=e.snooze))))){e.snooze=0;active=i;return true;}
   if(validTime(now)&&e.enabled&&e.next&&now>=e.next){
    active=i;e.next=e.daily?nextTime(now,e.hour,e.minute,sameDay(now,e.next)):0;if(!e.daily||!e.next)e.enabled=0;return true;
   }
  }return false;
 }
 bool dismiss(int64_t now,bool snooze){
  if(!ring())return false;
  auto& e=entries[active];e.snooze=snooze?(validTime(now)?now+snoozeSeconds:1):0;active=-1;return true;
 }
 bool timezoneChanged(int64_t now){
  if(!validTime(now))return false;bool changed=false;
  for(auto& e:entries)if(e.used&&e.enabled){e.next=nextTime(now,e.hour,e.minute);if(!e.next)e.enabled=0;changed=true;}return changed;
 }
};
inline const char* tone(unsigned n){
 static const char* const tunes[]={"E5/220 G5/220 C6/440 R/120 E5/220 G5/220 C6/440 R/160","A4/300 E5/300 A5/600 R/150 D5/300 F5/300 A5/600 R/150","C5/180 D5/180 E5/180 G5/360 R/100 E5/180 G5/180 C6/550 R/150"};
 return tunes[n<3?n:0];
}
}
