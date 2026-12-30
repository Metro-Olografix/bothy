// Mesh — Reticulum/LXMF over LoRa on the T-Deck Max (roadmap M1).
//
// Owns the vendored ratspeak runtime (src/core, Reticulum License): SX1262, flash and SD stores, identity, the Rust
// protocol runtime with its LoRa interface, discovery and the device-service task that polls them. The wiring
// follows ratspeak-handheld 2e91b8ed src/core/runtime/LvglApplication.cpp setup() (references/), minus Wi-Fi/TCP,
// GPS, audio and ratspeak's UI. The UI reaches it only through client() (FirmwareBackend).
//
// Boot order (AGENTS.md): the XL9555 must already have applied its safe defaults (LoRa rail on) and the entropy
// DRBG must be seeded before begin(): identity keys are generated in there.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace handheld {
class ServiceClient;
}

namespace bothy::fw::mesh {

// Bring up radio, stores, identity and the protocol runtime, then start the service task. Returns false if the
// mesh could not start; the rest of the firmware keeps running without it.
bool begin();
// From the UI task, every loop: drains service results into the client.
void loop();
bool running();
handheld::ServiceClient& client();

// Network settings kept below the core's UserConfig (D8, D24, D25): the Reticulum hub reached over LTE, the
// interface access codes and the stamp / ratchet policy. Stored in NVS "bothy_lte" (host, port) and "bothy_net";
// applied live by the device-service task (the hub is retargeted without a reboot).
struct NetSettings {
    std::string hub_host;
    uint16_t hub_port = 0;
    std::string lora_ifac_name, lora_ifac_pass;
    std::string hub_ifac_name, hub_ifac_pass;
    bool stamps_enforced = false;
    bool ratchets_enforced = false;
    bool operator==(const NetSettings& o) const {
        return hub_host == o.hub_host && hub_port == o.hub_port && lora_ifac_name == o.lora_ifac_name &&
               lora_ifac_pass == o.lora_ifac_pass && hub_ifac_name == o.hub_ifac_name &&
               hub_ifac_pass == o.hub_ifac_pass && stamps_enforced == o.stamps_enforced &&
               ratchets_enforced == o.ratchets_enforced;
    }
    bool operator!=(const NetSettings& o) const { return !(*this == o); }
};
const char* posixTimezone();                  // the POSIX TZ string in use (settings, else Central European time)
NetSettings netSettings();                    // UI task: in force, or the edit being applied
void setNetSettings(const NetSettings& ns);   // UI task: apply live; saved once the service task accepted it
// The last setNetSettings(). pending: not applied yet. *_refused: the core did not take that access code, and the one
// before it stays in force (netSettings() returns it).
struct NetResult {
    bool pending = false, lora_refused = false, hub_refused = false;
};
NetResult netResult();                        // UI task
bool hubConfigured();
// GNSS state for the status bar, updated by the service task: satellites in use (-1 = receiver off or silent)
// and whether the last GGA reported a fix.
struct Gnss {
    int8_t sats = -1;
    bool fix = false;
    bool powered = false;  // receiver rail on (D38: on demand, src/power/GnssPolicy.h)
};
Gnss gnss();
// D44: the proof-of-work stamp of this device's announces, as the service task last saw it. Without it they are ignored
// by nodes that enforce stamps.
struct AnnounceStamp {
    enum class State : uint8_t { Off, Searching, Held, Failed } state = State::Off;
    uint32_t mega_tries = 0;  // 2^20 candidates tried
    uint32_t work_s = 0;      // time spent searching, reboots included
    uint16_t value_fp = 0;    // 256 = 1.0: the value held, else the value searched for
};
AnnounceStamp announceStamp();
// What the interfaces carried and what became of announces and messages (Tools, D45), as the service task last saw it.
struct Traffic {
    uint32_t lora_rx_ms = 0, lora_tx_ms = 0, hub_rx_ms = 0;  // millis() of the last frame, 0 = never
    int16_t lora_rssi = 0;                                   // of the last LoRa frame heard
    float lora_snr = 0;
    uint32_t heard = 0, sent = 0;                            // announces since boot
    uint32_t failed = 0;                                     // messages that failed since boot
};
Traffic traffic();
// The range test's question (Tools, D45): the console's `probe`. UI task. `id` comes back in the reply; a new question
// replaces one that has not gone out yet.
void probe(const uint8_t dest[16], uint32_t id, bool position);
// Takes the question back: its stamp, its place in a queue. Only a frame already on the air goes out.
void probeCancel(uint32_t id);
// UI task: run `writer` once on the storage worker (app/ToolsLog). Nothing happens while the mesh is not running.
void writeLog(void (*writer)());
struct ProbeReply {
    uint32_t id = 0;
    bool sent = false, answered = false;  // !sent: refused, or its stamp took too long
    bool lora = false;                    // the answer came over LoRa, else over the hub
    uint32_t ms = 0;
    uint8_t hops = 0;
    int16_t rssi = 0;
    float snr = 0;
    bool position = false;                // asked for with this question, and there was a fix
    double lat = 0, lon = 0;
};
bool probeReply(ProbeReply& out);  // UI task: true once per reply
// The receiver stays on and reports the position with each reply. RAM only: never in NVS, off after a boot.
void probePosition(bool on);
bool probeHasFix();
bool hubConnected();                          // the TCP interface to the hub is connected (updated by the service task)
// D29: an IP uplink (Wi-Fi or LTE) is active. A change of uplink calls reconnectHub(): a TCP connection is bound to
// the link it was opened on, so the hub opens a new one over the new default netif.
// `metered` = LTE: the hub's keepalive is slower there (D43).
void setUplinkUp(bool up, bool metered);  // call it on every change, also from one uplink to the other
void reconnectHub();

// Serial console commands for bring-up without the UI (M1 acceptance by hand). Returns true if `line` was one.
//   mesh            status line         announce        send an announce now
//   stamp           the stamp of the own announces: held, or how far the search is
//   nodes           discovered nodes    send <hex> <t>  LXMF message to a destination hash
//   hub             hub and TCP state   (hub <host> <port> is handled in main.cpp, through the settings)
bool command(const char* line);

#if BOTHY_DEBUG_CONSOLE
// The service-task side of the `dbg` console (app/DebugConsole). Dev env only (src/CMakeLists.txt).
namespace debug {
struct CheckResults {
    bool announce = false, retune = false, join = false, welcome = false, settings = false;
};
enum class Op : uint8_t {
    Check,        // isolated in-memory protocol and settings checks
    Path,         // dest -> found, hops, iface; RSSI and SNR of the last LoRa frame
    RequestPath,  // dest; fresh = drop the known path first
    Delivery,     // dest + counter of an outgoing message -> found, status (LXMFStatus), if the engine still has it
    Hub,          // host + port: RAM-only hub without an access code; an empty host goes back to the saved one
};
struct Call {
    Op op = Op::Path;
    CheckResults checks;
    uint8_t dest[16] = {};
    uint32_t counter = 0;
    bool fresh = false;
    std::string host;
    uint16_t port = 0;
    bool ok = false, found = false;  // answers
    uint8_t hops = 0, iface = 0, status = 0;
    int rssi = 0;
    float snr = 0;
};
using Done = std::function<void(const Call&)>;
// UI task. Runs `call` in the service task through the service mailbox (Operation::Diagnostics), then `done` in the
// UI task. One call at a time: false = one is still out, or the mailbox is full.
bool submit(const Call& call, Done done);
// The saved hub and its access code stay in NVS and in `current` for the whole override: Mesh neither changes nor
// stores its network settings while one is on (an edit made meanwhile waits for the end of it).
enum class Override : uint8_t { Off, Pending, On };
Override hubOverride();
bool netUnsaved();  // an edit of the network settings is still only in RAM (it waits for the end of the override)
}  // namespace debug
#endif

}  // namespace bothy::fw::mesh
