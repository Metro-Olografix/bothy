#include "../I18n.h"
#include "../Shell.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"
#include <cstdio>

namespace bothy::ui::apps {
namespace {
class LoraApps final: public PagedApp {
public:
 const char* id() const override{return "lora";}
 const char* name() const override{return "LoRa";}
 const char* icon() const override{return LV_SYMBOL_WIFI;}
 char shortcut() const override{return 'r';}
 uint32_t badge()const override{uint32_t n=shell::model().rrc.unreadTotal();for(auto& c:shell::model().conversations)if(c.kind==model::Kind::Lxmf)n+=c.unread;return n;}
protected:
 void build(lv_obj_t* root,const Page& page)override{
  auto* pg=w::page(root);w::header(pg,"LoRa");body_=w::scrollBody(pg);
  if(page.kind==1){auto* field=w::textarea(body_,TR("Name override"),true);lv_textarea_set_max_length(field,16);lv_textarea_set_text(field,shell::model().settings.lxmf_name.c_str());w::label(body_,TR("Leave blank to use the device name."));
   w::button(w::buttonRow(body_),TR("Save"),[this,field]{std::string value=lv_textarea_get_text(field);if(!usbconfig::name(value)){shell::toast(TR("Invalid name"),TR("Use up to 16 characters."));return;}shell::model().settings.lxmf_name=value;shell::settingsChanged();onBack();});return;}

  w::iconRow(body_,0xE118,TR("LXMF Direct"),TR("Private messages"),LV_SYMBOL_RIGHT,[]{shell::openApp("lxmf");});
  w::iconRow(body_,0xE119,TR("RRC Chat"),TR("Chat rooms"),LV_SYMBOL_RIGHT,[]{shell::openApp("rrc");});
  w::iconRow(body_,0xE11A,TR("LXMF node"),TR("Announce and network status"),LV_SYMBOL_RIGHT,[]{shell::openApp("mesh");});
  w::row(body_,TR("LXMF name"),shell::model().settings.nameFor(shell::model().settings.lxmf_name),LV_SYMBOL_RIGHT,[this]{push(1);});
 }
};
class Nearby final:public PagedApp {
 uint32_t revision_=~0u;std::string draft_;
 void start(){auto& s=shell::model().settings;if(s.radio_silence||!s.bluetooth_on)return;shell::backend().btSession(true);}
public:
 const char* id()const override{return "btchat";}
 const char* name()const override{return TR("BT Chat");}
 const char* icon()const override{return LV_SYMBOL_BLUETOOTH;}
 char shortcut()const override{return 'b';}
 void onStart(lv_obj_t* root)override{PagedApp::onStart(root);shell::defer([this]{if(isOpen())start();});}
 void onPause()override{shell::backend().btBackground();draft_.clear();}
 void onResume()override{if(isOpen())start();PagedApp::onResume();}
 void onStop()override{shell::backend().btBackground();draft_.clear();PagedApp::onStop();}
 void tick(uint32_t now)override{auto s=shell::backend().btSnapshot();if(top().kind==0&&revision_!=s.revision&&!w::modalOpen()){revision_=s.revision;invalidate();}PagedApp::tick(now);}
 bool onBack()override{if(top().kind==1){auto r=PagedApp::onBack();start();return r;}auto s=shell::backend().btSnapshot();if(s.phase==bt::Phase::Connected||s.phase==bt::Phase::Pairing||s.phase==bt::Phase::Connecting){shell::backend().btDisconnect();draft_.clear();return true;}return false;}
protected:
 void build(lv_obj_t* root,const Page& page)override{
  auto s=shell::backend().btSnapshot();auto* pg=w::page(root);
  w::header(pg,TR("BT Chat"),page.kind==0&&s.phase!=bt::Phase::Connected?TR("Name"):nullptr,[this]{shell::backend().btBackground();push(1);});body_=w::scrollBody(pg);
  if(page.kind==1){auto* f=w::textarea(body_,TR("Name override"),true);lv_textarea_set_max_length(f,16);lv_textarea_set_text(f,shell::model().settings.bt_name.c_str());w::label(body_,TR("Leave blank to use the device name."));w::button(w::buttonRow(body_),TR("Save"),[this,f]{std::string name=lv_textarea_get_text(f);if(!usbconfig::name(name)){shell::toast(TR("Invalid name"),TR("Use up to 16 characters."));return;}shell::model().settings.bt_name=name;shell::settingsChanged();onBack();});return;}
  if(shell::model().settings.radio_silence){w::label(body_,TR("Radio silence is active."));return;}
  if(s.phase==bt::Phase::Connected){
   w::row(body_,TR("Connected securely"),s.peer,TR("Disconnect"),[]{shell::backend().btDisconnect();});
   if(s.fileReady){w::row(body_,s.fileName,std::to_string(s.fileSize)+" B","",{});auto* actions=w::buttonRow(body_);w::button(actions,TR("Discard"),[]{shell::backend().btDiscardFile();});w::button(actions,TR("Save to SD"),[]{if(!shell::backend().btSaveFile())shell::toast(TR("Cannot save file"),TR("Check SD card or existing filename."));});}
   if(s.fileSending)w::label(body_,TR("Sending file…"),theme::kFontSmall);
   else w::button(w::buttonRow(body_),TR("Send file"),[]{auto files=shell::backend().btFiles();if(files.empty()){shell::toast(TR("No files"),TR("Put a file up to 4 KB in /bothy/bt-outbox."));return;}std::vector<std::pair<std::string,w::Fn>> choices;for(auto& file:files)choices.emplace_back(file,[file]{if(!shell::backend().btSendFile(file))shell::toast(TR("Try again"),TR("File or link unavailable."));});w::choose(TR("Send file"),choices);});
   for(auto& line:s.lines)w::row(body_,line.outgoing?TR("You"):TR("Peer"),line.text,"",{});
   auto* entry=w::textarea(body_,TR("Message"),false);lv_textarea_set_max_length(entry,s.maxText);lv_textarea_set_text(entry,draft_.c_str());
   w::on(entry,LV_EVENT_VALUE_CHANGED,[this,entry]{draft_=lv_textarea_get_text(entry);});
   w::button(w::buttonRow(body_),TR("Send"),[this,entry]{if(shell::backend().btSend(lv_textarea_get_text(entry))){draft_.clear();lv_textarea_set_text(entry,"");}else shell::toast(TR("Try again"),TR("Message too long or link busy."));},true);return;
  }
  if(s.phase==bt::Phase::Pairing&&s.compare>=0){
   char code[8];std::snprintf(code,sizeof code,"%06lu",static_cast<unsigned long>(s.compare%1000000));
   w::label(body_,TR("Verify the same code on both devices."));w::label(body_,code,theme::kFontTitle);
   auto* r=w::buttonRow(body_);w::button(r,TR("Reject"),[]{shell::backend().btConfirm(false);});w::button(r,TR("Pair"),[]{shell::backend().btConfirm(true);},true);return;
  }
  if(s.phase==bt::Phase::Connecting||s.phase==bt::Phase::Pairing){w::label(body_,TR("Connecting securely…"));w::button(w::buttonRow(body_),TR("Cancel"),[]{shell::backend().btDisconnect();});return;}
  if(s.phase==bt::Phase::Error){w::label(body_,TR("Bluetooth unavailable"));if(s.failure==1)w::label(body_,TR("Not enough internal memory")+std::string(": ")+std::to_string(s.heapFree/1024)+" KiB / "+std::to_string(s.heapLargest/1024)+" KiB");else if(s.failure==2)w::label(body_,TR("Bluetooth stack initialization failed"));else if(s.failure==3)w::label(body_,TR("Bluetooth task allocation failed"));else if(s.failure==4)w::label(body_,TR("Bluetooth address initialization failed"));else if(s.failure==5)w::label(body_,TR("Bluetooth controller reset"));else if(s.failure==6)w::label(body_,TR("Bluetooth recovery marker could not be saved"));else if(s.failure==7)w::label(body_,TR("Memory integrity check failed"));if(s.errorCode)w::label(body_,"BLE "+std::to_string(s.errorCode));if(s.quarantined||s.recoverable){if(s.quarantined)w::label(body_,TR("An earlier Bluetooth session ended unexpectedly."));w::button(w::buttonRow(body_),TR("Restart device"),[]{w::confirm(TR("Restart device"),TR("Prepare Bluetooth before starting other services?"),TR("Restart device"),[]{if(shell::backend().btRetry())shell::backend().restart();else w::notice(TR("Unavailable"),TR("Restart the device before retrying."));});});}else w::label(body_,TR("Restart the device before retrying."));return;}
  if(s.phase==bt::Phase::Off){w::button(w::buttonRow(body_),TR("Start discovery"),[this]{shell::defer([this]{if(!isOpen())return;shell::model().settings.bluetooth_on=true;shell::settingsChanged();start();});});return;}
  if(s.phase==bt::Phase::Starting){w::label(body_,TR("Starting Bluetooth…"));return;}
  w::section(body_,TR("Nearby Bothy devices"));
  if(s.nearby.empty())w::label(body_,TR("Searching…"),theme::kFontSmall);if(s.errorCode)w::label(body_,"BLE "+std::to_string(s.errorCode),theme::kFontSmall);
  for(auto& p:s.nearby)w::row(body_,p.name,p.id,std::to_string(p.rssi),[k=p.id]{shell::backend().btConnect(k);});
  if(!s.bonds.empty()){w::section(body_,TR("Paired devices"));for(auto& p:s.bonds)w::row(body_,p.name,"",TR("Forget"),[k=p.id]{w::confirm(TR("Forget device?"),k,TR("Forget"),[k]{shell::backend().btForget(k);});});}
 }
};
class EspNow final:public PagedApp {
 uint32_t rev=~0u;std::string draft;
public:
 const char* id()const override{return "espnow";}
 const char* name()const override{return "ESP-NOW";}
 const char* icon()const override{return LV_SYMBOL_WIFI;}
 char shortcut()const override{return 'e';}
 void onStop()override{shell::backend().espNowStop();draft.clear();PagedApp::onStop();}
 void onPause()override{shell::backend().espNowStop();draft.clear();}
 void onResume()override{invalidate();}
 void tick(uint32_t now)override{auto s=shell::backend().espNowSnapshot();if(top().kind==0&&s.revision!=rev){rev=s.revision;invalidate();}PagedApp::tick(now);}
protected:
 void build(lv_obj_t* root,const Page& p)override{
  auto* pg=w::page(root);auto state=shell::backend().espNowSnapshot();w::header(pg,"ESP-NOW",p.kind==0&&!state.active?TR("Name"):nullptr,[this]{push(1);});body_=w::scrollBody(pg);
  auto& cfg=shell::model().settings;
  if(p.kind==1){auto* f=w::textarea(body_,TR("Name override"),true);lv_textarea_set_max_length(f,16);lv_textarea_set_text(f,cfg.espnow_name.c_str());w::label(body_,TR("Leave blank to use the device name."));w::button(w::buttonRow(body_),TR("Save"),[this,f]{auto v=std::string(lv_textarea_get_text(f));if(!usbconfig::name(v)){shell::toast(TR("Invalid name"),TR("Use up to 16 characters."));return;}shell::model().settings.espnow_name=v;shell::settingsChanged();onBack();});return;}
  if(cfg.radio_silence){w::label(body_,TR("Radio silence is active."));return;}
  if(!cfg.wifiOn()){w::label(body_,TR("Enable Wi-Fi to use ESP-NOW."));w::button(w::buttonRow(body_),TR("Enable Wi-Fi"),[this]{shell::model().settings.wifi_on=true;shell::settingsChanged();invalidate();});return;}
  if(!state.active){
   w::label(body_,TR("Enter the same random room key on both devices. No Internet required."));
   auto* f=w::textarea(body_,TR("32 hex digits"),true);lv_textarea_set_max_length(f,32);lv_textarea_set_accepted_chars(f,"0123456789abcdefABCDEF");lv_textarea_set_password_mode(f,true);lv_textarea_set_password_show_time(f,0);
   w::button(w::buttonRow(body_),TR("Join"),[this,f]{auto key=std::string(lv_textarea_get_text(f));bool ok=shell::backend().espNowStart(key);std::fill(key.begin(),key.end(),0);lv_textarea_set_text(f,"");if(!ok)shell::toast(TR("Cannot join room"),TR("Check the key and Wi-Fi radio."));invalidate();},true);return;
  }
  w::row(body_,TR("Encrypted room"),TR("Channel ")+std::to_string(state.channel),TR("Leave"),[this]{shell::backend().espNowStop();draft.clear();invalidate();});
  for(auto& line:state.lines)w::row(body_,line.outgoing?TR("You"):line.name,line.text,"",{});
  auto* f=w::textarea(pg,TR("Message"),false);lv_obj_set_height(f,49);lv_textarea_set_max_length(f,espchat::MaxText);lv_textarea_set_text(f,draft.c_str());w::on(f,LV_EVENT_VALUE_CHANGED,[this,f]{draft=lv_textarea_get_text(f);});
  w::button(w::buttonRow(pg),TR("Send"),[this,f]{if(shell::backend().espNowSend(lv_textarea_get_text(f))){draft.clear();invalidate();}else shell::toast(TR("Try again"),TR("Message not sent."));},true);
 }
};
}
App* makeEspNow(){return new EspNow();}
App* makeLoraApps(){return new LoraApps();}
App* makeNearby(){return new Nearby();}
}
