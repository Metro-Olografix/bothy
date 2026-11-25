#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <esp_system.h>

#if defined(BOTHY_TDECKMAX)

// Bothy: Wi-Fi and BT are never on, so esp_random() would be pseudo-random (ESP-IDF esp_random.h). All key material
// comes from the health-tested, hardware-seeded HMAC_DRBG in src/entropy (docs/13-security.md section 7, roadmap
// A7/S1). It aborts instead of returning bytes if the source failed its health tests or was never seeded.
#include "entropy/Entropy.h"

namespace RustEntropy {
inline void fill(uint8_t* buf, size_t len) { bothy::entropy::fillOrAbort(buf, len); }
}  // namespace RustEntropy

#else

// Platform entropy for the FFI: esp_random() is the hardware TRNG (RF
// subsystem enabled on all three boards). The Rust side generates no
// randomness — every key/iv/tag/seed is caller-supplied through this helper.
// Never use fixed values on-device; fixed entropy is vectors-only.
namespace RustEntropy {

inline void fill(uint8_t* buf, size_t len) {
    size_t i = 0;
    while (i + 4 <= len) {
        uint32_t r = esp_random();
        memcpy(buf + i, &r, 4);
        i += 4;
    }
    if (i < len) {
        uint32_t r = esp_random();
        memcpy(buf + i, &r, len - i);
    }
}

}  // namespace RustEntropy

#endif  // BOTHY_TDECKMAX
