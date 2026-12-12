// Bothy, development diagnostics (docs/03 "The service task"): where the time of a service pass goes. Each
// PASS_PROFILE(slot) times the rest of its scope into a slot; the console `power why` prints and resets them.
// Service task only. Compiled out unless BOTHY_PASS_PROFILE is 1.
#pragma once

#include <cstdint>

#ifndef BOTHY_PASS_PROFILE
#define BOTHY_PASS_PROFILE 0
#endif

namespace handheld::profile {

enum Slot : uint8_t {
    StoreLifecycle, StorePoll, Sends, NetworkOther, StorageWrites, RrcCommands, Settings, History, PollRest,
    Pump, PathResponses, Propagation, Lxmf, Links, Rrc, Voice, Memos, Resources, Ratchets, Keymap, NodeFlush,
    HubFlush, Status, PumpLora, PumpFacts, PumpTick, PumpStamps, PumpDrain, StatBackend, StatMessages,
    StatStorage, StatIds, StatNodes, StatPublish, Count
};

#if BOTHY_PASS_PROFILE
extern volatile uint32_t us[Count];
extern volatile uint32_t calls[Count];
int64_t nowUs();
struct Scope {
    explicit Scope(Slot s) : slot(s), t0(nowUs()) {}
    ~Scope() {
        us[slot] = us[slot] + uint32_t(nowUs() - t0);
        calls[slot] = calls[slot] + 1;
    }
    Slot slot;
    int64_t t0;
};
void print();
#define PASS_PROFILE(slot) ::handheld::profile::Scope passProfileScope_##slot(::handheld::profile::slot)
#else
inline void print() {}
#define PASS_PROFILE(slot) (void)0
#endif

}  // namespace handheld::profile
