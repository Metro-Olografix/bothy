#pragma once
#include "PasscodeKdf.h"
#include "PasscodePolicy.h"
#include <sha/sha_core.h>
#include <esp_pm.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/pkcs5.h>
#include <algorithm>
#include <string>
#include <cstdio>

namespace bothy::fw::auth {
class CpuBoost {
    esp_pm_lock_handle_t handle_=nullptr;
    bool held_=false;
public:
    CpuBoost() {
        if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX,0,"passcode",&handle_)==ESP_OK)
            held_=esp_pm_lock_acquire(handle_)==ESP_OK;
    }
    ~CpuBoost() {
        if (held_) esp_pm_lock_release(handle_);
        if (handle_) esp_pm_lock_delete(handle_);
    }
};
// ESP-IDF SHA hardware compression, keeping the peripheral reserved for at
// most 256 complete HMACs. No SHA DMA startup/teardown on each digest.
// State representation is that of Espressif's SHA256 ALT backend; a reference
// comparison is mandatory before using this path on an actual chip.
class HardwarePrf {
    alignas(4) uint8_t inner_[32]{}, outer_[32]{};
    bool held_=false, valid_=false;
    void acquire() { esp_sha_acquire_hardware(); esp_sha_set_mode(SHA2_256); held_=true; }
    void release() { if (held_) { esp_sha_release_hardware(); held_=false; } }
    static void digest(uint8_t state[32],const uint8_t* msg,size_t size,uint8_t out[32]) {
        alignas(4) uint8_t block[64]{};
        std::memcpy(block,msg,size); block[size]=0x80;
        const uint32_t bits=uint32_t((64+size)*8);
        block[62]=uint8_t(bits>>8); block[63]=uint8_t(bits);
        esp_sha_write_digest_state(SHA2_256,state);
        esp_sha_block(SHA2_256,block,false);
        esp_sha_read_digest_state(SHA2_256,out);
        mbedtls_platform_zeroize(block,sizeof block);
    }
public:
    HardwarePrf(const uint8_t* key,size_t size) {
        if (size>64) return;
        alignas(4) uint8_t pad[64]{};
        std::memcpy(pad,key,size);
        acquire();
        for (auto& b:pad) b^=0x36;
        esp_sha_block(SHA2_256,pad,true); esp_sha_read_digest_state(SHA2_256,inner_);
        for (auto& b:pad) b^=0x36^0x5c;
        esp_sha_block(SHA2_256,pad,true); esp_sha_read_digest_state(SHA2_256,outer_);
        release(); mbedtls_platform_zeroize(pad,sizeof pad); valid_=true;
    }
    HardwarePrf(const HardwarePrf&)=delete;
    ~HardwarePrf() {
        release(); mbedtls_platform_zeroize(inner_,sizeof inner_); mbedtls_platform_zeroize(outer_,sizeof outer_);
    }
    bool run(const uint8_t* input,size_t size,uint8_t out[32]) {
        if (!valid_ || size>32) return false;
        if (!held_) acquire();
        alignas(4) uint8_t inner[32]{}, digestOut[32]{};
        digest(inner_,input,size,inner); digest(outer_,inner,32,digestOut);
        std::memcpy(out,digestOut,32);
        mbedtls_platform_zeroize(inner,sizeof inner); mbedtls_platform_zeroize(digestOut,sizeof digestOut);
        return true;
    }
    void yield() { release(); vTaskDelay(1); }
    void finish() { release(); }
};
inline bool hardwareSelfTest() {
    // Check both the 20-byte U1 and subsequent 32-byte Uj paths against the
    // SDK reference, with a full-width key and binary salt.
    uint8_t key[64],salt[16],ref[32]{},got[32]{};
    for(size_t i=0;i<64;++i) key[i]=uint8_t(31+i*7);
    for(size_t i=0;i<16;++i) salt[i]=uint8_t(53+i*13);
    HardwarePrf prf(key,sizeof key);
    bool ok=security::pbkdf2Block(prf,salt,260,got,[&]{prf.yield();});
    prf.finish();
    ok=ok && mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,key,sizeof key,salt,sizeof salt,260,32,ref)==0 &&
        security::constantEqual(ref,got,32);
    return ok;
}
inline bool derive(const std::string& passcode,const uint8_t salt[16],uint8_t out[32]) {
    CpuBoost boost;
    static const bool accelerated=[] { const bool ok=hardwareSelfTest(); std::printf("[auth] SHA accelerator self-test %s\n",ok?"PASS":"failed; using SDK fallback"); return ok; }();
    auto* key=reinterpret_cast<const uint8_t*>(passcode.data());
    if (accelerated) {
        HardwarePrf prf(key,passcode.size());
        return security::pbkdf2Block(prf,salt,security::kIterations,out,[&]{prf.yield();});
    }
    security::ShaPrf prf(key,passcode.size());
    return security::pbkdf2Block(prf,salt,security::kIterations,out,[]{vTaskDelay(1);});
}
}
