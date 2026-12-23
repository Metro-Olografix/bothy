#pragma once
#include <stdint.h>

namespace handheld::network_timing {
// These waits run in asynchronous owners; they do not block UI polling.
constexpr uint32_t WifiConnectMs = 30000;
constexpr uint32_t WifiScanMs = 15000;
constexpr uint32_t ReconnectMaxMs = 60000;
constexpr uint32_t AutoInitialMs = 1500;
constexpr uint32_t AutoPollMs = 2000;
constexpr uint32_t AutoRetryMs = 5000;
constexpr uint32_t AutoRetryMaxMs = 30000;
constexpr uint32_t AutoNoticeMs = 10000;
// TCP probes are acknowledged by the peer's stack even on a quiet network. lwIP has no TCP_USER_TIMEOUT, but it needs
// none: tcp_slowtmr() closes the connection once nothing at all has arrived for idle + count * interval, whether or not
// data is waiting for its ACK (tcp.c, pcb->tmr is only set on reception). Bothy (D43): 60 s on Wi-Fi, 120 s on LTE,
// where a probe costs data and radio time and a cell change can stall traffic for a while.
struct TcpKeepalive {
    int idleSeconds, intervalSeconds, count;
};
constexpr TcpKeepalive TcpKeepWifi{30, 10, 3};
constexpr TcpKeepalive TcpKeepMetered{60, 15, 4};
} // namespace handheld::network_timing
