#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>

namespace bothy::security {
// One 32-byte PBKDF2-HMAC-SHA256 block (RFC 8018). The PRF is supplied by the
// platform and precomputes the inner and outer SHA states once per password.
// Yield only between complete HMACs. The stored v1 verifier is unchanged.
template<class Prf, class Yield>
bool pbkdf2Block(Prf& prf, const uint8_t salt[16], uint32_t rounds, uint8_t out[32], Yield yield) {
    if (!rounds) return false;
    uint8_t first[20]{}, u[32]{}, next[32]{}, result[32]{};
    std::memcpy(first,salt,16); first[19]=1;
    bool ok=prf.run(first,sizeof first,u);
    if (ok) std::memcpy(result,u,32);
    for (uint32_t i=1;ok && i<rounds;++i) {
        if ((i & 255u)==0) yield();
        ok=prf.run(u,32,next);
        if (ok) for (size_t j=0;j<32;++j) { u[j]=next[j]; result[j]^=next[j]; }
    }
    if (ok) std::memcpy(out,result,32);
    else mbedtls_platform_zeroize(out,32);
    mbedtls_platform_zeroize(first,sizeof first);
    mbedtls_platform_zeroize(u,sizeof u);
    mbedtls_platform_zeroize(next,sizeof next);
    mbedtls_platform_zeroize(result,sizeof result);
    return ok;
}

// Public Mbed TLS fallback and host test engine. No new cryptographic primitive.
class ShaPrf {
    mbedtls_sha256_context inner_,outer_;
    bool valid_=false;
public:
    ShaPrf(const uint8_t* key,size_t size) {
        mbedtls_sha256_init(&inner_); mbedtls_sha256_init(&outer_);
        if (size>64) return;
        uint8_t pad[64]{};
        std::memcpy(pad,key,size);
        for (auto& b:pad) b^=0x36;
        valid_=mbedtls_sha256_starts(&inner_,0)==0 && mbedtls_sha256_update(&inner_,pad,64)==0;
        for (auto& b:pad) b^=0x36^0x5c;
        valid_=valid_ && mbedtls_sha256_starts(&outer_,0)==0 && mbedtls_sha256_update(&outer_,pad,64)==0;
        mbedtls_platform_zeroize(pad,sizeof pad);
    }
    ShaPrf(const ShaPrf&)=delete;
    ~ShaPrf() { mbedtls_sha256_free(&inner_); mbedtls_sha256_free(&outer_); }
    bool run(const uint8_t* input,size_t size,uint8_t out[32]) {
        if (!valid_) return false;
        uint8_t inner[32]{};
        mbedtls_sha256_context ctx;
        mbedtls_sha256_init(&ctx);
        mbedtls_sha256_clone(&ctx,&inner_);
        bool ok=mbedtls_sha256_update(&ctx,input,size)==0 && mbedtls_sha256_finish(&ctx,inner)==0;
        mbedtls_sha256_clone(&ctx,&outer_);
        ok=ok && mbedtls_sha256_update(&ctx,inner,32)==0 && mbedtls_sha256_finish(&ctx,out)==0;
        mbedtls_sha256_free(&ctx); mbedtls_platform_zeroize(inner,sizeof inner);
        return ok;
    }
};
}
