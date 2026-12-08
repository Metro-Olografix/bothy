#include "EpdRefreshPolicy.h"

#include <algorithm>

namespace bothy::epd {

void Rect::join(const Rect& o) {
    if (o.empty()) return;
    if (empty()) {
        *this = o;
        return;
    }
    x1 = std::min(x1, o.x1);
    y1 = std::min(y1, o.y1);
    x2 = std::max(x2, o.x2);
    y2 = std::max(y2, o.y2);
}

void EpdRefreshPolicy::markDirty(const Rect& r, uint32_t now_ms) {
    if (r.empty()) return;
    if (!pending_) first_change_ms_ = now_ms;
    pending_ = true;
    last_change_ms_ = now_ms;
    dirty_.join(r);
}

void EpdRefreshPolicy::requestFull(uint32_t now_ms) {
    full_requested_ = true;
    markDirty(Rect{0, 0, int16_t(cfg_.width - 1), int16_t(cfg_.height - 1)}, now_ms);
}

void EpdRefreshPolicy::typing(uint32_t now_ms, bool word_end) {
    if (word_end) {
        typing_hold_ = false;
        return;
    }
    if (!typing_hold_) typing_start_ms_ = now_ms;
    typing_hold_ = true;
    typing_last_ms_ = now_ms;
}

RefreshRequest EpdRefreshPolicy::poll(uint32_t now_ms, bool panel_busy) {
    RefreshRequest req;
    if (!pending_ || panel_busy) return req;

    if (typing_hold_) {
        const bool paused = now_ms - typing_last_ms_ >= cfg_.typing_pause_ms;
        const bool too_long = now_ms - typing_start_ms_ >= cfg_.typing_max_ms;
        if (!paused && !too_long && !full_requested_) return req;
        typing_hold_ = false;
    }

    const bool settled = now_ms - last_change_ms_ >= cfg_.settle_ms;
    const bool overdue = now_ms - first_change_ms_ >= cfg_.max_defer_ms;
    if (!settled && !overdue) return req;

    const int32_t screen = int32_t(cfg_.width) * cfg_.height;
    const bool big = dirty_.area() * 100 >= screen * cfg_.full_area_percent;
    const bool worn = partials_since_full_ >= cfg_.full_every_n_partials;

    if (full_requested_ || big || worn) {
        req.kind = RefreshKind::Full;
        req.area = Rect{0, 0, int16_t(cfg_.width - 1), int16_t(cfg_.height - 1)};
        partials_since_full_ = 0;
        ++full_total_;
    } else {
        req.kind = RefreshKind::Partial;
        req.area = dirty_;
        ++partials_since_full_;
        ++partial_total_;
    }
    dirty_ = Rect{};
    pending_ = false;
    full_requested_ = false;
    return req;
}

}  // namespace bothy::epd
