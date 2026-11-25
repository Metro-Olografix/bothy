#include "ModemPdu.h"

#include <cstring>

#include "ModemGsm7.h"

namespace bothy::modem {

namespace {

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Howard Hinnant's days_from_civil (public domain algorithm): days since 1970-01-01.
int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

// Semi-octet digit (TS 23.040 §9.1.2.3; 'a'..'c' for the rarely used C..E values). 0xF = filler.
char semiOctet(unsigned nib) {
    static const char k[16] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '#', 'a', 'b', 'c', 0};
    return k[nib & 0xF];
}

// BCD semi-octets: `digits` nibbles from `p` (low nibble first). Filler nibbles are skipped.
void decodeBcd(const uint8_t* p, size_t digits, std::string& out) {
    for (size_t k = 0; k < digits; ++k) {
        const unsigned nib = (k & 1) ? (p[k / 2] >> 4) : (p[k / 2] & 0x0F);
        if (const char c = semiOctet(nib)) out += c;
    }
}

bool bcdTwo(uint8_t b, int& v) {  // swapped-nibble BCD octet of the time stamp
    const int lo = b & 0x0F, hi = b >> 4;
    if (lo > 9 || hi > 9) return false;
    v = lo * 10 + hi;
    return true;
}

// TS 23.040 §9.2.3.11: 7 octets, swapped BCD; the zone's sign is bit 3 of the 7th octet.
SmsTimestamp decodeScts(const uint8_t* p) {
    SmsTimestamp t;
    int yy, mo, dd, hh, mi, ss;
    if (!bcdTwo(p[0], yy) || !bcdTwo(p[1], mo) || !bcdTwo(p[2], dd) || !bcdTwo(p[3], hh) || !bcdTwo(p[4], mi) ||
        !bcdTwo(p[5], ss))
        return t;
    const int tz_lo = p[6] & 0x07, tz_hi = p[6] >> 4;
    if (tz_hi > 9) return t;
    const int tz = tz_lo * 10 + tz_hi;
    if (mo < 1 || mo > 12 || dd < 1 || dd > 31 || hh > 23 || mi > 59 || ss > 59 || tz > 79) return t;
    // TS 23.040 gives two year digits and no century. Pivot as POSIX strptime %y does: 69..99 → 19xx.
    t.year = yy >= 69 ? 1900 + yy : 2000 + yy;
    t.month = mo;
    t.day = dd;
    t.hour = hh;
    t.minute = mi;
    t.second = ss;
    t.tz_quarters = (p[6] & 0x08) ? -tz : tz;
    const int64_t local = daysFromCivil(t.year, static_cast<unsigned>(mo), static_cast<unsigned>(dd)) * 86400 +
                          hh * 3600 + mi * 60 + ss;
    t.utc = local - static_cast<int64_t>(t.tz_quarters) * 15 * 60;
    t.valid = true;
    return t;
}

// TS 23.038 §4 (SMS data coding scheme).
void decodeDcs(uint8_t dcs, SmsPdu& out) {
    out.alphabet = SmsAlphabet::Gsm7;
    out.msg_class = -1;
    out.compressed = false;
    if ((dcs & 0x80) == 0) {  // 00xx xxxx general data coding, 01xx xxxx automatic deletion group
        out.compressed = (dcs & 0x20) != 0;
        switch ((dcs >> 2) & 3) {
            case 1: out.alphabet = SmsAlphabet::Data8; break;
            case 2: out.alphabet = SmsAlphabet::Ucs2; break;
            default: out.alphabet = SmsAlphabet::Gsm7; break;  // 3 = reserved: treat as GSM 7-bit
        }
        if (dcs & 0x10) out.msg_class = static_cast<int8_t>(dcs & 3);
    } else if ((dcs & 0xF0) == 0xE0) {  // message waiting indication, store, UCS2
        out.alphabet = SmsAlphabet::Ucs2;
    } else if ((dcs & 0xF0) == 0xF0) {  // data coding / message class
        out.alphabet = (dcs & 0x04) ? SmsAlphabet::Data8 : SmsAlphabet::Gsm7;
        out.msg_class = static_cast<int8_t>(dcs & 3);
    }
    // 1000..1011 reserved and 1100/1101 MWI groups: GSM 7-bit (§4: reserved groups assume the default alphabet).
}

class Reader {
public:
    Reader(const uint8_t* b, size_t n) : b_(b), n_(n) {}
    bool need(size_t k) const { return k <= n_ - p_; }
    uint8_t u8() { return b_[p_++]; }
    const uint8_t* here() const { return b_ + p_; }
    void skip(size_t k) { p_ += k; }
    size_t pos() const { return p_; }
    size_t left() const { return n_ - p_; }

private:
    const uint8_t* b_;
    size_t n_;
    size_t p_ = 0;
};

PduError decodeAddress(Reader& r, SmsPdu& out) {
    if (!r.need(2)) return PduError::Truncated;
    const uint8_t digits = r.u8();
    const uint8_t toa = r.u8();
    if (digits > 20) return PduError::BadAddressLength;
    const size_t octets = (digits + 1u) / 2u;
    if (!r.need(octets)) return PduError::Truncated;
    out.address_toa = toa;
    out.address.clear();
    if ((toa & 0x70) == 0x50) {  // type of number 101: alphanumeric, GSM 7-bit (§9.1.2.5)
        out.address_alnum = true;
        const size_t septets = digits * 4u / 7u;
        uint8_t sep[20];
        if (!gsm7::unpack(r.here(), octets, 0, septets, sep)) return PduError::Truncated;
        out.replaced += gsm7::decode(sep, septets, out.address);
    } else {
        out.address_alnum = false;
        if ((toa & 0x70) == 0x10) out.address += '+';  // international
        decodeBcd(r.here(), digits, out.address);
    }
    r.skip(octets);
    return PduError::None;
}

}  // namespace

const char* pduErrorName(PduError e) {
    switch (e) {
        case PduError::None: return "none";
        case PduError::BadHex: return "bad-hex";
        case PduError::TooLong: return "too-long";
        case PduError::LengthMismatch: return "length-mismatch";
        case PduError::BadSmscLength: return "bad-smsc-length";
        case PduError::UnsupportedType: return "unsupported-type";
        case PduError::BadAddressLength: return "bad-address-length";
        case PduError::Truncated: return "truncated";
        case PduError::BadUdl: return "bad-udl";
        case PduError::BadUdh: return "bad-udh";
    }
    return "?";
}

PduError decodePdu(std::string_view hex, int tpdu_len, SmsPdu& out) {
    if (hex.size() % 2 != 0 || hex.empty()) return PduError::BadHex;
    if (hex.size() > 2 * kMaxPduBytes) return PduError::TooLong;
    uint8_t buf[kMaxPduBytes];
    const size_t n = hex.size() / 2;
    for (size_t i = 0; i < n; ++i) {
        const int hi = hexVal(hex[2 * i]), lo = hexVal(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return PduError::BadHex;
        buf[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return decodePduBytes(buf, n, tpdu_len, out);
}

PduError decodePduBytes(const uint8_t* bytes, size_t len, int tpdu_len, SmsPdu& out) {
    out = SmsPdu{};
    if (len > kMaxPduBytes) return PduError::TooLong;
    Reader r(bytes, len);

    // RP SMSC address: length octet (counts TOA + digit octets), TOA, BCD digits.
    if (!r.need(1)) return PduError::Truncated;
    const uint8_t smsc_len = r.u8();
    if (smsc_len > 11) return PduError::BadSmscLength;
    if (!r.need(smsc_len)) return PduError::Truncated;
    if (smsc_len > 0) {
        const uint8_t toa = r.here()[0];
        if ((toa & 0x70) == 0x10) out.smsc += '+';
        decodeBcd(r.here() + 1, (smsc_len - 1u) * 2u, out.smsc);
    }
    r.skip(smsc_len);
    if (tpdu_len >= 0 && r.left() != static_cast<size_t>(tpdu_len)) return PduError::LengthMismatch;

    if (!r.need(1)) return PduError::Truncated;
    out.first_octet = r.u8();
    const unsigned mti = out.first_octet & 0x03;
    if (mti == 0) {
        out.type = SmsPdu::Type::Deliver;
    } else if (mti == 1) {
        out.type = SmsPdu::Type::Submit;
        if (!r.need(1)) return PduError::Truncated;
        out.mr = r.u8();
    } else {
        return PduError::UnsupportedType;
    }
    out.udhi = (out.first_octet & 0x40) != 0;

    if (const PduError e = decodeAddress(r, out); e != PduError::None) return e;
    if (!r.need(2)) return PduError::Truncated;
    out.pid = r.u8();
    out.dcs = r.u8();
    decodeDcs(out.dcs, out);

    if (out.type == SmsPdu::Type::Deliver) {
        if (!r.need(7)) return PduError::Truncated;
        out.scts = decodeScts(r.here());
        r.skip(7);
    } else {
        // TP-VPF bits 4..3: 00 none, 10 relative (1 octet), 01 enhanced / 11 absolute (7 octets). §9.2.3.3
        const unsigned vpf = (out.first_octet >> 3) & 3;
        const size_t vp_len = vpf == 0 ? 0 : (vpf == 2 ? 1 : 7);
        if (!r.need(vp_len)) return PduError::Truncated;
        r.skip(vp_len);
    }

    if (!r.need(1)) return PduError::Truncated;
    const uint8_t udl = r.u8();
    const bool septets = out.alphabet == SmsAlphabet::Gsm7 && !out.compressed;
    size_t ud_octets;
    if (septets) {
        if (udl > 160) return PduError::BadUdl;
        ud_octets = (udl * 7u + 7u) / 8u;
    } else {
        if (udl > 140) return PduError::BadUdl;
        ud_octets = udl;
    }
    if (!r.need(ud_octets)) return PduError::BadUdl;
    const uint8_t* ud = r.here();

    size_t hdr_octets = 0;
    if (out.udhi) {
        if (ud_octets < 1) return PduError::BadUdh;
        const size_t udhl = ud[0];
        if (udhl + 1 > ud_octets) return PduError::BadUdh;
        size_t q = 1;
        const size_t end = 1 + udhl;
        while (q < end) {
            if (end - q < 2) return PduError::BadUdh;
            const uint8_t iei = ud[q], iel = ud[q + 1];
            q += 2;
            if (iel > end - q) return PduError::BadUdh;
            const uint8_t* ie = ud + q;
            if (iei == 0x00 && iel == 3 && !out.concat.present) {  // §9.2.3.24.1
                if (ie[1] >= 1 && ie[2] >= 1 && ie[2] <= ie[1]) {
                    out.concat = SmsConcat{true, false, ie[0], ie[1], ie[2]};
                }
            } else if (iei == 0x08 && iel == 4 && !out.concat.present) {  // §9.2.3.24.8
                if (ie[2] >= 1 && ie[3] >= 1 && ie[3] <= ie[2]) {
                    out.concat = SmsConcat{true, true, static_cast<uint16_t>((ie[0] << 8) | ie[1]), ie[2], ie[3]};
                }
            } else if (iei == 0x24 || iei == 0x25) {  // national language single/locking shift (§9.2.3.24.15/16)
                out.lang_shift = true;
            }
            q += iel;
        }
        hdr_octets = end;
    }

    if (out.compressed) {
        out.data.assign(reinterpret_cast<const char*>(ud + hdr_octets), ud_octets - hdr_octets);
    } else if (septets) {
        const size_t hdr_septets = (hdr_octets * 8 + 6) / 7;
        if (hdr_septets > udl) return PduError::BadUdh;
        const size_t count = udl - hdr_septets;
        uint8_t sep[160];
        if (!gsm7::unpack(ud, ud_octets, hdr_septets * 7, count, sep)) return PduError::BadUdl;
        out.replaced += gsm7::decode(sep, count, out.text);
    } else if (out.alphabet == SmsAlphabet::Ucs2) {
        out.replaced += ucs2::decode(ud + hdr_octets, ud_octets - hdr_octets, out.text);
    } else {
        out.data.assign(reinterpret_cast<const char*>(ud + hdr_octets), ud_octets - hdr_octets);
    }
    r.skip(ud_octets);  // trailing bytes after the user data, if any, are ignored
    return PduError::None;
}

// ---- encoder ---------------------------------------------------------------------------------------------------

namespace {

struct Unit {
    uint8_t gsm[2];
    uint8_t gsm_len;
    int32_t cp;
};

void putHex(std::string& out, uint8_t b) {
    static const char k[] = "0123456789ABCDEF";
    out += k[b >> 4];
    out += k[b & 0xF];
}

bool encodeNumber(std::string_view number, std::vector<uint8_t>& out) {
    bool intl = false;
    if (!number.empty() && number[0] == '+') {
        intl = true;
        number.remove_prefix(1);
    }
    if (number.empty() || number.size() > 20) return false;
    std::vector<uint8_t> nibs;
    for (char c : number) {
        if (c >= '0' && c <= '9') nibs.push_back(static_cast<uint8_t>(c - '0'));
        else if (c == '*') nibs.push_back(0xA);
        else if (c == '#') nibs.push_back(0xB);
        else return false;
    }
    out.push_back(static_cast<uint8_t>(nibs.size()));
    out.push_back(intl ? 0x91 : 0x81);  // manual §9.2.13 <toda>: 145 with '+', else 129
    for (size_t i = 0; i < nibs.size(); i += 2) {
        const uint8_t lo = nibs[i];
        const uint8_t hi = i + 1 < nibs.size() ? nibs[i + 1] : 0xF;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

}  // namespace

EncodeError encodeSubmit(std::string_view number, std::string_view text, const SubmitOptions& opt,
                         std::vector<SubmitPart>& out) {
    out.clear();
    std::vector<uint8_t> da;
    if (!encodeNumber(number, da)) return EncodeError::BadNumber;
    if (text.empty()) return EncodeError::Empty;

    std::vector<Unit> units;
    bool gsm = true;
    for (size_t i = 0; i < text.size();) {
        Unit u{};
        if (!utf8::next(text, i, u.cp) || u.cp == 0) return EncodeError::BadUtf8;  // NUL: the decoder rejects it too
        u.gsm_len = static_cast<uint8_t>(gsm7::fromUnicode(u.cp, u.gsm));
        if (u.gsm_len == 0) gsm = false;
        units.push_back(u);
        if (units.size() > 255u * 160u) return EncodeError::TooLong;
    }
    const auto cost = [&](const Unit& u) -> size_t { return gsm ? u.gsm_len : (u.cp > 0xFFFF ? 2u : 1u); };
    size_t total = 0;
    for (const Unit& u : units) total += cost(u);
    const size_t single = gsm ? 160 : 70;
    const size_t multi = gsm ? 153 : 67;  // 6-octet concatenation UDH (TS 23.040 §9.2.3.24.1)

    // Split into [begin, end) ranges of units without splitting an escape or surrogate pair.
    std::vector<std::pair<size_t, size_t>> ranges;
    if (total <= single) {
        ranges.emplace_back(0, units.size());
    } else {
        size_t begin = 0, used = 0;
        for (size_t i = 0; i < units.size(); ++i) {
            if (used + cost(units[i]) > multi) {
                ranges.emplace_back(begin, i);
                begin = i;
                used = 0;
            }
            used += cost(units[i]);
        }
        ranges.emplace_back(begin, units.size());
    }
    if (opt.max_parts == 0 || ranges.size() > opt.max_parts || ranges.size() > 255) return EncodeError::TooLong;

    const bool concat = ranges.size() > 1;
    for (size_t part = 0; part < ranges.size(); ++part) {
        std::vector<uint8_t> t;
        // SMS-SUBMIT, TP-VPF relative, TP-UDHI for multipart. 0x11 is the manual's text-mode default <fo> 17
        // (§9.2.12 example "...,17,0,0,167,...").
        t.push_back(static_cast<uint8_t>(0x11 | (concat ? 0x40 : 0x00)));
        t.push_back(0x00);  // TP-MR (the modem assigns its own; reported in +CMGS: <mr>)
        t.insert(t.end(), da.begin(), da.end());
        t.push_back(0x00);                // TP-PID
        t.push_back(gsm ? 0x00 : 0x08);   // TP-DCS: GSM 7-bit / UCS2 (TS 23.038 §4)
        t.push_back(0xA7);                // TP-VP relative 167 = 24 h (§9.2.3.12.1), the manual's default <vp>
        const uint8_t udh[6] = {0x05, 0x00, 0x03, opt.concat_ref, static_cast<uint8_t>(ranges.size()),
                                static_cast<uint8_t>(part + 1)};
        uint8_t ud[140] = {};
        size_t udl, ud_octets;
        if (gsm) {
            uint8_t sep[160];
            size_t n = 0;
            for (size_t i = ranges[part].first; i < ranges[part].second; ++i)
                for (uint8_t k = 0; k < units[i].gsm_len; ++k) sep[n++] = units[i].gsm[k];
            size_t start_septet = 0;
            if (concat) {
                std::memcpy(ud, udh, sizeof udh);
                start_septet = 7;  // 6 octets = 48 bits + 1 fill bit
            }
            udl = start_septet + n;
            ud_octets = (udl * 7 + 7) / 8;
            if (!gsm7::pack(sep, n, start_septet * 7, ud, sizeof ud)) return EncodeError::TooLong;
        } else {
            size_t o = 0;
            if (concat) {
                std::memcpy(ud, udh, sizeof udh);
                o = sizeof udh;
            }
            for (size_t i = ranges[part].first; i < ranges[part].second; ++i) {
                int32_t cp = units[i].cp;
                uint16_t w[2];
                size_t nw = 1;
                if (cp > 0xFFFF) {
                    cp -= 0x10000;
                    w[0] = static_cast<uint16_t>(0xD800 + (cp >> 10));
                    w[1] = static_cast<uint16_t>(0xDC00 + (cp & 0x3FF));
                    nw = 2;
                } else {
                    w[0] = static_cast<uint16_t>(cp);
                }
                for (size_t k = 0; k < nw; ++k) {
                    if (o + 2 > sizeof ud) return EncodeError::TooLong;
                    ud[o++] = static_cast<uint8_t>(w[k] >> 8);
                    ud[o++] = static_cast<uint8_t>(w[k] & 0xFF);
                }
            }
            udl = o;
            ud_octets = o;
        }
        t.push_back(static_cast<uint8_t>(udl));
        t.insert(t.end(), ud, ud + ud_octets);

        SubmitPart sp;
        sp.tpdu_len = static_cast<int>(t.size());
        sp.hex = "00";  // no SMSC address: the modem uses the one stored on the SIM (AT+CSCA)
        for (uint8_t b : t) putHex(sp.hex, b);
        out.push_back(std::move(sp));
    }
    return EncodeError::None;
}

int64_t unixFromCivil(int year, int month, int day, int hour, int minute, int second) {
    return daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 + hour * 3600 +
           minute * 60 + second;
}

uint64_t fnv1a64(const uint8_t* data, size_t len, uint64_t h) {
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

}  // namespace bothy::modem
