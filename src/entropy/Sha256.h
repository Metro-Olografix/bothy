// SHA-256 and HMAC-SHA-256 (FIPS 180-4, RFC 2104), portable C++ for the entropy pipeline (docs/13-security.md §7).
// Standard C++ only so the same code runs in host tests and on the ESP32-S3.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bothy::entropy {

class Sha256 {
public:
    static constexpr size_t kDigest = 32;
    static constexpr size_t kBlock = 64;

    Sha256() { reset(); }
    void reset();
    void update(const uint8_t* data, size_t len);
    void finish(uint8_t out[kDigest]);

    static void hash(const uint8_t* data, size_t len, uint8_t out[kDigest]);

private:
    void block(const uint8_t* p);
    uint32_t h_[8];
    uint8_t buf_[kBlock];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

// HMAC-SHA-256 over the concatenation of up to three parts (enough for HMAC-DRBG's V || byte || data).
void hmacSha256(const uint8_t* key, size_t key_len, const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len,
                const uint8_t* c, size_t c_len, uint8_t out[Sha256::kDigest]);

// Overwrite memory in a way the compiler may not remove.
void secureZero(void* p, size_t n);

}  // namespace bothy::entropy
