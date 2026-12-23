// The job that stamps the own announces (src/core/protocol/DestinationStamp.h, D44), with a stand-in for the Rust core:
// candidate number `winner` is the stamp. The real search and check are covered by protocol/ and tools/interop.
#include "check.h"
#include "protocol/DestinationStamp.h"

using handheld::announce::DestinationStamp;
using State = DestinationStamp::State;

namespace {
struct Io {
    // The core.
    uint8_t identity = 1;
    uint16_t target = 6400;
    uint64_t winner = 100000000;
    uint8_t stampMark = 0xAB;
    bool stepFails = false, startFails = false;
    int held = 0;
    // Flash and time.
    DestinationStamp::Record flash{};
    bool stored = false, saveWorks = true;
    int saves = 0;
    uint32_t us = 0xFFFFF000u;  // micros() wraps during the first slice
    uint32_t usPerStep = 2000;

    rs_handheld_status_t start(DestinationStamp::Job& job) {
        if (startFails) return RS_HANDHELD_ERR_NOT_READY;
        job = {};
        job.version = 1;
        job.target_fp = target;
        job.destination_hash[0] = identity;
        return RS_HANDHELD_OK;
    }
    rs_handheld_status_t step(DestinationStamp::Job& job, uint32_t tries) {
        us += usPerStep;
        if (stepFails) return RS_HANDHELD_ERR_INVALID_ARG;
        job.next_counter += tries;
        if (job.next_counter < winner) return RS_HANDHELD_PENDING;
        job.state = 1;
        job.stamp[0] = stampMark;
        job.stamp[1] = identity;
        return RS_HANDHELD_OK;
    }
    bool hold(const uint8_t stamp[14], uint32_t& value) {
        if (stamp[0] != 0xAB || stamp[1] != identity || target > 6500) return false;
        value = 6500;
        ++held;
        return true;
    }
    bool load(DestinationStamp::Record& out) {
        if (stored) out = flash;
        return stored;
    }
    bool save(const DestinationStamp::Record& record) {
        ++saves;
        if (!saveWorks) return false;
        flash = record;
        stored = true;
        return true;
    }
    uint32_t micros() { return us; }
};
constexpr uint64_t Start = DestinationStamp::StartDelayMs;

// Passes every 20 ms until the stamp is found or `passes` are over. Returns the time after the last one.
uint64_t run(DestinationStamp& s, Io& io, uint64_t now, int passes, bool* found = nullptr) {
    for (int i = 0; i < passes; ++i, now += 20)
        if (s.poll(io, now)) {
            if (found) *found = true;
            break;
        }
    return now;
}
}  // namespace

TEST(nothing_runs_in_the_first_minute) {
    Io io; DestinationStamp s;
    s.begin(io, 5000);
    CHECK(s.state() == State::Searching);
    CHECK(!s.searching(5000 + Start - 1));
    CHECK(!s.poll(io, 5000 + Start - 1));
    CHECK_EQ(s.tries(), uint64_t(0));
    CHECK(s.searching(5000 + Start));
}

TEST(a_slice_is_bounded_and_survives_the_micros_wrap) {
    Io io; DestinationStamp s;
    s.begin(io, 0);
    const uint32_t before = io.us;
    s.poll(io, Start);
    CHECK_EQ(io.us - before, DestinationStamp::SliceUs);
    CHECK_EQ(s.tries(), uint64_t(8 * DestinationStamp::TriesPerStep));
    CHECK_EQ(s.workMs(), 16u);
    io.usPerStep = 50000;  // a slow step still ends the slice
    s.poll(io, Start + 20);
    CHECK_EQ(s.tries(), uint64_t(9 * DestinationStamp::TriesPerStep));
}

TEST(found_once_held_and_saved) {
    Io io; io.winner = 2000; DestinationStamp s;
    s.begin(io, 0);
    bool found = false;
    const uint64_t now = run(s, io, Start, 100, &found);
    CHECK(found);
    CHECK(s.held());
    CHECK_EQ(s.valueFp(), 6500u);
    CHECK_EQ(io.held, 1);
    CHECK_EQ(io.saves, 1);
    CHECK_EQ(int(io.flash.job.state), 1);
    CHECK(!s.poll(io, now + 20));  // reported once
    CHECK(!s.searching(now + 20));
}

TEST(the_stamp_in_flash_is_used_at_once_after_a_reboot) {
    Io io; io.winner = 2000;
    { DestinationStamp s; s.begin(io, 0); run(s, io, Start, 100); }
    DestinationStamp s;
    s.begin(io, 100);
    CHECK(s.held());
    CHECK_EQ(s.valueFp(), 6500u);
    CHECK_EQ(io.saves, 1);  // nothing new to write
    CHECK(!s.unsaved());
}

TEST(progress_is_saved_every_minute_and_resumed) {
    Io io;
    uint64_t tries = 0; uint32_t work = 0;
    {
        DestinationStamp s;
        s.begin(io, 0);
        run(s, io, Start, 3000);  // one minute of passes
        CHECK_EQ(io.saves, 0);
        run(s, io, Start + DestinationStamp::SaveIntervalMs, 10);
        CHECK_EQ(io.saves, 1);
        CHECK(s.unsaved());
        CHECK(s.flush(io));  // restart from the menu
        CHECK(!s.unsaved());
        tries = s.tries(); work = s.workMs();
    }
    DestinationStamp s;
    s.begin(io, 0);
    CHECK(s.state() == State::Searching);
    CHECK_EQ(s.tries(), tries);
    CHECK_EQ(s.workMs(), work);
    s.poll(io, Start);
    CHECK(s.tries() > tries);
}

TEST(another_identity_starts_its_own_search) {
    Io io; io.winner = 2000;
    { DestinationStamp s; s.begin(io, 0); run(s, io, Start, 100); }
    io.identity = 2;  // also a key collision in NVS: the whole destination hash is compared
    DestinationStamp s;
    s.begin(io, 0);
    CHECK(s.state() == State::Searching);
    CHECK_EQ(s.tries(), uint64_t(0));
}

TEST(a_higher_target_makes_a_new_stamp) {
    Io io; io.winner = 2000;
    { DestinationStamp s; s.begin(io, 0); run(s, io, Start, 100); }
    io.target = 6656;  // above the value held: hold() refuses it
    DestinationStamp s;
    s.begin(io, 0);
    CHECK(s.state() == State::Searching);
    CHECK_EQ(s.tries(), uint64_t(0));
    CHECK_EQ(int(s.targetFp()), 6656);
}

TEST(progress_for_another_target_is_not_resumed) {
    Io io;
    { DestinationStamp s; s.begin(io, 0); run(s, io, Start, 10); s.flush(io); }
    io.target = 6016;
    DestinationStamp s;
    s.begin(io, 0);
    CHECK_EQ(s.tries(), uint64_t(0));
}

TEST(a_damaged_stamp_in_flash_is_made_again) {
    Io io; io.winner = 2000;
    { DestinationStamp s; s.begin(io, 0); run(s, io, Start, 100); }
    io.flash.job.stamp[0] ^= 1;
    DestinationStamp s;
    s.begin(io, 0);
    CHECK(s.state() == State::Searching);
    bool found = false;
    run(s, io, Start, 100, &found);
    CHECK(found);
}

TEST(a_failed_write_keeps_the_stamp_in_use_and_is_retried) {
    Io io; io.winner = 2000; io.saveWorks = false; DestinationStamp s;
    s.begin(io, 0);
    bool found = false;
    run(s, io, Start, 100, &found);
    CHECK(found);
    CHECK(s.held());
    CHECK(s.unsaved());
    CHECK(!s.flush(io));
    io.saveWorks = true;
    CHECK(s.flush(io));
    CHECK(!s.unsaved());
}

TEST(a_core_error_stops_the_search) {
    Io io; io.stepFails = true; DestinationStamp s;
    s.begin(io, 0);
    CHECK(!s.poll(io, Start));
    CHECK(s.state() == State::Failed);
    CHECK(s.flush(io));
    CHECK_EQ(io.saves, 0);  // a broken job is not stored
    io.startFails = true;
    s.begin(io, 0);
    CHECK(s.state() == State::Failed);
}

using handheld::announce::StampFollowUp;
constexpr uint8_t Lora = 1, Hub = 2;

TEST(follow_up_goes_only_to_the_interface_that_refused_it) {
    StampFollowUp f;
    f.announced(false, Lora | Hub);
    f.stampFound(1000);
    CHECK_EQ(int(f.take(1000, Lora | Hub)), Lora | Hub);
    f.announced(true, Lora);  // the hub's socket was full
    CHECK_EQ(int(f.needed()), int(Hub));
    CHECK_EQ(int(f.take(1000 + StampFollowUp::RetryMs - 1, Lora | Hub)), 0);
    CHECK_EQ(int(f.take(1000 + StampFollowUp::RetryMs, Lora | Hub)), int(Hub));
    f.announced(true, Hub);
    CHECK_EQ(int(f.take(1000000, Lora | Hub)), 0);
}

TEST(follow_up_waits_for_an_interface_that_is_down) {
    StampFollowUp f;
    f.announced(false, Hub);
    f.stampFound(1000);
    CHECK_EQ(int(f.take(1000, Lora)), 0);          // LoRa never carried the unstamped one
    CHECK_EQ(int(f.take(5000, Lora | Hub)), int(Hub));  // at once when the hub is back
    CHECK_EQ(int(f.take(5000, Lora | Hub)), 0);
}

TEST(follow_up_state_across_other_announces) {
    StampFollowUp f;
    CHECK_EQ(int(f.take(1000, Lora | Hub)), 0);  // stamp from flash, nothing went out unstamped
    f.announced(false, Lora);
    f.announced(false, Hub);  // announce of the hub connection, LoRa busy: both need it
    f.announced(false, 0);
    CHECK_EQ(int(f.needed()), Lora | Hub);
    f.announced(true, Hub);   // a periodic announce that LoRa refused
    CHECK_EQ(int(f.take(1000, Lora | Hub)), int(Lora));
    f.deferred(1000);         // not built: soon again
    CHECK_EQ(int(f.take(1000 + StampFollowUp::DeferredMs, Lora | Hub)), int(Lora));
}

int main() { return bothy_test::runAll(); }
