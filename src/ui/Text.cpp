#include "Text.h"

#include <cstdio>
#include <ctime>

namespace bothy::text {

namespace {

// Decode one UTF-8 sequence at s[i]. Returns the code point and advances i; returns -1 (and advances by one byte)
// for invalid input: bad lead byte, truncated sequence, overlong form, surrogate, or > U+10FFFF.
int32_t next(const std::string& s, size_t& i) {
    const auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = b(i);
    if (c < 0x80) {
        ++i;
        return c;
    }
    int len = 0;
    int32_t cp = 0;
    if ((c & 0xE0) == 0xC0) len = 2, cp = c & 0x1F;
    else if ((c & 0xF0) == 0xE0) len = 3, cp = c & 0x0F;
    else if ((c & 0xF8) == 0xF0) len = 4, cp = c & 0x07;
    else {
        ++i;
        return -1;
    }
    if (i + len > s.size()) {
        ++i;
        return -1;
    }
    for (int k = 1; k < len; ++k) {
        if ((b(i + k) & 0xC0) != 0x80) {
            ++i;
            return -1;
        }
        cp = (cp << 6) | (b(i + k) & 0x3F);
    }
    static const int32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kMin[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        ++i;
        return -1;
    }
    i += len;
    return cp;
}

void put(std::string& out, int32_t cp) {
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

bool isBidiOrInvisible(int32_t cp) {
    return cp == 0x061C || cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069) || (cp >= 0x200B && cp <= 0x200D) || cp == 0x2060 || cp == 0xFEFF;
}

// GSM 03.38 default alphabet: the non-ASCII members of the basic table.
bool gsmBasicNonAscii(int32_t cp) {
    switch (cp) {
        case 0xA3: case 0xA5: case 0xE8: case 0xE9: case 0xF9: case 0xEC: case 0xF2: case 0xC7: case 0xD8:
        case 0xF8: case 0xC5: case 0xE5: case 0x394: case 0x3A6: case 0x393: case 0x39B: case 0x3A9: case 0x3A0:
        case 0x3A8: case 0x3A3: case 0x398: case 0x39E: case 0xC6: case 0xE6: case 0xDF: case 0xC9: case 0xA4:
        case 0xA1: case 0xC4: case 0xD6: case 0xD1: case 0xDC: case 0xA7: case 0xBF: case 0xE4: case 0xF6:
        case 0xF1: case 0xFC: case 0xE0:
            return true;
        default:
            return false;
    }
}

// Septets for one code point in GSM 7-bit (1 basic, 2 extension table), 0 if not representable.
int gsmSeptets(int32_t cp) {
    switch (cp) {
        case '^': case '{': case '}': case '\\': case '[': case '~': case ']': case '|': case 0x20AC: case 0x0C:
            return 2;
        case '`':
            return 0;
        default:
            break;
    }
    if (cp == '\n' || cp == '\r' || (cp >= 0x20 && cp < 0x7F)) return 1;
    return gsmBasicNonAscii(cp) ? 1 : 0;
}

const char* foldLatin1(int32_t cp) {
    static const char* const k[64] = {
        "A", "A", "A", "A", "A", "A", "AE", "C", "E", "E", "E", "E", "I", "I", "I", "I",   // C0–CF
        "D", "N", "O", "O", "O", "O", "O", "x", "O", "U", "U", "U", "U", "Y", "Th", "ss",   // D0–DF
        "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",   // E0–EF
        "d", "n", "o", "o", "o", "o", "o", "/", "o", "u", "u", "u", "u", "y", "th", "y",   // F0–FF
    };
    return (cp >= 0xC0 && cp <= 0xFF) ? k[cp - 0xC0] : nullptr;
}

}  // namespace

std::string sanitizeUntrusted(const std::string& in, size_t max_bytes) {
    std::string out;
    out.reserve(in.size() < max_bytes ? in.size() : max_bytes);
    size_t i = 0;
    while (i < in.size()) {
        int32_t cp = next(in, i);
        if (cp < 0) cp = '?';
        if (cp == '\r') {
            if (i < in.size() && in[i] == '\n') continue;  // CRLF → the LF below
            cp = '\n';
        }
        if (cp == '\t') cp = ' ';
        if ((cp < 0x20 && cp != '\n') || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) continue;
        if (isBidiOrInvisible(cp)) continue;
        std::string enc;
        put(enc, cp);
        if (out.size() + enc.size() > max_bytes) break;
        out += enc;
    }
    return out;
}

std::string foldForFont(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        const int32_t cp = next(in, i);
        if (cp >= 0x20 && cp < 0x7F) out += char(cp);
        else if (cp == '\n') out += '\n';
        else if (cp >= 0xF000 && cp <= 0xF8FF) put(out, cp);  // LVGL symbols (FontAwesome private use area)
        else if (const char* f = foldLatin1(cp)) out += f;
        else {
            switch (cp) {
                case 0xA0: out += ' '; break;
                case 0xAB: case 0xBB: case 0x201C: case 0x201D: case 0x201E: out += '"'; break;
                case 0x2018: case 0x2019: case 0x201A: out += '\''; break;
                case 0x2013: case 0x2014: out += '-'; break;
                case 0x2026: out += "..."; break;
                case 0x2022: out += '*'; break;
                case 0xB7: out += '-'; break;  // middle dot, used as a separator in UI strings
                case 0x20AC: out += "EUR"; break;
                case 0xA3: out += "GBP"; break;
                case 0xB0: out += 'o'; break;
                default: out += '?'; break;
            }
        }
    }
    return out;
}

SmsLength smsLength(const std::string& utf8) {
    SmsLength r;
    int septets = 0, utf16 = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        int32_t cp = next(utf8, i);
        if (cp < 0) cp = 0xFFFD;
        const int s = gsmSeptets(cp);
        if (s == 0) r.gsm7 = false;
        septets += s;
        utf16 += cp > 0xFFFF ? 2 : 1;
    }
    // Simplification: a real encoder never splits an extension escape or a surrogate pair across segments, which
    // can cost one extra unit per segment boundary. Good enough for a counter shown while typing.
    const int single = r.gsm7 ? 160 : 70;
    const int multi = r.gsm7 ? 153 : 67;
    r.units = r.gsm7 ? septets : utf16;
    if (r.units == 0) {
        r.segments = 0;
        r.per_segment = single;
        r.left = single;
    } else if (r.units <= single) {
        r.segments = 1;
        r.per_segment = single;
        r.left = single - r.units;
    } else {
        r.segments = (r.units + multi - 1) / multi;
        r.per_segment = multi;
        r.left = r.segments * multi - r.units;
    }
    return r;
}

std::string shortTime(int64_t t, int64_t now) {
    if (t <= 0) return "--";
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char buf[16];
    if (now > 0) {
        const std::time_t nn = static_cast<std::time_t>(now);
        std::tm tn{};
        localtime_r(&nn, &tn);
        if (tm.tm_year == tn.tm_year && tm.tm_yday == tn.tm_yday) {
            std::strftime(buf, sizeof buf, "%H:%M", &tm);
            return buf;
        }
        if (now - t < 6 * 86400 && now >= t) {
            std::strftime(buf, sizeof buf, "%a", &tm);
            return buf;
        }
    }
    std::strftime(buf, sizeof buf, "%d %b", &tm);
    return buf;
}

std::string ago(int64_t t, int64_t now) {
    if (t <= 0 || now <= 0) return "--";
    const int64_t d = now - t;
    char buf[16];
    if (d < 60) return "now";
    if (d < 3600) std::snprintf(buf, sizeof buf, "%d min", int(d / 60));
    else if (d < 86400) std::snprintf(buf, sizeof buf, "%d h", int(d / 3600));
    else std::snprintf(buf, sizeof buf, "%d d", int(d / 86400));
    return buf;
}

std::string duration(uint32_t s) {
    char buf[16];
    if (s >= 3600) std::snprintf(buf, sizeof buf, "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
    else std::snprintf(buf, sizeof buf, "%u:%02u", s / 60, s % 60);
    return buf;
}

std::string shortHash(const std::string& hex, size_t n) {
    if (hex.size() <= 2 * n + 2) return hex;
    return hex.substr(0, n) + ".." + hex.substr(hex.size() - n);
}

std::string roomName(const std::string& typed) {
    auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
    size_t a = 0, b = typed.size();
    while (a < b && (space(typed[a]) || typed[a] == '#')) ++a;
    while (b > a && space(typed[b - 1])) --b;
    std::string out;
    for (size_t i = a; i < b; ++i) {
        const uint8_t c = uint8_t(typed[i]);
        if (c < 0x80) {
            out += (c >= 'A' && c <= 'Z') ? char(c + 32) : char(c);
            continue;
        }
        if ((c & 0xE0) != 0xC0 || i + 1 >= b) {  // three and four byte sequences: no case handled
            out += char(c);
            continue;
        }
        uint32_t u = uint32_t(c & 0x1F) << 6 | (uint8_t(typed[++i]) & 0x3F);
        if (u >= 0xC0 && u <= 0xDE && u != 0xD7) u += 32;                                       // Latin-1
        else if (u >= 0x100 && u <= 0x137 && u != 0x130) u |= 1;                                // Latin Extended-A
        else if ((u >= 0x139 && u <= 0x148) || (u >= 0x179 && u <= 0x17E)) u += u & 1;
        else if (u >= 0x14A && u <= 0x177) u |= 1;
        else if (u == 0x178) u = 0xFF;
        else if (u >= 0x391 && u <= 0x3A9 && u != 0x3A2) u += 32;                               // Greek
        else if (u >= 0x410 && u <= 0x42F) u += 32;                                             // Cyrillic
        else if (u >= 0x400 && u <= 0x40F) u += 80;
        out += char(0xC0 | (u >> 6));
        out += char(0x80 | (u & 0x3F));
    }
    return out.size() <= 64 ? out : std::string();
}

}  // namespace bothy::text
