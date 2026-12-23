// Host tests for bothy::text (src/ui/Text.*). Plain asserts, no framework: `ctest` or run the binary.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "Text.h"

using namespace bothy::text;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

static void sanitizeStripsControls() {
    CHECK(sanitizeUntrusted("a\x01" "b\x7f" "c") == "abc");
    CHECK(sanitizeUntrusted("line1\r\nline2\rline3") == "line1\nline2\nline3");
    CHECK(sanitizeUntrusted("tab\there") == "tab here");
    CHECK(sanitizeUntrusted("\xc2\x85x") == "x");  // U+0085 (C1 NEL)
    CHECK(sanitizeUntrusted("\x1b[31mred") == "[31mred");  // ESC removed, so no terminal escape survives
}

static void sanitizeStripsBidiAndInvisible() {
    // U+202E RIGHT-TO-LEFT OVERRIDE, U+2066 LRI, U+200B ZWSP, U+FEFF BOM
    CHECK(sanitizeUntrusted("pay\xe2\x80\xae" "gnp.exe") == "paygnp.exe");
    CHECK(sanitizeUntrusted("\xe2\x81\xa6x\xe2\x80\x8by\xef\xbb\xbf") == "xy");
}

static void sanitizeHandlesBadUtf8() {
    CHECK(sanitizeUntrusted("a\xff" "b") == "a?b");
    CHECK(sanitizeUntrusted("\xc0\xaf") == "??");           // overlong '/'
    CHECK(sanitizeUntrusted("\xed\xa0\x80") == "???");      // surrogate
    CHECK(sanitizeUntrusted("\xe2\x82") == "??");           // truncated
    CHECK(sanitizeUntrusted("citt\xc3\xa0") == "citt\xc3\xa0");  // valid accents are kept
}

static void sanitizeLimitsLength() {
    CHECK(sanitizeUntrusted(std::string(10000, 'x'), 100).size() == 100);
    // Never cuts a multi-byte character in half.
    CHECK(sanitizeUntrusted("ab\xc3\xa0", 3) == "ab");
}

static void foldKeepsTextReadable() {
    CHECK(foldForFont("citt\xc3\xa0 perch\xc3\xa9") == "citta perche");
    CHECK(foldForFont("\xe2\x80\x9cquote\xe2\x80\x9d \xe2\x80\x94 wait\xe2\x80\xa6") == "\"quote\" - wait...");
    CHECK(foldForFont("5\xe2\x82\xac") == "5EUR");
    CHECK(foldForFont("\xf0\x9f\x98\x80!") == "?!");  // emoji: no glyph
    CHECK(foldForFont("\xef\x80\x8c") == "\xef\x80\x8c");  // LVGL symbol (U+F00C) passes through
}

static void smsLengthGsm7() {
    auto l = smsLength("");
    CHECK(l.segments == 0 && l.left == 160);
    l = smsLength(std::string(160, 'a'));
    CHECK(l.gsm7 && l.segments == 1 && l.left == 0);
    l = smsLength(std::string(161, 'a'));
    CHECK(l.segments == 2 && l.per_segment == 153 && l.left == 2 * 153 - 161);
    l = smsLength("{}");  // extension table: two septets each
    CHECK(l.gsm7 && l.units == 4);
    l = smsLength("perch\xc3\xa9 citt\xc3\xa0 \xe2\x82\xac");  // é and à are basic, € is extension
    CHECK(l.gsm7 && l.units == 6 + 1 + 5 + 1 + 2);
}

static void smsLengthUcs2() {
    auto l = smsLength("\xc3\xa2");  // â is not in GSM 7
    CHECK(!l.gsm7 && l.units == 1 && l.per_segment == 70);
    l = smsLength("`");  // backtick has no GSM 7 code
    CHECK(!l.gsm7);
    l = smsLength("\xf0\x9f\x98\x80");  // emoji = surrogate pair
    CHECK(!l.gsm7 && l.units == 2);
    std::string s;
    for (int i = 0; i < 71; ++i) s += "\xc3\xa2";
    l = smsLength(s);
    CHECK(l.segments == 2 && l.per_segment == 67);
}

static void formatting() {
    CHECK(duration(0) == "0:00");
    CHECK(duration(252) == "4:12");
    CHECK(duration(3723) == "1:02:03");
    CHECK(ago(1000, 1030) == "now");
    CHECK(ago(1000, 1000 + 300) == "5 min");
    CHECK(ago(1000, 1000 + 7200) == "2 h");
    CHECK(ago(0, 1000) == "--");
    CHECK(shortHash("0123456789abcdef0123456789abcdef") == "0123..cdef");
    CHECK(shortHash("abcd") == "abcd");
}

static void roomNames() {
    CHECK(roomName("HUT") == "hut");
    CHECK(roomName("  #Hut Talk \n") == "hut talk");
    CHECK(roomName("CITT\xC3\x80") == "citt\xC3\xA0");              // À
    CHECK(roomName("\xD0\x9C\xD0\x98\xD0\xA0") == "\xD0\xBC\xD0\xB8\xD1\x80");  // МИР
    CHECK(roomName("\xC5\xBD\xC5\x81") == "\xC5\xBE\xC5\x82");  // ŽŁ
    CHECK(roomName(" # ").empty());
    CHECK(roomName(std::string(64, 'A')) == std::string(64, 'a'));
    CHECK(roomName(std::string(65, 'A')).empty());
    CHECK(roomName("a\xC3").size() <= 2);  // cut sequence: no read past the end
}

int main() {
    sanitizeStripsControls();
    sanitizeStripsBidiAndInvisible();
    sanitizeHandlesBadUtf8();
    sanitizeLimitsLength();
    foldKeepsTextReadable();
    smsLengthGsm7();
    smsLengthUcs2();
    formatting();
    roomNames();
    std::printf("text: all tests passed\n");
    return 0;
}
