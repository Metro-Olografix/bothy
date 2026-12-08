// Mesh — Reticulum/LXMF over LoRa on the T-Deck Max (roadmap M1).
//
// Owns the vendored ratspeak runtime (src/core, Reticulum License): SX1262, flash and SD stores, identity, the Rust
// protocol runtime with its LoRa interface, discovery and the device-service task that polls them. The wiring
// follows ratspeak-handheld 2e91b8ed src/core/runtime/LvglApplication.cpp setup() (references/), minus Wi-Fi/TCP,
// GPS, audio and ratspeak's UI. The UI reaches it only through client() (FirmwareBackend).
//
// Boot order (CLAUDE.md): the XL9555 must already have applied its safe defaults (LoRa rail on) and the entropy
// DRBG must be seeded before begin(): identity keys are generated in there.
#pragma once

#include <cstdint>

namespace handheld {
class ServiceClient;
}

namespace bothy::fw::mesh {

// Bring up radio, stores, identity and the protocol runtime, then start the service task. Returns false if the
// mesh could not start; the rest of the firmware keeps running without it.
bool begin();
// From the UI task, every loop: drains service results into the client.
void loop();
bool running();
handheld::ServiceClient& client();

// Serial console commands for bring-up without the UI (M1 acceptance by hand). Returns true if `line` was one.
//   mesh            status line         announce        send an announce now
//   nodes           discovered nodes    send <hex> <t>  LXMF message to a destination hash
bool command(const char* line);

}  // namespace bothy::fw::mesh
