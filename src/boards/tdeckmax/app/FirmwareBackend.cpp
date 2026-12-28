#include "app/FirmwareBackend.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_netif.h>
#include <driver/usb_serial_jtag.h>
#include <esp_timer.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Shell.h"
#include "Text.h"
#include "app/DataLink.h"
#include "app/WifiLink.h"
#include "app/Mesh.h"
#include "app/PowerLog.h"
#include "app/PowerManager.h"
#include "app/Telephony.h"
#include "app/ToolsLog.h"
#include "config/AnnounceInterval.h"
#include "config/BoardConfig.h"
#include "hal/ClockConfidence.h"
#include "hal/NetworkTime.h"
#include "hal/FuelGauge.h"
#include "hal/Haptics.h"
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
bothy::fw::ShutdownRequest& bothyShutdown();  // main.cpp: carried out once ready and the panel is idle
void bothyMicAllow(bool on);               // audio/AudioDevice.cpp: the capture gate
bool bothyOnUsb();                         // main.cpp: VBUS present (charger REG0B)
void usbBusAttach(bool attach);            // main.cpp: on or off the USB bus
uint32_t bothyEpdRefreshes();              // main.cpp: e-paper refreshes since boot (power log, D38)
uint16_t bothyRails();                     // main.cpp: XL9555 output word, every rail (power log, D38)
bool bothyBenchSleep();                    // main.cpp: a bench run asked for light sleep with USB connected

// D24: cellular voice calls and SMS are frozen behind this flag (off).
#ifndef BOTHY_CELLULAR
#define BOTHY_CELLULAR 0
#endif
// D39 (2026-12-10): the 112 call that D24 kept is off for now, behind its own flag. With 0 the UI has no 112
// entry and dial() refuses the number; the modem core's emergency path (src/modem, host-tested) is untouched.
#ifndef BOTHY_EMERGENCY_CALL
#define BOTHY_EMERGENCY_CALL 0
#endif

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
    if (announce_done_) {
        announce_done_ = false;
        out.push_back({ui::Change::Mesh});
    }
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
            a.heard = wall && n.lastSeen ? wall - int64_t((now - n.lastSeen) / 1000) : 0;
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
    for (size_t i = 0; i < w.count(); ++i) {
        const auto* row = w.row(i);
        if (!row) continue;
        const std::string hex = peerHex(row->peer);
        auto& conv = lxmfConversation(hex, nameFor(hex));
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

    // A new incoming message: the shell notifies for the most recent conversation whose last message came in.
    const uint32_t incoming = c.status().incomingRevision;
    if (incoming_revision_ != UINT32_MAX && incoming != incoming_revision_ && w.count()) {
        const auto* row = w.row(0);
        if (row && (row->flags & handheld::storage::ConversationView::LastIncoming)) {
            auto& conv = lxmfConversation(peerHex(row->peer), "");
            out.push_back({ui::Change::Message, conv.id, conv.messages.empty() ? 0 : conv.messages.back().id, true});
        }
    }
    incoming_revision_ = incoming;
}

void FirmwareBackend::pollHistory(std::vector<ui::Change>& out) {
    if (!open_conv_ || rrc_.roomOpen()) return;  // the window holds an RRC room's lines (RrcBridge)
    auto& h = mesh::client().historyWindow();
    if (!h.visible() && h.state() == handheld::history::HistoryWindow::State::Exhausted) {
        if (auto* c = find(open_conv_); c && c->loading) {  // it will not come: do not say "Loading" for ever
            c->loading = false;
            out.push_back({ui::Change::Message, c->id, 0, false});
        }
    }
    if (!h.visible()) return;
    model::Conversation* conv = find(open_conv_);
    if (!conv) return;
    if (h.revision() == history_revision_) {
        // The states of the messages on screen are published apart from the lines (HistoryWindow::finishStatuses). Without
        // this a message stayed "queued" in the open thread after it had been sent or delivered (2026-12-28).
        if (h.statusRevision() == history_status_) return;
        history_status_ = h.statusRevision();
        bool changed = false;
        for (size_t i = 0; i < h.spanCount() && !changed; ++i) {
            const auto* sp = h.span(i);
            if (!sp || sp->incoming()) continue;
            for (const auto& msg : conv->messages)
                if (msg.id == sp->counter * 2) changed = msg.state != delivery(sp->status);
        }
        if (!changed) return;  // nothing to draw: the panel stays as it is
    }
    history_revision_ = h.revision();
    history_status_ = h.statusRevision();
    conv->messages.clear();
    conv->loading = false;
    conv->older = h.canOlder();
    conv->newer = h.canNewer();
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
        // The record says whether a propagation node was involved, not which interface carried it.
        if (msg.outgoing && handheld::messaging::relayStatus(sp->status)) msg.via = model::Via::Propagation;
        msg.audio_played = msg.audio_ms && !msg.outgoing && wasPlayed(conv->address, sp->counter);
        // "Send again" needs the exact text: not one that is cut to a window, has a title or needed cleaning.
        using Span = handheld::history::HistoryWindow::Span;
        msg.retryable = msg.state == model::Delivery::Failed && !sp->hasAudio() && !sp->unavailable() && t &&
                        !sp->titleLength && !sp->sourceOffset && !sp->more() && !(sp->flags & Span::Escaped) &&
                        msg.text.size() == sp->textLength;
        conv->messages.push_back(std::move(msg));
    }
    unsent_.merge(conv->id, conv->messages, !conv->newer);  // what the store does not show (yet)
    h.acknowledgePublication(history_revision_);
    out.push_back({ui::Change::Message, conv->id, conv->messages.empty() ? 0 : conv->messages.back().id, false});
}

// The answers to Send. Accepted: the record comes with the next publication of the history window.
void FirmwareBackend::pollSends(std::vector<ui::Change>& out) {
    if (sends_done_.empty()) return;
    const auto done = std::move(sends_done_);
    sends_done_.clear();
    for (const auto& d : done) {
        if (d.ok) {
            unsent_.accepted(d.id, d.counter);
            history_revision_ = UINT32_MAX;  // the record may be in the window already
            continue;
        }
        uint32_t id = 0;
        const model::Message* msg = unsent_.refused(d.id, &id);
        if (!msg) continue;
        if (model::Conversation* conv = find(id)) {
            auto it = std::find_if(conv->messages.begin(), conv->messages.end(),
                                   [&](const model::Message& m) { return m.id == d.id; });
            if (it != conv->messages.end()) *it = *msg;
            else if (!conv->newer) conv->messages.push_back(*msg);
            out.push_back({ui::Change::Message, conv->id, d.id, false});
        }
        ui::shell::toast(LV_SYMBOL_WARNING " Message not sent", "Tap it in the conversation to try again");
    }
    unsent_.forgetStored(rrc_.roomOpen() ? 0 : open_conv_);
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
                if (s != m.status.modem) {
                    m.status.modem = s;
                    if (s != model::ModemState::Idle) m.status.signal_bars = -1;
                    out.push_back({ui::Change::Status});
                }
                break;
            }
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
                }
                break;
            case T::SmsReceived: {
                if (!m.features.cellular) break;  // D24: stored on SD by the modem task (D14), not shown
                auto& c = smsConversation(e.number);
                model::Message msg;
                msg.id = 0x80000000u | next_msg_id_++;
                msg.text = e.text.empty() ? std::string("(message could not be decoded)") : e.text;
                if (e.flag) msg.text += " [incomplete]";
                msg.time = e.utc ? e.utc : now();
                msg.via = model::Via::Cellular;
                c.messages.push_back(std::move(msg));
                ++c.unread;
                out.push_back({ui::Change::Conversations});
                out.push_back({ui::Change::Message, c.id, c.messages.back().id, true});
                break;
            }
            case T::SmsSent:
            case T::SmsSendFailed:
                for (size_t i = 0; i < pending_sms_.size(); ++i) {
                    if (pending_sms_[i].client_id != e.id) continue;
                    if (auto* c = find(pending_sms_[i].conv))
                        for (auto& msg : c->messages)
                            if (msg.id == pending_sms_[i].msg) {
                                msg.state = e.type == T::SmsSent ? model::Delivery::Sent : model::Delivery::Failed;
                                out.push_back({ui::Change::Message, c->id, msg.id, false});
                            }
                    pending_sms_.erase(pending_sms_.begin() + i);
                    break;
                }
                break;
            case T::Call: {
                // D24: with cellular off an incoming call is rejected, unless it may be the 112 call-back.
                if (!m.features.cellular && e.call_phase == modem::CallPhase::Incoming &&
                    !(emergency_at_ && millis() - emergency_at_ < kEmergencyCallbackMs)) {
                    phone::hangUp();
                    rejecting_ = true;
                    break;
                }
                if (rejecting_) {
                    if (e.call_phase == modem::CallPhase::Ended) rejecting_ = false;
                    break;
                }
                auto& call = m.call;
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
                        m.call_log.insert(m.call_log.begin(), entry);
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
                    out.push_back({ui::Change::Warning});
                }
                break;
            case T::SimChecked:
                if (e.sim_changed) Serial.println("[modem] SIM changed since last boot (docs/13 §9)");
                break;
            case T::Warning:
                if (e.warning == modem::Warning::DialRefused)
                    ui::shell::toast(e.value ? LV_SYMBOL_CALL " 112 was not dialled" : LV_SYMBOL_CALL " Cannot call",
                                     e.value ? "The modem is not ready or is busy. Try again."
                                             : "The modem is not ready or is busy.");
                break;
            default: break;  // ModemInfo, SmsStoreFailed, CellBroadcastConfig: logged by the task
        }
    }
}

void FirmwareBackend::load(model::Model& m) {
    model_ = &m;
    m.features.cellular = BOTHY_CELLULAR;
    m.features.emergency_call = BOTHY_EMERGENCY_CALL;
    m.features.lora_rx_only = false;  // TODO(core): LoRa RX-only has no equivalent in the runtime yet
    m.status.storage_ok = false;          // set from the mesh service status (SD card)
    m.status.lora_ok = false;             // set from the mesh service status (M1)
    m.status.modem = model::ModemState::Off;  // modem task comes in M3
    m.status.battery_pct = -1;            // BQ27220 not read yet (M0)
    m.mesh.lora_summary = "mesh not running";  // loadSettings puts the parameters in use
    if (mesh::running()) mesh::client().watchConversations();
    loadSettings(m);
    rrc_.begin();
    Serial.printf("[ui] backend: mesh %s, phone %s, cellular %s, 112 %s; power manager and GNSS are stubs\n",
                  mesh::running() ? "on" : "OFF", phone::running() ? "on" : "OFF", BOTHY_CELLULAR ? "on" : "off (D24)",
                  BOTHY_CELLULAR || BOTHY_EMERGENCY_CALL ? "on" : "off (D39)");
}

// Battery from the BQ27220 (read only), every 10 s: each reading also feeds the power log on the SD (D38,
// app/PowerLog), which needs several Current readings per minute; the status bar only changes when the percentage
// or the charging state does. The first reading also logs the programmed design capacity (docs/09 Q11).
void FirmwareBackend::pollBattery(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    pollPowerLog(m, now_ms);
    // Until the first good reading, retry every 2 s (2026-12-09: the first read at boot failed, and the bar
    // showed "--" for the next 30 s).
    if (now_ms - battery_at_ < (battery_read_ ? 10000u : 2000u) && battery_at_) return;
    const bool first = !battery_at_, was_on_usb = on_usb_;
    battery_at_ = now_ms ? now_ms : 1;
    on_usb_ = bothyOnUsb();
    if (on_usb_ && !was_on_usb && !first) usb_check_at_ = now_ms + kUsbCheckMs;
    if (!on_usb_) usb_check_at_ = 0;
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
    if (pct != m.status.battery_pct || charging != m.status.charging) {
        m.status.battery_pct = pct;
        m.status.charging = charging;
        out.push_back({ui::Change::Status});
    }
}

// Inferred, not reproduced yet. A cable plugged in while the chip sleeps: the host tries to enumerate for about 2 s, gets no answer (light sleep
// stops the USB block) and gives up before VBUS is noticed here. Once the chip is held awake, and if no host is
// talking by then, leave the bus and come back, so that the host tries again (docs/03 "USB console", 2026-12-28).
// On a power bank or a charger this does nothing visible.
void FirmwareBackend::pollUsbReattach(uint32_t now_ms) {
    if (bothyBenchSleep()) {  // off the bus on purpose; the end of the run puts it back
        usb_check_at_ = 0;
        usb_detached_ = false;
        return;
    }
    if (usb_detached_) {
        if (now_ms - usb_detached_at_ < kUsbOffMs) return;
        usb_detached_ = false;
        usbBusAttach(true);
        Serial.println("[pwr] USB: no host after the cable came in, back on the bus");
        return;
    }
    if (!usb_check_at_ || int32_t(now_ms - usb_check_at_) < 0) return;
    usb_check_at_ = 0;
    if (usb_serial_jtag_is_connected()) return;
    usbBusAttach(false);
    usb_detached_ = true;
    usb_detached_at_ = now_ms;
}

// What is on and what is off, for the power log (D38): the model the UI shows, plus what it does not carry (GNSS,
// modem DTR, the CPU clock, the expander's rails).
void FirmwareBackend::pollPowerLog(const model::Model& m, uint32_t now_ms) {
    // What keeps the chip out of light sleep and is known here (docs/03 plan step 4, app/PowerManager.h). USB: the
    // charger sees power on VBUS (read every 10 s), or a host is talking to the USB port (seen at once); a bench
    // run can ask for sleep anyway. Wi-Fi has its own hold (app/WifiLink), which also covers a
    // scan with Wi-Fi off.
    pm::hold(pm::Hold::Usb, (on_usb_ || usb_serial_jtag_is_connected()) && !bothyBenchSleep());
    pollUsbReattach(now_ms);
    pm::hold(pm::Hold::Audio, ::bothyMemoForeground());  // a voice note is recording or playing
    power::PowerState s;
    s.usb = on_usb_;
    s.lora = m.status.lora_ok;
    s.modem = uint8_t(m.status.modem);
    s.data = uint8_t(m.status.data);
    s.hub = m.status.hub_up;
    s.wifi = uint8_t(m.status.wifi);
    s.gnss = mesh::gnss().powered;
    s.front = m.settings.frontlight;
    s.kbd_light = m.settings.kbd_backlight;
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
    if (mic_off_stop_) {
        // Switched off during a take: end it and throw it away, also if the user had asked to send it and that was
        // not submitted yet. Repeated until the controller got there; the codec gives no samples meanwhile
        // (AudioDevice). Stop on offer = a recording is on, or its start is still on the way.
        const auto ph = memo_ui_.status().phase;
        const bool take = memo_begun_ && !memo_ui_.status().fromMessage &&
                          (memoOffers(C::Stop) || ph == Phase::Starting || ph == Phase::Recording ||
                           ph == Phase::Stopping || ph == Phase::Saving || ph == Phase::Review || ph == Phase::Paused);
        if (!take) {
            memo_goal_ = MemoGoal::None;
            mic_off_stop_ = false;
        } else {
            if (memo_goal_ != MemoGoal::ConfirmDiscard) memo_goal_ = MemoGoal::Discard;
            if (memoOffers(C::Stop)) memo_ui_.choose(C::Stop);
        }
    }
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
            } else if (memoOffers(C::Discard) || memoOffers(C::More)) {
                memo_goal_ = MemoGoal::Discard;  // the menu closed under us (the clip was still being saved)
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
    if (ms.phase == model::MemoState::Phase::Playing && st.fromMessage && st.incoming) {
        model::Conversation* conv = find(memo_conv_);
        if (conv && !wasPlayed(conv->address, st.counter)) {
            setPlayed(conv->address, st.counter);
            for (auto& x : conv->messages)
                if (x.id == ms.msg) x.audio_played = true;
            out.push_back({ui::Change::Message, conv->id, ms.msg, false});
        }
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
            ui::shell::toast(LV_SYMBOL_AUDIO " Voice note", handheld::memo::description(st));
        }
        last = err;
        static Phase lastPhase = Phase::Idle;
        if (st.phase != lastPhase && st.phase == Phase::Sent)
            ui::shell::toast(LV_SYMBOL_AUDIO " Voice note sent", "It goes out like a message: see its ticks");
        lastPhase = st.phase;
    }
}

// D25: bring the LTE data link up and down by net::DataPolicy, and mirror link and hub state into the model.
namespace {
// Make `nif` lwIP's default route and its resolvers the global DNS. Each interface keeps its own list
// (CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF) and setting the default copies it to the global one. The copy goes stale
// when DHCP starts (it clears the global list) or stores new resolvers: compared here, copied again when it differs.
void useUplink(esp_netif_t* nif) {
    if (!nif) return;
    bool same = esp_netif_get_default_netif() == nif;
    for (const auto kind : {ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP}) {
        esp_netif_dns_info_t own = {}, global = {};
        esp_netif_get_dns_info(nif, kind, &own);
        esp_netif_get_dns_info(nullptr, kind, &global);
        same = same && own.ip.type == global.ip.type &&
               (own.ip.type == ESP_IPADDR_TYPE_V4
                    ? own.ip.u_addr.ip4.addr == global.ip.u_addr.ip4.addr
                    : !memcmp(own.ip.u_addr.ip6.addr, global.ip.u_addr.ip6.addr, sizeof own.ip.u_addr.ip6.addr));
    }
    if (!same) esp_netif_set_default_netif(nif);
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
        for (const auto& n : set.wifi_networks) nets.push_back({n.ssid, n.password});
        wifi::setNetworks(nets);
        wifi_nets_ = set.wifi_networks.size();
        wifi_nets_dirty_ = false;
    }
    net::LinkInputs li;
    li.priority = net::Priority(uint8_t(set.uplink_priority));
    li.wifi_enabled = set.wifiOn();
    li.wifi_connected = wifi::state() == wifi::State::Connected;
    li.lte_up = datalink::state() == datalink::State::Up;
    const auto link = net::decide(li);
    wifi::setAllowed(link.wifi_allowed);
    wifi::poll(now_ms);

    net::DataInputs in;
    in.mode = link.lte_allowed ? net::DataMode(uint8_t(set.lteData())) : net::DataMode::Off;
    in.registered = m.status.modem == model::ModemState::Idle;
    // A dial in progress counts as starting: the policy can only take down (cancel) what it sees.
    auto lte = datalink::state();
    if (lte != datalink::State::Up && phone::dataDialing()) lte = datalink::State::Starting;
    in.link = net::LinkState(uint8_t(lte));
    in.hub_set = mesh::running() && mesh::hubConfigured();
    if (mesh::running()) {
        const auto& st = mesh::client().status();
        in.queued = st.queued > 0 ? uint32_t(st.queued) : 0;
        in.submitted = st.submitted;
        in.hub_up = mesh::hubConnected();
        in.sync_busy = st.propagation.busy;
        in.transfers = st.resources;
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

    // D43: LTE says it is up, the hub is not connected and nothing arrives. Ask a resolver, then dial again; the data
    // policy sees a link lost while it is wanted and brings it back. Not during a call, which may suspend the data (Q18).
    net::LinkWatchInputs wi;
    wi.watching = link.active == net::Uplink::Lte && in.hub_set && data_.wantUp() &&
                  m.call.state == model::CallState::Idle;
    wi.hub_up = in.hub_up;
    wi.session = datalink::session();
    wi.received = datalink::ipPackets();
    wi.asked = datalink::asked();
    switch (watch_.step(wi, now_ms)) {
        case net::LinkWatch::Action::Probe:
            Serial.printf("[lte] hub not connected and nothing received for %lu s: asking the resolver\n",
                          (unsigned long)(watch_.quietMs(now_ms) / 1000));
            phone::askResolver();  // counted once it is sent (wi.asked)
            break;
        case net::LinkWatch::Action::Redial:
            if (!phone::dataDown()) break;  // the modem task's queue is full: asked again at the next poll
            Serial.printf("[lte] session up but dead for %lu s: closing it to dial again\n",
                          (unsigned long)(watch_.quietMs(now_ms) / 1000));
            watch_.redialled(now_ms);
            data_.redialling(now_ms);
            break;
        case net::LinkWatch::Action::None: break;
    }

    // Default route and DNS for the active uplink; a change reconnects the hub over the new link.
    if (link.active == net::Uplink::Wifi) useUplink(reinterpret_cast<esp_netif_t*>(wifi::netif()));
    else if (link.active == net::Uplink::Lte) useUplink(reinterpret_cast<esp_netif_t*>(datalink::pppNetif()));
    const auto active = model::Uplink(uint8_t(link.active));
    // D30: the clock over IP. Without a SIM (no network time from the modem) and without a GNSS fix indoors the
    // clock stayed empty on Wi-Fi. SNTP starts with the first uplink and then keeps itself in step (hourly, only
    // while a link is up); a GNSS fix still sets the clock too.
    if (!ntp_started_ && link.active != net::Uplink::None) {
        ntp_started_ = true;
        handheld::configureNetworkTime(mesh::posixTimezone());
        Serial.println("[time] SNTP started (pool.ntp.org, time.nist.gov)");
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
        uplink_at_ = now_ms;
        ++link_changes_;
        if (mesh::running()) {
            mesh::setUplinkUp(active != model::Uplink::None, active == model::Uplink::Lte);
            if (active != model::Uplink::None) mesh::reconnectHub();
        }
        changed = true;
    }

    const auto ws = model::WifiState(uint8_t(wifi::state()));
    const std::string ssid = text::sanitizeUntrusted(wifi::ssid(), 32);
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
        m.wifi_scan_problem.clear();
        m.wifi_scanning = false;
        changed = true;
    }

    const auto dl = model::DataLink(uint8_t(lte));
    const bool hub = mesh::running() && mesh::hubConnected();
    if (dl != m.status.data || hub != m.status.hub_up) {
        m.status.data = dl;
        m.status.hub_up = hub;
        changed = true;
    }
    // A Sync or the timer asked for a propagation sync: run it once the hub is connected, also when it already was.
    // Not while LTE is still coming up to replace the Wi-Fi uplink, nor just after a change of uplink: `hub` may still
    // be the old connection, about to be closed.
    const bool changing = link.active != net::Uplink::Lte &&
                          (lte == datalink::State::Starting ||
                           (in.mode == net::DataMode::OnDemand && in.registered && data_.wantUp()));
    // Asked again every 5 s until the core accepts it.
    if (data_.wantSync() && !set.propagation) data_.syncAccepted();  // switched off: nobody will
    if (hub && !changing && now_ms - uplink_at_ >= 3000 && data_.wantSync() &&
        (!sync_asked_at_ || now_ms - sync_asked_at_ >= 5000)) {
        sync_asked_at_ = now_ms | 1;
        requestSync(true);
    }
    if (changed) out.push_back({ui::Change::Status});
}

namespace {
constexpr const char* kSilentScan = "Radio silence is on (Privacy): no scan.";  // a scan transmits probe requests
}

// ---------------------------------------------------------------- Tools (D45)

void FirmwareBackend::addEvent(net::NetEventKind kind, uint32_t a, uint32_t b) {
    net::NetEvent e;
    e.kind = kind;
    e.a = uint16_t(std::min<uint32_t>(a, UINT16_MAX));
    e.b = uint16_t(std::min<uint32_t>(b, UINT16_MAX));
    e.utc = now();
    e.up_s = uint32_t(esp_timer_get_time() / 1000000);
    if (model_) model_->events.add(e);
    toolslog::event(net::eventRow(e));
    events_new_ = true;
}

// Once a second, from the UI loop's own passes: ages, and what changed since the last look.
void FirmwareBackend::pollTools(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    pollRange(m, now_ms, out);
    if (!tools_at_ || now_ms - tools_at_ >= 1000) {
        tools_at_ = now_ms | 1;
        const bool mesh_on = mesh::running();
        const auto t = mesh_on ? mesh::traffic() : mesh::Traffic{};
        const uint32_t ms = millis();
        const auto age = [ms](uint32_t at) {  // the other task may have written it after `ms` was read
            return !at ? model::kNever : int32_t(ms - at) < 0 ? 0 : (ms - at) / 1000;
        };
        auto& d = m.diag;
        d.up = uint32_t(esp_timer_get_time() / 1000000);
        d.queued = mesh_on ? uint32_t(std::max<int32_t>(mesh::client().status().queued, 0)) : 0;
        d.lora_rx = age(t.lora_rx_ms);
        d.lora_tx = age(t.lora_tx_ms);
        d.lora_rssi = t.lora_rssi;
        d.lora_snr = t.lora_snr;
        d.hub_rx = age(t.hub_rx_ms);
        d.uplink = m.status.uplink == model::Uplink::None ? model::kNever : (now_ms - uplink_at_) / 1000;
        d.lte_redials = watch_.redials();
        d.stamp = model::StampState(uint8_t(mesh::announceStamp().state));

        using S = net::NetSnapshot;
        S s;
        s.lora = m.status.lora_ok;
        s.wifi = m.status.wifi == model::WifiState::Connected;
        s.wifi_off = m.status.wifi == model::WifiState::Off;
        switch (m.status.modem) {
            case model::ModemState::Off: s.modem = S::Modem::Off; break;
            case model::ModemState::Booting: s.modem = S::Modem::Starting; break;
            case model::ModemState::Registering: s.modem = S::Modem::Searching; break;
            case model::ModemState::Idle: s.modem = S::Modem::Registered; break;
            case model::ModemState::NoSim: s.modem = S::Modem::NoSim; break;
            case model::ModemState::Error: s.modem = S::Modem::Error; break;
        }
        s.lte = m.status.data == model::DataLink::Up         ? S::Lte::Up
                : m.status.data == model::DataLink::Starting ? S::Lte::Starting
                                                             : S::Lte::Down;
        s.lte_wanted = data_.wantUp();
        s.lte_redials = watch_.redials();
        s.hub = m.status.hub_up;
        s.uplink = net::Uplink(uint8_t(m.status.uplink));
        s.link_changes = link_changes_;
        s.heard = t.heard;
        s.sent = t.sent;
        s.failed = t.failed;
        if (mesh_on) {
            using P = handheld::propagation::SyncStatus;
            const auto sync = mesh::client().status().propagation.status;
            if (sync == P::Complete) s.sync = S::Sync::Done;
            else if (uint8_t(sync) > uint8_t(P::Complete)) s.sync = S::Sync::Failed;
        }
        net_watch_.step(s, now_ms, [this](net::NetEventKind k, uint32_t a, uint32_t b) { addEvent(k, a, b); });
        d.hub = m.status.hub_up ? (now_ms - net_watch_.hubSince()) / 1000 : model::kNever;
        d.hub_drops = net_watch_.hubDrops();
    }
    if (events_new_) {
        events_new_ = false;
        out.push_back({ui::Change::Events});
    }
    toolslog::tick(now_ms);
}

void FirmwareBackend::pollRange(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    if (range_.step(now_ms, m.settings.radio_silence, mesh::running() && m.status.lora_ok)) {
        range_asked_utc_ = now();
        mesh::probe(range_dest_, ++range_probe_, m.range.position);
        range_.sent();
    }
    mesh::ProbeReply r;
    if (mesh::probeReply(r) && r.id == range_probe_) {
        net::RangeAnswer a;
        a.answered = r.answered;
        a.lora = r.lora;
        a.ms = r.ms;
        a.hops = r.hops;
        a.rssi = r.rssi;
        a.snr = r.snr;
        a.utc = range_asked_utc_;
        if (!r.sent) range_.unsent();
        else if (range_.result(a))
            toolslog::range(net::rangeRow(a, uint32_t(esp_timer_get_time() / 1000000), m.range.dest,
                                          r.position && m.range.position, r.lat, r.lon));
    }
    const auto& st = range_.state();
    auto& was = m.range.state;
    const bool fix = m.range.position && mesh::probeHasFix();
    if (st.running == was.running && st.waiting == was.waiting && st.asked == was.asked && st.end == was.end &&
        fix == m.range.fix)
        return;
    if (was.running && !st.running) {
        endRange();
        addEvent(net::NetEventKind::RangeEnd, uint32_t(st.by_lora) + st.by_hub, st.asked);
        toolslog::soon();
    }
    was = st;
    m.range.fix = fix;
    out.push_back({ui::Change::Range});
}

void FirmwareBackend::rangeStart(const std::string& dest, const std::string& name) {
    if (!model_ || !mesh::running() || dest.size() != 32 ||
        !handheld::storage::decodeHex(dest.data(), dest.size(), range_dest_, sizeof range_dest_))
        return;
    ++range_probe_;  // a late reply to an earlier test does not count
    model_->range.dest = dest;
    model_->range.name = name;
    range_.start(millis());
    model_->range.state = range_.state();
    if (!range_.state().running) return endRange();  // this hour's questions are used up
    mesh::probePosition(model_->range.position);
    addEvent(net::NetEventKind::RangeStart, 0, 0);
}
// However a test ends: its question is taken back, and the next one starts without the position again.
void FirmwareBackend::endRange() {
    mesh::probeCancel(range_probe_);
    mesh::probePosition(false);
    if (model_) model_->range.position = model_->range.fix = false;
}
void FirmwareBackend::rangeStop() {
    if (!range_.state().running) return;
    range_.stop(net::RangeEnd::Stopped);
    endRange();  // at once; pollRange tells the page and the log
}
void FirmwareBackend::rangePosition(bool on) {
    if (model_ && !range_.state().running) model_->range.position = on;  // the receiver goes on with the test
}

// RRC (D31): app/RrcBridge.
void FirmwareBackend::rrcConnect(const std::string& hub) { rrc_.connect(hub); }
void FirmwareBackend::rrcSaveHub(const std::string& hub, bool saved) { rrc_.saveHub(hub, saved); }
void FirmwareBackend::rrcNickname(const std::string& nick) { rrc_.nickname(nick); }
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
bool FirmwareBackend::rrcSend(const std::string& text, std::string& why) {
    if (!rrc_.send(text, why)) return false;
    if (model_) model_->rrc.sending = true;  // from now, not from the next poll: until then nothing has settled
    return true;
}

void FirmwareBackend::wifiScan() {
    if (!model_) return;
    model_->wifi_scan.clear();
    model_->wifi_scan_problem.clear();
    model_->wifi_scanning = wifi::startScan();
    if (model_->settings.radio_silence) model_->wifi_scan_problem = kSilentScan;
    else if (!model_->wifi_scanning) model_->wifi_scan_problem = "The scan did not start. Try again.";
}

void FirmwareBackend::consoleData(bool up) {
    if (up) data_.request(net::DataPolicy::Reason::Manual, millis());
    else data_.release();
    Serial.println(up ? "[lte] hold requested (until `lte down`)" : "[lte] hold released");
    consoleDataStatus();
}

void FirmwareBackend::consoleDataStatus() {
    if (!model_) return;
    static const char* const kMode[] = {"off", "demand", "always"};
    static const char* const kPriority[] = {"wifi-first", "lte-first", "wifi-only", "lte-only"};
    const auto& set = model_->settings;
    const auto link = datalink::state();
    const bool dialing = phone::dataDialing();
    Serial.printf("[lte] data link state %d (0 down, 1 starting, 2 up, 3 failed)\n", int(link));
    Serial.printf("[lte] mode %s, priority %s, held %s\n", kMode[uint8_t(set.lte_data) % 3],
                  kPriority[uint8_t(set.uplink_priority) % 4], data_.held() ? "yes" : "no");
    Serial.printf("[lte] IPv4 packets received %lu, LCP echo %s, redials of a dead session %lu\n",
                  (unsigned long)datalink::ipPackets(), datalink::echoAnswered() ? "answered" : "not answered yet",
                  (unsigned long)watch_.redials());
    if (!phone::running()) {
        Serial.println("[lte] will not dial: the modem task is not running");
        return;
    }
    net::LinkInputs li;  // as in pollData
    li.priority = net::Priority(uint8_t(set.uplink_priority));
    li.wifi_enabled = set.wifiOn();
    li.wifi_connected = wifi::state() == wifi::State::Connected;
    const char* why = nullptr;
    switch (net::whyNoDial(set.radio_silence, net::DataMode(uint8_t(set.lte_data)), li,
                           model_->status.modem == model::ModemState::Idle,
                           mesh::running() && mesh::hubConfigured(), data_.held())) {
        case net::NoDial::None: break;
        case net::NoDial::RadioSilence: why = "radio silence is on"; break;
        case net::NoDial::ModeOff: why = "data mode is off (`lte mode demand`)"; break;
        case net::NoDial::WifiOnly: why = "uplink priority is Wi-Fi only"; break;
        case net::NoDial::WifiConnected: why = "Wi-Fi is connected and comes first"; break;
        case net::NoDial::NotRegistered:
            why = set.modem_power ? "modem not registered" : "modem is switched off (`modem on`)";
            break;
        case net::NoDial::NoHub: why = "no hub set"; break;
    }
    if (why) Serial.printf("[lte] will not dial: %s\n", why);
    else if (link == datalink::State::Up) Serial.println("[lte] connected");
    else if (dialing || link == datalink::State::Starting) Serial.println("[lte] connecting");
    else if (data_.held() || set.lte_data == model::LteData::Always)
        Serial.println("[lte] will dial now, or within 1 min of the last attempt");
    else Serial.println("[lte] can dial: waiting for a message, a sync or `lte up`");
}

void FirmwareBackend::poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    pollBattery(m, now_ms, out);
    pollGnss(m, now_ms, out);
    applyModemPower(m.settings.modem_power);
    if (phone::running()) pollPhone(m, out);
    if (phone::running()) pollData(m, now_ms, out);
    pollTools(m, now_ms, out);
    if (!mesh::running()) return;
    pollNetResult(m, out);
    pollMesh(m, out);
    pollConversationList(m, out);
    pollSends(out);
    pollHistory(out);
    pollMemo(m, out);
    if (played_dirty_ && now_ms - played_at_ >= 30000 && m.memo.phase == model::MemoState::Phase::Idle) {
        savePlayed();
        played_at_ = now_ms;  // a failed write is tried again later
    }
    rrc_.poll(m, now_ms, out);
}

// Network time (D17) once the modem reported it; GNSS replaces it in M5. 0 = unknown.
// D17: GNSS time once it set the system clock (GPSManager, ClockConfidence), else network time from the modem.
int64_t FirmwareBackend::now() {
    if (handheld::ClockConfidence::synchronized()) return int64_t(time(nullptr));
    return clock_set_ ? clock_offset_s_ + esp_timer_get_time() / 1000000 : 0;
}

// No real lock until phase C (D13): the screen PIN only exists so the UI flow can be exercised.
// TODO(phase C): replace with the KDF-backed check in docs/13-security.md section 6.
bool FirmwareBackend::unlock(const std::string& pin) {
    stub("ui", "unlock");
    const bool ok = pin == "1234";  // the simulator's default PIN
    if (ok) rrc_.reading(true);
    return ok;
}
void FirmwareBackend::locked() {
    rrc_.reading(false);
    savePlayed();
}  // an open room stays open, but nobody reads it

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
        conv.loading = true;
        conv.older = conv.newer = false;
        mesh::client().watchHistory(hex);  // ServiceClient ignores a repeat for the same peer
    }
    return conv.id;
}

bool FirmwareBackend::sendMessage(uint32_t id, const std::string& text, std::string& why) {
    model::Conversation* conv = find(id);
    if (!conv) {
        why = "Conversation not found";
        return false;
    }
    if (conv->kind == model::Kind::Sms) {
        if (!model_->features.cellular || !phone::running()) {  // D24
            why = "SMS is off";
            return false;
        }
        model::Message msg;
        msg.id = 0x80000000u | next_msg_id_++;
        msg.outgoing = true;
        msg.text = text;
        msg.time = now();
        msg.via = model::Via::Cellular;
        msg.state = model::Delivery::Sending;
        const uint32_t client = next_sms_client_++;
        if (!phone::sendSms(conv->address, text, client)) {
            why = "The modem is busy; try again";
            return false;
        }
        pending_sms_.push_back({client, conv->id, msg.id});
        conv->messages.push_back(std::move(msg));
        return true;
    }
    if (!mesh::running()) {
        why = "The mesh is not running";
        return false;
    }
    if (text.size() > handheld::ServiceMailbox::MaxPayload) {
        why = "Longer than " + std::to_string(handheld::ServiceMailbox::MaxPayload) + " bytes";
        return false;
    }
    model::Message msg;
    msg.id = 0x80000000u | next_msg_id_++;  // outside the store's counter*2 ids used by pollHistory
    msg.outgoing = true;
    msg.text = text;
    msg.time = now();
    msg.state = model::Delivery::Queued;
    // LTE, if LoRa does not send it within the grace period: net::DataPolicy sees it in the core's queue.
    if (!mesh::client().action(handheld::Operation::Send, conv->address, text, 0,
                               [this, mid = msg.id](const handheld::Result& r) {
                                   Serial.printf("[lxmf] send: outcome %d\n", int(r.outcome));  // never the text (AGENTS.md)
                                   sends_done_.push_back({mid, r.key.counter, r.outcome == handheld::Outcome::Ok});
                               })) {
        why = "The service is busy; try again";
        return false;
    }
    // Shown at once as Queued; the history window replaces it with the stored record and its live status.
    unsent_.add(conv->id, msg, conv->messages);
    conv->messages.push_back(msg);
    if (id == open_conv_ && !rrc_.roomOpen() && conv->newer) mesh::client().historyWindow().newest();
    return true;
}

void FirmwareBackend::dropMessage(uint32_t id, uint32_t mid) {
    if (!unsent_.drop(mid)) return;
    if (model::Conversation* conv = find(id)) {
        auto& v = conv->messages;
        v.erase(std::remove_if(v.begin(), v.end(), [mid](const model::Message& m) { return m.id == mid; }), v.end());
    }
}

// The core's history window holds 8 lines at a time, for the open thread or room; older ones are read from flash.
bool FirmwareBackend::historyPage(int dir) {
    if (!mesh::running() || (!open_conv_ && !rrc_.roomOpen())) return false;
    auto& h = mesh::client().historyWindow();
    return dir < 0 ? h.older() : h.newer();
}
void FirmwareBackend::historyAtNewest(bool at_bottom) {
    if (rrc_.roomOpen()) rrc_.atNewest(at_bottom);
    if (mesh::running() && (open_conv_ || rrc_.roomOpen())) mesh::client().historyWindow().setViewportAtNewest(at_bottom);
}

void FirmwareBackend::markRead(uint32_t id) {
    model::Conversation* conv = find(id);
    if (conv && conv->kind == model::Kind::Sms) conv->unread = 0;
    if (!conv || conv->kind != model::Kind::Lxmf || !mesh::running()) return;
    conv->unread = 0;
    mesh::client().action(handheld::Operation::MarkRead, conv->address);
}

void FirmwareBackend::dial(const std::string& number) {
    const bool emergency = number == "112" && model_ && model_->features.emergency_call;  // D39: off with the flag
    if (!model_ || (!model_->features.cellular && !emergency)) return;  // the shell already said why
    if (emergency) {
        emergency_at_ = millis();
        if (!emergency_at_) emergency_at_ = 1;
        Serial.println("[modem] emergency call requested");
    }
    if (!phone::dial(number)) Serial.println("[modem] dial refused (task queue)");
}
void FirmwareBackend::answer() { phone::answer(); }
void FirmwareBackend::hangUp() { phone::hangUp(); }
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
void FirmwareBackend::acknowledgeWarning(uint32_t) { stub("cbs", "acknowledgeWarning"); }
// Voice notes (D21): ES8311 capture/playback + Codec2 700C + LXMF audio field come with the audio integration.
namespace {
bool peerOf(const model::Conversation* c, uint8_t peer[16]) {
    return c && c->kind == model::Kind::Lxmf && c->address.size() == 32 &&
           handheld::storage::decodeHex(c->address.data(), c->address.size(), peer, 16);
}
}  // namespace

// As ratspeak's LvVoicePanel::begin: every completion goes back to MemoUi with its serial. The backend is a static
// object in main.cpp, so it outlives every service-client callback. Needed to play a note as much as to record one.
void FirmwareBackend::beginMemo() {
    if (memo_begun_) return;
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

void FirmwareBackend::startMemo(uint32_t conv) {
    uint8_t peer[16];
    if (!mesh::running() || !peerOf(find(conv), peer)) return stub("memo", "startMemo (no LXMF peer)");
    if (!model_->settings.mic) {  // the UI says it too; this also covers the console
        Serial.println("[memo] refused: the microphone is off (Settings > Privacy)");
        return;
    }
    beginMemo();
    mic_off_stop_ = false;
    memo_conv_ = conv;
    memo_ui_.open(peer);
    memo_goal_ = MemoGoal::Record;
}

void FirmwareBackend::stopMemo(bool send) {
    using C = handheld::memo::Ui::Choice;
    if (!memo_begun_) return;
    if (memoOffers(C::Stop)) memo_ui_.choose(C::Stop);
    memo_goal_ = send && !mic_off_stop_ ? MemoGoal::Send : MemoGoal::Discard;
}

void FirmwareBackend::playMemo(uint32_t conv, uint32_t msg) {
    uint8_t peer[16];
    if (!mesh::running() || !peerOf(find(conv), peer) || (msg & 0x80000000u)) return;
    beginMemo();
    memo_conv_ = conv;
    memo_ui_.toggleMessage(peer, msg / 2, (msg & 1) != 0);  // pollHistory: id = counter * 2 + incoming
}

namespace {
uint32_t noteHash(const std::string& peer, uint32_t counter) {  // FNV-1a
    uint32_t h = 2166136261u;
    for (char c : peer) h = (h ^ uint8_t(c)) * 16777619u;
    for (int i = 0; i < 4; ++i) h = (h ^ uint8_t(counter >> (8 * i))) * 16777619u;
    return h;
}
}  // namespace

bool FirmwareBackend::wasPlayed(const std::string& peer, uint32_t counter) const {
    return std::find(played_.begin(), played_.end(), noteHash(peer, counter)) != played_.end();
}

void FirmwareBackend::setPlayed(const std::string& peer, uint32_t counter) {
    played_.push_back(noteHash(peer, counter));
    if (played_.size() > kPlayed) played_.erase(played_.begin());
    played_dirty_ = true;
    played_at_ = millis();
}

// Written together, 30 s after the last note started and with no note on, or when the device locks or shuts down: a
// flash write stalls the UI loop, and this used to do one per note right after the tap.
void FirmwareBackend::savePlayed() {
    if (!played_dirty_) return;
    Preferences p;
    if (!p.begin("bothy_ui", false)) return;
    p.putBytes("played", played_.data(), played_.size() * sizeof played_[0]);
    p.end();
    played_dirty_ = false;
}

void FirmwareBackend::announce() {
    if (!mesh::running()) return stub("rns", "announce");
    if (!model_) return;
    model_->mesh.announce_state = model::AnnounceState::Asked;
    const uint32_t id = mesh::client().action(handheld::Operation::Announce, "", "", 0, [this](const handheld::Result& r) {
        // Ok also covers an announce that waits for the radio: only the detail tells (DeviceService.cpp).
        const bool ok = r.outcome == handheld::Outcome::Ok, queued = ok && !strcmp(r.detail, "Announce queued");
        model_->mesh.announce_state = !ok ? model::AnnounceState::Failed
                                      : queued ? model::AnnounceState::Queued : model::AnnounceState::Sent;
        if (ok && !queued) model_->mesh.last_announce = now();
        announce_done_ = true;
        Serial.printf("[rns] announce from UI: outcome %d%s\n", int(r.outcome), queued ? " (queued)" : "");
    });
    if (!id) model_->mesh.announce_state = model::AnnounceState::Failed;
    announce_done_ = true;  // poll() tells the page
}
void FirmwareBackend::syncPropagation() {
    if (!mesh::running()) return stub("rns", "syncPropagation");
    // With the hub connected over Wi-Fi LTE is not needed (and a change of uplink would cut the sync short).
    const bool hub = mesh::hubConnected();
    if (model_ && model_->settings.lteData() != model::LteData::Off &&
        !(hub && model_->status.uplink == model::Uplink::Wifi)) {
        data_.request(net::DataPolicy::Reason::Sync, millis());  // and again once the hub is connected
    }
    requestSync(hub);
}
void FirmwareBackend::requestSync(bool over_hub) {
    mesh::client().action(handheld::Operation::PropagationSync, "", "", 0, [this, over_hub](const handheld::Result& r) {
        if (r.outcome != handheld::Outcome::Ok) return;  // running, too soon after the last one, or service busy
        if (over_hub) {
            data_.syncAccepted();
            sync_asked_at_ = 0;
        }
    });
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

void FirmwareBackend::loadSettings(model::Model& m) {
    Preferences p;
    if (p.begin(kUiNs, false)) {  // read-write: creates the namespace instead of logging NOT_FOUND
        auto& st = m.settings;
        st.lock_preview = model::LockPreview(p.getUChar("preview", uint8_t(st.lock_preview)));
        st.banners = p.getBool("banners", st.banners);
        st.auto_lock_s = p.getUShort("autolock", st.auto_lock_s);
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
        applied_modem_power_ = st.modem_power;
        st.uplink_priority = model::UplinkPriority(p.getUChar("uplink", uint8_t(st.uplink_priority)) % 4);
        st.lora_external_antenna = p.getBool("loraext", st.lora_external_antenna);
        played_.resize(!p.isKey("played") ? 0 : std::min(p.getBytesLength("played") / sizeof(uint32_t), kPlayed));
        if (!played_.empty()) p.getBytes("played", played_.data(), played_.size() * sizeof(uint32_t));
        p.end();
    }
    bothyMicAllow(m.settings.mic);
    wifi::setSilent(m.settings.radio_silence);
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
            if (!w.ssid.empty()) m.settings.wifi_networks.push_back(w);
        }
        p.end();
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
        if (u.displayName.length()) m.settings.display_name = u.displayName.c_str();
        m.settings.lora_tx_power_dbm = u.loraTxPower;
        loadLora(m);
        m.settings.announce_min = u.announceInterval;
        m.settings.propagation = u.propagation.enabled;
    }
    data_.setInterval(m.settings.lte_sync_min, millis());
    sync_min_ = m.settings.lte_sync_min;
    setFrontlight(m.settings.frontlight);
    keyboardLight(m.settings.kbd_backlight);
}

// The modem core settles on the last request, also while an earlier one is still running. A request that did not fit in
// the task's queue is repeated by poll().
void FirmwareBackend::applyModemPower(bool on) {
    if (phone::running() && on != applied_modem_power_ && phone::setPower(on)) applied_modem_power_ = on;
}

// The LoRa network (D46) as the core has it: a save that is refused puts the committed parameters back.
void FirmwareBackend::loadLora(model::Model& m) {
    static_assert(net::kLoraProfiles[0].radio ==
                      net::LoraParams{LORA_DEFAULT_FREQ, LORA_DEFAULT_BW, LORA_DEFAULT_SF, LORA_DEFAULT_CR},
                  "profile 0 is the default network (D9)");
    const auto& u = mesh::client().config.settings();
    m.settings.lora = {u.loraFrequency, u.loraBW, u.loraSF, u.loraCR};
    m.mesh.lora_summary = net::loraSummary(m.settings.lora);
}

void FirmwareBackend::saveSettings(const model::Settings& s) {
    // First of all, before anything that takes time: no more samples, and pollMemo discards the take.
    bothyMicAllow(s.mic);
    if (!s.mic) mic_off_stop_ = true;
    Preferences p;
    if (p.begin(kUiNs, false)) {
        p.putUChar("preview", uint8_t(s.lock_preview));
        p.putBool("banners", s.banners);
        p.putUShort("autolock", s.auto_lock_s);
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
        p.putUChar("uplink", uint8_t(s.uplink_priority));
        p.putBool("loraext", s.lora_external_antenna);
        p.end();
    }
    wifi::setSilent(s.radio_silence);
    if (model_ && s.radio_silence && model_->wifi_scanning) {
        model_->wifi_scanning = false;
        model_->wifi_scan_problem = kSilentScan;
    }
    bothyLoraAntenna(s.lora_external_antenna);
    if (p.begin("bothy_wifi", false)) {
        const uint8_t n = uint8_t(std::min<size_t>(s.wifi_networks.size(), 8));
        for (uint8_t i = 0; i < 8; ++i) {
            char ks[4] = {'s', char('0' + i), 0}, kp[4] = {'p', char('0' + i), 0};
            p.putString(ks, i < n ? s.wifi_networks[i].ssid.c_str() : "");
            p.putString(kp, i < n ? s.wifi_networks[i].password.c_str() : "");
        }
        p.putUChar("n", n);
        p.end();
    }
    wifi_nets_dirty_ = true;  // pollData hands the list to WifiLink
    setFrontlight(s.frontlight);
    keyboardLight(s.kbd_backlight);
    if (!s.lora_tx || s.radio_silence) stub("cfg", "LoRa RX only (radio silence) is not in the core yet");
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
    if (mesh::running() && ns != mesh::netSettings()) {
        const auto old = mesh::netSettings();
        const bool lora = ns.lora_ifac_name != old.lora_ifac_name || ns.lora_ifac_pass != old.lora_ifac_pass;
        const bool hub = ns.hub_ifac_name != old.hub_ifac_name || ns.hub_ifac_pass != old.hub_ifac_pass;
        mesh::setNetSettings(ns);
        if (hub || ns.hub_host != old.hub_host || ns.hub_port != old.hub_port) ++link_changes_;
        if (model_ && lora) model_->lora_ifac = model::IfacState::Pending;
        if (model_ && hub) model_->hub_ifac = model::IfacState::Pending;
    }
    if (model_) applyModemPower(s.modem_power);  // kill switch (docs/13 §9)
    if (!mesh::running()) return;
    // Name (announce app data, LXMF display name) and TX power go through the core's settings transaction.
    auto& c = mesh::client();
    auto& u = c.config.settings();
    const String name = s.display_name.c_str();
    const uint16_t announce = handheld::announce::normalizeMinutes(s.announce_min);
    const bool lora = s.lora != net::LoraParams{u.loraFrequency, u.loraBW, u.loraSF, u.loraCR};
    const bool changed = lora || u.displayName != name || u.loraTxPower != s.lora_tx_power_dbm ||
                         u.announceInterval != announce || u.propagation.enabled != s.propagation;
    if (!changed) return;
    u.displayName = name;
    u.loraTxPower = s.lora_tx_power_dbm;
    if (lora) {
        u.loraFrequency = s.lora.hz;
        u.loraBW = s.lora.bw_hz;
        u.loraSF = s.lora.sf;
        u.loraCR = s.lora.cr;
    }
    u.announceInterval = announce;
    u.propagation.enabled = s.propagation;
    u.propagation.selection = handheld::propagation::Selection::Auto;
    const bool sent = c.applySettings([this](const handheld::Result& r) {
        Serial.printf("[cfg] settings applied: outcome %d\n", int(r.outcome));
        lora_changed_ = true;
    });
    if (!sent) lora_changed_ = true;
}

// LXMF contacts are the core's saved nodes (AnnounceManager); phone-only contacts stay in memory while cellular is
// off (D24).
void FirmwareBackend::saveContact(const model::Contact& ct) {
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

// The access codes were applied, or refused: Settings then goes back to the one in force. Never logs them.
void FirmwareBackend::pollNetResult(model::Model& m, std::vector<ui::Change>& out) {
    using model::IfacState;
    if (lora_changed_ && mesh::running()) {
        lora_changed_ = false;
        loadLora(m);
        out.push_back({ui::Change::Settings});
    }
    if (m.lora_ifac != IfacState::Pending && m.hub_ifac != IfacState::Pending) return;
    const auto res = mesh::netResult();
    if (res.pending) return;
    const auto ns = mesh::netSettings();
    bool refused = false;
    if (m.lora_ifac == IfacState::Pending) {
        m.lora_ifac = res.lora_refused ? IfacState::Refused : IfacState::InForce;
        m.settings.lora_ifac = {ns.lora_ifac_name, ns.lora_ifac_pass};
        refused |= res.lora_refused;
    }
    if (m.hub_ifac == IfacState::Pending) {
        m.hub_ifac = res.hub_refused ? IfacState::Refused : IfacState::InForce;
        m.settings.hub_ifac = {ns.hub_ifac_name, ns.hub_ifac_pass};
        refused |= res.hub_refused;
    }
    if (refused) ui::shell::toast(LV_SYMBOL_WARNING " Access code refused", "The previous setting stays in use");
    out.push_back({ui::Change::Settings});
}

// Power menu: the core's maintenance barrier (Operation::Restart / PowerOff) quiesces the radio and finishes the
// storage writes, then main.cpp restarts or cuts the battery path. If that fails nothing is cut: the UI says so and
// only `force` goes ahead (also main.cpp's, when it takes longer than 20 s).
void FirmwareBackend::shutdown(bool off, bool force) {
    auto& request = bothyShutdown();
    savePlayed();
    if (force || !mesh::running()) {
        if (force) Serial.println("[pwr] forced by the user: pending writes may be lost");
        request.now(off);
        return ui::shell::shutdownReady(off);
    }
    if (flush_failed_)  // the core would now answer "ok" without writing anything
        return ui::shell::shutdownFailed(off, "Saving failed before, and the mesh has stopped.", false);
    const uint32_t id = request.begin(off, millis());
    if (!id) {  // the same writes serve both; what is done afterwards is the latest choice
        if (request.ready()) return ui::shell::shutdownReady(request.off());
        return ui::shell::shutdownFailed(off, "The last request is still saving.", true);
    }
    const uint32_t op = mesh::client().action(
        off ? handheld::Operation::PowerOff : handheld::Operation::Restart, "", "", 0,
        [this, id](const handheld::Result& r) {
            auto& req = bothyShutdown();
            // Only this text means that everything was written (MaintenanceOperation.cpp): after a failed barrier
            // the core answers Ok without a flush.
            const bool ok = r.outcome == handheld::Outcome::Ok && !strcmp(r.detail, "Ready to restart");
            const bool busy = r.outcome == handheld::Outcome::NotReady || r.outcome == handheld::Outcome::Stale;
            if (!ok && !busy) flush_failed_ = true;
            const bool counts = req.done(id, ok);
            Serial.printf("[pwr] mesh quiesced: outcome %d%s\n", int(r.outcome), counts ? "" : " (overruled)");
            if (!counts) return;
            if (ok) ui::shell::shutdownReady(req.off());
            else ui::shell::shutdownFailed(req.off(), busy ? "The mesh is busy." : "Saving the messages failed.", false);
        });
    if (!op) {
        request.done(id, false);
        ui::shell::shutdownFailed(off, "The mesh is busy.", false);
    }
}
void FirmwareBackend::restart(bool force) { shutdown(false, force); }
void FirmwareBackend::powerOff(bool force) {
    // Cutting the battery path does nothing while USB powers the device: say so before stopping anything.
    if (bothyOnUsb()) {
        Serial.println("[pwr] power off refused: USB connected");
        ui::shell::powerOffFailed("USB is connected. Unplug it, then power off.");
        return;
    }
    shutdown(true, force);
}

// Haptics (DRV2605, main.cpp bothyHaptic). Effects from the datasheet table (hal/Haptics.h); ringing is the modem's.
void FirmwareBackend::alert(ui::Alert a) {
    switch (a) {
        case ui::Alert::Message: bothyHaptic(hal::Haptics::DoubleClick); break;
        case ui::Alert::MissedCall: bothyHaptic(hal::Haptics::TripleClick); break;
        case ui::Alert::LowBattery: bothyHaptic(hal::Haptics::StrongClick); break;
        case ui::Alert::PublicWarning: bothyHaptic(hal::Haptics::StrongBuzz); break;
    }
}
// Front light PWM on GPIO41 (BoardConfig.h EPD_FRONTLIGHT_PWM). Levels 0..3 from Settings > Display; the duty
// values are a first guess, tuned in M0 (docs/09 Q9: PWM ranges).
void FirmwareBackend::setFrontlight(uint8_t level) {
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

}  // namespace bothy::fw
