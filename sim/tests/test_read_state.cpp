// A message counts as read only when it is on screen: the real UI (src/ui) on FakeBackend, without a panel.
// A reader who scrolled up to older messages gets the buzz and the unread count, until they are back at the newest.
#include <cstdio>
#include <string>
#include <vector>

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

uint32_t alice() {
    for (const auto& c : shell::model().conversations)
        if (c.title == "Alice") return c.id;
    return 0;
}
int unread() { return shell::model().conversation(alice())->unread; }
int roomUnread() {
    const auto* r = shell::model().rrc.room("hut");
    return r ? r->unread : -1;
}
void toBottom() {
    for (int i = 0; i < 10; ++i) shell::scrollPage(+1);
}

void thread(FakeBackend& be) {
    CHECK(unread() == 1);  // the seed
    shell::openConversation(alice());
    run(100);
    CHECK(unread() == 0);  // opened at the newest message
    for (int i = 0; i < 8; ++i) be.inject("lxmf", ""), run(50);
    CHECK(unread() == 0);  // on screen when they came
    CHECK(be.alerts() == 0);

    shell::scrollPage(-1);
    run(50);
    be.inject("lxmf", "");
    run(50);
    CHECK(unread() == 1);  // below what is on screen
    CHECK(be.alerts() == 1);

    shell::scrollPage(-1);  // still at older messages
    run(50);
    CHECK(unread() == 1);
    toBottom();
    run(50);
    CHECK(unread() == 0);  // seen now
    be.inject("lxmf", "");
    run(50);
    CHECK(unread() == 0);
    CHECK(be.alerts() == 1);

    // Back from the lock screen the page is rebuilt where the reader was: that shows nothing new.
    shell::scrollPage(-1);
    run(50);
    be.inject("lxmf", "");
    run(50);
    shell::lock();
    run(50);
    shell::key('1'), run(20);
    for (char c : std::string("234")) lv_textarea_add_char(lv_group_get_focused(lv_group_get_default()), uint32_t(c));
    shell::key(LV_KEY_ENTER);
    run(100);
    CHECK(shell::appVisible());
    CHECK(unread() == 1);

    // Leaving without having seen it keeps the badge; opening the thread again shows it.
    shell::touchKey(shell::TouchKey::Center);
    run(100);
    CHECK(!shell::appVisible());
    CHECK(unread() == 1);
    CHECK(be.alerts() == 2);
    shell::openConversation(alice());
    run(100);
    CHECK(unread() == 0);
}

void room(FakeBackend& be) {
    be.inject("rrc_connect", "");
    run(4000);
    shell::openApp("rrc");
    run(100);
    shell::backend().rrcJoin("hut", true);
    run(1000);
    // Tap the room's row.
    std::vector<lv_obj_t*> todo{lv_scr_act()};
    lv_obj_t* row = nullptr;
    while (!todo.empty() && !row) {
        lv_obj_t* o = todo.back();
        todo.pop_back();
        if (lv_obj_check_type(o, &lv_label_class) && std::string(lv_label_get_text(o)) == "#hut") {
            for (row = o; row && !lv_obj_has_flag(row, LV_OBJ_FLAG_CLICKABLE);) row = lv_obj_get_parent(row);
        }
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i) todo.push_back(lv_obj_get_child(o, int32_t(i)));
    }
    CHECK(row != nullptr);
    if (!row) return;
    lv_event_send(row, LV_EVENT_CLICKED, nullptr);
    run(100);
    CHECK(shell::model().rrc.open_room == "hut");

    const uint32_t before = be.alerts();
    for (int i = 0; i < 10; ++i) be.inject("rrc", ""), run(50);
    CHECK(roomUnread() == 0);
    CHECK(be.alerts() == before);

    shell::scrollPage(-1);
    run(50);
    be.inject("rrc", "");
    run(50);
    CHECK(roomUnread() == 1);
    CHECK(be.alerts() == before + 1);
    toBottom();
    run(50);
    CHECK(roomUnread() == 0);

    shell::scrollPage(-1);
    run(50);
    be.inject("rrc", "");
    run(50);
    shell::touchKey(shell::TouchKey::Center);
    run(100);
    CHECK(shell::model().rrc.open_room.empty());
    CHECK(roomUnread() == 1);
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
    thread(be);
    room(be);
    shell::stop();
    std::printf(failures ? "%d FAILED\n" : "read state: ok\n", failures);
    return failures ? 1 : 0;
}
