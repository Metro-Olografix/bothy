#pragma once

#include <Arduino.h>
#include <atomic>
#include "config/Config.h"

#if HAS_GPS

#include <HardwareSerial.h>
#include <Preferences.h>
#include "hal/NMEAParser.h"
#include "hal/UbxTime.h"
#include "config/BoardConfig.h"

class GPSManager {
public:
    void setPowerControl(bool (*control)(bool)) { _powerControl = control; }
    void begin();
    void loop();       // Non-blocking: reads available UART bytes, feeds parser
    bool stop();  // Disable UART, clear state. BOTHY: false = the receiver is not confirmed off

    // Time
    bool hasTimeFix() const { return _timeValid; }

    // Location
    bool hasLocationFix() const { return _locationValid; }
    double latitude() const { return _parser.data().latitude; }
    double longitude() const { return _parser.data().longitude; }
    double altitude() const { return _parser.data().altitude; }
    int satellites() const { return _parser.data().satellites; }
    double hdop() const { return _parser.data().hdop; }
    uint8_t fixQuality() const { return _parser.data().fixQuality; }

    // Diagnostics
    uint32_t charsProcessed() const { return _parser.charsProcessed(); }
    uint32_t sentencesParsed() const { return _parser.sentencesParsed(); }
    uint32_t fixAgeMs() const;
    uint32_t timeSyncCount() const { return _timeSyncCount; }
    bool isRunning() const { return _running; }
    uint32_t baudRate() const { return _running ? BAUD_RATES[_baudAttemptIdx] : 0; }
    bool baudDetected() const { return _baudDetected; }
    void printDiagnostics() const;
    // UBX-NAV-TIMEUTC answers seen and the last one (diagnostics; console `gps`, `gps ubx` polls once).
    uint32_t ubxAnswers() const { return _ubxAnswers; }
    const handheld::gnss::UbxUtc& ubxLast() const { return _ubx.utc(); }
    void requestUbxTime() { _ubxRequested.store(true); }  // any task

    // Configuration (set from outside before or after begin())
    void setPosixTZ(const char* tz);
    void setTimeEnabled(bool enable) {
        if (enable && !_timeEnabled) _lastTimeSyncMs = millis() - TIME_SYNC_INTERVAL_MS;
        _timeEnabled = enable;
        if (!enable) _timeValid = false;
    }
    void setLocationSaved(bool saved) { _locationSaved = saved; }  // BOTHY (D45): false = never into NVS
    void setLocationEnabled(bool enable) {
        _parser.setParseLocation(enable);
        if (!enable) { _locationValid = false; _parser.data().locationValid = false; }
    }

private:
    bool syncSystemTime();
    bool setClock(int year, int month, int day, int hour, int minute, int second, bool trusted, const char* source);
    void pollUbxTime();
    void onUbxTime();
    uint32_t _ubxAnswers = 0;
    std::atomic<bool> _ubxRequested{false};
    handheld::gnss::UbxReader _ubx;
    unsigned long _lastUbxPollMs = 0;
    static constexpr unsigned long UBX_POLL_INTERVAL_MS = 5000;
    void restoreTimeFromNVS();
    void persistToNVS();

    bool (*_powerControl)(bool) = nullptr;
    NMEAParser _parser;
    HardwareSerial _serial{2};   // UART2 on ESP32-S3
    bool _running = false;
    bool _timeEnabled = true;
    bool _nvsRestored = false;  // BOTHY (D38): the NVS seed is applied once per boot
    bool _timeValid = false;
    bool _locationValid = false;
    bool _locationSaved = false;
    unsigned long _lastTimeSyncMs = 0;
    unsigned long _lastFixMs = 0;
    unsigned long _lastPersistMs = 0;
    uint32_t _timeSyncCount = 0;
    char _posixTZ[48] = "EST5EDT,M3.2.0,M11.1.0";  // POSIX TZ string

    // Baud auto-detect state
    bool _baudDetected = false;
    // A fix at millis()==0 is valid; pack this flag in existing padding.
    bool _hadLocationFix = false;
    int _baudAttemptIdx = 0;
    unsigned long _baudAttemptStart = 0;
    static constexpr uint32_t BAUD_RATES[] = {38400, 115200, 9600};
    static constexpr int BAUD_RATE_COUNT = 3;
    static constexpr unsigned long BAUD_DETECT_TIMEOUT_MS = 3000;

    static constexpr unsigned long TIME_SYNC_INTERVAL_MS = 60000;   // Re-sync every 60s
    static constexpr unsigned long PERSIST_INTERVAL_MS = 300000;     // Persist to NVS every 5 min
    static constexpr unsigned long FIX_TIMEOUT_MS = 10000;           // Fix stale after 10s

    static constexpr const char* NVS_NAMESPACE = "bothy_gps";  // Bothy: own NVS namespaces only (AGENTS.md)
};

#endif // HAS_GPS
