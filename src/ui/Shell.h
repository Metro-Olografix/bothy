// Shell — what runs on the screen after boot: the home face (also the lock screen), PIN pad, app list, status bar,
// and the call screen. LVGL + standard C++ only, shared by the firmware and the simulator.
//
// Call everything from the task that runs lv_timer_handler().
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "Backend.h"
#include "Model.h"
#include "lvgl.h"

namespace bothy::ui::shell {

struct Hooks {
    // Ask the panel driver for a full refresh (clears ghosting). Used before showing the lock screen so the
    // previous content does not stay visible as a ghost (docs/13 §10, e-paper hygiene).
    void (*request_full_refresh)() = nullptr;
    // A key is about to go into a focused text field: the panel refreshes as soon as it is free and holds the wear
    // full refresh until typing stops (EpdRefreshPolicy::typing, D33).
    void (*typing)() = nullptr;
    // Run `fn` once the keys typed so far have reached their text field: InputQueue::action. Without it: at once.
    void (*after_input)(std::function<void()> fn) = nullptr;
    // The page goes away while keys may still wait: InputQueue::interrupt.
    void (*interrupt_input)(void (*type)(uint32_t)) = nullptr;
    // Another page, dialog or layout is on its way to the panel: TouchGate::changed.
    void (*screen_changed)() = nullptr;
};

struct Options {
    bool start_locked = true;
    bool auto_lock = true;
    const char* version = "";  // shown in Settings > About; must outlive the shell
};

void start(Backend& be, lv_indev_t* keypad, const Hooks& hooks, const Options& opt);
void stop();  // delete every screen and app state (simulator reboot)
bool running();
void tick(uint32_t now_ms);

// Input from the host, before LVGL. Returns true if the key was consumed.
bool key(uint32_t key);
// The keyboard's microphone key (not an LVGL key code; a private value): in an LXMF conversation it starts and stops
// a voice note (D21).
constexpr uint32_t kKeyMic = 0xE000;
// The three capacitive keys under the display, heart / circle / send in LilyGO's product photo. Which events the
// touch controller reports for them is not verified yet (docs/09 Q9). Bothy's meaning:
//   heart (left)  = back
//   circle (centre) = face ↔ app list (from an app: the app list)
//   send (right)  = the screen's main action (send, call, answer, unlock)
enum class TouchKey : uint8_t { Left, Center, Right };
void touchKey(TouchKey k);
void activity();  // any touch: resets the auto-lock timer
// Scroll the page on screen by about one screenful: dir > 0 = down (further into the list), dir < 0 = up. Used by
// the BOOT button on the device (touch drags are slow on e-paper) and PageDown/PageUp in the simulator.
void scrollPage(int dir);

// The backend could not finish its writes for a restart or power off (or not in time): brings the UI back, says why
// and offers to do it anyway (Backend::restart / powerOff with force). still_trying: it may yet finish by itself.
void shutdownFailed(bool power_off, const std::string& why, bool still_trying);
// It finished: the last picture before the restart or the power cut.
void shutdownReady(bool power_off);

// ---- for apps
bool appVisible();  // the app is on screen and the device unlocked: somebody can read it
void afterInput(std::function<void()> fn);  // see Hooks::after_input; dropped if the device locks meanwhile
void interruptInput();  // before a page or dialog replaces the one being typed in (Hooks::interrupt_input)
void screenChanged();
model::Model& model();
Backend& backend();
int64_t now();          // wall clock, unix seconds (0 = unknown)
uint32_t uptimeMs();
void defer(std::function<void()> fn);  // run at the start of the next tick, outside LVGL event handling
void openApp(const char* id);
void home();
void back();
void lock();
void openConversation(uint32_t conv);
void openContact(uint32_t contact);
enum class SettingsPage : uint8_t { Interfaces, Wifi, Lte, Hub, Privacy };
void openSettings(SettingsPage page);
void compose(model::Kind kind, const std::string& address, const std::string& title);
void dial(const std::string& number);
void toast(const std::string& title, const std::string& text);
void sync();  // "sync now": asks to enable on-demand data first if it is off
const char* version();
void requestFullRefresh();
void settingsChanged();  // after a change of model().settings: saves them, redraws the status bar and the page
// The power menu (app list > Power): restart or power off. powerOffFailed() brings the UI back after the backend
// could not cut the power (USB connected) and says why.
void powerMenu();
void powerOffFailed(const std::string& why);

}  // namespace bothy::ui::shell
