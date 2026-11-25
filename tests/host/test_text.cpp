// Number validation (ATD injection), display sanitising, SHA-256.
#include <cstdio>
#include <random>
#include <string>

#include "ModemText.h"
#include "Text.h"  // src/ui/Text.h: the UI sanitiser the modem one must agree with
#include "check.h"

using namespace bothy::modem;

TEST(dial_number_whitelist) {
    std::string n;
    CHECK(validateDialNumber("+39 333 123-4567", n));
    CHECK_EQ(n, std::string("+393331234567"));
    CHECK(validateDialNumber("(06) 1234.567", n));
    CHECK_EQ(n, std::string("061234567"));
    CHECK(validateDialNumber("*#06#", n));
    CHECK(validateDialNumber("112", n));
    CHECK(validateDialNumber(std::string(32, '1'), n));
    CHECK(!validateDialNumber(std::string(33, '1'), n));
    CHECK(!validateDialNumber("", n));
    CHECK(!validateDialNumber("+", n));
    CHECK(!validateDialNumber("   ", n));
    CHECK(!validateDialNumber("39+333", n));   // '+' only first
    CHECK(!validateDialNumber("++39", n));
    CHECK(!validateDialNumber("333W1234", n)); // dial modifiers (§2.2.1) refused
    CHECK(!validateDialNumber("333p1", n));
    CHECK(!validateDialNumber("333I", n));     // CLIR modifier
    CHECK(!validateDialNumber("\xEF\xBC\x91", n));  // fullwidth digit one
}

TEST(dial_number_cannot_inject_commands) {
    std::string n = "unchanged";
    // A contact that tries to end ATD and start a second command, in every way we can think of.
    const char* bad[] = {
        "123;+CMGD=1,4", "123;", ";", "123\r", "123\rAT+CMGD=1,4\r", "123\n", "123\x1A", "123\x1B",
        "123\"", "123,", "123 ;", "123\t", "123'", "123\\r",
    };
    for (const char* b : bad) {
        CHECK(!validateDialNumber(b, n));
        CHECK_EQ(n, std::string("unchanged"));
    }
    CHECK(!validateDialNumber(std::string("12\0" "3", 4), n));  // embedded NUL
    CHECK_EQ(displayNumber("+39;333"), std::string(""));
    CHECK_EQ(displayNumber("+39333"), std::string("+39333"));
}

TEST(dtmf_digits) {
    for (char c : std::string("0123456789*#ABCD")) CHECK(validDtmf(c));
    for (char c : std::string("aE;\r\n ,\"")) CHECK(!validDtmf(c));
}

TEST(sanitize_for_display) {
    CHECK_EQ(sanitizeForDisplay("a\x01" "b\x7f" "c"), std::string("abc"));
    CHECK_EQ(sanitizeForDisplay("l1\r\nl2\rl3"), std::string("l1\nl2\nl3"));
    CHECK_EQ(sanitizeForDisplay("pay\xe2\x80\xae" "gnp.exe"), std::string("paygnp.exe"));  // U+202E RLO
    CHECK_EQ(sanitizeForDisplay("\xe2\x81\xa6x\xe2\x80\x8by\xef\xbb\xbf"), std::string("xy"));
    CHECK_EQ(sanitizeForDisplay("a\xff" "b"), std::string("a?b"));
    CHECK_EQ(sanitizeForDisplay("\xc2\x85x"), std::string("x"));  // C1 NEL
    CHECK_EQ(sanitizeForDisplay("citt\xc3\xa0"), std::string("citt\xc3\xa0"));
    CHECK_EQ(sanitizeForDisplay("\xe2\x82\xac\xe2\x82\xac", 4), std::string("\xe2\x82\xac"));  // cut on a boundary
}

TEST(sanitizer_agrees_with_ui_sanitizer) {
    std::mt19937 rng(12345);
    const char alphabet[] = "aZ09 \r\n\t\x01\x1b\x7f\xc2\x85\xe2\x80\xae\x8b\xef\xbb\xbf\xf0\x9f\x98\x80\xed\xa0\x80\xc0\xaf";
    for (int i = 0; i < 20000; ++i) {
        std::string s;
        const int len = static_cast<int>(rng() % 40);
        for (int k = 0; k < len; ++k) s += alphabet[rng() % (sizeof alphabet - 1)];
        const size_t cap = 1 + rng() % 64;
        const std::string a = sanitizeForDisplay(s, cap);
        const std::string b = bothy::text::sanitizeUntrusted(s, cap);
        if (a != b) {
            CHECK_EQ(a, b);
            break;
        }
    }
}

TEST(sha256_fips_vectors) {
    auto hex = [](const uint8_t* d) {
        std::string s;
        char b[3];
        for (int i = 0; i < 32; ++i) {
            std::snprintf(b, sizeof b, "%02x", d[i]);
            s += b;
        }
        return s;
    };
    uint8_t out[32];
    // FIPS 180-2 Appendix B.1 / B.2 and the empty string.
    sha256(reinterpret_cast<const uint8_t*>("abc"), 3, out);
    CHECK_EQ(hex(out), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    const char* two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha256(reinterpret_cast<const uint8_t*>(two), 56, out);
    CHECK_EQ(hex(out), std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    sha256(nullptr, 0, out);
    CHECK_EQ(hex(out), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    const std::string million(1000000, 'a');  // B.3
    sha256(reinterpret_cast<const uint8_t*>(million.data()), million.size(), out);
    CHECK_EQ(hex(out), std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

int main() { return bothy_test::runAll(); }
