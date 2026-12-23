//! Bothy roadmap step A9 ("interop, host"): the Rust side of the Python <-> Rust interop harness.
//!
//! Licensed under the Reticulum License (see ../../../LICENSE). This is a test harness, not a
//! dataset: it exercises the ratspeak-derived core Bothy ships against Python RNS/LXMF.
//!
//! `tools/interop/interop.py` drives this binary in two stages and exchanges JSON files:
//!
//! * `stage1 <py1.json> <out.json>`: verify what Python produced first (identities, announces,
//!   IFAC frames, path requests, LXMF announce app_data) and emit what Bothy produces (announces,
//!   LXMF messages to the Python identity, IFAC frames, path requests).
//! * `stage2 <py2.json> <out.json>`: verify LXMF messages Python encrypted to Bothy, and Python's
//!   voice memos (LXMF FIELD_AUDIO, Codec2 700C).
//!
//! Voice memos (AUD rows, owner decision D21) use Bothy's Codec2 700C C ABI
//! (`src/audio/Codec2Voice.cpp` on upstream Codec2, LGPL-2.1), linked by `build.rs`; no LXST code.
//!
//! Everything goes through the `rs_handheld_*` C ABI the firmware links
//! (`protocol/include/ratspeak_protocol.h`), including the D8 network-policy functions (stamp
//! policy, destination / path-request stamp jobs, IFAC, ratchet enforcement). Rows whose `layer`
//! is `lite` call rns-lite-core / lxmf-lite-core directly because the C ABI has no entry point
//! for that feature (LXMF fields, raw IFAC key derivation).
//!
//! Each check becomes one result row: `{id, dir, layer, check, status, detail}` where status is
//! PASS / FAIL / XFAIL (known gap, expected to fail) / XPASS (a known gap no longer reproduces)
//! / INFO. The Python orchestrator prints the table and sets the exit code.

use std::alloc::{Layout, alloc_zeroed, dealloc};
use std::fs;
use std::mem::MaybeUninit;
use std::time::Instant;

use ratspeak_protocol::*;
use rns_lite_core::identity::LocalIdentity;
use rns_lite_core::ifac::derive_ifac_key;
use rns_lite_core::wire::PacketView;
use serde_json::{Value, json};

// ---- Fixed inputs (deterministic vectors; never use fixed entropy on a device) ---------------

/// Wall clock for every Rust-side ratchet / announce-order decision: 2026-11-25T00:00:00Z.
const WALL_SECS: u64 = 1_795_564_800;
const UPTIME_MS: u64 = 60_000;
const RATCHET_ENTROPY: [u8; 32] = [0x5A; 32];
const RNG_SEED: [u8; 5] = [0xB0, 0x7B, 0x1A, 0x09, 0x01];
const EPHEMERAL: [u8; 32] = [0x33; 32];
const IV: [u8; 16] = [0x44; 16];
/// Interface id 0 = the LoRa interface, as in the firmware pump.
const IFACE: u8 = 0;
/// LXMF timestamp of every Bothy-built message (float seconds, like Python's time.time()).
const LXMF_TS: f64 = 1_795_564_800.25;
/// Attempts per stamp step call: what one service-loop slice would test on the host.
const STEP: u32 = 1 << 20;

// ---- Small helpers ----------------------------------------------------------------------------

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn unhex(s: &str) -> Vec<u8> {
    assert!(s.len() % 2 == 0, "odd hex length");
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).expect("bad hex"))
        .collect()
}

fn unhex_n<const N: usize>(s: &str) -> [u8; N] {
    let v = unhex(s);
    v.as_slice().try_into().unwrap_or_else(|_| panic!("expected {N} bytes, got {}", v.len()))
}

fn hs(v: &Value, key: &str) -> String {
    v[key].as_str().unwrap_or_else(|| panic!("missing string field {key}")).to_string()
}

struct Results(Vec<Value>);

impl Results {
    fn push(&mut self, id: &str, dir: &str, layer: &str, check: &str, status: &str, detail: String) {
        self.0.push(json!({
            "id": id, "dir": dir, "layer": layer, "check": check, "status": status, "detail": detail
        }));
    }
    /// PASS when `ok`, FAIL otherwise.
    fn expect(&mut self, id: &str, dir: &str, layer: &str, check: &str, ok: bool, detail: String) {
        self.push(id, dir, layer, check, if ok { "PASS" } else { "FAIL" }, detail);
    }
}

/// One `rs_handheld_rns_t` context with Bothy's identity, optionally with an open transport node
/// in a caller-owned buffer, opened the way `ProtocolRuntime.cpp:288-291` does (endpoint posture,
/// transport id = identity hash).
struct Ctx {
    ptr: *mut RsHandheldRns,
    node: Option<(*mut u8, Layout)>,
}

impl Ctx {
    fn new(prv: &[u8; 64]) -> Self {
        let mut ptr: *mut RsHandheldRns = std::ptr::null_mut();
        unsafe {
            assert_eq!(rs_handheld_rns_init(&mut ptr), RsHandheldStatus::Ok);
            assert_eq!(rs_handheld_rns_load_identity(ptr, prv), RsHandheldStatus::Ok);
        }
        Ctx { ptr, node: None }
    }

    fn identity_hash(&self) -> [u8; 16] {
        let mut h = [0u8; 16];
        assert_eq!(unsafe { rs_handheld_rns_identity_hash(self.ptr, &mut h) }, RsHandheldStatus::Ok);
        h
    }

    fn dest_hash(&self) -> [u8; 16] {
        let mut h = [0u8; 16];
        assert_eq!(unsafe { rs_handheld_rns_destination_hash(self.ptr, &mut h) }, RsHandheldStatus::Ok);
        h
    }

    fn policy(&self) -> RsHandheldStampPolicy {
        let mut p = RsHandheldStampPolicy::default();
        assert_eq!(unsafe { rs_handheld_rns_get_stamp_policy(self.ptr, &mut p) }, RsHandheldStatus::Ok);
        p
    }

    fn set_policy(&self, p: &RsHandheldStampPolicy) {
        assert_eq!(unsafe { rs_handheld_rns_set_stamp_policy(self.ptr, p) }, RsHandheldStatus::Ok);
    }

    fn open_node(mut self) -> Self {
        let size = rs_handheld_rns_transport_size(RS_HANDHELD_PROFILE_SMALL);
        let align = rs_handheld_rns_transport_align(RS_HANDHELD_PROFILE_SMALL);
        let layout = Layout::from_size_align(size, align).expect("node layout");
        let buf = unsafe { alloc_zeroed(layout) };
        assert!(!buf.is_null());
        let tid = self.identity_hash();
        unsafe {
            assert_eq!(
                rs_handheld_rns_open_transport(self.ptr, RS_HANDHELD_PROFILE_SMALL, &tid, 0, buf, size),
                RsHandheldStatus::Ok
            );
            // LoRa interface 0, generation 1, full mode, ~SF8/BW125 bitrate, outbound.
            assert_eq!(
                rs_handheld_rns_update_interface(self.ptr, IFACE, 1, RS_HANDHELD_IFACE_MODE_FULL, 3125, 1),
                RsHandheldStatus::Ok
            );
        }
        self.node = Some((buf, layout));
        self
    }

    /// Rotate (prepare + "persist" + commit) the own ratchet ring, as RustRatchetStore does.
    fn rotate_ratchet(&self) -> [u8; 32] {
        let mut blob = vec![0u8; RS_HANDHELD_RATCHET_RING_BLOB_MAX];
        let (mut len, mut action, mut public) = (0usize, -1i32, [0u8; 32]);
        unsafe {
            assert_eq!(
                rs_handheld_rns_ratchet_prepare(
                    self.ptr, &RATCHET_ENTROPY, WALL_SECS, UPTIME_MS, blob.as_mut_ptr(), blob.len(),
                    &mut len, &mut action, &mut public,
                ),
                RsHandheldStatus::Ok
            );
            if action == 1 || action == 2 {
                assert_eq!(
                    rs_handheld_rns_ratchet_commit(self.ptr, blob.as_ptr(), len, &mut public),
                    RsHandheldStatus::Ok
                );
            }
        }
        public
    }

    /// Prepare + commit the signed 40-bit announce-order state; returns the committed wire value.
    fn commit_announce_order(&self) -> u64 {
        let mut blob = [0u8; RS_HANDHELD_ANNOUNCE_STATE_BLOB_MAX];
        let (mut len, mut value, mut ready) = (0usize, 0u64, 0i32);
        unsafe {
            assert_eq!(
                rs_handheld_rns_announce_state_prepare(
                    self.ptr, WALL_SECS, blob.as_mut_ptr(), blob.len(), &mut len, &mut value, &mut ready,
                ),
                RsHandheldStatus::Ok
            );
            if ready == 1 {
                assert_eq!(
                    rs_handheld_rns_announce_state_commit(self.ptr, blob.as_ptr(), len, &mut value),
                    RsHandheldStatus::Ok
                );
            }
        }
        value
    }

    /// Build an announce frame exactly like `ProtocolRuntime::buildAnnouncePacket`.
    fn announce_frame(&self, ratchet: Option<&[u8; 32]>, app: &[u8]) -> Vec<u8> {
        self.announce_frame_as(0, ratchet, app)
    }

    /// `context`: 0 for an announce, 0x0B for the answer to a path request (RustWire::CTX_PATH_RESPONSE).
    fn announce_frame_as(&self, context: u8, ratchet: Option<&[u8; 32]>, app: &[u8]) -> Vec<u8> {
        let order = self.commit_announce_order();
        let (mut out, mut len, mut dest) = ([0u8; 600], 0usize, [0u8; 16]);
        let st = unsafe {
            rs_handheld_rns_announce(
                self.ptr, &RNG_SEED, order, ratchet.map_or(std::ptr::null(), |r| r as *const _),
                app.as_ptr(), app.len(), out.as_mut_ptr(), out.len(), &mut len, &mut dest,
            )
        };
        assert_eq!(st, RsHandheldStatus::Ok, "announce");
        frame(1, context, ratchet.is_some(), &dest, &out[..len])
    }

    fn ingest(&self, raw: &[u8], now_ms: u64) -> (RsHandheldStatus, i32) {
        let mut action = -1i32;
        let mut ev = zeroed::<RsHandheldAnnounceEvent>();
        let mut local = zeroed::<RsHandheldLocalFrame>();
        let st = unsafe {
            rs_handheld_rns_packet_ingest(self.ptr, raw.as_ptr(), raw.len(), IFACE, now_ms, &mut action, &mut *ev, &mut *local)
        };
        (st, action)
    }

    fn has_path(&self, dest: &[u8; 16], now_ms: u64) -> i32 {
        let mut has = 0i32;
        unsafe { rs_handheld_rns_has_path(self.ptr, dest, now_ms, &mut has) };
        has
    }

    fn take_outbound(&self) -> Vec<u8> {
        let mut out = [0u8; 600];
        let (mut len, mut ident, mut targets, mut gens, mut lifetime) =
            (0usize, 0u64, 0u8, [0u32; 7], [0u8; RS_HANDHELD_TX_LIFETIME_BYTES]);
        let st = unsafe {
            rs_handheld_rns_outbound_select(self.ptr, 0, 0, &[1; 7], 1, out.as_mut_ptr(), out.len(), &mut len,
                &mut ident, &mut targets, &mut gens, &mut lifetime)
        };
        assert_eq!(st, RsHandheldStatus::Ok, "outbound_select");
        out[..len].to_vec()
    }

    fn ifac_configure(&self, iface: u8, name: Option<&str>, pass: Option<&str>, size: u8) -> RsHandheldStatus {
        let (n, p) = (name.unwrap_or(""), pass.unwrap_or(""));
        unsafe { rs_handheld_rns_ifac_configure(self.ptr, iface, n.as_ptr(), n.len(), p.as_ptr(), p.len(), size) }
    }

    fn ifac(&self, mask: bool, iface: u8, input: &[u8]) -> (RsHandheldStatus, Vec<u8>) {
        let (mut out, mut len) = ([0u8; 600], 0usize);
        let f = if mask { rs_handheld_rns_ifac_mask } else { rs_handheld_rns_ifac_unmask };
        let st = unsafe { f(self.ptr, iface, input.as_ptr(), input.len(), out.as_mut_ptr(), out.len(), &mut len) };
        (st, out[..len].to_vec())
    }
}

impl Drop for Ctx {
    fn drop(&mut self) {
        unsafe { rs_handheld_rns_shutdown(self.ptr) };
        if let Some((buf, layout)) = self.node.take() {
            unsafe { dealloc(buf, layout) };
        }
    }
}

// ---- Voice memos: Bothy's Codec2 700C C ABI (src/audio/Codec2Voice.cpp, linked by build.rs) ----

// The firmware gets these from src/audio (the protocol crate's own voice.rs needs `lxst`, which is off).
// Statuses are returned as i32 and compared with `RsHandheldStatus::... as i32`.
unsafe extern "C" {
    fn rs_handheld_voice_codec_size() -> usize;
    fn rs_handheld_voice_codec_align() -> usize;
    fn rs_handheld_voice_codec_init(storage: *mut u8, capacity: usize, profile: u32) -> i32;
    fn rs_handheld_voice_codec_encode_frame(
        storage: *mut u8,
        pcm: *const i16,
        samples: usize,
        out: *mut u8,
        capacity: usize,
    ) -> i32;
    fn rs_handheld_voice_codec_decode_frame(
        storage: *mut u8,
        payload: *const u8,
        length: usize,
        pcm: *mut i16,
        capacity: usize,
    ) -> i32;
    fn rs_handheld_voice_codec_clear(storage: *mut u8);
    /// tests/audio/speech_signal.c: deterministic synthetic speech-like PCM (8 kHz, mono).
    fn bothy_speech_signal(out: *mut i16, samples: usize, seed: u32);
}

/// The memo profile VoiceWorker initialises (VoiceWorker.cpp MemoProfile): Codec2 700C, 320 samples -> 4 bytes.
const MEMO_PROFILE: u32 = 0x10;
const FRAME_SAMPLES: usize = 320;
const FRAME_BYTES: usize = 4;

/// One codec storage block, allocated with the queried size and alignment as VoiceWorker does.
struct Codec {
    ptr: *mut u8,
    layout: Layout,
}

impl Codec {
    fn new() -> Self {
        let layout = unsafe { Layout::from_size_align(rs_handheld_voice_codec_size(), rs_handheld_voice_codec_align()) }
            .expect("codec layout");
        let ptr = unsafe { alloc_zeroed(layout) };
        assert!(!ptr.is_null());
        let st = unsafe { rs_handheld_voice_codec_init(ptr, layout.size(), MEMO_PROFILE) };
        assert_eq!(st, RsHandheldStatus::Ok as i32, "codec init");
        Codec { ptr, layout }
    }

    fn encode(&self, pcm: &[i16]) -> Option<Vec<u8>> {
        let mut bits = vec![0u8; pcm.len() / FRAME_SAMPLES * FRAME_BYTES];
        for (frame, out) in pcm.chunks_exact(FRAME_SAMPLES).zip(bits.chunks_exact_mut(FRAME_BYTES)) {
            let st = unsafe {
                rs_handheld_voice_codec_encode_frame(self.ptr, frame.as_ptr(), FRAME_SAMPLES, out.as_mut_ptr(), FRAME_BYTES)
            };
            if st != RsHandheldStatus::Ok as i32 {
                return None;
            }
        }
        Some(bits)
    }

    fn decode(&self, bits: &[u8]) -> Option<Vec<i16>> {
        let mut pcm = vec![0i16; bits.len() / FRAME_BYTES * FRAME_SAMPLES];
        for (frame, out) in bits.chunks_exact(FRAME_BYTES).zip(pcm.chunks_exact_mut(FRAME_SAMPLES)) {
            let st = unsafe {
                rs_handheld_voice_codec_decode_frame(self.ptr, frame.as_ptr(), FRAME_BYTES, out.as_mut_ptr(), FRAME_SAMPLES)
            };
            if st != RsHandheldStatus::Ok as i32 {
                return None;
            }
        }
        Some(pcm)
    }
}

impl Drop for Codec {
    fn drop(&mut self) {
        unsafe {
            rs_handheld_voice_codec_clear(self.ptr);
            dealloc(self.ptr, self.layout);
        }
    }
}

fn pcm_bytes(pcm: &[i16]) -> Vec<u8> {
    pcm.iter().flat_map(|v| v.to_le_bytes()).collect()
}

fn pcm_from_bytes(bytes: &[u8]) -> Vec<i16> {
    bytes.chunks_exact(2).map(|b| i16::from_le_bytes([b[0], b[1]])).collect()
}

fn rms(pcm: &[i16]) -> f64 {
    if pcm.is_empty() {
        return 0.0;
    }
    (pcm.iter().map(|&v| f64::from(v) * f64::from(v)).sum::<f64>() / pcm.len() as f64).sqrt()
}

fn zeroed<T>() -> Box<T> {
    // SAFETY: only used for the plain-old-data #[repr(C)] ABI structs (integers, byte arrays, f64).
    unsafe { Box::new(MaybeUninit::<T>::zeroed().assume_init()) }
}

/// Bothy's LXMF announce app_data, byte-for-byte what `src/core/util/AnnounceData.cpp:9-22`
/// emits: fixarray(3) [bin8 name, nil stamp cost, empty fixarray of SF_* flags].
fn bothy_app_data(name: &str) -> Vec<u8> {
    let mut v = vec![0x93, 0xC4, name.len() as u8];
    v.extend_from_slice(name.as_bytes());
    v.extend_from_slice(&[0xC0, 0x90]);
    v
}

/// Frame a payload exactly like the firmware: HEADER_1 broadcast, hops 0, through
/// `rs_handheld_rns_packet_build_flagged`.
fn frame(packet_type: i32, context: u8, context_flag: bool, dest: &[u8; 16], payload: &[u8]) -> Vec<u8> {
    let mut out = [0u8; 600];
    let mut len = 0usize;
    let st = unsafe {
        rs_handheld_rns_packet_build_flagged(
            0, packet_type, 0, context, i32::from(context_flag), std::ptr::null(), dest,
            payload.as_ptr(), payload.len(), out.as_mut_ptr(), out.len(), &mut len,
        )
    };
    assert_eq!(st, RsHandheldStatus::Ok, "packet_build_flagged");
    out[..len].to_vec()
}

fn status_name(st: RsHandheldStatus) -> String {
    format!("{st:?}")
}

/// Run the destination-stamp job through the C ABI the way the firmware would: begin, step in
/// bounded slices, persist the job struct half way and resume from the copy, then load the stamp.
/// Returns the stamp, which is what the firmware keeps in flash.
fn destination_stamp(r: &mut Results, ctx: &Ctx) -> [u8; 14] {
    let mut job = RsHandheldDestStamp::default();
    assert_eq!(unsafe { rs_handheld_rns_dest_stamp_begin(ctx.ptr, &mut job) }, RsHandheldStatus::Ok);
    let t0 = Instant::now();
    let (mut calls, mut persisted) = (0u32, false);
    loop {
        calls += 1;
        match unsafe { rs_handheld_rns_dest_stamp_step(ctx.ptr, &mut job, STEP) } {
            RsHandheldStatus::Pending => {
                if calls == 8 && !persisted {
                    // "Reboot": the caller stores the 48-byte job verbatim and resumes from it.
                    let bytes: [u8; 48] = unsafe { std::mem::transmute(job) };
                    job = unsafe { std::mem::transmute::<[u8; 48], RsHandheldDestStamp>(bytes) };
                    persisted = true;
                }
            }
            RsHandheldStatus::Ok => break,
            other => panic!("dest_stamp_step -> {other:?}"),
        }
    }
    let secs = t0.elapsed().as_secs_f64();
    let mut value = 0u32;
    let st = unsafe { rs_handheld_rns_dest_stamp_load(ctx.ptr, &job.stamp, &mut value) };
    r.expect("STAMP-1", "Rust", "C ABI", "destination stamp job: begin/step (resumed from a persisted copy)/load",
        st == RsHandheldStatus::Ok && value >= u32::from(job.target_fp),
        format!("load -> {}; value {:.2} >= target {:.2}", status_name(st), value as f64 / 256.0, job.target_fp as f64 / 256.0));
    r.push("STAMP-2", "Rust", "C ABI", "destination stamp search cost on the host (one core, SHA-NI)", "INFO",
        format!("{} attempts in {calls} steps of {STEP}, {secs:.1} s ({:.1} M/s); one-off per identity",
            job.next_counter, job.next_counter as f64 / secs / 1e6));
    job.stamp
}

// ---- Stage 1 ----------------------------------------------------------------------------------

fn stage1(input: &Value) -> Value {
    let mut r = Results(Vec::new());
    let bothy_prv: [u8; 64] = unhex_n(&hs(input, "bothy_private_key"));
    let py_pub: [u8; 64] = unhex_n(&hs(input, "python_public_key"));
    let py_dest: [u8; 16] = unhex_n(&hs(input, "python_lxmf_dest"));

    // -- ID-1: identity hash / lxmf.delivery destination hash from the same private keys --------
    for v in input["identities"].as_array().unwrap() {
        let prv: [u8; 64] = unhex_n(&hs(v, "private_key"));
        let (mut idh, mut public) = ([0u8; 16], [0u8; 64]);
        let st = unsafe { rs_handheld_rns_validate_identity(&prv, &mut idh, &mut public) };
        let ctx = Ctx::new(&prv);
        let dest = ctx.dest_hash();
        let ok = st == RsHandheldStatus::Ok
            && hex(&idh) == hs(v, "identity_hash")
            && hex(&public) == hs(v, "public_key")
            && hex(&dest) == hs(v, "lxmf_delivery_hash")
            && hex(&ctx.identity_hash()) == hs(v, "identity_hash");
        r.expect(
            "ID-1", "Py->Rust", "C ABI",
            &format!("identity '{}': same private key -> same public key, identity hash, lxmf.delivery hash", hs(v, "label")),
            ok,
            format!("rust id={} dest={} | py id={} dest={}", hex(&idh), hex(&dest), hs(v, "identity_hash"), hs(v, "lxmf_delivery_hash")),
        );
    }

    // -- Bothy's default network policy -------------------------------------------------------------
    let p = Ctx::new(&bothy_prv).policy();
    r.expect("POL-0", "Rust", "C ABI", "Bothy default stamp policy = RNS 1.6.1 defaults (check, stamp own announces and PRs, no enforcement)",
        (p.stamps_enabled, p.stamps_enforced, p.stamp_destinations, p.stamp_prs) == (1, 0, 1, 1),
        format!("enabled/enforced/destinations/prs = {}/{}/{}/{}; costs fp {}/{}/{}/{}", p.stamps_enabled, p.stamps_enforced,
            p.stamp_destinations, p.stamp_prs, p.destination_cost_fp, p.destination_value_fp, p.pr_cost_fp, p.pr_value_fp));

    // -- ANN-*: Python announces validated by Rust -----------------------------------------------
    let mut py_ratchet: Option<[u8; 32]> = None;
    for a in input["announces"].as_array().unwrap() {
        let raw = unhex(&hs(a, "raw"));
        let label = hs(a, "label");
        let id = hs(a, "id");
        let view = PacketView::parse(&raw).expect("python announce parses");
        let dest = view.header.destination_hash;
        let flag = view.header.flags.context_flag;
        let mut ev = zeroed::<RsHandheldAnnounceEvent>();
        let st = unsafe {
            rs_handheld_rns_announce_ingest(
                view.payload.as_ptr(), view.payload.len(), &dest, i32::from(flag),
                std::ptr::null(), &mut *ev,
            )
        };
        let expect_valid = a["expect_valid"].as_bool().unwrap();
        if !expect_valid {
            r.expect("ANN-3", "Py->Rust", "C ABI", &format!("{label}: rejected"), st == RsHandheldStatus::ErrCrypto,
                format!("announce_ingest -> {}", status_name(st)));
            continue;
        }
        let app = &ev.app_data[..ev.app_data_len as usize];
        let exp_app = unhex(&hs(a, "app_data_unstamped"));
        let exp_ratchet = a["ratchet"].as_str().map(unhex);
        let ratchet_ok = match &exp_ratchet {
            Some(rt) => ev.has_ratchet == 1 && ev.ratchet[..] == rt[..],
            None => ev.has_ratchet == 0,
        };
        let ok = st == RsHandheldStatus::Ok
            && hex(&ev.identity_hash) == hs(a, "identity_hash")
            && hex(&ev.public_key) == hs(a, "public_key")
            && ratchet_ok
            && app == exp_app.as_slice();
        r.expect(&id, "Py->Rust", "C ABI",
            &format!("{label}: signature, dest binding, ratchet, app_data (stamp ext stripped)"), ok,
            format!("status={} has_ratchet={} app_data={} (expected {})", status_name(st), ev.has_ratchet, hex(app), hex(&exp_app)));
        if ev.has_ratchet == 1 {
            py_ratchet = Some(ev.ratchet);
        }

        // Same frame through the full packet ingest path, default policy and enforcing policy.
        let node = Ctx::new(&bothy_prv).open_node();
        let (st2, action) = node.ingest(&raw, 1_000);
        let has_path = node.has_path(&dest, 1_500);
        r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: packet_ingest learns the announce and a path"),
            st2 == RsHandheldStatus::Ok && action == 2 && has_path == 1,
            format!("status={} action={action} (2=LearnedAnnounce) has_path={has_path}", status_name(st2)));
        let node = Ctx::new(&bothy_prv).open_node();
        let mut p = node.policy();
        p.stamps_enforced = 1;
        node.set_policy(&p);
        let (st3, action) = node.ingest(&raw, 1_000);
        let has_path = node.has_path(&dest, 1_500);
        let stamped = a["stamped"].as_bool().unwrap();
        r.expect("ANN-10", "Py->Rust", "C ABI",
            &format!("{label}: Bothy with stamps_enforced {}", if stamped { "learns it" } else { "drops it" }),
            st3 == RsHandheldStatus::Ok && (has_path == 1) == stamped,
            format!("status={} action={action} has_path={has_path}", status_name(st3)));
    }

    // -- LXMF announce app_data: Rust reads the LXMF delivery stamp cost Python announces ---------
    for c in input["delivery_costs"].as_array().unwrap() {
        let data = unhex(&hs(c, "app_data"));
        let (mut known, mut cost) = (0u8, 0u16);
        let st = unsafe { rs_handheld_lxmf_delivery_cost(data.as_ptr(), data.len(), &mut known, &mut cost) };
        let ok = st == RsHandheldStatus::Ok
            && u64::from(known) == c["known"].as_u64().unwrap()
            && u64::from(cost) == c["cost_fp"].as_u64().unwrap();
        r.expect("ANN-8", "Py->Rust", "C ABI", &format!("LXMF announce app_data '{}': delivery stamp cost", hs(c, "label")), ok,
            format!("known={known} cost_fp={cost} (expected known={} cost_fp={})", c["known"], c["cost_fp"]));
    }

    // -- IFAC: Python-masked frames through the C ABI ---------------------------------------------
    for f in input["ifac"].as_array().unwrap() {
        let label = hs(f, "label");
        let name = f["network_name"].as_str();
        let pass = f["passphrase"].as_str();
        let size = f["size"].as_u64().unwrap() as u8;
        let key = derive_ifac_key(name, pass).expect("ifac key");
        r.expect("IFAC-1", "both", "lite", &format!("IFAC key derivation '{label}' (key stays inside the C ABI)"),
            hex(&key) == hs(f, "key"), format!("rust={}… python={}…", &hex(&key)[..16], &hs(f, "key")[..16]));
        let masked = unhex(&hs(f, "masked"));
        let plain = unhex(&hs(f, "plain"));
        let ctx = Ctx::new(&bothy_prv).open_node();
        let mut off_size = 99u8;
        unsafe { rs_handheld_rns_ifac_size(ctx.ptr, IFACE, &mut off_size) };
        let st_cfg = ctx.ifac_configure(IFACE, name, pass, size);
        assert_eq!(ctx.ifac_configure(1, name, Some("not-the-network-passphrase"), size), RsHandheldStatus::Ok);
        let (st, out) = ctx.ifac(false, IFACE, &masked);
        r.expect("IFAC-2", "Py->Rust", "C ABI", &format!("'{label}' size {size}: ifac_unmask authenticates a Python-masked frame"),
            off_size == 0 && st_cfg == RsHandheldStatus::Ok && st == RsHandheldStatus::Ok && out == plain,
            format!("default size {off_size} (off); configure -> {}; unmask -> {}", status_name(st_cfg), status_name(st)));
        let (st_wrong, _) = ctx.ifac(false, 1, &masked);
        let (st_clear, _) = ctx.ifac(false, IFACE, &plain);
        r.expect("IFAC-4", "Py->Rust", "C ABI", &format!("'{label}': wrong passphrase and clear frame on an IFAC interface are dropped"),
            st_wrong == RsHandheldStatus::ErrCrypto && st_clear == RsHandheldStatus::ErrCrypto,
            format!("wrong key -> {}; clear frame -> {}", status_name(st_wrong), status_name(st_clear)));
        if st == RsHandheldStatus::Ok {
            let (st_in, action) = ctx.ingest(&out, 1_000);
            r.expect("IFAC-7", "Py->Rust", "C ABI", &format!("'{label}': unmasked Python announce accepted by packet_ingest"),
                st_in == RsHandheldStatus::Ok && action == 2, format!("status={} action={action}", status_name(st_in)));
        }
    }

    // -- PR: Python path requests for Bothy's destination, default and enforcing policy ----------
    for p in input["path_requests"].as_array().unwrap() {
        let raw = unhex(&hs(p, "raw"));
        let stamped = p["stamped"].as_bool().unwrap();
        for enforced in [false, true] {
            let node = Ctx::new(&bothy_prv).open_node();
            if enforced {
                let mut pol = node.policy();
                pol.stamps_enforced = 1;
                node.set_policy(&pol);
            }
            let (st, action) = node.ingest(&raw, 2_000);
            let (mut tag, mut tag_len) = ([0u8; 16], 0usize);
            let st_tag = unsafe { rs_handheld_rns_take_own_path_request_tag(node.ptr, &mut tag, &mut tag_len) };
            let seen = st == RsHandheldStatus::Ok && action == 10 && st_tag == RsHandheldStatus::Ok
                && hex(&tag[..tag_len]) == hs(p, "tag");
            if enforced {
                r.expect("PR-5", "Py->Rust", "C ABI",
                    &format!("{}: Bothy with stamps_enforced {}", hs(p, "label"), if stamped { "answers it" } else { "drops it" }),
                    seen == stamped, format!("status={} action={action}", status_name(st)));
            } else {
                r.expect("PR-3", "Py->Rust", "C ABI", &format!("{}: Bothy recognises a path request for its own destination", hs(p, "label")),
                    seen, format!("status={} action={action} (10=PATH_REQUEST_SELF)", status_name(st)));
            }
        }
    }

    // ---- What Bothy emits ------------------------------------------------------------------------
    let mut emit = serde_json::Map::new();
    let me = Ctx::new(&bothy_prv);
    let my_dest = me.dest_hash();
    let lite_id = LocalIdentity::from_private_key(&bothy_prv);
    emit.insert("bothy_identity_hash".into(), json!(hex(&me.identity_hash())));
    emit.insert("bothy_lxmf_dest".into(), json!(hex(&my_dest)));
    emit.insert("bothy_public_key".into(), json!(hex(lite_id.public_key())));
    let app = bothy_app_data("Bothy A9");
    emit.insert("bothy_app_data".into(), json!(hex(&app)));

    let mut announces = Vec::new();
    {
        // Before any destination stamp is held: the documented unstamped fallback.
        let early = Ctx::new(&bothy_prv);
        announces.push(json!({"label": "Bothy announce before a stamp is held (C ABI)", "id": "ANN-9", "layer": "C ABI",
            "raw": hex(&early.announce_frame(None, &app)), "ratchet": null, "stamped": false}));

        // Default policy + destination stamp job + load, then plain and ratcheted announces.
        let ctx = Ctx::new(&bothy_prv);
        let stamp = destination_stamp(&mut r, &ctx);
        announces.push(json!({"label": "Bothy stamped announce, no ratchet (C ABI)", "id": "ANN-4", "layer": "C ABI",
            "raw": hex(&ctx.announce_frame(None, &app)), "ratchet": null, "stamped": true}));
        let ratchet = ctx.rotate_ratchet();
        emit.insert("bothy_ratchet".into(), json!(hex(&ratchet)));
        announces.push(json!({"label": "Bothy stamped announce with ratchet (C ABI)", "id": "ANN-5", "layer": "C ABI",
            "raw": hex(&ctx.announce_frame(Some(&ratchet), &app)), "ratchet": hex(&ratchet), "stamped": true}));

        // After a reboot and a change of name: the stamp from flash, no new search, in an answer to a path request.
        let rebooted = Ctx::new(&bothy_prv);
        assert_eq!(unsafe { rs_handheld_rns_dest_stamp_load(rebooted.ptr, &stamp, std::ptr::null_mut()) }, RsHandheldStatus::Ok);
        announces.push(json!({"label": "Bothy path response after a reboot and a new name, same stamp (C ABI)", "id": "ANN-13",
            "layer": "C ABI", "raw": hex(&rebooted.announce_frame_as(0x0B, None, &bothy_app_data("Bothy renamed"))),
            "ratchet": null, "stamped": true, "name": "Bothy renamed"}));
    }
    emit.insert("announces".into(), Value::Array(announces));

    // -- LXMF Bothy -> Python (C ABI): base key first, then after remembering Python's ratchet ---
    let mut messages = Vec::new();
    {
        let ctx = Ctx::new(&bothy_prv);
        let mut build = |ctx: &Ctx, label: &str, id: &str, title: &str, content: &str, expect_ratchet: bool| {
            let (mut out, mut len, mut dest, mut mid) = ([0u8; 600], 0usize, [0u8; 16], [0u8; 32]);
            let st = unsafe {
                rs_handheld_rns_lxmf_build(ctx.ptr, &py_pub, LXMF_TS, WALL_SECS, UPTIME_MS + 1_000,
                    title.as_ptr(), title.len(), content.as_ptr(), content.len(), &EPHEMERAL, &IV,
                    out.as_mut_ptr(), out.len(), &mut len, &mut dest, &mut mid)
            };
            assert_eq!(st, RsHandheldStatus::Ok, "lxmf_build");
            assert_eq!(dest, py_dest);
            messages.push(json!({"label": label, "id": id, "layer": "C ABI", "raw": hex(&frame(0, 0, false, &dest, &out[..len])),
                "message_id": hex(&mid), "title": title, "content": content, "timestamp": LXMF_TS,
                "source_hash": hex(&my_dest), "fields": {}, "expect_ratchet": expect_ratchet}));
        };
        build(&ctx, "Bothy -> Python, base key (no ratchet known)", "LXMF-4", "A9 base", "Hello from Bothy, base key", false);
        if let Some(rt) = py_ratchet {
            let mut changed = 0i32;
            let st = unsafe { rs_handheld_rns_peer_ratchet_remember(ctx.ptr, &py_dest, &rt, WALL_SECS, UPTIME_MS, &mut changed) };
            assert_eq!(st, RsHandheldStatus::Ok);
            build(&ctx, "Bothy -> Python, to Python's announced ratchet", "LXMF-5", "A9 ratchet", "Hello from Bothy, ratchet", true);

            // Fields: lxmf-lite-core can sign fields, the C ABI lxmf_build cannot (no fields argument).
            let reply_to = [0xABu8; 32];
            let mut reply_field = vec![0xC4, 32];
            reply_field.extend_from_slice(&reply_to);
            let renderer = [0x02u8]; // RENDERER_MARKDOWN as a positive fixint
            let fields: [(u8, &[u8]); 2] = [(0x0F, &renderer), (0x30, &reply_field)];
            let (mut out, mut dest, mut mid) = ([0u8; 600], [0u8; 16], [0u8; 32]);
            let n = lxmf_lite_core::lxmf::build_opportunistic_ratchet_with_fields(
                &lite_id, &py_pub, Some(&rt), LXMF_TS, b"A9 fields", b"**markdown** with reply_to",
                &fields, &EPHEMERAL, &IV, &mut out, &mut dest, &mut mid,
            ).expect("fields build");
            messages.push(json!({"label": "Bothy -> Python with fields (lxmf-lite-core API)", "id": "LXMF-6", "layer": "lite",
                "raw": hex(&frame(0, 0, false, &dest, &out[..n])), "message_id": hex(&mid), "title": "A9 fields",
                "content": "**markdown** with reply_to", "timestamp": LXMF_TS, "source_hash": hex(&my_dest),
                "fields": {"15": "02", "48": hex(&reply_to)}, "expect_ratchet": true}));
        } else {
            r.expect("LXMF-5", "Rust->Py", "C ABI", "Python ratchet available for ratcheted send", false, "no ratchet in Python announce".into());
        }
    }
    emit.insert("messages".into(), Value::Array(messages));

    // -- Voice memo Bothy -> Python (D21): Codec2 700C frames from Bothy's codec, LXMF FIELD_AUDIO via the C ABI --
    // Upstream's decoder draws unvoiced phases from one process-wide generator (codec2_rand, sine.c:652-656): this is the
    // first decode in the process, so its PCM can be compared with a fresh upstream c2dec run.
    let work = std::path::PathBuf::from(hs(input, "work_dir"));
    let mut audio = Vec::new();
    {
        let frames = 375; // 15 s: the recorder limit (memo.rs RS_HANDHELD_MEMO_RECORD_BYTES = 1500 bytes)
        let mut pcm = vec![0i16; frames * FRAME_SAMPLES];
        unsafe { bothy_speech_signal(pcm.as_mut_ptr(), pcm.len(), 0xB07B_0A09) };
        let bits = Codec::new().encode(&pcm).expect("encode");
        let mut info = RsHandheldMemoInfo::default();
        let st_inspect = unsafe { rs_handheld_memo_inspect(RS_HANDHELD_MEMO_MODE, bits.len(), &mut info) };
        r.expect("AUD-1", "Rust", "C ABI",
            "Bothy encodes 15 s of speech-like PCM with Codec2 700C (codec_encode_frame); memo_inspect agrees",
            bits.len() == 1500 && st_inspect == RsHandheldStatus::Ok && info.frames == 375 && info.duration_ms == 15_000
                && info.frame_bytes == 4 && info.frame_samples == 320 && info.sample_rate == 8000,
            format!("{} bytes; memo_inspect -> {} frames={} duration_ms={} profile=0x{:02x}", bits.len(),
                status_name(st_inspect), info.frames, info.duration_ms, info.codec_profile));
        let decoded = Codec::new().decode(&bits).expect("decode");
        let (pcm_in, pcm_dec) = (work.join("aud-bothy-in.raw"), work.join("aud-bothy-dec.raw"));
        fs::write(&pcm_in, pcm_bytes(&pcm)).expect("write pcm");
        fs::write(&pcm_dec, pcm_bytes(&decoded)).expect("write pcm");

        let ctx = Ctx::new(&bothy_prv);
        let (title, content) = ("A9 voice", "Voice memo from Bothy");
        let mut size = 0usize;
        assert_eq!(unsafe { rs_handheld_lxmf_audio_packed_size(title.len(), content.len(), RS_HANDHELD_MEMO_MODE,
            bits.len(), &mut size) }, RsHandheldStatus::Ok);
        let (mut out, mut len, mut dest, mut mid) = (vec![0u8; size], 0usize, [0u8; 16], [0u8; 32]);
        let st = unsafe {
            rs_handheld_rns_lxmf_build_audio(ctx.ptr, &py_pub, LXMF_TS, title.as_ptr(), title.len(), content.as_ptr(),
                content.len(), RS_HANDHELD_MEMO_MODE, bits.as_ptr(), bits.len(), out.as_mut_ptr(), out.len(), &mut len,
                &mut dest, &mut mid)
        };
        assert_eq!(st, RsHandheldStatus::Ok, "lxmf_build_audio");
        assert_eq!(dest, py_dest);
        out.truncate(len);
        audio.push(json!({"id": "AUD-2", "label": "Bothy voice memo (rs_handheld_rns_lxmf_build_audio, 15 s 700C)",
            "layer": "C ABI", "raw": hex(&out), "message_id": hex(&mid), "source_hash": hex(&my_dest), "title": title,
            "content": content, "timestamp": LXMF_TS, "mode": RS_HANDHELD_MEMO_MODE, "audio": hex(&bits),
            "pcm_in": pcm_in.to_str().unwrap(), "pcm_dec": pcm_dec.to_str().unwrap()}));
    }
    emit.insert("audio".into(), Value::Array(audio));

    // -- IFAC frames masked by the C ABI ----------------------------------------------------------
    let mut ifac = Vec::new();
    let plain = unhex(&hs(&emit["announces"][1], "raw"));
    for f in input["ifac"].as_array().unwrap() {
        let size = f["size"].as_u64().unwrap() as u8;
        let ctx = Ctx::new(&bothy_prv);
        assert_eq!(ctx.ifac_configure(IFACE, f["network_name"].as_str(), f["passphrase"].as_str(), size), RsHandheldStatus::Ok);
        let (st, masked) = ctx.ifac(true, IFACE, &plain);
        assert_eq!(st, RsHandheldStatus::Ok, "ifac_mask");
        let key = derive_ifac_key(f["network_name"].as_str(), f["passphrase"].as_str()).unwrap();
        ifac.push(json!({"label": hs(f, "label"), "network_name": f["network_name"], "passphrase": f["passphrase"],
            "size": size, "key": hex(&key), "plain": hex(&plain), "masked": hex(&masked)}));
    }
    emit.insert("ifac".into(), Value::Array(ifac));

    // -- Path requests from Bothy (C ABI) ---------------------------------------------------------
    let mut prs = Vec::new();
    {
        // Default policy: request_path -> Pending, stamper stepped until the stamped request is queued.
        let node = Ctx::new(&bothy_prv).open_node();
        let tag = [0x7Au8; 16];
        let st = unsafe { rs_handheld_rns_request_path(node.ptr, &py_dest, &tag, IFACE, 5_000) };
        let t0 = Instant::now();
        let (mut state, mut calls, mut st_step) = (-1i32, 0u64, RsHandheldStatus::Ok);
        while calls < 10_000 {
            calls += 1;
            st_step = unsafe { rs_handheld_rns_path_request_stamp_step(node.ptr, 5_000 + calls, 1024, &mut state) };
            if st_step != RsHandheldStatus::Ok || state != RS_HANDHELD_PR_STAMP_SEARCHING {
                break;
            }
        }
        let secs = t0.elapsed().as_secs_f64();
        let raw = node.take_outbound();
        r.expect("PR-0", "Rust", "C ABI", "request_path -> Pending, path_request_stamp_step until SENT, frame in outbound_select",
            st == RsHandheldStatus::Pending && st_step == RsHandheldStatus::Ok && state == RS_HANDHELD_PR_STAMP_SENT && !raw.is_empty(),
            format!("request_path={} last step={} state={state} after {calls} steps of 1024 ({secs:.3} s) len={}",
                status_name(st), status_name(st_step), raw.len()));
        prs.push(json!({"label": "Bothy path request, default policy (C ABI)", "id": "PR-1", "layer": "C ABI",
            "raw": hex(&raw), "tag": hex(&tag), "transport_id": hex(&node.identity_hash()), "stamped": true}));

        // stamp_prs off: the immediate unstamped request (the pre-D8 behaviour).
        let node = Ctx::new(&bothy_prv).open_node();
        let mut pol = node.policy();
        pol.stamp_prs = 0;
        node.set_policy(&pol);
        let tag2 = [0x7Bu8; 16];
        let st = unsafe { rs_handheld_rns_request_path(node.ptr, &py_dest, &tag2, IFACE, 5_000) };
        assert_eq!(st, RsHandheldStatus::Ok);
        prs.push(json!({"label": "Bothy path request with stamp_prs = 0 (C ABI)", "id": "PR-2", "layer": "C ABI",
            "raw": hex(&node.take_outbound()), "tag": hex(&tag2), "transport_id": hex(&node.identity_hash()), "stamped": false}));
    }
    emit.insert("path_requests".into(), Value::Array(prs));

    json!({"results": r.0, "emit": Value::Object(emit)})
}

// ---- Stage 2 ----------------------------------------------------------------------------------

fn stage2(input: &Value) -> Value {
    let mut r = Results(Vec::new());
    let bothy_prv: [u8; 64] = unhex_n(&hs(input, "bothy_private_key"));
    let py_pub: [u8; 64] = unhex_n(&hs(input, "python_public_key"));

    // Same deterministic ring as the stage-1 ratcheted announce (stands in for ratchet_seed after
    // a reboot); a second context keeps only the base identity key; a third enforces ratchets.
    let ratcheted = Ctx::new(&bothy_prv);
    let ratchet = ratcheted.rotate_ratchet();
    assert_eq!(hex(&ratchet), hs(input, "bothy_ratchet"), "ratchet ring must be reproducible");
    let base_only = Ctx::new(&bothy_prv);
    let enforcing = Ctx::new(&bothy_prv);
    assert_eq!(enforcing.rotate_ratchet(), ratchet);
    assert_eq!(unsafe { rs_handheld_rns_set_enforce_ratchets(enforcing.ptr, 1) }, RsHandheldStatus::Ok);

    let parse = |ctx: &Ctx, payload: &[u8]| {
        let mut msg = zeroed::<RsHandheldLxmfMessage>();
        let st = unsafe { rs_handheld_rns_lxmf_parse(ctx.ptr, payload.as_ptr(), payload.len(), &py_pub, &mut *msg) };
        (st, msg)
    };

    for m in input["messages"].as_array().unwrap() {
        let raw = unhex(&hs(m, "raw"));
        let id = hs(m, "id");
        let label = hs(m, "label");
        let view = PacketView::parse(&raw).expect("python lxmf packet parses");
        let payload = view.payload;
        let dest_ok = view.header.destination_hash == ratcheted.dest_hash();

        if m["tamper"].as_bool().unwrap_or(false) {
            let (st, _) = parse(&ratcheted, payload);
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: rejected"), st == RsHandheldStatus::ErrCrypto,
                format!("lxmf_parse -> {}", status_name(st)));
            continue;
        }

        let (mut src, mut hint) = ([0u8; 16], 0u8);
        let st_peek = unsafe { rs_handheld_rns_lxmf_peek_source_hint(ratcheted.ptr, payload.as_ptr(), payload.len(), &mut src, &mut hint) };
        let (st, msg) = parse(&ratcheted, payload);
        let title = &msg.title[..msg.title_len as usize];
        let content = &msg.content[..msg.content_len as usize];
        let exp_ts = m["timestamp"].as_f64().unwrap();
        let ok = dest_ok && st == RsHandheldStatus::Ok
            && hex(&msg.message_id) == hs(m, "message_id")
            && hex(&msg.source_hash) == hs(m, "source_hash")
            && msg.timestamp == exp_ts
            && title == hs(m, "title").as_bytes()
            && content == hs(m, "content").as_bytes()
            && u64::from(msg.is_reaction) == m["is_reaction"].as_u64().unwrap_or(0);
        r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: decrypt, signature, message id, title, content, timestamp"), ok,
            format!("status={} ts={} (py {exp_ts}) is_reaction={} id_ok={}", status_name(st), msg.timestamp, msg.is_reaction,
                hex(&msg.message_id) == hs(m, "message_id")));

        let expect_ratchet = m["expect_ratchet"].as_bool().unwrap();
        let used_ratchet = st_peek == RsHandheldStatus::Ok && hint != RS_HANDHELD_LXMF_BASE_KEY_HINT;
        let (st_base, _) = parse(&base_only, payload);
        let (st_enf, _) = parse(&enforcing, payload);
        if expect_ratchet {
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: Python encrypted to Bothy's announced ratchet"),
                used_ratchet && st_base == RsHandheldStatus::ErrCrypto,
                format!("key hint={hint} (0xff=base key); base-key-only context -> {}", status_name(st_base)));
            r.expect("RAT-1", "Py->Rust", "C ABI", &format!("{label}: accepted with enforce_ratchets = 1"),
                st_enf == RsHandheldStatus::Ok, format!("lxmf_parse (enforcing) -> {}", status_name(st_enf)));
        } else {
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: base identity key used"), !used_ratchet && st_base == RsHandheldStatus::Ok,
                format!("key hint={hint}; base-key-only context -> {}", status_name(st_base)));
            r.expect("RAT-0", "Py->Rust", "C ABI", &format!("{label}: accepted with enforce_ratchets = 0 (default)"),
                st == RsHandheldStatus::Ok, format!("lxmf_parse -> {}", status_name(st)));
            r.expect("RAT-1", "Py->Rust", "C ABI", &format!("{label}: rejected with enforce_ratchets = 1"),
                st_enf == RsHandheldStatus::ErrCrypto, format!("lxmf_parse (enforcing) -> {}", status_name(st_enf)));
        }
    }

    // -- Voice memos Python -> Bothy (D21): parse_media_view, memo_inspect, Bothy's Codec2 decoder ------------------
    // First decode in this process (see stage 1), so the PCM is comparable with upstream c2dec run on its own.
    for m in input["audio_messages"].as_array().unwrap() {
        let raw = unhex(&hs(m, "raw"));
        let (id, label) = (hs(m, "id"), hs(m, "label"));
        let mut view = RsHandheldMediaView::default();
        let st = unsafe {
            rs_handheld_rns_lxmf_parse_media_view(ratcheted.ptr, raw.as_ptr(), raw.len(), &py_pub, &mut view)
        };
        if m["tamper"].as_bool().unwrap_or(false) {
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: rejected, nothing published"),
                st == RsHandheldStatus::ErrCrypto && view.audio.state == 0,
                format!("parse_media_view -> {} audio.state={}", status_name(st), view.audio.state));
            continue;
        }
        let audio = unhex(&hs(m, "audio"));
        let span = |off: u32, len: u32| raw.get(off as usize..(off as usize + len as usize)).unwrap_or(&[]);
        let mode = m["mode"].as_u64().unwrap() as u32;
        let ok = st == RsHandheldStatus::Ok
            && view.audio.state == 1
            && view.audio.mode == mode
            && span(view.audio.offset, view.audio.length) == audio.as_slice()
            && span(view.message.title_offset, view.message.title_len) == hs(m, "title").as_bytes()
            && span(view.message.content_offset, view.message.content_len) == hs(m, "content").as_bytes()
            && hex(&view.message.message_id) == hs(m, "message_id")
            && view.message.timestamp == m["timestamp"].as_f64().unwrap();
        r.expect(&id, "Py->Rust", "C ABI",
            &format!("{label}: parse_media_view authenticates; audio span, mode, title, content, id, timestamp"), ok,
            format!("status={} audio state={} mode={} length={} (python {})", status_name(st), view.audio.state,
                view.audio.mode, view.audio.length, audio.len()));
        let mut info = RsHandheldMemoInfo::default();
        let st_inspect = unsafe { rs_handheld_memo_inspect(view.audio.mode as u8, view.audio.length as usize, &mut info) };
        if mode != u32::from(RS_HANDHELD_MEMO_MODE) {
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: well-framed but not playable (memo_inspect)"),
                st_inspect == RsHandheldStatus::ErrUnsupported, format!("memo_inspect -> {}", status_name(st_inspect)));
            continue;
        }
        let frames = audio.len() / FRAME_BYTES;
        let decoded = Codec::new().decode(&audio).unwrap_or_default();
        let reference = pcm_from_bytes(&fs::read(hs(m, "pcm_ref")).unwrap_or_default());
        r.expect(&id, "Py->Rust", "codec",
            &format!("{label}: memo_inspect OK; Bothy's Codec2 decoder output == upstream c2dec (bit-exact), not silent"),
            st_inspect == RsHandheldStatus::Ok && info.frames as usize == frames && decoded.len() == frames * FRAME_SAMPLES
                && decoded == reference && rms(&decoded) > 300.0,
            format!("memo_inspect -> {} frames={} duration_ms={}; decoded {} samples, RMS {:.0}; c2dec {} samples, equal: {}",
                status_name(st_inspect), info.frames, info.duration_ms, decoded.len(), rms(&decoded), reference.len(),
                decoded == reference));
    }
    json!({"results": r.0})
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 4 {
        eprintln!("usage: bothy-interop stage1|stage2 <in.json> <out.json>");
        std::process::exit(2);
    }
    let input: Value = serde_json::from_str(&fs::read_to_string(&args[2]).expect("read input")).expect("parse input");
    let output = match args[1].as_str() {
        "stage1" => stage1(&input),
        "stage2" => stage2(&input),
        other => {
            eprintln!("unknown stage {other}");
            std::process::exit(2);
        }
    };
    fs::write(&args[3], serde_json::to_string_pretty(&output).unwrap()).expect("write output");
}
