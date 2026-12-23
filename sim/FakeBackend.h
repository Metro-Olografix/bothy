// FakeBackend — stands in for the modem task, the Reticulum/LXMF core, the voice-note pipeline and the power manager,
// so every screen in src/ui can be exercised on the desktop. It simulates only features that are implemented below
// the UI (docs/10); deferred scope (Wi-Fi, gateway) and features with nothing behind them (notes, GNSS) are not
// simulated. The LTE data link follows the firmware's on-demand rules (src/net/DataPolicy.h, D25): a message LoRa
// cannot send (LoRa down or RX only) brings LTE up after the grace period and leaves over the simulated hub.
//
// Behaviour is scripted and deterministic (no randomness), with timings that only aim to feel plausible. Nothing
// here is a measurement; see docs/09 for what still has to be verified on hardware.
//  - "Base camp" is an echo bot: every LXMF message sent to it is answered after a few seconds.
//  - A message whose text contains "fail" fails; "refuse" is refused by the service after it was accepted; more than
//    4096 bytes, or --event service_busy, is refused at once.
//  - Tools (D45): the range test gets a scripted mix of answers; --event quiet (nobody on LoRa), hub (the hub stops
//    or starts answering), clock (the clock is not set), lora (the radio fails).
//  - An access code whose passphrase contains "refuse" is refused by the core.
//  - --event flush_fail: the next restart / power off cannot finish its writes; flush_stall: it takes 30 s.
//  - Base camp has two older pages of history (BOOT held).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "Backend.h"
#include "net/DataPolicy.h"
#include "net/LinkPolicy.h"
#include "net/NetEvents.h"
#include "net/RangeTest.h"

class FakeBackend final : public bothy::ui::Backend {
public:
    struct Boot {
        bool storage_ok = true;
        bool lora_ok = true;
        bool modem_ok = true;
    };
    struct Config {
        std::string pin = "1234";
        bool seed = true;  // false = first-boot state: no conversations, contacts or call log
        bool cellular = false;  // D24: cellular calls/SMS frozen (off); --cellular shows the frozen UI
        bool emergency_call = false;  // D39: the 112 call is off for now; --emergency shows it
    };

    FakeBackend(const Config& cfg, const Boot& boot) : cfg_(cfg), boot_(boot) {}

    // Simulated outside world (hotkeys and --event). Returns false for an unknown name.
    bool inject(const std::string& name, const std::string& arg);
    static const char* injectHelp();

    // bothy::ui::Backend
    void load(bothy::model::Model& m) override;
    void poll(bothy::model::Model& m, uint32_t now_ms, std::vector<bothy::ui::Change>& out) override;
    int64_t now() override;
    bool unlock(const std::string& pin) override;
    void locked() override;
    uint32_t openConversation(bothy::model::Kind kind, const std::string& address, const std::string& title) override;
    bool sendMessage(uint32_t conv, const std::string& text, std::string& why) override;
    void dropMessage(uint32_t conv, uint32_t msg) override;
    bool historyPage(int dir) override;
    void historyAtNewest(bool at_bottom) override;
    void markRead(uint32_t conv) override;
    void dial(const std::string& number) override;
    void answer() override;
    void hangUp() override;
    void dtmf(char digit) override;
    void setMute(bool mute) override;
    void setVolume(uint8_t step) override;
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
    bool rrcSend(const std::string& text, std::string& why) override;
    void rangeStart(const std::string& dest, const std::string& name) override;
    void rangeStop() override;
    void rangePosition(bool on) override;
    void wifiScan() override;
    void restart(bool force) override;
    void powerOff(bool force) override;
    bool takeRestart() {  // sim/main: reboot like F5
        const bool r = restart_;
        restart_ = false;
        return r;
    }
    void alert(bothy::ui::Alert a) override;
    uint32_t alerts() const { return alerts_; }  // tests: how many times it buzzed
    void setFrontlight(uint8_t level) override;

private:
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
    void pollTools(uint32_t now_ms);  // Tools (D45): model.diag, model.events, model.range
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
    void shutdown(bool off, bool force);
    void shutdownDone(bool off);

    Config cfg_;
    Boot boot_;
    bothy::model::Model* m_ = nullptr;
    bothy::model::Settings applied_;
    std::vector<Timer> timers_;
    uint64_t timer_seq_ = 0;
    std::vector<Change> pending_;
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
    uint32_t submitted_ = 0, last_submitted_ = 0;  // messages accepted, id of the newest
    uint32_t data_gen_ = 0;  // invalidates link timers after a down
    uint32_t wifi_gen_ = 0, hub_gen_ = 0;
    struct RrcRoomLines {
        std::string room;
        std::vector<bothy::model::RrcLine> lines;
    };
    std::vector<RrcRoomLines> rrc_lines_;
    uint32_t rrc_gen_ = 0;  // invalidates session timers after a disconnect
    uint32_t rrc_next_line_ = 1;
    bool locked_ = false;        // the open thread or room is not being read
    bool at_newest_ = true;      // the reader of the open room is at its newest line
    uint32_t alerts_ = 0;
    bool service_busy_ = false;  // --event service_busy: refuse everything at once
    bool dir_fails_ = false;     // --event rrc_dir_fail: the next room list does not come
    bool flush_fails_ = false, flush_stalls_ = false;
    int history_pages_ = 2;      // older pages of Base camp not loaded yet
    bool history_busy_ = false;
    uint32_t scan_gen_ = 0, shutdown_gen_ = 0;
    bool saving_ = false, shutdown_off_ = false;
    int rrc_rot_ = 0;
    // Tools (D45)
    bothy::net::NetWatch net_watch_;
    bothy::net::RangeTest range_;
    uint32_t tools_at_ = 0, boot_ms_ = 0;
    uint32_t lora_rx_ms_ = 0, lora_tx_ms_ = 0, uplink_ms_ = 0;  // 0 = never
    uint32_t heard_ = 0, sent_ = 0, failed_ = 0, link_changes_ = 0;
    uint32_t range_gen_ = 0;
    int range_rot_ = 0;
    bool clock_off_ = false, quiet_ = false, hub_deaf_ = false;  // --event clock, quiet, hub
};
