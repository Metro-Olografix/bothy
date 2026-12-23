// Backend — the boundary between the portable UI and the services that do the work.
//
// The firmware implements it on top of the modem task, the Reticulum/LXMF core and the power manager; the
// simulator implements it with FakeBackend (sim/FakeBackend.*). Standard C++ only.
//
// Contract: every method is called from the UI task. The backend may change the Model only inside these calls
// (typically poll(), when it drains the queues its service tasks fill), and reports what it changed so the UI
// can redraw just that. Actions return at once; their results arrive through later poll() calls.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Model.h"

namespace bothy::ui {

struct Change {
    enum What : uint8_t {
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
        Events,       // model.events: something happened on the network (D45)
        Range,        // model.range: the range test moved on (D45)
    };
    What what;
    uint32_t conv = 0;  // Message: conversation id
    uint32_t msg = 0;   // Message: message id
    bool incoming = false;  // Message: a new received message (the shell notifies)
};

enum class Alert : uint8_t { Message, MissedCall, LowBattery, PublicWarning };

class Backend {
public:
    virtual ~Backend() = default;

    // Fill the model from storage at start-up (SD message store, contacts, settings, identity).
    virtual void load(model::Model& m) = 0;
    // Apply pending results from the service tasks to `m`; append what changed.
    virtual void poll(model::Model& m, uint32_t now_ms, std::vector<Change>& out) = 0;
    // Wall clock in unix seconds, 0 if unknown. Source: network time (D17), later GNSS when it has a fix.
    virtual int64_t now() = 0;

    // ---- security (docs/13 §6, §10)
    // Check the PIN and unwrap the storage keys. The firmware decides lockout/shred; the UI only shows the result.
    virtual bool unlock(const std::string& pin) = 0;
    // UI is showing the neutral lock screen; the device may sleep. Until unlock() succeeds nobody reads the open
    // thread or room: new lines stay unread.
    virtual void locked() = 0;

    // ---- messages
    // Find or create a conversation; returns its id. Also called whenever a thread is shown (must be idempotent for
    // an existing conversation): the firmware keeps the full history of that one conversation loaded.
    virtual uint32_t openConversation(model::Kind kind, const std::string& address, const std::string& title) = 0;
    // SMS: the tap on Send is the confirmation. False = refused, nothing was kept: `why` says it in a few words and the
    // UI keeps the draft. After true the text lives in the conversation; if the service refuses it later, its bubble
    // turns Failed with `unsent` and `retryable` set.
    virtual bool sendMessage(uint32_t conv, const std::string& text, std::string& why) = 0;
    virtual void dropMessage(uint32_t conv, uint32_t msg) = 0;  // forget an `unsent` one
    // The stored history of the open thread or room is shown in windows. historyPage: load the one before (-1) or
    // after (+1); false = there is none. historyAtNewest: whether the reader is at the bottom; while they are not, a
    // new message must not move what they read, and new lines of an open room stay unread and are reported with
    // Change::Rrc, like those of a room that is not open. Opening another thread or room starts at the bottom.
    virtual bool historyPage(int dir) = 0;
    virtual void historyAtNewest(bool at_bottom) = 0;
    virtual void markRead(uint32_t conv) = 0;  // the UI calls it when the newest message is on screen

    // ---- calls (speakerphone only, docs/00)
    virtual void dial(const std::string& number) = 0;
    virtual void answer() = 0;
    virtual void hangUp() = 0;  // also rejects an incoming call
    virtual void dtmf(char digit) = 0;
    virtual void setMute(bool mute) = 0;
    virtual void setVolume(uint8_t step) = 0;
    virtual void markCallsSeen() = 0;

    // ---- voice notes (D21): Codec2 700C in an LXMF audio field, LXMF conversations only
    // Start recording; stops by itself at kMemoMaxMs. Refused while Settings > Privacy > Microphone is off, and
    // switching it off ends and discards a take (saveSettings).
    virtual void startMemo(uint32_t conv) = 0;
    virtual void stopMemo(bool send) = 0;                  // end the take: send it, or discard it
    virtual void playMemo(uint32_t conv, uint32_t msg) = 0;  // play a voice note; again = stop

    // ---- public warnings (cell broadcast, D19)
    virtual void acknowledgeWarning(uint32_t id) = 0;

    // ---- mesh
    virtual void announce() = 0;  // the result lands in model.mesh.announce_state
    virtual void syncPropagation() = 0;  // over whatever link Reticulum has (LoRa first)

    // ---- RRC, Reticulum Relay Chat (D31): results land in model.rrc (Change::Rrc, Change::RrcLines)
    // Hubs are addressed by destination hash hex. A session starts only from rrcConnect (D32: never at boot, to save
    // power); rrcConnect("") closes it. While a session is open the core reconnects by itself after a lost link.
    virtual void rrcConnect(const std::string& hub) = 0;
    virtual void rrcSaveHub(const std::string& hub, bool saved) = 0;  // bookmark / forget
    virtual void rrcNickname(const std::string& nick) = 0;
    virtual void rrcDirectory() = 0;  // ask the hub for its room list
    virtual void rrcJoin(const std::string& room, bool join) = 0;  // join or leave
    // Load the lines of one room into model.rrc.lines and keep them current (marks the room read while the
    // reader is at the newest line, historyAtNewest);
    // "" closes it. Shares the core's one history window with LXMF threads: opening a room closes a thread's.
    virtual void rrcOpenRoom(const std::string& room) = 0;
    // Remove the stored lines of one room from this device (D41). The hub and the other members keep theirs.
    virtual void rrcClearHistory(const std::string& room) = 0;
    // To the open room; model.rrc.sending until it settles. False = refused at once (`why`). An accepted message that
    // is not sent after all raises model.rrc.send_refused, and the UI gives the text back.
    virtual bool rrcSend(const std::string& text, std::string& why) = 0;

    // ---- Wi-Fi (D29): results land in model.wifi_scan (Change::Status)
    virtual void wifiScan() = 0;  // refused under radio silence (model.wifi_scan_problem)

    // ---- range test (Tools, D45): results land in model.range (Change::Range)
    // Asks `dest` once a minute for 30 minutes at most (net::RangeTest) and logs each result on the SD card. It goes on
    // behind the lock screen; the page stops it when it is left. Refused under radio silence (range.state.end).
    virtual void rangeStart(const std::string& dest, const std::string& name) = 0;
    virtual void rangeStop() = 0;
    // Log the position too. Powers the GPS receiver while a test runs; never saved as a setting, off when the page is left.
    virtual void rangePosition(bool on) = 0;

    // ---- persistence
    virtual void saveSettings(const model::Settings& s) = 0;  // applies them too (power rails, modem)
    virtual void saveContact(const model::Contact& c) = 0;

    // ---- power
    // Both quiesce the mesh first (flash writes done, radio idle). restart() reboots. powerOff() cuts the battery
    // path once the screen shows the "off" picture; with USB connected that cannot work, and the backend reports it
    // through shell::powerOffFailed(). If the writes do not finish the backend does neither: it calls
    // shell::shutdownFailed(), and only a call with `force` (the user chose it there) goes ahead anyway.
    virtual void restart(bool force) = 0;
    virtual void powerOff(bool force) = 0;

    // ---- feedback
    virtual void alert(Alert a) = 0;  // haptics/beep; ringing is the modem task's job
    virtual void setFrontlight(uint8_t level) = 0;
};

}  // namespace bothy::ui
