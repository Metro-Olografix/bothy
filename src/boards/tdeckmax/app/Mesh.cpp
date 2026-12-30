// Mesh — see Mesh.h. Wiring after ratspeak-handheld 2e91b8ed src/core/runtime/LvglApplication.cpp (setup() lines
// 492-791, 884-983, 1244; serviceNetworkPoll() 1369-1445), Reticulum License (LICENSE, NOTICE).
#include "app/Mesh.h"

#include <Arduino.h>
#include <Preferences.h>
#include <SPI.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include "config/BoardConfig.h"
#include "config/SettingsTransaction.h"
#include "config/UserConfig.h"
#include "hal/SharedSPIBus.h"
#include "protocol/ProtocolRuntime.h"
#include "radio/BoardRadio.h"
#include "radio/RadioSettings.h"
#include "reticulum/AnnounceManager.h"
#include "reticulum/IdentityManager.h"
#include "reticulum/LXMFManager.h"
#include "runtime/AnnounceScheduler.h"
#include "runtime/DeviceService.h"
#include "runtime/DiscoveryStartup.h"
#include "runtime/ServiceClient.h"
#include "runtime/ServiceRunner.h"
#include "runtime/ServiceWake.h"
#include <esp_timer.h>
#include "app/PowerManager.h"
#include "storage/FlashStore.h"
#include "storage/Hex.h"
#include "storage/MessageStore.h"
#include "storage/SDStore.h"
#include "app/DataLink.h"
#include "config/Timezones.h"
#include "hal/ClockConfidence.h"
#include "net/ClockCommand.h"
#include "hal/GPSManager.h"
#include "net/IfacGate.h"
#include "power/GnssPolicy.h"
#include "transport/LoRaInterface.h"
#include "transport/Ifac.h"
#include "transport/TCPClientInterface.h"
#include "util/AnnounceData.h"
#if BOTHY_DEBUG_CONSOLE
#include "app/DebugChecks.h"
#endif

bool bothyGnssPower(bool on);  // main.cpp: GNSS rail, XL9555 P02 (D38)

namespace bothy::fw::mesh {
namespace {

// One SPIClass for the whole bus: GxEPD2 (EpdPanel) uses the Arduino global `SPI` too, so radio, SD and panel share
// one SPI2 host instead of two SPIClass objects fighting over it. Every access takes SharedSPILock.
BoardRadio radio(&SPI, LORA_CS, SPI_SCK, SPI_MOSI, SPI_MISO, LORA_RST, LORA_IRQ, LORA_BUSY, LORA_RXEN, LORA_HAS_TCXO,
                 LORA_DIO2_AS_RF_SWITCH);
FlashStore flash;
SDStore sdStore;
MessageStore messageStore;
LXMFManager lxmf;
// In PSRAM (CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY): ~48 KB with the RRC session (D31), and internal RAM is
// what Wi-Fi and voice notes run short of (AGENTS.md). Only tasks touch it, never an ISR.
EXT_RAM_BSS_ATTR ProtocolRuntime protocolRuntime;
ProtocolBackend* backend = &protocolRuntime;
LoRaInterface loraIface(&radio);
AnnounceManager* announceManager = nullptr;
UserConfig userConfig;
IdentityManager identities;
handheld::DeviceService deviceService(*backend, messageStore, userConfig, identities, flash, sdStore);
handheld::ServiceClient serviceClient(deviceService.mailbox());
handheld::ServiceRunner serviceRunner(deviceService);
handheld::AnnounceScheduler announceScheduler;

// D24: Reticulum over the LTE data link, a TCP client to the owner's transport node. Host and port live in NVS
// "bothy_lte" (Settings > Interfaces > LTE, or the console's hub <host> <port>); without them there is no TCP
// interface until one is set. D25: changes apply live (TCPClientInterface::retarget), no reboot.
TCPClientInterface* hub = nullptr;
int hubId = -1;
std::atomic<bool> hubUp{false};
std::atomic<bool> hubSet{false};
std::atomic<uint32_t> uplinkId{0};       // D29: Wi-Fi or LTE carries IP (FirmwareBackend's uplink policy); 0 = neither
std::atomic<bool> hubReconnect{false};
// D44, service task -> UI task: `dbg state` and the console's `stamp`.
std::atomic<uint8_t> stampState{0};
std::atomic<uint32_t> stampMega{0}, stampWorkS{0};
std::atomic<uint16_t> stampValue{0};

// D8/D25 network settings: `current` is what the service task applied, `pending` what the UI asked for last.
std::mutex netLock;
NetSettings pendingNet;
std::atomic<bool> netPending{false};
NetSettings current;
std::atomic<bool> loraRefused{false}, hubRefused{false};  // written before netPending is cleared
using bothy::net::IfacGate;
IfacGate ifacGates[RS_HANDHELD_IFAC_SLOTS] = {};  // Blocked until configured

NetSettings loadNet() {
    NetSettings ns;
    Preferences p;
    if (p.begin("bothy_lte", false)) {  // read-write: no NOT_FOUND error on a fresh device
        ns.hub_host = p.getString("host", "").c_str();
        ns.hub_port = p.getUShort("port", 0);
        p.end();
    }
    if (p.begin("bothy_net", false)) {
        ns.lora_ifac_name = p.getString("l_net", "").c_str();
        ns.lora_ifac_pass = p.getString("l_pass", "").c_str();
        ns.hub_ifac_name = p.getString("h_net", "").c_str();
        ns.hub_ifac_pass = p.getString("h_pass", "").c_str();
        ns.stamps_enforced = p.getBool("stamps", false);
        ns.ratchets_enforced = p.getBool("ratchets", false);
        p.end();
    }
    return ns;
}

// Plaintext in NVS until phase C (D13), like the identity.
void storeNet(const NetSettings& ns) {
    Preferences p;
    if (p.begin("bothy_lte", false)) {
        p.putString("host", ns.hub_host.c_str());
        p.putUShort("port", ns.hub_port);
        p.end();
    }
    if (p.begin("bothy_net", false)) {
        p.putString("l_net", ns.lora_ifac_name.c_str());
        p.putString("l_pass", ns.lora_ifac_pass.c_str());
        p.putString("h_net", ns.hub_ifac_name.c_str());
        p.putString("h_pass", ns.hub_ifac_pass.c_str());
        p.putBool("stamps", ns.stamps_enforced);
        p.putBool("ratchets", ns.ratchets_enforced);
        p.end();
    }
}

// IFAC hooks for the drivers (transport/Ifac.h), device-service task only. With IFAC off on an interface the mask
// is a plain copy (also for the 516-byte Header2 frames the TCP hub wrap can produce, which the Rust mask refuses);
// unmask always goes through Rust, which drops frames that carry the IFAC flag where IFAC is off.
bool ifacMask(uint8_t id, const uint8_t* in, size_t n, uint8_t* out, size_t cap, size_t* outLen) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (id >= RS_HANDHELD_IFAC_SLOTS || ifacGates[id] == IfacGate::Blocked) return false;
    if (ifacGates[id] == IfacGate::Clear) {
        if (n > cap) return false;
        std::memcpy(out, in, n);
        *outLen = n;
        return true;
    }
    return ctx && rs_handheld_rns_ifac_mask(ctx, id, in, n, out, cap, outLen) == RS_HANDHELD_OK;
}
bool ifacUnmask(uint8_t id, const uint8_t* in, size_t n, uint8_t* out, size_t cap, size_t* outLen) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx || id >= RS_HANDHELD_IFAC_SLOTS || ifacGates[id] == IfacGate::Blocked) return false;
    return rs_handheld_rns_ifac_unmask(ctx, id, in, n, out, cap, outLen) == RS_HANDHELD_OK;
}

// False: refused, the interface goes on as before (IfacGate.h).
bool configureIfac(uint8_t id, const std::string& name, const std::string& pass, size_t tag) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx || id >= RS_HANDHELD_IFAC_SLOTS) return false;
    const auto st = rs_handheld_rns_ifac_configure(ctx, id, reinterpret_cast<const uint8_t*>(name.data()),
                                                   name.size(), reinterpret_cast<const uint8_t*>(pass.data()),
                                                   pass.size(), uint8_t(tag));
    uint8_t size = 0;
    const bool sized = rs_handheld_rns_ifac_size(ctx, id, &size) == RS_HANDHELD_OK;
    ifacGates[id] = bothy::net::ifacGate(st == RS_HANDHELD_OK && sized, !name.empty() || !pass.empty(),
                                         sized ? size : 0, ifacGates[id]);
    if (st != RS_HANDHELD_OK)
        Serial.printf("[rns] IFAC on interface %u: access code refused (%d), %s\n", id, int(st),
                      ifacGates[id] == IfacGate::Blocked ? "interface closed" : "the previous setting stays in use");
    return st == RS_HANDHELD_OK && ifacGates[id] != IfacGate::Blocked;
}

const char* ifacLabel(uint8_t id) {
    return ifacGates[id] == IfacGate::Coded ? "on" : ifacGates[id] == IfacGate::Clear ? "off" : "REFUSED (closed)";
}

// Access codes, stamps and ratchets (D8). Logs switches only, never the network name or passphrase. Returns the
// settings in force: `ns`, with the access code of `before` where the core refused the new one.
NetSettings applyPolicy(const NetSettings& ns, const NetSettings& before) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx) return before;
    NetSettings applied = ns;
    if (!configureIfac(RustInterfacePump::LORA_IFACE_ID, ns.lora_ifac_name, ns.lora_ifac_pass, handheld::ifac::LoraTagBytes)) {
        applied.lora_ifac_name = before.lora_ifac_name;
        applied.lora_ifac_pass = before.lora_ifac_pass;
    }
    // Checked also without a hub: the first TCP interface gets this id.
    if (!configureIfac(hubId >= 0 ? uint8_t(hubId) : RustInterfacePump::TCP_IFACE_BASE, ns.hub_ifac_name,
                       ns.hub_ifac_pass, handheld::ifac::TcpTagBytes)) {
        applied.hub_ifac_name = before.hub_ifac_name;
        applied.hub_ifac_pass = before.hub_ifac_pass;
    }
    rs_handheld_stamp_policy_t sp{};
    if (rs_handheld_rns_get_stamp_policy(ctx, &sp) == RS_HANDHELD_OK) {
        sp.stamps_enforced = ns.stamps_enforced ? 1 : 0;
        if (ns.stamps_enforced) sp.stamps_enabled = 1;
        rs_handheld_rns_set_stamp_policy(ctx, &sp);
    }
    rs_handheld_rns_set_enforce_ratchets(ctx, ns.ratchets_enforced ? 1 : 0);
    Serial.printf("[rns] network policy: IFAC LoRa %s, hub %s; stamps %senforced; ratchets %senforced\n",
                  ifacLabel(RustInterfacePump::LORA_IFACE_ID), hubId >= 0 ? ifacLabel(uint8_t(hubId)) : "off",
                  ns.stamps_enforced ? "" : "not ", ns.ratchets_enforced ? "" : "not ");
    return applied;
}

// Create or retarget the hub interface. False = try again later (the connect helper still owns the socket).
bool applyHub(const NetSettings& ns) {
    hubSet = !ns.hub_host.empty() && ns.hub_port;
    if (!hub) {
        if (!hubSet) {
            Serial.println("[lte] no Reticulum hub set (Settings > Interfaces > LTE, or console: hub <host> <port>)");
            return true;
        }
        TCPClientInterface::setUplink([] { return uplinkId.load(); });
        hub = new TCPClientInterface(ns.hub_host.c_str(), ns.hub_port, "LTE hub");
        hubId = protocolRuntime.pump().attachTcp(hub);
        const bool ok = hubId >= 0 && hub->start();
        Serial.printf("[lte] Reticulum TCP interface %s (connects while the LTE data link is up)\n",
                      ok ? "ready" : "FAILED");
        return true;
    }
    if (std::strcmp(hub->host(), ns.hub_host.c_str()) == 0 && hub->port() == ns.hub_port) return true;
    if (!hub->retarget(ns.hub_host.c_str(), ns.hub_port)) return false;
    protocolRuntime.pump().replaceTcp(size_t(hubId - RustInterfacePump::TCP_IFACE_BASE));
    hubUp = false;
    if (hub->valid()) hub->start();
    Serial.printf("[net] hub %s\n", hub->valid() ? "changed (applied live)" : "removed");
    return true;
}

#if BOTHY_DEBUG_CONSOLE
// `dbg hub` (Mesh.h, debug). The override is a copy of `current` with another hub and no hub access code: `current`
// is not touched and storeNet() is not reached, so the saved hub and its access code cannot be lost.
std::atomic<uint8_t> dbgHub{uint8_t(debug::Override::Off)};
bool dbgHubWanted = false;  // service task: Pending leads to On (true) or Off
std::string dbgHubHost;
uint16_t dbgHubPort = 0;
debug::Call dbgCall;        // owned by the UI task, except between submit and completion of its mailbox request
bool dbgCallOut = false;    // UI task

void pollDebugHub() {
    if (debug::Override(dbgHub.load()) != debug::Override::Pending) return;
    NetSettings ns = current;
    if (dbgHubWanted) {
        ns.hub_host = dbgHubHost;
        ns.hub_port = dbgHubPort;
        ns.hub_ifac_name.clear();
        ns.hub_ifac_pass.clear();
    }
    if (!applyHub(ns)) return;  // retried next poll
    // Closed first: if the core refuses the saved code on the way back, the hub stays closed instead of in clear.
    const uint8_t id = hubId >= 0 ? uint8_t(hubId) : RustInterfacePump::TCP_IFACE_BASE;
    ifacGates[id] = IfacGate::Blocked;
    configureIfac(id, ns.hub_ifac_name, ns.hub_ifac_pass, handheld::ifac::TcpTagBytes);
    dbgHub = uint8_t(dbgHubWanted ? debug::Override::On : debug::Override::Off);
    Serial.printf("[net] hub override %s; IFAC hub %s\n", dbgHubWanted ? "on (RAM only)" : "off", ifacLabel(id));
}

// Service task, from Operation::Diagnostics: the UI task does not touch dbgCall until the request completes.
void runDebugCall() {
    auto& c = dbgCall;
    c.ok = c.found = false;
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    const uint64_t now = protocolRuntime.nowMs();
    switch (c.op) {
        case debug::Op::Check: {
            // Keep the large fixture off the service stack. No driver, store or
            // live identity is attached to this separate endpoint.
            std::unique_ptr<BothyDebugChecks> checks(new (std::nothrow) BothyDebugChecks);
            c.ok = checks && checks->run(c.checks);
            return;
        }
        case debug::Op::Path: {
            int32_t has = 0;
            if (!ctx || rs_handheld_rns_has_path(ctx, c.dest, now, &has) != RS_HANDHELD_OK) return;
            c.ok = true;
            rs_handheld_route_t route{};
            if (!has || rs_handheld_rns_route(ctx, c.dest, now, &route) != RS_HANDHELD_OK ||
                route.kind != RS_HANDHELD_ROUTE_DIRECT)
                return;
            c.found = true;
            c.hops = route.hops;
            c.iface = route.interface_id;
            c.rssi = protocolRuntime.pump().lastLoraRssi();
            c.snr = protocolRuntime.pump().lastLoraSnr();
            return;
        }
        case debug::Op::RequestPath: {
            if (!ctx) return;
            if (c.fresh) rs_handheld_rns_drop_path(ctx, c.dest);
            uint8_t tag[16];
            esp_fill_random(tag, sizeof tag);
            const auto st = rs_handheld_rns_request_path(ctx, c.dest, tag, RustInterfacePump::LORA_IFACE_ID, now);
            c.ok = st == RS_HANDHELD_OK || st == RS_HANDHELD_PENDING;
            return;
        }
        case debug::Op::Delivery: {
            handheld::storage::RecordKey key;
            std::memcpy(key.peer, c.dest, 16);
            key.counter = c.counter;
            handheld::outgoing::StatusView view;
            c.ok = true;
            c.found = backend->lxmfStatus(key, view);
            if (c.found) c.status = uint8_t(view.desired);
            return;
        }
        case debug::Op::Hub:
            dbgHubWanted = !c.host.empty();
            dbgHubHost = c.host;
            dbgHubPort = c.port;
            // Nothing to undo: leave the hub connection alone.
            if (dbgHubWanted || debug::Override(dbgHub.load()) != debug::Override::Off)
                dbgHub = uint8_t(debug::Override::Pending);
            c.ok = true;
            return;
    }
}
#endif

// Service task: apply what the UI asked for, then save what is in force. A refused access code is never saved: after
// a reboot it would close the interface.
void pollNetSettings() {
    if (!netPending) return;
#if BOTHY_DEBUG_CONSOLE
    if (debug::Override(dbgHub.load()) != debug::Override::Off) return;  // applied and saved once it is over
#endif
    NetSettings want;
    {
        std::lock_guard<std::mutex> g(netLock);
        want = pendingNet;
    }
    if (!applyHub(want)) return;  // retried next poll
    const NetSettings applied = applyPolicy(want, current);
    if (applied != current) storeNet(applied);
    loraRefused = applied.lora_ifac_name != want.lora_ifac_name || applied.lora_ifac_pass != want.lora_ifac_pass;
    hubRefused = applied.hub_ifac_name != want.hub_ifac_name || applied.hub_ifac_pass != want.hub_ifac_pass;
    std::lock_guard<std::mutex> g(netLock);
    current = applied;
    if (pendingNet == want) netPending = false;
}

// GNSS (u-blox MIA-M10Q on UART2, power XL9555 P02): system time from the fix (D17; the modem's network time is the
// fallback, FirmwareBackend::now()). Position stays off unless the user enables it. D38: powered only in the windows
// of src/power/GnssPolicy.h (clock sync, daily refresh, console hold, location opt-in); the rail is on from the
// safe defaults until the first networkPoll decides.
GPSManager gps;
bothy::power::GnssPolicy gnssPolicy;
// Service task -> UI task: low byte satellites (int8, -1 = off), bit 8 = fix, bit 9 = powered.
std::atomic<uint16_t> gnssState{0x00FF};
// UI task (console) -> service task: hold the receiver on for this many ms (0 = no request).
std::atomic<uint32_t> gnssHoldMs{0};
std::atomic<bool> gnssRelease{false};  // console `gps off`
// Service task -> UI task (console): why it is on, and minutes until the next window.
std::atomic<uint8_t> gnssWhy{0};
std::atomic<uint32_t> gnssNextMin{0};
bool gnssRailOff = false;  // the expander confirmed it; the safe defaults power the receiver at boot

const char* posixTz() {
    const auto& s = userConfig.settings();
    // ratspeak's default index is New York; Bothy's owner is in Italy: Central European time until the user picks one.
    if (s.timezoneSet && s.timezoneIdx < TIMEZONE_COUNT) return TIMEZONE_TABLE[s.timezoneIdx].posixTZ;
    return "CET-1CEST,M3.5.0,M10.5.0/3";  // Timezones.h "Paris"
}

bool radioOnline = false;
bool started = false;
bool homeReadyPending = false;  // UI task: the boot announces were not requested yet
volatile bool announceRequested = false;  // set by the console (UI task), served by the service task

void applyRadio(const UserSettings& s, const char* context) {
    if (!radioOnline) return;
    if (!s.loraEnabled) {
        radio.sleep();
        Serial.printf("[lora] %s: disabled by config\n", context);
        return;
    }
    applyRadioSettings(radio, s);
    radioOnline = radio.isRadioOnline();
    Serial.printf("[lora] %s: %lu Hz, SF%d, BW%lu, CR4/%d, %d dBm, preamble %ld\n", context,
                  (unsigned long)s.loraFrequency, s.loraSF, (unsigned long)s.loraBW, s.loraCR, s.loraTxPower,
                  radioPreamble(s));
}

String displayName() {
    const String& n = userConfig.settings().displayName;
    return n.length() ? n : String("Bothy");
}

ProtocolBackend::AnnounceResult announceWithName() {
    if (deviceService.settingsApplyPending() || !backend->protocolReady() || !backend->isTransportActive() ||
        !(protocolRuntime.pump().loraOnline() || hubUp)) {
        Serial.println("[rns] announce skipped: protocol not ready, or neither LoRa nor the hub is up");
        return ProtocolBackend::AnnounceResult::Failed;
    }
    const rs::Bytes app = encodeAnnounceName(displayName(), backend->destinationHashHex().c_str());
    const auto r = backend->announce(app.data(), app.size());
    Serial.printf("[rns] announce %s (%u bytes app data)\n",
                  r == ProtocolBackend::AnnounceResult::Sent       ? "sent"
                  : r == ProtocolBackend::AnnounceResult::Deferred ? "queued"
                                                                    : "not sent",
                  unsigned(app.size()));
    return r;
}

void pollScheduledAnnounces() {
    using S = handheld::AnnounceScheduler;
    const auto ev = announceScheduler.poll(uint32_t(millis()), userConfig.settings().announceInterval,
                                           loraIface.isOnline() && loraIface.airtimeLimited(),
                                           [](S::Action, uint8_t) {
                                               const auto r = announceWithName();
                                               return r == ProtocolBackend::AnnounceResult::Sent ? S::Result::Sent
                                                      : r == ProtocolBackend::AnnounceResult::Deferred
                                                          ? S::Result::Deferred
                                                          : S::Result::Failed;
                                           });
    if (ev.action != S::Action::None)
        Serial.printf("[rns] %s announce: %s (attempt %u)\n", ev.action == S::Action::Startup ? "boot" : "periodic",
                      ev.result == S::Result::Sent       ? "sent"
                      : ev.result == S::Result::Deferred ? "queued"
                      : ev.result == S::Result::Skipped  ? "skipped, airtime busy"
                                                         : "not sent",
                      unsigned(ev.attempt));
}

// Probe: a round trip to a known destination, for the console's `probe <hex>` (D37) and Tools > Range test (D45).
// Reticulum has no echo, so it sends a path request and waits for the path response of a node that knows the way
// (protocol/ProbeWatch.h follows both; the route in use is left alone). The core sends a path request on every link that
// is up, whatever interface it is given (rsReticulumLite transport.rs retained_outbound_select: PathRequest => 0x7f), so
// with the hub connected both may answer. The console takes the first; the range test is about LoRa and gives LoRa its
// whole time. The other tasks only post requests; the Reticulum context is touched here, in its own task.
struct ProbeAsk {
    bool asked = false;
    bool position = false;  // of this question only
    uint8_t dest[16] = {};
    uint32_t id = 0;
};
std::mutex probeLock;
ProbeAsk probeAsks[2];  // console, range test
ProbeReply probeDone;
bool probeDoneNew = false;
std::atomic<bool> probePos{false}, probeFix{false};
enum class ProbePhase : uint8_t { Idle, Sending, Waiting } probePhase = ProbePhase::Idle;  // service task only
constexpr uint32_t kProbeTimeoutMs = 20000;  // to leave (the core gives a stamp up after 15 s), then for the answer

ProbeAsk probeAsk;      // service task only, like the next two
bool probeRange = false;
uint64_t probeAt = 0;

void pollProbe() {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx) return;
    auto& pump = protocolRuntime.pump();
    if (probePhase != ProbePhase::Idle && pump.probe().cancelRequested()) {  // its frames are dead already (ProbeWatch::live)
        pump.probeCancel();
        probePhase = ProbePhase::Idle;
        return;
    }
    const uint64_t now = protocolRuntime.nowMs();  // the transport's clock, not millis() (it wraps)
    const auto done = [&](ProbeReply r) {
        probePhase = ProbePhase::Idle;
        pump.probeCancel();  // settled: a copy still waiting on another link must not leave later
        if (probeRange) {
            r.id = probeAsk.id;
            if (probeAsk.position && probePos && gps.hasLocationFix()) {
                r.position = true;
                r.lat = gps.latitude();
                r.lon = gps.longitude();
            }
            std::lock_guard<std::mutex> g(probeLock);
            probeDone = r;
            probeDoneNew = true;
        } else if (!r.sent) {
            Serial.println("[probe] the path request was not sent");
        } else if (!r.answered) {
            Serial.printf("[probe] no reply in %lu s\n", (unsigned long)(kProbeTimeoutMs / 1000));
        } else {
            Serial.printf("[probe] reply in %lu ms, %u hops, via %s", (unsigned long)r.ms, unsigned(r.hops), r.lora ? "LoRa" : "TCP");
            if (r.lora) Serial.printf(", rssi %d dBm snr %.1f dB", int(r.rssi), double(r.snr));
            Serial.println();
        }
    };
    if (probePhase == ProbePhase::Idle) {
        {
            std::lock_guard<std::mutex> g(probeLock);
            probeRange = !probeAsks[0].asked;
            if (!probeAsks[probeRange].asked) return;
            probeAsk = probeAsks[probeRange];
            probeAsks[probeRange].asked = false;
        }
        uint8_t tag[16];
        esp_fill_random(tag, sizeof tag);
        pump.probeBegin(probeAsk.dest, tag, probeRange ? probeAsk.id : 0);
        const auto st = rs_handheld_rns_request_path(ctx, probeAsk.dest, tag, RustInterfacePump::LORA_IFACE_ID, now);
        if (st != RS_HANDHELD_OK && st != RS_HANDHELD_PENDING) return done({});
        probePhase = ProbePhase::Sending;
        probeAt = now;
        if (!probeRange)
            Serial.printf("[probe] path request on every link that is up%s\n", st == RS_HANDHELD_PENDING ? " (stamp first)" : "");
        return;
    }
    const auto& w = pump.probe();
    const bool late = now - probeAt > kProbeTimeoutMs;
    if (probePhase == ProbePhase::Sending) {
        if (w.sentOn(true) || (!probeRange && w.sentOn(false))) {
            probePhase = ProbePhase::Waiting;
            probeAt = now;
        } else if (late) {
            done({});
        }
        return;
    }
    const bool lora = w.heardOn(true).heard;
    const auto& h = w.heardOn(lora);
    if (!late && !(h.heard && (lora || !probeRange))) return;
    ProbeReply r;
    r.sent = true;
    r.answered = h.heard;
    r.lora = lora;
    r.ms = h.ms;
    r.hops = h.hops;
    if (lora) {
        r.rssi = h.rssi;
        r.snr = h.snr;
    }
    done(r);
}

// Tools (D45): what the interfaces carried, for the UI task.
std::mutex trafficLock;
Traffic trafficNow;
uint32_t failedMessages = 0;  // service task
std::atomic<void (*)()> logWriter{nullptr};  // a job for the storage worker (writeLog)

void publishTraffic() {
    static uint32_t lastAnnounce = 0, sent = 0;
    if (const uint32_t at = uint32_t(backend->lastAnnounceTime()); at != lastAnnounce) {
        lastAnnounce = at;
        ++sent;
    }
    const auto& a = protocolRuntime.pump().activity();
    std::lock_guard<std::mutex> g(trafficLock);
    trafficNow.lora_rx_ms = a.rxMs[RustInterfacePump::LORA_IFACE_ID];
    trafficNow.lora_tx_ms = a.txMs[RustInterfacePump::LORA_IFACE_ID];
    trafficNow.hub_rx_ms = hubId >= 0 ? a.rxMs[hubId] : 0;
    trafficNow.lora_rssi = a.loraRssi;
    trafficNow.lora_snr = a.loraSnr;
    trafficNow.heard = protocolRuntime.pumpCounters().rxAnnounces;
    trafficNow.sent = sent;
    trafficNow.failed = failedMessages;
}

// Runs in the device-service task (core 0) once the storage owner is bound.
void networkPoll() {
    const int64_t pollStart = esp_timer_get_time();
    uint32_t protoUs = 0;
    bool protoRan = false;
    static bool bootRecorded = false;
    if (!bootRecorded && backend->pollRadioBeforeBlockingWork()) {
        bootRecorded = true;
        Preferences prefs;
        if (prefs.begin(BOARD_BOOT_NAMESPACE, false)) {
            prefs.putInt("bootc", 0);
            prefs.end();
        }
    }
    static uint32_t lastRns = 0;
    const uint32_t now = millis();
    // ratspeak: protocol/radio no more often than every 10 ms. A frame waiting in the radio (DIO1 woke this
    // task) is served on this pass.
    if (now - lastRns >= 10 || radio.packetAvailable) {
        lastRns = now;
        const int64_t t0 = esp_timer_get_time();
        backend->loop();
        protoUs = uint32_t(esp_timer_get_time() - t0);
        protoRan = true;
    }
    pollProbe();  // after the pass that takes frames in: a reply is timed when it comes
    publishTraffic();
    if (const auto writer = logWriter.load(); writer && messageStore.requestLogWrite(writer)) logWriter = nullptr;
#if BOTHY_DEBUG_CONSOLE
    pollDebugHub();
#endif
    pollNetSettings();
    if (hub && hubReconnect) {
        // Same host, new connection over the new uplink. retarget() clears the host, so copy it first.
        const std::string host = hub->host();
        const uint16_t port = hub->port();
        if (hub->retarget(host.c_str(), port)) {
            hubReconnect = false;
            hubUp = false;
            protocolRuntime.pump().replaceTcp(size_t(hubId - RustInterfacePump::TCP_IFACE_BASE));
            if (hub->valid()) hub->start();
            Serial.println("[net] hub reconnecting over the new uplink");
        }
    }
    if (hub) {
        hub->loop();
        // D25: announce once per hub connection, so the transport node learns the path back to this device while
        // the on-demand link is up.
        const bool up = hub->isConnected();
        if (up && !hubUp) {
            Serial.println("[net] hub connected: announcing");
            announceRequested = true;
        }
        hubUp = up;
    }
    const auto& us = userConfig.settings();
    {
        const uint32_t now = millis();
        if (const uint32_t hold = gnssHoldMs.exchange(0)) gnssPolicy.hold(now, hold);
        bothy::power::GnssInputs in;
        in.time_enabled = us.gpsTimeEnabled;
        // The range test's position (D45) needs the receiver as the location setting does, but is never stored.
        const bool location = us.gpsLocationEnabled || probePos;
        in.location_enabled = location;
        static bool locationWas = false;
        gps.setLocationSaved(us.gpsLocationEnabled);
        if (gps.isRunning() && location != locationWas) gps.setLocationEnabled(location);
        locationWas = location;
        in.clock_synced = handheld::ClockConfidence::synchronized();
        in.gnss_syncs = gps.timeSyncCount();
        if (gnssRelease.exchange(false)) gnssPolicy.release(in, now);
        const bool want = gnssPolicy.step(in, now);
        if (want && !gps.isRunning()) {
            Serial.printf("[gps] on: %s\n", bothy::power::GnssPolicy::name(gnssPolicy.why()));
            gps.setPowerControl(bothyGnssPower);
            gps.setPosixTZ(posixTz());
            gps.setTimeEnabled(us.gpsTimeEnabled);
            gps.setLocationEnabled(location);
            gnssRailOff = false;
            gps.begin();
        } else if (!want && gps.isRunning()) {
            gnssRailOff = gps.stop();
            Serial.printf("[gps] off until the next window in %lu min (clock %s)\n",
                          (unsigned long)(gnssPolicy.msUntilNextWindow(now) / 60000),
                          in.clock_synced ? "synchronized" : "not synchronized");
        } else if (!want && !gnssRailOff) {  // at boot, or the expander did not take it: until it does
            static uint32_t triedAt = 0;
            if (!triedAt || now - triedAt >= 1000) {
                triedAt = now | 1;
                gnssRailOff = bothyGnssPower(false);
            }
        }
        gnssWhy.store(uint8_t(gnssPolicy.why()));
        gnssNextMin.store(gnssPolicy.msUntilNextWindow(now) / 60000);
    }
    if (gps.isRunning()) gps.loop();
    probeFix = gps.isRunning() && gps.hasLocationFix();
    // Light sleep and the pace of this task (docs/03 plan steps 3-4). The GNSS UART loses bytes in light sleep and
    // fills its buffer in ~65 ms, so the receiver keeps the chip awake and the pace short. So does everything that
    // moves forward one pass at a time: a frame on its way out or half received (TX completion is polled; the
    // radio is deaf until it is seen), an IP link (the hub socket is polled), a pending announce or probe, a
    // stamp being computed (1 ms per pass: RustStampWork, the path-request stamp), a received message being
    // stored, a storage operation in flight (the write queue's results are polled), a voice note. A message that
    // waits for the network (a path, a proof, a retry in seconds) does not: DIO1 wakes the task. Otherwise the node
    // only listens.
    bothy::fw::pm::hold(bothy::fw::pm::Hold::Gnss, gps.isRunning());
    {
        bool probing;
        {
            std::lock_guard<std::mutex> g(probeLock);
            // Not while it waits for the reply: DIO1 wakes the task.
            probing = probeAsks[0].asked || probeAsks[1].asked || probePhase == ProbePhase::Sending;
        }
        const uint16_t why = uint16_t(
            (gps.isRunning() ? 1 : 0) | (loraIface.busy() ? 2 : 0) | (uplinkId.load() ? 4 : 0) |
            (announceRequested ? 8 : 0) | (probing ? 16 : 0) |
            (protocolRuntime.stampBusy() || protocolRuntime.pump().pathRequestStampBusy() ? 32 : 0) |
            (protocolRuntime.incomingPending() ? 64 : 0) | (messageStore.writeQueue().drainCount() > 0 ? 128 : 0) |
            (!protocolRuntime.voiceDrained() ? 256 : 0) |
            // D44: the announce stamp, 16 ms of work per pass. The chip may light-sleep between two passes.
            (protocolRuntime.destinationStampBusy() ? 512 : 0));
        handheld::serviceQuietMs(why ? 10 : 100, why);
    }
    {
        const bool talking = gps.isRunning() && gps.baudDetected();
        const int sats = !talking ? -1 : gps.satellites() > 99 ? 99 : gps.satellites() < 0 ? 0 : gps.satellites();
        gnssState.store(uint16_t(uint8_t(int8_t(sats))) | (talking && gps.fixQuality() > 0 ? 0x100 : 0) |
                        (gps.isRunning() || !gnssRailOff ? 0x200 : 0));  // powered
    }
    {
        const auto& stamp = protocolRuntime.destinationStamp();
        stampMega = uint32_t(stamp.tries() >> 20);
        stampWorkS = stamp.workMs() / 1000;
        stampValue = uint16_t(stamp.held() ? stamp.valueFp() : stamp.targetFp());
        stampState = uint8_t(stamp.state());
    }
    if (backend->pollRadioBeforeBlockingWork()) pollScheduledAnnounces();
    if (announceRequested && backend->pollRadioBeforeBlockingWork()) {
        announceRequested = false;
        announceWithName();  // a deferred one (storage busy) is retried by ProtocolRuntime::loop after 1 s
    }
    if (announceManager && backend->pollRadioBeforeBlockingWork()) announceManager->loop();

    static uint32_t lastBeat = 0;
    if (millis() - lastBeat >= 60000) {
        lastBeat = millis();
        const auto& st = deviceService.ownerStatus();
        Serial.printf("[rns] heap %lu psram %lu stack %lu paths %u links %u queued %d lora %s\n",
                      (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getFreePsram(),
                      (unsigned long)st.stackFree, unsigned(backend->pathCount()), unsigned(backend->linkCount()),
                      backend->lxmfQueuedCount(), loraIface.isOnline() ? "online" : "offline");
    }
    handheld::servicePaceNet(uint32_t(esp_timer_get_time() - pollStart), protoUs, protoRan);
}

void installHooks() {
    deviceService.pollNetwork = networkPoll;
    // Counted only: neither the peer nor the message is kept (Tools > Events, D45).
    backend->setStatusCallback([](const std::string& peer, double, uint32_t counter, auto status) {
        static size_t last = 0;  // the same failure may be reported twice
        const size_t which = (std::hash<std::string>()(peer) ^ counter) | 1;
        if (!handheld::messaging::failedStatus(uint8_t(status))) {
            if (which == last) last = 0;  // sent again: it may fail again
        } else if (which != last) {
            last = which;
            ++failedMessages;
        }
    });
#if BOTHY_DEBUG_CONSOLE
    deviceService.diagnostics = [](uint32_t) { runDebugCall(); };
#endif
    deviceService.networkStatus = [](handheld::Status& s) {
        s.radio = radioOnline && radio.isRadioOnline();
        s.lora = loraIface.isOnline();
        s.frequency = radio.getFrequency();
        s.bandwidth = radio.getSignalBandwidth();
        s.sf = radio.getSpreadingFactor();
        s.txPower = radio.getTxPower();
    };
    deviceService.applyRadio = [](const UserSettings& s, bool accepting) {
        return applyLiveRadioSettings(radio, loraIface, s, accepting, [] {
            protocolRuntime.replaceLoRaNetwork();
        });
    };
    deviceService.applyPeripherals = [](const UserSettings&) {
        const auto data = encodeAnnounceName(displayName(), backend->destinationHashHex().c_str());
        protocolRuntime.seedAnnounceAppData(data.data(), data.size());
    };
    deviceService.homeReady = [] {
        announceScheduler.begin(uint32_t(millis()), handheld::AnnounceScheduler::Startup::DelayedThree);
    };
    deviceService.closeAdmissions = [] {
        announceScheduler.stop();
        protocolRuntime.beginMaintenance(loraIface);
    };
    deviceService.pollSettlements = [] { protocolRuntime.pollMaintenance(); };
    deviceService.settlementFailed = [] { return protocolRuntime.maintenanceFailed(); };
    deviceService.quiescent = [] { return protocolRuntime.maintenanceDrained(); };
}

}  // namespace

bool begin() {
    const uint32_t beginAt = millis();
    initializeSharedSPIBus();
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);  // until the settings are loaded (posixTz())
    tzset();
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);
    pinMode(LORA_CS, OUTPUT);
    digitalWrite(LORA_CS, HIGH);
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);
    pinMode(EPD_CS, OUTPUT);
    digitalWrite(EPD_CS, HIGH);

    // Flash first so the saved radio settings are used from the first SX1262 init.
    const bool flashOk = flash.begin();
    if (flashOk) userConfig.load(flash);
    Serial.printf("[mesh] flash %s\n", flashOk ? "mounted" : "FAILED (defaults)");
    setenv("TZ", posixTz(), 1);
    tzset();

    if (flash.resetState() == FlashStore::ResetState::Clear && radio.begin(userConfig.settings().loraFrequency)) {
        radioOnline = true;
        applyRadio(userConfig.settings(), "boot");
    } else {
        Serial.println("[lora] SX1262 unavailable");
    }

    digitalWrite(LORA_CS, HIGH);
    if (sdStore.begin(&SPI, SD_CS)) {
        if (flash.resetState() == FlashStore::ResetState::Clear)
            Serial.printf("[sd] %s\n", sdStore.formatForRsDeck() ? "card ready (/bothy)" : "card setup failed");
    } else {
        Serial.println("[sd] no card");
    }
    if (!flashOk) return false;

    if (!identities.begin(&flash, &sdStore)) {
        Serial.println("[mesh] identity recovery required; keys preserved, mesh not started");
        return false;
    }
    if (identities.activeIndex() >= 0 || userConfig.settingsPending()) {
        if (!SettingsTransaction::recover(userConfig, identities, sdStore, flash).complete()) {
            Serial.println("[mesh] settings recovery pending; mesh not started");
            return false;
        }
    }
    const auto msgs = messageStore.beginForBoot(&flash, &sdStore, userConfig.settings().sdStorageEnabled);
    if (msgs == MessageStore::BootResult::Failed) {
        Serial.println("[mesh] message store failed; mesh not started");
        return false;
    }

    // Identity: loaded, or created here from the seeded DRBG (RustEntropy, docs/13 §7).
    if (!protocolRuntime.begin(&flash, &sdStore, &identities, &messageStore, nullptr, RS_HANDHELD_PROFILE_SMALL,
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) {
        Serial.println("[mesh] protocol runtime failed; data preserved");
        return false;
    }
    if (!SettingsTransaction::recoverAtBoot(userConfig, identities, sdStore, flash, [] { delay(20); }).complete()) {
        Serial.println("[mesh] settings recovery required; no interface started");
        return false;
    }
    applyRadio(userConfig.settings(), "committed");
    protocolRuntime.pump().attachLoRa(&loraIface);
    if (radioOnline && userConfig.settings().loraEnabled) loraIface.start();
    current = loadNet();
    applyHub(current);
    applyPolicy(current, current);
    handheld::ifac::hooks.mask = ifacMask;
    handheld::ifac::hooks.unmask = ifacUnmask;
    Serial.printf("[rns] transport up, lxmf.delivery %s\n", protocolRuntime.destinationHashHex().c_str());

    lxmf.beginStoreOnly(&messageStore);
    if (!handheld::prepareDiscovery(protocolRuntime, sdStore, flash, displayName(), announceManager)) {
        Serial.println("[mesh] discovery memory unavailable");
        return false;
    }
    messageStore.releaseStartupSeeds();

    if (!deviceService.begin(announceManager) || !serviceClient.initialize(userConfig)) {
        Serial.println("[mesh] service memory unavailable");
        return false;
    }
    radio.setYieldCallback([] { yield(); });
    installHooks();
    serviceRunner.start();
    homeReadyPending = true;  // loop() asks for the boot announces once the service task accepts requests
    started = true;
    Serial.printf("[mesh] up in %lu ms: radio %s, sd %s, %u KB PSRAM free\n", (unsigned long)(millis() - beginAt),
                  radioOnline ? "online" : "OFFLINE", sdStore.isReady() ? "yes" : "no",
                  unsigned(ESP.getFreePsram() / 1024));
    return true;
}

void loop() {
    if (!started) return;
    serviceRunner.cooperativeTick();
    serviceClient.poll();
    // Starts the boot announces (3, delayed). Refused until the service task has taken over the storage, so it is
    // asked again on the next pass (as ratspeak's LvglApplication does).
    if (homeReadyPending && serviceClient.status().state == handheld::ServiceState::Running &&
        serviceClient.action(handheld::Operation::HomeReady))
        homeReadyPending = false;
}

bool running() { return started; }

NetSettings netSettings() {
    std::lock_guard<std::mutex> g(netLock);
    return netPending ? pendingNet : started ? current : loadNet();
}

void setNetSettings(const NetSettings& ns) {
    std::lock_guard<std::mutex> g(netLock);
    pendingNet = ns;
    netPending = true;
}

const char* posixTimezone() { return posixTz(); }
NetResult netResult() { return {netPending.load(), loraRefused.load(), hubRefused.load()}; }
bool hubConfigured() { return hubSet; }
void setUplinkUp(bool up, bool metered) {
    static uint32_t changes = 0;  // UI task only; a new number for every change, so that no socket outlives its uplink
    TCPClientInterface::setMetered(metered);  // first: the next connection reads it
    uplinkId = up ? ++changes : 0;
}
Traffic traffic() {
    std::lock_guard<std::mutex> g(trafficLock);
    return trafficNow;
}
void probe(const uint8_t dest[16], uint32_t id, bool position) {
    std::lock_guard<std::mutex> g(probeLock);
    probeAsks[1].position = position;
    std::memcpy(probeAsks[1].dest, dest, 16);
    probeAsks[1].id = id;
    probeAsks[1].asked = true;
}
void probeCancel(uint32_t id) {
    {
        std::lock_guard<std::mutex> g(probeLock);
        if (probeAsks[1].id == id) probeAsks[1].asked = false;
    }
    protocolRuntime.pump().probeRequestCancel(id);
    handheld::serviceWake();
}
void writeLog(void (*writer)()) { logWriter = writer; }
bool probeReply(ProbeReply& out) {
    std::lock_guard<std::mutex> g(probeLock);
    if (!probeDoneNew) return false;
    probeDoneNew = false;
    out = probeDone;
    return true;
}
void probePosition(bool on) { probePos = on; }
bool probeHasFix() { return probeFix; }
void reconnectHub() { hubReconnect = true; }
bool hubConnected() { return hubUp; }
static_assert(uint8_t(AnnounceStamp::State::Failed) == uint8_t(handheld::announce::DestinationStamp::State::Failed) &&
                  uint8_t(AnnounceStamp::State::Held) == uint8_t(handheld::announce::DestinationStamp::State::Held),
              "Same states in the same order");
AnnounceStamp announceStamp() {
    return {AnnounceStamp::State(stampState.load()), stampMega.load(), stampWorkS.load(), stampValue.load()};
}
Gnss gnss() {
    const uint16_t v = gnssState.load();
    return {int8_t(uint8_t(v & 0xFF)), (v & 0x100) != 0, (v & 0x200) != 0};
}

handheld::ServiceClient& client() { return serviceClient; }

#if BOTHY_DEBUG_CONSOLE
namespace debug {
bool submit(const Call& call, Done done) {
    if (!started || dbgCallOut) return false;
    dbgCall = call;
    dbgCallOut = serviceClient.action(handheld::Operation::Diagnostics, "", "", 0,
                                      [done = std::move(done)](const handheld::Result& r) {
                                          Call answer = dbgCall;
                                          dbgCallOut = false;
                                          if (r.outcome != handheld::Outcome::Ok) answer.ok = false;
                                          if (done) done(answer);
                                      }) != 0;
    return dbgCallOut;
}
Override hubOverride() { return Override(dbgHub.load()); }
bool netUnsaved() { return netPending; }
}  // namespace debug
#endif

bool command(const char* line) {
    if (!started) return false;
    if (std::strncmp(line, "probe ", 6) == 0) {
        uint8_t d[16];
        if (std::strlen(line + 6) != 32 || !handheld::storage::decodeHex(line + 6, 32, d, sizeof d)) {
            Serial.println("[probe] usage: probe <32-hex destination>");
            return true;
        }
        std::lock_guard<std::mutex> g(probeLock);
        std::memcpy(probeAsks[0].dest, d, sizeof d);
        probeAsks[0].asked = true;
        return true;
    }
    // D50: the PC sets the clock over USB (scripts/set-clock.py). It counts as synchronized, like GNSS and SNTP, which
    // still correct it later.
    if (std::strcmp(line, "clock") == 0 || std::strncmp(line, "clock ", 6) == 0) {
        const bool set = std::strncmp(line, "clock set ", 10) == 0;
        if (line[5] && !set) {
            Serial.println("[clock] usage: clock | clock set <unix seconds, UTC>");
            return true;
        }
        if (set) {
            struct timeval tv {};
            tv.tv_sec = time_t(bothy::net::parseClock(line + 10));
            if (!tv.tv_sec || settimeofday(&tv, nullptr) != 0) {
                Serial.println("[clock] refused: not a plausible time in unix seconds");
                return true;
            }
            handheld::ClockConfidence::markSynchronized(tv.tv_sec);
        }
        const time_t t = time(nullptr);
        struct tm local {};
        localtime_r(&t, &local);
        char text[40];
        strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S %Z", &local);
        Serial.printf("[clock] %s%s, synchronized %s\n", set ? "set: " : "", text,
                      handheld::ClockConfidence::synchronized() ? "yes" : "no");
        return true;
    }
    if (std::strcmp(line, "mesh") == 0) {
        const auto& s = serviceClient.status();
        Serial.printf("[mesh] ready %d transport %d lora %d paths %lu links %lu queued %ld unread %ld dest %s\n",
                      s.ready, s.transport, s.lora, (unsigned long)s.paths, (unsigned long)s.links, (long)s.queued,
                      (long)s.unread, serviceClient.protocol.destinationHashHex().c_str());
        Serial.printf("[lora] in use: %lu Hz, SF%u, BW%lu, %d dBm\n", (unsigned long)s.frequency, unsigned(s.sf),
                      (unsigned long)s.bandwidth, int(s.txPower));
        return true;
    }
    if (std::strcmp(line, "hub") == 0) {
        const NetSettings ns = netSettings();
        Serial.printf("[net] hub %s, TCP %s; access code (IFAC) hub %s, LoRa %s\n", hubSet ? "set" : "(none)",
                      hubUp ? "connected" : "not connected",
                      ns.hub_ifac_name.empty() && ns.hub_ifac_pass.empty() ? "off" : "stored",
                      ns.lora_ifac_name.empty() && ns.lora_ifac_pass.empty() ? "off" : "stored");
        return true;
    }
    // D38: the receiver is powered on demand; `gps on` keeps it on for 15 minutes, `gps ubx` for 5 (the poll is
    // sent once the receiver answers).
    if (std::strcmp(line, "gps off") == 0) {  // ends the window or the hold now (bench runs; D38)
        gnssRelease.store(true);
        Serial.println("[gps] window ended from the console");
        return true;
    }
    if (std::strcmp(line, "gps on") == 0) {
        gnssHoldMs.store(15u * 60000u);
        Serial.println("[gps] held on for 15 min");
        return true;
    }
    if (std::strcmp(line, "gps ubx") == 0) {
        if (!gps.isRunning()) gnssHoldMs.store(5u * 60000u);
        gps.requestUbxTime();
        Serial.println("[gps] UBX-NAV-TIMEUTC polled; `gps` shows the answer");
        return true;
    }
    if (std::strcmp(line, "gps") == 0) {
        Serial.printf("[gps] power: %s, next window in %lu min\n",
                      bothy::power::GnssPolicy::name(bothy::power::GnssPolicy::Why(gnssWhy.load())),
                      (unsigned long)gnssNextMin.load());
        const auto& u = gps.ubxLast();
        Serial.printf("[gps] UBX time answers %lu, last flags 0x%02x (TOW %d, WKN %d, UTC %d), accuracy %lu ns, trusted %d\n",
                      (unsigned long)gps.ubxAnswers(), unsigned(u.flags), u.flags & 1, (u.flags >> 1) & 1,
                      (u.flags >> 2) & 1, (unsigned long)u.accuracyNs, u.trusted());
        // No coordinates on the console: fix state only.
        Serial.printf("[gps] running %d, baud %lu (detected %d), chars %lu, sentences %lu, sats %d, fix quality %u, "
                      "time fix %d, location fix %d, time syncs %lu\n",
                      gps.isRunning(), (unsigned long)gps.baudRate(), gps.baudDetected(),
                      (unsigned long)gps.charsProcessed(), (unsigned long)gps.sentencesParsed(), gps.satellites(),
                      unsigned(gps.fixQuality()), gps.hasTimeFix(), gps.hasLocationFix(),
                      (unsigned long)gps.timeSyncCount());
        return true;
    }
    if (std::strcmp(line, "stamp") == 0) {
        static const char* const kStates[] = {"not started", "searching", "held, announces are stamped", "FAILED"};
        const auto st = announceStamp();
        // On average 2^value candidates; no better guess than that is possible, each one has the same chance.
        const double average = std::exp2(st.value_fp / 256.0) / 1048576.0;
        Serial.printf("[stamp] %s: value %.2f, %lu M candidates tried (%.0f M on average), %lu s of work\n",
                      kStates[uint8_t(st.state) & 3], st.value_fp / 256.0, (unsigned long)st.mega_tries, average,
                      (unsigned long)st.work_s);
        return true;
    }
    if (std::strcmp(line, "announce") == 0) {
        announceRequested = true;
        return true;
    }
    // Propagation node diagnosis (2026-12-09, "prop unavailable" with Wi-Fi and LTE off): the sync state and the
    // candidates the core knows, with the route Reticulum has for each (interface 0 = LoRa; usable = selectable).
    if (std::strcmp(line, "prop") == 0) {
        const auto& p = serviceClient.status().propagation;
        char hex[33];
        handheld::storage::encodeHex(p.node, 16, hex);
        Serial.printf("[prop] sync %s%s, node %s, received %u\n", handheld::propagation::syncLabel(p.status),
                      p.busy ? " (busy)" : "", hex, unsigned(p.received));
        serviceClient.requestPropagationNodes(
            [](const handheld::Result& r, const handheld::propagation::NodeView* v, size_t n) {
                Serial.printf("[prop] %u candidates (outcome %d)\n", unsigned(n), int(r.outcome));
                for (size_t i = 0; i < n; ++i) {
                    char h[33];
                    handheld::storage::encodeHex(v[i].address, 16, h);
                    Serial.printf("[prop]   %s \"%.31s\" interface %u hops %u cost %u%s%s\n", h, v[i].name,
                                  unsigned(v[i].interface), unsigned(v[i].hops), unsigned(v[i].cost),
                                  v[i].usable ? " usable" : " NOT usable", v[i].active ? " active" : "");
                }
            });
        return true;
    }
    if (std::strcmp(line, "nodes") == 0) {
        const auto& nodes = serviceClient.nodes.nodes();
        Serial.printf("[mesh] %u nodes\n", unsigned(nodes.size()));
        for (const auto& n : nodes)
            Serial.printf("[mesh]   %s \"%s\" rssi %d snr %.1f hops %u seen %lus ago\n", n.hash.toHex().c_str(),
                          n.name.c_str(), n.rssi, n.snr, unsigned(n.hops),
                          (unsigned long)((millis() - n.lastSeen) / 1000));
        return true;
    }
    if (std::strncmp(line, "send ", 5) == 0) {
        const char* p = line + 5;
        const char* sp = std::strchr(p, ' ');
        if (!sp || sp - p != 32) {
            Serial.println("[mesh] usage: send <32-hex destination> <text>");
            return true;
        }
        const std::string dest(p, sp - p);
        serviceClient.action(handheld::Operation::Send, dest, std::string(sp + 1), 0,
                             [](const handheld::Result& r) {
                                 Serial.printf("[mesh] send: outcome %d\n", int(r.outcome));
                             });
        Serial.println("[mesh] send submitted");  // never log the text (AGENTS.md)
        return true;
    }
    return false;
}

}  // namespace bothy::fw::mesh
