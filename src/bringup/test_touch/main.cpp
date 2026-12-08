// test_touch (docs/09 bring-up step 6, Q1, Q9): touch controller at 0x1A, raw reports and the three touch keys.
//
// LilyGO drives the touch with its HynTouch library, which uses the legacy ESP-IDF I2C driver; Bothy is on Arduino 3.3
// whose Wire uses the new I2C master driver, so this test talks to the chip through Wire with the register protocol
// HynTouch uses (references/T-Deck-MAX/lib/HynTouch/src: hyn_cst3xx.c and hyn_cst66xx.c). It prints RAW bytes: the
// owner reports them and the driver is chosen in M0 (CST328 = cst3xx family, CST3530 = cst66xx family, inferred).
#include <Arduino.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

namespace {
Xl9555 io;
volatile uint32_t int_edges = 0;
void IRAM_ATTR onInt() { ++int_edges; }

// Write a 2-, 3- or 4-byte register address (MSB first, like hyn_wr_reg) and optionally read `n` bytes.
bool wr(uint32_t reg, uint8_t reg_len, uint8_t* out, size_t n) {
    Wire.beginTransmission(TOUCH_I2C_ADDR_1);
    for (int i = reg_len - 1; i >= 0; --i) Wire.write(uint8_t(reg >> (8 * i)));
    // STOP after the register address, then a separate read: hyn_i2c.c:53-56 (write_to_device, read_from_device).
    if (Wire.endTransmission(true) != 0) return false;
    if (!n) return true;
    if (Wire.requestFrom(uint8_t(TOUCH_I2C_ADDR_1), uint8_t(n)) != n) return false;
    for (size_t i = 0; i < n; ++i) out[i] = Wire.read();
    return true;
}

void dump(const char* what, const uint8_t* b, size_t n) {
    Serial.printf("[touch] %s:", what);
    for (size_t i = 0; i < n; ++i) Serial.printf(" %02X", b[i]);
    Serial.println();
}
}  // namespace

void setup() {
    banner("test_touch");
    beginI2c();
    expanderSafeDefaults(io);
    // Reset pulse as in LilyGO examples/touch_hyn_core: P07 LOW 20 ms, HIGH, wait 60 ms.
    io.set(XL9555_TOUCH_RST, false);
    delay(20);
    io.set(XL9555_TOUCH_RST, true);
    delay(60);
    Wire.beginTransmission(TOUCH_I2C_ADDR_1);
    if (Wire.endTransmission() != 0) {
        Serial.println("[touch] nothing at 0x1A");
        return;
    }
    Serial.println("[touch] chip answers at 0x1A");

    // cst66xx info (hyn_cst66xx.c:224-258 cst66xx_updata_tpinfo, set_workmode NOMAL_MODE :139-153): write
    // 0xD0000400 twice, normal-mode commands 0xD0000000 / 0xD0000C00 / 0xD0000100, read 50 bytes at 0xD0030000; valid
    // when bytes 2 and 3 are 0xCA. LilyGO's HynTouch tries this family first (HynTouch.cpp:158).
    {
        uint8_t b[50] = {};
        bool ok = false;
        for (int retry = 0; retry < 4 && !ok; ++retry) {
            wr(0xD0000400, 4, nullptr, 0);
            delay(1);
            wr(0xD0000400, 4, nullptr, 0);
            wr(0xD0000000, 4, nullptr, 0);
            wr(0xD0000C00, 4, nullptr, 0);
            wr(0xD0000100, 4, nullptr, 0);
            ok = wr(0xD0030000, 4, b, sizeof b) && b[2] == 0xCA && b[3] == 0xCA;
            if (!ok) delay(10);
        }
        dump("cst66xx info @D0030000", b, sizeof b);
        if (ok) {
            Serial.printf("[touch] cst66xx: chip type 0x%08lX, fw 0x%08lX, project 0x%08lX, tx %u rx %u keys %u, "
                          "res %ux%u\n",
                          (unsigned long)(uint32_t(b[3]) << 24 | uint32_t(b[2]) << 16 | uint32_t(b[1]) << 8 | b[0]),
                          (unsigned long)(uint32_t(b[35]) << 24 | uint32_t(b[34]) << 16 | uint32_t(b[33]) << 8 | b[32]),
                          (unsigned long)(uint32_t(b[39]) << 24 | uint32_t(b[38]) << 16 | uint32_t(b[37]) << 8 | b[36]),
                          b[48], b[49], b[27], unsigned(b[29] << 8 | b[28]), unsigned(b[31] << 8 | b[30]));
        } else {
            Serial.println("[touch] cst66xx info not valid (no 0xCA 0xCA marker)");
        }
    }

    // cst3xx info mode (hyn_cst3xx.c cst3xx_updata_tpinfo): write 0xD101, read 28 bytes at 0xD1F4.
    uint8_t info[28] = {};
    if (wr(0xD101, 2, nullptr, 0)) {
        delay(1);
        if (wr(0xD1F4, 2, info, sizeof info)) {
            dump("cst3xx info @D1F4", info, sizeof info);
            Serial.printf("[touch] if cst3xx: tx %u rx %u keys %u res %ux%u project 0x%04X\n", info[0], info[2],
                          info[3], unsigned(info[5] << 8 | info[4]), unsigned(info[7] << 8 | info[6]),
                          unsigned(info[17] << 8 | info[16]));
        }
    }
    wr(0xD109, 2, nullptr, 0);  // cst3xx normal mode (hyn_cst3xx.c cst3xx_set_workmode)

    pinMode(TOUCH_INT, INPUT_PULLUP);
    attachInterrupt(TOUCH_INT, onInt, FALLING);
    Serial.println("[touch] touch the screen and each of the three keys (heart, circle, send) in turn");
}

void loop() {
    static uint32_t seen = 0;
    if (int_edges != seen) {
        seen = int_edges;
        uint8_t a[7] = {}, b[9] = {};
        // cst3xx report (hyn_cst3xx.c cst3xx_report): 7 bytes at 0xD000, then ack 0xD000AB.
        if (wr(0xD000, 2, a, sizeof a)) dump("cst3xx report @D000", a, sizeof a);
        wr(0xD000AB, 3, nullptr, 0);
        // cst66xx report (hyn_cst66xx.c): 9 bytes after 0xD0070000, then ack 0xD00002AB.
        if (wr(0xD0070000, 4, b, sizeof b)) dump("cst66xx report @D0070000", b, sizeof b);
        wr(0xD00002AB, 4, nullptr, 0);
        Serial.printf("[touch] INT edges %lu\n", (unsigned long)seen);
    }
    delay(10);
}
