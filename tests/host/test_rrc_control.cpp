#include "check.h"
#include "protocol/RrcControl.h"

using namespace handheld::rrc;

struct Room {
    RoomView view;
    bool wanted = true;
    uint8_t joinTries = 0;
};

TEST(failed_join_frees_the_slot_even_when_retries_are_exhausted) {
    Room room;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        uint8_t owner = 1;
        uint16_t length = 50;
        room.view.phase = RoomPhase::Joining;
        CHECK(failJoin(room, 1, owner, length, false, false) == (attempt < 2));
        CHECK_EQ(owner, UINT8_MAX);
        CHECK_EQ(length, 0);
        CHECK(room.view.phase == (attempt < 2 ? RoomPhase::Recovering : RoomPhase::Error));
    }
    CHECK_EQ(room.joinTries, 2);
}

TEST(only_retry_a_key_that_can_be_read_back) {
    Room room;
    room.view.needsKey = true;
    room.view.keyRemembered = true; // an older saved key can exist while typing a new one
    for (bool stored : {false, true}) {
        uint8_t owner = 1;
        uint16_t length = 80;
        room.view.phase = RoomPhase::Joining;
        CHECK(failJoin(room, 1, owner, length, false, stored) == stored);
        CHECK_EQ(owner, UINT8_MAX);
        CHECK_EQ(length, 0);
    }
}

TEST(late_failure_leaves_confirmed_or_unrelated_room_alone) {
    Room room;
    uint8_t owner = 2;
    uint16_t length = 20;
    room.view.phase = RoomPhase::Joined;
    CHECK(!failJoin(room, 2, owner, length, true, false));
    CHECK(room.view.phase == RoomPhase::Joined);
    room.view.phase = RoomPhase::Joining;
    room.wanted = false;
    CHECK(!failJoin(room, 1, owner, length, false, false));
    CHECK_EQ(owner, 2);
    CHECK_EQ(length, 20);
}

TEST(retiring_a_hello_on_welcome_rejects_late_receipts) {
    for (bool queued : {false, true}) {
        Control hello;
        hello.kind = 1;
        hello.length = 5;
        hello.token = 13;
        hello.admitted = queued;
        CHECK(hello.matches(13));
        CHECK_EQ(hello.retire(), queued ? 13u : 0u);
        CHECK(!hello.length);
        CHECK(!hello.matches(13));
        hello.token = 14;  // deliberate nickname update
        hello.kind = 1;
        hello.length = 7;
        CHECK(!hello.matches(13));
        CHECK(hello.matches(14));
    }
}

int main() { return bothy_test::runAll(); }
