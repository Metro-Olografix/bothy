#pragma once
// Foreground-only authenticated room. ESP-NOW shares the existing STA radio;
// never changes its channel, performs a scan, or starts a radio silently.
#include "ui/EspNowChat.h"
#include "ui/Text.h"
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <mbedtls/gcm.h>
#include <mbedtls/platform_util.h>
#include <array>
#include <cstring>
namespace bothy::fw::espnowchat {
using namespace bothy::espchat;
struct Packet{uint16_t size;uint8_t bytes[MaxPacket];};
inline QueueHandle_t queue=nullptr;
inline StaticQueue_t queueMeta;
alignas(4) inline uint8_t queueBytes[4*sizeof(Packet)]{};
inline Snapshot state;
inline std::array<uint8_t,16> keyBytes{};
inline std::string ownName;
inline std::array<std::array<uint8_t,12>,64> replay{};
inline size_t replayAt=0,replayCount=0;
inline constexpr uint8_t magic[]={'B','N','C',1};
inline constexpr uint8_t broadcast[]={255,255,255,255,255,255};
inline void receive(const esp_now_recv_info_t*,const uint8_t* d,int n){
 if(!queue||n<34||n>int(MaxPacket)||!d||memcmp(d,magic,4))return;
 Packet p{};p.size=n;memcpy(p.bytes,d,n);xQueueSend(queue,&p,0);
}
inline bool crypt(bool encrypt,const uint8_t* nonce,const uint8_t* in,size_t n,uint8_t* out,uint8_t* tag){
 mbedtls_gcm_context g;mbedtls_gcm_init(&g);
 int ret=mbedtls_gcm_setkey(&g,MBEDTLS_CIPHER_ID_AES,keyBytes.data(),128);
 if(!ret)ret=encrypt?mbedtls_gcm_crypt_and_tag(&g,MBEDTLS_GCM_ENCRYPT,n,nonce,12,magic,4,in,out,16,tag)
                  :mbedtls_gcm_auth_decrypt(&g,n,nonce,12,magic,4,tag,16,in,out);
 mbedtls_gcm_free(&g);return ret==0;
}
inline void stop(){
 if(state.active){esp_now_unregister_recv_cb();esp_now_deinit();}
 if(queue)xQueueReset(queue);
 state.active=false;state.channel=0;state.lines.clear();++state.revision;
 mbedtls_platform_zeroize(keyBytes.data(),keyBytes.size());ownName.clear();replayCount=replayAt=0;
}
inline bool start(const std::string& hex,const std::string& name){
 stop();std::array<uint8_t,16> k{};if(!key(hex,k)||name.empty()||name.size()>MaxName)return false;
 wifi_mode_t mode;uint8_t primary;wifi_second_chan_t second;
 if(esp_wifi_get_mode(&mode)!=ESP_OK||(mode!=WIFI_MODE_STA&&mode!=WIFI_MODE_APSTA)||esp_wifi_get_channel(&primary,&second)!=ESP_OK)return false;
 if(!queue)queue=xQueueCreateStatic(4,sizeof(Packet),queueBytes,&queueMeta);
 if(!queue||esp_now_init()!=ESP_OK)return false;
 esp_now_peer_info_t peer{};memcpy(peer.peer_addr,broadcast,6);peer.channel=0;peer.ifidx=WIFI_IF_STA;
 if(esp_now_add_peer(&peer)!=ESP_OK||esp_now_register_recv_cb(receive)!=ESP_OK){esp_now_deinit();return false;}
 keyBytes=k;mbedtls_platform_zeroize(k.data(),k.size());ownName=name;state.channel=primary;state.active=true;++state.revision;return true;
}
inline void add(std::string name,std::string text,bool own){
 if(state.lines.size()==12)state.lines.erase(state.lines.begin());
 state.lines.push_back({std::move(name),std::move(text),own});++state.revision;
}
inline bool send(const std::string& text){
 if(!state.active||text.empty()||text.size()>MaxText)return false;
 uint8_t frame[MaxPacket]{},plain[2+MaxName+MaxText]{};
 size_t n=2+ownName.size()+text.size();plain[0]=ownName.size();plain[1]=text.size();memcpy(plain+2,ownName.data(),ownName.size());memcpy(plain+2+ownName.size(),text.data(),text.size());
 memcpy(frame,magic,4);esp_fill_random(frame+4,12);
 bool ok=crypt(true,frame+4,plain,n,frame+16,frame+16+n);
 mbedtls_platform_zeroize(plain,sizeof plain);
 if(!ok||esp_now_send(broadcast,frame,n+32)!=ESP_OK)return false;
 add(ownName,text,true);return true; // TX queued, not a delivery receipt
}
inline void poll(){
 if(!state.active)return;
 uint8_t ch;wifi_second_chan_t second;if(esp_wifi_get_channel(&ch,&second)!=ESP_OK){stop();return;}
 if(ch!=state.channel){state.channel=ch;++state.revision;}
 Packet p;for(int i=0;i<4&&xQueueReceive(queue,&p,0)==pdTRUE;++i){
  auto* nonce=p.bytes+4;bool seen=false;for(size_t j=0;j<replayCount;++j)seen|=memcmp(replay[j].data(),nonce,12)==0;if(seen)continue;
  const size_t n=p.size-32;if(n<2||n>2+MaxName+MaxText)continue;
  uint8_t plain[2+MaxName+MaxText]{};
  if(!crypt(false,nonce,p.bytes+16,n,plain,p.bytes+16+n))continue;
  if(plain[0]==0||plain[0]>MaxName||plain[1]==0||plain[1]>MaxText||size_t(2+plain[0]+plain[1])!=n)continue;
  memcpy(replay[replayAt].data(),nonce,12);replayAt=(replayAt+1)%replay.size();if(replayCount<replay.size())++replayCount;
  auto name=text::sanitizeUntrusted(std::string(reinterpret_cast<char*>(plain+2),plain[0]),MaxName);
  auto body=text::sanitizeUntrusted(std::string(reinterpret_cast<char*>(plain+2+plain[0]),plain[1]),MaxText);
  mbedtls_platform_zeroize(plain,sizeof plain);
  if(!name.empty()&&!body.empty())add(std::move(name),std::move(body),false);
 }
}
}
