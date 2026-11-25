#include "ModemCbs.h"

#include <algorithm>

#include "ModemGsm7.h"

namespace bothy::modem {

namespace {

constexpr size_t kCbSeptets = kCbContentOctets * 8 / 7;  // 93

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

enum class Alpha : uint8_t { Gsm7, Data8, Ucs2 };

struct Coding {
    Alpha alpha = Alpha::Gsm7;
    bool lang7 = false;     // 0x10: content starts with 2 language characters + CR (GSM 7-bit)
    bool lang_ucs2 = false; // 0x11: content starts with 2 GSM 7-bit language characters packed in 2 octets, then UCS2
    bool udh = false;       // group 1001: content starts with a user data header
    bool compressed = false;
};

// TS 23.038 §5, CBS data coding scheme. Reserved codings are taken as the GSM 7-bit default alphabet.
Coding coding(uint8_t dcs) {
    Coding c;
    const auto general = [&](uint8_t v) {
        switch ((v >> 2) & 3) {
            case 1: c.alpha = Alpha::Data8; break;
            case 2: c.alpha = Alpha::Ucs2; break;
            default: c.alpha = Alpha::Gsm7; break;  // 3 = reserved
        }
    };
    switch (dcs >> 4) {
        case 0x0: case 0x2: case 0x3:  // GSM 7-bit, language in bits 3-0 (0x3: reserved languages)
            break;
        case 0x1:
            if (dcs == 0x10) c.lang7 = true;
            else if (dcs == 0x11) c.alpha = Alpha::Ucs2, c.lang_ucs2 = true;
            break;  // 0x12..0x1F reserved
        case 0x4: case 0x5: case 0x6: case 0x7:  // general data coding indication
            c.compressed = (dcs & 0x20) != 0;
            general(dcs);
            break;
        case 0x9:  // message with user data header
            c.udh = true;
            general(dcs);
            break;
        case 0xE:  // defined by the WAP Forum: not text
            c.alpha = Alpha::Data8;
            break;
        case 0xF:  // data coding / message handling
            c.alpha = (dcs & 0x04) ? Alpha::Data8 : Alpha::Gsm7;
            break;
        default:  // 0x8, 0xA..0xD reserved
            break;
    }
    return c;
}

std::string language(int32_t a, int32_t b) {
    const auto low = [](int32_t x) -> char {
        if (x >= 'a' && x <= 'z') return static_cast<char>(x);
        if (x >= 'A' && x <= 'Z') return static_cast<char>(x - 'A' + 'a');
        return 0;
    };
    const char x = low(a), y = low(b);
    if (!x || !y) return std::string();
    return std::string{x, y};
}

}  // namespace

const char* cbErrorName(CbError e) {
    switch (e) {
        case CbError::None: return "none";
        case CbError::BadHex: return "bad-hex";
        case CbError::BadLength: return "bad-length";
        case CbError::BadPage: return "bad-page";
        case CbError::BadUdh: return "bad-udh";
    }
    return "?";
}

CbError decodeCbPage(std::string_view hex, int length, CbPage& out) {
    out = CbPage{};
    if (hex.empty() || hex.size() % 2 != 0) return CbError::BadHex;
    if (hex.size() != 2 * kCbPageOctets) return CbError::BadLength;
    if (length >= 0 && static_cast<size_t>(length) != kCbPageOctets) return CbError::BadLength;
    uint8_t b[kCbPageOctets];
    for (size_t i = 0; i < kCbPageOctets; ++i) {
        const int hi = hexVal(hex[2 * i]), lo = hexVal(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return CbError::BadHex;
        b[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return decodeCbPageBytes(b, kCbPageOctets, out);
}

CbError decodeCbPageBytes(const uint8_t* b, size_t len, CbPage& out) {
    out = CbPage{};
    if (len != kCbPageOctets) return CbError::BadLength;
    out.serial = static_cast<uint16_t>((b[0] << 8) | b[1]);
    out.scope = static_cast<uint8_t>(out.serial >> 14);
    out.message_code = static_cast<uint16_t>((out.serial >> 4) & 0x3FF);
    out.update = static_cast<uint8_t>(out.serial & 0x0F);
    out.message_id = static_cast<uint16_t>((b[2] << 8) | b[3]);
    out.dcs = b[4];
    if (b[5] == 0x00) {  // TS 23.041: 0000 0000 is taken as page 1 of 1
        out.page = out.pages = 1;
    } else {
        out.page = b[5] >> 4;
        out.pages = b[5] & 0x0F;
        if (out.page == 0 || out.pages == 0 || out.page > out.pages) return CbError::BadPage;
    }
    const uint8_t* c = b + 6;  // 82 content octets
    const Coding k = coding(out.dcs);

    size_t start = 0;  // octets of header before the text
    if (k.udh) {
        const size_t udhl = c[0];
        if (udhl + 1 > kCbContentOctets) return CbError::BadUdh;
        size_t q = 1;  // IEs must fit inside the header (contents are not used)
        while (q < udhl + 1) {
            if (udhl + 1 - q < 2) return CbError::BadUdh;
            const size_t iel = c[q + 1];
            q += 2;
            if (iel > udhl + 1 - q) return CbError::BadUdh;
            q += iel;
        }
        start = udhl + 1;
    }

    if (k.compressed || k.alpha == Alpha::Data8) {
        out.binary = true;
        out.compressed = k.compressed;
        out.data.assign(reinterpret_cast<const char*>(c + start), kCbContentOctets - start);
        return CbError::None;
    }

    if (k.alpha == Alpha::Gsm7) {
        uint8_t sep[kCbSeptets];
        gsm7::unpack(c, kCbContentOctets, 0, kCbSeptets, sep);  // 93 × 7 = 651 bits ≤ 656
        size_t from = start ? (start * 8 + 6) / 7 : 0;
        if (from > kCbSeptets) return CbError::BadUdh;
        size_t to = kCbSeptets;
        if (k.lang7 && to - from >= 3) {
            const int32_t a = gsm7::defaultToUnicode(sep[from]), d = gsm7::defaultToUnicode(sep[from + 1]);
            out.language = language(a, d);
            from += 3;  // two language characters and the CR that follows them
        }
        while (to > from && sep[to - 1] == 0x0D) --to;  // CR padding (TS 23.038 §6.1.2.2)
        out.replaced += gsm7::decode(sep + from, to - from, out.text);
        return CbError::None;
    }

    // UCS2
    if (k.lang_ucs2) {
        uint8_t l[2];
        gsm7::unpack(c, 2, 0, 2, l);
        out.language = language(gsm7::defaultToUnicode(l[0]), gsm7::defaultToUnicode(l[1]));
        start = 2;
    }
    size_t end = start + ((kCbContentOctets - start) & ~static_cast<size_t>(1));
    while (end >= start + 2) {  // padding: trailing U+000D or U+0000 units
        const unsigned u = (static_cast<unsigned>(c[end - 2]) << 8) | c[end - 1];
        if (u != 0x000D && u != 0x0000) break;
        end -= 2;
    }
    out.replaced += ucs2::decode(c + start, end - start, out.text);
    return CbError::None;
}

// ---- reassembly -----------------------------------------------------------------------------------------------

bool CbAssembler::seen(uint16_t mid, uint16_t serial, uint32_t now) const {
    for (const Seen& s : seen_)
        if (s.message_id == mid && s.serial == serial && static_cast<uint32_t>(now - s.at_ms) < cfg_.dedup_ms)
            return true;
    return false;
}

void CbAssembler::remember(uint16_t mid, uint16_t serial, uint32_t now) {
    if (cfg_.dedup_entries == 0) return;
    for (Seen& s : seen_) {
        if (s.message_id == mid && s.serial == serial) {
            s.at_ms = now;
            return;
        }
    }
    if (seen_.size() >= cfg_.dedup_entries) seen_.erase(seen_.begin());  // oldest first
    seen_.push_back(Seen{mid, serial, now});
}

CbMessage CbAssembler::finish(const Slot& s) const {
    CbMessage m;
    m.message_id = s.first.message_id;
    m.serial = s.first.serial;
    m.scope = s.first.scope;
    m.message_code = s.first.message_code;
    m.update = s.first.update;
    m.dcs = s.first.dcs;
    m.pages_total = static_cast<uint8_t>(s.pages.size());
    m.pages_present = 0;
    for (size_t i = 0; i < s.pages.size(); ++i) {
        if (s.have[i]) {
            const CbPage& p = s.pages[i];
            if (m.pages_present == 0) m.language = p.language;
            ++m.pages_present;
            if (p.binary) m.binary = true;
            m.text += p.text;
            m.data += p.data;
        } else {
            m.text += "[...]";
        }
    }
    if (m.binary) m.text.clear();
    m.incomplete = m.pages_present < m.pages_total;
    return m;
}

bool CbAssembler::add(const CbPage& page, uint32_t now, std::vector<CbMessage>& ready) {
    if (seen(page.message_id, page.serial, now)) return false;
    auto it = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) {
        return s.first.message_id == page.message_id && s.first.serial == page.serial;
    });
    if (it == slots_.end()) {
        if (cfg_.slots == 0 && page.pages > 1) {  // no reassembly: deliver the page on its own
            Slot s;
            s.first = page;
            s.pages.assign(page.pages, CbPage{});
            s.have.assign(page.pages, false);
            s.pages[page.page - 1] = page;
            s.have[page.page - 1] = true;
            ready.push_back(finish(s));
            return true;
        }
        if (page.pages > 1 && slots_.size() >= cfg_.slots) {
            auto oldest = std::min_element(slots_.begin(), slots_.end(), [&](const Slot& a, const Slot& b) {
                return static_cast<uint32_t>(now - a.last_ms) > static_cast<uint32_t>(now - b.last_ms);
            });
            ready.push_back(finish(*oldest));
            remember(oldest->first.message_id, oldest->first.serial, now);
            slots_.erase(oldest);
        }
        Slot s;
        s.first = page;
        s.pages.assign(page.pages, CbPage{});
        s.have.assign(page.pages, false);
        slots_.push_back(std::move(s));
        it = slots_.end() - 1;
    }
    Slot& s = *it;
    if (s.pages.size() != page.pages) return true;  // inconsistent total for the same message: ignore this page
    s.last_ms = now;
    if (!s.have[page.page - 1]) {
        s.pages[page.page - 1] = page;
        s.have[page.page - 1] = true;
    }
    if (std::all_of(s.have.begin(), s.have.end(), [](bool h) { return h; })) {
        ready.push_back(finish(s));
        remember(s.first.message_id, s.first.serial, now);
        slots_.erase(it);
    }
    return true;
}

void CbAssembler::expire(uint32_t now, std::vector<CbMessage>& ready) {
    for (auto it = slots_.begin(); it != slots_.end();) {
        if (static_cast<uint32_t>(now - it->last_ms) >= cfg_.timeout_ms) {
            ready.push_back(finish(*it));
            remember(it->first.message_id, it->first.serial, now);
            it = slots_.erase(it);
        } else {
            ++it;
        }
    }
}

bool CbAssembler::nextDeadline(uint32_t& at) const {
    if (slots_.empty()) return false;
    bool first = true;
    for (const Slot& s : slots_) {
        const uint32_t d = s.last_ms + cfg_.timeout_ms;
        if (first || static_cast<int32_t>(d - at) < 0) at = d;
        first = false;
    }
    return true;
}

// See ModemCbs.h for the source table (3GPP TS 23.041 V18.2.0 §9.4.1.2.2).
WarningInfo classifyMessageId(uint16_t id) {
    WarningInfo w;
    auto pair = [&](uint16_t local, uint16_t additional, WarningClass c) {
        if (id == local) { w.cls = c; return true; }
        if (id == additional) { w.cls = c; w.additional_language = true; return true; }
        return false;
    };
    if (id >= 4352 && id <= 4354) { w.cls = WarningClass::EtwsEarthquakeTsunami; return w; }
    if (id == 4355) { w.cls = WarningClass::EtwsTest; return w; }
    if (id == 4356) { w.cls = WarningClass::EtwsEarthquakeTsunami; return w; }
    if (pair(4370, 4383, WarningClass::Level1)) return w;
    if (id == 4371 || id == 4372) { w.cls = WarningClass::Level2; return w; }
    if (id == 4384 || id == 4385) { w.cls = WarningClass::Level2; w.additional_language = true; return w; }
    if (id >= 4373 && id <= 4378) { w.cls = WarningClass::Level3; return w; }
    if (id >= 4386 && id <= 4391) { w.cls = WarningClass::Level3; w.additional_language = true; return w; }
    if (pair(4379, 4392, WarningClass::Amber)) return w;
    if (pair(4380, 4393, WarningClass::MonthlyTest)) return w;
    if (pair(4381, 4394, WarningClass::Exercise)) return w;
    if (pair(4382, 4395, WarningClass::Operator)) return w;
    if (pair(4396, 4397, WarningClass::Level4)) return w;
    if (pair(4398, 4399, WarningClass::StateLocalTest)) return w;
    if (id == 4400) { w.cls = WarningClass::GeoFenceTrigger; return w; }
    if (id == 6400) { w.cls = WarningClass::Info; return w; }
    if (id >= 4352 && id <= 6399) { w.cls = WarningClass::OtherPws; return w; }
    return w;
}

bool isDisplayedWarning(WarningClass c) {
    return c != WarningClass::None && c != WarningClass::EtwsTest && c != WarningClass::GeoFenceTrigger;
}

}  // namespace bothy::modem
