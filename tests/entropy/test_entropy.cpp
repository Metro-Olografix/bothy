// Host tests for src/entropy (roadmap A7). Reference values: tests/entropy/vectors.h from gen_vectors.py.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "Entropy.h"
#include "HealthTests.h"
#include "HmacDrbg.h"
#include "Sha256.h"
#include "vectors.h"

using namespace bothy::entropy;

static int g_failures = 0;
#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

// ---------------------------------------------------------------- fake sources

struct FakeSource : TrueEntropySource {
    enum Kind { Good, Stuck, Biased, Unavailable } kind;
    std::mt19937 rng{12345};
    int opens = 0, closes = 0;
    bool is_open = false;
    explicit FakeSource(Kind k) : kind(k) {}
    bool open() override {
        if (kind == Unavailable) return false;
        ++opens;
        is_open = true;
        return true;
    }
    void read(uint8_t* out, size_t len) override {
        CHECK(is_open);  // never read outside the window
        for (size_t i = 0; i < len; ++i) {
            switch (kind) {
                case Stuck: out[i] = 0xA5; break;
                case Biased: out[i] = (rng() % 100) < 80 ? 0x00 : uint8_t(rng()); break;  // 80 % zeros
                default: out[i] = uint8_t(rng()); break;
            }
        }
    }
    void close() override {
        ++closes;
        is_open = false;
    }
};

// ---------------------------------------------------------------- tests

static void testSha256() {
    uint8_t d[32];
    for (const auto& v : kSha) {
        Sha256::hash(reinterpret_cast<const uint8_t*>(v.msg), v.len, d);
        CHECK(std::memcmp(d, v.digest, 32) == 0);
    }
    Sha256::hash(kRange256, sizeof kRange256, d);
    CHECK(std::memcmp(d, kShaRange256, 32) == 0);
    // Streaming in odd chunks gives the same result.
    Sha256 s;
    for (size_t i = 0; i < 256; i += 7) s.update(kRange256 + i, i + 7 <= 256 ? 7 : 256 - i);
    s.finish(d);
    CHECK(std::memcmp(d, kShaRange256, 32) == 0);
}

static void testHmac() {
    uint8_t d[32];
    const uint8_t abc[] = {'a', 'b', 'c'};
    hmacSha256(reinterpret_cast<const uint8_t*>("key"), 3, abc, 3, nullptr, 0, nullptr, 0, d);
    CHECK(std::memcmp(d, kHmacShortKeyAbc, 32) == 0);
    hmacSha256(kHmacKeyLong, sizeof kHmacKeyLong, abc, 1, abc + 1, 1, abc + 2, 1, d);  // split message, long key
    CHECK(std::memcmp(d, kHmacLongKeyAbc, 32) == 0);
}

static void testDrbg() {
    HmacDrbg d;
    uint8_t out[64];
    CHECK(d.generate(out, 8) == HmacDrbg::Status::NotInstantiated);
    const uint8_t pers[] = {'b', 'o', 't', 'h', 'y', '-', 't', 'e', 's', 't'};
    d.instantiate(kDrbgEntropy, 32, kDrbgNonce, 16, pers, sizeof pers);
    CHECK(d.generate(out, 64) == HmacDrbg::Status::Ok);
    CHECK(std::memcmp(out, kDrbgOut1, 64) == 0);
    const uint8_t extra[] = {'e', 'x', 't', 'r', 'a'};
    CHECK(d.generate(out, 40, extra, sizeof extra) == HmacDrbg::Status::Ok);
    CHECK(std::memcmp(out, kDrbgOut2, 40) == 0);
    uint8_t re[32];
    for (int i = 0; i < 32; ++i) re[i] = uint8_t(13 * i + 1);
    const uint8_t re_add[] = {'r', 'e'};
    CHECK(d.reseed(re, 32, re_add, sizeof re_add) == HmacDrbg::Status::Ok);
    CHECK(d.generate(out, 32) == HmacDrbg::Status::Ok);
    CHECK(std::memcmp(out, kDrbgOut3, 32) == 0);
    // The reseed interval is enforced.
    for (uint32_t i = 0; i < HmacDrbg::kReseedInterval; ++i) d.generate(out, 1);
    CHECK(d.reseedDue());
    CHECK(d.generate(out, 1) == HmacDrbg::Status::ReseedRequired);
    std::vector<uint8_t> big(HmacDrbg::kMaxRequest + 1);
    d.reseed(re, 32, nullptr, 0);
    CHECK(d.generate(big.data(), big.size()) == HmacDrbg::Status::RequestTooLarge);
}

static void testCutoffs() {
    CHECK(HealthTests::computeRctCutoff(1, -20) == kRctCutoffH1);
    CHECK(HealthTests::computeRctCutoff(2, -20) == kRctCutoffH2);
    CHECK(HealthTests::computeRctCutoff(4, -20) == kRctCutoffH4);
    CHECK(HealthTests::computeRctCutoff(8, -20) == kRctCutoffH8);
    CHECK(HealthTests::computeAptCutoff(1, -20, 512) == kAptCutoffH1);
    CHECK(HealthTests::computeAptCutoff(2, -20, 512) == kAptCutoffH2);
    CHECK(HealthTests::computeAptCutoff(4, -20, 512) == kAptCutoffH4);
    CHECK(HealthTests::computeAptCutoff(8, -20, 512) == kAptCutoffH8);
}

static void testHealth() {
    {  // a stuck source trips the RCT exactly at the cutoff
        HealthTests h(1, -20);
        uint32_t n = 0;
        while (h.feed(0x55)) ++n;
        CHECK(n + 1 == h.rctCutoff());
    }
    {  // a biased source (no long runs) trips the APT, not the RCT
        HealthTests h(1, -20);
        std::mt19937 r(1);
        bool ok = true;
        for (int i = 0; i < 4096 && ok; ++i) ok = h.feed((i % 3) ? 0x00 : uint8_t(1 + r() % 255));
        CHECK(!ok);
    }
    {  // uniform random bytes pass a long run
        HealthTests h(1, -20);
        std::mt19937 r(2);
        bool ok = true;
        for (int i = 0; i < 1 << 20 && ok; ++i) ok = h.feed(uint8_t(r()));
        CHECK(ok);
    }
}

static void testEntropyService() {
    {  // good source: seeds, fills, opens and closes the window in pairs
        FakeSource src(FakeSource::Good);
        Entropy e(src);
        uint8_t k[64] = {};
        CHECK(e.fill(k, sizeof k) == Entropy::Status::NotSeeded);
        CHECK(e.seed() == Entropy::Status::Ok);
        CHECK(e.seeded());
        CHECK(e.samplesPerSeed() == 256);  // 256 bits at a claimed 1 bit per byte
        CHECK(e.fill(k, sizeof k) == Entropy::Status::Ok);
        uint8_t k2[64];
        CHECK(e.fill(k2, sizeof k2) == Entropy::Status::Ok);
        CHECK(std::memcmp(k, k2, sizeof k) != 0);
        // Long use forces automatic reseeds from the source.
        const int opens_before = src.opens;
        for (uint32_t i = 0; i < 3 * HmacDrbg::kReseedInterval; ++i) CHECK(e.fill(k, 1) == Entropy::Status::Ok);
        CHECK(src.opens > opens_before);
        CHECK(src.opens == src.closes && !src.is_open);
    }
    {  // stuck source: seeding fails during the start-up test and nothing is ever produced
        FakeSource src(FakeSource::Stuck);
        Entropy e(src);
        CHECK(e.seed() == Entropy::Status::HealthFailure);
        CHECK(!e.seeded());
        uint8_t k[16];
        std::memset(k, 0x11, sizeof k);
        CHECK(e.fill(k, sizeof k) == Entropy::Status::HealthFailure);
        CHECK(src.opens == src.closes);
    }
    {  // heavily biased source fails too
        FakeSource src(FakeSource::Biased);
        Entropy e(src);
        CHECK(e.seed() == Entropy::Status::HealthFailure);
    }
    {  // no source
        FakeSource src(FakeSource::Unavailable);
        Entropy e(src);
        CHECK(e.seed() == Entropy::Status::SourceUnavailable);
    }
    {  // a source that breaks after seeding: the next reseed fails closed and the output buffer is wiped
        FakeSource src(FakeSource::Good);
        Entropy e(src);
        CHECK(e.seed() == Entropy::Status::Ok);
        src.kind = FakeSource::Stuck;
        uint8_t k[8];
        Entropy::Status st = Entropy::Status::Ok;
        for (uint32_t i = 0; i <= HmacDrbg::kReseedInterval + 1 && st == Entropy::Status::Ok; ++i) st = e.fill(k, 8);
        CHECK(st == Entropy::Status::HealthFailure);
        bool zero = true;
        for (uint8_t b : k) zero = zero && b == 0;
        CHECK(zero);
        CHECK(!e.seeded());
    }
}

int main() {
    testSha256();
    testHmac();
    testDrbg();
    testCutoffs();
    testHealth();
    testEntropyService();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("entropy: all checks passed\n");
    return 0;
}
