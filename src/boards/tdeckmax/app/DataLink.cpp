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
std::atomic<State> st{State::Down};
std::atomic<uint32_t> ip{0};

esp_err_t transmit(void*, void* buffer, size_t len) {
    if (st.load() == State::Down || !writer) return ESP_FAIL;
    writer(static_cast<const uint8_t*>(buffer), len);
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
        st = State::Up;
        Serial.println("[lte] PPP up (IPv4 assigned)");  // no address in the log: it identifies the subscriber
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
        st = (id == NETIF_PPP_ERRORUSER) ? State::Down : State::Failed;
    }
}

}  // namespace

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
    st = State::Starting;
    esp_netif_action_start(netif, nullptr, 0, nullptr);
}

void input(const uint8_t* data, size_t len) {
    if (netif && st.load() != State::Down) esp_netif_receive(netif, const_cast<uint8_t*>(data), len, nullptr);
}

void stop() {
    if (!netif || st.load() == State::Down) return;
    esp_netif_action_stop(netif, nullptr, 0, nullptr);
    st = State::Down;
    ip = 0;
}

State state() { return st.load(); }
uint32_t ipv4() { return ip.load(); }

}  // namespace bothy::fw::datalink
