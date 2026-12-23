// DataLink — PPP over the modem's CMUX data DLCI into lwIP (D24, docs/14 option B). Firmware only (ESP-IDF esp_netif).
//
// The modem task owns the multiplexer and drives this: it dials ATD*99# on the data DLCI, and on CONNECT calls
// start(); every byte the modem sends on that DLCI then goes to input(), and lwIP's PPP frames come back through the
// writer given to start(). IP and TLS run on the ESP32: the modem only carries encrypted bytes (AGENTS.md).
// Pattern after esp_modem's netif glue (Apache-2.0): references/esp-protocols/components/esp_modem/src/
// esp_modem_netif.cpp (driver post_attach + transmit, esp_netif_receive, NETIF_PPP_STATUS / IP_EVENT_PPP_*).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

struct esp_netif_obj;

namespace bothy::fw::datalink {

enum class State : uint8_t { Down, Starting, Up, Failed };

using Writer = std::function<void(const uint8_t*, size_t)>;

bool init();                       // esp_netif + event loop + the PPP netif; once, from the modem task
void start(Writer toModem);        // the data DLCI answered CONNECT: run PPP over it
void input(const uint8_t* data, size_t len);  // bytes from the data DLCI while PPP runs
void stop();                       // close PPP (LCP terminate); the DLCI and CMUX stay up (docs/14 §3)
// stop() only starts the close: lwIP still exchanges LCP Terminate with the modem. Until closing() is false the
// caller keeps feeding input() and must not start() again (a start in that window failed with ERR_ALREADY and the
// late close event then took the new session down, review 2026-12-09). closeDone() gives up waiting.
bool closing();
void closeDone();
State state();
uint32_t ipv4();                   // network byte order, 0 = none
// The operator's IPv4 resolvers as the modem reports them (AT+CGCONTRDP), network byte order, 0 = none. Used when
// IPCP brings no DNS (the A7682E does not, seen 2026-12-08).
void setModemDns(uint32_t primary, uint32_t secondary);
// Replace the resolvers stored with an interface (network byte order, 0 = none); the global list is not touched. DHCP
// and IPCP only write the slots the network fills, so what an earlier connection left has to be cleared with this.
void setDns(::esp_netif_obj* nif, uint32_t primary, uint32_t secondary);
::esp_netif_obj* pppNetif();  // nullptr before init()

// D43, silent drops (docs/14). IPv4 packets received from the modem since boot: proof that the bearer carries traffic,
// which an LCP echo reply is not (the modem answers it by itself).
uint32_t ipPackets();
bool echoAnswered();          // the modem answers LCP echo, so three unanswered ones end the session
uint32_t session();           // changes every time PPP comes up
// One DNS question (the root's address, 17 bytes) to a resolver of the PPP interface, sent through that interface
// whatever the default route is. asked() counts those that went out while their session was up. The answer is not read,
// it only has to arrive (ipPackets()). Modem task (phone::askResolver): it waits for lwIP's task.
void askResolver();
uint32_t asked();

}  // namespace bothy::fw::datalink
