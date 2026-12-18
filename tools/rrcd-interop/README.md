# RRC wire interoperability
This host-only test compiles the **actual** Bothy Rust RRC codec via a path
module, builds a C-compatible test shim, and validates both directions against
Metro Olografix rrcd (tested against the supplied rrcd 0.6.2 snapshot).

On Linux, with Rust/Cargo and the server's Python dependencies installed:

```sh
cargo build --locked --release --manifest-path tools/rrcd-interop/Cargo.toml
python tools/rrcd-interop/check.py /path/to/rrcd-main \
  tools/rrcd-interop/target/release/libbothy_rrc_wire_test.so
```

The optional `--offline-fixtures` mode uses an independent, limited CBOR fixture
codec when cbor2 is unavailable and a transport stub when Reticulum is absent.
It still calls rrcd's actual envelope validator and welcome-message helper.
It does not establish a Reticulum link or validate cryptography, RF or reconnect
behaviour. Test with actual cbor2 and a live local rrcd before merge. No server
source or dependency binaries are copied into Bothy.

## Actual Reticulum loopback

With real `rns`, `cbor2` and the rrcd dependencies installed, run:

    python tools/rrcd-interop/live.py /path/to/rrcd-main \
      tools/rrcd-interop/target/release/libbothy_rrc_wire_test.so

This runs the real server and exercises HELLO, JOIN, room messages and PART
through a local encrypted Reticulum link. It does not exercise board RF.
