// libFuzzer target: SMS PDU decoder (hex and raw), plus an encoder round-trip property.
// First input byte selects the mode; the rest is the payload.
//   0: payload is the hex text the modem prints after +CMGR/+CMGL (tpdu_len unknown)
//   1: payload is raw PDU bytes, tpdu_len taken from the payload's own length
//   2: payload is UTF-8 text: encode SMS-SUBMIT, decode every part, the joined text must equal the input
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "ModemGsm7.h"
#include "ModemPdu.h"

using namespace bothy::modem;

namespace {

void checkUtf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        int32_t cp;
        if (!utf8::next(s, i, cp) || cp == 0) __builtin_trap();  // decoder output must be well-formed, no NUL
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) return 0;
    const uint8_t mode = data[0] % 3;
    const uint8_t* p = data + 1;
    const size_t n = size - 1;
    SmsPdu pdu;
    if (mode == 0) {
        const std::string_view hex(reinterpret_cast<const char*>(p), n);
        if (decodePdu(hex, -1, pdu) == PduError::None) {
            checkUtf8(pdu.text);
            checkUtf8(pdu.address);
            if (pdu.text.size() > 160 * 4) __builtin_trap();
        }
    } else if (mode == 1) {
        const int tpdu = n > 0 ? static_cast<int>(n) - 1 - (p[0] <= 11 ? p[0] : 0) : -1;
        if (decodePduBytes(p, n, tpdu, pdu) == PduError::None) {
            checkUtf8(pdu.text);
            checkUtf8(pdu.address);
            if (pdu.concat.present && (pdu.concat.seq == 0 || pdu.concat.seq > pdu.concat.total)) __builtin_trap();
        }
    } else {
        const std::string text(reinterpret_cast<const char*>(p), n);
        std::vector<SubmitPart> parts;
        SubmitOptions opt;
        opt.max_parts = 255;
        opt.concat_ref = 0x5A;
        if (encodeSubmit("+393331234567", text, opt, parts) != EncodeError::None) return 0;
        std::string joined;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (decodePdu(parts[i].hex, parts[i].tpdu_len, pdu) != PduError::None) __builtin_trap();
            if (parts.size() > 1 && (!pdu.concat.present || pdu.concat.seq != i + 1)) __builtin_trap();
            joined += pdu.text;
        }
        if (joined != text) __builtin_trap();  // lossless for every representable input
    }
    return 0;
}
