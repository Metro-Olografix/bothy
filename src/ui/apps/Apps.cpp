#include "Apps.h"

namespace bothy::ui {

std::vector<App*> apps::createAll() {
    return {apps::makeMessages(), apps::makeRooms(), apps::makePhone(), apps::makeContacts(), apps::makeMesh(),
            apps::makeTools(), apps::makeSettings()};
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
        case model::ModemState::Off: return "off";
        case model::ModemState::Booting: return "starting";
        case model::ModemState::Registering: return "searching";
        case model::ModemState::NoSim: return "no SIM";
        case model::ModemState::Error: return "error";
        case model::ModemState::Idle: return st.operator_name + " " + st.rat;
    }
    return "";
}

}  // namespace apps
}  // namespace bothy::ui
