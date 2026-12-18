// Built-in apps: Messages (LXMF, SMS, voice notes), Rooms (RRC, D31), Phone, Contacts, Mesh (the Reticulum node) and Settings.
// Each factory returns a new app; the shell owns it.
#pragma once

#include <string>

#include "../App.h"
#include "../Model.h"

namespace bothy::ui::apps {

App* makeMessages(model::Kind k);
App* makeRooms();  // RRC, D31
App* makePhone();
App* makeContacts();
App* makeMesh();
App* makeSettings();
App* makeGames();
App* makeSteps();
App* makeLoraApps();
App* makeNearby();
App* makeEspNow();
std::vector<App*> makeUtilities();

// Shared labels.
const char* kindTag(const model::Conversation& c);
std::string modemText(const model::Status& st);

}  // namespace bothy::ui::apps
