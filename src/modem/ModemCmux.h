// ModemCmux — 3GPP TS 27.010 basic-mode multiplexer (AT+CMUX=0) for the D24 LTE data link. Portable C++17.
//
// After AT+CMUX=0 (A76XX AT manual V1.09 §10.2.8: basic mode only, NO_SAVE, four virtual ports that all start as AT
// ports, N1 up to 1500) every UART byte is framed. The modem task owns one Cmux: UART RX bytes go into feed(),
// payloads come out per DLCI through the Sink, and send() frames outgoing payloads. DLCI 0 is the control channel.
//
// Frame (basic mode): F9 | address | control | length (1 or 2 bytes) | information | FCS | F9.
//   address = DLCI << 2 | C/R << 1 | EA,  length = n << 1 | EA (EA = 0: a second byte carries n >> 7),
//   FCS = 0xFF - CRC-8 (reflected polynomial 0xE0, initial 0xFF) over address, control and length.
// Constants, the FCS routine and the frame layouts follow Espressif's esp_modem (Apache-2.0), which runs CMUX on the
// A76XX family: references/esp-protocols/components/esp_modem/src/esp_modem_cmux.cpp:31-60 (frame types, flag),
// :62-80 (fcs_crc), :103-128 (DISC, SABM), :251-262 (2-byte length), :501-530 (UIH write, 127-byte chunks).
// Differences: the FCS is checked on every received frame, over all header bytes (esp_modem checks it only for
// 1-byte lengths); a frame with a bad FCS, a missing closing flag or an oversized length is dropped and the decoder
// hunts for the next flag.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace bothy::modem {

class Cmux {
public:
    // Frame types (control field without P/F), esp_modem_cmux.cpp:36-44.
    static constexpr uint8_t kFlag = 0xF9;
    static constexpr uint8_t kEa = 0x01, kCr = 0x02, kPf = 0x10;
    static constexpr uint8_t kDm = 0x0F, kSabm = 0x2F, kDisc = 0x43, kUa = 0x63, kUih = 0xEF;
    static constexpr size_t kMaxInfo = 1500;  // AT+CMUX N1 upper bound (§10.2.8)
    static constexpr size_t kTxChunk = 127;   // one-byte length field, as esp_modem writes

    class Sink {
    public:
        virtual ~Sink() = default;
        virtual void onCmuxData(uint8_t dlci, const uint8_t* data, size_t len) = 0;  // UIH payload, DLCI >= 1
        virtual void onCmuxControl(uint8_t dlci, uint8_t type) = 0;  // UA / DM / DISC / SABM (P/F removed)
        virtual void onCmuxMuxMessage(const uint8_t* /*info*/, size_t /*len*/) {}  // DLCI 0 UIH (MSC, ...)
    };
    using Writer = std::function<void(const uint8_t*, size_t)>;

    Cmux(Writer write, Sink& sink) : write_(std::move(write)), sink_(sink) {}

    static uint8_t fcs(const uint8_t* bytes, size_t n);  // 0xFF - CRC-8 over n header bytes

    void sabm(uint8_t dlci);  // open a DLCI (0 first); the modem answers UA
    void disc(uint8_t dlci);  // close a DLCI
    void send(uint8_t dlci, const uint8_t* data, size_t len);  // UIH frames of at most kTxChunk bytes
    void feed(const uint8_t* data, size_t len);
    void reset();             // back to hunting for a flag (after a modem power cycle)

    uint32_t badFrames() const { return bad_; }
    uint32_t goodFrames() const { return good_; }
    uint32_t shortFcsFrames() const { return short_fcs_; }  // 2-byte-length frames whose FCS skipped byte 2

private:
    enum class St : uint8_t { Hunt, Address, Control, Len1, Len2, Info, Fcs, End };
    void control(uint8_t dlci, uint8_t type);
    void finish();
    void drop();

    Writer write_;
    Sink& sink_;
    St st_ = St::Hunt;
    uint8_t hdr_[4] = {};
    size_t hdr_n_ = 0;
    size_t len_ = 0;
    uint8_t fcs_ = 0;
    std::vector<uint8_t> info_;
    uint32_t bad_ = 0, good_ = 0, short_fcs_ = 0;
};

}  // namespace bothy::modem
