#include "ModemGsm7.h"

namespace bothy::modem::gsm7 {

namespace {

// 3GPP TS 23.038 §6.2.1, GSM 7 bit default alphabet. Index = septet value. 0x1B is the escape to the extension
// table (-1 here). 0x09 is "Ç" (capital C cedilla) as the table states.
const int32_t kDefault[128] = {
    0x0040, 0x00A3, 0x0024, 0x00A5, 0x00E8, 0x00E9, 0x00F9, 0x00EC,  // @ £ $ ¥ è é ù ì
    0x00F2, 0x00C7, 0x000A, 0x00D8, 0x00F8, 0x000D, 0x00C5, 0x00E5,  // ò Ç LF Ø ø CR Å å
    0x0394, 0x005F, 0x03A6, 0x0393, 0x039B, 0x03A9, 0x03A0, 0x03A8,  // Δ _ Φ Γ Λ Ω Π Ψ
    0x03A3, 0x0398, 0x039E, -1,     0x00C6, 0x00E6, 0x00DF, 0x00C9,  // Σ Θ Ξ ESC Æ æ ß É
    0x0020, 0x0021, 0x0022, 0x0023, 0x00A4, 0x0025, 0x0026, 0x0027,  // SP ! " # ¤ % & '
    0x0028, 0x0029, 0x002A, 0x002B, 0x002C, 0x002D, 0x002E, 0x002F,  // ( ) * + , - . /
    0x0030, 0x0031, 0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037,  // 0-7
    0x0038, 0x0039, 0x003A, 0x003B, 0x003C, 0x003D, 0x003E, 0x003F,  // 8 9 : ; < = > ?
    0x00A1, 0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047,  // ¡ A-G
    0x0048, 0x0049, 0x004A, 0x004B, 0x004C, 0x004D, 0x004E, 0x004F,  // H-O
    0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057,  // P-W
    0x0058, 0x0059, 0x005A, 0x00C4, 0x00D6, 0x00D1, 0x00DC, 0x00A7,  // X Y Z Ä Ö Ñ Ü §
    0x00BF, 0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067,  // ¿ a-g
    0x0068, 0x0069, 0x006A, 0x006B, 0x006C, 0x006D, 0x006E, 0x006F,  // h-o
    0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077,  // p-w
    0x0078, 0x0079, 0x007A, 0x00E4, 0x00F6, 0x00F1, 0x00FC, 0x00E0,  // x y z ä ö ñ ü à
};

// 3GPP TS 23.038 §6.2.1.1, GSM 7 bit default alphabet extension table.
struct Ext {
    uint8_t septet;
    int32_t cp;
};
const Ext kExtension[] = {
    {0x0A, 0x000C},  // form feed (page break)
    {0x14, 0x005E},  // ^
    {0x28, 0x007B},  // {
    {0x29, 0x007D},  // }
    {0x2F, 0x005C},  // backslash
    {0x3C, 0x005B},  // [
    {0x3D, 0x007E},  // ~
    {0x3E, 0x005D},  // ]
    {0x40, 0x007C},  // |
    {0x65, 0x20AC},  // €
};

}  // namespace

int32_t defaultToUnicode(uint8_t septet) { return septet < 128 ? kDefault[septet] : -1; }

int32_t extensionToUnicode(uint8_t septet) {
    for (const Ext& e : kExtension)
        if (e.septet == septet) return e.cp;
    return -1;
}

int fromUnicode(int32_t cp, uint8_t out[2]) {
    if (cp < 0) return 0;
    for (uint8_t s = 0; s < 128; ++s) {
        if (kDefault[s] == cp) {
            out[0] = s;
            return 1;
        }
    }
    for (const Ext& e : kExtension) {
        if (e.cp == cp) {
            out[0] = kEscape;
            out[1] = e.septet;
            return 2;
        }
    }
    return 0;
}

bool unpack(const uint8_t* data, size_t len, size_t bit_offset, size_t count, uint8_t* out) {
    if (count == 0) return true;
    const size_t last_bit = bit_offset + count * 7;  // one past the last bit
    if ((last_bit + 7) / 8 > len) return false;
    for (size_t k = 0; k < count; ++k) {
        const size_t bit = bit_offset + k * 7;
        const size_t byte = bit / 8;
        const unsigned shift = bit % 8;
        unsigned v = data[byte] >> shift;
        if (shift > 1) v |= static_cast<unsigned>(data[byte + 1]) << (8 - shift);  // byte+1 < len: checked above
        out[k] = static_cast<uint8_t>(v & 0x7F);
    }
    return true;
}

bool pack(const uint8_t* septets, size_t count, size_t bit_offset, uint8_t* out, size_t cap) {
    const size_t last_bit = bit_offset + count * 7;
    if ((last_bit + 7) / 8 > cap) return false;
    for (size_t k = 0; k < count; ++k) {
        const size_t bit = bit_offset + k * 7;
        const size_t byte = bit / 8;
        const unsigned shift = bit % 8;
        const unsigned s = septets[k] & 0x7F;
        out[byte] = static_cast<uint8_t>(out[byte] | (s << shift));
        if (shift > 1) out[byte + 1] = static_cast<uint8_t>(out[byte + 1] | (s >> (8 - shift)));
    }
    return true;
}

size_t decode(const uint8_t* septets, size_t count, std::string& out) {
    size_t replaced = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t s = septets[i] & 0x7F;
        if (s != kEscape) {
            utf8::append(out, kDefault[s]);
            continue;
        }
        if (i + 1 == count) break;  // trailing escape: nothing to show
        const uint8_t e = septets[++i] & 0x7F;
        int32_t cp = extensionToUnicode(e);
        if (cp < 0) {
            // §6.2.1.1: show the default-alphabet character instead. Escape-escape is reserved: show a space.
            cp = e == kEscape ? 0x20 : kDefault[e];
            ++replaced;
        }
        utf8::append(out, cp);
    }
    return replaced;
}

}  // namespace bothy::modem::gsm7

namespace bothy::modem::ucs2 {

size_t decode(const uint8_t* p, size_t len, std::string& out) {
    size_t replaced = 0;
    if (len & 1) {
        ++replaced;  // odd byte count: drop the dangling byte
        --len;
    }
    for (size_t i = 0; i < len; i += 2) {
        const uint32_t u = (static_cast<uint32_t>(p[i]) << 8) | p[i + 1];
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 3 < len) {
                const uint32_t lo = (static_cast<uint32_t>(p[i + 2]) << 8) | p[i + 3];
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    utf8::append(out, static_cast<int32_t>(0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00)));
                    i += 2;
                    continue;
                }
            }
            utf8::append(out, 0xFFFD);  // lone high surrogate (CVE-2024-7539 class)
            ++replaced;
        } else if ((u >= 0xDC00 && u <= 0xDFFF) || u == 0) {
            utf8::append(out, 0xFFFD);  // lone low surrogate, or NUL
            ++replaced;
        } else {
            utf8::append(out, static_cast<int32_t>(u));
        }
    }
    return replaced;
}

}  // namespace bothy::modem::ucs2

namespace bothy::modem::utf8 {

bool next(std::string_view s, size_t& i, int32_t& cp) {
    const auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = b(i);
    if (c < 0x80) {
        ++i;
        cp = c;
        return true;
    }
    int len;
    int32_t v;
    if ((c & 0xE0) == 0xC0) len = 2, v = c & 0x1F;
    else if ((c & 0xF0) == 0xE0) len = 3, v = c & 0x0F;
    else if ((c & 0xF8) == 0xF0) len = 4, v = c & 0x07;
    else {
        ++i;
        return false;
    }
    if (i + len > s.size()) {
        ++i;
        return false;
    }
    for (int k = 1; k < len; ++k) {
        if ((b(i + k) & 0xC0) != 0x80) {
            ++i;
            return false;
        }
        v = (v << 6) | (b(i + k) & 0x3F);
    }
    static const int32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (v < kMin[len] || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
        ++i;
        return false;
    }
    i += len;
    cp = v;
    return true;
}

void append(std::string& out, int32_t cp) {
    if (cp < 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

}  // namespace bothy::modem::utf8
