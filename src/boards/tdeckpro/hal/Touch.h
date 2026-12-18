// Touch controller of the T-Deck Pro: Hynitron CST66xx family (CST3530), I2C 0x1A, INT GPIO12, reset XL9555 P07.
//
// Identified on the owner's unit 2026-12-08 (test_touch): cst66xx info block valid (0xCA 0xCA marker), chip type
// 0xCACA220E, firmware 0x01010001, 10 x 8 sensor, 3 touch keys, 240 x 320 (docs/09 Q1). The protocol follows
// LilyGO's HynTouch (references/T-Deck-MAX/lib/HynTouch/src): hyn_cst66xx.c:54-120 (report at 0xD0070000, checksum
// hyn_sum16(0x55, ...) from hyn_ts_ext.c:14-19, ack 0xD00002AB), :139-153 (normal mode), hyn_i2c.c:40-59 (32-bit
// register address, STOP, then a separate read).
//
// Not verified yet (nobody touched the screen): the coordinate orientation against the panel and which key id is
// heart / circle / send (docs/09 Q9). Both are logged on every report so the owner can check them.
#pragma once

#include <cstdint>

namespace bothy::hal {

class Xl9555;

struct TouchReport {
    bool key = false;      // a touch-key event (keys and coordinates are mutually exclusive, hyn_cst66xx.c)
    uint8_t key_id = 0;    // 0..2
    bool key_down = false;
    bool down = false;     // a finger is on the screen
    uint16_t x = 0, y = 0; // raw controller coordinates (rx, tx direction)
};

class Touch {
public:
    bool begin(Xl9555& io);  // reset pulse, info check, normal mode
    // Reads one report when the INT line is low (the controller has data); false otherwise.
    bool poll(TouchReport& out);
    bool ready() const { return ready_; }
    // The controller's low-power scan (CST66xx Application Note V1.01 section 3, "LP Scan" at offset 0x04:
    // D0 00 04 AB enables, D0 00 04 00 disables; LilyGO's hyn_cst66xx.c LP_MODE). LilyGO's driver switches it off
    // before every command and never on; its effect on current and on the first touch is not documented:
    // bench test only (console `touch lp on|off`).
    bool lowPowerScan(bool on);

private:
    bool ready_ = false;
};

}  // namespace bothy::hal
