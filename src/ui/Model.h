// Model — everything the UI shows, as plain data (standard C++ only, no LVGL, no Arduino).
//
// Ownership and threading: one Model lives in the UI task. Service tasks (modem, Reticulum, power) never touch it
// directly; the Backend (Backend.h) applies their results to the Model from inside Backend::poll(), which the UI task
// calls. The simulator's FakeBackend follows the same contract, so screens behave the same on the desktop.
//
// Scope: only features implemented below the UI (Rust core, modem core, voice notes, the LTE data link of D24).
// Deferred scope (Wi-Fi, messenger gateway, D1) and features with nothing behind them yet (notes, GNSS) were removed;
// git history keeps the earlier designs (docs/15).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "net/LoraProfile.h"
#include "net/NetEvents.h"
#include "net/RangeTest.h"

namespace bothy::model {

// ---------------------------------------------------------------- messages

// Where a conversation lives.
enum class Kind : uint8_t {
    Lxmf,  // Reticulum/LXMF peer (M1)
    Sms,   // SMS through the A7682E (M3)
};

// Link that carried (or will carry) a message.
// Unknown: the backend does not know, and the UI then says nothing (the core's history has no route per message).
enum class Via : uint8_t { Unknown, LoRa, Cellular, Propagation, Lte };  // Lte: the Reticulum hub over LTE (D24)

enum class Delivery : uint8_t {
    Received,
    Queued,     // waiting for a link (LoRa TX off, LTE on demand not up yet, no path yet)
    Sending,
    Sent,       // left the device (LXMF: packet sent / SMS: +CMGS ok)
    Delivered,  // LXMF delivery proof received
    Failed,
};

struct Message {
    uint32_t id = 0;
    bool outgoing = false;
    std::string text;  // sanitised for display when it entered the Model (ui/Text.h)
    int64_t time = 0;  // unix seconds
    Delivery state = Delivery::Received;
    Via via = Via::Unknown;
    uint16_t audio_ms = 0;      // voice note length (D21), 0 = text only
    bool audio_played = false;  // incoming voice note listened to
    bool retryable = false;     // Failed, and `text` is the whole message: the UI offers to send it again
    bool unsent = false;        // only in RAM: the service refused it, no stored record (Backend::dropMessage)
};

struct Conversation {
    uint32_t id = 0;
    Kind kind = Kind::Lxmf;
    std::string title;    // contact name or number
    std::string address;  // LXMF destination hash (hex) or phone number
    uint16_t unread = 0;
    std::vector<Message> messages;
    bool loading = false;             // the thread's history is being read
    bool older = false, newer = false;  // more stored messages before / after `messages` (Backend::historyPage)
};

// ---------------------------------------------------------------- contacts and calls

struct Contact {
    uint32_t id = 0;
    std::string name;
    std::string phone;  // empty = none
    std::string lxmf;   // destination hash hex, empty = none
};

enum class CallDir : uint8_t { Incoming, Outgoing, Missed };

struct CallLogEntry {
    std::string number;
    std::string name;  // resolved from contacts, may be empty
    CallDir dir = CallDir::Incoming;
    int64_t time = 0;
    uint32_t duration_s = 0;
    bool seen = false;  // missed calls stay counted until the call log is opened
};

enum class CallState : uint8_t { Idle, Dialing, Alerting, Incoming, Active };

struct Call {
    CallState state = CallState::Idle;
    std::string number;
    std::string name;
    int64_t started = 0;  // unix seconds when it became Active
    bool muted = false;
    uint8_t volume = 3;   // AT+CLVL step, 0..5 (range to confirm on hardware, docs/09 Q5)
};

// ---------------------------------------------------------------- device status

enum class ModemState : uint8_t { Off, Booting, Registering, Idle, NoSim, Error };

// PPP over the modem's data DLCI (D24, docs/14 option B). Same order as firmware datalink::State.
enum class DataLink : uint8_t { Down, Starting, Up, Failed };

// Wi-Fi station (D29).
enum class WifiState : uint8_t { Off, Connecting, Connected, NoNetwork };
// Which IP link carries Reticulum (the hub) right now; same order as net::Uplink.
enum class Uplink : uint8_t { None, Wifi, Lte };

struct WifiScanResult {
    std::string ssid;  // sanitised for display
    int8_t rssi = 0;   // dBm
    bool secure = true;
};

struct Status {
    bool storage_ok = true;  // microSD mounted (shares the tray with the SIM, docs/08)

    bool lora_ok = false;  // SX1262 up and in continuous RX

    ModemState modem = ModemState::Off;
    std::string operator_name;  // "TIM"
    std::string rat;            // "4G", "2G"
    int8_t signal_bars = -1;    // 0..4, -1 unknown

    DataLink data = DataLink::Down;  // LTE data link (D24)
    bool hub_up = false;             // Reticulum TCP interface to the hub connected (over the active uplink)

    WifiState wifi = WifiState::Off;  // D29
    std::string wifi_ssid;            // connected (or being joined) network
    int8_t wifi_rssi = 0;             // dBm while connected
    Uplink uplink = Uplink::None;     // the link the hub uses

    int8_t battery_pct = -1;  // -1 unknown
    bool charging = false;

    // GNSS (owner request 2026-12-09: no clock outdoors, is the GNSS working?): satellites in use from the last
    // GGA, -1 while the receiver is off or silent; fix = the last GGA reported a fix.
    int8_t gnss_sats = -1;
    bool gnss_fix = false;
};

// ---------------------------------------------------------------- Reticulum

struct Announce {
    std::string name;  // display name from the announce app data
    std::string hash;  // destination hash hex
    uint8_t hops = 0;
    int64_t heard = 0;  // unix seconds
    int16_t rssi = 0;   // dBm, last packet
    float snr = 0;      // dB
    bool propagation_node = false;
};

enum class AnnounceState : uint8_t { None, Asked, Queued, Sent, Failed };

struct Mesh {
    std::string identity_hash;  // own LXMF delivery destination, hex
    std::string lora_summary;   // the parameters in use, net::loraSummary
    std::string propagation_node;  // name or short hash of the node in use, empty = none known
    std::string sync_state;        // last propagation sync result in words, empty = never synced this boot
    int64_t last_sync = 0;         // propagation node, unix seconds; 0 = never
    int64_t last_announce = 0;
    AnnounceState announce_state = AnnounceState::None;  // the last announce asked for from the UI
    uint32_t paths = 0;
    std::vector<Announce> announces;
};

// ---------------------------------------------------------------- RRC, Reticulum Relay Chat (D31)

// Session with one hub at a time (the core's RustRrcEngine). Same order as handheld::rrc::Phase, with Off for
// Disconnected.
enum class RrcPhase : uint8_t { Off, Finding, Connecting, Identifying, Greeting, Online, Recovering };
// Same order as handheld::rrc::RoomPhase. Saved = known (joined before) but not joined in this session.
enum class RrcRoomState : uint8_t { Saved, Joining, Joined, Leaving, Recovering, NeedsKey, Error, Available };

struct RrcHub {
    std::string address;  // destination hash hex
    std::string name;     // from the hub's announce, sanitised
    std::string route;    // "LoRa", "TCP", "" = no path yet
    uint8_t hops = 0;
    bool saved = false;   // bookmarked (persisted by the core)
    bool heard = false;   // announce heard since boot
    bool active = false;  // the session's hub
};

struct RrcRoom {
    std::string name;   // normalised by the core
    std::string topic;  // sanitised
    RrcRoomState state = RrcRoomState::Saved;
    uint16_t unread = 0;
    bool muted = false;
    std::string problem;  // why a join failed ("Banned from this channel"), empty = none
};

struct RrcLine {
    uint32_t id = 0;       // stable across reloads of the room
    bool outgoing = false;
    std::string nick;      // "nick / 1a2b3c..." as the core shows it (nicknames are not unique), sanitised
    std::string text;      // sanitised
    int64_t time = 0;      // unix seconds
    Delivery state = Delivery::Received;  // outgoing: Sending, Sent (hub confirmed: Delivered), Failed
};

struct RrcTopic {
    std::string name, topic;
};

struct Rrc {
    RrcPhase phase = RrcPhase::Off;
    std::string hub;       // hex of the session's hub, empty = none
    std::string hub_name;
    std::string nickname;
    std::string notice;    // last hub or session notice ("Connected", "Connection lost; reconnecting"), sanitised
    uint16_t body_limit = 350;  // bytes per message on this hub
    std::vector<RrcHub> hubs;
    std::vector<RrcRoom> rooms;           // joined and saved rooms of the session's hub
    std::vector<RrcTopic> directory;      // the hub's room list (/list)
    bool directory_pending = false;
    std::string directory_problem;        // the list is old, partial or did not come; empty = fine
    std::string open_room;                // room whose lines are loaded, empty = none
    std::vector<RrcLine> lines;           // newest last
    bool lines_loading = false;           // the room's history is being read
    bool older = false, newer = false;    // more stored lines (Backend::historyPage)
    bool sending = false;                 // a message to open_room is on its way (one at a time)
    uint32_t send_refused = 0;            // +1 each time an accepted message was not sent after all
    std::string send_error;               // why, for the last one

    bool online() const { return phase == RrcPhase::Online; }
    const RrcRoom* room(const std::string& name) const {
        for (const auto& r : rooms)
            if (r.name == name) return &r;
        return nullptr;
    }
    uint32_t unreadTotal() const {
        uint32_t n = 0;
        for (const auto& r : rooms)
            if (!r.muted) n += r.unread;
        return n;
    }
};

// ---------------------------------------------------------------- voice notes (D21)

// Longest voice note: ratspeak's recorder limit, RS_HANDHELD_MEMO_RECORD_BYTES (1500) of Codec2 700C at 4 bytes per
// 40 ms frame (protocol/src/memo.rs) = 15 s.
constexpr uint16_t kMemoMaxMs = 15000;

struct MemoState {
    enum class Phase : uint8_t { Idle, Recording, Recorded, Playing };
    Phase phase = Phase::Idle;
    uint32_t conv = 0;        // recording / recorded: target conversation; playing: the message's conversation
    uint32_t msg = 0;         // playing: the message
    uint16_t length_ms = 0;   // recorded: length of the take
};

// ---------------------------------------------------------------- public warnings (D19)

// A cell-broadcast public warning (IT-alert in Italy). Text is already sanitised by the modem core. Which message
// identifiers mean which severity is not decided in the UI: the identifier is shown as received.
struct PublicWarning {
    uint32_t id = 0;           // local id
    uint16_t message_id = 0;   // CBS message identifier (3GPP TS 23.041)
    std::string text;
    int64_t time = 0;          // unix seconds, 0 if unknown
    bool acknowledged = false;
};

// ---------------------------------------------------------------- settings

// What the home face shows about messages, next to its status icons. The face is also the lock screen, so this
// doubles as the lock-screen preview setting: counts by default, message text only on request (docs/13 §10).
//   Hidden = no message icons, Count = envelope/phone icons with counts, Full = counts + newest message text
enum class LockPreview : uint8_t { Hidden, Count, Full };

// What each of the three touch keys under the display does (Settings > Touch keys). Back / Home / Action keep their
// meaning on every screen (answer a call, unlock, acknowledge a warning); the others act on the face, the app list
// and inside apps.
enum class KeyAction : uint8_t { Back, Home, Action, ScrollDown, ScrollUp, Messages, Mesh, Sync, Lock, VoiceNote, None };
constexpr uint8_t kKeyActionCount = 11;

// Which link Reticulum prefers when both Wi-Fi and LTE exist (D29, src/net/LinkPolicy.h; same order as
// net::Priority).
enum class UplinkPriority : uint8_t { WifiFirst, LteFirst, WifiOnly, LteOnly };

struct WifiNetwork {
    std::string ssid;
    std::string password;  // plaintext until phase C (D13), like the identity
};

// When the LTE data link is up (D25; rules in src/net/DataPolicy.h, same order as net::DataMode).
enum class LteData : uint8_t { Off, OnDemand, Always };

// Interface access code (Reticulum IFAC, D8): network name and/or passphrase; both empty = IFAC off.
struct Ifac {
    std::string network;
    std::string passphrase;
    bool on() const { return !network.empty() || !passphrase.empty(); }
    bool operator==(const Ifac& o) const { return network == o.network && passphrase == o.passphrase; }
    bool operator!=(const Ifac& o) const { return !(*this == o); }
};

struct Settings {
    // Mesh
    std::string display_name = "Bothy";
    bool lora_tx = true;  // false = RX only (privacy mode, docs/13 §10)
    // Owner decision D9: +22 dBm by default (the SX1262 maximum, above the EU 868.0-868.6 MHz limit); the user can
    // lower it here. Frequency, bandwidth, SF and CR are the network's: a profile or typed by hand (D46).
    int8_t lora_tx_power_dbm = 22;
    net::LoraParams lora;
    // D37: the Max has an internal LoRa antenna and an SMA connector, chosen by an RF switch (XL9555 P04, docs/01).
    // Internal by default, as the expander's safe defaults.
    bool lora_external_antenna = false;

    // Reticulum
    uint16_t announce_min = 30;  // automatic announces: 0 = off, else 30..360 minutes (core AnnounceInterval.h)
    bool propagation = true;     // use a propagation node (automatic choice) for sync and offline delivery

    // LTE interface (D24, D25)
    bool modem_power = true;  // kill switch (docs/13 §9); also ends 112 and Reticulum over LTE
    LteData lte_data = LteData::OnDemand;
    uint16_t lte_sync_min = 0;  // On demand: a timed session (announce + sync) every N minutes, 0 = none
    std::string hub_host;       // Reticulum transport node reached over TCP; empty = no TCP interface
    uint16_t hub_port = 4242;   // RNS TCPServerInterface's usual port

    // Wi-Fi (D29): off by default; saved networks are tried in this order
    bool wifi_on = false;
    std::vector<WifiNetwork> wifi_networks;
    UplinkPriority uplink_priority = UplinkPriority::WifiFirst;

    // Advanced network policy (D8): defaults until the owner's network answers
    Ifac lora_ifac, hub_ifac;
    bool stamps_enforced = false;    // drop announces / path requests without a valid RNS 1.6 stamp
    bool ratchets_enforced = false;  // refuse opportunistic LXMF not encrypted to a ratchet

    // Privacy
    // Radio silence (D25): one switch that stops every transmission (LoRa RX only, LTE data off) without touching the
    // interface settings; the modem stays registered for 112. Backends apply lora_tx && !radio_silence and
    // radio_silence ? Off : lte_data.
    bool radio_silence = false;
    bool mic = true;  // ES8311 mic path (voice notes, D21); the call mic is wired to the modem
    LockPreview lock_preview = LockPreview::Count;
    bool banners = false;  // pop-up banner for new messages; off = a buzz only (less distraction)

    // Security
    uint16_t auto_lock_s = 60;  // 0 = never

    // Display
    uint8_t frontlight = 0;  // 0..3
    bool kbd_backlight = false;

    // Touch keys left (heart), centre (circle), right (send): defaults as on LilyGO's product photo.
    KeyAction touch_keys[3] = {KeyAction::Back, KeyAction::Home, KeyAction::Action};

    // What is in effect once radio silence is applied.
    bool loraTransmits() const { return lora_tx && !radio_silence; }
    LteData lteData() const { return radio_silence ? LteData::Off : lte_data; }
    bool wifiOn() const { return wifi_on && !radio_silence; }
};

// ---------------------------------------------------------------- Tools (D45)

constexpr uint32_t kNever = UINT32_MAX;

enum class StampState : uint8_t { Off, Searching, Held, Failed };  // D44, same order as mesh::AnnounceStamp::State

// What Tools shows and no other page does. Refreshed every second without a Change: the page looks when it needs to.
// Times are ages in seconds, kNever = has not happened since the start.
struct Diag {
    uint32_t up = 0;                 // since the start
    uint32_t queued = 0;             // messages that wait for a link
    uint32_t lora_rx = kNever, lora_tx = kNever;  // last valid Reticulum frame heard / last frame sent
    int16_t lora_rssi = 0;           // of the last frame heard
    float lora_snr = 0;
    uint32_t uplink = kNever;        // the IP link in use came up
    uint32_t hub = kNever;           // the hub connected (only while it is)
    uint32_t hub_rx = kNever;        // last packet from the hub
    uint32_t hub_drops = 0;          // lost while its link was up
    uint32_t lte_redials = 0;        // D43
    StampState stamp = StampState::Off;
};

struct Range {
    std::string dest, name;          // destination hash hex, and what to call it on screen
    bool position = false;           // write the position in the log: the next test only, off again when it ends
    bool fix = false;                // ... and the receiver has one
    net::RangeState state;
};

// ---------------------------------------------------------------- the whole thing

// An access code (IFAC) the user saved is applied by another task, and the core can refuse it. Refused: the previous
// one stays in use, and Settings carries that one again.
enum class IfacState : uint8_t { InForce, Pending, Refused };

// What the device offers (set by the backend at load). D24: the modem is a data link; cellular calls and SMS are
// frozen behind a flag that is off. D39: the 112 call is off too for now, behind its own flag.
struct Features {
    bool cellular = false;  // cellular voice calls and SMS
    bool emergency_call = false;  // 112 over the modem while cellular is off (D24); off for now (D39)
    bool phone() const { return cellular || emergency_call; }  // is there anything to dial at all
    bool lora_rx_only = true;  // LoRa "RX only" exists below the UI (not in the firmware's core yet)
};

struct Model {
    Features features;
    Status status;
    Settings settings;
    Mesh mesh;
    Call call;
    std::vector<Conversation> conversations;
    std::vector<Contact> contacts;
    std::vector<CallLogEntry> call_log;  // newest first
    std::vector<PublicWarning> warnings;  // newest first
    MemoState memo;
    Rrc rrc;  // D31
    std::vector<WifiScanResult> wifi_scan;  // last scan, strongest first
    bool wifi_scanning = false;
    std::string wifi_scan_problem;  // why there is no scan (radio silence...), empty = fine
    Diag diag;                // D45
    net::NetEventLog events;  // D45
    Range range;              // D45
    IfacState lora_ifac = IfacState::InForce, hub_ifac = IfacState::InForce;

    Conversation* conversation(uint32_t id) {
        for (auto& c : conversations)
            if (c.id == id) return &c;
        return nullptr;
    }
    Contact* contact(uint32_t id) {
        for (auto& c : contacts)
            if (c.id == id) return &c;
        return nullptr;
    }
    // LoRa transmits unless RX only (or radio silence) is set and the backend can do it.
    bool loraTransmits() const { return !features.lora_rx_only || settings.loraTransmits(); }
    uint32_t unreadTotal() const {
        uint32_t n = 0;
        for (const auto& c : conversations) n += c.unread;
        return n;
    }
    // Missed cellular calls. With cellular off (D24) incoming calls are rejected and 112 never calls back, so there
    // is nothing to count: no "missed" on the face or the app list.
    uint32_t missedCalls() const {
        if (!features.cellular) return 0;
        uint32_t n = 0;
        for (const auto& e : call_log)
            if (e.dir == CallDir::Missed && !e.seen) ++n;
        return n;
    }
};

}  // namespace bothy::model
