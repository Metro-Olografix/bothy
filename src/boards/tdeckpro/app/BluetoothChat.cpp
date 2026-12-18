// Bothy private, one-hop BLE GATT chat. Not Bitchat or PictoChat compatible.
// ESP-IDF NimBLE, LE Secure Connections authenticated numeric comparison.
// All remote payloads are bounded and presented as data, never executed.
#include "BluetoothChat.h"
#include "BluetoothStartup.h"
#include "ui/Text.h"
#include "ui/BtFileCodec.h"
#include <deque>
#include <Arduino.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_bt.h>
#include <esp_pm.h>
#include <esp_log.h>
#include <esp_system.h>
#include <atomic>
#include <mutex>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include "sdkconfig.h"
#ifdef CONFIG_BT_NIMBLE_ENABLED
extern "C" {
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_id.h"
#include "host/util/util.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
void ble_store_config_init(void);
}
namespace bothy::fw::btchat {
namespace {
using bt::Phase;
const ble_uuid128_t service=BLE_UUID128_INIT(0x91,0x68,0x43,0x5e,0x8d,0xc0,0x4c,0x84,0x98,0x12,0xd1,0x40,0x2a,0x6a,0x59,0x70);
const ble_uuid128_t characteristic=BLE_UUID128_INIT(0x92,0x68,0x43,0x5e,0x8d,0xc0,0x4c,0x84,0x98,0x12,0xd1,0x40,0x2a,0x6a,0x59,0x70);
std::mutex guard;bt::Snapshot state;
struct Found{ble_addr_t addr;bt::Peer peer;uint32_t seen;};
std::vector<Found> found;
bool stopping=false,marked=false;
std::atomic<bool> hostExited{true};
bool init=false,synced=false,active=false,central=false,reading=false,writing=false,connecting=false,secure=false,starting=false,failed=false,background=false;
uint8_t ownType=0;uint16_t conn=BLE_HS_CONN_HANDLE_NONE,remote=0,local=0;
uint32_t lastScan=0,lastRead=0,pairSince=0;std::string name="Bothy",pending;
bt::FileTransfer received;std::deque<std::string> outgoing;
constexpr unsigned maxPeers=12,maxLines=24,maxPayload=120;
void bump(){++state.revision;}
void phase(Phase v){if(state.phase!=v){state.phase=v;bump();}}
std::string id(const ble_addr_t& a){
 char b[24];std::snprintf(b,sizeof b,"%02X:%02X:%02X:%02X:%02X:%02X/%u",a.val[5],a.val[4],a.val[3],a.val[2],a.val[1],a.val[0],unsigned(a.type));return b;
}
bool auth(uint16_t c){ble_gap_conn_desc d{};return ble_gap_conn_find(c,&d)==0&&d.sec_state.encrypted&&d.sec_state.authenticated&&d.sec_state.key_size==16;}
void append(std::string msg,bool out){
 if(state.lines.size()>=maxLines)state.lines.erase(state.lines.begin());
 state.lines.push_back({bothy::text::sanitizeUntrusted(msg,maxPayload),out});if(!out)++state.incoming;bump();
}
void bonds(){
 std::array<ble_addr_t,12> a{};int n=0;if(ble_store_util_bonded_peers(a.data(),&n,a.size()))return;
 std::lock_guard<std::mutex> l(guard);state.bonds.clear();for(int i=0;i<n;++i)state.bonds.push_back({id(a[i]),id(a[i]),0,true});bump();
}
void fileStatus(){bool sending=!outgoing.empty();if(state.fileReady!=received.ready||state.fileSending!=sending){state.fileReady=received.ready;state.fileName=received.ready?received.name:"";state.fileSize=received.ready?received.data.size():0;state.fileSending=sending;bump();}}
bool receive(const std::string& f){if(f.empty())return false;if(uint8_t(f[0])==1&&f.size()>1){append(f.substr(1),false);return true;}bool was=received.ready;bool ok=received.accept(f);if(ok&&received.ready&&!was)++state.incoming;fileStatus();return ok;}
void sent(){if(!pending.empty()&&uint8_t(pending[0])==1)append(pending.substr(1),true);else if(!outgoing.empty()){outgoing.pop_front();fileStatus();}pending.clear();}
void clearLink(){
 conn=BLE_HS_CONN_HANDLE_NONE;remote=0;secure=central=reading=writing=connecting=false;
 pending.clear();outgoing.clear();received.clear();fileStatus();state.compare=-1;state.maxText=0;state.peer.clear();state.lines.clear();bump();
}
int access(uint16_t c,uint16_t,ble_gatt_access_ctxt* ctxt,void*){
 std::lock_guard<std::mutex> l(guard);
 if(!active||c!=conn||!secure)return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
 if(ctxt->op==BLE_GATT_ACCESS_OP_WRITE_CHR){
  unsigned n=OS_MBUF_PKTLEN(ctxt->om);if(n<1||n>maxPayload+1)return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  char b[maxPayload+1];if(os_mbuf_copydata(ctxt->om,0,n,b)||!receive(std::string(b,n)))return BLE_ATT_ERR_VALUE_NOT_ALLOWED;return 0;
 }
 if(ctxt->op==BLE_GATT_ACCESS_OP_READ_CHR){
  if(pending.empty()&&!outgoing.empty())pending=outgoing.front();
  if(pending.empty())return 0;
  if(os_mbuf_append(ctxt->om,pending.data(),pending.size()))return BLE_ATT_ERR_INSUFFICIENT_RES;
  sent();return 0;
 }
 return BLE_ATT_ERR_UNLIKELY;
}
ble_gatt_chr_def chars[2]{};
ble_gatt_svc_def svcs[2]{};
int onRead(uint16_t c,const ble_gatt_error* err,ble_gatt_attr* attr,void*){
 std::lock_guard<std::mutex> l(guard);if(c!=conn)return 0;reading=false;
 if(!err->status&&attr&&attr->om&&secure&&active){
  size_t n=OS_MBUF_PKTLEN(attr->om);char b[maxPayload+1];
  if(n>=1&&n<=sizeof b&&!os_mbuf_copydata(attr->om,0,n,b))receive(std::string(b,n));
 }
 return 0;
}
int onWrite(uint16_t c,const ble_gatt_error* err,ble_gatt_attr*,void*){
 std::lock_guard<std::mutex> l(guard);if(c!=conn)return 0;writing=false;
 if(!err->status&&active&&secure&&!pending.empty())sent();else {outgoing.clear();pending.clear();fileStatus();}bump();return 0;
}
int onChr(uint16_t c,const ble_gatt_error* err,const ble_gatt_chr* chr,void*){
 auto mtu=ble_att_mtu(c);
 std::lock_guard<std::mutex> l(guard);if(c!=conn)return 0;
 if(!err->status&&chr){remote=chr->val_handle;state.maxText=mtu>=4?std::min<unsigned>(maxPayload,mtu-4):0;phase(Phase::Connected);}
 else if(err->status==BLE_HS_EDONE&&!remote){phase(Phase::Error);}
 return 0;
}
int onMtu(uint16_t c,const ble_gatt_error*,uint16_t,void*){
 if(ble_gattc_disc_chrs_by_uuid(c,1,0xffff,&characteristic.u,onChr,nullptr)){
  std::lock_guard<std::mutex> l(guard);phase(Phase::Error);
 }
 return 0;
}
int event(ble_gap_event* e,void*){
 switch(e->type){
 case BLE_GAP_EVENT_DISC:{
  ble_hs_adv_fields f{};if(ble_hs_adv_parse_fields(&f,e->disc.data,e->disc.length_data))break;
  bool match=false;for(int i=0;i<f.num_uuids128;++i)if(ble_uuid_cmp(&f.uuids128[i].u,&service.u)==0)match=true;
  std::lock_guard<std::mutex> l(guard);if(!active)return 0;
  const auto addr=e->disc.addr;auto k=id(addr);auto it=std::find_if(found.begin(),found.end(),[&](const Found& x){return x.peer.id==k;});
  if(!match&&(it==found.end()||!f.name_is_complete||!f.name_len))break;
  std::string n=f.name_len&&f.name?bothy::text::sanitizeUntrusted(std::string(reinterpret_cast<const char*>(f.name),f.name_len),29):k;
  if(it==found.end()){if(found.size()>=maxPeers)break;found.push_back({addr,{k,n,e->disc.rssi,false},millis()});}
  else {it->seen=millis();if(!f.name_is_complete||n==it->peer.name)return 0;it->peer.name=n;}
  state.nearby.clear();for(auto& x:found)state.nearby.push_back(x.peer);bump();break;
 }
 case BLE_GAP_EVENT_CONNECT:{
  uint16_t c=e->connect.conn_handle;bool start=false;ble_gap_conn_desc d{};const bool foundConn=!e->connect.status&&!ble_gap_conn_find(c,&d);
  {std::lock_guard<std::mutex> l(guard);connecting=false;
   if(e->connect.status){clearLink();if(background){active=false;background=false;}phase(active?Phase::Discovering:Phase::Off);break;}
   if(active&&!background&&conn==BLE_HS_CONN_HANDLE_NONE){conn=c;
     if(foundConn){central=d.role==BLE_GAP_ROLE_MASTER;state.peer=id(d.peer_id_addr);for(auto& f:found)if(f.peer.id==state.peer){state.peer=f.peer.name;break;}}
     phase(Phase::Pairing);pairSince=millis();start=true;}
  }
  if(!start){ble_gap_terminate(c,BLE_ERR_REM_USER_CONN_TERM);break;}
  if(ble_gap_disc_active())ble_gap_disc_cancel();
  if(ble_gap_adv_active())ble_gap_adv_stop();
  ble_gap_security_initiate(c);break;
 }
 case BLE_GAP_EVENT_PASSKEY_ACTION:{
  if(e->passkey.params.action!=BLE_SM_IOACT_NUMCMP){ble_gap_terminate(e->passkey.conn_handle,BLE_ERR_REM_USER_CONN_TERM);break;}
  std::lock_guard<std::mutex> l(guard);if(active&&conn==e->passkey.conn_handle&&e->passkey.params.numcmp<=999999){state.compare=int32_t(e->passkey.params.numcmp);phase(Phase::Pairing);bump();}
  break;
 }
 case BLE_GAP_EVENT_ENC_CHANGE:{
  uint16_t c=e->enc_change.conn_handle;bool client=false,ok=false;const bool authenticated=!e->enc_change.status&&auth(c);const auto mtu=ble_att_mtu(c);
  {std::lock_guard<std::mutex> l(guard);ok=active&&c==conn&&authenticated;
    if(ok){secure=true;state.compare=-1;client=central;
      state.maxText=mtu>=4?std::min<unsigned>(maxPayload,mtu-4):0;
      if(!client)phase(Phase::Connected);bump();}
  }
  if(!ok){ble_gap_terminate(c,BLE_ERR_REM_USER_CONN_TERM);break;}
  bonds();
  if(client&&ble_gattc_exchange_mtu(c,onMtu,nullptr))onMtu(c,nullptr,0,nullptr);
  break;
 }
 case BLE_GAP_EVENT_MTU:{
  const auto mtu=ble_att_mtu(e->mtu.conn_handle);
  std::lock_guard<std::mutex> l(guard);
  if(e->mtu.conn_handle==conn&&secure){state.maxText=mtu>=4?std::min<unsigned>(maxPayload,mtu-4):0;bump();}break;
 }
 case BLE_GAP_EVENT_DISCONNECT:{
  std::lock_guard<std::mutex> l(guard);clearLink();if(background){active=false;background=false;}phase(active?Phase::Discovering:Phase::Off);break;
 }
 default:break;
 }
 return 0;
}
void hostTask(void*){nimble_port_run();hostExited.store(true);vTaskDelete(nullptr);}
void onSync(){
 Serial.println("[bt] host sync");
 uint8_t t=0;int rc=ble_hs_util_ensure_addr(0);
 if(!rc)rc=ble_hs_id_infer_auto(0,&t);
 if(rc){std::lock_guard<std::mutex> l(guard);active=false;failed=true;state.failure=4;state.errorCode=rc;phase(Phase::Error);Serial.printf("[bt] address initialization: %d\n",rc);return;}
 {std::lock_guard<std::mutex> l(guard);ownType=t;synced=true;phase(failed?Phase::Error:active?Phase::Discovering:Phase::Off);}
 bonds();
}
void onReset(int reason){std::lock_guard<std::mutex> l(guard);synced=false;active=false;failed=true;clearLink();state.failure=5;state.errorCode=reason;phase(Phase::Error);Serial.printf("[bt] stack reset %d\n",reason);}
int start(){
 // Use the supported all-in-one initializer: IDF also resets its
 // STATIC_TO_DYNAMIC port state before controller init on subsequent attempts.
 Serial.println("[bt] controller/host init");
 int rc=nimble_port_init();if(rc!=ESP_OK){Serial.printf("[bt] controller status %d\n",int(esp_bt_controller_get_status()));return rc;}
 Serial.printf("[bt] controller and host initialized, internal free %u\n",unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)));
 ble_hs_cfg.sync_cb=onSync;ble_hs_cfg.reset_cb=onReset;
 ble_hs_cfg.sm_io_cap=BLE_SM_IO_CAP_DISP_YES_NO;
 ble_hs_cfg.sm_bonding=1;ble_hs_cfg.sm_mitm=1;ble_hs_cfg.sm_sc=1;
 ble_hs_cfg.sm_our_key_dist=BLE_SM_PAIR_KEY_DIST_ENC|BLE_SM_PAIR_KEY_DIST_ID;
 ble_hs_cfg.sm_their_key_dist=BLE_SM_PAIR_KEY_DIST_ENC|BLE_SM_PAIR_KEY_DIST_ID;
 ble_hs_cfg.store_status_cb=ble_store_util_status_rr;
 ble_svc_gap_init();ble_svc_gatt_init();ble_att_set_preferred_mtu(185);
 chars[0].uuid=&characteristic.u;chars[0].access_cb=access;chars[0].val_handle=&local;
 chars[0].min_key_size=16;
 chars[0].flags=BLE_GATT_CHR_F_READ|BLE_GATT_CHR_F_WRITE|BLE_GATT_CHR_F_READ_ENC|BLE_GATT_CHR_F_WRITE_ENC|BLE_GATT_CHR_F_READ_AUTHEN|BLE_GATT_CHR_F_WRITE_AUTHEN;
 svcs[0].type=BLE_GATT_SVC_TYPE_PRIMARY;svcs[0].uuid=&service.u;svcs[0].characteristics=chars;
 if((rc=ble_gatts_count_cfg(svcs))||(rc=ble_gatts_add_svcs(svcs))){nimble_port_deinit();return rc;}
 ble_store_config_init();
 // Same host priority/core as ESP-IDF, but checked task allocation and
 // more stack for C++ GATT callbacks. Never use the aborting wrapper.
 hostExited=false;
 if(xTaskCreatePinnedToCore(hostTask,"nimble_host",8192,nullptr,configMAX_PRIORITIES-4,nullptr,CONFIG_BT_NIMBLE_PINNED_TO_CORE)!=pdPASS){
    hostExited=true;nimble_port_deinit();return -3;
 }
 return 0;
}
// Mark before invoking the stack, not after. A reset during initialization or
// a live session quarantines the next attempt. Early idle preparation requires explicit BT permission.

bool marker(bool value){Preferences p;if(!p.begin("bothy_btguard",false))return false;
 if(value&&p.putUInt("generation",guardGeneration)!=sizeof(uint32_t))return false;
 return p.putBool("pending",value)==1;}
bool previousAttempt(){Preferences p;if(!p.begin("bothy_btguard",false))return true;return quarantinedAttempt(p.getUInt("generation",0),p.getBool("pending",false));}
void initialize(){
 const auto free=heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
 const auto largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
 const auto dma=heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA), dmaLargest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA);
 Serial.printf("[bt] startup heap %u, largest %u, DMA %u/%u core %d\n",unsigned(free),unsigned(largest),unsigned(dma),unsigned(dmaLargest),xPortGetCoreID());
 // The old build reached a silent panic at 22 KiB free / 9.5 KiB
 // contiguous. Require a substantially larger working set before engaging
 // the vendor controller, with room for its internal task and host task.
 // This is a conservative safety gate, not a measured controller minimum.
 const bool enough=sufficientStartupHeap(free,largest);
 const bool heapOk=enough&&heap_caps_check_integrity(MALLOC_CAP_INTERNAL,true);
 if(enough&&!heapOk)Serial.println("[bt] internal heap failed integrity check; controller not started");
 esp_pm_lock_handle_t cpu=nullptr,apb=nullptr;
 int rc=ESP_ERR_NO_MEM;
 if(heapOk){
  if(esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX,0,"bt-init-cpu",&cpu)==ESP_OK&&esp_pm_lock_create(ESP_PM_APB_FREQ_MAX,0,"bt-init-apb",&apb)==ESP_OK){
   esp_pm_lock_acquire(cpu);esp_pm_lock_acquire(apb);
   rc=start();esp_pm_lock_release(apb);esp_pm_lock_release(cpu);
  }
  if(apb)esp_pm_lock_delete(apb);if(cpu)esp_pm_lock_delete(cpu);
 }
 {std::lock_guard<std::mutex> l(guard);init=rc==0;starting=false;
  if(rc){failed=true;active=false;state.recoverable=(enough&&heapOk&&rc==-3)||!enough;state.failure=!enough?1:!heapOk?7:rc==-3?3:2;state.errorCode=rc;state.heapFree=free;state.heapLargest=largest;phase(Phase::Error);Serial.printf("[bt] initialization failed: %d\n",rc);}}
 if(rc){std::lock_guard<std::mutex> l(guard);marker(false);marked=false;}
}
void initTask(void*){initialize();vTaskDelete(nullptr);}

}
void prepare(){
 {std::lock_guard<std::mutex> l(guard);if(init||starting||failed)return;
  const auto reset=esp_reset_reason();
  const bool abnormal=reset==ESP_RST_PANIC||reset==ESP_RST_INT_WDT||reset==ESP_RST_TASK_WDT||reset==ESP_RST_WDT;
  if(previousAttempt()||abnormal){
   // A controller left idle could crash outside an active-session marker.
   // Do not automatically start again after any panic/watchdog. A confirmed
   // restart clears quarantine and prepares on a normal boot.
   state.quarantined=true;marker(true);phase(Phase::Error);
   Serial.printf("[bt] automatic preparation quarantined (reset %d)\n",int(reset));return;
  }
  if(!marker(true)){state.failure=6;phase(Phase::Error);return;}
  marked=true;starting=true;phase(Phase::Starting);}
 Serial.println("[bt] preparing idle stack before UI/mesh/modem");
 if(xTaskCreatePinnedToCore(initTask,"bt-init",8192,nullptr,2,nullptr,CONFIG_BT_CTRL_PINNED_TO_CORE)!=pdPASS){
  std::lock_guard<std::mutex> l(guard);starting=false;failed=true;state.recoverable=true;state.failure=3;phase(Phase::Error);marker(false);marked=false;return;
 }
 // Yield to the controller/host task; no discovery is started here.
 for(unsigned i=0;i<500&&initializing();++i)delay(20);
}
void session(bool enabled,const std::string& label){
 bool launch=false,stop=false;
 {std::lock_guard<std::mutex> l(guard);
  if(stopping)return;
  if(enabled){
   if(active){background=false;return;}
   if(starting)return;if(failed){phase(Phase::Error);return;}
   if(!init&&(state.quarantined||previousAttempt())){state.quarantined=true;phase(Phase::Error);bump();return;}
   if(!marked&&!marker(true)){state.failure=6;phase(Phase::Error);return;}
   marked=true;
   active=true;background=false;name=bothy::text::sanitizeUntrusted(label,29);if(name.empty())name="Bothy";
   phase(synced?Phase::Discovering:Phase::Starting);
   if(!init){starting=true;launch=true;}
  }else{
   active=false;background=false;secure=false;outgoing.clear();received.clear();fileStatus();
   state.lines.clear();state.compare=-1;state.nearby.clear();found.clear();phase(Phase::Off);stop=init&&synced;
  }
 }
 if(launch&&xTaskCreatePinnedToCore(initTask,"bt-init",8192,nullptr,2,nullptr,CONFIG_BT_CTRL_PINNED_TO_CORE)!=pdPASS){
  std::lock_guard<std::mutex> l(guard);starting=false;active=false;failed=true;state.recoverable=true;state.failure=3;phase(Phase::Error);marker(false);marked=false;
 }
 if(stop){
  if(ble_gap_disc_active())ble_gap_disc_cancel();if(ble_gap_adv_active())ble_gap_adv_stop();
  disconnect();
 }
}
void backgroundSession(){
 bool keep=false;{std::lock_guard<std::mutex> l(guard);keep=active&&secure&&conn!=BLE_HS_CONN_HANDLE_NONE;if(keep)background=true;}
 if(!keep)session(false,"");
}
bool initializing(){std::lock_guard<std::mutex> l(guard);return starting;}
bool retry(){
 std::lock_guard<std::mutex> l(guard);
 if(starting||init||(!state.quarantined&&!state.recoverable))return false;
 if(!marker(false))return false;
 state.quarantined=false;state.recoverable=false;state.failure=0;state.errorCode=0;marked=false;failed=false;phase(Phase::Off);bump();return true;
}
void poll(){
 // Keep the host initialized but radio-idle between sessions. Repeated
 // teardown raced reentry and silently lost the next discovery request.
 bool idle=false;
 {std::lock_guard<std::mutex> l(guard);idle=init&&synced&&!active;}
 if(idle){
   if(ble_gap_disc_active())ble_gap_disc_cancel();
   if(ble_gap_adv_active())ble_gap_adv_stop();
   const bool radioIdle=!ble_gap_disc_active()&&!ble_gap_adv_active();
   std::lock_guard<std::mutex> l(guard);
   if(!active&&marked&&conn==BLE_HS_CONN_HANDLE_NONE&&!connecting&&radioIdle){if(marker(false))marked=false;}
   return;
 }
 bool go=false;uint16_t c;bool client=false;uint16_t attr=0;std::string label;bool timeout=false;
 {std::lock_guard<std::mutex> l(guard);if(!active||!init||!synced||stopping)return;
  c=conn;client=central;attr=remote;label=name;go=c==BLE_HS_CONN_HANDLE_NONE&&!connecting&&!background;
  if(state.phase==Phase::Pairing&&millis()-pairSince>30000)timeout=true;
  if(go){
   auto n=found.size();found.erase(std::remove_if(found.begin(),found.end(),[](auto& f){return millis()-f.seen>20000;}),found.end());
   if(found.size()!=n){state.nearby.clear();for(auto& x:found)state.nearby.push_back(x.peer);bump();}
  }
 }
 if(timeout){disconnect();return;}
 if(go){
  if(!ble_gap_adv_active()){
   ble_hs_adv_fields f{};f.flags=BLE_HS_ADV_F_DISC_GEN|BLE_HS_ADV_F_BREDR_UNSUP;f.uuids128=&service;f.num_uuids128=1;f.uuids128_is_complete=1;
   auto shortName=bothy::text::sanitizeUntrusted(label,8);
   f.name=reinterpret_cast<const uint8_t*>(shortName.data());f.name_len=shortName.size();f.name_is_complete=shortName==label;
   ble_hs_adv_fields response{};response.name=reinterpret_cast<const uint8_t*>(label.data());response.name_len=label.size();response.name_is_complete=1;
   ble_gap_adv_params p{};p.conn_mode=BLE_GAP_CONN_MODE_UND;p.disc_mode=BLE_GAP_DISC_MODE_GEN;
   int rc=ble_gap_adv_set_fields(&f);if(!rc)rc=ble_gap_adv_rsp_set_fields(&response);if(!rc)rc=ble_gap_adv_start(ownType,nullptr,BLE_HS_FOREVER,&p,event,nullptr);if(rc){std::lock_guard<std::mutex> l(guard);if(state.errorCode!=rc){state.errorCode=rc;bump();Serial.printf("[bt] advertising: %d\n",rc);}}
  }
  if(!ble_gap_disc_active()&&millis()-lastScan>1500){
   lastScan=millis();ble_gap_disc_params p{};p.passive=0;p.filter_duplicates=1;
   p.itvl=0x70;p.window=0x30;int rc=ble_gap_disc(ownType,7000,&p,event,nullptr);if(rc){std::lock_guard<std::mutex> l(guard);if(state.errorCode!=rc){state.errorCode=rc;bump();Serial.printf("[bt] discovery: %d\n",rc);}}else if(ble_gap_adv_active()){std::lock_guard<std::mutex> l(guard);if(state.errorCode){state.errorCode=0;bump();}}
  }
 }else if(client&&attr){
  bool readNow=false,writeNow=false;std::string frame;
  {std::lock_guard<std::mutex> l(guard);if(secure&&!reading&&!writing){if(!outgoing.empty()&&pending.empty()){pending=outgoing.front();frame=pending;writing=true;writeNow=true;}else if(millis()-lastRead>500){reading=true;lastRead=millis();readNow=true;}}}
  if(writeNow&&ble_gattc_write_flat(c,attr,frame.data(),frame.size(),onWrite,nullptr)){std::lock_guard<std::mutex> l(guard);writing=false;pending.clear();outgoing.clear();fileStatus();}
  if(readNow&&ble_gattc_read(c,attr,onRead,nullptr)){std::lock_guard<std::mutex> l(guard);reading=false;}
 }
}
bt::Snapshot snapshot(){std::lock_guard<std::mutex> l(guard);return state;}
bt::Phase currentPhase(){std::lock_guard<std::mutex> l(guard);return stopping&&!failed?bt::Phase::Starting:state.phase;}
uint32_t incomingCount(){std::lock_guard<std::mutex> l(guard);return state.incoming;}
void connect(const std::string& key){
 ble_addr_t a{};bool ok=false;
 {std::lock_guard<std::mutex> l(guard);if(!active||background||!init||!synced||connecting||conn!=BLE_HS_CONN_HANDLE_NONE)return;
  for(auto& f:found)if(f.peer.id==key){a=f.addr;ok=true;break;}
  if(ok){connecting=true;phase(Phase::Connecting);}}
 if(!ok)return;
 if(ble_gap_disc_active())ble_gap_disc_cancel();if(ble_gap_adv_active())ble_gap_adv_stop();
 if(ble_gap_connect(ownType,&a,12000,nullptr,event,nullptr)){std::lock_guard<std::mutex> l(guard);connecting=false;phase(Phase::Discovering);}
}
void confirm(bool accept){
 uint16_t c;{std::lock_guard<std::mutex> l(guard);if(state.compare<0||!active)return;c=conn;state.compare=-1;bump();}
 ble_sm_io io{};io.action=BLE_SM_IOACT_NUMCMP;io.numcmp_accept=accept;ble_sm_inject_io(c,&io);
}
void forget(const std::string& key){
 {std::lock_guard<std::mutex> l(guard);if(!init||!synced||stopping)return;}
 std::array<ble_addr_t,12> a{};int n=0;if(ble_store_util_bonded_peers(a.data(),&n,a.size()))return;
 for(int i=0;i<n;++i)if(id(a[i])==key)ble_store_util_delete_peer(&a[i]);
 bonds();
}
void disconnect(){
 uint16_t c;bool cancel;{std::lock_guard<std::mutex> l(guard);c=conn;cancel=connecting;secure=false;pending.clear();outgoing.clear();fileStatus();}
 if(cancel)ble_gap_conn_cancel();if(c!=BLE_HS_CONN_HANDLE_NONE)ble_gap_terminate(c,BLE_ERR_REM_USER_CONN_TERM);
}
bool send(const std::string& message){
 uint16_t c,attr;bool client;std::string frame;
 {std::lock_guard<std::mutex> l(guard);
  if(!active||!secure||state.phase!=Phase::Connected||message.empty()||message.size()>state.maxText||!pending.empty()||!outgoing.empty()||writing||reading)return false;
  frame=std::string(1,1)+message;pending=frame;c=conn;attr=remote;client=central;
  if(client)writing=true;
 }
 if(client&&ble_gattc_write_flat(c,attr,frame.data(),frame.size(),onWrite,nullptr)){
  std::lock_guard<std::mutex> l(guard);writing=false;pending.clear();return false;
 }
 return true;
}
bool sendFile(const std::string& name,const std::string& data){std::lock_guard<std::mutex> l(guard);if(!active||!secure||state.phase!=Phase::Connected||!pending.empty()||!outgoing.empty())return false;auto f=bt::frames(name,data,state.maxText+1);if(f.empty())return false;for(auto& x:f)outgoing.push_back(std::move(x));fileStatus();return true;}
bool receivedFile(std::string& n,std::string& d){std::lock_guard<std::mutex> l(guard);if(!received.ready)return false;n=received.name;d=received.data;return true;}
void discardFile(){std::lock_guard<std::mutex> l(guard);received.clear();fileStatus();}
}
#else
namespace bothy::fw::btchat {
void prepare(){}
void session(bool,const std::string&){}void backgroundSession(){}bool retry(){return false;}bool initializing(){return false;}void poll(){}bt::Snapshot snapshot(){return {};}bt::Phase currentPhase(){return bt::Phase::Off;}uint32_t incomingCount(){return 0;}
void connect(const std::string&){}void confirm(bool){}void forget(const std::string&){}void disconnect(){}bool send(const std::string&){return false;}
bool sendFile(const std::string&,const std::string&){return false;}bool receivedFile(std::string&,std::string&){return false;}void discardFile(){}
}
#endif
