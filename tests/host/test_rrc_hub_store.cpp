// RRC hubs heard from announces across a reboot (src/core/protocol/RrcHubStore.h, 2026-12-10).
#include <cstring>
#include <vector>

#include "check.h"
#include "protocol/RrcHubStore.h"

using handheld::rrc::HubStore;
using handheld::rrc::StoredHub;

namespace {
StoredHub hub(uint8_t tag, const char* name) {
    StoredHub h;
    h.address[0] = tag; h.address[15] = uint8_t(tag + 1);
    h.publicKey[0] = uint8_t(tag ^ 0x5a); h.publicKey[63] = tag;
    std::strncpy(h.name, name, sizeof h.name - 1);
    return h;
}
}  // namespace

TEST(hubs_come_back_with_address_key_and_name) {
    const StoredHub before[2] = {hub(7, "Base camp"), hub(9, "A name that fills the thirty-two!")};
    std::vector<uint8_t> blob(HubStore::blobMax(16));
    const size_t n = HubStore::encode(before, 2, blob.data(), blob.size());
    CHECK_EQ(n, HubStore::blobMax(2));

    StoredHub after[16];
    CHECK_EQ(HubStore::decode(blob.data(), n, after, 16), 2);
    for (int i = 0; i < 2; ++i) {
        CHECK(!std::memcmp(after[i].address, before[i].address, 16));
        CHECK(!std::memcmp(after[i].publicKey, before[i].publicKey, 64));
        CHECK(!std::strncmp(after[i].name, before[i].name, 32));
        CHECK_EQ(after[i].name[32], 0);
    }
}

TEST(an_empty_list_is_a_valid_blob) {
    uint8_t blob[16];
    const size_t n = HubStore::encode(nullptr, 0, blob, sizeof blob);
    CHECK_EQ(n, size_t(9));
    StoredHub after[1];
    CHECK_EQ(HubStore::decode(blob, n, after, 1), 0);
}

TEST(a_damaged_or_foreign_blob_is_refused) {
    const StoredHub before[1] = {hub(3, "hub")};
    std::vector<uint8_t> blob(HubStore::blobMax(1));
    const size_t n = HubStore::encode(before, 1, blob.data(), blob.size());
    StoredHub after[4];
    auto bad = blob;
    bad[20] ^= 1;  // one flipped bit
    CHECK_EQ(HubStore::decode(bad.data(), n, after, 4), -1);
    CHECK_EQ(HubStore::decode(blob.data(), n - 1, after, 4), -1);  // truncated
    bad = blob;
    bad[0] = 'X';
    CHECK_EQ(HubStore::decode(bad.data(), n, after, 4), -1);
    CHECK_EQ(HubStore::decode(blob.data(), n, after, 0), -1);  // more hubs than the table holds
    CHECK_EQ(HubStore::encode(before, 1, blob.data(), 8), size_t(0));  // no room
}

int main() { return bothy_test::runAll(); }
