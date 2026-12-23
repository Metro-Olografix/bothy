// Bothy desktop simulator: runs the real UI code (src/ui) on LVGL 8.3.11 with an emulated 240x320 1-bit e-paper
// panel, so screens can be designed before the T-Deck Max hardware is available. See sim/README.md.
#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include <memory>

#include "EpdFlush.h"
#include "EpdPanelSim.h"
#include "FakeBackend.h"
#include "FakeBoot.h"
#include "InputQueue.h"
#include "Shell.h"
#include "Theme.h"
#include "TouchGate.h"
#include "lvgl.h"

#ifndef BOTHY_VERSION
#define BOTHY_VERSION "0.1.0-dev"
#endif

namespace {

constexpr int kW = 240;
constexpr int kH = 320;
constexpr int kBezel = 14;        // px (unscaled) of dark frame around the panel
constexpr int kKeysH = 40;        // extra bezel below the panel for the three capacitive touch keys
constexpr uint32_t kStepMs = 5;

using bothy::ui::shell::TouchKey;

struct TimedEvent {
    uint32_t at;
    std::string name;
    std::string arg;
};

struct Options {
    int scale = 2;
    bool scale_set = false;  // --device defaults to scale 1: the framed window is tall
    bool headless = false;
    uint32_t run_ms = 0;  // 0 = until the window closes
    std::string snap_dir;
    bool instant = false;
    bool no_lock = false;
    bool start_locked = false;  // D13: the device starts unlocked
    bool fresh = false;
    bool cellular = false;  // D24: off, like the firmware
    bool emergency = false;  // D39: the 112 call is off, like the firmware
    std::string device;  // --device: the frame BMP made by sim/make-device-frame.sh (+ its .txt layout)
    std::vector<std::pair<uint32_t, std::string>> shots;  // --shot MS:FILE, whole-window BMPs
    std::string pin = "1234";
    std::vector<std::pair<std::string, std::string>> failures;
    std::vector<TimedEvent> events;  // times are relative to the shell start
};

struct Sim {
    Options opt;
    EpdPanelSim* panel = nullptr;
    std::vector<uint8_t> frame = std::vector<uint8_t>(size_t(kW) * kH, 0);
    uint32_t now = 0;
    bothy::ui::InputQueue input;  // keyboard + touch keys in press order (src/ui/InputQueue.h)
    bothy::ui::TouchGate gate;     // no taps on a page the panel does not show yet (src/ui/TouchGate.h)
    bool mouse_down = false;
    int mouse_x = 0, mouse_y = 0;
    uint32_t release_at = 0;  // scripted tap: when to lift the finger
    bool overlay = false;
    int snap_index = 0;
    std::unique_ptr<FakeBackend> backend;
    uint32_t shell_start = 0;
    size_t next_event = 0;
} g;

void usage() {
    std::printf(
        "Usage: bothy_sim [options]\n"
        "  --scale N            window scale factor (default 2)\n"
        "  --device [BMP]       draw the panel inside the T-Deck Max photo (default sim/build/device.bmp,\n"
        "                       made by sim/make-device-frame.sh); click its touch keys\n"
        "  --shot MS:FILE       save the whole window (frame included) as BMP at MS ms; repeatable;\n"
        "                       works without a display with SDL_VIDEODRIVER=offscreen\n"
        "  --instant            no e-paper refresh delay (layout work)\n"
        "  --fail STAGE[=text]  make a boot stage fail; stages: %s\n"
        "  --headless           no window; virtual time runs as fast as possible\n"
        "  --run-ms N           exit after N ms of simulated time\n"
        "  --snap-dir DIR       save a BMP of the panel after every refresh\n"
        "  --locked             start on the lock screen (the device starts unlocked, D13)\n"
        "  --no-lock            never auto-lock\n"
        "  --cellular           cellular calls and SMS on (frozen in the firmware by D24)\n"
        "  --emergency          the 112 call on while cellular is off (off in the firmware for now, D39)\n"
        "  --pin DIGITS         lock-screen PIN (default 1234)\n"
        "  --fresh              first-boot state: no conversations, contacts or call log\n"
        "  --event MS:NAME[=ARG]  run an event MS ms after the shell starts (repeatable). NAME is one of\n"
        "                       %s,\n"
        "                       tap=X,Y  type=TEXT  key=enter|esc|tab|up|down|left|right|bksp|mic\n"
        "                       touch=left|center|right  lock  open=APP\n"
        "  --demo               a message, an SMS and a call over the first minute\n"
        "Keys: F1/F2/F3 touch keys heart / circle / send (back / face<->apps / main action), F5 reboot,\n"
        "      F6 refresh-area overlay,\n"
        "      F7 full refresh, F8 screenshot, F9 lock, Ctrl+Q quit.\n"
        "      Ctrl+1 SMS in, Ctrl+2 call in, Ctrl+3 LXMF in, Ctrl+4 voice note in, Ctrl+5 remote hang-up,\n"
        "      Ctrl+6 announce heard, Ctrl+7 battery 8%%, Ctrl+8 pull/insert SIM+SD tray, Ctrl+9 public warning.\n"
        "      Up/Down and Tab move the keyboard focus; Esc goes back; typed text goes to the focused field.\n",
        FakeBoot::stageKeys().c_str(), FakeBackend::injectHelp());
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n", name);
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--scale") o.scale = std::max(1, std::atoi(next("--scale"))), o.scale_set = true;
        else if (a == "--shot") {
            const std::string v = next("--shot");
            const auto colon = v.find(':');
            if (colon == std::string::npos) {
                std::fprintf(stderr, "--shot needs MS:FILE\n");
                return false;
            }
            o.shots.push_back({uint32_t(std::strtoul(v.substr(0, colon).c_str(), nullptr, 10)), v.substr(colon + 1)});
        } else if (a == "--device") o.device = (i + 1 < argc && argv[i + 1][0] != '-') ? next("--device") : "sim/build/device.bmp";
        else if (a == "--instant") o.instant = true;
        else if (a == "--headless") o.headless = true;
        else if (a == "--run-ms") o.run_ms = uint32_t(std::strtoul(next("--run-ms"), nullptr, 10));
        else if (a == "--snap-dir") o.snap_dir = next("--snap-dir");
        else if (a == "--no-lock") o.no_lock = true;
        else if (a == "--cellular") o.cellular = true;
        else if (a == "--emergency") o.emergency = true;
        else if (a == "--locked") o.start_locked = true;
        else if (a == "--fresh") o.fresh = true;
        else if (a == "--pin") o.pin = next("--pin");
        else if (a == "--demo") {
            for (const char* e : {"15000:lxmf", "30000:sms", "60000:call"}) {
                const std::string v = e;
                const auto c = v.find(':');
                o.events.push_back({uint32_t(std::stoul(v.substr(0, c))), v.substr(c + 1), ""});
            }
        } else if (a == "--event") {
            const std::string v = next("--event");
            const auto c = v.find(':');
            if (c == std::string::npos) {
                std::fprintf(stderr, "--event needs MS:NAME[=ARG]\n");
                return false;
            }
            const std::string rest = v.substr(c + 1);
            const auto eq = rest.find('=');
            o.events.push_back({uint32_t(std::strtoul(v.substr(0, c).c_str(), nullptr, 10)), rest.substr(0, eq),
                                eq == std::string::npos ? "" : rest.substr(eq + 1)});
        }
        else if (a == "--fail") {
            std::string v = next("--fail");
            const auto eq = v.find('=');
            o.failures.emplace_back(v.substr(0, eq), eq == std::string::npos ? "" : v.substr(eq + 1));
        } else if (a == "--help" || a == "-h") {
            usage();
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            usage();
            return false;
        }
    }
    return true;
}

// ---- LVGL display + input drivers ----

// direct_mode = 1, like the firmware: LVGL redraws only what changed (src/ui/EpdFlush.h).
void flushCb(lv_disp_drv_t* drv, const lv_area_t*, lv_color_t* color_p) {
    if (lv_disp_flush_is_last(drv))
        g.panel->setFrame(g.frame, bothy::ui::copyRedrawnAreas(color_p, g.frame.data(), kW, kH), g.now);
    lv_disp_flush_ready(drv);
}

// Keyboard key: the shell sees it first (back, shortcuts, PIN, send), then LVGL, in press order with the touch keys
// (pumpInput, like the firmware's main.cpp).
void sendKey(uint32_t k) { g.input.key(k); }
void sendTouch(TouchKey k) { g.input.touch(uint8_t(k == TouchKey::Left ? 0 : k == TouchKey::Center ? 1 : 2)); }

void pumpInput() {
    namespace shell = bothy::ui::shell;
    g.input.pump([](uint32_t k) { return shell::running() && shell::key(k); },
                 [](uint8_t id) {
                     if (shell::running())
                         shell::touchKey(id == 0 ? TouchKey::Left : id == 1 ? TouchKey::Center : TouchKey::Right);
                 });
}

void pointerRead(lv_indev_drv_t*, lv_indev_data_t* data) {
    data->point.x = lv_coord_t(std::clamp(g.mouse_x, 0, kW - 1));
    data->point.y = lv_coord_t(std::clamp(g.mouse_y, 0, kH - 1));
    data->state = g.gate.filter(g.mouse_down) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void keypadRead(lv_indev_drv_t*, lv_indev_data_t* data) {
    static uint32_t last = 0;
    static bool release_pending = false;
    if (release_pending) {
        data->key = last;
        data->state = LV_INDEV_STATE_RELEASED;
        release_pending = false;
    } else if (g.input.nextForLvgl(last)) {
        data->key = last;
        data->state = LV_INDEV_STATE_PRESSED;
        release_pending = true;
    } else {
        data->key = last;
        data->state = LV_INDEV_STATE_RELEASED;
    }
    data->continue_reading = release_pending;  // press and release in one read; the next key comes from pumpInput
}

uint32_t sdlKeyToLv(SDL_Keycode k) {
    switch (k) {
        // The T-Deck Max has no arrows or trackball; in the simulator Up/Down move the focus like Shift+Tab/Tab.
        case SDLK_UP: return LV_KEY_PREV;
        case SDLK_DOWN: return LV_KEY_NEXT;
        case SDLK_LEFT: return LV_KEY_LEFT;
        case SDLK_RIGHT: return LV_KEY_RIGHT;
        case SDLK_RETURN: case SDLK_KP_ENTER: return LV_KEY_ENTER;
        case SDLK_ESCAPE: return LV_KEY_ESC;
        case SDLK_BACKSPACE: return LV_KEY_BACKSPACE;
        case SDLK_DELETE: return LV_KEY_DEL;
        case SDLK_TAB: return LV_KEY_NEXT;
        case SDLK_HOME: return LV_KEY_HOME;
        case SDLK_END: return LV_KEY_END;
        default: return 0;
    }
}

// ---- window layout ----

// Where the panel and the three touch keys sit, in unscaled window pixels. Default: a dark bezel with drawn keys.
// --device: LilyGO's product photo of the front, with the positions from sim/make-device-frame.sh.
struct Layout {
    int w = kW + 2 * kBezel;
    int h = kH + 2 * kBezel + kKeysH;
    SDL_Rect panel{kBezel, kBezel, kW, kH};
    SDL_Rect keys[3]{};
    bool photo = false;
};
Layout layout;

void defaultLayout() {
    // Three keys centred under the panel, like the capacitive keys of the T-Deck Max.
    const int w = 44, h = 22, gap = 30;
    const int total = 3 * w + 2 * gap;
    const int x0 = kBezel + (kW - total) / 2;
    const int y0 = kBezel + kH + (kBezel + kKeysH - h) / 2;
    for (int i = 0; i < 3; ++i) layout.keys[i] = SDL_Rect{x0 + i * (w + gap), y0, w, h};
}

// Reads the .txt written next to the BMP by sim/make-device-frame.sh.
bool deviceLayout(const std::string& bmp) {
    const std::string txt = bmp.substr(0, bmp.rfind('.')) + ".txt";
    FILE* f = std::fopen(txt.c_str(), "r");
    if (!f) return false;
    char line[128];
    int got = 0;
    while (std::fgets(line, sizeof line, f)) {
        int a, b, c, d, i;
        if (std::sscanf(line, "size %d %d", &a, &b) == 2) layout.w = a, layout.h = b, got |= 1;
        else if (std::sscanf(line, "screen %d %d %d %d", &a, &b, &c, &d) == 4 && c == kW && d == kH)
            layout.panel = SDL_Rect{a, b, c, d}, got |= 2;
        else if (std::sscanf(line, "key %d %d %d %d %d", &i, &a, &b, &c, &d) == 5 && i >= 0 && i < 3)
            layout.keys[i] = SDL_Rect{a, b, c, d}, got |= 4 << i;
    }
    std::fclose(f);
    layout.photo = true;
    return got == 0x1F;
}

SDL_Rect scaled(const SDL_Rect& r, int s) { return SDL_Rect{r.x * s, r.y * s, r.w * s, r.h * s}; }

// The rendered window (frame + panel) as a BMP; call before SDL_RenderPresent.
void saveWindow(SDL_Renderer* ren, int w, int h, const std::string& file) {
    SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!sf) return;
    if (SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch) == 0 &&
        SDL_SaveBMP(sf, file.c_str()) == 0)
        std::printf("[sim] saved %s\n", file.c_str());
    else
        std::fprintf(stderr, "[sim] window shot failed: %s\n", SDL_GetError());
    SDL_FreeSurface(sf);
}

// ---- touch keys and scripted events ----

SDL_Rect touchKeyRect(int i, int s) { return scaled(layout.keys[i], s); }

void drawTouchKeys(SDL_Renderer* ren, int s) {
    SDL_SetRenderDrawColor(ren, 120, 120, 125, 255);
    for (int i = 0; i < 3; ++i) {
        const SDL_Rect r = touchKeyRect(i, s);
        SDL_RenderDrawRect(ren, &r);
        const int cx = r.x + r.w / 2, cy = r.y + r.h / 2, u = 3 * s;
        auto poly = [&](const int (*pts)[2], int n) {
            for (int k = 0; k + 1 < n; ++k)
                SDL_RenderDrawLine(ren, cx + pts[k][0] * u / 2, cy + pts[k][1] * u / 2, cx + pts[k + 1][0] * u / 2,
                                   cy + pts[k + 1][1] * u / 2);
        };
        if (i == 0) {  // heart (back)
            static const int heart[][2] = {{0, 4}, {-4, 0}, {-4, -2}, {-3, -3}, {-1, -3}, {0, -2},
                                           {1, -3}, {3, -3}, {4, -2}, {4, 0}, {0, 4}};
            poly(heart, 11);
        } else if (i == 1) {  // circle (face / app list)
            const int pts[9][2] = {{2, 0}, {1, 1}, {0, 2}, {-1, 1}, {-2, 0}, {-1, -1}, {0, -2}, {1, -1}, {2, 0}};
            for (int k = 0; k < 8; ++k)
                SDL_RenderDrawLine(ren, cx + pts[k][0] * u, cy + pts[k][1] * u, cx + pts[k + 1][0] * u,
                                   cy + pts[k + 1][1] * u);
        } else {  // send (main action): the tilted arrowhead of the photo
            static const int send[][2] = {{-4, 0}, {4, -4}, {0, 4}, {-1, 1}, {-4, 0}};
            poly(send, 5);
        }
    }
}

uint32_t keyByName(const std::string& n) {
    if (n == "enter") return LV_KEY_ENTER;
    if (n == "esc") return LV_KEY_ESC;
    if (n == "mic") return bothy::ui::shell::kKeyMic;
    if (n == "tab" || n == "down") return LV_KEY_NEXT;
    if (n == "up") return LV_KEY_PREV;
    if (n == "left") return LV_KEY_LEFT;
    if (n == "right") return LV_KEY_RIGHT;
    if (n == "bksp") return LV_KEY_BACKSPACE;
    return n.size() == 1 ? uint32_t(n[0]) : 0;
}

void runEvent(const TimedEvent& e) {
    namespace shell = bothy::ui::shell;
    std::printf("[sim] %u ms: event %s%s%s\n", unsigned(g.now), e.name.c_str(), e.arg.empty() ? "" : "=",
                e.arg.c_str());
    if (e.name == "tap") {
        int x = 0, y = 0;
        if (std::sscanf(e.arg.c_str(), "%d,%d", &x, &y) == 2) {
            g.mouse_x = x;
            g.mouse_y = y;
            g.mouse_down = true;
            g.release_at = g.now + 120;
            shell::activity();
        }
    } else if (e.name == "type") {
        for (char c : e.arg) sendKey(uint32_t(c));
    } else if (e.name == "key") {
        if (uint32_t k = keyByName(e.arg)) sendKey(k);
    } else if (e.name == "touch") {
        sendTouch(e.arg == "left" ? TouchKey::Left : e.arg == "center" ? TouchKey::Center : TouchKey::Right);
    } else if (e.name == "scroll") {  // the device's BOOT button: scroll=down (short press) / scroll=up (hold)
        bothy::ui::shell::scrollPage(e.arg == "up" ? -1 : +1);
    } else if (e.name == "lock") {
        shell::lock();
    } else if (e.name == "open") {
        shell::openApp(e.arg.c_str());
    } else if (!g.backend || !g.backend->inject(e.name, e.arg)) {
        std::fprintf(stderr, "[sim] unknown event '%s'\n", e.name.c_str());
    }
}

void requestFullRefresh() { g.panel->requestFull(g.now); }
void typing() { g.panel->typing(g.now); }
void afterInput(std::function<void()> fn) { g.input.action(std::move(fn)); }
void interruptInput(void (*type)(uint32_t)) { g.input.interrupt(type); }
void screenChanged() { g.gate.changed(g.now); }

// ---- output ----

const char* kindName(bothy::epd::RefreshKind k) {
    return k == bothy::epd::RefreshKind::Full ? "full" : k == bothy::epd::RefreshKind::Partial ? "partial" : "none";
}

void saveBmp(const std::string& path) {
    std::vector<uint32_t> px(size_t(kW) * kH);
    g.panel->render(px.data(), g.now);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(px.data(), kW, kH, 32, kW * 4, SDL_PIXELFORMAT_ARGB8888);
    if (!s || SDL_SaveBMP(s, path.c_str()) != 0) std::fprintf(stderr, "[sim] cannot save %s: %s\n", path.c_str(), SDL_GetError());
    if (s) SDL_FreeSurface(s);
}

void updateTitle(SDL_Window* win) {
    if (!win) return;
    char t[128];
    std::snprintf(t, sizeof t, "Bothy sim  |  e-paper refreshes: %u partial, %u full%s",
                  unsigned(g.panel->policy().partialCount()), unsigned(g.panel->policy().fullCount()),
                  g.opt.instant ? "  |  instant" : "");
    SDL_SetWindowTitle(win, t);
}

}  // namespace

int main(int argc, char** argv) {
    if (!parseArgs(argc, argv, g.opt)) return 2;

    FakeBoot boot;
    for (const auto& [key, detail] : g.opt.failures) {
        if (!boot.injectFailure(key, detail)) {
            std::fprintf(stderr, "unknown stage '%s' (stages: %s)\n", key.c_str(), FakeBoot::stageKeys().c_str());
            return 2;
        }
    }

    if (SDL_Init(g.opt.headless ? 0 : SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    EpdPanelSim::Timing timing;
    if (g.opt.instant) timing = {0, 0};
    EpdPanelSim panel(kW, kH, timing, bothy::epd::EpdRefreshPolicy::Config{});
    g.panel = &panel;

    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    SDL_Texture* photo = nullptr;
    bool want_window_shot = false;
    defaultLayout();
    if (!g.opt.device.empty() && !g.opt.headless && !deviceLayout(g.opt.device)) {
        std::fprintf(stderr, "--device: missing or incomplete layout next to %s; run sim/make-device-frame.sh\n",
                     g.opt.device.c_str());
        return 1;
    }
    if (layout.photo && !g.opt.scale_set) g.opt.scale = 1;
    const int s = g.opt.scale;
    if (!g.opt.headless) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");  // nearest neighbour: keep pixels square
        win = SDL_CreateWindow("Bothy sim", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, layout.w * s,
                               layout.h * s, 0);
        ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC) : nullptr;
        tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, kW, kH) : nullptr;
        if (ren && layout.photo) {
            if (SDL_Surface* bg = SDL_LoadBMP(g.opt.device.c_str())) {
                photo = SDL_CreateTextureFromSurface(ren, bg);
                SDL_FreeSurface(bg);
            }
            if (!photo) std::fprintf(stderr, "--device: cannot load %s: %s\n", g.opt.device.c_str(), SDL_GetError());
        }
        if (!tex) {
            std::fprintf(stderr, "SDL window: %s (try --headless)\n", SDL_GetError());
            return 1;
        }
        SDL_StartTextInput();
    }

    panel.onRefreshDone([&](bothy::epd::RefreshKind kind, const bothy::epd::Rect& r, uint32_t now) {
        std::printf("[epd] %6u ms: %-7s refresh %3dx%-3d at (%d,%d)  [total %u partial, %u full]\n", unsigned(now),
                    kindName(kind), r.x2 - r.x1 + 1, r.y2 - r.y1 + 1, r.x1, r.y1,
                    unsigned(panel.policy().partialCount()), unsigned(panel.policy().fullCount()));
        if (!g.opt.snap_dir.empty()) {
            char name[64];
            std::snprintf(name, sizeof name, "/%03d_%06ums_%s.bmp", g.snap_index++, unsigned(now), kindName(kind));
            saveBmp(g.opt.snap_dir + name);
        }
        updateTitle(win);
    });

    // LVGL
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    static std::vector<lv_color_t> buf(size_t(kW) * kH);
    lv_disp_draw_buf_init(&draw_buf, buf.data(), nullptr, kW * kH);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = kW;
    disp_drv.ver_res = kH;
    disp_drv.flush_cb = flushCb;
    disp_drv.draw_buf = &draw_buf;
    disp_drv.direct_mode = 1;
    lv_disp_t* disp = lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t ptr_drv;
    lv_indev_drv_init(&ptr_drv);
    ptr_drv.type = LV_INDEV_TYPE_POINTER;
    ptr_drv.read_cb = pointerRead;
    lv_indev_drv_register(&ptr_drv);
    static lv_indev_drv_t key_drv;
    lv_indev_drv_init(&key_drv);
    key_drv.type = LV_INDEV_TYPE_KEYPAD;
    key_drv.read_cb = keypadRead;
    lv_indev_t* keypad = lv_indev_drv_register(&key_drv);

    bothy::ui::theme::init(disp);
    std::stable_sort(g.opt.events.begin(), g.opt.events.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.at < b.at; });

    auto startShell = [&] {
        FakeBackend::Config cfg;
        cfg.pin = g.opt.pin;
        cfg.seed = !g.opt.fresh;
        cfg.cellular = g.opt.cellular;
        cfg.emergency_call = g.opt.emergency;
        FakeBackend::Boot b;
        b.storage_ok = boot.stageOk("storage");
        b.lora_ok = boot.stageOk("lora") && boot.stageOk("io");
        b.modem_ok = boot.stageOk("modem") && boot.stageOk("io");
        g.backend = std::make_unique<FakeBackend>(cfg, b);
        bothy::ui::shell::Hooks hooks;
        hooks.request_full_refresh = requestFullRefresh;
        hooks.typing = typing;
        hooks.after_input = afterInput;
        hooks.interrupt_input = interruptInput;
        hooks.screen_changed = screenChanged;
        bothy::ui::shell::Options so;
        so.start_locked = g.opt.start_locked && !g.opt.no_lock;
        so.auto_lock = !g.opt.no_lock;
        so.version = "bothyOS " BOTHY_VERSION;
        bothy::ui::shell::start(*g.backend, keypad, hooks, so);
        g.shell_start = g.now;
        g.next_event = 0;
        if (!g.opt.no_lock) std::printf("[sim] PIN is %s (--pin to change, --locked to start locked, --no-lock: never lock)\n", g.opt.pin.c_str());
    };

    // A fresh panel holds unknown content: the first refresh is always full (same on the device).
    panel.requestFull(g.now);
    boot.start(g.now, "bothyOS " BOTHY_VERSION);

    std::vector<uint32_t> px(size_t(kW) * kH);
    uint32_t last_real = SDL_GetTicks();
    bool quit = false;
    while (!quit) {
        // Advance time: real time with a window, fixed virtual steps when headless.
        uint32_t dt = kStepMs;
        if (!g.opt.headless) {
            const uint32_t real = SDL_GetTicks();
            dt = real - last_real;
            last_real = real;
        }
        g.now += dt;
        lv_tick_inc(dt);

        if (!g.opt.headless) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                switch (e.type) {
                    case SDL_QUIT: quit = true; break;
                    case SDL_MOUSEBUTTONDOWN:
                    case SDL_MOUSEBUTTONUP: {
                        if (e.button.button != SDL_BUTTON_LEFT) break;
                        const int px = e.button.x / s - layout.panel.x, py = e.button.y / s - layout.panel.y;
                        const bool inside = px >= 0 && px < kW && py >= 0 && py < kH;
                        if (e.type == SDL_MOUSEBUTTONDOWN && !inside) {
                            const SDL_Point p{e.button.x, e.button.y};
                            for (int i = 0; i < 3; ++i) {
                                const SDL_Rect r = touchKeyRect(i, s);
                                if (SDL_PointInRect(&p, &r))
                                    sendTouch(i == 0 ? TouchKey::Left : i == 1 ? TouchKey::Center : TouchKey::Right);
                            }
                            break;
                        }
                        g.mouse_down = e.type == SDL_MOUSEBUTTONDOWN && inside;
                        if (g.mouse_down) bothy::ui::shell::activity();
                        g.mouse_x = px;
                        g.mouse_y = py;
                        break;
                    }
                    case SDL_MOUSEMOTION:
                        g.mouse_x = e.motion.x / s - layout.panel.x;
                        g.mouse_y = e.motion.y / s - layout.panel.y;
                        break;
                    case SDL_TEXTINPUT:
                        for (const char* c = e.text.text; *c; ++c) {
                            if (static_cast<unsigned char>(*c) < 0x80) sendKey(uint32_t(*c));
                        }
                        break;
                    case SDL_KEYDOWN: {
                        const SDL_Keycode k = e.key.keysym.sym;
                        const bool ctrl = e.key.keysym.mod & KMOD_CTRL;
                        if (k == SDLK_q && ctrl) quit = true;
                        else if (ctrl && k >= SDLK_1 && k <= SDLK_9) {
                            static const char* const kEv[] = {"sms",  "call",    "lxmf", "memo", "hangup",
                                                              "announce", "battery", "tray", "alert"};
                            runEvent({g.now, kEv[k - SDLK_1], k == SDLK_7 ? "8" : ""});
                        } else if (k == SDLK_F4) sendKey(bothy::ui::shell::kKeyMic);  // keyboard mic key (D21)
                        else if (k == SDLK_F1) sendTouch(TouchKey::Left);
                        else if (k == SDLK_F2) sendTouch(TouchKey::Center);
                        else if (k == SDLK_F3) sendTouch(TouchKey::Right);
                        else if (k == SDLK_F9) bothy::ui::shell::lock();
                        else if (k == SDLK_PAGEDOWN) bothy::ui::shell::scrollPage(+1);  // BOOT button, short
                        else if (k == SDLK_PAGEUP) bothy::ui::shell::scrollPage(-1);    // BOOT button, held
                        else if (k == SDLK_F5) {
                            bothy::ui::shell::stop();
                            g.backend.reset();
                            panel.requestFull(g.now);
                            boot.start(g.now, "bothyOS " BOTHY_VERSION);
                        } else if (k == SDLK_TAB && (e.key.keysym.mod & KMOD_SHIFT)) sendKey(LV_KEY_PREV);
                        else if (k == SDLK_F6) g.overlay = !g.overlay;
                        else if (k == SDLK_F7) panel.requestFull(g.now);
                        else if (k == SDLK_F8) {
                            char name[64];
                            std::snprintf(name, sizeof name, "bothy_sim_%06u.bmp", unsigned(g.now));
                            saveBmp(name);
                            std::printf("[sim] saved %s\n", name);
                            if (layout.photo) want_window_shot = true;  // also the framed window
                        } else if (uint32_t lk = sdlKeyToLv(k)) sendKey(lk);
                        break;
                    }
                    default: break;
                }
            }
        }

        boot.tick(g.now);
        if (boot.takeFinished()) startShell();
        if (bothy::ui::shell::running()) {
            while (g.next_event < g.opt.events.size() &&
                   g.now - g.shell_start >= g.opt.events[g.next_event].at) {
                runEvent(g.opt.events[g.next_event++]);
            }
            pumpInput();
            bothy::ui::shell::tick(g.now);
            if (g.backend && g.backend->takeRestart()) {  // Power > Restart: reboot like F5
                bothy::ui::shell::stop();
                g.backend.reset();
                panel.requestFull(g.now);
                boot.start(g.now, "bothyOS " BOTHY_VERSION);
            }
        }
        if (g.release_at && g.now >= g.release_at) {
            g.mouse_down = false;
            g.release_at = 0;
        }
        lv_timer_handler();
        panel.tick(g.now);
        g.gate.update(lv_disp_get_default()->inv_p == 0, panel.policy().pending(), panel.busy(), g.now);

        if (g.opt.run_ms && g.now >= g.opt.run_ms) quit = true;

        if (!g.opt.headless) {
            panel.render(px.data(), g.now);
            SDL_UpdateTexture(tex, nullptr, px.data(), kW * 4);
            SDL_SetRenderDrawColor(ren, 38, 38, 40, 255);
            SDL_RenderClear(ren);
            if (photo) SDL_RenderCopy(ren, photo, nullptr, nullptr);  // the photo carries its own touch keys
            const SDL_Rect dst = scaled(layout.panel, s);
            SDL_RenderCopy(ren, tex, nullptr, &dst);
            if (!photo) drawTouchKeys(ren, s);
            if (g.overlay && panel.lastKind() != bothy::epd::RefreshKind::None && g.now - panel.lastEndMs() < 1500) {
                const auto& r = panel.lastArea();
                const SDL_Rect box{(layout.panel.x + r.x1) * s, (layout.panel.y + r.y1) * s, (r.x2 - r.x1 + 1) * s,
                                   (r.y2 - r.y1 + 1) * s};
                if (panel.lastKind() == bothy::epd::RefreshKind::Full) SDL_SetRenderDrawColor(ren, 40, 90, 230, 255);
                else SDL_SetRenderDrawColor(ren, 230, 40, 40, 255);
                SDL_RenderDrawRect(ren, &box);
            }
            for (auto it = g.opt.shots.begin(); it != g.opt.shots.end();) {
                if (g.now < it->first) {
                    ++it;
                    continue;
                }
                saveWindow(ren, layout.w * s, layout.h * s, it->second);
                it = g.opt.shots.erase(it);
            }
            if (want_window_shot) {
                want_window_shot = false;
                char name[64];
                std::snprintf(name, sizeof name, "bothy_sim_device_%06u.bmp", unsigned(g.now));
                saveWindow(ren, layout.w * s, layout.h * s, name);
            }
            SDL_RenderPresent(ren);
            SDL_Delay(4);  // in case vsync is unavailable
        }
    }

    std::printf("[sim] %u ms simulated: %u partial + %u full e-paper refreshes\n", unsigned(g.now),
                unsigned(panel.policy().partialCount()), unsigned(panel.policy().fullCount()));
    bothy::ui::shell::stop();
    if (photo) SDL_DestroyTexture(photo);
    if (tex) SDL_DestroyTexture(tex);
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
