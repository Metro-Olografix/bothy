# 05 — Reticulum on the ESP32-S3: stacks compared and porting plan

No firmware runs Reticulum on the T-Deck Max as of 2026-11-25. Below: every MCU-side option found, then the
recommended porting path.

## Candidates

### ratspeak-handheld — RECOMMENDED BASE
- Repo: `github.com/ratspeak/ratspeak-handheld` @ `2e91b8ed` (2026-11-21). Release **v2.3.5 beta**.
  Successor of Ratdeck/rsDeck (deprecated). Docs: docs.ratspeak.org (handheld guide, flashing guide).
- **License: "Reticulum License"** (Ratspeak LLC 2026) = MIT text plus two conditions: (1) not used in systems
  designed to purposefully harm humans; (2) not used directly or indirectly to create AI/ML training datasets.
  Keep the notice in all copies. (Bothy as a fork inherits these terms for the forked code.)
- Devices: T-Deck **Plus** (standalone + RNode), T-Pager SX1262 (standalone + RNode), Cardputer Adv (+Cap LoRa-1262),
  Elecrow ThinkNode M9 (standalone). **Not T-Deck Pro/Max.**
- Protocol core: **Rust** (`rsReticulumLite` + `rsLXMFLite`) in `protocol/`, prebuilt static libs
  `protocol/prebuilt/xtensa-esp32s3/{small,micro}/libratspeak_protocol.a` linked via `-lratspeak_protocol`;
  rebuilt with `protocol/build-xtensa.sh` (offline, pinned toolchain, target `xtensa-esp32s3-none-elf`, profile `xtensa`).
  Profiles: SMALL (node state in PSRAM) for tdeck/tpager; MICRO (≤32 KB, internal heap) for cardputer.
  Use **SMALL** for the Max. Includes ratchets (`RustRatchetStore`, `ratchet_tests.rs`), LXMF (`lxmf.rs`), relay.
- Features: LXMF messaging over LoRa/WiFi, contacts, peer discovery, delivery status, **propagation node support**
  (AUTO/MANUAL node selection, delivery AUTO/ALWAYS, sync every ~30 min on LoRa), **voice messages ≤15 s**
  (T-Deck/T-Pager/Cardputer), SD message store, identity backup, RNode mode (`vendor/rnode_firmware`) over USB/BLE,
  launcher to choose Standalone vs RNode at boot. No live calls, no hub/channels yet.
- Security-relevant findings (code @ 2e91b8ed, checked 2026-11-25, details in `13-security.md` §6–§8): identity key
  stored in **plaintext** on LittleFS and mirrored to NVS; messages plaintext JSON; `esp_random()` used without
  `bootloader_random_enable()` (pseudo-random with RF off); **IFAC implemented in the Rust core but not wired** in
  the firmware; **ratchets always on but never enforced**; unauthenticated USB diagnostic console always compiled;
  no lock screen; no RNS 1.6 destination stamps in the announce builder.
- **License caveat (`NOTICE`): rsLXST (voice memos) is non-commercial, "no derivatives or use outside Ratspeak".**
  `protocol/Cargo.toml` depends on it unconditionally → rebuild the core without LXST for Bothy, or get a licence.
  **Verified 2026-11-25:** the prebuilt `small/libratspeak_protocol.a` contains LXST code (645 strings matching
  `lxst`/`codec2`, e.g. `lxst_embedded::codec2::Codec2PacketCodec`). Owner decision D3: rebuild without LXST.
- Build: PlatformIO, `platform = espressif32@6.7.0`, **framework = arduino**, gnu++17 with exceptions,
  `lovyan03/LovyanGFX@1.1.16`, `lvgl/lvgl@8.3.11`, ArduinoJson 7.4.3; `STORAGE_DEFERRED_IO=1`;
  `DEVICE_SERVICE_TASK=1` (dedicated service task; `*_cooperative` envs for debugging); pre/post scripts in `tools/`
  (`check_build_identity.py`, wifi/hwcdc patches, `merge_firmware.py`). Partitions `partitions/standalone-16mb.csv`.
- Layout: `src/core/` (protocol FFI, reticulum, transport {LoRaInterface, TCPClientInterface, WiFiInterface,
  RnsAutoInterface}, radio {SX1262 own driver, LR1110, presets/timing}, hal {SharedSPIBus, GPSManager, TouchInput,
  NMEAParser}, storage, history, voice, ui, runtime, diagnostics), `src/ui/lvgl` and `src/ui/canvas`,
  `src/boards/<board>/` {main.cpp, config/BoardConfig.h, hal/, input/, audio/, platform/}.
- `BoardConfig.h` contract (T-Deck Plus example): identity/branding macros, `HAS_*` feature flags, persisted NVS/SD
  names (**"NEVER rename — existing user data depends on them"** — give Bothy its own namespaces), radio pins and
  `LORA_HAS_TCXO`, `LORA_DIO2_AS_RF_SWITCH`, `LORA_TCXO_VOLTAGE` (code, e.g. `0x02` = 1.8 V), `LORA_USE_DCDC_REGULATOR`,
  `LORA_OCP_TUNED`, defaults (`LORA_DEFAULT_FREQ/BW/SF/CR/TX_POWER/PREAMBLE`), SPI pins, display, keyboard, I2C, touch.
- Radio defaults: preset **Medium Fast** = BW 250 kHz, SF 9, CR 4/5 (`5`), TX 17 dBm, preamble 18 symbols;
  region Europe EU868 → **868.000 MHz**. Must match the owner's network parameters — confirm with the network.

### microReticulum (C++) — ALTERNATIVE / REFERENCE

Upstream status (RNS README, checked 2026-11-25): one of only two implementations listed under
"Community Implementations" (the other is Reticulum-Go); ratspeak is not listed. See `13-security.md` §8.

- Repo `github.com/attermann/microReticulum` @ `5dd9af9c` (2026-11-10), v0.5.1+. **License Apache-2.0.**
- Library only (not an app). Deps: rweather/Crypto, ArduinoJson, MsgPack. PlatformIO + CMake.
- Implemented: Identity, Destination, Packet, announces, Ed25519/X25519, AES-128/256-CBC, HKDF, HMAC, Fernet tokens,
  Transport (path finding, links, resources), packet proofs, Link, Resource, persistence (microStore Bitcask-style
  path table), IFAC, provisioning, PSRAM allocators (`RNS_PSRAM_ALLOCATOR`, TLSF pools).
- **Not implemented: Ratchets** (parses ratchet announces only), **Channel and Buffer**. **No LXMF** (write your own).
- Interop: `test_interop/` — packet, link lifecycle, request/response, resource transfer: **all PASS vs Python RNS 1.2.9**.
- Divergences from Python reference in v0.5.1: link proof timeouts trigger neighbor probe; UNRESPONSIVE path replacement.
- Apps on top: `microReticulum_Firmware` (RNode firmware fork with a standalone transport node),
  `reticulum-mcu` (WIP LoRa repeater), Pyxis (below), `winter-wren` (small ESP32 project).

### Ratdeck / rsDeck — DEPRECATED
- `github.com/ratspeak/ratdeck` / `ratspeak/rsDeck`, T-Deck Plus only, **AGPL-3.0-or-later**, deprecated in favour of
  ratspeak-handheld. Useful only as history.

### Trail Mate (vicliu624/trail-mate)
- Self-contained Reticulum terminal with a "stable Reticulum/LXMF product subset", **not equivalent to Python RNS**.
- Supports announces, path requests, proofs, links, resources, LXMF delivery; multi-hop forwarding; not a propagation
  server (`service_enabled` false by default).
- Interfaces: one IntegratedLoRaInterface, one AutoInterface, up to three TCPClientInterface, config in
  `/trailmate/reticulum/config.json` on SD. IFAC only on manual TCP (LoRa/Auto IFAC pending). NomadNet browsing limited
  (small static Micron pages, ≤4096 B body, ≤32 links). Audio calls over Wi-Fi only (Sideband/MeshChat profile).
  Device list not confirmed for Pro/Max.

### Pyxis (torlando-tech/pyxis)
- LXMF + LXST client firmware for the original T-Deck on a heavily modified microReticulum fork. "Very much WIP".

### RNode firmware
- Upstream `markqvist/RNode_Firmware` 1.76 added T-Deck support (original T-Deck), also T-Beam Supreme, T3S3, RAK4631.
- Community Edition `liberatedsystems/RNode_Firmware_CE` (GPL-3.0). Neither lists T-Deck Pro/Max.
- RNode mode makes the device a radio for Sideband/MeshChat/rnsd over USB/BLE — not standalone.

### Others (non-MCU or other languages)
Reticulum-rs (BeechatNetworkSystems), reticulum-zig, LXMF-rs (FreeTAKTeam; crates lxmf, lxmf-sdk,
rns-embedded-core/runtime, reticulum-rs-*), "awesome-reticulum" list for more.

## Interop notes for joining the owner's LoRa network

- All nodes on a LoRa segment must share **frequency, bandwidth, spreading factor** (coding rate travels in the header; TX
  power need not match). The receiver's preamble must be at least as long as the sender's: RNodes use 24 ms, so 24 symbols at
  SF 7 / 125 kHz (D47).
  Get the network's RNode parameters and set Bothy's defaults accordingly.
- Reticulum on LoRa is **not** interoperable with Meshtastic or MeshCore.
- Python LXMF clients announce ratchets. With ratspeak's Rust core ratchets are supported. With microReticulum (no
  ratchets) you lose forward secrecy, and destinations that **enforce** ratchets would reject you — verify against the
  network's settings before choosing microReticulum.
- **RNS 1.6.2 will drop unstamped announces, path requests and link requests by default** (Bothy: path requests are
  stamped since 2026-12-08 and announces since 2026-12-24, D44, see "Announce stamp"; link requests
  since 2026-12-27, D47, `LinkKeyStamp.h`) (RNS Changelog, 1.6.x phased transition). The MCU stack must emit network stamps before the owner's network upgrades.
- (2026-12-08: the owner's network, as heard from the device, uses **no IFAC**; D8 stays the owner's call.)
- If the network uses IFAC (interface access codes) on LoRa, check the stack supports IFAC on the LoRa interface
  (microReticulum: yes; Trail Mate: pending; ratspeak: implemented in rns-lite-core and byte-identical to Python RNS
  1.6.1, but not exposed in the C ABI nor wired in the firmware: `tools/interop` rows IFAC-0..7, 2026-11-25).
- Test early against a real Python `rnsd` + Sideband/NomadNet on the same radio parameters.

## Porting plan: ratspeak-handheld → `src/boards/tdeckmax`

**Update 2026-11-25 (D23):** Bothy is no longer a fork. It keeps `protocol/` and `src/core/` from ratspeak-handheld
2e91b8ed and drops the rest; the steps below remain the plan for the parts Bothy uses.

1. New PlatformIO env `tdeckmax` extending `lvgl16_base`, **`board_build.arduino.memory_type = qio_qspi`**,
   flash QIO 80 MHz, `-DBOTHY_TDECKMAX=1`, `DISPLAY_WIDTH=240`, `DISPLAY_HEIGHT=320` (portrait) — decide orientation,
   `build_src_filter = +<core/> +<ui/lvgl/> +<boards/tdeckmax/>`, `${protocol_small.build_flags}`, `DEVICE_SERVICE_TASK=1`.
   Add `GxEPD2` (version shipped in LilyGO repo or upstream), XL9555 driver (LilyGO uses `ExtensionIOXL9555` from
   SensorLib), Adafruit TCA8418, Adafruit DRV2605, BQ27220 and XPowersLib/SY6970 driver, HynTouch.
2. `config/BoardConfig.h`: Bothy identity + **new NVS/SD namespaces** (e.g. `bothy_id`, `/bothy/...`);
   SX1262 pins CS 3, IRQ 5, RST 4, BUSY 6; `LORA_HAS_TCXO true`, **TCXO 2.4 V** (find the ratspeak code for 2.4 V —
   SX126x `SetDIO3AsTCXOCtrl` voltage codes: 0x00 1.6 V, 0x01 1.7 V, 0x02 1.8 V, 0x03 2.2 V, 0x04 2.4 V, 0x05 2.7 V,
   0x06 3.0 V, 0x07 3.3 V — verify against the SX1262 datasheet), `LORA_DIO2_AS_RF_SWITCH true`, OCP for 140 mA,
   EU868 defaults; SPI 36/47/33; I2C 13/14.
3. `hal/Power`: XL9555 bring-up **first** (LoRa rail P01 HIGH, LORA_SEL P04 HIGH, touch/keyboard reset release,
   GPS/IMU rails as needed), battery via BQ27220, charger detect 0x6A/0x6B.
4. `hal/Display`: LVGL flush → GxEPD2 1-bit buffer, refresh policy, `SharedSPILock` around transfers, busy callback.
5. `hal/Keyboard`: TCA8418 + keymap (start from Meck `TCA8418Keyboard.h`); no trackball → focus navigation by keys
   and touch; map the 3 touch keys (done: configurable, Settings > Touch keys, 2026-12-08).
6. `audio/`: ES8311 (I2S pins in `01`), AUDIO_SEL LOW + amp P06 for notifications and voice messages.
7. New **telephony module** (not in ratspeak): modem manager task owning UART1 + RI/DTR, state machine
   (off → booting → registering → idle/sleep → incoming/outgoing/active), SMS store on SD, UI screens (dialer, call,
   SMS threads), audio route switching. (Built as `app/Telephony`; since D24 it mainly owns the CMUX/PPP data link,
   with cellular calls/SMS frozen except 112.) Reference: Meck `ModemManager.cpp` (MIT), LilyGO `factory.ino` phone runtime.
8. Power manager tying it together (`03`).

## Announce stamp (D44, 2026-12-24)

Checked against Python RNS 1.6.1 (`tools/interop`, rows ANN-9 to ANN-13) and host-tested; not run on the device yet.

What RNS 1.6.1 does (`RNS/` of the pinned wheel):

| Rule | Source |
|---|---|
| Stamp = 14 bytes with SHA-256(destination hash + public key + name hash + stamp) under a target. The material is fixed per identity: app data (the name), ratchet and time are not in it | `Destination.py:381-382`, `Identity.py:86`, `Identity.py:870-873` |
| Made at value **25.0** (`DESTINATION_VALUE`), 2^25 = 33.5 million hashes on average; an enforcing node asks for **23.5** (`DESTINATION_COST`) or its interface's `destination_cost` | `Transport.py:200-201`, `Identity.py:801-803` |
| **No expiry.** The stamp file has a `generated` time that nothing reads; a stored stamp is made again only when its value is below the target | `Stamps.py:988`, `Stamps.py:1014`, `Destination.py:268-272` |
| Added to the end of the app data, inside the signature: `0xC1`, flags 0, stamp, link cost (2 bytes, 12.5 by default) | `Destination.py:348-357`, `Transport.py:204` |
| Path responses are announces too and carry it | `Destination.py:369` |
| An announce without a stamp waits for it (background worker) and is not sent before | `Destination.py:297-301`, `Transport.py:1529-1569` |
| Enforcement is off by default in 1.6.1; when on, an unstamped or weak announce is dropped | `Transport.py:192`, `Identity.py:891-897` |

What Bothy does (`src/core/protocol/DestinationStamp.h`, `ProtocolRuntime::pollDestinationStamp`; the search and the check are
in the Rust core, `protocol/src/netpolicy.rs`):

- **At boot** the stamp in NVS `bothy_stamp` (one 56-byte record per destination hash) is checked by the core and used from the
  first announce. No record, another identity, a damaged stamp or a higher target: a new search. An interrupted search
  goes on where it was.
- **The search** starts one minute after boot, on the service task: 16 ms of work per pass, then the usual 10 ms wait, in
  which the chip can sleep. It stops while a path request, a message stamp, a message being stored, a transfer or a
  voice note needs the task. Progress is saved every minute and before a restart from the menu.
- **Until it ends** announces and path responses go out unstamped (the deliberate difference from RNS, D44). Then one more
  announce follows, tracked per interface: it goes only where an unstamped one went and no stamped one was accepted yet.
  An interface that refuses it (a full hub socket while LoRa takes it) is tried again alone after a minute, one that is
  down as soon as it is back. Any other announce of ours that an interface accepts first counts as well.
- **Change of name:** same stamp. **Change of identity:** its own record and search; the old one is kept for a switch back. A
  factory reset erases them all.
- **Cost, estimate:** one hash has the same price as in a path-request stamp (2^15.8 on average), so this one takes about 590
  times as long. The few path-request stamps timed on the device (0.3 to 6 s) suggest some 25 000 hashes/s, so about 20 min
  of work and 40 min of clock time on average; that rate may be off by a factor of 2 to 3. The search has a long tail: 5% of
  the identities need more than 3 times the average. Once per identity. The device logs the real figure.
  Measured on the owner's unit (2026-12-24): 30 M candidates in 1568 s of work (about 19 000 hashes/s), value 25.79,
  accepted by Python RNS 1.6.1 with enforcement on, over LoRa.

## Delivery behaviour (code review fixes, 2026-12-24)

Host-tested where marked; on the device only what tools/e2e covers has run.

- **Recipient not reachable (D51, 2026-12-28):** after the search (7 path requests in a minute) a message of which no
  copy has left the device stays QUEUED and waits; any accepted announce of the recipient, a path response included,
  sends it (`RustLxmfEngine::onPeerAnnounce`). The waiting recipients are also asked for: each once when an interface
  comes up, then one request every 10 min for all of them together (`PeerAsk`, tested). They do not count in `queued`
  while an interface is up, so LTE is not dialled for them. A message without a path no longer goes out as a broadcast:
  the path is requested first. The propagation path is tried first when the recipient's key and stamp cost are known; if
  it fails before any upload, the message goes back from PROP_QUEUED to QUEUED and is sent directly or waits. Before, a
  message that had been handed to the propagation path was never tried directly again, not even with "Send again".

- **Route on a dead interface:** when the learned path points to an interface that is down (hub disconnected) and
  another one is up, the path is dropped and requested on every live interface: 7 requests in the first minute, then
  one every 30 min. The message stays queued as long as that interface is down, and so do later messages for the same
  peer. When it comes back, a full new round of 7 requests starts at once; only then can the message end FAILED. A
  message that may use a propagation node goes there after the first round if one is reachable (with a manual choice,
  only that node counts; while messages wait, a manual node without a route is asked for at the same pace, once for
  all of them). A waiting message gives up the shared stamp slot and makes its stamp again later
  (`src/core/protocol/RouteDiscovery.h`, tested). Removing the hub from the settings counts as down: such messages wait
  until they are deleted.
- **Message timestamps** have milliseconds, and an identity never uses one twice (same timestamp and text = same LXMF
  message ID, dropped by the receiver as a duplicate). NVS `bothy_ts` holds a mark reserved 5 minutes ahead, written
  only when a message or voice note goes past it, so most sends write nothing; retries keep the stored timestamp
  (`OutgoingTimestamp.h`, tested). If the mark cannot be saved the message is refused. Consequences: with a clock that
  is behind the mark (up to 5 minutes after a reboot, or as long as an earlier wrong future clock was ahead), new
  messages carry the mark plus 1 ms each until the real time passes it. A factory reset erases the mark.
- **Lost Resource proof:** if every part went out on the interface (queued is not enough) and only the final proof is
  missing, the message is UNCONFIRMED (or goes to a propagation node), not FAILED. The same for an upload: PROP
  UNCONFIRMED only when every part went out. Once a direct copy may have arrived, a later failure of the propagation
  node ends as UNCONFIRMED, not as a failure (`OutgoingContract.h`, tested; not kept across a reboot).
- **`Status::queued` and `Status::submitted`** (service snapshot): `queued` counts the messages that still need an
  interface to send them, not storage scans, copies on the air waiting for a proof, or running transfers; `submitted`
  counts every message, voice note and retry accepted since boot and only grows.
- **Upload to a propagation node after a reboot:** in Auto, the upload asks for a path to the stored candidates, as the
  inbox sync does. A search asks every candidate once, 10 s apart, and gives the last one 20 s (60 s at least, 110 s
  with 10 candidates).
- **Known limits (2026-12-24, not fixed):**
  - The outbox has 20 rows. Messages waiting for offline peers keep theirs, so 20 of them block every new message until
    one is deleted or gets through. The limit is older than the waiting.
  - Two facts are only in RAM and lost on a reboot: the interface a peer was last reached on (a message that waited for
    its uplink then has no known route and is sent as for an unknown peer), and "a direct copy may have arrived" (a
    later relay failure then ends FAILED instead of UNCONFIRMED). Keeping them needs a new record format.
- **Full link table:** there are 4 links, both directions together, and keepalives hold idle ones open (a Python peer
  closes its own after 10 min). When a new one is needed, a lost handshake goes first, then the link unused for longest
  (10 s at least), closed with LINKCLOSE as RNS does. A link with a transfer, request, message or proof on it, or
  used by a relay chat, is never closed; if all are in use the request is refused and logged. An incoming request takes
  a slot only once its keys are derived and its proof is accepted by the interface, and while one incoming handshake is
  unconfirmed another cannot close an established link. LINKCLOSE is kept (3 at most) and offered again until it is
  sent, for 30 s or until its interface session ends (`LinkCloses.h`, tested). It only goes out on the session the link
  was opened on: after a hub reconnect nothing is sent and the peer closes by its own timeout. Before this a fifth link
  request was dropped without a trace (e2e `hub-large`, passes since; `LinkSlots.h`, tested).
- **Failed conversation delete:** the surviving outbox messages are sent again without a reboot.
- **Boot announces** are requested once the service task is running; the earlier request could be refused and lost.
- **"REPLY UNSUPPORTED" in a propagation sync** means a waiting message was not sent by the node (gone, or above the
  limit Bothy asks for, about 3.6 KB), or the reply does not fit one Resource (8 parts, 3659 bytes; a list of more than
  about 106 messages). The `[prop]` and `[RUST-RES] receiver declined ADV` log lines tell which, sizes only.

## LoRa and hub interfaces (code review fixes, 2026-12-24)

In `src/core/radio` and `src/core/transport`. Tested on the host: the SX1262 driver on a model of the chip
(`tests/host/test_sx1262.cpp`), the interfaces on a fake radio and a fake socket (`test_lora_interface.cpp`,
`test_tcp_interface.cpp`, `test_hdlc.cpp`); none of it has run on the device yet.

- **LoRa recovers without a reboot.** A TX timeout drops that frame, restores RX and keeps the queue. An I/O failure
  (BUSY or SPI lock timeout), or 3 bursts in a row that did not start or did not end (both halves of a split
  packet count as one), resets the SX1262 and writes its configuration again after 2 s; while it does not answer the
  delay doubles, up to 10 min. An attempt gives up at the first BUSY wait that does not end: it holds the service task
  for 2.3 s at worst in the test, 4 s of BUSY waits by design (`SX1262::restart`; the boot path keeps its long retries).
  Meanwhile DIO1 is detached, interrupt and wake: a dead radio that holds it high would block light sleep. A radio that fails at boot still needs a reboot.
- **TX waits for RX.** Before a frame goes out the IRQ status is read: an unread packet or a valid header holds it back,
  a preamble alone for the time of a preamble and a header (64 ms with D9's settings), and all detections together for
  that plus the longest frame. The driver looks again under the bus lock when it stops RX, and once more in standby: a
  packet that ended meanwhile is read first, and the frame waits. This is not RNode's CSMA: no
  contention window, no random backoff (`ChannelGate.h`).
- **RX is not restarted between packets** (as in RNode firmware), so one that arrives while the previous one is handled
  is kept. The registers only describe the last packet, so a packet is read under one bus lock and the flags are
  checked again at the end: if another one ended meanwhile, the reading is dropped and the newer packet is read (`SX1262::readPacket`).
  One that ends right after that check is read on the same pass. **Known limit**, as in RNode firmware: a packet still
  arriving can overwrite the one being read, and raises RX_DONE only later. It takes a read that starts more than a
  preamble and a header late (64 ms with D9) and two packets of more than 256 bytes together. The CRC verdict does not
  cover it; IFAC or the packet's own signature or encryption, where it has one, rejects the damaged data.
  Every 30 s the chip mode is checked, and RX restarted if the radio left it.
- **Busy LoRa channel (40C3, 2026-12-27).** Several nodes answer one path request with the same announce, and the core keeps
  the first. A nearer copy within 15 s can take its place (seen on the device, 3 hops instead of 4).
  The Rust adapter (`protocol/src/transport.rs`) checks the signed payload against the cached announce and uses the
  original reception time. Each copy goes through admission once. A refused copy leaves the route intact.
  An RRC session that does not get as far as the welcome drops its path before the next attempt, and the HELLO is
  repeated on the same link every 8 s, three times at most (not seen at work yet). WELCOME cancels a queued retry.
  A JOIN dropped before transmission releases the room reservation just like a timeout. It can be retried twice
  when the room needs no key or the key came from storage. Room lists longer than a packet, or
  in one notice a line as rrcd sends them, are put together (`RrcListLines.h`; the split form only in host tests). Rooms
  of earlier sessions are listed again after a restart; a tap joins them.
- **Live LoRa changes (D46).** The driver drains accepted frames before a retune. A change to frequency, bandwidth,
  spreading factor or coding rate retires LoRa routes, queued work and links before admission resumes. TCP routes
  survive the retune. Power and preamble changes keep the existing network. Settings are submitted as a separate
  draft. A refused save restores the last confirmed settings on screen and shows a warning.
- **Split packets** (`SplitReassembly.h`): a first half is always 254 bytes, a shorter one is an orphaned second half and
  is dropped. Any other packet in between drops the stored half, as RNode does.
- **Hub framing** (`HdlcDeframer.h`): frames that share one 0x7E are all read; one with a broken escape is dropped.
- **Hub session:** the hub's transport id and the partial frame are cleared before each connection attempt. The socket is
  closed when the uplink goes away or the hub closes its side, nothing is sent without an uplink,
  and a socket is only used on the uplink it was opened on (each change of uplink has its own number, `Mesh` `setUplinkUp`); an address change needs nothing, lwIP aborts the connections of the old address.
- **IFAC and the MTU:** the tag rides on top of the 500 bytes, as in Python. With IFAC on, the Rust mask refuses a
  Header1 packet of 485-500 bytes once the hub wrap adds 16. Reticulum's MDU leaves 483 at most, so none is expected;
  the pump now drops a packet a driver can never send instead of holding back those behind it.

## Tools: status, range test, events (D45, 2026-12-24)

`src/ui/apps/Tools.cpp`; the logic is portable and host-tested: `src/ui/Health.*`, `src/net/RangeTest.h`,
`src/net/NetEvents.h`. The firmware looks at the state once a second in the UI loop's own passes
(`FirmwareBackend::pollTools`), so it wakes nothing.

**Status.** "Connected" is said only of the hub, whose connection is checked. For LoRa the page says when a Reticulum
frame was last heard ("LoRa heard 5 min ago"; after an hour it no longer counts): that proves somebody was in range, not that
they hear this device, and there is no better proof without transmitting. "All working" needs the hub; with LoRa alone the
headline is "No problems". Good / fair / weak goes by SNR on LoRa (5 dB and -3 dB; SF 8 decodes to about -10 dB), by
dBm on Wi-Fi (-65, -75) and by the modem's bars. The reasons for "No internet" are those of the console's `lte`
(`net::whyNoDial`). Radio silence does not stop LoRa yet, and the page says so.

**Range test.** One question is a path request, one answer a path response, as with the console's `probe`
(`src/core/protocol/ProbeWatch.h`, host-tested):

- The request is followed by its random tag to the moment the radio starts to send it; the time counts from there. A
  question that never left over LoRa is not counted.
- The answer is a path response for that destination, on a link the question had left by; dBm and SNR are those of its
  own frame. **Limit:** a path response carries no tag, so one meant for another node that asked for the same
  destination in the same seconds counts as ours.
- The route in use is not dropped: the core reports a path response it already knew as ignored, after checking the
  signature, and that counts as an answer.
- The answer comes from the nearest node that knows the way, not necessarily from the node asked for.
- **It cannot be kept to LoRa.** The core sends a path request on every link that is up, whatever interface it is
  given (`transport.rs`, `retained_outbound_select`: `PathRequest => 0x7f`). An answer over the hub does not end the
  question: LoRa still has its 20 s, and only then is it counted apart, as "over the internet".
- Stop, leaving the page, radio silence, a LoRa failure and the time limit take the question back: its stamp or its place
  in the queue no longer leads to a transmission. Only a frame already on the air goes out. The core has no call to
  abandon a stamp, so that work may go on for up to 15 s, and its result is thrown away.
- At least a minute between two questions and at most 30 in any hour, also across Stop and Start (not across a restart). Counted from
  when the question is asked, not from when it leaves: a stamp or a busy channel can bring two closer on the air.
- Stop in the last milliseconds before a transmission can still let that one question out: the last check is made just
  before the TX command, not at the SPI transfer itself (accepted, 2026-12-24).
- Airtime at SF 8, 125 kHz, CR 4/5 (computed): question 84 bytes = 287 ms, answer about 230 bytes = about 0.67 s
  from the node that answers. One a minute for 30 minutes = 8.6 s of ours and 20 s of theirs: 0.24 % and 0.56 % of
  the hour. The limit is 1 %.
- It ends after 30 minutes, when its page is left, under radio silence or if LoRa fails. The lock screen does not end it.

**On the SD card** (`app/ToolsLog`): rows wait in RAM and are appended every 5 minutes, at the end of a range test and
before a restart or power off. The storage worker writes them (`Operation::AppendLog`), one sector per hold of the SPI
bus; the UI loop never waits for the card. Past 1 MB a file becomes `*.1.csv`, replacing the older one; if that fails
nothing more is appended to it. After each write the file's size is read back: a batch cut short goes on from its last
complete row (the cut row stays as a broken line, also
after a restart: the file's last byte is looked at before every append), and one that cannot be checked is dropped and counted in the log.

| File in `/bothy/tools/` | Columns |
|---|---|
| `events.csv` | `utc` (0 = clock not set), `up_s`, `event`, `a`, `b` (two numbers whose meaning depends on the event, `NetEvents.h`) |
| `range.csv` | `utc`, `up_s`, `to` (first 8 digits of the address asked for), `answered`, `by` (lora / hub), `ms`, `hops`, `rssi`, `snr`, `lat`, `lon` (empty unless switched on for that test; off again however the test ends) |

Not available from the core, so not shown: a list of paths (only their number), the interface a node was heard on, byte
counters.
