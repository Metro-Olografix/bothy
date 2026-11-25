// HMAC_DRBG with SHA-256 (NIST SP 800-90A Rev. 1, §10.1.2), no prediction resistance.
// Security strength 256 bits: instantiate with >= 256 bits of entropy plus a nonce (§8.6.7, §10.1).
#pragma once

#include <cstddef>
#include <cstdint>

#include "Sha256.h"

namespace bothy::entropy {

class HmacDrbg {
public:
    // Bothy's reseed interval, far below the 2^48 SP 800-90A allows (Table 2): reseed often from the hardware source.
    static constexpr uint32_t kReseedInterval = 1024;
    // SP 800-90A Table 2: at most 2^19 bits per request.
    static constexpr size_t kMaxRequest = (1u << 19) / 8;

    enum class Status : uint8_t { Ok, NotInstantiated, ReseedRequired, RequestTooLarge };

    ~HmacDrbg() { clear(); }

    void instantiate(const uint8_t* entropy, size_t entropy_len, const uint8_t* nonce, size_t nonce_len,
                     const uint8_t* personalization, size_t pers_len);
    Status reseed(const uint8_t* entropy, size_t entropy_len, const uint8_t* additional, size_t add_len);
    Status generate(uint8_t* out, size_t len, const uint8_t* additional = nullptr, size_t add_len = 0);

    bool instantiated() const { return instantiated_; }
    bool reseedDue() const { return reseed_counter_ > kReseedInterval; }
    void clear();

private:
    void update(const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len);

    uint8_t k_[Sha256::kDigest] = {};
    uint8_t v_[Sha256::kDigest] = {};
    uint32_t reseed_counter_ = 0;
    bool instantiated_ = false;
};

}  // namespace bothy::entropy
