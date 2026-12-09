// RRC console — Reticulum Relay Chat (D31) from the USB console, before the e-paper app exists.
//
// Drives the core's RRC session (src/core/protocol/RustRrcEngine, ratspeak 2e91b8ed, Reticulum License) through the
// same ServiceClient the UI uses, so it runs on the UI task like every other console command.
//   rrc                      session state: phase, hub, nickname, rooms, last hub notice
//   rrc hubs                 hubs heard from announces, plus saved ones
//   rrc connect <32-hex>     open a session to a hub (main.cpp sends it through FirmwareBackend, so it is remembered)
//   rrc save <32-hex>        bookmark a hub (persisted)
//   rrc nick <name>          set the nickname (persisted)
//   rrc list                 ask the hub for its room directory, then print it
//   rrc join <room> / rrc leave <room>
//   rrc rooms                joined rooms: phase, unread, people
//   rrc say <room> <text>    send to a room (the text is never echoed)
//   rrc off                  close the session and forget the hub (also through FirmwareBackend)
// No message text is printed: incoming messages show as unread counts (CLAUDE.md, never log user text by default).
#pragma once

namespace bothy::fw::rrc {

// True if `line` was an rrc command.
bool command(const char* line);

}  // namespace bothy::fw::rrc
