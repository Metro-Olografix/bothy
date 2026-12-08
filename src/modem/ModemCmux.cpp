#include "ModemCmux.h"

namespace bothy::modem {

uint8_t Cmux::fcs(const uint8_t* bytes, size_t n) {
    uint8_t crc = 0xFF;  // esp_modem_cmux.cpp:65 FCS_INIT_VALUE
    for (size_t i = 0; i < n; ++i) {
        crc ^= bytes[i];
        for (int j = 0; j < 8; ++j) crc = (crc & 0x01) ? uint8_t((crc >> 1) ^ 0xE0) : uint8_t(crc >> 1);
    }
    return uint8_t(0xFF - crc);
}

void Cmux::control(uint8_t dlci, uint8_t type) {
    // Commands from the TE carry C/R = 1 (esp_modem send_sabm: address | 0x3); length 0.
    uint8_t f[6] = {kFlag, uint8_t(dlci << 2 | kCr | kEa), uint8_t(type | kPf), uint8_t(0 << 1 | kEa), 0, kFlag};
    f[4] = fcs(f + 1, 3);
    write_(f, sizeof f);
}

void Cmux::sabm(uint8_t dlci) { control(dlci, kSabm); }
void Cmux::disc(uint8_t dlci) { control(dlci, kDisc); }

void Cmux::send(uint8_t dlci, const uint8_t* data, size_t len) {
    while (len > 0) {
        const size_t n = len < kTxChunk ? len : kTxChunk;
        // Address with C/R = 1, as TS 27.010 5.2.1.2 asks for frames from the initiator (esp_modem write() sends
        // C/R = 0; the A7682E accepts both, checked 2026-12-08). Plain UIH, one length byte.
        uint8_t h[4] = {kFlag, uint8_t(dlci << 2 | kCr | kEa), kUih, uint8_t(n << 1 | kEa)};
        const uint8_t t[2] = {fcs(h + 1, 3), kFlag};
        write_(h, sizeof h);
        write_(data, n);
        write_(t, sizeof t);
        data += n;
        len -= n;
    }
}

void Cmux::reset() {
    st_ = St::Hunt;
    hdr_n_ = 0;
    info_.clear();
}

void Cmux::drop() {
    ++bad_;
    reset();
}

void Cmux::finish() {
    ++good_;
    const uint8_t dlci = hdr_[0] >> 2;
    const uint8_t type = uint8_t(hdr_[1] & ~kPf);
    if (type == kUih) {
        if (dlci > 0 && !info_.empty()) sink_.onCmuxData(dlci, info_.data(), info_.size());
        else if (dlci == 0 && !info_.empty()) sink_.onCmuxMuxMessage(info_.data(), info_.size());
        // DLCI 0 UIH = multiplexer control messages (MSC, ...): nothing Bothy needs to answer for basic AT/PPP use.
    } else {
        sink_.onCmuxControl(dlci, type);
    }
    hdr_n_ = 0;
    info_.clear();
    st_ = St::Address;  // the closing flag may also open the next frame
}

void Cmux::feed(const uint8_t* data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = data[i];
        switch (st_) {
            case St::Hunt:
                if (b == kFlag) st_ = St::Address;
                break;
            case St::Address:
                if (b == kFlag) break;  // repeated flags between frames
                if (!(b & kEa)) {       // basic mode uses a single address byte
                    drop();
                    break;
                }
                hdr_[0] = b;
                hdr_n_ = 1;
                st_ = St::Control;
                break;
            case St::Control:
                hdr_[hdr_n_++] = b;
                st_ = St::Len1;
                break;
            case St::Len1:
                hdr_[hdr_n_++] = b;
                len_ = b >> 1;
                if (!(b & kEa)) {
                    st_ = St::Len2;
                    break;
                }
                st_ = len_ ? St::Info : St::Fcs;
                break;
            case St::Len2:
                hdr_[hdr_n_++] = b;
                len_ |= size_t(b) << 7;
                if (len_ > kMaxInfo) {
                    drop();
                    break;
                }
                st_ = len_ ? St::Info : St::Fcs;
                break;
            case St::Info:
                info_.push_back(b);
                if (info_.size() == len_) st_ = St::Fcs;
                break;
            case St::Fcs:
                fcs_ = b;
                st_ = St::End;
                break;
            case St::End:
                if (b == kFlag && hdr_n_ == 4 && fcs_ != fcs(hdr_, 4) && fcs_ == fcs(hdr_, 3)) {
                    // Two-byte length, FCS over address/control/first length byte only: what esp_modem's
                    // fcs_crc() covers. Which one the A7682E uses is unknown (TS 27.010 covers all of it): counted.
                    ++short_fcs_;
                    finish();
                    break;
                }
                if (b != kFlag || fcs_ != fcs(hdr_, hdr_n_)) {
                    drop();
                    if (b == kFlag) st_ = St::Address;  // resynchronise on this flag
                    break;
                }
                finish();
                break;
        }
    }
}

}  // namespace bothy::modem
