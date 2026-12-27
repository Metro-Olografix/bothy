# 07 — Cellular context: Italy (as of 2026-11)

- **3G is (almost) gone**: Vodafone completed its 3G switch-off in Feb 2021, TIM on 15 Oct 2022; WindTre and Iliad
  were the remaining ones (Money.it). Irrelevant for A7682E anyway (no WCDMA bands on this module).
- **2G is still on**: all major operators (TIM, Vodafone, WindTre, Iliad) and MVNOs still use 2G to support voice
  services; it is kept for M2M devices and voice coverage in mountain/rural areas (Segugio, SmartWorld).
  Switch-off horizon: "around 2030" in Italy; Vodafone planned 2030–2031; one operator's revised plan (TuttoAndroid,
  Aug 2026) mentions 2G off in 2028 and 3G in 2030. France is switching off 2G during 2026.
- Implication: today A7682E voice works through **CSFB to GSM 900/1800** even without VoLTE; long-term, **VoLTE is
  required**. See `02-modem-a7682e.md` → VoLTE/IMS (TIM Italy config exists in SIMCom's IMS XML example).
- Network moves in 2026: CoopVoce now entirely on Fastweb + Vodafone network; PosteMobile migrating from Vodafone to
  TIM from 23 Feb 2026. Use the **MCC-MNC of the host network** (TIM 222-01, Vodafone 222-10, WindTre 222-88,
  Iliad 222-50) when thinking about IMS configs.
- Avoid **M2M SIMs** for voice: a forum report shows an Iliad Italy M2M SIM with no IMS/VoLTE registration.
- Legal reminder (not legal advice): the device is sold as a dev kit; check CE/RED implications if you ever
  distribute modified radio firmware. The A7682E has a CE certificate (2024) in the LilyGO repo.

## LoRa regulatory reminder (EU868, ETSI EN 300 220 — verify current rules)

Typical sub-band limits: 868.0–868.6 MHz 25 mW ERP / 1 % duty cycle; 869.4–869.65 MHz 500 mW ERP / 10 % duty cycle.
ratspeak's default 17 dBm and LilyGO's +22 dBm examples may exceed limits depending on frequency/antenna gain.
Align with the network's chosen frequency plan.

**Owner decision D9 (2026-11-25):** Bothy defaults to the network's parameters, 868.000 MHz, BW 125 kHz, SF 8, CR 4/5,
and **+22 dBm** (SX1262 maximum). The owner was told that this exceeds the 25 mW ERP limit of the 868.0–868.6 MHz
sub-band and chose it anyway; the TX power stays adjustable in Settings.

**40C3 profile (D46, 2026-12-27):** 869.475 MHz, BW 125 kHz spans 869.4125–869.5375 MHz, inside the 869.4–869.65 MHz
sub-band (500 mW ERP, 10 % duty cycle): +22 dBm (~160 mW conducted) is below that limit with the usual antennas.

**Correction (D16, 2026-11-25):** the owner confirmed 868.000 MHz as the network's centre frequency. With BW 125 kHz
the channel spans 867.9375–868.0625 MHz, so it is not inside the 868.0–868.6 MHz sub-band: half of it lies below
868.0 MHz, in the adjacent range whose limits have to be read separately (verify the current rules; not checked in
this research). The duty-cycle limit is a regulatory limit on use and applies to private use as well; ratspeak's
core caps announce airtime at 2 %, which is above the 1 % of the 868.0–868.6 MHz sub-band.
