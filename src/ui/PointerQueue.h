#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace bothy::ui {
// Report edges are retained even if down and up arrive during one UI pass.
// Consecutive movement samples can be coalesced, never the first press edge.
// On saturation preserve queued events and then resynchronize to actual state.
struct PointerSample {
    uint16_t x=0,y=0;
    bool down=false;
    bool operator==(const PointerSample& o) const {return x==o.x&&y==o.y&&down==o.down;}
};
class PointerQueue {
public:
    static constexpr size_t capacity=32;
    void push(uint16_t x,uint16_t y,bool down) {
        if(!down){x=latest_.x;y=latest_.y;} // release retains press coordinates
        PointerSample s{x,y,down};
        if(s==latest_) return;
        latest_=s;
        if(overflow_)return;
        if(count_>1 && down) {
            const size_t tail=(head_+count_-1)%capacity,prev=(head_+count_-2)%capacity;
            if(q_[tail].down&&q_[prev].down) {q_[tail]=s;return;}
        }
        if(count_==capacity){overflow_=true;return;}
        q_[(head_+count_)%capacity]=s;++count_;
    }
    PointerSample read(bool& more) {
        if(count_) {
            delivered_=q_[head_];head_=(head_+1)%capacity;--count_;
        } else {
            delivered_=latest_;overflow_=false;
        }
        more=count_!=0 || !(delivered_==latest_);
        return delivered_;
    }
private:
    std::array<PointerSample,capacity> q_{};
    size_t head_=0,count_=0;
    bool overflow_=false;
    PointerSample latest_{},delivered_{};
};
}
