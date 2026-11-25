#include "HmacDrbg.h"

#include <cstring>

namespace bothy::entropy {

// HMAC_DRBG_Update (SP 800-90A §10.1.2.2). provided_data = a || b.
void HmacDrbg::update(const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len) {
    uint8_t buf[Sha256::kDigest + 1];
    std::memcpy(buf, v_, Sha256::kDigest);
    buf[Sha256::kDigest] = 0x00;
    hmacSha256(k_, sizeof k_, buf, sizeof buf, a, a_len, b, b_len, k_);
    hmacSha256(k_, sizeof k_, v_, sizeof v_, nullptr, 0, nullptr, 0, v_);
    if (a_len + b_len != 0) {
        std::memcpy(buf, v_, Sha256::kDigest);
        buf[Sha256::kDigest] = 0x01;
        hmacSha256(k_, sizeof k_, buf, sizeof buf, a, a_len, b, b_len, k_);
        hmacSha256(k_, sizeof k_, v_, sizeof v_, nullptr, 0, nullptr, 0, v_);
    }
    secureZero(buf, sizeof buf);
}

// HMAC_DRBG_Instantiate_algorithm (§10.1.2.3): seed_material = entropy || nonce || personalization.
void HmacDrbg::instantiate(const uint8_t* entropy, size_t entropy_len, const uint8_t* nonce, size_t nonce_len,
                           const uint8_t* personalization, size_t pers_len) {
    std::memset(k_, 0x00, sizeof k_);
    std::memset(v_, 0x01, sizeof v_);
    // update() takes two parts; feed entropy || nonce first as one buffer-free pass by chaining through a temp.
    uint8_t seed[256];
    size_t n = 0;
    auto put = [&](const uint8_t* p, size_t l) {
        const size_t take = l <= sizeof seed - n ? l : sizeof seed - n;  // callers stay far below 256 bytes
        if (take) std::memcpy(seed + n, p, take);
        n += take;
    };
    put(entropy, entropy_len);
    put(nonce, nonce_len);
    update(seed, n, personalization, pers_len);
    secureZero(seed, sizeof seed);
    reseed_counter_ = 1;
    instantiated_ = true;
}

// HMAC_DRBG_Reseed_algorithm (§10.1.2.4): seed_material = entropy || additional_input.
HmacDrbg::Status HmacDrbg::reseed(const uint8_t* entropy, size_t entropy_len, const uint8_t* additional,
                                  size_t add_len) {
    if (!instantiated_) return Status::NotInstantiated;
    update(entropy, entropy_len, additional, add_len);
    reseed_counter_ = 1;
    return Status::Ok;
}

// HMAC_DRBG_Generate_algorithm (§10.1.2.5).
HmacDrbg::Status HmacDrbg::generate(uint8_t* out, size_t len, const uint8_t* additional, size_t add_len) {
    if (!instantiated_) return Status::NotInstantiated;
    if (len > kMaxRequest) return Status::RequestTooLarge;
    if (reseed_counter_ > kReseedInterval) return Status::ReseedRequired;
    if (add_len) update(additional, add_len, nullptr, 0);
    size_t done = 0;
    while (done < len) {
        hmacSha256(k_, sizeof k_, v_, sizeof v_, nullptr, 0, nullptr, 0, v_);
        const size_t take = len - done < sizeof v_ ? len - done : sizeof v_;
        std::memcpy(out + done, v_, take);
        done += take;
    }
    update(additional, add_len, nullptr, 0);
    ++reseed_counter_;
    return Status::Ok;
}

void HmacDrbg::clear() {
    secureZero(k_, sizeof k_);
    secureZero(v_, sizeof v_);
    reseed_counter_ = 0;
    instantiated_ = false;
}

}  // namespace bothy::entropy
