// Which link gives up its slot when the table is full (src/core/protocol/LinkSlots.h, 2026-12-24).
#include "check.h"
#include "protocol/LinkCloses.h"
#include "protocol/LinkSlots.h"

using namespace RustLinkSlots;

namespace {
Slot idle(uint32_t ms) { Slot s; s.established = true; s.idleMs = ms; return s; }
Slot busy(uint32_t ms) { Slot s = idle(ms); s.busy = true; return s; }
Slot halfOpen(uint32_t age) { Slot s; s.halfOpen = true; s.ageMs = age; s.handshakeMs = 12000; return s; }
Slot opening() { return Slot{}; }  // our own handshake: neither
}  // namespace

TEST(the_link_unused_for_longest_goes) {
    const Slot s[] = {idle(56000), idle(130000), idle(21000), idle(12000)};  // e2e hub-large
    CHECK_EQ(victim(s, 4, false), 1);
}

TEST(a_busy_link_never_goes) {
    const Slot s[] = {busy(900000), idle(20000), busy(500000), opening()};
    CHECK_EQ(victim(s, 4, false), 1);
    const Slot all[] = {busy(900000), busy(1), busy(500000), opening()};
    CHECK_EQ(victim(all, 4, false), -1);
    Slot early = halfOpen(60000); early.busy = true;  // already receiving
    const Slot t[] = {early, busy(1)};
    CHECK_EQ(victim(t, 2, false), -1);
}

TEST(a_link_just_used_stays) {
    const Slot s[] = {idle(IdleMinMs - 1), idle(0), busy(50000), opening()};
    CHECK_EQ(victim(s, 4, false), -1);
}

TEST(lost_handshake_then_idle_link_then_running_handshake) {
    const Slot lost[] = {idle(900000), halfOpen(12000), halfOpen(40000), halfOpen(100)};
    CHECK_EQ(victim(lost, 4, false), 2);
    const Slot running[] = {halfOpen(3000), idle(15000), busy(1), busy(1)};
    CHECK_EQ(victim(running, 4, false), 1);
    const Slot only[] = {halfOpen(3000), halfOpen(5000), busy(1), idle(500)};
    CHECK_EQ(victim(only, 4, false), 1);
}

TEST(unconfirmed_requests_displace_one_established_link_at_most) {
    Slot s[] = {idle(900000), idle(800000), idle(700000), idle(600000)};
    const int first = victim(s, 4, true);
    CHECK_EQ(first, 0);
    s[0] = halfOpen(0);  // never confirmed
    for (uint32_t age = 0; age < 12000; age += 1000) {
        s[0].ageMs = age;
        CHECK_EQ(victim(s, 4, true), -1);
    }
    s[0].ageMs = 12000;
    CHECK_EQ(victim(s, 4, true), 0);   // the lost one, again and again, never links 1-3
    s[0].busy = true;                  // open and in use counts too
    CHECK_EQ(victim(s, 4, true), -1);
    CHECK_EQ(victim(s, 4, false), 1);  // our own message still finds a slot
}

namespace {
using handheld::TxOffer;
using Event = handheld::TxReceiptEvent;
struct Wire {
    LinkCloses<3> closes;
    TxOffer answer = TxOffer::Queued;
    uint32_t generation = 5, sequence = 0;
    int offers = 0, released = 0;
    bool inlineStart = false;
    bool add(uint8_t id, uint64_t now) {
        uint8_t link[16]{id}, raw[99]{id};
        return closes.add(link, raw, sizeof raw, 1, generation, now);
    }
    bool holds(uint8_t id) const { uint8_t link[16]{id}; return closes.holds(link); }
    bool receipt(Event e) { return closes.receipt(sequence, e, [this](const uint8_t*) { ++released; }); }
    void poll(uint64_t now) {
        closes.poll(now, [this](uint8_t) { return generation; },
            [this](const LinkCloses<3>::Entry& e) {
                ++offers; sequence = e.sequence;
                if (inlineStart) receipt(Event::Started);
                return answer;
            }, [this](const uint8_t*) { ++released; });
    }
};
}  // namespace

TEST(a_refused_close_is_offered_again_and_keeps_its_registration) {
    Wire w; w.answer = TxOffer::Blocked;
    CHECK(w.add(1, 1000));
    w.poll(1000); w.poll(1100);
    CHECK_EQ(w.offers, 1);
    w.poll(1500);
    CHECK_EQ(w.offers, 2);
    CHECK(w.holds(1)); CHECK_EQ(w.released, 0);
    w.answer = TxOffer::Started; w.inlineStart = true;  // a socket reports before offer() returns
    w.poll(2000);
    CHECK(!w.holds(1)); CHECK_EQ(w.released, 1);
}

TEST(a_queued_close_is_held_until_it_starts) {
    Wire w;
    CHECK(w.add(1, 0));
    w.poll(0);
    for (uint64_t t = 0; t < 20000; t += 500) w.poll(t);
    CHECK_EQ(w.offers, 1);
    CHECK(w.receipt(Event::Validate)); CHECK(w.holds(1));
    CHECK(w.receipt(Event::Dropped)); CHECK(w.holds(1));  // the queue lost it: once more
    w.poll(20000);
    CHECK_EQ(w.offers, 2);
    CHECK(w.receipt(Event::Started)); CHECK_EQ(w.released, 1);
    CHECK(!w.receipt(Event::Started));
}

TEST(a_close_ends_with_its_interface_session_or_deadline) {
    Wire w;
    CHECK(w.add(1, 0)); w.poll(0);
    w.generation = 6;  // reconnected
    w.poll(100);
    CHECK_EQ(w.released, 1); CHECK_EQ(w.offers, 1);
    CHECK(w.add(2, 1000)); w.poll(1000);
    w.poll(1000 + LinkCloses<3>::WaitMs - 1); CHECK(w.holds(2));
    w.poll(1000 + LinkCloses<3>::WaitMs); CHECK(!w.holds(2));
    CHECK(!w.receipt(Event::Validate));  // a copy still in the queue is no longer valid
    w.generation = 0; CHECK(!w.add(3, 0));  // no interface
}

TEST(retained_closes_are_bounded) {
    Wire w;
    CHECK(w.add(1, 0)); CHECK(!w.add(1, 0)); CHECK(w.add(2, 0)); CHECK(w.closes.room()); CHECK(w.add(3, 0));
    CHECK(!w.closes.room()); CHECK(!w.add(4, 0));
    w.closes.clear([&](const uint8_t*) { ++w.released; });
    CHECK_EQ(w.released, 3); CHECK(w.closes.room());
}

int main() { return bothy_test::runAll(); }
