// Bothy (D24): ratspeak-handheld 2e91b8ed src/core/transport/TCPClientInterface (Reticulum License, NOTICE),
// brought back for the LTE data link. Changes: Arduino 3's NetworkClient instead of WiFiClient (lwIP sockets work
// on the PPP netif), and the "Wi-Fi connected" reconnect gate became a link-up predicate the firmware sets.
#pragma once

#include "config/Config.h"
#include "transport/HdlcDeframer.h"
#include "transport/TxLease.h"
#include <NetworkClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <functional>
#include <atomic>
#include <cstddef>

class TCPClientInterface {
public:
    TCPClientInterface(const char* host, uint16_t port, const char* name);
    ~TCPClientInterface();

    bool start();
    void stop();
    // Caller supplies the remaining round allowance. Byte and frame caps also
    // bound work when the clock does not advance. Partial RX is connection-owned.
    void loop(unsigned long budgetMs = 25, size_t byteBudget = 1024);

    bool isConnected() {
        // Bothy: not over an uplink that is gone; the pump asks before loop() closes the socket.
        if (!reapConnectTask() || !uplinkCurrent()) return false;
        return _client.connected();
    }
    bool canDestroy() { return reapConnectTask(); }
    uint32_t generation() const { return _generation; }
    const char* host() const { return _host; }
    uint16_t port() const { return _port; }

    // Raw-frame seam for the backend pump: HDLC-deframed RX frames go to
    // the sink; TX keeps the Header2 hub-wrap + HDLC framing path unchanged.
    using RawSink = std::function<void(const uint8_t* data, size_t len)>;
    void setRawSink(RawSink sink) { _rawSink = sink; }
    bool sendRaw(const uint8_t* data, size_t len) { return offerRaw(data, len) == handheld::TxOffer::Started; }
    // Bothy: Started = handed to the socket; Blocked = try again (no connection, socket buffer full); Rejected = this
    // packet can never go out here, so the caller must drop it instead of holding back what is queued behind it.
    handheld::TxOffer offerRaw(const uint8_t* data, size_t len) { return send_outgoing(data, len); }
    // The IP uplink: 0 = none, otherwise a number that changes with every change of uplink (default: always up).
    // Bothy: the hub connects only while there is one, and a socket is only used on the uplink it was opened on.
    using Uplink = uint32_t (*)();
    static void setUplink(Uplink f) { _uplink = f; }
    // Bothy (D43): LTE. Slower keepalive for the connections opened from now on; set it before the uplink changes.
    static void setMetered(bool metered) { _metered = metered; }
    // Bothy (D25): point the interface at another hub without destroying it (the pump keeps its slot). Returns false
    // while the connect helper task still owns the socket; call again later. The caller then drops the slot's
    // routes (RustInterfacePump::replaceTcp) and calls start().
    bool retarget(const char* host, uint16_t port);
    // Bothy (D8): the pump's interface id, passed to the IFAC hooks (transport/Ifac.h).
    void setInterfaceId(uint8_t id) { _ifaceId = id; }
    bool valid() const { return _valid; }

private:
    handheld::TxOffer send_outgoing(const uint8_t* data, size_t len);
    void tryConnect();
    handheld::TxOffer sendFrame(const uint8_t* data, size_t len);
    void resetSession();
    static uint32_t uplink() { return _uplink ? _uplink() : 1; }
    bool uplinkCurrent() const { const uint32_t now = uplink(); return now && now == _socketUplink; }
    bool closeSocket();
    int readFrame(unsigned long start, unsigned long budgetMs, size_t& bytesLeft);
    static void connectTaskFn(void* arg);
    bool reapConnectTask();
    void waitForConnectTask();

    // WiFiClient::connect() blocks. Run it in a one-shot task and let the
    // owner reclaim the permanently suspended task before claiming its result.
    enum ConnectState : uint8_t {
        CS_IDLE       = 0,
        CS_CONNECTING = 1,
        CS_CONNECTED  = 2,
        CS_FAILED     = 3,
    };
    std::atomic<ConnectState> _connectState{CS_IDLE};
    TaskHandle_t _connectTask = nullptr;

    RawSink _rawSink;
    char _name[32] = {};
    bool _valid = false;
    std::atomic<bool> _online{false};
    uint32_t _generation = 0; // owner-only; advances before every socket attempt

    NetworkClient _client;
    char _host[254] = {};
    uint16_t _port;
    unsigned long _lastAttempt = 0;
    unsigned long _lastRxTime = 0;
    // The Rust pump accepts a 500-byte RNS frame. Each connection owns its
    // partial frame; only synchronous TX scratch is shared by the protocol owner.
    // Bothy (D8): frames on the wire may carry an IFAC tag of up to 16 bytes on top.
    static constexpr size_t CLEAR_MTU = 500;
    static constexpr size_t IFAC_MAX = 16;
    static constexpr size_t RX_BUFFER_SIZE = CLEAR_MTU + IFAC_MAX;
    static constexpr size_t WRAP_BUFFER_SIZE = CLEAR_MTU + 16;
    static constexpr size_t WIRE_MAX = WRAP_BUFFER_SIZE + IFAC_MAX;
    static constexpr size_t TX_BUFFER_SIZE = WIRE_MAX * 2 + 2;
    handheld::HdlcDeframer<RX_BUFFER_SIZE> _deframer;  // keeps a partial frame across loop() calls
    static uint8_t _txBuffer[TX_BUFFER_SIZE];
    static uint8_t _wrapBuffer[WRAP_BUFFER_SIZE];
    static uint8_t _ifacBuffer[WIRE_MAX];   // masked TX frame
    static uint8_t _clearBuffer[CLEAR_MTU]; // unmasked RX frame
    uint8_t _ifaceId = 1;

    // Exponential reconnect backoff: 1s → ×2 (+0-20% jitter) → 1min cap
    unsigned long _reconnectBackoff = 1000;
    static inline Uplink _uplink = nullptr;
    static inline std::atomic<bool> _metered{false};
    uint32_t _socketUplink = 0;  // uplink() when the connection attempt began

    // Hub transport_id for Header2 wrapping (learned from incoming Header2 packets)
    uint8_t _hubTransportId[16] = {};
    bool _hubTransportIdKnown = false;

    // Telemetry counters
    unsigned long _hubRxCount = 0;
    unsigned long _txDropCount = 0;

    static constexpr uint8_t FRAME_START = 0x7E;
    static constexpr uint8_t FRAME_ESC   = 0x7D;
    static constexpr uint8_t FRAME_XOR   = 0x20;

public:
    unsigned long lastRxTime() const { return _lastRxTime; }
    unsigned long hubRxCount() const { return _hubRxCount; }
};
