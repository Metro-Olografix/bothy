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
    if (typingActive(now_ms) || (interacting_ && now_ms-interaction_last_ms_<cfg_.interaction_ms)) urgent_pending_=true;
}

void EpdRefreshPolicy::requestFull(uint32_t now_ms) {
    full_requested_ = true;
    markDirty(Rect{0, 0, int16_t(cfg_.width - 1), int16_t(cfg_.height - 1)}, now_ms);
}

void EpdRefreshPolicy::typing(uint32_t now_ms) {
    typing_ = true;
    typing_last_ms_ = now_ms;
    interaction(now_ms);
}

void EpdRefreshPolicy::interaction(uint32_t now_ms) {
    interacting_=true;
    interaction_last_ms_=now_ms;
    if(pending_) urgent_pending_=true;
}

void EpdRefreshPolicy::reconcile(const Rect& actual) {
    if(!pending_ || full_requested_) return;
    dirty_=actual;
    if(actual.empty()) {
        pending_=false;
        urgent_pending_=false;
    }
}

RefreshRequest EpdRefreshPolicy::poll(uint32_t now_ms, bool panel_busy) {
    RefreshRequest req;
    if (!pending_ || panel_busy) return req;
    const bool typing=typingActive(now_ms);
    const bool interacting=interacting_ && now_ms-interaction_last_ms_<cfg_.interaction_ms;
    if(!typing) typing_=false;
    if(!interacting) interacting_=false;
    const bool urgent=urgent_pending_||typing||interacting;
    // Explicit refreshes keep a small batching window to let the new screen
    // render; urgent user-driven frames otherwise dispatch without debounce.
    const uint32_t settle=full_requested_?cfg_.settle_ms:
        urgent?(typing?cfg_.typing_settle_ms:0):cfg_.settle_ms;
    const bool settled=now_ms-last_change_ms_>=settle;
    const bool overdue=now_ms-first_change_ms_>=cfg_.max_defer_ms;
    if(!settled&&!overdue)return req;
    const int32_t screen=int32_t(cfg_.width)*cfg_.height;
    const bool big=dirty_.area()*100>=screen*cfg_.full_area_percent;
    const bool worn=!urgent && partials_since_full_>=cfg_.full_every_n_partials;
    const bool hard=partials_since_full_>=cfg_.hard_full_after_partials;
    if(full_requested_ || (!arcade_ && ((big&&!urgent) || worn || hard))) {
        req.kind=RefreshKind::Full;
        req.area=Rect{0,0,int16_t(cfg_.width-1),int16_t(cfg_.height-1)};
        partials_since_full_=0;++full_total_;
    } else {
        req.kind=RefreshKind::Partial;req.area=dirty_;
        if(partials_since_full_!=UINT16_MAX)++partials_since_full_;++partial_total_;
    }
    dirty_=Rect{};pending_=false;full_requested_=false;urgent_pending_=false;
    return req;
}

} // namespace bothy::epd
