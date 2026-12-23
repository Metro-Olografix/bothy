// Tools (D45) on the real UI with FakeBackend: the range test goes on behind the lock screen and ends with its page.
#include <cstdio>
#include <string>

#include "FakeBackend.h"
#include "Shell.h"
#include "Theme.h"
#include "lvgl.h"

namespace shell = bothy::ui::shell;

namespace {

int failures = 0;
uint32_t now_ms = 0;

void check(bool ok, const char* what, int line) {
    if (ok) return;
    ++failures;
    std::printf("FAIL line %d: %s\n", line, what);
}
#define CHECK(x) check((x), #x, __LINE__)

void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 5) {
        now_ms += 5;
        lv_tick_inc(5);
        shell::tick(now_ms);
        lv_timer_handler();
    }
}

void flush(lv_disp_drv_t* drv, const lv_area_t*, lv_color_t*) { lv_disp_flush_ready(drv); }
void noKey(lv_indev_drv_t*, lv_indev_data_t* data) { data->state = LV_INDEV_STATE_RELEASED; }

// The label with exactly this text, clicked where its button or row is.
lv_obj_t* find(lv_obj_t* o, const char* text) {
    if (lv_obj_check_type(o, &lv_label_class) && std::string(lv_label_get_text(o)) == text) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i)
        if (lv_obj_t* f = find(lv_obj_get_child(o, int32_t(i)), text)) return f;
    return nullptr;
}
bool tap(const char* text) {
    lv_obj_t* o = find(lv_scr_act(), text);
    while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
    if (!o) return false;
    lv_event_send(o, LV_EVENT_CLICKED, nullptr);
    run(100);
    return true;
}

void range(FakeBackend& be) {
    const auto& r = shell::model().range;
    shell::openApp("tools");
    run(100);
    CHECK(tap("Range test"));
    CHECK(!r.position);  // off unless asked for
    CHECK(tap("Save my position"));
    CHECK(r.position);
    CHECK(tap("Ask"));
    CHECK(tap("Alice"));
    CHECK(r.name == "Alice" && !r.state.running);
    CHECK(tap("Start"));
    CHECK(r.state.running);
    run(70000);
    CHECK(r.state.asked == 2);
    shell::lock();
    run(80000);  // the third question is not answered: 20 s
    CHECK(r.state.running && r.state.asked == 3);
    shell::key('1'), run(20);
    for (char c : std::string("234")) lv_textarea_add_char(lv_group_get_focused(lv_group_get_default()), uint32_t(c));
    shell::key(LV_KEY_ENTER);
    run(100);
    CHECK(shell::appVisible());
    CHECK(r.state.running && r.position);
    run(100);
    shell::back();  // to Status
    run(100);
    CHECK(!r.state.running && !r.position);
    CHECK(shell::model().events.newest(0).kind == bothy::net::NetEventKind::RangeEnd);

    CHECK(tap("Range test"));
    CHECK(tap("Start"));
    CHECK(r.state.running);
    shell::openApp("mesh");
    run(100);
    CHECK(!r.state.running);

    // However it ends, the next test starts without the position.
    shell::openApp("tools");
    run(100);
    CHECK(tap("Range test"));
    CHECK(tap("Save my position"));
    CHECK(tap("Start"));
    CHECK(r.state.running && r.position);
    be.rangePosition(false);  // not while it runs
    CHECK(r.position);
    CHECK(tap("Stop"));
    CHECK(!r.state.running && !r.position);
    CHECK(tap("Start"));
    CHECK(r.state.running && !r.position && !r.state.waiting);  // and does not ask again at once
    CHECK(tap("Stop"));
    CHECK(tap("Save my position"));
    CHECK(tap("Start"));
    shell::model().settings.radio_silence = true;
    run(500);
    CHECK(!r.state.running && !r.position && r.state.end == bothy::net::RangeEnd::Silence);
    shell::model().settings.radio_silence = false;
    CHECK(tap("Save my position"));
    CHECK(tap("Start"));
    run(31 * 60000);
    CHECK(!r.state.running && !r.position && r.state.end != bothy::net::RangeEnd::None);
}

}  // namespace

int main() {
    lv_init();
    static lv_color_t buf[240 * 320];
    static lv_disp_draw_buf_t draw;
    lv_disp_draw_buf_init(&draw, buf, nullptr, 240 * 320);
    static lv_disp_drv_t disp;
    lv_disp_drv_init(&disp);
    disp.hor_res = 240;
    disp.ver_res = 320;
    disp.flush_cb = flush;
    disp.draw_buf = &draw;
    bothy::ui::theme::init(lv_disp_drv_register(&disp));
    static lv_indev_drv_t kd;
    lv_indev_drv_init(&kd);
    kd.type = LV_INDEV_TYPE_KEYPAD;
    kd.read_cb = noKey;
    lv_indev_t* keypad = lv_indev_drv_register(&kd);

    FakeBackend be(FakeBackend::Config{}, FakeBackend::Boot{});
    shell::Options opt;
    opt.start_locked = false;
    opt.auto_lock = false;
    shell::start(be, keypad, shell::Hooks{}, opt);
    run(100);
    range(be);
    shell::stop();
    std::printf(failures ? "%d FAILED\n" : "tools: ok\n", failures);
    return failures ? 1 : 0;
}
