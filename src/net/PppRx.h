// PppRx — what arrives from the modem while PPP runs (D43, docs/14 "Silent drops"). Standard C++ only, host-tested
// (tests/host/test_link_watch.cpp).
//
// The A7682E is the PPP peer: it can answer LCP while the radio bearer behind it is dead. An IPv4 packet, whoever sent
// it (hub, resolver, a RST), had to come through the bearer. This reads only the start of each PPP frame (RFC 1662:
// 0x7E flags, 0x7D escapes) and counts at the closing flag, when lwIP has the whole frame too. The FCS is lwIP's business.
// IPv6 is not counted: the bearer is IPv4 (`AT+CGDCONT`, D28), and the modem could make up router advertisements.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bothy::net {

class PppRx {
public:
    void feed(const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            uint8_t b = data[i];
            if (b == 0x7E) {
                if (!escaped_) {  // 0x7D 0x7E aborts the frame (RFC 1662 §4.3)
                    if (kind_ == Kind::Ip) ++ip_;
                    if (kind_ == Kind::Echo) ++echo_;
                }
                kind_ = Kind::Other;
                n_ = 0;
                escaped_ = done_ = false;
                continue;
            }
            if (b == 0x7D) {
                escaped_ = true;
                continue;
            }
            if (escaped_) b ^= 0x20;
            escaped_ = false;
            if (done_) continue;
            head_[n_++] = b;
            done_ = classify() || n_ == sizeof head_;
        }
    }
    uint32_t ipPackets() const { return ip_; }
    uint32_t echoReplies() const { return echo_; }

private:
    enum class Kind : uint8_t { Other, Ip, Echo };
    // True once the frame needs no more bytes.
    bool classify() {
        size_t at = 0;
        if (head_[0] == 0xFF) {  // address and control, may be left out (RFC 1661 §6.6)
            if (n_ < 2) return false;
            if (head_[1] != 0x03) return true;
            at = 2;
        }
        if (n_ <= at) return false;
        uint16_t protocol = head_[at++];
        if (!(protocol & 1)) {  // two bytes, unless the first is odd (RFC 1661 §6.5)
            if (n_ <= at) return false;
            protocol = uint16_t(protocol << 8 | head_[at++]);
        }
        switch (protocol) {
            case 0x0021:  // IPv4
            case 0x002D:  // Van Jacobson compressed TCP (RFC 1332)
            case 0x002F:  // Van Jacobson uncompressed TCP
                kind_ = Kind::Ip;
                return true;
            case 0xC021:  // LCP: the code follows
                if (n_ <= at) return false;
                if (head_[at] == 10) kind_ = Kind::Echo;  // Echo-Reply (RFC 1661 §5.8)
                return true;
            default: return true;
        }
    }

    uint8_t head_[5] = {};
    size_t n_ = 0;
    Kind kind_ = Kind::Other;
    bool escaped_ = false, done_ = false;
    uint32_t ip_ = 0, echo_ = 0;
};

}  // namespace bothy::net
