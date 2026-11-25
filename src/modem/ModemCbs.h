// ModemCbs — cell broadcast (CBS) pages as the modem reports them in PDU mode, and their reassembly (D19: IT-alert).
//
// Transport: AT+CNMI <bm>=2 routes new CBMs to the host as "+CBM: <length><CR><LF><pdu>" (A76XX AT manual V1.09
// §9.2.9). The page layout is 3GPP TS 23.041 §9.4.1.2 (GSM format, 88 octets):
//   octets 1-2  serial number: geographical scope (2 bits) | message code (10 bits) | update number (4 bits)
//   octets 3-4  message identifier
//   octet  5    data coding scheme (TS 23.038 §5, the CBS coding groups)
//   octet  6    page parameter: page number (bits 7-4) / total pages (bits 3-0); 0x00 means 1/1
//   octets 7-88 content (82 octets: 93 GSM 7-bit septets, or 82 octets of UCS2 / 8-bit data)
// NOTE: neither TS 23.041 nor TS 23.038 is in references/; the layout and the DCS groups below are written from the
// specifications as cited and must be re-checked against their text (open question in the A6 report).
//
// Which message identifiers carry public warnings (IT-alert / EU-Alert) is NOT encoded here: the identifier is data
// in the event, and ModemConfig::cb_warning_ids is empty until a cited source fills it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bothy::modem {

constexpr size_t kCbPageOctets = 88;
constexpr size_t kCbContentOctets = 82;

enum class CbError : uint8_t {
    None,
    BadHex,     // odd length or a non-hex digit
    BadLength,  // not an 88-octet GSM-format page (TODO(M3): which format the A7682E reports on LTE)
    BadPage,    // page number 0, or above the total
    BadUdh,     // DCS group 1001 (UDH): header length beyond the content
};
const char* cbErrorName(CbError e);

struct CbPage {
    uint16_t serial = 0;        // as broadcast (scope | code | update)
    uint8_t scope = 0;          // geographical scope, 2 bits
    uint16_t message_code = 0;  // 10 bits
    uint8_t update = 0;         // 4 bits
    uint16_t message_id = 0;
    uint8_t dcs = 0;
    uint8_t page = 1, pages = 1;
    std::string language;       // ISO 639 code when the DCS carries it in the content (groups 0x10 / 0x11), else ""
    std::string text;           // UTF-8, CR padding removed
    std::string data;           // 8-bit content (binary pages)
    bool binary = false;
    bool compressed = false;    // not supported: content kept in `data`
    size_t replaced = 0;
};

// `hex`: the line that follows "+CBM: <length>"; `length` is that <length> (-1 if unknown).
CbError decodeCbPage(std::string_view hex, int length, CbPage& out);
CbError decodeCbPageBytes(const uint8_t* bytes, size_t len, CbPage& out);

struct CbMessage {
    uint16_t message_id = 0;
    uint16_t serial = 0;
    uint8_t scope = 0;
    uint16_t message_code = 0;
    uint8_t update = 0;
    uint8_t dcs = 0;
    std::string language;
    std::string text;           // pages joined in order; "[...]" for each missing page
    std::string data;
    bool binary = false;
    uint8_t pages_total = 1;
    uint8_t pages_present = 1;
    bool incomplete = false;
};

struct CbConfig {
    size_t slots = 4;                           // multi-page messages being reassembled at once
    uint32_t timeout_ms = 5u * 60u * 1000u;     // since the last page. TODO(M3): tune on real broadcasts
    size_t dedup_entries = 32;                  // recently delivered (message id, serial) pairs
    uint32_t dedup_ms = 24u * 60u * 60u * 1000u;  // a repeat within this window is suppressed
};

class CbAssembler {
public:
    explicit CbAssembler(const CbConfig& c = CbConfig{}) : cfg_(c) {}
    // Returns false if the page was dropped as a duplicate of a message already delivered.
    bool add(const CbPage& page, uint32_t now_ms, std::vector<CbMessage>& ready);
    void expire(uint32_t now_ms, std::vector<CbMessage>& ready);
    bool nextDeadline(uint32_t& at_ms) const;
    size_t pending() const { return slots_.size(); }

private:
    struct Slot {
        CbPage first;  // header fields of the message
        std::vector<CbPage> pages;  // index = page number - 1
        std::vector<bool> have;
        uint32_t last_ms = 0;
    };
    struct Seen {
        uint16_t message_id;
        uint16_t serial;
        uint32_t at_ms;
    };
    bool seen(uint16_t mid, uint16_t serial, uint32_t now) const;
    void remember(uint16_t mid, uint16_t serial, uint32_t now);
    CbMessage finish(const Slot& s) const;

    CbConfig cfg_;
    std::vector<Slot> slots_;
    std::vector<Seen> seen_;
};

}  // namespace bothy::modem
