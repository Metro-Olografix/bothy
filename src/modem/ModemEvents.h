// ModemEvents — what the telephony core reports to the rest of the firmware (and through it to the UI).
//
// One struct for every event, delivered through ModemEventSink::onModemEvent() on the modem task. The firmware's
// sink copies what it needs into the queue the UI backend drains in Backend::poll() (src/ui/Backend.h). Events
// carry phone numbers and SMS text because the UI must show them; nothing here is ever logged by the core.
// Text fields are already display-sanitised (sanitizeForDisplay: no control or bidi characters).
#pragma once

#include <cstdint>
#include <string>

namespace bothy::modem {

enum class ModemState : uint8_t {
    Off,          // rail off
    Booting,      // power sequence, then the init sequence (docs/02)
    Registering,  // init done, not (or no longer) registered on a network
    Idle,         // registered, no call; the modem may sleep (DTR HIGH)
    Incoming,     // a call is ringing
    Outgoing,     // we dialled, the other side has not answered yet
    Active,       // call connected
    NoSim,        // no SIM in the tray (polled; the tray is shared with the microSD)
    Error,        // see ErrorReason. Boot, init and "unresponsive" errors are retried by the core with a backoff;
                  // SIM errors stay until the SIM changes or the modem is restarted (112 still goes out)
};

enum class ErrorReason : uint8_t {
    None,
    BootTimeout,     // the modem never answered "AT" after the PWRKEY pulse
    SimPinRequired,  // explicit user entry only
    SimPukRequired,
    SimFailure,      // +CPIN or +CME ERROR other than "not inserted"
    InitFailed,      // a mandatory init command was refused (e.g. AT+CMGF=0)
    Unresponsive,    // too many consecutive command timeouts
};

enum class CallPhase : uint8_t { Incoming, Dialing, Alerting, Active, Held, Ended };

enum class CallEndReason : uint8_t {
    None,
    LocalHangup,   // we hung up an active or outgoing call (AT+CHUP)
    Rejected,      // we hung up a ringing call
    Remote,        // NO CARRIER / VOICE CALL: END / call gone from +CLCC
    Busy,
    NoAnswer,
    Missed,        // incoming call ended before we answered
    Failed,        // ATD/ATA refused (ERROR, +CME ERROR) or timed out
};

enum class TimeSource : uint8_t { Cclk, Ctzv };

enum class Warning : uint8_t {
    None,
    SmsStorageMismatch,   // +CMTI named a storage other than <mem1> of AT+CPMS (TODO: verify on hardware)
    SmsDeleteFailed,      // AT+CMGD failed after a successful store: the SMS may be read again (dedup_key)
    SmsReadFailed,        // AT+CMGR/AT+CMGL failed
    SmsUndecodable,       // a PDU failed validation; stored as "undecodable" and deleted
    SimIdentityUnavailable,
    QueueFull,
    VolumeUnsupported,    // AT+CLVL=? did not answer with a range (AT+CLVL is not in manual V1.09)
    ClockImplausible,     // the modem clock answered a year before ModemConfig::min_plausible_year
    CommandTimeout,       // value = internal command id (diagnostics only)
    RiStorm,              // RI pulses above the configured rate: the firmware may mask the RI wake for a while
    CbmUndecodable,       // a +CBM page failed validation (value = CbError, value2 = <length>); dropped
    CmuxRefused,          // AT+CMUX=0 failed: no LTE data link this boot (D24); AT keeps working on the raw UART
    DialRefused,          // dial() returned false (wrong state, bad number, queue full): raised by the firmware's modem
                          // task so the UI can say so; value = 1 for an emergency number
};

struct ModemEvent {
    enum class Type : uint8_t {
        State,         // state, error
        ModemInfo,     // text = model (AT+CGMM)
        Registration,  // registered, roaming, value = CREG stat, value2 = CEREG stat
        Signal,        // value = rssi 0..31 / 99 (AT+CSQ), value2 = approx dBm (0 if unknown)
        Operator,      // text = operator name (AT+COPS?)
        NetworkTime,   // utc, tz_quarters, time_source
        SimService,    // id = action/result kind, flag = success, value/value2 and sanitized text
        SimChecked,    // sim_first_seen / sim_changed
        SmsReceived,   // stored on SD or retained on SIM (sms_durable=false); number (sender), sender_alnum, text, utc, tz_quarters, value = parts
                       // present, value2 = parts total, flag = incomplete; warning = SmsUndecodable when the PDU
                       // failed validation (text empty, raw PDU kept in the store)
        SmsStoreFailed,// value = SIM index still holding it (it is retried at the next sweep)
        SmsSent,       // id = client id, value = parts, value2 = TP-MR of the last part
        SmsSendFailed, // id = client id, value = +CMS ERROR code (-1 if none / timeout / prompt missing)
        Call,          // call_phase, number, end_reason, value = duration seconds (Ended)
        Warning,       // warning, value = detail (e.g. CMS/CME code or SIM index)
        CellBroadcast, // D19: a cell broadcast message (all pages, or incomplete after the timeout). cb_* fields,
                       // text (sanitised), language ("" if not in-band), flag = incomplete. cb_public_warning is
                       // set only for identifiers in ModemConfig::cb_warning_ids (empty until sourced): the UI
                       // decides severity from cb_message_id.
        CellBroadcastConfig,  // AT+CSCB? at boot (diagnostics): value = <mode>, text = <mids>, number = <dcss>
    };
    Type type = Type::State;
    ModemState state = ModemState::Off;
    ErrorReason error = ErrorReason::None;
    CallPhase call_phase = CallPhase::Ended;
    CallEndReason end_reason = CallEndReason::None;
    TimeSource time_source = TimeSource::Cclk;
    Warning warning = Warning::None;
    bool registered = false;
    bool roaming = false;
    bool sender_alnum = false;
    bool flag = false;
    bool sim_first_seen = false;
    bool sim_changed = false;
    int32_t value = 0;
    int32_t value2 = 0;
    uint32_t id = 0;
    bool sms_durable = true;   // false: display from SIM; never delete until durable
    uint64_t sms_dedup_key = 0;  // matches the incoming SD journal record
    int64_t utc = 0;
    int16_t tz_quarters = 0;
    std::string number;
    std::string text;
    // Cell broadcast (TS 23.041 §9.4.1.2 fields).
    uint16_t cb_message_id = 0;
    uint16_t cb_serial = 0;       // geographical scope (bits 15-14) | message code (13-4) | update number (3-0)
    uint8_t cb_dcs = 0;
    uint8_t cb_pages_present = 0;
    uint8_t cb_pages_total = 0;
    bool cb_binary = false;
    bool cb_public_warning = false;
    uint8_t cb_warning_class = 0;      // WarningClass (ModemCbs.h), 0 = None
    bool cb_additional_language = false;  // the identifier is the "additional languages" one of its pair
    std::string language;
};

class ModemEventSink {
public:
    virtual ~ModemEventSink() = default;
    virtual void onModemEvent(const ModemEvent& e) = 0;
};

const char* stateName(ModemState s);  // for logs: "off", "booting", ...

}  // namespace bothy::modem
