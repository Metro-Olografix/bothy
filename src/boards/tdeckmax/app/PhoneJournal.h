#pragma once
#include <ArduinoJson.h>
#include <functional>
namespace bothy::fw::phonejournal {
enum class Kind { Inbox, Outbox, Calls };
// Append an authenticated record. For inbox, skip if the authenticated key already exists.
// Failure must never be treated as permission to delete the SIM copy.
bool append(Kind kind, const JsonDocument& doc, const char* dedup = nullptr);
void read(Kind kind, const std::function<void(const JsonDocument&)>& visit);
}
