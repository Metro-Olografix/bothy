// A radio for LoRaInterface: the test sets IRQ flags and received frames, and reads what was sent.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

struct RadioTxGate { bool (*admit)(void*) = nullptr; void* context = nullptr; };  // SX1262::endPacket

struct FakeRadio {
    // Test side
    std::vector<std::vector<uint8_t>> sent;
    std::deque<std::vector<uint8_t>> air;  // frames in the FIFO, RX_DONE raised
    uint16_t irq = 0;
    bool online = true, txDone = false, txTimeout = false, beginOk = true, receiving = false;
    int begins = 0, receives = 0;
    int failStarts = 0;       // this many beginPacket() calls fail
    bool wake = false;        // DIO1 attached
    std::vector<uint8_t> late;  // a frame that ends just as beginPacket() looks
    static constexpr int RxBusy = -1;
    void arrive(std::vector<uint8_t> f) {
        air.push_back(std::move(f));
        irq |= 0x0002;
        packetAvailable = true;
    }

    // LoRaInterface side
    volatile bool packetAvailable = false;
    bool restart() { ++begins; online = beginOk; receive(); return online; }
    void releaseInterrupt() { wake = false; }
    bool isRadioOnline() const { return online; }
    uint32_t frequency = 868000000, bandwidth = 125000;
    uint8_t sf = 8, cr = 5;
    int power = 22;
    long preamble = 18;
    uint32_t getFrequency() const { return frequency; }
    uint8_t getCodingRate4() const { return cr; }
    int getTxPower() const { return power; }
    void setFrequency(uint32_t value) { frequency = value; }
    void setSignalBandwidth(uint32_t value) { bandwidth = value; }
    void setSpreadingFactor(uint8_t value) { sf = value; }
    void setCodingRate4(uint8_t value) { cr = value; }
    void setTxPower(int value) { power = value; }
    void setPreambleLength(long value) { preamble = value; }
    int beginPacket(int = 0, bool overDetection = false) {
        if (!online) return 0;
        if (failStarts) { --failStarts; return 0; }
        if (!late.empty()) { arrive(late); late.clear(); }
        if (irq & 0x0002) { packetAvailable = true; return RxBusy; }
        if (!overDetection && (irq & 0x0014)) return RxBusy;
        receiving = false;
        air.clear();  // standby and clear-IRQ destroy whatever was there
        irq = 0;
        _tx.clear();
        return 1;
    }
    size_t write(uint8_t b) { _tx.push_back(b); return 1; }
    size_t write(const uint8_t* p, size_t n) { _tx.insert(_tx.end(), p, p + n); return n; }
    using TxGate = RadioTxGate;
    static constexpr int TxCancelled = -2;
    std::function<void()> beforeTx;  // while the driver waits for the bus or BUSY
    int endPacket(bool, TxGate gate = {}) {
        if (beforeTx) beforeTx();
        if (gate.admit && !gate.admit(gate.context)) return TxCancelled;
        sent.push_back(_tx); txDone = txTimeout = false; return online;
    }
    bool isTxBusy() { return online && !txDone && !txTimeout; }
    bool txFailed() const { return !online || (txTimeout && !txDone); }
    void receive() {
        if (!online) return;
        ++receives;
        receiving = wake = true;
        air.clear();
        irq = 0;
        packetAvailable = false;
    }
    int parsePacket() {
        if (air.empty()) return 0;
        _rx = air.front();
        air.pop_front();
        irq = air.empty() ? 0 : 0x0002;
        if (!air.empty()) packetAvailable = true;
        return int(_rx.size());
    }
    const uint8_t* packetBuffer() const { return _rx.data(); }
    uint16_t getIrqFlags() const { return irq; }
    uint16_t raise = 0;  // flags raised between the look at the channel and the clearing
    bool clearStaleDetection(uint16_t seen, uint16_t stale) {
        irq |= raise;
        raise = 0;
        if (irq & ~seen) return false;
        irq &= uint16_t(~stale);
        return true;
    }
    void irqService() {}
    int packetRssi() const { return -80; }
    float packetSnr() const { return 5; }
    int currentRssi() const { return -110; }
    uint8_t getStatus() const { return receiving ? 0x54 : 0x34; }
    static constexpr bool statusIsReceiving(uint8_t s) { return ((s >> 4) & 7) == 5; }
    // D9: SF 8, 125 kHz, CR 4/5
    float getAirtime(uint16_t n) const { return 60.0f + 2.6f * n; }
    uint32_t getBitrate() const { return 3125; }
    uint32_t getSignalBandwidth() const { return bandwidth; }
    uint8_t getSpreadingFactor() const { return sf; }
    long getPreambleLength() const { return preamble; }
    bool lowDataRateEnabled() const { return false; }

private:
    std::vector<uint8_t> _tx, _rx;
};
using BoardRadio = FakeRadio;
