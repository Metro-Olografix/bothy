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
    virtual void locked() = 0;  // UI is showing the neutral lock screen; the device may sleep

    // ---- messages
    // Find or create a conversation; returns its id. Also called whenever a thread is shown (must be idempotent for
    // an existing conversation): the firmware keeps the full history of that one conversation loaded.
    virtual uint32_t openConversation(model::Kind kind, const std::string& address, const std::string& title) = 0;
    virtual void sendMessage(uint32_t conv, const std::string& text) = 0;  // SMS: the tap on Send is the confirmation
    virtual void markRead(uint32_t conv) = 0;

    // ---- calls (speakerphone only, docs/00)
    virtual void dial(const std::string& number) = 0;
    virtual void answer() = 0;
    virtual void hangUp() = 0;  // also rejects an incoming call
    virtual void dtmf(char digit) = 0;
    virtual void setMute(bool mute) = 0;
    virtual void setVolume(uint8_t step) = 0;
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

    // ---- Wi-Fi (D29): results land in model.wifi_scan (Change::Status)
    virtual void wifiScan() = 0;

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
    virtual void alert(Alert a) = 0;  // haptics/beep; ringing is the modem task's job
    virtual void setFrontlight(uint8_t level) = 0;
};

}  // namespace bothy::ui
