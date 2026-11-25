# Prebuilt protocol core

`bothy-xtensa-esp32s3/small/libratspeak_protocol.a` is Bothy's own build of the Rust protocol core (rsReticulumLite +
rsLXMFLite) for the ESP32-S3, SMALL profile, **without rsLXST** (owner decision D3, `docs/16-decision-log.md`).
Rebuild it with `protocol/build-xtensa-bothy.sh`; `PROVENANCE.txt` records the toolchain, the source commits and the
SHA-256. A clean rebuild reproduces the same bytes.

Ratspeak's own archives (`xtensa-esp32s3/{small,micro}`) were removed from this tree on 2026-11-25: they contain LXST
code under a non-commercial, no-derivatives licence. Ratspeak's inherited envs (`tdeck`, `tpager`, `cardputer`, `m9`)
therefore no longer link; Bothy does not use them.
