// Telephony — see Telephony.h. Init order and pins mirror test_modem (docs/09, run on the device 2026-12-08) and the
// LilyGO factory firmware's power sequence (docs/02), which the core implements.
#include "app/Telephony.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <SD.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ModemCmux.h"
#include "app/DataLink.h"
#include "ModemCore.h"
#include "config/BoardConfig.h"
#include "hal/SharedSPIBus.h"
#include "hal/Xl9555.h"

namespace bothy::fw::phone {
namespace {

using namespace bothy::modem;

// D24 LTE data link: the UART goes into the 27.010 multiplexer during the modem's base init.
#ifndef BOTHY_LTE_DATA
#define BOTHY_LTE_DATA 1
#endif

// ---------------------------------------------------------------- platform for the core (modem task only)

// DLCI plan (A76XX AT manual §10.2.8: four virtual ports, all AT ports by default): 1 = AT for the core, 2 = PPP.
constexpr uint8_t kAtDlci = 1, kDataDlci = 2;

Modem* theModem = nullptr;  // set by taskMain; the mux sink feeds it

class Uart final : public ModemTransport, public Cmux::Sink {
public:
    enum class Data : uint8_t { Idle, Dialing, Ppp };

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
    void setDtr(bool high) override { digitalWrite(MODEM_DTR, high ? HIGH : LOW); }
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
        data_ = Data::Idle;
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

    // ---- data DLCI (D24): ATD*99# on it, then PPP. No AT+CGDCONT: the LTE attach's default bearer (context 1)
    // is used, so nothing is written to the modem's NV (CLAUDE.md asks the owner before AT+CGDCONT-type writes).
    bool dataUp(bool registered) {
        if (!mux_ || !(open_ & (1u << kDataDlci)) || data_ != Data::Idle) return false;
        if (!registered) {
            Serial.println("[lte] data refused: not registered");
            return false;
        }
        if (!datalink::init()) {
            Serial.println("[lte] esp_netif PPP init failed");
            return false;
        }
        // Data call on PDP context 1: SIMCom A76XX Linux USB Application Note V1.00 (references/_txt, line 431) and
        // esp_modem set_data_mode() (esp_modem_command_library.cpp:299-303).
        static const char kDial[] = "ATD*99#\r";
        line_.clear();
        data_ = Data::Dialing;
        dial_at_ = millis();
        std::lock_guard<std::mutex> g(tx_);
        cmux_.send(kDataDlci, reinterpret_cast<const uint8_t*>(kDial), sizeof kDial - 1);
        Serial.println("[lte] dialling the data DLCI");
        return true;
    }
    void dataDown() {
        if (data_ == Data::Ppp) datalink::stop();
        data_ = Data::Idle;
    }
    void dataTick() {
        if (data_ == Data::Dialing && millis() - dial_at_ > 30000) {
            Serial.println("[lte] no CONNECT within 30 s");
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
        if (data_ == Data::Ppp) {
            datalink::input(d, n);
            return;
        }
        for (size_t i = 0; i < n; ++i) {  // AT text on the data DLCI: wait for the dial result
            const char c = char(d[i]);
            if (c != '\n' && c != '\r') {
                if (line_.size() < 64) line_ += c;
                continue;
            }
            if (line_.empty()) continue;
            if (data_ == Data::Dialing) {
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
    // Speakerphone only (CLAUDE.md): P12 HIGH routes the modem to the speaker, P06 HIGH enables the amplifier.
    // Off restores the defaults of expanderSafeDefaults (ES8311 route, amplifier off).
    void setCallAudio(bool on) override {
        io_.set(XL9555_AUDIO_SEL, on);
        io_.set(XL9555_AMP_EN, on);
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
    enum class Op : uint8_t { Dial, Answer, HangUp, Dtmf, Mute, Volume, Sms, Power, DataUp, DataDown } op;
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

class Sink final : public ModemEventSink {
public:
    void onModemEvent(const ModemEvent& e) override {
        if (e.type == ModemEvent::Type::State)
            Serial.printf("[modem] state %s (error reason %d)\n", stateName(e.state), int(e.error));
        else if (e.type == ModemEvent::Type::Warning)
            Serial.printf("[modem] warning %d value %ld\n", int(e.warning), long(e.value));
        std::lock_guard<std::mutex> g(mtx);
        if (events.size() >= kMaxEvents) events.pop_front();  // the UI fell behind; newest state wins
        events.push_back(e);
    }
};

void IRAM_ATTR onRi() {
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

void apply(Modem& m, const Request& r) {
    switch (r.op) {
        case Request::Op::Dial: m.dial(r.a); break;
        case Request::Op::Answer: m.answer(); break;
        case Request::Op::HangUp: m.hangUp(); break;
        case Request::Op::Dtmf: m.sendDtmf(char(r.value)); break;
        case Request::Op::Mute: m.setMute(r.value != 0); break;
        case Request::Op::Volume: m.setVolume(uint8_t(r.value)); break;
        case Request::Op::Sms: m.sendSms(r.a, r.b, r.id); break;
        case Request::Op::Power:
            if (r.value) m.start();
            else m.powerOff();
            break;
        case Request::Op::DataUp:
            if (theUart) theUart->dataUp(m.registered());
            break;
        case Request::Op::DataDown:
            if (theUart) theUart->dataDown();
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
    modem.start();
    uint32_t lastStats = millis();

    uint8_t buf[256];
    uint32_t lastRi = riEdges;
    for (;;) {
        std::deque<Request> todo;
        {
            std::lock_guard<std::mutex> g(mtx);
            todo.swap(requests);
        }
        for (const auto& r : todo) apply(modem, r);
        while (const int n = Serial1.available()) {
            const size_t got = Serial1.readBytes(buf, std::min<size_t>(size_t(n), sizeof buf));
            if (!got) break;
            uart.rx(buf, got);
        }
        const uint32_t ri = riEdges;
        if (ri != lastRi) {
            lastRi = ri;
            modem.onRingIndicator();
        }
        modem.tick();
        uart.dataTick();
        if (millis() - lastStats >= 60000) {
            lastStats = millis();
            uart.stats();
        }
        // UART bytes are polled: never block longer than 20 ms (115200 baud fills ~230 bytes in that time; the RX
        // buffer is 4 KB). RI and requests wake the task early.
        const uint32_t wait = std::min<uint32_t>(modem.msUntilNextWork(), 20);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait ? wait : 1));
    }
}

}  // namespace

bool begin(hal::Xl9555& io) {
    if (task) return true;
    Serial1.setRxBufferSize(4096);
    Serial1.begin(MODEM_BAUD, SERIAL_8N1, MODEM_UART_RX, MODEM_UART_TX);  // docs/02, TDeckMaxBoard.h
    pinMode(MODEM_DTR, OUTPUT);
    digitalWrite(MODEM_DTR, LOW);  // LOW = awake (docs/02 "Sleep and wake")
    // Pull-up: with the modem rail off the level shifter leaves GPIO7 floating (docs/02, measured 2026-12-08).
    pinMode(MODEM_RI, INPUT_PULLUP);
    attachInterrupt(MODEM_RI, onRi, FALLING);
    // Core 0 next to the mesh service; priority above it so call URCs are never stuck behind storage work.
    if (xTaskCreatePinnedToCore(taskMain, "modem", 8192, &io, 2, &task, 0) != pdPASS) {
        task = nullptr;
        Serial.println("[modem] task allocation failed; phone not running");
        return false;
    }
    Serial.println("[modem] task started");
    return true;
}

bool running() { return task != nullptr; }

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

}  // namespace bothy::fw::phone
