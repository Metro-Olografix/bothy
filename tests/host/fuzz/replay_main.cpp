// Stand-alone driver for the fuzz targets when libFuzzer is not used (any compiler, ASan/UBSan build):
//   <target> [files or directories...] [--random N] [--seed S]
// Runs every given file (a seed corpus or crash reproducers), then N pseudo-random inputs from a fixed seed, so
// ctest exercises the fuzz entry points on every build. Real coverage-guided fuzzing: build with -DBOTHY_FUZZ=ON
// and clang (libFuzzer), see tests/host/CMakeLists.txt.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

namespace {

void runFile(const std::filesystem::path& p, int& count) {
    std::ifstream f(p, std::ios::binary);
    const std::vector<char> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    LLVMFuzzerTestOneInput(reinterpret_cast<const uint8_t*>(buf.data()), buf.size());
    ++count;
}

}  // namespace

int main(int argc, char** argv) {
    long random_runs = 0;
    uint64_t seed = 0x9E3779B97F4A7C15ULL;
    int files = 0;
    for (int a = 1; a < argc; ++a) {
        if (std::strcmp(argv[a], "--random") == 0 && a + 1 < argc) {
            random_runs = std::strtol(argv[++a], nullptr, 10);
        } else if (std::strcmp(argv[a], "--seed") == 0 && a + 1 < argc) {
            seed = std::strtoull(argv[++a], nullptr, 10);
        } else {
            const std::filesystem::path p(argv[a]);
            if (std::filesystem::is_directory(p)) {
                for (const auto& e : std::filesystem::directory_iterator(p))
                    if (e.is_regular_file()) runFile(e.path(), files);
            } else {
                runFile(p, files);
            }
        }
    }
    uint64_t x = seed;
    auto next = [&]() {  // xorshift64*
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        return x * 0x2545F4914F6CDD1DULL;
    };
    std::vector<uint8_t> buf;
    const char* dump = std::getenv("BOTHY_REPLAY_DUMP");
    for (long i = 0; i < random_runs; ++i) {
        const size_t len = next() % 600;
        buf.resize(len);
        // Mix of fully random bytes and hex-ish / AT-ish text, so the decoders get past their first checks.
        const unsigned style = next() % 3;
        for (size_t k = 0; k < len; ++k) {
            const uint64_t v = next();
            if (style == 0) buf[k] = static_cast<uint8_t>(v);
            else if (style == 1) buf[k] = static_cast<uint8_t>("0123456789ABCDEF"[v % 16]);
            else buf[k] = static_cast<uint8_t>("+CMTI: \"SM\",0123456789,\r\nOK RING>\x1a"[v % 34]);
        }
        if (!buf.empty() && style == 1) buf[0] = 0;  // fuzz_pdu: hex mode
        if (dump) {  // BOTHY_REPLAY_DUMP=<file>: keep the input being run, to reproduce a crash
            std::ofstream o(dump, std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        }
        LLVMFuzzerTestOneInput(buf.data(), buf.size());
    }
    std::printf("replayed %d files, %ld random inputs\n", files, random_runs);
    return 0;
}
