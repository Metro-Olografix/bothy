#pragma once

// =============================================================================
// Bothy — LilyGO T-Deck Max (H807) board configuration (roadmap step A4)
//
// Pins and addresses come from LilyGO `lib/TDeckMaxBoard/src/TDeckMaxBoard.h` @ 64a94511 (cited as
// TDeckMaxBoard.h:<line>) and docs/01-hardware-tdeck-max.md. Never type a value from memory (AGENTS.md).
// This file follows ratspeak's BoardConfig.h contract: src/core reads the macros below.
// =============================================================================

// --- Board identity ---
#define BOARD_COMPONENT_ID       "tdeckmax"
#define BOARD_BOOT_NAMESPACE     "bothy_boot"
#define DEVICE_NAME              "Bothy"
#define DEVICE_AP_PREFIX         "bothy"   // Wi-Fi is not built (D1); kept because src/core references it
#define BOARD_CONFIRM_INPUT_NAME "enter"
// Front light is off by default and timed on with input (docs/03-power-and-sleep.md, strategy item 5).
#define BOARD_DEFAULT_BRIGHTNESS 0

#include "config/FirmwareVersion.h"
#define BOARD_RELEASE_REPO       ""        // no release check: Bothy is private (D4) and builds no Wi-Fi (D1)
#define HAS_CONTACT_RENAME       true

// --- Feature flags ---
#define HAS_DISPLAY       true    // GDEQ031T10 e-paper
#define HAS_KEYBOARD      true    // TCA8418
#define HAS_TOUCH         true    // CST328 or CST3530, detected at runtime (docs/01)
#define HAS_TRACKBALL     false   // the Max has no trackball (docs/04)
#define HAS_SCROLLWHEEL   false
#define HAS_LORA          true
#define HAS_WIFI          false   // no Wi-Fi interfaces (docs/13-security.md section 8)
#define HAS_TCP_CLIENT    true    // Reticulum TCP client over the LTE data link (D24)
#define HAS_SD            true
#define HAS_AUDIO         false   // ES8311 path comes later (M5); voice memos are not built (D3)
#define HAS_GPS           true    // u-blox MIA-M10Q
#define HAS_BATTERY_MODEL false   // BQ27220 fuel gauge instead of ADC sense (docs/01 "Other")
#define HAS_MODEM         true    // Bothy telephony module (A6/M3)

// --- Persisted names: Bothy's own, never ratspeak's ratdeck_* (AGENTS.md, docs/11-naming.md) ---
// NVS namespace names are limited to 15 characters.
#define NVS_NS_IDENTITY         "bothy_id"
#define NVS_NS_MSG              "bothy_msg"
#define SD_PATH_ROOT            "/bothy"
#define SD_PATH_CONFIG_DIR      "/bothy/config"
#define SD_PATH_USER_CONFIG     "/bothy/config/user.json"
#define SD_PATH_MESSAGES        "/bothy/messages"
#define SD_PATH_CONTACTS        "/bothy/contacts"
#define SD_PATH_IDENTITY_DIR    "/bothy/identity"
#define SD_PATH_IDENTITY        "/bothy/identity/identity.key"
#define SD_PATH_IMPORT_IDENTITY "/bothy/identity/import.identity"
#define SD_PATH_IMPORT_ID       "/bothy/identity/import.key"
#define SD_PATH_TRANSPORT       "/bothy/transport"
#define SD_PATH_SMS             "/bothy/sms"     // Bothy: SMS store (D14)
#define SD_PATH_TOOLS           "/bothy/tools"   // Bothy: network events and range tests (D45, app/ToolsLog)
#define SD_PATH_POWER           "/bothy/power"   // Bothy: power log (D38, app/PowerLog)

// --- I2C bus: TDeckMaxBoard.h:29-30 ---
#define I2C_SDA       13
#define I2C_SCL       14
#define I2C_FREQUENCY 400000

// --- XL9555 IO expander, I2C 0x20 (TDeckMaxBoard.h:20, 36-46). Must be initialised before LoRa, touch,
// keyboard and modem. Its INT pin is not connected (TDeckMaxBoard.h:33). Reset state: docs/09 Q23.
#define XL9555_ADDR         0x20
#define XL9555_MODEM_EN     0    // P00 6609_EN: HIGH = modem rail (SGM6609 boost)
#define XL9555_LORA_EN      1    // P01: HIGH = SX1262 power
#define XL9555_GPS_EN       2    // P02: HIGH = GPS power
#define XL9555_IMU_1V8_EN   3    // P03: HIGH = BHI260AP 1.8 V rail
#define XL9555_LORA_SEL     4    // P04: HIGH = internal antenna, LOW = external SMA
#define XL9555_MOTOR_EN     5    // P05: HIGH = DRV2605 power
#define XL9555_AMP_EN       6    // P06: HIGH = NS4150B speaker amplifier
#define XL9555_TOUCH_RST    7    // P07: LOW = touch reset
#define XL9555_MODEM_PWRKEY 8    // P10: HIGH = PWRKEY pressed (through an NPN)
#define XL9555_KB_RST       9    // P11: LOW = keyboard reset
#define XL9555_AUDIO_SEL    10   // P12: HIGH = modem audio to speaker, LOW = ES8311

// --- Shared SPI bus: e-paper + microSD + SX1262 (TDeckMaxBoard.h:93-95). One mutex: SharedSPILock. ---
#define SPI_SCK   36
#define SPI_MOSI  33
#define SPI_MISO  47

// --- SX1262 LoRa (S62F module), TDeckMaxBoard.h:120-123; power and antenna through the XL9555 ---
#define LORA_CS    3
#define LORA_RST   4
#define LORA_IRQ   5     // DIO1, RTC-capable wake source
#define LORA_BUSY  6
#define LORA_RXEN  -1
#define LORA_TXEN  -1

#define LORA_HAS_TCXO          true
#define LORA_DIO2_AS_RF_SWITCH true
// DIO3 TCXO at 2.4 V (LilyGO examples setTCXO(2.4), Meck SX126X_DIO3_TCXO_VOLTAGE=2.4f). Register code 0x04 =
// MODE_TCXO_2_4V_6X in src/core/radio/RadioConstants.h:80 and RADIOLIB_SX126X_DIO3_OUTPUT_2_4 in LilyGO's RadioLib
// (lib/RadioLib/src/modules/SX126x/SX126x.h:226). NOT the 1.8 V of the T-Deck Plus.
#define LORA_TCXO_VOLTAGE      0x04
// DC-DC regulator: RadioLib's SX1262::begin() default (useRegulatorLDO = false), used by LilyGO's LoRa examples.
#define LORA_USE_DCDC_REGULATOR true
// OCP 140 mA (Meck variant platformio.ini SX126X_CURRENT_LIMIT=140). Register value = mA / 2.5
// (RadioLib SX126x::setCurrentLimit) = 56 = 0x38.
#define LORA_OCP_TUNED         0x38

// LoRa defaults: owner decision D9 / D16 (docs/16-decision-log.md). Changing them needs the owner (AGENTS.md).
// 868.000 MHz, BW 125 kHz, SF 8, CR 4/5 (ratspeak encodes 4/5 as 5), +22 dBm (above the EU sub-band limit,
// accepted by the owner; adjustable in Settings).
#define LORA_DEFAULT_FREQ      868000000
#define LORA_DEFAULT_BW        125000
#define LORA_DEFAULT_SF        8
#define LORA_DEFAULT_CR        5
#define LORA_DEFAULT_TX_POWER  22
// TODO(A10): ratspeak's default of 18 symbols; confirm the network's preamble with the owner.
#define LORA_DEFAULT_PREAMBLE  18

// --- E-paper GDEQ031T10 / UC8253, TDeckMaxBoard.h:102-108 (used as 240x320 portrait, docs/04) ---
#define EPD_CS     34
#define EPD_DC     35
#define EPD_BUSY   37
#define EPD_RST    9
#define EPD_FRONTLIGHT_PWM 41
#define TFT_WIDTH  240
#define TFT_HEIGHT 320

// --- Keyboard TCA8418, I2C 0x34 (TDeckMaxBoard.h:22, 62-64); reset on XL9555 P11 ---
#define KB_I2C_ADDR       0x34
#define KB_INT            15
#define KB_BACKLIGHT_PWM  42

// --- Touch CST328 / CST3530, I2C 0x1A (TDeckMaxBoard.h:19, 69); reset on XL9555 P07 ---
#define TOUCH_INT         12
#define TOUCH_I2C_ADDR_1  0x1A
#define TOUCH_I2C_ADDR_2  0x1A   // both chips answer on 0x1A; the chip ID tells them apart (docs/09 Q1)

// --- microSD, shares the tray with the SIM (docs/08, inferred) ---
#define SD_CS 48                 // TDeckMaxBoard.h:111

// --- GNSS u-blox MIA-M10Q (TDeckMaxBoard.h:126-128); power on XL9555 P02 ---
#define GPS_RX    2              // module TX -> MCU RX (BOARD_GPS_RXD)
#define GPS_TX    16             // MCU TX -> module RX (BOARD_GPS_TXD)
#define GPS_PPS   1
#define GPS_BAUD  38400          // LilyGO examples/test_GPS/test_GPS.ino:320

// --- Modem A7682E (or A7670G variant), through an RS0104 1.8 V level shifter (TDeckMaxBoard.h:131-135) ---
#define MODEM_UART_RX  11        // modem TXD -> MCU RX
#define MODEM_UART_TX  10        // MCU TX -> modem RXD
#define MODEM_RI       7
#define MODEM_DTR      8
#define MODEM_BAUD     115200

// --- Other I2C devices (TDeckMaxBoard.h:18-26) ---
#define ES8311_I2C_ADDR   0x18
// ES8311 I2S (TDeckMaxBoard.h:86-90). LilyGO's working examples call EspCodec::setPins(mclk, sck, ws, data_out,
// data_in) with (MCLK, SCLK, LRCK, ASDOUT, DSDIN) (examples/ES8311/playWAV/playWAV.ino:31), i.e. the ESP32 transmits on
// the pin named ASDOUT (40) and receives on DSDIN (17). docs/09 Q7: confirmed only if recording returns signal.
#define ES8311_MCLK       38
#define ES8311_SCLK       39
#define ES8311_LRCK       18
#define ES8311_I2S_TX     40   // ESP32 -> codec (LilyGO "ASDOUT")
#define ES8311_I2S_RX     17   // codec -> ESP32 (LilyGO "DSDIN")
#define IMU_I2C_ADDR      0x28
#define IMU_INT           21
#define FUEL_GAUGE_ADDR   0x55   // BQ27220
#define HAPTIC_I2C_ADDR   0x5A   // DRV2605
#define CHARGER_ADDR_SY6970  0x6A
#define CHARGER_ADDR_BQ25896 0x6B  // older boards; detect at runtime

#define BOOT_BUTTON 0

// --- Radio constants shared with ratspeak's driver ---
#define MAX_PACKET_SIZE 255
#define SPI_FREQUENCY   8000000  // SX1262 SPI clock, ratspeak's value
