#pragma once
// Lossless, bounded inflation of trusted build-time assets into PSRAM. No
// decompressor on the 8 KiB UI stack and no dynamic input from a user/network.
#include <esp_heap_caps.h>
#include <miniz.h>
#include <cstddef>
#include <cstdint>
namespace bothy::assets {
inline bool inflateInto(const uint8_t* data,size_t packed,uint8_t* dst,size_t raw){
 if(!data||!dst||!packed||!raw)return false;
 auto* decoder=static_cast<tinfl_decompressor*>(heap_caps_malloc(sizeof(tinfl_decompressor),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
 if(!decoder)return false;
 tinfl_init(decoder);size_t input=packed,output=raw;
 auto result=tinfl_decompress(decoder,data,&input,dst,dst,&output,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF|TINFL_FLAG_PARSE_ZLIB_HEADER);
 heap_caps_free(decoder);
 return result==TINFL_STATUS_DONE&&input==packed&&output==raw;
}
inline uint8_t* inflate(const uint8_t* data,size_t packed,size_t raw){
 auto* dst=static_cast<uint8_t*>(heap_caps_malloc(raw,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
 if(!dst||!inflateInto(data,packed,dst,raw)){heap_caps_free(dst);return nullptr;}return dst;
}
}
