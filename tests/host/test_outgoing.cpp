// Outgoing LXMF decisions (src/core/protocol, 2026-12-24): timestamps, lost transfers, route discovery.
#include <vector>

#include "check.h"
#include "protocol/OutgoingContract.h"
#include "protocol/OutgoingTimestamp.h"
#include "protocol/RouteDiscovery.h"

using namespace handheld::outgoing;

namespace {
// The flash side of the allocator: what a reboot finds.
struct Flash {
    uint64_t mark = 0;
    int writes = 0;
    bool works = true;
};
uint64_t take(TimestampAllocator& t, Flash& flash, uint64_t now) {
    uint64_t v = 0;
    const bool ok = t.next(now, [&](uint64_t mark) {
        if (!flash.works) return false;
        flash.mark = mark;
        ++flash.writes;
        return true;
    }, v);
    return ok ? v : 0;
}
constexpr uint64_t Ahead = TimestampAllocator::ReserveMs;
constexpr uint64_t T = 1798100000250ull;
}  // namespace

TEST(two_sends_never_share_a_timestamp) {
    TimestampAllocator t; Flash flash;
    CHECK_EQ(take(t, flash, T), T);
    CHECK_EQ(take(t, flash, T), T + 1);
    CHECK_EQ(take(t, flash, T), T + 2);
    CHECK_EQ(take(t, flash, T + 500), T + 500);
    CHECK_EQ(take(t, flash, T + Ahead), T + Ahead);
    CHECK_EQ(flash.writes, 1);  // all inside the reserved range
    CHECK_EQ(take(t, flash, T + Ahead + 1), T + Ahead + 1);
    CHECK_EQ(flash.writes, 2);
    CHECK(timestampSeconds(T) != timestampSeconds(T + 1));
}

TEST(a_reboot_with_a_stale_or_missing_clock_goes_on_after_the_mark) {
    Flash flash;
    { TimestampAllocator t; take(t, flash, T); take(t, flash, T); }
    TimestampAllocator t; t.restore(flash.mark);
    CHECK_EQ(flash.mark, T + Ahead);
    CHECK_EQ(take(t, flash, T - 86400000), T + Ahead + 1);  // clock a day behind
    CHECK_EQ(take(t, flash, 12000), T + Ahead + 2);         // no clock: uptime
    CHECK_EQ(take(t, flash, T + Ahead + 9000), T + Ahead + 9000);  // clock right again
    CHECK_EQ(flash.writes, 2);
}

TEST(a_backward_correction_never_repeats_a_timestamp) {
    TimestampAllocator t; Flash flash;
    take(t, flash, T);
    CHECK_EQ(take(t, flash, T - 10000), T + 1);
}

TEST(a_failed_save_gives_no_timestamp) {
    TimestampAllocator t; Flash flash;
    CHECK_EQ(take(t, flash, T), T);
    flash.works = false;
    CHECK_EQ(take(t, flash, T + 5), T + 5);        // still inside the saved range
    CHECK_EQ(take(t, flash, T + Ahead + 1), 0u);
    flash.works = true;
    CHECK_EQ(take(t, flash, T + Ahead + 1), T + Ahead + 1);
}

TEST(lost_transfer_is_unconfirmed_only_when_every_part_was_sent) {
    CHECK(lostTransfer(3, 0b111) == ResourceOutcome::Unconfirmed);
    CHECK(lostTransfer(8, 0xFF) == ResourceOutcome::Unconfirmed);
    CHECK(lostTransfer(3, 0b101) == ResourceOutcome::NetworkFailure);
    CHECK(lostTransfer(3, 0) == ResourceOutcome::NetworkFailure);
    CHECK(lostTransfer(0, 0) == ResourceOutcome::NetworkFailure);
}

TEST(resource_receipts_name_the_transfer_and_the_part) {
    for (uint8_t transfer = 1; transfer <= 3; ++transfer)
        for (uint8_t part = 0; part <= 8; ++part) {
            const uint8_t tag = resourceTag(transfer, part);
            const uint32_t tagged = receiptGeneration(GenerationMax, tag);
            CHECK(tag != 0);
            CHECK_EQ(receiptOwner(tagged), GenerationMax);
            CHECK_EQ(int(receiptTag(tagged)), int(tag));
            CHECK_EQ(int(tag >> 4), int(transfer));
        }
    CHECK_EQ(int(receiptTag(receiptGeneration(7, 0))), 0);  // plain packets are untouched
    CHECK_EQ(receiptGeneration(7, 0), 7u);
}

TEST(queued_counts_only_what_still_needs_an_interface) {
    const auto q = LXMFStatus::QUEUED;
    CHECK(!awaitsSending(Phase::Query, q, false, false));       // storage scan, empty outbox
    CHECK(!awaitsSending(Phase::Free, q, false, false));
    CHECK(awaitsSending(Phase::Saving, q, false, false));
    CHECK(awaitsSending(Phase::Ready, q, false, false));
    CHECK(awaitsSending(Phase::AwaitProof, q, false, false));   // still in the LoRa queue
    CHECK(!awaitsSending(Phase::AwaitProof, LXMFStatus::SENT, false, false));  // on the air
    CHECK(awaitsSending(Phase::Relay, LXMFStatus::PROP_QUEUED, false, false));
    CHECK(!awaitsSending(Phase::Relay, LXMFStatus::PROP_SENDING, false, true));
    CHECK(!awaitsSending(Phase::Resource, q, false, false));
    CHECK(!awaitsSending(Phase::Settled, LXMFStatus::FAILED, false, false));
    CHECK(!awaitsSending(Phase::Ready, q, true, false));        // cancelled
    CHECK(!awaitsSending(Phase::Ready, LXMFStatus::DELIVERED, false, false));
}

TEST(a_relay_failure_does_not_hide_a_copy_that_may_have_arrived) {
    CHECK(knownOutcome(LXMFStatus::PROP_REJECTED, true) == LXMFStatus::UNCONFIRMED);
    CHECK(knownOutcome(LXMFStatus::PROP_UNAVAILABLE, true) == LXMFStatus::UNCONFIRMED);
    CHECK(knownOutcome(LXMFStatus::FAILED, true) == LXMFStatus::UNCONFIRMED);
    CHECK(knownOutcome(LXMFStatus::PROP_REJECTED, false) == LXMFStatus::PROP_REJECTED);
    CHECK(knownOutcome(LXMFStatus::PROPAGATED, true) == LXMFStatus::PROPAGATED);
    CHECK(knownOutcome(LXMFStatus::DELIVERED, true) == LXMFStatus::DELIVERED);
    CHECK(knownOutcome(LXMFStatus::PROP_QUEUED, true) == LXMFStatus::PROP_QUEUED);
}

TEST(discovery_on_a_live_interface_gives_up_after_seven_requests) {
    uint8_t count = 0; uint32_t total = 0; int requests = 0;
    for (;;) {
        const auto step = nextDiscovery(count, false, false);
        if (step.giveUp) break;
        count = step.count; total += step.delayMs; ++requests;
    }
    CHECK_EQ(requests, 7);
    CHECK_EQ(total, 70000u);
}

TEST(a_message_waits_for_its_uplink_without_end) {
    uint8_t count = 0; bool waiting = false; uint64_t elapsed = 0; int requests = 0;
    while (elapsed < 48ull * 3600000) {
        const auto step = nextDiscovery(count, waiting, true);
        CHECK(!step.giveUp);
        CHECK(step.waiting);
        if (step.giveUp) return;
        count = step.count; waiting = step.waiting; elapsed += step.delayMs; ++requests;
    }
    CHECK(requests < 110);  // LoRa air time: two an hour after the first minute
}

TEST(the_return_of_the_uplink_starts_a_full_round) {
    for (int sent = 1; sent <= 40; ++sent) {  // 7 included
        uint8_t count = 0; bool waiting = false;
        for (int i = 0; i < sent; ++i) {
            const auto step = nextDiscovery(count, waiting, true);
            count = step.count; waiting = step.waiting;
        }
        int requests = 0;
        for (;;) {
            const auto step = nextDiscovery(count, waiting, false);
            if (step.giveUp) break;
            count = step.count; waiting = step.waiting; ++requests;
        }
        CHECK_EQ(requests, 7);
    }
}

TEST(other_messages_for_the_peer_find_the_lost_route) {
    LostRoutes<int, 2> lost;
    uint8_t a[16]{1}, b[16]{2}, c[16]{3};
    CHECK(lost.find(a) == nullptr);
    lost.remember(a, 10); lost.remember(b, 20); lost.remember(a, 11);
    CHECK(lost.find(a) && *lost.find(a) == 11);
    CHECK(lost.find(b) && *lost.find(b) == 20);
    lost.remember(c, 30);  // full: the oldest entry goes
    CHECK(lost.find(a) == nullptr);
    CHECK(lost.find(c) && *lost.find(c) == 30);
    lost.forget(b);
    CHECK(lost.find(b) == nullptr);
}

TEST(manual_node_is_asked_a_bounded_number_of_times) {
    NodeProbe probe; uint8_t a[16]{1}, b[16]{2};
    auto run = [&](const uint8_t* node, uint64_t from, uint64_t to) {
        int requests = 0;
        for (uint64_t t = from; t < to; t += 2000) requests += probe.due(node, t);
        return requests;
    };
    CHECK_EQ(run(a, 1000, 101000), 7);           // the first round
    CHECK_EQ(run(a, 101000, 1701000), 0);        // then one every 30 min
    CHECK_EQ(run(a, 1701000, 3601000), 1);
    probe.restart();                             // an interface came up, or a new wait
    CHECK_EQ(run(a, 3601000, 3701000), 7);
    CHECK_EQ(run(b, 3801000, 3901000), 7);       // another node
    for (int i = 0; i < 5; ++i) { probe.restart(); CHECK(!probe.due(b, 3862000 + i)); }  // flapping: 10 s apart at least
}

// D51: messages that wait for their recipient.
TEST(waiting_recipients_are_asked_for_rarely) {
    PeerAsk ask;
    auto run = [&](uint32_t waiting, uint64_t from, uint64_t to) {
        std::vector<int> rows;
        for (uint64_t t = from; t < to; t += 2000)
            if (const int row = ask.due(waiting, t); row >= 0) rows.push_back(row);
        return rows;
    };
    CHECK(run(0, 0, 100000).empty());
    CHECK(run(0b10010, 100000, 600000).empty());  // it was just searched for: not again at once
    CHECK(run(0b10010, 600000, 2600000) == (std::vector<int>{1, 4, 1, 4}));  // 10 min apart, in turn
    PeerAsk up;  // an interface came up: each once, 10 s apart, then slowly again
    up.due(0, 0); up.restart();
    int n = 0;
    for (uint64_t t = 2000; t < 300000; t += 2000) n += up.due(0b10011, t) >= 0;
    CHECK_EQ(n, 3);
    for (int i = 0; i < 5; ++i) { up.restart(); }
    int again = 0;
    for (uint64_t t = 300000; t < 302000; t += 100) { up.restart(); again += up.due(0b10011, t) >= 0; }
    CHECK(again <= 1);  // a flapping interface: 10 s apart at least
    CHECK(up.due(1u << 19, 900000000) == 19);  // the last row, after the others went
    CHECK(up.due(1u, 1800000000) == 0);
}

TEST(only_a_message_that_never_left_may_wait) {
    CHECK(mayWaitForPeer(0, false, LXMFStatus::QUEUED));
    CHECK(mayWaitForPeer(0, false, LXMFStatus::PROP_QUEUED));
    CHECK(!mayWaitForPeer(1, false, LXMFStatus::QUEUED));
    CHECK(!mayWaitForPeer(0, true, LXMFStatus::QUEUED));
    CHECK(!mayWaitForPeer(0, false, LXMFStatus::PROP_SENDING));
}

TEST(only_a_message_not_uploaded_goes_back_to_direct) {
    using handheld::messaging::leavesRelay;
    CHECK(leavesRelay(7, 1));
    for (int from = 8; from <= handheld::messaging::LastStatus; ++from)
        if (handheld::messaging::relayStatus(uint8_t(from))) CHECK(!leavesRelay(uint8_t(from), 1));
    for (int to : {0, 2, 3, 6}) CHECK(!leavesRelay(7, uint8_t(to)));
    for (int to : {4, 5, 8, 9, 10, 12, 13}) CHECK(leavesRelay(7, uint8_t(to)));
    CHECK(leavesRelay(1, 2));
}

int main() { return bothy_test::runAll(); }
