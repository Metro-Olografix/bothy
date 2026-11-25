// ModemAtParse — one small grammar per AT response / URC that Bothy uses (docs/13 §9: no free-form sscanf).
//
// All parsers take a complete line (as delivered by ModemLineReader, at most 512 bytes, no CR/LF) and either fill a
// struct and return true, or return false and leave nothing half-trusted behind. Strings are copied into
// fixed-capacity buffers and a field that does not fit makes the whole line invalid (never silently truncated).
// Formats are from the SIMCom A76XX AT Command Manual V1.09 (references/_txt/A76XX_Series_AT_Command_Manual_V1.09.txt);
// each parser cites its section.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bothy::modem::at {

// ---- tokenizer -------------------------------------------------------------------------------------------------

struct Field {
    std::string_view text;  // without quotes, spaces trimmed
    bool quoted = false;
    bool empty() const { return !quoted && text.empty(); }
};

constexpr size_t kMaxFields = 16;

// Split the parameter list after "<prefix>" (e.g. "+CLCC:") on commas outside double quotes. A quoted field must
// close and be followed only by spaces and a comma or the end of the line. No escape sequences (the A76XX does not
// define any for these responses). Returns false for a malformed list or more than kMaxFields fields.
bool splitFields(std::string_view params, Field* out, size_t& count);

// If `line` starts with `prefix`, return true and set `rest` to what follows (leading spaces removed).
bool afterPrefix(std::string_view line, std::string_view prefix, std::string_view& rest);

// Decimal integer with optional sign, at most 9 digits, the whole field (spaces already trimmed).
bool parseInt(std::string_view s, int32_t& out);
bool parseIntRange(const Field& f, int32_t lo, int32_t hi, int32_t& out);

// Copy a field into dst[cap] (NUL-terminated). False if it does not fit.
bool copyField(const Field& f, char* dst, size_t cap);

bool isHexString(std::string_view s);

// ---- final result codes (manual §1.4; §28.3/§28.4 for the error codes) ----------------------------------------

enum class Final : uint8_t {
    None,       // not a final result code
    Ok,
    Error,
    CmeError,   // +CME ERROR: <err> (numeric with AT+CMEE=1; verbose text also accepted, code -1)
    CmsError,   // +CMS ERROR: <err>
    NoCarrier,  // ATD/ATA (§2.2.1, §2.2.2)
    Busy,
    NoAnswer,
};
// `call_cmd`: the pending command is ATD/ATA, so NO CARRIER/BUSY/NO ANSWER end it (otherwise they are URCs).
Final classifyFinal(std::string_view line, bool call_cmd, int32_t& code);

// ---- responses and URCs ----------------------------------------------------------------------------------------

constexpr size_t kMaxNumber = 33;  // 32 characters + NUL (docs/13 §9: cap phone numbers at about 32)

// +CLIP: <number>,<type>,,[,[<alpha>][,<CLI validity>]]   (§7.2.10; Meck sees "+CLIP: "+614...",145,,,,0")
struct Clip {
    char number[kMaxNumber] = {};
    int32_t type = -1;
    int32_t validity = -1;  // <CLI validity> if present
};
bool parseClip(std::string_view line, Clip& out);

// +CLCC: <id>,<dir>,<stat>,<mode>,<mpty>[,<number>,<type>[,<alpha>][,<priority>][,<CLI validity>]]   (§7.2.6;
// the manual's examples have spaces after commas)
struct Clcc {
    int32_t id = 0, dir = 0, stat = 0, mode = 0, mpty = 0;
    char number[kMaxNumber] = {};
    int32_t type = -1;
};
bool parseClcc(std::string_view line, Clcc& out);

// +CMTI: <mem3>,<index>   (§9.2.9)
struct Cmti {
    char mem[4] = {};
    int32_t index = 0;
};
bool parseCmti(std::string_view line, Cmti& out);

// PDU mode: +CMGR: <stat>,[<alpha>],<length>   (§9.2.12)   and   +CMGL: <index>,<stat>,[<alpha>],<length>   (§9.2.11)
struct SmsHeader {
    int32_t index = 0;   // CMGL only
    int32_t stat = 0;    // 0 unread, 1 read, 2 unsent, 3 sent
    int32_t length = 0;  // TPDU octets (SMSC address not counted)
};
bool parseCmgrHeader(std::string_view line, SmsHeader& out);
bool parseCmglHeader(std::string_view line, SmsHeader& out);

// +CMGS: <mr>   (§9.2.13)
bool parseCmgs(std::string_view line, int32_t& mr);

// +CREG: <stat>[,<lac>,<ci>]  (URC)   or   +CREG: <n>,<stat>[,<lac>,<ci>]  (read)   (§4.2.1)
// +CEREG: same shapes, URC may add ,<AcT>   (§5.2.2)
// Told apart by the second field: an unquoted integer means the read form.
struct Reg {
    int32_t stat = 4;  // 4 = unknown
};
bool parseCreg(std::string_view line, Reg& out);
bool parseCereg(std::string_view line, Reg& out);

// +CPIN: <code>   (§6.2.2)
enum class PinState : uint8_t { Ready, SimPin, SimPuk, PhSimPin, SimPin2, SimPuk2, PhNetPin, NotReady, Other };
bool parseCpin(std::string_view line, PinState& out);

// +CSQ: <rssi>,<ber>   (§3.2.2)
bool parseCsq(std::string_view line, int32_t& rssi, int32_t& ber);

// +COPS: <mode>[,<format>,<oper>[,<AcT>]]   (§4.2.2)
struct Cops {
    int32_t mode = 0;
    int32_t format = -1;
    char oper[33] = {};
    int32_t act = -1;
};
bool parseCops(std::string_view line, Cops& out);

// +ICCID: <ICCID>   (§6.2.1: the response prefix is +ICCID, not +CICCID). Digits/hex, at most 22.
bool parseIccid(std::string_view line, char* out, size_t cap);
// AT+CIMI answers a bare line with the IMSI (§6.2.5): 6..15 digits.
bool parseImsi(std::string_view line, char* out, size_t cap);

// Date/time used by +CCLK (quoted "yy/MM/dd,hh:mm:ss±zz", §3.2.10) and +CTZV (unquoted, UTC, §4.2.13).
struct DateTime {
    int32_t yy = 0, mon = 0, day = 0, hh = 0, mm = 0, ss = 0;
    int32_t tz_quarters = 0;  // +CCLK only
};
// +CCLK: "yy/MM/dd,hh:mm:ss±zz"   (local time + zone in quarters of an hour)
bool parseCclk(std::string_view line, DateTime& out);
// +CTZV: <tz>[,<time>][,<dst>]   (§4.2.13 examples: "+CTZV: +32", "+CTZV: +32,1", "+CTZV: +32,08/12/09,17:00:00",
// "+CTZV: +32,08/12/09,17:00:00,1"); <time> is universal time.
struct Ctzv {
    int32_t tz_quarters = 0;
    bool has_time = false;
    DateTime utc;
    int32_t dst = -1;
};
bool parseCtzv(std::string_view line, Ctzv& out);

// "VOICE CALL: BEGIN" / "VOICE CALL: END: <time>" (§2.2.1, §2.2.3, §7.2.2: <time> is HHMMSS, e.g. 000017; the
// §7.2.2 note also writes "VOICE CALL END: " without the colon; Meck's comment shows "0:12"). All accepted.
enum class VoiceCall : uint8_t { None, Begin, End };
VoiceCall parseVoiceCall(std::string_view line, int32_t& seconds);  // seconds = -1 if no duration

// Read forms used to avoid needless NV writes (only write when the value differs):
bool parseSingleInt(std::string_view line, std::string_view prefix, int32_t& out);   // "+CMGF: 0", "+CTZU: 1", "+CLIP: 1,1"
// +CNMI: <mode>,<mt>,<bm>,<ds>,<bfr>   (§9.2.9)
bool parseCnmi(std::string_view line, int32_t v[5]);
// +CPMS: <mem1>,<used1>,<total1>,<mem2>,...   (§9.2.2 read form)
struct Cpms {
    char mem1[4] = {};
    char mem3[4] = {};
    int32_t used1 = 0, total1 = 0;
};
bool parseCpms(std::string_view line, Cpms& out);
// +CLVL: (<lo>-<hi>)   — AT+CLVL is NOT in manual V1.09; Meck uses AT+CLVL=<n> on this board. Runtime check.
bool parseRange(std::string_view line, std::string_view prefix, int32_t& lo, int32_t& hi);

// +CBM: <length>   (PDU mode, §9.2.9 <bm>=2: "+CBM: <length><CR><LF><pdu>"); the PDU follows on the next line.
bool parseCbmHeader(std::string_view line, int32_t& length);
// +CSCB: <mode>,<mids>,<dcss>   (§9.2.5 read form; example "+CSCB: 1,\"\",\"\"")
struct Cscb {
    int32_t mode = -1;
    char mids[65] = {};
    char dcss[33] = {};
};
bool parseCscb(std::string_view line, Cscb& out);

// Bare information line (AT+CGMM model, §2.2.17): printable ASCII, no leading '+'.
bool isBareInfo(std::string_view line);

}  // namespace bothy::modem::at
