// DebugConsole — the `dbg ...` USB console commands behind the end-to-end tests (tools/e2e/README.md).
//
// Compiled only into the dev env `tdeckmax` (BOTHY_DEBUG_CONSOLE, set in platformio.ini and src/CMakeLists.txt).
// Every reply is one line, `[dbg] {json}`, with "cmd" and "ok" (and "error" when ok is false).
//   dbg check                        isolated protocol regression checks and running ELF SHA-256
//   dbg state                        own LXMF address, interfaces, uplink, hub, paths, queue, heap, uptime, reset
//   dbg path <hex>                   the path to a destination: hops and interface
//   dbg reqpath <hex> [fresh]        path request; fresh = forget the known path first
//   dbg announce                     announce now, on every interface that is up
//   dbg send <hex> <bytes> <nonce>   LXMF message "e2e:<nonce>:<filler>" of that length. The same nonce again is not
//                                    sent twice, so a lost reply can be asked for again
//   dbg status <nonce>               delivery status of a message sent since boot
//   dbg recv <hex> <nonce>           the test message with that nonce received from that peer: length and SHA-256
//   dbg purge <hex> <nonce> <sha256> delete the test message(s) with that nonce and that SHA-256, sent or received, one
//                                    record at a time; the rest of the conversation is never touched
//   dbg hub <host> <port> | dbg hub off   hub in RAM only, without an access code; the saved one is never touched
//   dbg reboot                       orderly restart once every write is done; otherwise an error and no reset
// A test message is one whose text starts with "e2e:". For anything else no text, name, length or count is printed.
// Runs in the UI task; the work goes through the service mailbox like the other console commands.
#pragma once

namespace bothy::fw::dbg {

bool command(const char* line);  // true if `line` was a dbg command
void loop();                     // UI task, every loop: retries a store read that found the reader busy

}  // namespace bothy::fw::dbg
