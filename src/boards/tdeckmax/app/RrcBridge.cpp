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
constexpr uint32_t kRetryMs = 2000;        // reconnect at boot while the core loads its preferences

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

}  // namespace

void RrcBridge::begin() {
    Preferences p;
    if (p.begin(kNs, false)) {
        remembered_ = p.getString("hub", "").c_str();
        p.end();
    }
    if (remembered_.size() != 32) remembered_.clear();
}

void RrcBridge::remember(const std::string& hub) {
    if (hub == remembered_) return;
    remembered_ = hub;
    Preferences p;
    if (p.begin(kNs, false)) {
        p.putString("hub", hub.c_str());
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
    const uint32_t id = client().rrcCommand(
        c, reinterpret_cast<const uint8_t*>(body.data()), body.size(),
        [this, track_send](const Result& r) {
            if (r.outcome == Outcome::Ok) return;
            error_ = core::codeName(core::Code(r.next));
            if (error_.empty()) error_ = "Hub action failed";
            if (track_send) send_done_ = true;
        },
        true);
    if (!id) {
        error_ = "Busy; try again";
        if (track_send) send_done_ = true;
    } else if (track_send) {
        send_id_ = id;
    }
}

void RrcBridge::connect(const std::string& hub) {
    if (hub.empty()) {
        remember("");
        command(uint8_t(core::Action::Disconnect), "", "");
        return;
    }
    uint8_t addr[16];
    if (!parse16(hub, addr) || !mesh::running()) return;
    remember(hub);
    auto_tried_ = true;  // the user chose: no boot reconnect on top of it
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
void RrcBridge::directory() { command(uint8_t(core::Action::Directory), "", ""); }
void RrcBridge::join(const std::string& room, bool j) {
    command(uint8_t(j ? core::Action::Join : core::Action::Leave), room, "");
    rooms_wanted_ = true;
}

void RrcBridge::openRoom(const std::string& room) {
    if (room == room_) return;
    room_ = room;
    room_changed_ = true;
}

void RrcBridge::send(const std::string& body) {
    if (room_.empty() || body.empty() || send_id_) return;
    send_done_ = false;
    command(uint8_t(core::Action::Message), room_, body, true);
    Serial.printf("[rrc] send %u bytes\n", unsigned(body.size()));  // never the text (CLAUDE.md)
}

void RrcBridge::poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    if (!mesh::running()) return;
    pollStatus(m, now_ms, out);
    pollLines(m, out);
}

void RrcBridge::pollStatus(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) {
    auto& c = client();
    const auto& s = c.status().rrc;
    auto& r = m.rrc;
    bool changed = false;

    // Reconnect to the remembered hub once the core has a session generation. Connect answers Busy while the core
    // still reads its preferences; try again a little later.
    if (!auto_tried_ && !remembered_.empty() && s.generation && int32_t(now_ms - auto_at_) >= 0) {
        uint8_t addr[16];
        auto_at_ = now_ms + kRetryMs;
        if (s.phase != core::Phase::Disconnected || !parse16(remembered_, addr)) {
            auto_tried_ = true;
        } else {
            core::Command cmd;
            cmd.action = core::Action::Connect;
            cmd.generation = s.generation;
            std::memcpy(cmd.hub, addr, 16);
            c.rrcCommand(cmd, nullptr, 0, [this](const Result& res) {
                if (res.outcome == Outcome::Ok || core::Code(res.next) != core::Code::Busy) auto_tried_ = true;
            }, true);
            Serial.printf("[rrc] reconnecting to %s\n", remembered_.c_str());
        }
    }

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
    // Directory: page through it (8 rows a page) whenever the hub's answer changed.
    if (s.directoryKnown && !s.directoryPending && !dir_busy_ &&
        (s.directoryCount != dir_count_ || s.generation != dir_generation_)) {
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
        // A room that gained unread lines while it is not the open one: the shell may notify.
        bool incoming = false;
        for (const auto& now_room : rooms_) {
            if (now_room.name == r.open_room || now_room.muted) continue;
            const auto* before = r.room(now_room.name);
            if (now_room.unread > (before ? before->unread : 0)) incoming = true;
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
    if (send_id_ && (send_done_ || (s.sendRevision == send_id_ && s.sendSettled))) {
        send_id_ = 0;
        send_done_ = false;
        r.sending = false;
        changed = true;
    } else if (r.sending != (send_id_ != 0)) {
        r.sending = send_id_ != 0;
        changed = true;
    }
    if (changed) out.push_back({ui::Change::Rrc});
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
        out.push_back({ui::Change::RrcLines});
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
    if (!h.visible() || h.revision() == history_rev_) return;
    history_rev_ = h.revision();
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
    out.push_back({ui::Change::RrcLines, 0, r.lines.empty() ? 0 : r.lines.back().id,
                   newest_before && newest_incoming_ > newest_before});

    // The room is on screen: mark what it shows as read.
    if (read_through_ > read_sent_) {
        read_sent_ = read_through_;
        core::Command cmd;
        cmd.action = core::Action::MarkRead;
        cmd.generation = s.generation;
        cmd.counter = read_through_;
        std::memcpy(cmd.hub, s.hub, 16);
        std::strncpy(cmd.room, room_.c_str(), sizeof cmd.room - 1);
        c.rrcCommand(cmd, nullptr, 0, [this](const Result&) { rooms_wanted_ = true; }, true);
    }
}

}  // namespace bothy::fw
