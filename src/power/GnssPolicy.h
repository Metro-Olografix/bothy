// GnssPolicy — when the GNSS receiver (u-blox MIA-M10Q, XL9555 P02) is powered (D38, docs/03 "GNSS on demand").
// Standard C++ only, no Arduino, so the host tests (tests/host/test_gnss_policy.cpp) run the same rules as the firmware.
//
// The receiver draws ~10-12 mA at 3 V while tracking with the default constellations, more while acquiring
// (MIA-M10Q datasheet, Table 16): more than the SX1262 in continuous RX (5.6 mA). Until D38 it was on for the whole
// boot. Bothy uses it for the clock only (D17, D35), so it is powered in windows:
//   Sync     the clock is not synchronized: on until it is (GNSS time, or SNTP over an uplink), at most kWindowMs.
//            A window that ends without a clock waits kFirstRetryMs, then twice as long each time, up to kMaxRetryMs
//            (indoors the receiver may never hear a satellite).
//   Refresh  the clock is synchronized: once every kRefreshMs a window corrects the drift of the ESP32's clock (in
//            light sleep it runs from a less precise clock). It ends at the first new GNSS time sync or after kWindowMs.
//   Hold     console `gps on` / `gps ubx`: on for at least the given time.
//   Location the user opted into GNSS location (Settings): on for as long as the setting is on, as before D38.
// Time sync off and location off: never on.
#pragma once

#include <cstdint>

namespace bothy::power {

struct GnssInputs {
    bool time_enabled = true;       // Settings: GNSS time (UserConfig gpsTimeEnabled, default on)
    bool location_enabled = false;  // Settings: GNSS location (UserConfig gpsLocationEnabled, default off)
    bool clock_synced = false;      // ClockConfidence::synchronized(): GNSS or SNTP set the clock this boot
    uint32_t gnss_syncs = 0;        // GPSManager::timeSyncCount(): a change during a Refresh window ends it
};

class GnssPolicy {
public:
    static constexpr uint32_t kWindowMs = 15u * 60000u;           // one window, at most
    static constexpr uint32_t kFirstRetryMs = 30u * 60000u;       // after a Sync window without a clock
    static constexpr uint32_t kMaxRetryMs = 4u * 3600000u;        // the back-off stops growing here
    static constexpr uint32_t kRefreshMs = 24u * 3600000u;        // between Refresh windows

    enum class Why : uint8_t { Off, Sync, Refresh, Hold, Location };

    // Keeps the receiver on for at least `ms` from `now` (console). A longer hold already running is kept.
    void hold(uint32_t now, uint32_t ms) {
        if (!holding_ || int32_t((now + ms) - hold_until_) > 0) hold_until_ = now + ms;
        holding_ = true;
    }

    // True = the receiver should be powered now. Call often (every loop is fine); `now` is a wrapping ms counter.
    bool step(const GnssInputs& in, uint32_t now) {
        if (holding_ && int32_t(now - hold_until_) >= 0) holding_ = false;
        if (!started_) {
            started_ = true;
            next_at_ = now;  // a window at boot
        }
        if (window_) {
            const bool done = purpose_ == Why::Sync ? in.clock_synced : in.gnss_syncs != syncs_at_open_;
            const bool timeout = now - window_at_ >= kWindowMs;
            if (!in.time_enabled || done || timeout) closeWindow(in, now, done);
        }
        if (!window_ && in.time_enabled && int32_t(now - next_at_) >= 0) {
            window_ = true;
            window_at_ = now;
            purpose_ = in.clock_synced ? Why::Refresh : Why::Sync;
            syncs_at_open_ = in.gnss_syncs;
        }
        why_ = in.location_enabled ? Why::Location : window_ ? purpose_ : holding_ ? Why::Hold : Why::Off;
        return why_ != Why::Off;
    }

    // Console `gps off`: ends an open window and a console hold now, as a timeout would (the next window follows
    // the usual back-off). The location opt-in still keeps the receiver on.
    void release(const GnssInputs& in, uint32_t now) {
        holding_ = false;
        if (window_) closeWindow(in, now, false);
    }

    Why why() const { return why_; }
    // Milliseconds until the next window opens (0 while one is open or due); for the console.
    uint32_t msUntilNextWindow(uint32_t now) const {
        if (window_ || int32_t(now - next_at_) >= 0) return 0;
        return next_at_ - now;
    }
    uint32_t retryMs() const { return retry_ms_; }

    static const char* name(Why w) {
        switch (w) {
            case Why::Off: return "off";
            case Why::Sync: return "clock sync";
            case Why::Refresh: return "daily refresh";
            case Why::Hold: return "console hold";
            case Why::Location: return "location on";
        }
        return "?";
    }

private:
    void closeWindow(const GnssInputs& in, uint32_t now, bool done) {
        window_ = false;
        if (done || in.clock_synced) {  // a clock from GNSS, or from SNTP meanwhile: next is the daily refresh
            retry_ms_ = kFirstRetryMs;
            next_at_ = now + kRefreshMs;
        } else {
            next_at_ = now + retry_ms_;
            retry_ms_ = retry_ms_ >= kMaxRetryMs / 2 ? kMaxRetryMs : retry_ms_ * 2;
        }
    }

    bool started_ = false;
    bool window_ = false;
    bool holding_ = false;
    Why purpose_ = Why::Sync;
    Why why_ = Why::Off;
    uint32_t window_at_ = 0;
    uint32_t next_at_ = 0;
    uint32_t hold_until_ = 0;
    uint32_t retry_ms_ = kFirstRetryMs;
    uint32_t syncs_at_open_ = 0;
};

}  // namespace bothy::power
