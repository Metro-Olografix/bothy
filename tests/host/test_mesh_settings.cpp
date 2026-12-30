#include "check.h"
#include "app/MeshSettings.h"

using namespace bothy;

struct Client {
    UserConfig saved, submitted;
    bool pending = false, accept = false;
    int attempts = 0;
    bool settingsPending() const { return pending; }
    const UserConfig& committed() const { return saved; }
    bool applySettings(UserConfig& candidate, void (*)()) {
        ++attempts;
        submitted = candidate;
        return accept;
    }
};

TEST(refused_edit_cannot_leak_into_a_later_save) {
    Client c;
    model::Model m;
    fw::readMeshSettings(m, c.saved.settings());
    const auto original = m.settings.lora;
    const auto summary = m.mesh.lora_summary;
    m.settings.lora = net::kLoraProfiles[0].radio;
    CHECK(original != m.settings.lora);
    m.settings.display_name = "New name";
    --m.settings.lora_tx_power_dbm;
    auto save = [&] { return fw::submitMeshSettings(c, m.settings, [] {}); };
    c.pending = true;
    CHECK(!save());
    c.pending = false;
    c.saved.copyable = false;
    CHECK(!save());
    CHECK_EQ(c.attempts, 0);
    c.saved.copyable = true;
    CHECK(!save());  // mailbox refusal
    CHECK_EQ(c.attempts, 1);
    CHECK_EQ(c.submitted.settings().loraFrequency, m.settings.lora.hz);
    fw::readMeshSettings(m, c.committed().settings());
    CHECK(m.settings.lora == original);
    CHECK_EQ(m.mesh.lora_summary, summary);
    CHECK_EQ(m.settings.display_name, std::string("Bothy"));
    CHECK_EQ(m.settings.lora_tx_power_dbm, c.saved.settings().loraTxPower);
    CHECK(save());
    CHECK_EQ(c.attempts, 1);
    c.accept = true;
    m.settings.announce_min = 60;
    CHECK(save());
    CHECK_EQ(c.attempts, 2);
    CHECK_EQ(c.submitted.settings().loraFrequency, original.hz);
    CHECK_EQ(c.submitted.settings().announceInterval, 60);
    CHECK_EQ(c.committed().settings().announceInterval, 30);
}

int main() { return bothy_test::runAll(); }
