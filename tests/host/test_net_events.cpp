// What Tools > Events reports (D45, src/net/NetEvents.h).
#include <vector>

#include "check.h"
#include "net/NetEvents.h"
#include "net/RowLog.h"

using namespace bothy::net;
using K = NetEventKind;
using S = NetSnapshot;

namespace {
struct Rig {
    NetWatch w;
    S s;
    uint32_t now = 0;
    // What a look `ms` later reports.
    std::vector<K> look(uint32_t ms = 1000) {
        std::vector<K> out;
        now += ms;
        w.step(s, now, [&](K k, uint32_t a, uint32_t b) { out.push_back(k), last_a = a, last_b = b; });
        return out;
    }
    uint32_t last_a = 0, last_b = 0;
};
bool is(const std::vector<K>& v, std::vector<K> want) { return v == want; }
}  // namespace

TEST(starts_once_and_is_silent_when_nothing_changes) {
    Rig r;
    CHECK(is(r.look(), {K::Started}));
    r.s.lora = true;
    CHECK(is(r.look(), {K::LoraOn}));
    CHECK(is(r.look(), {}));
}
TEST(hub_lost_or_closed) {
    Rig r;
    r.look();
    r.s.uplink = Uplink::Wifi;
    r.s.link_changes = 1;
    r.look();
    r.s.hub = true;
    CHECK(is(r.look(), {K::HubOn}));
    CHECK_EQ(r.last_a, uint32_t(Uplink::Wifi));
    r.s.hub = false;
    CHECK(is(r.look(60000), {K::HubLost}));  // its link is still there
    CHECK_EQ(r.w.hubDrops(), 1u);
    r.s.hub = true;
    r.look();
    r.s.uplink = Uplink::Lte;  // moved to the other link: not a failure
    r.s.link_changes = 2;
    CHECK(is(r.look(), {}));
    r.s.hub = false;
    CHECK(is(r.look(), {K::HubClosed}));
    CHECK_EQ(r.w.hubDrops(), 1u);
}
TEST(lte_ends) {
    Rig r;
    r.look();
    r.s.lte_wanted = true;
    r.s.lte = S::Lte::Starting;
    CHECK(is(r.look(), {}));
    r.s.lte = S::Lte::Down;
    CHECK(is(r.look(), {K::LteFailed}));
    r.s.lte = S::Lte::Up;
    CHECK(is(r.look(), {K::LteOn}));
    r.s.lte = S::Lte::Down;
    CHECK(is(r.look(), {K::LteLost}));
    r.s.lte = S::Lte::Up;
    r.look();
    r.s.lte_wanted = false;
    r.s.lte = S::Lte::Down;
    CHECK(is(r.look(), {K::LteClosed}));
    // D43: one line for the redial, not a loss too.
    r.s.lte_wanted = true;
    r.s.lte = S::Lte::Up;
    r.look();
    r.s.lte_redials = 1;
    CHECK(is(r.look(), {K::LteRedial}));
    r.s.lte = S::Lte::Down;
    CHECK(is(r.look(), {}));
}
TEST(announces_are_summed_up) {
    Rig r;
    r.look();
    r.s.heard = 3;
    r.s.sent = 1;
    CHECK(is(r.look(), {}));
    CHECK(is(r.look(NetWatch::kAnnouncesMs), {K::Announces}));
    CHECK_EQ(r.last_a, 3u);
    CHECK_EQ(r.last_b, 1u);
    CHECK(is(r.look(NetWatch::kAnnouncesMs), {}));  // none since
}
TEST(modem_messages_and_sync) {
    Rig r;
    r.look();
    r.s.modem = S::Modem::Searching;
    CHECK(is(r.look(), {}));
    r.s.modem = S::Modem::Registered;
    CHECK(is(r.look(), {K::MobileOn}));
    r.s.modem = S::Modem::Searching;
    CHECK(is(r.look(), {K::MobileLost}));
    r.s.failed = 2;
    r.s.sync = S::Sync::Failed;
    CHECK(is(r.look(), {K::SyncFailed, K::SendFailed}));
    CHECK_EQ(r.last_a, 2u);
}
TEST(the_list_keeps_the_newest) {
    NetEventLog log;
    for (uint32_t i = 0; i < 250; ++i) {
        NetEvent e;
        e.kind = i % 2 ? K::HubOn : K::HubLost;
        e.up_s = i;
        log.add(e);
    }
    CHECK_EQ(log.size(), NetEventLog::kCapacity);
    CHECK_EQ(log.newest(0).up_s, 249u);
    CHECK_EQ(log.newest(99).up_s, 150u);
}
TEST(repeats_count_up) {
    NetEventLog log;
    NetEvent e;
    e.kind = K::LteFailed;
    for (uint32_t i = 0; i < 3; ++i) e.up_s = i, log.add(e);
    CHECK_EQ(log.size(), size_t(1));
    CHECK_EQ(log.newest(0).up_s, 2u);
    CHECK_EQ(eventText(log.newest(0)), std::string("LTE could not connect (3 times)"));
}
TEST(words_and_rows) {
    for (size_t k = 0; k < size_t(K::Count); ++k) {
        NetEvent e;
        e.kind = K(k);
        CHECK(!eventText(e).empty());
    }
    NetEvent e;
    e.kind = K::Announces;
    e.a = 4;
    e.b = 1;
    e.up_s = 900;
    CHECK_EQ(eventText(e), std::string("Announces: 4 heard, 1 sent"));
    CHECK_EQ(eventRow(e), std::string("0,900,announces,4,1"));
}

TEST(a_batch_goes_on_from_its_last_complete_row) {
    const std::string rows = "1,a\n22,b\n3,c\n";
    CHECK_EQ(bothy::net::rowsDone(rows, 0), size_t(0));
    CHECK_EQ(bothy::net::rowsDone(rows, 3), size_t(0));
    CHECK_EQ(bothy::net::rowsDone(rows, 4), size_t(4));
    CHECK_EQ(bothy::net::rowsDone(rows, 8), size_t(4));
    CHECK_EQ(bothy::net::rowsDone(rows, 9), size_t(9));
    CHECK_EQ(bothy::net::rowsDone(rows, 99), rows.size());
}

int main() { return bothy_test::runAll(); }
