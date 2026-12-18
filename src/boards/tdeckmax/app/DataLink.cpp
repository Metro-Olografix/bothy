#include "app/DataLink.h"

#include <Arduino.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_netif_ppp.h>

#include <atomic>

namespace bothy::fw::datalink {
namespace {

struct Driver {
    esp_netif_driver_base_t base;  // must stay first: esp_netif hands this pointer back
};

esp_netif_t* netif = nullptr;
Driver driver{};
Writer writer;
portMUX_TYPE trafficLock=portMUX_INITIALIZER_UNLOCKED;
utility::Bytes traffic;
void account(size_t n,bool rx){portENTER_CRITICAL(&trafficLock);auto& v=rx?traffic.rx:traffic.tx;v=utility::saturatingAdd(v,n);portEXIT_CRITICAL(&trafficLock);}
std::atomic<State> st{State::Down};
std::atomic<bool> closingNow{false};  // stop() asked for the close, lwIP has not reported it yet
std::atomic<uint32_t> ip{0};
std::atomic<uint32_t> modemDns[2] = {{0}, {0}};
std::atomic<uint32_t> linkDns[2] = {{0}, {0}};  // what this link uses (IPCP, bearer or Quad9), for the uplink policy

esp_err_t transmit(void*, void* buffer, size_t len) {
    if ((st.load() == State::Down && !closingNow.load()) || !writer) return ESP_FAIL;
    writer(static_cast<const uint8_t*>(buffer), len);
    account(len,false);
    return ESP_OK;
}

esp_err_t postAttach(esp_netif_t* esp_netif, void* args) {
    auto* d = static_cast<Driver*>(args);
    d->base.netif = esp_netif;
    esp_netif_driver_ifconfig_t cfg = {};
    cfg.handle = d;
    cfg.transmit = transmit;
    esp_netif_set_driver_config(esp_netif, &cfg);
    esp_netif_ppp_config_t ppp = {};
    esp_netif_ppp_get_params(esp_netif, &ppp);
    ppp.ppp_error_event_enabled = true;  // esp_modem_netif.cpp: needed to see the link drop
    ppp.ppp_phase_event_enabled = false;
    esp_netif_ppp_set_params(esp_netif, &ppp);
    return ESP_OK;
}

void onIp(void*, esp_event_base_t, int32_t id, void* data) {
    if (id == IP_EVENT_PPP_GOT_IP) {
        auto* e = static_cast<ip_event_got_ip_t*>(data);
        if (e->esp_netif != netif) return;
        ip = e->ip_info.ip.addr;
        // DNS from IPCP (esp_netif sets usepeerdns). The resolvers are the operator's, not the subscriber's, so
        // they are logged; a missing one explains hostByName() failing with EAI_FAIL (-54 as err_t).
        esp_netif_dns_info_t d1 = {}, d2 = {};
        esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &d1);
        esp_netif_get_dns_info(netif, ESP_NETIF_DNS_BACKUP, &d2);
        if (d1.ip.u_addr.ip4.addr == 0) {
            // D27: the network's DNS (IPCP, else AT+CGCONTRDP); without one, Quad9 as the fallback chosen by the
            // owner (TIM's attach bearer carries no DNS, 2026-12-08). Only lookups go there, e.g. the hub's name.
            const uint32_t quad9[2] = {ESP_IP4TOADDR(9, 9, 9, 9), ESP_IP4TOADDR(149, 112, 112, 112)};
            const bool fromModem = modemDns[0] != 0;
            const esp_netif_dns_type_t kind[2] = {ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP};
            esp_netif_dns_info_t* out[2] = {&d1, &d2};
            for (int i = 0; i < 2; ++i) {
                const uint32_t a = fromModem ? modemDns[i].load() : quad9[i];
                if (!a) continue;
                out[i]->ip.type = ESP_IPADDR_TYPE_V4;
                out[i]->ip.u_addr.ip4.addr = a;
                esp_netif_set_dns_info(netif, kind[i], out[i]);
            }
            Serial.println(fromModem ? "[lte] no DNS from IPCP: using the bearer's resolvers (AT+CGCONTRDP)"
                                     : "[lte] the network gave no DNS: using Quad9 (D27)");
        }
        linkDns[0] = d1.ip.u_addr.ip4.addr;
        linkDns[1] = d2.ip.u_addr.ip4.addr;
        st = State::Up;
        // D29: which netif is the default (and whose DNS is in use) is the uplink policy's call (FirmwareBackend).
        Serial.printf("[lte] PPP up (IPv4 assigned), DNS " IPSTR " / " IPSTR ", default netif %s\n",
                      IP2STR(&d1.ip.u_addr.ip4), IP2STR(&d2.ip.u_addr.ip4),
                      esp_netif_get_default_netif() == netif ? "PPP" : "OTHER");
    } else if (id == IP_EVENT_PPP_LOST_IP) {
        ip = 0;
        Serial.println("[lte] PPP lost its IP");
    }
}

void onPpp(void*, esp_event_base_t, int32_t id, void* data) {
    if (!data || *static_cast<esp_netif_t**>(data) != netif) return;
    if (id > NETIF_PPP_ERRORNONE && id < NETIF_PP_PHASE_OFFSET) {
        Serial.printf("[lte] PPP ended (status %ld)\n", long(id));
        ip = 0;
        closingNow = false;
        st = (id == NETIF_PPP_ERRORUSER) ? State::Down : State::Failed;
    }
}

}  // namespace

utility::Bytes takeTraffic(){portENTER_CRITICAL(&trafficLock);auto b=traffic;traffic={};portEXIT_CRITICAL(&trafficLock);return b;}
bool init() {
    if (netif) return true;
    esp_err_t e = esp_netif_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    esp_netif_config_t cfg = ESP_NETIF_DEFAULT_PPP();
    netif = esp_netif_new(&cfg);
    if (!netif) return false;
    driver.base.post_attach = postAttach;
    if (esp_netif_attach(netif, &driver) != ESP_OK) return false;
    esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, onIp, nullptr);
    esp_event_handler_register(NETIF_PPP_STATUS, ESP_EVENT_ANY_ID, onPpp, nullptr);
    return true;
}

void start(Writer toModem) {
    if (!netif) return;
    writer = std::move(toModem);
    closingNow = false;
    st = State::Starting;
    esp_netif_action_start(netif, nullptr, 0, nullptr);
}

void input(const uint8_t* data, size_t len) {
    if (netif && (st.load() != State::Down || closingNow.load())) {account(len,true);esp_netif_receive(netif, const_cast<uint8_t*>(data), len, nullptr);}
}

void stop() {
    const State was = st.load();
    if (!netif || was == State::Down) return;
    // A session that already failed has nothing to exchange; a live one sends LCP Terminate and waits for the answer.
    closingNow = was != State::Failed;
    esp_netif_action_stop(netif, nullptr, 0, nullptr);
    st = State::Down;
    ip = 0;
}

bool closing() { return closingNow.load(); }
void closeDone() { closingNow = false; }

void setModemDns(uint32_t primary, uint32_t secondary) {
    modemDns[0] = primary;
    modemDns[1] = secondary;
}

bool dns(uint32_t out[2]) {
    out[0] = linkDns[0];
    out[1] = linkDns[1];
    return out[0] != 0;
}
esp_netif_obj* pppNetif() { return netif; }

State state() { return st.load(); }
uint32_t ipv4() { return ip.load(); }

}  // namespace bothy::fw::datalink
