// Bothy on the T-Deck Max.
//
// Boot order (AGENTS.md: the XL9555 comes before LoRa, touch, keyboard and modem):
//   1. entropy seeded inside a bootloader_random_enable() window (docs/13 §7)
//   2. XL9555 safe defaults: modem rail OFF, LoRa/GPS/IMU rails on, resets released (docs/09 step 3)
//   3. e-paper (GxEPD2) and LVGL, so the boot screen shows the stages that follow
//   4. keyboard (TCA8418), touch, haptics
//   5. mesh (app/Mesh: SX1262, flash/SD stores, identity, Reticulum/LXMF runtime, service task on core 0, M1)
//   6. the modem task (app/Telephony), then the Bothy UI (src/ui)
//   The modem task (app/Telephony, M3): powers the A7682E up and registers (no SIM PIN, D14; no AT+CNMP, D15)
// Touch: CST66xx (hal/Touch, identified 2026-12-08). Not yet: power manager (M4).
// LoRa transmits announces (D9 parameters).

#include <Arduino.h>
#include <esp_app_desc.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <esp_psram.h>
#include <Wire.h>

#include "hal/I2cBus.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <lvgl.h>

#include "BootScreen.h"
#include "EpdFlush.h"
#include "InputQueue.h"
#include "TouchKeyFilter.h"
#include "Shell.h"
#include "Theme.h"
#include "app/EpdPanel.h"
#include "app/FirmwareBackend.h"
#include "app/DataLink.h"
#include "app/Mesh.h"
#include "app/PowerLog.h"
#include "app/RrcConsole.h"
#include "app/Telephony.h"
#include "config/BoardConfig.h"
#include "entropy/EspEntropySource.h"
#include "hal/Keyboard.h"
#include "hal/Haptics.h"
#include "hal/Touch.h"
#include "hal/Xl9555.h"
#include "voice/AudioDevice.h"
#include "voice/VoiceWorker.h"
#include "ratspeak_protocol.h"  // Rust core, built without rsLXST (A3)

SET_LOOP_TASK_STACK_SIZE(16384);  // ratspeak's UI loop size: ServiceClient copies history windows on this stack

#ifndef BOTHY_VERSION
#define BOTHY_VERSION "0.1.0-dev"
#endif

bool bothyMemoForeground();  // FirmwareBackend.cpp: a voice note view is recording or playing

namespace {

constexpr int16_t kW = TFT_WIDTH;   // 240, portrait (docs/04)
constexpr int16_t kH = TFT_HEIGHT;  // 320

bothy::fw::EpdPanel panel(kW, kH);
bothy::fw::FirmwareBackend backend;
uint8_t* ink = nullptr;  // whole-frame ink mask handed to the panel, in PSRAM
bothy::hal::Xl9555 expander;
bothy::hal::Keyboard keyboard;
bothy::hal::Touch touch;
bothy::hal::Haptics haptics;
bothy::hal::TouchReport lastTouch;  // pointer state for LVGL
bothy::ui::InputQueue input;  // keyboard + touch keys in press order: shell first, then LVGL (src/ui/InputQueue.h)
bothy::entropy::EspEntropySource entropySource;
bothy::entropy::Entropy entropy(entropySource);

// Seed the DRBG from the hardware RNG inside a bootloader_random_enable() window, before anything can ask for key
// material (docs/13-security.md section 7). Must run before any RF or ADC user starts; Bothy has none.
void seedEntropy() {
    const uint32_t t0 = millis();
    const auto st = entropy.seed();
    if (st == bothy::entropy::Entropy::Status::Ok) {
        bothy::entropy::setGlobal(&entropy);
        Serial.printf("[rng] seeded: %lu samples + 1024 start-up, RCT cutoff %lu, APT cutoff %lu, %lu ms\n",
                      (unsigned long)entropy.samplesPerSeed(), (unsigned long)entropy.health().rctCutoff(),
                      (unsigned long)entropy.health().aptCutoff(), (unsigned long)(millis() - t0));
    } else {
        // No global instance: any key generation aborts instead of using weak bytes.
        Serial.printf("[rng] FAILED (status %d): no key material can be generated\n", int(st));
    }
}

void printBuildInfo() {
    const esp_app_desc_t* app = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash_bytes = 0;
    esp_flash_get_size(nullptr, &flash_bytes);
    Serial.printf("[boot] bothyOS %s (%s), built %s %s\n", BOTHY_VERSION, app->version, app->date, app->time);
    Serial.printf("[boot] ESP-IDF %s, Arduino %d.%d.%d\n", esp_get_idf_version(), ESP_ARDUINO_VERSION_MAJOR,
                  ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
    Serial.printf("[boot] chip ESP32-S3 rev v%d.%d, %d cores\n", chip.revision / 100, chip.revision % 100,
                  chip.cores);
    Serial.printf("[boot] flash %lu MB (expected 16)\n", (unsigned long)(flash_bytes / (1024 * 1024)));
    Serial.printf("[boot] PSRAM %u KB (expected 8192, QSPI)\n", (unsigned)(esp_psram_get_size() / 1024));
}

// Proves the Rust core links and its allocator works on the C heap. No identity is created or loaded.
void checkProtocolCore() {
    Serial.printf("[rns] core %s\n", rs_handheld_rns_version());
    rs_handheld_rns_t* ctx = nullptr;
    const rs_handheld_status_t st = rs_handheld_rns_init(&ctx);
    if (st != RS_HANDHELD_OK || ctx == nullptr) {
        Serial.printf("[rns] init failed: status %d\n", (int)st);
        return;
    }
    // No identity and no transport node yet, so NOT_READY (4) is the expected answer.
    Serial.printf("[rns] context ok, status %d (expected 4 = not ready)\n", (int)rs_handheld_rns_status(ctx));
    rs_handheld_rns_shutdown(ctx);
}

// direct_mode = 1 (like the simulator): LVGL redraws only what changed, src/ui/EpdFlush.h copies it into `ink`.
void flushCb(lv_disp_drv_t* drv, const lv_area_t*, lv_color_t* color_p) {
    if (lv_disp_flush_is_last(drv)) panel.setFrame(ink, bothy::ui::copyRedrawnAreas(color_p, ink, kW, kH), millis());
    lv_disp_flush_ready(drv);
}

// One press + one release per key, like sim/main.cpp keypadRead. TODO(M0/M2): the three touch keys.
void keypadRead(lv_indev_drv_t*, lv_indev_data_t* data) {
    static uint32_t last = 0;
    static bool release_pending = false;
    if (release_pending) {
        data->key = last;
        data->state = LV_INDEV_STATE_RELEASED;
        release_pending = false;
    } else if (input.nextForLvgl(last)) {
        data->key = last;
        data->state = LV_INDEV_STATE_PRESSED;
        release_pending = true;
    } else {
        data->key = last;
        data->state = LV_INDEV_STATE_RELEASED;
    }
    data->continue_reading = release_pending;  // press and release in one read; the next key comes from pumpInput
}

// Touch (hal/Touch, CST66xx): screen coordinates to LVGL's pointer; the three touch keys to the shell.
// Raw coordinates are used as-is (controller resolution 240 x 320 = the panel): orientation and the key-id order
// (heart / circle / send, docs/09 Q9) are logged on every press until the owner confirms them.
void pointerRead(lv_indev_drv_t*, lv_indev_data_t* data) {
    data->point.x = lv_coord_t(lastTouch.x < kW ? lastTouch.x : kW - 1);
    data->point.y = lv_coord_t(lastTouch.y < kH ? lastTouch.y : kH - 1);
    data->state = lastTouch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void pollTouch() {
    // One action per press: the controller repeats "down" while a key is held, and the action itself (a page
    // redraw) can keep this loop away for 0.5 s. The rules and their history are in src/ui/TouchKeyFilter.h.
    static bothy::ui::TouchKeyFilter keys;
    bothy::hal::TouchReport r;
    bool any = false;
    while (touch.poll(r)) {
        any = true;
        const uint32_t now = millis();
        bothy::ui::shell::activity();
        if (r.key) {
            const uint8_t id = r.key_id > 2 ? 2 : r.key_id;
            const bool was = keys.held(id);
            const bool act = keys.key(id, r.key_down, now);
            if (was != r.key_down)
                Serial.printf("[touch] key id %u %s%s\n", unsigned(r.key_id), r.key_down ? "down" : "up",
                              r.key_down && !act ? " (ignored: same press)" : "");
            if (act) input.touch(id);  // in line with typed keys
            continue;
        }
        keys.other(now);  // an empty or a screen report: no key is held
        if (r.down && !lastTouch.down) Serial.printf("[touch] down at %u,%u\n", unsigned(r.x), unsigned(r.y));
        lastTouch = r;
    }
    // Missed release report: nothing waiting and no report for 300 ms means the finger is gone. Checked after
    // reading, never before (a stalled loop must not forget a key that is still being reported).
    if (!any && keys.idle(millis())) lastTouch.down = false;
}

void pollKeyboard() {
    while (const uint32_t k = keyboard.poll()) input.key(k);
}

// The shell sees every key first (back, shortcuts, PIN, send), then LVGL, and only after LVGL has taken the keys
// before it: an Enter at the end of a burst no longer sends half a message (src/ui/InputQueue.h, sim/main.cpp).
void pumpInput() {
    namespace shell = bothy::ui::shell;
    input.pump([](uint32_t k) { return shell::running() && shell::key(k); },
               [](uint8_t id) {
                   using K = shell::TouchKey;
                   if (shell::running()) shell::touchKey(id == 0 ? K::Left : id == 1 ? K::Center : K::Right);
               });
}

}  // namespace

// Amplifier for the ES8311 speaker path (voice/AudioDevice.cpp): XL9555 P06. P12 stays LOW (ES8311 route, the safe
// default); a cellular call switches it to the modem (app/Telephony) and is not mixed with voice notes.
void bothyAudioSpeaker(bool on) { bothy::fw::phone::speaker(expander, on); }
// LoRa antenna (D37, Settings > Interfaces > LoRa): XL9555 P04 drives the SKY13453 RF switch, HIGH = internal,
// LOW = external SMA (docs/01 "XL9555 pins", TDeckMaxBoard.h BOARD_XL9555_04_LORA_SEL). Logged once at boot (loadSettings) and then on every change.
void bothyLoraAntenna(bool external) {
    static int applied = -1;  // unknown until the first call, so the boot setting is always written and logged
    if (applied == int(external)) return;
    if (expander.set(XL9555_LORA_SEL, !external)) applied = int(external);
    Serial.printf("[lora] antenna %s%s\n", external ? "external (SMA)" : "internal", applied == int(external) ? "" : " FAILED");
}
// GNSS rail (D38, src/power/GnssPolicy.h): XL9555 P02 (docs/01 "XL9555 pins", TDeckMaxBoard.h BOARD_XL9555_02_GPS_EN).
// With the rail off the ESP32's TX pin (GPS_TX, GPIO16) would drive the unpowered receiver's RX through its
// protection diodes: it goes back to a plain input first (GPSManager::stop has already ended the UART).
// TODO(D38): measure the receiver's start after a power cycle (does V_BCKP keep its RTC? docs/09 Q29).
bool bothyGnssPower(bool on) {
    if (!on) pinMode(GPS_TX, INPUT);
    return expander.set(XL9555_GPS_EN, on);
}
// Power log (D38): e-paper refreshes since boot and the expander's output word (every rail and route at once).
uint32_t bothyEpdRefreshes() { return panel.policy().partialCount() + panel.policy().fullCount(); }
uint16_t bothyRails() { return expander.outputs(); }
// Power menu (FirmwareBackend::restart / powerOff). `ready` = the mesh reported it is quiesced; without that answer
// the shutdown goes ahead after 8 s anyway. The loop runs it once the panel has drawn the last frame.
namespace {
uint8_t shutdownKind = 0;  // 0 none, 1 restart, 2 power off
uint32_t shutdownAt = 0;
}  // namespace
void bothyShutdown(bool off, bool ready) {
    if (!shutdownKind) shutdownAt = millis() + 8000;
    shutdownKind = off ? 2 : 1;
    if (ready) shutdownAt = millis();
}

// FirmwareBackend::alert(): one DRV2605 effect (hal/Haptics.h). UI task only.
void bothyHaptic(uint8_t effect) { haptics.play(effect); }
void bothyAudioSlotEnergy(double& left, double& right);  // DIAG, voice/AudioDevice.cpp

namespace {

// Console "audio": 2 s from the microphone (RMS, peak, DC: a dead or swapped data line reads all zero or a constant,
// docs/09 Q7), then a 0.4 s 1 kHz beep at low volume. Blocks the UI for ~3 s; bring-up only.
void audioTest() {
    handheld::voice::AudioDevice dev;
    if (!dev.prepare(30, true)) {
        Serial.println("[audio] ES8311 capture did not start");
        return;
    }
    int16_t pcm[160];
    int64_t sum = 0, sq = 0;
    int peak = 0;
    size_t n = 0, chunks = 0;
    const uint32_t t0 = millis();
    for (int i = 0; i < 100; ++i) {  // 100 x 20 ms
        if (dev.read(pcm, 160) != 160) continue;
        ++chunks;
        for (int16_t v : pcm) {
            sum += v;
            sq += int64_t(v) * v;
            peak = std::max(peak, std::abs(int(v)));
            ++n;
        }
    }
    const double mean = n ? double(sum) / n : 0, rms = n ? std::sqrt(double(sq) / n - mean * mean) : 0;
    Serial.printf("[audio] mic: %u/100 chunks in %lu ms (expect ~2000), RMS %.1f, peak %d, DC %.1f (8 kHz, 16 bit)\n",
                  unsigned(chunks), (unsigned long)(millis() - t0), rms, peak, mean);
    double l = 0, r = 0;
    bothyAudioSlotEnergy(l, r);
    Serial.printf("[audio] slot RMS left %.1f right %.1f (16 kHz)\n", std::sqrt(l / 32000.0), std::sqrt(r / 32000.0));
    if (!dev.capture(false)) {
        Serial.println("[audio] ES8311 playback did not start");
        dev.end();
        return;
    }
    for (int i = 0; i < 20; ++i) {  // 20 x 20 ms of 1 kHz at 8 kHz
        for (int k = 0; k < 160; ++k) pcm[k] = int16_t(8000 * std::sin(2 * M_PI * 1000.0 * (i * 160 + k) / 8000.0));
        dev.write(pcm, 160);
    }
    dev.drain();
    dev.end();
    Serial.println("[audio] beep played (listen: 0.4 s, 1 kHz)");
}

// Bring-up console on USB serial: mesh commands (app/Mesh.h). Lines up to 200 characters.
void pollConsole() {
    static char line[201];
    static size_t len = 0;
    while (Serial.available()) {
        const char c = char(Serial.read());
        if (c == '\r' || c == '\n') {
            line[len] = 0;
            if (!len) {
            } else if (!std::strcmp(line, "power")) {
                bothy::fw::powerlog::print();  // D38: battery, what is on, the SD log's status
            } else if (!std::strcmp(line, "power flush")) {
                bothy::fw::powerlog::flush();
                bothy::fw::powerlog::print();
            } else if (!std::strcmp(line, "lte up")) {
                backend.consoleData(true);  // held up until "lte down" (D25 on-demand policy)
            } else if (!std::strcmp(line, "apn")) {
                bothy::fw::phone::pdp("");
            } else if (!std::strncmp(line, "apn ", 4)) {
                if (!bothy::fw::phone::pdp(line + 4)) Serial.println("[lte] invalid APN or modem busy");
            } else if (!std::strcmp(line, "antenna internal") || !std::strcmp(line, "antenna external")) {
                // Test only (probe comparisons, D37): switches the RF path without touching the saved setting;
                // Settings > LoRa > Antenna or a reboot brings the saved choice back.
                bothyLoraAntenna(line[8] == 'e');
            } else if (!std::strcmp(line, "lte down")) {
                backend.consoleData(false);
            } else if (!std::strncmp(line, "ifac ", 5)) {
                // ifac <lora|hub> <network_name> <passphrase> | ifac <lora|hub> off. Same path as Reticulum >
                // Advanced (D8): saved and applied live. Never echoes the name or the passphrase.
                char which[8] = {}, name[65] = {}, pass[65] = {};
                const int n = std::sscanf(line + 5, "%7s %64s %64s", which, name, pass);
                const bool lora = !std::strcmp(which, "lora"), hub = !std::strcmp(which, "hub");
                const bool off = n == 2 && !std::strcmp(name, "off");
                if ((!lora && !hub) || (n != 3 && !off)) {
                    Serial.println("[rns] usage: ifac <lora|hub> <network_name> <passphrase> | ifac <lora|hub> off");
                } else {
                    auto& st = bothy::ui::shell::model().settings;
                    bothy::model::Ifac& f = lora ? st.lora_ifac : st.hub_ifac;
                    f = off ? bothy::model::Ifac{} : bothy::model::Ifac{name, pass};
                    bothy::ui::shell::settingsChanged();
                    Serial.printf("[rns] IFAC for %s %s (saved, applied live)\n", lora ? "LoRa" : "the hub",
                                  off ? "removed" : "set");
                }
                std::memset(line, 0, sizeof line);
                std::memset(pass, 0, sizeof pass);
            } else if (!std::strncmp(line, "hub ", 4)) {
                // Same path as Settings > Interfaces > LTE > Hub: saved and applied live (D25).
                char host[128];
                unsigned port = 0;
                if (std::sscanf(line + 4, "%127s %u", host, &port) != 2 || !port || port > 65535) {
                    Serial.println("[lte] usage: hub <host> <port>");
                } else {
                    auto& st = bothy::ui::shell::model().settings;
                    st.hub_host = host;
                    st.hub_port = uint16_t(port);
                    bothy::ui::shell::settingsChanged();
                    Serial.println("[net] hub saved, applied live");
                }
            } else if ((!std::strncmp(line, "rrc connect ", 12) && std::strlen(line) == 12 + 32) ||
                       !std::strcmp(line, "rrc off")) {
                // Through the backend like the Rooms app (D31). Never at boot (D32).
                backend.rrcConnect(line[4] == 'c' ? std::string(line + 12) : std::string());
                Serial.println(line[4] == 'c' ? "[rrc] connect" : "[rrc] off");
            } else if (!std::strncmp(line, "memo ", 5) && std::strlen(line) == 5 + 32) {
                backend.startMemo(backend.openConversation(bothy::model::Kind::Lxmf, line + 5, ""));
            } else if (!std::strcmp(line, "inbox")) {
                // Owner's explicit request on the console only: conversation titles and unread counts, and the most
                // recent LXMF conversation is loaded for "read". Never called automatically (AGENTS.md).
                auto& m = bothy::ui::shell::model();
                const bothy::model::Conversation* top = nullptr;
                for (const auto& c : m.conversations) {
                    Serial.printf("[inbox] #%lu %s \"%s\" %s, %u unread, %u loaded\n", (unsigned long)c.id,
                                  c.kind == bothy::model::Kind::Lxmf ? "LXMF" : "SMS", c.title.c_str(),
                                  c.address.c_str(), unsigned(c.unread), unsigned(c.messages.size()));
                    if (c.kind == bothy::model::Kind::Lxmf && (!top || c.unread > top->unread)) top = &c;
                }
                if (top) backend.openConversation(top->kind, top->address, top->title);
                Serial.printf("[inbox] %u conversations%s\n", unsigned(m.conversations.size()),
                              top ? "; loading the top one, then: read" : "");
            } else if (!std::strcmp(line, "read")) {
                // Owner's explicit request: print the loaded conversation (message text included). Not marked read.
                for (const auto& c : bothy::ui::shell::model().conversations) {
                    if (c.messages.size() < 2 && !c.unread) continue;
                    Serial.printf("[read] %s (%s)\n", c.title.c_str(), c.address.c_str());
                    for (const auto& msg : c.messages)
                        Serial.printf("[read]   %s t=%lld state=%d: %s\n", msg.outgoing ? "out" : "in ",
                                      (long long)msg.time, int(msg.state), msg.text.c_str());
                }
            } else if (!std::strcmp(line, "memo discard")) {
                backend.stopMemo(false);
            } else if (!std::strcmp(line, "memo send")) {
                backend.stopMemo(true);
            } else if (!std::strcmp(line, "haptic")) {
                // Plays "Strong Buzz" and checks the chip ran it: GO self-clears at the end (drv2605.txt reg 0x0C).
                const uint32_t t0 = millis();
                const bool started = haptics.play(bothy::hal::Haptics::StrongBuzz);
                bool seenBusy = false;
                while (millis() - t0 < 2000) {
                    const bool b = haptics.busy();
                    seenBusy |= b;
                    if (!b && millis() - t0 > 20) break;
                    delay(5);
                }
                Serial.printf("[haptic] effect started %d, GO seen set %d, cleared after %lu ms\n", started, seenBusy,
                              (unsigned long)(millis() - t0));
            } else if (!std::strcmp(line, "audio")) {
                audioTest();
            } else if (!std::strncmp(line, "wifi add ", 9)) {
                // wifi add "<name>" <password> | wifi add <name> <password>: same path as Settings > Interfaces >
                // Wi-Fi > Add network (D29): saved on top of the list, Wi-Fi turned on. Never echoes either value.
                const char* p = line + 9;
                std::string ssid, pass;
                if (*p == '"') {
                    const char* e = std::strchr(p + 1, '"');
                    if (e) {
                        ssid.assign(p + 1, e);
                        p = e + 1;
                    }
                } else {
                    const char* e = std::strchr(p, ' ');
                    ssid.assign(p, e ? e : p + std::strlen(p));
                    p = e ? e : p + std::strlen(p);
                }
                while (*p == ' ') ++p;
                pass = p;
                if (ssid.empty() || ssid.size() > 32 || pass.size() > 63 || (!pass.empty() && pass.size() < 8)) {
                    Serial.println("[wifi] usage: wifi add \"<name>\" <password> (name 1-32, password 8-63 or none)");
                } else {
                    auto& st = bothy::ui::shell::model().settings;
                    auto& nets = st.wifi_networks;
                    nets.erase(std::remove_if(nets.begin(), nets.end(),
                                              [&](const bothy::model::WifiNetwork& w) { return w.ssid == ssid; }),
                               nets.end());
                    bothy::model::WifiNetwork w;
                    w.ssid = ssid;
                    w.password = pass;
                    nets.insert(nets.begin(), w);
                    if (nets.size() > 8) nets.resize(8);
                    st.wifi_on = true;
                    bothy::ui::shell::settingsChanged();
                    Serial.printf("[wifi] network saved on top (%u saved), Wi-Fi on\n", unsigned(nets.size()));
                }
                std::fill(pass.begin(), pass.end(), '\0');
                std::memset(line, 0, sizeof line);
            } else if (!std::strcmp(line, "wifi on") || !std::strcmp(line, "wifi off")) {
                bothy::ui::shell::model().settings.wifi_on = line[6] == 'n';
                bothy::ui::shell::settingsChanged();
                Serial.printf("[wifi] %s (saved)\n", line[6] == 'n' ? "on" : "off");
            } else if (!std::strcmp(line, "wifi scan")) {
                backend.wifiScan();  // the count is logged by WifiLink; names only on the screen
            } else if (!std::strcmp(line, "wifi")) {
                // State only: no network names, no addresses (D29).
                const auto& st = bothy::ui::shell::model().status;
                static const char* kState[] = {"off", "joining", "connected", "no network"};
                static const char* kUp[] = {"none", "Wi-Fi", "LTE"};
                Serial.printf("[wifi] %s, RSSI %d dBm, saved networks %u; uplink %s, hub %s\n",
                              kState[uint8_t(st.wifi) & 3], int(st.wifi_rssi),
                              unsigned(bothy::ui::shell::model().settings.wifi_networks.size()),
                              kUp[uint8_t(st.uplink) % 3], st.hub_up ? "connected" : "not connected");
                Serial.printf("[mem] internal free %u, largest block %u, minimum ever %u\n",
                              unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                              unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                              unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
            } else if (!std::strcmp(line, "lte")) {
                Serial.printf("[lte] data link state %d (0 down, 1 starting, 2 up, 3 failed)\n",
                              int(bothy::fw::datalink::state()));
            } else if (!bothy::fw::mesh::command(line) && !bothy::fw::rrc::command(line)) {
                Serial.println("[con] commands: mesh, announce, nodes, prop, send <hex> <text>, rrc, hub, ifac, wifi [scan|on|off|add \"<name>\" <password>], gps, lte, lte up, lte down, apn [name], audio, haptic, inbox, read");
            }
            len = 0;
        } else if (len < sizeof(line) - 1) {
            line[len++] = c;
        }
    }
}

void requestFullRefresh() { panel.requestFull(millis()); }
void typing() { panel.typing(millis()); }
void keepMemoAlive() {
    if (::bothyMemoForeground()) handheld::voice::VoiceWorker::keepInputAlive();
}

// LVGL and the panel, before the other peripherals so the boot screen can show their progress.
bool startDisplay() {
    lv_init();

    static lv_disp_draw_buf_t draw_buf;
    const size_t px = size_t(kW) * kH;
    auto* buf = static_cast<lv_color_t*>(heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
    ink = static_cast<uint8_t*>(heap_caps_malloc(px, MALLOC_CAP_SPIRAM));
    if (!buf || !ink) {
        Serial.println("[ui] cannot allocate the frame buffers in PSRAM; UI not started");
        return false;
    }
    lv_disp_draw_buf_init(&draw_buf, buf, nullptr, px);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = kW;
    disp_drv.ver_res = kH;
    disp_drv.flush_cb = flushCb;
    disp_drv.draw_buf = &draw_buf;
    disp_drv.direct_mode = 1;
    lv_disp_t* disp = lv_disp_drv_register(&disp_drv);
    bothy::ui::theme::init(disp);
    // A fresh panel holds unknown content: the first refresh is always full.
    panel.requestFull(millis());
    return true;
}

// Draw what changed and wait until the panel has shown it: the policy's settle time, then the refresh itself
// (~0.7 s partial, ~1.2 s full). At most 3 s.
void pumpDisplay() {
    const uint32_t t0 = millis();
    do {
        lv_timer_handler();
        panel.tick(millis());
        delay(10);
    } while (!panel.idle(millis()) && millis() - t0 < 3000);
}

void startShell() {
    static lv_indev_drv_t key_drv;
    lv_indev_drv_init(&key_drv);
    key_drv.type = LV_INDEV_TYPE_KEYPAD;
    key_drv.read_cb = keypadRead;
    lv_indev_t* keypad = lv_indev_drv_register(&key_drv);

    static lv_indev_drv_t ptr_drv;
    lv_indev_drv_init(&ptr_drv);
    ptr_drv.type = LV_INDEV_TYPE_POINTER;
    ptr_drv.read_cb = pointerRead;
    lv_indev_drv_register(&ptr_drv);

    bothy::ui::shell::Hooks hooks;
    hooks.request_full_refresh = requestFullRefresh;
    hooks.typing = typing;
    bothy::ui::shell::Options so;
    // D13: no boot passphrase and no lock with real effect until phase C, so the device starts unlocked.
    so.start_locked = false;
    so.auto_lock = true;
    so.version = "bothyOS " BOTHY_VERSION;
    bothy::ui::shell::start(backend, keypad, hooks, so);
    Serial.println("[ui] shell started");
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(1500);  // give the USB CDC host time to open the port
    printBuildInfo();
    seedEntropy();
    checkProtocolCore();
    // Expander first: it gates every other peripheral, and it is the only way to be sure the modem rail is off
    // (the schematic suggests the rail may be enabled from power-on until this write, docs/09 Q23). The panel does
    // not hang off it, so the boot screen comes right after and shows the rest (sim/FakeBoot has the same stages).
    Wire.begin(I2C_SDA, I2C_SCL, I2C_FREQUENCY);
    const bool io = bothy::hal::expanderSafeDefaults(expander);
    Serial.printf("[io] XL9555 safe defaults %s\n", io ? "applied" : "FAILED");
    delay(50);  // rails settle before the devices behind them are touched
    panel.begin();  // starts the refresh task: the UI loop never waits for the panel (D33)
    const bool ui = startDisplay();

    using bothy::ui::boot::StageResult;
    static const char* const kStages[] = {"I/O expander", "Keyboard & touch", "Mesh (LoRa, Reticulum)", "Modem"};
    if (ui) {
        bothy::ui::boot::show(kStages, 4, "bothyOS " BOTHY_VERSION);
        bothy::ui::boot::stageBegin(0);
        bothy::ui::boot::stageEnd(0, io ? StageResult::Ok : StageResult::Failed, io ? nullptr : "XL9555 not found");
    }
    auto begin = [ui](uint8_t i) {
        if (!ui) return;
        bothy::ui::boot::stageBegin(i);
        pumpDisplay();  // the stage that is about to block is on screen while it runs
    };
    auto end = [ui](uint8_t i, bool ok, const char* why) {
        if (ui) bothy::ui::boot::stageEnd(i, ok ? StageResult::Ok : StageResult::Failed, ok ? nullptr : why);
    };

    begin(1);
    const bool kbd = keyboard.begin();
    Serial.printf("[kbd] TCA8418 %s\n", kbd ? "ready" : "not found");
    touch.begin(expander);
    haptics.begin(expander);
    end(1, kbd, "keyboard not found");

    begin(2);
    const bool mesh = bothy::fw::mesh::begin();
    if (!mesh) Serial.println("[mesh] not running");
    end(2, mesh, "mesh not running");

    // After the mesh: the SD card (SMS store, D14) is mounted by then. D13: the phone starts at boot.
    begin(3);
    const bool phone = bothy::fw::phone::begin(expander);
    end(3, phone, "modem task not started");

    if (ui) {
        bothy::ui::boot::finish();
        pumpDisplay();
        delay(600);  // the result stays readable for a moment
        startShell();
    }
}

// The two side buttons are RST (hardware reset, not readable) and BOOT (GPIO0, docs/01 "BOOT button GPIO0";
// TDeckMaxBoard.h BOARD_BOOT_PIN 0), found 2026-12-08. After boot GPIO0 is an ordinary input with the button to
// ground: a short press scrolls the page down, a hold of 600 ms scrolls it up (touch drags are slow on e-paper).
void pollBootButton(uint32_t now) {
    static bool init = false, down = false, longDone = false;
    static uint32_t since = 0, lastChange = 0;
    if (!init) {
        pinMode(0, INPUT_PULLUP);
        init = true;
    }
    const bool pressed = digitalRead(0) == LOW;
    if (pressed != down && now - lastChange >= 30) {  // 30 ms debounce
        lastChange = now;
        down = pressed;
        if (pressed) {
            since = now;
            longDone = false;
        } else if (!longDone && bothy::ui::shell::running()) {
            bothy::ui::shell::scrollPage(+1);
        }
    }
    if (down && !longDone && now - since >= 600) {
        longDone = true;
        if (bothy::ui::shell::running()) bothy::ui::shell::scrollPage(-1);
    }
}

// Charger REG09 bit 5 = BATFET_DIS on both the SY6970 and the BQ25896 (XPowersLib PowersSY6970.tpp:846,
// PowersBQ25896.tpp:923; LilyGO factory ui_shutdown_on() calls PPM.shutdown()). It cuts the battery path, so it only
// switches the device off when it runs from the battery; power comes back with USB (XPowersLib comment, :835-837).
bool chargerBatfet(bool off) {
    const bothy::hal::I2cGuard i2c;
    for (const uint8_t addr : {uint8_t(CHARGER_ADDR_SY6970), uint8_t(CHARGER_ADDR_BQ25896)}) {
        Wire.beginTransmission(addr);
        Wire.write(0x09);
        if (Wire.endTransmission(false) != 0 || Wire.requestFrom(addr, uint8_t(1)) != 1) continue;
        const uint8_t v = uint8_t(Wire.read());
        Wire.beginTransmission(addr);
        Wire.write(0x09);
        Wire.write(off ? uint8_t(v | 0x20) : uint8_t(v & ~0x20));
        if (Wire.endTransmission() == 0) return true;
    }
    return false;
}

// Charger REG0B bits 7:5 = VBUS status, 0 = no input (XPowersLib PowersSY6970.tpp:421-425 getBusStatus,
// BUS_STATE_NOINPUT first in its enum). True if USB powers the device, or if the charger cannot be read (then
// cutting the battery is not attempted).
bool bothyOnUsb() {
    const bothy::hal::I2cGuard i2c;
    for (const uint8_t addr : {uint8_t(CHARGER_ADDR_SY6970), uint8_t(CHARGER_ADDR_BQ25896)}) {
        Wire.beginTransmission(addr);
        Wire.write(0x0B);
        if (Wire.endTransmission(false) != 0 || Wire.requestFrom(addr, uint8_t(1)) != 1) continue;
        return ((uint8_t(Wire.read()) >> 5) & 0x07) != 0;
    }
    return true;
}

void runShutdown(uint32_t now) {
    if (!shutdownKind || int32_t(now - shutdownAt) < 0 || !panel.idle(now)) return;
    const bool off = shutdownKind == 2;
    shutdownKind = 0;
    bothy::fw::powerlog::flush();  // D38: the rows still in RAM reach the card before the power goes
    // Both ways the modem is shut down with AT+CPOF first: the next boot cuts its rail (expanderSafeDefaults), and
    // a restart used to do that to a registered modem. The modem task sends AT+CPOF, then cuts the rail itself.
    Serial.println(off ? "[pwr] power off: modem off (AT+CPOF), touch in reset, battery path off"
                       : "[pwr] restarting: modem off (AT+CPOF) first");
    if (bothy::fw::phone::running() && bothy::fw::phone::setPower(false))
        for (uint32_t t0 = millis(); millis() - t0 < 4000 && !bothy::fw::phone::off();) delay(20);
    if (!off) {
        Serial.printf("[pwr] restarting (modem %s)\n", bothy::fw::phone::off() ? "off" : "did not confirm power off");
        Serial.flush();
        esp_restart();
    }
    expander.set(XL9555_TOUCH_RST, false);  // LilyGO: the touch controller is held in reset before the rails go
    delay(20);
    Serial.flush();
    if (!chargerBatfet(true)) Serial.println("[pwr] charger not answering");
    delay(3000);
    // Still here (USB plugged in meanwhile): undo, so unplugging USB later does not cut the power without warning,
    // and restart: the mesh was quiesced for the power off.
    chargerBatfet(false);
    Serial.println("[pwr] still powered: power off cancelled, restarting");
    Serial.flush();
    esp_restart();
}

void loop() {
    const uint32_t now = millis();
    // Voice notes stop when the UI heartbeat is older than 1 s: report which step held the loop close to that.
    static uint32_t t[7];
    auto mark = [](int k) { t[k] = millis(); };
    mark(0);
    runShutdown(now);
    pollBootButton(now);
    pollConsole();
    mark(1);
    bothy::fw::mesh::loop();
    mark(2);
    pollKeyboard();
    pollTouch();
    pumpInput();
    mark(3);
    if (bothy::ui::shell::running()) bothy::ui::shell::tick(now);
    mark(4);
    lv_timer_handler();
    keepMemoAlive();  // a thread redraw can take ~0.5 s; the panel's refresh no longer holds the loop (D33)
    mark(5);
    panel.tick(now);
    mark(6);
    if (::bothyMemoForeground() && t[6] - t[0] > 1500)
        Serial.printf("[memo] UI loop %lu ms: console %lu, mesh %lu, input %lu, shell %lu, lvgl %lu, panel %lu\n",
                      (unsigned long)(t[6] - t[0]), (unsigned long)(t[1] - t[0]), (unsigned long)(t[2] - t[1]),
                      (unsigned long)(t[3] - t[2]), (unsigned long)(t[4] - t[3]), (unsigned long)(t[5] - t[4]),
                      (unsigned long)(t[6] - t[5]));
    delay(5);
}
