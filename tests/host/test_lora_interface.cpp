// LoRaInterface (src/core/transport) on a fake radio (fakes/radio/BoardRadio.h): recovery after TX and I/O failures,
// TX held back while a frame is arriving, no RX restart between packets, split reassembly.
#include "check.h"
#include "transport/LoRaInterface.h"
#include "Arduino.h"
#include "radio/RadioSettings.h"

using Bytes = std::vector<uint8_t>;

struct Rig {
    FakeRadio radio;
    LoRaInterface lora{&radio};
    std::vector<Bytes> got;
    Rig() {
        lora.setRawSink([this](const uint8_t* p, size_t n) { got.emplace_back(p, p + n); });
        CHECK(lora.start());
    }
    bool send(size_t n) { const Bytes b(n, 0x11); return lora.sendRaw(b.data(), b.size()); }
    void pass(uint32_t ms = 10) { fake::now += ms; lora.loop(); }
    void finishTx() { radio.txDone = true; pass(); }
};
static Bytes frame(uint8_t header, size_t payload, uint8_t fill = 0xAA) {
    Bytes f(payload + 1, fill);
    f[0] = header;
    return f;
}

TEST(retune_drains_then_retires_only_the_old_network) {
    Rig r;
    UserSettings next;
    const auto generation = r.lora.generation();
    unsigned changes = 0;
    auto apply = [&] {
        return applyLiveRadioSettings(r.radio, r.lora, next, true, [&] {
            ++changes;
            CHECK_EQ(r.lora.generation(), generation + changes);
            CHECK(!r.send(20));  // still paused while the runtime closes links
        });
    };
    CHECK(r.send(100));
    CHECK(apply() == RadioApply::Pending);
    CHECK_EQ(r.lora.generation(), generation);
    CHECK(r.radio.frequency != next.loraFrequency);
    r.finishTx();
    CHECK(apply() == RadioApply::Applied);
    CHECK_EQ(r.radio.frequency, next.loraFrequency);
    CHECK_EQ(changes, 1u);
    CHECK(apply() == RadioApply::Applied);
    --next.loraTxPower;
    CHECK(apply() == RadioApply::Applied);
    CHECK_EQ(r.radio.power, next.loraTxPower);
    CHECK_EQ(changes, 1u);
    ++next.loraSF;
    CHECK(apply() == RadioApply::Applied);
    CHECK_EQ(changes, 2u);
    CHECK(r.send(20));
}

TEST(tx_and_back_to_rx) {
    Rig r;
    CHECK(r.send(100));
    CHECK_EQ(r.radio.sent.size(), size_t(1));
    CHECK(!r.radio.receiving);
    r.finishTx();
    CHECK(r.radio.receiving);
    CHECK(!r.lora.busy());
}

// D45: a probe cancelled while the radio is being loaded, sent at once and from the queue.
TEST(a_probe_cancelled_at_the_last_moment_restores_rx) {
    for (int queued = 0; queued < 2; ++queued) {
        Rig r;
        static bool live;
        live = true;
        r.lora.setTxValidator(&live, [](void* p, const handheld::TxLease& l) { return !l.probe || *static_cast<bool*>(p); });
        handheld::TxLease probe;
        probe.generation = 1;
        probe.probe = 5;
        const Bytes b(84, 0x22);
        if (queued) CHECK(r.send(40));
        const size_t before = r.radio.sent.size();
        if (queued) CHECK(r.lora.offerLeased(b.data(), b.size(), probe) == handheld::TxOffer::Queued);
        r.radio.beforeTx = [] { live = false; };
        if (queued) r.finishTx();
        else CHECK(r.lora.offerLeased(b.data(), b.size(), probe) == handheld::TxOffer::Rejected);
        CHECK_EQ(r.radio.sent.size(), before);
        CHECK(r.radio.receiving && !r.lora.busy());
        uint32_t at = 0;
        CHECK_EQ(int(r.lora.probeStarted(at)), 0);
        CHECK(r.send(30));  // at once: not a failure, no pause
        CHECK_EQ(r.radio.sent.size(), before + 1);
    }
}

TEST(split_tx_sends_both_halves) {
    Rig r;
    CHECK(r.send(300));
    r.finishTx();
    CHECK_EQ(r.radio.sent.size(), size_t(2));
    CHECK_EQ(r.radio.sent[0].size(), size_t(255));
    CHECK_EQ(r.radio.sent[1].size(), size_t(47));
    r.finishTx();
    CHECK(r.radio.receiving);
}

TEST(one_tx_timeout_restores_rx_and_keeps_the_queue) {
    Rig r;
    CHECK(r.send(100));
    CHECK(r.send(50));  // queued
    const uint32_t generation = r.lora.generation();
    r.radio.txTimeout = true;
    r.pass();
    CHECK(r.lora.isOnline());
    CHECK(r.radio.receiving);
    CHECK_EQ(r.radio.begins, 0);
    CHECK_EQ(r.lora.generation(), generation);
    r.pass(1100);
    CHECK_EQ(r.radio.sent.size(), size_t(2));
    CHECK_EQ(r.radio.sent[1].size(), size_t(51));
}

TEST(repeated_tx_timeouts_reset_the_radio) {
    Rig r;
    for (int i = 0; i < 3; ++i) {
        CHECK(r.send(20));
        r.pass(1100);  // leaves the pacing of the previous failure
        r.radio.txTimeout = true;
        r.pass();
    }
    r.pass();
    CHECK(!r.lora.isOnline());
    r.pass(2100);
    CHECK_EQ(r.radio.begins, 1);
    CHECK(r.lora.isOnline());
    CHECK(r.radio.receiving);
}

TEST(io_failure_is_retried_with_growing_delay) {
    Rig r;
    const uint32_t generation = r.lora.generation();
    r.radio.online = r.radio.beginOk = false;
    r.pass();
    CHECK(!r.lora.isOnline());
    for (int i = 0; i < 6000; ++i) r.pass(100);  // 10 minutes
    CHECK(r.radio.begins >= 6 && r.radio.begins <= 10);
    r.radio.beginOk = true;
    for (int i = 0; i < 6100 && !r.lora.isOnline(); ++i) r.pass(100);
    CHECK(r.lora.isOnline());
    CHECK(r.radio.receiving);
    CHECK(r.lora.generation() != generation);  // old leases stay retired
    CHECK(r.send(10));
}

TEST(io_failure_during_tx_recovers_and_stop_cancels_it) {
    Rig r;
    CHECK(r.send(100));
    r.radio.online = false;
    r.pass();
    CHECK(!r.lora.isOnline());
    r.lora.stop();
    r.pass(60000);
    CHECK_EQ(r.radio.begins, 0);
}

TEST(tx_waits_for_a_packet_that_is_not_read_yet) {
    Rig r;
    r.radio.arrive(frame(0x10, 30));
    r.radio.packetAvailable = false;  // the interrupt has not been seen yet
    CHECK(r.send(100));
    CHECK(r.radio.sent.empty());
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
    r.pass();
    CHECK_EQ(r.radio.sent.size(), size_t(1));
}

TEST(tx_waits_for_a_frame_on_the_air) {
    Rig r;
    r.radio.irq = 0x0014;  // preamble and header
    CHECK(r.send(100));
    r.pass(300);
    CHECK(r.radio.sent.empty());
    r.radio.arrive(frame(0x10, 200));
    r.pass();
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
    CHECK_EQ(r.radio.sent.size(), size_t(1));
}

TEST(a_false_preamble_only_delays_tx) {
    Rig r;
    r.radio.irq = 0x0004;
    CHECK(r.send(100));
    r.pass(20);
    CHECK(r.radio.sent.empty());
    r.pass(60);  // 31 symbols of 2.048 ms
    CHECK_EQ(r.radio.sent.size(), size_t(1));
}

TEST(rx_is_not_restarted_between_packets) {
    Rig r;
    const int receives = r.radio.receives;
    bool first = true;
    r.lora.setRawSink([&](const uint8_t* p, size_t n) {
        r.got.emplace_back(p, p + n);
        if (first) { first = false; r.radio.arrive(frame(0x20, 40)); }  // arrives while the first is delivered
    });
    r.radio.arrive(frame(0x10, 30));
    r.pass();
    r.pass();
    CHECK_EQ(r.got.size(), size_t(2));
    CHECK_EQ(r.radio.receives, receives);
}

TEST(a_radio_that_left_rx_is_put_back) {
    Rig r;
    r.pass(31000);
    r.radio.receiving = false;
    r.pass(31000);
    CHECK(r.radio.receiving);
}

TEST(split_rx) {
    Rig r;
    r.radio.arrive(frame(0x31, 254, 1));
    r.pass();
    CHECK(r.lora.busy());
    r.radio.arrive(frame(0x31, 60, 2));
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
    CHECK_EQ(r.got[0].size(), size_t(314));
    CHECK(r.got[0][253] == 1 && r.got[0][254] == 2);
    CHECK(!r.lora.busy());
}

TEST(orphan_second_half_does_not_pair_with_the_next_packet) {
    Rig r;
    r.radio.arrive(frame(0x31, 60, 2));  // its first half was missed
    r.pass();
    CHECK(!r.lora.busy());
    r.radio.arrive(frame(0x31, 254, 3));  // same sequence nibble by chance
    r.pass();
    r.radio.arrive(frame(0x31, 10, 4));
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
    CHECK_EQ(r.got[0].size(), size_t(264));
}

TEST(stale_or_interrupted_first_half_is_dropped) {
    Rig r;
    r.radio.arrive(frame(0x31, 254));
    r.pass();
    r.pass(r.lora.splitRxTimeoutMs() + 1);
    CHECK(!r.lora.busy());
    r.radio.arrive(frame(0x31, 254));
    r.pass();
    r.radio.arrive(frame(0x40, 20));  // another packet: the second half was missed
    r.pass();
    CHECK(!r.lora.busy());
    CHECK_EQ(r.got.size(), size_t(1));
    r.radio.arrive(frame(0x31, 30));
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
}

TEST(a_second_half_that_never_ends_escalates) {
    Rig r;
    for (int i = 0; i < 3; ++i) {
        CHECK(r.send(300));
        r.pass(1100);
        r.finishTx();  // the first half goes out every time
        r.radio.txTimeout = true;
        r.pass();
    }
    r.pass();
    CHECK(!r.lora.isOnline());
}

TEST(tx_that_never_starts_escalates) {
    Rig r;
    r.radio.failStarts = 100;
    for (int i = 0; i < 3; ++i) {
        CHECK(!r.send(20));  // Blocked: the pump keeps it
        r.pass(1100);
    }
    CHECK(!r.lora.isOnline());
}

TEST(a_failed_radio_does_not_keep_the_wake_pin) {
    Rig r;
    CHECK(r.radio.wake);
    r.radio.online = r.radio.beginOk = false;
    r.pass();
    CHECK(!r.radio.wake);
    r.pass(2100);
    CHECK(r.radio.begins == 1 && !r.radio.wake);
    r.radio.beginOk = true;
    r.pass(4100);
    CHECK(r.lora.isOnline() && r.radio.wake);
    r.lora.stop();
    CHECK(!r.radio.wake);
}

TEST(a_frame_that_ends_while_tx_is_prepared_is_kept) {
    Rig r;
    r.radio.late = frame(0x10, 30);
    CHECK(r.send(100));  // queued
    CHECK(r.radio.sent.empty());
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
    r.pass();
    CHECK_EQ(r.radio.sent.size(), size_t(1));
}

TEST(detections_without_a_packet_hold_tx_for_a_bounded_time) {
    for (uint32_t step : {10u, 300u, 1500u}) {
        Rig r;
        r.radio.irq = 0x0004;
        CHECK(r.send(100));
        const uint32_t start = fake::now;
        for (int i = 0; i < 1000 && r.radio.sent.empty(); ++i) {
            r.radio.irq = i % 2 ? 0x0014 : 0x0004;  // a new detection on every look
            r.pass(step);
        }
        CHECK_EQ(r.radio.sent.size(), size_t(1));
        std::printf("polls every %u ms: sent after %u ms\n", unsigned(step), unsigned(fake::now - start));
        CHECK(fake::now - start <= 900 + 2 * step);
    }
}

TEST(a_header_after_an_old_preamble_holds_tx) {
    Rig r;
    r.radio.irq = 0x0004;
    CHECK(r.send(100));
    r.radio.raise = 0x0010;
    r.pass(80);  // the preamble is stale, but its header arrived just now
    CHECK(r.radio.sent.empty());
    CHECK_EQ(int(r.radio.irq), 0x0014);
    r.radio.arrive(frame(0x10, 30));
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));
}

TEST(two_waiting_packets_are_read_in_one_pass) {
    Rig r;
    r.radio.arrive(frame(0x10, 0));  // a runt first
    r.radio.arrive(frame(0x20, 30));
    r.radio.arrive(frame(0x30, 30));
    r.pass();
    CHECK_EQ(r.got.size(), size_t(1));  // bounded: the third waits
    r.pass();
    CHECK_EQ(r.got.size(), size_t(2));
}

int main() { return bothy_test::runAll(); }
