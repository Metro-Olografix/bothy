#include "PasscodeKdf.h"
#include "SessionPasscode.h"
#include <mbedtls/pkcs5.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
int main() {
    uint8_t salt[16]{}, expected[32]{}, got[32]{}, key[32]{};
    for(size_t i=0;i<16;++i) salt[i]=uint8_t(i*17);
    for(size_t i=0;i<32;++i) key[i]=uint8_t(i*7+1);
    for (const auto& pin : {std::string("392581"),std::string(64,'x'), std::string("a! 123")}) {
        for (uint32_t rounds : {1u,2u,260u,600000u}) {
            const auto* p=reinterpret_cast<const uint8_t*>(pin.data());
            bothy::security::ShaPrf prf(p,pin.size());
            CHECK(bothy::security::pbkdf2Block(prf,salt,rounds,got,[]{}));
            CHECK(mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,p,pin.size(),salt,16,rounds,32,expected)==0);
            CHECK(bothy::security::constantEqual(got,expected,32));
        }
    }
    bothy::security::SessionPasscode session;
    CHECK(!session.matches("392581"));
    CHECK(session.start(key,"392581")); CHECK(session.matches("392581"));
    CHECK(!session.matches("392580")); CHECK(!session.matches("3925810"));
    CHECK(session.start(key,"528491")); CHECK(!session.matches("392581")); CHECK(session.matches("528491"));
    session.clear(); CHECK(!session.active()); CHECK(!session.matches("528491"));
    std::puts("PASS 12 independent reference comparisons including 600000 rounds; session key lifecycle");
}
