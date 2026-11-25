// ModemText — input validation and output sanitising for the telephony core (docs/13 §9).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace bothy::modem {

constexpr size_t kMaxDialLength = 32;  // docs/13 §9: "cap at about 32 characters"

// Validate a number before it is put into ATD<number>; or AT+CMGS. Whitelist [0-9+*#] (docs/13 §9), '+' only as
// the first character, 1..32 characters after removing the visual separators ' ', '-', '.', '(' and ')' that people
// type in contacts. Anything else (';', CR, LF, quotes, letters, "P"/"W" dial modifiers, NUL, non-ASCII) rejects the
// whole number: a stored contact can never inject a second AT command. `out` receives the cleaned number.
bool validateDialNumber(std::string_view in, std::string& out);

// A DTMF digit for AT+VTS (manual V1.09 §7.2.14: 0-9, *, #, A, B, C, D).
bool validDtmf(char c);

// Number received from the network (+CLIP, +CLCC, SMS originator) reduced to what may be shown and dialled back:
// returns "" unless it passes validateDialNumber.
std::string displayNumber(std::string_view in);

// Clean text from outside (SMS body, alphanumeric sender, operator name, model string) before it goes to the UI:
// same rules as bothy::text::sanitizeUntrusted in src/ui/Text.h (kept separate so the modem core does not depend on
// the UI; tests/host checks that the two agree):
//  - invalid UTF-8 → '?'; C0/C1 controls and DEL removed except '\n'; "\r\n" and lone '\r' → '\n'; '\t' → ' '
//  - bidi controls (U+061C, U+200E/F, U+202A–202E, U+2066–2069) and zero-width characters (U+200B–200D, U+2060,
//    U+FEFF) removed
//  - at most `max_bytes` bytes, cut on a character boundary
std::string sanitizeForDisplay(std::string_view in, size_t max_bytes = 4096);

// SHA-256 (FIPS 180-4), for the SIM identity digest.
void sha256(const uint8_t* data, size_t len, uint8_t out[32]);

}  // namespace bothy::modem
