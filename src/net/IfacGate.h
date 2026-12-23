// IfacGate — what an interface may do after its access code (IFAC) was applied (D8, D26). Standard C++ only, host
// tested (tests/host/test_ifac_gate.cpp).
//
// The Rust core leaves the previous code in place when it refuses a new one. A refused edit changes nothing: the
// interface goes on as before (and app/Mesh does not save the edit). A saved code refused at boot leaves the interface
// closed in both directions, as it starts: it never sends in clear what was meant to be coded.
#pragma once

#include <cstdint>

namespace bothy::net {

enum class IfacGate : uint8_t {
    Blocked,  // a code is wanted and none is loaded: send and accept nothing
    Clear,    // no code configured
    Coded,    // the core holds a code: mask and unmask
};

// accepted: the core took the configuration. wants_code: a network name or passphrase is set. active_tag: the tag
// size the core reports for the interface afterwards (0 = no code loaded). previous: the gate before.
constexpr IfacGate ifacGate(bool accepted, bool wants_code, uint8_t active_tag, IfacGate previous) {
    if (active_tag) return IfacGate::Coded;
    if (!accepted) return previous == IfacGate::Coded ? IfacGate::Blocked : previous;
    return wants_code ? IfacGate::Blocked : IfacGate::Clear;
}

}  // namespace bothy::net
