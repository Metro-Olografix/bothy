#pragma once
#include <cstdint>

namespace bothy::hal {

// GPIO0 is an active-low BOOT strap at reset and an ordinary input at runtime.
// Emit exactly once after a stable press, and do not rearm until a stable
// release. Ignore a button already held when polling starts.
class SideButton {
public:
    bool sample(bool pressed, uint32_t now) {
        if (!initialized_) {
            initialized_ = true;
            candidate_ = stable_ = pressed;
            since_ = now;
            armed_ = !pressed;
            return false;
        }
        if (pressed != candidate_) {
            candidate_ = pressed;
            since_ = now;
        }
        if (candidate_ == stable_ || uint32_t(now - since_) < kDebounceMs)
            return false;
        stable_ = candidate_;
        if (!stable_) {
            armed_ = true;
            return false;
        }
        if (!armed_) return false;
        armed_ = false;
        return true;
    }

    bool settling() const { return candidate_ != stable_; }
    static constexpr uint32_t kDebounceMs = 30;

private:
    uint32_t since_ = 0;
    bool initialized_ = false, stable_ = false, candidate_ = false, armed_ = false;
};

} // namespace bothy::hal
