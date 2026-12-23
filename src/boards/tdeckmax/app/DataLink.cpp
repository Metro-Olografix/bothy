#include "app/DataLink.h"

#include <Arduino.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <esp_netif_ppp.h>
#include <lwip/dns.h>
#include <lwip/sockets.h>
#include <netif/ppp/ppp.h>

#include <atomic>
#include <cerrno>

#include "net/PppRx.h"

#if !CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF || !CONFIG_LWIP_ENABLE_LCP_ECHO
#error "sdkconfig is older than config/sdkconfig.defaults: delete the generated sdkconfig.<env> and build again"
#endif

namespace bothy::fw::datalink {
namespace {

struct Driver {
    esp_netif_driver_base_t base;  // must stay first: esp_netif hands this pointer back
};

esp_netif_t* netif = nullptr;
Driver driver{};
Writer writer;
std::atomic<State> st{State::Down};
std::atomic<bool> closingNow{false};  // stop() asked for the close, lwIP has not reported it yet
std::atomic<uint32_t> ip{0};
std::atomic<uint32_t> modemDns[2] = {{0}, {0}};
net::PppRx ppprx;                      // modem task only
std::atomic<uint32_t> ipIn{0};
std::atomic<bool> echoProven{false};
std::atomic<uint32_t> sessions{0}, askedOk{0};

esp_err_t transmit(void*, void* buffer, size_t len) {
    if ((st.load() == State::Down && !closingNow.load()) || !writer) return ESP_FAIL;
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

// What lwIP's PPP control block says, read in lwIP's context (esp_netif_tcpip_exec). The netif's state is its pcb
// (ppp.c ppp_new, ppp_netif_output).
struct Peek {
    bool dead = false;            // no session: ended, or not started
    uint32_t dns[2] = {0, 0};     // this session's resolvers from IPCP, 0 = the network gave none
};
esp_err_t peekPpp(void* ctx) {
    auto* out = static_cast<Peek*>(ctx);
    auto* nif = static_cast<struct netif*>(esp_netif_get_netif_impl(netif));
    const auto* pcb = nif ? static_cast<const ppp_pcb*>(nif->state) : nullptr;
    if (!pcb) return ESP_FAIL;
    out->dead = pcb->phase == PPP_PHASE_DEAD;
    out->dns[0] = pcb->ipcp_gotoptions.dnsaddr[0];
    out->dns[1] = pcb->ipcp_gotoptions.dnsaddr[1];
    return ESP_OK;
}

// LCP echo (D43). lwIP asks every CONFIG_LWIP_LCP_ECHOINTERVAL seconds and ends the session (NETIF_PPP_PEERDEAD, onPpp)
// after CONFIG_LWIP_LCP_MAXECHOFAILS questions without an answer. RFC 1661 obliges the modem to answer, but that is not
// yet seen on the A7682E, and one that does not would lose every session after a minute. So the limit counts only once
// lwIP has accepted an answer; that is remembered until the next boot. ESP-IDF writes the limit again at every start
// (esp_netif_start_ppp), hence once per session. Runs in lwIP's context.
esp_err_t limitEcho(void*) {
    auto* nif = static_cast<struct netif*>(esp_netif_get_netif_impl(netif));
    auto* pcb = nif ? static_cast<ppp_pcb*>(nif->state) : nullptr;
    if (!pcb) return ESP_FAIL;
    // lwIP ignores an answer that carries our own magic number: then questions are still pending.
    if (!echoProven && pcb->lcp_echo_number && !pcb->lcp_echos_pending) echoProven = true;
    pcb->settings.lcp_echo_fails = echoProven ? CONFIG_LWIP_LCP_MAXECHOFAILS : 0;
    return ESP_OK;
}

// The session ended without stop(): the modem task drops the data DLCI to idle and the policy dials again.
bool sessionLost() {
    State s = st.load();
    while (s == State::Up || s == State::Starting)
        if (st.compare_exchange_weak(s, State::Failed)) return true;
    return false;
}

void onIp(void*, esp_event_base_t, int32_t id, void* data) {
    if (id == IP_EVENT_PPP_GOT_IP) {
        auto* e = static_cast<ip_event_got_ip_t*>(data);
        if (e->esp_netif != netif) return;
        const State was = st.load();
        if (was != State::Starting && was != State::Up) return;  // stop() came before this event was served
        ip = e->ip_info.ip.addr;
        // DNS from IPCP (esp_netif sets usepeerdns), from the PCB: the list stored with the netif may still hold an
        // earlier session's. FirmwareBackend makes it the global one (useUplink) when LTE becomes the uplink. The
        // resolvers are the operator's, not the subscriber's, so they are logged; a missing one explains hostByName()
        // failing with EAI_FAIL (-54 as err_t).
        Peek now;
        esp_netif_tcpip_exec(peekPpp, &now);
        esp_ip4_addr_t d1 = {now.dns[0]}, d2 = {now.dns[1]};
        if (!d1.addr) {
            d1.addr = d2.addr;
            d2.addr = 0;
        }
        if (!d1.addr) {
            // D27: the network's DNS (IPCP, else AT+CGCONTRDP); without one, Quad9 as the fallback chosen by the
            // owner (TIM's attach bearer carries no DNS, 2026-12-08). Only lookups go there, e.g. the hub's name.
            const uint32_t quad9[2] = {ESP_IP4TOADDR(9, 9, 9, 9), ESP_IP4TOADDR(149, 112, 112, 112)};
            const bool fromModem = modemDns[0] != 0;
            d1.addr = fromModem ? modemDns[0].load() : quad9[0];
            d2.addr = fromModem ? modemDns[1].load() : quad9[1];
            Serial.println(fromModem ? "[lte] no DNS from IPCP: using the bearer's resolvers (AT+CGCONTRDP)"
                                     : "[lte] the network gave no DNS: using Quad9 (D27)");
        }
        setDns(netif, d1.addr, d2.addr);
        if (was == State::Starting) ++sessions;  // before Up, so that nobody sees the new session under the old number
        State expected = State::Starting;
        if (!st.compare_exchange_strong(expected, State::Up) && expected != State::Up) {
            ip = 0;  // stopped meanwhile
            return;
        }
        // D29: which netif is the default (and whose DNS is in use) is the uplink policy's call (FirmwareBackend).
        Serial.printf("[lte] PPP up (IPv4 assigned), DNS " IPSTR " / " IPSTR ", default netif %s\n",
                      IP2STR(&d1), IP2STR(&d2),
                      esp_netif_get_default_netif() == netif ? "PPP" : "OTHER");
    } else if (id == IP_EVENT_PPP_LOST_IP) {
        if (static_cast<ip_event_got_ip_t*>(data)->esp_netif != netif) return;
        // For PPPERR_CONNECT (the network or the modem ended the session) this is the only event: esp_netif_lwip_ppp.c
        // on_ppp_status_changed returns before NETIF_PPP_STATUS. The same event also comes from esp_netif's lost-IP
        // timer, 120 s after an earlier session ended (CONFIG_ESP_NETIF_IP_LOST_TIMER_INTERVAL), and may then find a
        // new session negotiating: only a dead PCB means that this session is over.
        Peek now;
        if (esp_netif_tcpip_exec(peekPpp, &now) != ESP_OK || !now.dead) return;
        ip = 0;
        // After stop() the end is reported as NETIF_PPP_ERRORUSER, which clears closingNow (ppp_close sets the code).
        if (sessionLost()) Serial.println("[lte] PPP ended by the network (connection lost)");
    }
}

void onPpp(void*, esp_event_base_t, int32_t id, void* data) {
    if (id == NETIF_PPP_CONNECT_FAILED) {
        // lwIP refused to start (the last session has not finished closing). Checked before the payload: ESP-IDF posts
        // the first bytes of the netif here, not its pointer (esp_netif_start_ppp), and there is only one PPP netif.
        closingNow = false;
        if (sessionLost()) Serial.println("[lte] PPP could not start");
        return;
    }
    if (!data || *static_cast<esp_netif_t**>(data) != netif) return;
    if (id > NETIF_PPP_ERRORNONE && id < NETIF_PP_PHASE_OFFSET) {
        Serial.printf("[lte] PPP ended (status %ld)\n", long(id));
        ip = 0;
        closingNow = false;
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
    closingNow = false;
    st = State::Starting;
    esp_netif_action_start(netif, nullptr, 0, nullptr);
    esp_netif_tcpip_exec(limitEcho, nullptr);
}

void input(const uint8_t* data, size_t len) {
    if (!netif || (st.load() == State::Down && !closingNow.load())) return;
    esp_netif_receive(netif, const_cast<uint8_t*>(data), len, nullptr);
    const uint32_t echoes = ppprx.echoReplies();
    ppprx.feed(data, len);
    ipIn = ppprx.ipPackets();
    // PppRx counts at the closing flag, and this runs in lwIP's task behind the bytes just handed over: lwIP has the
    // whole answer by then.
    if (!echoProven && ppprx.echoReplies() != echoes) {
        esp_netif_tcpip_exec(limitEcho, nullptr);
        if (echoProven) Serial.println("[lte] the modem answers LCP echo: a dead data channel ends the session");
    }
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

void setDns(esp_netif_obj* nif, uint32_t primary, uint32_t secondary) {
    struct Args {
        esp_netif_t* nif;
        uint32_t a[2];
    } args = {nif, {primary, secondary}};
    if (!nif) return;
    // esp_netif_set_dns_info() cannot clear a slot. This is the call DHCP and PPP make (dhcp.c, ppp.c sdns); esp_netif's
    // callback stores the address with the interface.
    esp_netif_tcpip_exec(
        [](void* ctx) -> esp_err_t {
            auto* s = static_cast<Args*>(ctx);
            auto* n = static_cast<struct netif*>(esp_netif_get_netif_impl(s->nif));
            if (!n) return ESP_FAIL;
            for (uint8_t i = 0; i < 2; ++i) {
                ip_addr_t ip = {};
                ip_addr_set_ip4_u32_val(ip, s->a[i]);
                dns_setserver_with_netif(n, i, &ip);
            }
            return ESP_OK;
        },
        &args);
}
esp_netif_obj* pppNetif() { return netif; }

uint32_t ipPackets() { return ipIn.load(); }
bool echoAnswered() { return echoProven.load(); }

uint32_t session() { return sessions.load(); }
uint32_t asked() { return askedOk.load(); }

void askResolver() {
    const uint32_t current = sessions.load();
    if (!netif || st.load() != State::Up) return;
    static uint32_t turn = 0;  // the two resolvers in turn
    esp_netif_dns_info_t dns = {};
    const auto usable = [&dns] { return dns.ip.type == ESP_IPADDR_TYPE_V4 && dns.ip.u_addr.ip4.addr; };
    esp_netif_get_dns_info(netif, turn++ % 2 ? ESP_NETIF_DNS_BACKUP : ESP_NETIF_DNS_MAIN, &dns);
    if (!usable()) esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns);
    if (!usable()) {
        Serial.println("[lte] no resolver to ask");
        return;
    }
    const uint16_t id = uint16_t(esp_random());
    // RFC 1035 §4.1: id, recursion desired, one question: name "." (empty), type A, class IN.
    const uint8_t question[17] = {uint8_t(id >> 8), uint8_t(id), 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1};
    ifreq ppp = {};
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    to.sin_addr.s_addr = dns.ip.u_addr.ip4.addr;
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    const bool sent = fd >= 0 && esp_netif_get_netif_impl_name(netif, ppp.ifr_name) == ESP_OK &&
                      ::setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ppp, sizeof ppp) == 0 &&
                      ::sendto(fd, question, sizeof question, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&to),
                               sizeof to) == int(sizeof question);
    const int error = errno;
    if (fd >= 0) ::close(fd);
    if (sent) {
        if (st.load() == State::Up && sessions.load() == current) ++askedOk;
        return;
    }
    Serial.printf("[lte] the question to the resolver was not sent (errno %d)\n", error);
    // Up here but dead in lwIP: its event was lost (esp_event_post does not wait for room in the queue).
    Peek now;
    if (esp_netif_tcpip_exec(peekPpp, &now) == ESP_OK && now.dead && sessions.load() == current && sessionLost()) {
        ip = 0;
        Serial.println("[lte] PPP had ended without telling");
    }
}

State state() { return st.load(); }
uint32_t ipv4() { return ip.load(); }

}  // namespace bothy::fw::datalink
