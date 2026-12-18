// test_lora (docs/09 bring-up step 8): SX1262 with the T-Deck Pro settings, continuous RX on the network's
// parameters (D9/D16), and an optional low-power test transmission.
//
// Radio settings: TCXO 2.4 V on DIO3, DIO2 as RF switch, OCP 140 mA, DC-DC regulator (BoardConfig.h, with sources).
// Sync word 0x12 -> register 0x1424, the value ratspeak's driver expects (src/core/radio/RadioConstants.h:87;
// RadioLib SX126x::setSyncWord with control bits 0x44). Preamble 18 = ratspeak's default (TODO(A10): confirm).
// TX is OFF unless you type 't' on the serial console; it then sends ONE non-Reticulum test packet at 2 dBm. Changing
// the default TX power needs the owner (AGENTS.md); this test never uses the default.
#include <Arduino.h>
#include <RadioLib.h>
#include <SPI.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

namespace {
Xl9555 io;
SX1262 radio = new Module(LORA_CS, LORA_IRQ, LORA_RST, LORA_BUSY, SPI);
volatile bool rx_flag = false;
void IRAM_ATTR onDio1() { rx_flag = true; }
constexpr int8_t kTestTxDbm = 2;
}  // namespace

void setup() {
    banner("test_lora");
    beginI2c();
    expanderSafeDefaults(io);  // LoRa rail P01 on, internal antenna P04 HIGH
    delay(50);
    prepareSharedSpiBus();
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);

    const float tcxo = 2.4f;  // BoardConfig.h LORA_TCXO_VOLTAGE 0x04
    int st = radio.begin(LORA_DEFAULT_FREQ / 1e6f, LORA_DEFAULT_BW / 1e3f, LORA_DEFAULT_SF, LORA_DEFAULT_CR, 0x12,
                         kTestTxDbm, LORA_DEFAULT_PREAMBLE, tcxo, !LORA_USE_DCDC_REGULATOR);
    Serial.printf("[lora] begin %.3f MHz BW %.1f kHz SF %d CR 4/%d: %d (0 = OK)\n", LORA_DEFAULT_FREQ / 1e6,
                  LORA_DEFAULT_BW / 1e3, LORA_DEFAULT_SF, LORA_DEFAULT_CR, st);
    if (st != RADIOLIB_ERR_NONE) return;
    Serial.printf("[lora] DIO2 RF switch: %d, current limit 140 mA: %d, CRC on: %d, boosted RX gain: %d\n",
                  radio.setDio2AsRfSwitch(true), radio.setCurrentLimit(140), radio.setCRC(true),
                  radio.setRxBoostedGainMode(true));
    radio.setDio1Action(onDio1);
    st = radio.startReceive();
    Serial.printf("[lora] continuous RX: %d. Packets from the mesh (Reticulum) are printed as length/RSSI/SNR only.\n", st);
    Serial.println("[lora] type 't' + Enter to send one 2 dBm test packet");
}

void loop() {
    if (rx_flag) {
        rx_flag = false;
        uint8_t buf[256];
        const size_t len = radio.getPacketLength();
        const int st = radio.readData(buf, len);
        Serial.printf("[lora] rx %u bytes, status %d, RSSI %.1f dBm, SNR %.1f dB\n", unsigned(len), st, radio.getRSSI(),
                      radio.getSNR());
        radio.startReceive();
    }
    if (Serial.available() && Serial.read() == 't') {
        const char msg[] = "bothy test_lora";
        const int st = radio.transmit(reinterpret_cast<uint8_t*>(const_cast<char*>(msg)), sizeof msg - 1);
        Serial.printf("[lora] tx %d bytes at %d dBm: %d\n", int(sizeof msg - 1), kTestTxDbm, st);
        rx_flag = false;
        radio.startReceive();
    }
    delay(5);
}
