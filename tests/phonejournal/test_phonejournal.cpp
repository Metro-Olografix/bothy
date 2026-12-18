#include "PhoneRecordCodec.h"
#include <cstdio>
#include <cstdlib>
using namespace bothy::fw::phonejournal;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
int main() {
    uint8_t key[kKey]{}, nonce[kNonce]{};
    std::string line, plain;
    // AES-256-GCM known-answer vector: zero key/IV, 16 zero bytes, no AAD.
    const std::string zero(16,'\0');
    CHECK(seal(key,nonce,"",zero,line));
    CHECK(line=="v1:000000000000000000000000cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919");
    CHECK(open(key,"",line,plain) && plain==zero);
    // Real journal type is authenticated; swapping streams, changing nonce,
    // ciphertext or tag, malformed hex, truncation and wrong key all fail.
    constexpr auto inbox="bothy.phone.v1.inbox";
    constexpr auto outbox="bothy.phone.v1.outbox";
    const std::string record=R"({"k":"abcd","text":"private message"})";
    nonce[0]=42;
    CHECK(seal(key,nonce,inbox,record,line));
    CHECK(line.find("private message")==std::string::npos);
    CHECK(open(key,inbox,line,plain) && plain==record);
    CHECK(!open(key,outbox,line,plain) && plain.empty());
    for (size_t i=3;i<line.size();++i) {
        auto changed=line; changed[i]=changed[i]=='0'?'1':'0';
        CHECK(!open(key,inbox,changed,plain) && plain.empty());
    }
    for (size_t i=0;i<line.size();++i) CHECK(!open(key,inbox,line.substr(0,i),plain));
    CHECK(!open(key,inbox,line+"00",plain));
    auto invalid=line; invalid[3]='g';
    CHECK(!open(key,inbox,invalid,plain));
    key[0]=1; CHECK(!open(key,inbox,line,plain)); key[0]=0;
    CHECK(!seal(key,nonce,inbox,"",line));
    CHECK(!seal(key,nonce,inbox,std::string(kMaxPlain+1,'x'),line));
    nonce[0]=43;
    CHECK(seal(key,nonce,inbox,std::string(kMaxPlain,'x'),line));
    CHECK(line.size()==kMaxLine);
    CHECK(open(key,inbox,line,plain) && plain==std::string(kMaxPlain,'x'));
    std::puts("PASS AES-256-GCM known answer, round trip, all nibble modifications, truncation, wrong key/AAD, maximum size");
}
