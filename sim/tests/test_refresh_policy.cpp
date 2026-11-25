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
    mergesChangesIntoOneRefresh();
    holdsWhileBusy();
    maxDeferBreaksContinuousChanges();
    bigChangeIsFull();
    explicitFull();
    fullAfterManyPartials();
    std::puts("test_refresh_policy: all passed");
    return 0;
}
