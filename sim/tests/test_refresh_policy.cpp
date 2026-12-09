// Host tests for bothy::epd::EpdRefreshPolicy. Plain asserts, no framework: `ctest` or run the binary.
#include <cstdio>
#include <cstdlib>

#include "EpdRefreshPolicy.h"

using namespace bothy::epd;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                    \
        }                                                                    \
    } while (0)

static Rect R(int x1, int y1, int x2, int y2) { return Rect{int16_t(x1), int16_t(y1), int16_t(x2), int16_t(y2)}; }

static void waitsForSettle() {
    EpdRefreshPolicy p;
    p.markDirty(R(10, 10, 20, 20), 1000);
    CHECK(p.poll(1000 + 149, false).kind == RefreshKind::None);
    const auto r = p.poll(1000 + 150, false);
    CHECK(r.kind == RefreshKind::Partial);
    CHECK(r.area.x1 == 10 && r.area.y2 == 20);
    CHECK(p.poll(2000, false).kind == RefreshKind::None);  // nothing left
}

static void typingStreamsWithoutWaitingForTheWord() {
    EpdRefreshPolicy p;
    // "ciao" typed at 150 ms per key, panel busy 705 ms per refresh: the first letter goes out after the short typing
    // settle, the letters typed during that refresh go out together as soon as the panel is free (D33).
    p.typing(1000);
    p.markDirty(R(10, 300, 17, 310), 1010);
    CHECK(p.poll(1010 + 29, false).kind == RefreshKind::None);
    const auto first = p.poll(1010 + 30, false);
    CHECK(first.kind == RefreshKind::Partial);
    CHECK(first.area.x1 == 10 && first.area.x2 == 17);
    uint32_t t = 1150;
    for (int i = 1; i < 4; ++i, t += 150) {
        p.typing(t);
        p.markDirty(R(10 + i * 8, 300, 17 + i * 8, 310), t + 10);
        CHECK(p.poll(t + 40, true).kind == RefreshKind::None);  // panel still busy
    }
    const auto batch = p.poll(1040 + 705, false);
    CHECK(batch.kind == RefreshKind::Partial);
    CHECK(batch.area.x1 == 18 && batch.area.x2 == 41);  // the three letters typed during the first refresh
}

static void typingHoldsTheWearFullRefresh() {
    EpdRefreshPolicy::Config cfg;
    cfg.full_every_n_partials = 2;
    EpdRefreshPolicy p(cfg);
    uint32_t t = 0;
    for (int i = 0; i < 5; ++i) {  // past the wear limit, still typing: partials only
        p.typing(t);
        p.markDirty(R(0, 0, 9, 9), t);
        t += 100;
        CHECK(p.poll(t, false).kind == RefreshKind::Partial);
        t += 700;
    }
    // Typing stopped: the next change gets the full refresh it was owed.
    t += cfg.typing_idle_ms;
    p.markDirty(R(0, 0, 9, 9), t);
    CHECK(p.poll(t + cfg.settle_ms - 1, false).kind == RefreshKind::None);  // the normal settle again
    CHECK(p.poll(t + cfg.settle_ms, false).kind == RefreshKind::Full);
}

static void bigAreaWhileTypingIsPartialThenOwesAFull() {
    EpdRefreshPolicy p;
    p.typing(0);
    p.markDirty(R(0, 0, 239, 15), 0);     // status bar (clock)
    p.markDirty(R(0, 290, 239, 315), 0);  // text field: the box covers the whole screen
    CHECK(p.poll(100, false).kind == RefreshKind::Partial);
    const uint32_t later = 100 + p.config().typing_idle_ms;
    p.markDirty(R(0, 0, 9, 9), later);
    CHECK(p.poll(later + p.config().settle_ms, false).kind == RefreshKind::Full);
}

static void explicitFullWhileTyping() {
    EpdRefreshPolicy p;
    p.typing(0);
    p.requestFull(10);
    CHECK(p.poll(100, false).kind == RefreshKind::Full);
}

static void mergesChangesIntoOneRefresh() {
    EpdRefreshPolicy p;
    p.markDirty(R(0, 0, 9, 9), 0);
    p.markDirty(R(100, 200, 109, 209), 100);
    const auto r = p.poll(400, false);
    CHECK(r.kind == RefreshKind::Partial);
    CHECK(r.area.x1 == 0 && r.area.y1 == 0 && r.area.x2 == 109 && r.area.y2 == 209);
    CHECK(p.partialCount() == 1);
}

static void holdsWhileBusy() {
    EpdRefreshPolicy p;
    p.markDirty(R(0, 0, 9, 9), 0);
    CHECK(p.poll(500, true).kind == RefreshKind::None);
    CHECK(p.poll(600, false).kind == RefreshKind::Partial);
}

static void maxDeferBreaksContinuousChanges() {
    EpdRefreshPolicy p;
    uint32_t t = 0;
    RefreshKind got = RefreshKind::None;
    for (; t <= 2000 && got == RefreshKind::None; t += 50) {  // a change every 50 ms never settles
        p.markDirty(R(0, 0, 9, 9), t);
        got = p.poll(t, false).kind;
    }
    CHECK(got == RefreshKind::Partial);
    CHECK(t - 50 >= 1500);
}

static void bigChangeIsFull() {
    EpdRefreshPolicy p;
    p.markDirty(R(0, 0, 239, 200), 0);  // ~63 % of 240x320
    CHECK(p.poll(1000, false).kind == RefreshKind::Full);
}

static void explicitFull() {
    EpdRefreshPolicy p;
    p.requestFull(0);
    const auto r = p.poll(1000, false);
    CHECK(r.kind == RefreshKind::Full);
    CHECK(r.area.x2 == 239 && r.area.y2 == 319);
}

static void fullAfterManyPartials() {
    EpdRefreshPolicy::Config cfg;
    cfg.full_every_n_partials = 3;
    EpdRefreshPolicy p(cfg);
    uint32_t t = 0;
    for (int i = 0; i < 3; ++i) {
        p.markDirty(R(0, 0, 9, 9), t);
        t += 1000;
        CHECK(p.poll(t, false).kind == RefreshKind::Partial);
    }
    p.markDirty(R(0, 0, 9, 9), t);
    CHECK(p.poll(t + 1000, false).kind == RefreshKind::Full);
}

int main() {
    waitsForSettle();
    typingStreamsWithoutWaitingForTheWord();
    typingHoldsTheWearFullRefresh();
    bigAreaWhileTypingIsPartialThenOwesAFull();
    explicitFullWhileTyping();
    mergesChangesIntoOneRefresh();
    holdsWhileBusy();
    maxDeferBreaksContinuousChanges();
    bigChangeIsFull();
    explicitFull();
    fullAfterManyPartials();
    std::puts("test_refresh_policy: all passed");
    return 0;
}
