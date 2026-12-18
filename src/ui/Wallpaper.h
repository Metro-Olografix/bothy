#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

// A deliberately small, fixed-geometry image format for untrusted removable media.
// Only Windows BITMAPINFOHEADER, uncompressed 1 bit, 240x320 pixels, two B/W
// palette entries; no offsets, dimensions or allocations controlled by the input.
namespace bothy::ui::wallpaper {
constexpr size_t width=240, height=320, pitch=30, bmpPitch=32;
constexpr size_t header=62, fileSize=header+bmpPitch*height, dataSize=8+pitch*height;
constexpr const char* path="/bothy/lockscreen.bmp";
using Pixels=std::array<uint8_t,dataSize>;
inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1])<<8; }
inline uint32_t u32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
inline bool white(const uint8_t* p) { return p[0]==255 && p[1]==255 && p[2]==255; }
inline bool black(const uint8_t* p) { return p[0]==0 && p[1]==0 && p[2]==0; }
inline bool decode(const uint8_t* in,size_t length,Pixels& out) {
    if (!in || length!=fileSize || in[0]!='B' || in[1]!='M' ||
        u32(in+2)!=fileSize || u32(in+6)!=0 || u32(in+10)!=header ||
        u32(in+14)!=40 || u32(in+18)!=width ||
        (u32(in+22)!=height && u32(in+22)!=uint32_t(0)-uint32_t(height)) ||
        u16(in+26)!=1 || u16(in+28)!=1 || u32(in+30)!=0 ||
        (u32(in+34)!=0 && u32(in+34)!=bmpPitch*height) ||
        (u32(in+46)!=0 && u32(in+46)!=2)) return false;
    const bool invert=black(in+54) && white(in+58);
    if (!invert && !(white(in+54) && black(in+58))) return false;
    // LVGL indexed format: palette 0 = paper, 1 = ink, then top-down packed MSB-first.
    out[0]=out[1]=out[2]=out[3]=out[7]=255;
    out[4]=out[5]=out[6]=0;
    for (size_t y=0;y<height;++y) {
        const size_t srcY=u32(in+22)==height ? height-1-y : y;
        for (size_t x=0;x<pitch;++x)
            out[8+y*pitch+x]=uint8_t(in[header+srcY*bmpPitch+x] ^ (invert?255:0));
    }
    return true;
}
}
