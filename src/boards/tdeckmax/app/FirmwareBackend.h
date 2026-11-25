// FirmwareBackend — the firmware side of src/ui/Backend.h on the T-Deck Max.
//
// Roadmap step A4: every method is a stub. Nothing here touches a peripheral; the services arrive with the
// milestones (M1 Reticulum/LXMF, M3 modem task, M4 power, M5 GNSS share). Each stub logs once with its tag so a
// flashed board shows which UI actions are not wired yet. Never log numbers or message text (CLAUDE.md).
#pragma once

#include "Backend.h"

namespace bothy::fw {

class FirmwareBackend final : public ui::Backend {
public:
    void load(model::Model& m) override;
    void poll(model::Model& m, uint32_t now_ms, std::vector<ui::Change>& out) override;
    int64_t now() override;

    bool unlock(const std::string& pin) override;
    void locked() override;

    uint32_t openConversation(model::Kind kind, const std::string& address, const std::string& title) override;
    void sendMessage(uint32_t conv, const std::string& text) override;
    void markRead(uint32_t conv) override;
    void setFavourite(uint32_t conv, bool fav) override;

    void dial(const std::string& number) override;
    void answer() override;
    void hangUp() override;
    void dtmf(char digit) override;
    void setMute(bool mute) override;
    void setVolume(uint8_t step) override;
    void markCallsSeen() override;
    void acknowledgeWarning(uint32_t id) override;
    void startMemo(uint32_t conv) override;
    void stopMemo(bool send) override;
    void playMemo(uint32_t conv, uint32_t msg) override;

    void syncNow() override;
    void announce() override;
    void syncPropagation() override;

    void saveSettings(const model::Settings& s) override;
    void saveContact(const model::Contact& c) override;
    void saveNote(const model::Note& n) override;
    void deleteNote(uint32_t id) override;

    void alert(ui::Alert a) override;
    void setFrontlight(uint8_t level) override;

private:
    model::Model* model_ = nullptr;
    uint32_t next_conv_id_ = 1;
};

}  // namespace bothy::fw
