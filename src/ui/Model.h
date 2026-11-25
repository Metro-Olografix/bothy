// Model — everything the UI shows, as plain data (standard C++ only, no LVGL, no Arduino).
//
// Ownership and threading: one Model lives in the UI task. Service tasks (modem, Reticulum, GNSS, power) never touch
// it directly; the Backend (Backend.h) applies their results to the Model from inside Backend::poll(), which the
// UI task calls. The simulator's FakeBackend follows the same contract, so screens behave the same on the desktop.
//
// Scope covers the agreed milestones M1–M5 and the proposed M6 (LTE data, docs/14) and M7 (apps and bridged
// messengers, docs/15). Proposed items are marked "proposed" below; they exist so the UI can be designed and
// discussed, not because the architecture is agreed (owner decisions in docs/13 §13).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bothy::model {

// ---------------------------------------------------------------- messages

// Where a conversation lives.
enum class Kind : uint8_t {
    Lxmf,     // Reticulum/LXMF peer (M1)
    Sms,      // SMS through the A7682E (M3)
    Bridged,  // external chat relayed by the owner-run gateway over LXMF (M7, proposed, docs/15 §4)
};

// External service behind a bridged conversation.
enum class Service : uint8_t { None, Telegram, Signal, WhatsApp };

// Link that carried (or will carry) a message.
enum class Via : uint8_t { LoRa, Lte, Wifi, Cellular, Propagation };

enum class Delivery : uint8_t {
    Received,
    Queued,     // waiting for a link (LoRa TX off, modem off, no path yet)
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
    Via via = Via::LoRa;
    uint16_t audio_ms = 0;      // voice note length (D21), 0 = text only
    bool audio_played = false;  // incoming voice note listened to
};

struct Conversation {
    uint32_t id = 0;
    Kind kind = Kind::Lxmf;
    Service service = Service::None;
    std::string title;    // contact name, number, or "Anna" for a bridged chat
    std::string address;  // LXMF destination hash (hex), phone number, or gateway puppet hash
    bool favourite = false;  // bridged: relayed over LoRa, not only on LTE sync (docs/15 §5)
    uint16_t unread = 0;
    std::vector<Message> messages;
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

// LTE data sub-state of the modem task (docs/14 §3). Proposed (M6).
enum class DataState : uint8_t { Off, Attaching, Up, Suspended /* CSFB call, docs/09 Q18 */ };

enum class GnssState : uint8_t { Off, Searching, Fix };

struct Status {
    bool storage_ok = true;  // microSD mounted (shares the tray with the SIM, docs/08)

    bool lora_ok = false;  // SX1262 up and in continuous RX

    ModemState modem = ModemState::Off;
    std::string operator_name;  // "TIM"
    std::string rat;            // "4G", "2G"
    int8_t signal_bars = -1;    // 0..4, -1 unknown

    DataState data = DataState::Off;  // proposed (M6)
    bool wifi_connected = false;      // proposed (docs/14 §7, owner decision docs/13 §13 item 7)

    int8_t battery_pct = -1;  // -1 unknown
    bool charging = false;

    GnssState gnss = GnssState::Off;
    uint8_t sats_used = 0;
    uint8_t sats_seen = 0;
    double lat = 0, lon = 0;  // degrees
    float alt_m = 0, hacc_m = 0;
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

struct Mesh {
    std::string identity_hash;  // own LXMF delivery destination, hex
    std::string lora_summary;   // "EU868 · network profile": the real parameters come from the owner's network (docs/05)
    bool tcp_up = false;        // Reticulum TCPClientInterface over LTE/Wi-Fi (proposed, docs/14 §6)
    std::string propagation_node;
    int64_t last_sync = 0;      // propagation node, unix seconds; 0 = never
    int64_t last_announce = 0;
    uint32_t paths = 0;
    std::vector<Announce> announces;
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

// ---------------------------------------------------------------- notes app

struct Note {
    uint32_t id = 0;
    std::string title;
    std::string body;
    int64_t modified = 0;
};

// ---------------------------------------------------------------- settings

enum class DataMode : uint8_t { Off, OnDemand, StayOnline };  // proposed (docs/14 §5: off by default)
// What the home face shows about messages, next to its status icons. The face is also the lock screen, so this
// doubles as the lock-screen preview setting: counts by default, message text only on request (docs/13 §10).
//   Hidden = no message icons, Count = envelope/phone icons with counts, Full = counts + newest message text
enum class LockPreview : uint8_t { Hidden, Count, Full };

struct Settings {
    // Mesh
    std::string display_name = "Bothy";
    bool lora_tx = true;  // false = RX only (privacy mode, docs/13 §10)
    // Owner decision D9: +22 dBm by default (the SX1262 maximum, above the EU 868.0-868.6 MHz limit); the user can
    // lower it here. Frequency, bandwidth, SF and CR are the network's and are not editable (D9/D16).
    int8_t lora_tx_power_dbm = 22;

    // Mobile network
    bool modem_power = true;     // kill switch (docs/13 §9); also kills data
    DataMode data_mode = DataMode::Off;
    std::string apn;             // user-set; stored encrypted under /bothy/ (docs/14 §4)
    uint16_t sync_every_min = 0; // 0 = manual only
    bool reticulum_over_lte = false;
    bool wifi = false;           // proposed, owner decision pending

    // Gateway (proposed, docs/15). Enabling a service requires accepting the risks in docs/15 §6 once.
    bool gateway_accepted = false;
    bool bridge_telegram = false;
    bool bridge_signal = false;
    bool bridge_whatsapp = false;

    // Privacy
    bool gnss_power = false;
    bool mic = true;  // ES8311 mic path (voice messages); call mic is wired to the modem
    LockPreview lock_preview = LockPreview::Count;
    bool banners = false;  // pop-up banner for new messages; off = a buzz only (less distraction)

    // Security
    uint16_t auto_lock_s = 60;  // 0 = never

    // Display
    uint8_t frontlight = 0;  // 0..3
    bool kbd_backlight = false;
};

// ---------------------------------------------------------------- the whole thing

struct Model {
    Status status;
    Settings settings;
    Mesh mesh;
    Call call;
    std::vector<Conversation> conversations;
    std::vector<Contact> contacts;
    std::vector<CallLogEntry> call_log;  // newest first
    std::vector<Note> notes;
    std::vector<PublicWarning> warnings;  // newest first
    MemoState memo;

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
    Note* note(uint32_t id) {
        for (auto& n : notes)
            if (n.id == id) return &n;
        return nullptr;
    }
    uint32_t unreadTotal() const {
        uint32_t n = 0;
        for (const auto& c : conversations) n += c.unread;
        return n;
    }
    uint32_t missedCalls() const {
        uint32_t n = 0;
        for (const auto& e : call_log)
            if (e.dir == CallDir::Missed && !e.seen) ++n;
        return n;
    }
};

}  // namespace bothy::model
