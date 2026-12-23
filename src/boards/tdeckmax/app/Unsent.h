// UnsentList — LXMF messages between Send and their stored record. Standard C++ only (tests/host/test_unsent.cpp).
//
// The history window shows stored records only, so a message just sent, and one the service refused, are kept here and
// added to the thread. Each entry is resolved by its own completion and nothing else: an accepted one leaves once
// exactly its record is in the window; a refused one keeps its text until the user sends or deletes it. Until
// 2026-12-24 entries were matched by text and position, and the record of one message removed an identical second one.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "Model.h"

namespace bothy::fw {

class UnsentList {
public:
    // Message ids: a stored record is counter * 2 + incoming; the ones made here have the top bit.
    static constexpr uint32_t kLocal = 0x80000000u;
    static bool outgoingRecord(const model::Message& m) { return m.outgoing && !(m.id & kLocal); }

    // `shown`: the conversation as it is on screen when the message is sent.
    void add(uint32_t conv, const model::Message& msg, const std::vector<model::Message>& shown) {
        Entry e{conv, 0, 0, false, msg};
        for (const auto& m : shown)
            if (outgoingRecord(m)) e.after = std::max(e.after, m.id / 2);
        entries_.push_back(e);
    }

    void accepted(uint32_t id, uint32_t counter) {
        for (auto& e : entries_)
            if (e.msg.id == id) {
                e.stored = true;
                e.counter = counter;
            }
    }
    // The entry, now Failed; nullptr = unknown.
    const model::Message* refused(uint32_t id, uint32_t* conv) {
        for (auto& e : entries_)
            if (e.msg.id == id) {
                e.msg.state = model::Delivery::Failed;
                e.msg.unsent = e.msg.retryable = true;
                *conv = e.conv;
                return &e.msg;
            }
        return nullptr;
    }
    // The user deleted a refused one or sent it again.
    bool drop(uint32_t id) {
        for (size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].msg.id == id && entries_[i].msg.unsent) {
                entries_.erase(entries_.begin() + i);
                return true;
            }
        return false;
    }

    // `msgs` = the stored records of the window, oldest first; adds what the store does not show yet. newest: the
    // window ends at the last record.
    void merge(uint32_t conv, std::vector<model::Message>& msgs, bool newest) {
        const std::vector<model::Message> records = msgs;
        std::vector<uint32_t> claimed;
        for (size_t i = 0; i < entries_.size();) {
            const Entry& e = entries_[i];
            bool gone = false;
            if (e.conv == conv && e.stored) {
                if (!e.counter) gone = true;
                for (const auto& m : records) {
                    if (!outgoingRecord(m)) continue;
                    if (m.id / 2 == e.counter) {
                        gone = true;
                        claimed.push_back(m.id);
                    } else if (newest && m.id / 2 > e.counter) {
                        gone = true;  // many were sent since: its record is above this window
                    }
                }
            }
            if (gone) entries_.erase(entries_.begin() + i);
            else ++i;
        }
        for (const auto& e : entries_) {
            if (e.conv != conv || !newest) continue;
            // The record can be in the window just before the completion: not shown twice, but the entry stays.
            bool twin = false;
            if (!e.stored && !e.msg.unsent)
                for (const auto& m : records)
                    if (outgoingRecord(m) && m.id / 2 > e.after && m.text == e.msg.text &&
                        std::find(claimed.begin(), claimed.end(), m.id) == claimed.end()) {
                        claimed.push_back(m.id);
                        twin = true;
                        break;
                    }
            if (!twin) msgs.push_back(e.msg);
        }
    }
    // The thread is closed: the store shows the accepted ones when it is opened again.
    void forgetStored(uint32_t open_conv) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [&](const Entry& e) { return e.stored && e.conv != open_conv; }),
                       entries_.end());
    }
    size_t size() const { return entries_.size(); }

private:
    struct Entry {
        uint32_t conv;
        uint32_t after;    // newest outgoing record when it was sent
        uint32_t counter;  // its own record, once stored
        bool stored;
        model::Message msg;
    };
    std::vector<Entry> entries_;
};

}  // namespace bothy::fw
