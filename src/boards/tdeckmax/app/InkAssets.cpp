#include "util/InflateAsset.h"
// Called once, before LVGL or any font draw. Only build-time trusted bytes.
extern "C" bool bothy_inflate_ink_pool(const uint8_t* packed,size_t packedSize,uint8_t* raw,size_t rawSize) {
    return bothy::assets::inflateInto(packed,packedSize,raw,rawSize);
}
