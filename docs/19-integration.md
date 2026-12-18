# Integration review for Bothy on T-Deck Pro

> [!NOTE]
> **T-Deck Pro · A7682E.** The tester installed Bothy 4.10 on this model and
> reports that everything tried worked except **BT Chat**. A fix is pending.
> This field report predates the build target rename. Check the exact PCB revision
> against the [hardware notes](01-hardware-tdeck-pro.md) before flashing.


[Feature tour](18-feature-tour.md) · [Decision log](16-decision-log.md) · [Hardware plan](09-bringup-and-test-plan.md)

This proposal targets Metro-Olografix/bothy at `b7708ee27be204bd7824125cd44a7bca57dbb702`.
It leaves the Rust tree, partition files and historical decision log intact. The original
radio frequency and transmit power still need a site-specific review before transmission.

## Decisions for maintainers

| Topic | Proposed behavior | Review first |
| --- | --- | --- |
| D24 and D39 | BOTHY_CELLULAR and BOTHY_EMERGENCY_CALL default to 1 independently. The locked emergency panel can request temporary modem power. | Decide separately whether to ship each path. Check locked-screen disclosure and cancellation. |
| Power | Fresh Wi-Fi, modem and LTE data settings default off. Explicit saved choices are retained. | Compare fresh and upgraded devices. An initialized BLE controller may affect sleep current. |
| Reticulum | Require LXMF ratchets for new settings. Keep explicit opt-outs. | Verify old peers, propagation, RRC rooms and reconnection over both transports. |
| Access | Six-digit PIN or passphrase, salted verifier and persistent rate limits. | Measure unlock latency, cancellation, reboot and retry behavior. Short PINs remain exposed to offline guessing. |
| Storage | New SMS and call journals on SD use AES-256-GCM with the key in local NVS. | Legacy plaintext stays readable. Reticulum exports, ordinary files and flash lack equivalent protection. Protect the device and backups. |

No eFuse provisioning or irreversible flash step is part of this proposal. Back up the device
and removable storage before hardware work. Restoring old firmware may leave newer settings,
linked calendar tasks or journals unreadable. Keep matching data backups.

## Read the diff by subsystem

1. Start with `src/boards/tdeckpro/app/FirmwareBackend.cpp`, the board workers and
   `src/ui/Backend.h`. Check feature defaults, resource ownership and cancellation on lock.
2. Follow `src/ui/Shell.cpp`, `Widgets.cpp` and `apps/` for navigation, alerts and application flows.
   Review the editable catalog in `src/ui/i18n/catalog.json`. Run
   `python3 scripts/generate-localizations.py` after changing entries. Keep user text outside TR.
3. Check [ESP-NOW framing](espnow-chat-v1.md), [USB provisioning](usb-configuration-v1.md),
   [RRC interoperability](../tools/rrcd-interop/README.md) and [third-party notices](../THIRD_PARTY_NOTICES.md).
   Review generated fonts and icons separately from authored behavior.

## Build and verification

Follow the [PlatformIO setup](../README.md#build-and-flash) from a clean checkout.
Fetch Codec2, the Bosch RAM image and libssh2 with the listed scripts. The component
manifest pins esp-libhelix-mp3 1.0.3. The alternate local IDF adapter requires a
matching SDK and dependency inputs including --ssh-archive. See its --help.
Keep generated firmware, external archives, device credentials and debug symbols out of Git.

Run from the root with Python 3, CMake and a C++ compiler. The simulator fetches LVGL
8.3.11 unless FETCHCONTENT_SOURCE_DIR_LVGL points to a local checkout.

```sh
python3 scripts/check-localizations.py
python3 scripts/check-pixel-icons.py
python3 scripts/check-packed-ink.py
cmake -S tests/host -B tests/host/build -DBOTHY_SANITIZE=ON
cmake --build tests/host/build -j 4
ctest --test-dir tests/host/build --output-on-failure
cmake -S sim -B sim/build -DBOTHY_HEADLESS_ONLY=ON
cmake --build sim/build -j 4
ctest --test-dir sim/build --output-on-failure
```

The SSH client requires an independently verified OpenSSH SHA256 fingerprint.
The ESP Mbed TLS backend supports ECDSA and RSA-SHA2 host keys here. Ed25519,
key-based user authentication, forwarding and full terminal emulation are outside scope.
Host loopback uses OpenSSL. Repeat on the target before relying on the client.

## Hardware acceptance checklist

- [ ] Repeat clean target builds and inspect flash headroom, heap, largest block and task watermarks under load.
- [ ] Test fresh enrollment and upgrade, wrong PIN backoff, lock during verification, sleep, wake, key lights and reboot. Inspect e-paper ghosting, fonts, language switching and inversion.
- [ ] Verify radio silence, Wi-Fi DHCP/static changes, PPP failover, data counters, GNSS and NTP. Check channel coexistence with BLE and ESP-NOW on two boards. Capture a sanitized backtrace if Bluetooth startup resets recur.
- [ ] With consenting peers test normal calls, SMS, audio routing, interrupted playback, SIM errors and SD removal. Use simulated emergency paths only. Never dial 112 for testing.
- [ ] Check step counts, motion wake, false triggers, cancel and missing position with test recipients. Measure sleep current with radios on and off.
- [ ] Exercise alarms across mute, sleep, reboot, time changes, absent SD and an active call. Check fallback audio, snooze, dismissal and volume restoration.
- [ ] Verify SSH pin rejection before password transmission, reconnect, cancellation and memory use over Wi-Fi and LTE. Check USB timeout, lock and malformed input.
- [ ] Confirm licensing and provenance for assets and dependencies before any binary distribution. Keep this contribution source-only.
