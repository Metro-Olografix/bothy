#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "ratspeak_protocol.h"

namespace handheld::announce {

// BOTHY (D44, 2026-12-24): the proof-of-work stamp of this device's own announces. The search and the stamp live in the
// Rust core (rs_handheld_rns_dest_stamp_*, protocol/src/netpolicy.rs); this class owns the job on the service task: it
// loads what flash has, searches in short slices, keeps the progress across reboots and stores the result.
//
// The rules are those of Python RNS 1.6.1:
//   - material = destination hash + public key + name hash (Destination.py:381-382): a stamp belongs to an identity.
//     The display name (app data) and the ratchet are not part of it, a change of name needs no new stamp;
//   - value 25.0 to make one (Transport.py:201 DESTINATION_VALUE), 23.5 asked by a node that enforces them
//     (Transport.py:200 DESTINATION_COST). 2^25 = 33.5 million SHA-256 on average, with a long tail;
//   - no expiry: the file has the date it was made (Stamps.py:988) and nothing reads it. A stored stamp is used while it
//     reaches the target value and is made again when it does not (Destination.py:268-272, Stamps.py:1014).
//
// Io: the core and flash.
//   rs_handheld_status_t start(Job&)                 a new job for the loaded identity
//   rs_handheld_status_t step(Job&, uint32_t tries)  PENDING while searching, OK when found
//   bool hold(const uint8_t stamp[14], uint32_t& valueFp)   checks it and gives it to the announces
//   bool load(Record&) / bool save(const Record&)    flash, one record per identity
//   uint32_t micros()
class DestinationStamp {
public:
    using Job = rs_handheld_dest_stamp_job_t;
    struct Record {
        Job job;
        uint32_t workMs;  // time spent searching, reboots included
        uint32_t reserved;
    };
    static_assert(sizeof(Record) == 56, "The record is stored as it is");

    enum class State : uint8_t { Off, Searching, Held, Failed };
    // The first minute after boot belongs to the boot itself (stores, first announces, hub connection).
    static constexpr uint64_t StartDelayMs = 60000;
    // One slice per protocol pass, then the service task waits (10 ms, Mesh.cpp): the idle task and light sleep get their
    // turn. A LoRa frame must be read within a preamble and a header, 64 ms with D9 (docs/05).
    static constexpr uint32_t SliceUs = 16000;
    static constexpr uint32_t TriesPerStep = 64;
    // A reboot loses at most this much work; one small NVS record each time.
    static constexpr uint64_t SaveIntervalMs = 60000;

    // After the identity is loaded and before the first announce. A stamp in flash is in use at once.
    template <class Io>
    void begin(Io& io, uint64_t now) {
        *this = DestinationStamp{};
        Record fresh{};
        if (io.start(fresh.job) != RS_HANDHELD_OK) { _state = State::Failed; return; }
        Record stored{};
        if (io.load(stored) && stored.job.version == fresh.job.version &&
            !std::memcmp(stored.job.destination_hash, fresh.job.destination_hash, sizeof fresh.job.destination_hash)) {
            // The core decides whether a finished stamp is still good, also after a change of the target.
            if (stored.job.state == 1 && io.hold(stored.job.stamp, _valueFp)) {
                _record = stored;
                _state = State::Held;
                return;
            }
            // Tries made for another target say nothing about this one.
            if (stored.job.state == 0 && stored.job.target_fp == fresh.job.target_fp) fresh = stored;
        }
        _record = fresh;
        _state = State::Searching;
        _startAt = now + StartDelayMs;
        _saveAt = _startAt + SaveIntervalMs;
    }

    // One slice of work. True once: the stamp was found and announces carry it from now on.
    template <class Io>
    bool poll(Io& io, uint64_t now) {
        if (!searching(now)) return false;
        const uint32_t began = io.micros();
        uint32_t spent = 0;
        rs_handheld_status_t status = RS_HANDHELD_PENDING;
        do {
            status = io.step(_record.job, TriesPerStep);
            spent = io.micros() - began;
        } while (status == RS_HANDHELD_PENDING && spent < SliceUs);
        _workUs += spent;
        _record.workMs += _workUs / 1000;
        _workUs %= 1000;
        _dirty = true;
        if (status == RS_HANDHELD_PENDING) {
            if (now >= _saveAt) { save(io); _saveAt = now + SaveIntervalMs; }
            return false;
        }
        if (status != RS_HANDHELD_OK || !io.hold(_record.job.stamp, _valueFp)) { _state = State::Failed; return false; }
        _state = State::Held;
        save(io);
        return true;
    }

    // Shutdown and maintenance: what was not written yet. Also a finished stamp whose first write failed.
    template <class Io>
    bool flush(Io& io) {
        return !_dirty || (_state != State::Searching && _state != State::Held) || save(io);
    }

    State state() const { return _state; }
    bool held() const { return _state == State::Held; }
    bool unsaved() const { return _dirty; }
    // There is work to do on this pass: the service task keeps its short pace.
    bool searching(uint64_t now) const { return _state == State::Searching && now >= _startAt; }
    uint64_t tries() const { return _record.job.next_counter; }
    uint32_t workMs() const { return _record.workMs; }
    uint32_t valueFp() const { return _valueFp; }           // 8.8 fixed point, held stamp only
    uint16_t targetFp() const { return _record.job.target_fp; }

private:
    template <class Io>
    bool save(Io& io) {
        if (io.save(_record)) _dirty = false;
        return !_dirty;
    }
    Record _record{};
    uint64_t _startAt = 0, _saveAt = 0;
    uint32_t _workUs = 0, _valueFp = 0;
    State _state = State::Off;
    bool _dirty = false;
};

// Which interfaces still need the stamped announce. An announce is one packet offered to every live interface, and one can
// refuse it (full queue, busy socket) while another takes it: only an interface that took the unstamped announce and has
// not yet taken a stamped one needs the follow-up. Masks: bit = interface id.
class StampFollowUp {
public:
    static constexpr uint64_t RetryMs = 60000;    // an interface refused it
    static constexpr uint64_t DeferredMs = 1000;  // not built: storage busy, or two announces in the same second

    // Any announce of ours, the follow-up included. `accepted`: the interfaces that took it.
    void announced(bool stamped, uint8_t accepted) { _need = stamped ? _need & ~accepted : _need | accepted; }
    void stampFound(uint64_t now) { _at = now; }
    // The interfaces to send to now; 0 = nothing to do. An answer other than 0 starts the wait for the next try.
    uint8_t take(uint64_t now, uint8_t live) {
        const uint8_t due = now < _at ? 0 : _need & live;
        if (due) _at = now + RetryMs;
        return due;
    }
    void deferred(uint64_t now) { _at = now + DeferredMs; }
    uint8_t needed() const { return _need; }

private:
    uint64_t _at = 0;
    uint8_t _need = 0;
};

}  // namespace handheld::announce
