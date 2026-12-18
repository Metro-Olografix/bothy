// Backend — the boundary between the portable UI and the services that do the work.
//
// The firmware implements it on top of the modem task, the Reticulum/LXMF core and the power manager; the
// simulator implements it with FakeBackend (sim/FakeBackend.*). Standard C++ only.
//
// Contract: every method is called from the UI task. The backend may change the Model only inside these calls
// (typically poll(), when it drains the queues its service tasks fill), and reports what it changed so the UI
// can redraw just that. Actions return at once; their results arrive through later poll() calls.
#pragma once
#include "UtilityCore.h"
#include "DataUsage.h"
#include "FavoriteRecord.h"
#include "ZipCore.h"
#include "../motion/MotionPolicy.h"
#include <map>

#include <cstdint>
#include <string>
#include <vector>

#include "Model.h"
#include "UsbConfiguration.h"
#include "EspNowChat.h"
#include "Notifications.h"
#include "AlarmClock.h"
#include "SshClient.h"
#include "../games/HighScores.h"
#include "Bluetooth.h"
#include "Wallpaper.h"

namespace bothy::ui {

struct Change {
    enum What : uint8_t {
        Motion,       // motion counters and events
        Status,       // model.status
        Mesh,         // model.mesh
        Conversations,// list changed (new conversation, unread counters, favourites)
        Message,      // a message was added or changed its state
        Call,         // model.call
        CallLog,
        Settings,     // the backend adjusted settings
        Warning,      // a public warning arrived (model.warnings, D19)
        Memo,         // model.memo changed (recording / playback of a voice note, D21)
        Rrc,          // model.rrc: session, hubs, rooms, directory (D31)
        RrcLines,     // model.rrc.lines of the open room; incoming = a new line from someone else
    };
    What what;
    uint32_t conv = 0;  // Message: conversation id
    uint32_t msg = 0;   // Message: message id
    bool incoming = false;  // Message: a new received message (the shell notifies)
    std::string room; // RRC source room, never a path
};

enum class PasscodeState : uint8_t { Missing, Enrolled, Unavailable };
enum class PasscodeAction : uint8_t { Enroll, Unlock, Change };
enum class PasscodeResult : uint8_t { Idle, Pending, Accepted, Rejected };

using Alert=notify::Event;

class Backend {
public:
    virtual ~Backend() = default;

    // Fill the model from storage at start-up (SD message store, contacts, settings, identity).
    virtual void load(model::Model& m) = 0;
    // Apply pending results from the service tasks to `m`; append what changed.
    virtual void poll(model::Model& m, uint32_t now_ms, std::vector<Change>& out) = 0;
    // Wall clock in unix seconds, 0 if unknown. Source: network time (D17), later GNSS when it has a fix.
    virtual int64_t now() = 0;
    virtual bool setClock(int64_t epoch) = 0;

    // Alarm schedule runs at system level, independently of the foreground app.
    alarm::Book alarmBook;
    virtual void loadAlarms(){}
    virtual bool persistAlarms(const alarm::Book&){return true;}
    virtual void alarmAudio(bool){}
    bool saveAlarm(unsigned n,alarm::Entry e){auto next=alarmBook;if(!next.save(n,e,now())||!persistAlarms(next))return false;alarmBook=next;alarm_snooze_mask_&=~(1u<<n);return true;}
    bool eraseAlarm(unsigned n){auto next=alarmBook;if(!next.erase(n)||!persistAlarms(next))return false;alarmBook=next;alarm_snooze_mask_&=~(1u<<n);return true;}
    bool dismissAlarm(bool snooze){
        auto next=alarmBook;const int n=next.active;
        if(!next.dismiss(now(),snooze))return false;
        alarm_dirty_=!persistAlarms(next);
        alarmBook=next;
        if(snooze){alarm_snooze_mask_|=1u<<n;alarm_snooze_mono_[n]=alarm_tick_ms_+alarm::snoozeSeconds*1000u;}
        else alarm_snooze_mask_&=~(1u<<n);
        alarmAudio(false);return true;
    }
    void alarmTick(uint32_t ms){
        alarm_tick_ms_=ms;uint8_t due=0;
        for(unsigned i=0;i<alarm::slots;i++)if((alarm_snooze_mask_&(1u<<i))&&int32_t(ms-alarm_snooze_mono_[i])>=0)due|=1u<<i;
        if(alarmBook.poll(now(),alarm_snooze_mask_,due)){
            alarm_dirty_=true;alarm_snooze_mask_&=~(1u<<alarmBook.active);
        }
        if(alarm_dirty_&&(!alarm_save_retry_||int32_t(ms-alarm_save_retry_)>=0)){alarm_save_retry_=ms+5000;if(persistAlarms(alarmBook))alarm_dirty_=false;}
        alarmAudio(alarmBook.ring());
    }
    bool alarmSavePending()const{return alarm_dirty_;}
    void alarmTimezoneChanged(){if(alarmBook.timezoneChanged(now()))alarm_dirty_=true;}
    virtual bool sshStart(ssh::Config&){return false;}
    virtual void sshStop(){}
    virtual bool sshSend(const std::string&){return false;}
    virtual ssh::Snapshot sshSnapshot(){return {};}
    // ---- security (docs/13 §6, §10)
    // Check the PIN and unwrap the storage keys. The firmware decides lockout/shred; the UI only shows the result.
    virtual PasscodeState passcodeState() const = 0;
    virtual bool enrollPasscode(const std::string& pin) = 0;
    virtual bool changePasscode(const std::string& current, const std::string& next) = 0;
    virtual uint32_t passcodeWaitMs() const = 0;
    virtual bool unlock(const std::string& pin) = 0;
    // Firmware overrides with a worker task. Synchronous host backends can
    // use this default implementation; result is consumed on a subsequent tick.
    virtual bool requestPasscode(PasscodeAction action,const std::string& current,const std::string& next={}) {
        if (auth_result_!=PasscodeResult::Idle) return false;
        const bool ok=action==PasscodeAction::Enroll ? enrollPasscode(current) :
                      action==PasscodeAction::Unlock ? unlock(current) : changePasscode(current,next);
        auth_result_=ok?PasscodeResult::Accepted:PasscodeResult::Rejected;
        return true;
    }
    virtual PasscodeResult takePasscodeResult() {
        auto result=auth_result_; auth_result_=PasscodeResult::Idle; return result;
    }
    virtual void setLightingAwake(bool awake) = 0; // temporary hardware override; never persists settings
    virtual void locked() = 0;  // UI is showing the neutral lock screen; the device may sleep

    // Wallpaper is local, immutable while displayed, and never read during refresh.
    virtual const wallpaper::Pixels* lockWallpaper() const { return nullptr; }
    virtual bool importLockWallpaper() { return false; }
    virtual void clearLockWallpaper() {}

    virtual bool espNowStart(const std::string&){return false;}
    virtual void espNowStop(){}
    virtual espchat::Snapshot espNowSnapshot()const{return {};}
    virtual bool espNowSend(const std::string&){return false;}
    virtual bool usbConfigStart(){return false;}
    virtual void usbConfigStop(){}
    virtual usbconfig::Phase usbConfigTick(){return usbconfig::Phase::Idle;}
    virtual const usbconfig::Session* usbConfigData()const{return nullptr;}
    virtual bool usbConfigApply(){return false;}
    virtual void btSession(bool) {}
    virtual void btBackground() {btSession(false);}
    virtual bool btRetry(){return false;}
    virtual bt::Snapshot btSnapshot() const {return {};}
    virtual bt::Phase btPhase() const{return btSnapshot().phase;}
    virtual void btConnect(const std::string&) {}
    virtual void btConfirm(bool) {}
    virtual void btForget(const std::string&) {}
    virtual void btDisconnect() {}
    virtual bool btSend(const std::string&) {return false;}
    virtual std::vector<std::string> btFiles(){return {};}
    virtual bool btSendFile(const std::string&){return false;}
    virtual bool btSaveFile(){return false;}
    virtual void btDiscardFile(){}
    virtual bool heldKey(char) const {return false;}
    virtual void gameSound(uint8_t) {}
    virtual void gameMusic(uint8_t) {}
    virtual bool simService(modem::SimAction,const std::string& ={},const std::string& ={}){return false;}
    virtual games::HighScores highScores(unsigned game) {return game<3?scores_[game]:games::HighScores{};}
    virtual bool saveHighScores(unsigned game,const games::HighScores& scores) {
        if(game>=3||!scores.valid())return false;scores_[game]=scores;return true;
    }
    virtual void resetSteps() {}
    virtual void sendFallAlert() {} // only after locally configured countdown

    // ---- messages
    // Find or create a conversation; returns its id. Also called whenever a thread is shown (must be idempotent for
    // an existing conversation): the firmware keeps the full history of that one conversation loaded.
    virtual uint32_t openConversation(model::Kind kind, const std::string& address, const std::string& title) = 0;
    virtual void sendMessage(uint32_t conv, const std::string& text) = 0;  // SMS: the tap on Send is the confirmation
    virtual void markRead(uint32_t conv) = 0;

    // ---- calls (speakerphone only, docs/00)
    virtual void dial(const std::string& number) = 0;
    virtual void emergencyContactCall() = 0; // only the locally enrolled contact, explicit gesture
    virtual void emergencyCall() = 0;  // only after explicit local confirmation
    virtual void answer() = 0;
    virtual void hangUp() = 0;  // also rejects an incoming call
    virtual void dtmf(char digit) = 0;
    virtual void setMute(bool mute) = 0;
    virtual void setVolume(uint8_t step) = 0;
    virtual void setMasterVolume(uint8_t percent) = 0;
    virtual void markCallsSeen() = 0;

    // ---- voice notes (D21): Codec2 700C in an LXMF audio field, LXMF conversations only
    virtual void startMemo(uint32_t conv) = 0;             // start recording; stops by itself at kMemoMaxMs
    virtual void stopMemo(bool send) = 0;                  // end the take: send it, or discard it
    virtual void playMemo(uint32_t conv, uint32_t msg) = 0;  // play a voice note; again = stop

    // ---- public warnings (cell broadcast, D19)
    virtual void acknowledgeWarning(uint32_t id) = 0;

    // ---- mesh
    virtual void announce() = 0;
    virtual void syncPropagation() = 0;  // over whatever link Reticulum has (LoRa first)

    // ---- RRC, Reticulum Relay Chat (D31): results land in model.rrc (Change::Rrc, Change::RrcLines)
    // Hubs are addressed by destination hash hex. A session starts only from rrcConnect (D32: never at boot, to save
    // power); rrcConnect("") closes it. While a session is open the core reconnects by itself after a lost link.
    virtual void rrcConnect(const std::string& hub) = 0;
    virtual void rrcSaveHub(const std::string& hub, bool saved) = 0;  // bookmark / forget
    virtual void rrcNickname(const std::string& nick) = 0;
    virtual void rrcDirectory() = 0;  // ask the hub for its room list
    virtual void rrcJoin(const std::string& room, bool join) = 0;  // join or leave
    // Load the lines of one room into model.rrc.lines and keep them current (marks the room read while open);
    // "" closes it. Shares the core's one history window with LXMF threads: opening a room closes a thread's.
    virtual void rrcOpenRoom(const std::string& room) = 0;
    // Remove the stored lines of one room from this device (D41). The hub and the other members keep theirs.
    virtual void rrcClearHistory(const std::string& room) = 0;
    virtual void rrcSend(const std::string& text) = 0;  // to the open room; model.rrc.sending until it settles

    // ---- Wi-Fi (D29): results land in model.wifi_scan (Change::Status)
    virtual void wifiScan() = 0;

    // User-visible utilities; firmware implementations enforce the SD boundary.
    virtual std::string utilityLoad(const std::string& key){return utility_data_[key];}
    virtual bool utilitySave(const std::string& key,const std::string& data){if(key=="stream"?!utility::validFavorites(data):data.size()>3900)return false;utility_data_[key]=data;return true;}
    virtual bool userList(const std::string&,unsigned,std::vector<utility::Entry>&){return false;}
    virtual bool userRead(const std::string&,uint32_t,unsigned,std::string&){return false;}
    virtual bool userWrite(const std::string&,const std::string&){return false;}
    virtual bool userArchive(const std::string&,std::vector<utility::ZipEntry>&){return false;}
    virtual bool userArchiveRead(const std::string&,const std::string&,std::string&){return false;}
    virtual bool userMkdir(const std::string&){return false;}
    virtual bool userCopy(const std::string&,const std::string&){return false;}
    virtual bool userMove(const std::string&,const std::string&){return false;}
    virtual bool userDelete(const std::string&){return false;}
    virtual void navigation(bool){}
    virtual bothy::motion::Fix navigationFix(){return {};}
    virtual bool utilityJob(unsigned,const std::string&){return false;}
    virtual utility::Error utilityError(){return utility::Error::None;}
    virtual utility::Error voiceAvailability(){return utility::Error::None;}
    virtual utility::SaveLocation utilitySaveLocation(){return utility::SaveLocation::Flash;}
    virtual bool utilityWaitingNetwork(){return false;}
    virtual void utilityStop(){}
    virtual int utilityStatus(){return 0;}
    virtual utility::StreamInfo streamInfo(){return {};}
    virtual utility::DataUsage mobileTraffic(){return {};}
    virtual bool resetMobileTrafficTrip(){return false;}
    virtual std::string utilityResult(){return {};}
    // ---- persistence
    virtual void saveSettings(const model::Settings& s) = 0;  // applies them too (power rails, modem)
    virtual void saveContact(const model::Contact& c) = 0;

    // ---- power
    // Both quiesce the mesh first (flash writes done, radio idle). restart() reboots. powerOff() cuts the battery
    // path once the screen shows the "off" picture; with USB connected that cannot work, and the backend reports it
    // through shell::powerOffFailed().
    virtual void restart() = 0;
    virtual void powerOff() = 0;

    // ---- feedback
    virtual void alert(Alert a) = 0;
    virtual void alertRoom(const std::string&,const std::string&){alert(Alert::Rrc);}
    virtual bool silenceAlert(){return false;}
    virtual bool alertActive() const{return false;}
    virtual void previewAlert(const notify::Profile&,Alert){}
    notify::Profiles& notificationProfiles(){return notification_profiles_;}
    virtual bool saveNotifications(const notify::Profiles&){return true;}
    virtual std::vector<std::string> ringtoneFiles(){return {};}
    virtual bool firstUnlockSlow() const{return true;}
    virtual void setFrontlight(uint8_t level) = 0;
private:
    bool alarm_dirty_=false;
    uint8_t alarm_snooze_mask_=0;
    uint32_t alarm_tick_ms_=0,alarm_save_retry_=0,alarm_snooze_mono_[alarm::slots]{};
    std::map<std::string,std::string> utility_data_;
    notify::Profiles notification_profiles_;
    games::HighScores scores_[3]{};
    PasscodeResult auth_result_=PasscodeResult::Idle;
};

}  // namespace bothy::ui
