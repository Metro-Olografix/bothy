// test_i2c_scan (docs/09 bring-up step 2, Q1): scan the I2C bus WITHOUT writing anything, so the result shows the
// board as it powers up. Devices behind XL9555 rails may be missing here; test_xl9555 scans again after the rails.
#include <Arduino.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

void setup() {
    banner("test_i2c_scan");
    beginI2c();
    const int n = i2cScan("power-up state, no writes");
    // Q1: the reference board shows 0x20 (XL9555) and 0x5A (DRV2605) when its rail is up; the charger is 0x6A or 0x6B.
    Wire.beginTransmission(XL9555_ADDR);
    const bool xl = Wire.endTransmission() == 0;
    Serial.printf("[i2c] XL9555 present: %s -> %s\n", xl ? "yes" : "no", xl ? "XL9555 detected, verify board revision" : "verify expander and board revision");
    Serial.printf("[test] test_i2c_scan: done, %d device(s)\n", n);
}

void loop() { delay(1000); }
