// Telephony — see Telephony.h. Init order and pins mirror test_modem (docs/09, run on the device 2026-12-08) and the
// LilyGO factory firmware's power sequence (docs/02), which the core implements.
#include "app/Telephony.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <SD.h>

#include <cctype>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ModemCmux.h"
#include "app/DataLink.h"
#include "app/PowerManager.h"
#include "ModemCore.h"
#include "ModemDataCheck.h"
#include "config/BoardConfig.h"
#include "hal/SharedSPIBus.h"
#include "hal/Xl9555.h"

namespace bothy::fw::phone {
namespace {

// DTR level (power log, D38): HIGH = the modem may sleep (AT+CSCLK=1), LOW = held awake.
std::atomic<bool> dtrHigh{false};
std::atomic<bool> dialingNow{false};  // Uart::dialing(), for the data policy (UI task)


using namespace bothy::modem;

// D24 LTE data link: the UART goes into the 27.010 multiplexer during the modem's base init.
#ifndef BOTHY_LTE_DATA
#define BOTHY_LTE_DATA 1
#endif

// ---------------------------------------------------------------- platform for the core (modem task only)

// DLCI plan (A76XX AT manual §10.2.8: four virtual ports, all AT ports by default): 1 = AT for the core, 2 = PPP.
constexpr uint8_t kAtDlci = 1, kDataDlci = 2;

Modem* theModem = nullptr;  // set by taskMain; the mux sink feeds it

// The amplifier (P06) has two users: a cellular call (modem task) and the ES8311 speaker path of voice notes
// (voice / UI tasks). The call owns it while it lasts: a voice note that ends must not switch the speaker off
// under a 112 call, which is speakerphone only (review 2026-12-09).
std::mutex audioMtx;
bool callAudioOn = false, noteSpeakerOn = false;

class Uart final : public ModemTransport, public Cmux::Sink {
public:
    // Idle = the modem has answered on the data DLCI since the last session: a dial may start. Check = asking it.
    enum class Data : uint8_t { Idle, Dialing, Ppp, Command, Dns, Closing, Check };

    void write(const uint8_t* data, size_t len) override {
        if (!mux_) {
            Serial1.write(data, len);
        } else if (open_ & (1u << kAtDlci)) {
            std::lock_guard<std::mutex> g(tx_);
            cmux_.send(kAtDlci, data, len);
        } else {
            pending_.insert(pending_.end(), data, data + len);  // until the AT DLCI answered UA
        }
    }
    void setDtr(bool high) override {
        digitalWrite(MODEM_DTR, high ? HIGH : LOW);
        dtrHigh.store(high);
    }
    bool enterMux() override {
        mux_ = true;
        open_ = 0;
        pending_.clear();
        cmux_.reset();
        std::lock_guard<std::mutex> g(tx_);
        cmux_.sabm(0);  // control channel first (TS 27.010 §5.4.1)
        cmux_.sabm(kAtDlci);
        cmux_.sabm(kDataDlci);
        Serial.println("[modem] CMUX on: opening DLCI 0, 1 (AT), 2 (data)");
        return true;
    }
    void leaveMux() {  // the modem lost power: its multiplexer is gone too
        if (mux_) Serial.println("[modem] CMUX off (modem rail off)");
        if (data_ == Data::Ppp) datalink::stop();
        datalink::closeDone();  // nobody is left to answer the LCP Terminate
        data_ = Data::Idle;
        redial_ = cancel_ = unproven_ = skip_dns_ = reopening_ = restart_ = false;
        mux_ = false;
        open_ = 0;
        pending_.clear();
        cmux_.reset();
    }
    void rx(const uint8_t* data, size_t len) {
        if (mux_) cmux_.feed(data, len);
        else if (theModem) theModem->onBytes(data, len);
    }
    void stats() {
        if (!mux_) return;
        Serial.printf("[modem] CMUX frames ok %lu bad %lu short-fcs %lu, data DLCI %u bytes in %lu, open 0x%02x\n",
                      (unsigned long)cmux_.goodFrames(), (unsigned long)cmux_.badFrames(),
                      (unsigned long)cmux_.shortFcsFrames(), unsigned(kDataDlci), (unsigned long)data_in_,
                      unsigned(open_));
    }

    void onCmuxData(uint8_t dlci, const uint8_t* data, size_t len) override {
        if (dlci == kAtDlci) {
            if (theModem) theModem->onBytes(data, len);
        } else if (dlci == kDataDlci) {
            data_in_ += len;
            onDataDlci(data, len);
        } else {
            other_in_ += len;
        }
    }
    void onCmuxControl(uint8_t dlci, uint8_t type) override {
        if (reopening_ && dlci == kDataDlci && (type == Cmux::kUa || type == Cmux::kDm)) {
            reopening_ = false;  // answer to DISC (DM = it was closed already): open it again
            std::lock_guard<std::mutex> g(tx_);
            cmux_.sabm(kDataDlci);
            return;
        }
        if (type == Cmux::kUa && dlci < 8) {
            open_ |= uint8_t(1u << dlci);
            Serial.printf("[modem] CMUX DLCI %u open\n", unsigned(dlci));
            if (dlci == kDataDlci) check_.reopened();
            if (dlci == kAtDlci && !pending_.empty()) {
                std::lock_guard<std::mutex> g(tx_);
                cmux_.send(kAtDlci, pending_.data(), pending_.size());
                pending_.clear();
            }
        } else if (type == Cmux::kDm) {
            Serial.printf("[modem] CMUX DLCI %u refused (DM)\n", unsigned(dlci));
        }
    }

    // ---- data DLCI (D24): ATD*99# on it, then PPP. The LTE attach's default bearer (context 1, APN given by the
    // network) is used; `apn <name>` can set context 1 (NV write, owner-approved). The modem must be held awake
    // (Modem::holdAwake, DTR LOW) while this DLCI is used: asleep it ignores input on every DLCI (2026-12-08).
    bool dataUp(bool registered) {
        // The previous session is still closing, or the modem has not answered since: dial as soon as it has.
        if (data_ == Data::Closing || data_ == Data::Check) {
            redial_ = true;
            return true;
        }
        if (data_ == Data::Dns || data_ == Data::Dialing) {  // wanted again before the cancelled dial ended
            cancel_ = false;
            return true;
        }
        if (!mux_ || !(open_ & (1u << kDataDlci))) {
            Serial.println("[lte] data refused: the modem's data channel is not open");
            return false;
        }
        if (data_ != Data::Idle) return false;
        if (!registered) {
            Serial.println("[lte] data refused: not registered");
            return false;
        }
        if (!datalink::init()) {
            Serial.println("[lte] esp_netif PPP init failed");
            return false;
        }
        datalink::setModemDns(0, 0);  // resolvers of an earlier session or network must not survive this attempt
        if (unproven_) {  // an earlier check failed and the modem was not restarted
            redial_ = true;
            check();
            return true;
        }
        if (skip_dns_) {  // the DNS query got no answer, but an AT after it did
            skip_dns_ = cancel_ = false;
            dial();
            return true;
        }
        // The modem gives no DNS in IPCP (seen 2026-12-08: PPP up with DNS 0.0.0.0, every lookup EAI_FAIL), and
        // AT+CDNSCFG? (A76XX manual V1.09 §15.2.20) only shows the modem stack's own, unset (0.0.0.0) resolvers.
        // So read the default bearer's DNS with AT+CGCONTRDP (3GPP TS 27.007 §10.1.23, read-only; not in SIMCom's
        // manual, so checked at runtime: any final result will do, and it also proves command mode; without one the
        // modem is asked with a plain AT before the dial goes ahead.
        static const char kDns[] = "AT+CGCONTRDP\r";
        line_.clear();
        dns_text_.clear();
        data_ = Data::Dns;
        cancel_ = false;
        dial_at_ = millis();
        std::lock_guard<std::mutex> g(tx_);
        cmux_.send(kDataDlci, reinterpret_cast<const uint8_t*>(kDns), sizeof kDns - 1);
        return true;
    }
    // Data call on PDP context 1: SIMCom A76XX Linux USB Application Note V1.00 (references/_txt, line 431) and
    // esp_modem set_data_mode() (esp_modem_command_library.cpp:299-303). Called with tx_ not held.
    void dial() {
        static const char kDial[] = "ATD*99#\r";
        line_.clear();
        data_ = Data::Dialing;
        dial_at_ = millis();
        std::lock_guard<std::mutex> g(tx_);
        cmux_.send(kDataDlci, reinterpret_cast<const uint8_t*>(kDial), sizeof kDial - 1);
        Serial.println("[lte] dialling the data DLCI");
    }
    // DNS from "+CGCONTRDP: <cid>,<bearer>,<apn>,<local addr.mask>,<gw>,<DNS prim>,<DNS sec>,..." (TS 27.007
    // §10.1.23), one line per active context: the first line that carries an IPv4 DNS wins (on TIM 2026-12-08 the
    // first line, cid 1, had empty gateway and DNS fields). The APN and the local address are never logged (the
    // address identifies the subscriber); the cid and the fields from the gateway on are, for bring-up.
    void takeDns() {
        uint32_t found[2] = {0, 0};
        int n = 0, lines = 0;
        for (size_t at = dns_text_.find("+CGCONTRDP:"); at != std::string::npos && n == 0;
             at = dns_text_.find("+CGCONTRDP:", at + 1)) {
            ++lines;
            std::vector<std::string> f(1);
            size_t i = at + 11;
            while (i < dns_text_.size() && dns_text_[i] == ' ') ++i;  // after the colon
            // The response line ends where onDataDlci put a space for its CR/LF.
            for (; i < dns_text_.size() && dns_text_[i] != ' ' && f.size() < 12; ++i) {
                const char c = dns_text_[i];
                if (c == ',') f.emplace_back();
                else if (c != '"') f.back() += c;
            }
            std::string tail;
            for (size_t k = 4; k < f.size(); ++k) tail += (k > 4 ? "," : "") + f[k];
            Serial.printf("[lte] CGCONTRDP cid %s: \"%s\"\n", f[0].c_str(), tail.c_str());
            for (int k = 5; k <= 6 && k < int(f.size()); ++k) {
                unsigned a, b, c, d;
                int used = 0;
                if (std::sscanf(f[k].c_str(), "%3u.%3u.%3u.%3u%n", &a, &b, &c, &d, &used) == 4 &&
                    used == int(f[k].size()) && a < 256 && b < 256 && c < 256 && d < 256) {
                    const uint32_t addr = a | (b << 8) | (c << 16) | (uint32_t(d) << 24);  // network order (lwIP)
                    if (addr) found[n++] = addr;
                }
            }
        }
        datalink::setModemDns(found[0], found[1]);
        Serial.printf("[lte] AT+CGCONTRDP: %d line(s), %d IPv4 resolver(s)\n", lines, n);
    }

    // AT+CGDCONT on the data DLCI while it is in command mode (the write is an NV write, AUTO_SAVE: approved by the
    // owner 2026-12-08, not needed with TIM, whose default bearer works). Syntax: A76XX AT Command Manual, AT+CGDCONT (references/_txt).
    // `apn` empty = read only (AT+CGDCONT?). The APN is not sensitive; the response lines are logged.
    bool pdpCommand(const std::string& apn) {
        if (!mux_ || !(open_ & (1u << kDataDlci)) || data_ != Data::Idle) return false;
        const std::string cmd = apn.empty() ? "AT+CGDCONT?\r" : "AT+CGDCONT=1,\"IP\",\"" + apn + "\"\r";
        line_.clear();
        data_ = Data::Command;
        dial_at_ = millis();
        std::lock_guard<std::mutex> g(tx_);
        cmux_.send(kDataDlci, reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size());
        Serial.printf("[lte] %s\n", apn.empty() ? "reading PDP contexts" : ("setting APN of context 1 to " + apn).c_str());
        return true;
    }
    void dataDown() {
        redial_ = false;
        if (data_ == Data::Closing) return;
        if (data_ == Data::Dns || data_ == Data::Dialing) {
            // The modem will still answer. Forgetting the dial here would leave the DLCI in PPP mode after a late
            // CONNECT; the answer is awaited, and a CONNECT is closed at once (startPpp).
            if (!cancel_) Serial.println("[lte] dial cancelled");
            cancel_ = true;
            return;
        }
        if (data_ == Data::Ppp) {
            datalink::stop();
            if (datalink::closing()) {  // keep the DLCI on PPP until lwIP and the modem agreed on the close
                data_ = Data::Closing;
                dial_at_ = millis();
                return;
            }
            check();
            return;
        }
        // Command and Check end by themselves, with the modem's answer.
    }
    // True once after a close during which the link was asked for again: the task dials (it knows `registered`).
    bool takeRedial() {
        const bool r = redial_ && data_ == Data::Idle;
        if (r) redial_ = false;
        return r;
    }
    void dataTick(bool in_call) {
        if (data_ == Data::Dialing && millis() - dial_at_ > 30000) {
            Serial.println("[lte] no CONNECT within 30 s");
            check();
        }
        if (data_ == Data::Dns && millis() - dial_at_ > 10000) {
            Serial.println("[lte] no answer to AT+CGCONTRDP within 10 s");
            redial_ = skip_dns_ = !cancel_;
            check();
        }
        if (data_ == Data::Command && millis() - dial_at_ > 10000) {
            Serial.println("[lte] no answer to AT+CGDCONT within 10 s");
            check();
        }
        // LCP Terminate is answered within a second; lwIP gives up after two tries of 6 s.
        if (data_ == Data::Closing && (!datalink::closing() || millis() - dial_at_ > 15000)) {
            if (datalink::closing()) Serial.println("[lte] PPP close not confirmed within 15 s");
            datalink::closeDone();
            check();
        }
        if (data_ == Data::Ppp && datalink::state() != datalink::State::Up &&
            datalink::state() != datalink::State::Starting) {
            check();  // PPP ended, or lwIP refused to start it
        }
        if (data_ == Data::Check) checkTick(in_call);
    }
    // True once when the modem has to be restarted to get the data DLCI back.
    bool takeRestart() {
        const bool r = restart_;
        restart_ = false;
        return r;
    }
    Data data() const { return data_; }
    bool dialing() const { return redial_ || ((data_ == Data::Dns || data_ == Data::Dialing) && !cancel_); }

private:
    void sendAt(const char* text) {
        std::lock_guard<std::mutex> g(tx_);
        cmux_.send(kDataDlci, reinterpret_cast<const uint8_t*>(text), std::strlen(text));
    }
    // The dial or the session is over on our side; the modem has yet to show that it is on its side too.
    void check() {
        line_.clear();
        data_ = Data::Check;
        check_.begin(millis());
    }
    void checkTick(bool in_call) {
        using Act = DataModeCheck::Act;
        switch (check_.tick(millis(), in_call)) {
            case Act::None: break;
            case Act::At: sendAt("AT\r"); break;
            case Act::Escape:
                Serial.println("[lte] data DLCI silent: still in data mode? Sending +++ and ATH");
                sendAt("+++");
                break;
            case Act::Hangup:
                line_.clear();
                sendAt("ATH\r");
                break;
            case Act::Reopen: {
                Serial.println("[lte] data DLCI still silent: closing and opening it again");
                open_ &= uint8_t(~(1u << kDataDlci));
                reopening_ = true;
                std::lock_guard<std::mutex> g(tx_);
                cmux_.disc(kDataDlci);
                break;
            }
            case Act::Confirmed:
                unproven_ = false;
                data_ = Data::Idle;
                break;
            case Act::Failed:
                // No dial until the modem answers. At most one restart in 30 minutes: it also takes the modem off
                // the network for a while.
                unproven_ = true;
                redial_ = skip_dns_ = reopening_ = false;
                open_ |= uint8_t(1u << kDataDlci);  // so that a later dataUp() asks again instead of being refused
                data_ = Data::Idle;
                restart_ = !restarted_at_ || millis() - restarted_at_ >= 30u * 60000u;
                if (restart_) restarted_at_ = millis() | 1;
                Serial.printf("[lte] data DLCI lost%s\n", restart_ ? ": restarting the modem" : "; no dial until it answers");
                break;
        }
    }
    // CONNECT: the DLCI carries PPP from here on. If nobody wants the link any more, PPP is started all the same and
    // closed at once: its LCP Terminate is what takes the modem back to command mode (as in `lte down`).
    void startPpp(const uint8_t* rest, size_t len, bool wanted) {
        data_ = Data::Ppp;
        redial_ = skip_dns_ = unproven_ = false;  // this session is the one that was asked for
        Serial.println(wanted ? "[lte] CONNECT: starting PPP" : "[lte] CONNECT after the dial was given up: closing");
        datalink::start([this](const uint8_t* p, size_t n) {
            const Data now = data_.load();
            if (now != Data::Ppp && now != Data::Closing) return;  // AT text is on the DLCI again
            std::lock_guard<std::mutex> g(tx_);  // lwIP's task: serialise with the AT DLCI
            cmux_.send(kDataDlci, p, n);
        });
        if (len) datalink::input(rest, len);  // bytes after CONNECT in the same frame are already PPP
        if (!wanted) dataDown();
    }
    void onDataDlci(const uint8_t* d, size_t n) {
        if (data_ == Data::Ppp || data_ == Data::Closing) {
            datalink::input(d, n);
            return;
        }
        for (size_t i = 0; i < n; ++i) {  // AT text on the data DLCI: wait for the dial result
            const char c = char(d[i]);
            if (c != '\n' && c != '\r') {
                if (line_.size() < 64) line_ += c;
                if (data_ == Data::Dns && dns_text_.size() < 256) dns_text_ += c;
                continue;
            }
            if (data_ == Data::Dns && dns_text_.size() < 256) dns_text_ += ' ';
            if (line_.empty()) continue;
            if (data_ == Data::Dns) {
                if (line_ == "OK" || line_ == "ERROR" || line_.rfind("+CME ERROR", 0) == 0) {
                    takeDns();
                    line_.clear();
                    if (cancel_) data_ = Data::Idle;
                    else dial();
                }
                line_.clear();
                continue;
            }
            if (data_ == Data::Command) {
                // +CGDCONT lines carry the context's address (it identifies the subscriber): logged up to the APN.
                std::string shown = line_;
                if (shown.rfind("+CGDCONT:", 0) == 0) {
                    size_t commas = 0, cut = std::string::npos;
                    for (size_t j = 0; j < shown.size(); ++j)
                        if (shown[j] == ',' && ++commas == 3) {
                            cut = j;
                            break;
                        }
                    if (cut != std::string::npos) shown = shown.substr(0, cut) + ",<address hidden>,...";
                }
                Serial.printf("[lte] < %s\n", shown.c_str());
                if (line_ == "OK" || line_ == "ERROR" || line_.rfind("+CME ERROR", 0) == 0) data_ = Data::Idle;
            } else if (line_.rfind("CONNECT", 0) == 0) {  // also late, while Check or Idle
                line_.clear();
                startPpp(d + i + 1, n - i - 1, dialing());
                return;
            } else if (data_ == Data::Check) {
                if (line_ == "OK") check_.onFinal(true);
                else if (line_ == "ERROR" || line_ == "NO CARRIER" || line_.rfind("+CME ERROR", 0) == 0) check_.onFinal(false);
            } else if (data_ == Data::Dialing) {
                if (line_ == "NO CARRIER" || line_ == "ERROR" || line_.rfind("+CME ERROR", 0) == 0) {
                    Serial.printf("[lte] dial failed: %s\n", line_.c_str());
                    data_ = Data::Idle;
                }
            }
            line_.clear();
        }
    }

    Cmux cmux_{[](const uint8_t* d, size_t n) { Serial1.write(d, n); }, *this};
    std::mutex tx_;  // one whole CMUX frame at a time: the AT DLCI (modem task) and PPP (lwIP task) both send
    std::atomic<Data> data_{Data::Idle};  // written by the modem task; lwIP's task reads it in the PPP writer
    DataModeCheck check_;
    bool unproven_ = false;   // the check failed: the modem must answer before the next dial
    bool skip_dns_ = false;   // dial without asking for the bearer's DNS again
    bool reopening_ = false;  // DISC sent on the data DLCI
    bool restart_ = false;
    uint32_t restarted_at_ = 0;  // 0 = never
    std::string line_;
    std::string dns_text_;  // AT+CGCONTRDP answer, collected until OK
    bool redial_ = false;   // dataUp() arrived while Closing or Check
    bool cancel_ = false;   // dataDown() arrived while Dns or Dialing
    uint32_t dial_at_ = 0;
    bool mux_ = false;
    uint8_t open_ = 0;
    std::vector<uint8_t> pending_;
    uint32_t data_in_ = 0, other_in_ = 0;
};

class Clock final : public ModemClock {
public:
    uint32_t nowMs() override { return millis(); }
};

class Board final : public ModemBoard {
public:
    Board(hal::Xl9555& io, Uart& uart) : io_(io), uart_(uart) {}
    void setPowerRail(bool on) override {
        if (!on) uart_.leaveMux();
        io_.set(XL9555_MODEM_EN, on);
    }
    void setPowerKey(bool pressed) override { io_.set(XL9555_MODEM_PWRKEY, pressed); }
    // Speakerphone only (AGENTS.md): P12 HIGH routes the modem to the speaker, P06 HIGH enables the amplifier.
    // Off restores the defaults of expanderSafeDefaults (ES8311 route, amplifier off).
    void setCallAudio(bool on) override {
        std::lock_guard<std::mutex> g(audioMtx);
        callAudioOn = on;
        io_.set(XL9555_AUDIO_SEL, on);
        io_.set(XL9555_AMP_EN, on || noteSpeakerOn);  // after a call a playing voice note keeps the speaker
    }

private:
    hal::Xl9555& io_;
    Uart& uart_;
};

// D14: each SMS is appended to SD_PATH_SMS "/inbox.jsonl" and flushed before the core deletes it from the SIM.
// No card (the tray is shared with the SIM) = store() fails = the SMS stays on the SIM until the next sweep.
class SdSmsStore final : public SmsStore {
public:
    bool store(const StoredSms& sms) override {
        SharedSPILock lock;
        if (!lock.locked() || SD.cardType() == CARD_NONE) return false;
        if (!SD.exists(SD_PATH_SMS) && !SD.mkdir(SD_PATH_SMS)) return false;
        char key[17];
        std::snprintf(key, sizeof key, "%016llx", (unsigned long long)sms.dedup_key);
        if (contains(key)) return true;  // already durable: the SIM copy may be deleted
        JsonDocument doc;
        doc["k"] = key;
        doc["from"] = sms.sender;
        if (sms.sender_alnum) doc["alnum"] = true;
        doc["t"] = sms.sent_utc;
        doc["tz"] = sms.tz_quarters;
        doc["text"] = sms.text;
        if (sms.parts_total > 1) {
            doc["parts"] = sms.parts_present;
            doc["of"] = sms.parts_total;
        }
        if (sms.incomplete) doc["incomplete"] = true;
        if (sms.flash) doc["flash"] = true;
        if (sms.binary) doc["binary"] = sms.data.size();  // payload not kept: Bothy has no use for data SMS
        if (sms.undecodable) doc["pdu"] = sms.raw_pdu_hex;
        File f = SD.open(kInbox, FILE_APPEND);
        if (!f) return false;
        const size_t want = measureJson(doc);
        const size_t wrote = serializeJson(doc, f);
        const bool ok = wrote == want && f.print('\n') == 1;
        f.flush();
        f.close();
        return ok;
    }

private:
    static constexpr const char* kInbox = SD_PATH_SMS "/inbox.jsonl";
    static bool contains(const char* key) {
        File f = SD.open(kInbox, FILE_READ);
        if (!f) return false;
        char needle[24];
        std::snprintf(needle, sizeof needle, "\"k\":\"%s\"", key);
        bool found = f.find(needle);
        f.close();
        return found;
    }
};

// SIM-change alarm (docs/13 §9): digest of ICCID + IMSI in Bothy's own NVS namespace.
class NvsSimStore final : public SimIdentityStore {
public:
    bool load(SimDigest& out) override {
        Preferences p;
        if (!p.begin("bothy_sim", true)) return false;
        const bool ok = p.getBytes("digest", out.bytes, sizeof out.bytes) == sizeof out.bytes;
        p.end();
        return ok;
    }
    bool save(const SimDigest& d) override {
        Preferences p;
        if (!p.begin("bothy_sim", false)) return false;
        const bool ok = p.putBytes("digest", d.bytes, sizeof d.bytes) == sizeof d.bytes;
        p.end();
        return ok;
    }
};

class Log final : public ModemLogger {
public:
    void log(const char* tag, const char* message) override { Serial.printf("[modem] %s: %s\n", tag, message); }
};

// ---------------------------------------------------------------- queues between the UI task and the modem task

struct Request {
    enum class Op : uint8_t { Dial, Answer, HangUp, Dtmf, Mute, Volume, Sms, Power, DataUp, DataDown, Pdp, AskResolver } op;
    std::string a, b;
    uint32_t id = 0;
    int value = 0;
};

constexpr size_t kMaxRequests = 16;
constexpr size_t kMaxEvents = 64;

std::mutex mtx;
std::deque<Request> requests;
std::deque<ModemEvent> events;
TaskHandle_t task = nullptr;
volatile uint32_t riEdges = 0;
std::atomic<bool> modemOff{true};  // last state the core reported is Off (rail off)
bool startAtBoot = true;           // NVS bothy_ui "modem": the kill switch survives a reboot

class Sink final : public ModemEventSink {
public:
    void onModemEvent(const ModemEvent& e) override {
        if (e.type == ModemEvent::Type::State) modemOff = e.state == ModemState::Off;
        if (e.type == ModemEvent::Type::State)
            Serial.printf("[modem] state %s (error reason %d)\n", stateName(e.state), int(e.error));
        else if (e.type == ModemEvent::Type::Warning)
            Serial.printf("[modem] warning %d value %ld\n", int(e.warning), long(e.value));
        std::lock_guard<std::mutex> g(mtx);
        if (events.size() >= kMaxEvents) events.pop_front();  // the UI fell behind; newest state wins
        events.push_back(e);
    }
};

// RI is a level interrupt so that it also wakes the chip from light sleep (docs/03 "Wake pins"): masked here,
// armed again by the task once the line is high (the pulse lasts 60 ms for a URC, 120 ms for an SMS and 5.9 s for
// a call: sleep app note 3.2).
volatile bool riMasked = false;
volatile uint32_t riAtMs = 0;
void IRAM_ATTR onRi() {
    pm::maskFromIsr(MODEM_RI);
    riMasked = true;
    riAtMs = millis();
    riEdges = riEdges + 1;
    BaseType_t woken = pdFALSE;
    if (task) vTaskNotifyGiveFromISR(task, &woken);
    portYIELD_FROM_ISR(woken);
}

bool push(Request r) {
    if (!task) return false;
    {
        std::lock_guard<std::mutex> g(mtx);
        if (requests.size() >= kMaxRequests) return false;
        requests.push_back(std::move(r));
    }
    xTaskNotifyGive(task);
    return true;
}

Uart* theUart = nullptr;
ModemEventSink* theSink = nullptr;
bool switchedOff = false;   // the last power request was "off"
bool holdingAwake = false;  // the data DLCI is in use: DTR held LOW (Modem::holdAwake)

// The data DLCI is only heard while the modem is awake (DTR LOW). Wait out the wake delay (dtr_wake_ms, 100 ms).
void wakeForData(Modem& m) {
    holdingAwake = true;
    for (int i = 0; i < 50 && !m.holdAwake(true); ++i) vTaskDelay(pdMS_TO_TICKS(10));
}

void apply(Modem& m, const Request& r) {
    switch (r.op) {
        case Request::Op::Dial:
            // The UI only moves on call events: a refused dial (wrong state, queue full) must not look like nothing
            // happened, least of all for 112.
            if (!m.dial(r.a) && theSink) {
                ModemEvent e;
                e.type = ModemEvent::Type::Warning;
                e.warning = Warning::DialRefused;
                e.value = r.a == "112" ? 1 : 0;
                theSink->onModemEvent(e);
            }
            break;
        case Request::Op::Answer: m.answer(); break;
        case Request::Op::HangUp: m.hangUp(); break;
        case Request::Op::Dtmf: m.sendDtmf(char(r.value)); break;
        case Request::Op::Mute: m.setMute(r.value != 0); break;
        case Request::Op::Volume: m.setVolume(uint8_t(r.value)); break;
        case Request::Op::Sms: m.sendSms(r.a, r.b, r.id); break;
        case Request::Op::Power:
            switchedOff = !r.value;
            if (r.value) m.start();
            else m.powerOff();
            break;
        case Request::Op::DataUp:
            wakeForData(m);
            if (theUart) theUart->dataUp(m.registered());
            break;
        case Request::Op::DataDown:
            if (theUart) theUart->dataDown();
            break;
        case Request::Op::AskResolver: datalink::askResolver(); break;
        case Request::Op::Pdp:
            wakeForData(m);
            if (!theUart || !theUart->pdpCommand(r.a)) Serial.println("[lte] APN command refused (data DLCI busy or closed)");
            break;
    }
}

void taskMain(void* arg) {
    auto& io = *static_cast<hal::Xl9555*>(arg);
    static Uart uart;
    static Clock clock;
    static Board board(io, uart);
    static SdSmsStore sms;
    static NvsSimStore sim;
    static Sink sink;
    static Log log;
    ModemDeps deps{uart, clock, board, sms, sim, sink, &log};
    ModemConfig cfg;
    cfg.cmux = BOTHY_LTE_DATA;
    static Modem modem(deps, cfg);
    theModem = &modem;
    theUart = &uart;
    theSink = &sink;
    if (startAtBoot) modem.start();
    else Serial.println("[modem] kept off: switched off in Settings > Interfaces (no 112 until it is on again)");
    uint32_t lastStats = millis();

    uint8_t buf[256];
    uint32_t lastRi = riEdges;
    // Light sleep (docs/03 plan step 4). Bytes that arrive on the UART while the chip sleeps are lost, so it stays
    // awake whenever the modem can talk: while DTR is LOW (awake: AT traffic, PPP), for kRiAwakeMs after RI (the
    // modem announces a URC with it and may send it with DTR still HIGH) and for kRxAwakeMs after the last byte.
    // RI is a wake pin only while the modem rail is on: with the rail off the line floats (docs/02).
    constexpr uint32_t kRiAwakeMs = 3000, kRxAwakeMs = 1000;
    int8_t rail = -1;  // unknown: the first pass sets the pins up for the state it finds
    bool riSeen = false, rxSeen = false, riTiming = false;
    uint32_t riMs = 0, rxMs = 0, riLogged = 0;
    for (;;) {
        const bool railOn = !modemOff.load();
        if (int8_t(railOn) != rail) {
            // With the rail off the level shifter drives nothing: the UART pins are isolated in sleep, not left
            // as floating inputs.
            pm::keepInSleep(MODEM_UART_RX, railOn);
            pm::keepInSleep(MODEM_UART_TX, railOn);
            if (railOn) {
                riMasked = false;
                pm::wakeAttach(MODEM_RI, false, onRi);
            } else if (rail == 1) {
                pm::wakeDetach(MODEM_RI);  // also isolates RI in sleep (gpio_wakeup_disable)
                riMasked = false;
            }
            rail = int8_t(railOn);
        }
        std::deque<Request> todo;
        {
            std::lock_guard<std::mutex> g(mtx);
            todo.swap(requests);
        }
        for (const auto& r : todo) apply(modem, r);
        while (const int n = Serial1.available()) {
            const size_t got = Serial1.readBytes(buf, std::min<size_t>(size_t(n), sizeof buf));
            if (!got) break;
            rxSeen = true;
            rxMs = millis();
            if (riTiming) {
                // Evidence for docs/09 Q20: how long after RI the modem's bytes start (is the chip awake in time?).
                riTiming = false;
                if (riLogged++ < 20)
                    Serial.printf("[modem] RI: first byte after %lu ms (modem %s)\n", (unsigned long)(rxMs - riAtMs),
                                  dtrHigh.load() ? "may sleep" : "awake");
            }
            uart.rx(buf, got);
        }
        const uint32_t ri = riEdges;
        if (ri != lastRi) {
            lastRi = ri;
            riSeen = riTiming = true;
            riMs = millis();
            modem.onRingIndicator();
        }
        if (riMasked && digitalRead(MODEM_RI) == HIGH) {
            riMasked = false;
            pm::rearm(MODEM_RI);
        }
        modem.tick();
        {
            const ModemState s = modem.state();
            const bool call = s == ModemState::Incoming || s == ModemState::Outgoing || s == ModemState::Active;
            uart.dataTick(call);
            // AT+CPOF and a boot; the switch in Settings is untouched. Not while the owner is switching it off. During
            // a call the request stays pending; after AT+CPOF the core refuses calls (Modem::dial).
            if (!call && uart.takeRestart() && s != ModemState::Off && s != ModemState::Error && !switchedOff) {
                modem.powerOff();
                modem.start();
            }
        }
        if (uart.takeRedial()) {
            wakeForData(modem);
            uart.dataUp(modem.registered());
        }
        dialingNow.store(uart.dialing());
        if (!holdingAwake && uart.data() != Uart::Data::Idle) wakeForData(modem);  // a CONNECT after the dial was given up
        if (holdingAwake && uart.data() == Uart::Data::Idle) {  // command answered, dial failed or PPP ended
            holdingAwake = false;
            modem.holdAwake(false);
        }
        if (millis() - lastStats >= 60000) {
            lastStats = millis();
            uart.stats();
        }
        // docs/03 plan step 3: received bytes wake the task (Serial1.onReceive in begin()), like RI and requests,
        // so it no longer looks at the UART every 20 ms. The 250 ms cap covers the timeouts of dataTick() and a
        // missed UART event (the RX buffer is 4 KB).
        const uint32_t nowMs = millis();
        pm::hold(pm::Hold::Modem, railOn && (!dtrHigh.load() || riMasked || (riSeen && nowMs - riMs < kRiAwakeMs) ||
                                             (rxSeen && nowMs - rxMs < kRxAwakeMs)));
        // While RI is low the task looks again soon, to arm the interrupt when the pulse ends.
        const uint32_t wait = std::min<uint32_t>(modem.msUntilNextWork(), riMasked ? 20 : 250);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait ? wait : 1));
    }
}

}  // namespace

bool modemMaySleep() { return dtrHigh.load(); }

bool begin(hal::Xl9555& io) {
    if (task) return true;
    {
        Preferences p;
        if (p.begin("bothy_ui", false)) {  // read-write: no NOT_FOUND error on a fresh device
            startAtBoot = p.getBool("modem", true);
            p.end();
        }
    }
    Serial1.setRxBufferSize(4096);
    Serial1.begin(MODEM_BAUD, SERIAL_8N1, MODEM_UART_RX, MODEM_UART_TX);  // docs/02, TDeckMaxBoard.h
    pinMode(MODEM_DTR, OUTPUT);
    digitalWrite(MODEM_DTR, LOW);  // LOW = awake (docs/02 "Sleep and wake")
    // Pull-up: with the modem rail off the level shifter leaves GPIO7 floating (docs/02, measured 2026-12-08).
    pinMode(MODEM_RI, INPUT_PULLUP);  // the interrupt is attached by the task while the rail is on
    // Core 0 next to the mesh service; priority above it so call URCs are never stuck behind storage work.
    if (xTaskCreatePinnedToCore(taskMain, "modem", 8192, &io, 2, &task, 0) != pdPASS) {
        task = nullptr;
        Serial.println("[modem] task allocation failed; phone not running");
        return false;
    }
    // Arduino's UART event task calls this when the RX FIFO reaches its threshold or the line goes idle after bytes.
    Serial1.onReceive([] {
        if (task) xTaskNotifyGive(task);
    });
    Serial.println("[modem] task started");
    return true;
}

bool running() { return task != nullptr; }
bool off() { return modemOff.load(); }

void speaker(hal::Xl9555& io, bool on) {
    std::lock_guard<std::mutex> g(audioMtx);
    noteSpeakerOn = on;
    if (!callAudioOn) io.set(XL9555_AMP_EN, on);
}

void drain(std::vector<ModemEvent>& out) {
    std::lock_guard<std::mutex> g(mtx);
    while (!events.empty()) {
        out.push_back(std::move(events.front()));
        events.pop_front();
    }
}

bool dial(const std::string& number) { return push({Request::Op::Dial, number, {}, 0, 0}); }
bool answer() { return push({Request::Op::Answer, {}, {}, 0, 0}); }
bool hangUp() { return push({Request::Op::HangUp, {}, {}, 0, 0}); }
bool dtmf(char digit) { return push({Request::Op::Dtmf, {}, {}, 0, digit}); }
bool setMute(bool mute) { return push({Request::Op::Mute, {}, {}, 0, mute ? 1 : 0}); }
bool setVolume(uint8_t level) { return push({Request::Op::Volume, {}, {}, 0, level}); }
bool sendSms(const std::string& number, const std::string& text, uint32_t client_id) {
    return push({Request::Op::Sms, number, text, client_id, 0});
}
bool setPower(bool on) { return push({Request::Op::Power, {}, {}, 0, on ? 1 : 0}); }
bool dataUp() { return push({Request::Op::DataUp, {}, {}, 0, 0}); }
bool dataDown() { return push({Request::Op::DataDown, {}, {}, 0, 0}); }
bool askResolver() { return push({Request::Op::AskResolver, {}, {}, 0, 0}); }
bool dataDialing() { return dialingNow.load(); }
bool pdp(const std::string& apn) {
    for (char c : apn)  // APN labels: letters, digits, '-' and '.' (3GPP TS 23.003 9.1)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.')) return false;
    return apn.size() <= 62 && push({Request::Op::Pdp, apn, {}, 0, 0});
}

}  // namespace bothy::fw::phone
