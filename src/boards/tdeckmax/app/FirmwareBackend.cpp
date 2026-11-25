#include "app/FirmwareBackend.h"

#include <Arduino.h>

#include "config/BoardConfig.h"

namespace bothy::fw {
namespace {
// Log a stub once per name, so a UI action that fires every frame does not flood the console.
void stub(const char* tag, const char* what) {
    static const char* seen[32];
    static size_t n = 0;
    for (size_t i = 0; i < n; ++i)
        if (seen[i] == what) return;
    if (n < sizeof seen / sizeof seen[0]) seen[n++] = what;
    Serial.printf("[%s] %s: not wired yet (A4 stub)\n", tag, what);
}
}  // namespace

void FirmwareBackend::load(model::Model& m) {
    model_ = &m;
    // Nothing is started in A4: say so instead of showing a healthy device.
    m.status.storage_ok = false;          // microSD not mounted yet (M0)
    m.status.lora_ok = false;             // SX1262 not started yet (M1)
    m.status.modem = model::ModemState::Off;  // modem task comes in M3
    m.status.gnss = model::GnssState::Off;
    m.status.battery_pct = -1;            // BQ27220 not read yet (M0)
    // LoRa parameters of BoardConfig.h (owner decisions D9/D16).
    char summary[64];
    snprintf(summary, sizeof summary, "%.3f MHz, BW %lu kHz, SF %d, CR 4/%d (not started)",
             LORA_DEFAULT_FREQ / 1e6, (unsigned long)(LORA_DEFAULT_BW / 1000), LORA_DEFAULT_SF, LORA_DEFAULT_CR);
    m.mesh.lora_summary = summary;
    Serial.println("[ui] backend: stub, no services running (roadmap A4)");
}

void FirmwareBackend::poll(model::Model&, uint32_t, std::vector<ui::Change>&) {}

int64_t FirmwareBackend::now() { return 0; }  // unknown until network time or GNSS (D17)

// No real lock until phase C (D13): the screen PIN only exists so the UI flow can be exercised.
// TODO(phase C): replace with the KDF-backed check in docs/13-security.md section 6.
bool FirmwareBackend::unlock(const std::string& pin) {
    stub("ui", "unlock");
    return pin == "1234";  // the simulator's default PIN
}
void FirmwareBackend::locked() { stub("ui", "locked"); }

uint32_t FirmwareBackend::openConversation(model::Kind, const std::string&, const std::string&) {
    stub("lxmf", "openConversation");
    return next_conv_id_++;
}
void FirmwareBackend::sendMessage(uint32_t, const std::string&) { stub("lxmf", "sendMessage"); }
void FirmwareBackend::markRead(uint32_t) { stub("lxmf", "markRead"); }
void FirmwareBackend::setFavourite(uint32_t, bool) { stub("lxmf", "setFavourite"); }

void FirmwareBackend::dial(const std::string&) { stub("modem", "dial"); }
void FirmwareBackend::answer() { stub("modem", "answer"); }
void FirmwareBackend::hangUp() { stub("modem", "hangUp"); }
void FirmwareBackend::dtmf(char) { stub("modem", "dtmf"); }
void FirmwareBackend::setMute(bool) { stub("modem", "setMute"); }
void FirmwareBackend::setVolume(uint8_t) { stub("modem", "setVolume"); }
void FirmwareBackend::markCallsSeen() { stub("modem", "markCallsSeen"); }
void FirmwareBackend::acknowledgeWarning(uint32_t) { stub("cbs", "acknowledgeWarning"); }
// Voice notes (D21): ES8311 capture/playback + Codec2 700C + LXMF audio field come with the audio integration.
void FirmwareBackend::startMemo(uint32_t) { stub("memo", "startMemo"); }
void FirmwareBackend::stopMemo(bool) { stub("memo", "stopMemo"); }
void FirmwareBackend::playMemo(uint32_t, uint32_t) { stub("memo", "playMemo"); }

void FirmwareBackend::syncNow() { stub("net", "syncNow (LTE data deferred, D1)"); }
void FirmwareBackend::announce() { stub("rns", "announce"); }
void FirmwareBackend::syncPropagation() { stub("rns", "syncPropagation"); }

void FirmwareBackend::saveSettings(const model::Settings&) { stub("cfg", "saveSettings"); }
void FirmwareBackend::saveContact(const model::Contact&) { stub("cfg", "saveContact"); }
void FirmwareBackend::saveNote(const model::Note&) { stub("cfg", "saveNote"); }
void FirmwareBackend::deleteNote(uint32_t) { stub("cfg", "deleteNote"); }

void FirmwareBackend::alert(ui::Alert) { stub("pwr", "alert (haptics)"); }
// Front light PWM on GPIO41 (BoardConfig.h EPD_FRONTLIGHT_PWM). Levels 0..3 from Settings > Display; the duty
// values are a first guess, tuned in M0 (docs/09 Q9: PWM ranges).
void FirmwareBackend::setFrontlight(uint8_t level) {
    static bool attached = false;
    if (!attached) {
        ledcAttach(EPD_FRONTLIGHT_PWM, 5000, 8);
        attached = true;
    }
    static const uint8_t kDuty[4] = {0, 40, 120, 255};
    ledcWrite(EPD_FRONTLIGHT_PWM, kDuty[level & 3]);
}

}  // namespace bothy::fw
