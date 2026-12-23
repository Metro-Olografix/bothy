// FakeRrc — FakeBackend's scripted RRC hub (D31), so the RRC app can be built and checked on the desktop.
//
// Deterministic, like the rest of FakeBackend. Two hubs are "heard": "Base camp RRC" (TCP) and "Valley relay"
// (LoRa, 2 hops). Connecting walks the session phases the core reports (Finding → Connecting → Identifying →
// Greeting → Online); the directory lists three rooms; joining takes a moment and loads a few stored lines. A line
// sent with "fail" in it fails; every other line is confirmed by the hub, and in "hut" a bot answers.
// Events: rrc (an incoming line in a joined room, the open one first), rrc_drop (connection lost, then back),
// rrc_connect (connect to Base camp, as if tapped: D32 never connects at boot).
#include "FakeBackend.h"

#include <cstdio>

#include "Text.h"

using namespace bothy::model;

namespace {

constexpr const char* kBaseCamp = "7039005a0c3de945a5e6be383cdc3c60";
constexpr const char* kValley = "c0ffee00c0ffee00c0ffee00c0ffee00";

struct Topic {
    const char* room;
    const char* topic;
};
constexpr Topic kDirectory[] = {
    {"hut", "Who is at the hut tonight"},
    {"weather", "Forecasts and what you see outside"},
    {"radio", "LoRa, antennas, nodes"},
};

constexpr const char* kChatter[] = {
    "Fog on the pass, slow going",
    "Anyone heading down before dark?",
    "Stove fixed, tea in ten minutes",
};

}  // namespace

RrcRoom* FakeBackend::rrcRoom(const std::string& name) {
    for (auto& r : m_->rrc.rooms)
        if (r.name == name) return &r;
    return nullptr;
}

void FakeBackend::rrcLoad() {
    Rrc& r = m_->rrc;
    r = Rrc{};
    r.nickname = "Bothy";
    RrcHub a;
    a.address = kBaseCamp;
    a.name = "Base camp RRC";
    a.route = "TCP";
    a.hops = 2;
    a.heard = true;
    a.saved = cfg_.seed;
    RrcHub b;
    b.address = kValley;
    b.name = "Valley relay";
    b.route = "LoRa";
    b.hops = 2;
    b.heard = true;
    r.hubs = {a, b};
    // D32: no session at boot; the user connects from the Rooms app.
}

void FakeBackend::rrcPhase(RrcPhase p, const char* notice) {
    m_->rrc.phase = p;
    if (notice) m_->rrc.notice = notice;
    emit(Change::Rrc);
}

void FakeBackend::rrcShowRoom() {
    Rrc& r = m_->rrc;
    r.lines.clear();
    for (const auto& rl : rrc_lines_)
        if (rl.room == r.open_room) r.lines = rl.lines;
    if (RrcRoom* room = rrcRoom(r.open_room); room && !locked_ && at_newest_) room->unread = 0;
}

void FakeBackend::rrcAdd(const std::string& room, RrcLine line, bool incoming) {
    line.id = rrc_next_line_++;
    RrcRoomLines* target = nullptr;
    for (auto& rl : rrc_lines_)
        if (rl.room == room) target = &rl;
    if (!target) {
        rrc_lines_.push_back({room, {}});
        target = &rrc_lines_.back();
    }
    target->lines.push_back(line);
    Rrc& r = m_->rrc;
    if (room == r.open_room) {
        r.lines = target->lines;
        // Behind the lock screen, or below what the reader has on screen: not read.
        if (RrcRoom* rm = rrcRoom(room); rm && incoming && (locked_ || !at_newest_)) ++rm->unread;
        emit(Change::RrcLines, 0, line.id, incoming && at_newest_);
        if (incoming && !at_newest_) emit(Change::Rrc, 0, 0, true);  // as the firmware's RrcBridge
    } else if (incoming) {
        if (RrcRoom* rm = rrcRoom(room)) ++rm->unread;
        emit(Change::Rrc, 0, 0, true);
    }
}

void FakeBackend::rrcConnect(const std::string& hub) {
    Rrc& r = m_->rrc;
    const uint32_t gen = ++rrc_gen_;
    for (auto& h : r.hubs) h.active = false;
    r.rooms.clear();
    r.directory.clear();
    r.lines.clear();
    r.sending = false;
    if (hub.empty()) {
        r.hub.clear();
        r.hub_name.clear();
        rrcPhase(RrcPhase::Off, "Disconnected");
        std::printf("[rrc] %u ms: disconnected\n", unsigned(now_ms_));
        return;
    }
    r.hub = hub;
    r.hub_name = "Hub " + hub.substr(0, 6);
    for (auto& h : r.hubs)
        if (h.address == hub) {
            h.active = true;
            r.hub_name = h.name;
        }
    std::printf("[rrc] %u ms: connect %s\n", unsigned(now_ms_), hub.c_str());
    rrcPhase(RrcPhase::Finding, "");
    if (hub != kBaseCamp) {  // only Base camp answers; the rest stay unreachable and retry
        after(4000, [this, gen] {
            if (gen == rrc_gen_) rrcPhase(RrcPhase::Recovering, "Hub unavailable; reconnecting");
        });
        return;
    }
    after(600, [this, gen] { if (gen == rrc_gen_) rrcPhase(RrcPhase::Connecting, nullptr); });
    after(1200, [this, gen] { if (gen == rrc_gen_) rrcPhase(RrcPhase::Identifying, nullptr); });
    after(1700, [this, gen] { if (gen == rrc_gen_) rrcPhase(RrcPhase::Greeting, nullptr); });
    after(2200, [this, gen] {
        if (gen != rrc_gen_) return;
        // Rooms joined in an earlier session come back as saved, then rejoin.
        if (rrc_lines_.empty()) {
            RrcLine l;
            l.nick = "dave / 3fa01c22e9b1";
            l.text = "Hut is open, wood is dry";
            l.time = now() - 3600;
            rrc_lines_.push_back({"hut", {l}});
        }
        for (const auto& rl : rrc_lines_) {
            RrcRoom room;
            room.name = rl.room;
            room.state = RrcRoomState::Joined;
            for (const auto& t : kDirectory)
                if (rl.room == t.room) room.topic = t.topic;
            m_->rrc.rooms.push_back(room);
        }
        rrcPhase(RrcPhase::Online, "Connected");
        rrcDirectory();
    });
}

void FakeBackend::rrcSaveHub(const std::string& hub, bool saved) {
    for (auto& h : m_->rrc.hubs)
        if (h.address == hub) h.saved = saved;
    emit(Change::Rrc);
}

void FakeBackend::rrcNickname(const std::string& nick) {
    if (nick.empty() || nick.size() > 32) {
        m_->rrc.notice = "Check the entered value";
    } else {
        m_->rrc.nickname = nick;
    }
    emit(Change::Rrc);
}

void FakeBackend::rrcDirectory() {
    Rrc& r = m_->rrc;
    std::printf("[rrc] %u ms: directory requested\n", unsigned(now_ms_));
    if (!r.online()) {
        r.notice = "Hub unavailable";
        emit(Change::Rrc);
        return;
    }
    r.directory_pending = true;
    emit(Change::Rrc);
    const uint32_t gen = rrc_gen_;
    after(900, [this, gen] {
        if (gen != rrc_gen_) return;
        Rrc& rr = m_->rrc;
        if (dir_fails_) {
            dir_fails_ = false;
            rr.directory_pending = false;
            rr.directory_problem = rr.directory.empty() ? "The hub did not send its list. Tap Refresh."
                                                        : "No answer to the refresh: this list may be old.";
            emit(Change::Rrc);
            return;
        }
        rr.directory_problem.clear();
        rr.directory.clear();
        for (const auto& t : kDirectory) rr.directory.push_back({t.room, t.topic});
        rr.directory_pending = false;
        emit(Change::Rrc);
    });
}

void FakeBackend::rrcJoin(const std::string& typed, bool join) {
    const std::string room = bothy::text::roomName(typed);  // as the core
    Rrc& r = m_->rrc;
    if (!r.online() || room.empty()) {
        r.notice = room.empty() ? "Check the entered value" : "Hub unavailable";
        emit(Change::Rrc);
        return;
    }
    RrcRoom* rm = rrcRoom(room);
    if (!join) {
        if (rm) rm->state = RrcRoomState::Saved;
        emit(Change::Rrc);
        return;
    }
    if (!rm) {
        r.rooms.push_back(RrcRoom{});
        rm = &r.rooms.back();
        rm->name = room;
        for (const auto& t : kDirectory)
            if (room == t.room) rm->topic = t.topic;
    }
    rm->state = RrcRoomState::Joining;
    rm->problem.clear();
    emit(Change::Rrc);
    const uint32_t gen = rrc_gen_;
    after(800, [this, gen, room] {
        if (gen != rrc_gen_) return;
        RrcRoom* j = rrcRoom(room);
        if (!j) return;
        j->state = RrcRoomState::Joined;
        emit(Change::Rrc);
    });
}

void FakeBackend::rrcOpenRoom(const std::string& room) {
    if (room != m_->rrc.open_room) std::printf("[rrc] %u ms: open room '%s'\n", unsigned(now_ms_), room.c_str());
    if (room != m_->rrc.open_room) at_newest_ = true;
    m_->rrc.open_room = room;
    rrcShowRoom();
    emit(Change::RrcLines);
    emit(Change::Rrc);  // unread of that room went to 0
}

void FakeBackend::rrcClearHistory(const std::string& room) {
    std::printf("[rrc] %u ms: clear history of '%s'\n", unsigned(now_ms_), room.c_str());
    for (auto& rl : rrc_lines_)
        if (rl.room == room) rl.lines.clear();
    if (m_->rrc.open_room == room) {
        rrcShowRoom();
        emit(Change::RrcLines);
    }
    emit(Change::Rrc);
}

bool FakeBackend::rrcSend(const std::string& text, std::string& why) {
    Rrc& r = m_->rrc;
    std::printf("[rrc] %u ms: send %u bytes to %s\n", unsigned(now_ms_), unsigned(text.size()), r.open_room.c_str());
    const RrcRoom* rm = r.room(r.open_room);
    if (!r.online() || !rm || rm->state != RrcRoomState::Joined || r.sending || text.empty()) {
        why = !r.online() ? "Hub unavailable" : "Join this channel first";
        return false;
    }
    if (text.size() > r.body_limit || service_busy_) {
        why = service_busy_ ? "Busy; try again" : "Too long for this hub or radio packet";
        return false;
    }
    RrcLine l;
    l.outgoing = true;
    l.nick = r.nickname + " / 6cb2287aedba";
    l.text = text;
    l.time = now();
    l.state = Delivery::Sending;
    const std::string room = r.open_room;
    rrcAdd(room, l, false);
    const uint32_t id = rrc_next_line_ - 1;
    r.sending = true;
    emit(Change::Rrc);
    const uint32_t gen = rrc_gen_;
    const bool fails = text.find("fail") != std::string::npos;
    after(1200, [this, gen, room, id, fails] {
        if (gen != rrc_gen_) return;
        for (auto& rl : rrc_lines_)
            if (rl.room == room)
                for (auto& x : rl.lines)
                    if (x.id == id) x.state = fails ? Delivery::Failed : Delivery::Delivered;
        Rrc& rr = m_->rrc;
        rr.sending = false;
        if (fails) {
            ++rr.send_refused;
            rr.send_error = "The hub did not take it";
        }
        if (rr.open_room == room) rrcShowRoom();
        emit(Change::RrcLines, 0, id, false);
        emit(Change::Rrc);
        if (!fails && room == "hut")
            after(2500, [this, gen, room] {
                if (gen != rrc_gen_) return;
                RrcLine reply;
                reply.nick = "hutbot / 9d1e0b7a44c2";
                reply.text = "Noted. Beds left tonight: 3";
                reply.time = now();
                rrcAdd(room, reply, true);
            });
    });
    return true;
}

bool FakeBackend::rrcInject(const std::string& name) {
    Rrc& r = m_->rrc;
    if (name == "rrc") {
        std::string room = r.open_room;
        if (room.empty())
            for (const auto& rm : r.rooms)
                if (rm.state == RrcRoomState::Joined) {
                    room = rm.name;
                    break;
                }
        if (room.empty() || !r.online()) {
            std::printf("[sim] rrc ignored: no joined room\n");
            return true;
        }
        RrcLine l;
        l.nick = "erin / 51c3aa0f7d20";
        l.text = kChatter[rrc_rot_++ % 3];
        l.time = now();
        rrcAdd(room, l, true);
        return true;
    }
    if (name == "rrc_connect") {
        rrcConnect(kBaseCamp);
        return true;
    }
    if (name == "rrc_drop") {
        if (!r.online()) return true;
        const uint32_t gen = ++rrc_gen_;
        for (auto& rm : r.rooms)
            if (rm.state == RrcRoomState::Joined) rm.state = RrcRoomState::Recovering;
        rrcPhase(RrcPhase::Recovering, "Connection lost; reconnecting");
        after(3000, [this, gen] {
            if (gen != rrc_gen_) return;
            for (auto& rm : m_->rrc.rooms)
                if (rm.state == RrcRoomState::Recovering) rm.state = RrcRoomState::Joined;
            rrcPhase(RrcPhase::Online, "Connected");
        });
        return true;
    }
    return false;
}
