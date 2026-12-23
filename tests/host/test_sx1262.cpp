// The SX1262 driver (src/core/radio/SX1262.cpp) on a model of the chip that decodes the SPI commands. Things happen on the
// air between two commands (chip.after) or while another owner has the bus (chip.onBusWait).
#include "check.h"
#include "../../src/core/radio/SX1262.h"
#include "driver/gpio.h"
#include "hal/SharedSPIBus.h"
#include "hal/gpio_ll.h"
#include "runtime/ServiceWake.h"
#include <functional>
#include <map>

using Bytes = std::vector<uint8_t>;
enum : uint8_t { CS = 3, RST = 4, DIO1 = 5, BUSY = 6 };

struct Chip {
    std::map<uint16_t, uint8_t> reg;
    uint8_t fifo[256] = {}, length = 0, start = 0, next = 0, rssi = 0, packetType = 0, mode = 2, sf = 0;
    uint16_t irq = 0, dioMask = 0;
    int commands = 0;
    int wedgeAfter = -1;     // BUSY stays high after this many commands
    uint32_t slowMs = 0;     // BUSY time after every command
    uint32_t busyUntil = 0;
    std::function<void(uint8_t)> after;  // a command ended (opcode)
    std::function<void()> onBusWait;
    bool attached = false, masked = false;
    Bytes cmd;

    void reset() { *this = fresh(*this); }
    static Chip fresh(const Chip& old) {
        Chip c;
        c.reg = {{0x0740, 0x14}, {0x0741, 0x24}};
        c.commands = old.commands;
        c.wedgeAfter = old.wedgeAfter;
        c.slowMs = old.slowMs;
        c.after = old.after;
        c.onBusWait = old.onBusWait;
        c.attached = old.attached;
        c.masked = old.masked;
        return c;
    }
    bool dio1() const { return (irq & dioMask) != 0; }
    bool busy() const { return (wedgeAfter >= 0 && commands >= wedgeAfter) || int32_t(busyUntil - fake::now) > 0; }
    void arrive(const Bytes& p, uint8_t signal, bool crcOk = true) {
        if (mode != 5) return;
        start = next;
        for (uint8_t b : p) fifo[next++] = b;
        length = uint8_t(p.size());
        rssi = signal;
        irq |= uint16_t(0x001E | (crcOk ? 0 : 0x40));
    }
    uint8_t transfer(uint8_t out) {
        cmd.push_back(out);
        const size_t n = cmd.size();
        const uint8_t op = cmd[0];
        if (n == 2 && op == 0xC0) return uint8_t(mode << 4);
        if (op == 0x1D && n == 5) return reg[uint16_t(cmd[1] << 8 | cmd[2])];
        if (op == 0x1E && n > 3) return fifo[uint8_t(cmd[1] + n - 4)];
        if (n < 3) return 0;
        const size_t i = n - 3;
        switch (op) {
            case 0x11: return packetType;
            case 0x12: return i ? uint8_t(irq) : uint8_t(irq >> 8);
            case 0x13: return i ? start : length;
            case 0x14: return i == 0 ? rssi : 0;
            default: return 0;
        }
    }
    void end() {
        if (cmd.empty()) return;
        const Bytes c = std::move(cmd);
        cmd.clear();
        ++commands;
        busyUntil = fake::now + slowMs;
        switch (c[0]) {
            case 0x80: mode = c[1] ? 3 : 2; break;
            case 0x82: mode = 5; next = 0; break;
            case 0x83: mode = 6; break;
            case 0x8A: packetType = c[1]; break;
            case 0x8B: sf = c[1]; break;
            case 0x08: dioMask = uint16_t(c[3] << 8 | c[4]); break;
            case 0x02: irq &= uint16_t(~(c[1] << 8 | c[2])); break;
            case 0x0D: reg[uint16_t(c[1] << 8 | c[2])] = c[3]; break;
            default: break;
        }
        if (after) after(c[0]);
    }
};
static Chip chip;

uint8_t SPIClass::transfer(uint8_t out) { return chip.transfer(out); }
void fake::busWait() { if (chip.onBusWait) chip.onBusWait(); }
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t pin, uint8_t level) {
    if (pin == CS && level == HIGH) chip.end();
    if (pin == RST && level == LOW) chip.reset();
}
int digitalRead(uint8_t pin) {
    if (pin == DIO1) return chip.dio1();
    if (pin != BUSY || !chip.busy()) return LOW;
    ++fake::now;  // the driver polls it
    return HIGH;
}
void attachInterrupt(uint8_t pin, void (*)(), int mode) {
    CHECK(pin == DIO1 && mode == ONHIGH_WE);
    chip.attached = true;
    chip.masked = false;
}
void detachInterrupt(uint8_t pin) { if (pin == DIO1) chip.attached = false; }
void gpio_intr_enable(gpio_num_t) { chip.masked = false; }
void gpio_ll_intr_disable(int*, uint32_t) { chip.masked = true; }
namespace handheld { void serviceWakeFromIsr() {} }

struct Rig {
    SPIClass spi;
    SX1262 radio{&spi, CS, 0, 0, 0, RST, DIO1, BUSY};
    Rig() {
        chip = Chip::fresh(Chip{});
        CHECK(radio.begin(868000000));
        radio.setSpreadingFactor(8);
        radio.receive();
        CHECK(radio.isRadioOnline());
        CHECK_EQ(int(chip.mode), 5);
    }
    Bytes read() {
        const int n = radio.parsePacket();
        return n > 0 ? Bytes(radio.packetBuffer(), radio.packetBuffer() + n) : Bytes{};
    }
};
static const Bytes A(60, 0xA1), B(90, 0xB2);

TEST(reads_a_packet_and_stays_in_rx) {
    Rig r;
    chip.arrive(A, 160);
    CHECK(r.read() == A);
    CHECK_EQ(r.radio.packetRssi(), -80);
    CHECK_EQ(int(chip.mode), 5);
    CHECK(!chip.dio1());
    chip.arrive(B, 100, false);
    CHECK(r.read().empty());  // CRC error
    CHECK_EQ(int(chip.mode), 5);
}

// B ends after the k-th command of the reading of A, for every k and every pair of verdicts.
TEST(a_packet_that_ends_during_the_read_is_never_mixed_up) {
    for (int verdicts = 0; verdicts < 4; ++verdicts) {
        const bool goodA = verdicts & 1, goodB = verdicts & 2;
        for (int k = 1; k <= 7; ++k) {
            Rig r;
            chip.arrive(A, 160, goodA);
            int n = 0;
            uint8_t before = 0;
            chip.after = [&](uint8_t op) { if (++n == k) { before = op; chip.arrive(B, 100, goodB); } };
            std::vector<Bytes> got;
            for (int pass = 0; pass < 3; ++pass) {
                const Bytes p = r.read();
                if (p.empty()) continue;
                got.push_back(p);
                CHECK(p == A ? goodA : p == B && goodB);
                CHECK_EQ(r.radio.packetRssi(), p == A ? -80 : -50);
            }
            if (n < k) chip.after = nullptr;
            // Only a B that ends between the first status read and the clear shares A's flags: with a bad A it is lost.
            const bool sharesFlags = k == 1;
            if (goodB && n >= k && !(sharesFlags && !goodA)) CHECK(!got.empty() && got.back() == B);
            if (!goodA && !goodB) CHECK(got.empty());
            CHECK(!chip.dio1());
            CHECK_EQ(int(chip.mode), 5);
            CHECK(before != 0 || n < k);
        }
    }
}

TEST(the_whole_read_has_the_bus) {
    Rig r;
    chip.arrive(A, 160);
    int waits = 0;
    chip.onBusWait = [&] { ++waits; };
    CHECK(r.read() == A);
    CHECK_EQ(waits, 1);
}

TEST(begin_packet_does_not_destroy_a_packet) {
    // While another owner has the bus, right after the status read, and right after standby was sent.
    for (int when = 0; when < 2; ++when) {
        Rig r;
        bool done = false;
        const auto arrive = [&] { if (!done) { done = true; chip.arrive(A, 160); } };
        if (when == 0) chip.onBusWait = arrive;
        else chip.after = [&](uint8_t op) { if (op == 0x12) arrive(); };
        CHECK_EQ(r.radio.beginPacket(), int(SX1262::RxBusy));
        CHECK(r.radio.packetAvailable);
        CHECK(r.read() == A);
        CHECK_EQ(int(chip.mode), 5);  // RX again, also when it was stopped
        CHECK_EQ(r.radio.beginPacket(), 1);
    }
}

TEST(begin_packet_waits_for_a_detection_unless_told) {
    Rig r;
    chip.irq = 0x0004;
    CHECK_EQ(r.radio.beginPacket(), int(SX1262::RxBusy));
    CHECK_EQ(int(chip.mode), 5);
    CHECK_EQ(r.radio.beginPacket(0, true), 1);
}

// A cancellation at any moment up to the TX command: during any bus wait or after any command before it.
TEST(a_gated_packet_can_be_cancelled_until_the_tx_command) {
    int cancelledRuns = 0;
    for (int when = 0; when < 40; ++when) {
        Rig r;
        chip.slowMs = 2;
        bool live = true, sentTx = false, cancelledInTime = false;
        int n = 0;
        chip.onBusWait = [&] { if (n++ == when) { live = false; cancelledInTime = !sentTx; } };
        chip.after = [&](uint8_t op) { sentTx |= op == 0x83; };
        CHECK_EQ(r.radio.beginPacket(), 1);
        CHECK_EQ(r.radio.write(A.data(), A.size()), A.size());
        const SX1262::TxGate gate{[](void* p) { return *static_cast<bool*>(p); }, &live};
        const int started = r.radio.endPacket(true, gate);
        CHECK_EQ(started, cancelledInTime ? int(SX1262::TxCancelled) : 1);
        CHECK_EQ(sentTx, !cancelledInTime);
        if (!cancelledInTime) continue;
        ++cancelledRuns;
        CHECK(r.radio.isRadioOnline() && !r.radio.isTxBusy() && !r.radio.txFailed());
        r.radio.receive();
        CHECK_EQ(int(chip.mode), 5);
        CHECK_EQ(r.radio.beginPacket(), 1);  // the next one is not affected
        CHECK_EQ(r.radio.write(B.data(), B.size()), B.size());
        CHECK_EQ(r.radio.endPacket(true), 1);
        CHECK_EQ(int(chip.mode), 6);
    }
    CHECK(cancelledRuns > 5);
}

TEST(restart_keeps_the_settings) {
    Rig r;
    chip.sf = 0;
    CHECK(r.radio.restart());
    CHECK_EQ(int(chip.sf), 8);
    CHECK_EQ(int(chip.mode), 5);
}

TEST(restart_is_bounded_wherever_the_chip_wedges) {
    uint32_t longest = 0;
    for (int k = 0; k < 120; ++k) {
        Rig r;
        chip.wedgeAfter = chip.commands + k;
        const uint32_t start = fake::now;
        const bool ok = r.radio.restart();
        longest = std::max(longest, fake::now - start);
        if (ok) { CHECK(k > 30); break; }
        CHECK(!r.radio.isRadioOnline());
    }
    std::printf("restart: longest wedged attempt %u ms\n", unsigned(longest));
    CHECK(longest <= 4200);
    Rig r;  // answers, but slowly every time
    chip.slowMs = 90;
    const uint32_t start = fake::now;
    r.radio.restart();
    CHECK(fake::now - start <= 4200);
}

TEST(dio1_wakes_only_while_the_radio_works) {
    Rig r;
    CHECK(chip.attached);
    chip.arrive(A, 160);  // and then the radio dies with DIO1 high
    chip.wedgeAfter = chip.commands;
    CHECK(r.read().empty());
    CHECK(!r.radio.isRadioOnline() && chip.dio1());
    r.radio.releaseInterrupt();
    CHECK(!chip.attached);
    r.radio.irqService();
    r.radio.receive();
    CHECK(!chip.attached);
    CHECK(!r.radio.restart());
    CHECK(!chip.attached);
    chip.wedgeAfter = -1;
    CHECK(r.radio.restart());
    CHECK(chip.attached && !chip.dio1());
}

TEST(a_receive_that_fails_halfway_does_not_attach_dio1) {
    for (int k = 0; k < 40; ++k) {
        Rig r;
        r.radio.releaseInterrupt();
        chip.wedgeAfter = chip.commands + k;
        r.radio.receive();
        CHECK(chip.attached == r.radio.isRadioOnline());
        if (chip.attached) { CHECK(k > 5); return; }
    }
    CHECK(false);
}

TEST(set_rx_that_never_completes_is_a_failure) {
    Rig r;
    chip.after = [](uint8_t op) { if (op == 0x82) chip.wedgeAfter = chip.commands; };
    const uint32_t start = fake::now;
    CHECK(!r.radio.restart());
    CHECK(fake::now - start <= 4200);
    CHECK(!r.radio.isRadioOnline());
    r.radio.releaseInterrupt();
    r.radio.receive();
    CHECK(!chip.attached);
}

// B ends right after the last look at the flags; A is good, or has a CRC error.
TEST(a_packet_that_ends_after_the_read_is_pending_at_once) {
    for (bool goodA : {true, false}) {
        Rig r;
        chip.arrive(A, 160, goodA);
        int looks = 0;
        chip.after = [&](uint8_t op) { if (op == 0x12 && ++looks == 2) chip.arrive(B, 100); };
        r.radio.packetAvailable = false;
        CHECK(r.read() == (goodA ? A : Bytes{}));
        CHECK(r.radio.packetAvailable);
        r.radio.packetAvailable = false;
        CHECK(r.read() == B);
        CHECK(!r.radio.packetAvailable);
    }
}

TEST(only_stale_detections_are_cleared) {
    Rig r;
    chip.irq = 0x0014;
    CHECK(!r.radio.clearStaleDetection(0x0004, 0x0004));
    CHECK_EQ(int(chip.irq), 0x0014);
    chip.irq = 0x0004;
    chip.after = [](uint8_t op) { if (op == 0x12) chip.irq |= 0x0010; };  // between the look and the clear
    CHECK(r.radio.clearStaleDetection(0x0004, 0x0004));
    CHECK_EQ(int(chip.irq), 0x0010);
}

int main() { return bothy_test::runAll(); }
