// Host tests for bothy::epd::EpdRefreshPolicy. Plain asserts, no framework: `ctest` or run the binary.
#include <cstdio>
#include <cstdlib>

#include "EpdRefreshPolicy.h"
#include "../../src/ui/PointerQueue.h"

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
    CHECK(p.poll(1000 + p.config().settle_ms - 1, false).kind == RefreshKind::None);
    const auto r = p.poll(1000 + p.config().settle_ms, false);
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
    const auto first = p.poll(1010, false);
    CHECK(first.kind == RefreshKind::Partial);
    CHECK(first.area.x1 == 10 && first.area.x2 == 17);
    uint32_t t = 1150;
    for (int i = 1; i < 4; ++i, t += 150) {
        p.typing(t);
        p.markDirty(R(10 + i * 8, 300, 17 + i * 8, 310), t + 10);
        CHECK(p.poll(t + 40, true).kind == RefreshKind::None);  // panel still busy
    }
    const auto batch = p.poll(1010 + 705, false);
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

static void bigAreaWhileTypingIsPartial() {
    EpdRefreshPolicy p;
    p.typing(0);
    p.markDirty(R(0, 0, 239, 15), 0);     // status bar (clock)
    p.markDirty(R(0, 290, 239, 315), 0);  // text field: the box covers the whole screen
    CHECK(p.poll(100, false).kind == RefreshKind::Partial);
    const uint32_t later = 100 + p.config().typing_idle_ms;
    p.markDirty(R(0, 0, 9, 9), later);
    CHECK(p.poll(later + p.config().settle_ms, false).kind == RefreshKind::Partial);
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
    p.markDirty(R(100, 200, 109, 209), 10);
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
    for (; t <= 2000 && got == RefreshKind::None; t += 10) {  // a change every 10 ms never settles
        p.markDirty(R(0, 0, 9, 9), t);
        got = p.poll(t, false).kind;
    }
    CHECK(got == RefreshKind::Partial);
    CHECK(t - 10 >= p.config().max_defer_ms);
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

static void fastNavigationAndCancellation() {
    EpdRefreshPolicy p;
    p.interaction(500);
    p.markDirty(R(0,0,239,319),500);
    CHECK(p.poll(500,true).kind==RefreshKind::None);
    CHECK(p.poll(500,false).kind==RefreshKind::Partial);
    p.interaction(600);p.markDirty(R(5,5,20,20),600);
    p.reconcile(Rect{});CHECK(!p.pending());
    CHECK(p.poll(1000,false).kind==RefreshKind::None);
    p.requestFull(1010);
    p.reconcile(Rect{});CHECK(p.pending());
    CHECK(p.poll(1010+p.config().settle_ms,false).kind==RefreshKind::Full);
}
static void hardWearLimit() {
    EpdRefreshPolicy::Config c;c.full_every_n_partials=2;c.hard_full_after_partials=4;
    EpdRefreshPolicy p(c);
    for(uint32_t i=0;i<4;++i){
        p.interaction(i*1000);p.markDirty(R(0,0,239,319),i*1000);
        CHECK(p.poll(i*1000,false).kind==RefreshKind::Partial);
    }
    p.interaction(4000);p.markDirty(R(0,0,9,9),4000);
    CHECK(p.poll(4000,false).kind==RefreshKind::Full);
}
static void pointerEdgesAndDrag() {
    bothy::ui::PointerQueue q;bool more;
    q.push(12,34,true);q.push(0,0,false);
    auto a=q.read(more);CHECK(a.down&&a.x==12&&a.y==34&&more);
    a=q.read(more);CHECK(!a.down&&a.x==12&&a.y==34&&!more);
    q.push(20,30,true);q.push(21,31,true);q.push(22,32,true);q.push(0,0,false);
    a=q.read(more);CHECK(a.down&&a.x==20&&more);
    a=q.read(more);CHECK(a.down&&a.x==22&&more);
    a=q.read(more);CHECK(!a.down&&a.x==22&&!more);
    for(size_t i=0;i<80;i++){q.push(10,20,true);q.push(10,20,false);}
    size_t read=0;do {a=q.read(more);++read;CHECK(read<40);}while(more);
    CHECK(!a.down);
}
static void arcadeEventOnly(){
    EpdRefreshPolicy::Config c;c.full_every_n_partials=2;c.hard_full_after_partials=4;
    EpdRefreshPolicy p(c);p.arcade(true);
    for(uint32_t t=0;t<100000;t+=1000){
        p.markDirty(R(0,0,239,319),t);
        CHECK(p.poll(t+30,false).kind==RefreshKind::Partial);
    }
    p.requestFull(101000);CHECK(p.poll(101030,false).kind==RefreshKind::Full);
    for(uint32_t t=102000;t<109000;t+=1000){p.markDirty(R(0,0,9,9),t);CHECK(p.poll(t+30,false).kind==RefreshKind::Partial);}
    p.arcade(false);p.markDirty(R(0,0,9,9),110000);CHECK(p.poll(110030,false).kind==RefreshKind::Full);
}
int main() {
    waitsForSettle();
    typingStreamsWithoutWaitingForTheWord();
    typingHoldsTheWearFullRefresh();
    bigAreaWhileTypingIsPartial();
    explicitFullWhileTyping();
    mergesChangesIntoOneRefresh();
    holdsWhileBusy();
    maxDeferBreaksContinuousChanges();
    bigChangeIsFull();
    explicitFull();
    fullAfterManyPartials();
    fastNavigationAndCancellation();
    hardWearLimit();
    arcadeEventOnly();
    pointerEdgesAndDrag();
    std::puts("test_refresh_policy: all passed");
    return 0;
}
