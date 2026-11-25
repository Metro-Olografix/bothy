// FakeBackend — stands in for the modem task, the Reticulum/LXMF core, GNSS, the gateway and the power manager, so
// every screen in src/ui can be exercised on the desktop.
//
// Behaviour is scripted and deterministic (no randomness), with timings that only aim to feel plausible. Nothing
// here is a measurement; see docs/09 for what still has to be verified on hardware.
//  - "Base camp" is an echo bot: every LXMF message sent to it is answered after a few seconds.
//  - A message whose text contains "fail" fails.
//  - Mobile data follows docs/14 §3: off → attaching → up → (suspended during a call) → off.
//  - Bridged chats that are not LoRa favourites wait on the "gateway" until an LTE/Wi-Fi sync (docs/15 §5).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "Backend.h"

class FakeBackend final : public bothy::ui::Backend {
public:
    struct Boot {
        bool storage_ok = true;
        bool lora_ok = true;
        bool modem_ok = true;
    };
    struct Config {
        std::string pin = "1234";
        bool seed = true;  // false = first-boot state: no conversations, contacts, notes or gateway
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
    void sendMessage(uint32_t conv, const std::string& text) override;
    void markRead(uint32_t conv) override;
    void setFavourite(uint32_t conv, bool fav) override;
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
    void syncNow() override;
    void announce() override;
    void syncPropagation() override;
    void saveSettings(const bothy::model::Settings& s) override;
    void saveContact(const bothy::model::Contact& c) override;
    void saveNote(const bothy::model::Note& n) override;
    void deleteNote(uint32_t id) override;
    void alert(bothy::ui::Alert a) override;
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
    void dataUp(std::function<void()> then);
    void dataDown();
    void gatewaySync();
    bool ipUp() const;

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
    bool data_busy_ = false;
    std::vector<std::pair<uint32_t, std::string>> gateway_held_;  // bridged messages waiting for a sync
    uint32_t last_drain_ms_ = 0;
    uint32_t last_announce_ms_ = 0;
    uint32_t last_auto_sync_ms_ = 0;
    int rot_ = 0;  // rotates injected texts
    bool tray_out_ = false;
    bool pn_delivered_ = false;
    bool started_ = false;
    uint32_t memo_started_ms_ = 0;
    uint32_t memo_gen_ = 0;  // invalidates timers of a take or playback that already ended
};
