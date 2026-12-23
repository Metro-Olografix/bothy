# 14 — LTE data: using the A7682E as the device's internet connection

Research snapshot: 2026-11-25. Status: deferred on 2026-11-25 (D1), **back in scope on 2026-12-08 (D24)**: the modem is
a data link for Reticulum; see "Status" below for what runs on the device. The sections after it are the original
research; where they assume calls/SMS on the modem, D24 replaced that with "112 only". Originally proposed scope. The owner added this goal on
2026-11-25 ("people can use the 4G connection, LoRa through Reticulum, and launch apps such as Signal, Telegram,
WhatsApp"). It changes the phase-1 assumption in `00` that the modem is only used through plain AT commands for
calls and SMS. The app and messenger side is in `15-apps-and-messengers.md`; the security consequences are in
`13-security.md` §9 and §14.

Items marked *inferred*, *estimate* or *unverified* are not facts yet (see AGENTS.md).


## Status (2026-12-08, D24 — this document is the design again)

- **CMUX works on the A7682E** (firmware A7682M7_V1.11.1, no SIM): `AT+CMUX=0` right after `ATE0`/`AT+CMEE`, then
  SABM on DLCI 0, 1, 2 all answered UA; the whole AT dialogue of the telephony core ran over DLCI 1 (boot to
  `no_sim`), 26 frames, 0 bad. DLCI 2 received 44 bytes of unsolicited AT text before any dial (URCs appear to be
  copied to every AT port). Bothy's own decoder `src/modem/ModemCmux.*` (host tests, fuzz target `fuzz_cmux`),
  not `esp_modem`: the modem task already owns the UART and the AT state machine.
- **PPP runs on the device** (2026-12-08 evening, owner's TIM SIM): `ATD*99#` on DLCI 2 → `CONNECT` → `esp_netif`
  PPP (`src/boards/tdeckmax/app/DataLink.*`) → IPv4 assigned; `lte down` ends it cleanly. At first no APN was
  written: the LTE attach's default bearer is context 1 with the APN the network gave
  (`AT+CGDCONT?` → `1,"IP","lte.tim.it.mnc001.mcc222.gprs",...`). **Later the same day that bearer turned out to
  carry no DNS, no gateway and no IP traffic**, so context 1 was set to `ibox.tim.it` (D28, below). `AT+CGDCONT` is
  **AUTO_SAVE** (manual V1.09 §5.2.5). Console: `lte`, `lte up` / `lte down` (hold / release through the on-demand
  policy), `apn` (read; the context address is not printed), `apn <name>` (NV write, owner only), `hub`,
  `hub <host> <port>`, `ifac hub|lora ...`.
- **The modem must be held awake while DLCI 2 is used.** With `AT+CSCLK=1` and DTR HIGH the A7682E ignores UART input
  on **every** DLCI but still sends URCs: AT text on DLCI 2 got no answer whenever the telephony core had raised DTR
  after its 2 s idle time, and was answered when DLCI 1 happened to be busy. `Modem::holdAwake()` keeps DTR LOW
  from the first data-DLCI command until PPP ends (host test `hold_awake_wakes_and_keeps_dtr_low_for_the_data_dlci`).
  So while PPP is up the modem does not sleep: on-demand data (§5) matters for power (Q19).
- UIH frames now carry C/R = 1 as TS 27.010 asks for the initiator (esp_modem sends 0; the A7682E accepts both).
- **Reticulum over LTE:** ratspeak's `TCPClientInterface` is back (`NetworkClient` instead of `WiFiClient`), attached to
  the pump as a TCP interface, connecting only while PPP is up. The transport node is set with `hub <host> <port>`
  (NVS `bothy_lte`). Needs the owner's node address.
- Still open: Reticulum over the PPP link (hub address), Q17 second half (one `AT+CMGL` of the D14 SMS sweep timed
  out right after PPP came up: AT on DLCI 1 during PPP needs a closer look), Q18-Q20.

**DNS and reachability (2026-12-08, D27):** TIM's attach bearer (cid 1, APN `lte.tim.it...`) brings no DNS in IPCP
nor in `AT+CGCONTRDP`; Bothy falls back to Quad9. Even by address, TCP to the hub got no answer: after PPP came up
the data DLCI received no IP packets. Cause confirmed the same day: the attach bearer has no internet routing. With
context 1 set to `ibox.tim.it` (D28, NV write) IPCP brings TIM's DNS, TCP to the hub connects and Reticulum traffic
flows with the hub IFAC on (D26).

**D25 (2026-12-08):** the data link is driven by `src/net/DataPolicy.h` (on demand by default; Settings > Interfaces >
LTE: Off / On demand / Always on, optional timed sync), the hub is set in the same page and applied live, and
`lte up` / `lte down` on the console hold / release the link through that policy instead of dialling directly.
`lte` and `lte up` say why the link will not dial (radio silence, mode off, priority, not registered, no hub; a held
link needs no hub), and `lte mode off|demand|always` is the Mobile data setting (saved, applied live).
`modem on|off` is the modem switch of Settings > Interfaces (saved, applied live); `modem` prints the state.

**Review fixes (2026-12-24, host-tested policy; not yet run on the device):**

- *Messages.* On demand follows the core's outbound queue, not the Send button, so console messages and voice notes
  count too. Only messages that still need a link count (`Status::queued`), not those waiting for a proof. LTE comes up
  when something is still queued after 15 s. If it is still queued when that session ends, the next one waits 1 min,
  then 2, 4... up to 1 h. Only a newly accepted message (`Status::submitted`) starts the pauses and the session cap
  over; a message that leaves the queue and comes back between attempts does not. Attempts are not used up while the
  modem is not registered.
- *Session cap.* 5 min from the last request, linger included, and a link that drops and is dialled again is the same
  session. A resource transfer in progress keeps the link up, within the cap.
- *Lost sessions.* When the network ends PPP, ESP-IDF 5.5 only posts `IP_EVENT_PPP_LOST_IP`. `DataLink` then reads the
  phase of lwIP's PPP block (the same event also comes 120 s after an earlier session, from the lost-IP timer) and
  reports the link as failed, so it is dialled again. A session that dies without LCP Terminate: §6 "Silent drops".
- *Cancelling a dial.* The DNS query and `ATD*99#` count as "starting" for the policy. If the link is no longer wanted,
  the modem's answer is awaited and a CONNECT is closed at once with LCP Terminate, so the DLCI is not left in PPP mode.
- *Command mode before a dial.* After a session or a dial whose end was not seen, the modem may still be in data mode.
  The next dial waits until it answers a plain `AT` on the data DLCI (`src/modem/ModemDataCheck.h`). If it is silent:
  `+++` with 1.5 s of silence around it and `ATH`, then DISC/SABM on that DLCI, then a modem restart (`AT+CPOF` and a
  boot, at most one in 30 min, never during a call). Nothing is written to NV. **To measure:** which step works on the
  A7682E, and whether it answers DISC on one DLCI.
- *DNS.* `CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y`: DHCP and PPP store their resolvers with their own interface,
  and lwIP's global list is copied from the default one. `useUplink` compares both slots and copies again when they
  differ (DHCP clears the global list when it starts). Wi-Fi's slots are cleared before each join and LTE's are
  written as a pair, so no backup is left over from another network. A generated `sdkconfig.<env>` older than this
  option stops the build with an explanation: delete it and build again.
- *Timed sync.* It also runs when the hub is already connected; before, it waited for a reconnection. It stays pending
  until the core accepts it (it refuses while a sync runs and for 30 s after one starts): asked every 5 s, and the
  session stays up for it within the cap.
- *Modem off and on again quickly.* The last request wins: "on" during `AT+CPOF` boots the modem once the rail has
  been off for the restart pause, "off" cancels a boot that is waiting. A modem that stops answering during the
  power-off has its rail cut and stays off.

## 1. What changes compared to phase 1

In phase 1 the modem is a phone: one UART, AT commands, SMS and voice, sleeping with `AT+CSCLK=1` between events.
An internet connection adds three new requirements:

1. An IP data session (PDP context) on LTE, with the operator's APN.
2. A way to carry IP traffic over the **same single UART** while calls and SMS keep working. The board wires only
   TXD/RXD/DTR/RI to the ESP32 (`13` §3); modem USB goes to test points only, so USB RNDIS/ECM is not an option.
3. A TCP/IP and TLS stack somewhere, either inside the modem or on the ESP32.

Reticulum over LoRa does not depend on any of this and must keep working with data off.

## 2. Two ways to get IP over the UART

### Option A — modem's own TCP/IP and TLS stack (AT socket commands)

The A76XX firmware has an internal IP stack driven by AT commands (TCP/UDP sockets, HTTP(S), MQTT, SSL; see the
application notes in `references/_txt/`: `HTTP(S)`, `SSL`, `MQTT EX`). The ESP32 never sees IP packets, only
socket payloads framed in AT responses.

Advantages: no PPP, no CMUX, no lwIP on the ESP32; AT commands for calls/SMS can be interleaved between socket
operations on the same UART.

Problems:

- **TLS stops at 1.2.** `AT+CSSLCFG="sslversion"` accepts 0 SSL3.0, 1 TLS1.0, 2 TLS1.1, 3 TLS1.2, 4 All
  (AT manual V1.09, `AT+CSSLCFG`, `references/_txt/A76XX_Series_AT_Command_Manual_V1.09.txt` ~line 22210).
  There is no TLS 1.3. Modern services may still accept 1.2 today, but this is a dead end for the long term.
- **The modem terminates TLS.** Plaintext and session keys live in the baseband. That contradicts the T6 threat
  ("compromised modem baseband", `13` §2), which assumes the modem only ever sees ciphertext.
- Every protocol (HTTP, WebSocket, MQTT, Reticulum TCP framing) has to be squeezed through AT socket commands,
  with their own payload limits and URC formats per command family. Debugging is hard and nothing is portable to
  the A7670G variant without re-testing.

Use it only for quick bring-up tests (for example an HTTPS GET from the factory examples), never for user data.

### Option B — PPP over CMUX, IP and TLS on the ESP32 (**recommended**)

`AT+CMUX` splits the UART into virtual channels (DLCs, data link connections): one carries PPP for IP traffic,
another keeps carrying AT commands for calls, SMS and status. The ESP32 runs lwIP (the IP stack bundled with
ESP-IDF) and mbedTLS, so TLS 1.3, certificate pinning and every protocol run in code Bothy controls, and the modem
only ever sees encrypted bytes.

Facts from the AT manual V1.09 §10.2.8 (`AT+CMUX`):

- `+CMUX: (0),(0),(1-8),(1-1500),(0),(0),(2-1000)`; only `<value>` 0 (**basic mode**) is supported.
- `<N1>` maximum frame size 1–1500; `<port_speed>` is ignored (set the UART speed **before** enabling CMUX).
- `NO_SAVE` → must be re-sent after each modem boot. Example read: `+CMUX: 0,0,5,1500,0,0,600`.

(2026-12-08: Bothy uses its own `ModemCmux` inside the existing modem task instead of `esp_modem`, which would
own the UART and the AT state machine; esp_modem stays the reference for constants, framing and the netif glue.)
The software path is Espressif's **`esp_modem`** component (esp-protocols), which implements CMUX, PPP and a
netif for lwIP. Known issues for the A76XX family, from the `esp_modem` documentation (checked 2026-11-25):

- The A7670 "does not correctly exit CMUX mode"; the docs link a patch for the exit sequence.
- "A76xx series modems use 2 bytes CMUX payload", which can overflow buffers when defragmenting payloads.
- A community gist shows PPPoS (PPP without CMUX) reaching "Connected" with an IP on an A7670. CMUX + PPP together
  on an A76XX is **not confirmed** by any source found → open question Q17 in `09`.

**Toolchain dependency:** `esp_modem` is an ESP-IDF component. It fits the `framework = arduino, espidf` build that
`13` §5 already recommends (milestone S0). On the ratspeak Arduino-only build (`espressif32@6.7.0`, IDF 4.4, EOL)
it would have to be vendored by hand. This is one more reason to settle S0 first.

## 3. Coexistence with calls and SMS

(D24, 2026-12-08: cellular calls and SMS are frozen except 112, so in practice this is coexistence with a rare 112
call and with the D14 SMS sweep on the AT DLCI.)

With CMUX the telephony task (AGENTS.md: "one FreeRTOS task owning UART1, RI and DTR") keeps ownership of the UART,
and becomes the owner of the CMUX multiplexer instead of the raw byte stream:

```text
UART1 ──► CMUX (owned by the modem task)
            ├── DLC 1: AT channel  → modem state machine (calls, SMS, status, URCs)
            └── DLC 2: PPP channel → esp_netif / lwIP → TLS → apps, Reticulum TCP interface
```

- Calls and SMS must keep priority. An incoming call while PPP is up should still produce `RING`/`+CLIP` on the
  AT channel; whether the A7682E keeps the PDP context during a CSFB call (voice falls back to 2G, `07`) is
  **unverified** → Q18. With VoLTE the data session normally survives a call; on CSFB it may be suspended.
- The CMUX exit bug above means "leave data mode" should be implemented as "close PPP, keep CMUX up", and a full
  CMUX teardown only on modem power-off.
- The modem task keeps the existing state machine and adds a parallel data sub-state:
  `data_off → attaching → ppp_up → ppp_suspended (call on CSFB) → data_off`.

## 4. APN and SIM

- APN comes from the user (settings screen) with operator presets for Italy as a convenience; Meck stores a
  user-set APN in `/sms/apn.cfg` (`references/Meck/examples/companion_radio/ui-new/ModemManager.cpp:27,285`).
  Bothy stores it under `/bothy/` and encrypted like every other SD file (`13` §6).
- PDP context with `AT+CGDCONT` (AT manual §5.2.5). Check whether writing it is saved to NV on this firmware before
  calling it at every boot; if it is AUTO_SAVE, treat it like the other NV writes in AGENTS.md (ask the owner).
- **Data SIM vs voice SIM.** M2M SIMs are a bad idea for voice (`07`). The owner's normal voice SIM with a data
  plan is the expected case.

## 5. Power: data is the expensive part

From the A7682E Hardware Design V1.05, Table 35 (VBAT 3.8 V): **LTE data at 23 dBm TX is 417–837 mA typical**
depending on band and bandwidth (B20 541–588 mA, B3 566–587 mA, B7 ~835 mA). LTE idle is 12 mA and LTE sleep 2 mA.
The datasheet gives no figure for "connected but not transferring" (RRC connected); that has to be measured (Q19).

Consequences for a 1400 mAh battery (*estimate*, see `03`):

- Short bursts (send a message, sync a chat) are fine: a few seconds at ~600 mA cost about 1 mAh each.
- While PPP is up the ESP32 does not sleep either: DTR is held LOW and the `modem` hold keeps the chip out of light
  sleep, because bytes on the UART are lost in it (`03` "Light sleep in the firmware"). Measured before the power
  work (`03` "First battery log"): 103 mA with the link up and no hub, 149 mA with the hub connected, against 68 mA
  with the modem asleep. With light sleep the modem-asleep figure fell to 95 mW on the bench (about 25 mA at the
  voltage of those runs); the link-up figures have not been measured again, so how many times the idle figure an
  open link costs now is to measure (Q19).
- A **permanently open TCP connection** (what push notifications from a server need) keeps the modem out of
  `AT+CSCLK` sleep every time a keep-alive is exchanged. The Sleep Mode app note requires the module to be idle
  ("no data transmission, no audio playing, no other AT…") before sleeping, and entering sleep takes ~10–20 s
  (`02`). A keep-alive every 30 s would keep it awake almost permanently.
- Whether a TCP packet arriving while the modem sleeps wakes the host through RI (with `AT+CFGRI=1` for URCs, or
  through CMUX) is **unverified** → Q20. If it does not, Bothy cannot get push messages over LTE without polling.

Design rule: **data is off by default and on demand** ("sync now", sending a message, a timed sync every N
minutes chosen by the user). A "stay online" mode exists but the UI shows its battery cost. For messages that must
arrive while the device sleeps, use **LoRa** (Reticulum/LXMF, `15` §5) as the wake-up path, not a held-open LTE
socket (SMS was the other option until D24 froze it).

## 6. Reticulum over LTE

Phase 1 was LoRa-only by owner decision (`00`); D24 adds LTE. With PPP on the ESP32, adding a Reticulum `TCPClientInterface` to a
transport node the owner runs becomes straightforward: ratspeak already has
`src/core/transport/TCPClientInterface` (`05`). Uses:

- Reach the owner's network from places with no LoRa coverage.
- Reach the messenger gateway in `15` §5 over LTE when LoRa is out of range.

Caveats: the same keep-alive/power problem as §5; the interface should only be up while data is on. IFAC on that
interface if the network uses it (`13` §8). It is milestone M3 "LTE data link" in `10` since D24 (it was M6 before the deferral). Built 2026-12-08: the TCP client
connects only while PPP is up; the hub address is set in Settings > Interfaces > LTE (or `hub <host> <port>`) and
applied live (D25). IFAC on the hub interface: Reticulum > Advanced (16-byte tag, the RNS TCP default).

**Silent drops (2026-12-24, D43; host-tested, not yet run on the device).** A session can die without LCP Terminate or
NO CARRIER. Three checks, because PPP ends at the modem and cannot see the radio side:

| What died | Who notices | After | Then |
|---|---|---|---|
| Modem, UART or data DLCI | LCP echo: every 20 s, limit 3 (`CONFIG_LWIP_LCP_*`) | 60-80 s, plus 12 s of LCP Terminate | `NETIF_PPP_PEERDEAD` → link Failed → command-mode check (`ModemDataCheck.h`, up to a modem restart) → dialled again if still wanted |
| The hub's TCP connection (half open) | TCP keepalive: LTE 60 s + 4 × 15 s, Wi-Fi 30 s + 3 × 10 s (`NetworkTiming.h`) | 120 s on LTE, 60 s on Wi-Fi | hub reconnects, pauses 1 s to 1 min |
| The radio bearer, modem still answering | `src/net/LinkWatch.h`: hub not connected and no IPv4 packet for 10 s (60 s once the session is 2 min old), then three DNS questions 5 s apart | 25 s for a session that never worked; about 135 s for one that dies with the hub connected | PPP closed and dialled again |

- *Unacknowledged data.* lwIP has no `TCP_USER_TIMEOUT` (Python RNS uses 24 s). Its keepalive does the same job:
  `tcp_slowtmr` closes the connection when nothing has arrived for idle + count × interval, data in flight or not.
- *Hub down or bearer dead.* Any IPv4 packet from the modem proves the bearer (`src/net/PppRx.h`): a RST from the hub's
  machine, or the answer of the operator's resolver (Quad9 if the network gave none, D27). The question is for the
  root's address, so it names nobody. With an answer LTE is not redialled, however long the hub is down.
  The modem task sends the question, bound to the PPP interface; one that could not be sent does not count.
- *Backoff.* At least 5, 10, 20, 40, then 60 min between redials that do not help; it starts over once traffic is seen
  10 min or more after the last one. It does not stop at a number of tries: a bearer that is really dead would then stay
  "Up" for ever. A redial is the same session for `DataPolicy`: On demand still ends at its 5 min cap. The 60 s
  of a requested or timed sync count again when the link comes up, within that cap, so a dead bearer is found and
  redialled once inside them. That dial starts at once (no 1 min pause) and waiting work keeps the link wanted for up to
  90 s meanwhile, within the same cap.
- *Echo limit.* Whether the A7682E answers LCP echo is **to be verified**. The limit counts only after its first answer
  (log line, `lte`); a modem that never answers loses nothing, and the other two checks still work.
- *Cost in Always mode* (computed from packet sizes, IPv4 + TCP = 40 bytes, no PPP framing). LCP echo: no mobile data.
  A hub running RNS on Linux probes its clients after 5 s of silence (`TCPInterface.py`, `TCP_PROBE_AFTER`):
  720 × 80 bytes = **about 58 KB/h, 1.4 MB a day**, whatever Bothy does, and Bothy's own probe then never fires. With a
  hub that does not probe: 60 × 80 bytes = about 5 KB/h. While the hub is down: one DNS question a
  minute (one every 10 s in the first 2 min), about 13 KB/h (*estimate*), plus the connection attempts. The 5 s probes probably also keep the radio connected all the time
  (*inferred*, Q19); only the hub's side can change them.

**Pending sync (2026-12-24):** a timed or requested sync whose window ran out without coverage gets a new 90 s window
when the modem registers again, three times at most per request (`src/net/DataPolicy.h`, tested).

## 7. Wi-Fi

The ESP32-S3 has 2.4 GHz Wi-Fi (`01`). It is far cheaper in power than LTE data for syncs at home, and the IP/TLS
path above (lwIP + mbedTLS) is the same, so apps do not care which link carries their traffic.

**Built 2026-12-08 (D29):** station mode, off by default (Settings > Interfaces > Wi-Fi: on/off, saved networks in
order, scan, password). `app/WifiLink` (Arduino WiFi, `persistent(false)`, modem sleep) joins the saved networks in
turn (15 s each, then a 30 s pause). `src/net/LinkPolicy.h` chooses the uplink from the priority in Settings >
Interfaces (Wi-Fi then LTE, LTE then Wi-Fi, Wi-Fi only, LTE only); `FirmwareBackend::pollData` makes that netif the
default, re-asserts its DNS (lwIP keeps one DNS list: PPP's IPCP and Wi-Fi's DHCP overwrite each other), and has
`app/Mesh` open a new hub connection when the uplink changes. With Wi-Fi first, the LTE data policy is held at Off
while Wi-Fi is connected. Not yet: AutoInterface for Reticulum peers on the LAN, AP mode.

## 8. Implementation steps (each one flashable and testable)

(2026-12-08: steps 1-2 are done inside the firmware rather than a separate env; `AT+CGDCONT` is AUTO_SAVE, so the
firmware first tries `ATD*99#` on the network's default bearer and the APN write waits for the owner.)
1. `test_modem_data`: power up, register, `AT+CGDCONT` with the user APN, PPPoS **without** CMUX, DNS + HTTPS GET to
   a known host with certificate check on the ESP32. Observe: `[modem] ppp up ip=…` and the HTTP status code.
2. Same with CMUX: AT channel answers `AT+CSQ` every 5 s while a 1 MB download runs on PPP.
3. During a download, call the device: `RING`/`+CLIP` arrives, the call can be answered, and data resumes after
   hang-up (or the doc records that it does not on CSFB). Since D24 only relevant for a 112 call: test once.
4. Measure current in: PPP up idle, transfer, after PPP close, back in CSCLK sleep (time to sleep).
5. Reticulum `TCPClientInterface` over PPP to a test `rnsd`; LXMF both ways.
