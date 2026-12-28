// The RRC rooms to go back into when the user opens a session with a hub again (D49): those the user was in and did not
// leave. One list per hub, kept in NVS by app/RrcBridge as names separated by newlines. Standard C++ only
// (tests/host/test_rrc_rejoin.cpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace bothy::net {

class RrcRejoin {
public:
    static constexpr size_t kMaxRooms = 8;   // the core's RoomCapacity
    static constexpr size_t kMaxName = 64;

    void load(const std::string& stored) {
        rooms_.clear();
        for (size_t at = 0; at < stored.size();) {
            const size_t end = std::min(stored.find('\n', at), stored.size());
            add(stored.substr(at, end - at));
            at = end + 1;
        }
    }
    std::string store() const {
        std::string out;
        for (const auto& r : rooms_) out += (out.empty() ? "" : "\n") + r;
        return out;
    }
    // True if the list changed.
    bool add(const std::string& room) {
        if (room.empty() || room.size() > kMaxName || room.find('\n') != std::string::npos || has(room) ||
            rooms_.size() >= kMaxRooms)
            return false;
        rooms_.push_back(room);
        return true;
    }
    bool remove(const std::string& room) {
        const auto it = std::find(rooms_.begin(), rooms_.end(), room);
        if (it == rooms_.end()) return false;
        rooms_.erase(it);
        return true;
    }
    bool has(const std::string& room) const { return std::find(rooms_.begin(), rooms_.end(), room) != rooms_.end(); }
    const std::vector<std::string>& rooms() const { return rooms_; }

private:
    std::vector<std::string> rooms_;
};

}  // namespace bothy::net
