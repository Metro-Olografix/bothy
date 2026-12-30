// DebugConsole — see DebugConsole.h.
#include "app/DebugConsole.h"

#if BOTHY_DEBUG_CONSOLE

#include <Arduino.h>
#include <Preferences.h>
#include <esp_attr.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Shell.h"
#include "app/FirmwareBackend.h"
#include "app/Mesh.h"
#include "entropy/Sha256.h"
#include "hal/ClockConfidence.h"
#include "reticulum/LXMFMessage.h"
#include "runtime/ServiceClient.h"
#include "storage/Hex.h"

bothy::fw::ShutdownRequest& bothyShutdown();  // main.cpp

namespace bothy::fw::dbg {
namespace {

namespace st = handheld::storage;
using entropy::Sha256;
using handheld::Outcome;

constexpr char kPrefix[] = "e2e:";
constexpr size_t kPrefixLen = sizeof kPrefix - 1;
constexpr size_t kNonceMax = 16;
constexpr size_t kBytesMax = 3500;      // under RS_HANDHELD_RESOURCE_DATA_MAX (3659) with the LXMF framing
constexpr size_t kRecordsMax = 480;     // ten pages: a test conversation is a handful of messages
constexpr uint32_t kRetryMs = 50;       // the store has one history reader, shared with the UI
constexpr uint32_t kJobTimeoutMs = 30000;

// One write per line, so that other tasks' lines do not land inside it.
void reply(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void reply(const char* fmt, ...) {
    char body[900];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    Serial.printf("[dbg] %s\n", body);
}
void fail(const char* cmd, const char* why) { reply("{\"cmd\":\"%s\",\"ok\":false,\"error\":\"%s\"}", cmd, why); }
const char* yes(bool v) { return v ? "true" : "false"; }

bool parsePeer(const char* text, uint8_t out[16]) {
    return std::strlen(text) == 32 && st::decodeHex(text, 32, out, 16);
}
std::string hex(const uint8_t* data, size_t n) {
    std::string out(n * 2 + 1, '\0');
    st::encodeHex(data, n, &out[0]);
    out.pop_back();
    return out;
}
bool nonceChar(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); }

// "e2e:<nonce>:" and a filler that depends only on the nonce, cut at `bytes`. Letters and digits: bytes = characters.
std::string testMessage(const char* nonce, size_t bytes) {
    std::string text = std::string(kPrefix) + nonce + ":";
    uint32_t x = 2166136261u;
    for (const char* p = nonce; *p; ++p) x = (x ^ uint8_t(*p)) * 16777619u;
    if (!x) x = 1;
    text.reserve(bytes);
    while (text.size() < bytes) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        text.push_back("0123456789abcdefghijklmnopqrstuv"[x >> 27]);
    }
    return text;
}
std::string digest(const std::string& text) {
    uint8_t sum[Sha256::kDigest];
    Sha256::hash(reinterpret_cast<const uint8_t*>(text.data()), text.size(), sum);
    return hex(sum, sizeof sum);
}

// ---- state

const char* resetReason() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt-watchdog";
        case ESP_RST_TASK_WDT: return "task-watchdog";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep-sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_USB: return "usb";
        default: return "other";
    }
}

// The Wi-Fi switch as it is in flash, not the one in RAM: FirmwareBackend::saveSettings does not check its writes.
// "null" = cannot be read. Never written = the default, as loadSettings takes it.
const char* savedWifi() {
    Preferences p;
    if (!p.begin("bothy_ui", true)) return "null";  // kUiNs, FirmwareBackend.cpp
    const char* out = yes(model::Settings{}.wifi_on);
    if (p.isKey("wifi")) {
        const bool v = p.getBool("wifi", false);
        out = v == p.getBool("wifi", true) ? yes(v) : "null";  // a failed read gives the default back
    }
    p.end();
    return out;
}

void printState() {
    static const char* const kWifi[] = {"off", "joining", "connected", "no-network"};
    static const char* const kUplink[] = {"none", "wifi", "lte", "none"};
    static const char* const kLte[] = {"down", "starting", "up", "failed"};
    static const char* const kOverride[] = {"off", "pending", "on", "off"};
    auto& client = mesh::client();
    const auto& s = client.status();
    const auto& core = client.committed().settings();
    const auto& ui = ui::shell::model();
    const auto ns = mesh::netSettings();
    constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    reply("{\"cmd\":\"state\",\"ok\":true,\"lxmf\":\"%s\",\"running\":%s,\"ready\":%s,"
          "\"lora\":{\"enabled\":%s,\"online\":%s,\"ifac\":%s},"
          "\"radio_silence\":%s,\"wifi\":{\"saved\":%s,\"switch\":%s,\"effective\":%s,\"state\":\"%s\"},\"lte\":\"%s\",\"uplink\":\"%s\","
          "\"hub\":{\"set\":%s,\"connected\":%s,\"ifac_saved\":%s,\"override\":\"%s\"},\"net_unsaved\":%s,"
          "\"propagation\":%s,\"announces_stamped\":%s,\"stamps_enforced\":%s,\"ratchets_enforced\":%s,\"clock\":%s,"
          "\"paths\":%lu,\"links\":%lu,\"queued\":%ld,\"submitted\":%lu,"
          "\"heap\":{\"free\":%u,\"min\":%u,\"largest\":%u},\"uptime_ms\":%llu,\"reset\":\"%s\"}",
          s.destination, yes(s.state == handheld::ServiceState::Running), yes(s.ready), yes(core.loraEnabled),
          yes(s.lora), yes(!ns.lora_ifac_name.empty() || !ns.lora_ifac_pass.empty()), yes(ui.settings.radio_silence),
          savedWifi(), yes(ui.settings.wifi_on), yes(ui.settings.wifiOn()),  // in flash, in RAM, effective
          kWifi[uint8_t(ui.status.wifi) & 3], kLte[uint8_t(ui.status.data) & 3], kUplink[uint8_t(ui.status.uplink) & 3],
          yes(mesh::hubConfigured()), yes(mesh::hubConnected()),
          yes(!ns.hub_ifac_name.empty() || !ns.hub_ifac_pass.empty()),
          kOverride[uint8_t(mesh::debug::hubOverride()) & 3], yes(mesh::debug::netUnsaved()),
          yes(core.propagation.enabled),
          yes(mesh::announceStamp().state == mesh::AnnounceStamp::State::Held), yes(ns.stamps_enforced),
          yes(ns.ratchets_enforced), yes(handheld::ClockConfidence::synchronized()), (unsigned long)s.paths,
          (unsigned long)s.links, (long)s.queued, (unsigned long)s.submitted, unsigned(heap_caps_get_free_size(caps)),
          unsigned(heap_caps_get_minimum_free_size(caps)), unsigned(heap_caps_get_largest_free_block(caps)),
          (unsigned long long)(esp_timer_get_time() / 1000), resetReason());
}

// ---- messages sent since boot: nonce -> stored record

struct Sent {
    char nonce[kNonceMax + 1];
    uint32_t counter;  // 0 = not stored yet
    uint8_t peer[16];
};
EXT_RAM_BSS_ATTR Sent sent[24];
size_t sentNext = 0;

Sent* findSent(const char* nonce) {
    for (auto& e : sent)
        if (e.nonce[0] && !std::strcmp(e.nonce, nonce)) return &e;
    return nullptr;
}

const char* statusName(uint8_t status) {
    LXMFMessage m;
    m.status = LXMFStatus(status);
    return m.statusStr();
}

void sendTest(const char* args) {
    char peer[33] = {}, nonce[kNonceMax + 1] = {};
    unsigned bytes = 0;
    int end = 0;
    uint8_t dest[16];
    if (std::sscanf(args, "%32s %u %16s%n", peer, &bytes, nonce, &end) != 3 || args[end] || !parsePeer(peer, dest) ||
        !std::all_of(nonce, nonce + std::strlen(nonce), nonceChar) || bytes > kBytesMax ||
        bytes < kPrefixLen + std::strlen(nonce) + 1)
        return fail("send", "usage: dbg send <32-hex> <bytes up to 3500> <nonce, 1-16 of 0-9a-z>");
    const std::string text = testMessage(nonce, bytes);
    const std::string sha = digest(text), id = nonce;
    if (const Sent* old = findSent(nonce)) {
        if (std::memcmp(old->peer, dest, 16)) return fail("send", "nonce already used for another peer");
        if (!old->counter) return fail("send", "busy");  // its reply is on the way
        return reply("{\"cmd\":\"send\",\"ok\":true,\"nonce\":\"%s\",\"len\":%u,\"sha256\":\"%s\",\"repeated\":true}",
                     nonce, bytes, sha.c_str());
    }
    Sent& e = sent[sentNext++ % (sizeof sent / sizeof sent[0])];
    e = {};
    std::strcpy(e.nonce, nonce);
    std::memcpy(e.peer, dest, 16);
    const uint32_t request = mesh::client().action(
        handheld::Operation::Send, peer, text, 0, [id, bytes, sha](const handheld::Result& r) {
            Sent* mine = findSent(id.c_str());
            if (r.outcome != Outcome::Ok) {
                if (mine) *mine = {};
                return fail("send", "not saved");  // e.g. just after boot, while the outbox is being restored
            }
            if (mine) mine->counter = r.key.counter;
            reply("{\"cmd\":\"send\",\"ok\":true,\"nonce\":\"%s\",\"len\":%u,\"sha256\":\"%s\",\"repeated\":false}",
                  id.c_str(), bytes, sha.c_str());
        });
    if (!request) {
        e = {};
        fail("send", "busy");
    }
}

void printStatus(const std::string& nonce, uint8_t status) {
    using handheld::messaging::failedStatus;
    using handheld::messaging::pendingStatus;
    reply("{\"cmd\":\"status\",\"ok\":true,\"nonce\":\"%s\",\"status\":\"%s\",\"delivered\":%s,\"pending\":%s,"
          "\"failed\":%s}",
          nonce.c_str(), statusName(status), yes(LXMFStatus(status) == LXMFStatus::DELIVERED),
          yes(pendingStatus(status)), yes(failedStatus(status)));
}

// The engine knows the status while it works on the message, the stored record afterwards.
void messageStatus(const char* nonce) {
    const Sent* e = findSent(nonce);
    if (!e || !e->counter) return fail("status", "unknown nonce");
    mesh::debug::Call call;
    call.op = mesh::debug::Op::Delivery;
    std::memcpy(call.dest, e->peer, 16);
    call.counter = e->counter;
    const std::string id = nonce;
    const bool out = mesh::debug::submit(call, [id](const mesh::debug::Call& c) {
        if (!c.ok) return fail("status", "not available now");
        if (c.found) return printStatus(id, c.status);
        st::RecordKey key;
        std::memcpy(key.peer, c.dest, 16);
        key.counter = c.counter;
        const uint32_t request = mesh::client().copyRecord(
            key, [id](const handheld::Result& r, const st::StoredRecordHeader& h, const uint8_t*, size_t) {
                if (r.outcome != Outcome::Ok) return fail("status", "not available now");
                printStatus(id, h.status);
            });
        if (!request) fail("status", "busy");
    });
    if (!out) fail("status", "busy");
}

// ---- recv and purge: look for the test message(s) with one nonce in one peer's conversation. The nonce comes from the
// host: a test-looking message it did not ask for is never reported or deleted.

struct Job {
    enum class Kind : uint8_t { None, Recv, Purge };
    Kind kind = Kind::None;
    uint32_t serial = 0;  // an answer for an older job is ignored
    uint32_t started = 0, retryAt = 0;
    std::string peer, nonce, sha;  // sha: purge only, the SHA-256 the whole text must have
    std::string prefix;            // "e2e:<nonce>:"
    uint8_t dest[16] = {};
    std::vector<st::HistoryEntry> rows;
    st::HistoryEntry cursor;  // next page: rows before this one
    bool paged = false;
    bool last = false;        // purge: the look at what is left has begun
    size_t at = 0;
    uint32_t offset = 0;      // of the row being read
    uint32_t revision = 0;    // of the row to delete; 0 = none
    Sha256 hash;
    unsigned purged = 0;
} job;

const char* jobName() { return job.kind == Job::Kind::Purge ? "purge" : "recv"; }
void endJob() {
    const uint32_t serial = job.serial;
    job = Job{};
    job.serial = serial + 1;
}
void failJob(const char* why) {
    fail(jobName(), why);
    endJob();
}
void step();
void retry() { job.retryAt = (millis() + kRetryMs) | 1; }
void nextRow() {
    job.offset = 0;
    ++job.at;
    step();
}

void endPurge(uint32_t left) {
    if (!left) {  // the UI's list keeps a row whose conversation is gone; a new message makes a new one
        auto& list = ui::shell::model().conversations;
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [](const model::Conversation& c) {
                                      return c.kind == model::Kind::Lxmf && c.address == job.peer;
                                  }),
                   list.end());
    }
    reply("{\"cmd\":\"purge\",\"ok\":true,\"nonce\":\"%s\",\"purged\":%u}", job.nonce.c_str(), job.purged);
    endJob();
}

void onPage(const handheld::Result& r, const st::HistoryEntry* rows, size_t n) {
    if (job.last) return endPurge(r.total);
    job.paged = true;
    if (r.total > kRecordsMax || job.rows.size() + n > kRecordsMax) return failJob("too many messages");
    job.rows.insert(job.rows.end(), rows, rows + n);
    job.cursor = {r.key.counter, r.key.incoming};
    if (!r.more || !n) job.cursor = {};
    step();
}

void onSlice(const handheld::Result& r, const st::StoredRecordHeader& h, const uint8_t* body, size_t n) {
    if (!job.offset) {
        // Only a record that is wholly this test message: no title, no audio, the prefix from the first byte.
        if (h.titleLength || h.audio.state || n < job.prefix.size() ||
            std::memcmp(body, job.prefix.data(), job.prefix.size()) != 0)
            return nextRow();
        job.hash.reset();
    }
    job.hash.update(body, n);
    if (r.more && r.next > job.offset) {
        job.offset = r.next;
        return step();
    }
    uint8_t sum[Sha256::kDigest];
    job.hash.finish(sum);
    const std::string sha = hex(sum, sizeof sum);
    if (job.kind == Job::Kind::Recv) {
        reply("{\"cmd\":\"recv\",\"ok\":true,\"nonce\":\"%s\",\"found\":true,\"len\":%lu,\"sha256\":\"%s\"}",
              job.nonce.c_str(), (unsigned long)h.contentLength, sha.c_str());
        return endJob();
    }
    if (sha != job.sha) return nextRow();
    job.revision = h.revision;
    step();
}

// The next request of the job. Its answer calls step() again.
void step() {
    auto& client = mesh::client();
    const uint32_t serial = job.serial;
    if (!job.paged || job.cursor.counter || job.last) {
        if (!client.historyPage(job.peer, job.last ? st::HistoryEntry{} : job.cursor,
                                [serial](const handheld::Result& r, const st::HistoryEntry* rows, size_t n) {
                                    if (serial != job.serial) return;
                                    if (r.outcome == Outcome::NotReady) return retry();
                                    if (r.outcome != Outcome::Ok) return failJob("the store did not answer");
                                    onPage(r, rows, n);
                                }))
            retry();
        return;
    }
    if (job.kind == Job::Kind::Recv)
        while (job.at < job.rows.size() && !job.rows[job.at].incoming) ++job.at;
    if (job.at == job.rows.size()) {
        if (job.kind == Job::Kind::Recv) {
            reply("{\"cmd\":\"recv\",\"ok\":true,\"nonce\":\"%s\",\"found\":false}", job.nonce.c_str());
            return endJob();
        }
        if (!job.purged) return endPurge(1);  // nothing was deleted: the UI's list stays as it is
        job.last = true;
        return step();
    }
    st::RecordKey key;
    std::memcpy(key.peer, job.dest, 16);
    key.counter = job.rows[job.at].counter;
    key.incoming = job.rows[job.at].incoming;
    if (job.revision) {
        // This one record, by key and by the revision just read. Never Operation::DeleteConversation.
        if (!client.deleteRecord(key, job.revision, [serial](const handheld::Result& r) {
                if (serial != job.serial) return;
                if (r.outcome != Outcome::Ok) return failJob("not deleted, try again");
                job.revision = 0;
                ++job.purged;
                nextRow();
            }))
            retry();
        return;
    }
    if (!client.copyRecord(
            key,
            [serial](const handheld::Result& r, const st::StoredRecordHeader& h, const uint8_t* body, size_t n) {
                if (serial != job.serial) return;
                if (r.outcome == Outcome::NotReady) return retry();
                if (r.outcome != Outcome::Ok || !body) return failJob("a message could not be read");
                onSlice(r, h, body, n);
            },
            job.offset))
        retry();
}

void startJob(Job::Kind kind, const char* args) {
    const bool purge = kind == Job::Kind::Purge;
    const char* name = purge ? "purge" : "recv";
    char peer[33] = {}, nonce[kNonceMax + 1] = {}, sha[65] = {};
    int end = 0;
    uint8_t dest[16], sum[32];
    const bool parsed = purge ? std::sscanf(args, "%32s %16s %64s%n", peer, nonce, sha, &end) == 3
                              : std::sscanf(args, "%32s %16s%n", peer, nonce, &end) == 2;
    if (!parsed || args[end] || !parsePeer(peer, dest) || !std::all_of(nonce, nonce + std::strlen(nonce), nonceChar) ||
        (purge && (std::strlen(sha) != 64 || !st::decodeHex(sha, 64, sum, 32))))
        return fail(name, purge ? "usage: dbg purge <32-hex> <nonce> <sha256>" : "usage: dbg recv <32-hex> <nonce>");
    if (job.kind != Job::Kind::None) return fail(name, "busy");
    job.kind = kind;
    job.started = millis();
    std::memcpy(job.dest, dest, 16);
    job.peer = hex(dest, 16);
    job.nonce = nonce;
    job.prefix = std::string(kPrefix) + nonce + ":";
    if (purge) job.sha = hex(sum, 32);
    step();
}

// ---- paths, hub, announce

const char* ifaceName(uint8_t id) { return id == 0 ? "lora" : id <= 4 ? "hub" : "other"; }  // RustInterfacePump.h

void check() {
    mesh::debug::Call call;
    call.op = mesh::debug::Op::Check;
    if (!mesh::debug::submit(call, [](const mesh::debug::Call& c) {
            if (!c.ok) return fail("check", "fixture unavailable");
            const auto& r = c.checks;
            const bool ok = r.announce && r.retune && r.join && r.welcome && r.settings;
            const auto hash = hex(esp_app_get_description()->app_elf_sha256, 32);
            reply("{\"cmd\":\"check\",\"ok\":%s,\"elf\":\"%s\",\"announce\":%s,\"retune\":%s,"
                  "\"join\":%s,\"welcome\":%s,\"settings\":%s%s}",
                  yes(ok), hash.c_str(), yes(r.announce), yes(r.retune), yes(r.join), yes(r.welcome),
                  yes(r.settings), ok ? "" : ",\"error\":\"regression check failed\"");
        }))
        fail("check", "busy");
}

void path(const char* text) {
    mesh::debug::Call call;
    if (!parsePeer(text, call.dest)) return fail("path", "usage: dbg path <32-hex>");
    if (!mesh::debug::submit(call, [](const mesh::debug::Call& c) {
            const std::string dest = hex(c.dest, 16);
            if (!c.ok) return fail("path", "not available now");
            if (!c.found) return reply("{\"cmd\":\"path\",\"ok\":true,\"dest\":\"%s\",\"known\":false}", dest.c_str());
            char radio[48] = "";
            if (c.iface == 0) snprintf(radio, sizeof radio, ",\"rssi\":%d,\"snr\":%.1f", c.rssi, double(c.snr));
            reply("{\"cmd\":\"path\",\"ok\":true,\"dest\":\"%s\",\"known\":true,\"hops\":%u,\"interface\":\"%s\"%s}",
                  dest.c_str(), unsigned(c.hops), ifaceName(c.iface), radio);
        }))
        fail("path", "busy");
}

void requestPath(const char* args) {
    mesh::debug::Call call;
    call.op = mesh::debug::Op::RequestPath;
    const std::string dest(args, strnlen(args, 32));
    const char* rest = args + dest.size();
    call.fresh = !std::strcmp(rest, " fresh");
    if (!parsePeer(dest.c_str(), call.dest) || (*rest && !call.fresh))
        return fail("reqpath", "usage: dbg reqpath <32-hex> [fresh]");
    if (!mesh::debug::submit(call, [](const mesh::debug::Call& c) {
            if (c.ok) reply("{\"cmd\":\"reqpath\",\"ok\":true}");
            else fail("reqpath", "refused");
        }))
        fail("reqpath", "busy");
}

void hub(const char* args) {
    mesh::debug::Call call;
    call.op = mesh::debug::Op::Hub;
    char host[128] = {};
    unsigned port = 0;
    int end = 0;
    if (std::strcmp(args, "off") != 0) {
        if (std::sscanf(args, "%127s %u%n", host, &port, &end) != 2 || args[end] || !port || port > 65535)
            return fail("hub", "usage: dbg hub <host> <port> | dbg hub off");
        call.host = host;
        call.port = uint16_t(port);
    }
    // Applied by the service task once the old connection is closed: "override" in `dbg state` says when.
    if (!mesh::debug::submit(call, [](const mesh::debug::Call& c) {
            if (c.ok) reply("{\"cmd\":\"hub\",\"ok\":true}");
            else fail("hub", "not available now");
        }))
        fail("hub", "busy");
}

void announce() {
    if (!mesh::client().action(handheld::Operation::Announce, "", "", 0, [](const handheld::Result& r) {
            if (r.outcome == Outcome::Ok) reply("{\"cmd\":\"announce\",\"ok\":true}");
            else fail("announce", "not sent");
        }))
        fail("announce", "busy");
}

// Unlike the Power menu there is no forced way out: the reset happens only after the core reports that every write is
// done. "Ready to restart" (MaintenanceOperation.cpp) tells that from the core's forced restart, which is Ok as well.
void reboot() {
    auto& client = mesh::client();
    if (client.status().state != handheld::ServiceState::Running)
        return fail("reboot", "the mesh service is not running");
    // Mesh saves no network setting while the hub override is on: an edit made meanwhile would be lost.
    if (mesh::debug::netUnsaved())
        return fail("reboot", "network settings not saved yet: dbg hub off first, then try again");
    if (!client.action(handheld::Operation::Restart, "", "", 0, [](const handheld::Result& r) {
            if (r.outcome != Outcome::Ok || std::strcmp(r.detail, "Ready to restart") != 0) {
                Serial.printf("[pwr] dbg reboot refused: outcome %d, %s\n", int(r.outcome), r.detail);
                return fail("reboot", "writes not finished, not restarted; the mesh may be stopped until a restart");
            }
            if (mesh::debug::netUnsaved())  // edited while the core was finishing its writes
                return fail("reboot", "network settings edited meanwhile, not restarted; the mesh is stopped");
            reply("{\"cmd\":\"reboot\",\"ok\":true}");
            bothyShutdown().now(false);  // everything is written
        }))
        fail("reboot", "busy");
}

}  // namespace

void loop() {
    if (job.kind == Job::Kind::None) return;
    const uint32_t now = millis();
    if (now - job.started > kJobTimeoutMs) return failJob("timeout");
    if (job.retryAt && int32_t(now - job.retryAt) >= 0) {
        job.retryAt = 0;
        step();
    }
}

bool command(const char* line) {
    if (std::strcmp(line, "dbg") != 0 && std::strncmp(line, "dbg ", 4) != 0) return false;
    const char* arg = line[3] ? line + 4 : "";
    const auto is = [arg](const char* verb) { return !std::strncmp(arg, verb, std::strlen(verb)); };
    if (!mesh::running() || !ui::shell::running()) {
        fail("dbg", "mesh not running");
    } else if (!std::strcmp(arg, "state")) {
        printState();
    } else if (!std::strcmp(arg, "check")) {
        check();
    } else if (is("path ")) {
        path(arg + 5);
    } else if (is("reqpath ")) {
        requestPath(arg + 8);
    } else if (!std::strcmp(arg, "announce")) {
        announce();
    } else if (is("send ")) {
        sendTest(arg + 5);
    } else if (is("status ")) {
        messageStatus(arg + 7);
    } else if (is("recv ")) {
        startJob(Job::Kind::Recv, arg + 5);
    } else if (is("purge ")) {
        startJob(Job::Kind::Purge, arg + 6);
    } else if (is("hub ")) {
        hub(arg + 4);
    } else if (!std::strcmp(arg, "reboot")) {
        reboot();
    } else {
        fail("dbg", "commands: state, check, path, reqpath, announce, send, status, recv, purge, hub, reboot");
    }
    return true;
}

}  // namespace bothy::fw::dbg

#endif  // BOTHY_DEBUG_CONSOLE
