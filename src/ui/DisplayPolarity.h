#pragma once
#include <cstdint>
namespace bothy::ui {
// LVGL always renders in normal polarity. Only the outgoing pixel mask changes.
inline bool displayInverted=false;
inline uint8_t physicalInk(bool paper,bool invert){return uint8_t(!paper)^uint8_t(invert);}
}
