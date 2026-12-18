// Entropy — the only source of key material on Bothy (docs/13-security.md §7, roadmap A7 / S1).
//
// esp_random() is pseudo-random on the ESP32-S3 unless Wi-Fi/BT is running or bootloader_random_enable() is active
// (ESP-IDF esp_random.h, bootloader_random.h). Bothy never runs Wi-Fi/BT, so every collection of true entropy happens
// inside an explicit window opened by a TrueEntropySource, passes the SP 800-90B health tests, and seeds an
// HMAC_DRBG (SP 800-90A). Key generation draws from the DRBG. Any failure fails closed: no bytes are produced.
//
// Standard C++ only; the ESP32 source lives in EspEntropySource.* (built only with ESP-IDF).
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>

#include "HealthTests.h"
#include "HmacDrbg.h"

namespace bothy::entropy {

// A hardware noise source that must be opened before reading and closed afterwards.
class TrueEntropySource {
public:
    virtual ~TrueEntropySource() = default;
    virtual bool open() = 0;                        // e.g. bootloader_random_enable()
    virtual void read(uint8_t* out, size_t len) = 0;  // raw samples, one byte each
    virtual void close() = 0;                       // e.g. bootloader_random_disable()
};

class Entropy {
public:
    struct Config {
        double claimed_h_bits = 1.0;   // min-entropy per byte claimed for the source (estimate, see HealthTests.h)
        int alpha_log2 = -20;          // health test false-positive rate 2^-20 (SP 800-90B recommends 2^-20..2^-40)
        uint32_t startup_samples = 1024;  // SP 800-90B §4.3: start-up tests on at least 1024 consecutive samples
        uint32_t security_bits = 256;  // entropy fed per (re)seed, divided by claimed_h_bits to get the sample count
    };

    enum class Status : uint8_t { Ok, NotSeeded, SourceUnavailable, HealthFailure, DrbgError };

    explicit Entropy(TrueEntropySource& src) : Entropy(src, Config{}) {}
    Entropy(TrueEntropySource& src, const Config& cfg);

    // Open the window, run the start-up test, collect seed + nonce, instantiate the DRBG, close the window.
    Status seed(const uint8_t* personalization = nullptr, size_t pers_len = 0);
    // Fresh entropy from the source into the DRBG (call when reseedDue(), or before generating a long-term key).
    Status reseed();
    // Random bytes for keys, IVs, ephemeral keys. Reseeds by itself when the DRBG asks for it.
    Status fill(uint8_t* out, size_t len);

    bool seeded() const { std::lock_guard<std::recursive_mutex> g(mtx_); return drbg_.instantiated() && !health_failed_; }
    bool healthFailed() const { std::lock_guard<std::recursive_mutex> g(mtx_); return health_failed_; }
    const HealthTests& health() const { return health_; }
    uint32_t samplesPerSeed() const { return samples_per_seed_; }

private:
    Status collect(uint8_t* out, size_t len);  // window must be open; runs every sample through the health tests

    mutable std::recursive_mutex mtx_;
    TrueEntropySource& src_;
    Config cfg_;
    HealthTests health_;
    HmacDrbg drbg_;
    uint32_t samples_per_seed_;
    bool health_failed_ = false;
};

// Process-wide instance used by RustEntropy::fill on the device. Set once at boot, before any key is generated.
void setGlobal(Entropy* e);
Entropy* global();
// Fill or die: for call sites that cannot report an error (RustEntropy::fill). Weak keys are worse than a reboot.
void fillOrAbort(uint8_t* out, size_t len);

}  // namespace bothy::entropy
