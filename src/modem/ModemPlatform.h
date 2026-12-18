// ModemPlatform — what the portable telephony core (bothy::modem::Modem) needs from the outside world.
//
// The core is plain C++17: no Arduino, no ESP-IDF, no LVGL. The firmware implements these interfaces on top of
// UART1 (GPIO10/11), DTR (GPIO8), RI (GPIO7) and the XL9555 expander; the host tests implement them with fakes.
// Pins and expander bits live in the firmware (docs/01-hardware-tdeck-pro.md), never here.
//
// Threading: every call into Modem (onBytes, onRingIndicator, tick, the UI requests) must come from ONE task, the
// modem task that owns UART1, RI and DTR (AGENTS.md "telephony module"). The interfaces below are called back
// from inside those calls, on the same task.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace bothy::modem {

// UART side. Bytes from the modem are pushed into Modem::onBytes() by the firmware (UART RX ISR/driver → modem task).
class ModemTransport {
public:
    virtual ~ModemTransport() = default;
    // Write bytes to the modem UART (TX). Must not block for long; a short blocking write is fine.
    virtual void write(const uint8_t* data, size_t len) = 0;
    // DTR line (GPIO8 through the level shifter). HIGH + AT+CSCLK=1 lets the modem sleep; LOW wakes it
    // (docs/02 "Sleep and wake").
    virtual void setDtr(bool high) = 0;
    // Called once AT+CMUX=0 answered OK (only with ModemConfig::cmux, D24): from now on the UART carries 27.010
    // frames. The transport opens the DLCIs and routes write()/onBytes() through the AT DLCI. Return false if it
    // cannot (the core then stops and reports an error: the modem is already in multiplexer mode).
    virtual bool enterMux() { return false; }
};

// Monotonic milliseconds. Wraps after ~49 days; the core only uses differences.
class ModemClock {
public:
    virtual ~ModemClock() = default;
    virtual uint32_t nowMs() = 0;
};

// Board power and audio routing (XL9555 on the T-Deck Pro, docs/01 and docs/02).
class ModemBoard {
public:
    virtual ~ModemBoard() = default;
    virtual void setPowerRail(bool on) = 0;     // modem rail (XL9555 P00 on the reference board)
    virtual void setPowerKey(bool pressed) = 0; // PWRKEY transistor (XL9555 P10 on the reference board), pressed = HIGH
    // Call audio path on/off: on the reference board P12 HIGH (speaker switch to modem) + P06 HIGH (amplifier); off restores
    // what was there before. The core only says when.
    virtual void setCallAudio(bool on) = 0;
};

// One received SMS, decoded (and reassembled if it was concatenated), ready for the SD card.
struct StoredSms {
    std::string sender;        // phone number ([0-9+*#a-c]) or, when sender_alnum, the alphanumeric sender (UTF-8)
    bool sender_alnum = false;
    std::string text;          // well-formed UTF-8 as decoded (not display-sanitised; use sanitizeForDisplay)
    int64_t sent_utc = 0;      // service-centre time stamp as unix seconds, 0 if absent/invalid
    int16_t tz_quarters = 0;   // the time stamp's zone in quarters of an hour
    uint8_t parts_total = 1;
    uint8_t parts_present = 1;
    bool incomplete = false;   // concatenated message with missing parts ("[...]" marks the gaps)
    bool binary = false;       // 8-bit data SMS: `text` is empty, `data` holds the payload
    bool undecodable = false;  // the PDU failed validation: `raw_pdu_hex` holds it, `text` is empty
    bool flash = false;        // message class 0 ("flash SMS")
    std::string data;          // 8-bit payload bytes (binary SMS)
    std::string raw_pdu_hex;   // only for undecodable messages (forensics); hex digits only
    uint64_t dedup_key = 0;    // stable hash of the PDU(s): the same SMS re-read from the SIM gets the same key
};

// SD-card SMS store (D14: store on SD, then delete from the SIM). The core calls store() and issues
// AT+CMGD=<index> only if it returned true. A store must therefore return true only when the message is durable
// (written and flushed). It should drop a message whose dedup_key it already holds and still return true: if
// power is lost between store() and AT+CMGD, the same SMS is read again from the SIM at the next sweep.
class SmsStore {
public:
    virtual ~SmsStore() = default;
    virtual bool store(const StoredSms& sms) = 0;
};

// Persistent digest of the SIM identity (ICCID + IMSI), for the SIM-change alarm (docs/13 §9).
struct SimDigest {
    uint8_t bytes[32] = {};
};
class SimIdentityStore {
public:
    virtual ~SimIdentityStore() = default;
    virtual bool load(SimDigest& out) = 0;  // false: nothing stored yet
    virtual bool save(const SimDigest& d) = 0;
};

// Optional diagnostics. The core never passes phone numbers or SMS text here; raw AT lines (which can contain
// both) are passed only when ModemConfig::at_trace is set (AGENTS.md: AT tracing behind a flag, off by default).
class ModemLogger {
public:
    virtual ~ModemLogger() = default;
    virtual void log(const char* tag, const char* message) = 0;
};

}  // namespace bothy::modem
