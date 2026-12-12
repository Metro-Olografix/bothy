# 12 — Sources (all consulted 2026-11-25)

## Repositories (pinned commits analysed — `scripts/fetch-references.sh` clones exactly these)

| Repo | Commit | Date | What was used |
|---|---|---|---|
| https://github.com/Xinyuan-LilyGO/T-Deck-MAX | 64a94511ce8180d8b9fe9a755d48f5b24d874fa9 | 2026-11-19 | README, docs/pinmap.md, docs/A7682E_vs_A7670G.md, docs/info.md, lib/TDeckMaxBoard, examples (factory, LoRa, A7682E, Elink_paper), lib/GxEPD2, platformio.ini, boards/T-Deck-Pro.json, hardware/ (schematics, datasheets, SIMCom manuals), case/ STLs |
| https://github.com/ratspeak/ratspeak-handheld | 2e91b8edf0698207e825b3d1d017ec196f2cf5a4 | 2026-11-21 | README, LICENSE, platformio.ini, src/boards/tdeck, src/core, protocol/ |
| https://github.com/attermann/microReticulum | 5dd9af9c0559271c0efba97ed24cf4d8600c90a6 | 2026-11-10 | README (roadmap, limitations), CHANGELOG, test_interop, LICENSE |
| https://github.com/ratspeak/ratdeck | 405814e9766819e200e502d3d3b659bbb201333c | 2026-11-02 | README, LICENSE (AGPL) |
| https://github.com/pelgraine/Meck | 9606b4202786490e872ab9f469c33cfb631450b3 | 2026-10-18 | variants/lilygo_tdeck_max, ModemManager.cpp, license.txt, guides |
| https://github.com/espressif/esp-protocols | c789aebbb27a29bcf98fdce277100220221755c2 | 2026-12-08 | components/esp_modem: esp_modem_cmux.cpp (27.010 constants, FCS, frame layouts), esp_modem_netif.cpp (PPP netif glue), esp_modem_command_library.cpp (ATD*99#), test/README (A76xx notes); followed, not copied (D24) |

## Key documents inside the LilyGO repo

- `hardware/T-Deck Pro Max V0.1 25-09-11/T-Deck Pro Max V0.1 25-09-11.pdf` (schematic, 8 pages)
- `hardware/T-Deck Max A7670G V0.1.PDF` (A7670G board variant)
- `hardware/A7682E_Hardware_Design_V1.05.pdf` (current consumption Table 35, VDD_EXT, sleep)
- `hardware/A76XX_series/A76XX_Series_AT_Command_Manual_V1.09.pdf` (CSCLK, CFGRI, CNMI, CNMP, CSDVC, CMUX, CUSD/IMS note)
- `hardware/A76XX_series/A76XX Series_Sleep Mode_Application Note_V1.03.pdf`
- `hardware/A76XX_series/A76XX Series_IMS XML File Update_Application Note_V1.00.pdf` (VoLTE, TIM_IT example)
- `hardware/A76XX_series/A76XX Series_Audio_Application Note_V1.03.pdf`
- `hardware/A76XX_series/A011_A7682M7 Firmware Release Note.pdf`
- `hardware/S62F_Lora.pdf` (SX1262 module: TCXO, currents)
- `hardware/GDEQ031T10.pdf`, `hardware/UC8253.pdf`, `hardware/tca8418.pdf`, `hardware/drv2605.pdf`,
  `hardware/ES8311.DS.pdf`, `hardware/ES8311.user.Guide.pdf`, `hardware/SKY13453-385LF_202830G.pdf`,
  `hardware/touch-CST328_V2.2.pdf`, `hardware/MIA-M10Q_DataSheet_UBX-22015849.pdf`, `hardware/Comparison .jpg`

## Web pages

- LilyGO store: https://lilygo.cc/products/t-deck-max
- LilyGO wiki T-Deck Max: https://wiki.lilygo.cc/products/t-deck-series/t-deck-max/ (+ quick-start.html)
- LilyGO wiki T-Deck Pro: https://wiki.lilygo.cc/products/t-deck-series/t-deck-pro/
- LilyGO T-Deck-Pro repo: https://github.com/Xinyuan-LilyGO/T-Deck-Pro
- Tindie: https://www.tindie.com/products/lilygo/lilygo-t-deck-max-handheld-terminal/
- Ameridroid: https://ameridroid.com/products/t-deck-max
- Hubtronics (868 MHz H807): https://hubtronics.in/ttgo/t-deck-max-h807
- Liliputing: https://liliputing.com/lilygo-t-deck-max-is-an-upgraded-mobile-dev-kit-with-an-e-ink-screen-qwerty-keyboard-and-4g-lte/
- Notebookcheck: https://www.notebookcheck.net/T-Deck-Max-110-e-ink-smartphone-connects-for-free.1304216.0.html
- CNX Software (T-Deck Pro): https://www.cnx-software.com/2025/04/03/lilygo-t-deck-pro-esp32-s3-lora-messenger-e-paper-touch-display-keyboard-and-4g-lte-or-audio-codec-option/
- Meck wiki: https://github.com/pelgraine/Meck/wiki ; release discussion: https://github.com/pelgraine/Meck/discussions/26
- MatterMesh OS: https://gitee.com/Rockbase-iot/mattermesh-os , https://mattermeshos.com
- Ratdeck (lavaforge mirror): https://lavaforge.org/Reticulum-Things/ratdeck ; rsDeck: https://github.com/ratspeak/rsDeck
- Trail Mate Reticulum page: https://github.com/vicliu624/trail-mate/wiki/4.1-Reticulum,-LXMF-and-RNode-Bridge
- Pyxis: https://github.com/torlando-tech/pyxis
- Reticulum T-Deck standalone discussion: https://github.com/markqvist/Reticulum/discussions/501
- RNode firmware 1.76 (T-Deck support): https://newreleases.io/project/github/markqvist/RNode_Firmware/release/1.76
- Reticulum-Community org (microReticulum_Firmware, RNode CE forks): https://github.com/Reticulum-Community
- reticulum-mcu: https://github.com/attermann/reticulum-mcu
- awesome-reticulum: https://github.com/lorien/awesome-reticulum
- Meshtastic T-Deck docs: https://meshtastic.org/docs/hardware/devices/lilygo/tdeck
- esp_modem (CMUX/PPP): https://docs.espressif.com/projects/esp-protocols/esp_modem/docs/latest/README.html
- 3-in-2 combo connectors (JAE ST19): https://www.mouser.in/new/jae-electronics/jae-st19-card-connector/
- Italy 2G/3G: https://tariffe.segugio.it/news-tariffe/addio-al-2g-quali-sono-i-piani-per-il-futuro-della-rete-mobile-00046341.aspx ,
  https://www.smartworld.it/news/spegnimento-reti-2g-3g-europa-italia.html ,
  https://www.tuttoandroid.net/news/2026/08/17/europa-reti-4g-5g-1167834/ ,
  https://www.money.it/questi-telefoni-smetteranno-funzionare-prossimo-anno-colpa-3g ,
  https://www.tim.it/assistenza/info-consumatori/news/2021/dismissione-rete-3g
- Iliad M2M VoLTE report: https://forums.quectel.com/t/eg915u-eu-voice-calls-failing-with-iliad-italy-m2m-sim-works-only-with-standard-pdp-fails-with-quectel-stack/55341

## Voice notes (D21, consulted 2026-11-25)

- Codec2 by David Rowe, https://github.com/drowe67/codec2 at `310777b1c6f1af0bc7c72f5b32f80f6fd9136962` (main,
  2026-03-17, after 1.2.0), LGPL-2.1; its kiss_fft files are BSD-3-Clause. Fetched and codebooks generated by
  `scripts/fetch-codec2.sh` into `third_party/` (not committed). Only the 700C mode is built (`src/audio/codec2.cmake`).

## Cell broadcast / public warnings (consulted 2026-11-25, for D19)

- 3GPP TS 23.041 V18.2.0 (ETSI TS 123 041 V18.2.0, 2023-10), §9.4.1.2 page format, §9.4.1.2.2 Message Identifier
  table: https://etsi.org/deliver/etsi_TS/123000_123099/123041/18.02.00_60/ts_123041v180200p.pdf
- ETSI TS 102 900 V1.3.1 (2019-02), EU-ALERT using the Cell Broadcast Service, §5.1 languages, §5.2.1 Table 1:
  https://www.etsi.org/deliver/etsi_ts/102900_102999/102900/01.03.01_60/ts_102900v010301p.pdf
- IT-alert, how it works: https://www.it-alert.it/en/how-it-works/ (no message identifiers published there)
Local copies only under `.pio/etsi/` (not committed).

## Licenses to respect

| Code | License |
|---|---|
| ratspeak-handheld | Reticulum License (MIT + no-harm + no-AI-training-dataset clauses) |
| microReticulum | Apache-2.0 |
| Ratdeck/rsDeck | AGPL-3.0-or-later |
| RNode Firmware / CE | GPL-3.0 |
| Meck | MIT |
| esp-protocols / esp_modem | Apache-2.0 (Bothy's ModemCmux and DataLink follow its structure; no code copied) |
| LilyGO T-Deck-MAX | LICENSE.txt contains an MIT text (Adafruit copyright line) — clarify before copying large parts |
| mautrix bridges (gateway only, `15`) | AGPL-3.0 — server-side, never linked into the firmware |
| libsignal (not used on device) | AGPL-3.0 |
| matrix-lxmf, LXMF-Tools (gateway candidates) | not checked yet (Q21) |
| SIMCom PDFs | proprietary, "copying forbidden without authority" → **do not commit them to the Bothy repo**; fetch locally |

## LTE data, apps and messengers (consulted 2026-11-25, see `14` and `15`)

- A76XX AT Command Manual V1.09 (local text `references/_txt/`): `AT+CMUX` §10.2.8, `AT+CSSLCFG` sslversion values,
  `AT+CGDCONT` §5.2.5. A7682E Hardware Design V1.05 Table 35 (LTE data currents).
- esp_modem docs (CMUX/PPP, A76xx notes): https://docs.espressif.com/projects/esp-protocols/esp_modem/docs/latest/README.html ;
  component: https://components.espressif.com/components/espressif/esp_modem ;
  A7670 PPPoS gist: https://gist.github.com/diplfranzhoepfinger/44aa433829e36bc7266f11f1e7fc5ab2
- Espressif elf_loader: https://components.espressif.com/components/espressif/elf_loader/
- Telegram API terms: https://core.telegram.org/api/terms ; api_id: https://core.telegram.org/api/obtaining_api_id ;
  TDLib: https://core.telegram.org/tdlib/getting-started
- Signal: libsignal https://github.com/SignalApp/libsignal-client ; signal-cli linking
  https://github.com/AsamK/signal-cli/wiki/Linking-other-devices-(Provisioning) ; third-party client stance
  (community discussion only): https://discuss.grapheneos.org/d/37-mollyim
- WhatsApp: third-party client bans (2019) https://techcrunch.com/?p=1128480 ; multi-device
  https://blog.whatsapp.com/one-whatsapp-account-now-across-multiple-phones ; linked-device inactivity (news)
  https://gulfnews.com/lifestyle/your-whatsapp-could-still-be-linked-to-a-device-you-dont-use-or-dont-own-heres-how-to-check-1.500694345
- mautrix releases: https://mau.fi/blog/2026-04-mautrix-release/ , https://mau.fi/blog/posts/2026-08-16-mautrix-release.md ;
  docs https://docs.mau.fi/bridges/toc.html
- Matrix↔LXMF bridges: https://git.rns.moscow/deuxyeux/matrix-lxmf ;
  LXMF-Tools https://git.quad4.io/Reticulum/LXMF-Tools/src/branch/main/lxmf_bridge_telegram/README.md

## Security (consulted 2026-11-25, see `13-security.md`)

ESP32-S3 / ESP-IDF (stable docs = IDF v6.1.1 at the time):
- Secure Boot v2: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/security/secure-boot-v2.html
- Flash encryption: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/security/flash-encryption.html
- Enablement workflows: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/security/security-features-enablement-workflows.html
- NVS encryption: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/storage/nvs_encryption.html
- HMAC: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/hmac.html ;
  DS: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/ds.html
- eFuse: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/efuse.html
- Random: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/random.html
- External RAM (PSRAM encryption): https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/external-ram.html
- OTA / anti-rollback: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/ota.html
- Bootloader Kconfig: https://github.com/espressif/esp-idf/blob/master/components/bootloader/Kconfig.projbuild
- soc_caps (S3): https://github.com/espressif/esp-idf/blob/master/components/soc/esp32s3/include/soc/soc_caps.h
- Memory protection on IDF 4.4 vs master: https://github.com/espressif/esp-idf/blob/release/v4.4/components/esp_system/Kconfig
- Privilege separation (beta): https://github.com/espressif/esp-privilege-separation
- Advisories: AR2026-005 (S3 AES key recovery via voltage FI) https://documentation.espressif.com/AR2026-005_Security_Advisory_Concerning_AES_Key_Recovery_Using_Voltage_Fault_Injection_on%20ESP32-S3_EN.pdf ;
  AR2023-007 (C3/C6 CPA+FI) https://documentation.espressif.com/AR2023-007%20Security%20Advisory%20Concerning%20Bypassing%20Secure%20Boot%20and%20Flash%20Encryption%20using%20CPA%20and%20FI%20attack%20on%20ESP32-C3%20and%20ESP32-C6%20EN.html ;
  AR2023-005 (ESP32 EMFI) https://documentation.espressif.com/AR2023-005%20Security%20Advisory%20Concerning%20Bypassing%20Secure%20Boot%20and%20Flash%20Encryption%20Using%20EMFI%20EN.pdf ;
  AR2025-004 (BT HCI, original ESP32 only) https://documentation.espressif.com/AR2025-004_Security_Advisory_Follow-Up_Updates_and_Fixes_Regarding_ESP32_Undocumented_Bluetooth_Commands_en.html ;
  AR2022-004 (S3 USB download eFuses) https://documentation.espressif.com/AR2022-004%20Security%20Advisory%20for%20USB_OTG%20%26%20USB_Serial_JTAG%20Download%20Functions%20of%20ESP32-S3%20Series%20Products%20EN.pdf ;
  AR2022-006 (eFuse programming) https://documentation.espressif.com/AR2022-006%20Optimization%20of%20eFuse%20Programming.pdf ;
  AR2024-008 (IDF 4.4 EOL) https://documentation.espressif.com/AR2024-008%20End-of-Life%20Advisory%20for%20ESP-IDF%20v4.4%20Release%20Branch%20EN.html
- Toolchain: https://github.com/platformio/platform-espressif32/releases/tag/v6.7.0 ,
  https://github.com/platformio/platform-espressif32/releases/tag/v8.0.0 , https://github.com/pioarduino/platform-espressif32/releases ,
  https://github.com/espressif/arduino-esp32/releases , https://docs.espressif.com/projects/arduino-esp32/en/latest/esp-idf_component.html ,
  PlatformIO forum (SB/FE with Arduino): https://community.platformio.org/t/issues-enabling-secure-boot-and-flash-encryption-on-esp32-s3-with-platform-io-arduino-framework/47891

Reticulum / LXMF (shallow clones read in a scratch dir, not pinned in `fetch-references.sh`):
- RNS master f55c0c6 (1.6.1): Identity/Destination/Link/Token/Transport sources, `Changelog.md` (1.6.x stamps), `AGENTS.md`
- LXMF 7dfc835 (1.3.1); rsReticulumLite cc28bcf, rsLXMFLite c1a352b (commits pinned by ratspeak)
- Link forward secrecy history: https://github.com/markqvist/Reticulum/discussions/103
- Informal source-privacy analysis: https://codeberg.org/MarSik/reticulum-audit/src/branch/main/reticulum-source-privacy-flaw.md

Cellular:
- SIMCom SIM7600G AT+CSHELL root shell (CVE-2025-26412): https://sec-consult.com/vulnerability-lab/advisory/undocumented-root-shell-access-on-simcom-modem/
- ASR CVE-2024-32631: https://cvefeed.io/vuln/detail/CVE-2024-32631 ; CVE-2024-32634: https://nvd.nist.gov/vuln/detail/CVE-2024-32634
- Telit Cinterion SMS RCE: https://www.bleepingcomputer.com/news/security/widely-used-telit-cinterion-modems-open-to-sms-takeover-attacks/
- oFono parser CVEs: https://www.rapid7.com/db/vulnerabilities/cve-2023-4233/ , https://www.zerodayinitiative.com/advisories/ZDI-24-1087 , https://osv.dev/vulnerability/CVE-2024-7539
- 5GMap (Italian operators, null ciphering): https://dl.ifip.org/db/conf/wons/wons2024/1570975812.pdf
- ReVoLTE: https://www.usenix.org/conference/usenixsecurity20/presentation/rupprecht ; SigOver: https://www.usenix.net/system/files/sec19-yang-hojoon.pdf ;
  ToRPEDO: https://ndss-symposium.org/ndss-paper/privacy-attacks-to-the-4g-and-5g-cellular-paging-protocols-using-side-channel-information
- Android 2G toggle / cellular security: https://security.googleblog.com/2023/08/android-14-introduces-first-of-its-kind.html ,
  https://source.android.com/docs/security/features/cellular-security/mobile-network-security
- Rayhunter heuristics: https://efforg.github.io/rayhunter/heuristics.html ; SnoopSnitch: https://opensource.srlabs.de/projects/snoopsnitch
- Silent SMS (Germany 2025): https://cybernews.com/tech/germany-silent-sms/ ; Simjacker/WIBattack: https://securityaffairs.com/91800/hacking/wibattack-sim-attack.html
- AGCOM anti-spoofing filters: https://www.punto-informatico.it/telemarketing-filtro-chiamate-mobile-19-novembre/
- IT-alert (cell broadcast): https://www.it-alert.it/en/how-it-works/

## Power (consulted 2026-12-12, see `03-power-and-sleep.md`)

- ESP32-S3 Series Datasheet v2.2, section 5.6.2 (current in modem-sleep per CPU clock, light sleep, deep sleep):
  https://www.espressif.com/sites/default/files/documentation/esp32-s3_datasheet_en.pdf
- ESP-IDF 5.5.6 sources as installed by PlatformIO (`esp_pm/pm_impl.c`, `esp_hw_support/sleep_modes.c`,
  `sleep_gpio.c`, `sleep_console.c`, `port/esp32s3/rtc_clk.c`, `esp_driver_gpio/src/gpio.c`, `esp_driver_i2c`,
  `esp_driver_i2s`, `esp_driver_ledc`) and Arduino core 3.3.13 (`esp32-hal-gpio.c`, `esp32-hal-uart.c`,
  `esp32-hal-ledc.c`): file and line in `03`.
- Semtech SX1261/2 datasheet rev 1.2, table 3-5 (RX current) and section 13.1.7 (SetRxDutyCycle):
  https://files.waveshare.com/upload/e/e1/DS_SX1261-2_V1.2.pdf
- RNode firmware, preamble length (`Config.h` `LORA_PREAMBLE_SYMBOLS_MIN 18`):
  https://github.com/markqvist/RNode_Firmware/blob/56775c51b60a6190242e324c210997dcc7637e53/Config.h
- RadioLib, the rule for RX duty cycling against the sender's preamble (`PhysicalLayer.cpp` `startReceiveDutyCycleAuto`):
  https://github.com/jgromes/RadioLib/blob/ae44c00d62e204d417daa50d97f276f88d73c002/src/protocols/PhysicalLayer/PhysicalLayer.cpp
- TI BQ25896 datasheet SLUSC76C (EN_HIZ, REG00 bit 7; section 9.2.3.1): https://www.ti.com/lit/ds/symlink/bq25896.pdf ;
  SY6970 datasheet and `PowersSY6970` (`enterHizMode`) in XPowersLib: https://github.com/lewisxhe/XPowersLib
- Hynitron CST66xx Application Note V1.01 (work modes, LP scan), in the LilyGO repo: `hardware/touch_CST66xx_Application Note_en_V1.01.pdf`
- Bosch BHI260AP datasheet BST-BHI260AP-DS000 rev 1.1, table 115:
  https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bhi260ap-ds000.pdf
- Espressif `esp_codec_dev` ES8311 driver, `es8311_suspend` (in LilyGO's `lib/esp_codec_dev/device/es8311/es8311.c`).
- microSD idle current, measurements on nine cards: https://neurotechhub.wustl.edu/?p=1727 ; SanDisk microSD OEM
  product manual rev 3.1 (sleep current): https://cdn-shop.adafruit.com/product-files/1294/P1294+C11713-001SDSDQM-008G-Z35+%281%29.pdf
- SIMCom A76XX AT Command Manual V1.09, 10.2.10 `AT+CFGRI` and 10.2.11 `AT+CURCD`; Sleep Mode Application Note V1.03,
  3.2 (RI timing): `references/_txt/`.
