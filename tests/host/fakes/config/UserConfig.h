#pragma once
#include <cstdint>

#include <string>
#include "config/PropagationSettings.h"

// The settings used by RadioSettings.h and the UI transaction.
struct UserSettings {
    uint32_t loraFrequency = 869475000, loraBW = 125000;
    uint8_t loraSF = 7, loraCR = 5;
    int loraTxPower = 22;
    long loraPreamble = 18;
    bool loraEnabled = true;
    std::string displayName;
    uint16_t announceInterval = 30;
    handheld::propagation::Settings propagation;
};

struct UserConfig {
    UserSettings values;
    bool copyable = true;
    UserSettings& settings() { return values; }
    const UserSettings& settings() const { return values; }
    bool tryAssign(const UserConfig& other) {
        if (!other.copyable) return false;
        values = other.values;
        return true;
    }
    static bool trySetString(std::string& target, const char* text, size_t length) {
        target.assign(text, length);
        return true;
    }
};
