#include "Apps.h"

namespace bothy::ui {

std::vector<App*> apps::createAll() {
    return {apps::makeMessages(), apps::makePhone(), apps::makeContacts(), apps::makeMesh(),
            apps::makeGps(),      apps::makeNotes(), apps::makeSettings()};
}

namespace apps {

const char* serviceTag(model::Service s) {
    switch (s) {
        case model::Service::Telegram: return "TG";
        case model::Service::Signal: return "SIG";
        case model::Service::WhatsApp: return "WA";
        default: return "GW";
    }
}

const char* serviceName(model::Service s) {
    switch (s) {
        case model::Service::Telegram: return "Telegram";
        case model::Service::Signal: return "Signal";
        case model::Service::WhatsApp: return "WhatsApp";
        default: return "Gateway";
    }
}

const char* kindTag(const model::Conversation& c) {
    switch (c.kind) {
        case model::Kind::Lxmf: return "LXMF";
        case model::Kind::Sms: return "SMS";
        case model::Kind::Bridged: return serviceTag(c.service);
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
