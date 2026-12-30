#pragma once
#include "protocol/RrcTypes.h"

namespace handheld::rrc {

struct Control {
    uint8_t packet[handheld::rrc::PacketCapacity]{};
    size_t length = 0;
    uint64_t born = 0;
    uint32_t token = 0, waitMs = 0;
    uint8_t kind = 0, room = UINT8_MAX;
    bool admitted = false;

    bool matches(uint32_t receipt) const { return length && token == receipt; }

    // Clear the packet (possibly a room key) and retire the callback token.
    // The caller cancels an admitted frame at the link manager as well.
    uint32_t retire() {
        const auto queued = admitted ? token : 0;
        volatile uint8_t* bytes = packet;
        for (size_t i = 0; i < sizeof packet; ++i) bytes[i] = 0;
        *this = {};
        return queued;
    }
};

// A dropped JOIN and an unanswered one release the same preference reservation.
// A confirmed JOIN owns it until the storage worker finishes saving the room.
template<class Room>
bool failJoin(Room& room, uint8_t slot, uint8_t& owner, uint16_t& preferenceLength,
              bool confirmed, bool fromStored) {
    if (room.view.phase != RoomPhase::Joining || confirmed) return false;
    const bool retry = room.wanted && room.joinTries < 2 &&
                       (!room.view.needsKey || (owner == slot && fromStored));
    if (owner == slot) {
        owner = UINT8_MAX;
        preferenceLength = 0;
    }
    if (retry) ++room.joinTries;
    room.view.phase = retry ? RoomPhase::Recovering : RoomPhase::Error;
    return retry;
}

} // namespace handheld::rrc
