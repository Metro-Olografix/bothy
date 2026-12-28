#pragma once

#include "storage/StorageContract.h"
#include "reticulum/LXMFMessage.h"
#include <cstddef>
#include <cstdint>

namespace handheld::outgoing {
struct Ticket {
    uint32_t generation = 0;
    uint8_t slot = UINT8_MAX;
    constexpr bool valid() const { return generation != 0 && slot < 20; }
};
constexpr bool operator==(Ticket a, Ticket b) { return a.generation == b.generation && a.slot == b.slot; }
constexpr bool operator!=(Ticket a, Ticket b) { return !(a == b); }
enum class Rejection : uint8_t {
    None, Busy, Invalid, TooLarge, NoMemory, Unavailable, Fenced, Exhausted, Recovering, Stopped
};
struct Submission {
    Ticket ticket;
    Rejection rejection = Rejection::Unavailable;
    constexpr bool accepted() const { return rejection == Rejection::None && ticket.valid(); }
};
enum class Poll : uint8_t { Invalid, Pending, Ready };
// Explicit rejection and local cancellation must not become network fallback.
// Unconfirmed: every part was sent and only the proof is missing, so the peer may hold the message.
enum class ResourceOutcome : uint8_t { Delivered, NetworkFailure, Rejected, Cancelled, Unconfirmed };
// Outcome of a transfer whose Link or timeout ended it; `sentParts` has one bit per part that went out on the
// interface (a part still in the driver's queue does not count).
constexpr ResourceOutcome lostTransfer(uint32_t parts, uint32_t sentParts) {
    return parts && parts < 32 && sentParts == (1u << parts) - 1 ? ResourceOutcome::Unconfirmed
                                                                : ResourceOutcome::NetworkFailure;
}
// The receipt of a Resource frame also names the transfer (1..3, so stale frames are recognised) and the part
// (0 = advertisement, otherwise index + 1), in the top 6 bits of the row generation.
constexpr uint32_t GenerationMax = (1u << 26) - 1;
constexpr uint8_t resourceTag(uint8_t transfer, uint8_t part) { return uint8_t((transfer & 3) << 4 | (part & 15)); }
constexpr uint32_t receiptGeneration(uint32_t generation, uint8_t tag) { return generation | uint32_t(tag) << 26; }
constexpr uint32_t receiptOwner(uint32_t tagged) { return tagged & GenerationMax; }
constexpr uint8_t receiptTag(uint32_t tagged) { return uint8_t(tagged >> 26); }

enum class Phase : uint8_t { Free, Saving, Query, Ready, Reading, Prepared, AwaitProof, Resource, Grace, Settled, Relay, Stamp };
// True for a message that still needs an interface to send it. Not: storage queries, a copy already on the air whose
// proof is awaited, a running Resource transfer (counted as a transfer), finished or cancelled messages.
constexpr bool awaitsSending(Phase phase, LXMFStatus status, bool suppressed, bool uploaded) {
    if (suppressed || status == LXMFStatus::DELIVERED) return false;
    switch (phase) {
    case Phase::Saving: case Phase::Ready: case Phase::Reading: case Phase::Prepared: case Phase::Stamp: return true;
    case Phase::AwaitProof: return status != LXMFStatus::SENT; // still in the driver's queue
    case Phase::Relay: return !uploaded;
    default: return false;
    }
}
// BOTHY (D51): the message can still wait for its recipient. Only if no copy of it has left the device: a copy without
// a proof may have arrived, and that one stays "unconfirmed" for the user to decide.
constexpr bool mayWaitForPeer(uint8_t copies, bool maybeDelivered, LXMFStatus durable) {
    return !copies && !maybeDelivered && (durable == LXMFStatus::QUEUED || durable == LXMFStatus::SENDING ||
                                          durable == LXMFStatus::PROP_QUEUED);
}
// A copy that went out without a proof may have arrived. A later failure (relay, stamp, route) cannot turn that into
// "failed": the outcome is unknown.
constexpr LXMFStatus knownOutcome(LXMFStatus status, bool maybeDelivered) {
    return maybeDelivered && messaging::failedStatus(uint8_t(status)) ? LXMFStatus::UNCONFIRMED : status;
}
// Immutable until acknowledge(). Committed remains authoritative when error
// describes an optional mirror failure or cancellation suppressed network TX.
struct InitialResult {
    storage::Outcome outcome = storage::Outcome::Failed;
    storage::Error error = storage::Error::None;
    storage::RecordKey key;
    uint32_t revision = 0;
    bool txSuppressed = false;
};
struct StatusView {
    LXMFStatus desired = LXMFStatus::QUEUED, durable = LXMFStatus::QUEUED;
    storage::Error error = storage::Error::None;
    bool pending = false, txSuppressed = false;
};
} // namespace handheld::outgoing
