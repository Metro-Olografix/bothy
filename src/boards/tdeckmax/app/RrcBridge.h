// RrcBridge — the firmware side of the Backend's RRC calls (D31), owned by FirmwareBackend.
//
// Maps the core's RRC session (src/core/protocol/RustRrcEngine via handheld::ServiceClient, ratspeak 2e91b8ed,
// Reticulum License) onto model::Rrc. ServiceClient completions run inside mesh::loop(), outside Backend::poll(), so
// they only fill the staging fields below; poll() moves them into the Model (Backend contract: the Model changes only
// inside Backend calls).
//
// The core has one history window. A room opened here takes it over from an LXMF thread (FirmwareBackend checks
// roomOpen() before reading the window as LXMF), and opening a thread closes the room.
//
// Never logs message text, nicknames or room names (AGENTS.md); hub hashes and counts only.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Backend.h"
#include "net/RrcRejoin.h"

namespace bothy::fw {

class RrcBridge {
public:
    void begin();  // D32: no session at boot; drops the old remembered-hub key (NVS "bothy_rrc")
    void poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);

    void connect(const std::string& hub);
    void saveHub(const std::string& hub, bool saved);
    void nickname(const std::string& nick);
    void directory();
    void join(const std::string& room, bool join);
    void openRoom(const std::string& room);
    void clearHistory(const std::string& room);  // D41: the room's stored lines on this device
    bool send(const std::string& text, std::string& why);
    void reading(bool on) { reading_ = on; }  // false behind the lock screen: nothing is marked read
    void atNewest(bool on) { at_newest_ = on; }  // false: the reader is at older lines, new ones are not on screen

    bool roomOpen() const { return !room_.empty(); }
    void closeRoom() { room_.clear(); room_changed_ = true; }

private:
    void command(uint8_t action, const std::string& room, const std::string& body, bool track_send = false);
    void pollStatus(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollLines(model::Model& m, std::vector<ui::Change>& out);
    void markRead();
    void pollRejoin(const model::Rrc& r, uint32_t now_ms);  // D49
    void storeRejoin();

    uint32_t status_rev_ = UINT32_MAX, generation_ = UINT32_MAX;
    uint32_t hubs_at_ = 0, rooms_at_ = 0;
    bool hubs_wanted_ = true, rooms_wanted_ = true;
    bool hubs_busy_ = false, rooms_busy_ = false, dir_busy_ = false;
    uint8_t dir_count_ = 0xff;
    uint32_t dir_generation_ = UINT32_MAX;
    bool dir_was_pending_ = false;  // an answer replaces the list also when its length is the same
    bool dir_asked_ = false;        // by the user, not answered yet
    bool dir_refused_ = false;      // the request was not even sent

    // Staging, filled by completions.
    bool hubs_ready_ = false, rooms_ready_ = false, dir_ready_ = false;
    std::vector<model::RrcHub> hubs_;
    std::vector<model::RrcRoom> rooms_;
    std::vector<model::RrcRoom> saved_, saved_partial_;  // rooms joined in earlier sessions with saved_hub_
    std::string saved_hub_;
    bool saved_busy_ = false;
    std::vector<model::RrcTopic> dir_, dir_partial_;
    std::string send_error_;      // why the message in flight was not sent
    std::string error_;           // last refused action, shown as the notice

    // Rooms to go back into with this hub (D49).
    net::RrcRejoin rejoin_;
    std::string rejoin_hub_;                  // whose list it is
    uint32_t rejoin_generation_ = UINT32_MAX; // session already served
    std::vector<std::string> rejoin_queue_;
    uint32_t rejoin_at_ = 0;
    bool rejoin_busy_ = false;

    // Open room.
    std::string room_;            // what the UI asked for
    bool room_changed_ = false;
    bool watching_ = false;       // watchRrcHistory accepted for room_
    uint32_t watch_retry_ = 0;
    uint32_t history_rev_ = UINT32_MAX;
    uint32_t read_through_ = 0, read_sent_ = 0;
    uint32_t newest_incoming_ = 0;
    uint32_t opened_at_ = 0;      // "[rrc] room shown N ms after it was opened" (D41)
    bool first_lines_ = false;

    // The one message in flight.
    uint32_t send_id_ = 0;
    bool send_done_ = false;      // its own answer came: refused
    bool send_saved_ = false;     // its own answer came: stored
    uint32_t send_generation_ = 0, send_at_ = 0;
    uint32_t send_serial_ = 0;    // an answer that comes after we gave up on it is not for the next message
    bool reading_ = true;
    bool at_newest_ = true;
};

}  // namespace bothy::fw
