// RrcBridge — see RrcBridge.h. Command and query shapes follow ratspeak-handheld 2e91b8ed
// src/ui/lvgl/screens/LvRrcChat.inc / LvRrcBrowser.inc (Reticulum License), without ratspeak's durable drafts: Bothy's
// composer keeps the text until the send settles.
#include "app/RrcBridge.h"

#include <Arduino.h>
#include <Preferences.h>

#include <algorithm>
#include <cstring>

#include "Text.h"
#include "app/Mesh.h"
#include "protocol/RrcTypes.h"
#include "runtime/ServiceClient.h"
#include "storage/Hex.h"
#include "storage/RrcRecord.h"

namespace bothy::fw {
namespace {

namespace core = handheld::rrc;
using handheld::Outcome;
using handheld::Result;

constexpr const char* kNs = "bothy_rrc";
constexpr uint32_t kHubsEveryMs = 5000;    // hub list (ages, routes) while nothing else changes

std::string hex16(const uint8_t id[16]) {
    char out[33];
    handheld::storage::encodeHex(id, 16, out);
    return out;
}

bool parse16(const std::string& hex, uint8_t out[16]) {
    return hex.size() == 32 && handheld::storage::decodeHex(hex.data(), 32, out, 16);
}

std::string clean(const char* s, size_t max) { return text::sanitizeUntrusted(std::string(s, strnlen(s, max)), max); }

const char* routeName(core::HubRoute r) {
    switch (r) {
    case core::HubRoute::LoRa: return "LoRa";
    case core::HubRoute::Tcp: return "TCP";
    case core::HubRoute::LocalWifi: return "LAN";
    case core::HubRoute::AccessPoint: return "AP";
    default: return "";
    }
}

model::Delivery lineState(uint8_t status) {
    using S = handheld::storage::rrc::Status;
    switch (S(status)) {
    case S::Received: return model::Delivery::Received;
    case S::Pending: return model::Delivery::Sending;
    case S::Unconfirmed:
    case S::Transmitted: return model::Delivery::Sent;
    case S::Confirmed: return model::Delivery::Delivered;
    case S::Failed: return model::Delivery::Failed;
    }
    return model::Delivery::Sent;
}

handheld::ServiceClient& client() { return mesh::client(); }

std::string rejoinKey(const std::string& hub) { return "j" + hub.substr(0, 14); }  // NVS keys: 15 characters

}  // namespace

// D32: a session is opened only by the user, never at boot (power). Builds of 2026-12-09 stored the last hub in
// NVS "bothy_rrc" to reconnect to it; that key is dropped once so nothing reads it by mistake later.
void RrcBridge::begin() {
    Preferences p;
    if (p.begin(kNs, false)) {
        if (p.isKey("hub")) p.remove("hub");
        p.end();
    }
}

void RrcBridge::command(uint8_t action, const std::string& room, const std::string& body, bool track_send) {
    if (!mesh::running()) return;
    const auto& s = client().status().rrc;
    core::Command c;
    c.action = core::Action(action);
    c.generation = s.generation;
    std::memcpy(c.hub, s.hub, 16);
    std::strncpy(c.room, room.c_str(), sizeof c.room - 1);
    const uint32_t serial = track_send ? ++send_serial_ : 0;
    const uint32_t id = client().rrcCommand(
        c, reinterpret_cast<const uint8_t*>(body.data()), body.size(),
        [this, track_send, serial, action](const Result& r) {
            if (track_send && serial != send_serial_) return;
            if (r.outcome == Outcome::Ok) {
                if (track_send) send_saved_ = true;
                return;
            }
            std::string e = core::codeName(core::Code(r.next));
            if (e.empty()) e = "Hub action failed";
            if (action == uint8_t(core::Action::Directory)) dir_refused_ = true;
            if (track_send) {
                send_error_ = e;  // the Rooms app gives the text back
                send_done_ = true;
            } else {
                error_ = e;
            }
        },
        true);
    if (!id) {
        if (action == uint8_t(core::Action::Directory)) dir_refused_ = true;
        if (!track_send) error_ = "Busy; try again";  // send() reports its own
    } else if (track_send) {
        send_id_ = id;
    }
}

void RrcBridge::connect(const std::string& hub) {
    if (hub.empty()) {
        command(uint8_t(core::Action::Disconnect), "", "");
        return;
    }
    uint8_t addr[16];
    if (!parse16(hub, addr) || !mesh::running()) return;
    core::Command c;
    c.action = core::Action::Connect;
    c.generation = client().status().rrc.generation;
    std::memcpy(c.hub, addr, 16);
    client().rrcCommand(c, nullptr, 0, [this](const Result& r) {
        if (r.outcome != Outcome::Ok) error_ = core::codeName(core::Code(r.next));
    }, true);
    Serial.printf("[rrc] connect %s\n", hub.c_str());
}

void RrcBridge::saveHub(const std::string& hub, bool saved) {
    uint8_t addr[16];
    if (!parse16(hub, addr) || !mesh::running()) return;
    core::Command c;
    c.action = saved ? core::Action::SaveHub : core::Action::ForgetHub;
    c.generation = client().status().rrc.generation;
    std::memcpy(c.hub, addr, 16);
    client().rrcCommand(c, nullptr, 0, [this](const Result& r) {
        if (r.outcome != Outcome::Ok) error_ = core::codeName(core::Code(r.next));
        hubs_wanted_ = true;
    }, true);
}

void RrcBridge::nickname(const std::string& nick) { command(uint8_t(core::Action::Nickname), "", nick); }
void RrcBridge::directory() {
    dir_asked_ = true;
    dir_refused_ = false;
    command(uint8_t(core::Action::Directory), "", "");
}
void RrcBridge::join(const std::string& room, bool j) {
    if (!j) {
        rejoin_queue_.erase(std::remove(rejoin_queue_.begin(), rejoin_queue_.end(), room), rejoin_queue_.end());
        if (rejoin_.remove(room)) storeRejoin();
    }
    command(uint8_t(j ? core::Action::Join : core::Action::Leave), room, "");
    rooms_wanted_ = true;
}

void RrcBridge::openRoom(const std::string& room) {
    if (room == room_) return;
    room_ = room;
    room_changed_ = true;
    at_newest_ = true;
}

void RrcBridge::clearHistory(const std::string& room) {
    if (room.empty()) return;
    command(uint8_t(core::Action::ClearHistory), room, "");
    rooms_wanted_ = true;
    Serial.println("[rrc] clear history asked");  // never the room's name (AGENTS.md)
}

bool RrcBridge::send(const std::string& body, std::string& why) {
    const auto refuse = [&why](const char* t) {
        why = t;
        return false;
    };
    if (!mesh::running()) return refuse("The mesh is not running");
    if (room_.empty() || body.empty()) return refuse("No room is open");
    if (send_id_) return refuse("The last message is still on its way");
    const auto& s = client().status().rrc;
    if (s.bodyLimit && body.size() > s.bodyLimit) return refuse("Too long for this hub or radio packet");
    send_done_ = send_saved_ = false;
    send_error_.clear();
    send_generation_ = s.generation;
    send_at_ = millis();
    command(uint8_t(core::Action::Message), room_, body, true);
    if (!send_id_) return refuse("Busy; try again");
    client().historyWindow().newest();  // the reader wants to see it, wherever they had paged to
    Serial.printf("[rrc] send %u bytes\n", unsigned(body.size()));  // never the text (AGENTS.md)
    return true;
}

void RrcBridge::poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    if (!mesh::running()) return;
    pollStatus(m, now_ms, out);
    pollRejoin(m.rrc, now_ms);
    pollLines(m, out);
}

void RrcBridge::pollStatus(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    auto& c = client();
    const auto& s = c.status().rrc;
    auto& r = m.rrc;
    bool changed = false;

    if (s.revision != status_rev_ || s.generation != generation_) {
        if (s.generation != generation_) {
            generation_ = s.generation;
            watching_ = false;  // a new session: the room's history binding is stale
            history_rev_ = UINT32_MAX;
        }
        status_rev_ = s.revision;
        r.phase = model::RrcPhase(uint8_t(s.phase) <= uint8_t(model::RrcPhase::Recovering) ? uint8_t(s.phase) : 0);
        bool any = false;
        for (auto b : s.hub) any |= b != 0;
        r.hub = any ? hex16(s.hub) : std::string();
        r.hub_name = clean(s.name, sizeof s.name);
        r.nickname = clean(s.nickname, sizeof s.nickname);
        if (s.notice[0]) r.notice = clean(s.notice, sizeof s.notice);
        r.body_limit = s.bodyLimit;
        r.directory_pending = s.directoryPending;
        hubs_wanted_ = rooms_wanted_ = true;
        changed = true;
    }

    if (!error_.empty()) {
        r.notice = error_;
        error_.clear();
        changed = true;
    }

    // Queries: one of each kind in flight.
    if ((hubs_wanted_ || now_ms - hubs_at_ >= kHubsEveryMs) && !hubs_busy_) {
        hubs_wanted_ = false;
        hubs_at_ = now_ms;
        hubs_busy_ = true;
        if (!c.requestRrcHubs([this](const Result& res, const core::HubView* rows, size_t n) {
                hubs_busy_ = false;
                if (res.outcome != Outcome::Ok) return;
                hubs_.clear();
                for (size_t i = 0; i < n; ++i) {
                    model::RrcHub h;
                    h.address = hex16(rows[i].address);
                    h.name = clean(rows[i].name, sizeof rows[i].name);
                    h.route = routeName(rows[i].route);
                    h.hops = rows[i].hops;
                    h.saved = rows[i].saved;
                    h.heard = rows[i].heard;
                    h.active = rows[i].active;
                    hubs_.push_back(std::move(h));
                }
                hubs_ready_ = true;
            }))
            hubs_busy_ = false;
    }
    if (rooms_wanted_ && !rooms_busy_ && s.generation) {
        rooms_wanted_ = false;
        rooms_busy_ = true;
        if (!c.requestRrcRooms([this](const Result& res, const core::RoomView* rows, size_t n) {
                rooms_busy_ = false;
                if (res.outcome == Outcome::Stale) rooms_wanted_ = true;
                if (res.outcome != Outcome::Ok) return;
                rooms_.clear();
                for (size_t i = 0; i < n; ++i) {
                    model::RrcRoom rm;
                    rm.name = clean(rows[i].name, sizeof rows[i].name);
                    rm.topic = clean(rows[i].topic, sizeof rows[i].topic);
                    rm.state = model::RrcRoomState(uint8_t(rows[i].phase) <= uint8_t(model::RrcRoomState::Available)
                                                       ? uint8_t(rows[i].phase)
                                                       : 0);
                    rm.unread = uint16_t(rows[i].unread > 0xffff ? 0xffff : rows[i].unread);
                    rm.muted = rows[i].muted || rows[i].notifications == core::Notifications::Muted;
                    if (rows[i].restriction != core::Restriction::None)
                        rm.problem = core::restrictionName(rows[i].restriction);
                    rooms_.push_back(std::move(rm));
                }
                rooms_ready_ = true;
            }))
            rooms_busy_ = false;
    }
    // The rooms joined with this hub before (kept by the core): the session only knows those of this session, and after a
    // restart the list was empty.
    if (!r.hub.empty() && r.hub != saved_hub_ && !saved_busy_ && r.online()) {
        saved_hub_ = r.hub;
        saved_busy_ = true;
        saved_.clear();
        saved_partial_.clear();
        struct Pager {
            static void page(RrcBridge* self, size_t offset) {
                uint8_t hub[16];
                if (!parse16(self->saved_hub_, hub) ||
                    !client().requestRrcSavedRooms(hub, offset, [self](const Result& res, const core::RoomView* rows,
                                                                       size_t n) {
                        if (res.outcome != Outcome::Ok) {
                            self->saved_busy_ = false;
                            self->saved_hub_.clear();  // again on the next poll
                            return;
                        }
                        for (size_t i = 0; i < n; ++i) {
                            model::RrcRoom rm;
                            rm.name = clean(rows[i].name, sizeof rows[i].name);
                            rm.muted = rows[i].muted;
                            self->saved_partial_.push_back(std::move(rm));
                        }
                        if (res.more && n && self->saved_partial_.size() < 64) {
                            page(self, self->saved_partial_.size());
                            return;
                        }
                        self->saved_ = std::move(self->saved_partial_);
                        self->saved_partial_.clear();
                        self->saved_busy_ = false;
                        self->rooms_wanted_ = true;
                    })) {
                    self->saved_busy_ = false;
                    self->saved_hub_.clear();
                }
            }
        };
        Pager::page(this, 0);
    }
    // Directory: page through it (8 rows a page) whenever the hub's answer changed.
    // Every finished request is read again: a new answer can have the same number of rooms.
    if (s.directoryPending) dir_was_pending_ = true;
    if (s.directoryKnown && !s.directoryPending && !dir_busy_ &&
        (s.directoryCount != dir_count_ || s.generation != dir_generation_ || dir_was_pending_)) {
        dir_was_pending_ = false;
        dir_count_ = s.directoryCount;
        dir_generation_ = s.generation;
        dir_partial_.clear();
        dir_busy_ = true;
        struct Pager {
            static void page(RrcBridge* self, size_t offset) {
                if (!client().requestRrcDirectory(offset, [self](const Result& res, const core::DirectoryView* rows,
                                                                 size_t n) {
                        if (res.outcome != Outcome::Ok) {
                            self->dir_busy_ = false;
                            self->dir_count_ = 0xff;  // try again on the next poll
                            return;
                        }
                        for (size_t i = 0; i < n; ++i)
                            self->dir_partial_.push_back({clean(rows[i].name, sizeof rows[i].name),
                                                          clean(rows[i].topic, sizeof rows[i].topic)});
                        if (res.more && n && self->dir_partial_.size() < 256) {
                            page(self, self->dir_partial_.size());
                            return;
                        }
                        self->dir_ = std::move(self->dir_partial_);
                        self->dir_partial_.clear();
                        self->dir_ready_ = true;
                        self->dir_busy_ = false;
                    }))
                    self->dir_busy_ = false;
            }
        };
        Pager::page(this, 0);
    }

    if (hubs_ready_) {
        hubs_ready_ = false;
        // The list is re-read every few seconds; only a real difference is a change (an app page rebuilt on every
        // read lost what was being typed in it, 2026-12-09).
        auto same = [](const model::RrcHub& a, const model::RrcHub& b) {
            return a.address == b.address && a.name == b.name && a.route == b.route && a.hops == b.hops &&
                   a.saved == b.saved && a.heard == b.heard && a.active == b.active;
        };
        if (!std::equal(r.hubs.begin(), r.hubs.end(), hubs_.begin(), hubs_.end(), same)) {
            r.hubs = std::move(hubs_);
            changed = true;
        }
        hubs_.clear();
    }
    if (rooms_ready_) {
        rooms_ready_ = false;
        // A room that gained unread lines while it is not the open one, or its reader is at older lines: the shell
        // may notify.
        bool incoming = false;
        for (const auto& now_room : rooms_) {
            if (rejoin_hub_ == r.hub && !r.hub.empty()) {  // D49: in, or out for good (left, kicked, banned, key refused)
                const bool out_now = now_room.state == model::RrcRoomState::Leaving || !now_room.problem.empty();
                if (out_now ? rejoin_.remove(now_room.name)
                            : now_room.state == model::RrcRoomState::Joined && rejoin_.add(now_room.name))
                    storeRejoin();
            }
            if ((now_room.name == r.open_room && at_newest_) || now_room.muted) continue;
            const auto* before = r.room(now_room.name);
            if (now_room.unread > (before ? before->unread : 0)) incoming = true;
        }
        if (saved_hub_ == r.hub)
            for (const auto& old : saved_) {
                bool known = false;
                for (const auto& rm : rooms_) known |= rm.name == old.name;
                if (!known) rooms_.push_back(old);
            }
        r.rooms = std::move(rooms_);
        rooms_.clear();
        out.push_back({ui::Change::Rrc, 0, 0, incoming});
        changed = false;
    }
    if (dir_ready_) {
        dir_ready_ = false;
        r.directory = std::move(dir_);
        dir_.clear();
        changed = true;
    }
    {
        std::string problem;
        if (s.directoryPending) {
            dir_asked_ = false;  // it is on its way; the flags below tell how it ended
        } else if (dir_refused_) {
            problem = "The hub was not asked for its list. Tap Refresh.";
        } else if (!dir_asked_) {
            if (s.directoryFailed || (s.directoryStale && s.directoryKnown))
                problem = s.directoryKnown ? "No answer to the refresh: this list may be old."
                                           : "The hub did not send its list. Tap Refresh.";
            else if (s.directoryPartial) problem = "Only a part of the list came through.";
        }
        if (problem != r.directory_problem) {
            r.directory_problem = std::move(problem);
            changed = true;
        }
    }
    // Only the message's own answer ends it. The status alone does not tell: a failed write shows as settled there
    // before the answer that says so. If the session was replaced the answer may never come: then it is not sent.
    if (send_id_ && !send_done_ && !send_saved_ && s.generation != send_generation_ && now_ms - send_at_ >= 15000) {
        send_error_ = "The hub session ended";
        send_done_ = true;
        ++send_serial_;
    }
    if (send_id_ && (send_done_ || (send_saved_ && (s.sendSettled || s.sendRevision != send_id_)))) {
        if (send_done_) {
            r.send_error = send_error_.empty() ? "Hub action failed" : send_error_;
            ++r.send_refused;
        }
        send_id_ = 0;
        send_done_ = send_saved_ = false;
        r.sending = false;
        changed = true;
    } else if (r.sending != (send_id_ != 0)) {
        r.sending = send_id_ != 0;
        changed = true;
    }
    if (changed) out.push_back({ui::Change::Rrc});
}

// D49: a session the user opened goes back into the rooms the user was in with that hub. One JOIN at a time: the core
// answers Busy until the one before is settled. After a lost link the core does this by itself.
void RrcBridge::pollRejoin(const model::Rrc& r, uint32_t now_ms) {
    if (r.hub.empty()) return;
    if (rejoin_hub_ != r.hub) {
        rejoin_hub_ = r.hub;
        rejoin_queue_.clear();
        Preferences p;
        std::string stored;
        if (p.begin(kNs, true)) {
            const std::string key = rejoinKey(r.hub);
            if (p.isKey(key.c_str())) stored = p.getString(key.c_str()).c_str();
            p.end();
        }
        rejoin_.load(stored);
    }
    if (!r.online()) return;
    if (rejoin_generation_ != generation_) {
        rejoin_generation_ = generation_;
        rejoin_queue_ = rejoin_.rooms();
        rejoin_at_ = now_ms;
        rejoin_busy_ = false;
        if (!rejoin_queue_.empty()) Serial.printf("[rrc] going back into %u rooms\n", unsigned(rejoin_queue_.size()));
    }
    if (rejoin_queue_.empty() || rejoin_busy_ || int32_t(now_ms - rejoin_at_) < 0) return;
    rejoin_at_ = now_ms + 2000;
    const std::string room = rejoin_queue_.front();
    const uint32_t generation = generation_;
    core::Command c;
    c.action = core::Action::Join;
    c.generation = generation;
    std::memcpy(c.hub, client().status().rrc.hub, 16);
    std::strncpy(c.room, room.c_str(), sizeof c.room - 1);
    rejoin_busy_ = client().rrcCommand(c, nullptr, 0, [this, room, generation](const Result& res) {
        if (generation != rejoin_generation_) return;  // of the session before
        rejoin_busy_ = false;
        if (res.outcome != Outcome::Ok && core::Code(res.next) == core::Code::Busy) return;  // again in 2 s
        if (!rejoin_queue_.empty() && rejoin_queue_.front() == room) rejoin_queue_.erase(rejoin_queue_.begin());
        rooms_wanted_ = true;
    }, true) != 0;
}

void RrcBridge::storeRejoin() {
    if (rejoin_hub_.empty()) return;
    Preferences p;
    if (!p.begin(kNs, false)) return;
    const std::string key = rejoinKey(rejoin_hub_), value = rejoin_.store();
    if (value.empty()) p.remove(key.c_str());
    else p.putString(key.c_str(), value.c_str());
    p.end();
}

void RrcBridge::pollLines(model::Model& m, std::vector<ui::Change>& out) {
    auto& c = client();
    auto& r = m.rrc;
    const auto& s = c.status().rrc;

    if (room_changed_) {
        room_changed_ = false;
        watching_ = false;
        history_rev_ = UINT32_MAX;
        read_through_ = read_sent_ = newest_incoming_ = 0;
        if (room_.empty() && c.rrcHistory()) c.closeHistory();
        r.open_room = room_;
        r.lines.clear();
        r.lines_loading = !room_.empty();
        r.older = r.newer = false;
        out.push_back({ui::Change::RrcLines});
        // How long a room takes to show its lines is the measure of the storage work of D41 (2026-12-10: 74 s
        // with 300 stored lines). Times and counts only, never the room's name or text.
        opened_at_ = millis();
        first_lines_ = false;
        if (!room_.empty()) Serial.println("[rrc] room opened");
    }
    if (room_.empty()) return;

    // Bind the core's history window to the room. The binding needs the session's hub; without a session the room
    // shows what is stored once the session comes back.
    bool any = false;
    for (auto b : s.hub) any |= b != 0;
    if ((!watching_ || !c.rrcHistory()) && any && int32_t(millis() - watch_retry_) >= 0) {
        core::Conversation binding;
        std::memcpy(binding.hub, s.hub, 16);
        std::strncpy(binding.room, room_.c_str(), sizeof binding.room - 1);
        watching_ = c.watchRrcHistory(binding, [this](const Result& res) {
            if (res.outcome != Outcome::Ok) {
                watching_ = false;
                watch_retry_ = millis() + 1000;
            }
        }) != 0;
        if (!watching_) watch_retry_ = millis() + 1000;
        history_rev_ = UINT32_MAX;
    }
    if (!watching_ || !c.rrcHistory()) return;

    auto& h = c.historyWindow();
    if (!h.visible() || h.revision() == history_rev_) {
        markRead();  // the device was unlocked with the room open, or the reader came back to the newest line
        return;
    }
    history_rev_ = h.revision();
    r.lines_loading = false;
    r.older = h.canOlder();
    r.newer = h.canNewer();
    const uint32_t newest_before = newest_incoming_;
    r.lines.clear();
    for (size_t i = 0; i < h.spanCount(); ++i) {
        const auto* sp = h.span(i);
        if (!sp) continue;
        model::RrcLine line;
        line.id = sp->counter * 2 + (sp->incoming() ? 1 : 0);
        line.outgoing = !sp->incoming();
        line.time = int64_t(sp->timestamp);
        line.state = line.outgoing ? lineState(sp->status) : model::Delivery::Received;
        const char* t = h.text(i);
        std::string all = t ? std::string(t, sp->textLength) : std::string();
        // The core joins "nick / id" and the body with a newline (history/RrcHistory.h project()).
        if (sp->titleLength && sp->sourceOffset == 0) {
            const size_t nl = all.find('\n');
            line.nick = text::sanitizeUntrusted(all.substr(0, nl), 64);
            all = nl == std::string::npos ? std::string() : all.substr(nl + 1);
        }
        line.text = sp->unavailable() ? std::string("(unavailable)") : text::sanitizeUntrusted(all);
        if (sp->incoming()) {
            if (sp->counter > read_through_) read_through_ = sp->counter;
            if (sp->counter > newest_incoming_) newest_incoming_ = sp->counter;
        }
        r.lines.push_back(std::move(line));
    }
    h.acknowledgePublication(history_rev_);
    if (!first_lines_ && !r.lines.empty()) {
        first_lines_ = true;
        Serial.printf("[rrc] room shown %lu ms after it was opened: %u lines\n", (unsigned long)(millis() - opened_at_),
                      unsigned(r.lines.size()));
    }
    out.push_back({ui::Change::RrcLines, 0, r.lines.empty() ? 0 : r.lines.back().id,
                   at_newest_ && newest_before && newest_incoming_ > newest_before});  // else pollStatus tells

    markRead();
}

// The room is on screen at its newest line and somebody can read it: mark what it shows as read. The window holds more
// lines than the screen, so while the reader is at older ones a new line can be in it without being seen.
void RrcBridge::markRead() {
    if (reading_ && at_newest_ && read_through_ > read_sent_) {
        const auto& s = client().status().rrc;
        read_sent_ = read_through_;
        core::Command cmd;
        cmd.action = core::Action::MarkRead;
        cmd.generation = s.generation;
        cmd.counter = read_through_;
        std::memcpy(cmd.hub, s.hub, 16);
        std::strncpy(cmd.room, room_.c_str(), sizeof cmd.room - 1);
        client().rrcCommand(cmd, nullptr, 0, [this](const Result&) { rooms_wanted_ = true; }, true);
    }
}

}  // namespace bothy::fw
