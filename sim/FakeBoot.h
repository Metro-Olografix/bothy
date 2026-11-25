// FakeBoot — stands in for the firmware boot sequence in the simulator.
//
// Stage order follows the bring-up order in CLAUDE.md / docs/09: XL9555 first (it gates every other peripheral),
// then storage, input, LoRa, Reticulum, modem. Durations are rough guesses for a realistic feel, NOT measurements;
// replace them with real timings once the hardware is on the bench.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class FakeBoot {
public:
    struct Stage {
        const char* key;    // used by --fail
        const char* label;  // shown on screen
        uint32_t duration_ms;
        const char* fail_detail;
    };

    FakeBoot();

    // Make stage `key` fail; empty detail = use the stage's default failure text. Returns false if key is unknown.
    bool injectFailure(const std::string& key, const std::string& detail);
    static std::string stageKeys();

    void start(uint32_t now, const char* version);
    void tick(uint32_t now);  // drives the boot screen
    // True once, when the splash has been held long enough: the caller then starts the shell.
    bool takeFinished();
    bool stageOk(const char* key) const;

private:
    enum class Phase { Idle, Stages, Ready, Done };

    std::vector<Stage> stages_;
    std::vector<std::string> fail_detail_;  // per stage; non-empty = fail with this text
    std::vector<const char*> labels_;
    Phase phase_ = Phase::Idle;
    size_t current_ = 0;
    bool stage_running_ = false;
    uint32_t t_ = 0;  // start of current step
    bool finished_ = false;
};
