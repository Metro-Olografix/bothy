// Continuous health tests for the noise source (NIST SP 800-90B §4.4): Repetition Count Test (§4.4.1) and Adaptive
// Proportion Test (§4.4.2), on 8-bit samples.
//
// Cutoffs come from the claimed min-entropy per sample H and the false-positive rate alpha:
//   RCT: C = 1 + ceil(-log2(alpha) / H)
//   APT: C = 1 + CRITBINOM(W, 2^-H, 1 - alpha), window W = 512 for non-binary samples
// computed here at construction time instead of copied from a table.
//
// H for the ESP32-S3 RNG inside the bootloader_random_enable() window is NOT published by Espressif. Bothy claims
// 1 bit per byte, deliberately low (an *estimate*, see docs/13-security.md §7 and docs/09). These tests only catch a
// broken or stuck source; they do not prove entropy. Measure H on the real chip before raising the claim.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bothy::entropy {

class HealthTests {
public:
    static constexpr uint32_t kAptWindow = 512;  // SP 800-90B §4.4.2, non-binary sources

    // h_bits: claimed min-entropy per 8-bit sample; alpha_log2: log2 of the false-positive rate (e.g. -20).
    HealthTests(double h_bits, int alpha_log2);

    // Feed one sample. Returns false once any test has failed; the failure latches until reset().
    bool feed(uint8_t sample);
    bool failed() const { return failed_; }
    void reset();

    uint32_t rctCutoff() const { return rct_cutoff_; }
    uint32_t aptCutoff() const { return apt_cutoff_; }

    static uint32_t computeRctCutoff(double h_bits, int alpha_log2);
    static uint32_t computeAptCutoff(double h_bits, int alpha_log2, uint32_t window);

private:
    uint32_t rct_cutoff_, apt_cutoff_;
    bool failed_ = false;
    bool have_last_ = false;
    uint8_t last_ = 0;
    uint32_t rct_count_ = 0;
    uint8_t apt_value_ = 0;
    uint32_t apt_count_ = 0;
    uint32_t apt_seen_ = 0;  // samples in the current window, 0 = start a new window with the next sample
};

}  // namespace bothy::entropy
