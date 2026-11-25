// Codec2Voice: Bothy's implementation of the rs_handheld_voice_codec_* C ABI (protocol/include/ratspeak_protocol.h)
// on top of upstream Codec2 700C (David Rowe, drowe67/codec2, LGPL-2.1; scripts/fetch-codec2.sh). Owner decision D21:
// voice memos with upstream Codec2 and the LXMF audio field, no LXST code.
//
// What is supported: profile 0x10 (the memo profile, VoiceWorker.cpp MemoProfile) with the native frame functions:
// 320 PCM16 samples at 8 kHz <-> 4 bytes per 40 ms frame, headerless, exactly as upstream c2enc/c2dec write them.
// Not supported (RS_HANDHELD_ERR_UNSUPPORTED): the live-call profiles 0x20/0x30 and every other profile at init, and
// the whole-packet rs_handheld_voice_codec_encode/_decode, whose payload carries the LXST packet header (D22 on hold).
//
// Memory: Codec2's whole state lives in the caller-owned storage (size/alignment from rs_handheld_voice_codec_size /
// _align); upstream's malloc calls are routed into that storage (src/audio/codec2_alloc.h), including the per-frame
// scratch of the 700C vector quantiser search. No heap allocation happens in init, encode or decode.
// rs_handheld_voice_codec_size() is 33820 bytes on the ESP32-S3 (alignment 4; 33832 / 8 on x86-64). Stack: ~16 KB for
// one encode and ~18 KB for one decode call (tests/audio/stack_probe and xtensa -fstack-usage).
//
// Upstream behaviour to know about: the decoder draws unvoiced phases from one process-wide generator (codec2_rand,
// third_party/codec2/src/sine.c:652-656). Decoded PCM therefore depends on earlier decodes in the same program (the
// frames do not), and two decoders running at the same time on two tasks would race on that variable. VoiceWorker runs
// one audio task, so this is harmless there; do not decode on two tasks at once.
// Portable C++ (no Arduino, no ESP-IDF): built by the host tests (tests/audio) and the firmware (src/audio/codec2.cmake).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ratspeak_protocol.h"

namespace bothy::audio {

// Codec2 700C frame shape (third_party/codec2/src/codec2.c:318, :334-335, :355; 8 kHz at codec2.c:132).
constexpr uint32_t kMemoProfile = 0x10;
constexpr size_t kFrameSamples = 320;
constexpr size_t kFrameBytes = 4;
constexpr uint32_t kSampleRate = 8000;

// Arena use of one storage block, for tests and the firmware's memory report. `persistent` is what codec2_create
// took; `peak` is the largest use seen including per-frame scratch; `capacity` is the arena size.
struct Codec2ArenaStats {
    size_t persistent, peak, capacity;
};
bool codec2ArenaStats(const uint8_t* storage, Codec2ArenaStats* out);
// Allocation requests that arrived outside an arena call, or did not fit (each would be a bug).
size_t codec2StrayAllocations();

}  // namespace bothy::audio
