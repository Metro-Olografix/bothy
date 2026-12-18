#include "EpdPanelSim.h"

#include <algorithm>
#include <cstring>

#include "FrameDiff.h"

using bothy::epd::Rect;
using bothy::epd::RefreshKind;

namespace {

// Paper and ink tones of a typical e-paper panel under daylight.
constexpr int kPaper[3] = {232, 229, 220};
constexpr int kInk[3] = {28, 28, 30};
constexpr int kGhostStep = 34;   // darkness added per ink→paper partial update
constexpr int kGhostMax = 110;

uint32_t rgb(int r, int g, int b) {
    return 0xFF000000u | (uint32_t(std::clamp(r, 0, 255)) << 16) | (uint32_t(std::clamp(g, 0, 255)) << 8) |
           uint32_t(std::clamp(b, 0, 255));
}

uint32_t tone(bool ink, int ghost) {
    if (ink) return rgb(kInk[0], kInk[1], kInk[2]);
    // ghost 0..255 → up to 45 % of the way to ink
    const int k = ghost * 45 / 255;
    return rgb(kPaper[0] + (kInk[0] - kPaper[0]) * k / 100, kPaper[1] + (kInk[1] - kPaper[1]) * k / 100,
               kPaper[2] + (kInk[2] - kPaper[2]) * k / 100);
}

uint32_t mix(uint32_t a, uint32_t b, int t256) {
    auto ch = [&](int sh) {
        const int ca = (a >> sh) & 0xFF, cb = (b >> sh) & 0xFF;
        return ca + (cb - ca) * t256 / 256;
    };
    return rgb(ch(16), ch(8), ch(0));
}

}  // namespace

EpdPanelSim::EpdPanelSim(int w, int h, Timing timing, bothy::epd::EpdRefreshPolicy::Config policy_cfg)
    : w_(w), h_(h), timing_(timing), policy_(policy_cfg),
      frame_(size_t(w) * h, 0), shown_(size_t(w) * h, 0), target_(size_t(w) * h, 0), ghost_(size_t(w) * h, 0) {}

void EpdPanelSim::setFrame(const std::vector<uint8_t>& ink, const Rect& redrawn, uint32_t now) {
    Rect diff;
    if (!have_frame_) {
        diff = Rect{0, 0, int16_t(w_ - 1), int16_t(h_ - 1)};
        have_frame_ = true;
        frame_ = ink;
    } else {
        diff = bothy::epd::diffWithin(ink.data(), frame_.data(), w_, redrawn);
        for (int y = redrawn.y1; y <= redrawn.y2 && !redrawn.empty(); ++y)
            std::memcpy(&frame_[size_t(y) * w_ + redrawn.x1], &ink[size_t(y) * w_ + redrawn.x1],
                        size_t(redrawn.x2 - redrawn.x1 + 1));
    }
    policy_.markDirty(diff, now);
}

void EpdPanelSim::tick(uint32_t now) {
    if (busy() && now - active_.start >= active_.duration) finish(now);
    if (busy()) return;

    if(have_frame_ && policy_.pending() && !policy_.explicitFullPending())
        policy_.reconcile(bothy::epd::diffWithin(frame_.data(),shown_.data(),w_,policy_.pendingArea()));
    const auto req = policy_.poll(now, false);
    if (req.kind == RefreshKind::None) return;
    active_.kind = req.kind;
    active_.area = req.area;
    active_.start = now;
    active_.duration = req.kind == RefreshKind::Full ? timing_.full_ms : timing_.partial_ms;
    target_ = frame_;
    if (active_.duration == 0) finish(now);
}

void EpdPanelSim::finish(uint32_t now) {
    const Rect r = active_.area;  // copy: active_ is reset below, before the callback
    if (active_.kind == RefreshKind::Full) {
        shown_ = target_;
        std::fill(ghost_.begin(), ghost_.end(), 0);
    } else {
        for (int y = r.y1; y <= r.y2; ++y) {
            for (int x = r.x1; x <= r.x2; ++x) {
                const size_t i = size_t(y) * w_ + x;
                if (shown_[i] && !target_[i]) ghost_[i] = uint8_t(std::min(int(ghost_[i]) + kGhostStep, kGhostMax));
                if (target_[i]) ghost_[i] = 0;
                shown_[i] = target_[i];
            }
        }
    }
    last_kind_ = active_.kind;
    last_area_ = r;
    last_end_ms_ = now;
    const auto kind = active_.kind;
    active_ = Active{};
    if (done_cb_) done_cb_(kind, r, now);
}

void EpdPanelSim::render(uint32_t* argb, uint32_t now) const {
    const int t256 = busy() && active_.duration > 0
                         ? int(std::min<uint32_t>(now - active_.start, active_.duration) * 256 / active_.duration)
                         : 256;
    for (int y = 0; y < h_; ++y) {
        for (int x = 0; x < w_; ++x) {
            const size_t i = size_t(y) * w_ + x;
            uint32_t c = tone(shown_[i], ghost_[i]);
            if (active_.kind == RefreshKind::Full) {
                // Waveform-ish flash: inverse of the old image, solid ink, solid paper, then the new image.
                if (t256 < 64) c = tone(!shown_[i], 0);
                else if (t256 < 128) c = tone(true, 0);
                else if (t256 < 192) c = tone(false, 0);
                else c = tone(target_[i], 0);
            } else if (active_.kind == RefreshKind::Partial && inArea(x, y, active_.area) &&
                       shown_[i] != target_[i]) {
                c = mix(c, tone(target_[i], 0), t256);
            }
            argb[i] = c;
        }
    }
}
