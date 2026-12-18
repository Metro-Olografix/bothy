#pragma once
#include <cstdint>
namespace bothy::fw::audio {
// Atomic, live PCM gain. Does not affect microphone capture or the modem's analog call path.
void setMasterVolume(uint8_t percent);
}
