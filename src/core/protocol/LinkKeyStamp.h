#pragma once
// BOTHY (2026-12-27, D47): the proof-of-work stamp of a link request. RNS 1.6.2 drops link requests without one
// (Transport.LR_STAMPS_ENFORCED). The stamp is the initiator's X25519 public key itself:
//   SHA-256(destination hash 16 || Ed25519 public key 32 || X25519 public key 32) must have a value of at least the cost
// (RNS 1.6.2 Link.py __initiate and validate_request, Stamps.py stamp_value; default cost 12.5, Transport.LR_COST), so
// about 5800 key pairs are tried on average. A full key generation each would take most of a minute here. Instead the
// private key goes up by 8, which adds the same point every time and keeps the scalar clamped, and the conversions to
// the Montgomery coordinate share one inversion: about 11 field multiplications a key.
//
// The first private key is random, so the one found is as unpredictable. Not constant time: the keys live for one link.
// The caller checks the result against the Rust core before use. Standard C++ only (tests/host/test_link_key_stamp.cpp).
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace handheld::linkstamp {

// ---- GF(2^255-19), ten limbs of 26 and 25 bits
struct Fe { int32_t v[10]; };

inline Fe feFromBytes(const uint8_t* s) {
    static constexpr int at[10] = {0, 26, 51, 77, 102, 128, 153, 179, 204, 230};
    Fe r;
    for (int i = 0; i < 10; ++i) {
        uint64_t w = 0;
        for (int b = 0; b < 5; ++b) if (at[i] / 8 + b < 32) w |= uint64_t(s[at[i] / 8 + b]) << (8 * b);
        r.v[i] = int32_t((w >> (at[i] % 8)) & ((1u << (i & 1 ? 25 : 26)) - 1));
    }
    return r;
}
inline Fe feCarry(int64_t* t) {
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < 10; ++i) {
            const int bits = i & 1 ? 25 : 26;
            const int64_t c = (t[i] + (int64_t(1) << (bits - 1))) >> bits;
            t[i] -= c * (int64_t(1) << bits);
            if (i == 9) t[0] += c * 19; else t[i + 1] += c;
        }
    }
    Fe r;
    for (int i = 0; i < 10; ++i) r.v[i] = int32_t(t[i]);
    return r;
}
inline Fe feAdd(const Fe& a, const Fe& b) { Fe r; for (int i = 0; i < 10; ++i) r.v[i] = a.v[i] + b.v[i]; return r; }
inline Fe feSub(const Fe& a, const Fe& b) { Fe r; for (int i = 0; i < 10; ++i) r.v[i] = a.v[i] - b.v[i]; return r; }
// Inputs may be the sum or difference of two reduced values.
inline Fe feMul(const Fe& a, const Fe& b) {
    int32_t b19[10], a2[10];
    for (int i = 0; i < 10; ++i) { b19[i] = 19 * b.v[i]; a2[i] = i & 1 ? 2 * a.v[i] : a.v[i]; }
    int64_t t[10];
    for (int k = 0; k < 10; ++k) {
        int64_t sum = 0;
        for (int i = 0; i < 10; ++i) {
            const int j = k - i;
            // Two odd limbs meet half a bit too high each: twice the product.
            const int32_t left = (k & 1) ? a.v[i] : a2[i];
            sum += int64_t(left) * (j >= 0 ? b.v[j] : b19[j + 10]);
        }
        t[k] = sum;
    }
    return feCarry(t);
}
inline Fe feInvert(const Fe& z) {  // z^(p-2)
    Fe r = z;
    for (int i = 253; i >= 0; --i) {
        r = feMul(r, r);
        if (i != 2 && i != 4) r = feMul(r, z);
    }
    return r;
}
inline void feToBytes(const Fe& a, uint8_t* s) {
    int64_t t[10];
    for (int i = 0; i < 10; ++i) t[i] = a.v[i];
    Fe r = feCarry(t);
    // Make every limb non-negative, then subtract p while the value is not below it.
    for (int pass = 0; pass < 3; ++pass)
        for (int i = 0; i < 10; ++i) {
            const int bits = i & 1 ? 25 : 26;
            const int32_t c = r.v[i] >> bits;
            r.v[i] -= c * (int32_t(1) << bits);
            if (i == 9) r.v[0] += 19 * c; else r.v[i + 1] += c;
        }
    int32_t q = (r.v[0] + 19) >> 26;
    for (int i = 1; i < 10; ++i) q = (r.v[i] + q) >> (i & 1 ? 25 : 26);
    r.v[0] += 19 * q;
    for (int i = 0; i < 9; ++i) {
        const int bits = i & 1 ? 25 : 26;
        r.v[i + 1] += r.v[i] >> bits;
        r.v[i] &= (1 << bits) - 1;
    }
    r.v[9] &= (1 << 25) - 1;
    std::memset(s, 0, 32);
    int at = 0;
    for (int i = 0; i < 10; ++i) {
        const int bits = i & 1 ? 25 : 26;
        for (int b = 0; b < bits; ++b, ++at) s[at / 8] |= uint8_t(((r.v[i] >> b) & 1) << (at % 8));
    }
}

// ---- Edwards25519, extended coordinates; Step = a point ready to be added, in affine form
struct Point { Fe x, y, z, t; };
struct Step { Fe plus, minus, xy2d; };  // y+x, y-x, 2dxy

inline Fe feSmall(int32_t n) { Fe r{}; r.v[0] = n; return r; }
inline Point addStep(const Point& p, const Step& q) {
    const Fe a = feMul(feSub(p.y, p.x), q.minus), b = feMul(feAdd(p.y, p.x), q.plus), c = feMul(p.t, q.xy2d);
    int64_t d2[10];
    for (int i = 0; i < 10; ++i) d2[i] = 2 * int64_t(p.z.v[i]);
    const Fe d = feCarry(d2);
    const Fe e = feSub(b, a), f = feSub(d, c), g = feAdd(d, c), h = feAdd(b, a);
    return {feMul(e, f), feMul(g, h), feMul(f, g), feMul(e, h)};
}
inline Step toStep(const Point& p) {
    // 2d, little endian
    static constexpr uint8_t d2[32] = {0x59, 0xf1, 0xb2, 0x26, 0x94, 0x9b, 0xd6, 0xeb, 0x56, 0xb1, 0x83,
                                       0x82, 0x9a, 0x14, 0xe0, 0x00, 0x30, 0xd1, 0xf3, 0xee, 0xf2, 0x80,
                                       0x8e, 0x19, 0xe7, 0xfc, 0xdf, 0x56, 0xdc, 0xd9, 0x06, 0x24};
    const Fe inverse = feInvert(p.z), x = feMul(p.x, inverse), y = feMul(p.y, inverse);
    return {feAdd(y, x), feSub(y, x), feMul(feMul(x, y), feFromBytes(d2))};
}
inline Point identity() { return {feSmall(0), feSmall(1), feSmall(1), feSmall(0)}; }
inline Point basePoint() {
    static constexpr uint8_t bx[32] = {0x1a, 0xd5, 0x25, 0x8f, 0x60, 0x2d, 0x56, 0xc9, 0xb2, 0xa7, 0x25,
                                       0x95, 0x60, 0xc7, 0x2c, 0x69, 0x5c, 0xdc, 0xd6, 0xfd, 0x31, 0xe2,
                                       0xa4, 0xc0, 0xfe, 0x53, 0x6e, 0xcd, 0xd3, 0x36, 0x69, 0x21};
    uint8_t by[32];
    std::memset(by, 0x66, sizeof by);
    by[0] = 0x58;
    const Fe x = feFromBytes(bx), y = feFromBytes(by);
    return {x, y, feSmall(1), feMul(x, y)};
}

// ---- SHA-256 of the 80 bytes hashed here (two blocks); returns the first 32 bits
inline uint32_t sha256Top80(const uint8_t* in, uint8_t* digest = nullptr) {
    static constexpr uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block[128] = {};
    std::memcpy(block, in, 80);
    block[80] = 0x80;
    block[126] = 0x02; block[127] = 0x80;  // 640 bits
    const auto rot = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    for (int part = 0; part < 2; ++part) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            const uint8_t* b = block + part * 64 + i * 4;
            w[i] = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
        }
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (rot(w[i - 15], 7) ^ rot(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
                   (rot(w[i - 2], 17) ^ rot(w[i - 2], 19) ^ (w[i - 2] >> 10));
        uint32_t s[8];
        std::memcpy(s, h, sizeof s);
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = s[7] + (rot(s[4], 6) ^ rot(s[4], 11) ^ rot(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) +
                                K[i] + w[i];
            const uint32_t t2 = (rot(s[0], 2) ^ rot(s[0], 13) ^ rot(s[0], 22)) +
                                ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            s[7] = s[6]; s[6] = s[5]; s[5] = s[4]; s[4] = s[3] + t1;
            s[3] = s[2]; s[2] = s[1]; s[1] = s[0]; s[0] = t1 + t2;
        }
        for (int i = 0; i < 8; ++i) h[i] += s[i];
    }
    if (digest) for (int i = 0; i < 32; ++i) digest[i] = uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
    return h[0];
}

// ---- the search
class Search {
public:
    static constexpr int kBatch = 16;
    // First 32 bits of the hash below 2^(32-12.5): the value is above 12.5.
    static constexpr uint32_t kTarget = 741455;

    // `privateKey`: 32 random bytes.
    void begin(const uint8_t destination[16], const uint8_t edPublic[32], const uint8_t privateKey[32]) {
        std::memcpy(_material, destination, 16);
        std::memcpy(_material + 16, edPublic, 32);
        std::memcpy(_key, privateKey, 32);
        _key[0] &= 0xF8;
        _key[31] = uint8_t((_key[31] & 0x7F) | 0x40);
        const Step base = toStep(basePoint());
        _at = identity();
        for (int bit = 254; bit >= 0; --bit) {
            _at = addPoint(_at, _at);
            if ((_key[bit / 8] >> (bit % 8)) & 1) _at = addStep(_at, base);
        }
        Point eight = basePoint();
        for (int i = 0; i < 3; ++i) eight = addPoint(eight, eight);
        _step = toStep(eight);
        _tries = 0;
        _active = true;
        _found = false;
    }
    // Tries kBatch keys. True = found: privateKey() and publicKey() are the pair.
    bool step() {
        if (!_active || _found) return _found;
        Fe up[kBatch], down[kBatch], product[kBatch];  // u = (z+y)/(z-y)
        for (int i = 0; i < kBatch; ++i) {
            up[i] = feAdd(_at.z, _at.y);
            down[i] = feSub(_at.z, _at.y);
            product[i] = i ? feMul(product[i - 1], down[i]) : down[i];
            _at = addStep(_at, _step);
        }
        Fe inverse = feInvert(product[kBatch - 1]);
        int hit = -1;
        for (int i = kBatch - 1; i >= 0; --i) {
            const Fe one = i ? feMul(inverse, product[i - 1]) : inverse;
            inverse = feMul(inverse, down[i]);
            feToBytes(feMul(up[i], one), _material + 48);
            if (sha256Top80(_material) < kTarget) { hit = i; std::memcpy(_public, _material + 48, 32); }
        }
        const uint32_t offset = 8u * uint32_t(hit < 0 ? kBatch : hit);
        uint32_t carry = offset;
        for (int i = 0; i < 32 && carry; ++i) { carry += _key[i]; _key[i] = uint8_t(carry); carry >>= 8; }
        _tries += uint32_t(hit < 0 ? kBatch : hit + 1);
        _found = hit >= 0;
        return _found;
    }
    bool active() const { return _active; }
    bool found() const { return _found; }
    uint32_t tries() const { return _tries; }
    const uint8_t* privateKey() const { return _key; }
    const uint8_t* publicKey() const { return _public; }
    void clear() {
        volatile uint8_t* p = reinterpret_cast<volatile uint8_t*>(this);
        for (size_t i = 0; i < sizeof *this; ++i) p[i] = 0;
    }

private:
    static Point addPoint(const Point& p, const Point& q) {
        const Step s = {feAdd(q.y, q.x), feSub(q.y, q.x), {}};
        static constexpr uint8_t d2[32] = {0x59, 0xf1, 0xb2, 0x26, 0x94, 0x9b, 0xd6, 0xeb, 0x56, 0xb1, 0x83,
                                           0x82, 0x9a, 0x14, 0xe0, 0x00, 0x30, 0xd1, 0xf3, 0xee, 0xf2, 0x80,
                                           0x8e, 0x19, 0xe7, 0xfc, 0xdf, 0x56, 0xdc, 0xd9, 0x06, 0x24};
        const Fe a = feMul(feSub(p.y, p.x), s.minus), b = feMul(feAdd(p.y, p.x), s.plus);
        const Fe c = feMul(feMul(p.t, q.t), feFromBytes(d2)), zz = feMul(p.z, q.z);
        int64_t twice[10];
        for (int i = 0; i < 10; ++i) twice[i] = 2 * int64_t(zz.v[i]);
        const Fe d = feCarry(twice);
        const Fe e = feSub(b, a), f = feSub(d, c), g = feAdd(d, c), h = feAdd(b, a);
        return {feMul(e, f), feMul(g, h), feMul(f, g), feMul(e, h)};
    }

    Point _at{};
    Step _step{};
    uint8_t _material[80]{};
    uint8_t _key[32]{}, _public[32]{};
    uint32_t _tries = 0;
    bool _active = false, _found = false;
};

}  // namespace handheld::linkstamp
