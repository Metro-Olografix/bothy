# 15 — Apps and messengers (Signal, Telegram, WhatsApp)

Research snapshot: 2026-11-25. Status: **deferred by the owner on 2026-11-25** (`16-decision-log.md`, D1); kept as research. Originally proposed scope (owner request of
2026-11-25: "launch apps like implementations of Signal/Telegram/WhatsApp"). Items marked *inferred*, *estimate*
or *unverified* are not facts yet. The IP link these apps need is described in `14-lte-data.md`.

## 1. The short answer

Bothy can give its user Signal, Telegram and WhatsApp conversations, but **not by running those apps on the
ESP32-S3.** The workable design is a **gateway the owner runs** (home server or VPS) that logs into those services
with existing, maintained bridge software, and talks to Bothy over **LXMF** — over LoRa when the mesh reaches it,
over LTE when it does not. On the device, each external chat looks like one more conversation in the message list.

The rest of this document explains why, what the gateway looks like, what it costs in security, and how apps in
general fit into the firmware.

## 2. What "app" can mean on this hardware

The T-Deck Pro is an ESP32-S3 with 16 MB flash, 8 MB QSPI PSRAM, a 240×320 1-bit e-paper and no MMU-based process
isolation (`01`). It is not Android: the official Signal/Telegram/WhatsApp clients cannot be installed, and there
is no Linux to run their desktop versions. An "app" on Bothy is code that runs inside the firmware image, or code
loaded and sandboxed by it.

| Model | How | Isolation | Fit with Secure Boot (`13` §11) | Verdict |
|---|---|---|---|---|
| **Built-in apps** | Compiled into the firmware, registered with a launcher | None (same address space), but all code is reviewed and signed with the firmware | Fully covered by the firmware signature | **Recommended for v1** |
| Native ELF modules | Espressif `elf_loader` component: loads ELF files built for ESP32 chips, S3 supported, can run from PSRAM | None: a loaded module can read every key in RAM | Not covered by Secure Boot; Bothy would have to verify its own signature before loading | Only for signed first-party modules, later |
| WebAssembly | A WASM runtime (e.g. WAMR) running sandboxed modules with an explicit host API | Memory-sandboxed by the runtime | Modules are data; the host API decides what they can do | Candidate for third-party apps, *unverified* on this setup (memory, speed, e-paper UI binding) |
| Scripting | LilyGO's factory firmware embeds Duktape JS (`06`) | Interpreter-level only | Scripts are data | Possible for small tools; same trust issue as WASM |

**Recommendation:** v1 ships built-in apps behind a small internal **App API**, written so that a sandboxed runtime
(WASM) could implement the same API later without rewriting the apps that already exist. Third-party code that can
read the identity key in RAM would undo the work in `13`, so no unsigned native code is loaded, ever.

App API sketch (design; everything stays LVGL/standard C++ so it runs in `sim/`). Since 2026-11-25 the lifecycle
part exists as UI code only: `src/ui/App.h` (on_start/resume/pause/stop/event) with the built-in apps in
`src/ui/apps/`, the services behind the `Backend` interface in `src/ui/Backend.h`, exercised in the simulator by a
scripted fake. (2026-12-08: modem, LXMF, voice notes and PPP below the `Backend` line now run on the device; only the
gateway is missing.) At the time of writing nothing below the `Backend` line was implemented:

```text
App lifecycle   : on_start(screen_root), on_resume, on_pause, on_stop, on_event(evt)
UI              : an LVGL screen owned by the launcher; refresh through the src/epd policy (never per keystroke)
Messaging       : lxmf_send / lxmf_subscribe(destination), sms_send (goes through the modem task, user-confirmed;
                  frozen with cellular SMS by D24)
Network         : net_request(reason) → completes when PPP or Wi-Fi is up (`14`); net_release(); no raw sockets
                  for third-party code
Storage         : per-app directory /bothy/apps/<app_id>/, encrypted at rest (`13` §6); no access to other apps
Notifications   : notify(title, body, priority) → lock-screen policy decides what is shown (`13` §10)
Power           : wake-lock style hints; the power manager can refuse (`03`)
```

Candidate built-in apps: Messages (LXMF + SMS + bridged chats in one list; SMS frozen by D24), Phone (112 only since D24), Contacts, Map/GPS share, Settings,
Notes. The launcher replaces ratspeak's boot-time Standalone/RNode chooser (`05`).

## 3. Running the messengers natively on the device: not feasible

| | WhatsApp | Signal | Telegram |
|---|---|---|---|
| Protocol openness | Closed; only reverse-engineered libraries (whatsmeow in Go, Baileys in JS) | Protocol and `libsignal` are open source; servers are Signal's | Open MTProto 2.0 API, documented, third-party clients allowed |
| Third-party clients | Against the Terms of Service; WhatsApp has temporarily banned users of unofficial clients (TechCrunch, 2019) and tests warnings about unofficial web clients | No official API or permission; third-party clients such as Molly are tolerated, not authorised (community reports, no official statement found) | Allowed with **your own `api_id`** (Telegram API ToS); accounts using unofficial clients are "put under observation" (Telegram docs) |
| Account model | A linked (companion) device needs the primary phone; linked devices are reportedly logged out if the phone is not used for ~14 days (news reports citing WhatsApp help, *verify*) | Linked devices (up to 5) must be added from the primary device (signal-cli wiki) | Login by code; no primary phone required |
| Resource fit on ESP32-S3 | No: Noise + Signal protocol + protobuf + media handling in a Go/JS library | No: `libsignal` is a Rust `std` library used by the Signal apps and server; "use outside of Signal is unsupported" | TDLib (official library) is far too heavy; an MTProto client from scratch is a large project (*estimate*) |
| Native verdict | **No** | **No** | Possible in theory, **not planned** |

Even where a native client is legal (Telegram), a full client on an MCU means a second large protocol stack,
TLS sessions held open (battery, `14` §5), and a much bigger attack surface (`13` T4). The gateway gets the same
result with code that already exists and is maintained.

**Smallest possible option:** a Telegram **bot** through the Bot API (HTTPS + JSON) runs fine on the ESP32 with
the LTE link from `14`. It is not the user's account, though: people would write to a bot, not to the owner.
Useful as a demo or for notifications, not as a messenger.

## 4. Recommended design: the Bothy gateway

```text
   WhatsApp / Signal / Telegram servers
                 ▲
                 │  (official servers, the gateway acts as a linked device / client)
   ┌─────────────┴──────────────────────────────────────────────┐
   │ Bothy gateway (owner's server)                              │
   │   mautrix-whatsapp · mautrix-signal · mautrix-telegram      │
   │              │  Matrix rooms (one per chat)                 │
   │   Matrix homeserver                                         │
   │              │                                              │
   │   Matrix ↔ LXMF bridge  ── rnsd (Reticulum node)            │
   └──────────────────────────────┬─────────────────────────────┘
                                  │ Reticulum
              ┌───────────────────┴───────────────────┐
         LoRa mesh (owner's network)          TCP over LTE (`14` §6)
              └───────────────────┬───────────────────┘
                                Bothy (LXMF only)
```

Why these pieces:

- **mautrix bridges** are the most actively maintained bridges for all three services (mau.fi release posts,
  2026): Signal fully ported to the bridgev2 framework (v0.7.0, February 2026), the Telegram bridge rewritten in Go
  (April 2026, v26.08 in August 2026), WhatsApp bridge switched to prefer LIDs (August 2026). They are AGPL-3.0
  server software; they never become part of the firmware.
- **LXMF as the only device protocol.** Bothy already needs LXMF for the mesh (`05`). Reusing it means no Matrix
  client, no JSON sync and no extra TLS client in the firmware; the link from device to gateway is end-to-end
  encrypted by Reticulum; and LXMF propagation nodes give store-and-forward, so messages wait for Bothy while it
  is out of range or asleep.
- **Matrix ↔ LXMF bridge candidates** (found 2026-11-25, none evaluated yet → Q21):
  - `matrix-lxmf` (git.rns.moscow/deuxyeux/matrix-lxmf): "a private, single-owner Matrix-to-LXMF puppeting
    bridge", a Matrix appservice that needs a running `rnsd`. Its single-owner design matches this use.
  - LXMF-Tools (SebastianObi) `lxmf_bridge_matrix` (matrix-nio based). The same collection's
    `lxmf_bridge_telegram` may be a load-test tool rather than a chat bridge: read its README before using it.
  - Writing a small dedicated bridge (Python, `LXMF` + `mautrix-python` or `matrix-nio`) if neither fits.

**How chats appear on the device (design to verify with the chosen bridge):** a puppeting bridge gives each
external contact or group its own LXMF destination on the gateway. Bothy then lists "WA · Anna" or
"Signal · Family" like any LXMF peer, and replies are ordinary LXMF messages. The gateway announces those
destinations only on interfaces Bothy can reach, or Bothy learns them out of band, so that dozens of puppet
announces do not waste mesh airtime.

## 5. Over LoRa versus over LTE

LoRa airtime is small and shared with the whole mesh, and EU868 limits duty cycle (`07`). The gateway therefore
has to apply a policy, and the device has to be able to change it:

- **Over LoRa:** text only, only chats the user selected ("favourites"), media replaced by a short placeholder
  such as `[photo 1.2 MB]`, group messages batched or summarised. This is also the **wake-up path**: a LoRa packet
  wakes the ESP32 through DIO1 at ~5.6 mA of RX current that is spent anyway (`03`).
- **Over LTE:** full sync of every chat on demand, small images rendered as 1-bit previews only if they are cheap
  to fetch, larger media left on the gateway. The LTE link is up only while syncing (`14` §5).
- **No coverage at all:** messages wait on the gateway or on a propagation node and arrive at the next contact.

Voice messages: ratspeak's voice-memo code depends on rsLXST, which has non-commercial "no derivatives" terms
(`13` §8). Bridging voice notes from WhatsApp/Signal would need a codec path with a clean licence; not planned in v1.
(2026-12-08: Bothy's own voice notes use upstream Codec2, D21; bridging foreign voice notes is still not planned.)

## 6. Security and privacy costs (read with `13`)

- **End-to-end encryption ends at the gateway.** Signal and WhatsApp encrypt from phone to phone; with a bridge the
  gateway decrypts and re-encrypts for LXMF. The contacts are not told. The gateway holds the session keys of every
  bridged account, which makes it the most valuable target in the system (new threat T8 in `13` §2).
  It must be owner-controlled, with full-disk encryption, no other tenants, and backups encrypted.
- **Account risk.** WhatsApp treats unofficial clients as a Terms-of-Service violation; a bridged account can be
  logged out or banned. Signal tolerates but does not authorise third-party clients. Telegram allows them with the
  user's own `api_id`, under observation. The user accepts these risks per service; the UI says so on setup.
- **The phone does not fully disappear.** WhatsApp and Signal bridges are linked devices of a primary phone, and
  WhatsApp reportedly drops linked devices when the primary is unused for ~14 days. "Phone substitute" therefore
  means "leave the smartphone at home and turn it on now and then", not "no smartphone". Telegram does not have
  this limit.
- **Metadata on LoRa.** LXMF hides content but not that Bothy and the gateway exchange messages, nor their sizes
  and timing (`13` §8). A gateway that relays every WhatsApp group over LoRa would make the user's activity visible
  to anyone listening.
- **One gateway per user.** If Bothy is ever distributed to other people, each user runs their own gateway (or
  trusts someone who does). The Bothy project must not operate a shared gateway holding other people's WhatsApp
  or Signal sessions. Owner decision (`13` §13, item 8).

## 7. Licensing notes

- mautrix bridges: AGPL-3.0, server-side only. They stay a separate deployment, never linked into the firmware.
- `libsignal`: AGPL-3.0 (not used on the device in this design).
- Licences of `matrix-lxmf` and LXMF-Tools: *not checked yet* → part of Q21.
- LXMF and RNS used on the gateway are under the Reticulum License (`12`), including the "no AI training dataset"
  clause; keep notices.

## 8. Implementation steps

1. **Gateway on a laptop**, no Bothy involved: Matrix homeserver + mautrix-telegram (the lowest-risk service),
   then the Matrix ↔ LXMF bridge, tested with Sideband or NomadNet as the LXMF client. Done when a Telegram message
   reaches Sideband and a reply goes back.
2. Same with Bothy over LoRa (needs M1). Observe: the chat appears in the Bothy message list with the service tag.
3. Add the airtime policy (favourites, placeholders) and measure LoRa airtime per bridged message.
4. Add mautrix-signal and mautrix-whatsapp with the owner's accounts, after reading section 6 together.
5. LXMF over LTE through Reticulum TCP (`14` §6; back in scope by D24, built 2026-12-08) for full sync away from the mesh.
6. Launcher + App API refactor of the built-in apps; WASM runtime evaluation only after that.
