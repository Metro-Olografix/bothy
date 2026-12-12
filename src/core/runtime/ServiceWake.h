// Bothy (docs/03 "The service task: from polling to waiting", D38): the device-service task waits between passes
// instead of running every millisecond. These wake it at once: from the radio's DIO1 interrupt (packet received,
// TX done) and when the UI posts a command. Safe to call before the task exists (no-op).
#pragma once

#include <cstdint>

namespace handheld {
void serviceWake();         // from a task
void serviceWakeFromIsr();  // from an interrupt handler

// How long the task may wait when no command is queued and nothing woke it lately. Set on every pass by the
// board's network poll, which knows what is in progress: 10 ms (the pace of the protocol and radio pass) while
// anything is, up to 100 ms when the node only listens. Default 10.
void serviceQuietMs(uint32_t ms, uint16_t why = 0);  // `why`: the board's reasons for a short wait, for `power`

struct ServicePace {
    uint32_t passes = 0;      // since the last call
    uint32_t long_passes = 0; // passes that took 3 ms or more
    uint32_t max_ms = 0;      // longest pass
    uint32_t quiet_ms = 0;    // the wait in force now
    uint16_t quiet_why = 0;    // every reason for the short wait since the last call (the board's bits)
    uint32_t busy_us = 0;     // time spent inside the passes (blocking included)
    uint32_t net_us = 0;      // of which the board's network poll
    uint32_t proto_us = 0;    // of which the protocol and radio pass, and how many of them ran
    uint32_t proto_passes = 0;
};
// The board's network poll reports where its time went (diagnostics only).
void servicePaceNet(uint32_t net_us, uint32_t proto_us, bool proto_ran);
ServicePace servicePace();  // diagnostics (console `power`); resets the counters
}  // namespace handheld
