// ModemCore — the portable telephony core: command queue, response/URC dispatch and the modem state machine
// (off → booting → registering → idle → incoming / outgoing / active, plus no_sim and error). Roadmap step A6.
//
// How the firmware drives it (one FreeRTOS task, AGENTS.md "telephony module"):
//   - UART RX bytes        → Modem::onBytes()
//   - RI falling edge      → Modem::onRingIndicator()   (also a light-sleep wake source)
//   - every few ms awake   → Modem::tick()               (timeouts, polls, DTR); msUntilNextWork() says how long
//                                                         the task may block or sleep
//   - UI requests (queue)  → dial(), answer(), hangUp(), sendDtmf(), setMute(), setVolume(), sendSms()
//   - events               ← ModemEventSink (copied into the UI queue by the firmware)
// ModemTransport::write() must not call back into onBytes() synchronously.
//
// What it never does (owner decisions, docs/16): enter a SIM PIN (D14), write AT+CNMP (D15), delete SMS in bulk
// (AT+CMGD=1,4) or delete one that was not stored first (D14). AUTO_SAVE settings (AT+CMGF, AT+CNMI, AT+CLIP,
// AT+CTZU: NV writes per manual V1.09 §1.4) are read first and written only when they differ.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ModemAtParse.h"
#include "ModemCbs.h"
#include "ModemConcat.h"
#include "ModemEvents.h"
#include "ModemLineReader.h"
#include "ModemPdu.h"
#include "ModemPlatform.h"

namespace bothy::modem {

struct ModemConfig {
    // Power-up (docs/02 "Power-up sequence", from the LilyGO factory firmware).
    uint32_t rail_settle_ms = 1500;
    uint32_t first_probe_timeout_ms = 1500;
    uint32_t pwrkey_release_ms = 100;
    uint32_t pwrkey_pulse_ms = 1100;
    uint32_t probe_interval_ms = 200;
    uint32_t probe_timeout_ms = 1000;
    uint32_t boot_timeout_ms = 30000;      // TODO(M3): measure the real boot time; not in the documents
    uint32_t restart_off_ms = 2000;        // rail off time for restart(). TODO(M3): verify
    // A modem that did not boot, stopped answering or refused its init is power-cycled again after this long, then
    // after twice as long each time up to the maximum: without it one hang left the device without 112 and without
    // LTE until the owner toggled the modem by hand (review 2026-12-09). SIM errors are not retried (D14).
    uint32_t error_retry_ms = 30000;
    uint32_t error_retry_max_ms = 10u * 60u * 1000u;
    // Sleep (docs/02 "Sleep and wake"). The wake latency after DTR LOW is not documented: runtime-tunable.
    uint32_t dtr_wake_ms = 100;            // TODO(M4): measure; the A76XX sleep app note gives no figure
    uint32_t idle_before_sleep_ms = 2000;
    // Polling.
    uint32_t reg_poll_ms = 3000;
    uint32_t csq_poll_ms = 5u * 60u * 1000u;
    uint32_t sms_sweep_ms = 10u * 60u * 1000u;  // safety net for a +CMTI lost while asleep, and store retries
    uint32_t clcc_poll_ms = 2000;          // Meck polls every 2 s, LilyGO every 1 s
    uint32_t clcc_grace_ms = 3000;         // a call missing from +CLCC this soon after it started is not over (LilyGO)
    uint32_t nosim_poll_ms = 10000;
    uint32_t sim_busy_retry_ms = 1000;
    uint8_t sim_busy_retries = 10;
    // +CME ERROR: 13 (SIM failure) while booting: the A7682E reports it for a while after a cold boot before it
    // settles on 10 (not inserted) or READY (device, 2026-12-08). Retried every sim_busy_retry_ms. TODO(M3): measure
    // how long it lasts with a SIM in the tray.
    uint8_t sim_failure_boot_retries = 30;
    // Commands.
    uint32_t prompt_timeout_ms = 5000;     // "> " after AT+CMGS=<len>; not in the manual. TODO(M3): verify
    uint32_t dial_timeout_ms = 30000;      // ATD: manual §2.2.1 gives "-"; Meck waits 30 s
    uint32_t answer_timeout_ms = 20000;    // ATA: manual §2.2.2 gives "-"; Meck waits 10 s
    uint8_t max_consecutive_timeouts = 3;
    size_t queue_capacity = 32;
    size_t sweep_max_entries = 64;
    uint8_t sms_max_parts = 8;
    ConcatAssembler::Config concat;
    // Cell broadcast (D19).
    CbConfig cb;
    // Message identifier ranges [first, last] reported as public warnings (cb_public_warning). Empty on purpose:
    // the IT-alert / EU-Alert identifiers must come from a cited source (3GPP TS 23.041 / the IT-alert
    // documentation), which is not in references/ yet. TODO(M3): fill from that source; until then every broadcast
    // is reported with its identifier and the UI decides.
    // Default: the Public Warning System range 4352-6399 and EU-Info 6400 (3GPP TS 23.041 V18.2.0 §9.4.1.2.2; see
    // classifyMessageId in ModemCbs.h for the per-identifier class).
    std::vector<std::pair<uint16_t, uint16_t>> cb_warning_ids = {{4352, 6399}, {6400, 6400}};
    // Clock (D17): a modem clock year below this is "not set by the network yet". TODO(M3): check what AT+CCLK?
    // answers before NITZ arrives.
    int min_plausible_year = 2025;
    // RI rate limit (docs/13 §9: rate-limit RI wakes).
    uint32_t ri_window_ms = 60000;
    uint16_t ri_storm_threshold = 30;
    bool at_trace = false;  // pass raw AT lines to the logger (contains numbers and PDUs: off by default)
    // D24 LTE data link: switch the UART to the 27.010 multiplexer (AT+CMUX=0) right after ATE0/AT+CMEE, before
    // anything else, so the AT channel and the PPP channel coexist. Needs ModemTransport::enterMux().
    bool cmux = false;
};

struct ModemDeps {
    ModemTransport& uart;
    ModemClock& clock;
    ModemBoard& board;
    SmsStore& sms;
    SimIdentityStore& sim;
    ModemEventSink& events;
    ModemLogger* log = nullptr;
};

class Modem : private ModemLineReader::Sink {
public:
    explicit Modem(const ModemDeps& deps, const ModemConfig& cfg = ModemConfig{});

    // ---- lifecycle
    // The last of start() and powerOff() wins: a start() while AT+CPOF is still running boots the modem again after
    // it, and a powerOff() cancels a boot that is still waiting for that.
    void start();      // Off/Error → Booting (rail on, power sequence, init)
    void powerOff();   // AT+CPOF, then rail off (docs/02); immediate rail off if the modem is not answering
    void restart();    // hard power cycle (rail off, wait, start)

    // ---- inputs
    void onBytes(const uint8_t* data, size_t len);
    void onRingIndicator();
    void tick();

    // ---- requests (return false if refused: bad input, wrong state, queue full)
    // Needs Idle; 112 is also accepted while Registering, NoSim, or in Error with a SIM reason (PIN, PUK, SIM
    // failure: the modem is powered and answers, and an emergency call needs no usable SIM) (D24).
    bool dial(std::string_view number);
    static bool isEmergencyNumber(std::string_view validated_number);
    bool answer();
    bool hangUp();  // also rejects a ringing call
    bool sendDtmf(char digit);
    bool setMute(bool mute);
    bool setVolume(uint8_t level);  // clamped to the AT+CLVL=? range
    bool sendSms(std::string_view number, std::string_view utf8_text, uint32_t client_id);
    void acknowledgeSimChange();    // store the current SIM digest as the trusted one
    // Keep the modem awake (DTR LOW, no CSCLK sleep) while another CMUX channel is in use: the data DLCI's AT
    // commands and PPP. With DTR HIGH the A7682E ignores UART input on every DLCI but still sends URCs (measured
    // 2026-12-08). Returns true once the DTR wake time has passed and the modem can be talked to.
    bool holdAwake(bool hold);

    // ---- status
    ModemState state() const { return state_; }
    ErrorReason error() const { return error_; }
    bool dtrHigh() const { return dtr_high_; }
    bool registered() const { return registered_; }
    uint32_t msUntilNextWork();     // 0 = call tick() again now; UINT32_MAX = only inputs can create work
    uint32_t droppedLines() const { return reader_.droppedLines(); }

private:
    enum class Cmd : uint8_t {
        // markers (no AT text): run when they reach the head of the queue
        MarkSimCheck, MarkInitDone, MarkSweep,
        Probe, EchoOff, Cmee, Cgmm, CpinQuery, Ccid, Cimi,
        CmgfQuery, CmgfSet, CnmiQuery, CnmiSet, ClipQuery, ClipSet, CtzuQuery, CtzuSet, CscbQuery,
        Ctzr, Csdvc, Cfgri, Curcd, Csclk, CregSet, CeregSet, CpmsQuery, ClvlRange,
        CregQuery, CeregQuery, CopsFormat, CopsQuery, Csq, Cclk,
        Cmgl, Cmgr, Cmgd, Cmgs,
        Dial, Answer, Hangup, Vts, Cmut, Clvl, Clcc, Cpof,
        CmuxEnable,
    };
    struct Command {
        Cmd kind = Cmd::Probe;
        std::string text;          // AT command line without CR; empty for markers
        uint32_t timeout_ms = 9000;
        int32_t arg = 0;           // SMS index, volume, ...
        uint32_t client = 0;       // sendSms client id
        uint8_t part = 0, parts = 0;
        std::string payload;       // AT+CMGS: PDU hex sent after the prompt
        const char* prefix = nullptr;  // response lines to collect
        bool bare = false;         // collect bare information lines
    };
    struct SmsEntry {
        at::SmsHeader hdr;
        std::string pdu;
    };
    struct Pending {
        bool active = false;
        Command cmd;
        uint32_t deadline = 0;
        bool awaiting_prompt = false;
        bool cancelled = false;    // ESC sent after a missing prompt; waiting for the final result
        bool expect_pdu = false;
        std::vector<std::string> lines;
        std::vector<SmsEntry> sms;
    };
    struct Result {
        at::Final final = at::Final::None;  // None = timeout
        int32_t code = -1;
        bool ok() const { return final == at::Final::Ok; }
    };
    enum class BootPhase : uint8_t { None, RailSettle, FirstProbe, KeyRelease, KeyPulse, Poll, Init, RestartWait };

    // ModemLineReader::Sink
    void onLine(std::string_view line) override;
    void onPrompt() override;

    // queue
    bool push(Command c, bool front = false);
    bool queued(Cmd k) const;
    void pump();
    void send(Command c);
    void finish(const Result& r);
    void handle(const Command& c, const Result& r, Pending& p);
    Command make(Cmd k) const;

    // flows
    void beginInit();
    void pushSimInit();
    void simCheck();
    void initDone();
    void onRegistration();
    void startSweep();
    void handleUrc(std::string_view line);
    void handleSms(uint16_t index, const SmsEntry& e);
    void storeAndDelete(const AssembledSms& m, bool undecodable, const std::string& raw);
    void cpinResult(const Result& r, const Pending& p);
    void clccResult(const Pending& p);
    void handleCbm(int32_t length, std::string_view hex);
    void emitCb(const CbMessage& m);

    // calls
    bool inCall() const;
    void startIncoming();
    void setCallPhase(CallPhase ph);
    void endCall(CallEndReason why, int32_t seconds = -1);
    void callAudio(bool on);

    // misc
    void setState(ModemState s, ErrorReason e = ErrorReason::None);
    void fail(ErrorReason e);
    void emit(ModemEvent e);
    void warn(Warning w, int32_t value = 0);
    void log(const char* msg);
    void hardOff();
    void offDone();            // the power-off ended: rail off, then boot again if start() was called meanwhile
    bool simError() const;     // Error because of the SIM: the modem itself is up and answering
    void switchOff();
    bool recoverable() const;  // Error that a power cycle may cure (retried with backoff)
    void maybeSleep();
    bool due(uint32_t at) const;
    void clockEvent(const at::DateTime& d, bool is_utc, TimeSource src);

    ModemDeps d_;
    ModemConfig cfg_;
    ModemLineReader reader_;
    ConcatAssembler concat_;
    CbAssembler cb_;
    int32_t cbm_expect_ = -1;  // <length> of a +CBM header whose PDU line is due next
    std::deque<Command> queue_;
    Pending pending_;
    uint32_t now_ = 0;

    ModemState state_ = ModemState::Off;
    ErrorReason error_ = ErrorReason::None;
    BootPhase boot_ = BootPhase::None;
    uint32_t boot_t_ = 0, boot_start_ = 0, next_probe_ = 0;
    uint8_t consecutive_timeouts_ = 0;
    uint8_t sim_retries_ = 0;
    uint8_t sim_failure_retries_ = 0;
    bool nosim_before_call_ = false;  // the current call is a 112 call placed without a SIM
    ErrorReason error_before_call_ = ErrorReason::None;  // ... or placed from a SIM error state: restored afterwards
    uint32_t error_retry_at_ = 0, error_backoff_ms_ = 0;  // automatic restart after a recoverable error
    uint32_t cpin_retry_at_ = 0;
    bool cpin_retry_ = false;
    bool powering_off_ = false;
    bool off_after_call_ = false;  // a 112 call took the place of a queued AT+CPOF: off once it ends
    bool start_after_off_ = false;

    // DTR / sleep
    bool dtr_high_ = false;
    bool waking_ = false;
    uint32_t wake_at_ = 0;
    uint32_t last_activity_ = 0;
    bool csclk_ok_ = false;
    bool hold_awake_ = false;
    uint32_t ri_window_start_ = 0;
    uint16_t ri_count_ = 0;

    // network
    int32_t creg_ = 4, cereg_ = 4;
    bool registered_ = false;
    uint32_t next_reg_poll_ = 0, next_csq_ = 0, next_sweep_ = 0, next_nosim_poll_ = 0, next_clcc_ = 0;

    // SIM
    std::string iccid_, imsi_;
    SimDigest current_digest_;
    bool digest_valid_ = false;
    char mem1_[4] = {};
    bool cpms_known_ = false;

    // volume (AT+CLVL is not in manual V1.09: range learnt at runtime)
    bool clvl_known_ = false;
    int32_t clvl_lo_ = 0, clvl_hi_ = 0;

    // calls
    struct Call {
        std::string number;
        CallPhase phase = CallPhase::Ended;
        uint32_t since = 0;
        uint32_t active_since = 0;
        bool active_seen = false;
        bool audio = false;
        bool local_hangup = false;
    } call_;

    // SMS
    uint8_t next_ref_ = 1;
    std::vector<uint16_t> reads_;    // SIM indices with an AT+CMGR queued
    std::vector<uint16_t> deletes_;  // SIM indices with an AT+CMGD queued or in flight
};

}  // namespace bothy::modem
