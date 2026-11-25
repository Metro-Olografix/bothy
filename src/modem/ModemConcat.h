// ModemConcat — reassembly of concatenated SMS (TS 23.040 §9.2.3.24.1/.8) with bounded slots and timeouts.
//
// The parts stay on the SIM until their message is complete (or times out / is evicted); only then is the whole
// message stored on SD and every part deleted from the SIM (D14). After a reboot the slots are empty, but the parts
// are still on the SIM and the boot sweep (AT+CMGL) feeds them in again.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ModemPdu.h"

namespace bothy::modem {

struct AssembledSms {
    std::string sender;
    bool sender_alnum = false;
    std::string text;            // parts joined in order; "[...]" for each missing part
    std::string data;            // 8-bit payloads joined (binary messages)
    bool binary = false;
    bool flash = false;
    SmsTimestamp scts;           // of the lowest-numbered part present
    uint8_t parts_total = 1;
    uint8_t parts_present = 1;
    bool incomplete = false;
    std::vector<uint16_t> sim_indices;  // every SIM index holding a part (all to be deleted after the store)
    uint64_t dedup_key = 0;
};

struct ConcatConfig {
    size_t slots = 4;                          // messages being reassembled at once
    uint8_t max_parts = 16;                    // longer messages: each part is delivered on its own (incomplete)
    uint32_t timeout_ms = 30u * 60u * 1000u;   // since the last part arrived. TODO(M3): tune on real traffic
};

class ConcatAssembler {
public:
    using Config = ConcatConfig;

    explicit ConcatAssembler(const Config& c = Config{}) : cfg_(c) {}

    // Feed one decoded SMS-DELIVER read from SIM index `sim_index`; `pdu_hash` identifies its bytes.
    // Messages that are ready (single, complete, evicted to make room, or too long) are appended to `ready`.
    void add(const SmsPdu& pdu, uint16_t sim_index, uint64_t pdu_hash, uint32_t now_ms, std::vector<AssembledSms>& ready);
    // Deliver (incomplete) the messages whose last part is older than the timeout.
    void expire(uint32_t now_ms, std::vector<AssembledSms>& ready);
    // Deliver everything now (e.g. before power-off).
    void flush(std::vector<AssembledSms>& ready);
    // True if a part held in a slot already came from this SIM index (the sweep can skip re-reading it).
    bool holdsIndex(uint16_t sim_index) const;
    size_t pending() const { return slots_.size(); }
    // Earliest expiry deadline, or false if nothing is pending.
    bool nextDeadline(uint32_t& at_ms) const;

private:
    struct Part {
        bool have = false;
        std::string text;
        std::string data;
        SmsTimestamp scts;
        uint64_t hash = 0;
    };
    struct Slot {
        std::string sender;
        bool sender_alnum = false;
        bool ref16 = false;
        uint16_t ref = 0;
        uint8_t total = 0;
        bool binary = false;
        bool flash = false;
        std::vector<Part> parts;
        std::vector<uint16_t> sim_indices;
        uint32_t created_ms = 0;
        uint32_t last_ms = 0;
    };

    AssembledSms finish(Slot& s) const;
    static AssembledSms single(const SmsPdu& pdu, uint16_t sim_index, uint64_t pdu_hash);

    Config cfg_;
    std::vector<Slot> slots_;
};

}  // namespace bothy::modem
