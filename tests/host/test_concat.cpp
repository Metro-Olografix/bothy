// Concatenated SMS reassembly: ordering, duplicates, timeouts, bounded slots.
#include <string>
#include <vector>

#include "ModemConcat.h"
#include "check.h"

using namespace bothy::modem;

namespace {

SmsPdu part(const std::string& from, uint16_t ref, uint8_t total, uint8_t seq, const std::string& text, bool ref16 = false) {
    SmsPdu p;
    p.address = from;
    p.text = text;
    p.concat = SmsConcat{true, ref16, ref, total, seq};
    p.scts.valid = true;
    p.scts.utc = 1000 + seq;
    return p;
}

}  // namespace

TEST(single_message_passes_through) {
    ConcatAssembler a;
    std::vector<AssembledSms> out;
    SmsPdu p;
    p.address = "+39333";
    p.text = "ciao";
    a.add(p, 5, 42, 0, out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].text, std::string("ciao"));
    CHECK_EQ(out[0].sim_indices.size(), 1u);
    CHECK_EQ(out[0].sim_indices[0], 5);
    CHECK_EQ(out[0].dedup_key, 42u);
    CHECK(!out[0].incomplete);
    CHECK_EQ(a.pending(), 0u);
}

TEST(out_of_order_parts_complete) {
    ConcatAssembler a;
    std::vector<AssembledSms> out;
    a.add(part("+39333", 7, 3, 3, "C"), 12, 3, 0, out);
    a.add(part("+39333", 7, 3, 1, "A"), 10, 1, 10, out);
    CHECK(out.empty());
    CHECK(a.holdsIndex(10));
    CHECK(a.holdsIndex(12));
    a.add(part("+39333", 7, 3, 2, "B"), 11, 2, 20, out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].text, std::string("ABC"));
    CHECK_EQ(out[0].parts_present, 3);
    CHECK_EQ(out[0].sim_indices.size(), 3u);
    CHECK_EQ(out[0].scts.utc, 1001);  // the first part's time stamp
    CHECK(!a.holdsIndex(10));
}

TEST(same_ref_different_sender_or_width_kept_apart) {
    ConcatAssembler a;
    std::vector<AssembledSms> out;
    a.add(part("+39333", 7, 2, 1, "A"), 1, 1, 0, out);
    a.add(part("+39444", 7, 2, 2, "x"), 2, 2, 0, out);
    a.add(part("+39333", 7, 2, 2, "y", true), 3, 3, 0, out);  // 16-bit reference 7 is another message
    CHECK(out.empty());
    CHECK_EQ(a.pending(), 3u);
}

TEST(duplicate_part_keeps_first_and_both_indices) {
    ConcatAssembler a;
    std::vector<AssembledSms> out;
    a.add(part("+39333", 9, 2, 1, "first"), 4, 1, 0, out);
    a.add(part("+39333", 9, 2, 1, "dup"), 6, 9, 0, out);  // network re-delivered part 1 at another index
    a.add(part("+39333", 9, 2, 2, "-two"), 5, 2, 0, out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].text, std::string("first-two"));
    CHECK_EQ(out[0].sim_indices.size(), 3u);  // all three SIM copies are deleted after the store
}

TEST(timeout_delivers_incomplete_with_gap_marker) {
    ConcatConfig cfg;
    cfg.timeout_ms = 1000;
    ConcatAssembler a(cfg);
    std::vector<AssembledSms> out;
    a.add(part("+39333", 1, 3, 1, "A"), 1, 1, 0, out);
    a.add(part("+39333", 1, 3, 3, "C"), 3, 3, 500, out);
    uint32_t dl = 0;
    CHECK(a.nextDeadline(dl));
    CHECK_EQ(dl, 1500u);
    a.expire(1499, out);
    CHECK(out.empty());
    a.expire(1500, out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].text, std::string("A[...]C"));
    CHECK(out[0].incomplete);
    CHECK_EQ(out[0].parts_present, 2);
    CHECK_EQ(out[0].parts_total, 3);
}

TEST(timeout_survives_clock_wrap) {
    ConcatConfig cfg;
    cfg.timeout_ms = 1000;
    ConcatAssembler a(cfg);
    std::vector<AssembledSms> out;
    a.add(part("+39333", 1, 2, 1, "A"), 1, 1, 0xFFFFFF00u, out);
    a.expire(0x00000100u, out);  // 512 ms later across the wrap
    CHECK(out.empty());
    a.expire(0x00000300u, out);
    CHECK_EQ(out.size(), 1u);
}

TEST(slots_bounded_evicts_least_recent) {
    ConcatConfig cfg;
    cfg.slots = 2;
    ConcatAssembler a(cfg);
    std::vector<AssembledSms> out;
    a.add(part("+1", 1, 2, 1, "a"), 1, 1, 0, out);
    a.add(part("+2", 2, 2, 1, "b"), 2, 2, 10, out);
    a.add(part("+3", 3, 2, 1, "c"), 3, 3, 20, out);
    CHECK_EQ(out.size(), 1u);
    CHECK_EQ(out[0].sender, std::string("+1"));
    CHECK(out[0].incomplete);
    CHECK_EQ(a.pending(), 2u);
}

TEST(too_many_parts_delivered_one_by_one) {
    ConcatConfig cfg;
    cfg.max_parts = 4;
    ConcatAssembler a(cfg);
    std::vector<AssembledSms> out;
    a.add(part("+1", 1, 200, 17, "x"), 9, 1, 0, out);
    CHECK_EQ(out.size(), 1u);
    CHECK(out[0].incomplete);
    CHECK_EQ(out[0].parts_total, 200);
    CHECK_EQ(a.pending(), 0u);
}

TEST(dedup_key_stable_across_arrival_order) {
    std::vector<AssembledSms> o1, o2;
    ConcatAssembler a, b;
    a.add(part("+1", 5, 2, 1, "A"), 1, 111, 0, o1);
    a.add(part("+1", 5, 2, 2, "B"), 2, 222, 0, o1);
    b.add(part("+1", 5, 2, 2, "B"), 7, 222, 0, o2);
    b.add(part("+1", 5, 2, 1, "A"), 8, 111, 0, o2);
    CHECK_EQ(o1.size(), 1u);
    CHECK_EQ(o2.size(), 1u);
    CHECK_EQ(o1[0].dedup_key, o2[0].dedup_key);
}

int main() { return bothy_test::runAll(); }
