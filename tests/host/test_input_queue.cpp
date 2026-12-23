// Key order between the shell and LVGL (src/ui/InputQueue.h): an Enter typed after a burst sends the whole message.
#include <string>

#include "check.h"
#include "ui/InputQueue.h"

using bothy::ui::InputQueue;

namespace {
constexpr uint32_t kEnter = 10;  // LV_KEY_ENTER

// A thread page: printable keys go to LVGL's text box, Enter is the shell's send (Messages::onKey).
struct Thread {
    InputQueue q;
    std::string box, sent;
    std::string touches;

    void pump() {
        q.pump(
            [this](uint32_t k) {
                if (k != kEnter) return false;
                sent = box;
                box.clear();
                return true;
            },
            [this](uint8_t id) {
                touches += char('0' + id);
                if (id == 2) {  // right touch key = send
                    sent = box;
                    box.clear();
                }
            });
    }
    // One LVGL timer run: the keypad driver reads at most one key.
    void lvgl() {
        uint32_t k = 0;
        if (q.nextForLvgl(k)) box += char(k);
    }
    void drain() {
        for (int i = 0; i < 1000 && !q.idle(); ++i) {
            pump();
            lvgl();
        }
        pump();
    }
};
}  // namespace

TEST(enter_after_a_burst_sends_the_whole_text) {
    Thread t;
    for (char c : std::string("ciao come stai")) t.q.key(uint32_t(c));
    t.q.key(kEnter);
    t.drain();
    CHECK(t.sent == "ciao come stai");
    CHECK(t.box.empty());
}

TEST(touch_send_waits_for_the_typed_keys) {
    Thread t;
    for (char c : std::string("ok")) t.q.key(uint32_t(c));
    t.q.touch(2);
    t.pump();
    CHECK(t.sent.empty());  // 'o' is still with LVGL
    t.drain();
    CHECK(t.sent == "ok");
    CHECK(t.touches == "2");
}

TEST(keys_after_enter_start_the_next_message) {
    Thread t;
    for (char c : std::string("a")) t.q.key(uint32_t(c));
    t.q.key(kEnter);
    t.q.key('b');
    t.drain();
    CHECK(t.sent == "a");
    CHECK(t.box == "b");
}

TEST(consumed_keys_do_not_wait_for_lvgl) {
    InputQueue q;
    int shell = 0;
    q.key(kEnter);
    q.key(kEnter);
    q.pump([&](uint32_t) { return ++shell, true; }, [](uint8_t) {});
    CHECK(shell == 2);
    CHECK(q.idle());
}

TEST(burst_is_bounded_and_zero_is_ignored) {
    InputQueue q;
    q.key(0);
    CHECK(q.idle());
    for (size_t i = 0; i < InputQueue::kMaxPending + 10; ++i) q.key('x');
    size_t n = 0;
    for (int i = 0; i < 1000 && !q.idle(); ++i) {
        q.pump([](uint32_t) { return false; }, [](uint8_t) {});
        uint32_t k;
        if (q.nextForLvgl(k)) ++n;
    }
    CHECK(n == InputQueue::kMaxPending);
}

// The Send button on the screen (review 2026-12-24): a tap in the middle of a burst sent half of it.
TEST(on_screen_button_waits_for_the_keys_before_it) {
    InputQueue q;
    std::string box, sent;
    for (char c : std::string("0123456789")) q.key(uint32_t(c));
    q.action([&] {
        sent = box;
        box.clear();
    });
    q.key('x');  // typed after the tap: the next message
    for (int i = 0; i < 200 && !q.idle(); ++i) {
        q.pump([](uint32_t) { return false; }, [](uint8_t) {});
        uint32_t k;
        if (q.nextForLvgl(k)) box += char(k);
    }
    CHECK(sent == "0123456789");
    CHECK(box == "x");
}

TEST(interruption_keeps_the_text_and_drops_the_button) {
    // 62 keys, Send tapped, then the device locks: 14 bytes were sent and the rest was lost (review 2026-12-24).
    InputQueue q;
    std::string typed, box;
    int sent = 0;
    for (int i = 0; i < 62; ++i) typed += char('A' + i % 26);
    for (char c : typed) q.key(uint32_t(c));
    q.action([&] { ++sent; });
    q.touch(2);
    for (int i = 0; i < 14; ++i) {
        q.pump([](uint32_t) { return false; }, [&](uint8_t) { ++sent; });
        uint32_t k;
        if (q.nextForLvgl(k)) box += char(k);
    }
    q.pump([](uint32_t) { return false; }, [&](uint8_t) { ++sent; });  // one is with LVGL
    q.interrupt([&](uint32_t k) { box += char(k); });
    CHECK(q.idle());
    CHECK(box == typed);
    CHECK(sent == 0);
}

TEST(what_follows_a_lock_key_is_for_the_next_page) {
    InputQueue q;
    std::string box, pin;
    bool locked = false;
    q.touch(0);
    for (char c : std::string("1234")) q.key(uint32_t(c));
    auto pump = [&] {
        q.pump([&](uint32_t k) { return locked ? (pin += char(k), true) : false; },
               [&](uint8_t) { q.interrupt([&](uint32_t k) { box += char(k); }); });
    };
    pump();
    uint32_t k;
    CHECK(!q.nextForLvgl(k));
    locked = true;  // the shell's next tick
    pump();
    CHECK(pin == "1234" && box.empty());
}

int main() { return bothy_test::runAll(); }
