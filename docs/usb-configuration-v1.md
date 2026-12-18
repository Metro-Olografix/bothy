# Bothy local USB Configuration protocol (v1)

The host may be a future Web Serial page or ordinary serial program. It must not be trusted automatically, even if hosted at offgrid.olografix.org. The user unlocks, opens Settings > Device & controls > USB Configuration, presses Start and confirms Yes. Serial port 115200 baud (USB Serial/JTAG). Immediately before authorizing, queued stale bytes are drained. The device accepts one transaction for at most 120 seconds, and closes it upon leaving the page or locking. No data are read back other than simple protocol status messages. The existing diagnostic console remains disabled in this build.

UTF-8 lines terminated by LF (CRLF accepted); one ASCII field name and literal UTF-8 value per line, separated at the first "=". No binary frames, escaping or nested objects. Maximum 4096 total bytes, 320 bytes per line, 32 unique fields per transaction. First line exactly BOTHY-CONFIG/1, final line exactly ".". Host should await READY after local confirmation if already connected. Unknown/duplicate fields, malformed values or incomplete Wi-Fi credentials reject the whole frame. Never send secrets in URLs, logs or diagnostic captures. Device does not echo the payload to serial.

Example (replace placeholders with administrator-provided data):

    BOTHY-CONFIG/1
    device_name=Bothy
    hub_host=hub.example.org
    hub_port=4242
    rrc_hub=0123456789abcdef0123456789abcdef
    wifi_on=1
    .

The example host and RRC hash are synthetic, NOT Olografix endpoints. Obtain the actual Reticulum TCP host, port, IFAC and RRC service destination from the operator. TCP host and RRC hash are different kinds of addresses. Use the RRC service destination, not the TCP transport identity.

| Fields | Values |
|---|---|
| device_name | Nonempty, up to 16 valid characters and 32 UTF-8 bytes |
| lxmf_name, rrc_name, bt_name, espnow_name | Same limit; empty restores inherited name |
| hub_host, hub_port | Hostname / unicast IPv4 (empty removes TCP host); port 1–65535 |
| rrc_hub | 32 hex characters, RRC service destination |
| lora_ifac_name, lora_ifac_passphrase, hub_ifac_name, hub_ifac_passphrase | up to 63 bytes, empty explicitly removes value |
| wifi_ssid, wifi_password | both together; SSID 1–32 bytes, password 8–63 bytes or blank for open network. Added/replaced as first stored network. |
| wifi_address, wifi_mask, wifi_gateway, wifi_dns, wifi_dns2 | Optional IPv4 static configuration in the same SSID/password transaction; address/mask/gateway/primary DNS required together; secondary DNS optional. Omit for DHCP. |
| wifi_on, modem_power, bluetooth_on, gnss_on, lora_power, ntp_enabled, propagation, show_shortcuts, touch_feedback, key_sound, kbd_backlight, motion_wake, step_counter, mute_audio | 0 or 1 |
| ntp_server | Valid hostname or unicast IPv4 |
| uplink_priority | 0 Wi-Fi then LTE; 1 LTE then Wi-Fi; 2 Wi-Fi only; 3 LTE only |
| lte_data | 0 off, 1 on demand, 2 always |
| lte_sync_min | 0–1440 minutes |
| announce_min | 0, or 30–360 minutes (normalized by existing mesh policy) |
| language | 0 EN, 1 IT, 2 ES |
| font_pack | 0 Open Sans, 1 Atkinson, 2 DejaVu Mono, 3 ProgCleanCo |
| font_size | 0 compact, 1 standard, 2 large |
| audio_volume (V4.8) | 0–100 local playback master gain; independent from mute and modem call gain |
| timezone | index from src/ui/ClockSettings.h |
| frontlight | 0–3 |
| wallpaper | 0 original, 1 dish, 2 cyberdeck |

For security, not a general-purpose remote management API: does not modify PIN/identity keys, RF plan/TX limits, radio silence, ratchet policy, SIM PIN/PUK, emergency recipients, eFuse, flash encryption, files, executable code or arbitrary AT commands. These remain local or outside the supported interface. The protocol is local USB only; this does not add remote Wi-Fi access.

The screen shows received fields and redacts passwords/passphrases; Apply commits through the same Settings path used by manual configuration, then the RRC provisioning request waits for the RRC preference store. Wi-Fi network lists, uplink/IFAC, TCP, LTE, GNSS, etc. use existing live service paths. Status replies:
* BOTHY-CONFIG/1 READY
* BOTHY-CONFIG/1 REVIEW — still not applied; wait for local owner approval
* BOTHY-CONFIG/1 INVALID or EXPIRED — no parameters applied
* BOTHY-CONFIG/1 APPLY-REQUESTED — local approval received and runtime configuration requested; individual persistence/service failures or network unreachability are still possible. Inspect Settings and link status. No transactional guarantee across multiple NVS/SD stores under abrupt power loss.

For CLI: install pyserial (py -m pip install pyserial), then py scripts/usb-config.py --port COM21 --file config.json. Keep JSON private. For Web Serial, use a user-initiated serial request and send the same UTF-8 frame. No website is created here.
