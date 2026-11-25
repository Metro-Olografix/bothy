#if defined(ESP_PLATFORM)

#include "EspEntropySource.h"

#include <bootloader_random.h>
#include <esp_random.h>

namespace bothy::entropy {

bool EspEntropySource::open() {
    if (open_) return true;
    bootloader_random_enable();
    open_ = true;
    return true;
}

// esp_fill_random() busy-waits so that enough noise is mixed in between reads (esp_random.h).
void EspEntropySource::read(uint8_t* out, size_t len) { esp_fill_random(out, len); }

void EspEntropySource::close() {
    if (!open_) return;
    bootloader_random_disable();
    open_ = false;
}

}  // namespace bothy::entropy

#endif
