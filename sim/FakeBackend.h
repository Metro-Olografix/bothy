// FakeBackend — stands in for the modem task, the Reticulum/LXMF core, the voice-note pipeline and the power manager,
// so every screen in src/ui can be exercised on the desktop. It simulates only features that are implemented below
// the UI (docs/10); deferred scope (Wi-Fi, gateway) and features with nothing behind them (notes, GNSS) are not
// simulated. The LTE data link follows the firmware's on-demand rules (src/net/DataPolicy.h, D25): a message LoRa
// cannot send (LoRa down or RX only) brings LTE up after the grace period and leaves over the simulated hub.
//
// Behaviour is scripted and deterministic (no randomness), with timings that only aim to feel plausible. Nothing
// here is a measurement; see docs/09 for what still has to be verified on hardware.
//  - "Base camp" is an echo bot: every LXMF message sent to it is answered after a few seconds.
//  - A message whose text contains "fail" fails.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "Backend.h"
#include "net/DataPolicy.h"
#include "net/LinkPolicy.h"

class FakeBackend final : public bothy::ui::Backend {
public:
    struct Boot {
        bool storage_ok = true;
        bool lora_ok = true;
        bool modem_ok = true;
    };
    struct Config {
        std::string pin = "";
        uint8_t font_pack=0;
        uint8_t font_size=1;
        bothy::i18n::Language language=bothy::i18n::Language::English;
        uint32_t auth_delay_ms=0; // simulated worker latency for regression tests
        bool seed = true;  // false = first-boot state: no conversations, contacts or call log
        bool cellular = false;  // D24: cellular calls/SMS frozen (off); --cellular shows the frozen UI
        bool emergency_call = false;  // D39: the 112 call is off for now; --emergency shows it
    };

    FakeBackend(const Config& cfg, const Boot& boot) : cfg_(cfg), boot_(boot) {}

    // Simulated outside world (hotkeys and --event). Returns false for an unknown name.
    bool inject(const std::string& name, const std::string& arg);
    static const char* injectHelp();

    bothy::ui::usbconfig::Session fakeUsb;
    bool usbConfigStart()override{fakeUsb.start(now_ms_);return true;}
    void usbConfigStop()override{fakeUsb.stop();}
    bothy::ui::usbconfig::Phase usbConfigTick()override{fakeUsb.tick(now_ms_);return fakeUsb.phase;}
    const bothy::ui::usbconfig::Session* usbConfigData()const override{return &fakeUsb;}
    void feedUsb(const std::string& data){for(char c:data)fakeUsb.feed(c,m_->settings);}
    bool usbConfigApply()override{
        using P=bothy::ui::usbconfig::Phase;fakeUsb.tick(now_ms_);if(fakeUsb.phase!=P::Review)return false;
        auto proposed=m_->settings;std::string hub;if(!fakeUsb.validate(proposed,hub))return false;
        m_->settings=std::move(proposed);saveSettings(m_->settings);if(!hub.empty()){rrcSaveHub(hub,true);rrcConnect(hub);}fakeUsb.stop(P::Applied);return true;
    }
    bothy::espchat::Snapshot fakeEsp;
    bool espNowStart(const std::string& key)override{
        std::array<uint8_t,16> k{};if(!m_->settings.wifiOn()||!bothy::espchat::key(key,k))return false;
        fakeEsp.active=true;fakeEsp.channel=1;++fakeEsp.revision;return true;
    }
    void espNowStop()override{fakeEsp.active=false;fakeEsp.lines.clear();++fakeEsp.revision;}
    bothy::espchat::Snapshot espNowSnapshot()const override{return fakeEsp;}
    bool espNowSend(const std::string& v)override{if(!fakeEsp.active||v.empty()||v.size()>bothy::espchat::MaxText)return false;fakeEsp.lines.push_back({m_->settings.nameFor(m_->settings.espnow_name),v,true});++fakeEsp.revision;return true;}
    // bothy::ui::Backend
    void load(bothy::model::Model& m) override;
    void poll(bothy::model::Model& m, uint32_t now_ms, std::vector<bothy::ui::Change>& out) override;
    int64_t now() override;
    bool setClock(int64_t epoch) override;
    bothy::ui::PasscodeState passcodeState() const override { return cfg_.pin.empty() ? bothy::ui::PasscodeState::Missing : bothy::ui::PasscodeState::Enrolled; }
    bool enrollPasscode(const std::string& pin) override;
    bool changePasscode(const std::string& current, const std::string& next) override;
    uint32_t passcodeWaitMs() const override { return 0; }
    bool unlock(const std::string& pin) override;
    bool requestPasscode(bothy::ui::PasscodeAction action,const std::string& current,const std::string& next={}) override;
    bothy::ui::PasscodeResult takePasscodeResult() override;
    void locked() override;
    void resetSteps() override {if(m_){m_->motion.steps=0;pending_.push_back({bothy::ui::Change::Motion});}}
    void sendFallAlert() override {++fallAlerts_;if(m_)m_->motion.result="Mock queued";}
    void mockMotion(bool fall){if(m_){if(fall)++m_->motion.fall_event;else ++m_->motion.wake_event;pending_.push_back({bothy::ui::Change::Motion});}}
    unsigned fallAlerts()const{return fallAlerts_;}
    void btSession(bool on) override {bt_={};bt_.revision=++btRevision_;if(on){bt_.phase=bothy::bt::Phase::Discovering;bt_.nearby={{"01:02:03:04:05:06","Bench peer",-48,false}};}}
    bothy::bt::Snapshot btSnapshot() const override{return bt_;}
    void btConnect(const std::string&) override {bt_.phase=bothy::bt::Phase::Pairing;bt_.compare=543210;bt_.revision=++btRevision_;}
    void btConfirm(bool yes) override {if(!yes){btSession(true);return;}bt_.phase=bothy::bt::Phase::Connected;bt_.compare=-1;bt_.maxText=120;bt_.peer="Bench peer";bt_.revision=++btRevision_;}
    void btDisconnect() override {btSession(true);}
    bool btSend(const std::string& msg) override {if(bt_.phase!=bothy::bt::Phase::Connected||msg.empty())return false;bt_.lines.push_back({msg,true});bt_.revision=++btRevision_;return true;}
    bool simService(bothy::modem::SimAction a,const std::string& code,const std::string&) override {
      if(!m_)return false;auto& st=m_->status;
      if(a==bothy::modem::SimAction::Info){st.sim_provider="Bench SIM";st.sim_pin_left=3;st.sim_puk_left=10;st.sim_result=1;}
      else if(a==bothy::modem::SimAction::Ussd&&bothy::modem::validUssd(code)){st.ussd_mode=1;st.ussd_text="Bench USSD reply";}
      else if(a==bothy::modem::SimAction::Cancel){st.ussd_mode=2;}
      else return false;pending_.push_back({bothy::ui::Change::Status});return true;
    }
    bool fixtureSd=true;
    bothy::utility::DataUsage dataUsage{};
    bothy::utility::StreamInfo streamFixture{};
    int streamStatus=0;
    bool utilityJob(unsigned mode,const std::string&) override{
        if(mode!=1)return false;streamStatus=1;streamFixture={};streamFixture.title="Bench track";streamFixture.station="Bench radio";streamFixture.bitrate="64";streamFixture.bytes=1024;return true;
    }
    void utilityStop() override{if(streamStatus)streamStatus=0;}
    int utilityStatus() override{return streamStatus;}
    bothy::utility::StreamInfo streamInfo() override{return streamFixture;}
    bothy::utility::DataUsage mobileTraffic() override{return dataUsage;}
    bool resetMobileTrafficTrip() override{dataUsage.trip={};return true;}
    bothy::utility::Error voiceAvailability() override{
        if(!m_||!m_->settings.mic)return bothy::utility::Error::MicrophoneOff;
        return fixtureSd?bothy::utility::Error::None:bothy::utility::Error::NoSd;
    }
    bool mockPowerOff()const{return powerOffCount_>0;}

    void setLightingAwake(bool awake) override { lighting_awake_=awake; }
    const bothy::ui::wallpaper::Pixels* lockWallpaper() const override { return has_wallpaper_ ? &wallpaper_ : nullptr; }
    bool importLockWallpaper() override {
        if (!boot_.storage_ok) return false;
        wallpaper_.fill(255); wallpaper_[4]=wallpaper_[5]=wallpaper_[6]=0;
        has_wallpaper_=true; return true;
    }
    void clearLockWallpaper() override { has_wallpaper_=false; }
    void setTestWallpaper(const bothy::ui::wallpaper::Pixels& pixels) { wallpaper_=pixels; has_wallpaper_=true; }
    const bothy::model::Settings& savedSettings() const { return applied_; }
    bool lightingAwake() const { return lighting_awake_; }
    uint8_t effectiveFrontlight() const { return lighting_awake_ && m_ ? m_->settings.frontlight : 0; }
    bool effectiveKeyboardLight() const { return lighting_awake_ && m_ && m_->settings.kbd_backlight; }
    uint32_t openConversation(bothy::model::Kind kind, const std::string& address, const std::string& title) override;
    void sendMessage(uint32_t conv, const std::string& text) override;
    void markRead(uint32_t conv) override;
    void dial(const std::string& number) override;
    void emergencyCall() override;
    void emergencyContactCall() override;
    void answer() override;
    void hangUp() override;
    void dtmf(char digit) override;
    void setMute(bool mute) override;
    void setVolume(uint8_t step) override;
    void setMasterVolume(uint8_t percent) override;
    void markCallsSeen() override;
    void acknowledgeWarning(uint32_t id) override;
    void startMemo(uint32_t conv) override;
    void stopMemo(bool send) override;
    void playMemo(uint32_t conv, uint32_t msg) override;
    void announce() override;
    void syncPropagation() override;
    void saveSettings(const bothy::model::Settings& s) override;
    void saveContact(const bothy::model::Contact& c) override;
    void rrcConnect(const std::string& hub) override;
    void rrcSaveHub(const std::string& hub, bool saved) override;
    void rrcNickname(const std::string& nick) override;
    void rrcDirectory() override;
    void rrcJoin(const std::string& room, bool join) override;
    void rrcOpenRoom(const std::string& room) override;
    void rrcClearHistory(const std::string& room) override;
    void rrcSend(const std::string& text) override;
    void wifiScan() override;
    void restart() override;
    void powerOff() override;
    bool takeRestart() {  // sim/main: reboot like F5
        const bool r = restart_;
        restart_ = false;
        return r;
    }
    void alert(bothy::ui::Alert a) override;
    bool alertActive() const override {return ringing_;}
    bool silenceAlert() override {bool was=ringing_;ringing_=false;return was;}
    void setFrontlight(uint8_t level) override;

private:
    bothy::bt::Snapshot bt_{};uint32_t btRevision_=0;unsigned powerOffCount_=0;
    bool lighting_awake_=false;
    bool has_wallpaper_=false;
    bothy::ui::wallpaper::Pixels wallpaper_{};
    using Change = bothy::ui::Change;
    struct Timer {
        uint32_t at;
        uint64_t seq;
        std::function<void()> fn;
    };

    void after(uint32_t ms, std::function<void()> fn);
    void emit(Change::What what, uint32_t conv = 0, uint32_t msg = 0, bool incoming = false);
    void receive(uint32_t conv, const std::string& text, bothy::model::Via via);
    void setState(uint32_t conv, uint32_t msg, bothy::model::Delivery d, bothy::model::Via via);
    bothy::model::Message* message(uint32_t conv, uint32_t msg);
    void deliverOutgoing(uint32_t conv, uint32_t msg);
    std::string nameForNumber(const std::string& number) const;
    void endCall(bool missed);
    void modemOn();
    void pollData(uint32_t now_ms);
    void pollWifi(bool allowed);
    void dataDown();
    // RRC (D31), sim/FakeRrc.cpp: a scripted hub. Lines of every room live here; the open room's are copied into
    // model.rrc.lines.
    void rrcLoad();
    bool rrcInject(const std::string& name);
    void rrcPhase(bothy::model::RrcPhase p, const char* notice);
    void rrcAdd(const std::string& room, bothy::model::RrcLine line, bool incoming);
    void rrcShowRoom();
    bothy::model::RrcRoom* rrcRoom(const std::string& name);
    void flushQueued();

    uint32_t auth_requested_at_=0;
    bool auth_delayed_=false;
    bool ringing_=false;
    unsigned fallAlerts_=0;
    Config cfg_;
    Boot boot_;
    bothy::model::Model* m_ = nullptr;
    bothy::model::Settings applied_;
    std::vector<Timer> timers_;
    uint64_t timer_seq_ = 0;
    std::vector<Change> pending_;
    int64_t clock_offset_ = 0;
    uint32_t now_ms_ = 0;
    uint32_t next_msg_ = 1000;
    uint32_t next_conv_ = 100;
    uint32_t call_gen_ = 0;  // invalidates timers of a call that already ended
    bool call_answered_ = false;
    int64_t call_started_ = 0;
    bothy::model::CallDir call_dir_ = bothy::model::CallDir::Outgoing;
    uint32_t last_drain_ms_ = 0;
    uint32_t last_announce_ms_ = 0;
    int rot_ = 0;  // rotates injected texts
    bool tray_out_ = false;
    bool pn_delivered_ = false;
    bool started_ = false;
    bool restart_ = false;
    uint32_t memo_started_ms_ = 0;
    uint32_t memo_gen_ = 0;  // invalidates timers of a take or playback that already ended
    bothy::net::DataPolicy data_;
    uint32_t data_gen_ = 0;  // invalidates link timers after a down
    bothy::net::IPv4Config wifi_ip_config_;
    std::string ntp_host_sim_;
    uint32_t ntp_gen_=0;
    uint32_t wifi_gen_ = 0, hub_gen_ = 0;
    struct RrcRoomLines {
        std::string room;
        std::vector<bothy::model::RrcLine> lines;
    };
    std::vector<RrcRoomLines> rrc_lines_;
    uint32_t rrc_gen_ = 0;  // invalidates session timers after a disconnect
    uint32_t rrc_next_line_ = 1;
    int rrc_rot_ = 0;
};
