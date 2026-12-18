// FirmwareBackend — the firmware side of src/ui/Backend.h on the T-Deck Pro.
//
// M3: modem state, network time and (BOTHY_CELLULAR, off by D24) SMS and calls come from the modem task
// (app/Telephony); 112 always works.
// M1: LXMF conversations, messages, announces and LoRa status come from the mesh runtime (app/Mesh, through
// handheld::ServiceClient). Everything else is still an A4 stub (M3 modem task, M4 power, M5 GNSS share): each stub
// logs once with its tag so a flashed board shows which UI actions are not wired yet. Never log numbers or message
// text (AGENTS.md).
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>

#include "Backend.h"
#include "SessionPasscode.h"
#include <atomic>
#include "net/DataPolicy.h"
#include "net/LinkPolicy.h"
#include "app/RrcBridge.h"
#include "voice/MemoUi.h"

namespace bothy::fw {

class FirmwareBackend final : public ui::Backend {
public:
    void load(model::Model& m) override;
    void poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) override;
    int64_t now() override;
    bool setClock(int64_t epoch) override;

    ui::PasscodeState passcodeState() const override { return passcode_state_.load(); }
    bool enrollPasscode(const std::string& pin) override;
    bool changePasscode(const std::string& current, const std::string& next) override;
    uint32_t passcodeWaitMs() const override;
    bool unlock(const std::string& pin) override;
    bool requestPasscode(ui::PasscodeAction action,const std::string& current,const std::string& next={}) override;
    ui::PasscodeResult takePasscodeResult() override;
    void locked() override;
    void btSession(bool) override;
    void btBackground() override;
    bool btRetry() override;
    bt::Snapshot btSnapshot() const override;
    bt::Phase btPhase() const override;
    void btConnect(const std::string&) override;
    void btConfirm(bool) override;
    void btForget(const std::string&) override;
    void btDisconnect() override;
    bool btSend(const std::string&) override;
    std::vector<std::string> btFiles() override;
    bool btSendFile(const std::string&) override;
    bool btSaveFile() override;
    void btDiscardFile() override;
    bool heldKey(char) const override;
    void gameSound(uint8_t) override;
    void gameMusic(uint8_t) override;
    bool simService(modem::SimAction,const std::string&,const std::string&) override;
    games::HighScores highScores(unsigned) override;
    bool saveHighScores(unsigned,const games::HighScores&) override;
    void resetSteps() override;
    void sendFallAlert() override;
    void setLightingAwake(bool awake) override;
    const ui::wallpaper::Pixels* lockWallpaper() const override { return wallpaper_.get(); }
    bool importLockWallpaper() override;
    void clearLockWallpaper() override { wallpaper_.reset(); }

    uint32_t openConversation(model::Kind kind, const std::string& address, const std::string& title) override;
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

    void saveSettings(const model::Settings& s) override;
    void saveContact(const model::Contact& c) override;

    bool espNowStart(const std::string&) override;
    void espNowStop() override;
    espchat::Snapshot espNowSnapshot()const override;
    bool espNowSend(const std::string&) override;
    ui::usbconfig::Session usb_config_;
    bool rrc_name_migrate_=false;
    uint32_t rrc_name_at_=0;std::string rrc_name_tried_;uint8_t rrc_name_attempts_=0;
    std::string rrc_provision_;
    uint32_t rrc_provision_at_=0;uint8_t rrc_provision_attempts_=0;bool rrc_provision_busy_=false;
    bool usbConfigStart() override;
    void usbConfigStop() override;
    ui::usbconfig::Phase usbConfigTick() override;
    const ui::usbconfig::Session* usbConfigData()const override{return &usb_config_;}
    bool usbConfigApply() override;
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
    void alert(ui::Alert a) override;
    void alertRoom(const std::string&,const std::string&) override;
    bool silenceAlert() override;
    bool alertActive() const override;
    bool sshStart(ssh::Config&) override;
    void sshStop() override;
    bool sshSend(const std::string&) override;
    ssh::Snapshot sshSnapshot() override;
    void loadAlarms() override;
    bool persistAlarms(const alarm::Book&) override;
    void alarmAudio(bool) override;
    void previewAlert(const notify::Profile&,ui::Alert) override;
    std::string utilityLoad(const std::string&) override;
    bool utilitySave(const std::string&,const std::string&) override;
    bool userList(const std::string&,unsigned,std::vector<utility::Entry>&) override;
    bool userRead(const std::string&,uint32_t,unsigned,std::string&) override;
    bool userWrite(const std::string&,const std::string&) override;
    bool userArchive(const std::string&,std::vector<utility::ZipEntry>&) override;
    bool userArchiveRead(const std::string&,const std::string&,std::string&) override;
    bool userMkdir(const std::string&) override;
    bool userCopy(const std::string&,const std::string&) override;
    bool userMove(const std::string&,const std::string&) override;
    bool userDelete(const std::string&) override;
    void navigation(bool) override;
    bothy::motion::Fix navigationFix() override;
    bool utilityJob(unsigned,const std::string&) override;
    utility::Error utilityError() override;
    utility::Error voiceAvailability() override;
    utility::SaveLocation utilitySaveLocation() override;
    bool utilityWaitingNetwork() override;
    void utilityStop() override;
    int utilityStatus() override;
    utility::StreamInfo streamInfo() override;
    utility::DataUsage mobileTraffic() override;
    bool resetMobileTrafficTrip() override;
    std::string utilityResult() override;
    bool saveNotifications(const notify::Profiles&) override;
    std::vector<std::string> ringtoneFiles() override;
    bool firstUnlockSlow() const override {return !warm_unlock_.load();}
    void setFrontlight(uint8_t level) override;

    // Console `lte up` / `lte down`: hold the data link up until released (D25 DataPolicy Manual).
    void consoleData(bool up);

private:
    // The verifier controls the local UI only. It is not a storage encryption key.
    struct PasscodeRecord {
        uint8_t magic[4] = {'B','P','C',1};
        uint8_t salt[16]{};
        uint8_t hash[32]{};
        uint32_t attempts = 0;
    } passcode_record_;
    std::atomic<ui::PasscodeState> passcode_state_{ui::PasscodeState::Unavailable};
    std::atomic<uint32_t> passcode_attempt_at_{0}, passcode_attempt_count_{0};
    std::atomic<ui::PasscodeResult> auth_result_{ui::PasscodeResult::Idle};
    security::SessionPasscode session_passcode_;
    std::atomic<bool> warm_unlock_{false};
    uint32_t bt_incoming_=0;
    bool alarm_owns_=false,alarm_file_=false,alarm_fallback_=false,alarm_haptic_=false;
    uint32_t alarm_retry_=0,alarm_vib_at_=0,alarm_file_started_=0;
    bool alert_active_=false,ringing_=false,ring_silenced_=false;
    bool alert_audio_=false,alert_vibration_=false;
    uint32_t alert_since_=0,vib_at_=0,alert_duration_=0,ring_started_=0;
    unsigned vib_index_=0;
    notify::Profile active_profile_;
    notify::Vibration vibration_;
    ui::Alert active_alert_=ui::Alert::Lxmf;
    void startAlert(const notify::Profile&,ui::Alert,bool repeat=false);
    void pollAlert(uint32_t);
    utility::DataUsage usage_{};bool usageDirty_=false;uint32_t usageSavedAt_=0;
    void updateUsage(uint32_t,bool force=false);
    bool saveUsage();
    void stopAlert(bool silenceRing);
    void loadNotifications();
    void cachePasscode(const std::string& pin);
    void loadPasscode();
    bool writePasscode(const PasscodeRecord& record);
    bool replacePasscode(const std::string& pin);
    std::string fall_sms_number_,fall_sms_text_;
    uint32_t fall_sms_at_=0, fall_sms_client_=0;
    void pollFallSms(model::Model& m,uint32_t now_ms,std::vector<ui::Change>& out);
    std::string emergency_number_;
    void startEmergency(const std::string& number);
    bool emergency_pending_ = false, emergency_queued_ = false;
    uint32_t emergency_requested_at_ = 0;
    bool emergency_window_ = false;
    void pollEmergency(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    bool desiredModem(const model::Settings& s) const;
    model::Conversation* find(uint32_t conv);
    model::Conversation& lxmfConversation(const std::string& hex, const std::string& title);
    void pollMesh(model::Model& m, std::vector<ui::Change>& out);
    void pollConversationList(model::Model& m, std::vector<ui::Change>& out);
    void pollHistory(std::vector<ui::Change>& out);
    void pollPhone(model::Model& m, std::vector<ui::Change>& out);
    void pollBattery(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollGnss(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollPowerLog(const model::Model& m, uint32_t now_ms);
    uint32_t gnss_at_ = 0,sim_req_at_=0,ussd_req_at_=0;
    void pollMemo(model::Model& m, std::vector<ui::Change>& out);
    ssh::Config ssh_pending_;
    bool ssh_waiting_=false;
    ssh::Phase ssh_pending_result_=ssh::Phase::Idle;
    uint32_t ssh_requested_=0;
    model::Uplink ssh_route_=model::Uplink::None;
    std::string utility_pending_;
    unsigned utility_mode_=0;
    uint32_t utility_requested_=0;
    utility::Error utility_error_=utility::Error::None;
    utility::SaveLocation utility_location_=utility::SaveLocation::Flash;
    model::Uplink utility_route_=model::Uplink::None;
    void pollUtilityNetwork(model::Uplink,uint32_t);
    void pollData(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void loadSettings(model::Model& m);
    void loadPhoneHistory();
    void persistSms(const model::Conversation&, const model::Message&);
    void persistCall(const model::CallLogEntry&);
    void loadPhoneContacts();
    std::vector<uint64_t> seen_sms_;
    bool memoOffers(handheld::memo::Ui::Choice c) const;
    model::Conversation& smsConversation(const std::string& number);

    std::unique_ptr<ui::wallpaper::Pixels> wallpaper_;
    model::Model* model_ = nullptr;
    bool lighting_awake_ = false;
    uint32_t next_conv_id_ = 1;
    uint32_t next_msg_id_ = 1;
    // Mesh bindings: what the UI last saw of each ServiceClient window/revision.
    uint32_t open_conv_ = 0;  // LXMF conversation whose history window is watched
    uint32_t list_revision_ = UINT32_MAX, history_revision_ = UINT32_MAX, node_revision_ = UINT32_MAX;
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
    std::string ntp_server_;
    model::Uplink ntp_link_=model::Uplink::None;
    uint32_t ntp_retry_=0;
    bool ntp_started_ = false;  // SNTP once an IP uplink is up (D30)
    uint32_t battery_at_ = 0;  // the current call started as an incoming one (for the call log)
    // D25: LTE data on demand.
    net::DataPolicy data_;
    uint16_t sync_min_ = 0;
    uint8_t sync_status_ = 0;  // last propagation SyncStatus seen
    size_t wifi_nets_ = SIZE_MAX;  // Wi-Fi networks handed to WifiLink
    bool wifi_nets_dirty_ = true;
    RrcBridge rrc_;  // D31
};

}  // namespace bothy::fw
