// ModemPdu — SMS PDU codec (3GPP TS 23.040 TPDUs, TS 23.038 data coding) for AT+CMGF=0 (PDU mode).
//
// Decoder: SMS-DELIVER (what +CMGR/+CMGL return for received messages) and SMS-SUBMIT (stored/sent messages; also
// lets the tests round-trip the encoder). Every length field is checked before it is used — SMSC length, address
// length, UDL against the bytes present, UDHL ≤ UD length, each IE inside the UDH, septet counts, UCS2 surrogates.
// These are the oFono bug sites listed in docs/13 §9 (CVE-2023-4233, CVE-2024-7547, CVE-2024-7539).
//
// Encoder: SMS-SUBMIT, GSM 7-bit when every character is in the default alphabet + extension table, else UCS2;
// multipart with an 8-bit-reference concatenation UDH (TS 23.040 §9.2.3.24.1). An escape pair or a surrogate pair is
// never split across parts.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bothy::modem {

enum class PduError : uint8_t {
    None,
    BadHex,            // odd length or a non-hex digit
    TooLong,           // more bytes than any SMS PDU can have
    LengthMismatch,    // the +CMGR/+CMGL <length> does not match the bytes after the SMSC address
    BadSmscLength,     // SMSC length octet > 11 (TS 24.011 RP address: at most 12 octets including the length)
    UnsupportedType,   // TP-MTI is not SMS-DELIVER or SMS-SUBMIT
    BadAddressLength,  // address length > 20 semi-octets (TS 23.040 §9.1.2.5)
    Truncated,         // a field runs past the end of the PDU
    BadUdl,            // UDL above 160 septets / 140 octets, or more than the bytes present
    BadUdh,            // UDHL beyond the user data, or an IE beyond the UDH
};
const char* pduErrorName(PduError e);

enum class SmsAlphabet : uint8_t { Gsm7, Data8, Ucs2 };

struct SmsTimestamp {
    bool valid = false;
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;  // year: 2000+yy, 1900+yy if yy >= 69
    int tz_quarters = 0;
    int64_t utc = 0;  // unix seconds (local time minus zone)
};

struct SmsConcat {
    bool present = false;
    bool ref16 = false;  // IEI 0x08 (16-bit reference) vs 0x00
    uint16_t ref = 0;
    uint8_t total = 0;
    uint8_t seq = 0;
};

struct SmsPdu {
    enum class Type : uint8_t { Deliver, Submit } type = Type::Deliver;
    std::string smsc;         // digits, "+" prefix if international; empty if none
    std::string address;      // OA (deliver) or DA (submit): digits ([0-9*#abc], "+" if international) or text
    bool address_alnum = false;
    uint8_t address_toa = 0;
    uint8_t first_octet = 0;
    uint8_t mr = 0;           // submit only
    uint8_t pid = 0;
    uint8_t dcs = 0;
    SmsAlphabet alphabet = SmsAlphabet::Gsm7;
    int8_t msg_class = -1;    // 0..3, -1 if none
    bool compressed = false;  // TS 23.038 compression: not supported, text left empty
    bool udhi = false;
    bool lang_shift = false;  // national language shift IE seen (not supported: default tables used) TODO
    SmsTimestamp scts;        // deliver only
    SmsConcat concat;
    std::string text;         // UTF-8 (GSM 7-bit and UCS2); never contains U+0000 or lone surrogates
    std::string data;         // raw payload bytes for 8-bit data (UDH removed)
    size_t replaced = 0;      // characters replaced by U+FFFD / default-table fallbacks while decoding
};

// Max bytes of a PDU as the modem prints it: SMSC (12) + the longest TPDU (SMS-SUBMIT with 7-octet VP: 164).
constexpr size_t kMaxPduBytes = 12 + 164;

// `tpdu_len`: the <length> from +CMGR/+CMGL (octets after the SMSC address), or -1 if unknown.
PduError decodePdu(std::string_view hex, int tpdu_len, SmsPdu& out);
PduError decodePduBytes(const uint8_t* bytes, size_t len, int tpdu_len, SmsPdu& out);

// ---- encoder ---------------------------------------------------------------------------------------------------

struct SubmitOptions {
    uint8_t max_parts = 8;
    uint8_t concat_ref = 0;  // reference for the concatenation UDH (caller increments per message)
};

struct SubmitPart {
    std::string hex;  // "00" (use the SIM's SMSC) + TPDU, upper-case hex — what follows the "> " prompt
    int tpdu_len = 0; // for AT+CMGS=<length> (manual V1.09 §9.2.13: octets, SMSC not counted)
};

enum class EncodeError : uint8_t { None, BadNumber, Empty, BadUtf8, TooLong };

// `number` must already be validated (validateDialNumber); "+" selects international TOA 145, else 129
// (manual §9.2.13 <toda> defaults). Text must be valid UTF-8 without U+0000 (BadUtf8 otherwise).
EncodeError encodeSubmit(std::string_view number, std::string_view utf8, const SubmitOptions& opt,
                         std::vector<SubmitPart>& out);

// Unix seconds of a proleptic Gregorian date/time (no zone).
int64_t unixFromCivil(int year, int month, int day, int hour, int minute, int second);

// FNV-1a 64-bit, used for SMS dedup keys (not a security function).
uint64_t fnv1a64(const uint8_t* data, size_t len, uint64_t seed = 0xcbf29ce484222325ULL);

}  // namespace bothy::modem
