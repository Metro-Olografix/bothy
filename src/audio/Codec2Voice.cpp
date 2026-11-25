// Codec2Voice: rs_handheld_voice_codec_* on upstream Codec2 700C. See Codec2Voice.h for scope and memory model.
//
// The contract (argument order of checks, error codes, outputs left unchanged on error, storage alignment, clear) follows
// the declarations in protocol/include/ratspeak_protocol.h ("Native frame streaming" block) and the behaviour its
// callers rely on in src/core/voice/VoiceWorker.cpp (allocate(), runMemo()).
//
// This file is Bothy code. It links upstream Codec2 (LGPL-2.1), unmodified; see scripts/fetch-codec2.sh.

#include "Codec2Voice.h"

#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <new>
#include <type_traits>

extern "C" {
#include "codec2.h"  // third_party/codec2/src (upstream public API)
}

namespace bothy::audio {
namespace {

static_assert(sizeof(short) == sizeof(int16_t) && std::is_signed<short>::value, "Codec2 PCM is short, the ABI's int16_t");

constexpr uint32_t kMagic = 0x42433243;  // "BC2C"
// Arena for codec2_create(CODEC2_MODE_700C) plus per-frame scratch, measured by tests/audio ("memory:" line) at the
// pinned commit: 33328 bytes for codec2_create in 13 allocations (CODEC2 3920; kiss FFT configurations: two complex
// 512-point 4360 each, two real 512-point 5408 each, two complex 128-point 1288 each; NLP 1768; sample buffers)
// + 236 bytes of VQ search scratch (mbest, newamp1.c:182-209) = 33564 on x86-64. Every allocation is the same size
// or smaller with 32-bit pointers,
// so the host figure bounds the ESP32's. The allocation sequence is fixed for a given commit: once init succeeds on
// a platform, every later frame fits (overflow is still detected and reported as RS_HANDHELD_ERR_INTERNAL).
constexpr size_t kArenaBytes = 33792;
constexpr size_t kAllocAlign = alignof(void*) > alignof(float) ? alignof(void*) : alignof(float);

struct Storage {
    uint32_t magic;
    uint32_t profile;
    uint32_t failed;
    uint32_t reserved;
    CODEC2* codec;
    size_t persistent;  // arena bytes owned by codec2_create
    size_t peak;
    alignas(kAllocAlign) unsigned char arena[kArenaBytes];
};

struct Arena {
    unsigned char* base;
    size_t capacity;
    size_t used;
    size_t peak;
    bool overflow;
};

// The arena of the call in progress on this thread. Codec2 is only ever entered through the functions below, which
// set it for the duration of the call (one storage block is never shared between threads: header contract).
thread_local Arena* current = nullptr;
std::atomic<size_t> strays{0};

class ArenaScope {
public:
    ArenaScope(Arena& arena) : _previous(current) { current = &arena; }
    ~ArenaScope() { current = _previous; }
    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;

private:
    Arena* _previous;
};

bool aligned(const uint8_t* pointer) {
    return pointer && reinterpret_cast<uintptr_t>(pointer) % alignof(Storage) == 0;
}

void wipe(void* pointer, size_t length) {
    volatile unsigned char* bytes = static_cast<volatile unsigned char*>(pointer);
    while (length--) *bytes++ = 0;
}

// A live, healthy storage block or nullptr.
Storage* live(uint8_t* storage) {
    auto* state = reinterpret_cast<Storage*>(storage);
    return state->magic == kMagic && !state->failed && state->codec ? state : nullptr;
}

// Run one Codec2 frame call with the arena positioned after the persistent state; scratch is released afterwards.
template <typename Call>
bool withScratch(Storage& state, Call call) {
    Arena arena{state.arena, sizeof state.arena, state.persistent, state.peak, false};
    {
        ArenaScope scope(arena);
        call();
    }
    if (arena.peak > state.peak) state.peak = arena.peak;
    if (arena.overflow) state.failed = 1;
    return !arena.overflow;
}

}  // namespace

bool codec2ArenaStats(const uint8_t* storage, Codec2ArenaStats* out) {
    if (!out || !aligned(storage)) return false;
    const auto* state = reinterpret_cast<const Storage*>(storage);
    if (state->magic != kMagic) return false;
    *out = {state->persistent, state->peak, sizeof state->arena};
    return true;
}

size_t codec2StrayAllocations() { return strays.load(); }

}  // namespace bothy::audio

using namespace bothy::audio;

extern "C" {

// ---- Allocator for the upstream Codec2 sources (src/audio/codec2_alloc.h) ----------------------------------------

void* bothy_codec2_malloc(size_t size) {
    Arena* arena = current;
    if (!arena) {
        ++strays;
        return nullptr;
    }
    const size_t start = (arena->used + kAllocAlign - 1) / kAllocAlign * kAllocAlign;
    if (start > arena->capacity || size > arena->capacity - start) {
        arena->overflow = true;
        ++strays;
        return nullptr;
    }
    arena->used = start + size;
    if (arena->used > arena->peak) arena->peak = arena->used;
    return arena->base + start;
}

void* bothy_codec2_calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        if (current) current->overflow = true;
        ++strays;
        return nullptr;
    }
    void* pointer = bothy_codec2_malloc(count * size);
    if (pointer) memset(pointer, 0, count * size);
    return pointer;
}

// Arena memory is reclaimed as a whole (scratch after each frame call, everything at init/clear).
void bothy_codec2_free(void*) {}

// ---- rs_handheld_voice_codec_* ------------------------------------------------------------------------------------

size_t rs_handheld_voice_codec_size(void) { return sizeof(Storage); }
size_t rs_handheld_voice_codec_align(void) { return alignof(Storage); }

rs_handheld_status_t rs_handheld_voice_codec_init(uint8_t* storage, size_t capacity, uint32_t profile) {
    if (!aligned(storage)) return RS_HANDHELD_ERR_INVALID_ARG;
    if (capacity < sizeof(Storage)) return RS_HANDHELD_ERR_CAPACITY;
    // Only the memo profile (Codec2 700C). 0x20/0x30 are live-call profiles (LXST, D22 on hold); anything else is
    // unknown. Same codes as ratspeak's implementation for unknown profiles.
    if (profile != kMemoProfile) return RS_HANDHELD_ERR_UNSUPPORTED;
    auto* state = new (storage) Storage;  // trivial type: no bytes are touched by the placement itself
    state->magic = 0;
    // Fresh, zeroed arena every time: reinitialisation discards all predictors and Codec2 never sees stale bytes.
    wipe(state->arena, sizeof state->arena);
    Arena arena{state->arena, sizeof state->arena, 0, 0, false};
    CODEC2* codec;
    {
        ArenaScope scope(arena);
        codec = codec2_create(CODEC2_MODE_700C);
    }
    if (!codec || arena.overflow) {
        wipe(storage, sizeof(Storage));
        return RS_HANDHELD_ERR_INTERNAL;
    }
    // Defaults as upstream c2enc/c2dec run them (no -eq, no post-filter change): the frames stay bit-exact with them.
    state->codec = codec;
    state->profile = profile;
    state->failed = 0;
    state->reserved = 0;
    state->persistent = arena.used;
    state->peak = arena.peak;
    state->magic = kMagic;
    return RS_HANDHELD_OK;
}

// Whole LXST packets (payload = LXST Codec2 mode header + frames) are a live-call format: not provided (D22 on hold).
rs_handheld_status_t rs_handheld_voice_codec_encode(uint8_t* storage, const int16_t* pcm, size_t, uint8_t* out, size_t,
                                                    size_t* out_len) {
    if (!aligned(storage) || !pcm || !out || !out_len) return RS_HANDHELD_ERR_INVALID_ARG;
    return RS_HANDHELD_ERR_UNSUPPORTED;
}

rs_handheld_status_t rs_handheld_voice_codec_decode(uint8_t* storage, const uint8_t* payload, size_t, int16_t* pcm,
                                                    size_t, size_t* out_samples) {
    if (!aligned(storage) || !payload || !pcm || !out_samples) return RS_HANDHELD_ERR_INVALID_ARG;
    return RS_HANDHELD_ERR_UNSUPPORTED;
}

rs_handheld_status_t rs_handheld_voice_codec_encode_frame(uint8_t* storage, const int16_t* pcm, size_t samples,
                                                          uint8_t* out, size_t capacity) {
    if (!aligned(storage) || !pcm || !out) return RS_HANDHELD_ERR_INVALID_ARG;
    Storage* state = live(storage);
    if (!state) return RS_HANDHELD_ERR_NOT_READY;
    if (samples != kFrameSamples) return RS_HANDHELD_ERR_INVALID_ARG;
    if (capacity < kFrameBytes) return RS_HANDHELD_ERR_CAPACITY;
    // codec2_encode takes `short speech[]` but the 700C path only reads it (codec2.c:1449-1451 hands each 80-sample
    // block to analyse_one_frame, which copies it into c2->Sn, codec2.c:1703-1704), so no 640-byte copy on the stack.
    short* speech = const_cast<short*>(reinterpret_cast<const short*>(pcm));
    unsigned char bits[kFrameBytes];
    const bool ok = withScratch(*state, [&] { codec2_encode(state->codec, bits, speech); });
    if (!ok) return RS_HANDHELD_ERR_INTERNAL;
    memcpy(out, bits, kFrameBytes);
    return RS_HANDHELD_OK;
}

rs_handheld_status_t rs_handheld_voice_codec_decode_frame(uint8_t* storage, const uint8_t* payload, size_t length,
                                                          int16_t* pcm, size_t capacity) {
    if (!aligned(storage) || !payload || !pcm) return RS_HANDHELD_ERR_INVALID_ARG;
    Storage* state = live(storage);
    if (!state) return RS_HANDHELD_ERR_NOT_READY;
    if (length != kFrameBytes) return RS_HANDHELD_ERR_INVALID_ARG;
    if (capacity < kFrameSamples) return RS_HANDHELD_ERR_CAPACITY;
    // Every argument is valid from here on; decode straight into the caller's buffer (exactly 320 samples). The 700C
    // decoder allocates nothing, so the scratch check below cannot fail after a successful init.
    short* speech = reinterpret_cast<short*>(pcm);
    const bool ok = withScratch(*state, [&] { codec2_decode(state->codec, speech, payload); });
    return ok ? RS_HANDHELD_OK : RS_HANDHELD_ERR_INTERNAL;
}

void rs_handheld_voice_codec_clear(uint8_t* storage) {
    if (aligned(storage)) wipe(storage, sizeof(Storage));
}

#ifdef BOTHY_CODEC2_VOICE_PROFILE
// Optional: the profile description VoiceWorker::prepareUse checks (native_samples != 0) before a memo starts. Only
// the native 700C shape of profile 0x10 is described; the LXST packet fields stay 0 because live packets are not
// supported. Build with -DBOTHY_CODEC2_VOICE_PROFILE only when no other definition (compat/NoVoice.cpp) is linked.
rs_handheld_status_t rs_handheld_voice_profile(uint32_t profile, rs_handheld_voice_profile_t* out) {
    if (!out || reinterpret_cast<uintptr_t>(out) % alignof(rs_handheld_voice_profile_t)) return RS_HANDHELD_ERR_INVALID_ARG;
    if (profile != kMemoProfile) return RS_HANDHELD_ERR_UNSUPPORTED;
    *out = rs_handheld_voice_profile_t{};
    out->native_samples = kFrameSamples;
    out->native_bytes = kFrameBytes;
    return RS_HANDHELD_OK;
}
#endif

}  // extern "C"
