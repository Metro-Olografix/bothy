// ESP32-S3 true entropy source: the hardware RNG read only inside a bootloader_random_enable() window.
//
// ESP-IDF 5.5 bootloader_random.h: "Enable an entropy source for RNG if RF subsystem is disabled ... all SoCs use the
// SAR ADC to continuously mix random bits ... not safe to use if any other subsystem is accessing the RF subsystem or
// the ADC at the same time". Bothy never starts Wi-Fi/BT (D1) and reads the battery over I2C (BQ27220), so nothing
// else uses the RF subsystem or the SAR ADC. TODO(M5): if an ADC user is ever added, take a lock here.
#pragma once

#if defined(ESP_PLATFORM)

#include "Entropy.h"

namespace bothy::entropy {

class EspEntropySource final : public TrueEntropySource {
public:
    bool open() override;
    void read(uint8_t* out, size_t len) override;
    void close() override;

private:
    bool open_ = false;
};

}  // namespace bothy::entropy

#endif
