// Bothy (D8, D25): Reticulum interface access codes at the driver boundary.
//
// IFAC sits between Reticulum and the wire: Python RNS masks a packet right before the interface writes it and
// unmasks it right after the interface read it (Transport.transmit / Transport.inbound). Here the drivers call these
// hooks at the same points: LoRaInterface::transmitNow and the two RX hand-ups, TCPClientInterface::sendFrame (after
// the Header1->Header2 hub wrap) and its RX loop (before the hub transport id is learned from the header). The Rust
// core does the work (rs_handheld_rns_ifac_mask / _unmask, interface id = the pump's id). With IFAC off on an
// interface, mask copies the packet unchanged and unmask drops frames that carry the IFAC flag, as Python does.
// Hooks are set once by the firmware (app/Mesh) and run only in the device-service task that owns the Rust context.
// Null hooks: frames pass unchanged (host builds, other boards).
#pragma once

#include <cstddef>
#include <cstdint>

namespace handheld::ifac {

// Largest access-code tag Bothy configures: 8 bytes on LoRa (RNodeInterface default), 16 on TCP (TCPInterface
// default). On-air LoRa frames stay within the split-frame limit of 2 x 254 = 508 bytes with the 8-byte tag.
constexpr size_t LoraTagBytes = 8;
constexpr size_t TcpTagBytes = 16;

// in -> out (out must not overlap in). Returns false to drop the frame.
using Fn = bool (*)(uint8_t interface_id, const uint8_t* in, size_t len, uint8_t* out, size_t cap, size_t* out_len);

struct Hooks {
    Fn mask = nullptr;
    Fn unmask = nullptr;
};
inline Hooks hooks{};

}  // namespace handheld::ifac
