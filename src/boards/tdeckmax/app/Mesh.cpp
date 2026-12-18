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
#include <cstdio>
#include <cstring>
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
#include "hal/GPSManager.h"
#include "power/GnssPolicy.h"
#include "transport/LoRaInterface.h"
#include "transport/Ifac.h"
#include "transport/TCPClientInterface.h"
#include "util/AnnounceData.h"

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
std::atomic<bool> uplinkUp{false};       // D29: Wi-Fi or LTE carries IP (FirmwareBackend's uplink policy)
std::atomic<bool> hubReconnect{false};

// D8/D25 network settings: `current` is what the service task applied, `pending` what the UI asked for last.
std::mutex netLock;
NetSettings pendingNet;
std::atomic<bool> netPending{false};
NetSettings current;
bool ifacOn[RS_HANDHELD_IFAC_SLOTS] = {};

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
        ns.ratchets_enforced = p.getBool("ratchets", true);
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
    if (!ctx || id >= RS_HANDHELD_IFAC_SLOTS || !ifacOn[id]) {
        if (n > cap) return false;
        std::memcpy(out, in, n);
        *outLen = n;
        return true;
    }
    return rs_handheld_rns_ifac_mask(ctx, id, in, n, out, cap, outLen) == RS_HANDHELD_OK;
}
bool ifacUnmask(uint8_t id, const uint8_t* in, size_t n, uint8_t* out, size_t cap, size_t* outLen) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx) {
        if (n > cap) return false;
        std::memcpy(out, in, n);
        *outLen = n;
        return true;
    }
    return rs_handheld_rns_ifac_unmask(ctx, id, in, n, out, cap, outLen) == RS_HANDHELD_OK;
}

void configureIfac(uint8_t id, const std::string& name, const std::string& pass, size_t tag) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx || id >= RS_HANDHELD_IFAC_SLOTS) return;
    const auto st = rs_handheld_rns_ifac_configure(ctx, id, reinterpret_cast<const uint8_t*>(name.data()),
                                                   name.size(), reinterpret_cast<const uint8_t*>(pass.data()),
                                                   pass.size(), uint8_t(tag));
    uint8_t size = 0;
    ifacOn[id] = st == RS_HANDHELD_OK && rs_handheld_rns_ifac_size(ctx, id, &size) == RS_HANDHELD_OK && size > 0;
    if (st != RS_HANDHELD_OK) Serial.printf("[rns] IFAC on interface %u: configure failed (%d)\n", id, int(st));
}

// Access codes, stamps and ratchets (D8). Logs switches only, never the network name or passphrase.
void applyPolicy(const NetSettings& ns) {
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx) return;
    configureIfac(RustInterfacePump::LORA_IFACE_ID, ns.lora_ifac_name, ns.lora_ifac_pass, handheld::ifac::LoraTagBytes);
    if (hubId >= 0) configureIfac(uint8_t(hubId), ns.hub_ifac_name, ns.hub_ifac_pass, handheld::ifac::TcpTagBytes);
    rs_handheld_stamp_policy_t sp{};
    if (rs_handheld_rns_get_stamp_policy(ctx, &sp) == RS_HANDHELD_OK) {
        sp.stamps_enforced = ns.stamps_enforced ? 1 : 0;
        if (ns.stamps_enforced) sp.stamps_enabled = 1;
        rs_handheld_rns_set_stamp_policy(ctx, &sp);
    }
    rs_handheld_rns_set_enforce_ratchets(ctx, ns.ratchets_enforced ? 1 : 0);
    Serial.printf("[rns] network policy: IFAC LoRa %s, hub %s; stamps %senforced; ratchets %senforced\n",
                  ifacOn[0] ? "on" : "off", hubId >= 0 && ifacOn[hubId] ? "on" : "off",
                  ns.stamps_enforced ? "" : "not ", ns.ratchets_enforced ? "" : "not ");
}

// Create or retarget the hub interface. False = try again later (the connect helper still owns the socket).
bool applyHub(const NetSettings& ns) {
    hubSet = !ns.hub_host.empty() && ns.hub_port;
    if (!hub) {
        if (!hubSet) {
            Serial.println("[lte] no Reticulum hub set (Settings > Interfaces > LTE, or console: hub <host> <port>)");
            return true;
        }
        TCPClientInterface::setLinkUp([] { return uplinkUp.load(); });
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

// Service task: apply what the UI asked for.
void pollNetSettings() {
    if (!netPending) return;
    NetSettings want;
    {
        std::lock_guard<std::mutex> g(netLock);
        want = pendingNet;
    }
    if (!applyHub(want)) return;  // retried next poll
    applyPolicy(want);
    current = want;
    std::lock_guard<std::mutex> g(netLock);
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
std::atomic<bool> fallLocationWanted{false};
std::mutex fallFixLock;
bothy::motion::Fix fallFix;
std::atomic<bool> navWanted{false};
bothy::motion::Fix navFix;uint32_t navFixAt=0;
bool fallSampling=false,fallLocationWas=false;
uint32_t fallWindowStart=0,fallNext=0;
// UI task (console) -> service task: hold the receiver on for this many ms (0 = no request).
std::atomic<uint32_t> gnssHoldMs{0};
std::atomic<bool> gnssRelease{false};  // console `gps off`
// Service task -> UI task (console): why it is on, and minutes until the next window.
std::atomic<uint8_t> gnssWhy{0};
std::atomic<uint32_t> gnssNextMin{0};
bool gnssPowerChecked = false;  // the boot decision was applied to the rail

const char* posixTz() {
    const auto& s = userConfig.settings();
    // ratspeak's default index is New York; Bothy's owner is in Italy: Central European time until the user picks one.
    if (s.timezoneSet && s.timezoneIdx < TIMEZONE_COUNT) return TIMEZONE_TABLE[s.timezoneIdx].posixTZ;
    return "CET-1CEST,M3.5.0,M10.5.0/3";  // Timezones.h "Paris"
}

std::atomic<bool> loraAllowed{true},gnssAllowed{true};
bool radioOnline = false;
bool started = false;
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
                  s.loraPreamble);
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

// Console "probe <hex>": a LoRa round trip to a known destination, to compare antennas (D37). Reticulum has no echo,
// so the probe forgets the path (rs_handheld_rns_drop_path keeps the identity), sends a path request on LoRa only, and
// waits for the path response a node that knows the destination sends back. It logs the round-trip time, the hops,
// the interface the path came from and the RSSI/SNR of the last LoRa frame (the response, when it came over LoRa).
// The console only posts the request; the Reticulum context is touched here, in the service task that owns it.
std::mutex probeLock;
uint8_t probeDest[16];
bool probeAsked = false;
bool probeWaiting = false;  // service task only: a probe is out and its reply has not arrived
constexpr uint32_t kProbeTimeoutMs = 20000;

void pollProbe() {
    static uint8_t dest[16];
    static uint32_t sentAt = 0;
    rs_handheld_rns_t* ctx = protocolRuntime.context();
    if (!ctx) return;
    const uint32_t now = millis();
    if (!probeWaiting) {
        {
            std::lock_guard<std::mutex> g(probeLock);
            if (!probeAsked) return;
            probeAsked = false;
            std::memcpy(dest, probeDest, sizeof dest);
        }
        uint8_t tag[16];
        esp_fill_random(tag, sizeof tag);
        rs_handheld_rns_drop_path(ctx, dest);
        const auto st = rs_handheld_rns_request_path(ctx, dest, tag, RustInterfacePump::LORA_IFACE_ID, now);
        if (st != RS_HANDHELD_OK && st != RS_HANDHELD_PENDING) {
            Serial.printf("[probe] path request refused: %d\n", int(st));
            return;
        }
        probeWaiting = true;
        sentAt = now;
        Serial.printf("[probe] path request on LoRa%s\n", st == RS_HANDHELD_PENDING ? " (stamp first)" : "");
        return;
    }
    int32_t has = 0;
    if (rs_handheld_rns_has_path(ctx, dest, now, &has) == RS_HANDHELD_OK && has) {
        rs_handheld_route_t route{};
        rs_handheld_rns_route(ctx, dest, now, &route);
        auto& pump = protocolRuntime.pump();
        const bool lora = route.interface_id == RustInterfacePump::LORA_IFACE_ID;
        Serial.printf("[probe] reply in %lu ms, %u hops, via %s", (unsigned long)(now - sentAt), unsigned(route.hops),
                      lora ? "LoRa" : "TCP");
        if (lora) Serial.printf(", rssi %d dBm snr %.1f dB", pump.lastLoraRssi(), double(pump.lastLoraSnr()));
        Serial.println();
        probeWaiting = false;
    } else if (now - sentAt > kProbeTimeoutMs) {
        Serial.printf("[probe] no reply in %lu s\n", (unsigned long)(kProbeTimeoutMs / 1000));
        probeWaiting = false;
    }
}

// Runs in the device-service task (core 0) once the storage owner is bound.
void networkPoll() {
    const int64_t pollStart = esp_timer_get_time();
    uint32_t protoUs = 0;
    bool protoRan = false;
    pollProbe();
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
    // Service owns the radio interface; no UI-task SX1262 calls.
    static bool loraWas=loraIface.isOnline();
    const bool allowed=loraAllowed.load();
    if(allowed!=loraWas){
        loraWas=allowed;
        if(!allowed){loraIface.stop();radio.sleep();}
        else if(radioOnline&&userConfig.settings().loraEnabled)loraIface.start();
    }
    // ratspeak: protocol/radio no more often than every 10 ms. A frame waiting in the radio (DIO1 woke this
    // task) is served on this pass.
    if (now - lastRns >= 10 || radio.packetAvailable) {
        lastRns = now;
        const int64_t t0 = esp_timer_get_time();
        backend->loop();
        protoUs = uint32_t(esp_timer_get_time() - t0);
        protoRan = true;
    }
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
        const bool fallWanted=fallLocationWanted.load();
        if(fallWanted&&!fallLocationWas){fallNext=now;fallSampling=false;}
        if(!fallWanted&&fallLocationWas){fallSampling=false;std::lock_guard<std::mutex> g(fallFixLock);fallFix={};}
        fallLocationWas=fallWanted;
        if(fallWanted&&!fallSampling&&int32_t(now-fallNext)>=0){fallSampling=true;fallWindowStart=now;}
        if(fallSampling&&now-fallWindowStart>=90000){fallSampling=false;fallNext=now+10*60000;}
        in.location_enabled = us.gpsLocationEnabled || fallSampling || navWanted.load();
        in.clock_synced = handheld::ClockConfidence::synchronized();
        in.gnss_syncs = gps.timeSyncCount();
        if (gnssRelease.exchange(false)) gnssPolicy.release(in, now);
        const bool want = gnssAllowed.load() && gnssPolicy.step(in, now);
        if (want && !gps.isRunning()) {
            Serial.printf("[gps] on: %s\n", bothy::power::GnssPolicy::name(gnssPolicy.why()));
            gps.setPowerControl(bothyGnssPower);
            gps.setPosixTZ(posixTz());
            gps.setTimeEnabled(us.gpsTimeEnabled);
            gps.setLocationEnabled(in.location_enabled);
            gps.begin();
        } else if (!want && gps.isRunning()) {
            gps.stop();
            Serial.printf("[gps] off until the next window in %lu min (clock %s)\n",
                          (unsigned long)(gnssPolicy.msUntilNextWindow(now) / 60000),
                          in.clock_synced ? "synchronized" : "not synchronized");
        } else if (!want && !gnssPowerChecked) {
            bothyGnssPower(false);  // the safe defaults power it at boot; nothing wants it
        }
        if(gps.isRunning()) gps.setLocationEnabled(in.location_enabled);
        gnssPowerChecked = true;
        gnssWhy.store(uint8_t(gnssPolicy.why()));
        gnssNextMin.store(gnssPolicy.msUntilNextWindow(now) / 60000);
    }
    if (gps.isRunning()) {
        gps.setPosixTZ(posixTz()); gps.loop();
        if((fallLocationWanted.load()||navWanted.load())&&gps.hasLocationFix()&&gps.fixAgeMs()<2000&&gps.fixQuality()>0){
            bothy::motion::Fix f{gps.latitude(),gps.longitude(),handheld::ClockConfidence::synchronized()?int64_t(time(nullptr))-gps.fixAgeMs()/1000:0,true};
            if(bothy::motion::validFix(f)){std::lock_guard<std::mutex> g(fallFixLock);if(fallLocationWanted.load())fallFix=f;if(navWanted.load()){navFix=f;navFixAt=millis();}}
            if(fallSampling){fallSampling=false;fallNext=millis()+10*60000;}
        }
    }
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
            probing = probeAsked || probeWaiting;
        }
        const uint16_t why = uint16_t(
            (gps.isRunning() ? 1 : 0) | (loraIface.busy() ? 2 : 0) | (uplinkUp.load() ? 4 : 0) |
            (announceRequested ? 8 : 0) | (probing ? 16 : 0) |
            (protocolRuntime.stampBusy() || protocolRuntime.pump().pathRequestStampBusy() ? 32 : 0) |
            (protocolRuntime.incomingPending() ? 64 : 0) | (messageStore.writeQueue().drainCount() > 0 ? 128 : 0) |
            (!protocolRuntime.voiceDrained() ? 256 : 0));
        handheld::serviceQuietMs(why ? 10 : 100, why);
    }
    {
        const bool talking = gps.isRunning() && gps.baudDetected();
        const int sats = !talking ? -1 : gps.satellites() > 99 ? 99 : gps.satellites() < 0 ? 0 : gps.satellites();
        gnssState.store(uint16_t(uint8_t(int8_t(sats))) | (talking && gps.fixQuality() > 0 ? 0x100 : 0) |
                        (gps.isRunning() ? 0x200 : 0));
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
    deviceService.networkStatus = [](handheld::Status& s) {
        s.radio = radioOnline && radio.isRadioOnline();
        s.lora = loraIface.isOnline();
        s.frequency = radio.getFrequency();
        s.bandwidth = radio.getSignalBandwidth();
        s.sf = radio.getSpreadingFactor();
        s.txPower = radio.getTxPower();
    };
    deviceService.applyRadio = [](const UserSettings& s, bool accepting) {
        return applyLiveRadioSettings(radio, loraIface, s, accepting);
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
    // Read the persistent gate before the interface can send its first announce.
    { Preferences p;
      if (p.begin("bothy_ui", true)) {
          loraAllowed=p.getBool("lora_power",true);gnssAllowed=p.getBool("gnss_on",true);
          loraIface.setTxAllowed(loraAllowed.load()&&p.getBool("loratx", true) && !p.getBool("silence", false));
          p.end();
      }
    }
    protocolRuntime.pump().attachLoRa(&loraIface);
    if (radioOnline && userConfig.settings().loraEnabled && loraAllowed.load()) loraIface.start();
    else if(radioOnline)radio.sleep();
    current = loadNet();
    applyHub(current);
    applyPolicy(current);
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
    serviceClient.action(handheld::Operation::HomeReady);  // starts the boot announces (3, delayed)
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
}

bool running() { return started; }

NetSettings netSettings() {
    std::lock_guard<std::mutex> g(netLock);
    return netPending ? pendingNet : started ? current : loadNet();
}

void setNetSettings(const NetSettings& ns) {
    storeNet(ns);
    std::lock_guard<std::mutex> g(netLock);
    pendingNet = ns;
    netPending = true;
}

const char* posixTimezone() { return posixTz(); }
void setRadioAvailability(bool lora,bool gnss){loraAllowed=lora;gnssAllowed=gnss;}
void setLoraTxAllowed(bool allowed) { loraIface.setTxAllowed(allowed); }
bool hubConfigured() { return hubSet; }
void setUplinkUp(bool up) { uplinkUp = up; }
void reconnectHub() { hubReconnect = true; }
bool hubConnected() { return hubUp; }
void fallLocation(bool enabled) {fallLocationWanted.store(enabled);}
bothy::motion::Fix lastFallFix(){std::lock_guard<std::mutex> g(fallFixLock);return fallLocationWanted.load()?fallFix:bothy::motion::Fix{};}
void navigationLocation(bool enabled){navWanted=enabled;if(!enabled){std::lock_guard<std::mutex> g(fallFixLock);navFix={};navFixAt=0;}}
bothy::motion::Fix navigationFix(){std::lock_guard<std::mutex> g(fallFixLock);return navWanted.load()&&gnssAllowed.load()&&millis()-navFixAt<5000?navFix:bothy::motion::Fix{};}
Gnss gnss() {
    const uint16_t v = gnssState.load();
    return {int8_t(uint8_t(v & 0xFF)), (v & 0x100) != 0, (v & 0x200) != 0};
}

handheld::ServiceClient& client() { return serviceClient; }

bool command(const char* line) {
    if (!started) return false;
    if (std::strncmp(line, "probe ", 6) == 0) {
        uint8_t d[16];
        if (std::strlen(line + 6) != 32 || !handheld::storage::decodeHex(line + 6, 32, d, sizeof d)) {
            Serial.println("[probe] usage: probe <32-hex destination>");
            return true;
        }
        std::lock_guard<std::mutex> g(probeLock);
        std::memcpy(probeDest, d, sizeof d);
        probeAsked = true;
        return true;
    }
    if (std::strcmp(line, "mesh") == 0) {
        const auto& s = serviceClient.status();
        Serial.printf("[mesh] ready %d transport %d lora %d paths %lu links %lu queued %ld unread %ld dest %s\n",
                      s.ready, s.transport, s.lora, (unsigned long)s.paths, (unsigned long)s.links, (long)s.queued,
                      (long)s.unread, serviceClient.protocol.destinationHashHex().c_str());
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
