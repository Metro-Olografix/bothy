// libFuzzer target: the whole telephony core. Boots a scripted modem (tests/host/FakeModem.h) to Idle, then plays
// an operation stream from the input: raw modem bytes, canned URCs/responses with fuzzed parameters, time steps,
// UI requests (dial, answer, hang up, DTMF, SMS), RI pulses, SD failures. After every operation it checks the
// owner rules on everything written to the modem and the shape of every event.
#include <cstdint>
#include <cstring>
#include <string>

#include "../FakeModem.h"
#include "ModemGsm7.h"

using namespace bothy::modem;
using fake::L;

namespace {

struct Input {
    const uint8_t* d;
    size_t n;
    size_t i = 0;
    bool more() const { return i < n; }
    uint8_t u8() { return i < n ? d[i++] : 0; }
    std::string bytes(size_t max) {
        size_t k = u8() % (max + 1);
        if (k > n - i) k = n - i;
        std::string s(reinterpret_cast<const char*>(d + i), k);
        i += k;
        return s;
    }
    std::string hex(size_t max) {
        static const char h[] = "0123456789ABCDEF";
        const std::string b = bytes(max);
        std::string s;
        for (unsigned char c : b) {
            s += h[c >> 4];
            s += h[c & 15];
        }
        return s;
    }
};

void checkCommand(const std::string& c) {
    if (c.rfind("AT+CNMP", 0) == 0 || c.rfind("AT+CPIN=", 0) == 0 || c.rfind("AT+CLCK", 0) == 0 ||
        c.rfind("AT*PROD", 0) == 0 || c.rfind("AT+IPREX", 0) == 0 || c.rfind("AT+CPMS=", 0) == 0 ||
        c.rfind("AT+CCLK=", 0) == 0)
        __builtin_trap();
    if (c.rfind("AT+CMGD=", 0) == 0) {
        for (size_t k = 8; k < c.size(); ++k)
            if (c[k] < '0' || c[k] > '9') __builtin_trap();  // one index, no <delflag>
    }
    if (c.rfind("ATD", 0) == 0) {
        if (c.size() < 5 || c.back() != ';' || c.size() > 3 + 32 + 1) __builtin_trap();
        for (size_t k = 3; k + 1 < c.size(); ++k) {
            const char x = c[k];
            if (!((x >= '0' && x <= '9') || x == '*' || x == '#' || (x == '+' && k == 3))) __builtin_trap();
        }
    }
    for (unsigned char x : c)
        if (x == '\n' || x == 0) __builtin_trap();  // the core never writes LF or NUL inside a command
}

void checkEvent(const ModemEvent& e) {
    for (unsigned char x : e.text)
        if ((x < 0x20 && x != '\n') || x == 0x7F) __builtin_trap();
    size_t i = 0;
    while (i < e.text.size()) {
        int32_t cp;
        if (!utf8::next(e.text, i, cp)) __builtin_trap();
    }
    if (!e.sender_alnum) {
        for (char x : e.number)
            if (!((x >= '0' && x <= '9') || x == '+' || x == '*' || x == '#')) __builtin_trap();
    }
}

const char* kUrcs[] = {
    "RING", "NO CARRIER", "BUSY", "NO ANSWER", "VOICE CALL: BEGIN", "VOICE CALL: END: 000017", "OK", "ERROR",
    "+SIMCARD: NOT AVAILABLE", "+CPIN: READY", "+CREG: 2", "+CEREG: 1", "+CEREG: 0", "+CTZV: +4",
    "+CTZV: +4,26/11/25,09:00:00,0",
};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    fake::Rig r;
    if (!r.bootToIdle()) __builtin_trap();
    Input in{data, size};
    size_t checked = 0, events = 0;
    int guard = 0;
    while (in.more() && ++guard < 400) {
        const uint8_t op = in.u8();
        switch (op % 15) {
            case 0: r.feed(in.bytes(96)); break;
            case 1: r.feed(L(kUrcs[in.u8() % (sizeof kUrcs / sizeof kUrcs[0])])); break;
            case 2: r.feed(L("+CMTI: \"SM\"," + std::to_string(in.u8()))); break;
            case 3: {  // a CMGR/CMGL answer with a fuzzed PDU, for the next read
                const std::string pdu = in.hex(80);
                const int len = in.u8();
                const std::string idx = std::to_string(in.u8() % 8);
                r.resp["AT+CMGR=" + idx] = L("+CMGR: 0,," + std::to_string(len)) + L(pdu) + L("OK");
                r.resp["AT+CMGL=4"] = L("+CMGL: " + idx + ",0,," + std::to_string(len)) + L(pdu) + L("OK");
                break;
            }
            case 4: r.step(10u * (1u + in.u8()), 10); break;
            case 5: r.step(60000u * (1u + in.u8() % 12), 1000); break;
            case 6: r.m->dial(in.bytes(40)); break;
            case 7: r.m->answer(); break;
            case 8: r.m->hangUp(); break;
            case 9: r.m->sendDtmf(static_cast<char>(in.u8())); break;
            case 10: r.m->sendSms(in.bytes(20), in.bytes(200), in.u8()); break;
            case 11: r.sms.ok = !r.sms.ok; break;
            case 12: r.m->onRingIndicator(); break;
            case 13: r.feed(L("+CLIP: \"" + in.bytes(40) + "\",145,,,,0")); break;
            case 14: {  // a cell broadcast page: header length fuzzed, PDU from the input (often 88 octets)
                const int len = (in.u8() & 1) ? 88 : in.u8();
                std::string pdu = in.hex(88);
                r.feed(L("+CBM: " + std::to_string(len)) + L(pdu));
                break;
            }
        }
        r.serve();
        for (; checked < r.uart.cmds.size(); ++checked) checkCommand(r.uart.cmds[checked]);
        for (; events < r.events.ev.size(); ++events) checkEvent(r.events.ev[events]);
    }
    return 0;
}
