#pragma once
#include <cstdint>
#include "../ui/I18n.h"
#include <cmath>
#include <string>
#include <cstdio>
#include <ctime>
#include <algorithm>
namespace bothy::motion {
inline bool validLxmf(const std::string& s){if(s.size()!=32)return false;for(unsigned char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;return true;}
struct Fix {double lat=0,lon=0;int64_t utc=0;bool valid=false;};
inline bool validFix(Fix f){return f.valid&&std::isfinite(f.lat)&&std::isfinite(f.lon)&&std::abs(f.lat)<=90&&std::abs(f.lon)<=180;}
inline std::string message(const std::string& name,Fix f){
 // ASCII-only, bounded for SMS and LXMF. Exact UTC acquisition time, never event time.
 std::string n;for(unsigned char c:name)if(c>=32&&c<=126&&n.size()<24)n+=char(c);if(n.empty())n="Bothy";
 char stamp[24];std::snprintf(stamp,sizeof stamp,"%s",TR("time unknown"));if(validFix(f)&&f.utc>1700000000){std::time_t t=f.utc;std::tm tm{};if(gmtime_r(&t,&tm))std::strftime(stamp,sizeof stamp,"%d/%m %H:%M UTC",&tm);}
 char buf[160];if(validFix(f))std::snprintf(buf,sizeof buf,TR("%s: possible fall. Last GPS %s: %.5f %.5f"),n.c_str(),stamp,f.lat,f.lon);
 else std::snprintf(buf,sizeof buf,TR("%s: possible fall. No GPS position available."),n.c_str());
 return buf;
}
// Calibrated/uncalibrated FIFO vectors: normalize to the local gravity
// magnitude, so the wake threshold does not depend on configured range.
// Keep an anchor until significant displacement: very slow orientation
// changes accumulate, while idle jitter below 10% of gravity is ignored.
struct MotionWake {
 float ax=0,ay=0,az=0;bool seen=false;
 void reset(){seen=false;}
 bool sample(float x,float y,float z){
  const float mag2=x*x+y*y+z*z;
  if(!std::isfinite(mag2)||mag2<6400){reset();return false;}
  if(!seen){ax=x;ay=y;az=z;seen=true;return false;}
  const float dx=x-ax,dy=y-ay,dz=z-az;
  const float ref=ax*ax+ay*ay+az*az;
  if(dx*dx+dy*dy+dz*dz>std::max(ref,mag2)*0.01f){ax=x;ay=y;az=z;return true;}
  return false;
 }
};
class FallDetector {
 enum Phase {Idle,Freefall,Impact,Cooldown};Phase phase=Idle;uint32_t since=0,last=0,still=0;bool seen=false;unsigned low=0;
public:
 void reset(){*this=FallDetector{};}
 // 50 Hz sensor timestamps, in g. Low-g, impact, then sustained quiet;
 // missed or invalid samples reset the sequence, never manufacture a fall.
 bool sample(float x,float y,float z,uint32_t ms){
  if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z)){reset();return false;}
  float g=std::sqrt(x*x+y*y+z*z);
  if(seen&&ms-last>180&&phase!=Cooldown){phase=Idle;low=0;}last=ms;seen=true;
  if(phase==Cooldown){if(ms-since>=60000){phase=Idle;low=0;}return false;}
  if(phase==Idle){if(g<0.50f){if(++low>=3){phase=Freefall;since=ms;}}else low=0;}
  else if(phase==Freefall){if(ms-since>1400){phase=Idle;low=0;}else if(g>=2.6f){phase=Impact;since=ms;still=0;}}
  else if(phase==Impact){if(ms-since>5500){phase=Idle;low=0;}else if(g>=0.82f&&g<=1.18f){if(!still)still=ms?ms:1;if(ms-still>=1500){phase=Cooldown;since=ms;return true;}}else still=0;}
  return false;
 }
};
// Cumulative sensor counter delta, guarded against resets and corruption.
struct Steps {uint32_t total=0,previous=0;bool baseline=false;
 void newSession(){baseline=false;}
 void update(uint32_t raw){if(baseline&&raw>=previous&&raw-previous<10000)total=uint32_t(std::min<uint64_t>(UINT32_MAX,uint64_t(total)+raw-previous));previous=raw;baseline=true;}
 void clear(){total=0;}
};
struct Countdown {bool active=false;uint32_t since=0;void start(uint32_t now){active=true;since=now;}void cancel(){active=false;}unsigned remaining(uint32_t now)const{return active&&now-since<10000?(10000-(now-since)+999)/1000:0;}bool expired(uint32_t now)const{return active&&now-since>=10000;}};
}
