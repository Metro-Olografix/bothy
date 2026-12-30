#pragma once

#include <utility>
#include "Model.h"
#include "config/AnnounceInterval.h"
#include "config/UserConfig.h"

namespace bothy::fw {

inline void readMeshSettings(model::Model& m, const UserSettings& u) {
    m.settings.display_name = u.displayName.length() ? u.displayName.c_str() : "Bothy";
    m.settings.lora_tx_power_dbm = u.loraTxPower;
    m.settings.announce_min = u.announceInterval;
    m.settings.propagation = u.propagation.enabled;
    m.settings.lora = {u.loraFrequency, u.loraBW, u.loraSF, u.loraCR};
    m.mesh.lora_summary = net::loraSummary(m.settings.lora);
}

// The UI also saves unrelated settings here. Only submit a changed mesh
// configuration, and keep the last confirmed snapshot intact on every refusal.
template<class Client, class Completion>
bool submitMeshSettings(Client& c, const model::Settings& s, Completion completion) {
    const auto& saved = c.committed().settings();
    const uint16_t announce = handheld::announce::normalizeMinutes(s.announce_min);
    const bool changed = s.lora != net::LoraParams{saved.loraFrequency, saved.loraBW, saved.loraSF, saved.loraCR} ||
                         s.display_name != (saved.displayName.length() ? saved.displayName.c_str() : "Bothy") ||
                         saved.loraTxPower != s.lora_tx_power_dbm || saved.announceInterval != announce ||
                         saved.propagation.enabled != s.propagation;
    if (!changed) return true;
    UserConfig draft;
    if (c.settingsPending() || !draft.tryAssign(c.committed()) ||
        !UserConfig::trySetString(draft.settings().displayName, s.display_name.data(), s.display_name.size())) return false;
    auto& u = draft.settings();
    u.loraTxPower = s.lora_tx_power_dbm;
    u.loraFrequency = s.lora.hz;
    u.loraBW = s.lora.bw_hz;
    u.loraSF = s.lora.sf;
    u.loraCR = s.lora.cr;
    u.announceInterval = announce;
    u.propagation.enabled = s.propagation;
    u.propagation.selection = handheld::propagation::Selection::Auto;
    return c.applySettings(draft, std::move(completion));
}

}  // namespace bothy::fw
