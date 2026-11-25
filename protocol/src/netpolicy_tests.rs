//! Tests for the Bothy network-policy ABI (stamps, IFAC, ratchet enforcement).

use super::*;
use crate::tests::{loaded_ctx, open_transport_into, take_test_outbound};
use rns_lite_core::identity::AnnounceView;
use rns_lite_core::transport::PR_STAMPED_LENGTH;

const OTHER: [u8; 64] = [0x42; 64];
const APP: [u8; 6] = [0x93, 0xC4, 1, b'B', 0xC0, 0x90];

fn incrementing() -> [u8; 64] {
    core::array::from_fn(|i| i as u8)
}

fn ctx_with(prv: &[u8; 64]) -> *mut RsHandheldRns {
    let mut ctx: *mut RsHandheldRns = core::ptr::null_mut();
    assert_eq!(
        unsafe { rs_handheld_rns_init(&mut ctx) },
        RsHandheldStatus::Ok
    );
    assert_eq!(
        unsafe { rs_handheld_rns_load_identity(ctx, prv) },
        RsHandheldStatus::Ok
    );
    ctx
}

fn policy(ctx: *mut RsHandheldRns) -> RsHandheldStampPolicy {
    let mut p = RsHandheldStampPolicy::default();
    assert_eq!(
        unsafe { rs_handheld_rns_get_stamp_policy(ctx, &mut p) },
        RsHandheldStatus::Ok
    );
    p
}

fn set_policy(ctx: *mut RsHandheldRns, p: &RsHandheldStampPolicy) {
    assert_eq!(
        unsafe { rs_handheld_rns_set_stamp_policy(ctx, p) },
        RsHandheldStatus::Ok
    );
}

/// Search a destination stamp to completion with `budget` attempts per call.
fn search(ctx: *mut RsHandheldRns, budget: u32) -> RsHandheldDestStamp {
    let mut job = RsHandheldDestStamp::default();
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_begin(ctx, &mut job) },
        RsHandheldStatus::Ok
    );
    loop {
        match unsafe { rs_handheld_rns_dest_stamp_step(ctx, &mut job, budget) } {
            RsHandheldStatus::Pending => continue,
            RsHandheldStatus::Ok => return job,
            other => panic!("dest_stamp_step -> {other:?}"),
        }
    }
}

/// Unratcheted announce payload of the loaded identity.
fn announce(ctx: *mut RsHandheldRns) -> Vec<u8> {
    let (mut out, mut len, mut dest) = ([0u8; 600], 0usize, [0u8; 16]);
    let st = unsafe {
        rs_handheld_rns_announce(
            ctx,
            &[1, 2, 3, 4, 5],
            7,
            core::ptr::null(),
            APP.as_ptr(),
            APP.len(),
            out.as_mut_ptr(),
            out.len(),
            &mut len,
            &mut dest,
        )
    };
    assert_eq!(st, RsHandheldStatus::Ok);
    out[..len].to_vec()
}

fn dest_hash(ctx: *mut RsHandheldRns) -> [u8; 16] {
    let mut dest = [0u8; 16];
    assert_eq!(
        unsafe { rs_handheld_rns_destination_hash(ctx, &mut dest) },
        RsHandheldStatus::Ok
    );
    dest
}

#[test]
fn bothy_default_stamp_policy_is_rns_161_and_validated() {
    let ctx = loaded_ctx();
    let p = policy(ctx);
    assert_eq!(
        (
            p.stamps_enabled,
            p.stamps_enforced,
            p.stamp_destinations,
            p.stamp_prs
        ),
        (1, 0, 1, 1)
    );
    assert_eq!(
        (
            p.destination_cost_fp,
            p.destination_value_fp,
            p.pr_cost_fp,
            p.pr_value_fp
        ),
        (6016, 6400, 4045, 4045)
    );
    let mut bad = p;
    bad.stamp_prs = 2;
    assert_eq!(
        unsafe { rs_handheld_rns_set_stamp_policy(ctx, &bad) },
        RsHandheldStatus::ErrInvalidArg
    );
    let mut bad = p;
    bad.pr_cost_fp = 25_601;
    assert_eq!(
        unsafe { rs_handheld_rns_set_stamp_policy(ctx, &bad) },
        RsHandheldStatus::ErrInvalidArg
    );
    // Zero costs select the upstream defaults; the node gets the policy at open and on set.
    let enforcing = RsHandheldStampPolicy {
        stamps_enabled: 1,
        stamps_enforced: 1,
        ..Default::default()
    };
    set_policy(ctx, &enforcing);
    assert_eq!(policy(ctx).destination_cost_fp, 6016);
    let _node = open_transport_into(ctx, 0);
    let on_node = unsafe { (*ctx).node.unwrap().as_ref() }.stamp_policy();
    assert!(on_node.stamps_enforced && !on_node.stamp_prs && !on_node.stamp_destinations);
    set_policy(ctx, &p);
    assert!(
        unsafe { (*ctx).node.unwrap().as_ref() }
            .stamp_policy()
            .stamp_prs
    );
    unsafe { rs_handheld_rns_shutdown(ctx) };
}

#[test]
fn destination_stamp_job_is_resumable_loadable_and_stamps_announces() {
    let ctx = loaded_ctx();
    // Unstamped until a stamp is held, even with stamp_destinations on.
    let plain = announce(ctx);
    let mut p = policy(ctx);
    p.destination_value_fp = 8 * 256; // cheap target for the test
    set_policy(ctx, &p);
    let job = search(ctx, 64);
    assert_eq!(job.state, 1);
    assert!(job.value_fp >= 8 * 256);

    // Persist mid-search, resume from the copy: same stamp after the same candidates.
    let mut half = RsHandheldDestStamp::default();
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_begin(ctx, &mut half) },
        RsHandheldStatus::Ok
    );
    let first = (job.next_counter / 2).max(1) as u32;
    let st = unsafe { rs_handheld_rns_dest_stamp_step(ctx, &mut half, first) };
    assert!(st == RsHandheldStatus::Pending || st == RsHandheldStatus::Ok);
    let mut resumed = half; // written to flash and read back after a reboot
    while unsafe { rs_handheld_rns_dest_stamp_step(ctx, &mut resumed, 7) }
        == RsHandheldStatus::Pending
    {}
    assert_eq!(
        (resumed.stamp, resumed.next_counter),
        (job.stamp, job.next_counter)
    );

    let mut value = 0u32;
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_load(ctx, &job.stamp, &mut value) },
        RsHandheldStatus::Ok
    );
    assert_eq!(value, job.value_fp);
    let (mut held, mut held_value) = ([0u8; 14], 0u32);
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_current(ctx, &mut held, &mut held_value) },
        RsHandheldStatus::Ok
    );
    assert_eq!((held, held_value), (job.stamp, job.value_fp));

    // The announce now carries the 18-byte extension and validates at the target value.
    let stamped = announce(ctx);
    assert_eq!(stamped.len(), plain.len() + 18);
    assert_eq!(stamped[stamped.len() - 18], 0xC1);
    let dest = dest_hash(ctx);
    let view = AnnounceView::parse(&stamped, false, RS_HANDHELD_ANNOUNCE_MAX_APP_DATA).unwrap();
    let mut scratch = [0u8; SIGNED_DATA_MAX];
    assert!(view.validate(&dest, None, &mut scratch).is_ok());
    let check = view.check_stamp(&dest, 8 * 256);
    assert!(check.validated);
    assert_eq!(check.app_data(view.signed_app_data), &APP);

    // stamp_destinations off: unstamped again.
    p.stamp_destinations = 0;
    set_policy(ctx, &p);
    assert_eq!(announce(ctx).len(), plain.len());

    // A stamp below the target is refused; an identity change clears the held stamp and
    // invalidates the job.
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_load(ctx, &[0u8; 14], core::ptr::null_mut()) },
        RsHandheldStatus::ErrCrypto
    );
    assert_eq!(
        unsafe { rs_handheld_rns_load_identity(ctx, &OTHER) },
        RsHandheldStatus::Ok
    );
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_current(ctx, &mut held, core::ptr::null_mut()) },
        RsHandheldStatus::ErrNotReady
    );
    let mut stale = job;
    stale.state = 0;
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_step(ctx, &mut stale, 16) },
        RsHandheldStatus::ErrInvalidArg
    );
    assert_eq!(
        unsafe { rs_handheld_rns_dest_stamp_load(ctx, &job.stamp, core::ptr::null_mut()) },
        RsHandheldStatus::ErrCrypto
    );
    unsafe { rs_handheld_rns_shutdown(ctx) };
}

#[test]
fn path_request_stamp_step_sends_a_stamped_request_or_times_out() {
    if ACTIVE_PROFILE == RS_HANDHELD_PROFILE_MICRO {
        return; // the micro profile keeps no path-request stamp queue
    }
    let ctx = loaded_ctx();
    let mut state = -1;
    assert_eq!(
        unsafe { rs_handheld_rns_path_request_stamp_step(ctx, 0, 16, &mut state) },
        RsHandheldStatus::ErrNotReady
    );
    let _node = open_transport_into(ctx, 0);
    assert_eq!(
        unsafe { rs_handheld_rns_path_request_stamp_step(ctx, 0, 16, &mut state) },
        RsHandheldStatus::Ok
    );
    assert_eq!(state, RS_HANDHELD_PR_STAMP_IDLE);

    let dest = [0x11u8; 16];
    let tag = [0x22u8; 16];
    assert_eq!(
        unsafe { rs_handheld_rns_request_path(ctx, &dest, &tag, 0, 1000) },
        RsHandheldStatus::Pending
    );
    let mut calls = 0u64;
    loop {
        calls += 1;
        assert_eq!(
            unsafe { rs_handheld_rns_path_request_stamp_step(ctx, 1000 + calls, 4096, &mut state) },
            RsHandheldStatus::Ok
        );
        if state != RS_HANDHELD_PR_STAMP_SEARCHING {
            break;
        }
        assert!(calls < 1000, "a 15.8 stamp needs ~57k attempts on average");
    }
    assert_eq!(state, RS_HANDHELD_PR_STAMP_SENT);
    let mut out = [0u8; 600];
    let (mut len, mut iface, mut reason) = (0usize, 0u8, -1);
    assert_eq!(
        unsafe {
            take_test_outbound(
                ctx,
                out.as_mut_ptr(),
                out.len(),
                &mut len,
                &mut iface,
                &mut reason,
            )
        },
        RsHandheldStatus::Ok
    );
    let view = PacketView::parse(&out[..len]).unwrap();
    assert_eq!(view.payload.len(), PR_STAMPED_LENGTH);
    assert_eq!(&view.payload[..16], &dest);
    assert_eq!(&view.payload[32..48], &tag);
    assert_eq!(view.payload[48], 0xC1);
    let material = rns_lite_core::pr_stamper::pr_stamp_material(&dest, &tag);
    assert!(rns_lite_core::stamps::stamp_valid_fp(&view.payload[50..], 4045, &material).unwrap());

    // A job the host does not finish within 15 s is dropped (Transport.py PR_STAMP_TIMEOUT).
    assert_eq!(
        unsafe { rs_handheld_rns_request_path(ctx, &[0x12; 16], &[0x23; 16], 0, 50_000) },
        RsHandheldStatus::Pending
    );
    assert_eq!(
        unsafe { rs_handheld_rns_path_request_stamp_step(ctx, 50_000, 1, &mut state) },
        RsHandheldStatus::Ok
    );
    assert_eq!(
        unsafe { rs_handheld_rns_path_request_stamp_step(ctx, 65_001, 1, &mut state) },
        RsHandheldStatus::Ok
    );
    assert_eq!(state, RS_HANDHELD_PR_STAMP_TIMED_OUT);
    assert_eq!(
        unsafe { rs_handheld_rns_path_request_stamp_step(ctx, 65_002, 0, &mut state) },
        RsHandheldStatus::ErrInvalidArg
    );
    unsafe { rs_handheld_rns_shutdown(ctx) };
}

#[test]
fn ifac_configure_mask_unmask_matches_lite_and_fails_closed() {
    let ctx = loaded_ctx();
    let payload = announce(ctx);
    let dest = dest_hash(ctx);
    let (mut raw_buf, mut raw_len) = ([0u8; 600], 0usize);
    assert_eq!(
        unsafe {
            rs_handheld_rns_packet_build_flagged(
                0,
                1,
                0,
                0,
                0,
                core::ptr::null(),
                &dest,
                payload.as_ptr(),
                payload.len(),
                raw_buf.as_mut_ptr(),
                raw_buf.len(),
                &mut raw_len,
            )
        },
        RsHandheldStatus::Ok
    );
    let raw = &raw_buf[..raw_len];
    let (name, pass) = ("bothy-net", "Kq3vT9mZ2xW7pL4sN8rB5cY1");
    let configure = |iface: u8, name: &str, pass: &str, size: u8| unsafe {
        rs_handheld_rns_ifac_configure(
            ctx,
            iface,
            name.as_ptr(),
            name.len(),
            pass.as_ptr(),
            pass.len(),
            size,
        )
    };
    let ifac_size = |iface: u8| {
        let mut size = 99u8;
        let st = unsafe { rs_handheld_rns_ifac_size(ctx, iface, &mut size) };
        (st, size)
    };
    assert_eq!(
        ifac_size(0),
        (RsHandheldStatus::Ok, 0),
        "IFAC is off by default"
    );
    assert_eq!(configure(0, name, pass, 0), RsHandheldStatus::Ok);
    assert_eq!(
        configure(2, name, "other passphrase", 0),
        RsHandheldStatus::Ok
    );
    assert_eq!(
        ifac_size(0),
        (RsHandheldStatus::Ok, 8),
        "0 selects the RNode default"
    );

    let mask = |iface: u8, input: &[u8], out: &mut [u8; 600], len: &mut usize| unsafe {
        rs_handheld_rns_ifac_mask(
            ctx,
            iface,
            input.as_ptr(),
            input.len(),
            out.as_mut_ptr(),
            out.len(),
            len,
        )
    };
    let unmask = |iface: u8, input: &[u8], out: &mut [u8; 600], len: &mut usize| unsafe {
        rs_handheld_rns_ifac_unmask(
            ctx,
            iface,
            input.as_ptr(),
            input.len(),
            out.as_mut_ptr(),
            out.len(),
            len,
        )
    };
    let (mut masked, mut mlen) = ([0u8; 600], 0usize);
    assert_eq!(mask(0, raw, &mut masked, &mut mlen), RsHandheldStatus::Ok);
    assert_eq!(mlen, raw.len() + 8);
    // Byte-exact with rns-lite-core (which tools/interop checks against Python).
    let key = rns_lite_core::ifac::derive_ifac_key(Some(name), Some(pass)).unwrap();
    let mut lite = rns_lite_core::packet_buffer::WireBuffer::default();
    rns_lite_core::ifac::ifac_sign_into(raw, &key, 8, &mut lite).unwrap();
    assert_eq!(&masked[..mlen], lite.as_slice());

    let (mut plain, mut plen) = ([0u8; 600], 0usize);
    let frame = masked[..mlen].to_vec();
    assert_eq!(
        unmask(0, &frame, &mut plain, &mut plen),
        RsHandheldStatus::Ok
    );
    assert_eq!(&plain[..plen], raw);
    // Wrong key, IFAC frame on an IFAC-less interface, clear frame on an IFAC interface: dropped.
    assert_eq!(
        unmask(2, &frame, &mut plain, &mut plen),
        RsHandheldStatus::ErrCrypto
    );
    assert_eq!(
        unmask(1, &frame, &mut plain, &mut plen),
        RsHandheldStatus::ErrCrypto
    );
    assert_eq!(
        unmask(0, raw, &mut plain, &mut plen),
        RsHandheldStatus::ErrCrypto
    );
    // IFAC off: both directions pass clear frames through unchanged.
    assert_eq!(mask(1, raw, &mut masked, &mut mlen), RsHandheldStatus::Ok);
    assert_eq!(&masked[..mlen], raw);
    assert_eq!(unmask(1, raw, &mut plain, &mut plen), RsHandheldStatus::Ok);
    assert_eq!(&plain[..plen], raw);
    // Capacity, bad ids and sizes, bad UTF-8, disable.
    let mut small = 0usize;
    assert_eq!(
        unsafe {
            rs_handheld_rns_ifac_mask(
                ctx,
                0,
                raw.as_ptr(),
                raw.len(),
                masked.as_mut_ptr(),
                raw.len(),
                &mut small,
            )
        },
        RsHandheldStatus::ErrCapacity
    );
    assert_eq!(configure(8, name, pass, 8), RsHandheldStatus::ErrInvalidArg);
    assert_eq!(
        configure(0, name, pass, 65),
        RsHandheldStatus::ErrInvalidArg
    );
    let bad = [0xFFu8, 0xFE];
    assert_eq!(
        unsafe { rs_handheld_rns_ifac_configure(ctx, 0, bad.as_ptr(), 2, core::ptr::null(), 0, 8) },
        RsHandheldStatus::ErrInvalidArg
    );
    assert_eq!(
        unsafe {
            rs_handheld_rns_ifac_configure(ctx, 0, core::ptr::null(), 0, core::ptr::null(), 0, 0)
        },
        RsHandheldStatus::Ok
    );
    assert_eq!(ifac_size(0), (RsHandheldStatus::Ok, 0));
    assert_eq!(ifac_size(8).0, RsHandheldStatus::ErrInvalidArg);
    unsafe { rs_handheld_rns_shutdown(ctx) };
}

#[test]
fn ratchet_enforcement_rejects_base_key_messages_only() {
    let me = loaded_ctx();
    let (my_ratchet, _) =
        crate::test_persist_commit_ratchet(me, &[0x5A; 32], 1_795_564_800, 60_000);
    let my_dest = dest_hash(me);
    let (mut idh, mut my_pub, mut peer_pub) = ([0u8; 16], [0u8; 64], [0u8; 64]);
    unsafe { rs_handheld_rns_validate_identity(&incrementing(), &mut idh, &mut my_pub) };
    unsafe { rs_handheld_rns_validate_identity(&OTHER, &mut idh, &mut peer_pub) };
    let peer = ctx_with(&OTHER);

    let build = || {
        let (mut out, mut len, mut dest, mut mid) = ([0u8; 600], 0usize, [0u8; 16], [0u8; 32]);
        let st = unsafe {
            rs_handheld_rns_lxmf_build(
                peer,
                &my_pub,
                1.5,
                1_795_564_800,
                61_000,
                b"t".as_ptr(),
                1,
                b"c".as_ptr(),
                1,
                &[0x33; 32],
                &[0x44; 16],
                out.as_mut_ptr(),
                out.len(),
                &mut len,
                &mut dest,
                &mut mid,
            )
        };
        assert_eq!(st, RsHandheldStatus::Ok);
        out[..len].to_vec()
    };
    let parse = |data: &[u8]| {
        let mut msg: Box<RsHandheldLxmfMessage> = Box::new(unsafe { core::mem::zeroed() });
        unsafe { rs_handheld_rns_lxmf_parse(me, data.as_ptr(), data.len(), &peer_pub, &mut *msg) }
    };
    let hint = |data: &[u8]| {
        let (mut src, mut hint) = ([0u8; 16], 0u8);
        let st = unsafe {
            rs_handheld_rns_lxmf_peek_source_hint(
                me,
                data.as_ptr(),
                data.len(),
                &mut src,
                &mut hint,
            )
        };
        (st, hint)
    };
    let relay = |data: &[u8]| {
        // A propagation-node entry is dest(16) || the same ECIES token.
        let mut buf = my_dest.to_vec();
        buf.extend_from_slice(data);
        let (mut n, mut tid) = (0usize, [0u8; 32]);
        let st = unsafe {
            rs_handheld_lxmf_relay_decrypt(me, buf.as_mut_ptr(), buf.len(), &mut n, &mut tid)
        };
        (st, buf)
    };

    let base = build();
    assert_eq!(
        parse(&base),
        RsHandheldStatus::Ok,
        "enforcement is off by default"
    );
    assert_eq!(relay(&base).0, RsHandheldStatus::Ok);
    assert_eq!(
        unsafe { rs_handheld_rns_set_enforce_ratchets(me, 2) },
        RsHandheldStatus::ErrInvalidArg
    );
    assert_eq!(
        unsafe { rs_handheld_rns_set_enforce_ratchets(me, 1) },
        RsHandheldStatus::Ok
    );
    assert_eq!(parse(&base), RsHandheldStatus::ErrCrypto);
    assert_eq!(hint(&base).0, RsHandheldStatus::ErrCrypto);
    let mut msg: Box<RsHandheldLxmfMessage> = Box::new(unsafe { core::mem::zeroed() });
    assert_eq!(
        unsafe {
            rs_handheld_rns_lxmf_parse_hint(
                me,
                base.as_ptr(),
                base.len(),
                RS_HANDHELD_LXMF_BASE_KEY_HINT,
                &peer_pub,
                &mut *msg,
            )
        },
        RsHandheldStatus::ErrCrypto
    );
    let (st, wiped) = relay(&base);
    assert_eq!(st, RsHandheldStatus::ErrCrypto);
    assert!(
        wiped.iter().all(|b| *b == 0),
        "refused plaintext must not stay in the caller buffer"
    );

    // Once the sender knows our announced ratchet, its messages pass enforcement.
    let mut changed = 0;
    assert_eq!(
        unsafe {
            rs_handheld_rns_peer_ratchet_remember(
                peer,
                &my_dest,
                &my_ratchet,
                1_795_564_800,
                60_500,
                &mut changed,
            )
        },
        RsHandheldStatus::Ok
    );
    let ratcheted = build();
    assert_eq!(parse(&ratcheted), RsHandheldStatus::Ok);
    assert_eq!(hint(&ratcheted), (RsHandheldStatus::Ok, 0));
    assert_eq!(relay(&ratcheted).0, RsHandheldStatus::Ok);
    unsafe { rs_handheld_rns_shutdown(peer) };
    unsafe { rs_handheld_rns_shutdown(me) };
}

#[test]
fn header_constants_match_the_netpolicy_abi() {
    let header = include_str!("../include/ratspeak_protocol.h");
    let define = |name: &str| -> u64 {
        header
            .lines()
            .find_map(|line| line.strip_prefix(&format!("#define {name} ")))
            .and_then(|value| value.trim().trim_end_matches('u').parse().ok())
            .unwrap_or_else(|| panic!("header constant {name}"))
    };
    assert_eq!(
        define("RS_HANDHELD_DEST_STAMP_JOB_VERSION"),
        u64::from(RS_HANDHELD_DEST_STAMP_JOB_VERSION)
    );
    assert_eq!(
        define("RS_HANDHELD_STAMP_STEP_MAX_ATTEMPTS"),
        u64::from(RS_HANDHELD_STAMP_STEP_MAX_ATTEMPTS)
    );
    assert_eq!(
        define("RS_HANDHELD_IFAC_SLOTS"),
        RS_HANDHELD_IFAC_SLOTS as u64
    );
    assert_eq!(
        define("RS_HANDHELD_PR_STAMP_IDLE"),
        RS_HANDHELD_PR_STAMP_IDLE as u64
    );
    assert_eq!(
        define("RS_HANDHELD_PR_STAMP_SEARCHING"),
        RS_HANDHELD_PR_STAMP_SEARCHING as u64
    );
    assert_eq!(
        define("RS_HANDHELD_PR_STAMP_SENT"),
        RS_HANDHELD_PR_STAMP_SENT as u64
    );
    assert_eq!(
        define("RS_HANDHELD_PR_STAMP_TIMED_OUT"),
        RS_HANDHELD_PR_STAMP_TIMED_OUT as u64
    );
    for name in [
        "rs_handheld_rns_set_stamp_policy",
        "rs_handheld_rns_get_stamp_policy",
        "rs_handheld_rns_dest_stamp_begin",
        "rs_handheld_rns_dest_stamp_step",
        "rs_handheld_rns_dest_stamp_load",
        "rs_handheld_rns_dest_stamp_current",
        "rs_handheld_rns_path_request_stamp_step",
        "rs_handheld_rns_ifac_configure",
        "rs_handheld_rns_ifac_size",
        "rs_handheld_rns_ifac_mask",
        "rs_handheld_rns_ifac_unmask",
        "rs_handheld_rns_set_enforce_ratchets",
    ] {
        assert!(
            header.contains(&format!("{name}(")),
            "{name} missing from the header"
        );
    }
}

#[test]
fn enforced_stamps_drop_unstamped_path_requests_for_the_own_destination() {
    let ctx = loaded_ctx();
    let _node = open_transport_into(ctx, 0);
    let mut p = policy(ctx);
    p.stamps_enforced = 1;
    set_policy(ctx, &p);
    let own = dest_hash(ctx);
    let ingest = |tag: [u8; 16], ext: Option<[u8; 16]>| {
        let mut payload = own.to_vec();
        payload.extend_from_slice(&[0x99; 16]);
        payload.extend_from_slice(&tag);
        if let Some(ext) = ext {
            payload.extend_from_slice(&ext);
        }
        let pr_dest = rns_lite_core::path_request_destination();
        let (mut raw, mut len) = ([0u8; 600], 0usize);
        assert_eq!(
            unsafe {
                rs_handheld_rns_packet_build_flagged(
                    0,
                    0,
                    2,
                    0,
                    0,
                    core::ptr::null(),
                    &pr_dest,
                    payload.as_ptr(),
                    payload.len(),
                    raw.as_mut_ptr(),
                    raw.len(),
                    &mut len,
                )
            },
            RsHandheldStatus::Ok
        );
        let mut action = -1;
        assert_eq!(
            unsafe {
                rs_handheld_rns_packet_ingest(
                    ctx,
                    raw.as_ptr(),
                    len,
                    0,
                    1_000,
                    &mut action,
                    core::ptr::null_mut(),
                    core::ptr::null_mut(),
                )
            },
            RsHandheldStatus::Ok
        );
        action
    };
    assert_ne!(
        ingest([0x31; 16], None),
        10,
        "unstamped request must not surface under enforcement"
    );
    // A valid stamp over own_dest || tag still surfaces.
    let tag = [0x32; 16];
    let material = rns_lite_core::pr_stamper::pr_stamp_material(&own, &tag);
    let mut search =
        rns_lite_core::stamps::NetworkStampSearch::new(&material, 4045, u64::MAX).unwrap();
    let mut n = 0u64;
    let stamp = loop {
        if let rns_lite_core::stamps::Progress::Complete { stamp, .. } = search.step(4096, |c| {
            c[6..].copy_from_slice(&n.to_be_bytes());
            n += 1;
        }) {
            break stamp;
        }
    };
    assert_eq!(
        ingest(
            tag,
            Some(rns_lite_core::transport::stamped_path_request_ext(&stamp))
        ),
        10
    );
    unsafe { rs_handheld_rns_shutdown(ctx) };
}
