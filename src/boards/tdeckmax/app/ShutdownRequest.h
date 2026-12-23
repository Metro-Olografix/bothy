// ShutdownRequest — one restart or power off at a time. Standard C++ only (tests/host/test_shutdown_request.cpp).
//
// The core finishes its writes once, for whichever the user wants by then: the latest choice wins, also over the one
// the writes were started for. An answer counts only for the request with its id, and never after a forced choice.
#pragma once

#include <cstdint>

namespace bothy::fw {

class ShutdownRequest {
public:
    // The id for done(), or 0: the writes asked for before are still running (or done) and serve this choice too.
    uint32_t begin(bool off, uint32_t now_ms) {
        if (forced_) return 0;
        off_ = off;
        if (active_) return 0;
        active_ = true;
        ready_ = told_ = false;
        asked_ = now_ms;
        return ++id_;
    }
    // Go now, whatever the writes do. Answers still to come are ignored.
    void now(bool off) {
        off_ = off;
        active_ = ready_ = forced_ = true;
        ++id_;
    }
    // False: an old or overruled answer, nothing to do.
    bool done(uint32_t id, bool ok) {
        if (!active_ || forced_ || id != id_) return false;
        if (ok) ready_ = true;
        else active_ = false;
        return true;
    }
    // True once, when the writes take longer than `limit_ms`.
    bool late(uint32_t now_ms, uint32_t limit_ms) {
        if (!active_ || ready_ || told_ || now_ms - asked_ < limit_ms) return false;
        return told_ = true;
    }
    void taken() { active_ = ready_ = forced_ = false; }  // it is being carried out

    bool active() const { return active_; }
    bool ready() const { return active_ && ready_; }
    bool off() const { return off_; }

private:
    bool active_ = false, ready_ = false, told_ = false, forced_ = false, off_ = false;
    uint32_t asked_ = 0, id_ = 0;
};

}  // namespace bothy::fw
