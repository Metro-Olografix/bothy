#pragma once
#include "Model.h"
#include "ClockSettings.h"
#include "../core/util/DisplayName.h"
#include <algorithm>
#include <utility>
namespace bothy::ui::usbconfig {
// A single bounded, versioned transaction. No commands, reads or flash access.
enum class Phase:uint8_t {Idle,Listening,Review,Invalid,Expired,Applied};
inline bool hex(const std::string& s,size_t n){return s.size()==n&&s.find_first_not_of("0123456789abcdefABCDEF")==std::string::npos;}
inline bool name(const std::string& s){return s.size()<=32&&handheld::validNewDisplayName(s.data(),s.size());}
inline bool host(const std::string& s){return s.empty()||net::validNtpServer(s);}
inline bool number(const std::string& s,unsigned lo,unsigned hi,unsigned& v){
 v=0;if(s.empty()||s.size()>5)return false;for(char c:s){if(c<'0'||c>'9')return false;v=v*10+unsigned(c-'0');}return v>=lo&&v<=hi;
}
struct Session {
 Phase phase=Phase::Idle;uint32_t began=0,revision=0;std::string line;bool header=false;
 std::vector<std::pair<std::string,std::string>> fields;size_t bytes=0;
 void clear(){for(auto& x:fields)std::fill(x.second.begin(),x.second.end(),0);fields.clear();std::fill(line.begin(),line.end(),0);line.clear();bytes=0;header=false;}
 void stop(Phase p=Phase::Idle){clear();phase=p;++revision;}
 void start(uint32_t now){stop(Phase::Listening);began=now;}
 static bool secret(const std::string& k){return k.find("password")!=std::string::npos||k.find("passphrase")!=std::string::npos||k=="espnow_key";}
 bool validate(model::Settings& s,std::string& rrcHub)const {
   unsigned n=0;std::string ssid,pwd;bool hasSsid=false,hasPwd=false,hasIp=false;net::IPv4Config ip;
   for(const auto& [k,v]:fields){
    for(size_t at=0;at<v.size();){auto n=handheld::displayNameCodepoint(v.data()+at,v.size()-at);if(!n)return false;at+=n;}
    if(k=="device_name"||k=="lxmf_name"||k=="rrc_name"||k=="bt_name"||k=="espnow_name"){
     if(!name(v)||(k=="device_name"&&v.empty()))return false;
     (k=="device_name"?s.display_name:k=="lxmf_name"?s.lxmf_name:k=="rrc_name"?s.rrc_name:k=="bt_name"?s.bt_name:s.espnow_name)=v;
    }else if(k=="hub_host"){if(!host(v))return false;s.hub_host=v;}
    else if(k=="hub_port"){if(!number(v,1,65535,n))return false;s.hub_port=n;}
    else if(k=="rrc_hub"){if(!hex(v,32))return false;rrcHub=v;}
    else if(k=="lora_ifac_name"||k=="lora_ifac_passphrase"||k=="hub_ifac_name"||k=="hub_ifac_passphrase"){
     if(v.size()>63)return false;
     (k=="lora_ifac_name"?s.lora_ifac.network:k=="lora_ifac_passphrase"?s.lora_ifac.passphrase:k=="hub_ifac_name"?s.hub_ifac.network:s.hub_ifac.passphrase)=v;
    }else if(k=="wifi_ssid"){if(v.empty()||v.size()>32)return false;ssid=v;hasSsid=true;}
    else if(k=="wifi_password"){if(!v.empty()&&(v.size()<8||v.size()>63))return false;pwd=v;hasPwd=true;}
    else if(k=="wifi_address"||k=="wifi_mask"||k=="wifi_gateway"||k=="wifi_dns"||k=="wifi_dns2"){
     hasIp=true;ip.manual=true;(k=="wifi_address"?ip.address:k=="wifi_mask"?ip.mask:k=="wifi_gateway"?ip.gateway:k=="wifi_dns"?ip.dns:ip.dns2)=v;
    }
    else if(k=="ntp_server"){if(v.empty()||!host(v))return false;s.ntp_server=v;}
    else if(k=="announce_min"){if(!number(v,0,360,n)||(n!=0&&n<30))return false;s.announce_min=n;}
    else if(k=="timezone"){if(!number(v,0,255,n)||!bothy::clock::zone(n))return false;s.timezone_idx=n;}
    else if(k=="frontlight"){if(!number(v,0,3,n))return false;s.frontlight=n;}
    else if(k=="wallpaper"){if(!number(v,0,2,n))return false;s.builtin_wallpaper=n;s.custom_wallpaper=false;}
    else if(k=="lte_sync_min"){if(!number(v,0,1440,n))return false;s.lte_sync_min=n;}
    else if(k=="language"){if(!number(v,0,2,n))return false;s.language=i18n::Language(n);}
    else if(k=="audio_volume"){if(!number(v,0,100,n))return false;s.audio_volume=uint8_t(n);}
    else if(k=="font_pack"){if(!number(v,0,3,n))return false;s.font_pack=n;}
    else if(k=="font_size"){if(!number(v,0,2,n))return false;s.font_size=n;}
    else if(k=="uplink_priority"){if(!number(v,0,3,n))return false;s.uplink_priority=model::UplinkPriority(n);}
    else if(k=="lte_data"){if(!number(v,0,2,n))return false;s.lte_data=model::LteData(n);}
    else if(k=="wifi_on"||k=="modem_power"||k=="ntp_enabled"||k=="propagation"||k=="show_shortcuts"||k=="touch_feedback"||k=="key_sound"||k=="bluetooth_on"||k=="gnss_on"||k=="lora_power"||k=="kbd_backlight"||k=="motion_wake"||k=="step_counter"||k=="mute_audio"){
     if(v!="0"&&v!="1")return false;
     (k=="wifi_on"?s.wifi_on:k=="modem_power"?s.modem_power:k=="ntp_enabled"?s.ntp_enabled:k=="propagation"?s.propagation:k=="show_shortcuts"?s.show_shortcuts:k=="touch_feedback"?s.touch_feedback:k=="key_sound"?s.key_sound:k=="bluetooth_on"?s.bluetooth_on:k=="gnss_on"?s.gnss_on:k=="lora_power"?s.lora_power:k=="kbd_backlight"?s.kbd_backlight:k=="motion_wake"?s.motion_wake:k=="step_counter"?s.step_counter:s.mute_audio)=v=="1";
    }else return false;
   }
   if(hasSsid!=hasPwd||(hasIp&&(!hasSsid||!ip.valid())))return false;
   if(hasSsid){auto& a=s.wifi_networks;a.erase(std::remove_if(a.begin(),a.end(),[&](const auto& w){return w.ssid==ssid;}),a.end());a.insert(a.begin(),model::WifiNetwork{ssid,pwd,ip});if(a.size()>8)a.resize(8);}
   return !fields.empty();
 }
 void feed(char c,const model::Settings& current){
  if(phase!=Phase::Listening)return;
  if(++bytes>4096||(static_cast<unsigned char>(c)<32&&c!='\n'&&c!='\r')||c==127){stop(Phase::Invalid);return;}
  if(c=='\r')return;
  if(c!='\n'){if(line.size()>=320){stop(Phase::Invalid);return;}line+=c;return;}
  if(!header){if(line!="BOTHY-CONFIG/1"){stop(Phase::Invalid);return;}header=true;}
  else if(line=="."){auto proposed=current;std::string hub;if(!validate(proposed,hub)){stop(Phase::Invalid);return;}phase=Phase::Review;++revision;}
  else {auto eq=line.find('=');if(eq==std::string::npos||eq==0||fields.size()>=32){stop(Phase::Invalid);return;}
   auto key=line.substr(0,eq);for(auto& f:fields)if(f.first==key){stop(Phase::Invalid);return;}fields.emplace_back(std::move(key),line.substr(eq+1));}
  std::fill(line.begin(),line.end(),0);line.clear();
 }
 void tick(uint32_t now){if((phase==Phase::Listening||phase==Phase::Review)&&now-began>=120000)stop(Phase::Expired);}
};
}
