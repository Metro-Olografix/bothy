// Text — string helpers shared by the UI and the backends. Standard C++ only, host-tested in sim/tests/test_text.cpp.
#pragma once

#include <cstdint>
#include <string>

namespace bothy::text {

// Clean text that came from outside (SMS, LXMF, bridged chats, announces) before it enters the Model
// (docs/13 §9 and §14: control and bidi characters stripped before display).
//  - invalid UTF-8 → '?'
//  - C0/C1 controls and DEL removed, except '\n'; "\r\n" and lone '\r' become '\n', '\t' becomes ' '
//  - bidi controls (U+061C, U+200E/F, U+202A–202E, U+2066–2069) and zero-width characters (U+200B–200D, U+2060,
//    U+FEFF) removed
//  - at most `max_bytes` bytes (cut on a character boundary)
std::string sanitizeUntrusted(const std::string& in, size_t max_bytes = 4096);

// Map text to what the built-in LVGL Montserrat fonts can draw (ASCII + LVGL symbols): accented Latin letters lose
// their accent, typographic quotes/dashes/ellipsis become ASCII, anything else becomes '?'.
// TODO(M2): generate Montserrat with Latin-1 + Latin Extended-A (lv_font_conv) so Italian text keeps its accents,
// then drop this fold for the covered ranges.
std::string foldForFont(const std::string& in);

// SMS length (3GPP TS 23.038 GSM 7-bit default alphabet + extension table, else UCS-2).
struct SmsLength {
    bool gsm7 = true;
    int units = 0;        // septets (GSM 7) or UTF-16 code units (UCS-2)
    int segments = 0;     // 0 for empty text
    int per_segment = 160;
    int left = 160;       // units left in the last segment
};
SmsLength smsLength(const std::string& utf8);

// "14:05" today, "Mon" this week, "12 Nov" otherwise. `now` 0 = unknown → always the date form.
std::string shortTime(int64_t t, int64_t now);
// "now", "5 min", "3 h", "2 d".
std::string ago(int64_t t, int64_t now);
// "4:07", "1:02:03".
std::string duration(uint32_t seconds);
// First `n` and last `n` hex digits: "a3f1…9c02" written as "a3f1..9c02" (font has no ellipsis).
std::string shortHash(const std::string& hex, size_t n = 4);

// A typed RRC room name as the core keeps it (protocol/src/rrc.rs rs_handheld_rrc_normalize: trimmed, lowercase, at most
// 64 bytes), without the leading '#' people write. "" if nothing is left or it is too long. Lowercases Latin, Greek and
// Cyrillic letters; other scripts with case (Armenian, Georgian...) are left as typed.
std::string roomName(const std::string& typed);

}  // namespace bothy::text
