# Bothy ESP-NOW room, BNC/1

ESP-NOW defines transport, not a standardized application chat format. Cardputer firmware projects have incompatible application payloads; a plaintext or CRC-only implementation conflicts with the owner's priority for secure messaging. Implemented an open, compact authenticated room wire format rather than claim compatibility with arbitrary Cardputer chat projects.

References: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/network/esp_now.html ; examples of differing Cardputer applications https://github.com/GraysonReid2011/Esp-now-chat-firmware and https://github.com/7h30th3r0n3/Evil-M5Project/wiki/EvilChatMesh .

ESP-NOW v1-sized broadcast payload, at most 226 bytes. All integer byte lengths are single byte. No struct padding or machine endianness.

| Offset | Bytes | Value |
|---|---:|---|
| 0 | 4 | ASCII B,N,C then 0x01 |
| 4 | 12 | random AES-GCM nonce |
| 16 | variable | ciphertext |
| end-16 | 16 | AES-GCM tag |

AES-128-GCM, with the four magic/version bytes as associated data. Plaintext:
name_len:u8 | text_len:u8 | name UTF-8 | text UTF-8.
Name 1–32 bytes, text 1–160 bytes. No NUL terminator. Use a randomly generated, shared 128-bit nonzero key as 32 hexadecimal characters (not a human password). Python: python -c "import secrets; print(secrets.token_hex(16))". Enter on each trusted peer. The message send result means local radio enqueue, not recipient delivery. Receivers authenticate before interpreting contents, reject invalid lengths/versions, suppress recent authenticated nonces using a 64-entry RAM cache and bound receive queues to four packets. Up to 12 transcript lines in RAM, cleared on leave. No network background task that listens while locked.

Security scope: group authentication/confidentiality, not individual identity verification or forward secrecy; anyone with the room key can impersonate a room member. Replay protection is bounded and does not survive closing/restarting. MACs, Wi-Fi channel and traffic lengths may be observable. No internet gateway, no mesh rebroadcast, no delivery receipt. Both devices must actually be on the same STA channel. If associated to different AP channels they cannot communicate. No compatibility claim with Nintendo DS, Bitchat or unrelated Cardputer apps. Cardputer developers can implement the documented payload using the same ESP-IDF GCM and ESP-NOW primitives.
