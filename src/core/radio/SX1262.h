#pragma once

// =============================================================================
// SX1262 LoRa Radio Driver — Direct port from Ratputer
// Pin assignments come from BoardConfig.h (T-Deck Plus pins)
// =============================================================================

#include <Arduino.h>
#include <SPI.h>
#include "RadioConstants.h"
#include "config/BoardConfig.h"

struct RadioTxGate { bool (*admit)(void*) = nullptr; void* context = nullptr; };  // SX1262::endPacket

class SX1262 {
public:
    SX1262(SPIClass* spi, int ss, int sclk, int mosi, int miso,
           int reset, int irq, int busy, int rxen = -1,
           bool tcxo = true, bool dio2_as_rf_switch = true);

    // --- Lifecycle ---
    bool begin(uint32_t frequency);
    // Bothy: reset and configure again with the values in use, for a radio that failed at run time. Unlike begin() it
    // tries once and gives up at the first wait that does not end; the caller spaces the attempts. True = receiving.
    bool restart();
    void end();

    // --- TX ---
    // 1 = ready, 0 = failed, RxBusy = a packet is arriving or waits to be read (packetAvailable is set for the latter),
    // nothing was destroyed. `overDetection`: go ahead even if a preamble or header is flagged.
    static constexpr int RxBusy = -1;
    int  beginPacket(int implicitHeader = 0, bool overDetection = false);
    // Bothy (D45): asked with the bus held and BUSY low, right before the TX command. False = TxCancelled: nothing was
    // sent, the radio is in standby and the caller restores RX.
    using TxGate = RadioTxGate;
    static constexpr int TxCancelled = -2;
    int  endPacket(bool async = false, TxGate gate = {});
    bool isTxBusy();
    bool txFailed() const { return _txFailed; }
    size_t write(uint8_t byte);
    size_t write(const uint8_t* buffer, size_t size);

    // --- RX ---
    void receive(int size = 0);
    int  available();
    int  read();
    int  peek();
    int  parsePacket(int size = 0);
    void readBytes(uint8_t* buffer, size_t size);

    // --- Configuration ---
    void setFrequency(uint32_t frequency);
    uint32_t getFrequency();
    void setTxPower(int level);
    int8_t getTxPower();
    void setSpreadingFactor(int sf);
    uint8_t getSpreadingFactor();
    void setSignalBandwidth(uint32_t sbw);
    uint32_t getSignalBandwidth();
    void setCodingRate4(int denominator);
    uint8_t getCodingRate4();
    void setPreambleLength(long length);
    void setInvertIQ(bool invert);
    bool getInvertIQ() const { return _invertIq; }
    void enableCrc();
    void disableCrc();

    // --- Status ---
    int  currentRssi();
    int  packetRssi() const { return _rxRssi; }  // of the packet parsePacket() returned
    float packetSnr() const { return _rxSnr; }
    uint32_t rxOverruns() const { return _rxOverruns; }
    bool isRadioOnline() { return _radioOnline; }
    long getPreambleLength() const { return _preambleLength; }
    uint8_t readRegister(uint16_t address);
    uint16_t getDeviceErrors();
    void clearDeviceErrors();
    uint8_t getStatus();
    uint8_t getPacketType();
    uint16_t getIrqFlags();
    // Clears the detection flags `stale` out of those read earlier as `seen`. False, and nothing cleared, when another
    // flag was raised since: a packet is arriving after all.
    bool clearStaleDetection(uint16_t seen, uint16_t stale);
    // Chip mode in the status byte (datasheet 13.5.1): 5 = RX.
    static constexpr bool statusIsReceiving(uint8_t status) { return ((status >> 4) & 0x07) == 5; }
    uint32_t busyTimeouts() const { return _busyTimeouts; }
    float getAirtime(uint16_t written);
    uint32_t getBitrate();
    bool lowDataRateEnabled() const { return _ldro; }

    // --- FIFO access ---
    void readBuffer(uint8_t* buffer, size_t size);
    const uint8_t* packetBuffer() const { return _packet; }

    // --- Interrupt-driven RX ---
    void onReceive(void(*callback)(int));

    // --- Yield callback (called during blocking TX wait) ---
    using YieldCallback = void(*)();
    void setYieldCallback(YieldCallback cb) { _yieldCb = cb; }

    // --- Power ---
    void standby();
    void sleep();

    // --- Misc ---
    uint8_t random();

private:
    bool begin(uint32_t frequency, bool once);
    bool preInit(uint32_t budgetMs);
    int readPacket(bool& served);
    void reset();
    void writeRegister(uint16_t address, uint8_t value);
    uint8_t singleTransfer(uint8_t opcode, uint16_t address, uint8_t value);
    void executeOpcode(uint8_t opcode, uint8_t* buffer, uint8_t size);
    void executeOpcodeRead(uint8_t opcode, uint8_t* buffer, uint8_t size);
    void writeBuffer(const uint8_t* buffer, size_t size);
    bool waitOnBusy(unsigned long capMs = 100);

    bool loraMode();
    bool ensureLoRaMode(const char* context);
    void rxAntEnable();
    void calibrate();
    bool calibrate_image(uint32_t frequency);
    bool startXoscRobust(unsigned attempts);
    void failIo();
    void enableTCXO();
    void enableDio2RfSwitch();
    void setModulationParams(uint8_t sf, uint8_t bw, uint8_t cr, int ldro);
    void setPacketParams(uint32_t preamble, uint8_t headermode, uint8_t length, uint8_t crc);
    void setSyncWord(uint16_t sw);
    void explicitHeaderMode();
    void implicitHeaderMode();
    void handleLowDataRate();

    void handleDio0Rise();
    void mapInterrupts();
    static void IRAM_ATTR onDio0Rise();

    SPISettings _spiSettings;
    SPIClass*   _spiModem;
    int _ss, _sclk, _mosi, _miso;
    int _reset, _irq, _busy, _rxen;

    uint32_t _frequency = 0;
    uint8_t  _sf = 0;
    uint8_t  _bw = 0;
    uint8_t  _cr = 0;
    int8_t   _txp = 0;
    bool     _ldro = false;
    bool     _invertIq = false;
    long     _preambleLength = 0;

    int  _packetIndex = 0;
    int  _implicitHeaderMode = 0;
    int  _payloadLength = 0;
    int  _crcMode = 0;
    int  _fifo_tx_addr_ptr = 0;
    int  _fifo_rx_addr_ptr = 0;

    bool _preinitDone = false;
    bool _radioOnline = false;
    bool _tcxo = false;
    bool _dio2_as_rf_switch = false;
    uint8_t _imageCalBand = 0xFF;
    uint32_t _busyTimeouts = 0;
    bool _txActive = false;
    bool _txFailed = false;
    bool _ioFailed = false;
    bool _sleeping = false;
    uint32_t _txStartMs = 0;
    uint32_t _txBudgetMs = 0;  // elapsed-form (millis()-wrap safe), never an absolute deadline

    // restart(): all BUSY waits together end this long after it began.
    static constexpr uint32_t RESTART_BUDGET_MS = 4000;
    bool _restarting = false;
    uint32_t _restartAt = 0;
    bool _rxStopped = false;  // beginPacket() found a packet after standby: RX restarts once it is read
    uint32_t _rxOverruns = 0;
    int _rxRssi = 0;
    float _rxSnr = 0;

    uint8_t _packet[MAX_PACKET_SIZE] = {};
    void (*_onReceive)(int) = nullptr;
    YieldCallback _yieldCb = nullptr;

    unsigned long _preambleDetectedAt = 0;
    long _loraPreambleTimeMs = 0;
    long _loraHeaderTimeMs = 0;
    float _loraSymbolTimeMs = 0;

    static SX1262* _instance;
    static volatile bool _irqMasked;
    static volatile uint32_t _irqMaskedAt;
    static int _irqPin;

public:
    // Set by the DIO1 ISR: a packet waits, or the frame being sent is out (then isTxBusy() clears it).
    volatile bool packetAvailable = false;
    // Bothy (docs/03 "Wake pins"): DIO1 is a level interrupt so that it also wakes the chip from light sleep. The
    // handler masks it; irqService(), called on every interface pass, arms it again once DIO1 is low.
    void irqService();
    // No interrupt and no wake from DIO1 until the next receive(): a failed radio may hold the line high, and a wake
    // pin at its level keeps the chip out of light sleep even with the interrupt masked.
    void releaseInterrupt();
};
