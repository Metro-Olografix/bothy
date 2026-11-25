// Host tests for src/audio/Codec2Voice (voice memos, owner decision D21).
// Usage: test_audio <c2enc> <c2dec> <work-dir>   (ctest passes upstream's tools built in tests/audio/upstream)
//
//  1. C ABI contract of rs_handheld_voice_codec_* as declared in protocol/include/ratspeak_protocol.h: storage
//     size/alignment, error codes and their order, outputs untouched on error, exact output sizes, clear, re-init.
//  2. Round trip of a synthetic speech-like signal (speech_signal.c): length, not silent, energy envelope follows the
//     input, silence stays quiet.
//  3. Bit-exact against upstream: our frames == upstream c2enc frames for the same PCM, and upstream c2dec output ==
//     our decoder output, for speech and for edge signals (full-scale tone, clipped noise, DC, silence).
//  4. Memory: the arena holds codec2_create + per-frame scratch, no allocation ever leaves it, two codecs on two
//     threads do not disturb each other.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>


#include "Codec2Voice.h"
#include "speech_signal.h"

using namespace bothy::audio;

static int g_failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                                 \
        }                                                                                 \
    } while (0)

namespace {

// Caller-owned storage with the queried size and alignment, plus an offset to produce misaligned pointers.
struct Storage {
    std::vector<uint8_t> raw;
    uint8_t* p;
    size_t size;
    explicit Storage(uint8_t fill = 0) {
        size = rs_handheld_voice_codec_size();
        const size_t align = rs_handheld_voice_codec_align();
        raw.assign(size + 2 * align, fill);
        const uintptr_t base = reinterpret_cast<uintptr_t>(raw.data());
        p = raw.data() + ((align - base % align) % align);
    }
};

std::vector<uint8_t> encodeAll(uint8_t* codec, const std::vector<int16_t>& pcm) {
    std::vector<uint8_t> bits(pcm.size() / kFrameSamples * kFrameBytes);
    for (size_t f = 0; f < pcm.size() / kFrameSamples; ++f)
        CHECK(rs_handheld_voice_codec_encode_frame(codec, &pcm[f * kFrameSamples], kFrameSamples, &bits[f * kFrameBytes],
                                                   kFrameBytes) == RS_HANDHELD_OK);
    return bits;
}

std::vector<int16_t> decodeAll(uint8_t* codec, const std::vector<uint8_t>& bits) {
    std::vector<int16_t> pcm(bits.size() / kFrameBytes * kFrameSamples);
    for (size_t f = 0; f < bits.size() / kFrameBytes; ++f)
        CHECK(rs_handheld_voice_codec_decode_frame(codec, &bits[f * kFrameBytes], kFrameBytes, &pcm[f * kFrameSamples],
                                                   kFrameSamples) == RS_HANDHELD_OK);
    return pcm;
}

std::vector<int16_t> speech(size_t frames, uint32_t seed) {
    std::vector<int16_t> pcm(frames * kFrameSamples);
    bothy_speech_signal(pcm.data(), pcm.size(), seed);
    return pcm;
}

double rms(const int16_t* x, size_t n) {
    double e = 0;
    for (size_t i = 0; i < n; ++i) e += double(x[i]) * x[i];
    return n ? std::sqrt(e / n) : 0;
}

template <typename T>
bool writeFile(const std::string& path, const std::vector<T>& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data.data(), sizeof(T), data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

template <typename T>
std::vector<T> readFile(const std::string& path) {
    std::vector<T> data;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return data;
    T v;
    while (std::fread(&v, sizeof v, 1, f) == 1) data.push_back(v);
    std::fclose(f);
    return data;
}

std::string quote(const std::string& s) {
    std::string q = "'";
    for (char c : s) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return q + "'";
}

// Upstream's decoder draws unvoiced phases from one process-wide generator (codec2_rand, sine.c:652-656), so decoded PCM
// depends on every earlier decode in the process (a fork would inherit it). To compare with a fresh c2dec run, decode in
// a fresh process: this program re-executed as `test_audio --decode <in.bit> <out.raw>`.
std::string g_self;

int decodeMain(const char* in, const char* out) {
    const auto bits = readFile<uint8_t>(in);
    Storage s;
    bool ok = rs_handheld_voice_codec_init(s.p, s.size, kMemoProfile) == RS_HANDHELD_OK;
    std::vector<int16_t> pcm(bits.size() / kFrameBytes * kFrameSamples);
    for (size_t f = 0; ok && f < bits.size() / kFrameBytes; ++f)
        ok = rs_handheld_voice_codec_decode_frame(s.p, &bits[f * kFrameBytes], kFrameBytes, &pcm[f * kFrameSamples],
                                                  kFrameSamples) == RS_HANDHELD_OK;
    return ok && writeFile(out, pcm) ? 0 : 1;
}

std::vector<int16_t> decodeFresh(const std::vector<uint8_t>& bits, const std::string& path) {
    const std::string in = path + ".bit";
    if (!writeFile(in, bits)) return {};
    const std::string cmd = quote(g_self) + " --decode " + quote(in) + " " + quote(path);
    if (std::system(cmd.c_str()) != 0) return {};
    return readFile<int16_t>(path);
}

// ---------------------------------------------------------------- 1. contract

void testContract() {
    const size_t size = rs_handheld_voice_codec_size();
    const size_t align = rs_handheld_voice_codec_align();
    CHECK(size > 0);
    CHECK(align >= alignof(float) && (align & (align - 1)) == 0);
    // VoiceWorker gets its storage from heap_caps_calloc (4-byte aligned on the ESP32-S3) and checks this alignment.
    CHECK(align <= alignof(void*));

    Storage s(0xA5);
    const std::vector<uint8_t> before = s.raw;
    CHECK(rs_handheld_voice_codec_init(nullptr, size, kMemoProfile) == RS_HANDHELD_ERR_INVALID_ARG);
    if (align > 1) CHECK(rs_handheld_voice_codec_init(s.p + 1, size, kMemoProfile) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_init(s.p, size - 1, kMemoProfile) == RS_HANDHELD_ERR_CAPACITY);
    for (uint32_t profile : {0x00u, 0x20u, 0x30u, 0x40u, 0x11u, 0x03u, 0xFFFFFFFFu})
        CHECK(rs_handheld_voice_codec_init(s.p, size, profile) == RS_HANDHELD_ERR_UNSUPPORTED);
    CHECK(s.raw == before);  // nothing written by any refused init

    // Not initialised (the 0xA5 pattern, then all zeroes as heap_caps_calloc gives): not ready, outputs untouched.
    int16_t pcm[kFrameSamples + 1];
    uint8_t bits[kFrameBytes + 1];
    for (size_t i = 0; i <= kFrameSamples; ++i) pcm[i] = int16_t(i * 37);
    std::memset(bits, 0x5A, sizeof bits);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, kFrameSamples, bits, kFrameBytes) == RS_HANDHELD_ERR_NOT_READY);
    CHECK(rs_handheld_voice_codec_decode_frame(s.p, bits, kFrameBytes, pcm, kFrameSamples) == RS_HANDHELD_ERR_NOT_READY);
    std::memset(s.p, 0, size);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, kFrameSamples, bits, kFrameBytes) == RS_HANDHELD_ERR_NOT_READY);
    CHECK(rs_handheld_voice_codec_decode_frame(s.p, bits, kFrameBytes, pcm, kFrameSamples) == RS_HANDHELD_ERR_NOT_READY);
    CHECK(bits[0] == 0x5A && pcm[1] == 37);

    CHECK(rs_handheld_voice_codec_init(s.p, size, kMemoProfile) == RS_HANDHELD_OK);
    // Bigger capacity than needed is fine.
    {
        std::vector<uint8_t> more(size + 4096 + align);
        uint8_t* q = more.data() + ((align - reinterpret_cast<uintptr_t>(more.data()) % align) % align);
        CHECK(rs_handheld_voice_codec_init(q, size + 4096, kMemoProfile) == RS_HANDHELD_OK);
        rs_handheld_voice_codec_clear(q);
    }

    // encode_frame: argument checks in the header's order, outputs untouched on every error.
    const std::vector<int16_t> input(pcm, pcm + kFrameSamples);
    std::memset(bits, 0x5A, sizeof bits);
    CHECK(rs_handheld_voice_codec_encode_frame(nullptr, pcm, kFrameSamples, bits, kFrameBytes) == RS_HANDHELD_ERR_INVALID_ARG);
    if (align > 1)
        CHECK(rs_handheld_voice_codec_encode_frame(s.p + 1, pcm, kFrameSamples, bits, kFrameBytes) ==
              RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, nullptr, kFrameSamples, bits, kFrameBytes) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, kFrameSamples, nullptr, kFrameBytes) == RS_HANDHELD_ERR_INVALID_ARG);
    for (size_t n : {size_t(0), size_t(160), kFrameSamples - 1, kFrameSamples + 1, size_t(3200)})
        CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, n, bits, kFrameBytes) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, kFrameSamples, bits, kFrameBytes - 1) == RS_HANDHELD_ERR_CAPACITY);
    for (uint8_t b : bits) CHECK(b == 0x5A);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, kFrameSamples, bits, kFrameBytes + 1) == RS_HANDHELD_OK);
    CHECK(bits[kFrameBytes] == 0x5A);  // exactly four bytes written
    CHECK(std::memcmp(pcm, input.data(), sizeof(int16_t) * kFrameSamples) == 0);  // input PCM never written

    // decode_frame: same.
    int16_t out[kFrameSamples + 1];
    for (auto& v : out) v = 123;
    CHECK(rs_handheld_voice_codec_decode_frame(nullptr, bits, kFrameBytes, out, kFrameSamples) == RS_HANDHELD_ERR_INVALID_ARG);
    if (align > 1)
        CHECK(rs_handheld_voice_codec_decode_frame(s.p + 1, bits, kFrameBytes, out, kFrameSamples) ==
              RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_decode_frame(s.p, nullptr, kFrameBytes, out, kFrameSamples) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_decode_frame(s.p, bits, kFrameBytes, nullptr, kFrameSamples) == RS_HANDHELD_ERR_INVALID_ARG);
    for (size_t n : {size_t(0), size_t(3), size_t(5), size_t(8), size_t(41)})
        CHECK(rs_handheld_voice_codec_decode_frame(s.p, bits, n, out, kFrameSamples) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_decode_frame(s.p, bits, kFrameBytes, out, kFrameSamples - 1) == RS_HANDHELD_ERR_CAPACITY);
    for (auto v : out) CHECK(v == 123);
    CHECK(rs_handheld_voice_codec_decode_frame(s.p, bits, kFrameBytes, out, kFrameSamples + 1) == RS_HANDHELD_OK);
    CHECK(out[kFrameSamples] == 123);  // exactly 320 samples written

    // Whole LXST packets are a live-call format: refused, outputs untouched.
    size_t len = 77, samples = 77;
    uint8_t packet[41];
    std::memset(packet, 0x11, sizeof packet);
    std::vector<int16_t> pcm3200(3200, 0);
    CHECK(rs_handheld_voice_codec_encode(s.p, pcm3200.data(), 3200, packet, sizeof packet, &len) == RS_HANDHELD_ERR_UNSUPPORTED);
    CHECK(rs_handheld_voice_codec_decode(s.p, packet, sizeof packet, pcm3200.data(), 3200, &samples) ==
          RS_HANDHELD_ERR_UNSUPPORTED);
    CHECK(rs_handheld_voice_codec_encode(s.p, nullptr, 3200, packet, sizeof packet, &len) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_codec_decode(s.p, packet, sizeof packet, pcm3200.data(), 3200, nullptr) ==
          RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(len == 77 && samples == 77 && packet[0] == 0x11 && pcm3200[0] == 0);

    // Re-init discards the predictors: the same input encodes to the same frames again.
    const auto clip = speech(25, 7);
    CHECK(rs_handheld_voice_codec_init(s.p, size, kMemoProfile) == RS_HANDHELD_OK);
    const auto first = encodeAll(s.p, clip);
    CHECK(rs_handheld_voice_codec_init(s.p, size, kMemoProfile) == RS_HANDHELD_OK);
    CHECK(encodeAll(s.p, clip) == first);

    // clear wipes the whole block; afterwards nothing works until init.
    rs_handheld_voice_codec_clear(s.p);
    bool zero = true;
    for (size_t i = 0; i < size; ++i) zero = zero && s.p[i] == 0;
    CHECK(zero);
    CHECK(rs_handheld_voice_codec_encode_frame(s.p, pcm, kFrameSamples, bits, kFrameBytes) == RS_HANDHELD_ERR_NOT_READY);
    rs_handheld_voice_codec_clear(nullptr);   // no-op
    if (align > 1) rs_handheld_voice_codec_clear(s.p + 1);  // misaligned: no-op (the block would overrun otherwise)

    // Optional rs_handheld_voice_profile (built with BOTHY_CODEC2_VOICE_PROFILE here, see CMakeLists.txt).
    rs_handheld_voice_profile_t info{};
    info.native_samples = 99;
    CHECK(rs_handheld_voice_profile(0x20, &info) == RS_HANDHELD_ERR_UNSUPPORTED && info.native_samples == 99);
    CHECK(rs_handheld_voice_profile(0x10, nullptr) == RS_HANDHELD_ERR_INVALID_ARG);
    CHECK(rs_handheld_voice_profile(0x10, &info) == RS_HANDHELD_OK);
    CHECK(info.native_samples == kFrameSamples && info.native_bytes == kFrameBytes && info.packet_frames == 0 &&
          info.packet_bytes == 0 && info.mode == 0);
}

// ---------------------------------------------------------------- 2. round trip

void testRoundTrip() {
    const size_t frames = 375;  // 15 s, the recorder limit (memo.rs RS_HANDHELD_MEMO_RECORD_BYTES = 1500)
    const auto input = speech(frames, 1);
    Storage enc, dec;
    CHECK(rs_handheld_voice_codec_init(enc.p, enc.size, kMemoProfile) == RS_HANDHELD_OK);
    CHECK(rs_handheld_voice_codec_init(dec.p, dec.size, kMemoProfile) == RS_HANDHELD_OK);
    const auto bits = encodeAll(enc.p, input);
    CHECK(bits.size() == 1500);
    const auto output = decodeAll(dec.p, bits);
    CHECK(output.size() == input.size());

    const double inRms = rms(input.data(), input.size()), outRms = rms(output.data(), output.size());
    std::printf("round trip: %zu frames, %zu bytes, input RMS %.0f, output RMS %.0f\n", frames, bits.size(), inRms, outRms);
    CHECK(outRms > 0.2 * inRms && outRms < 3.0 * inRms);

    // Energy envelope per 40 ms frame, in dB, correlated at the best lag of 0..2 frames (codec delay).
    std::vector<double> a(frames), b(frames);
    for (size_t f = 0; f < frames; ++f) {
        a[f] = 10 * std::log10(1 + rms(&input[f * kFrameSamples], kFrameSamples));
        b[f] = 10 * std::log10(1 + rms(&output[f * kFrameSamples], kFrameSamples));
    }
    double best = -1;
    int bestLag = 0;
    for (int lag = 0; lag <= 2; ++lag) {
        double ma = 0, mb = 0;
        const size_t n = frames - lag;
        for (size_t i = 0; i < n; ++i) ma += a[i], mb += b[i + lag];
        ma /= n, mb /= n;
        double sab = 0, saa = 0, sbb = 0;
        for (size_t i = 0; i < n; ++i) {
            sab += (a[i] - ma) * (b[i + lag] - mb);
            saa += (a[i] - ma) * (a[i] - ma);
            sbb += (b[i + lag] - mb) * (b[i + lag] - mb);
        }
        const double r = sab / std::sqrt(saa * sbb);
        if (r > best) best = r, bestLag = lag;
    }
    std::printf("round trip: envelope correlation %.3f at lag %d frame(s)\n", best, bestLag);
    CHECK(best > 0.85);

    // Silence in, (near) silence out.
    Storage q;
    CHECK(rs_handheld_voice_codec_init(q.p, q.size, kMemoProfile) == RS_HANDHELD_OK);
    const std::vector<int16_t> quiet(50 * kFrameSamples, 0);
    const auto quietOut = decodeAll(q.p, encodeAll(q.p, quiet));
    std::printf("round trip: silence decodes to RMS %.1f\n", rms(quietOut.data(), quietOut.size()));
    CHECK(rms(quietOut.data(), quietOut.size()) < 100);
}

// ---------------------------------------------------------------- 3. upstream

bool runTool(const std::string& tool, const std::string& in, const std::string& out) {
    const std::string cmd = quote(tool) + " 700C " + quote(in) + " " + quote(out) + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

void compareWithUpstream(const char* label, const std::vector<int16_t>& input, const std::string& c2enc,
                         const std::string& c2dec, const std::string& dir) {
    Storage enc;
    CHECK(rs_handheld_voice_codec_init(enc.p, enc.size, kMemoProfile) == RS_HANDHELD_OK);
    const auto ours = encodeAll(enc.p, input);
    const auto ourPcm = decodeFresh(ours, dir + "/ours-out.raw");
    CHECK(ourPcm.size() == input.size());

    // ".bit", not ".c2": c2enc writes a header into *.c2 files (c2enc.c:103-112).
    const std::string pcmIn = dir + "/upstream-in.raw", bitsRef = dir + "/upstream.bit", ourBits = dir + "/ours.bit",
                      pcmRef = dir + "/upstream-out.raw";
    CHECK(writeFile(pcmIn, input) && writeFile(ourBits, ours));
    CHECK(runTool(c2enc, pcmIn, bitsRef));
    const auto ref = readFile<uint8_t>(bitsRef);
    CHECK(runTool(c2dec, ourBits, pcmRef));  // upstream decodes OUR frames
    const auto refPcm = readFile<int16_t>(pcmRef);
    size_t firstDiff = ours.size();
    for (size_t i = 0; i < std::min(ours.size(), ref.size()); ++i)
        if (ours[i] != ref[i]) {
            firstDiff = i;
            break;
        }
    const bool bitsSame = ref == ours, pcmSame = refPcm == ourPcm;
    std::printf("upstream %-12s %4zu frames: c2enc frames %s (first diff byte %zd), c2dec(our frames) PCM %s, RMS %.0f\n",
                label, ours.size() / kFrameBytes, bitsSame ? "identical" : "DIFFER",
                bitsSame ? ssize_t(-1) : ssize_t(firstDiff), pcmSame ? "identical" : "DIFFERS",
                rms(refPcm.data(), refPcm.size()));
    CHECK(bitsSame);
    CHECK(pcmSame);
}

void testUpstream(const std::string& c2enc, const std::string& c2dec, const std::string& dir) {
    compareWithUpstream("speech", speech(375, 1), c2enc, c2dec, dir);
    compareWithUpstream("speech-2", speech(100, 0xC0DEC2), c2enc, c2dec, dir);
    std::vector<int16_t> x(100 * kFrameSamples);
    // Full-scale 1 kHz square-ish tone (clipped sine without libm: a triangle wave scaled past the rails).
    for (size_t i = 0; i < x.size(); ++i) {
        const int ph = int(i % 8);
        const int tri = ph < 4 ? ph * 2 - 4 : 12 - ph * 2;  // -4..4
        x[i] = int16_t(std::max(-32768, std::min(32767, tri * 16384)));
    }
    compareWithUpstream("tone-clip", x, c2enc, c2dec, dir);
    uint32_t r = 12345;
    for (auto& v : x) {
        r = r * 1664525u + 1013904223u;
        v = int16_t(r >> 16);
    }
    compareWithUpstream("noise-full", x, c2enc, c2dec, dir);
    for (auto& v : x) v = 3000;
    compareWithUpstream("dc", x, c2enc, c2dec, dir);
    for (auto& v : x) v = 0;
    compareWithUpstream("silence", x, c2enc, c2dec, dir);

    // Upstream frames into our decoder: arbitrary bit patterns (every 28-bit value class) decode without fault.
    std::vector<uint8_t> junk(400 * kFrameBytes);
    for (auto& v : junk) {
        r = r * 1664525u + 1013904223u;
        v = uint8_t(r >> 24);
    }
    const auto junkPcm = decodeFresh(junk, dir + "/junk-ours.raw");
    CHECK(junkPcm.size() == junk.size() / kFrameBytes * kFrameSamples);
    const std::string junkBits = dir + "/junk.bit", junkRef = dir + "/junk-ref.raw";
    CHECK(writeFile(junkBits, junk) && runTool(c2dec, junkBits, junkRef));
    CHECK(readFile<int16_t>(junkRef) == junkPcm);
}

// ---------------------------------------------------------------- 4. memory

void testMemory() {
    Storage s;
    CHECK(rs_handheld_voice_codec_init(s.p, s.size, kMemoProfile) == RS_HANDHELD_OK);
    const auto clip = speech(200, 3);
    const auto bits = encodeAll(s.p, clip);
    decodeAll(s.p, bits);  // one block can encode and decode (separate predictor states inside Codec2)
    Codec2ArenaStats stats{};
    CHECK(codec2ArenaStats(s.p, &stats));
    std::printf("memory: storage %zu bytes (align %zu), arena %zu: codec2_create %zu, peak with frame scratch %zu\n",
                rs_handheld_voice_codec_size(), rs_handheld_voice_codec_align(), stats.capacity, stats.persistent,
                stats.peak);
    CHECK(stats.persistent > 0 && stats.peak >= stats.persistent && stats.peak <= stats.capacity);
    CHECK(codec2StrayAllocations() == 0);
    // The decoder allocates nothing per frame (only the encoder's VQ search uses scratch).
    Storage d;
    CHECK(rs_handheld_voice_codec_init(d.p, d.size, kMemoProfile) == RS_HANDHELD_OK);
    decodeAll(d.p, bits);
    Codec2ArenaStats decodeStats{};
    CHECK(codec2ArenaStats(d.p, &decodeStats) && decodeStats.peak == decodeStats.persistent);

    // Two codecs on two threads at once give what each gives alone (the arena pointer is per thread).
    const auto a = speech(150, 11), b = speech(150, 12);
    Storage sa, sb;
    CHECK(rs_handheld_voice_codec_init(sa.p, sa.size, kMemoProfile) == RS_HANDHELD_OK);
    const auto aloneA = encodeAll(sa.p, a);
    CHECK(rs_handheld_voice_codec_init(sb.p, sb.size, kMemoProfile) == RS_HANDHELD_OK);
    const auto aloneB = encodeAll(sb.p, b);
    std::vector<uint8_t> ta, tb;
    for (int round = 0; round < 3; ++round) {
        std::thread t1([&] {
            CHECK(rs_handheld_voice_codec_init(sa.p, sa.size, kMemoProfile) == RS_HANDHELD_OK);
            ta = encodeAll(sa.p, a);
        });
        std::thread t2([&] {
            CHECK(rs_handheld_voice_codec_init(sb.p, sb.size, kMemoProfile) == RS_HANDHELD_OK);
            tb = encodeAll(sb.p, b);
        });
        t1.join();
        t2.join();
        CHECK(ta == aloneA && tb == aloneB);
    }
    CHECK(codec2StrayAllocations() == 0);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "--decode") == 0) return decodeMain(argv[2], argv[3]);
    g_self = argv[0];
    if (argc != 4) {
        std::fprintf(stderr, "usage: %s <c2enc> <c2dec> <work-dir>\n", argv[0]);
        return 2;
    }
    testContract();
    testRoundTrip();
    testUpstream(argv[1], argv[2], argv[3]);
    testMemory();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("all audio tests passed\n");
    return 0;
}
