// test_xl9555 (docs/09 bring-up step 3, Q23): read the expander as it comes out of reset, apply the safe defaults
// (modem rail stays OFF), read back, then scan I2C again with the rails up.
#include <Arduino.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

namespace {
Xl9555 io;
}

void setup() {
    banner("test_xl9555");
    beginI2c();
    const bool ok = expanderSafeDefaults(io);
    Serial.printf("[io] safe defaults %s\n", ok ? "OK" : "FAILED");
    delay(200);  // let the rails come up before probing the devices behind them
    i2cScan("after safe defaults: LoRa, GPS, IMU 1.8 V on; modem, amp, haptics off");
    Serial.println("[test] test_xl9555: done. Measure now: VDD4V2 (modem rail) must be ~0 V (Q23).");
}

void loop() { delay(1000); }
