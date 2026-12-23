// Taps count only for the page the panel shows (src/ui/TouchGate.h, review 2026-12-24).
#include <cstdio>
#include <cstdlib>

#include "ui/TouchGate.h"

using bothy::ui::TouchGate;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

int main() {
    TouchGate g;
    CHECK(g.open() && g.filter(true) && !g.filter(false));

    // New page: LVGL draws it, the policy waits for quiet, the panel refreshes. Nothing before the end counts.
    g.changed(1000);
    g.update(false, false, false, 1005);
    CHECK(!g.filter(true) && !g.filter(false));
    g.update(true, true, false, 1010);
    CHECK(!g.filter(true) && !g.filter(false));
    g.update(true, false, true, 1200);
    CHECK(!g.filter(true));             // pressed on the old picture...
    g.update(true, false, false, 1950);
    CHECK(g.open() && !g.filter(true));  // ...and held until the new one shows: still not a tap on it
    CHECK(!g.filter(false));
    CHECK(g.filter(true) && !g.filter(false));

    // The panel is busy with the page before: the change is still pending, so its end does not open the gate.
    g.changed(3000);
    g.update(true, true, true, 3010);
    g.update(true, true, false, 3300);
    CHECK(!g.open());
    g.update(true, false, true, 3310);
    CHECK(!g.open());
    g.update(true, false, false, 4100);
    CHECK(g.open());

    // The press that caused the change ends with it: held longer it presses nothing on the new page.
    CHECK(g.filter(true));
    g.changed(5000);
    CHECK(!g.filter(true) && !g.filter(false));

    // Never blocked for good, also across the wrap of millis().
    g.changed(0xFFFFFF00u);
    g.update(false, true, true, 0xFFFFFF10u);
    CHECK(!g.open());
    g.update(false, true, true, 0xFFFFFF00u + TouchGate::kMaxWaitMs);
    CHECK(g.open());
    std::puts("touch gate: ok");
}
