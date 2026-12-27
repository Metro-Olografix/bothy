// Stamped link-request keys (D47, src/core/protocol/LinkKeyStamp.h). The X25519 vectors were computed with Python
// cryptography. With BOTHY_PRINT_STAMPS=1 the pairs are printed: RNS 1.6.2 Stamps.stamp_valid accepted 12 of 12.
#include "check.h"
#include "protocol/LinkKeyStamp.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

using namespace handheld::linkstamp;

namespace {
std::string hex(const uint8_t* b, size_t n) {
    std::string s; char t[3];
    for (size_t i = 0; i < n; ++i) { std::snprintf(t, sizeof t, "%02x", b[i]); s += t; }
    return s;
}
void unhex(const char* s, uint8_t* out) { for (int i = 0; i < 32; ++i) out[i] = uint8_t(std::strtoul(std::string(s + 2 * i, 2).c_str(), nullptr, 16)); }
// X25519(key, 9) the slow way: the point the search starts from.
std::string publicOf(const uint8_t* key) {
    const Step base = toStep(basePoint());
    Point p = identity();
    uint8_t k[32]; std::memcpy(k, key, 32); k[0] &= 0xF8; k[31] = uint8_t((k[31] & 0x7F) | 0x40);
    for (int bit = 254; bit >= 0; --bit) {
        p = addStep(p, toStep(p));
        if ((k[bit / 8] >> (bit % 8)) & 1) p = addStep(p, base);
    }
    uint8_t u[32]; feToBytes(feMul(feAdd(p.z, p.y), feInvert(feSub(p.z, p.y))), u);
    return hex(u, 32);
}
}  // namespace

TEST(x25519_vectors) {
    uint8_t k[32];
    unhex("77076d0a7318a57d3c16c17251b26645" "df4c2f92ebc0992ac177fba51db92c2a", k);
    CHECK_EQ(publicOf(k), std::string("f8a9535a2d2ff605e8e144d54f4ef5c6" "2313a2055dbb21fddd3fd9c299eb015d"));
    unhex("5dab087e624a8a4b79e17f8b83800ee6" "6f3bb1292618b6fd1c2f8b27ff88e0eb", k);
    CHECK_EQ(publicOf(k), std::string("de9edb7d7b7dc1b4d35b61c2ece43537" "3f8343c85b78674dadfc7e146f882b4f"));
}

TEST(found_keys_are_pairs_and_stamped) {
    std::mt19937 rng(40);
    uint64_t tries = 0;
    double seconds = 0;
    const int rounds = 12;
    for (int n = 0; n < rounds; ++n) {
        uint8_t dest[16], ed[32], key[32];
        for (auto& b : dest) b = uint8_t(rng());
        for (auto& b : ed) b = uint8_t(rng());
        for (auto& b : key) b = uint8_t(rng());
        Search s;
        s.begin(dest, ed, key);
        const auto t0 = std::chrono::steady_clock::now();
        while (!s.step() && s.tries() < 200000) {}
        seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        tries += s.tries();
        CHECK(s.found());
        CHECK_EQ(publicOf(s.privateKey()), hex(s.publicKey(), 32));
        CHECK((s.privateKey()[0] & 7) == 0 && (s.privateKey()[31] & 0xC0) == 0x40);
        uint8_t in[80], digest[32];
        std::memcpy(in, dest, 16); std::memcpy(in + 16, ed, 32); std::memcpy(in + 48, s.publicKey(), 32);
        CHECK(sha256Top80(in, digest) < Search::kTarget);
        if (std::getenv("BOTHY_PRINT_STAMPS"))
            std::printf("STAMP %s %s %s %s\n", hex(dest, 16).c_str(), hex(ed, 32).c_str(), hex(s.privateKey(), 32).c_str(),
                        hex(s.publicKey(), 32).c_str());
    }
    std::printf("%.0f tries on average, %.1f us each\n", double(tries) / rounds, seconds * 1e6 / double(tries));
}

int main() { return bothy_test::runAll(); }
