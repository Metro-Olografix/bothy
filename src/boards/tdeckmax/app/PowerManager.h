// PowerManager — CPU clock scaling and automatic light sleep (docs/03 plan steps 2-4, D38).
//
// The chip sleeps by itself whenever every task is blocked for long enough (ESP-IDF tickless idle). Nothing here
// decides *when* to sleep: the tasks wait for events (docs/03 "The service task: from polling to waiting"), and
// whoever needs the chip awake says so with hold(). A hold is one ESP-IDF "no light sleep" lock, named after its
// reason, so the console `power` and the power log can tell what kept the chip awake.
//
// What needs the chip awake (D38: no feature is lost to save power):
//   - bytes on a UART are lost in light sleep: the modem while it is awake or has just rung (Modem), the GNSS
//     receiver while it is on (Gnss);
//   - the USB console drops in light sleep (Usb: a host is connected, or USB power is present);
//   - the lights' PWM stops in light sleep (Light);
//   - an e-paper refresh (Panel), a voice note (Audio), the Wi-Fi station (Wifi) and the first minute after boot
//     (Boot) are held awake to stay on the safe side; each can be revisited with a measurement.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bothy::fw::pm {

enum class Hold : uint8_t { Boot, Usb, Modem, Gnss, Panel, Light, Audio, Wifi, Game, Bluetooth, Alert, Utility, Ssh, Count };

// Early in setup(): creates the locks and takes Boot. hold() works from here on.
void init();
// At the end of setup(): which pins keep their level in sleep, the wake sources, clock scaling and light sleep.
void begin();

// Any task, never an interrupt handler. Idempotent; each reason has one owner task.
void hold(Hold why, bool on);
uint16_t holds();                           // bit (1 << Hold) per reason held now
uint16_t holdsSeen();                       // every reason held since the last call (power log, one row)
const char* names(uint16_t mask, char* buf, size_t size);  // "usb+modem", "-" for none

// Light sleep can be switched off for a diagnosis (console `power sleep off|on`); saved in NVS bothy_pwr.
void setLightSleep(bool on, bool save);
bool lightSleep();
uint16_t cpuFloorMhz();                     // lowest CPU clock allowed when idle (240 = no scaling)
void setCpuFloor(uint16_t mhz);             // 40 or 80; bench comparisons only (console `power floor`), not saved
uint32_t sleptMs();                         // time spent in light sleep since boot
uint32_t sleeps();                          // number of light sleeps since boot

// Console `power why`: what can keep the chip from sleeping right now. The wake pins' levels (one at its active
// level rejects every sleep), the time to the next esp_timer alarm (under 8 ms no sleep is tried), and every
// ESP-IDF power lock with its count (esp_pm_dump_locks: the firmware's holds and the drivers' own locks).
void printWhyAwake();
// Console `power tasks`: CPU time of every task over `window_ms` (development builds only: it needs FreeRTOS's
// trace facility). A task that still polls shows up here, and keeps the chip from sleeping.
void printTasks(uint32_t window_ms);
// Console `power trysleep`: one forced light sleep of `ms`, with what ESP-IDF answered (0 = slept, 0x107/0x108 =
// rejected because a wake source is already active / the time is too short) and what woke it. Diagnosis only.
void trySleep(uint32_t ms);

// A pin whose level wakes the chip and raises an interrupt (GPIO wake is level-only: docs/03 "Wake pins"). The
// handler must call maskFromIsr(pin) so the interrupt does not fire again while the level holds; the task calls
// rearm(pin) once it has served the event. If the level is still active the handler runs again at once.
void wakeAttach(uint8_t pin, bool active_high, void (*handler)());
void maskFromIsr(uint8_t pin);
void rearm(uint8_t pin);
void wakeDetach(uint8_t pin);               // no interrupt and no wake from this pin (modem rail off: RI floats)

// Whether a pin keeps its direction, level and pulls in light sleep (true) or is isolated like the unused pins
// (false). An input that nothing drives must be isolated (CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND): the UART pins
// of the modem while its rail is off and of the GNSS receiver while it is off.
void keepInSleep(uint8_t pin, bool keep);

}  // namespace bothy::fw::pm
