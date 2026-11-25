// ModemGsm7 — GSM 7-bit default alphabet and extension table (3GPP TS 23.038 §6.2.1 and §6.2.1.1), septet packing
// (TS 23.038 §6.1.2.1) and the UTF-8 helpers the PDU codec needs. Pure functions, no allocation except std::string.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace bothy::modem::gsm7 {

constexpr uint8_t kEscape = 0x1B;

// Unicode code point of a default-alphabet septet (0..127). 0x1B (escape) returns -1.
int32_t defaultToUnicode(uint8_t septet);
// Unicode code point of an extension-table septet (after 0x1B), or -1 if the table does not define it.
int32_t extensionToUnicode(uint8_t septet);
// Encode one code point: returns 1 (out[0]), 2 (escape + out[1]) or 0 if not representable.
int fromUnicode(int32_t cp, uint8_t out[2]);

// Read `count` septets starting `bit_offset` bits into `data[0..len)`. Returns false (and reads nothing past the end)
// if the septets do not fit.
bool unpack(const uint8_t* data, size_t len, size_t bit_offset, size_t count, uint8_t* out);
// Write `count` septets starting `bit_offset` bits into out[0..cap) (bits in the way are OR-ed, so `out` must start
// zeroed). Returns false if they do not fit.
bool pack(const uint8_t* septets, size_t count, size_t bit_offset, uint8_t* out, size_t cap);

// Decode septets to UTF-8, handling the escape (TS 23.038 §6.2.1.1: an undefined extension code shows the default
// character of the same code; a trailing escape is dropped). Returns the number of replacement substitutions.
size_t decode(const uint8_t* septets, size_t count, std::string& out);

}  // namespace bothy::modem::gsm7

namespace bothy::modem::ucs2 {

// UCS2/UTF-16BE to UTF-8: a surrogate pair becomes one code point; a lone surrogate, U+0000 and a dangling odd
// byte become U+FFFD (or are dropped, for the odd byte). Returns the number of replacements.
size_t decode(const uint8_t* p, size_t len, std::string& out);

}  // namespace bothy::modem::ucs2

namespace bothy::modem::utf8 {

// Decode one code point at s[i] and advance i. Invalid input (bad lead, truncated, overlong, surrogate, > U+10FFFF)
// returns false and advances i by one byte.
bool next(std::string_view s, size_t& i, int32_t& cp);
void append(std::string& out, int32_t cp);

}  // namespace bothy::modem::utf8
