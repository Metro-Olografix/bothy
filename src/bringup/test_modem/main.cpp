// test_modem (docs/09 bring-up step 10, Q3, Q15): modem power-up, identity, SIM, registration, IMS state.
//
// READ-ONLY: no AT command here writes NV settings (no AT+CNMP=, no IMS XML, no AT*PROD; CLAUDE.md, D15). Every
// command is in the A76XX AT manual V1.09 (references/_txt/A76XX_Series_AT_Command_Manual_V1.09.txt) except
// AT+SIMCOMATI (named in docs/02, not in the manual: ERROR is an acceptable answer) and AT+CSHELL=? (docs/09 Q15:
// probe once whether the undocumented root-shell command of the SIM7600G exists here).
// IMEI/IMSI/ICCID are masked in the log; numbers and SMS text are never printed (CLAUDE.md). Type "raw" + Enter for
// an unmasked AT passthrough on your own console.
#include <Arduino.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

namespace {
Xl9555 io;
HardwareSerial& at = Serial1;
volatile uint32_t ri_edges = 0;
void IRAM_ATTR onRi() { ++ri_edges; }
bool raw_mode = false;

// Mask every digit run longer than 6 except its last 4 (IMEI, IMSI, ICCID, phone numbers).
String mask(const String& s) {
    String out;
    int run_start = -1;
    for (int i = 0; i <= (int)s.length(); ++i) {
        const bool digit = i < (int)s.length() && isDigit(s[i]);
        if (digit && run_start < 0) run_start = i;
        if (!digit && run_start >= 0) {
            const int n = i - run_start;
            for (int j = 0; j < n; ++j) out += (n > 6 && j < n - 4) ? '*' : s[run_start + j];
            run_start = -1;
        }
        if (!digit && i < (int)s.length()) out += s[i];
    }
    return out;
}

// Send one command and print the lines until OK/ERROR or the timeout (manual "Max Response Time").
bool cmd(const char* c, uint32_t timeout_ms = 2000) {
    while (at.available()) at.read();
    at.print(c);
    at.print("\r");
    Serial.printf("[modem] > %s\n", c);
    String line;
    const uint32_t t0 = millis();
    while (millis() - t0 < timeout_ms) {
        while (at.available()) {
            const char ch = at.read();
            if (ch == '\r') continue;
            if (ch != '\n') {
                if (line.length() < 256) line += ch;
                continue;
            }
            if (line.length()) {
                Serial.printf("[modem] < %s\n", mask(line).c_str());
                if (line == "OK") return true;
                if (line.startsWith("ERROR") || line.startsWith("+CME ERROR")) return false;
            }
            line = "";
        }
        delay(5);
    }
    Serial.println("[modem] (timeout)");
    return false;
}

bool waitAt(uint32_t total_ms) {
    const uint32_t t0 = millis();
    while (millis() - t0 < total_ms) {
        if (cmd("AT", 1000)) return true;  // docs/02: poll "AT" every ~200 ms with a 1000 ms timeout
        delay(200);
    }
    return false;
}

// Power-up sequence of docs/02 (LilyGO examples/factory/factory.ino:990-1020).
bool powerUp() {
    io.set(XL9555_MODEM_PWRKEY, false);  // key released
    io.set(XL9555_MODEM_EN, true);       // modem rail (SGM6609)
    Serial.println("[modem] rail on, waiting 1500 ms");
    delay(1500);
    if (waitAt(1500)) return true;
    Serial.println("[modem] silent: pulsing PWRKEY 1100 ms");
    io.set(XL9555_MODEM_PWRKEY, false);
    delay(100);
    io.set(XL9555_MODEM_PWRKEY, true);
    delay(1100);
    io.set(XL9555_MODEM_PWRKEY, false);
    return waitAt(20000);
}
}  // namespace

void setup() {
    banner("test_modem");
    beginI2c();
    expanderSafeDefaults(io);  // modem rail OFF and PWRKEY released first
    at.begin(MODEM_BAUD, SERIAL_8N1, MODEM_UART_RX, MODEM_UART_TX);
    pinMode(MODEM_DTR, OUTPUT);
    digitalWrite(MODEM_DTR, LOW);  // DTR LOW = awake (docs/02 sleep section)
    // INPUT_PULLUP: with the modem rail off the 1.8 V level shifter leaves GPIO7 floating; with plain INPUT it
    // produced hundreds of false falling edges after AT+CPOF (device, 2026-12-08).
    pinMode(MODEM_RI, INPUT_PULLUP);
    attachInterrupt(MODEM_RI, onRi, FALLING);

    const uint32_t t0 = millis();
    if (!powerUp()) {
        Serial.println("[modem] no answer to AT. Check the rail (VDD4V2) and the PWRKEY line.");
        return;
    }
    Serial.printf("[modem] AT answered after %lu ms\n", (unsigned long)(millis() - t0));
    cmd("ATE0");
    cmd("ATI");
    cmd("AT+CGMM");
    cmd("AT+CGMR");
    cmd("AT+SIMCOMATI");
    cmd("AT+GSN");
    cmd("AT+CPIN?", 5000);
    cmd("AT+CICCID");
    cmd("AT+CIMI");
    cmd("AT+CSQ");
    cmd("AT+CREG?");
    cmd("AT+CEREG?");
    cmd("AT+COPS?", 5000);
    cmd("AT+CPSI?");
    cmd("AT+CNMP?");  // read only: 2 = automatic is expected (D15)
    cmd("at*imsrcfg=\"switch\"");
    cmd("AT+CSCLK?");
    cmd("AT+CFGRI?");
    cmd("AT+AUTOREGCFG?");  // docs/13 section 9: must be disabled
    cmd("AT+CSHELL=?");     // docs/09 Q15: ERROR expected
    Serial.printf("[modem] RI edges so far %lu\n", (unsigned long)ri_edges);
    Serial.println("[test] test_modem: done. Type \"raw\" + Enter for an AT passthrough, \"off\" to power down.");
}

void loop() {
    static String input;
    while (Serial.available()) {
        const char c = Serial.read();
        if (c == '\n' || c == '\r') {
            if (input == "raw") {
                raw_mode = true;
                Serial.println("[modem] raw passthrough on (unmasked; your console only)");
            } else if (input == "off") {
                cmd("AT+CPOF", 5000);  // docs/02 power-off, then cut the rail
                io.set(XL9555_MODEM_EN, false);
                Serial.println("[modem] powered off");
            } else if (raw_mode && input.length()) {
                at.print(input);
                at.print("\r");
            }
            input = "";
        } else if (input.length() < 200) {
            input += c;
        }
    }
    while (at.available()) {
        const char c = at.read();
        if (raw_mode) Serial.write(c);
    }
    static uint32_t last_ri = 0;
    if (ri_edges != last_ri) {
        last_ri = ri_edges;
        Serial.printf("[modem] RI pulse (%lu total)\n", (unsigned long)last_ri);
    }
    delay(5);
}
