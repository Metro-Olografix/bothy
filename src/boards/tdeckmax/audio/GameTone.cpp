#include "voice/AudioDevice.h"
#include "ui/Notifications.h"
#include "ui/WavFormat.h"
#include <Arduino.h>
#include <SD.h>
#include "hal/SharedSPIBus.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <atomic>
#include <cmath>
#include "app/PowerManager.h"
namespace {
using namespace bothy::notify;
struct Request {Profile p{};uint32_t gen=0;uint8_t game=0;bool alert=false;};
QueueHandle_t queue=nullptr;
std::atomic<uint32_t> generation{0};
std::atomic<bool> alertPlaying{false};
bool current(uint32_t g){return generation.load()==g;}
bool render(handheld::voice::AudioDevice& dev,const Melody& m,uint32_t g){
    constexpr float pi=3.14159265358979323846f;
    float phase=0;
    for(unsigned note=0;note<m.size&&current(g);++note){
      auto n=m.notes[note];int total=int(n.ms)*8;
      for(int at=0;at<total&&current(g);){
        int16_t pcm[160]{};int len=std::min(160,total-at);
        for(int i=0;i<len&&n.hz;++i){
          int t=at+i;phase+=2*pi*n.hz/8000.0f;if(phase>2*pi)phase-=2*pi;
          float env=std::min(1.0f,std::min(t/64.0f,(total-t)/100.0f));
          pcm[i]=int16_t(9000.0f*env*(0.82f*std::sin(phase)+0.18f*std::sin(2*phase)));
        }
        if(dev.write(pcm,160)!=160)return false;at+=len;
      }
    }return current(g);
}
bool wav(handheld::voice::AudioDevice& dev,const char* name,uint32_t gen){
    if(!wavName(name))return false;
    File f;Wav info;
    {
      SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;
      std::string path=std::string("/bothy/ringtones/")+name;f=SD.open(path.c_str(),FILE_READ);
      if(!f||f.isDirectory()||f.size()>16*1024*1024){f.close();return false;}
      if(!wavHeader(uint32_t(f.size()),[&](uint32_t at,uint8_t* b,size_t n){return f.seek(at)&&f.read(b,n)==n;},info)||(info.rate!=8000&&info.rate!=16000)||!f.seek(info.offset)){f.close();return false;}
    }
    const unsigned factor=info.rate/8000,frame=info.channels*2*factor;
    uint32_t left=std::min(info.bytes,uint32_t(info.rate*info.channels*2*8));
    bool ok=true;
    while(left>=frame&&current(gen)){
      uint8_t src[1280];int16_t pcm[160]{};unsigned n=std::min<unsigned>(160,left/frame),bytes=n*frame;
      {SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||f.read(src,bytes)!=bytes){ok=false;break;}}
      for(unsigned i=0;i<n;++i){int32_t sum=0;for(unsigned c=0;c<frame/2;++c)sum+=int16_t(le16(src+i*frame+c*2));pcm[i]=int16_t(sum/int(frame/2)/2);}
      if(dev.write(pcm,160)!=160){ok=false;break;}left-=bytes;
    }
    {SharedSPILock lock;f.close();}
    return ok&&current(gen);
}
// Independent, small monophonic sequencer. The stack tune uses the traditional
// public-domain Korobeiniki melody, with our own tempo and phrasing.
struct Step {uint16_t hz,ms;};
constexpr Step trail[]={{392,200},{494,200},{587,400},{659,200},{587,200},{494,400},{440,200},{523,200},{659,400},{784,200},{698,200},{659,400},{349,200},{440,200},{523,400},{587,200},{523,200},{440,400},{392,200},{494,200},{587,200},{659,200},{784,600},{0,200},{784,200},{880,200},{988,400},{880,200},{784,200},{659,400},{698,200},{784,200},{880,400},{784,200},{698,200},{587,400},{659,200},{698,200},{784,400},{659,200},{587,200},{494,400},{523,200},{587,200},{659,200},{494,200},{392,600},{0,200}};
constexpr Step rebound[]={{330,190},{392,190},{494,190},{659,380},{587,190},{494,190},{392,190},{440,380},{523,190},{659,190},{784,380},{698,190},{659,190},{523,190},{587,380},{494,190},{392,190},{330,380},{392,190},{440,190},{494,190},{523,190},{659,570},{0,190},{698,190},{659,190},{587,380},{523,190},{494,190},{440,380},{523,190},{587,190},{659,380},{784,190},{659,190},{587,380},{494,190},{523,190},{587,380},{659,190},{587,190},{494,380},{440,190},{392,190},{370,190},{392,190},{330,570},{0,190}};
constexpr Step stack[]={{659,390},{494,195},{523,195},{587,390},{523,195},{494,195},{440,390},{440,195},{523,195},{659,390},{587,195},{523,195},{494,586},{523,195},{587,390},{659,390},{523,390},{440,390},{440,390},{0,146},{587,586},{698,195},{880,390},{784,195},{698,195},{659,586},{523,195},{659,390},{587,195},{523,195},{494,390},{494,195},{523,195},{587,390},{659,390},{523,390},{440,390}};
std::atomic<uint8_t> musicWanted{0},fxWanted{0};
void toneTask(void*){
    Request req;handheld::voice::AudioDevice dev;bool open=false;
    uint8_t track=0,fx=0;unsigned step=0,pos=0,fxpos=0;float phase=0,fxphase=0;
    auto close=[&]{if(open){dev.drain();dev.end();open=false;}bothy::fw::pm::hold(bothy::fw::pm::Hold::Game,false);};
    auto prepare=[&]{if(open)return true;bothy::fw::pm::hold(bothy::fw::pm::Hold::Game,true);open=dev.prepare(75,false);if(!open){Serial.println("[audio] cue codec/route unavailable");bothy::fw::pm::hold(bothy::fw::pm::Hold::Game,false);}return open;};
    for(;;){
      if(xQueueReceive(queue,&req,open?0:pdMS_TO_TICKS(40))==pdTRUE&&current(req.gen)&&req.alert){
        fx=0;fxWanted=0;
        bool ready=false;for(unsigned i=0;i<20&&current(req.gen)&&!ready;++i){ready=prepare();if(!ready)vTaskDelay(pdMS_TO_TICKS(100));}
        if(ready){Melody m;bool ok=false;
          if(req.p.source==Source::Wav)ok=wav(dev,req.p.file,req.gen);
          if(!ok&&current(req.gen)){if(req.p.source!=Source::Composer||!melody(req.p.tune,m))melody(builtin(req.p.preset),m);render(dev,m,req.gen);}
          if(current(req.gen))dev.drain([](void* c){return !current(*static_cast<uint32_t*>(c));},&req.gen);
          else dev.flush();
          dev.end();open=false;
        }
        if(current(req.gen))alertPlaying=false;
        bothy::fw::pm::hold(bothy::fw::pm::Hold::Game,false);continue;
      }
      auto desired=musicWanted.load();if(desired!=track){track=desired;step=pos=0;phase=0;}
      auto event=fxWanted.exchange(255);if(event!=255){fx=event;fxpos=0;fxphase=0;}
      if(alertPlaying.load())continue;
      if(!track&&!fx){close();continue;}
      if(!prepare()){fx=0;vTaskDelay(pdMS_TO_TICKS(250));continue;}
      const Step* notes=track==1?trail:track==2?rebound:stack;
      size_t count=track==1?sizeof trail/sizeof *trail:track==2?sizeof rebound/sizeof *rebound:sizeof stack/sizeof *stack;
      int16_t pcm[160]{};
      constexpr float k=6.28318530718f/8000.0f;
      for(auto& sample:pcm){
        float v=0;
        if(track){auto n=notes[step];unsigned total=n.ms*8;
          if(n.hz){phase+=k*n.hz;if(phase>=6.2831853f)phase-=6.2831853f;
             auto envelope=std::min(1.0f,std::min(pos/48.0f,(total-pos)/120.0f));v=3400*envelope*(0.78f*std::sin(phase)+0.16f*std::sin(2*phase)+0.06f*std::sin(3*phase));}
          if(++pos>=total){pos=0;step=(step+1)%count;}}
        if(fx){unsigned duration=fx==4?240:fx==3?1760:fx==2?960:320;
          unsigned hz=fx==4?1047:fx==3?(fxpos<800?330:220):fx==2?(fxpos<480?523:784):440;
          fxphase+=k*hz;if(fxphase>=6.2831853f)fxphase-=6.2831853f;
          auto envelope=std::min(1.0f,std::min(fxpos/24.0f,(duration-fxpos)/48.0f));v+=8300*envelope*std::sin(fxphase);
          if(++fxpos>=duration)fx=0;}
        sample=int16_t(v);
      }
      if(dev.write(pcm,160)!=160){Serial.println("[audio] I2S write failed");dev.end();open=false;fx=0;vTaskDelay(pdMS_TO_TICKS(100));}
    }
}
bool ensure(){
    if(queue)return true;
    queue=xQueueCreate(1,sizeof(Request));if(!queue)return false;
    if(xTaskCreate(toneTask,"audio-cues",6144,nullptr,1,nullptr)!=pdPASS){vQueueDelete(queue);queue=nullptr;return false;}
    return true;
}
}
void bothyGameTone(uint8_t event){
    if(event&&alertPlaying.load())return;
    if(event&&!ensure())return;
    fxWanted=event;
}
void bothyGameMusic(uint8_t track){
    if(track>3)return;
    if(track&&!ensure())return;
    musicWanted=track;
}
bool bothyAlertAudio(const bothy::notify::Profile& p){
    if(!ensure())return false;
    alertPlaying=true;Request r;r.p=p;r.alert=true;r.gen=++generation;xQueueOverwrite(queue,&r);return true;
}
void bothyStopAlertAudio(){++generation;alertPlaying=false;}
bool bothyAlertAudioPlaying(){return alertPlaying.load();}
