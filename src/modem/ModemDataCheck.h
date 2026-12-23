// DataModeCheck — is the data DLCI back in command mode? (D24, app/Telephony). Portable C++17, host-tested.
//
// After a PPP session or a dial whose end was not seen, the modem may still be in data mode: AT text sent then goes
// into its PPP, and a CONNECT that comes late is taken for something else. So the next dial waits until the modem has
// answered a plain AT on that DLCI. If it does not answer, in this order:
//   1. "+++" with a second of silence on both sides, then ATH (A76XX AT manual V1.09 §2.2.5, §2.2.3);
//   2. DISC and SABM on the DLCI (3GPP TS 27.010 §5.3.4, §5.4.1): a fresh channel is an AT port (§10.2.8);
//   3. a modem restart, decided by the caller.
// Nothing here writes a setting. TODO(device): which step takes the A7682E out of data mode is not measured yet.
#pragma once

#include <cstdint>

namespace bothy::modem {

class DataModeCheck {
public:
    enum class Act : uint8_t {
        None,
        At,         // send "AT\r"
        Escape,     // send "+++" (no CR), nothing else until the next act
        Hangup,     // send "ATH\r"
        Reopen,     // DISC, then SABM; report with reopened()
        Confirmed,  // the modem answered: command mode
        Failed,     // nothing helped: restart the modem before dialling
    };
    static constexpr uint32_t kSettleMs = 300;   // "NO CARRIER" of the session that just ended goes first
    static constexpr uint32_t kAnswerMs = 2000;
    static constexpr uint8_t kAts = 2;           // the first AT may be eaten while it aborts a pending ATD (V.250 5.6.1)
    static constexpr uint32_t kGuardMs = 1500;   // the manual asks for at least 1000
    static constexpr uint32_t kHangupMs = 3000;
    static constexpr uint32_t kReopenMs = 5000;

    void begin(uint32_t now) {
        round_ = 0;
        ask(now + kSettleMs);
    }
    // A final result line on the DLCI: "OK" (ok) or an error.
    void onFinal(bool ok) {
        if (st_ == St::At ? ok && sent_ : st_ == St::Hangup) answered_ = true;
    }
    void reopened() {
        if (st_ == St::Reopen) answered_ = true;
    }
    // `in_call`: ATH and a new channel wait for the end of a voice call.
    Act tick(uint32_t now, bool in_call) {
        const bool due = int32_t(now - next_) >= 0;
        switch (st_) {
            case St::Idle: return Act::None;
            case St::At:
                if (answered_) {
                    st_ = St::Idle;
                    return Act::Confirmed;
                }
                if (!due) return Act::None;
                if (sent_ < kAts) {
                    ++sent_;
                    next_ = now + kAnswerMs;
                    return Act::At;
                }
                if (in_call) return Act::None;
                if (round_ == 0) return go(St::Escape, now + kGuardMs, Act::Escape);  // silent since the last AT
                if (round_ == 1) return go(St::Reopen, now + kReopenMs, Act::Reopen);
                st_ = St::Idle;
                return Act::Failed;
            case St::Escape:
                if (!due || in_call) return Act::None;
                return go(St::Hangup, now + kHangupMs, Act::Hangup);
            case St::Hangup:
            case St::Reopen:
                if (!answered_ && !due) return Act::None;
                ++round_;
                ask(now);
                return tick(now, in_call);
        }
        return Act::None;
    }

private:
    enum class St : uint8_t { Idle, At, Escape, Hangup, Reopen };
    void ask(uint32_t at) {
        st_ = St::At;
        sent_ = 0;
        answered_ = false;
        next_ = at;
    }
    Act go(St s, uint32_t until, Act a) {
        st_ = s;
        next_ = until;
        answered_ = false;
        return a;
    }
    St st_ = St::Idle;
    uint8_t round_ = 0, sent_ = 0;
    bool answered_ = false;
    uint32_t next_ = 0;
};

}  // namespace bothy::modem
