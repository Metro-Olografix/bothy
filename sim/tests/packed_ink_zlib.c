#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zlib.h>
// Host implementation for the same C unpacker. ESP uses bounded miniz.
bool bothy_inflate_ink_pool(const uint8_t* src,size_t packed,uint8_t* dst,size_t raw) {
    uLong in=packed,out=raw;
    return uncompress2(dst,&out,src,&in)==Z_OK && in==packed && out==raw;
}
