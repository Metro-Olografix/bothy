// Tiny header-only test harness for the host tests (no framework, no downloads).
//   TEST(name) { CHECK(cond); CHECK_EQ(a, b); }
//   int main() { return bothy_test::runAll(); }
// A failed CHECK reports file:line and the expression, marks the test failed and goes on with the next CHECK.
#pragma once

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace bothy_test {

struct Case {
    const char* name;
    void (*fn)();
};

inline std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}
inline int& failures() {
    static int f = 0;
    return f;
}
inline int& checks() {
    static int c = 0;
    return c;
}

struct Registrar {
    Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); }
};

template <typename T>
std::string show(const T& v) {
    std::ostringstream o;
    o << v;
    return o.str();
}
inline std::string show(const std::string& v) {
    std::string o = "\"";
    for (unsigned char c : v) {
        if (c >= 0x20 && c < 0x7F) o += static_cast<char>(c);
        else {
            char b[8];
            std::snprintf(b, sizeof b, "\\x%02X", c);
            o += b;
        }
    }
    return o + "\"";
}
inline std::string show(const char* v) { return show(std::string(v)); }
inline std::string show(bool v) { return v ? "true" : "false"; }
inline std::string show(unsigned char v) { return std::to_string(static_cast<int>(v)); }
inline std::string show(signed char v) { return std::to_string(static_cast<int>(v)); }

inline void fail(const char* file, int line, const std::string& what) {
    ++failures();
    std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, what.c_str());
}

inline int runAll() {
    int failed_tests = 0;
    for (const Case& c : registry()) {
        const int before = failures();
        c.fn();
        if (failures() != before) {
            ++failed_tests;
            std::fprintf(stderr, "FAIL %s\n", c.name);
        }
    }
    std::printf("%zu tests, %d checks, %d failed tests\n", registry().size(), checks(), failed_tests);
    return failed_tests == 0 ? 0 : 1;
}

}  // namespace bothy_test

#define TEST(name)                                                         \
    static void name();                                                    \
    static const bothy_test::Registrar name##_registrar(#name, &name);     \
    static void name()

#define CHECK(cond)                                                        \
    do {                                                                   \
        ++bothy_test::checks();                                            \
        if (!(cond)) bothy_test::fail(__FILE__, __LINE__, #cond);          \
    } while (0)

#define CHECK_EQ(a, b)                                                                                    \
    do {                                                                                                  \
        ++bothy_test::checks();                                                                           \
        const auto va_ = (a); /* copies: (a) may reference a temporary */                               \
        const auto vb_ = (b);                                                                             \
        if (!(va_ == vb_))                                                                                \
            bothy_test::fail(__FILE__, __LINE__,                                                          \
                             std::string(#a " == " #b "  (") + bothy_test::show(va_) + " vs " +           \
                                 bothy_test::show(vb_) + ")");                                            \
    } while (0)
