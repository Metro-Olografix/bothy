// Fakes for the telephony core: UART, clock, board, SD store, SIM store, event sink — and Rig, a scripted modem.
//
// Rig answers each command line the core writes with a canned response. The defaults are the examples of the
// A76XX AT Command Manual V1.09 (section noted per entry) or, where the manual has none, what Meck/LilyGO see on
// this board; tests override entries or install a hook. Responses are fed after write() returns (never from inside
// it), as the firmware's UART task would.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ModemCore.h"

namespace fake {

using namespace bothy::modem;

// "\r\nOK\r\n"-framed lines.
inline std::string L(const std::string& line) { return "\r\n" + line + "\r\n"; }

struct Trace {
    std::vector<std::string> ev;
    long find(const std::string& s, size_t from = 0) const {
        for (size_t i = from; i < ev.size(); ++i)
            if (ev[i] == s) return static_cast<long>(i);
        return -1;
    }
};

struct Clock : ModemClock {
    uint32_t t = 0;
    uint32_t nowMs() override { return t; }
};

struct Uart : ModemTransport {
    Trace* tr = nullptr;
    Clock* clk = nullptr;
    std::vector<std::string> cmds;  // lines split on CR; "...^Z" = PDU sent after the prompt; "<ESC>" = cancel
    std::string partial;
    bool dtr = false;
    bool in_write = false;
    int mux_entered = 0;     // enterMux() calls (D24)
    bool mux_ok = true;      // what enterMux() returns
    bool enterMux() override {
        ++mux_entered;
        return mux_ok;
    }
    void write(const uint8_t* d, size_t n) override {
        in_write = true;
        for (size_t i = 0; i < n; ++i) {
            const char c = static_cast<char>(d[i]);
            if (c == '\r' || c == 0x1A || c == 0x1B) {
                std::string line = partial + (c == 0x1A ? "^Z" : c == 0x1B ? "<ESC>" : "");
                partial.clear();
                cmds.push_back(line);
                if (tr) tr->ev.push_back("TX " + line);
            } else {
                partial += c;
            }
        }
        in_write = false;
    }
    void setDtr(bool high) override {
        dtr = high;
        if (tr) tr->ev.push_back(high ? "DTR HIGH" : "DTR LOW");
    }
};

struct Board : ModemBoard {
    Trace* tr = nullptr;
    Clock* clk = nullptr;
    bool rail = false, key = false, audio = false;
    int pulses = 0;
    uint32_t key_down_at = 0, last_pulse_ms = 0;
    void setPowerRail(bool on) override {
        rail = on;
        if (tr) tr->ev.push_back(on ? "RAIL ON" : "RAIL OFF");
    }
    void setPowerKey(bool pressed) override {
        if (pressed && !key) key_down_at = clk ? clk->t : 0;
        if (!pressed && key) {
            ++pulses;
            last_pulse_ms = (clk ? clk->t : 0) - key_down_at;
        }
        key = pressed;
        if (tr) tr->ev.push_back(pressed ? "KEY HIGH" : "KEY LOW");
    }
    void setCallAudio(bool on) override {
        audio = on;
        if (tr) tr->ev.push_back(on ? "AUDIO ON" : "AUDIO OFF");
    }
};

struct SmsDb : SmsStore {
    Trace* tr = nullptr;
    bool ok = true;
    int calls = 0;
    std::vector<StoredSms> stored;
    bool store(const StoredSms& s) override {
        ++calls;
        if (tr) tr->ev.push_back(ok ? "STORE" : "STORE FAILED");
        if (!ok) return false;
        for (const StoredSms& e : stored)
            if (e.dedup_key == s.dedup_key) return true;  // as the contract asks: dedup, still durable
        stored.push_back(s);
        return true;
    }
};

struct SimDb : SimIdentityStore {
    bool has = false;
    SimDigest d;
    int saves = 0;
    bool load(SimDigest& out) override {
        if (!has) return false;
        out = d;
        return true;
    }
    bool save(const SimDigest& in) override {
        d = in;
        has = true;
        ++saves;
        return true;
    }
};

struct Events : ModemEventSink {
    std::vector<ModemEvent> ev;
    void onModemEvent(const ModemEvent& e) override { ev.push_back(e); }
    std::vector<ModemEvent> of(ModemEvent::Type t) const {
        std::vector<ModemEvent> r;
        for (const ModemEvent& e : ev)
            if (e.type == t) r.push_back(e);
        return r;
    }
    bool hasWarning(Warning w) const {
        for (const ModemEvent& e : ev)
            if (e.type == ModemEvent::Type::Warning && e.warning == w) return true;
        return false;
    }
};

struct Rig {
    Trace tr;
    Clock clock;
    Uart uart;
    Board board;
    SmsDb sms;
    SimDb own_sim;
    SimDb* sim = &own_sim;
    Events events;
    ModemConfig cfg;
    std::unique_ptr<Modem> m;
    std::map<std::string, std::string> resp;
    std::function<std::optional<std::string>(const std::string&)> hook;
    bool powered = true;       // answers at all
    bool needs_pwrkey = false; // answers only after a PWRKEY pulse
    bool echo = false;         // echo every command line (as before ATE0)
    size_t served = 0;

    explicit Rig(SimDb* shared_sim = nullptr, ModemConfig c = ModemConfig{}) : cfg(c) {
        if (shared_sim) sim = shared_sim;
        uart.tr = &tr;
        uart.clk = &clock;
        board.tr = &tr;
        board.clk = &clock;
        sms.tr = &tr;
        clock.t = 1000;
        resp = {
            {"AT", L("OK")},
            {"ATE0", L("OK")},
            {"AT+CMEE=1", L("OK")},
            {"AT+CGMM", L("A7600E") + L("OK")},                                // §2.2.17 example
            {"AT+CPIN?", L("+CPIN: READY") + L("OK")},                         // §6.2.2 example
            {"AT+CICCID", L("+ICCID: 89860318760238610932") + L("OK")},        // §6.2.1 example
            {"AT+CIMI", L("460010222028133") + L("OK")},                       // §6.2.5 example
            {"AT+CMGF?", L("+CMGF: 0") + L("OK")},                             // §9.2.3 example
            {"AT+CNMI?", L("+CNMI: 2,1,0,0,0") + L("OK")},                     // §9.2.9 example
            {"AT+CLIP?", L("+CLIP: 1,1") + L("OK")},                           // §7.2.10 example
            {"AT+CTZU?", L("+CTZU: 0") + L("OK")},                             // §4.2.12 example (factory 0)
            {"AT+CSCB?", L("+CSCB: 1,\"\",\"\"") + L("OK")},                   // §9.2.5 example
            {"AT+CPMS?", L("+CPMS: \"SM\", 0, 50,\"SM\", 0, 50,\"SM\", 0, 50") + L("OK")},  // §9.2.2 shape
            {"AT+CLVL=?", L("+CLVL: (0-5)") + L("OK")},                        // assumed (not in V1.09)
            {"AT+CREG?", L("+CREG: 0,1") + L("OK")},                           // §4.2.1 example
            {"AT+CEREG?", L("+CEREG: 0,1") + L("OK")},                         // §5.2.2 example
            {"AT+COPS?", L("+COPS: 0,2,\"46001\",7") + L("OK")},               // §4.2.2 example
            {"AT+CSQ", L("+CSQ: 31,99") + L("OK")},                            // §3.2.2 example
            {"AT+CCLK?", L("+CCLK: \"26/11/25,10:00:00+04\"") + L("OK")},      // §3.2.10 format
            {"AT+CMGL=4", L("OK")},
            {"AT+CLCC", L("OK")},                                              // §7.2.6: no calls → just OK
            {"AT+CPOF", L("OK")},                                              // §3.2.5 example
        };
        m = std::make_unique<Modem>(ModemDeps{uart, clock, board, sms, *sim, events, nullptr}, cfg);
    }

    void feed(const std::string& bytes) { m->onBytes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()); }

    std::string answerFor(const std::string& cmd) {
        if (hook) {
            if (auto r = hook(cmd)) return *r;
        }
        if (!powered || !board.rail) return "";
        if (needs_pwrkey && board.pulses == 0) return "";
        auto it = resp.find(cmd);
        if (it != resp.end()) return it->second;
        if (cmd.size() >= 2 && cmd.compare(cmd.size() - 2, 2, "^Z") == 0) return "";  // PDU: set per test
        return L("OK");
    }

    // Answer every command written since the last call (and those the answers trigger).
    void serve() {
        while (served < uart.cmds.size()) {
            const std::string cmd = uart.cmds[served++];
            std::string r = answerFor(cmd);
            if (echo && !r.empty() && cmd.find("^Z") == std::string::npos && cmd != "<ESC>") r = cmd + "\r" + r;
            if (!r.empty()) feed(r);
        }
    }

    void step(uint32_t ms, uint32_t dt = 10) {
        for (uint32_t t = 0; t < ms; t += dt) {
            clock.t += dt;
            m->tick();
            serve();
        }
    }

    bool bootToIdle(uint32_t max_ms = 20000) {
        m->start();
        for (uint32_t t = 0; t < max_ms && m->state() != ModemState::Idle; t += 100) step(100);
        step(100);
        return m->state() == ModemState::Idle;
    }

    std::vector<std::string> cmdsFrom(size_t mark) const {
        return std::vector<std::string>(uart.cmds.begin() + static_cast<long>(mark), uart.cmds.end());
    }

    // Owner rules that must hold in every transcript (docs/16 D14, D15; AGENTS.md NV writes).
    bool forbiddenSeen(std::string* which = nullptr) const {
        for (const std::string& c : uart.cmds) {
            const bool bad = c.rfind("AT+CNMP", 0) == 0 || c.rfind("AT+CPIN=", 0) == 0 || c.rfind("AT+CLCK", 0) == 0 ||
                             c.rfind("AT*PROD", 0) == 0 || c.rfind("AT+IPREX", 0) == 0 || c.rfind("AT+CPMS=", 0) == 0 ||
                             c.rfind("AT+CSCA=", 0) == 0 || c.rfind("AT+CCLK=", 0) == 0 ||
                             (c.rfind("AT+CMGD=", 0) == 0 && c.find(',') != std::string::npos);
            if (bad) {
                if (which) *which = c;
                return true;
            }
        }
        return false;
    }
};

}  // namespace fake
