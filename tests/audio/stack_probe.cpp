// Stack high-water and host time of one 700C encode and one decode frame through the C ABI (tests/audio).
// Runs the codec on a thread whose stack is a painted buffer, without sanitizers. The ESP32 figure differs (windowed ABI
// frames, other inlining) but the large items are the same float arrays (codec2_decode_700c 11 KB, synthesise 4 KB,
// codec2_fft_inplace 4 KB, nlp 4 KB, analyse_one_frame 4 KB in xtensa-esp32s3-elf-gcc 14.4 -O2 -fstack-usage).
#include <pthread.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

#include "Codec2Voice.h"
#include "speech_signal.h"

using namespace bothy::audio;

namespace {
constexpr size_t kStack = 256 * 1024;
constexpr unsigned char kPaint = 0xC5;
struct Job {
    bool encode;
    bool ok;
    double usPerFrame;
    uintptr_t base;  // stack address just before the first codec call
};

// Not inlined, so `here` lives in run()'s own frame.
__attribute__((noinline)) uintptr_t stackHere() {
    volatile unsigned char here = 0;
    return reinterpret_cast<uintptr_t>(&here);
}

void* run(void* arg) {
    auto* job = static_cast<Job*>(arg);
    std::vector<uint8_t> raw(rs_handheld_voice_codec_size() + rs_handheld_voice_codec_align());
    const size_t align = rs_handheld_voice_codec_align();
    uint8_t* storage = raw.data() + ((align - reinterpret_cast<uintptr_t>(raw.data()) % align) % align);
    job->base = stackHere();
    job->ok = rs_handheld_voice_codec_init(storage, rs_handheld_voice_codec_size(), kMemoProfile) == RS_HANDHELD_OK;
    const size_t frames = 250;
    std::vector<int16_t> pcm(frames * kFrameSamples);
    bothy_speech_signal(pcm.data(), pcm.size(), 5);
    std::vector<uint8_t> bits(frames * kFrameBytes);
    for (size_t f = 0; f < frames && job->ok; ++f)  // the decode job needs real frames too
        job->ok = rs_handheld_voice_codec_encode_frame(storage, &pcm[f * kFrameSamples], kFrameSamples,
                                                       &bits[f * kFrameBytes], kFrameBytes) == RS_HANDHELD_OK;
    if (!job->encode && job->ok)
        job->ok = rs_handheld_voice_codec_init(storage, rs_handheld_voice_codec_size(), kMemoProfile) == RS_HANDHELD_OK;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t f = 0; f < frames && job->ok; ++f)
        job->ok = job->encode ? rs_handheld_voice_codec_encode_frame(storage, &pcm[f * kFrameSamples], kFrameSamples,
                                                                     &bits[f * kFrameBytes], kFrameBytes) == RS_HANDHELD_OK
                              : rs_handheld_voice_codec_decode_frame(storage, &bits[f * kFrameBytes], kFrameBytes,
                                                                     &pcm[f * kFrameSamples], kFrameSamples) == RS_HANDHELD_OK;
    job->usPerFrame = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / frames;
    return nullptr;
}

// Bytes of stack the codec calls used below run()'s frame.
size_t highWater(bool encode, double* us) {
    std::vector<unsigned char> stack(kStack, kPaint);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstack(&attr, stack.data(), stack.size());
    Job job{encode, false, 0, 0};
    pthread_t thread;
    if (pthread_create(&thread, &attr, run, &job) != 0) return 0;
    pthread_join(thread, nullptr);
    pthread_attr_destroy(&attr);
    *us = job.usPerFrame;
    if (!job.ok) return 0;
    size_t untouched = 0;  // the stack grows down from the end of the buffer
    while (untouched < stack.size() && stack[untouched] == kPaint) ++untouched;
    const uintptr_t deepest = reinterpret_cast<uintptr_t>(stack.data()) + untouched;
    return job.base > deepest ? job.base - deepest : 0;
}
}  // namespace

int main() {
    double encUs = 0, decUs = 0;
    const size_t enc = highWater(true, &encUs), dec = highWater(false, &decUs);
    std::printf("stack used by the codec calls (host x86-64): init+encode %zu bytes, init+decode %zu bytes\n", enc, dec);
    std::printf("host time per 40 ms frame: encode %.1f us, decode %.1f us\n", encUs, decUs);
    // Regression guard at the pinned commit (16.3 / 18.5 KB measured; the ESP32 -fstack-usage chain is ~16 / ~18 KB).
    // Note: ratspeak's memo task has 24576 bytes of stack and stops below 6144 free (VoiceWorker.cpp:21, StackReserve),
    // i.e. it leaves only ~18 KB for the codec and its own frames: too little for upstream Codec2's decoder.
    constexpr size_t kLimit = 20480;
    if (!enc || !dec || enc > kLimit || dec > kLimit) {
        std::fprintf(stderr, "stack probe FAILED (limit %zu bytes)\n", kLimit);
        return 1;
    }
    return 0;
}
