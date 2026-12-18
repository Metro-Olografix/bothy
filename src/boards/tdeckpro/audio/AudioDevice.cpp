// AudioDevice for the T-Deck Pro: ES8311 codec over I2S (voice notes, D21/D24).
//
// Same contract as ratspeak's src/core/voice/AudioDevice.cpp (Reticulum License): 16 kHz board PCM, PcmRate to and from
// Codec2's 8 kHz, 20 ms chunks, one direction at a time ("no duplex assumption"). The ES8311 register contract is
// ratspeak's T-Pager one (RATPAGER branch of that file: 16 kHz, MCLK = 256 x fs; only the active direction is
// powered and unmuted), since the T-Pager uses the same codec. Differences on the reference board:
//   - I2S with ESP-IDF 5.5's channel driver (driver/i2s_std.h) instead of the legacy driver/i2s.h;
//   - pins from BoardConfig.h (TDeckMaxBoard.h:86-90, data direction per LilyGO's examples, docs/09 Q7);
//   - the speaker needs XL9555 P12 LOW (ES8311 route, the default) and P06 HIGH (amplifier): bothyAudioSpeaker().
#include "voice/AudioDevice.h"
#include "audio/MasterVolume.h"
#include "ui/MasterVolume.h"

#include <Arduino.h>
#include <Wire.h>

#include "hal/I2cBus.h"
#include <driver/i2s_std.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "config/BoardConfig.h"

// Provided by the firmware (main.cpp): amplifier on/off through the XL9555 (P06), only while playing.
void bothyAudioSpeaker(bool on);

namespace { std::atomic<uint8_t> masterVolume{100}; }
void bothy::fw::audio::setMasterVolume(uint8_t percent) {
    masterVolume.store(bothy::audio::volumeClamp(percent), std::memory_order_relaxed);
}

namespace handheld::voice {
namespace {

constexpr uint32_t kRate = 16000;
constexpr size_t kMicSlot = 0;  // left; DIAG slotEnergy decides
constexpr size_t TxDescriptors = 4, TxSamples = 160;
// DMA EOF permits descriptor reuse while its tail can still be in the TX FIFO; one extra block covers it.
constexpr size_t TxDrainBytes = (TxDescriptors + 1) * TxSamples * 2 * sizeof(int16_t);
constexpr uint32_t TxPendingSamples = TxDrainBytes / (4 * sizeof(int16_t));  // 16 kHz output -> 8 kHz input

i2s_chan_handle_t chan = nullptr;
bool chanRx = false;
std::atomic<bool> overflow{false};
uint32_t captureStartMs = 0, readsOk = 0;  // DIAG(2026-12-08): overflow investigation
double slotEnergy[2] = {0, 0};             // DIAG: energy per I2S slot (which one carries the microphone)

bool IRAM_ATTR onOverflow(i2s_chan_handle_t, i2s_event_data_t*, void*) {
    overflow = true;
    return false;
}

bool reg(uint8_t address, uint8_t value) {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(ES8311_I2C_ADDR);
    Wire.write(address);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

// ratspeak RATPAGER codec(): 16 kHz / 256*MCLK register contract; only the active direction powered and unmuted.
bool codec(bool capture) {
    const uint8_t setup[][2] = {{0x00, 0x80}, {0x01, 0x3f}, {0x02, 0x00}, {0x03, 0x10}, {0x04, 0x20}, {0x05, 0x00},
                                {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xff}, {0x09, 0x0c}, {0x0a, 0x0c}, {0x0b, 0x00},
                                {0x0c, 0x00}, {0x0d, 0x01}, {0x10, 0x1f}, {0x11, 0x7f}, {0x12, 0x00}, {0x13, 0x10},
                                {0x14, 0x1a}, {0x15, 0x40}, {0x16, 0x24}, {0x17, 0xbf}, {0x1b, 0x0a}, {0x1c, 0x6a},
                                {0x32, 0xbf}, {0x37, 0x08}, {0x44, 0x58}, {0x45, 0x00}};
    bool ok = true;
    for (const auto& r : setup) ok = reg(r[0], r[1]) && ok;
    ok = reg(0x0e, capture ? 0x02 : 0x6a) && ok;
    ok = reg(0x31, capture ? 0x60 : 0x00) && ok;
    bothyAudioSpeaker(!capture);
    return ok;
}

// Power-down between voice notes (docs/03, D38): ratspeak's end() only muted the DAC and powered the ADC down, so
// after the first voice note the codec stayed in normal operation (8 mA typical, ES8311.DS.txt "DC
// CHARACTERISTICS") until the next reboot. This is Espressif's es8311_suspend() register sequence
// (references/T-Deck-MAX/lib/esp_codec_dev/device/es8311/es8311.c:294-308); it ends on the reset defaults of
// REG00 (0x1F) and REG0D (0xFC), the datasheet's power-down mode. codec() writes the whole setup again.
void codecSuspend() {
    static const uint8_t seq[][2] = {{0x32, 0x00}, {0x17, 0x00}, {0x0e, 0xff}, {0x12, 0x02}, {0x14, 0x00},
                                     {0x0d, 0xfa}, {0x15, 0x00}, {0x02, 0x10}, {0x00, 0x00}, {0x00, 0x1f},
                                     {0x01, 0x30}, {0x01, 0x00}, {0x45, 0x00}, {0x0d, 0xfc}, {0x02, 0x00}};
    for (const auto& r : seq) reg(r[0], r[1]);
}

void closeChannel() {
    if (!chan) return;
    i2s_channel_disable(chan);
    i2s_del_channel(chan);
    chan = nullptr;
}

bool openChannel(bool rx) {
    closeChannel();
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    // RX: 16 x 240 frames = 240 ms of capture buffering. ratspeak's 8 x 160 (80 ms) overflowed on the reference board
    // (2026-12-08, "Recording buffer full"): the voice task shares core 0 with the mesh service and the modem task,
    // and LittleFS writes stall both caches for 44-86 ms. TX keeps ratspeak's ring (drain() depends on its size).
    cc.dma_desc_num = rx ? 16 : TxDescriptors;
    cc.dma_frame_num = rx ? 240 : TxSamples;
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, rx ? nullptr : &chan, rx ? &chan : nullptr) != ESP_OK) {
        chan = nullptr;
        return false;
    }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kRate),
        // RX stereo on purpose: in mono mode the S3 still clocked both slots into the buffer (100 reads of 20 ms took
        // 999 ms on the device, 2026-12-08), so capture reads both slots and keeps the microphone's one.
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = gpio_num_t(ES8311_MCLK),
                     .bclk = gpio_num_t(ES8311_SCLK),
                     .ws = gpio_num_t(ES8311_LRCK),
                     .dout = rx ? I2S_GPIO_UNUSED : gpio_num_t(ES8311_I2S_TX),
                     .din = rx ? gpio_num_t(ES8311_I2S_RX) : I2S_GPIO_UNUSED,
                     .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false}},
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    if (i2s_channel_init_std_mode(chan, &sc) != ESP_OK) {
        closeChannel();
        return false;
    }
    if (rx) {
        i2s_event_callbacks_t cb = {};
        cb.on_recv_q_ovf = onOverflow;
        i2s_channel_register_event_callback(chan, &cb, nullptr);
    }
    overflow = false;
    chanRx = rx;
    if (i2s_channel_enable(chan) != ESP_OK) {
        closeChannel();
        return false;
    }
    return true;
}

}  // namespace

static std::atomic<AudioDevice*> audioOwner{nullptr};
bool AudioDevice::prepare(uint8_t value, bool record) {
    AudioDevice* expected=nullptr;
    if(!audioOwner.compare_exchange_strong(expected,this)&&expected!=this){_error=Code::Busy;return false;}
    _volume = value;
    _capture = false;
    _rate.reset();
    _error = Code::AudioUnavailable;
    _writtenSamples = _playedSamples = 0;
    {
        const bothy::hal::I2cGuard i2c;
        Wire.beginTransmission(ES8311_I2C_ADDR);
        if (Wire.endTransmission() != 0) {audioOwner.store(nullptr);return false;}
    }
    if (record) {
        _ready = true;
        if(capture(true))return true;end();return false;
    }
    _tx = openChannel(false);
    _ready = _tx && codec(false);
    if (_ready) _error = Code::Ok;
    else end();
    return _ready;
}

bool AudioDevice::capture(bool enabled) {
    if (!_ready) return false;
    if (enabled == _capture && (_rx || _tx)) return true;
    // Stop one clock owner before enabling the other.
    bothyAudioSpeaker(false);
    reg(0x31, 0x60);
    reg(0x0e, 0x6a);
    closeChannel();
    _rx = _tx = false;
    const bool opened = openChannel(enabled);
    _rx = enabled && opened;
    _tx = !enabled && opened;
    _ready = opened && codec(enabled);
    _capture = enabled;
    _rate.reset();
    _writtenSamples = _playedSamples = 0;
    if (enabled && _ready) {
        // Discard the start-up pre-roll while the codec settles, then watch for overflows from here on.
        size_t bytes = 0;
        for (unsigned n = 0; n < 16; ++n) {
            bytes = 0;
            if (i2s_channel_read(chan, _io, sizeof _io, &bytes, 0) != ESP_OK || !bytes) break;
        }
        overflow = false;
        captureStartMs = millis();
        readsOk = 0;
    }
    std::memset(_io, 0, sizeof _io);
    _error = _ready ? Code::Ok : Code::AudioUnavailable;
    return _ready;
}

bool AudioDevice::inputHealthy() {
    if (overflow.load() && _error != Code::CaptureOverflow)
        Serial.printf("[audio] DIAG capture overflow after %lu ms, %lu reads ok\n",
                      (unsigned long)(millis() - captureStartMs), (unsigned long)readsOk);
    if (overflow.load()) _error = Code::CaptureOverflow;
    return _error != Code::CaptureOverflow;
}

size_t AudioDevice::read(int16_t* pcm, size_t samples) {
    if (!_ready || !_capture || !chan || !chanRx || samples != 160) return 0;
    if (!inputHealthy()) return 0;
    // 20 ms at 16 kHz = 320 stereo frames = 1280 bytes, exactly _io. Keep slot kMicSlot, in place.
    size_t bytes = 0;
    if (i2s_channel_read(chan, _io, sizeof _io, &bytes, 40) != ESP_OK) return 0;
    if (bytes != sizeof _io || !inputHealthy()) return 0;
    ++readsOk;
    for (size_t k = 0; k < 320; ++k) {
        slotEnergy[0] += double(_io[2 * k]) * _io[2 * k];
        slotEnergy[1] += double(_io[2 * k + 1]) * _io[2 * k + 1];
        _io[k] = _io[2 * k + kMicSlot];
    }
    _rate.down(_io, pcm, 160);
    std::memset(_io, 0, sizeof _io);
    return samples;
}

size_t AudioDevice::write(const int16_t* pcm, size_t samples) {
    if (!_ready || _capture || !chan || chanRx || samples != 160) return 0;
    _rate.up(pcm, _io, samples, bothy::audio::volumeScale(_volume,masterVolume.load(std::memory_order_relaxed)));
    for(int k=319;k>=0;--k){const auto v=_io[k];_io[k*2]=v;_io[k*2+1]=v;}
    size_t bytes = 0;
    if (i2s_channel_write(chan, _io, sizeof _io, &bytes, 80) != ESP_OK || bytes != sizeof _io) return 0;
    _writtenSamples += samples;
    _playedSamples = _writtenSamples > TxPendingSamples ? _writtenSamples - TxPendingSamples : 0;
    return samples;
}

bool AudioDevice::drain(bool (*cancelled)(void*), void* context) {
    if (!_ready || _capture || !_tx || !chan) return false;
    if (cancelled && cancelled(context)) return false;
    // Push the whole DMA ring plus a FIFO allowance of silence, so every queued sample has left (ratspeak drain()).
    std::memset(_io, 0, sizeof _io);
    size_t remaining = TxDrainBytes;
    const uint32_t started = millis();
    while (remaining) {
        if ((cancelled && cancelled(context)) || millis() - started >= 250) return false;
        size_t written = 0;
        const size_t count = std::min(remaining, TxSamples * 2 * sizeof(int16_t));
        auto err=i2s_channel_write(chan, _io, count, &written, 40);
        if ((err!=ESP_OK&&err!=ESP_ERR_TIMEOUT) || written > count || written % (4 * sizeof(int16_t)))
            return false;
        remaining -= written;
        const auto pending = uint32_t(remaining / (4 * sizeof(int16_t)));
        _playedSamples = _writtenSamples > pending ? _writtenSamples - pending : 0;
        if (!written) delay(1);
    }
    if (cancelled && cancelled(context)) return false;
    _playedSamples = _writtenSamples;
    return true;
}

void AudioDevice::flush() {
    if (_tx && chan) {
        i2s_channel_disable(chan);
        i2s_channel_enable(chan);  // auto_clear: the ring restarts with silence
    }
    _rate.reset();
    _writtenSamples = _playedSamples = 0;
}

void AudioDevice::end() {
    if(audioOwner.load()!=this)return;
    reg(0x31, 0x60);
    reg(0x0e, 0x6a);
    bothyAudioSpeaker(false);
    closeChannel();
    codecSuspend();
    _rx = _tx = _ready = _capture = false;
    _events = nullptr;
    std::memset(_io, 0, sizeof _io);
    _rate.reset();
    audioOwner.store(nullptr);
}

}  // namespace handheld::voice

// Boot (main.cpp): a restart without a power cycle leaves the codec as the last voice note left it.
void bothyAudioCodecOff() { handheld::voice::codecSuspend(); }

// DIAG(2026-12-08): energy per slot since the last call, for the console "audio" test.
void bothyAudioSlotEnergy(double& left, double& right) {
    left = handheld::voice::slotEnergy[0];
    right = handheld::voice::slotEnergy[1];
    handheld::voice::slotEnergy[0] = handheld::voice::slotEnergy[1] = 0;
}
