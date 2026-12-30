# End-to-end tests with the real device

The Bothy device, over USB, against Python RNS/LXMF on this PC. LoRa goes through an RNode on a serial port; the hub
scenarios go through a TCP server on this PC, which the device reaches over Wi-Fi.

```
tools/e2e/run.sh --list                 # the scenarios
tools/e2e/run.sh                        # all of them
tools/e2e/run.sh lora                   # a group (lora, hub) ...
tools/e2e/run.sh hub-queue reboot       # ... or single ones
tools/e2e/run.sh --self-test            # no hardware: run.py and peer.py against a simulated device
```

Exit status 0 = everything passed and the device is as it was. A skipped scenario counts as not passed (1).

## Isolated checks over USB

With the matching `tdeckmax` build installed, run
`~/.platformio/penv/bin/python -I -B tools/e2e/check.py` (optional `--device-port` and `--elf`).
Only the device and pyserial are needed. The runner compares the running ELF SHA-256 with the local build,
issues `dbg check` and checks device state before and after. No serial transcript is kept.

The service task runs a second, in-memory endpoint on the device. It receives synthetic signed announces at
the admission limit, retires LoRa routes and links while keeping TCP state, and exercises failed JOIN receipts,
a WELCOME arriving before a HELLO retry and a refused settings edit. No driver or storage is attached to
the fixture. It does not retune the physical radio or test over-the-air delivery. Normal mesh traffic continues.

## What it needs

- The **dev** firmware (`pio run -e tdeckmax -t upload`): only that env has the `dbg` console
  (`src/boards/tdeckmax/app/DebugConsole.h`). `tdeckmax_release` does not contain it.
- The device on `/dev/ttyACM0` (`--device-port`) and an RNode on `/dev/ttyUSB0` (`--rnode-port`), with no other program
  using them. The RNode is only configured for the session: nothing is flashed or written to its EEPROM.
- The venv of `tools/interop` (`tools/interop/run.sh` creates it).
- For the hub scenarios: a saved Wi-Fi network on the device, the same network as this PC. The PC's address is that of
  its default route; with a VPN in the way give it with `--host`.
- LoRa without an access code (IFAC) on the device, otherwise the LoRa scenarios are skipped.

### Firewall

The device connects to this PC on **TCP port 42420** (`--hub-port`). Nothing else comes in. Fedora Workstation's default
zone already allows it (1025-65535). Elsewhere, until the next reload: `sudo firewall-cmd --add-port=42420/tcp`. The
script never changes the firewall. A network that isolates its Wi-Fi clients does not work.

### During a run, do not send messages from the device

The hub scenarios point the device's only hub connection, the one of daily use, at this PC. Messages you send then do
not go through the real hub: they wait, go out on LoRa, or fail, and what others send you over the hub comes later.
Announces and path requests are not limited to the link under test: in the hub scenarios they **also go out on LoRa**, at
the device's own power, and the shared mesh hears them. Do not change network settings during a run either.

## Scenarios

| Name | Passes when |
|---|---|
| `lora-path`, `hub-path` | Each end hears the other's announce, then gets an answer to a path request, over that interface |
| `lora-out` / `lora-in` | 64 bytes device to PC / PC to device: same SHA-256 at the other end, and the sender gets the delivery proof |
| `lora-large` | 1500 bytes each way (over the size of a packet: a Resource) |
| `hub-messages`, `hub-large` | The same over the hub |
| `hub-queue` | The hub stops, a message stays queued on the device for `--down` seconds, the hub returns, the message arrives |
| `reboot` | Orderly restart: same LXMF address, messages both ways again without a new announce from the PC (`--reboot-via hub` to use the hub) |

## What it does to the device, and undoes

At the end, also after a failure, Ctrl-C or SIGTERM, it puts these back and says so; `NOT PUT BACK` lines give the command
to use by hand.

- **Hub**: `dbg hub <host> <port>` replaces the hub in RAM only, without an access code. The saved hub and its IFAC are not
  changed or rewritten, and Mesh saves no network setting while the override is on. A restart ends it too. The device is
  off its real hub during the hub scenarios.
- **Wi-Fi**: a saved setting, so it is left alone. If it is off, the hub scenarios are skipped; with `--wifi-on` the
  script switches it on and, at the end, off again. A run killed with SIGKILL leaves it on.
  "Put back" means read back from the device's flash, not only switched.
- **Radio silence**: never changed. While it is on, every scenario is skipped.
- **Test messages**: deleted one record at a time with `dbg purge <peer> <nonce> <sha256>`, only those this run sent and
  only if nonce and text are the expected ones. Nothing else in a conversation is touched.
- **Restart**: `dbg reboot` is refused while an edit of the network settings waits for the end of the hub override, and
  resets only after every write is done. If they cannot finish it answers with an error and
  does not reset; the mesh may then be stopped, and Power > Restart on the device is the way out.

What stays: the throwaway peers ("Bothy e2e lora", "Bothy e2e hub") in the list of nodes heard, until newer ones replace
them, and the usual traces (counters, log). Incoming test messages buzz the device like any message.

## The network around it

- The PC side is a private RNS instance: own config directory under `/tmp/opencode/bothy-e2e-*`, `share_instance` off, no
  transport. `~/.reticulum` is neither read nor written. Identities are new at every run and deleted at the end.
- LoRa uses the shared mesh's parameters (D9: 868.000 MHz, BW 125 kHz, SF 8, CR 4/5). With the 40C3 network chosen on
  the device (D46), pass `--frequency 869475000 --sf 7`. The PC sends at 2 dBm
  (`--txpower`); the device keeps its own setting, and its announces and path requests are heard by the mesh as always.
  A full run sends a few announces and about 4 KB of messages: do not loop it.
- **Propagation**: with propagation on, a message that finds no way can be left at a propagation node that the device
  reaches over LoRa. `hub-queue` then fails with "left for a propagation node". Switch Propagation off in Settings for that
  scenario; the script does not touch saved settings other than Wi-Fi.

## Files

`run.py` (scenarios, device console), `peer.py` (one RNS/LXMF process per link: stopping it is how the hub goes down),
`payload.py` (the text of the test messages, the same as in the firmware), `fake_device.py` (self-test only). The logs (device console, RNS) stay in the run's directory unless everything passed
(`--keep` keeps them always).
