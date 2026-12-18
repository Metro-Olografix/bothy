#include "Entropy.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace bothy::entropy {
namespace {
Entropy* g_entropy = nullptr;
constexpr uint8_t kPersonalization[] = {'b', 'o', 't', 'h', 'y', '-', 'd', 'r', 'b', 'g', '-', 'v', '1'};
}  // namespace

Entropy::Entropy(TrueEntropySource& src, const Config& cfg)
    : src_(src),
      cfg_(cfg),
      health_(cfg.claimed_h_bits, cfg.alpha_log2),
      samples_per_seed_(uint32_t(std::ceil(double(cfg.security_bits) / cfg.claimed_h_bits))) {}

Entropy::Status Entropy::collect(uint8_t* out, size_t len) {
    src_.read(out, len);
    for (size_t i = 0; i < len; ++i) {
        if (!health_.feed(out[i])) {
            health_failed_ = true;
            secureZero(out, len);
            return Status::HealthFailure;
        }
    }
    return Status::Ok;
}

Entropy::Status Entropy::seed(const uint8_t* personalization, size_t pers_len) {
    std::lock_guard<std::recursive_mutex> g(mtx_);
    if (health_failed_) return Status::HealthFailure;
    if (!src_.open()) return Status::SourceUnavailable;
    // Seed = samples_per_seed bytes (>= security_bits of claimed entropy); nonce = half that again (§8.6.7).
    // Both are conditioned by HMAC_DRBG's own derivation (instantiate hashes the whole seed material).
    const size_t seed_len = samples_per_seed_;
    const size_t nonce_len = (samples_per_seed_ + 1) / 2;
    std::vector<uint8_t> buf(cfg_.startup_samples + seed_len + nonce_len);
    Status st = collect(buf.data(), buf.size());  // start-up samples are tested and then discarded
    src_.close();
    if (st != Status::Ok) {
        drbg_.clear();
        return st;
    }
    // The DRBG's instantiate copies at most 256 bytes of entropy || nonce: compress the raw material first so a
    // low claimed H (many samples) is never truncated. SHA-256 over all of it, once per 32-byte block of output.
    uint8_t seed_material[64];
    uint8_t ctr = 0;
    for (size_t off = 0; off < sizeof seed_material; off += Sha256::kDigest, ++ctr) {
        Sha256 h;
        h.update(&ctr, 1);
        h.update(buf.data() + cfg_.startup_samples, seed_len + nonce_len);
        h.finish(seed_material + off);
    }
    secureZero(buf.data(), buf.size());
    drbg_.instantiate(seed_material, 32, seed_material + 32, 32, personalization ? personalization : kPersonalization,
                      personalization ? pers_len : sizeof kPersonalization);
    secureZero(seed_material, sizeof seed_material);
    return Status::Ok;
}

Entropy::Status Entropy::reseed() {
    std::lock_guard<std::recursive_mutex> g(mtx_);
    if (health_failed_) return Status::HealthFailure;
    if (!drbg_.instantiated()) return Status::NotSeeded;
    if (!src_.open()) return Status::SourceUnavailable;
    std::vector<uint8_t> buf(samples_per_seed_);
    Status st = collect(buf.data(), buf.size());
    src_.close();
    if (st != Status::Ok) {
        drbg_.clear();
        return st;
    }
    uint8_t material[Sha256::kDigest];
    Sha256::hash(buf.data(), buf.size(), material);
    secureZero(buf.data(), buf.size());
    drbg_.reseed(material, sizeof material, nullptr, 0);
    secureZero(material, sizeof material);
    return Status::Ok;
}

Entropy::Status Entropy::fill(uint8_t* out, size_t len) {
    std::lock_guard<std::recursive_mutex> g(mtx_);
    if (health_failed_) return Status::HealthFailure;
    if (!drbg_.instantiated()) return Status::NotSeeded;
    size_t done = 0;
    while (done < len) {
        if (drbg_.reseedDue()) {
            const Status st = reseed();
            if (st != Status::Ok) {
                secureZero(out, len);
                return st;
            }
        }
        const size_t chunk = len - done < HmacDrbg::kMaxRequest ? len - done : HmacDrbg::kMaxRequest;
        if (drbg_.generate(out + done, chunk) != HmacDrbg::Status::Ok) {
            secureZero(out, len);
            return Status::DrbgError;
        }
        done += chunk;
    }
    return Status::Ok;
}

void setGlobal(Entropy* e) { g_entropy = e; }
Entropy* global() { return g_entropy; }

void fillOrAbort(uint8_t* out, size_t len) {
    Entropy* e = g_entropy;
    const Entropy::Status st = e ? e->fill(out, len) : Entropy::Status::NotSeeded;
    if (st == Entropy::Status::Ok) return;
    std::fprintf(stderr, "[rng] FATAL: no healthy entropy (status %d); refusing to produce key material\n", int(st));
    std::abort();
}

}  // namespace bothy::entropy
