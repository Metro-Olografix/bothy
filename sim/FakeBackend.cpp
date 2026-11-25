#include "FakeBackend.h"

#include "Features.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "Text.h"

using namespace bothy::model;
using bothy::ui::Alert;

// Logs follow the firmware rule (CLAUDE.md): never print phone numbers or message text.

namespace {

constexpr uint32_t kRingTimeoutMs = 20000;  // unanswered incoming call becomes a missed call
constexpr uint32_t kDrainEveryMs = 120000;  // -1 % battery (fake)
constexpr uint32_t kAnnounceEveryMs = 45000;

const char* const kIdentity = "5a3c9e1f2b7d4c8a9e0f1a2b3c4d5e6f";
const char* const kAnna = "a1b2c3d4e5f60718293a4b5c6d7e8f90";
const char* const kBase = "c0ffee00c0ffee00c0ffee00c0ffee00";
const char* const kGiulia = "9f8e7d6c5b4a39281706f5e4d3c2b1a0";
const char* const kRelay = "77e1d2c3b4a5968778695a4b3c2d1e0f";
const char* const kPn = "e0e1e2e3e4e5e6e7e8e9eaebecedeeef";

}  // namespace

int64_t FakeBackend::now() { return static_cast<int64_t>(std::time(nullptr)); }

void FakeBackend::after(uint32_t ms, std::function<void()> fn) {
    timers_.push_back({now_ms_ + ms, timer_seq_++, std::move(fn)});
}

void FakeBackend::emit(Change::What what, uint32_t conv, uint32_t msg, bool incoming) {
    pending_.push_back(Change{what, conv, msg, incoming});
}

bool FakeBackend::ipUp() const { return m_->status.data == DataState::Up || m_->status.wifi_connected; }

// ---------------------------------------------------------------- load

void FakeBackend::load(Model& m) {
    m_ = &m;
    const int64_t t = now();
    Status& st = m.status;
    st.storage_ok = boot_.storage_ok;
    st.lora_ok = boot_.lora_ok;
    st.modem = boot_.modem_ok ? ModemState::Registering : ModemState::Error;
    st.battery_pct = 87;

    m.mesh.identity_hash = kIdentity;
    m.mesh.lora_summary = "868.000 MHz, BW 125 kHz, SF 8, CR 4/5 (D9; simulated radio)";
    m.mesh.last_announce = t - 600;
    m.mesh.paths = 5;

    if (cfg_.seed) {
#if BOTHY_FEATURE_GATEWAY
        m.settings.gateway_accepted = true;
        m.settings.bridge_telegram = true;
        m.settings.bridge_signal = true;
#endif
        m.mesh.propagation_node = "Valley PN";
        m.mesh.last_sync = t - 3 * 3600;

        m.contacts = {
            {1, "Anna", "+39 000 000 0001", kAnna},
            {2, "Base camp", "", kBase},
            {3, "Marco", "+39 000 000 0002", ""},
            {4, "Giulia", "+39 000 000 0003", kGiulia},
        };

        auto conv = [&](uint32_t id, Kind k, Service s, const char* title, const char* addr, bool fav) {
            Conversation c;
            c.id = id;
            c.kind = k;
            c.service = s;
            c.title = title;
            c.address = addr;
            c.favourite = fav;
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
        Conversation base = conv(1, Kind::Lxmf, Service::None, "Base camp", kBase, false);
        base.messages.push_back(msg(false, "Welcome to the mesh. I echo whatever you send me (simulator bot).", 7200, Via::LoRa));
        Conversation marco = conv(2, Kind::Sms, Service::None, "Marco", "+39 000 000 0002", false);
        marco.messages.push_back(msg(false, "Are you coming up on Saturday?", 90000, Via::Cellular));
        marco.messages.push_back(msg(true, "Yes, if the weather holds", 89000, Via::Cellular));
        marco.messages.back().state = Delivery::Sent;
        Conversation anna = conv(3, Kind::Lxmf, Service::None, "Anna", kAnna, false);
        anna.messages.push_back(msg(true, "Where are you now?", 1500, Via::LoRa));
        anna.messages.push_back(msg(false, "Reached the hut, signal is good here. Città, perché: accents fold to ASCII.", 1200, Via::LoRa));
        anna.unread = 1;
        Conversation luca = conv(4, Kind::Bridged, Service::Telegram, "Luca", "11aa22bb33cc44dd55ee66ff77889900", true);
        luca.messages.push_back(msg(false, "Train is late, see you at 10", 10800, Via::LoRa));
        Conversation fam = conv(5, Kind::Bridged, Service::Signal, "Family", "0099887766554433221100ffeeddccbb", false);
        fam.messages.push_back(msg(false, "[photo 1.2 MB]", 80000, Via::Lte));
        fam.messages.push_back(msg(false, "Dinner on Sunday?", 79000, Via::Lte));
#if BOTHY_FEATURE_GATEWAY
        m.conversations = {base, marco, anna, luca, fam};
#else
        (void)luca;
        (void)fam;
        m.conversations = {base, marco, anna};  // no bridged chats: the gateway is deferred (D1)
#endif

        CallLogEntry missed;
        missed.number = "+39 000 000 0002";
        missed.name = "Marco";
        missed.dir = CallDir::Missed;
        missed.time = t - 20000;
        CallLogEntry out;
        out.number = "+39 000 000 0001";
        out.name = "Anna";
        out.dir = CallDir::Outgoing;
        out.time = t - 3 * 86400;
        out.duration_s = 252;
        m.call_log = {missed, out};

        Note n;
        n.id = 1;
        n.title = "Packing list";
        n.body = "headlamp\nspare batteries\npaper map\nwater filter";
        n.modified = t - 86400;
        m.notes = {n};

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
            ann("Anna", kAnna, 2, 1300, -108, 1.25f, false),
            ann("Valley PN", kPn, 1, 900, -97, 5.0f, true),
            ann("Ridge relay", kRelay, 1, 60, -85, 9.0f, false),
            ann("Giulia", kGiulia, 3, 5400, -115, -3.5f, false),
        };
    }
    applied_ = m.settings;
    m.mesh.tcp_up = false;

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
        last_drain_ms_ = last_announce_ms_ = last_auto_sync_ms_ = now_ms;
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

    Status& st = m_->status;
    if (now_ms - last_drain_ms_ >= kDrainEveryMs) {
        last_drain_ms_ = now_ms;
        if (st.charging && st.battery_pct < 100) ++st.battery_pct;
        else if (!st.charging && st.battery_pct > 5) --st.battery_pct;
        emit(Change::Status);
    }
    if (st.lora_ok && now_ms - last_announce_ms_ >= kAnnounceEveryMs && !m_->mesh.announces.empty()) {
        last_announce_ms_ = now_ms;
        Announce& a = m_->mesh.announces[size_t(rot_++) % m_->mesh.announces.size()];
        a.heard = now();
        emit(Change::Mesh);
    }
    const uint16_t every = m_->settings.sync_every_min;
    if (every && m_->settings.data_mode != DataMode::Off && now_ms - last_auto_sync_ms_ >= every * 60000u) {
        last_auto_sync_ms_ = now_ms;
        std::printf("[data] %u ms: timed sync\n", unsigned(now_ms));
        syncNow();
    }

    out.insert(out.end(), pending_.begin(), pending_.end());
    pending_.clear();
}

// ---------------------------------------------------------------- security

bool FakeBackend::unlock(const std::string& pin) {
    const bool ok = pin == cfg_.pin;
    std::printf("[sec] %u ms: unlock %s\n", unsigned(now_ms_), ok ? "ok" : "rejected");
    return ok;
}

void FakeBackend::locked() {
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

void FakeBackend::sendMessage(uint32_t conv, const std::string& text) {
    Conversation* c = m_->conversation(conv);
    if (!c) return;
    Message x;
    x.id = next_msg_++;
    x.outgoing = true;
    x.text = bothy::text::sanitizeUntrusted(text);
    x.time = now();
    x.state = Delivery::Sending;
    x.via = c->kind == Kind::Sms ? Via::Cellular : Via::LoRa;
    c->messages.push_back(x);
    emit(Change::Message, conv, x.id);
    emit(Change::Conversations);
    std::printf("[msg] %u ms: send in conversation %u (%zu bytes)\n", unsigned(now_ms_), unsigned(conv), text.size());
    deliverOutgoing(conv, x.id);
}

void FakeBackend::deliverOutgoing(uint32_t conv, uint32_t id) {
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
        case Kind::Lxmf:
        case Kind::Bridged: {
            const bool over_lora = c->kind == Kind::Lxmf || c->favourite;
            Via via = Via::LoRa;
            if (!over_lora || (ipUp() && m_->mesh.tcp_up && c->kind == Kind::Lxmf)) {
                if (!ipUp()) {
                    // Bridged chat that is not a LoRa favourite: waits for the next LTE/Wi-Fi sync.
                    setState(conv, id, Delivery::Queued, Via::Lte);
                    if (s.data_mode != DataMode::Off) syncNow();
                    return;
                }
                via = m_->status.wifi_connected ? Via::Wifi : Via::Lte;
            } else {
                if (!m_->status.lora_ok) {
                    setState(conv, id, Delivery::Failed, Via::LoRa);
                    return;
                }
                if (!s.lora_tx) {
                    setState(conv, id, Delivery::Queued, Via::LoRa);  // sent when LoRa TX is back on
                    return;
                }
            }
            setState(conv, id, Delivery::Sending, via);
            after(1200, [this, conv, id, via, fail] {
                setState(conv, id, fail ? Delivery::Failed : Delivery::Sent, via);
                if (fail) return;
                after(3000, [this, conv, id, via] { setState(conv, id, Delivery::Delivered, via); });
            });
            if (c->address == kBase && !fail) {
                const std::string echo = "Echo: " + x->text.substr(0, 80);
                after(7000, [this, conv, echo] { receive(conv, echo, Via::LoRa); });
            }
            return;
        }
    }
}

void FakeBackend::markRead(uint32_t conv) {
    if (Conversation* c = m_->conversation(conv); c && c->unread) {
        c->unread = 0;
        emit(Change::Conversations);
    }
}

void FakeBackend::setFavourite(uint32_t conv, bool fav) {
    if (Conversation* c = m_->conversation(conv)) {
        c->favourite = fav;
        std::printf("[gw] %u ms: conversation %u relayed over LoRa: %s\n", unsigned(now_ms_), unsigned(conv), fav ? "yes" : "no");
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
    if (m_->status.data == DataState::Up) {
        // CSFB: whether the PDP context survives a 2G voice call is unverified (docs/09 Q18).
        m_->status.data = DataState::Suspended;
        emit(Change::Status);
    }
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
    if (m_->status.data == DataState::Suspended) {
        m_->status.data = DataState::Up;
        emit(Change::Status);
    }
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

// ---------------------------------------------------------------- data, gateway, mesh

void FakeBackend::dataUp(std::function<void()> then) {
    Status& st = m_->status;
    if (st.data == DataState::Up) {
        then();
        return;
    }
    if (data_busy_) return;
    data_busy_ = true;
    st.data = DataState::Attaching;
    std::printf("[data] %u ms: attaching (PPP over CMUX, simulated)\n", unsigned(now_ms_));
    emit(Change::Status);
    after(2500, [this, then] {
        data_busy_ = false;
        if (m_->status.modem != ModemState::Idle) {
            m_->status.data = DataState::Off;
            emit(Change::Status);
            return;
        }
        m_->status.data = DataState::Up;
        m_->mesh.tcp_up = m_->settings.reticulum_over_lte;
        std::printf("[data] %u ms: ppp up\n", unsigned(now_ms_));
        emit(Change::Status);
        emit(Change::Mesh);
        then();
    });
}

void FakeBackend::dataDown() {
    if (m_->status.data == DataState::Off) return;
    m_->status.data = DataState::Off;
    m_->mesh.tcp_up = m_->status.wifi_connected && m_->settings.reticulum_over_lte;
    std::printf("[data] %u ms: ppp closed, modem may sleep again\n", unsigned(now_ms_));
    emit(Change::Status);
    emit(Change::Mesh);
}

void FakeBackend::gatewaySync() {
    // Held bridged messages arrive; queued outgoing bridged messages leave.
    for (auto& [conv, text] : gateway_held_) receive(conv, text, ipUp() && m_->status.wifi_connected ? Via::Wifi : Via::Lte);
    gateway_held_.clear();
    for (auto& c : m_->conversations)
        for (auto& x : c.messages)
            if (x.outgoing && x.state == Delivery::Queued && c.kind == Kind::Bridged) deliverOutgoing(c.id, x.id);
    if (m_->settings.reticulum_over_lte) {
        m_->mesh.last_sync = now();
        emit(Change::Mesh);
    }
    std::printf("[gw] %u ms: sync done\n", unsigned(now_ms_));
}

void FakeBackend::syncNow() {
    if (m_->status.wifi_connected) {
        after(1500, [this] { gatewaySync(); });
        return;
    }
    if (m_->status.modem != ModemState::Idle || m_->settings.data_mode == DataMode::Off) {
        std::printf("[data] %u ms: sync skipped (modem not ready or data off)\n", unsigned(now_ms_));
        return;
    }
    dataUp([this] {
        after(2000, [this] {
            gatewaySync();
            if (m_->settings.data_mode == DataMode::OnDemand && m_->call.state == CallState::Idle)
                after(2000, [this] {
                    if (m_->settings.data_mode != DataMode::StayOnline) dataDown();
                });
        });
    });
}

void FakeBackend::announce() {
    m_->mesh.last_announce = now();
    std::printf("[lora] %u ms: announce sent\n", unsigned(now_ms_));
    emit(Change::Mesh);
}

void FakeBackend::syncPropagation() {
    std::printf("[lxmf] %u ms: propagation node sync requested\n", unsigned(now_ms_));
    after(3000, [this] {
        m_->mesh.last_sync = now();
        emit(Change::Mesh);
        if (pn_delivered_ || !cfg_.seed) return;
        pn_delivered_ = true;
        const uint32_t conv = openConversation(Kind::Lxmf, kGiulia, "Giulia");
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
        if (m_->settings.data_mode == DataMode::StayOnline) dataUp([] {});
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
            dataDown();
            st.modem = ModemState::Off;
            st.signal_bars = -1;
            std::printf("[modem] %u ms: AT+CPOF, rail off (kill switch)\n", unsigned(now_ms_));
        } else if (boot_.modem_ok) {
            modemOn();
        }
    }
    if (old.gnss_power != s.gnss_power) {
        if (s.gnss_power) {
            st.gnss = GnssState::Searching;
            st.sats_seen = 3;
            st.sats_used = 0;
            after(3000, [this] {
                if (m_->status.gnss != GnssState::Searching) return;
                m_->status.sats_seen = 8;
                m_->status.sats_used = 3;
                emit(Change::Status);
            });
            after(9000, [this] {
                if (m_->status.gnss != GnssState::Searching) return;
                Status& g = m_->status;
                g.gnss = GnssState::Fix;
                g.sats_seen = 11;
                g.sats_used = 9;
                g.lat = 46.06850;  // fake position (Dolomites), not anybody's location
                g.lon = 11.12110;
                g.alt_m = 1820;
                g.hacc_m = 5;
                emit(Change::Status);
            });
        } else {
            st.gnss = GnssState::Off;
        }
    }
    if (old.data_mode != s.data_mode) {
        if (s.data_mode == DataMode::StayOnline && st.modem == ModemState::Idle) dataUp([] {});
        else if (s.data_mode == DataMode::Off) dataDown();
        else if (s.data_mode == DataMode::OnDemand && old.data_mode == DataMode::StayOnline) dataDown();
    }
    if (old.wifi != s.wifi) {
        if (s.wifi) {
            after(2000, [this] {
                if (!m_->settings.wifi) return;
                m_->status.wifi_connected = true;
                m_->mesh.tcp_up = m_->settings.reticulum_over_lte;
                emit(Change::Status);
                emit(Change::Mesh);
            });
        } else {
            st.wifi_connected = false;
            m_->mesh.tcp_up = st.data == DataState::Up && s.reticulum_over_lte;
        }
    }
    if (old.reticulum_over_lte != s.reticulum_over_lte) {
        m_->mesh.tcp_up = s.reticulum_over_lte && ipUp();
        emit(Change::Mesh);
    }
    if (!old.lora_tx && s.lora_tx) {
        for (auto& c : m_->conversations)
            for (auto& x : c.messages)
                if (x.outgoing && x.state == Delivery::Queued && x.via == Via::LoRa) deliverOutgoing(c.id, x.id);
    }
    if (old.frontlight != s.frontlight) setFrontlight(s.frontlight);
    emit(Change::Status);
}

void FakeBackend::saveContact(const Contact& c) {
    std::printf("[store] %u ms: contact %u saved (/bothy/contacts, encrypted on the device)\n", unsigned(now_ms_), unsigned(c.id));
}

void FakeBackend::saveNote(const Note& n) {
    std::printf("[store] %u ms: note %u saved (/bothy/apps/notes/)\n", unsigned(now_ms_), unsigned(n.id));
}

void FakeBackend::deleteNote(uint32_t id) {
    std::printf("[store] %u ms: note %u deleted\n", unsigned(now_ms_), unsigned(id));
}

void FakeBackend::alert(Alert a) {
    const char* what = a == Alert::Message ? "message" : a == Alert::MissedCall ? "missed call" : "low battery";
    std::printf("[haptic] %u ms: buzz (%s)\n", unsigned(now_ms_), what);
}

void FakeBackend::setFrontlight(uint8_t level) {
    std::printf("[pwr] %u ms: front light level %u\n", unsigned(now_ms_), unsigned(level));
}

// ---------------------------------------------------------------- the outside world

const char* FakeBackend::injectHelp() {
    return "sms, call, lxmf, bridged, memo, alert, hangup, announce, battery=N, charge, tray, gnss";
}

bool FakeBackend::inject(const std::string& name, const std::string& arg) {
    static const char* const kSms[] = {"Running late, start without me", "Weather turns tomorrow afternoon",
                                       "Call me when you're down"};
    static const char* const kLx[] = {"Snow on the north side, take crampons", "I see you on the ridge",
                                      "Back at the hut by six"};
    const int r = rot_++;
    Status& st = m_->status;
    if (name == "sms") {
        if (st.modem != ModemState::Idle) {
            std::printf("[sim] sms ignored: modem not registered\n");
            return true;
        }
        const uint32_t conv = openConversation(Kind::Sms, "+39 000 000 0002", "Marco");
        receive(conv, kSms[r % 3], Via::Cellular);
    } else if (name == "lxmf") {
        const uint32_t conv = openConversation(Kind::Lxmf, kAnna, "Anna");
        receive(conv, kLx[r % 3], Via::LoRa);
    } else if (name == "bridged" && !BOTHY_FEATURE_GATEWAY) {
        std::printf("[gw] bridged event ignored: the messenger gateway is deferred (D1, BOTHY_FEATURE_GATEWAY=0)\n");
    } else if (name == "bridged") {
        uint32_t conv = 0;
        for (const auto& c : m_->conversations)
            if (c.kind == Kind::Bridged) conv = conv ? conv : c.id;
        if (!conv) conv = openConversation(Kind::Bridged, "11aa22bb33cc44dd55ee66ff77889900", "Luca");
        Conversation* c = m_->conversation(conv);
        if (c->service == Service::None) c->service = Service::Telegram;
        const std::string text = r % 2 ? "[voice note 0:12] (not relayed)" : "Bridged message from the gateway";
        // Rotate through bridged chats so both favourites and LTE-only chats get traffic.
        std::vector<uint32_t> bridged;
        for (const auto& x : m_->conversations)
            if (x.kind == Kind::Bridged) bridged.push_back(x.id);
        conv = bridged[size_t(r) % bridged.size()];
        c = m_->conversation(conv);
        if (c->favourite) {
            receive(conv, text, Via::LoRa);
        } else if (ipUp()) {
            receive(conv, text, st.wifi_connected ? Via::Wifi : Via::Lte);
        } else {
            gateway_held_.push_back({conv, text});
            std::printf("[gw] message held on the gateway until the next LTE/Wi-Fi sync\n");
        }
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
        if (st.data == DataState::Up) {
            st.data = DataState::Suspended;
            emit(Change::Status);
        }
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
            dataDown();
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
    } else if (name == "gnss") {
        if (st.gnss == GnssState::Off) {
            std::printf("[sim] gnss: turn it on in Settings > Privacy or the GPS app first\n");
            return true;
        }
        st.gnss = st.gnss == GnssState::Fix ? GnssState::Searching : GnssState::Fix;
        if (st.gnss == GnssState::Fix) {
            st.sats_used = 9;
            st.sats_seen = 11;
            st.lat = 46.06850;
            st.lon = 11.12110;
            st.alt_m = 1820;
            st.hacc_m = 5;
        }
        emit(Change::Status);
    } else {
        return false;
    }
    return true;
}
