// AudioDevice for the T-Deck Max — placeholder until the ES8311 driver exists (D21, roadmap M5).
//
// ratspeak's src/core/voice/AudioDevice.cpp drives the T-Deck Plus (ES7210) and Cardputer (M5Unified) audio; the Max
// has an ES8311 codec (I2C 0x18, I2S MCLK 38 / SCLK 39 / LRCK 18 / ASDOUT 40 / DSDIN 17, data direction to verify,
// docs/09 Q7) whose output reaches the speaker only with XL9555 P12 LOW (ES8311 route) and P06 HIGH (amplifier).
// Until that driver is written and tested on the board, every method reports AudioUnavailable, so the voice worker
// refuses memos cleanly (VoiceWorker::capabilities() also reports no audio while BOTHY_AUDIO_DEVICE is 0).
#include "voice/AudioDevice.h"

namespace handheld::voice {

bool AudioDevice::prepare(uint8_t volume, bool) {
    _volume = volume;
    _ready = false;
    _error = Code::AudioUnavailable;
    return false;
}
bool AudioDevice::capture(bool) { return false; }
size_t AudioDevice::read(int16_t*, size_t) { return 0; }
size_t AudioDevice::write(const int16_t*, size_t) { return 0; }
bool AudioDevice::drain(bool (*)(void*), void*) { return true; }
void AudioDevice::end() { _ready = _capture = _rx = _tx = false; }
void AudioDevice::flush() {}
bool AudioDevice::inputHealthy() { return false; }

}  // namespace handheld::voice
