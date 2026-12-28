// RRC console — see RrcConsole.h. Uses only ServiceClient's RRC requests (src/core/runtime/RrcClient.inc).
#include "app/RrcConsole.h"

#include <Arduino.h>

#include <cstring>
#include <string>

#include "app/Mesh.h"
#include "protocol/RrcTypes.h"
#include "runtime/ServiceClient.h"
#include "storage/Hex.h"

namespace bothy::fw::rrc {
namespace {

namespace core = handheld::rrc;

const char* roomPhase(core::RoomPhase p) {
    switch (p) {
    case core::RoomPhase::Saved: return "saved";
    case core::RoomPhase::Joining: return "joining";
    case core::RoomPhase::Joined: return "joined";
    case core::RoomPhase::Leaving: return "leaving";
    case core::RoomPhase::Recovering: return "recovering";
    case core::RoomPhase::NeedsKey: return "needs key";
    case core::RoomPhase::Error: return "error";
    case core::RoomPhase::Available: return "available";
    }
    return "?";
}

const char* route(core::HubRoute r) {
    switch (r) {
    case core::HubRoute::LoRa: return "LoRa";
    case core::HubRoute::Tcp: return "TCP";
    case core::HubRoute::LocalWifi: return "LAN";
    case core::HubRoute::AccessPoint: return "AP";
    default: return "no path";
    }
}

std::string hex(const uint8_t id[16]) {
    char out[33];
    handheld::storage::encodeHex(id, 16, out);
    return out;
}

bool parseHub(const char* text, uint8_t out[16]) {
    return std::strlen(text) == 32 && handheld::storage::decodeHex(text, 32, out, 16);
}

// A command bound to the current session (generation and hub), as the engine requires.
core::Command bound(core::Action action, const char* room = nullptr) {
    const auto& s = mesh::client().status().rrc;
    core::Command c;
    c.action = action;
    c.generation = s.generation;
    std::memcpy(c.hub, s.hub, 16);
    if (room) std::strncpy(c.room, room, sizeof c.room - 1);
    return c;
}

void submit(const char* what, const core::Command& c, const uint8_t* body = nullptr, size_t length = 0) {
    auto& client = mesh::client();
    const uint32_t id = client.rrcCommand(
        c, body, length,
        [what](const handheld::Result& r) {
            Serial.printf("[rrc] %s: %s\n", what,
                          r.outcome == handheld::Outcome::Ok ? "ok" : core::codeName(core::Code(r.next)));
        },
        true);
    if (!id) Serial.printf("[rrc] %s: not submitted (service busy or invalid)\n", what);
}

void printStatus() {
    const auto& s = mesh::client().status().rrc;
    Serial.printf("[rrc] %s, hub %s \"%s\", nick \"%s\", generation %lu, body limit %u, rooms limit %u%s\n",
                  core::phaseName(s.phase), hex(s.hub).c_str(), s.name, s.nickname, (unsigned long)s.generation,
                  unsigned(s.bodyLimit), unsigned(s.roomsLimit), s.busy ? ", busy" : "");
    if (s.phase == core::Phase::Online)
        Serial.printf("[rrc] hub software \"%s\", delivery proofs %s\n", s.software, s.provesMine ? "yes" : "no");
    if (s.notice[0]) Serial.printf("[rrc] notice: %s\n", s.notice);
    mesh::client().requestRrcRooms([](const handheld::Result& r, const core::RoomView* rows, size_t n) {
        if (r.outcome != handheld::Outcome::Ok) return;
        for (size_t i = 0; i < n; ++i)
            Serial.printf("[rrc]   room %s: %s, unread %lu%s%s\n", rows[i].name, roomPhase(rows[i].phase),
                          (unsigned long)rows[i].unread, rows[i].muted ? ", muted" : "",
                          rows[i].restriction != core::Restriction::None
                              ? (std::string(", ") + core::restrictionName(rows[i].restriction)).c_str()
                              : "");
    });
}

}  // namespace

bool command(const char* line) {
    if (std::strcmp(line, "rrc") != 0 && std::strncmp(line, "rrc ", 4) != 0) return false;
    if (!mesh::running()) {
        Serial.println("[rrc] mesh not running");
        return true;
    }
    auto& client = mesh::client();
    const char* arg = line[3] ? line + 4 : "";

    if (!*arg || !std::strcmp(arg, "rooms")) {
        printStatus();
    } else if (!std::strcmp(arg, "hubs")) {
        client.requestRrcHubs([](const handheld::Result& r, const core::HubView* rows, size_t n) {
            if (r.outcome != handheld::Outcome::Ok) {
                Serial.println("[rrc] hubs: request failed");
                return;
            }
            Serial.printf("[rrc] %u hubs\n", unsigned(n));
            for (size_t i = 0; i < n; ++i)
                Serial.printf("[rrc]   %s \"%s\" %s hops %u%s%s%s seen %lus ago\n", hex(rows[i].address).c_str(),
                              rows[i].name, route(rows[i].route), unsigned(rows[i].hops),
                              rows[i].saved ? ", saved" : "", rows[i].active ? ", active" : "",
                              rows[i].heard ? "" : ", not heard", (unsigned long)rows[i].ageSeconds);
        });
    } else if (!std::strncmp(arg, "connect ", 8) || !std::strncmp(arg, "save ", 5)) {
        const bool save = arg[0] == 's';
        core::Command c = bound(save ? core::Action::SaveHub : core::Action::Connect);
        if (!parseHub(arg + (save ? 5 : 8), c.hub)) {
            Serial.println("[rrc] usage: rrc connect|save <32-hex hub destination>");
            return true;
        }
        submit(save ? "save" : "connect", c);
    } else if (!std::strncmp(arg, "nick ", 5)) {
        const char* nick = arg + 5;
        submit("nick", bound(core::Action::Nickname), reinterpret_cast<const uint8_t*>(nick), std::strlen(nick));
    } else if (!std::strcmp(arg, "list")) {
        const auto& s = client.status().rrc;
        if (s.directoryKnown && !s.directoryPending)
            client.requestRrcDirectory(0, [](const handheld::Result& r, const core::DirectoryView* rows, size_t n) {
                if (r.outcome != handheld::Outcome::Ok) return;
                Serial.printf("[rrc] directory%s:\n", r.more ? " (first page)" : "");
                for (size_t i = 0; i < n; ++i) Serial.printf("[rrc]   %s  %s\n", rows[i].name, rows[i].topic);
            });
        if (!s.directoryPending) submit("list", bound(core::Action::Directory));
        Serial.println("[rrc] directory requested; run `rrc list` again for the hub's answer");
    } else if (!std::strncmp(arg, "join ", 5) || !std::strncmp(arg, "leave ", 6)) {
        const bool join = arg[0] == 'j';
        const char* room = arg + (join ? 5 : 6);
        if (!*room || std::strlen(room) > 64) {
            Serial.println("[rrc] usage: rrc join|leave <room>");
            return true;
        }
        submit(join ? "join" : "leave", bound(join ? core::Action::Join : core::Action::Leave, room));
    } else if (!std::strncmp(arg, "say ", 4)) {
        const char* room = arg + 4;
        const char* sp = std::strchr(room, ' ');
        if (!sp || sp == room || sp - room > 64 || !sp[1]) {
            Serial.println("[rrc] usage: rrc say <room> <text>");
            return true;
        }
        const std::string name(room, sp - room);
        submit("say", bound(core::Action::Message, name.c_str()), reinterpret_cast<const uint8_t*>(sp + 1),
               std::strlen(sp + 1));  // never log the text (AGENTS.md)
    } else if (!std::strcmp(arg, "off")) {
        submit("off", bound(core::Action::Disconnect));
    } else {
        Serial.println("[rrc] commands: rrc, rrc hubs, rrc connect <hex>, rrc save <hex>, rrc nick <name>, rrc list, "
                       "rrc join <room>, rrc leave <room>, rrc rooms, rrc say <room> <text>, rrc off");
    }
    return true;
}

}  // namespace bothy::fw::rrc
