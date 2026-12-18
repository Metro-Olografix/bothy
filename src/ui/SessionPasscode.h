#pragma once
#include "PasscodePolicy.h"
#include "PasscodeKdf.h"
#include <mbedtls/md.h>
#include <string_view>
namespace bothy::security {
class SessionPasscode {
    uint8_t key_[32]{}, tag_[32]{};
    bool active_=false;
    static bool tag(const uint8_t key[32], std::string_view code, uint8_t out[32]) {
        return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),key,32,
                             reinterpret_cast<const uint8_t*>(code.data()),code.size(),out)==0;
    }
public:
    SessionPasscode()=default;
    SessionPasscode(const SessionPasscode&)=delete;
    ~SessionPasscode() { clear(); }
    void clear() {
        active_=false; mbedtls_platform_zeroize(key_,32); mbedtls_platform_zeroize(tag_,32);
    }
    bool active() const { return active_; }
    bool start(const uint8_t key[32],std::string_view code) {
        clear(); std::memcpy(key_,key,32);
        active_=tag(key_,code,tag_);
        if (!active_) clear();
        return active_;
    }
    bool matches(std::string_view code) const {
        if (!active_) return false;
        uint8_t result[32]{};
        bool ok=tag(key_,code,result) && constantEqual(result,tag_,32);
        mbedtls_platform_zeroize(result,32);
        return ok;
    }
};
}
