#include "LoRaInterface.h"
#include "Ifac.h"
#include "runtime/ResourceBudget.h"
#include "config/BoardConfig.h"
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <string.h>

static_assert(sizeof(LoRaInterface) <= handheld::ResourceBudget::LoRaRetainedBytes,
              "LoRa fixed payload, lease, RX and driver state must fit the adopted budget");

// RNode on-air framing constants (from RNode_Firmware Framing.h / Config.h)
// Every LoRa packet has a 1-byte header: upper nibble = random sequence, lower nibble = flags
#define RNODE_HEADER_L      1
#define RNODE_FLAG_SPLIT    0x01
#define RNODE_NIBBLE_SEQ    0xF0
#define RNODE_SINGLE_MTU    (MAX_PACKET_SIZE - RNODE_HEADER_L)  // 254 bytes payload per frame

LoRaInterface::LoRaInterface(BoardRadio* radio, const char* name)
    : _radio(radio)
{
    snprintf(_name, sizeof(_name), "%s", name ? name : "LoRaInterface");
    refreshRadioTiming(true);
}

LoRaInterface::~LoRaInterface() {
    stop();
}

bool LoRaInterface::start(bool receiving) {
    if (_changingOwner || _notifying) return false;
    if (_online) return !_maintenance;
    if (_generation == UINT32_MAX) return false;
    if (!_radio || !_radio->isRadioOnline()) {
        Serial.println("[LORA_IF] Radio not available");
        _online = false;
        return false;
    }
    _online = true;
    _maintenance = _maintenanceTxFailed = false;
    _reconfigurePending = false;
    ++_generation;
    refreshRadioTiming(true);
    _gate.reset();
    if (!receiving) _radio->receive();
    if (!_radio->isRadioOnline()) { retire("radio failed to start"); return false; }
    Serial.println("[LORA_IF] Interface started (split-packet enabled, MTU=500)");
    return true;
}

bool LoRaInterface::beginNewNetwork() {
    if (_generation == UINT32_MAX) { stop(); return false; }
    ++_generation;
    _gate.reset();
    forgetProbe();
    _lastRxRssi = 0;
    _lastRxSnr = 0;
    return true;
}

void LoRaInterface::stop() {
    _recovering = false;  // an explicit stop stays stopped
    retire("interface stopped");
    Serial.println("[LORA_IF] Interface stopped");
}

void LoRaInterface::retire(const char* cause) {
    _online = false;
    _reconfigurePending = false;
    const bool changing = _changingOwner;
    _changingOwner = true;
    while (_txCount) removeQueued(0, handheld::TxReceiptEvent::Dropped, cause);
    _txLength = 0;
    _split.reset();
    _txPending = _splitTxPending = false;
    _pacingActive = false;
    if (_radio) _radio->releaseInterrupt();  // start() -> receive() attaches it again
    _changingOwner = changing;
}

// The burst on the air did not complete. Its packet is lost (its sender retries on the missing proof); the
// interface goes on.
void LoRaInterface::activeTxFailed() {
    _txPending = _splitTxPending = false;
    _txLength = 0;
    txStartFailed();
}

// loop() turns an I/O failure or a run of these into a recovery: not here, a producer may be on the stack.
void LoRaInterface::txStartFailed() {
    if (_txFailures < UINT8_MAX) ++_txFailures;
    _nextTxMs = (uint32_t)millis() + 1000;
    _pacingActive = true;
    _radio->receive();
}

void LoRaInterface::beginRecovery(const char* cause) {
    Serial.printf("[LORA_IF] %s: radio reset in %lu ms\n", cause, (unsigned long)_recoverDelayMs);
    _recovering = true;  // before retire(): a receipt callback may call stop(), which cancels the recovery
    _recoverAt = (uint32_t)millis() + _recoverDelayMs;
    _txFailures = 0;
    retire("radio failure");
}

// One bounded attempt per call (SX1262::restart()): it still blocks this task while it waits for the chip, hence the
// growing delay between attempts.
void LoRaInterface::pollRecovery() {
    if (!_radio || (int32_t)((uint32_t)millis() - _recoverAt) < 0) return;
    const bool ready = _radio->restart() && start(true);
    if (!ready) _radio->releaseInterrupt();
    _recovering = !ready;
    // Back to the short delay only once a whole burst went out (pollActiveTx).
    _recoverDelayMs = std::min(_recoverDelayMs * 2, RECOVERY_MAX_MS);
    if (ready) {
        Serial.println("[LORA_IF] Radio recovered");
        return;
    }
    _recoverAt = (uint32_t)millis() + _recoverDelayMs;
    Serial.printf("[LORA_IF] Radio reset failed, next in %lu s\n", (unsigned long)(_recoverDelayMs / 1000));
}

// False while a frame is arriving or waits to be read: TX would destroy it.
bool LoRaInterface::channelClear() {
    const uint16_t irq = _radio->getIrqFlags();
    if (!_radio->isRadioOnline()) return false;  // loop() starts the recovery
    // Preamble (n + 4.25 symbols) and header (8), as the peers on this channel send them.
    const uint32_t bandwidth = _radio->getSignalBandwidth();
    const uint64_t symbols = uint64_t(_radio->getPreambleLength()) + 13;
    const uint32_t headerMs = bandwidth
        ? uint32_t(((symbols << _radio->getSpreadingFactor()) * 1000 + bandwidth - 1) / bandwidth) : 0;
    uint16_t clear = 0;
    const auto state = _gate.poll(irq, (uint32_t)millis(), headerMs,
        (uint32_t)ceilf(_singleFrameAirtimeMs), clear);  // the longest frame
    if (state == handheld::ChannelGate::State::PacketWaiting) _radio->packetAvailable = true;
    if (state != handheld::ChannelGate::State::Free) return false;
    // Something new since that look: a packet after all. Past the hard limit beginPacket() only stops for a whole one.
    if (clear && !_radio->clearStaleDetection(irq, clear) && !_gate.forced()) return false;
    return _radio->isRadioOnline();
}

void LoRaInterface::beginMaintenance() {
    if (_maintenance) return;
    // Set the gate before returning any receipt: callbacks may reenter stop,
    // maintenance or admission. The active payload has no receipt references.
    _maintenance = true;
    _reconfigurePending = false;
    // Count before callbacks can recursively stop and empty the remaining queue.
    for (size_t i = 0; i < _txCount; ++i)
        if (!_txQueue[i].lease.generation && _maintenanceDroppedRaw != UINT32_MAX)
            ++_maintenanceDroppedRaw;
    const bool changing = _changingOwner;
    _changingOwner = true;
    while (_txCount) {
        removeQueued(0, handheld::TxReceiptEvent::Dropped, "maintenance");
    }
    _split.reset();
    _changingOwner = changing;
}

void LoRaInterface::pollMaintenance() {
    if (!_maintenance || !_online || !_radio || _changingOwner || _notifying ||
        _maintenanceTxFailed) return;
    pollActiveTx(true);
}

void LoRaInterface::setTxValidator(void* context, TxValidator validator) {
    // Discard old-context queued bytes before replacing a validator. The active
    // radio burst owns a fixed payload copy and no longer references a context.
    const bool changing = _changingOwner;
    _changingOwner = true;
    for (size_t i = 0; i < _txCount;) {
        if (_txQueue[i].lease.generation)
            removeQueued(i, handheld::TxReceiptEvent::Dropped, "validator changed");
        else ++i;
    }
    _validatorContext = context;
    _validator = validator;
    _changingOwner = changing;
}

void LoRaInterface::setReceiptHook(void* context, handheld::TxReceiptHook hook) {
    const bool changing = _changingOwner;
    _changingOwner = true;
    for (size_t i = 0; i < _txCount;) {
        if (_txQueue[i].lease.receipt().valid())
            removeQueued(i, handheld::TxReceiptEvent::Dropped, "receipt owner changed");
        else ++i;
    }
    _receiptContext = context;
    _receiptHook = hook;
    _changingOwner = changing;
}

void LoRaInterface::notifyReceipt(handheld::TxReceipt receipt, handheld::TxReceiptEvent event) {
    if (!receipt.valid() || !_receiptHook) return;
    const bool notifying = _notifying;
    _notifying = true;
    _receiptHook(_receiptContext, receipt, event);
    _notifying = notifying;
}

void LoRaInterface::noteStarted(uint8_t probe) {
    if (!probe) return;
    _probeStarted = probe;
    _probeStartedMs = uint32_t(millis());
}

bool LoRaInterface::queueLive(const QueuedFrame& frame) const {
    if (frame.lease.generation) {
        return _validator && _validator(_validatorContext, frame.lease);
    }
    // Diagnostic raw packets have no protocol state, but still have a finite
    // immutable age. Unsigned elapsed time handles the 32-bit millis rollover.
    const uint32_t age = static_cast<uint32_t>(millis()) - frame.queuedAt;
    return age < 120000;
}

void LoRaInterface::removeQueued(size_t index, handheld::TxReceiptEvent event, const char* cause) {
    const auto receipt = _txQueue[index].lease.receipt();
    for (size_t i = index + 1; i < _txCount; ++i) _txQueue[i - 1] = _txQueue[i];
    --_txCount;
    _txQueue[_txCount].length = 0;
    if (event == handheld::TxReceiptEvent::Dropped) {
        if (_queuedDropped != UINT32_MAX) ++_queuedDropped;
        Serial.printf("[LORA_IF] queued TX dropped: %s (total=%lu)\n",
                      cause, static_cast<unsigned long>(_queuedDropped));
    }
    // No queue reference survives this callback, which may retire/reuse the
    // receipt or quiesce the pump. Admissions during callbacks are backpressured.
    notifyReceipt(receipt, event);
}

void LoRaInterface::discardExpired() {
    for (size_t i = 0; i < _txCount;) {
        if (!queueLive(_txQueue[i]))
            removeQueued(i, handheld::TxReceiptEvent::Dropped,
                         _txQueue[i].lease.generation ? "lease expired or retired" : "raw queue deadline");
        else ++i;
    }
}

handheld::TxOffer LoRaInterface::send_outgoing(const uint8_t* rawData, size_t rawLen,
                                              const handheld::TxLease* lease) {
    using handheld::TxOffer;
    const auto receipt = lease ? lease->receipt() : handheld::TxReceipt{};
    if (_changingOwner || _notifying || _reconfigurePending) return TxOffer::Blocked;
    const auto reject = [&]() {
        notifyReceipt(receipt, handheld::TxReceiptEvent::Dropped);
        return TxOffer::Rejected;
    };
    if (!isOnline() || _maintenance || !rawData || rawLen == 0) return reject();
    refreshRadioTiming();
    discardExpired();

    // Reject packets exceeding Reticulum MTU (500 bytes)
    if (rawLen > RETICULUM_MTU) {
        Serial.printf("[LORA_IF] TX DROPPED: exceeds Reticulum MTU (%d > %d)\n",
            (int)rawLen, (int)RETICULUM_MTU);
        return reject();
    }
    // Queue TX when radio is busy OR when we're waiting for split frame 2.
    // Transmitting during split RX would put the radio in TX mode, causing
    // frame 2 to be lost (LoRa is half-duplex).
    if (!_online || _maintenance || (lease && (!lease->generation || !_validator ||
                  !_validator(_validatorContext, *lease)))) return reject();
    // The same goes for a frame that is arriving or waits to be read.
    const auto retain = [&]() {
        if (_txCount < TX_QUEUE_MAX) {
            auto& frame = _txQueue[_txCount++];
            memcpy(frame.data.data(), rawData, rawLen);
            frame.length = rawLen;
            frame.queuedAt = static_cast<uint32_t>(millis());
            frame.lease = lease ? *lease : handheld::TxLease{};
            if (_split.pending()) {
                Serial.printf("[LORA_IF] TX deferred (split RX pending, %d in queue)\n", (int)_txCount);
            } else {
                Serial.printf("[LORA_IF] TX queued (%d in queue)\n", (int)_txCount);
            }
        } else {
            // Acceptance is a promise to retain this packet; never evict an earlier one.
            return TxOffer::Blocked;
        }
        return TxOffer::Queued;
    };
    if (_txPending || _splitTxPending || _split.pending() || !pacingReady() || _txCount || !channelClear())
        return retain();

    // Validity is checked before the first physical frame. Once begun, a split
    // exchange is atomic even when its on-air duration exceeds the wait ceiling.
    if (lease && !_validator(_validatorContext, *lease)) return reject();
    switch (transmitNow(rawData, rawLen, lease)) {
        case TxStart::Refused:
        case TxStart::Cancelled: return reject();
        case TxStart::Deferred: return retain();
        case TxStart::Failed: return TxOffer::Blocked;
        case TxStart::Started: break;
    }
    if (lease) noteStarted(lease->probe);
    notifyReceipt(receipt, handheld::TxReceiptEvent::Started);
    return TxOffer::Started;
}

void LoRaInterface::deliver(const uint8_t* frame, size_t len) {
    if (!_rawSink) return;
    if (!handheld::ifac::hooks.unmask) {
        if (len <= RETICULUM_MTU) _rawSink(frame, len);
        return;
    }
    static uint8_t clear[RETICULUM_MTU];  // device-service task only
    size_t n = 0;
    if (!handheld::ifac::hooks.unmask(0, frame, len, clear, sizeof clear, &n) || n == 0) {
        Serial.printf("[LORA_IF] RX %d bytes dropped: IFAC mismatch\n", (int)len);
        return;
    }
    _rawSink(clear, n);
}

bool LoRaInterface::pacingReady() const {
    return !_pacingActive || (int32_t)((uint32_t)millis() - _nextTxMs) >= 0;
}

float LoRaInterface::packetAirtimeMs(size_t len) const {
    if (!_radio) return 0;
    if (len <= RNODE_SINGLE_MTU) return _radio->getAirtime(len + RNODE_HEADER_L);
    return _radio->getAirtime(MAX_PACKET_SIZE) +
           _radio->getAirtime(len - RNODE_SINGLE_MTU + RNODE_HEADER_L);
}

uint32_t LoRaInterface::txWaitBudgetMs(uint32_t packets) const {
    // Include physical occupancy of in-flight and retained packets. There is no
    // local airtime quota; both split frames remain contiguous.
    return (uint32_t)ceilf(packetAirtimeMs(RETICULUM_MTU)) *
           (TX_QUEUE_MAX + 1 + packets);
}

bool LoRaInterface::drainTx() {
    if (_changingOwner || _notifying || !_online || _maintenance) return false;
    discardExpired();
    if (!_online || _txPending || _splitTxPending || _split.pending() || !pacingReady() || !_txCount) {
        _gate.reset();  // it only measures how long a frame that could go out has waited for the channel
        return false;
    }
    while (_txCount && !queueLive(_txQueue[0]))
        removeQueued(0, handheld::TxReceiptEvent::Dropped,
                     _txQueue[0].lease.generation ? "lease expired or retired" : "raw queue deadline");
    // The channel check takes a moment: a frame retired meanwhile is dropped on the next pass.
    if (!_txCount || !_online || !channelClear() || !queueLive(_txQueue[0])) return false;
    switch (transmitNow(_txQueue[0].data.data(), _txQueue[0].length, &_txQueue[0].lease)) {
        case TxStart::Started:
            noteStarted(_txQueue[0].lease.probe);
            removeQueued(0, handheld::TxReceiptEvent::Started);
            return true;
        case TxStart::Refused:
            removeQueued(0, handheld::TxReceiptEvent::Dropped, "cannot be sent");
            return false;
        case TxStart::Cancelled:
            removeQueued(0, handheld::TxReceiptEvent::Dropped, "cancelled");
            return false;
        case TxStart::Deferred:
        case TxStart::Failed: break;  // accepted packets stay queued; a failure is retried after a second
    }
    return false;
}

LoRaInterface::TxStart LoRaInterface::transmitNow(const uint8_t* data, size_t len, const handheld::TxLease* lease) {
    refreshRadioTiming();
    // Copy before touching the radio; split frame two never allocates or depends
    // on a queue slot that can be compacted during the active burst.
    // Bothy (D8): the IFAC hook writes the masked frame (clear packet + tag) instead of a plain copy.
    if (handheld::ifac::hooks.mask) {
        size_t masked = 0;
        if (!handheld::ifac::hooks.mask(0, data, len, _txData.data(), _txData.size(), &masked) || masked == 0) {
            Serial.printf("[LORA_IF] TX DROPPED: IFAC mask failed (%d bytes)\n", (int)len);
            return TxStart::Refused;
        }
        len = masked;
    } else {
        memcpy(_txData.data(), data, len);
    }
    _txLength = len;
    uint8_t header = (uint8_t)(random(256)) & RNODE_NIBBLE_SEQ;
    bool needsSplit = (len > RNODE_SINGLE_MTU);
    const auto failed = [this] { txStartFailed(); return TxStart::Failed; };
    // Loading the radio waits for the bus and for BUSY: a probe may be cancelled meanwhile. Other frames have no gate.
    struct Ask { LoRaInterface* self; const handheld::TxLease* lease; } ask{this, lease};
    BoardRadio::TxGate gate;
    if (lease && lease->probe)
        gate = {[](void* p) {
                    const auto* a = static_cast<const Ask*>(p);
                    return a->self->_validator && a->self->_validator(a->self->_validatorContext, *a->lease);
                }, &ask};
    // The IFAC tag above takes long enough for a packet to arrive: beginPacket() looks again before it stops RX.
    const int ready = _radio->beginPacket(0, _gate.forced());
    if (ready == BoardRadio::RxBusy) return TxStart::Deferred;
    if (ready != 1) return failed();

    if (needsSplit) {
        header |= RNODE_FLAG_SPLIT;
        // First frame: header + first 254 bytes of payload
        size_t firstLen = RNODE_SINGLE_MTU;

        Serial.printf("[LORA_IF] TX SPLIT: %d bytes in 2 frames (seq=0x%02X)\n",
            (int)len, header & RNODE_NIBBLE_SEQ);

        if (_radio->write(header) != 1 || _radio->write(_txData.data(), firstLen) != firstLen)
            return failed();
        const int started = _radio->endPacket(true, gate);
        if (started == BoardRadio::TxCancelled) { _radio->receive(); return TxStart::Cancelled; }
        if (!started) return failed();

        // Save remaining data for second frame
        _splitTxPending = true;
        _splitTxHeader = header;

        Serial.printf("[LORA_IF] TX SPLIT frame 1: %d+1 bytes (remaining: %d)\n",
            (int)firstLen, (int)(len - firstLen));
    } else {
        // Single frame: fits in one LoRa packet
        if (_radio->write(header) != 1 || _radio->write(_txData.data(), len) != len)
            return failed();
        const int started = _radio->endPacket(true, gate);
        if (started == BoardRadio::TxCancelled) { _radio->receive(); return TxStart::Cancelled; }
        if (!started) return failed();

        Serial.printf("[LORA_IF] TX %d+1 bytes (hdr=0x%02X)\n", (int)len, header);
    }

    _txPending = true;
    _gate.reset();
    // TX-complete gates the next packet. No percentage-based duty-cycle delay.
    _pacingActive = false;

    // Track airtime
    size_t airBytes = needsSplit ? (RNODE_SINGLE_MTU + RNODE_HEADER_L) : (len + RNODE_HEADER_L);
    float airtimeMs = _radio->getAirtime(airBytes);
    unsigned long txNow = millis();
    if (txNow - _airtimeWindowStart >= AIRTIME_WINDOW_MS) {
        _airtimeAccumMs = 0;
        _airtimeWindowStart = txNow;
    } else {
        float elapsed = (float)(txNow - _airtimeWindowStart);
        float remaining = 1.0f - (elapsed / AIRTIME_WINDOW_MS);
        if (remaining < 0) remaining = 0;
        _airtimeAccumMs *= remaining;
        _airtimeWindowStart = txNow;
    }
    _airtimeAccumMs += airtimeMs;
    return TxStart::Started;
}

bool LoRaInterface::pollBeforeBlockingWork() {
    if (_maintenanceTxFailed) return false;
    if (_txPending && !_changingOwner && !_notifying) {
        if (!_online || !_radio || !_radio->isRadioOnline()) {
            // Maintenance must retain an incomplete burst for its failure/reset
            // policy; losing the radio does not make that burst drained.
            if (_maintenance) _maintenanceTxFailed = true;
            else if (_radio) activeTxFailed();
            else stop();
        } else pollActiveTx(_maintenance, false);
    }
    return !_txPending && !_splitTxPending;
}

void LoRaInterface::pollActiveTx(bool completionOnly, bool drainQueued) {
    if (_txPending) {
        if (!_radio->isTxBusy()) {
            if (_radio->txFailed()) {
                Serial.println("[LORA_IF] TX failed before complete burst");
                if (completionOnly) _maintenanceTxFailed = true;
                else activeTxFailed();
                return;
            }
            _txPending = false;
            if (!_splitTxPending) {  // the whole burst, not the first half of one whose second half always fails
                _txFailures = 0;
                _recoverDelayMs = RECOVERY_MIN_MS;
            }
            _radio->irqService();  // TX_DONE masked DIO1; arm it again for what follows

            // If split TX pending, send the second frame immediately
            if (_splitTxPending) {
                size_t frame2Size = _txLength - RNODE_SINGLE_MTU;
                Serial.printf("[LORA_IF] TX SPLIT frame 2: %d+1 bytes\n", (int)frame2Size);

                const auto failed = [&] {
                    // Preserve the unsent second half for the maintenance
                    // controller's explicit failure/reset policy. It is not a
                    // drained burst and must not be silently retried or freed.
                    if (completionOnly) _maintenanceTxFailed = true;
                    else activeTxFailed();
                };
                if (_radio->beginPacket() != 1) { failed(); return; }
                if (_radio->write(_splitTxHeader) != 1 ||
                    _radio->write(_txData.data() + RNODE_SINGLE_MTU, frame2Size) != frame2Size) {
                    failed(); return;
                }
                if (!_radio->endPacket(true)) { failed(); return; }

                _splitTxPending = false;
                _txPending = true;

                // Track airtime for second frame (must use saved size before clear)
                float airtimeMs = _radio->getAirtime(frame2Size + RNODE_HEADER_L);
                _airtimeAccumMs += airtimeMs;
                return;
            }

            _txLength = 0;

            if (!completionOnly && !(drainQueued && drainTx())) _radio->receive();
        }
        return;
    }
}

// A second pass, and only one, when a packet ended while the first was read: DIO1 is masked then and wakes nobody.
void LoRaInterface::loop() {
    pass();
    if (_radio && _radio->packetAvailable) pass();
}

void LoRaInterface::pass() {
    if (_maintenance) { pollMaintenance(); return; }
    if (_recovering && !_changingOwner && !_notifying) { pollRecovery(); return; }
    if (!_online || !_radio || _changingOwner || _notifying) return;
    if (!_radio->isRadioOnline()) { beginRecovery("radio I/O failure"); return; }
    if (_txFailures >= TX_FAILURES_BEFORE_RESET) { beginRecovery("repeated TX failures"); return; }
    _radio->irqService();  // Bothy: DIO1 is a masked level interrupt (docs/03 "Wake pins")
    refreshRadioTiming();
    discardExpired();
    if (!_online || _maintenance) return;
    if (_txPending) { pollActiveTx(false); return; }

    // Split RX timeout: discard stale partial packets and drain deferred TX
    const unsigned long age = _split.age((uint32_t)millis());
    if (_split.expire((uint32_t)millis(), _splitRxTimeoutMs)) {
        Serial.printf("[LORA_IF] RX SPLIT timeout after %lums (limit=%lums frame=%.0fms), discarding partial\n",
                      age, _splitRxTimeoutMs, _singleFrameAirtimeMs);
    }

    // Periodic RX debug
    static unsigned long lastRxDebug = 0;
    if (millis() - lastRxDebug > 30000) {
        lastRxDebug = millis();
        int rssi = _radio->currentRssi();
        uint8_t status = _radio->getStatus();
        Serial.printf("[LORA_IF] RX: RSSI=%d dBm, status=0x%02X\n", rssi, status);
        // RX is continuous and nothing restarts it after each packet: check that the radio is still in it.
        if (_radio->isRadioOnline() && !_radio->packetAvailable && !BoardRadio::statusIsReceiving(status)) {
            Serial.println("[LORA_IF] Radio was not receiving: RX restarted");
            _radio->receive();
        }
    }

    if (!_radio->packetAvailable) { drainTx(); return; }
    _radio->packetAvailable = false;

    // Bothy: the SX1262 stays in continuous RX across packets (as in RNode firmware). receive() would go through
    // standby and lose a packet that arrives while this one is handled, so only TX and errors call it.
    int packetSize = _radio->parsePacket();
    _gate.reset();
    if (packetSize <= RNODE_HEADER_L) {
        if (packetSize > 0) {
            Serial.printf("[LORA_IF] RX runt packet (%d bytes), discarding\n", packetSize);
        }
        return;
    }

    uint8_t raw[MAX_PACKET_SIZE];
    if (packetSize > static_cast<int>(sizeof(raw))) return;
    memcpy(raw, _radio->packetBuffer(), packetSize);

    // Capture signal quality before any further processing
    _lastRxRssi = _radio->packetRssi();
    _lastRxSnr = _radio->packetSnr();

    uint8_t header = raw[0];
    int payloadSize = packetSize - RNODE_HEADER_L;
    uint8_t seq = header & RNODE_NIBBLE_SEQ;
    bool isSplit = (header & RNODE_FLAG_SPLIT) != 0;

    // A saved retune waits for the existing split, not an endless stream of
    // replacement first halves. Preserve its original deadline and bytes.
    if (_reconfigurePending && isSplit && (!_split.pending() || seq != _split.seq())) {
        drainTx();
        return;
    }

    if (isSplit) {
        const uint32_t now = (uint32_t)millis();
        const bool replaced = _split.pending() && seq != _split.seq();
        if (replaced)
            Serial.printf("[LORA_IF] RX SPLIT new seq (had 0x%02X, got 0x%02X), previous frame 2 lost\n",
                          _split.seq(), seq);
        const unsigned long splitAge = _split.age(now);
        switch (_split.push(seq, raw + RNODE_HEADER_L, payloadSize, now)) {
            case handheld::SplitReassembly::Result::First:
                Serial.printf("[LORA_IF] RX SPLIT frame 1: %d bytes (seq=0x%02X), RSSI=%d, SNR=%.1f, timeout=%lums\n",
                              payloadSize, seq, _lastRxRssi, _lastRxSnr, _splitRxTimeoutMs);
                return;
            case handheld::SplitReassembly::Result::Orphan:
                Serial.printf("[LORA_IF] RX SPLIT frame 2 without frame 1: %d bytes (seq=0x%02X), dropped\n",
                              payloadSize, seq);
                break;
            case handheld::SplitReassembly::Result::Complete:
                Serial.printf("[LORA_IF] RX SPLIT frame 2: %d bytes (seq=0x%02X), RSSI=%d, SNR=%.1f, age=%lums, "
                              "%d bytes total\n",
                              payloadSize, seq, _lastRxRssi, _lastRxSnr, splitAge, (int)_split.size());
                deliver(_split.data(), _split.size());
                break;
        }
        drainTx();  // whatever was deferred while the second half was awaited
        return;
    }

    // The halves of a split packet are sent back to back: another packet here means the second half was missed.
    // RNode drops the first half too. Keeping it only held TX back until the timeout.
    if (_split.pending()) {
        Serial.println("[LORA_IF] RX SPLIT frame 2 lost, first half dropped");
        _split.reset();
    }

    // Bothy: also the Reticulum flags and hops bytes (bit 7 of flags = IFAC present), for D8 bring-up. They carry
    // no addresses or content.
    Serial.printf("[LORA_IF] RX %d bytes (hdr=0x%02X, payload=%d, rns flags=0x%02X hops=%u), RSSI=%d, SNR=%.1f\n",
                  packetSize, header, payloadSize, payloadSize > 0 ? raw[RNODE_HEADER_L] : 0,
                  payloadSize > 1 ? unsigned(raw[RNODE_HEADER_L + 1]) : 0u, _lastRxRssi, _lastRxSnr);

    deliver(raw + RNODE_HEADER_L, payloadSize);
}

float LoRaInterface::airtimeUtilization() const {
    if (_airtimeAccumMs <= 0) return 0;
    unsigned long elapsed = millis() - _airtimeWindowStart;
    if (elapsed == 0) elapsed = 1;
    float windowMs = std::min((float)elapsed, (float)AIRTIME_WINDOW_MS);
    return _airtimeAccumMs / windowMs;
}

unsigned long LoRaInterface::computeSplitRxTimeoutMs(float frameAirtimeMs) const {
    if (frameAirtimeMs <= 0) return SPLIT_RX_TIMEOUT_FLOOR_MS;
    // Bound before converting to integer, including NaN/infinity from a
    // malformed timing provider. The ceiling covers every supported tuple.
    if (!std::isfinite(frameAirtimeMs) || frameAirtimeMs >= SPLIT_RX_TIMEOUT_CEIL_MS)
        return SPLIT_RX_TIMEOUT_CEIL_MS;
    return handheld::radio_timing::splitReceiveTimeoutMs(
        static_cast<uint32_t>(ceilf(frameAirtimeMs)));
}

void LoRaInterface::refreshRadioTiming(bool forceLog) {
    if (!_radio || !_radio->isRadioOnline()) {
        if (_bitrate == 0) _bitrate = 1;
        return;
    }

    unsigned long now = millis();
    // Configuration setters are cheap to observe and may run just before TX.
    // Do not retain the previous modem's timeout/bitrate for another second.
    _lastTimingRefreshMs = now;

    uint32_t newBitrate = _radio->getBitrate();
    if (newBitrate == 0) newBitrate = (_bitrate > 0) ? _bitrate : 1;
    float newFrameAirtime = _radio->getAirtime(MAX_PACKET_SIZE);
    unsigned long newTimeout = computeSplitRxTimeoutMs(newFrameAirtime);

    bool changed = forceLog || newBitrate != _bitrate ||
                   newTimeout != _splitRxTimeoutMs ||
                   fabsf(newFrameAirtime - _singleFrameAirtimeMs) >= 1.0f;

    _bitrate = newBitrate;
    _singleFrameAirtimeMs = newFrameAirtime;
    _splitRxTimeoutMs = newTimeout;

    if (changed) {
        Serial.printf("[LORA_IF] timing: bitrate=%lu bps frame=%.0fms split_timeout=%lums ldro=%s\n",
                      (unsigned long)_bitrate,
                      _singleFrameAirtimeMs,
                      _splitRxTimeoutMs,
                      _radio->lowDataRateEnabled() ? "on" : "off");
    }
}


bool LoRaInterface::admitsVoice(size_t rawLength, uint32_t intervalMs, uint8_t hops) const {
    if (!isOnline() || _maintenance || _reconfigurePending || !hops || rawLength > RNODE_SINGLE_MTU || !intervalMs) return false;
    const float airtime = packetAirtimeMs(rawLength);
    return airtime > 0 && airtime * hops < intervalMs;
}
