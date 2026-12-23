// Messages between Send and their stored record (src/boards/tdeckmax/app/Unsent.h, review 2026-12-24).
#include <string>

#include "app/Unsent.h"
#include "check.h"

using namespace bothy;
using fw::UnsentList;
using Msgs = std::vector<model::Message>;

namespace {
model::Message make(uint32_t id, const char* text) {
    model::Message m;
    m.id = id;
    m.outgoing = true;
    m.text = text;
    m.state = model::Delivery::Queued;
    return m;
}
model::Message record(uint32_t counter, const char* text) { return make(counter * 2, text); }
constexpr uint32_t A = UnsentList::kLocal | 1, B = UnsentList::kLocal | 2;
}  // namespace

TEST(identical_messages_are_resolved_one_by_one) {
    UnsentList u;
    const Msgs before = {record(5, "old")};
    u.add(1, make(A, "ok"), before);
    u.add(1, make(B, "ok"), before);

    // The first record is there before any completion: one is shown as the record, both stay unresolved.
    Msgs v = {record(5, "old"), record(6, "ok")};
    u.merge(1, v, true);
    CHECK(v.size() == 3 && u.size() == 2);

    u.accepted(A, 6);
    v = {record(5, "old"), record(6, "ok")};
    u.merge(1, v, true);
    CHECK(u.size() == 1 && v.size() == 3 && v.back().id == B);

    uint32_t conv = 0;
    const auto* f = u.refused(B, &conv);
    CHECK(f && conv == 1 && f->text == "ok" && f->unsent && f->retryable);
    v = {record(5, "old"), record(6, "ok")};
    u.merge(1, v, true);
    CHECK(v.size() == 3 && v.back().id == B && v.back().state == model::Delivery::Failed);
    CHECK(u.drop(B) && u.size() == 0);
}

TEST(completions_in_the_other_order) {
    UnsentList u;
    u.add(1, make(A, "ok"), {});
    u.add(1, make(B, "ok"), {});
    uint32_t conv = 0;
    u.refused(A, &conv);
    u.accepted(B, 1);
    Msgs v = {record(1, "ok")};
    u.merge(1, v, true);
    CHECK(u.size() == 1 && v.size() == 2 && v.back().id == A && v.back().unsent);
    CHECK(!u.drop(B));
}

TEST(an_accepted_one_waits_for_its_own_record) {
    UnsentList u;
    u.add(1, make(A, "long, stored differently"), {});
    u.accepted(A, 9);
    Msgs v = {record(8, "x")};
    u.merge(1, v, true);
    CHECK(u.size() == 1 && v.size() == 2);
    v = {record(8, "x"), record(9, "long, st...")};
    u.merge(1, v, true);
    CHECK(u.size() == 0 && v.size() == 2);
}

TEST(older_pages_and_other_threads) {
    UnsentList u;
    u.add(1, make(A, "ok"), {});
    Msgs v = {record(1, "x")};
    u.merge(1, v, false);  // reading older messages
    CHECK(v.size() == 1 && u.size() == 1);
    u.merge(2, v, true);
    CHECK(v.size() == 1 && u.size() == 1);
    u.forgetStored(2);
    CHECK(u.size() == 1);  // not answered yet: stays
    u.accepted(A, 2);
    u.forgetStored(2);
    CHECK(u.size() == 0);
}

int main() { return bothy_test::runAll(); }
