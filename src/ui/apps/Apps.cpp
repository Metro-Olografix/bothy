#include "../I18n.h"
#include "Apps.h"

namespace bothy::ui {

std::vector<App*> apps::createAll() {
    std::vector<App*> result={apps::makeLoraApps(), apps::makeNearby(),apps::makeEspNow(), apps::makeMessages(model::Kind::Lxmf), apps::makeMessages(model::Kind::Sms), apps::makeRooms(), apps::makePhone(), apps::makeContacts(), apps::makeMesh(), apps::makeSettings(), apps::makeGames(), apps::makeSteps()};
    auto extra=apps::makeUtilities();result.insert(result.end(),extra.begin(),extra.end());return result;
}

namespace apps {

const char* kindTag(const model::Conversation& c) {
    switch (c.kind) {
        case model::Kind::Lxmf: return "LXMF";
        case model::Kind::Sms: return "SMS";
    }
    return "";
}

std::string modemText(const model::Status& st) {
    switch (st.modem) {
        case model::ModemState::Off: return TR("off");
        case model::ModemState::Booting: return TR("starting");
        case model::ModemState::Registering: return TR("searching");
        case model::ModemState::NoSim: return TR("no SIM");
        case model::ModemState::Error: return TR("error");
        case model::ModemState::Idle: return st.operator_name + " " + st.rat;
    }
    return "";
}

}  // namespace apps
}  // namespace bothy::ui
