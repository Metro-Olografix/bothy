//! Bothy roadmap step A9 ("interop, host"): the Rust side of the Python <-> Rust interop harness.
//!
//! Licensed under the Reticulum License (see ../../../LICENSE). This is a test harness, not a
//! dataset: it exercises the ratspeak-derived core Bothy ships against Python RNS/LXMF.
//!
//! `tools/interop/interop.py` drives this binary in two stages and exchanges JSON files:
//!
//! * `stage1 <py1.json> <out.json>`: verify what Python produced first (identities, announces,
//!   IFAC frames, path requests, LXMF announce app_data) and emit what Bothy produces (announces,
//!   LXMF messages to the Python identity, IFAC frames, path requests, stamps).
//! * `stage2 <py2.json> <out.json>`: verify LXMF messages Python encrypted to Bothy.
//!
//! Everything that crosses the firmware boundary goes through the same `rs_handheld_*` C ABI
//! functions the firmware calls (`protocol/include/ratspeak_protocol.h`). Rows whose `layer` is
//! `lite` call rns-lite-core / lxmf-lite-core directly because the C ABI has no entry point for
//! that feature yet; the report says so.
//!
//! Each check becomes one result row: `{id, dir, layer, check, status, detail}` where status is
//! PASS / FAIL / XFAIL (known gap, expected to fail) / XPASS (a known gap no longer reproduces)
//! / INFO. The Python orchestrator prints the table and sets the exit code.

use std::alloc::{Layout, alloc_zeroed, dealloc};
use std::fs;
use std::mem::MaybeUninit;

use ratspeak_protocol::*;
use rns_lite_core::identity::{
    AnnounceStampExt, LXMF_DELIVERY_NAME, LocalIdentity, compose_random_hash, name_hash,
};
use rns_lite_core::ifac::{IfacError, derive_ifac_key, ifac_sign_into, ifac_verify_into};
use rns_lite_core::packet_buffer::{PacketBuffer, WireBuffer};
use rns_lite_core::stamps::{
    DESTINATION_VALUE_FP, LR_COST_FP, NetworkStampSearch, PR_VALUE_FP, Progress,
    destination_stamp_material,
};
use rns_lite_core::transport::stamped_path_request_ext;
use rns_lite_core::wire::{
    DestinationType, HeaderType, PacketContext, PacketFlags, PacketHeader, PacketType, PacketView,
    TransportType, build_packet,
};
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
    /// A documented gap: XFAIL while it still reproduces (`gap_present`), XPASS once it is gone.
    fn gap(&mut self, id: &str, dir: &str, layer: &str, check: &str, gap_present: bool, detail: String) {
        self.push(id, dir, layer, check, if gap_present { "XFAIL" } else { "XPASS" }, detail);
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
}

impl Drop for Ctx {
    fn drop(&mut self) {
        unsafe { rs_handheld_rns_shutdown(self.ptr) };
        if let Some((buf, layout)) = self.node.take() {
            unsafe { dealloc(buf, layout) };
        }
    }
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

/// Frame a payload exactly like `ProtocolRuntime::buildAnnouncePacket` / the LXMF send path:
/// HEADER_1 broadcast, hops 0, through `rs_handheld_rns_packet_build_flagged`.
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

/// Deterministic exhaustive stamp search (counter candidates): reproducible vectors and run time.
fn search_stamp(material: &[u8], cost_fp: u16) -> ([u8; 14], u32, u64) {
    let mut search = NetworkStampSearch::new(material, cost_fp, u64::MAX).expect("stamp cost");
    let mut counter: u64 = 0;
    loop {
        let p = search.step(1 << 16, |c| {
            c.fill(0);
            c[6..].copy_from_slice(&counter.to_be_bytes());
            counter += 1;
        });
        match p {
            Progress::Complete { stamp, value_fp } => return (stamp, value_fp, search.attempts()),
            Progress::Searching { .. } => continue,
            other => panic!("stamp search ended: {other:?}"),
        }
    }
}

fn status_name(st: RsHandheldStatus) -> String {
    format!("{st:?}")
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

        // Same frame through the full packet ingest path of an open endpoint node.
        let node = Ctx::new(&bothy_prv).open_node();
        let mut action = -1i32;
        let mut ev2 = zeroed::<RsHandheldAnnounceEvent>();
        let mut local = zeroed::<RsHandheldLocalFrame>();
        let st2 = unsafe {
            rs_handheld_rns_packet_ingest(node.ptr, raw.as_ptr(), raw.len(), IFACE, 1_000, &mut action, &mut *ev2, &mut *local)
        };
        let mut has_path = 0i32;
        unsafe { rs_handheld_rns_has_path(node.ptr, &dest, 1_500, &mut has_path) };
        r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: packet_ingest learns the announce and a path"),
            st2 == RsHandheldStatus::Ok && action == 2 && has_path == 1,
            format!("status={} action={action} (2=LearnedAnnounce) has_path={has_path}", status_name(st2)));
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

    // -- IFAC: Python-masked frames verified by rns-lite-core -------------------------------------
    for f in input["ifac"].as_array().unwrap() {
        let name = f["network_name"].as_str();
        let pass = f["passphrase"].as_str();
        let size = f["size"].as_u64().unwrap() as u8;
        let key = derive_ifac_key(name, pass).expect("ifac key");
        r.expect("IFAC-1", "both", "lite", &format!("IFAC key derivation '{}'", hs(f, "label")),
            hex(&key) == hs(f, "key"), format!("rust={}… python={}…", &hex(&key)[..16], &hs(f, "key")[..16]));
        let masked = unhex(&hs(f, "masked"));
        let plain = unhex(&hs(f, "plain"));
        let mut out = PacketBuffer::default();
        let res = ifac_verify_into(&masked, &key, size, &mut out);
        r.expect("IFAC-2", "Py->Rust", "lite", &format!("'{}' size {size}: Python-masked frame unmasks and authenticates", hs(f, "label")),
            res.is_ok() && out.as_slice() == plain.as_slice(), format!("{res:?}"));
        if res.is_ok() {
            // What a wired-up firmware would do next: hand the unmasked frame to packet_ingest.
            let node = Ctx::new(&bothy_prv).open_node();
            let mut action = -1i32;
            let mut ev = zeroed::<RsHandheldAnnounceEvent>();
            let mut local = zeroed::<RsHandheldLocalFrame>();
            let st = unsafe {
                rs_handheld_rns_packet_ingest(node.ptr, out.as_slice().as_ptr(), out.len(), IFACE, 1_000, &mut action, &mut *ev, &mut *local)
            };
            r.expect("IFAC-7", "Py->Rust", "lite", &format!("'{}': unmasked Python announce accepted by packet_ingest", hs(f, "label")),
                st == RsHandheldStatus::Ok && action == 2, format!("status={} action={action}", status_name(st)));
        }
        // Same frame with a different passphrase must be refused.
        let wrong = derive_ifac_key(name, Some("not-the-network-passphrase")).unwrap();
        let res_wrong = ifac_verify_into(&masked, &wrong, size, &mut out);
        r.expect("IFAC-4", "Py->Rust", "lite", &format!("'{}': wrong passphrase rejected", hs(f, "label")),
            matches!(res_wrong, Err(IfacError::AuthenticationFailed)), format!("{res_wrong:?}"));
    }

    // -- PR: Python path requests for Bothy's destination, through the open node -----------------
    for p in input["path_requests"].as_array().unwrap() {
        let raw = unhex(&hs(p, "raw"));
        let node = Ctx::new(&bothy_prv).open_node();
        let mut action = -1i32;
        let mut ev = zeroed::<RsHandheldAnnounceEvent>();
        let mut local = zeroed::<RsHandheldLocalFrame>();
        let st = unsafe {
            rs_handheld_rns_packet_ingest(node.ptr, raw.as_ptr(), raw.len(), IFACE, 2_000, &mut action, &mut *ev, &mut *local)
        };
        let (mut tag, mut tag_len) = ([0u8; 16], 0usize);
        let st_tag = unsafe { rs_handheld_rns_take_own_path_request_tag(node.ptr, &mut tag, &mut tag_len) };
        let ok = st == RsHandheldStatus::Ok && action == 10 && st_tag == RsHandheldStatus::Ok
            && hex(&tag[..tag_len]) == hs(p, "tag");
        r.expect("PR-3", "Py->Rust", "C ABI", &format!("{}: Bothy recognises a path request for its own destination", hs(p, "label")), ok,
            format!("status={} action={action} (10=PATH_REQUEST_SELF) tag_ok={}", status_name(st), hex(&tag[..tag_len]) == hs(p, "tag")));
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
        // Plain announce (no ratchet): wire value = committed announce order, as the firmware does.
        let ctx = Ctx::new(&bothy_prv);
        let order = ctx.commit_announce_order();
        let (mut out, mut len, mut dest) = ([0u8; 600], 0usize, [0u8; 16]);
        let st = unsafe {
            rs_handheld_rns_announce(ctx.ptr, &RNG_SEED, order, std::ptr::null(), app.as_ptr(), app.len(),
                out.as_mut_ptr(), out.len(), &mut len, &mut dest)
        };
        assert_eq!(st, RsHandheldStatus::Ok);
        announces.push(json!({"label": "Bothy announce, no ratchet (C ABI)", "id": "ANN-4", "layer": "C ABI",
            "raw": hex(&frame(1, 0, false, &dest, &out[..len])), "ratchet": null, "stamped": false}));

        // Ratcheted announce: rotate + commit ring and order first (RustRatchetStore::prepareAnnounce).
        let ctx = Ctx::new(&bothy_prv);
        let ratchet = ctx.rotate_ratchet();
        let order = ctx.commit_announce_order();
        let st = unsafe {
            rs_handheld_rns_announce(ctx.ptr, &RNG_SEED, order, &ratchet, app.as_ptr(), app.len(),
                out.as_mut_ptr(), out.len(), &mut len, &mut dest)
        };
        assert_eq!(st, RsHandheldStatus::Ok);
        emit.insert("bothy_ratchet".into(), json!(hex(&ratchet)));
        announces.push(json!({"label": "Bothy announce with ratchet (C ABI)", "id": "ANN-5", "layer": "C ABI",
            "raw": hex(&frame(1, 0, true, &dest, &out[..len])), "ratchet": hex(&ratchet), "stamped": false}));

        // Stamped announce, built with rns-lite-core because the C ABI cannot (announce.rs:117 calls
        // create_lxmf_announce, which never appends the stamp extension).
        let nh = name_hash(LXMF_DELIVERY_NAME);
        let material = destination_stamp_material(&my_dest, lite_id.public_key(), &nh);
        let t0 = std::time::Instant::now();
        let (stamp, value_fp, attempts) = search_stamp(&material, DESTINATION_VALUE_FP);
        let secs = t0.elapsed().as_secs_f64();
        let ext = AnnounceStampExt { stamp, lr_cost_fp: LR_COST_FP };
        let random_hash = compose_random_hash(&RNG_SEED, order);
        let mut buf = [0u8; 600];
        let n = lite_id
            .create_announce_stamped(&nh, &random_hash, Some(&ratchet), &app, Some(&ext), &mut buf)
            .expect("stamped announce");
        let header = PacketHeader {
            flags: PacketFlags {
                header_type: HeaderType::Header1, context_flag: true, transport_type: TransportType::Broadcast,
                destination_type: DestinationType::Single, packet_type: PacketType::Announce,
            },
            hops: 0, transport_id: None, destination_hash: my_dest, context: PacketContext::from_byte(0),
        };
        let raw = build_packet(header, &buf[..n]).expect("frame");
        announces.push(json!({"label": "Bothy stamped announce (rns-lite-core API)", "id": "ANN-7", "layer": "lite",
            "raw": hex(raw.as_slice()), "ratchet": hex(&ratchet), "stamped": true,
            "stamp_value_fp": value_fp, "stamp_attempts": attempts, "stamp_secs": secs}));
        r.push("STAMP-1", "Rust", "lite", "destination stamp search at DESTINATION_VALUE 25.0 (host, single thread)", "INFO",
            format!("value {:.2} after {attempts} SHA-256 attempts in {secs:.1} s (one-off per identity; Python persists it)", value_fp as f64 / 256.0));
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

    // -- IFAC frames masked by Rust ---------------------------------------------------------------
    let mut ifac = Vec::new();
    for f in input["ifac"].as_array().unwrap() {
        let key = derive_ifac_key(f["network_name"].as_str(), f["passphrase"].as_str()).unwrap();
        let size = f["size"].as_u64().unwrap() as u8;
        let plain = unhex(&hs(&emit["announces"][0], "raw"));
        let mut out = WireBuffer::default();
        ifac_sign_into(&plain, &key, size, &mut out).expect("ifac sign");
        ifac.push(json!({"label": hs(f, "label"), "network_name": f["network_name"], "passphrase": f["passphrase"],
            "size": size, "key": hex(&key), "plain": hex(&plain), "masked": hex(out.as_slice())}));
    }
    emit.insert("ifac".into(), Value::Array(ifac));

    // -- Path requests from Bothy -----------------------------------------------------------------
    let mut prs = Vec::new();
    {
        let node = Ctx::new(&bothy_prv).open_node();
        let tag = [0x7Au8; 16];
        let st = unsafe { rs_handheld_rns_request_path(node.ptr, &py_dest, &tag, IFACE, 5_000) };
        let mut out = [0u8; 600];
        let (mut len, mut ident, mut targets, mut gens, mut lifetime) = (0usize, 0u64, 0u8, [0u32; 7], [0u8; RS_HANDHELD_TX_LIFETIME_BYTES]);
        let st2 = unsafe {
            rs_handheld_rns_outbound_select(node.ptr, 0, 0, &[1; 7], 0, out.as_mut_ptr(), out.len(), &mut len,
                &mut ident, &mut targets, &mut gens, &mut lifetime)
        };
        r.push("PR-0", "Rust", "C ABI", "request_path queues a frame immediately (stamp policy has stamp_prs = false)",
            if st == RsHandheldStatus::Ok && st2 == RsHandheldStatus::Ok && len > 0 { "INFO" } else { "FAIL" },
            format!("request_path={} outbound_select={} len={len}", status_name(st), status_name(st2)));
        prs.push(json!({"label": "Bothy path request (C ABI, endpoint node)", "id": "PR-1", "layer": "C ABI",
            "raw": hex(&out[..len]), "tag": hex(&tag), "transport_id": hex(&node.identity_hash()), "stamped": false}));

        // Stamped variant built from rns-lite-core primitives (C ABI cannot switch stamp_prs on).
        let tag2 = [0x7Bu8; 16];
        let material = rns_lite_core::pr_stamper::pr_stamp_material(&py_dest, &tag2);
        let (stamp, value_fp, attempts) = search_stamp(&material, PR_VALUE_FP);
        let mut payload = Vec::new();
        payload.extend_from_slice(&py_dest);
        payload.extend_from_slice(&node.identity_hash());
        payload.extend_from_slice(&tag2);
        payload.extend_from_slice(&stamped_path_request_ext(&stamp));
        let pr_dest = rns_lite_core::identity::destination_hash_from_name("rnstransport.path.request", None);
        let header = PacketHeader {
            flags: PacketFlags {
                header_type: HeaderType::Header1, context_flag: false, transport_type: TransportType::Broadcast,
                destination_type: DestinationType::Plain, packet_type: PacketType::Data,
            },
            hops: 0, transport_id: None, destination_hash: pr_dest, context: PacketContext::from_byte(0),
        };
        let raw = build_packet(header, &payload).expect("pr frame");
        prs.push(json!({"label": "Bothy stamped path request (rns-lite-core primitives)", "id": "PR-2", "layer": "lite",
            "raw": hex(raw.as_slice()), "tag": hex(&tag2), "transport_id": hex(&node.identity_hash()), "stamped": true,
            "stamp_value_fp": value_fp, "stamp_attempts": attempts}));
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
    // a reboot); a second context keeps only the base identity key.
    let ratcheted = Ctx::new(&bothy_prv);
    let ratchet = ratcheted.rotate_ratchet();
    assert_eq!(hex(&ratchet), hs(input, "bothy_ratchet"), "ratchet ring must be reproducible");
    let base_only = Ctx::new(&bothy_prv);

    for m in input["messages"].as_array().unwrap() {
        let raw = unhex(&hs(m, "raw"));
        let id = hs(m, "id");
        let label = hs(m, "label");
        let view = PacketView::parse(&raw).expect("python lxmf packet parses");
        let payload = view.payload;
        let dest_ok = view.header.destination_hash == ratcheted.dest_hash();

        if m["tamper"].as_bool().unwrap_or(false) {
            let mut msg = zeroed::<RsHandheldLxmfMessage>();
            let st = unsafe { rs_handheld_rns_lxmf_parse(ratcheted.ptr, payload.as_ptr(), payload.len(), &py_pub, &mut *msg) };
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: rejected"), st == RsHandheldStatus::ErrCrypto,
                format!("lxmf_parse -> {}", status_name(st)));
            continue;
        }

        let (mut src, mut hint) = ([0u8; 16], 0u8);
        let st_peek = unsafe { rs_handheld_rns_lxmf_peek_source_hint(ratcheted.ptr, payload.as_ptr(), payload.len(), &mut src, &mut hint) };
        let mut msg = zeroed::<RsHandheldLxmfMessage>();
        let st = unsafe { rs_handheld_rns_lxmf_parse(ratcheted.ptr, payload.as_ptr(), payload.len(), &py_pub, &mut *msg) };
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
        let mut msg2 = zeroed::<RsHandheldLxmfMessage>();
        let st_base = unsafe { rs_handheld_rns_lxmf_parse(base_only.ptr, payload.as_ptr(), payload.len(), &py_pub, &mut *msg2) };
        if expect_ratchet {
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: Python encrypted to Bothy's announced ratchet"),
                used_ratchet && st_base == RsHandheldStatus::ErrCrypto,
                format!("key hint={hint} (0xff=base key); base-key-only context -> {}", status_name(st_base)));
        } else {
            r.expect(&id, "Py->Rust", "C ABI", &format!("{label}: base identity key used"), !used_ratchet && st_base == RsHandheldStatus::Ok,
                format!("key hint={hint}; base-key-only context -> {}", status_name(st_base)));
            if m["after_ratchet_announce"].as_bool().unwrap_or(false) {
                // Bothy announced a ratchet, yet accepts a message sealed to its base key: ratchets are
                // never enforced (lxmf.rs:250 "Ring first ... base key fallback — never enforced").
                r.gap("RAT-1", "Py->Rust", "C ABI",
                    "Bothy enforces ratchets (rejects base-key message after announcing a ratchet)",
                    st == RsHandheldStatus::Ok,
                    format!("lxmf_parse with ratchet ring loaded -> {}", status_name(st)));
            }
        }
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
