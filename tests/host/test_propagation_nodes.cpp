// Propagation candidates across a reboot (src/core/protocol/PropagationNodes.h, 2026-12-09).
#include "check.h"
#include "protocol/PropagationNodes.h"

using handheld::propagation::Nodes;

namespace {
constexpr uint64_t Minute = 60000;

void learnOn(Nodes& nodes, uint8_t tag, uint8_t interface, uint64_t now, int64_t timebase = 100) {
    uint8_t address[16]{}, key[64]{};
    address[0] = tag; key[0] = tag;
    rs_handheld_propagation_node_t meta{};
    meta.timebase = timebase; meta.transfer_limit_kb = 256; meta.enabled = 1;
    meta.stamp_cost_fp = 8 * 256; std::memcpy(meta.name, "relay", 5);
    rs_handheld_route_t route{};
    route.kind = RS_HANDHELD_ROUTE_DIRECT; route.interface_id = interface; route.hops = 2;
    nodes.learn(address, key, meta, route, 1, now);
}

void loseRoute(Nodes& nodes, uint8_t tag, uint64_t now) {
    uint8_t address[16]{}; address[0] = tag;
    nodes.routeChanged(address, rs_handheld_route_t{}, 0, now);
}

std::vector<uint8_t> saved(const Nodes& nodes) {
    std::vector<uint8_t> blob(Nodes::BlobMax);
    blob.resize(nodes.encode(blob.data(), blob.size()));
    return blob;
}
}  // namespace

TEST(stored_node_comes_back_without_a_route) {
    Nodes before; learnOn(before, 7, 1, Minute);
    CHECK(Nodes::usable(*before.at(Nodes::PerFamily), Minute));
    const auto blob = saved(before);
    CHECK(!blob.empty());

    Nodes after;
    CHECK(after.decode(blob.data(), blob.size()));
    const auto* node = after.at(Nodes::PerFamily);  // same family bucket (not LoRa)
    CHECK(node != nullptr);
    CHECK_EQ(node->address[0], 7);
    CHECK_EQ(node->publicKey[0], 7);
    CHECK_EQ(std::string(node->name), std::string("relay"));
    CHECK_EQ(node->transferBytes, uint64_t(256000));
    CHECK(!node->routed);
    CHECK(!Nodes::usable(*node, Minute));
    CHECK(saved(after) == blob);  // the restored set writes back the same bytes
}

TEST(restored_node_is_usable_again_after_a_fresh_announce) {
    Nodes before; learnOn(before, 7, 1, Minute, 500);
    const auto blob = saved(before);
    Nodes after;
    handheld::propagation::Settings settings; settings.enabled = true;
    after.configure(settings);
    CHECK(after.decode(blob.data(), blob.size()));
    CHECK(after.select(Minute) == nullptr);  // stored, but no route yet
    // The path response arrives over LoRa, with a timebase older than the stored one:
    // the timebase is not stored, so it is accepted as on any fresh boot.
    learnOn(after, 7, 0, 2 * Minute, 400);
    const auto* chosen = after.select(2 * Minute);
    CHECK(chosen != nullptr);
    CHECK_EQ(chosen->address[0], 7);
    CHECK_EQ(chosen->interface, 0);
}

TEST(auto_selection_probes_only_unrouted_candidates_round_robin) {
    Nodes nodes;
    learnOn(nodes, 1, 0, Minute); learnOn(nodes, 2, 1, Minute); learnOn(nodes, 3, 1, Minute);
    uint8_t cursor = 0;
    CHECK(nodes.nextUnrouted(Minute, cursor) == nullptr);  // all routed
    loseRoute(nodes, 2, Minute); loseRoute(nodes, 3, Minute);
    const auto* first = nodes.nextUnrouted(Minute, cursor);
    const auto* second = nodes.nextUnrouted(Minute, cursor);
    const auto* third = nodes.nextUnrouted(Minute, cursor);
    CHECK(first && second && third);
    CHECK(first->address[0] != second->address[0]);
    CHECK_EQ(third->address[0], first->address[0]);
    CHECK(first->address[0] != 1);
    CHECK(second->address[0] != 1);
}

TEST(backoff_holds_the_probe) {
    Nodes nodes; learnOn(nodes, 4, 1, Minute);
    loseRoute(nodes, 4, Minute);
    uint8_t address[16]{}; address[0] = 4;
    nodes.outcome(address, false, Minute);
    uint8_t cursor = 0;
    CHECK(nodes.nextUnrouted(Minute + 1000, cursor) == nullptr);
    CHECK(nodes.nextUnrouted(3 * Minute, cursor) != nullptr);
}

TEST(revision_moves_on_new_facts_not_on_repeated_announces) {
    Nodes nodes; learnOn(nodes, 5, 1, Minute);
    const auto r1 = nodes.revision();
    learnOn(nodes, 5, 1, 2 * Minute, 200);  // same facts, newer announce
    CHECK_EQ(nodes.revision(), r1);
    learnOn(nodes, 5, 0, 3 * Minute, 300);  // moved to LoRa
    CHECK(nodes.revision() != r1);
}

TEST(damaged_blob_is_refused) {
    Nodes before; learnOn(before, 9, 0, Minute);
    auto blob = saved(before);
    blob[20] ^= 1;
    Nodes after;
    CHECK(!after.decode(blob.data(), blob.size()));
    CHECK(after.at(0) == nullptr);
    blob[20] ^= 1;
    blob.pop_back();
    CHECK(!after.decode(blob.data(), blob.size()));
}

TEST(a_search_lasts_long_enough_to_ask_every_candidate) {
    Nodes nodes;
    CHECK_EQ(nodes.probeWindowMs(Minute), Nodes::ProbeWindowMinMs);
    for (uint8_t i = 0; i < Nodes::Capacity; ++i) {
        learnOn(nodes, uint8_t(i + 1), i < Nodes::PerFamily ? 0 : 1, Minute);
        loseRoute(nodes, uint8_t(i + 1), Minute);
    }
    // As the inbox and the upload do: one request, then ProbeIntervalMs.
    uint8_t cursor = 3; bool asked[Nodes::Capacity + 1] = {}; int distinct = 0; uint64_t last = 0;
    for (uint64_t t = 0; t < nodes.probeWindowMs(Minute); t += Nodes::ProbeIntervalMs) {
        const auto* node = nodes.nextUnrouted(Minute + t, cursor);
        CHECK(node != nullptr);
        if (node && !asked[node->address[0]]) { asked[node->address[0]] = true; ++distinct; last = t; }
    }
    CHECK_EQ(distinct, int(Nodes::Capacity));
    CHECK(nodes.probeWindowMs(Minute) - last >= Nodes::ProbeAnswerMs);  // the last one can still answer
}

TEST(a_manual_choice_is_the_only_selectable_node) {
    Nodes nodes;
    CHECK(!nodes.selectable(Minute));
    learnOn(nodes, 1, 0, Minute); learnOn(nodes, 2, 0, Minute);
    auto settings = nodes.settings();
    settings.enabled = true; settings.selection = handheld::propagation::Selection::Auto;
    nodes.configure(settings);
    CHECK(nodes.selectable(Minute));
    settings.selection = handheld::propagation::Selection::Manual; settings.hasManual = true;
    std::memcpy(settings.manual, nodes.at(0)->address, 16);
    nodes.configure(settings);
    CHECK(nodes.selectable(Minute));
    loseRoute(nodes, nodes.at(0)->address[0], Minute);  // the other one is still reachable
    CHECK(!nodes.selectable(Minute));
}

TEST(manual_node_is_probed_only_when_an_answer_can_help) {
    Nodes nodes;
    learnOn(nodes, 1, 0, Minute); learnOn(nodes, 2, 0, Minute);
    auto settings = nodes.settings();
    settings.enabled = true; settings.selection = handheld::propagation::Selection::Auto;
    nodes.configure(settings);
    CHECK(nodes.manualToProbe(Minute) == nullptr);
    settings.selection = handheld::propagation::Selection::Manual; settings.hasManual = true;
    settings.manual[0] = 9;  // never heard, while others are reachable
    nodes.configure(settings);
    const uint8_t* unknown = nodes.manualToProbe(Minute);
    CHECK(unknown && unknown[0] == 9);
    settings.manual[0] = 1;
    nodes.configure(settings);
    CHECK(nodes.manualToProbe(Minute) == nullptr);  // usable already
    loseRoute(nodes, 1, Minute);
    CHECK(nodes.manualToProbe(Minute) != nullptr);
    nodes.outcome(settings.manual, false, Minute);  // backing off
    CHECK(nodes.manualToProbe(Minute) == nullptr);
    learnOn(nodes, 1, 0, 3 * Minute);  // the answer makes it usable
    CHECK(nodes.selectable(3 * Minute));
}

int main() { return bothy_test::runAll(); }
