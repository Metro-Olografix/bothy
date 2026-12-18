// Telephony — see Telephony.h. Init order and pins mirror test_modem (docs/09, run on the device 2026-12-08) and the
// LilyGO factory firmware's power sequence (docs/02), which the core implements.
#include "app/Telephony.h"
#include "app/PhoneJournal.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <SD.h>

#include <cctype>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <algorithm>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ModemCmux.h"
#include "app/DataLink.h"
#include "app/PowerManager.h"
#include "ModemCore.h"
#include "config/BoardConfig.h"
#include "hal/SharedSPIBus.h"
#include "hal/Xl9555.h"

namespace bothy::fw::phone {
namespace {

// DTR level (power log, D38): HIGH = the modem may sleep (AT+CSCLK=1), LOW = held awake.
std::atomic<bool> dtrHigh{false};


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
    enum class Data : uint8_t { Idle, Dialing, Ppp, Command, Dns, Closing };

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
        redial_ = false;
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
        if (type == Cmux::kUa && dlci < 8) {
            open_ |= uint8_t(1u << dlci);
            Serial.printf("[modem] CMUX DLCI %u open\n", unsigned(dlci));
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
        if (data_ == Data::Closing) {  // the previous session is still closing: dial as soon as it has
            redial_ = true;
            return true;
        }
        if (!mux_ || !(open_ & (1u << kDataDlci)) || data_ != Data::Idle) return false;
        if (!registered) {
            Serial.println("[lte] data refused: not registered");
            return false;
        }
        if (!datalink::init()) {
            Serial.println("[lte] esp_netif PPP init failed");
            return false;
        }
        // The modem gives no DNS in IPCP (seen 2026-12-08: PPP up with DNS 0.0.0.0, every lookup EAI_FAIL), and
        // AT+CDNSCFG? (A76XX manual V1.09 §15.2.20) only shows the modem stack's own, unset (0.0.0.0) resolvers.
        // So read the default bearer's DNS with AT+CGCONTRDP (3GPP TS 27.007 §10.1.23, read-only; not in SIMCom's
        // manual, so checked at runtime: without an answer the dial goes ahead and the lookup fails as before).
        static const char kDns[] = "AT+CGCONTRDP\r";
        line_.clear();
        dns_text_.clear();
        data_ = Data::Dns;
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
        if (data_ == Data::Ppp) {
            datalink::stop();
            if (datalink::closing()) {  // keep the DLCI on PPP until lwIP and the modem agreed on the close
                data_ = Data::Closing;
                dial_at_ = millis();
                return;
            }
        }
        data_ = Data::Idle;
    }
    // True once after a close during which the link was asked for again: the task dials (it knows `registered`).
    bool takeRedial() {
        const bool r = redial_ && data_ == Data::Idle;
        if (r) redial_ = false;
        return r;
    }
    void dataTick() {
        if (data_ == Data::Dialing && millis() - dial_at_ > 30000) {
            Serial.println("[lte] no CONNECT within 30 s");
            data_ = Data::Idle;
        }
        if (data_ == Data::Dns && millis() - dial_at_ > 10000) {
            Serial.println("[lte] no answer to AT+CGCONTRDP within 10 s; dialling anyway");
            dial();
        }
        if (data_ == Data::Command && millis() - dial_at_ > 10000) {
            Serial.println("[lte] no answer to AT+CGDCONT within 10 s");
            data_ = Data::Idle;
        }
        // LCP Terminate is answered within a second; lwIP gives up after two tries of 6 s.
        if (data_ == Data::Closing && (!datalink::closing() || millis() - dial_at_ > 15000)) {
            if (datalink::closing()) Serial.println("[lte] PPP close not confirmed within 15 s");
            datalink::closeDone();
            line_.clear();
            data_ = Data::Idle;
        }
        if (data_ == Data::Ppp && datalink::state() != datalink::State::Up &&
            datalink::state() != datalink::State::Starting) {
            data_ = Data::Idle;  // PPP ended (stop() or the network dropped it)
        }
    }
    Data data() const { return data_; }

private:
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
                    dial();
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
            } else if (data_ == Data::Dialing) {
                if (line_.rfind("CONNECT", 0) == 0) {
                    data_ = Data::Ppp;
                    Serial.println("[lte] CONNECT: starting PPP");
                    datalink::start([this](const uint8_t* p, size_t len) {
                        std::lock_guard<std::mutex> g(tx_);  // lwIP's task: serialise with the AT DLCI
                        cmux_.send(kDataDlci, p, len);
                    });
                    // Bytes after CONNECT in this same frame are already PPP.
                    if (i + 1 < n) datalink::input(d + i + 1, n - i - 1);
                    line_.clear();
                    return;
                }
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
    Data data_ = Data::Idle;
    std::string line_;
    std::string dns_text_;  // AT+CGCONTRDP answer, collected until OK
    bool redial_ = false;   // dataUp() arrived while Closing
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

// Save authenticated ciphertext before acknowledging the SIM copy.
class SdSmsStore final : public SmsStore {
public:
    bool store(const StoredSms& sms) override {
        char key[17];
        std::snprintf(key, sizeof key, "%016llx", (unsigned long long)sms.dedup_key);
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
        return phonejournal::append(phonejournal::Kind::Inbox,doc,key);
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
    enum class Op : uint8_t { Dial, Answer, HangUp, Dtmf, Mute, Volume, Sms, SimService, Power, DataUp, DataDown, Pdp } op;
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
bool startAtBoot = false;           // NVS bothy_ui "modem": the kill switch survives a reboot

class Sink final : public ModemEventSink {
public:
    void onModemEvent(const ModemEvent& e) override {
        if (e.type == ModemEvent::Type::State) modemOff = e.state == ModemState::Off;
        if (e.type == ModemEvent::Type::State)
            Serial.printf("[modem] state %s (error reason %d)\n", stateName(e.state), int(e.error));
        else if (e.type == ModemEvent::Type::Warning)
            Serial.printf("[modem] warning %d value %ld\n", int(e.warning), long(e.value));
        std::lock_guard<std::mutex> g(mtx);
        // Coalesce noisy status telemetry, not call/SMS delivery events.
        auto telemetry = [](const ModemEvent& x) {
            using T = ModemEvent::Type;
            return x.type == T::Signal || x.type == T::Operator || x.type == T::Registration ||
                   x.type == T::NetworkTime || x.type == T::ModemInfo || x.type == T::CellBroadcastConfig;
        };
        if (telemetry(e)) {
            auto existing = std::find_if(events.begin(), events.end(), [&](const ModemEvent& x) { return x.type == e.type; });
            if (existing != events.end()) events.erase(existing);
        }
        if (events.size() >= kMaxEvents) {
            auto low = std::find_if(events.begin(), events.end(), telemetry);
            if (low != events.end()) events.erase(low);
            else if (telemetry(e)) return;
            else {
                Serial.println("[modem] event backlog overflow");
                events.pop_front();  // bounded even under a hostile burst
            }
        }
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
        const bool urgent = r.op == Request::Op::HangUp || r.op == Request::Op::Answer ||
            r.op == Request::Op::Power || (r.op == Request::Op::Dial && r.a == "112");
        if (requests.size() >= (urgent ? kMaxRequests : kMaxRequests - 3)) return false;
        requests.push_back(std::move(r));
    }
    xTaskNotifyGive(task);
    return true;
}

Uart* theUart = nullptr;
ModemEventSink* theSink = nullptr;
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
        case Request::Op::Sms:
            if (!m.sendSms(r.a, r.b, r.id) && theSink) {
                ModemEvent e;
                e.type = ModemEvent::Type::SmsSendFailed;
                e.id = r.id;
                e.value = -1;
                theSink->onModemEvent(e);
            }
            break;
        case Request::Op::SimService:
            if(!m.simService(static_cast<modem::SimAction>(r.value),r.a,r.b)&&theSink){
                ModemEvent e;e.type=ModemEvent::Type::SimService;e.id=r.value==int(modem::SimAction::Info)?0:r.value==int(modem::SimAction::Ussd)?3:r.value==int(modem::SimAction::Cancel)?5:2;e.value=-1;e.value2=-1;theSink->onModemEvent(e);
            }
            break;
        case Request::Op::Power:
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
    else Serial.println("[modem] kept off: switched off in Settings (112 requires confirmation)");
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
        size_t rxBudget = 4096;
        while (rxBudget) {
            const int n = Serial1.available();
            if (n <= 0) break;
            const size_t got = Serial1.readBytes(buf, std::min<size_t>({size_t(n), sizeof buf, rxBudget}));
            if (!got) break;
            rxBudget -= got;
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
        uart.dataTick();
        if (uart.takeRedial()) {
            wakeForData(modem);
            uart.dataUp(modem.registered());
        }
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
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(Serial1.available() ? 1 : (wait ? wait : 1)));
    }
}

}  // namespace

bool modemMaySleep() { return dtrHigh.load(); }

bool begin(hal::Xl9555& io) {
    if (task) return true;
    {
        Preferences p;
        if (p.begin("bothy_ui", false)) {  // read-write: no NOT_FOUND error on a fresh device
            startAtBoot = p.getBool("modem", false) && !p.getBool("silence", false);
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
    if (!callAudioOn) {if(on)io.set(XL9555_AUDIO_SEL,false);io.set(XL9555_AMP_EN, on); }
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
bool simService(modem::SimAction action,const std::string& code,const std::string& next){return push({Request::Op::SimService,code,next,0,int(action)});}
bool sendSms(const std::string& number, const std::string& text, uint32_t client_id) {
    return push({Request::Op::Sms, number, text, client_id, 0});
}
bool setPower(bool on) { return push({Request::Op::Power, {}, {}, 0, on ? 1 : 0}); }
bool dataUp() { return push({Request::Op::DataUp, {}, {}, 0, 0}); }
bool dataDown() { return push({Request::Op::DataDown, {}, {}, 0, 0}); }
bool pdp(const std::string& apn) {
    for (char c : apn)  // APN labels: letters, digits, '-' and '.' (3GPP TS 23.003 9.1)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.')) return false;
    return apn.size() <= 62 && push({Request::Op::Pdp, apn, {}, 0, 0});
}

}  // namespace bothy::fw::phone
