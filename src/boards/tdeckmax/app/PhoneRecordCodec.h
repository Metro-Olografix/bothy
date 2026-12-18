#pragma once
#include <mbedtls/gcm.h>
#include <mbedtls/platform_util.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bothy::fw::phonejournal {
constexpr size_t kMaxPlain = 8192;
constexpr size_t kNonce = 12, kTag = 16, kKey = 32;
constexpr size_t kMaxLine = 3 + 2 * (kNonce + kMaxPlain + kTag);

inline void wipe(void* p, size_t n) { if (n) mbedtls_platform_zeroize(p,n); }
inline void wipe(std::string& s) { wipe(s.data(),s.size()); s.clear(); }
inline int unhex(char c) {
    if (c >= '0' && c <= '9') return c-'0';
    if (c >= 'a' && c <= 'f') return c-'a'+10;
    return -1;
}
inline bool seal(const uint8_t* key, const uint8_t* nonce, std::string_view aad,
                 std::string_view plain, std::string& line) {
    line.clear();
    if (plain.empty() || plain.size() > kMaxPlain) return false;
    std::vector<uint8_t> bytes(kNonce+plain.size()+kTag);
    for (size_t i=0;i<kNonce;++i) bytes[i]=nonce[i];
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int rc=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,key,256);
    if (!rc) rc=mbedtls_gcm_crypt_and_tag(&ctx,MBEDTLS_GCM_ENCRYPT,plain.size(),nonce,kNonce,
        reinterpret_cast<const uint8_t*>(aad.data()),aad.size(),
        reinterpret_cast<const uint8_t*>(plain.data()),bytes.data()+kNonce,kTag,bytes.data()+kNonce+plain.size());
    mbedtls_gcm_free(&ctx);
    if (rc) return false;
    constexpr char digits[]="0123456789abcdef";
    line="v1:";
    line.reserve(3+2*bytes.size());
    for (uint8_t b:bytes) { line.push_back(digits[b>>4]); line.push_back(digits[b&15]); }
    return true;
}
inline bool open(const uint8_t* key, std::string_view aad, std::string_view line, std::string& plain) {
    wipe(plain);
    if (line.size() <= 3+2*(kNonce+kTag) || line.size()>kMaxLine ||
        line.substr(0,3)!="v1:" || (line.size()-3)%2) return false;
    std::vector<uint8_t> bytes((line.size()-3)/2);
    for (size_t i=0;i<bytes.size();++i) {
        const int hi=unhex(line[3+2*i]),lo=unhex(line[4+2*i]);
        if (hi<0 || lo<0) return false;
        bytes[i]=uint8_t((hi<<4)|lo);
    }
    const size_t n=bytes.size()-kNonce-kTag;
    plain.resize(n);
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int rc=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,key,256);
    if (!rc) rc=mbedtls_gcm_auth_decrypt(&ctx,n,bytes.data(),kNonce,
        reinterpret_cast<const uint8_t*>(aad.data()),aad.size(),bytes.data()+kNonce+n,kTag,
        bytes.data()+kNonce,reinterpret_cast<uint8_t*>(plain.data()));
    mbedtls_gcm_free(&ctx);
    if (rc) { wipe(plain); return false; }
    return true;
}
}  // namespace bothy::fw::phonejournal
