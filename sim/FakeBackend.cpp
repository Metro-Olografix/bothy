#include "FakeBackend.h"
#include "Shell.h"


#include <algorithm>
#include <cstdio>
#include <ctime>

#include "Text.h"

using namespace bothy::model;
using bothy::ui::Alert;

// Logs follow the firmware rule (AGENTS.md): never print phone numbers or message text.

namespace {

constexpr uint32_t kRingTimeoutMs = 20000;  // unanswered incoming call becomes a missed call
constexpr uint32_t kDrainEveryMs = 120000;  // -1 % battery (fake)
constexpr uint32_t kAnnounceEveryMs = 45000;

const char* const kIdentity = "5a3c9e1f2b7d4c8a9e0f1a2b3c4d5e6f";
const char* const kAlice = "a1b2c3d4e5f60718293a4b5c6d7e8f90";
const char* const kBase = "c0ffee00c0ffee00c0ffee00c0ffee00";
const char* const kCarol = "9f8e7d6c5b4a39281706f5e4d3c2b1a0";
const char* const kRelay = "77e1d2c3b4a5968778695a4b3c2d1e0f";
const char* const kPn = "e0e1e2e3e4e5e6e7e8e9eaebecedeeef";

}  // namespace

int64_t FakeBackend::now() { return clock_off_ ? 0 : static_cast<int64_t>(std::time(nullptr)); }

void FakeBackend::after(uint32_t ms, std::function<void()> fn) {
    timers_.push_back({now_ms_ + ms, timer_seq_++, std::move(fn)});
}

void FakeBackend::emit(Change::What what, uint32_t conv, uint32_t msg, bool incoming) {
    pending_.push_back(Change{what, conv, msg, incoming});
}

// ---------------------------------------------------------------- load

void FakeBackend::load(Model& m) {
    m_ = &m;
    m.features.cellular = cfg_.cellular;
    m.features.emergency_call = cfg_.emergency_call;
    const int64_t t = now();
    Status& st = m.status;
    st.storage_ok = boot_.storage_ok;
    st.lora_ok = boot_.lora_ok;
    st.modem = boot_.modem_ok ? ModemState::Registering : ModemState::Error;
    st.battery_pct = 87;
    st.gnss_sats = 7;  // the simulated receiver has a fix
    st.gnss_fix = true;

    m.mesh.identity_hash = kIdentity;
    m.mesh.lora_summary = bothy::net::loraSummary(m.settings.lora);
    m.mesh.last_announce = t - 600;
    m.mesh.paths = 5;
    rrcLoad();  // D31: heard hubs, and with seed data a saved session to reconnect to

    if (cfg_.seed) {
        m.settings.hub_host = "hub.example.org";  // the owner's transport node (simulated)
        m.mesh.propagation_node = "Valley PN";
        m.mesh.last_sync = t - 3 * 3600;

        m.contacts = {
            {1, "Alice", "+39 000 000 0001", kAlice},
            {2, "Base camp", "", kBase},
            {3, "Bob", "+39 000 000 0002", ""},
            {4, "Carol", "+39 000 000 0003", kCarol},
        };

        auto conv = [&](uint32_t id, Kind k, const char* title, const char* addr) {
            Conversation c;
            c.id = id;
            c.kind = k;
            c.title = title;
            c.address = addr;
            return c;
        };
        auto msg = [&](bool out, const char* text, int64_t ago, Via via) {
            Message x;
            x.id = next_msg_++;
            x.outgoing = out;
            x.text = bothy::text::sanitizeUntrusted(text);
            x.time = t - ago;
            x.state = out ? Delivery::Delivered : Delivery::Received;
            x.via = via;
            return x;
        };
        Conversation base = conv(1, Kind::Lxmf, "Base camp", kBase);
        base.messages.push_back(msg(false, "Welcome to the mesh. I echo whatever you send me (simulator bot).", 7200, Via::LoRa));
        Conversation bob = conv(2, Kind::Sms, "Bob", "+39 000 000 0002");
        bob.messages.push_back(msg(false, "Are you coming up on Saturday?", 90000, Via::Cellular));
        bob.messages.push_back(msg(true, "Yes, if the weather holds", 89000, Via::Cellular));
        bob.messages.back().state = Delivery::Sent;
        Conversation alice = conv(3, Kind::Lxmf, "Alice", kAlice);
        alice.messages.push_back(msg(true, "Where are you now?", 1500, Via::LoRa));
        alice.messages.push_back(msg(false, "Reached the hut, signal is good here. Città, perché: accents fold to ASCII.", 1200, Via::LoRa));
        alice.unread = 1;
        base.older = true;
        m.conversations = {base, bob, alice};

        CallLogEntry missed;
        missed.number = "+39 000 000 0002";
        missed.name = "Bob";
        missed.dir = CallDir::Missed;
        missed.time = t - 20000;
        CallLogEntry out;
        out.number = "+39 000 000 0001";
        out.name = "Alice";
        out.dir = CallDir::Outgoing;
        out.time = t - 3 * 86400;
        out.duration_s = 252;
        m.call_log = {missed, out};

        auto ann = [&](const char* name, const char* hash, uint8_t hops, int64_t ago, int16_t rssi, float snr, bool pn) {
            Announce a;
            a.name = name;
            a.hash = hash;
            a.hops = hops;
            a.heard = t - ago;
            a.rssi = rssi;
            a.snr = snr;
            a.propagation_node = pn;
            return a;
        };
        m.mesh.announces = {
            ann("Base camp", kBase, 1, 300, -92, 7.5f, false),
            ann("Alice", kAlice, 2, 1300, -108, 1.25f, false),
            ann("Valley PN", kPn, 1, 900, -97, 5.0f, true),
            ann("Ridge relay", kRelay, 1, 60, -85, 9.0f, false),
            ann("Carol", kCarol, 3, 5400, -115, -3.5f, false),
        };
    }
    applied_ = m.settings;
    data_.setInterval(m.settings.lte_sync_min, 0);

    if (boot_.modem_ok) {
        after(5000, [this] {
            if (m_->status.modem != ModemState::Registering) return;
            m_->status.modem = ModemState::Idle;
            m_->status.operator_name = "TIM";
            m_->status.rat = "4G";
            m_->status.signal_bars = 3;
            std::printf("[modem] %u ms: registered (fake)\n", unsigned(now_ms_));
            emit(Change::Status);
        });
    }
}

// ---------------------------------------------------------------- poll

void FakeBackend::poll(Model&, uint32_t now_ms, std::vector<Change>& out) {
    if (!started_) {
        // load() ran before the clock was known: make its timers relative to the first poll.
        started_ = true;
        for (auto& t : timers_) t.at += now_ms;
        last_drain_ms_ = last_announce_ms_ = now_ms;
        boot_ms_ = now_ms | 1;
        if (cfg_.seed && m_->status.lora_ok) lora_rx_ms_ = boot_ms_;
    }
    now_ms_ = now_ms;
    // Run due timers in creation order; timers may add timers.
    for (;;) {
        auto it = std::min_element(timers_.begin(), timers_.end(), [](const Timer& a, const Timer& b) {
            return a.at != b.at ? a.at < b.at : a.seq < b.seq;
        });
        if (it == timers_.end() || it->at > now_ms) break;
        auto fn = std::move(it->fn);
        timers_.erase(it);
        fn();
    }
    pollData(now_ms);
    pollTools(now_ms);

    Status& st = m_->status;
    if (now_ms - last_drain_ms_ >= kDrainEveryMs) {
        last_drain_ms_ = now_ms;
        if (st.charging && st.battery_pct < 100) ++st.battery_pct;
        else if (!st.charging && st.battery_pct > 5) --st.battery_pct;
        emit(Change::Status);
    }
    if (st.lora_ok && !quiet_ && now_ms - last_announce_ms_ >= kAnnounceEveryMs && !m_->mesh.announces.empty()) {
        last_announce_ms_ = now_ms;
        Announce& a = m_->mesh.announces[size_t(rot_++) % m_->mesh.announces.size()];
        a.heard = now();
        lora_rx_ms_ = now_ms;
        ++heard_;
        emit(Change::Mesh);
    }

    out.insert(out.end(), pending_.begin(), pending_.end());
    pending_.clear();
}

// ---------------------------------------------------------------- security

bool FakeBackend::unlock(const std::string& pin) {
    const bool ok = pin == cfg_.pin;
    if (ok) {
        locked_ = false;
        rrcShowRoom();
        emit(Change::Rrc);
    }
    std::printf("[sec] %u ms: unlock %s\n", unsigned(now_ms_), ok ? "ok" : "rejected");
    return ok;
}

void FakeBackend::locked() {
    locked_ = true;
    std::printf("[pwr] %u ms: lock screen drawn with a full refresh; light sleep allowed\n", unsigned(now_ms_));
}

// ---------------------------------------------------------------- messages

Message* FakeBackend::message(uint32_t conv, uint32_t msg) {
    Conversation* c = m_->conversation(conv);
    if (!c) return nullptr;
    for (auto& x : c->messages)
        if (x.id == msg) return &x;
    return nullptr;
}

void FakeBackend::setState(uint32_t conv, uint32_t msg, Delivery d, Via via) {
    if (Message* x = message(conv, msg)) {
        x->state = d;
        x->retryable = d == Delivery::Failed && !x->audio_ms;
        x->via = via;
        emit(Change::Message, conv, msg);
    }
}

void FakeBackend::receive(uint32_t conv, const std::string& text, Via via) {
    Conversation* c = m_->conversation(conv);
    if (!c) return;
    Message x;
    x.id = next_msg_++;
    x.text = bothy::text::sanitizeUntrusted(text);
    x.time = now();
    x.via = via;
    c->messages.push_back(x);
    ++c->unread;
    std::printf("[msg] %u ms: received in conversation %u (%zu bytes)\n", unsigned(now_ms_), unsigned(conv), text.size());
    emit(Change::Message, conv, x.id, true);
    emit(Change::Conversations);
}

uint32_t FakeBackend::openConversation(Kind kind, const std::string& address, const std::string& title) {
    for (const auto& c : m_->conversations)
        if (c.kind == kind && c.address == address) return c.id;
    Conversation c;
    c.id = next_conv_++;
    c.kind = kind;
    c.address = address;
    c.title = title;
    m_->conversations.push_back(c);
    emit(Change::Conversations);
    return c.id;
}

// The stored history: two older pages of eight messages for Base camp, half a second each.
bool FakeBackend::historyPage(int dir) {
    if (dir > 0 || history_busy_ || !m_->rrc.open_room.empty()) return false;
    Conversation* c = nullptr;
    for (auto& x : m_->conversations)
        if (x.address == kBase) c = &x;
    if (!c || !c->older || !history_pages_) return false;
    history_busy_ = true;
    std::printf("[store] %u ms: older history asked\n", unsigned(now_ms_));
    after(500, [this, id = c->id] {
        history_busy_ = false;
        Conversation* x = m_->conversation(id);
        if (!x) return;
        std::vector<Message> page;
        for (int i = 8; i > 0; --i) {
            Message msg;
            msg.id = uint32_t(100 + history_pages_ * 10 - i);
            msg.outgoing = i % 3 == 0;
            msg.state = msg.outgoing ? Delivery::Delivered : Delivery::Received;
            msg.time = x->messages.front().time - i * 1800;
            msg.text = "Older message " + std::to_string((history_pages_ - 1) * 8 + 9 - i);
            page.push_back(msg);
        }
        x->messages.insert(x->messages.begin(), page.begin(), page.end());
        x->older = --history_pages_ > 0;
        emit(Change::Message, id, 0);
    });
    return true;
}

void FakeBackend::historyAtNewest(bool at_bottom) {
    std::printf("[store] %u ms: reader %s\n", unsigned(now_ms_), at_bottom ? "follows new messages" : "reads older messages");
    if (m_->rrc.open_room.empty()) return;
    at_newest_ = at_bottom;
    rrcShowRoom();
    emit(Change::Rrc);
}

void FakeBackend::dropMessage(uint32_t conv, uint32_t msg) {
    Conversation* c = m_->conversation(conv);
    if (!c) return;
    c->messages.erase(std::remove_if(c->messages.begin(), c->messages.end(),
                                     [&](const Message& x) { return x.id == msg && x.unsent; }),
                      c->messages.end());
    emit(Change::Message, conv, 0);
}

bool FakeBackend::sendMessage(uint32_t conv, const std::string& text, std::string& why) {
    Conversation* c = m_->conversation(conv);
    if (!c || service_busy_ || text.size() > 4096) {
        why = !c ? "Conversation not found" : service_busy_ ? "The service is busy; try again" : "Longer than 4096 bytes";
        std::printf("[msg] %u ms: send refused\n", unsigned(now_ms_));
        return false;
    }
    Message x;
    x.id = next_msg_++;
    x.outgoing = true;
    x.text = bothy::text::sanitizeUntrusted(text);
    x.time = now();
    x.state = Delivery::Sending;
    x.via = c->kind == Kind::Sms ? Via::Cellular : Via::Unknown;
    c->messages.push_back(x);
    emit(Change::Message, conv, x.id);
    emit(Change::Conversations);
    std::printf("[msg] %u ms: send in conversation %u (%zu bytes)\n", unsigned(now_ms_), unsigned(conv), text.size());
    if (text.find("refuse") != std::string::npos) {
        after(900, [this, conv, id = x.id] {
            if (Message* m = message(conv, id)) m->unsent = true;
            setState(conv, id, Delivery::Failed, Via::Unknown);
        });
        return true;
    }
    deliverOutgoing(conv, x.id);
    return true;
}

void FakeBackend::deliverOutgoing(uint32_t conv, uint32_t id) {
    if (id > last_submitted_) {  // not when a queued message is tried again
        last_submitted_ = id;
        ++submitted_;
    }
    Conversation* c = m_->conversation(conv);
    Message* x = message(conv, id);
    if (!c || !x) return;
    const bool fail = x->text.find("fail") != std::string::npos;
    const Settings& s = m_->settings;
    switch (c->kind) {
        case Kind::Sms:
            if (m_->status.modem != ModemState::Idle) {
                setState(conv, id, Delivery::Failed, Via::Cellular);
                return;
            }
            after(1500, [this, conv, id, fail] { setState(conv, id, fail ? Delivery::Failed : Delivery::Sent, Via::Cellular); });
            return;
        case Kind::Lxmf: {
            const bool lora = m_->status.lora_ok && s.loraTransmits();
            const Via via = lora ? Via::LoRa : Via::Lte;
            if (!lora && !m_->status.hub_up) {
                // Waits for LoRa TX or the LTE hub; On demand brings LTE up after the grace period.
                setState(conv, id, Delivery::Queued, Via::Unknown);
                return;
            }
            setState(conv, id, Delivery::Sending, Via::Unknown);  // the route is shown once it was used
            after(1200, [this, conv, id, via, fail] {
                setState(conv, id, fail ? Delivery::Failed : Delivery::Sent, fail ? Via::Unknown : via);
                if (fail) {
                    ++failed_;
                    return;
                }
                if (via == Via::LoRa) lora_tx_ms_ = now_ms_;
                after(3000, [this, conv, id, via] { setState(conv, id, Delivery::Delivered, via); });
            });
            if (c->address == kBase && !fail) {
                const std::string echo = "Echo: " + x->text.substr(0, 80);
                after(7000, [this, conv, echo, via] { receive(conv, echo, via); });
            }
            return;
        }
    }
}

void FakeBackend::markRead(uint32_t conv) {
    if (Conversation* c = m_->conversation(conv); c && c->unread) {
        c->unread = 0;
        std::printf("[msg] %u ms: conversation %u read\n", unsigned(now_ms_), unsigned(conv));
        emit(Change::Conversations);
    }
}

// ---------------------------------------------------------------- calls

std::string FakeBackend::nameForNumber(const std::string& number) const {
    for (const auto& c : m_->contacts)
        if (c.phone == number) return c.name;
    return "";
}

void FakeBackend::dial(const std::string& number) {
    if (m_->call.state != CallState::Idle || m_->status.modem != ModemState::Idle) return;
    Call& c = m_->call;
    c = Call{};
    c.state = CallState::Dialing;
    c.number = number;
    c.name = nameForNumber(number);
    call_dir_ = CallDir::Outgoing;
    call_answered_ = false;
    const uint32_t gen = ++call_gen_;
    std::printf("[modem] %u ms: ATD (number hidden)\n[audio] route: modem -> speaker, amp on\n", unsigned(now_ms_));
    emit(Change::Call);
    after(1500, [this, gen] {
        if (gen != call_gen_ || m_->call.state != CallState::Dialing) return;
        m_->call.state = CallState::Alerting;
        emit(Change::Call);
    });
    after(4500, [this, gen] {
        if (gen != call_gen_ || m_->call.state != CallState::Alerting) return;
        m_->call.state = CallState::Active;
        m_->call.started = now();
        call_answered_ = true;
        call_started_ = now();
        emit(Change::Call);
    });
}

void FakeBackend::answer() {
    if (m_->call.state != CallState::Incoming) return;
    m_->call.state = CallState::Active;
    m_->call.started = now();
    call_answered_ = true;
    call_started_ = now();
    std::printf("[modem] %u ms: ATA\n[audio] route: modem -> speaker, amp on\n", unsigned(now_ms_));
    emit(Change::Call);
}

void FakeBackend::endCall(bool missed) {
    if (m_->call.state == CallState::Idle) return;
    CallLogEntry e;
    e.number = m_->call.number;
    e.name = m_->call.name;
    e.dir = missed ? CallDir::Missed : call_dir_;
    e.time = now();
    e.duration_s = call_answered_ ? uint32_t(now() - call_started_) : 0;
    m_->call_log.insert(m_->call_log.begin(), e);
    m_->call = Call{};
    ++call_gen_;
    std::printf("[modem] %u ms: call ended%s\n[audio] route restored: ES8311, amp off\n", unsigned(now_ms_),
                missed ? " (missed)" : "");
    emit(Change::Call);
    emit(Change::CallLog);
}

void FakeBackend::hangUp() {
    if (m_->call.state == CallState::Idle) return;
    std::printf("[modem] %u ms: ATH\n", unsigned(now_ms_));
    endCall(false);
}

void FakeBackend::dtmf(char) { std::printf("[modem] %u ms: DTMF tone\n", unsigned(now_ms_)); }

void FakeBackend::setMute(bool mute) {
    m_->call.muted = mute;
    emit(Change::Call);
}

void FakeBackend::setVolume(uint8_t step) {
    m_->call.volume = step;
    std::printf("[modem] %u ms: AT+CLVL=%u\n", unsigned(now_ms_), unsigned(step));
    emit(Change::Call);
}

void FakeBackend::markCallsSeen() {
    for (auto& e : m_->call_log) e.seen = true;
    emit(Change::CallLog);
}

// ---------------------------------------------------------------- voice notes (D21)

void FakeBackend::startMemo(uint32_t conv) {
    Conversation* c = m_->conversation(conv);
    if (!c || c->kind != Kind::Lxmf || m_->memo.phase != MemoState::Phase::Idle) return;
    if (!m_->settings.mic) {
        std::printf("[memo] %u ms: refused, the microphone is off\n", unsigned(now_ms_));
        return;
    }
    m_->memo = MemoState{MemoState::Phase::Recording, conv, 0, 0};
    memo_started_ms_ = now_ms_;
    const uint32_t gen = ++memo_gen_;
    std::printf("[memo] %u ms: recording\n", unsigned(now_ms_));
    after(kMemoMaxMs, [this, gen] {
        if (gen != memo_gen_ || m_->memo.phase != MemoState::Phase::Recording) return;
        m_->memo.phase = MemoState::Phase::Recorded;
        m_->memo.length_ms = kMemoMaxMs;
        std::printf("[memo] %u ms: 15 s limit reached, waiting for send or discard\n", unsigned(now_ms_));
        emit(Change::Memo);
    });
    emit(Change::Memo);
}

void FakeBackend::stopMemo(bool send) {
    MemoState& mm = m_->memo;
    if (mm.phase != MemoState::Phase::Recording && mm.phase != MemoState::Phase::Recorded) return;
    uint32_t len = mm.phase == MemoState::Phase::Recorded ? mm.length_ms : now_ms_ - memo_started_ms_;
    len = std::min<uint32_t>(std::max<uint32_t>(len, 1000), kMemoMaxMs);
    const uint32_t conv = mm.conv;
    mm = MemoState{};
    ++memo_gen_;
    if (send) {
        Message x;
        x.id = next_msg_++;
        x.outgoing = true;
        x.time = now();
        x.state = Delivery::Sending;
        x.via = Via::LoRa;
        x.audio_ms = uint16_t(len);
        if (Conversation* c = m_->conversation(conv)) c->messages.push_back(x);
        std::printf("[memo] %u ms: voice note %u ms sent (%u bytes Codec2 700C)\n", unsigned(now_ms_), unsigned(len),
                    unsigned(len / 40 * 4));
        emit(Change::Message, conv, x.id);
        emit(Change::Conversations);
        deliverOutgoing(conv, x.id);
    } else {
        std::printf("[memo] %u ms: voice note discarded\n", unsigned(now_ms_));
    }
    emit(Change::Memo);
}

void FakeBackend::playMemo(uint32_t conv, uint32_t msg) {
    MemoState& mm = m_->memo;
    if (mm.phase == MemoState::Phase::Recording || mm.phase == MemoState::Phase::Recorded) return;
    if (mm.phase == MemoState::Phase::Playing && mm.msg == msg) {  // second tap stops
        mm = MemoState{};
        ++memo_gen_;
        emit(Change::Memo);
        emit(Change::Message, conv, msg);
        return;
    }
    Message* x = message(conv, msg);
    if (!x || !x->audio_ms) return;
    x->audio_played = true;
    mm = MemoState{MemoState::Phase::Playing, conv, msg, x->audio_ms};
    const uint32_t gen = ++memo_gen_;
    std::printf("[memo] %u ms: playing %u ms\n", unsigned(now_ms_), unsigned(x->audio_ms));
    after(x->audio_ms, [this, gen, conv, msg] {
        if (gen != memo_gen_) return;
        m_->memo = MemoState{};
        emit(Change::Memo);
        emit(Change::Message, conv, msg);
    });
    emit(Change::Memo);
    emit(Change::Message, conv, msg);
}

void FakeBackend::acknowledgeWarning(uint32_t id) {
    for (auto& w : m_->warnings)
        if (w.id == id) w.acknowledged = true;
    std::printf("[cbs] %u ms: warning %u read\n", unsigned(now_ms_), unsigned(id));
    emit(Change::Warning);
}

// ---------------------------------------------------------------- mesh

void FakeBackend::announce() {
    m_->mesh.announce_state = AnnounceState::Asked;
    emit(Change::Mesh);
    after(400, [this] {
        const bool ok = m_->status.lora_ok && m_->settings.loraTransmits();
        m_->mesh.announce_state = ok ? AnnounceState::Sent : AnnounceState::Failed;
        if (ok) m_->mesh.last_announce = now(), lora_tx_ms_ = now_ms_, ++sent_;
        std::printf("[lora] %u ms: announce %s\n", unsigned(now_ms_), ok ? "sent" : "not sent");
        emit(Change::Mesh);
    });
}

void FakeBackend::syncPropagation() {
    std::printf("[lxmf] %u ms: propagation node sync requested\n", unsigned(now_ms_));
    if (m_->settings.lteData() != LteData::Off) data_.request(bothy::net::DataPolicy::Reason::Sync, now_ms_);
    m_->mesh.sync_state = "syncing";
    emit(Change::Mesh);
    after(3000, [this] {
        m_->mesh.last_sync = now();
        m_->mesh.sync_state = "complete";
        emit(Change::Mesh);
        if (pn_delivered_ || !cfg_.seed) return;
        pn_delivered_ = true;
        const uint32_t conv = openConversation(Kind::Lxmf, kCarol, "Carol");
        receive(conv, "Left this on the propagation node while you were out of range.", Via::Propagation);
    });
}

// ---------------------------------------------------------------- settings and storage

void FakeBackend::modemOn() {
    Status& st = m_->status;
    st.modem = ModemState::Booting;
    emit(Change::Status);
    after(1500, [this] {
        if (!m_->settings.modem_power) return;
        m_->status.modem = ModemState::Registering;
        emit(Change::Status);
    });
    after(4500, [this] {
        if (!m_->settings.modem_power || tray_out_) return;
        m_->status.modem = ModemState::Idle;
        m_->status.operator_name = "TIM";
        m_->status.rat = "4G";
        m_->status.signal_bars = 3;
        emit(Change::Status);
    });
}

void FakeBackend::saveSettings(const Settings& s) {
    const Settings old = applied_;
    applied_ = s;
    Status& st = m_->status;
    std::printf("[cfg] %u ms: settings saved\n", unsigned(now_ms_));

    if (old.modem_power != s.modem_power) {
        if (!s.modem_power) {
            if (m_->call.state != CallState::Idle) endCall(false);
            st.modem = ModemState::Off;
            st.signal_bars = -1;
            dataDown();
            std::printf("[modem] %u ms: AT+CPOF, rail off (kill switch)\n", unsigned(now_ms_));
        } else if (boot_.modem_ok) {
            modemOn();
        }
    }
    if (old.lora != s.lora) {
        m_->mesh.lora_summary = bothy::net::loraSummary(s.lora);
        std::printf("[lora] %u ms: %s\n", unsigned(now_ms_), m_->mesh.lora_summary.c_str());
        emit(Change::Settings);
    }
    if (!old.loraTransmits() && s.loraTransmits()) flushQueued();
    if (old.lte_sync_min != s.lte_sync_min) data_.setInterval(s.lte_sync_min, now_ms_);
    if (old.hub_host != s.hub_host || old.hub_port != s.hub_port) {
        std::printf("[net] %u ms: hub %s:%u (applied live)\n", unsigned(now_ms_), s.hub_host.c_str(), unsigned(s.hub_port));
        st.uplink = Uplink::None;  // pollData reconnects the hub over the active uplink
        st.hub_up = false;
    }
    if (old.lora_ifac != s.lora_ifac || old.hub_ifac != s.hub_ifac || old.stamps_enforced != s.stamps_enforced ||
        old.ratchets_enforced != s.ratchets_enforced)
        std::printf("[rns] %u ms: network policy: IFAC LoRa %s, hub %s; stamps %s, ratchets %s enforced\n",
                    unsigned(now_ms_), s.lora_ifac.on() ? "on" : "off", s.hub_ifac.on() ? "on" : "off",
                    s.stamps_enforced ? "" : "not", s.ratchets_enforced ? "" : "not");
    auto ifac = [this](const Ifac& was, const Ifac& now_, Ifac Settings::*field, IfacState Model::*state) {
        if (was == now_) return;
        m_->*state = IfacState::Pending;
        after(700, [this, was, now_, field, state] {
            const bool refused = now_.passphrase.find("refuse") != std::string::npos;
            m_->*state = refused ? IfacState::Refused : IfacState::InForce;
            if (refused) {
                m_->settings.*field = applied_.*field = was;
                bothy::ui::shell::toast("Access code refused", "The previous setting stays in use");
            }
            emit(Change::Settings);
        });
    };
    ifac(old.lora_ifac, s.lora_ifac, &Settings::lora_ifac, &Model::lora_ifac);
    ifac(old.hub_ifac, s.hub_ifac, &Settings::hub_ifac, &Model::hub_ifac);
    if (!s.mic && (m_->memo.phase == MemoState::Phase::Recording || m_->memo.phase == MemoState::Phase::Recorded)) {
        std::printf("[memo] %u ms: the microphone was turned off\n", unsigned(now_ms_));
        stopMemo(false);
    }
    if (s.radio_silence && m_->wifi_scanning) {
        ++scan_gen_;
        m_->wifi_scanning = false;
        m_->wifi_scan_problem = "Radio silence is on (Privacy): no scan.";
    }
    if (old.frontlight != s.frontlight) setFrontlight(s.frontlight);
    emit(Change::Status);
}

// ---------------------------------------------------------------- LTE data link (D24, D25)

void FakeBackend::flushQueued() {
    for (auto& c : m_->conversations)
        if (c.kind == Kind::Lxmf)
            for (auto& x : c.messages)
                if (x.outgoing && x.state == Delivery::Queued) deliverOutgoing(c.id, x.id);
}

void FakeBackend::dataDown() {
    Status& st = m_->status;
    if (st.data == DataLink::Down) return;
    ++data_gen_;
    st.data = DataLink::Down;
    std::printf("[lte] %u ms: data link down\n", unsigned(now_ms_));
    emit(Change::Status);
}

// The simulated world's Wi-Fi networks (scan results and what can be joined).
namespace {
struct SimAp {
    const char* ssid;
    int8_t rssi;
    bool secure;
};
const SimAp kSimAps[] = {{"Casa", -48, true}, {"Rifugio", -71, true}, {"Guest", -80, false}};
const SimAp* simAp(const std::string& ssid) {
    for (const auto& a : kSimAps)
        if (ssid == a.ssid) return &a;
    return nullptr;
}
}  // namespace

void FakeBackend::wifiScan() {
    m_->wifi_scan.clear();
    m_->wifi_scan_problem.clear();
    if (m_->settings.radio_silence) {
        m_->wifi_scan_problem = "Radio silence is on (Privacy): no scan.";
        emit(Change::Status);
        return;
    }
    m_->wifi_scanning = true;
    emit(Change::Status);
    after(2500, [this, gen = ++scan_gen_] {
        if (gen != scan_gen_) return;
        m_->wifi_scan.clear();
        for (const auto& a : kSimAps) m_->wifi_scan.push_back({a.ssid, a.rssi, a.secure});
        m_->wifi_scanning = false;
        std::printf("[wifi] %u ms: scan done, %u networks\n", unsigned(now_ms_), unsigned(m_->wifi_scan.size()));
        emit(Change::Status);
    });
}

// Wi-Fi station: join the first saved network that exists in the simulated world (any password works, except one
// containing "wrong").
void FakeBackend::pollWifi(bool allowed) {
    Status& st = m_->status;
    const Settings& s = m_->settings;
    const SimAp* target = nullptr;
    const WifiNetwork* net = nullptr;
    for (const auto& n : s.wifi_networks)
        if (const SimAp* a = simAp(n.ssid); a && n.password.find("wrong") == std::string::npos) {
            target = a;
            net = &n;
            break;
        }
    if (!allowed) {
        if (st.wifi != WifiState::Off) {
            ++wifi_gen_;
            st.wifi = WifiState::Off;
            st.wifi_ssid.clear();
            std::printf("[wifi] %u ms: off\n", unsigned(now_ms_));
            emit(Change::Status);
        }
        return;
    }
    if (!target) {
        if (st.wifi != WifiState::NoNetwork) {
            ++wifi_gen_;
            st.wifi = WifiState::NoNetwork;
            st.wifi_ssid.clear();
            emit(Change::Status);
        }
        return;
    }
    if ((st.wifi == WifiState::Connected || st.wifi == WifiState::Connecting) && st.wifi_ssid == net->ssid) return;
    st.wifi = WifiState::Connecting;
    st.wifi_ssid = net->ssid;
    emit(Change::Status);
    std::printf("[wifi] %u ms: joining a saved network\n", unsigned(now_ms_));
    after(1500, [this, g = ++wifi_gen_, rssi = target->rssi] {
        if (g != wifi_gen_ || m_->status.wifi != WifiState::Connecting) return;
        m_->status.wifi = WifiState::Connected;
        m_->status.wifi_rssi = rssi;
        std::printf("[wifi] %u ms: connected (DHCP)\n", unsigned(now_ms_));
        emit(Change::Status);
    });
}

void FakeBackend::pollData(uint32_t now_ms) {
    Status& st = m_->status;
    const Settings& s = m_->settings;

    // D29: which link carries the hub, and whether LTE may come up at all.
    bothy::net::LinkInputs li;
    li.priority = bothy::net::Priority(uint8_t(s.uplink_priority));
    li.wifi_enabled = s.wifiOn();
    li.wifi_connected = st.wifi == WifiState::Connected;
    li.lte_up = st.data == DataLink::Up;
    const auto link = bothy::net::decide(li);
    pollWifi(link.wifi_allowed);

    bothy::net::DataInputs in;
    in.mode = link.lte_allowed ? bothy::net::DataMode(uint8_t(s.lteData())) : bothy::net::DataMode::Off;
    in.registered = st.modem == ModemState::Idle;
    in.link = bothy::net::LinkState(uint8_t(st.data));
    in.hub_set = !s.hub_host.empty();
    for (const auto& c : m_->conversations)
        if (c.kind == Kind::Lxmf)
            for (const auto& x : c.messages)
                if (x.outgoing && (x.state == Delivery::Queued || x.state == Delivery::Sending)) ++in.queued;
    if (st.hub_up) in.queued = 0;  // the hub is already reachable: nothing waits for LTE
    in.submitted = submitted_;
    in.hub_up = st.hub_up;
    in.sync_busy = m_->mesh.sync_state == "syncing";
    switch (data_.step(in, now_ms)) {
        case bothy::net::DataPolicy::Action::Up:
            std::printf("[lte] %u ms: data link up requested (ATD*99#)\n", unsigned(now_ms));
            st.data = DataLink::Starting;
            emit(Change::Status);
            after(3000, [this, g = data_gen_] {
                if (g != data_gen_ || m_->status.data != DataLink::Starting) return;
                m_->status.data = DataLink::Up;
                emit(Change::Status);
            });
            break;
        case bothy::net::DataPolicy::Action::Down: dataDown(); break;
        case bothy::net::DataPolicy::Action::None: break;
    }

    // The hub follows the active uplink: a change means a new TCP connection over the other link.
    const auto active = Uplink(uint8_t(link.active));
    if (active != st.uplink) {
        st.uplink = active;
        st.hub_up = false;
        uplink_ms_ = now_ms;
        ++link_changes_;
        ++hub_gen_;
        std::printf("[net] %u ms: uplink %s\n", unsigned(now_ms),
                    active == Uplink::Wifi ? "Wi-Fi" : active == Uplink::Lte ? "LTE" : "none");
        emit(Change::Status);
        if (active != Uplink::None && !s.hub_host.empty())
            after(2000, [this, g = hub_gen_] {
                if (g != hub_gen_ || hub_deaf_) return;
                m_->status.hub_up = true;
                std::printf("[net] %u ms: hub connected\n", unsigned(now_ms_));
                emit(Change::Status);
                flushQueued();
                if (data_.wantSync()) {
                    syncPropagation();
                    data_.syncAccepted();
                }
            });
    }
}

// ---------------------------------------------------------------- Tools (D45)

void FakeBackend::pollTools(uint32_t now_ms) {
    using namespace bothy;
    const Status& st = m_->status;
    if (range_.step(now_ms, m_->settings.radio_silence, st.lora_ok)) {
        range_.sent();
        const int r = range_rot_++;
        after(r % 4 == 2 ? 20000 : 2400 + r % 3 * 700, [this, r, g = range_gen_, utc = now()] {
            if (g != range_gen_) return;
            net::RangeAnswer a;
            a.utc = utc;
            a.answered = r % 4 != 2;
            a.lora = a.answered && !(m_->status.hub_up && r % 2);
            a.ms = 2400 + r % 3 * 700;
            a.hops = uint8_t(1 + r % 2);
            a.rssi = int16_t(-95 - r % 5 * 6);
            a.snr = float(8 - r % 5 * 4);
            if (a.lora) lora_rx_ms_ = now_ms_;
            range_.result(a);
        });
    }
    const auto& rs = range_.state();
    Range& r = m_->range;
    if (rs.running != r.state.running || rs.waiting != r.state.waiting || rs.asked != r.state.asked || rs.end != r.state.end) {
        if (r.state.running && !rs.running) {
            r.position = false;
            m_->events.add({net::NetEventKind::RangeEnd, uint16_t(rs.by_lora + rs.by_hub), rs.asked, 1, now(), (now_ms - boot_ms_) / 1000});
        }
        r.state = rs;
        emit(Change::Range);
    }
    r.fix = r.position && st.gnss_fix;

    if (now_ms - tools_at_ < 1000 && tools_at_) return;
    tools_at_ = now_ms;
    auto age = [&](uint32_t at) { return at ? (now_ms - at) / 1000 : kNever; };
    Diag& d = m_->diag;
    d.up = (now_ms - boot_ms_) / 1000;
    d.queued = 0;
    for (const auto& c : m_->conversations)
        if (c.kind == Kind::Lxmf)
            for (const auto& x : c.messages) d.queued += x.outgoing && x.state == Delivery::Queued;
    d.lora_rx = age(lora_rx_ms_);
    d.lora_tx = age(lora_tx_ms_);
    d.lora_rssi = -92;
    d.lora_snr = 7.5f;
    d.uplink = st.uplink == Uplink::None ? kNever : age(uplink_ms_);
    d.stamp = d.up < 40 ? StampState::Searching : StampState::Held;

    net::NetSnapshot s;
    s.lora = st.lora_ok;
    s.wifi = st.wifi == WifiState::Connected;
    s.wifi_off = st.wifi == WifiState::Off;
    using M = net::NetSnapshot::Modem;
    static const M kModem[] = {M::Off, M::Starting, M::Searching, M::Registered, M::NoSim, M::Error};
    s.modem = kModem[size_t(st.modem)];
    using L = net::NetSnapshot::Lte;
    s.lte = st.data == DataLink::Up ? L::Up : st.data == DataLink::Starting ? L::Starting : L::Down;
    s.lte_wanted = data_.wantUp();
    s.hub = st.hub_up;
    s.uplink = net::Uplink(uint8_t(st.uplink));
    s.link_changes = link_changes_;
    s.heard = heard_;
    s.sent = sent_;
    s.failed = failed_;
    if (m_->mesh.sync_state == "complete") s.sync = net::NetSnapshot::Sync::Done;
    net_watch_.step(s, now_ms, [&](net::NetEventKind k, uint32_t a, uint32_t b) {
        m_->events.add({k, uint16_t(a), uint16_t(b), 1, now(), d.up});
        emit(Change::Events);
    });
    d.hub = st.hub_up ? (now_ms - net_watch_.hubSince()) / 1000 : kNever;
    d.hub_rx = st.hub_up ? d.hub % 20 : kNever;
    d.hub_drops = net_watch_.hubDrops();
}

void FakeBackend::rangeStart(const std::string& dest, const std::string& name) {
    ++range_gen_;
    m_->range.dest = dest;
    m_->range.name = name;
    range_.start(now_ms_);
    m_->range.state = range_.state();
    if (!range_.state().running) {
        m_->range.position = false;
        return;
    }
    m_->events.add({bothy::net::NetEventKind::RangeStart, 0, 0, 1, now(), m_->diag.up});
    std::printf("[range] %u ms: test started\n", unsigned(now_ms_));
}
void FakeBackend::rangeStop() {
    if (!range_.state().running) return;
    ++range_gen_;
    range_.stop(bothy::net::RangeEnd::Stopped);
    m_->range.position = false;
    std::printf("[range] %u ms: test stopped\n", unsigned(now_ms_));
}
void FakeBackend::rangePosition(bool on) {
    if (!range_.state().running) m_->range.position = on;
}

void FakeBackend::saveContact(const Contact& c) {
    std::printf("[store] %u ms: contact %u saved (/bothy/contacts, encrypted on the device)\n", unsigned(now_ms_), unsigned(c.id));
}

// Same steps as the firmware: finish the writes (or say that they did not), then act. flush_fail and flush_stall make
// them fail or outlast the wait.
void FakeBackend::shutdown(bool off, bool force) {
    namespace shell = bothy::ui::shell;
    std::printf("[pwr] %u ms: %s requested%s\n", unsigned(now_ms_), off ? "power off" : "restart", force ? " (forced)" : "");
    if (saving_ && !force) {  // the same writes serve the latest choice (app/ShutdownRequest.h)
        shutdown_off_ = off;
        return shell::shutdownFailed(off, "The last request is still saving.", true);
    }
    shutdown_off_ = off;
    saving_ = false;
    const uint32_t gen = ++shutdown_gen_;
    if (force) {
        after(200, [this, off] { shutdownDone(off); });
    } else if (flush_fails_) {
        flush_fails_ = false;
        after(1500, [off] { shell::shutdownFailed(off, "Saving the messages failed.", false); });
    } else if (flush_stalls_) {
        flush_stalls_ = false;
        saving_ = true;
        after(5000, [this, gen] {
            if (gen == shutdown_gen_) shell::shutdownFailed(shutdown_off_, "Saving is taking longer than expected.", true);
        });
        after(30000, [this, gen] {
            if (gen == shutdown_gen_) shutdownDone(shutdown_off_);
        });
    } else {
        after(800, [this, off] { shutdownDone(off); });
    }
}

void FakeBackend::restart(bool force) { shutdown(false, force); }

// The simulated battery path is cut once the off picture is drawn; the window keeps showing it (as e-paper does).
// With the "charge" event active the device is on USB, where cutting the battery cannot switch it off.
void FakeBackend::powerOff(bool force) { shutdown(true, force); }

void FakeBackend::shutdownDone(bool off) {
    bothy::ui::shell::shutdownReady(off);
    if (!off) {
        restart_ = true;
        return;
    }
    after(1700, [this] {
        if (m_->status.charging) {
            std::printf("[pwr] %u ms: still powered by USB\n", unsigned(now_ms_));
            bothy::ui::shell::powerOffFailed("USB is connected. Unplug it, then power off.");
        } else {
            std::printf("[pwr] %u ms: BATFET off (simulated): Bothy is off\n", unsigned(now_ms_));
        }
    });
}

void FakeBackend::alert(Alert a) {
    ++alerts_;
    const char* what = a == Alert::Message ? "message" : a == Alert::MissedCall ? "missed call"
                     : a == Alert::PublicWarning ? "public warning" : "low battery";
    std::printf("[haptic] %u ms: buzz (%s)\n", unsigned(now_ms_), what);
}

void FakeBackend::setFrontlight(uint8_t level) {
    std::printf("[pwr] %u ms: front light level %u\n", unsigned(now_ms_), unsigned(level));
}

// ---------------------------------------------------------------- the outside world

const char* FakeBackend::injectHelp() {
    return "sms, call, lxmf, memo, rrc, rrc_connect, rrc_drop, rrc_dir_fail, alert, hangup, announce, battery=N, charge, tray, "
           "service_busy, flush_fail, flush_stall, lora, hub, clock, quiet";
}

bool FakeBackend::inject(const std::string& name, const std::string& arg) {
    static const char* const kSms[] = {"Running late, start without me", "Weather turns tomorrow afternoon",
                                       "Call me when you're down"};
    static const char* const kLx[] = {"Snow on the north side, take crampons", "I see you on the ridge",
                                      "Back at the hut by six"};
    const int r = rot_++;
    Status& st = m_->status;
    if ((name == "sms" || name == "call") && !cfg_.cellular) {
        // D24, like FirmwareBackend: SMS stay on the SD card only, cellular calls are rejected.
        std::printf("[sim] %s ignored: cellular is off (D24; --cellular turns it on)\n", name.c_str());
        return true;
    }
    if (name == "sms") {
        if (st.modem != ModemState::Idle) {
            std::printf("[sim] sms ignored: modem not registered\n");
            return true;
        }
        const uint32_t conv = openConversation(Kind::Sms, "+39 000 000 0002", "Bob");
        receive(conv, kSms[r % 3], Via::Cellular);
    } else if (name == "lxmf") {
        const uint32_t conv = openConversation(Kind::Lxmf, kAlice, "Alice");
        receive(conv, kLx[r % 3], Via::LoRa);
    } else if (name == "call") {
        if (m_->call.state != CallState::Idle || st.modem != ModemState::Idle) {
            std::printf("[sim] call ignored: busy or modem not registered\n");
            return true;
        }
        Call& c = m_->call;
        c = Call{};
        c.state = CallState::Incoming;
        c.number = "+39 000 000 0001";
        c.name = nameForNumber(c.number);
        call_dir_ = CallDir::Incoming;
        call_answered_ = false;
        const uint32_t gen = ++call_gen_;
        std::printf("[modem] %u ms: RING / +CLIP (number hidden), RI pulse wakes the host\n[audio] ringtone + haptics\n",
                    unsigned(now_ms_));
        emit(Change::Call);
        after(kRingTimeoutMs, [this, gen] {
            if (gen == call_gen_ && m_->call.state == CallState::Incoming) endCall(true);
        });
    } else if (name == "memo") {
        // Incoming voice note in the first LXMF conversation (D21).
        for (auto& c : m_->conversations) {
            if (c.kind != Kind::Lxmf) continue;
            Message x;
            x.id = next_msg_++;
            x.time = now();
            x.via = Via::LoRa;
            x.audio_ms = 8000;
            c.messages.push_back(x);
            ++c.unread;
            std::printf("[memo] %u ms: voice note received in conversation %u\n", unsigned(now_ms_), unsigned(c.id));
            emit(Change::Message, c.id, x.id, true);
            emit(Change::Conversations);
            break;
        }
    } else if (rrcInject(name)) {
    } else if (name == "alert") {
        // Simulated public warning (D19). The message identifier 0 is a placeholder: the real IT-alert identifiers
        // come from the modem core once their source is confirmed.
        PublicWarning w;
        w.id = next_msg_++;
        w.message_id = 0;
        w.time = now();
        w.text = "TEST - simulated public warning. This is how an IT-alert cell broadcast would appear on Bothy.";
        m_->warnings.insert(m_->warnings.begin(), w);
        std::printf("[cbs] %u ms: public warning received (simulated)\n", unsigned(now_ms_));
        emit(Change::Warning);
    } else if (name == "hangup") {
        if (m_->call.state == CallState::Incoming) endCall(true);
        else endCall(false);
    } else if (name == "announce") {
        Announce a;
        char hash[33];
        std::snprintf(hash, sizeof hash, "%08x%08x%08x%08x", 0x0b07u + unsigned(r), 0x51a7u, 0xa11cu, unsigned(r) * 7919u);
        a.hash = hash;
        a.name = "Hiker " + std::to_string(r + 1);
        a.hops = uint8_t(1 + r % 4);
        a.heard = now();
        a.rssi = int16_t(-80 - (r * 7) % 40);
        a.snr = float(8 - r % 12);
        m_->mesh.announces.push_back(a);
        ++m_->mesh.paths;
        emit(Change::Mesh);
    } else if (name == "lora") {
        st.lora_ok = !st.lora_ok;
        emit(Change::Status);
    } else if (name == "hub") {
        hub_deaf_ = !hub_deaf_;
        st.hub_up = !hub_deaf_ && st.uplink != Uplink::None && !m_->settings.hub_host.empty();
        emit(Change::Status);
    } else if (name == "clock") {
        clock_off_ = !clock_off_;
        st.gnss_fix = !clock_off_;
        st.gnss_sats = clock_off_ ? 2 : 7;
        emit(Change::Status);
    } else if (name == "quiet") {
        quiet_ = !quiet_;
        lora_rx_ms_ = quiet_ ? 0 : now_ms_;
        emit(Change::Status);
    } else if (name == "service_busy") {
        service_busy_ = !service_busy_;
    } else if (name == "flush_fail") {
        flush_fails_ = true;
    } else if (name == "flush_stall") {
        flush_stalls_ = true;
    } else if (name == "rrc_dir_fail") {
        dir_fails_ = true;
    } else if (name == "battery") {
        st.battery_pct = int8_t(std::clamp(arg.empty() ? 8 : std::atoi(arg.c_str()), 0, 100));
        emit(Change::Status);
    } else if (name == "charge") {
        st.charging = !st.charging;
        emit(Change::Status);
    } else if (name == "tray") {
        // SIM and microSD share one tray (docs/08, inferred): pulling it removes both.
        tray_out_ = !tray_out_;
        if (tray_out_) {
            if (m_->call.state != CallState::Idle) endCall(false);
            st.storage_ok = false;
            if (m_->settings.modem_power) st.modem = ModemState::NoSim;
            st.signal_bars = -1;
            std::printf("[sd] tray removed: SD unmounted, SIM gone\n");
        } else {
            st.storage_ok = boot_.storage_ok;
            std::printf("[sd] tray inserted\n");
            if (m_->settings.modem_power && boot_.modem_ok) modemOn();
        }
        emit(Change::Status);
    } else {
        return false;
    }
    return true;
}
