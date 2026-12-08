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

static void typingRefreshesPerWord() {
    EpdRefreshPolicy p;
    // "ciao" typed at 150 ms per key: no refresh until the space.
    uint32_t t = 1000;
    for (int i = 0; i < 4; ++i, t += 150) {
        p.typing(t, false);
        p.markDirty(R(10 + i * 8, 300, 17 + i * 8, 310), t + 10);
        CHECK(p.poll(t + 140, false).kind == RefreshKind::None);
    }
    p.typing(t, true);  // space
    p.markDirty(R(42, 300, 49, 310), t + 10);
    const auto r = p.poll(t + 10 + 150, false);
    CHECK(r.kind == RefreshKind::Partial);
    CHECK(r.area.x1 == 10 && r.area.x2 == 49);
}

static void typingPauseShowsHalfWord() {
    EpdRefreshPolicy p;
    p.typing(0, false);
    p.markDirty(R(0, 0, 9, 9), 10);
    CHECK(p.poll(1000, false).kind == RefreshKind::None);
    CHECK(p.poll(1200, false).kind == RefreshKind::Partial);  // typing_pause_ms
}

static void typingHoldIsCapped() {
    EpdRefreshPolicy p;
    uint32_t t = 0;
    bool refreshed = false;
    for (; t < 10000 && !refreshed; t += 200) {  // one endless word
        p.typing(t, false);
        p.markDirty(R(0, 0, 9, 9), t);
        refreshed = p.poll(t + 100, false).kind != RefreshKind::None;
    }
    CHECK(refreshed);
    CHECK(t >= 8000 && t <= 8400);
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
    typingRefreshesPerWord();
    typingPauseShowsHalfWord();
    typingHoldIsCapped();
    mergesChangesIntoOneRefresh();
    holdsWhileBusy();
    maxDeferBreaksContinuousChanges();
    bigChangeIsFull();
    explicitFull();
    fullAfterManyPartials();
    std::puts("test_refresh_policy: all passed");
    return 0;
}
