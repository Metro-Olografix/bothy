#include "FakeBoot.h"

#include <cstdio>

#include "BootScreen.h"

namespace boot = bothy::ui::boot;

namespace {
constexpr uint32_t kReadyHoldMs = 1500;  // keep the splash up briefly after the last stage
}  // namespace

FakeBoot::FakeBoot() {
    stages_ = {
        {"io", "I/O expander", 80, "XL9555 not found"},
        {"storage", "Storage", 450, "no SD card"},
        {"input", "Keyboard & touch", 150, "touch not detected"},
        {"lora", "LoRa radio", 250, "SX1262 not responding"},
        {"reticulum", "Reticulum", 1300, "identity load failed"},
        {"modem", "Modem", 1800, "no reply to AT"},
    };
    fail_detail_.resize(stages_.size());
    for (const auto& s : stages_) labels_.push_back(s.label);
}

bool FakeBoot::injectFailure(const std::string& key, const std::string& detail) {
    for (size_t i = 0; i < stages_.size(); ++i) {
        if (key == stages_[i].key) {
            fail_detail_[i] = detail.empty() ? stages_[i].fail_detail : detail;
            return true;
        }
    }
    return false;
}

bool FakeBoot::stageOk(const char* key) const {
    for (size_t i = 0; i < stages_.size(); ++i) {
        if (std::string(key) == stages_[i].key) return fail_detail_[i].empty();
    }
    return false;
}

std::string FakeBoot::stageKeys() {
    std::string out;
    for (const auto& s : FakeBoot().stages_) {
        if (!out.empty()) out += ", ";
        out += s.key;
    }
    return out;
}

void FakeBoot::start(uint32_t now, const char* version) {
    boot::show(labels_.data(), uint8_t(labels_.size()), version);
    phase_ = Phase::Stages;
    current_ = 0;
    stage_running_ = false;
    t_ = now;
    finished_ = false;
    std::printf("[boot] %u ms: boot screen shown\n", unsigned(now));
}

void FakeBoot::tick(uint32_t now) {
    switch (phase_) {
        case Phase::Idle:
            return;
        case Phase::Stages: {
            if (!stage_running_) {
                boot::stageBegin(uint8_t(current_));
                std::printf("[boot] %u ms: %s...\n", unsigned(now), stages_[current_].label);
                stage_running_ = true;
                t_ = now;
                return;
            }
            if (now - t_ < stages_[current_].duration_ms) return;
            const bool fail = !fail_detail_[current_].empty();
            boot::stageEnd(uint8_t(current_), fail ? boot::StageResult::Failed : boot::StageResult::Ok,
                           fail ? fail_detail_[current_].c_str() : nullptr);
            std::printf("[boot] %u ms: %s %s%s\n", unsigned(now), stages_[current_].label, fail ? "FAILED: " : "ok",
                        fail ? fail_detail_[current_].c_str() : "");
            stage_running_ = false;
            if (++current_ == stages_.size()) {
                boot::finish();
                phase_ = Phase::Ready;
                t_ = now;
            }
            return;
        }
        case Phase::Ready:
            if (now - t_ < kReadyHoldMs) return;
            phase_ = Phase::Done;
            finished_ = true;
            std::printf("[boot] %u ms: boot done, starting the shell\n", unsigned(now));
            return;
        case Phase::Done:
            return;
    }
}

bool FakeBoot::takeFinished() {
    const bool f = finished_;
    finished_ = false;
    return f;
}
