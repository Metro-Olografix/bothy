#pragma once
#include <cstdint>
namespace bothy::audio {
constexpr uint8_t volumeClamp(unsigned v) { return v > 100 ? 100 : uint8_t(v); }
constexpr uint8_t volumeChange(uint8_t v, bool up) {
    return up ? volumeClamp(unsigned(volumeClamp(v))+10) :
        (v > 10 ? uint8_t(volumeClamp(v)-10) : 0);
}
constexpr uint8_t volumeScale(uint8_t source, uint8_t master) {
    return uint8_t((unsigned(volumeClamp(source))*volumeClamp(master)+50)/100);
}
}
