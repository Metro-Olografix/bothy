// FirmwareBackend — the firmware side of src/ui/Backend.h on the T-Deck Max.
//
// M3: modem state, network time and (BOTHY_CELLULAR, off by D24) SMS and calls come from the modem task
// (app/Telephony); 112 always works.
// M1: LXMF conversations, messages, announces and LoRa status come from the mesh runtime (app/Mesh, through
// handheld::ServiceClient). Everything else is still an A4 stub (M3 modem task, M4 power, M5 GNSS share): each stub
// logs once with its tag so a flashed board shows which UI actions are not wired yet. Never log numbers or message
// text (AGENTS.md).
#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "Backend.h"
#include "net/DataPolicy.h"
#include "net/LinkPolicy.h"
#include "net/LinkWatch.h"
#include "net/NetEvents.h"
#include "net/RangeTest.h"
#include "app/RrcBridge.h"
#include "app/ShutdownRequest.h"
#include "app/Unsent.h"
#include "voice/MemoUi.h"

namespace bothy::fw {

class FirmwareBackend final : public ui::Backend {
public:
    void load(model::Model& m) override;
    void poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) override;
    int64_t now() override;

    bool unlock(const std::string& pin) override;
    void locked() override;

    uint32_t openConversation(model::Kind kind, const std::string& address, const std::string& title) override;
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

    void saveSettings(const model::Settings& s) override;
    void saveContact(const model::Contact& c) override;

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
    void alert(ui::Alert a) override;
    void setFrontlight(uint8_t level) override;

    // Console `lte up` / `lte down`: hold the data link up until released (D25 DataPolicy Manual).
    void consoleData(bool up);
    void consoleDataStatus();  // `lte`: link, mode, priority and why it would not dial

private:
    UnsentList unsent_;
    struct SendDone {
        uint32_t id, counter;  // the message, and its stored record
        bool ok;
    };
    std::vector<SendDone> sends_done_;  // filled by completions
    void pollSends(std::vector<ui::Change>& out);

    void shutdown(bool off, bool force);
    bool flush_failed_ = false;  // the core gave up its writes: its next answer would be "ok" without a flush

    void pollNetResult(model::Model& m, std::vector<ui::Change>& out);
    void beginMemo();
    bool mic_off_stop_ = false;  // the microphone was switched off: end and discard the take
    bool announce_done_ = false;

    // Incoming voice notes already listened to: hashes of peer + record, the last kPlayed, NVS "bothy_ui"/"played".
    static constexpr size_t kPlayed = 128;
    std::vector<uint32_t> played_;
    bool wasPlayed(const std::string& peer, uint32_t counter) const;
    void setPlayed(const std::string& peer, uint32_t counter);
    void savePlayed();
    bool played_dirty_ = false;
    uint32_t played_at_ = 0;

    model::Conversation* find(uint32_t conv);
    model::Conversation& lxmfConversation(const std::string& hex, const std::string& title);
    void pollMesh(model::Model& m, std::vector<ui::Change>& out);
    void pollConversationList(model::Model& m, std::vector<ui::Change>& out);
    void pollHistory(std::vector<ui::Change>& out);
    void pollPhone(model::Model& m, std::vector<ui::Change>& out);
    void pollBattery(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollGnss(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollPowerLog(const model::Model& m, uint32_t now_ms);
    void pollUsbReattach(uint32_t now_ms);
    uint32_t gnss_at_ = 0;
    void pollMemo(model::Model& m, std::vector<ui::Change>& out);
    void pollData(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollTools(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);  // D45
    void pollRange(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void addEvent(net::NetEventKind kind, uint32_t a, uint32_t b);
    void loadSettings(model::Model& m);
    void loadMeshSettings(model::Model& m);
    void meshSettingsRefused();
    bool memoOffers(handheld::memo::Ui::Choice c) const;
    model::Conversation& smsConversation(const std::string& number);

    model::Model* model_ = nullptr;
    uint32_t next_conv_id_ = 1;
    uint32_t next_msg_id_ = 1;
    // Mesh bindings: what the UI last saw of each ServiceClient window/revision.
    uint32_t open_conv_ = 0;  // LXMF conversation whose history window is watched
    uint32_t list_revision_ = UINT32_MAX, history_revision_ = UINT32_MAX, history_status_ = UINT32_MAX,
             node_revision_ = UINT32_MAX;
    uint32_t incoming_revision_ = UINT32_MAX;
    uint32_t paths_ = UINT32_MAX;
    bool lora_ = false, sd_ = false;
    // Phone: wall clock from network time (D17) as an offset to millis(); outgoing SMS awaiting a result.
    int64_t clock_offset_s_ = 0;
    bool clock_set_ = false;
    struct PendingSms { uint32_t client_id, conv, msg; };
    std::vector<PendingSms> pending_sms_;
    uint32_t next_sms_client_ = 1;
    bool call_incoming_ = false;
    uint32_t emergency_at_ = 0;  // millis() of the last 112 call, 0 = none (D24 call-back window)
    bool rejecting_ = false;     // an incoming cellular call is being rejected (D24)
    // Voice notes (D21): ratspeak's MemoUi drives the memo controller; the Backend's three calls set a goal it
    // reaches one offered choice at a time.
    enum class MemoGoal : uint8_t { None, Record, Send, Discard, ConfirmDiscard };
    handheld::memo::Ui memo_ui_;
    MemoGoal memo_goal_ = MemoGoal::None;
    uint32_t memo_conv_ = 0;
    bool memo_begun_ = false;
    bool battery_read_ = false;
    bool on_usb_ = false;  // VBUS, read with the battery (power log)
    static constexpr uint32_t kUsbCheckMs = 5000;  // longer than a host keeps trying (about 2 s, 2026-12-28)
    static constexpr uint32_t kUsbOffMs = 200;     // off the bus long enough for the host to see it
    uint32_t usb_check_at_ = 0, usb_detached_at_ = 0;
    bool usb_detached_ = false;
    uint32_t battery_failures_ = 0;
    bool applied_modem_power_ = true;
    uint32_t next_contact_id_ = 1;
    // Names of LXMF peers. The node list only holds nodes heard since boot; the names the core saved (announce
    // name cache, contacts) are asked for once per peer (Operation::PeerName), or conversations show bare hashes
    // after every restart until the peer announces again.
    std::string nameFor(const std::string& hex);
    std::map<std::string, std::string> peer_names_;
    std::set<std::string> names_asked_;
    bool names_changed_ = false;
    bool ntp_started_ = false;  // SNTP once an IP uplink is up (D30)
    uint32_t battery_at_ = 0;  // the current call started as an incoming one (for the call log)
    // D25: LTE data on demand.
    net::DataPolicy data_;
    net::LinkWatch watch_;      // D43: an LTE session that is up but carries nothing
    uint32_t uplink_at_ = 0;  // millis() of the last uplink change
    void requestSync(bool over_hub);  // Operation::PropagationSync; over_hub = it serves DataPolicy::wantSync()
    void applyModemPower(bool on);
    uint32_t sync_asked_at_ = 0;      // the last request for wantSync(), 0 = none
    uint16_t sync_min_ = 0;
    uint8_t sync_status_ = 0;  // last propagation SyncStatus seen
    size_t wifi_nets_ = SIZE_MAX;  // Wi-Fi networks handed to WifiLink
    bool wifi_nets_dirty_ = true;
    RrcBridge rrc_;  // D31
    // Tools (D45)
    net::NetWatch net_watch_;
    net::RangeTest range_;
    uint8_t range_dest_[16] = {};
    uint32_t range_probe_ = 0;   // id of the last question
    int64_t range_asked_utc_ = 0;
    void endRange();
    uint32_t tools_at_ = 0;
    bool mesh_settings_changed_ = false;  // re-read the device-confirmed settings on the UI task
    uint32_t link_changes_ = 0;  // uplink or hub settings changed: the hub reconnects
    bool events_new_ = false;
};

}  // namespace bothy::fw
