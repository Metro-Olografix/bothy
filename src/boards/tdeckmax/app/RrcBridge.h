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
// Never logs message text, nicknames or room names (CLAUDE.md); hub hashes and counts only.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Backend.h"

namespace bothy::fw {

class RrcBridge {
public:
    void begin();  // reads the remembered hub (NVS "bothy_rrc")
    void poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);

    void connect(const std::string& hub);
    void saveHub(const std::string& hub, bool saved);
    void nickname(const std::string& nick);
    void directory();
    void join(const std::string& room, bool join);
    void openRoom(const std::string& room);
    void send(const std::string& text);

    bool roomOpen() const { return !room_.empty(); }
    void closeRoom() { room_.clear(); room_changed_ = true; }

private:
    void command(uint8_t action, const std::string& room, const std::string& body, bool track_send = false);
    void pollStatus(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out);
    void pollLines(model::Model& m, std::vector<ui::Change>& out);
    void remember(const std::string& hub);

    std::string remembered_;      // hub to reconnect to at boot, "" = none
    bool auto_tried_ = false;
    uint32_t auto_at_ = 0;

    uint32_t status_rev_ = UINT32_MAX, generation_ = UINT32_MAX;
    uint32_t hubs_at_ = 0, rooms_at_ = 0;
    bool hubs_wanted_ = true, rooms_wanted_ = true;
    bool hubs_busy_ = false, rooms_busy_ = false, dir_busy_ = false;
    uint8_t dir_count_ = 0xff;
    uint32_t dir_generation_ = UINT32_MAX;

    // Staging, filled by completions.
    bool hubs_ready_ = false, rooms_ready_ = false, dir_ready_ = false;
    std::vector<model::RrcHub> hubs_;
    std::vector<model::RrcRoom> rooms_;
    std::vector<model::RrcTopic> dir_, dir_partial_;
    std::string error_;           // last refused action, shown as the notice

    // Open room.
    std::string room_;            // what the UI asked for
    bool room_changed_ = false;
    bool watching_ = false;       // watchRrcHistory accepted for room_
    uint32_t watch_retry_ = 0;
    uint32_t history_rev_ = UINT32_MAX;
    uint32_t read_through_ = 0, read_sent_ = 0;
    uint32_t newest_incoming_ = 0;

    // The one message in flight.
    uint32_t send_id_ = 0;
    bool send_done_ = false;
};

}  // namespace bothy::fw
