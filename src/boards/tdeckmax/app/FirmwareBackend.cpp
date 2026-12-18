#include "BluetoothChat.h"
#include "audio/MasterVolume.h"
#include "ui/MasterVolume.h"
#include "EspNowChat.h"
#include "UtilityWorker.h"
#include "SshWorker.h"
#include "ui/BtFileCodec.h"
#include "ui/WavFormat.h"
#include "ui/I18n.h"
#include "app/FirmwareBackend.h"
#include "app/PhoneJournal.h"

#include <Arduino.h>
#include <Preferences.h>
#include <nvs.h>
#include <esp_netif.h>
#include <driver/usb_serial_jtag.h>
#include <esp_timer.h>
#include <sys/time.h>
#include <ctime>
#include "ClockSettings.h"
#include "PasscodePolicy.h"
#include "app/PasscodeKdfEsp.h"
#include "entropy/Entropy.h"
#include <mbedtls/pkcs5.h>
#include <mbedtls/platform_util.h>
#include <freertos/semphr.h>
#include <cstring>
#include "ModemText.h"
#include <ArduinoJson.h>
#include <SD.h>
#include <miniz.h>
#include <esp_rom_crc.h>
#include <new>
#include <memory>
#include "hal/SharedSPIBus.h"
#include "config/Timezones.h"

#include <atomic>
#include "ui/FavoriteRecord.h"
#include "storage/CaptureQuiet.h"
#include <unistd.h>
#include <cstdio>
#include <cstdio>
#include <cstdlib>

#include "Shell.h"
#include "Text.h"
#include "app/DataLink.h"
#include "app/WifiLink.h"
#include "app/Mesh.h"
#include "app/PowerLog.h"
#include "app/PowerManager.h"
#include "app/Telephony.h"
#include "config/AnnounceInterval.h"
#include "config/BoardConfig.h"
#include "hal/ClockConfidence.h"
#include "hal/NetworkTime.h"
#include "hal/FuelGauge.h"
#include "hal/Haptics.h"
#include "hal/Motion.h"
#include "reticulum/LXMFStatus.h"
#include "runtime/ServiceClient.h"
#include "storage/Hex.h"
#include "voice/AudioCoordinator.h"
#include "voice/VoiceWorker.h"

void bothyHaptic(uint8_t effect);  // main.cpp: one DRV2605 effect
void bothyLoraAntenna(bool external);  // main.cpp: LoRa RF switch, XL9555 P04 (D37)

// A voice note is recording or playing with its view on screen. The memo worker stops a take when the UI heartbeat
// (MemoUi::update -> VoiceWorker::keepInputAlive) is older than 1 s, and an e-paper refresh used to block the UI loop
// for 0.7-1.5 s: starting a recording rebuilds the thread, so every take ended at once with "Recording stopped"
// (owner, 2026-12-08). main.cpp feeds the heartbeat every loop while this is set; since D33 the refresh runs in its
// own task and no longer holds the loop.
static std::atomic<bool> memoForeground{false};
bool bothyMemoForeground() { return memoForeground.load(); }
void bothyShutdown(bool off, bool ready);  // main.cpp: restart / power off once the panel is idle
int bothyUsbStatus(bool diag);
bool bothyOnUsb();                         // main.cpp: VBUS present (charger REG0B)
uint32_t bothyEpdRefreshes();              // main.cpp: e-paper refreshes since boot (power log, D38)
uint16_t bothyRails();                     // main.cpp: XL9555 output word, every rail (power log, D38)
bool bothyBenchSleep();                    // main.cpp: a bench run asked for light sleep with USB connected

// Proposed change to D24: cellular calls and SMS are available, modem power remains opt-in.
#ifndef BOTHY_CELLULAR
#define BOTHY_CELLULAR 1
#endif
// Proposed change to D39: local, explicitly confirmed emergency path; no public network test.
#ifndef BOTHY_EMERGENCY_CALL
#define BOTHY_EMERGENCY_CALL 1
#endif

bool bothyKeyHeld(char);
void bothyGameMusic(uint8_t);
void bothyGameTone(uint8_t);
bool bothyAlertAudio(const bothy::notify::Profile&);
bool bothyAlertAudioPlaying();
void bothyStopAlertAudio();
void bothyAlertVibration(bool);
namespace bothy::fw {
namespace {
// After a 112 call, incoming cellular calls are let through for this long even with BOTHY_CELLULAR off: the
// emergency services may call back.
constexpr uint32_t kEmergencyCallbackMs = 30u * 60u * 1000u;
// Log a stub once per name, so a UI action that fires every frame does not flood the console.
void stub(const char* tag, const char* what) {
    static const char* seen[32];
    static size_t n = 0;
    for (size_t i = 0; i < n; ++i)
        if (seen[i] == what) return;
    if (n < sizeof seen / sizeof seen[0]) seen[n++] = what;
    Serial.printf("[%s] %s: not wired yet (A4 stub)\n", tag, what);
}

std::string peerHex(const uint8_t peer[16]) {
    static const char* d = "0123456789abcdef";
    std::string h(32, '0');
    for (int i = 0; i < 16; ++i) {
        h[2 * i] = d[peer[i] >> 4];
        h[2 * i + 1] = d[peer[i] & 15];
    }
    return h;
}

// LXMFStatus (src/core/reticulum/LXMFStatus.h) -> the UI's delivery states.
model::Delivery delivery(uint8_t status) {
    using handheld::messaging::failedStatus;
    switch (LXMFStatus(status)) {
        case LXMFStatus::DRAFT:
        case LXMFStatus::QUEUED:
        case LXMFStatus::PROP_QUEUED: return model::Delivery::Queued;
        case LXMFStatus::SENDING:
        case LXMFStatus::PROP_SENDING: return model::Delivery::Sending;
        case LXMFStatus::DELIVERED: return model::Delivery::Delivered;
        default: break;
    }
    return failedStatus(status) ? model::Delivery::Failed : model::Delivery::Sent;
}

}  // namespace

std::string FirmwareBackend::nameFor(const std::string& hex) {
    auto& c = mesh::client();
    std::string n = c.nodes.lookupName(hex);
    if (!n.empty()) {
        n = text::sanitizeUntrusted(n, 64);
        peer_names_[hex] = n;
        return n;
    }
    const auto known = peer_names_.find(hex);
    if (known != peer_names_.end()) return known->second;
    if (hex.size() == 32 && names_asked_.insert(hex).second) {
        const uint32_t id = c.requestPeerName(hex, [this, hex](const handheld::Result& r, const char* text) {
            if (r.outcome != handheld::Outcome::Ok) {
                names_asked_.erase(hex);  // asked again at the next list update
                return;
            }
            if (!text || !r.length) return;  // the core has no name for this peer yet
            peer_names_[hex] = text::sanitizeUntrusted(std::string(text, r.length), 64);
            names_changed_ = true;
        });
        if (!id) names_asked_.erase(hex);  // service busy
    }
    return text::shortHash(hex);
}

model::Conversation* FirmwareBackend::find(uint32_t conv) { return model_ ? model_->conversation(conv) : nullptr; }

model::Conversation& FirmwareBackend::lxmfConversation(const std::string& hex, const std::string& title) {
    for (auto& c : model_->conversations)
        if (c.kind == model::Kind::Lxmf && c.address == hex) return c;
    model::Conversation c;
    c.id = next_conv_id_++;
    c.kind = model::Kind::Lxmf;
    c.address = hex;
    c.title = title.empty() ? text::shortHash(hex) : title;
    model_->conversations.push_back(std::move(c));
    return model_->conversations.back();
}

void FirmwareBackend::pollMesh(model::Model& m, std::vector<ui::Change>& out) {
    auto& c = mesh::client();
    const auto& st = c.status();
    if (st.lora != lora_ || st.sd != sd_) {
        lora_ = m.status.lora_ok = st.lora;
        sd_ = m.status.storage_ok = st.sd;
        out.push_back({ui::Change::Status});
    }
    bool mesh_changed = false;
    if (m.mesh.identity_hash.empty() && st.ready) {
        m.mesh.identity_hash = c.protocol.destinationHashHex().c_str();
        mesh_changed = true;
    }
    if (st.paths != paths_) {
        paths_ = m.mesh.paths = st.paths;
        mesh_changed = true;
    }
    // Propagation node in use and the last sync result (core SyncView).
    if (uint8_t(st.propagation.status) != sync_status_) {
        using handheld::propagation::SyncStatus;
        sync_status_ = uint8_t(st.propagation.status);
        std::string label = handheld::propagation::syncLabel(st.propagation.status);
        for (auto& ch : label) ch = char(tolower(uint8_t(ch)));
        // The core's "reply unsupported" (owner, 2026-12-10: "why?"): the node answered, but with something the
        // SMALL profile cannot take. In practice a waiting message is larger than one resource of 3659 bytes
        // (RS_HANDHELD_RESOURCE_DATA_MAX; the node then answers the fetch with nothing, RustPropagationInbox
        // onLinkResponse), e.g. one with an attachment. The other waiting messages are still fetched.
        if (st.propagation.status == SyncStatus::Unsupported) label = "a waiting message is too large for Bothy";
        m.mesh.sync_state = st.propagation.status == SyncStatus::Off ? "" : label;
        if (st.propagation.status == SyncStatus::Complete) m.mesh.last_sync = now();
        bool any = false;
        for (uint8_t b : st.propagation.node) any |= b != 0;
        if (any) m.mesh.propagation_node = nameFor(peerHex(st.propagation.node));
        mesh_changed = true;
    }
    if (c.nodes.revision() != node_revision_) {
        node_revision_ = c.nodes.revision();
        m.mesh.announces.clear();
        const unsigned long now = millis();
        const int64_t wall = this->now();
        for (const auto& n : c.nodes.nodes()) {
            model::Announce a;
            a.hash = n.hash.toHex().c_str();
            a.name = n.name.empty() ? text::shortHash(a.hash) : text::sanitizeUntrusted(n.name, 64);
            a.hops = n.hops;
            a.rssi = int16_t(n.rssi);
            a.snr = n.snr;
            a.heard = wall ? wall - int64_t((now - n.lastSeen) / 1000) : 0;
            m.mesh.announces.push_back(std::move(a));
        }
        mesh_changed = true;
        // Saved nodes are the LXMF contacts (saveContact writes them).
        bool contacts_changed = false;
        for (const auto& n : c.nodes.nodes()) {
            if (!n.saved) continue;
            const std::string hex = n.hash.toHex().c_str();
            const std::string name = n.name.empty() ? text::shortHash(hex) : text::sanitizeUntrusted(n.name, 64);
            model::Contact* found = nullptr;
            for (auto& k : m.contacts)
                if (k.lxmf == hex) found = &k;
            if (!found) {
                model::Contact k;
                for (const auto& entry : m.contacts) next_contact_id_ = std::max(next_contact_id_, entry.id + 1);
                k.id = next_contact_id_++;
                k.name = name;
                k.lxmf = hex;
                m.contacts.push_back(std::move(k));
                contacts_changed = true;
            } else if (found->name != name) {
                found->name = name;
                contacts_changed = true;
            }
        }
        if (contacts_changed) out.push_back({ui::Change::Settings});
        names_changed_ = true;
    }
    // Names may have arrived (a node was heard, or the core answered with a saved name) for conversations that
    // showed a short hash. A title is never replaced by a hash again.
    if (names_changed_) {
        names_changed_ = false;
        for (auto& conv : m.conversations) {
            if (conv.kind != model::Kind::Lxmf) continue;
            const std::string name = nameFor(conv.address);
            if (name != text::shortHash(conv.address)) conv.title = name;
        }
        out.push_back({ui::Change::Conversations});
    }
    if (mesh_changed) out.push_back({ui::Change::Mesh});
}

void FirmwareBackend::pollConversationList(model::Model& m, std::vector<ui::Change>& out) {
    auto& c = mesh::client();
    auto& w = c.conversationWindow();
    if (w.state() == handheld::history::ConversationList::State::Closed) {
        c.watchConversations();
        return;
    }
    if (!w.visible() || !w.statusReady() || w.revision() == list_revision_) return;
    list_revision_ = w.revision();
    uint32_t newestIncomingConv=0;
    for (size_t i = 0; i < w.count(); ++i) {
        const auto* row = w.row(i);
        if (!row) continue;
        const std::string hex = peerHex(row->peer);
        auto& conv = lxmfConversation(hex, nameFor(hex));
        if(!newestIncomingConv && row->unreadCount>conv.unread && (row->flags & handheld::storage::ConversationView::LastIncoming))newestIncomingConv=conv.id;
        conv.unread = uint16_t(row->unreadCount);
        // Conversations without an open history window show their latest message as a one-line preview.
        if (conv.id != open_conv_ && row->previewLength) {
            model::Message msg;
            msg.id = 0x80000000u | next_msg_id_++;
            msg.outgoing = !(row->flags & handheld::storage::ConversationView::LastIncoming);
            msg.text = text::sanitizeUntrusted(std::string(row->preview, row->previewLength), 64);
            if (row->flags & handheld::storage::ConversationView::PreviewTruncated) msg.text += "...";
            msg.time = int64_t(row->timestamp);
            msg.state = msg.outgoing ? delivery(row->status) : model::Delivery::Received;
            conv.messages.assign(1, std::move(msg));
        }
    }
    w.acknowledgePublication(list_revision_);
    out.push_back({ui::Change::Conversations});

    // The incoming revision is authoritative even when the newest list row is
    // outgoing, the thread is open, or the publication has no preview.
    const uint32_t incoming = c.status().incomingRevision;
    if (incoming_revision_ != UINT32_MAX && incoming != incoming_revision_) {
        auto* conv=m.conversation(newestIncomingConv);
        out.push_back({ui::Change::Message,newestIncomingConv,conv&&!conv->messages.empty()?conv->messages.back().id:0,true});
    }
    incoming_revision_ = incoming;
}

void FirmwareBackend::pollHistory(std::vector<ui::Change>& out) {
    if (!open_conv_ || rrc_.roomOpen()) return;  // the window holds an RRC room's lines (RrcBridge)
    auto& h = mesh::client().historyWindow();
    if (!h.visible() || h.revision() == history_revision_) return;
    model::Conversation* conv = find(open_conv_);
    if (!conv) return;
    history_revision_ = h.revision();
    conv->messages.clear();
    for (size_t i = 0; i < h.spanCount(); ++i) {
        const auto* sp = h.span(i);
        if (!sp) continue;
        model::Message msg;
        msg.id = sp->counter * 2 + (sp->incoming() ? 1 : 0);  // stable across reloads
        msg.outgoing = !sp->incoming();
        const char* t = h.text(i);
        msg.text = sp->unavailable() ? std::string("(unavailable)")
                   : sp->hasAudio()  ? std::string(sp->audioLabel())
                                     : text::sanitizeUntrusted(t ? std::string(t, sp->textLength) : std::string());
        msg.audio_ms = sp->nativeAudio() ? uint16_t(sp->audioSeconds() * 1000) : 0;
        msg.time = int64_t(sp->timestamp);
        msg.state = msg.outgoing ? delivery(sp->status) : model::Delivery::Received;
        conv->messages.push_back(std::move(msg));
    }
    h.acknowledgePublication(history_revision_);
    out.push_back({ui::Change::Message, conv->id, conv->messages.empty() ? 0 : conv->messages.back().id, false});
}

namespace {
// Existing append-only incoming journal is owned by Telephony. Inspect only a bounded tail at startup;
// untrusted SD lines cannot cause unbounded allocations. Partial/truncated lines are ignored.
constexpr size_t kPhoneTailBytes = 32768, kPhoneLineBytes = 8192, kPhoneRecords = 80;
constexpr const char* kSmsInbox = SD_PATH_SMS "/inbox.jsonl";
constexpr const char* kSmsOutbox = SD_PATH_SMS "/outbox.jsonl";
constexpr const char* kCallLog = SD_PATH_SMS "/calls.jsonl";

template<class Fn> void readPhoneTail(const char* path, Fn fn) {
    SharedSPILock lock(pdMS_TO_TICKS(100));
    if (!lock.locked() || SD.cardType() == CARD_NONE) return;
    File file = SD.open(path, FILE_READ);
    if (!file) return;
    size_t size = file.size();
    if (size > kPhoneTailBytes) {
        if (!file.seek(size - kPhoneTailBytes)) return;
        // Start after a line boundary. Never read more than the chosen tail.
        while (file.available() && file.read() != '\n') {}
    }
    std::string line;
    bool discard = false;
    while (file.available()) {
        int c = file.read();
        if (c < 0) break;
        if (c == '\n') {
            if (!discard && !line.empty()) {
                JsonDocument doc;
                if (!deserializeJson(doc, line) && doc.is<JsonObject>()) fn(doc);
            }
            line.clear(); discard = false;
        } else if (!discard) {
            if (line.size() == kPhoneLineBytes) { line.clear(); discard = true; }
            else line.push_back(static_cast<char>(c));
        }
    }
}
void limitPhoneMessages(model::Conversation& c) {
    while (c.messages.size() > kPhoneRecords) {
        auto it = std::find_if(c.messages.begin(), c.messages.end(),
            [](const model::Message& m) { return m.state != model::Delivery::Sending; });
        if (it == c.messages.end()) break;
        c.messages.erase(it);
    }
}
} // namespace

void FirmwareBackend::loadPhoneHistory() {
    if (!model_ || !model_->features.cellular) return;
    auto readSms = [this](const JsonDocument& doc, bool outgoing) {
        std::string address = text::sanitizeUntrusted(doc[outgoing ? "to" : "from"] | "", 64);
        if (address.empty()) address = "(unknown)";
        if (!outgoing) {
            const char* key = doc["k"] | "";
            if (strlen(key) != 16 || strspn(key, "0123456789abcdefABCDEF") != 16) return;
            uint64_t id = strtoull(key, nullptr, 16);
            if (std::find(seen_sms_.begin(), seen_sms_.end(), id) != seen_sms_.end()) return;
            seen_sms_.push_back(id);
            if (seen_sms_.size() > 160) seen_sms_.erase(seen_sms_.begin());
        }
        auto& conv = smsConversation(address);
        model::Message msg;
        msg.id = 0x80000000u | next_msg_id_++;
        msg.outgoing = outgoing;
        msg.via = model::Via::Cellular;
        msg.time = doc["t"] | int64_t(0);
        msg.text = text::sanitizeUntrusted(doc["text"] | "", 4096);
        if (msg.text.empty()) msg.text = "(message could not be decoded)";
        if (doc["incomplete"] | false) msg.text += " [incomplete]";
        msg.state = !outgoing ? model::Delivery::Received :
                    (doc["sent"] | false) ? model::Delivery::Sent : model::Delivery::Failed;
        conv.messages.push_back(std::move(msg));
        limitPhoneMessages(conv);
    };
    readPhoneTail(kSmsInbox, [&](const JsonDocument& doc) { readSms(doc, false); });
    phonejournal::read(phonejournal::Kind::Inbox,[&](const JsonDocument& doc) { readSms(doc,false); });
    readPhoneTail(kSmsOutbox, [&](const JsonDocument& doc) { readSms(doc, true); });
    phonejournal::read(phonejournal::Kind::Outbox,[&](const JsonDocument& doc) { readSms(doc,true); });
    for (auto& conv : model_->conversations)
        if (conv.kind == model::Kind::Sms) std::stable_sort(conv.messages.begin(), conv.messages.end(),
            [](const model::Message& a,const model::Message& b){ return a.time < b.time; });
    auto readCall = [&](const JsonDocument& doc) {
        model::CallLogEntry call;
        call.number = text::sanitizeUntrusted(doc["number"] | "", 64);
        call.time = doc["t"] | int64_t(0);
        call.duration_s = doc["duration"] | uint32_t(0);
        unsigned dir = doc["dir"] | 0u;
        if (dir > unsigned(model::CallDir::Missed)) return;
        call.dir = model::CallDir(dir);
        call.seen = true; // restored entries are history, not new notifications
        for (const auto& c : model_->contacts) if (c.phone == call.number) call.name = c.name;
        model_->call_log.insert(model_->call_log.begin(), std::move(call));
        if (model_->call_log.size() > kPhoneRecords) model_->call_log.pop_back();
    };
    readPhoneTail(kCallLog,readCall);
    phonejournal::read(phonejournal::Kind::Calls,readCall);
}

void FirmwareBackend::persistSms(const model::Conversation& conv, const model::Message& msg) {
    JsonDocument doc; doc["to"] = conv.address; doc["text"] = msg.text; doc["t"] = msg.time;
    doc["sent"] = msg.state == model::Delivery::Sent;
    if (!phonejournal::append(phonejournal::Kind::Outbox,doc)) ui::shell::toast(TR("SMS history not saved"), TR("Private journal unavailable; check storage."));
}
void FirmwareBackend::persistCall(const model::CallLogEntry& entry) {
    JsonDocument doc; doc["number"] = entry.number; doc["t"] = entry.time;
    doc["duration"] = entry.duration_s; doc["dir"] = uint8_t(entry.dir);
    if (!phonejournal::append(phonejournal::Kind::Calls,doc)) ui::shell::toast(TR("Call history not saved"), TR("Private journal unavailable; check storage."));
}

void FirmwareBackend::loadPhoneContacts() {
    Preferences p;
    if (!p.begin("bothy_phone", true)) return;
    String record = p.getString("contacts", "[]"); p.end();
    if (record.length() > 16384) return;
    JsonDocument doc;
    if (deserializeJson(doc, record)) return;
    for (JsonObjectConst row : doc.as<JsonArrayConst>()) {
        if (model_->contacts.size() >= 64) break;
        model::Contact c;
        c.name = text::sanitizeUntrusted(row["name"] | "", 64);
        c.phone = modem::displayNumber(row["phone"] | "");
        c.lxmf = row["lxmf"] | "";
        if (c.lxmf.size() != 32 || c.lxmf.find_first_not_of("0123456789abcdef") != std::string::npos) c.lxmf.clear();
        if (c.name.empty() || (c.phone.empty() && c.lxmf.empty())) continue;
        c.id = next_contact_id_++;
        model_->contacts.push_back(std::move(c));
    }
}

model::Conversation& FirmwareBackend::smsConversation(const std::string& number) {
    for (auto& c : model_->conversations)
        if (c.kind == model::Kind::Sms && c.address == number) return c;
    model::Conversation c;
    c.id = next_conv_id_++;
    c.kind = model::Kind::Sms;
    c.address = number;
    c.title = number;
    for (const auto& k : model_->contacts)
        if (!k.phone.empty() && k.phone == number) c.title = k.name;
    model_->conversations.push_back(std::move(c));
    return model_->conversations.back();
}

namespace {
model::ModemState uiState(modem::ModemState s) {
    switch (s) {
        case modem::ModemState::Off: return model::ModemState::Off;
        case modem::ModemState::Booting: return model::ModemState::Booting;
        case modem::ModemState::Registering: return model::ModemState::Registering;
        case modem::ModemState::NoSim: return model::ModemState::NoSim;
        case modem::ModemState::Error: return model::ModemState::Error;
        default: return model::ModemState::Idle;  // Idle and the call states: registered
    }
}
// AT+CSQ rssi 0..31 (99 unknown) to 0..4 bars.
int8_t bars(int32_t csq) {
    if (csq < 0 || csq > 31) return -1;
    return csq < 2 ? 0 : csq < 10 ? 1 : csq < 15 ? 2 : csq < 20 ? 3 : 4;
}
}  // namespace

void FirmwareBackend::pollPhone(model::Model& m, std::vector<ui::Change>& out) {
    std::vector<modem::ModemEvent> evs;
    phone::drain(evs);
    using T = modem::ModemEvent::Type;
    for (const auto& e : evs) {
        switch (e.type) {
            case T::State: {
                const auto s = uiState(e.state);
                m.status.sim_lock=e.error==modem::ErrorReason::SimPinRequired?1:e.error==modem::ErrorReason::SimPukRequired?2:e.error==modem::ErrorReason::SimFailure?3:0;
                if(s==model::ModemState::Off||s==model::ModemState::NoSim){m.status.sim_busy=m.status.ussd_busy=false;m.status.sim_pin_left=m.status.sim_puk_left=-1;m.status.sim_provider.clear();m.status.ussd_text.clear();}
                out.push_back({ui::Change::Status});
                if (s != m.status.modem) {
                    m.status.modem = s;
                    if (s != model::ModemState::Idle) m.status.signal_bars = -1;
                    out.push_back({ui::Change::Status});
                }
                break;
            }
            case T::SimService:
                if(e.id==0){m.status.sim_busy=false;m.status.sim_pin_left=e.flag?e.value:-1;m.status.sim_puk_left=e.flag?e.value2:-1;m.status.sim_result=e.flag?1:2;}
                else if(e.id==1){m.status.sim_provider=e.text;}
                else if(e.id==2){m.status.sim_busy=false;m.status.sim_result=e.flag?1:2;m.status.sim_pin_left=m.status.sim_puk_left=-1;}
                else if(e.id==3){if(!e.flag){m.status.ussd_busy=false;m.status.ussd_mode=4;m.status.ussd_text.clear();}}
                else if(e.id==4){m.status.ussd_busy=false;m.status.ussd_mode=e.value;m.status.ussd_text=e.text;}
                else if(e.id==5){m.status.ussd_busy=false;m.status.ussd_mode=e.flag?2:4;}
                out.push_back({ui::Change::Status});break;
            case T::Operator:
                m.status.operator_name = e.text;
                out.push_back({ui::Change::Status});
                break;
            case T::Registration:
                // CEREG stat 1/5 = registered on LTE; otherwise the CS registration (CREG) carried it.
                m.status.rat = (e.value2 == 1 || e.value2 == 5) ? "4G" : e.registered ? "2G" : "";
                out.push_back({ui::Change::Status});
                break;
            case T::Signal:
                m.status.signal_bars = bars(e.value);
                out.push_back({ui::Change::Status});
                break;
            case T::NetworkTime:
                if (e.utc > 0) {
                    clock_offset_s_ = e.utc - esp_timer_get_time() / 1000000;  // 64-bit: millis() wraps at 49.7 days
                    clock_set_ = true;
                    if(handheld::ClockConfidence::canSeedApproximate() && e.utc>=1700000000 && e.utc<=2145916799){timeval tv{};tv.tv_sec=static_cast<time_t>(e.utc);settimeofday(&tv,nullptr);}
                }
                break;
            case T::SmsStoreFailed:
                // The subsequent SmsReceived event exposes the SIM copy without deleting it.
                break;
            case T::SmsReceived: {
                if (!m.features.cellular) break;  // incoming journal stays available to the modem task
                if (e.sms_dedup_key && std::find(seen_sms_.begin(), seen_sms_.end(), e.sms_dedup_key) != seen_sms_.end()) {
                    // A retry can make the SIM-only message durable; update rather than notifying twice.
                    if (e.sms_durable) for (auto& conv : m.conversations) {
                        if (conv.kind != model::Kind::Sms) continue;
                        for (auto& msg : conv.messages) if (msg.sms_key == e.sms_dedup_key && !msg.sms_durable) {
                            msg.sms_durable = true;
                            msg.text = e.text.empty() ? "(message could not be decoded)" : e.text;
                            if (e.flag) msg.text += " [incomplete]";
                            out.push_back({ui::Change::Message, conv.id, msg.id, false});
                        }
                    }
                    break;
                }
                if (e.sms_dedup_key) {
                    seen_sms_.push_back(e.sms_dedup_key);
                    if (seen_sms_.size() > 160) seen_sms_.erase(seen_sms_.begin());
                }
                auto& c = smsConversation(e.number.empty() ? "(unknown)" : e.number);
                model::Message msg;
                msg.id = 0x80000000u | next_msg_id_++;
                msg.text = e.text.empty() ? std::string("(message could not be decoded)") : e.text;
                if (e.flag) msg.text += " [incomplete]";
                msg.sms_key = e.sms_dedup_key;
                msg.sms_durable = e.sms_durable;
                if (!e.sms_durable) msg.text += " [on SIM; not saved]";
                msg.time = e.utc ? e.utc : now();
                msg.via = model::Via::Cellular;
                c.messages.push_back(std::move(msg));
                limitPhoneMessages(c);
                ++c.unread;
                out.push_back({ui::Change::Conversations});
                out.push_back({ui::Change::Message, c.id, c.messages.back().id, true});
                break;
            }
            case T::SmsSent:
            case T::SmsSendFailed:
                if(fall_sms_client_&&e.id==fall_sms_client_){
                    fall_sms_client_=0;
                    m.motion.result=e.type==T::SmsSent?"SOS SMS sent to network":"SOS SMS failed";
                    out.push_back({ui::Change::Motion});
                }
                for (size_t i = 0; i < pending_sms_.size(); ++i) {
                    if (pending_sms_[i].client_id != e.id) continue;
                    if (auto* c = find(pending_sms_[i].conv))
                        for (auto& msg : c->messages)
                            if (msg.id == pending_sms_[i].msg) {
                                msg.state = e.type == T::SmsSent ? model::Delivery::Sent : model::Delivery::Failed;
                                persistSms(*c, msg);
                                out.push_back({ui::Change::Message, c->id, msg.id, false});
                            }
                    pending_sms_.erase(pending_sms_.begin() + i);
                    break;
                }
                break;
            case T::Call: {
                // D24: with cellular off an incoming call is rejected, unless it may be the 112 call-back.
                if (!m.features.cellular && e.call_phase == modem::CallPhase::Incoming &&
                    !emergency_window_) {
                    phone::hangUp();
                    rejecting_ = true;
                    break;
                }
                if (rejecting_) {
                    if (e.call_phase == modem::CallPhase::Ended) rejecting_ = false;
                    break;
                }
                auto& call = m.call;
                if (e.call_phase == modem::CallPhase::Dialing && e.number == emergency_number_ && emergency_queued_) {
                    emergency_queued_ = false;
                    emergency_window_ = true;
                    emergency_at_ = millis();
                }
                if (e.call_phase == modem::CallPhase::Incoming && emergency_pending_) {
                    emergency_pending_ = false;  // never place a queued emergency call over an incoming call
                    call = model::Call{};
                    ui::shell::toast(TR("Emergency request interrupted"), TR("Incoming call. Retry 112 if needed."));
                }
                call.preparing = false;
                if (!e.number.empty()) {
                    call.number = e.number;
                    call.name.clear();
                    for (const auto& k : m.contacts)
                        if (!k.phone.empty() && k.phone == e.number) call.name = k.name;
                }
                switch (e.call_phase) {
                    case modem::CallPhase::Incoming:
                        call.state = model::CallState::Incoming;
                        call_incoming_ = true;
                        break;
                    case modem::CallPhase::Dialing: call.state = model::CallState::Dialing; break;
                    case modem::CallPhase::Alerting: call.state = model::CallState::Alerting; break;
                    case modem::CallPhase::Active:
                    case modem::CallPhase::Held:
                        if (call.state != model::CallState::Active) call.started = now();
                        call.state = model::CallState::Active;
                        break;
                    case modem::CallPhase::Ended: {
                        model::CallLogEntry entry;
                        entry.number = call.number;
                        entry.name = call.name;
                        entry.time = call.started ? call.started : now();
                        entry.duration_s = uint32_t(e.value);
                        entry.dir = e.end_reason == modem::CallEndReason::Missed ? model::CallDir::Missed
                                    : call_incoming_                                  ? model::CallDir::Incoming
                                                                                      : model::CallDir::Outgoing;
                        entry.seen = entry.dir != model::CallDir::Missed;
                        call_incoming_ = false;
                        if (!entry.number.empty() || call.state != model::CallState::Idle) {
                            persistCall(entry);
                            m.call_log.insert(m.call_log.begin(), entry);
                            if (m.call_log.size() > kPhoneRecords) m.call_log.pop_back();
                        }
                        if (emergency_window_) emergency_at_ = millis();  // retain callback window after call ends
                        if (e.end_reason == modem::CallEndReason::Failed || e.end_reason == modem::CallEndReason::Busy ||
                            e.end_reason == modem::CallEndReason::NoAnswer) {
                            const bool emergency = call.number == "112";
                            ui::shell::defer([emergency] { ui::shell::toast(TR("Call not connected"),
                                emergency ? TR("Retry 112 or use another working phone.") : TR("The call did not connect.")); });
                        }
                        emergency_pending_ = emergency_queued_ = false;
                        call = model::Call{};
                        out.push_back({ui::Change::CallLog});
                        break;
                    }
                }
                out.push_back({ui::Change::Call});
                break;
            }
            case T::CellBroadcast:
                if (e.cb_public_warning) {
                    model::PublicWarning w;
                    w.id = 0x80000000u | next_msg_id_++;
                    w.message_id = e.cb_message_id;
                    w.text = e.text;
                    w.time = now();
                    m.warnings.insert(m.warnings.begin(), std::move(w));
                    if (m.warnings.size() > 32) m.warnings.pop_back();
                    out.push_back({ui::Change::Warning});
                }
                break;
            case T::SimChecked:
                if (e.sim_changed) Serial.println("[modem] SIM changed since last boot (docs/13 §9)");
                break;
            case T::Warning:
                if (e.warning == modem::Warning::DialRefused) {
                    if (emergency_queued_ || emergency_pending_) {
                        emergency_pending_ = emergency_queued_ = false;
                        if(m.call.preparing || (m.call.state==model::CallState::Dialing && m.call.number==emergency_number_)) {
                            m.call = model::Call{};
                            out.push_back({ui::Change::Call});
                        }
                    }
                    ui::shell::defer([emergency = e.value != 0] { ui::shell::toast(emergency ? TR("112 was not dialled") : TR("Cannot call"),
                                     emergency ? TR("Modem unavailable. Retry or use another phone.") : TR("Modem not ready or busy.")); });
                }
                break;
            default: break;  // ModemInfo, SmsStoreFailed, CellBroadcastConfig: logged by the task
        }
    }
}

void FirmwareBackend::load(model::Model& m) {
    model_ = &m;
    m.features.cellular = BOTHY_CELLULAR;
    m.features.emergency_call = BOTHY_EMERGENCY_CALL;
    m.features.lora_rx_only = true;
    m.status.storage_ok = false;          // set from the mesh service status (SD card)
    m.status.lora_ok = false;             // set from the mesh service status (M1)
    m.status.modem = model::ModemState::Off;  // modem task comes in M3
    m.status.battery_pct = -1;            // BQ27220 not read yet (M0)
    // LoRa parameters of BoardConfig.h (owner decisions D9/D16).
    char summary[64];
    snprintf(summary, sizeof summary, "%.3f MHz, BW %lu kHz, SF %d, CR 4/%d", LORA_DEFAULT_FREQ / 1e6,
             (unsigned long)(LORA_DEFAULT_BW / 1000), LORA_DEFAULT_SF, LORA_DEFAULT_CR);
    m.mesh.lora_summary = summary;
    if (mesh::running()) mesh::client().watchConversations();
    loadSettings(m);
    {Preferences p;if(p.begin("bothy_traffic",true)){utility::DataUsage saved;if(p.getBytesLength("usage")==sizeof(saved)&&p.getBytes("usage",&saved,sizeof saved)==sizeof(saved)&&saved.valid())usage_=saved;}}

    loadNotifications();
    if (m.settings.custom_wallpaper) importLockWallpaper();
    loadPasscode();
    // Never render message or call metadata on the locked face.
    m.settings.lock_preview = model::LockPreview::Hidden;
    loadPhoneContacts();
    loadPhoneHistory();
    rrc_.begin();

    Serial.printf("[ui] backend: mesh %s, phone %s, cellular %s, 112 %s; power manager and GNSS are stubs\n",
                  mesh::running() ? "on" : "OFF", phone::running() ? "on" : "OFF", BOTHY_CELLULAR ? "on" : "off (D24)",
                  BOTHY_EMERGENCY_CALL ? "on" : "off (D39)");
}

// Battery from the BQ27220 (read only), every 10 s: each reading also feeds the power log on the SD (D38,
// app/PowerLog), which needs several Current readings per minute; the status bar only changes when the percentage
// or the charging state does. The first reading also logs the programmed design capacity (docs/09 Q11).
void FirmwareBackend::pollBattery(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    pollPowerLog(m, now_ms);
    // Until the first good reading, retry every 2 s (2026-12-09: the first read at boot failed, and the bar
    // showed "--" for the next 30 s).
    if (now_ms - battery_at_ < (battery_read_ ? 10000u : 2000u) && battery_at_) return;
    battery_at_ = now_ms ? now_ms : 1;
    on_usb_ = bothyOnUsb();
    static hal::FuelGauge gauge;
    hal::GaugeReading r;
    if (!gauge.read(r)) {
        powerlog::sample(nullptr);
        if (battery_failures_++ < 5)
            Serial.printf("[pwr] BQ27220 not answering (cmd 0x%02X, %s, code %d)\n", gauge.failedCmd(),
                          gauge.failedStep(), gauge.failedCode());
        return;
    }
    powerlog::sample(&r);
    if (battery_failures_ && !battery_read_)
        Serial.printf("[pwr] BQ27220 answering after %u failed reads\n", unsigned(battery_failures_));
    if (!battery_read_)
        Serial.printf("[pwr] BQ27220: %u%%, %u mV, %d mA, full %u mAh, design %u mAh, present %d\n", r.soc_pct,
                      r.voltage_mv, r.current_ma, r.full_mah, r.design_mah, r.present);
    battery_read_ = true;
    const int8_t pct = r.present ? int8_t(r.soc_pct) : -1;
    const bool charging = r.current_ma > 0 && !r.full;
    if(battery_read_&&charging&&!m.status.charging&&m.status.battery_pct>=0)alert(ui::Alert::Charging);
    if (pct != m.status.battery_pct || charging != m.status.charging) {
        m.status.battery_pct = pct;
        m.status.charging = charging;
        out.push_back({ui::Change::Status});
    }
}

// What is on and what is off, for the power log (D38): the model the UI shows, plus what it does not carry (GNSS,
// modem DTR, the CPU clock, the expander's rails).
void FirmwareBackend::pollPowerLog(const model::Model& m, uint32_t now_ms) {
    // What keeps the chip out of light sleep and is known here (docs/03 plan step 4, app/PowerManager.h). USB: the
    // charger sees power on VBUS (read every 10 s), or a host is talking to the USB port (seen at once); a bench
    // run can ask for sleep anyway. Wi-Fi: held awake while the station is on (its own sleep modes are not
    // measured yet).
    pm::hold(pm::Hold::Usb, (on_usb_ || usb_serial_jtag_is_connected()) && !bothyBenchSleep());
    pm::hold(pm::Hold::Wifi, m.status.wifi != model::WifiState::Off);
    pm::hold(pm::Hold::Audio, ::bothyMemoForeground());  // a voice note is recording or playing
    power::PowerState s;
    s.usb = on_usb_;
    s.lora = m.status.lora_ok;
    s.modem = uint8_t(m.status.modem);
    s.data = uint8_t(m.status.data);
    s.hub = m.status.hub_up;
    s.wifi = uint8_t(m.status.wifi);
    s.gnss = mesh::gnss().powered;
    s.front = lighting_awake_ ? m.settings.frontlight : 0;
    s.kbd_light = lighting_awake_ && m.settings.kbd_backlight;
    s.silence = m.settings.radio_silence;
    s.cpu_mhz = pm::cpuFloorMhz();  // the floor: read here the clock is always the maximum (a task is running)
    s.modem_sleep = phone::running() && phone::modemMaySleep();
    s.sd = m.status.storage_ok;
    s.rrc = m.rrc.phase != model::RrcPhase::Off;
    s.rails = bothyRails();
    const int64_t utc = handheld::ClockConfidence::synchronized() ? int64_t(time(nullptr)) : 0;
    powerlog::tick(now_ms, utc, s, bothyEpdRefreshes());
}

// GNSS satellites for the status bar. Every 10 s: the count moves often, and each change costs a partial refresh.
void FirmwareBackend::pollGnss(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    if (now_ms - gnss_at_ < 10000) return;
    gnss_at_ = now_ms;
    const auto g = mesh::gnss();
    if (g.sats != m.status.gnss_sats || g.fix != m.status.gnss_fix) {
        m.status.gnss_sats = g.sats;
        m.status.gnss_fix = g.fix;
        out.push_back({ui::Change::Status});
    }
}

bool FirmwareBackend::memoOffers(handheld::memo::Ui::Choice c) const {
    for (unsigned i = 0; i < memo_ui_.count(); ++i)
        if (memo_ui_.choice(i) == c) return true;
    return false;
}

void FirmwareBackend::pollMemo(model::Model& m, std::vector<ui::Change>& out) {
    using handheld::memo::Phase;
    using C = handheld::memo::Ui::Choice;
    // ratspeak hands the audio hardware from UI notifications to the voice worker in AudioNotify::loop
    // (AudioCoordinator::poll on the UI task). Bothy has no notification audio: nothing to suspend or restore, but the
    // hand-over still has to run here or the worker's claim() never succeeds (seen 2026-12-08: "Audio unavailable").
    handheld::voice::AudioCoordinator::instance().poll([] {}, [] {});
    memo_ui_.update(mesh::client().status().memo, true);
    switch (memo_goal_) {
        case MemoGoal::Record:
            if (memoOffers(C::Record)) {
                memo_ui_.choose(C::Record);
                memo_goal_ = MemoGoal::None;
            }
            break;
        case MemoGoal::Send:
            if (memoOffers(C::Send)) {
                memo_ui_.choose(C::Send);
                memo_goal_ = MemoGoal::None;
            }
            break;
        case MemoGoal::Discard:
            if (memoOffers(C::Discard)) {
                memo_ui_.choose(C::Discard);
                memo_goal_ = MemoGoal::ConfirmDiscard;
            } else if (memoOffers(C::More)) {
                memo_ui_.choose(C::More);  // Review keeps Discard in its "More" menu
            }
            break;
        case MemoGoal::ConfirmDiscard:
            if (memoOffers(C::ConfirmDiscard)) {
                memo_ui_.choose(C::ConfirmDiscard);
                memo_goal_ = MemoGoal::None;
            }
            break;
        case MemoGoal::None: break;
    }
    const auto& st = memo_ui_.status();
    // Same condition as MemoUi's own heartbeat (the view is open). Phases alone missed the start: the worker is
    // already waiting for the heartbeat while the UI still shows Idle and redraws the thread (2026-12-09).
    memoForeground = memo_ui_.visible();
    model::MemoState ms;
    switch (st.phase) {
        case Phase::Starting:
        case Phase::Recording:
        case Phase::Stopping: ms.phase = model::MemoState::Phase::Recording; break;
        case Phase::Saving:
            // Between stop and review, or while a discard / send is written: the panel stays as it is (it was
            // "idle" and the panel blinked).
            ms.phase = m.memo.phase;
            break;
        case Phase::Review:
        case Phase::Paused: ms.phase = st.fromMessage ? model::MemoState::Phase::Idle : model::MemoState::Phase::Recorded; break;
        case Phase::Playing:
        case Phase::Pausing: ms.phase = model::MemoState::Phase::Playing; break;
        default: ms.phase = model::MemoState::Phase::Idle; break;
    }
    if (ms.phase != model::MemoState::Phase::Idle) {
        ms.conv = memo_conv_;
        ms.msg = st.fromMessage ? st.counter * 2 + (st.incoming ? 1 : 0) : 0;
        // Codec2 700C frames are 40 ms; the controller's frame count survives the stop (elapsedFrames() does not).
        ms.length_ms = uint16_t(std::min<uint32_t>(std::max(memo_ui_.elapsedFrames(), st.frames) * 40u,
                                                   model::kMemoMaxMs));
    }
    // Phase, conversation or message changes only: a running second counter would rebuild the thread (an e-paper
    // refresh) every second while recording, and taps on Send / Discard got lost in those refreshes.
    if (ms.phase == m.memo.phase && ms.phase == model::MemoState::Phase::Recording) m.memo.length_ms = ms.length_ms;
    if (ms.phase != m.memo.phase || ms.conv != m.memo.conv || ms.msg != m.memo.msg) {
        if (ms.phase != m.memo.phase)
            Serial.printf("[memo] phase %d (0 idle, 1 recording, 2 recorded, 3 playing), %u ms, controller phase %d\n",
                          int(ms.phase), unsigned(ms.length_ms), int(st.phase));
        m.memo = ms;
        out.push_back({ui::Change::Memo});
    }
    // Feedback on screen, not only on the console: errors (no microphone, too short, audio busy...) used to be
    // logged only, so on the device a voice note looked as if nothing happened.
    {
        static handheld::memo::Code last = handheld::memo::Code::Ok;
        const auto err = memo_ui_.error();
        if (err != last && err != handheld::memo::Code::Ok) {
            Serial.printf("[memo] %s (frames %lu, max encode %lu us, max decode %lu us, audio error %u)\n",
                          handheld::memo::description(st), (unsigned long)st.frames, (unsigned long)st.encodeUs,
                          (unsigned long)st.decodeUs, unsigned(st.audioError));
            if (err == handheld::memo::Code::NoMemory) {
                const auto r = handheld::voice::VoiceWorker::memoryStatus();
                Serial.printf("[memo] memory stage %u: internal free %lu (needs %lu), largest block %lu (needs %lu)\n",
                              unsigned(r.stage), (unsigned long)r.internalFree, (unsigned long)r.requiredFree,
                              (unsigned long)r.largest, (unsigned long)r.requiredBlock);
            }
            ui::shell::toast(TR(LV_SYMBOL_AUDIO " Voice note"), TR(handheld::memo::description(st)));
        }
        last = err;
        static Phase lastPhase = Phase::Idle;
        if (st.phase != lastPhase && st.phase == Phase::Sent)
            ui::shell::toast(TR(LV_SYMBOL_AUDIO " Voice note sent"), TR("It goes out like a message: see its ticks"));
        lastPhase = st.phase;
    }
}

// D25: bring the LTE data link up and down by net::DataPolicy, and mirror link and hub state into the model.
namespace {
// Make `nif` lwIP's default route and its resolvers the global DNS (lwIP keeps one DNS list for all netifs: PPP's
// IPCP and Wi-Fi's DHCP each overwrite it when they come up, so it is re-asserted for the active uplink).
void useUplink(esp_netif_t* nif, const uint32_t dns[2]) {
    if (!nif) return;
    if (esp_netif_get_default_netif() != nif) esp_netif_set_default_netif(nif);
    const esp_netif_dns_type_t kind[2] = {ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP};
    for (int i = 0; i < 2; ++i) {
        if (!dns[i]) continue;
        esp_netif_dns_info_t cur = {};
        esp_netif_get_dns_info(nif, kind[i], &cur);
        if (cur.ip.type == ESP_IPADDR_TYPE_V4 && cur.ip.u_addr.ip4.addr == dns[i]) continue;
        esp_netif_dns_info_t d = {};
        d.ip.type = ESP_IPADDR_TYPE_V4;
        d.ip.u_addr.ip4.addr = dns[i];
        esp_netif_set_dns_info(nif, kind[i], &d);
    }
}
}  // namespace

// D24/D25/D29: Wi-Fi and LTE under the uplink policy (net::LinkPolicy), the LTE data link under net::DataPolicy, and
// the hub following the active uplink. Mirrors link, Wi-Fi and hub state into the model.
void FirmwareBackend::pollData(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    const auto& set = m.settings;
    if (set.lte_sync_min != sync_min_) {
        sync_min_ = set.lte_sync_min;
        data_.setInterval(sync_min_, now_ms);
    }

    // Wi-Fi: saved networks and the radio, then the uplink decision.
    if (set.wifi_networks.size() != wifi_nets_ || wifi_nets_dirty_) {
        std::vector<wifi::Network> nets;
        for (const auto& n : set.wifi_networks) nets.push_back({n.ssid, n.password,n.ip});
        wifi::setNetworks(nets);
        wifi_nets_ = set.wifi_networks.size();
        wifi_nets_dirty_ = false;
    }
    net::LinkInputs li;
    li.priority = net::Priority(uint8_t(set.uplink_priority));
    li.wifi_enabled = set.wifiOn();
    li.wifi_connected = wifi::state() == wifi::State::Connected;
    li.lte_up = datalink::state() == datalink::State::Up;
    auto link = net::decide(li);
    wifi::setAllowed(link.wifi_allowed);
    if (set.radio_silence && wifi::cancelScan()) {
        m.wifi_scanning = false;
        m.wifi_scan.clear();
        out.push_back({ui::Change::Status});
    }
    wifi::poll(now_ms);
    li.wifi_connected=wifi::state()==wifi::State::Connected;
    link=net::decide(li);

    net::DataInputs in;
    in.mode = link.lte_allowed && set.modemOn() && !emergency_pending_ && !emergency_queued_ && !emergency_window_ ? net::DataMode(uint8_t(set.lteData())) : net::DataMode::Off;
    in.registered = m.status.modem == model::ModemState::Idle;
    in.utility_active = link.active!=net::Uplink::Wifi && (!utility_pending_.empty()||utilityworker::networkActive()||ssh_waiting_||sshworker::active());
    in.link = net::LinkState(uint8_t(datalink::state()));
    in.hub_set = mesh::running() && mesh::hubConfigured();
    if (mesh::running()) {
        const auto& st = mesh::client().status();
        in.queued = st.queued > 0 ? uint32_t(st.queued) : 0;
        in.sync_busy = st.propagation.busy;
    }
    // The hub is already reachable (e.g. over Wi-Fi): queued messages are not a reason to bring LTE up.
    if (link.active == net::Uplink::Wifi && mesh::running() && mesh::hubConnected()) in.queued = 0;
    switch (data_.step(in, now_ms)) {
        case net::DataPolicy::Action::Up:
            Serial.println("[lte] data link up (on demand policy)");
            phone::dataUp();
            break;
        case net::DataPolicy::Action::Down:
            Serial.println("[lte] data link down (on demand policy)");
            phone::dataDown();
            break;
        case net::DataPolicy::Action::None: break;
    }

    // Default route and DNS for the active uplink; a change reconnects the hub over the new link.
    uint32_t dns[2] = {0, 0};
    if (link.active == net::Uplink::Wifi) {
        wifi::dns(dns);
        useUplink(reinterpret_cast<esp_netif_t*>(wifi::netif()), dns);
    } else if (link.active == net::Uplink::Lte) {
        datalink::dns(dns);
        useUplink(reinterpret_cast<esp_netif_t*>(datalink::pppNetif()), dns);
    }
    const auto active = model::Uplink(uint8_t(link.active));
    pollUtilityNetwork(active, now_ms);
    // Stop on disconnect/disable or server/route change. Do not start a
    // cellular data session just for time. DHCP cannot override the chosen host.
    const bool wantNtp=set.ntp_enabled && !set.radio_silence && active!=model::Uplink::None &&
                       net::validNtpServer(set.ntp_server);
    if(ntp_started_ && (!wantNtp || ntp_link_!=active || ntp_server_!=set.ntp_server)) {
        handheld::stopNetworkTime(); ntp_started_=false; ntp_retry_=0;
    }
    if(wantNtp && !ntp_started_ && (!ntp_retry_ || int32_t(now_ms-ntp_retry_)>=0)) {
        ntp_server_=set.ntp_server; ntp_link_=active;
        ntp_started_=handheld::configureNetworkTime(ntp_server_.c_str());
        ntp_retry_=ntp_started_?0:now_ms+30000;
    }
    const bool synced=ntp_started_ && handheld::ntpSynced.load();
    if(m.status.ntp_running!=ntp_started_ || m.status.ntp_synced!=synced) {
        m.status.ntp_running=ntp_started_;m.status.ntp_synced=synced;
        out.push_back({ui::Change::Status});
    }
    static bool clockLogged = false;
    if (!clockLogged && handheld::ClockConfidence::synchronized()) {
        clockLogged = true;
        Serial.printf("[time] clock set (%s)\n", ntp_started_ ? "SNTP or GNSS" : "GNSS");
    }
    bool changed = false;
    if (active != m.status.uplink) {
        Serial.printf("[net] uplink %s\n", active == model::Uplink::Wifi ? "Wi-Fi" : active == model::Uplink::Lte ? "LTE" : "none");
        m.status.uplink = active;
        if (mesh::running()) {
            mesh::setUplinkUp(active != model::Uplink::None);
            if (active != model::Uplink::None) mesh::reconnectHub();
        }
        changed = true;
    }

    const auto ws = model::WifiState(uint8_t(wifi::state()));
    const std::string ssid = text::sanitizeUntrusted(wifi::ssid(), 32);
    const auto ip=wifi::address();
    if(ip!=m.status.wifi_ip){m.status.wifi_ip=ip;changed=true;}
    const int8_t rssi = wifi::rssi();
    if (ws != m.status.wifi || ssid != m.status.wifi_ssid || (ws == model::WifiState::Connected &&
                                                              std::abs(rssi - m.status.wifi_rssi) >= 6)) {
        m.status.wifi = ws;
        m.status.wifi_ssid = ssid;
        m.status.wifi_rssi = rssi;
        changed = true;
    }
    std::vector<wifi::ScanResult> scan;
    if (wifi::scanResult(scan)) {
        m.wifi_scan.clear();
        for (const auto& r : scan) m.wifi_scan.push_back({r.ssid, r.rssi, r.secure});
        m.wifi_scanning = false;
        changed = true;
    }

    const auto dl = model::DataLink(uint8_t(datalink::state()));
    const bool hub = mesh::running() && mesh::hubConnected();
    if (dl != m.status.data || hub != m.status.hub_up) {
        if (hub && !m.status.hub_up && data_.takeSyncOnConnect() && mesh::running() && set.propagation)
            mesh::client().action(handheld::Operation::PropagationSync);  // a Sync or the timer asked for it
        m.status.data = dl;
        m.status.hub_up = hub;
        changed = true;
    }
    if (changed) out.push_back({ui::Change::Status});
}

// RRC (D31): app/RrcBridge.
bool FirmwareBackend::espNowStart(const std::string& key){return model_&&model_->settings.wifiOn()&&espnowchat::start(key,model_->settings.nameFor(model_->settings.espnow_name));}
void FirmwareBackend::espNowStop(){if(espnowchat::state.active)espnowchat::stop();}
espchat::Snapshot FirmwareBackend::espNowSnapshot()const{return espnowchat::state;}
bool FirmwareBackend::espNowSend(const std::string& text){return model_&&model_->settings.wifiOn()&&espnowchat::send(text);}
bool FirmwareBackend::usbConfigStart(){
    if(!model_)return false;
    // Do not process any bytes sent before the local authorization.
    for(unsigned n=0;n<4096&&Serial.available();++n)Serial.read();
    if(Serial.available())return false;
    usb_config_.start(millis());Serial.println("BOTHY-CONFIG/1 READY");return true;
}
void FirmwareBackend::usbConfigStop(){usb_config_.stop();}
ui::usbconfig::Phase FirmwareBackend::usbConfigTick(){
    using P=ui::usbconfig::Phase;
    const auto before=usb_config_.phase;usb_config_.tick(millis());
    for(unsigned n=0;n<256&&usb_config_.phase==P::Listening&&Serial.available();++n){
        int c=Serial.read();if(c>=0)usb_config_.feed(char(c),model_->settings);
    }
    if(before!=usb_config_.phase){
        if(usb_config_.phase==P::Review)Serial.println("BOTHY-CONFIG/1 REVIEW");
        else if(usb_config_.phase==P::Invalid)Serial.println("BOTHY-CONFIG/1 INVALID");
        else if(usb_config_.phase==P::Expired)Serial.println("BOTHY-CONFIG/1 EXPIRED");
    }
    return usb_config_.phase;
}
bool FirmwareBackend::usbConfigApply(){
    using P=ui::usbconfig::Phase;usb_config_.tick(millis());
    if(!model_||usb_config_.phase!=P::Review)return false;
    auto proposed=model_->settings;std::string hub;
    if(!usb_config_.validate(proposed,hub)){usb_config_.stop(P::Invalid);return false;}
    for(const auto& f:usb_config_.fields)if(f.first=="rrc_name")rrc_name_migrate_=false;
    model_->settings=std::move(proposed);
    ui::shell::settingsChanged(); // existing live Wi-Fi, TCP, LTE and mesh reconfiguration
    if(!hub.empty()){rrc_provision_=hub;rrc_provision_attempts_=0;rrc_provision_at_=millis()-3000;}
    usb_config_.stop(P::Applied);Serial.println("BOTHY-CONFIG/1 APPLY-REQUESTED");return true;
}
void FirmwareBackend::rrcConnect(const std::string& hub) { rrc_.connect(hub); }
void FirmwareBackend::rrcSaveHub(const std::string& hub, bool saved) { rrc_.saveHub(hub, saved); }
void FirmwareBackend::rrcNickname(const std::string& nick) {
    if(!model_||!ui::usbconfig::name(nick))return;
    rrc_name_migrate_=false;model_->settings.rrc_name=nick;ui::shell::settingsChanged();
}
void FirmwareBackend::rrcDirectory() { rrc_.directory(); }
void FirmwareBackend::rrcJoin(const std::string& room, bool join) { rrc_.join(room, join); }
void FirmwareBackend::rrcOpenRoom(const std::string& room) {
    if (!room.empty()) {
        open_conv_ = 0;  // the room takes the history window; the next openConversation binds the thread again
        history_revision_ = UINT32_MAX;
    }
    rrc_.openRoom(room);
}
void FirmwareBackend::rrcClearHistory(const std::string& room) { rrc_.clearHistory(room); }
void FirmwareBackend::rrcSend(const std::string& text) { rrc_.send(text); }

void FirmwareBackend::wifiScan() {
    if (!model_ || model_->settings.radio_silence) return;
    model_->wifi_scanning = wifi::startScan();
    model_->wifi_scan.clear();
}

void FirmwareBackend::consoleData(bool up) {
    if (up) data_.request(net::DataPolicy::Reason::Manual, millis());
    else data_.release();
    Serial.printf("[lte] console: data link %s\n", up ? "held up" : "released");
}

void FirmwareBackend::poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    updateUsage(now_ms);
    if(espnowchat::state.active){if(!m.settings.wifiOn())espNowStop();else espnowchat::poll();}
    if(m.status.sim_busy&&now_ms-sim_req_at_>45000){m.status.sim_busy=false;m.status.sim_result=2;out.push_back({ui::Change::Status});}
    if(m.status.ussd_busy&&now_ms-ussd_req_at_>60000){m.status.ussd_busy=false;m.status.ussd_mode=5;out.push_back({ui::Change::Status});}

    if(!m.settings.bluetooth_on||m.settings.radio_silence){
      if(btchat::currentPhase()!=bt::Phase::Off)btSession(false);
    }
    btchat::poll();
    if(m.call.state!=model::CallState::Idle)utilityStop();
    if(m.settings.radio_silence){sshStop();if(!utility_pending_.empty())utilityStop();utilityworker::stopNetwork();}
    if(!m.settings.mic)utilityworker::stopRecording();
    // Pending requests time out even if the modem service failed at boot.
    if(!utility_pending_.empty()&&now_ms-utility_requested_>=90000){utility_pending_.clear();utility_error_=utility::Error::NetworkTimeout;}

    auto phase=btchat::currentPhase();
    pm::hold(pm::Hold::Bluetooth,btchat::initializing()||(phase!=bt::Phase::Off&&phase!=bt::Phase::Error));
    auto incoming=btchat::incomingCount();
    if(incoming!=bt_incoming_){bt_incoming_=incoming;alert(ui::Alert::Bluetooth);}
    hal::motion::configure(m.settings.step_counter,m.settings.motion_wake,m.settings.fall_detection);
    hal::motion::poll(now_ms);
    const auto motion=hal::motion::reading();
    mesh::fallLocation(m.settings.fall_detection&&motion.fall);
    auto& mm=m.motion;
    if(mm.available!=motion.ready||mm.counting!=motion.steps||mm.waking!=motion.wake||mm.fall_ready!=motion.fall||mm.stationary!=motion.still||mm.steps!=motion.count||mm.wake_event!=motion.wakeEvent||mm.fall_event!=motion.fallEvent){
      mm.available=motion.ready;mm.counting=motion.steps;mm.waking=motion.wake;mm.fall_ready=motion.fall;mm.stationary=motion.still;mm.steps=motion.count;mm.wake_event=motion.wakeEvent;mm.fall_event=motion.fallEvent;
      out.push_back({ui::Change::Motion});
    }
    pollBattery(m, now_ms, out);
    pollGnss(m, now_ms, out);
    if (phone::running()) {
        // Retry failed power requests in the UI poll rather than silently accepting a busy queue.
        if (desiredModem(m.settings) != applied_modem_power_ && phone::setPower(desiredModem(m.settings)))
            applied_modem_power_ = desiredModem(m.settings);
        pollPhone(m, out);
        pollEmergency(m, now_ms, out);
        pollFallSms(m,now_ms,out);
    }
    if(m.call.state!=model::CallState::Incoming&&ringing_){stopAlert(false);ringing_=ring_silenced_=false;}
    pollAlert(now_ms);
    if (phone::running()) pollData(m, now_ms, out);
    if (!mesh::running()) return;
    pollMesh(m, out);
    pollConversationList(m, out);
    pollHistory(out);
    pollMemo(m, out);
    rrc_.poll(m, now_ms, out);
    if(mesh::client().status().rrc.preferencesReady){
        if(rrc_name_migrate_){
            rrc_name_migrate_=false;const auto& old=m.rrc.nickname;
            if(!old.empty()&&old!="Handheld"&&old!="Bothy")m.settings.rrc_name=old;
            Preferences p;if(p.begin("bothy_ui",false)){p.putString("rrc_name",m.settings.rrc_name.c_str());p.end();}
        }
        const auto& desired=m.settings.nameFor(m.settings.rrc_name);
        if(rrc_name_tried_!=desired){rrc_name_tried_=desired;rrc_name_attempts_=0;}
        if(m.rrc.nickname!=desired&&rrc_name_attempts_<3&&now_ms-rrc_name_at_>=3000){
            rrc_name_at_=now_ms;++rrc_name_attempts_;rrc_.nickname(desired);
        }else if(!rrc_provision_.empty()&&!rrc_provision_busy_&&rrc_provision_attempts_<3&&now_ms-rrc_provision_at_>=3000){
            rrc_provision_at_=now_ms;rrc_provision_busy_=true;++rrc_provision_attempts_;
            auto hub=rrc_provision_;
            rrc_.saveHub(hub,true,[this,hub](bool ok){rrc_provision_busy_=false;if(ok&&rrc_provision_==hub){rrc_provision_.clear();rrc_.connect(hub);}});
        }
    }
}

// Network time (D17) once the modem reported it; GNSS replaces it in M5. 0 = unknown.
// D17: GNSS time once it set the system clock (GPSManager, ClockConfidence), else network time from the modem.
int64_t FirmwareBackend::now() {
    if (handheld::ClockConfidence::synchronized()) return int64_t(time(nullptr));
    return clock_set_ ? clock_offset_s_ + esp_timer_get_time() / 1000000 : 0;
}

bool FirmwareBackend::setClock(int64_t epoch) {
    if (epoch < 1700000000 || epoch > 2145916799) return false;
    timeval tv{}; tv.tv_sec = static_cast<time_t>(epoch);
    if (settimeofday(&tv, nullptr) != 0) return false;
    handheld::ClockConfidence::markSynchronized(tv.tv_sec);
    return true;
}

// Screen authentication, not encryption at rest. The NVS record is versioned;
// malformed/unavailable storage fails closed, and no default passcode exists.
namespace {
constexpr char kPasscodeNamespace[] = "bothy_auth";
constexpr char kPasscodeKey[] = "record";
bool derivePasscode(const std::string& value,const uint8_t* salt,uint8_t* hash) {
    const auto t=millis();
    const bool ok=auth::derive(value,salt,hash);
    Serial.printf("[auth] KDF %lu ms (%s)\n",(unsigned long)(millis()-t),ok?"ok":"failed");
    return ok;
}
}  // namespace

void FirmwareBackend::loadPasscode() {
    passcode_state_ = ui::PasscodeState::Unavailable;
    nvs_handle_t handle;
    if (nvs_open(kPasscodeNamespace, NVS_READWRITE, &handle) != ESP_OK) return;
    size_t size = sizeof passcode_record_;
    const esp_err_t read = nvs_get_blob(handle, kPasscodeKey, &passcode_record_, &size);
    nvs_close(handle);
    if (read == ESP_ERR_NVS_NOT_FOUND) {
        passcode_state_ = ui::PasscodeState::Missing;
    } else if (read == ESP_OK && size == sizeof passcode_record_ &&
               std::memcmp(passcode_record_.magic, "BPC\1", 4) == 0) {
        passcode_state_ = ui::PasscodeState::Enrolled;
        passcode_attempt_count_=passcode_record_.attempts;
        passcode_attempt_at_ = millis();
    }
}

bool FirmwareBackend::writePasscode(const PasscodeRecord& record) {
    Preferences p;
    if (!p.begin(kPasscodeNamespace, false)) return false;
    bool ok = p.putBytes(kPasscodeKey, &record, sizeof record) == sizeof record;
    p.end();
    if (ok) { passcode_record_ = record; passcode_attempt_count_=record.attempts; }
    return ok;
}

bool FirmwareBackend::replacePasscode(const std::string& pin) {
    if (!security::validPasscode(pin)) return false;
    PasscodeRecord record;
    auto* rng = entropy::global();
    if (!rng || rng->fill(record.salt, sizeof record.salt) != entropy::Entropy::Status::Ok) return false;
    const bool ok = derivePasscode(pin, record.salt, record.hash) && writePasscode(record);
    mbedtls_platform_zeroize(&record, sizeof record);
    if (ok) { passcode_state_ = ui::PasscodeState::Enrolled; cachePasscode(pin); }
    return ok;
}

bool FirmwareBackend::enrollPasscode(const std::string& pin) {
    return passcode_state_ == ui::PasscodeState::Missing && replacePasscode(pin);
}

uint32_t FirmwareBackend::passcodeWaitMs() const {
    const uint32_t delay = security::delayMs(passcode_attempt_count_.load());
    const uint32_t elapsed = millis() - passcode_attempt_at_.load();
    return elapsed < delay ? delay - elapsed : 0;
}

bool FirmwareBackend::unlock(const std::string& pin) {
    if (passcode_state_ != ui::PasscodeState::Enrolled || passcodeWaitMs() ||
        pin.size() < security::kMinLength || pin.size() > security::kMaxLength) return false;
    PasscodeRecord attempt = passcode_record_;
    if (attempt.attempts < UINT32_MAX) ++attempt.attempts;
    if (!writePasscode(attempt)) return false;  // charge before verifying; power-cycle is not a bypass
    uint8_t computed[32]{};
    const bool warm=session_passcode_.active();
    const uint32_t started=millis();
    const bool matched = warm ? session_passcode_.matches(pin) :
        derivePasscode(pin, attempt.salt, computed) && security::constantEqual(computed, attempt.hash, sizeof computed);
    mbedtls_platform_zeroize(computed, sizeof computed);
    if (warm) Serial.printf("[auth] Session check %lu ms\n",(unsigned long)(millis()-started));
    passcode_attempt_at_ = millis();
    if (!matched) return false;
    attempt.attempts = 0;
    if (!writePasscode(attempt)) return false;
    if (!session_passcode_.active()) cachePasscode(pin);
    return true;
}

bool FirmwareBackend::changePasscode(const std::string& current, const std::string& next) {
    return security::validPasscode(next) && unlock(current) && replacePasscode(next);
}
void FirmwareBackend::cachePasscode(const std::string& pin) {
    session_passcode_.clear();warm_unlock_=false;
    uint8_t key[32]{};
    auto* rng=entropy::global();
    if (rng && rng->fill(key,sizeof key)==entropy::Entropy::Status::Ok) session_passcode_.start(key,pin);
    warm_unlock_=session_passcode_.active();
    mbedtls_platform_zeroize(key,sizeof key);
}
bool FirmwareBackend::requestPasscode(ui::PasscodeAction action,const std::string& current,const std::string& next) {
    auto expected=ui::PasscodeResult::Idle;
    if (!auth_result_.compare_exchange_strong(expected,ui::PasscodeResult::Pending)) return false;
    struct Work { FirmwareBackend* self; ui::PasscodeAction action; std::string current,next; };
    auto* work=new (std::nothrow) Work{this,action,current,next};
    auto wipe=[](std::string& value) { if (!value.empty()) mbedtls_platform_zeroize(value.data(),value.size()); };
    if (!work || xTaskCreate([](void* arg) {
        auto* w=static_cast<Work*>(arg); auto* self=w->self;
        const bool ok=w->action==ui::PasscodeAction::Enroll ? self->enrollPasscode(w->current) :
            w->action==ui::PasscodeAction::Unlock ? self->unlock(w->current) : self->changePasscode(w->current,w->next);
        if (!w->current.empty()) mbedtls_platform_zeroize(w->current.data(),w->current.size());
        if (!w->next.empty()) mbedtls_platform_zeroize(w->next.data(),w->next.size());
        delete w;
        self->auth_result_.store(ok?ui::PasscodeResult::Accepted:ui::PasscodeResult::Rejected);
        vTaskDelete(nullptr);
    }, "passcode",8192,work,tskIDLE_PRIORITY+1,nullptr)!=pdPASS) {
        if (work) { wipe(work->current); wipe(work->next); delete work; }
        auth_result_.store(ui::PasscodeResult::Idle); return false;
    }
    return true;
}
ui::PasscodeResult FirmwareBackend::takePasscodeResult() {
    auto result=auth_result_.load();
    if (result==ui::PasscodeResult::Accepted || result==ui::PasscodeResult::Rejected)
        auth_result_.store(ui::PasscodeResult::Idle);
    return result;
}
void FirmwareBackend::locked() {
    sshStop();
    usbConfigStop();espNowStop();btBackground();
    if (model_ && model_->memo.phase != model::MemoState::Phase::Idle) stopMemo(false);
}

uint32_t FirmwareBackend::openConversation(model::Kind kind, const std::string& address, const std::string& title) {
    if (kind == model::Kind::Sms) {
        auto& c = smsConversation(address);
        if (!title.empty() && c.title == c.address) c.title = title;
        return c.id;
    }
    if (!mesh::running()) {
        stub("lxmf", "openConversation");
        return next_conv_id_++;
    }
    std::string hex;
    for (char ch : address)
        if (isxdigit(uint8_t(ch))) hex += char(tolower(uint8_t(ch)));
    auto& conv = lxmfConversation(hex, title.empty() ? nameFor(hex) : title);
    if (hex.size() == 32 && (open_conv_ != conv.id || rrc_.roomOpen())) {
        rrc_.closeRoom();  // the thread takes the core's one history window back from an RRC room (D31)
        open_conv_ = conv.id;
        history_revision_ = UINT32_MAX;
        mesh::client().watchHistory(hex);  // ServiceClient ignores a repeat for the same peer
    }
    return conv.id;
}

void FirmwareBackend::sendMessage(uint32_t id, const std::string& text) {
    model::Conversation* conv = find(id);
    if (conv && conv->kind == model::Kind::Sms && phone::running()) {
        if (!model_->features.cellular || !model_->settings.modemOn() ||
            model_->status.modem != model::ModemState::Idle) {
            ui::shell::toast(TR("SMS not sent"), TR("Enable the mobile modem and wait for registration."));
            return;
        }
        model::Message msg;
        msg.id = 0x80000000u | next_msg_id_++;
        msg.outgoing = true;
        msg.text = text;
        msg.time = now();
        msg.via = model::Via::Cellular;
        msg.state = model::Delivery::Sending;
        const uint32_t client = next_sms_client_++;
        if (!phone::sendSms(conv->address, text, client)) { msg.state = model::Delivery::Failed; persistSms(*conv, msg); }
        else pending_sms_.push_back({client, conv->id, msg.id});
        conv->messages.push_back(std::move(msg));
        limitPhoneMessages(*conv);
        return;
    }
    if (!conv || conv->kind != model::Kind::Lxmf || !mesh::running()) {
        stub(conv && conv->kind == model::Kind::Sms ? "modem" : "lxmf", "sendMessage");
        return;
    }
    // Shown at once as Queued; the history window replaces it with the stored record and its live status.
    model::Message msg;
    msg.id = 0x80000000u | next_msg_id_++;  // outside the store's counter*2 ids used by pollHistory
    msg.outgoing = true;
    msg.text = text;
    msg.time = now();
    msg.state = model::Delivery::Queued;
    conv->messages.push_back(std::move(msg));
    data_.request(net::DataPolicy::Reason::Send, millis());  // LTE if LoRa has not sent it within the grace period
    mesh::client().action(handheld::Operation::Send, conv->address, text, 0, [](const handheld::Result& r) {
        Serial.printf("[lxmf] send: outcome %d\n", int(r.outcome));  // never the text (AGENTS.md)
    });
}

void FirmwareBackend::markRead(uint32_t id) {
    model::Conversation* conv = find(id);
    if (conv && conv->kind == model::Kind::Sms) conv->unread = 0;
    if (!conv || conv->kind != model::Kind::Lxmf || !mesh::running()) return;
    conv->unread = 0;
    mesh::client().action(handheld::Operation::MarkRead, conv->address);
}

bool FirmwareBackend::desiredModem(const model::Settings& s) const {
    // Emergency override is scoped to the confirmed call + callback window.
    // It never persists an enabled modem or enables Wi-Fi/PPP.
    return s.modemOn() || (!s.radio_silence&&(!fall_sms_number_.empty()||fall_sms_client_)) || emergency_pending_ || emergency_queued_ || emergency_window_;
}

void FirmwareBackend::btBackground(){btchat::backgroundSession();}
bool FirmwareBackend::btRetry(){return btchat::retry();}
void FirmwareBackend::btSession(bool on){const bool enabled=on&&model_&&model_->settings.bluetooth_on&&!model_->settings.radio_silence;pm::hold(pm::Hold::Bluetooth,enabled||btchat::initializing());btchat::session(enabled,model_?model_->settings.nameFor(model_->settings.bt_name):"Bothy");}
bt::Phase FirmwareBackend::btPhase()const{return btchat::currentPhase();}
bt::Snapshot FirmwareBackend::btSnapshot()const{return btchat::snapshot();}
void FirmwareBackend::btConnect(const std::string& key){btchat::connect(key);}
void FirmwareBackend::btConfirm(bool yes){btchat::confirm(yes);}
void FirmwareBackend::btForget(const std::string& key){btchat::forget(key);}
void FirmwareBackend::btDisconnect(){btchat::disconnect();}
bool FirmwareBackend::btSend(const std::string& msg){return btchat::send(msg);}
std::vector<std::string> FirmwareBackend::btFiles(){
 std::vector<std::string> result;SharedSPILock lock(pdMS_TO_TICKS(100));
 if(!lock.locked()||SD.cardType()==CARD_NONE)return result;
 SD.mkdir("/bothy/bt-outbox");auto dir=SD.open("/bothy/bt-outbox");
 if(!dir||!dir.isDirectory())return result;
 for(auto f=dir.openNextFile();f&&result.size()<20;f=dir.openNextFile()){
   std::string n=f.name();auto j=n.find_last_of('/');if(j!=std::string::npos)n=n.substr(j+1);
   if(!f.isDirectory()&&bt::safeName(n)&&f.size()>0&&f.size()<=bt::fileLimit)result.push_back(n);
   f.close();
 }
 return result;
}
bool FirmwareBackend::btSendFile(const std::string& n){
 if(!bt::safeName(n))return false;std::string data;
 {SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;
 auto f=SD.open(("/bothy/bt-outbox/"+n).c_str(),FILE_READ);
 if(!f||f.isDirectory()||!f.size()||f.size()>bt::fileLimit)return false;
 data.resize(f.size());if(f.read(reinterpret_cast<uint8_t*>(&data[0]),data.size())!=data.size())return false;}
 return btchat::sendFile(n,data);
}
bool FirmwareBackend::btSaveFile(){
 std::string n,data;if(!btchat::receivedFile(n,data)||!bt::safeName(n))return false;
 SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;
 SD.mkdir("/bothy/bt-inbox");auto path="/bothy/bt-inbox/"+n;if(SD.exists(path.c_str()))return false;
 auto f=SD.open(path.c_str(),FILE_WRITE);if(!f)return false;
 auto wrote=f.write(reinterpret_cast<const uint8_t*>(data.data()),data.size());f.close();
 if(wrote!=data.size()){SD.remove(path.c_str());return false;}btchat::discardFile();return true;
}
void FirmwareBackend::btDiscardFile(){btchat::discardFile();}

bool FirmwareBackend::heldKey(char c)const{return ::bothyKeyHeld(c);}
games::HighScores FirmwareBackend::highScores(unsigned game) {
    games::HighScores t;
    if(game>=3)return t;
    Preferences p;
    if(!p.begin("bothy_scores",true))return t;
    const char key[]={char('0'+game),0};
    if(p.getBytesLength(key)==sizeof t && p.getBytes(key,&t,sizeof t)==sizeof t && t.valid())return t;
    return {};
}
bool FirmwareBackend::saveHighScores(unsigned game,const games::HighScores& t) {
    if(game>=3||!t.valid())return false;
    Preferences p;if(!p.begin("bothy_scores",false))return false;
    const char key[]={char('0'+game),0};
    return p.putBytes(key,&t,sizeof t)==sizeof t;
}
bool FirmwareBackend::simService(modem::SimAction a,const std::string& code,const std::string& next){
    if(!model_||!model_->settings.modemOn()||model_->call.state!=model::CallState::Idle)return false;
    auto& st=model_->status;
    const bool ussd=a==modem::SimAction::Ussd||a==modem::SimAction::Cancel;
    if((ussd&&st.ussd_busy&&a!=modem::SimAction::Cancel)||(!ussd&&st.sim_busy))return false;
    if(!phone::simService(a,code,next))return false;
    if(ussd){ussd_req_at_=millis();st.ussd_busy=true;st.ussd_mode=-1;st.ussd_text.clear();}
    else{sim_req_at_=millis();st.sim_busy=true;st.sim_result=0;}
    return true;
}
void FirmwareBackend::gameMusic(uint8_t code){bothyGameMusic(code&&!alarmBook.ring()&&model_&&!model_->settings.mute_audio&&!bothyMemoForeground()&&model_->call.state==model::CallState::Idle?code:0);}
void FirmwareBackend::gameSound(uint8_t code){if(code==0||(!alarmBook.ring()&&utilityworker::status()!=1&&model_&&!model_->settings.mute_audio&&!bothyMemoForeground()&&model_->call.state==model::CallState::Idle)) ::bothyGameTone(code);}
void FirmwareBackend::resetSteps(){hal::motion::resetSteps();}
void FirmwareBackend::sendFallAlert(){
    if(!model_)return;auto& m=*model_;auto& cfg=m.settings;
    if(!cfg.fall_detection||cfg.radio_silence){m.motion.result="SOS blocked by settings";return;}
    const auto text=motion::message(cfg.display_name,mesh::lastFallFix());
    bool queued=false;
    if(cfg.fall_lxmf&&motion::validLxmf(cfg.emergency_lxmf)&&mesh::running()&&(m.loraTransmits()||cfg.wifiOn()||cfg.modemOn())){
        auto id=mesh::client().action(handheld::Operation::Send,cfg.emergency_lxmf,text,0,[](const handheld::Result& r){Serial.printf("[sos] lxmf outcome %d\n",int(r.outcome));});
        if(id){queued=true;data_.request(net::DataPolicy::Reason::Send,millis());}
    }
    if(cfg.fall_sms&&net::validEmergencyContact(cfg.emergency_contact)&&m.features.cellular&&phone::running()&&fall_sms_number_.empty()&&!fall_sms_client_){
        fall_sms_number_=cfg.emergency_contact;fall_sms_text_=text;fall_sms_at_=millis();queued=true;
    }
    m.motion.result=queued?"SOS queued; delivery not confirmed":"SOS not queued";
}
void FirmwareBackend::pollFallSms(model::Model& m,uint32_t now_ms,std::vector<ui::Change>& out){
    if(fall_sms_number_.empty()&&!fall_sms_client_)return;
    if(m.settings.radio_silence||!m.settings.fall_detection||now_ms-fall_sms_at_>=90000){
        // No retries after ambiguous network acceptance, and no new send in silence.
        fall_sms_number_.clear();fall_sms_text_.clear();fall_sms_client_=0;
        m.motion.result="SOS SMS stopped / unconfirmed";out.push_back({ui::Change::Motion});return;
    }
    if(fall_sms_number_.empty()||m.status.modem!=model::ModemState::Idle||m.call.state!=model::CallState::Idle)return;
    const auto id=next_sms_client_++;
    if(phone::sendSms(fall_sms_number_,fall_sms_text_,id)){
        auto& c=smsConversation(fall_sms_number_);model::Message msg;
        msg.id=0x80000000u|next_msg_id_++;msg.outgoing=true;msg.text=fall_sms_text_;msg.time=now();msg.via=model::Via::Cellular;msg.state=model::Delivery::Sending;
        pending_sms_.push_back({id,c.id,msg.id});c.messages.push_back(std::move(msg));limitPhoneMessages(c);
        fall_sms_client_=id;fall_sms_number_.clear();fall_sms_text_.clear();out.push_back({ui::Change::Conversations});
    }
}
void FirmwareBackend::emergencyCall() {
    if(model_ && model_->features.emergency_call)startEmergency("112");
}
void FirmwareBackend::emergencyContactCall() {
    if(model_ && model_->features.cellular && net::validEmergencyContact(model_->settings.emergency_contact))
        startEmergency(model_->settings.emergency_contact);
}
void FirmwareBackend::startEmergency(const std::string& number) {
    if (!model_ || !phone::running() || model_->call.state != model::CallState::Idle ||
        emergency_pending_ || emergency_queued_) {
        ui::shell::toast(TR("Cannot start call"),TR("Use another working phone if available."));return;
    }
    emergency_number_=number;
    emergency_pending_=true;
    emergency_requested_at_=millis();
    model_->call=model::Call{};
    model_->call.state=model::CallState::Dialing;
    model_->call.number=number;
    model_->call.preparing=true;
}
void FirmwareBackend::pollEmergency(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    if (emergency_window_ && m.call.state == model::CallState::Idle &&
        uint32_t(now_ms - emergency_at_) >= kEmergencyCallbackMs) emergency_window_ = false;
    if (!emergency_pending_) return;
    if (uint32_t(now_ms - emergency_requested_at_) >= 60000) {
        emergency_pending_ = false;
        m.call = model::Call{};
        out.push_back({ui::Change::Call});
        ui::shell::defer([] { ui::shell::toast(TR("Call not dialled"), TR("Modem start or registration timed out. Use another working phone.")); });
        return;
    }
    const auto st = m.status.modem;
    if (phone::off() || st == model::ModemState::Off || st == model::ModemState::Booting) return;
    if(emergency_number_!="112" && st!=model::ModemState::Idle)return;
    if (phone::dial(emergency_number_)) {
        emergency_pending_ = false;
        emergency_queued_ = true;
    }
}

void FirmwareBackend::dial(const std::string& number) {
    if (!model_ || !model_->settings.modemOn() || !model_->features.cellular ||
        model_->call.state != model::CallState::Idle) return;
    std::string clean;
    // 112 is reachable only through the dedicated, confirmed local action.
    if (!modem::validateDialNumber(number, clean) || clean == "112") return;
    if (!phone::dial(clean)) ui::shell::toast(TR("Cannot call"), TR("Modem queue busy. Try again."));
}
void FirmwareBackend::answer() {
    silenceAlert();
    if (model_ && model_->call.state == model::CallState::Incoming && !phone::answer())
        ui::shell::toast(TR("Cannot answer"), TR("Modem queue busy. Try again."));
}
void FirmwareBackend::hangUp() {
    silenceAlert();
    if (!model_) return;
    if (emergency_pending_) {
        emergency_pending_ = false;
        model_->call = model::Call{};
        return;
    }
    if (!phone::hangUp()) ui::shell::toast(TR("Cannot hang up"), TR("Modem queue busy. Try again."));
}
void FirmwareBackend::dtmf(char digit) { phone::dtmf(digit); }
void FirmwareBackend::setMute(bool mute) {
    if (phone::setMute(mute) && model_) model_->call.muted = mute;
}
void FirmwareBackend::setVolume(uint8_t step) {
    if (phone::setVolume(step) && model_) model_->call.volume = step;
}
void FirmwareBackend::markCallsSeen() {
    if (!model_) return;
    for (auto& e : model_->call_log) e.seen = true;
}
void FirmwareBackend::acknowledgeWarning(uint32_t id) {
    if (!model_) return;
    for (auto& warning : model_->warnings) if (warning.id == id) warning.acknowledged = true;
}
// Voice notes (D21): ES8311 capture/playback + Codec2 700C + LXMF audio field come with the audio integration.
namespace {
bool peerOf(const model::Conversation* c, uint8_t peer[16]) {
    return c && c->kind == model::Kind::Lxmf && c->address.size() == 32 &&
           handheld::storage::decodeHex(c->address.data(), c->address.size(), peer, 16);
}
}  // namespace

void FirmwareBackend::startMemo(uint32_t conv) {
    if (!model_ || !model_->settings.mic) { ui::shell::toast(TR("Microphone disabled"), TR("Enable voice notes in Settings > Privacy.")); return; }
    uint8_t peer[16];
    if (!mesh::running() || !peerOf(find(conv), peer)) { ui::shell::toast(TR("Cannot record"), TR("Mesh or recipient unavailable.")); return; }
    if (!memo_begun_) {
        // As ratspeak's LvVoicePanel::begin: every completion goes back to MemoUi with its serial. The backend is a
        // static object in main.cpp, so it outlives every service-client callback.
        memo_ui_.begin(this, [](void* ctx, const handheld::memo::Command& cmd, uint32_t serial) {
            auto* self = static_cast<FirmwareBackend*>(ctx);
            return mesh::client().memoCommand(cmd, [self, serial](const handheld::Result& r) {
                self->memo_ui_.acknowledge(serial, r.outcome == handheld::Outcome::Ok ? handheld::memo::Code::Ok
                                                   : r.next ? handheld::memo::Code(r.next)
                                                            : handheld::memo::Code::Busy);
            }) != 0;
        });
        memo_begun_ = true;
    }
    memo_conv_ = conv;
    memo_ui_.open(peer);
    memo_goal_ = MemoGoal::Record;
}

void FirmwareBackend::stopMemo(bool send) {
    using C = handheld::memo::Ui::Choice;
    if (!memo_begun_) return;
    if (memoOffers(C::Stop)) memo_ui_.choose(C::Stop);
    memo_goal_ = send ? MemoGoal::Send : MemoGoal::Discard;
}

void FirmwareBackend::playMemo(uint32_t conv, uint32_t msg) {
    uint8_t peer[16];
    if (!memo_begun_ || !peerOf(find(conv), peer) || (msg & 0x80000000u)) return;
    memo_conv_ = conv;
    memo_ui_.toggleMessage(peer, msg / 2, (msg & 1) != 0);  // pollHistory: id = counter * 2 + incoming
}

void FirmwareBackend::announce() {
    if (!mesh::running()) return stub("rns", "announce");
    mesh::client().action(handheld::Operation::Announce, "", "", 0, [this](const handheld::Result& r) {
        if (r.outcome == handheld::Outcome::Ok && model_) model_->mesh.last_announce = now();
        Serial.printf("[rns] announce from UI: outcome %d\n", int(r.outcome));
    });
}
void FirmwareBackend::syncPropagation() {
    if (!mesh::running()) return stub("rns", "syncPropagation");
    if (model_ && model_->settings.lteData() != model::LteData::Off)
        data_.request(net::DataPolicy::Reason::Sync, millis());  // and again once the hub is connected
    mesh::client().action(handheld::Operation::PropagationSync);
}

namespace {
// UI-only settings (no core equivalent) live in Bothy's own NVS namespace.
constexpr const char* kUiNs = "bothy_ui";

// The lights' PWM stops in light sleep (docs/03 "Front light and keyboard backlight"): the chip stays awake while
// either is on. Taken before the light comes on, released after it is off.
bool kbdLightOn = false;
uint8_t frontLightLevel = 0;
void lightHold() { pm::hold(pm::Hold::Light, kbdLightOn || frontLightLevel != 0); }

void keyboardLight(bool on) {
    static bool attached = false;
    if (on) {
        kbdLightOn = true;
        lightHold();
    }
    if (!attached) {
        ledcAttach(KB_BACKLIGHT_PWM, 5000, 8);  // GPIO42 (TDeckMaxBoard.h:63 BOARD_KEYBOARD_LED)
        attached = true;
    }
    ledcWrite(KB_BACKLIGHT_PWM, on ? 128 : 0);  // TODO(M2, docs/09 Q9): tune the duty on the device
    if (!on) {
        kbdLightOn = false;
        lightHold();
    }
}
}  // namespace

bool FirmwareBackend::importLockWallpaper() {
    // One fixed 10KB read; shared bus lock and no persistent file handle.
    auto data = std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[ui::wallpaper::fileSize]);
    auto decoded = std::unique_ptr<ui::wallpaper::Pixels>(new (std::nothrow) ui::wallpaper::Pixels);
    if (!data || !decoded) return false;
    {
        SharedSPILock lock(pdMS_TO_TICKS(100));
        if (!lock.locked() || SD.cardType()==CARD_NONE) return false;
        File file=SD.open(ui::wallpaper::path, FILE_READ);
        if (!file || file.isDirectory() || file.size()!=ui::wallpaper::fileSize) return false;
        if (file.read(data.get(),ui::wallpaper::fileSize)!=ui::wallpaper::fileSize) return false;
    }
    if (!ui::wallpaper::decode(data.get(),ui::wallpaper::fileSize,*decoded)) return false;
    wallpaper_=std::move(decoded);
    return true;
}

void FirmwareBackend::loadSettings(model::Model& m) {
    Preferences p;
    bool hasDevice=false;
    if (p.begin(kUiNs, false)) {  // read-write: creates the namespace instead of logging NOT_FOUND
        auto& st = m.settings;
        st.language=i18n::valid(p.getUChar("language",0));
        i18n::select(st.language);
        st.lock_preview = model::LockPreview(p.getUChar("preview", uint8_t(st.lock_preview)));
        st.lora_power=p.getBool("lora_power",true);st.gnss_on=p.getBool("gnss_on",true);
        st.mute_audio=p.getBool("mute_audio",false);
        st.display_inverted=p.getBool("invert",false);
        st.audio_volume=bothy::audio::volumeClamp(p.getUChar("audio_vol",100));
        st.banners = p.getBool("banners", st.banners);
        st.auto_lock_s = p.getUShort("autolock", st.auto_lock_s);
        if (!st.auto_lock_s || st.auto_lock_s > 300) st.auto_lock_s = 60;
        st.custom_wallpaper = p.getBool("wallpaper", false);
        st.builtin_wallpaper = p.getUChar("wallpaper_id",0);
        if (st.builtin_wallpaper>2) st.builtin_wallpaper=0;
        st.bluetooth_on=p.getBool("bt_on",false);
        st.show_shortcuts=p.getBool("shortcut_badge",true);
        st.font_pack=p.getUChar("font_pack",0);
        if (st.font_pack>3) st.font_pack=0;
        st.font_size=p.getUChar("font_size",1);
        if(st.font_size>2)st.font_size=1;
        st.touch_feedback=p.getBool("touch_click",true);st.key_sound=p.getBool("key_sound",true);
        st.ntp_enabled=p.getBool("ntp_on",true);
        st.ntp_server=p.getString("ntp_host","pool.ntp.org").c_str();
        if(!net::validNtpServer(st.ntp_server))st.ntp_server="pool.ntp.org";
        st.emergency_contact=p.getString("sos_contact","").c_str();
        if(!net::validEmergencyContact(st.emergency_contact))st.emergency_contact.clear();
        st.step_counter=p.getBool("steps_on",true);st.motion_wake=p.getBool("motion_wake",true);
        st.fall_detection=p.getBool("fall_on",false);st.fall_sms=p.getBool("fall_sms",true);st.fall_lxmf=p.getBool("fall_lxmf",true);
        st.emergency_lxmf=p.getString("sos_lxmf","").c_str();if(!motion::validLxmf(st.emergency_lxmf))st.emergency_lxmf.clear();
        st.side_action=p.getUChar("side_action",0);
        if(st.side_action>2)st.side_action=0;
        st.frontlight = p.getUChar("front", st.frontlight);
        st.kbd_backlight = p.getBool("kbdlight", st.kbd_backlight);
        st.mic = p.getBool("mic", st.mic);
        st.radio_silence = p.getBool("silence", st.radio_silence);
        st.lte_data = model::LteData(p.getUChar("ltedata", uint8_t(st.lte_data)) % 3);
        st.lte_sync_min = p.getUShort("ltesync", st.lte_sync_min);
        for (int i = 0; i < 3; ++i) {
            const char key[4] = {'t', 'k', char('0' + i), 0};
            const uint8_t a = p.getUChar(key, uint8_t(st.touch_keys[i]));
            if (a < model::kKeyActionCount) st.touch_keys[i] = model::KeyAction(a);
        }
        st.wifi_on = p.getBool("wifi", st.wifi_on);
        st.modem_power = p.getBool("modem", st.modem_power);  // the kill switch survives a reboot (Telephony::begin)
        applied_modem_power_ = st.modemOn();
        st.lora_tx = p.getBool("loratx", true);
        st.uplink_priority = model::UplinkPriority(p.getUChar("uplink", uint8_t(st.uplink_priority)) % 4);
        st.lora_external_antenna = p.getBool("loraext", st.lora_external_antenna);
        p.end();
    }
    bothyLoraAntenna(m.settings.lora_external_antenna);
    // Saved Wi-Fi networks (D29): NVS "bothy_wifi", plaintext until phase C (D13).
    if (p.begin("bothy_wifi", false)) {
        const uint8_t n = std::min<uint8_t>(p.getUChar("n", 0), 8);
        m.settings.wifi_networks.clear();
        for (uint8_t i = 0; i < n; ++i) {
            char ks[4] = {'s', char('0' + i), 0}, kp[4] = {'p', char('0' + i), 0};
            model::WifiNetwork w;
            w.ssid = p.getString(ks, "").c_str();
            w.password = p.getString(kp, "").c_str();
            char key[3]={0,char('0'+i),0};
            key[0]='m';w.ip.manual=p.getBool(key,false);
            key[0]='a';w.ip.address=p.getString(key,"").c_str();
            key[0]='b';w.ip.mask=p.getString(key,"").c_str();
            key[0]='g';w.ip.gateway=p.getString(key,"").c_str();
            key[0]='d';w.ip.dns=p.getString(key,"").c_str();
            key[0]='e';w.ip.dns2=p.getString(key,"").c_str();
            if(!w.ip.valid())w.ip={};
            if (!w.ssid.empty()) m.settings.wifi_networks.push_back(w);
        }
        p.end();
    }
    if(p.begin(kUiNs,true)){
        hasDevice=p.isKey("dev_name");
        if(hasDevice)m.settings.display_name=p.getString("dev_name","Bothy").c_str();
        m.settings.lxmf_name=p.getString("lxmf_name","").c_str();
        rrc_name_migrate_=!p.isKey("rrc_name");m.settings.rrc_name=p.getString("rrc_name","").c_str();
        m.settings.bt_name=p.getString("bt_name","").c_str();
        m.settings.espnow_name=p.getString("espnow_name","").c_str();p.end();
    }
    const auto ns = mesh::netSettings();
    m.settings.hub_host = ns.hub_host;
    if (ns.hub_port) m.settings.hub_port = ns.hub_port;
    m.settings.lora_ifac = {ns.lora_ifac_name, ns.lora_ifac_pass};
    m.settings.hub_ifac = {ns.hub_ifac_name, ns.hub_ifac_pass};
    m.settings.stamps_enforced = ns.stamps_enforced;
    m.settings.ratchets_enforced = ns.ratchets_enforced;
    if (mesh::running()) {
        const auto& u = mesh::client().config.settings();
        if (!hasDevice&&u.displayName.length()) m.settings.display_name = u.displayName.c_str();
        m.settings.lora_tx_power_dbm = u.loraTxPower;
        m.settings.announce_min = u.announceInterval;
        m.settings.propagation = u.propagation.enabled;
        m.settings.timezone_idx = u.timezoneSet ? u.timezoneIdx : 10;
    }
    data_.setInterval(m.settings.lte_sync_min, millis());
    sync_min_ = m.settings.lte_sync_min;
    audio::setMasterVolume(m.settings.mute_audio?0:m.settings.audio_volume);
    // The shell applies the temporary lighting state before showing its first screen.
    setFrontlight(0);
    keyboardLight(false);
}

void FirmwareBackend::setMasterVolume(uint8_t percent) {
    if (!model_) return;
    percent=bothy::audio::volumeClamp(percent);
    Preferences p;
    if (p.begin(kUiNs,false)) { p.putUChar("audio_vol",percent); p.end(); }
    model_->settings.audio_volume=percent;
    audio::setMasterVolume(model_->settings.mute_audio?0:percent);
}

void FirmwareBackend::saveSettings(const model::Settings& s) {
    audio::setMasterVolume(alarmBook.ring()?std::max<uint8_t>(75,s.audio_volume):s.mute_audio?0:s.audio_volume);
    Preferences p;
    if (p.begin(kUiNs, false)) {
        p.putString("dev_name",s.display_name.c_str());
        p.putString("lxmf_name",s.lxmf_name.c_str());if(!rrc_name_migrate_)p.putString("rrc_name",s.rrc_name.c_str());
        p.putString("bt_name",s.bt_name.c_str());p.putString("espnow_name",s.espnow_name.c_str());
        p.putUChar("language",static_cast<uint8_t>(i18n::valid(static_cast<uint8_t>(s.language))));
        p.putUChar("preview", uint8_t(s.lock_preview));
        p.putBool("banners", s.banners);
        p.putBool("mute_audio",s.mute_audio);
        p.putBool("invert",s.display_inverted);
        p.putUChar("audio_vol",bothy::audio::volumeClamp(s.audio_volume));
        p.putBool("lora_power",s.lora_power);p.putBool("gnss_on",s.gnss_on);
        p.putUShort("autolock", s.auto_lock_s);
        p.putBool("wallpaper", s.custom_wallpaper);
        p.putUChar("wallpaper_id",s.builtin_wallpaper<3?s.builtin_wallpaper:0);
        p.putBool("bt_on",s.bluetooth_on);
        p.putBool("shortcut_badge",s.show_shortcuts);
        p.putUChar("font_pack",s.font_pack<4?s.font_pack:0);
        p.putUChar("font_size",s.font_size<3?s.font_size:1);
        p.putBool("touch_click",s.touch_feedback);p.putBool("key_sound",s.key_sound);
        p.putBool("ntp_on",s.ntp_enabled);
        p.putString("ntp_host",net::validNtpServer(s.ntp_server)?s.ntp_server.c_str():"pool.ntp.org");
        p.putString("sos_contact",net::validEmergencyContact(s.emergency_contact)?s.emergency_contact.c_str():"");
        p.putBool("steps_on",s.step_counter);p.putBool("motion_wake",s.motion_wake);p.putBool("fall_on",s.fall_detection);
        p.putBool("fall_sms",s.fall_sms);p.putBool("fall_lxmf",s.fall_lxmf);
        p.putString("sos_lxmf",motion::validLxmf(s.emergency_lxmf)?s.emergency_lxmf.c_str():"");
        p.putUChar("side_action",s.side_action<=2?s.side_action:0);
        p.putUChar("front", s.frontlight);
        p.putBool("kbdlight", s.kbd_backlight);
        p.putBool("mic", s.mic);
        p.putBool("silence", s.radio_silence);
        p.putUChar("ltedata", uint8_t(s.lte_data));
        p.putUShort("ltesync", s.lte_sync_min);
        for (int i = 0; i < 3; ++i) {
            const char key[4] = {'t', 'k', char('0' + i), 0};
            p.putUChar(key, uint8_t(s.touch_keys[i]));
        }
        p.putBool("wifi", s.wifi_on);
        p.putBool("modem", s.modem_power);
        p.putBool("loratx", s.lora_tx);
        p.putUChar("uplink", uint8_t(s.uplink_priority));
        p.putBool("loraext", s.lora_external_antenna);
        p.end();
    }
    bothyLoraAntenna(s.lora_external_antenna);
    if (p.begin("bothy_wifi", false)) {
        const uint8_t n = uint8_t(std::min<size_t>(s.wifi_networks.size(), 8));
        for (uint8_t i = 0; i < 8; ++i) {
            char ks[4] = {'s', char('0' + i), 0}, kp[4] = {'p', char('0' + i), 0};
            p.putString(ks, i < n ? s.wifi_networks[i].ssid.c_str() : "");
            p.putString(kp, i < n ? s.wifi_networks[i].password.c_str() : "");
            const net::IPv4Config ip=i<n?s.wifi_networks[i].ip:net::IPv4Config{};
            char key[3]={0,char('0'+i),0};
            key[0]='m';p.putBool(key,ip.manual&&ip.valid());
            key[0]='a';p.putString(key,ip.address.c_str());
            key[0]='b';p.putString(key,ip.mask.c_str());
            key[0]='g';p.putString(key,ip.gateway.c_str());
            key[0]='d';p.putString(key,ip.dns.c_str());
            key[0]='e';p.putString(key,ip.dns2.c_str());
        }
        p.putUChar("n", n);
        p.end();
    }
    if(s.mute_audio){bothyGameMusic(0);bothyStopAlertAudio();alert_audio_=false;}
    wifi_nets_dirty_ = true;  // pollData hands the list to WifiLink
    setFrontlight(s.frontlight);
    keyboardLight(lighting_awake_ && s.kbd_backlight);
    mesh::setRadioAvailability(s.lora_power,s.gnss_on);
    mesh::setLoraTxAllowed(s.loraTransmits());
    if(!s.bluetooth_on||s.radio_silence)btSession(false);
    // Hub, access codes, stamps and ratchets (D8, D25): app/Mesh applies them live.
    mesh::NetSettings ns;
    ns.hub_host = s.hub_host;
    ns.hub_port = s.hub_host.empty() ? 0 : s.hub_port;
    ns.lora_ifac_name = s.lora_ifac.network;
    ns.lora_ifac_pass = s.lora_ifac.passphrase;
    ns.hub_ifac_name = s.hub_ifac.network;
    ns.hub_ifac_pass = s.hub_ifac.passphrase;
    ns.stamps_enforced = s.stamps_enforced;
    ns.ratchets_enforced = s.ratchets_enforced;
    if (mesh::running() && ns != mesh::netSettings()) mesh::setNetSettings(ns);
    if (phone::running() && model_ && desiredModem(s) != applied_modem_power_) {
        if (phone::setPower(desiredModem(s))) applied_modem_power_ = desiredModem(s);
        else ui::shell::toast(TR("Modem not changed"), TR("Request queue busy. Try again."));  // kill switch (docs/13 §9)
    }
    if (!mesh::running()) return;
    // Name (announce app data, LXMF display name) and TX power go through the core's settings transaction.
    auto& c = mesh::client();
    auto& u = c.config.settings();
    const String name = s.nameFor(s.lxmf_name).c_str();

    const uint16_t announce = handheld::announce::normalizeMinutes(s.announce_min);
    const bool changed = u.displayName != name || u.loraTxPower != s.lora_tx_power_dbm ||
                         u.announceInterval != announce || u.propagation.enabled != s.propagation ||
                         u.timezoneIdx != s.timezone_idx || !u.timezoneSet;
    if (!changed) return;
    if (s.timezone_idx < TIMEZONE_COUNT) {
        u.timezoneIdx = s.timezone_idx;
        u.timezoneSet = true;
        setenv("TZ", TIMEZONE_TABLE[s.timezone_idx].posixTZ, 1);
        tzset();
    }
    u.displayName = name;
    u.loraTxPower = s.lora_tx_power_dbm;
    u.announceInterval = announce;
    u.propagation.enabled = s.propagation;
    u.propagation.selection = handheld::propagation::Selection::Auto;
    c.applySettings([](const handheld::Result& r) {
        Serial.printf("[cfg] settings applied: outcome %d\n", int(r.outcome));
    });
}

// LXMF contacts use the core saved-node store; phone fields are persisted separately in NVS.
void FirmwareBackend::saveContact(const model::Contact& ct) {
    if (model_) {
        JsonDocument doc; JsonArray entries=doc.to<JsonArray>();
        for (const auto& c : model_->contacts) {
            if (c.phone.empty()) continue;
            JsonObject row=entries.add<JsonObject>();
            row["name"]=c.name; row["phone"]=c.phone; row["lxmf"]=c.lxmf;
        }
        if (entries.size() <= 64 && measureJson(doc) <= 16384) {
            String record; serializeJson(doc, record);
            Preferences p;
            if (p.begin("bothy_phone", false)) {
                if (!p.putString("contacts", record)) ui::shell::toast(TR("Contact not saved"), TR("Storage write failed."));
                p.end();
            } else ui::shell::toast(TR("Contact not saved"), TR("Storage unavailable."));
        } else ui::shell::toast(TR("Contact not saved"), TR("Phone contact storage limit reached."));
    }
    if (!mesh::running() || ct.lxmf.size() != 32) return;
    auto& nodes = mesh::client().nodes;
    const std::string name = ct.name;
    if (nodes.findNodeByHex(ct.lxmf)) {
        nodes.saveNode(ct.lxmf);
        nodes.setContactName(ct.lxmf, name);
    } else {
        nodes.addManualContact(ct.lxmf, name);
    }
}

// Power menu: the core's maintenance barrier (Operation::Restart / PowerOff) quiesces the radio and finishes the
// storage writes, then main.cpp restarts or cuts the battery path. main.cpp also proceeds after 8 s without an answer.
void FirmwareBackend::restart() {
    sshStop();
    updateUsage(millis(),true);
    utilityworker::stop();
    stopAlert(true);
    bothyShutdown(false, !mesh::running());
    if (mesh::running())
        mesh::client().action(handheld::Operation::Restart, "", "", 0, [](const handheld::Result& r) {
            Serial.printf("[pwr] mesh quiesced for restart: outcome %d\n", int(r.outcome));
            bothyShutdown(false, true);
        });
}
void FirmwareBackend::powerOff() {
    sshStop();
    updateUsage(millis(),true);
    utilityworker::stop();
    stopAlert(true);
    // Cutting the battery path does nothing while USB powers the device: say so before stopping anything.
    const int usb=bothyUsbStatus(true);
    if (usb!=0) {
        Serial.println(usb>0?"[pwr] power off refused: USB connected":"[pwr] power off refused: charger unreadable");
        ui::shell::powerOffFailed(usb>0?TR("USB is connected. Unplug it, then power off."):TR("Charger status unavailable. Power off aborted."));
        return;
    }
    bothyShutdown(true, !mesh::running());
    if (mesh::running())
        mesh::client().action(handheld::Operation::PowerOff, "", "", 0, [](const handheld::Result& r) {
            Serial.printf("[pwr] mesh quiesced for power off: outcome %d\n", int(r.outcome));
            bothyShutdown(true, true);
        });
}

// Individual NVS entries avoid rewriting a large blob or wearing flash for
// unrelated settings. NVS validates each entry; defaults survive missing records.
void FirmwareBackend::loadNotifications(){
 Preferences p;if(!p.begin("bothy_alerts",false))return;
 auto& all=notificationProfiles();
 for(unsigned i=0;i<notify::count;++i){char k[8];snprintf(k,sizeof k,"e%u",i);notify::Profile v;
  if(p.getBytesLength(k)==sizeof v&&p.getBytes(k,&v,sizeof v)==sizeof v&&v.valid())all.events[i]=v;}
 for(unsigned i=0;i<notify::maxRooms;++i){char k[8];snprintf(k,sizeof k,"r%u",i);notify::Room v;
  if(p.getBytesLength(k)==sizeof v&&p.getBytes(k,&v,sizeof v)==sizeof v&&!v.hub[32]&&!v.name[64]&&v.profile.valid()&&notify::validRoomKey(v.hub,v.name))all.rooms[i]=v;}
}
bool FirmwareBackend::saveNotifications(const notify::Profiles& all){
 if(!all.valid())return false;
 Preferences p;if(!p.begin("bothy_alerts",false))return false;
 for(unsigned i=0;i<notify::count;++i){
  char k[8];snprintf(k,sizeof k,"e%u",i);
  notify::Profile old=notify::defaults(i);
  if(p.getBytesLength(k)==sizeof old)p.getBytes(k,&old,sizeof old);
  if(std::memcmp(&old,&all.events[i],sizeof old)&&p.putBytes(k,&all.events[i],sizeof old)!=sizeof old)return false;
 }
 for(unsigned i=0;i<notify::maxRooms;++i){
  char k[8];snprintf(k,sizeof k,"r%u",i);notify::Room old{};
  if(p.getBytesLength(k)==sizeof old)p.getBytes(k,&old,sizeof old);
  if(std::memcmp(&old,&all.rooms[i],sizeof old)){
    if(!all.rooms[i].hub[0]){if(p.isKey(k)&&!p.remove(k))return false;}
    else if(p.putBytes(k,&all.rooms[i],sizeof old)!=sizeof old)return false;
  }
 }return true;
}
std::vector<std::string> FirmwareBackend::ringtoneFiles(){
 std::vector<std::string> files;SharedSPILock lock(pdMS_TO_TICKS(100));
 if(!lock.locked()||SD.cardType()==CARD_NONE)return files;
 File dir=SD.open("/bothy/ringtones");if(!dir||!dir.isDirectory())return files;
 for(unsigned inspected=0;inspected<64&&files.size()<20;++inspected){
  File f=dir.openNextFile();if(!f)break;
  std::string name=f.name();auto slash=name.find_last_of('/');if(slash!=std::string::npos)name.erase(0,slash+1);
  if(!f.isDirectory()&&notify::wavName(name.c_str())&&f.size()<=16*1024*1024){
    notify::Wav info;
    if(notify::wavHeader(uint32_t(f.size()),[&](uint32_t at,uint8_t* b,size_t n){return f.seek(at)&&f.read(b,n)==n;},info))files.push_back(name);
  }
  f.close();
 }dir.close();std::sort(files.begin(),files.end());return files;
}
void FirmwareBackend::loadAlarms(){
 Preferences p;alarm::Book saved;
 if(p.begin("bothy_alarm",false)&&p.getBytesLength("book")==sizeof(saved)&&p.getBytes("book",&saved,sizeof saved)==sizeof(saved)&&saved.valid())alarmBook=saved;
}
bool FirmwareBackend::persistAlarms(const alarm::Book& b){
 Preferences p;return b.valid()&&p.begin("bothy_alarm",false)&&p.putBytes("book",&b,sizeof b)==sizeof b;
}
void FirmwareBackend::alarmAudio(bool ring){
 if(!model_)return;
 const auto now=millis();
 if(!ring){
  if(!alarm_owns_)return;
  alarm_owns_=false;
  if(utilityworker::alarmPlaying())utilityworker::stop();
  bothyStopAlertAudio();bothyAlertVibration(false);pm::hold(pm::Hold::Alert,false);
  audio::setMasterVolume(model_->settings.mute_audio?0:model_->settings.audio_volume);
  return;
 }
 if(!alarm_owns_){
  stopAlert(true);ringing_=false;utilityStop();sshStop();bothyGameMusic(0);bothyGameTone(0);
  if(model_->memo.phase!=model::MemoState::Phase::Idle)stopMemo(false);
  alarm_owns_=true;alarm_file_=false;alarm_fallback_=false;alarm_retry_=now;alarm_vib_at_=now;alarm_haptic_=false;
  audio::setMasterVolume(std::max<uint8_t>(75,model_->settings.audio_volume));
  pm::hold(pm::Hold::Alert,true);
  Serial.println("[alarm] due; preempting local audio");
 }
 const auto& a=alarmBook.entries[alarmBook.active];
 // The modem speaker and codec share a physical switch. Never terminate a
 // call or change that route while the modem owns it. Haptics continue.
 const bool call=model_->call.state!=model::CallState::Idle&&model_->call.state!=model::CallState::Incoming;
 const bool vib=(now-alarm_vib_at_)%1800<300;
 if(vib!=alarm_haptic_){alarm_haptic_=vib;bothyAlertVibration(vib);}
 if(call){if(utilityworker::alarmPlaying())utilityworker::stop();if(bothyAlertAudioPlaying())bothyStopAlertAudio();alarm_file_=false;return;}
 if(utilityworker::alarmPlaying()&&now-utilityworker::lastAudioProgress()>5000){alarm_fallback_=true;utilityworker::stop();}
 if(utilityworker::status()==1||bothyAlertAudioPlaying())return;
 if(alarm_file_){if(utilityworker::status()!=2||utilityworker::lastAudioProgress()==alarm_file_started_)alarm_fallback_=true;alarm_file_=false;}
 if(int32_t(now-alarm_retry_)<0)return;
 alarm_retry_=now+250;
 if(a.path[0]&&!alarm_fallback_){
  alarm_file_=utilityworker::start(utilityworker::Mode::AlarmPlay,a.path);
  if(alarm_file_){alarm_file_started_=utilityworker::lastAudioProgress();return;}
  alarm_fallback_=true;
 }
 notify::Profile p;p.mode=1;p.source=notify::Source::Composer;
 std::strncpy(p.tune,alarm::tone(a.tone),sizeof p.tune-1);
 bothyAlertAudio(p); // Completion or codec failure is retried for as long as the alarm is active.
}
bool FirmwareBackend::alertActive() const {return alarm_owns_||alert_active_||bothyAlertAudioPlaying();}
void FirmwareBackend::stopAlert(bool silenceRing){
 if(alarm_owns_)return;
 if(silenceRing&&ringing_)ring_silenced_=true;
 bothyStopAlertAudio();bothyAlertVibration(false);pm::hold(pm::Hold::Alert,false);
 alert_active_=alert_audio_=alert_vibration_=false;
}
bool FirmwareBackend::silenceAlert(){
 if(alarm_owns_)return false;
 bool was=alertActive()||(ringing_&&!ring_silenced_);
 if(was)stopAlert(true);return was;
}
void FirmwareBackend::startAlert(const notify::Profile& p,ui::Alert kind,bool repeat){
 if(alarmBook.ring())return;
 if(kind==ui::Alert::IncomingCall)utilityworker::stop();else if(p.mode&1)utilityworker::stopAudio();
 if(!model_||!p.valid())return;
 stopAlert(false);active_profile_=p;active_alert_=kind;
 alert_since_=vib_at_=millis();vib_index_=0;
 notify::Melody m;
 const char* tune=p.source==notify::Source::Composer?p.tune:notify::builtin(p.preset);
 notify::melody(tune,m);
 alert_duration_=p.source==notify::Source::Wav?8000:m.total;
 alert_audio_=(p.mode&1)&&!model_->settings.mute_audio&&model_->memo.phase==model::MemoState::Phase::Idle&&
  (model_->call.state==model::CallState::Idle||model_->call.state==model::CallState::Incoming);
 if(alert_audio_)alert_audio_=bothyAlertAudio(p);else alert_duration_=0;
 vibration_={};
 alert_vibration_=(p.mode&2)&&notify::vibration(p.pattern[0]?p.pattern:notify::buzz(p.vibe),vibration_);
 if(alert_vibration_){bothyAlertVibration(true);pm::hold(pm::Hold::Alert,true);alert_duration_=std::max<uint32_t>(alert_duration_,vibration_.total);}
 alert_active_=alert_audio_||alert_vibration_;
 if(repeat){ringing_=true;ring_silenced_=false;ring_started_=alert_since_;}
}
void FirmwareBackend::pollAlert(uint32_t now){
 if(alarmBook.ring())return;
 if(alert_vibration_){
  uint32_t elapsed=now-alert_since_;
  unsigned idx=0;uint32_t t=0;for(;idx<vibration_.size;++idx){t+=vibration_.ms[idx];if(elapsed<t)break;}
  if(idx>=vibration_.size){bothyAlertVibration(false);alert_vibration_=false;pm::hold(pm::Hold::Alert,false);}
  else if(idx!=vib_index_){vib_index_=idx;bothyAlertVibration((idx%2)==0);}
 }
 if(alert_audio_&&(!bothyAlertAudioPlaying()||now-alert_since_>=9000)){bothyStopAlertAudio();alert_audio_=false;}
 alert_active_=alert_audio_||alert_vibration_;
 if(ringing_&&!ring_silenced_&&!alert_active_&&model_&&model_->call.state==model::CallState::Incoming&&now-ring_started_>=2500){
    startAlert(notificationProfiles().get(ui::Alert::IncomingCall),ui::Alert::IncomingCall,false);ring_started_=now;
 }
}
void FirmwareBackend::alert(ui::Alert a){
 if(!model_)return;
 if(a==ui::Alert::IncomingCall){if(!ringing_)startAlert(notificationProfiles().get(a),a,true);return;}
 if(ringing_&&a!=ui::Alert::PublicWarning)return;
 if(alert_active_&&active_alert_==ui::Alert::PublicWarning&&a!=ui::Alert::PublicWarning)return;
 startAlert(notificationProfiles().get(a),a);
}
void FirmwareBackend::alertRoom(const std::string& hub,const std::string& room){
 if(ringing_||(alert_active_&&active_alert_==ui::Alert::PublicWarning))return;
 startAlert(notificationProfiles().get(ui::Alert::Rrc,hub,room),ui::Alert::Rrc);
}
void FirmwareBackend::previewAlert(const notify::Profile& p,ui::Alert a){
 if(model_&&model_->call.state==model::CallState::Idle)startAlert(p,a);
}
// Front light PWM on GPIO41 (BoardConfig.h EPD_FRONTLIGHT_PWM). Levels 0..3 from Settings > Display; the duty
// values are a first guess, tuned in M0 (docs/09 Q9: PWM ranges).
void FirmwareBackend::setLightingAwake(bool awake) {
    lighting_awake_=awake;
    setFrontlight(awake && model_ ? model_->settings.frontlight : 0);
    keyboardLight(awake && model_ && model_->settings.kbd_backlight);
}

void FirmwareBackend::setFrontlight(uint8_t level) {
    if (!lighting_awake_) level=0;
    static bool attached = false;
    level &= 3;
    if (level) {
        frontLightLevel = level;
        lightHold();
    }
    if (!attached) {
        ledcAttach(EPD_FRONTLIGHT_PWM, 5000, 8);
        attached = true;
    }
    static const uint8_t kDuty[4] = {0, 40, 120, 255};
    ledcWrite(EPD_FRONTLIGHT_PWM, kDuty[level]);
    if (!level) {
        frontLightLevel = 0;
        lightHold();
    }
}

// Utility storage: stream bookmarks use the mounted LittleFS data partition
// (not NVS's 20 KiB config partition) and two alternate checksummed slots.
// This application owns these fixed paths exclusively; the ESP LittleFS VFS
// serializes file operations internally. No mount, format or mesh paths here.
namespace {
using utility::FavoriteRecord;
constexpr const char* flashFavs[]={"/littlefs/.app-stream-0","/littlefs/.app-stream-1"};
constexpr const char* sdFavs[]={"/bothy/.app-stream-0","/bothy/.app-stream-1"};
FavoriteRecord flashFavorite(unsigned slot){
 auto* f=std::fopen(flashFavs[slot],"rb");if(!f)return {};
 std::string b(utility::favoriteMax+17,'\0');auto n=std::fread(b.data(),1,b.size(),f);
 bool ok=!std::ferror(f)&&std::feof(f);std::fclose(f);if(!ok)return {};
 b.resize(n);return utility::favoriteDecode(b);
}
FavoriteRecord sdFavorite(unsigned slot){
 SharedSPILock lock(pdMS_TO_TICKS(350));if(!lock.locked()||SD.cardType()==CARD_NONE)return {};
 auto f=SD.open(sdFavs[slot],FILE_READ);if(!f||f.isDirectory()||f.size()>utility::favoriteMax+16)return {};
 std::string b(f.size(),'\0');if(f.read(reinterpret_cast<uint8_t*>(b.data()),b.size())!=b.size())return {};
 return utility::favoriteDecode(b);
}
bool writeFlashFavorite(unsigned slot,const std::string& b){
 auto* f=std::fopen(flashFavs[slot],"wb");if(!f)return false;
 bool ok=std::fwrite(b.data(),1,b.size(),f)==b.size()&&std::fflush(f)==0&&fsync(fileno(f))==0;
 return std::fclose(f)==0&&ok;
}
bool writeSdFavorite(unsigned slot,const std::string& b){
 SharedSPILock lock(pdMS_TO_TICKS(350));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;
 if(!SD.exists("/bothy")&&!SD.mkdir("/bothy"))return false;
 // FILE_WRITE is "w" in Arduino FS, not FILE_APPEND.
 auto f=SD.open(sdFavs[slot],FILE_WRITE);if(!f)return false;
 bool ok=f.write(reinterpret_cast<const uint8_t*>(b.data()),b.size())==b.size();f.flush();f.close();return ok;
}
struct FavoriteCopies {
 FavoriteRecord flash[2]={flashFavorite(0),flashFavorite(1)};
 FavoriteRecord sd[2]={sdFavorite(0),sdFavorite(1)};
 FavoriteRecord newest;
 bool onSd=false;
 FavoriteCopies(){
  for(auto& q:flash)if(q.valid&&(!newest.valid||q.revision>newest.revision))newest=q;
  for(auto& q:sd)if(q.valid&&(!newest.valid||q.revision>newest.revision)){newest=q;onSd=true;}
 }
};
uint64_t favoriteKnownRevision(){Preferences p;return p.begin("bothy_apps",true)?p.getULong64("stream_rev",0):0;}
void rememberFavoriteRevision(uint64_t revision){Preferences p;if(!p.begin("bothy_apps",false)||p.putULong64("stream_rev",revision)!=sizeof(uint64_t))Serial.println("[apps] favorite revision hint not saved");}
}
std::string FirmwareBackend::utilityLoad(const std::string& k){
 if(k=="stream"){
  FavoriteCopies copies;
  utility_location_=copies.onSd?utility::SaveLocation::Sd:utility::SaveLocation::Flash;
  if(favoriteKnownRevision()>copies.newest.revision){utility_location_=utility::SaveLocation::Missing;return {};}
  if(copies.newest.valid)return copies.newest.data;
 }
 Preferences p;if(k.empty()||k.size()>15||!p.begin("bothy_apps",true))return {};
 std::string legacy=p.getString(k.c_str(),"").c_str();
 return k=="stream"&&!utility::validFavorites(legacy)?std::string():legacy;
}
bool FirmwareBackend::utilitySave(const std::string& k,const std::string& v){
 if(k=="stream"){
  using utility::SaveLocation;
  if(!utility::validFavorites(v)){utility_location_=SaveLocation::Invalid;return false;}
  if(bothyMemoForeground()||utilityworker::status()==1){utility_location_=SaveLocation::Busy;return false;}
  struct QuietLease{
   bool held=handheld::storage::CaptureQuiet::enter();
   ~QuietLease(){if(held)handheld::storage::CaptureQuiet::leave();}
  } lease;
  if(!lease.held){utility_location_=SaveLocation::Busy;return false;}
  FavoriteCopies copies;
  if(favoriteKnownRevision()>copies.newest.revision){utility_location_=SaveLocation::Missing;return false;}
  const uint64_t revision=copies.newest.revision+1;
  auto bytes=utility::favoriteEncode(revision,v);if(bytes.empty()){utility_location_=SaveLocation::Invalid;return false;}
  // Write the older/absent slot, never the only newest valid copy.
  unsigned slot=!copies.flash[0].valid?0:!copies.flash[1].valid?1:copies.flash[0].revision<=copies.flash[1].revision?0:1;
  if(writeFlashFavorite(slot,bytes)){
   auto q=flashFavorite(slot);if(q.valid&&q.revision==revision&&q.data==v){rememberFavoriteRevision(revision);utility_location_=SaveLocation::Flash;return true;}
  }
  slot=!copies.sd[0].valid?0:!copies.sd[1].valid?1:copies.sd[0].revision<=copies.sd[1].revision?0:1;
  if(writeSdFavorite(slot,bytes)){
   auto q=sdFavorite(slot);if(q.valid&&q.revision==revision&&q.data==v){rememberFavoriteRevision(revision);utility_location_=SaveLocation::Sd;return true;}
  }
  {SharedSPILock lock(pdMS_TO_TICKS(350));
   if(!lock.locked())utility_location_=SaveLocation::Busy;
   else if(SD.cardType()==CARD_NONE)utility_location_=SaveLocation::NoSd;
   else if(SD.totalBytes()<=SD.usedBytes()+bytes.size())utility_location_=SaveLocation::SdFull;
   else utility_location_=SaveLocation::NoStorage;
  }return false;
 }
 if(k.empty()||k.size()>15||v.size()>3900||v.find('\0')!=std::string::npos)return false;
 Preferences p;if(!p.begin("bothy_apps",false))return false;
 if(v.empty()){if(p.isKey(k.c_str()))return p.remove(k.c_str());return true;}
 return p.putString(k.c_str(),v.c_str())==v.size();
}
utility::SaveLocation FirmwareBackend::utilitySaveLocation(){return utility_location_;}
bool FirmwareBackend::userList(const std::string& path,unsigned offset,std::vector<utility::Entry>& out){
 out.clear();if(!utility::userPath(path))return false;
 SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;
 auto dir=SD.open(path.c_str());if(!dir||!dir.isDirectory())return false;
 unsigned seen=0;while(auto f=dir.openNextFile()){
   std::string n=f.name();if(auto i=n.rfind('/');i!=std::string::npos)n=n.substr(i+1);
   std::string full=(path=="/"?"":path)+"/"+n;
   if(utility::userPath(full)&&seen++>=offset){out.push_back({n,uint32_t(f.size()),f.isDirectory()});if(out.size()==24)break;}
 }return true;
}
bool FirmwareBackend::userRead(const std::string& path,uint32_t off,unsigned n,std::string& out){
 out.clear();if(!utility::userPath(path)||n>8192)return false;
 SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;
 auto f=SD.open(path.c_str(),FILE_READ);if(!f||f.isDirectory()||off>f.size()||!f.seek(off))return false;
 n=std::min<unsigned>(n,f.size()-off);out.resize(n);if(n&&f.read(reinterpret_cast<uint8_t*>(&out[0]),n)!=n){out.clear();return false;}return true;
}
bool FirmwareBackend::userWrite(const std::string& path,const std::string& data){
 if(!utility::userPath(path)||path=="/"||data.size()>8192)return false;
 SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE||SD.exists(path.c_str()))return false;
 auto f=SD.open(path.c_str(),FILE_WRITE);if(!f)return false;bool ok=f.write(reinterpret_cast<const uint8_t*>(data.data()),data.size())==data.size();f.close();if(!ok)SD.remove(path.c_str());return ok;
}
bool FirmwareBackend::userMkdir(const std::string& path){if(!utility::userPath(path)||path=="/")return false;SharedSPILock lock(pdMS_TO_TICKS(100));return lock.locked()&&SD.cardType()!=CARD_NONE&&SD.mkdir(path.c_str());}
bool FirmwareBackend::userCopy(const std::string& a,const std::string& b){return utilityworker::start(utilityworker::Mode::Copy,a,b);}
bool FirmwareBackend::userMove(const std::string& a,const std::string& b){if(!utility::userPath(a)||!utility::userPath(b)||a=="/"||b=="/")return false;SharedSPILock lock(pdMS_TO_TICKS(100));return lock.locked()&&SD.cardType()!=CARD_NONE&&!SD.exists(b.c_str())&&SD.rename(a.c_str(),b.c_str());}
bool FirmwareBackend::userDelete(const std::string& path){if(!utility::userPath(path)||path=="/")return false;SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;auto f=SD.open(path.c_str());if(!f)return false;bool dir=f.isDirectory();f.close();return dir?SD.rmdir(path.c_str()):SD.remove(path.c_str());}

void FirmwareBackend::navigation(bool on){mesh::navigationLocation(on&&model_&&model_->settings.gnss_on);}
bothy::motion::Fix FirmwareBackend::navigationFix(){return mesh::navigationFix();}
utility::Error FirmwareBackend::voiceAvailability(){
 using utility::Error;
 if(!model_||!model_->settings.mic)return Error::MicrophoneOff;
 SharedSPILock lock(pdMS_TO_TICKS(350));if(!lock.locked())return Error::Busy;
 if(SD.cardType()==CARD_NONE)return Error::NoSd;
 // Query free clusters before enabling the microphone. At least one second
 // of PCM plus container overhead must fit; the writer still checks every write.
 if(SD.totalBytes()<=SD.usedBytes()+16384)return Error::SdFull;
 return Error::None;
}
namespace {
bool utilityNetworkAllowed(const model::Settings& set){
 return !set.radio_silence&&((set.wifiOn()&&set.uplink_priority!=model::UplinkPriority::LteOnly)||
  (set.modemOn()&&set.lteData()!=model::LteData::Off&&set.uplink_priority!=model::UplinkPriority::WifiOnly));
}
}
bool FirmwareBackend::utilityJob(unsigned mode,const std::string& target){
 using utility::Error;
 utility_error_=Error::None;
 if(!model_||mode>3){utility_error_=Error::Invalid;return false;}
 if(model_->call.state!=model::CallState::Idle||bothyMemoForeground()||alertActive()||utilityworker::status()==1||!utility_pending_.empty()){utility_error_=Error::AudioBusy;return false;}
 if(mode==2&&(utility_error_=voiceAvailability())!=Error::None)return false;
 if((mode==0||mode==1)&&model_->settings.mute_audio){utility_error_=Error::AudioUnavailable;return false;}
 bothyGameMusic(0);bothyGameTone(0);
 if(mode==1||mode==3){
  if(!utility::validFavoriteUrl(target)){utility_error_=Error::Invalid;return false;}
  if(!utilityNetworkAllowed(model_->settings)){utility_error_=Error::NetworkDisabled;return false;}
  if(mode==1)utilityworker::resetStream();utility_pending_=target;utility_mode_=mode;utility_requested_=millis();utility_route_=model::Uplink::None;
  // Start only in pollData, after the actual route and DNS are configured.
  return true;
 }
 const bool ok=utilityworker::start(static_cast<utilityworker::Mode>(mode),target);
 if(!ok){utility_error_=utilityworker::error();if(utility_error_==Error::None)utility_error_=Error::Busy;}
 return ok;
}
bool FirmwareBackend::sshStart(ssh::Config& cfg){
 if(!model_||!utilityNetworkAllowed(model_->settings)||alarmBook.ring()||model_->call.state!=model::CallState::Idle||ssh_waiting_||sshworker::active()||!cfg.valid())return false;
 ssh_pending_=cfg;cfg.wipe();ssh_waiting_=true;ssh_pending_result_=ssh::Phase::Idle;ssh_requested_=millis();return true;
}
void FirmwareBackend::sshStop(){if(ssh_waiting_)ssh_pending_result_=ssh::Phase::Closed;ssh_waiting_=false;ssh_pending_.wipe();sshworker::stop();}
bool FirmwareBackend::sshSend(const std::string& text){return !alarmBook.ring()&&sshworker::send(text);}
ssh::Snapshot FirmwareBackend::sshSnapshot(){if(ssh_waiting_)return {ssh::Phase::Waiting,{},{}};if(ssh_pending_result_!=ssh::Phase::Idle)return {ssh_pending_result_,{},{}};return sshworker::snapshot();}
void FirmwareBackend::pollUtilityNetwork(model::Uplink route,uint32_t now){
 if(sshworker::active()&&(ssh_route_!=route||!model_||!utilityNetworkAllowed(model_->settings)||model_->call.state!=model::CallState::Idle||alarmBook.ring()))sshStop();
 if(ssh_waiting_){
  if(!model_||!utilityNetworkAllowed(model_->settings)||model_->call.state!=model::CallState::Idle||alarmBook.ring()||now-ssh_requested_>=90000){sshStop();ssh_pending_result_=ssh::Phase::Network;}
  else if(route!=model::Uplink::None){
   auto* nif=route==model::Uplink::Wifi?reinterpret_cast<esp_netif_t*>(wifi::netif()):reinterpret_cast<esp_netif_t*>(datalink::pppNetif());char ifname[8]{};
   if(nif&&esp_netif_get_default_netif()==nif&&esp_netif_get_netif_impl_name(nif,ifname)==ESP_OK){
    if(sshworker::start(ssh_pending_,ifname))ssh_route_=route;else ssh_pending_result_=ssh::Phase::Memory;
    ssh_pending_.wipe();ssh_waiting_=false;
   }
  }
 }
 using utility::Error;
 if(!model_||!utilityNetworkAllowed(model_->settings)||model_->call.state!=model::CallState::Idle){
  if(!utility_pending_.empty()){utility_pending_.clear();utility_error_=Error::NetworkDisabled;}
  utilityworker::stopNetwork();return;
 }
 if(utilityworker::networkActive()&&utility_route_!=route){
  // Existing TCP sockets are bound to their original uplink. Do not silently
  // send bytes via a disabled interface or replay a request on another link.
  utilityworker::stopNetwork();utility_error_=Error::NetworkTimeout;
 }
 if(utility_pending_.empty())return;
 if(now-utility_requested_>=90000){utility_pending_.clear();utility_error_=Error::NetworkTimeout;return;}
 if(route==model::Uplink::None)return;
 auto* nif=route==model::Uplink::Wifi?reinterpret_cast<esp_netif_t*>(wifi::netif()):reinterpret_cast<esp_netif_t*>(datalink::pppNetif());
 char ifname[8]{};
 if(!nif||esp_netif_get_default_netif()!=nif||esp_netif_get_netif_impl_name(nif,ifname)!=ESP_OK)return;
 bool ok=utilityworker::start(static_cast<utilityworker::Mode>(utility_mode_),utility_pending_,ifname);
 utility_pending_.clear();
 if(ok)utility_route_=route;else {utility_error_=utilityworker::error();if(utility_error_==Error::None)utility_error_=Error::Busy;}
}
void FirmwareBackend::utilityStop(){utility_pending_.clear();utility_error_=utility::Error::None;utilityworker::stopNormal();}
int FirmwareBackend::utilityStatus(){if(alarmBook.ring())return 0;if(!utility_pending_.empty())return 1;if(utilityworker::status()==1)return 1;if(utility_error_!=utility::Error::None)return -1;return utilityworker::status();}
utility::Error FirmwareBackend::utilityError(){return utility_error_==utility::Error::None?utilityworker::error():utility_error_;}
bool FirmwareBackend::utilityWaitingNetwork(){return !utility_pending_.empty();}
utility::StreamInfo FirmwareBackend::streamInfo(){return utilityworker::streamInfo();}
bool FirmwareBackend::saveUsage(){
 Preferences p;if(!p.begin("bothy_traffic",false)||p.putBytes("usage",&usage_,sizeof usage_)!=sizeof usage_){Serial.println("[lte] usage checkpoint failed");return false;}usageDirty_=false;return true;
}
void FirmwareBackend::updateUsage(uint32_t ms,bool force){
 uint32_t key=0;auto epoch=std::time_t(now());std::tm local{};
 if(epoch>=1700000000&&localtime_r(&epoch,&local))key=uint32_t(local.tm_year+1900)*100+local.tm_mon+1;
 if(usage_.update(datalink::takeTraffic(),key))usageDirty_=true;
 if(usageDirty_&&(force||ms-usageSavedAt_>=60000)){usageSavedAt_=ms;saveUsage();}
}
utility::DataUsage FirmwareBackend::mobileTraffic(){updateUsage(millis());return usage_;}
bool FirmwareBackend::resetMobileTrafficTrip(){
 updateUsage(millis());auto prior=usage_.trip;usage_.trip={};usageDirty_=true;
 if(!saveUsage()){usage_.trip=prior;return false;}usageSavedAt_=millis();return true;
}
std::string FirmwareBackend::utilityResult(){return utilityworker::result();}
bool FirmwareBackend::userArchive(const std::string& path,std::vector<utility::ZipEntry>& out){
 if(!utility::userPath(path))return false;SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;auto f=SD.open(path.c_str(),FILE_READ);
 if(!f||f.isDirectory())return false;return utility::zipList(f.size(),[&](uint32_t off,uint8_t* b,size_t n){return f.seek(off)&&f.read(b,n)==n;},out);
}
bool FirmwareBackend::userArchiveRead(const std::string& path,const std::string& member,std::string& out){
 out.clear();if(!utility::userPath(path))return false;SharedSPILock lock(pdMS_TO_TICKS(100));if(!lock.locked()||SD.cardType()==CARD_NONE)return false;auto f=SD.open(path.c_str(),FILE_READ);if(!f||f.isDirectory())return false;
 auto read=[&](uint32_t off,uint8_t* b,size_t n){return f.seek(off)&&(!n||f.read(b,n)==n);};
 std::vector<utility::ZipEntry> entries;if(!utility::zipList(f.size(),read,entries))return false;
 auto it=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return e.name==member;});if(it==entries.end()||std::count_if(entries.begin(),entries.end(),[&](const auto& e){return e.name==member;})!=1)return false;
 std::vector<uint8_t> compressed;if(!utility::zipData(f.size(),read,*it,compressed))return false;
 out.resize(it->size);if(it->method==0){if(it->size!=it->packed)return false;if(it->size)std::memcpy(&out[0],compressed.data(),it->size);}
 else {
   // tinfl_decompress_mem_to_mem puts a large decompressor on the caller's
   // stack; the Arduino UI task has only 8 KiB. Allocate its state on heap.
   if(!it->size||compressed.empty()){out.clear();return false;}
   std::unique_ptr<tinfl_decompressor> decoder(new(std::nothrow) tinfl_decompressor);
   if(!decoder){out.clear();return false;}
   tinfl_init(decoder.get());size_t input=compressed.size(),output=out.size();
   auto* bytes=reinterpret_cast<uint8_t*>(&out[0]);
   auto result=tinfl_decompress(decoder.get(),compressed.data(),&input,bytes,bytes,&output,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
   if(result!=TINFL_STATUS_DONE||output!=out.size()||input!=compressed.size()){out.clear();return false;}
 }
 if(esp_rom_crc32_le(0,reinterpret_cast<const uint8_t*>(out.data()),out.size())!=it->crc){out.clear();return false;}return true;
}
}  // namespace bothy::fw
