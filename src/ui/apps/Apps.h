// Built-in apps (docs/15 §2: Messages, Phone, Contacts, Map/GPS share, Settings, Notes; plus Mesh for the
// Reticulum node). Each factory returns a new app; the shell owns it.
#pragma once

#include <string>

#include "../App.h"
#include "../Model.h"

namespace bothy::ui::apps {

App* makeMessages();
App* makePhone();
App* makeContacts();
App* makeMesh();
App* makeGps();
App* makeNotes();
App* makeSettings();

// Shared labels.
const char* serviceTag(model::Service s);  // "TG", "SIG", "WA"
const char* serviceName(model::Service s); // "Telegram", ...
const char* kindTag(const model::Conversation& c);
std::string modemText(const model::Status& st);

}  // namespace bothy::ui::apps
