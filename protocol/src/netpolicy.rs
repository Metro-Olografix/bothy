//! Bothy network-policy ABI (owner decision D8, docs/16-decision-log.md): RNS 1.6 network
//! stamps, IFAC and ratchet enforcement as runtime settings. Bothy addition to the ratspeak
//! protocol crate; the protocol logic itself stays in rns-lite-core (third_party/rsReticulumLite).
//!
//! * Stamps: [`rs_handheld_rns_set_stamp_policy`] mirrors Python `Transport.STAMPS_*` /
//!   `STAMP_DESTINATIONS` / `STAMP_PRS` and the four costs. Bothy's default (set in
//!   `rs_handheld_rns_init`) is RNS 1.6.1's: check stamps, do not enforce, stamp own announces
//!   and path requests, so RNS 1.6.2 nodes (which drop unstamped traffic) keep accepting us.
//! * Destination stamp: a caller-owned, persistable job ([`RsHandheldDestStamp`]) searched in
//!   bounded steps from the firmware service loop, then loaded with
//!   [`rs_handheld_rns_dest_stamp_load`]; `rs_handheld_rns_announce` appends it from then on.
//! * Path-request stamps: `rs_handheld_rns_request_path` returns `Pending` under `stamp_prs`;
//!   [`rs_handheld_rns_path_request_stamp_step`] drives the node's stamper until the stamped
//!   request is queued (or times out after Python's 15 s `PR_STAMP_TIMEOUT`).
//! * IFAC: per-interface keys and frame mask/unmask ([`rs_handheld_rns_ifac_configure`],
//!   [`rs_handheld_rns_ifac_mask`], [`rs_handheld_rns_ifac_unmask`]). Default off.
//! * Ratchet enforcement: [`rs_handheld_rns_set_enforce_ratchets`]. Default off (LXMF default).

use super::*;
use rns_lite_core::identity::DestinationStamp;
use rns_lite_core::ifac::{
    IFAC_KEY_LENGTH, IFAC_LORA_DEFAULT_SIZE, IfacError, derive_ifac_key, has_ifac_flag,
    ifac_sign_into, ifac_verify_into,
};
use rns_lite_core::packet_buffer::{PacketBuffer, WireBuffer};
use rns_lite_core::pr_stamper::StamperStep;
use rns_lite_core::stamps::{
    NETWORK_STAMP_SIZE, NetworkStampSearch, Progress, STAMP_COST_CAP_FP, destination_stamp_material,
};
use zeroize::Zeroize;

// ---- Stamp policy -------------------------------------------------------------------------------

/// C mirror of the stamp switches and costs. Costs are 8.8 fixed point (256 = 1.0); a cost of 0
/// passed to `set_stamp_policy` selects the upstream default (`Transport.py` 1.6.1:
/// DESTINATION_COST 23.5, DESTINATION_VALUE 25.0, PR_COST = PR_VALUE 15.8). Booleans are 0/1.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RsHandheldStampPolicy {
    /// `STAMPS_ENABLED`: check inbound announce / path-request stamps.
    pub stamps_enabled: u8,
    /// `STAMPS_ENFORCED`: drop inbound announces / path requests without a valid stamp.
    pub stamps_enforced: u8,
    /// `STAMP_DESTINATIONS`: append the held destination stamp to own announces.
    pub stamp_destinations: u8,
    /// `STAMP_PRS`: stamp own path requests (request_path then returns Pending).
    pub stamp_prs: u8,
    pub destination_cost_fp: u16,
    pub destination_value_fp: u16,
    pub pr_cost_fp: u16,
    pub pr_value_fp: u16,
}
const _: () = assert!(core::mem::size_of::<RsHandheldStampPolicy>() == 12);

/// Bothy's default: RNS 1.6.1 defaults (stamping on, enforcement off).
pub(super) const fn bothy_default_stamp_policy() -> StampPolicy {
    let mut policy = StampPolicy::DEFAULT;
    policy.stamp_destinations = true;
    policy.stamp_prs = true;
    policy
}

fn policy_to_c(p: &StampPolicy) -> RsHandheldStampPolicy {
    RsHandheldStampPolicy {
        stamps_enabled: p.stamps_enabled as u8,
        stamps_enforced: p.stamps_enforced as u8,
        stamp_destinations: p.stamp_destinations as u8,
        stamp_prs: p.stamp_prs as u8,
        destination_cost_fp: p.destination_cost_fp,
        destination_value_fp: p.destination_value_fp,
        pr_cost_fp: p.pr_cost_fp,
        pr_value_fp: p.pr_value_fp,
    }
}

/// Replace the stamp switches/costs on the context and, if open, on the transport node (the node
/// keeps queued stamp jobs and cached stamps). Applied again by `open_transport`.
/// `ErrInvalidArg` on null, a boolean other than 0/1, or a cost above 100.0 (25600).
///
/// # Safety
/// `ctx` live; `policy` readable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_set_stamp_policy(
    ctx: *mut RsHandheldRns,
    policy: *const RsHandheldStampPolicy,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(p)) = (unsafe { ctx.as_mut() }, unsafe { policy.as_ref() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        let flags = [
            p.stamps_enabled,
            p.stamps_enforced,
            p.stamp_destinations,
            p.stamp_prs,
        ];
        let costs = [
            p.destination_cost_fp,
            p.destination_value_fp,
            p.pr_cost_fp,
            p.pr_value_fp,
        ];
        if flags.iter().any(|f| *f > 1) || costs.iter().any(|c| *c > STAMP_COST_CAP_FP) {
            return RsHandheldStatus::ErrInvalidArg;
        }
        let or_default = |v: u16, d: u16| if v == 0 { d } else { v };
        let d = StampPolicy::DEFAULT;
        let mut next = c.stamp_policy;
        next.stamps_enabled = p.stamps_enabled == 1;
        next.stamps_enforced = p.stamps_enforced == 1;
        next.stamp_destinations = p.stamp_destinations == 1;
        next.stamp_prs = p.stamp_prs == 1;
        next.destination_cost_fp = or_default(p.destination_cost_fp, d.destination_cost_fp);
        next.destination_value_fp = or_default(p.destination_value_fp, d.destination_value_fp);
        next.pr_cost_fp = or_default(p.pr_cost_fp, d.pr_cost_fp);
        next.pr_value_fp = or_default(p.pr_value_fp, d.pr_value_fp);
        c.stamp_policy = next;
        if let Some(mut node) = c.node {
            unsafe { node.as_mut() }.set_stamp_policy(next);
        }
        RsHandheldStatus::Ok
    })
}

/// Read the effective stamp policy (costs as used, never 0).
///
/// # Safety
/// `ctx` live; `out` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_get_stamp_policy(
    ctx: *const RsHandheldRns,
    out: *mut RsHandheldStampPolicy,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(out)) = (unsafe { ctx.as_ref() }, unsafe { out.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        *out = policy_to_c(&c.stamp_policy);
        RsHandheldStatus::Ok
    })
}

// ---- Destination stamp: caller-owned incremental search -----------------------------------------

/// Layout version of [`RsHandheldDestStamp`]; a persisted job with another version is refused.
pub const RS_HANDHELD_DEST_STAMP_JOB_VERSION: u8 = 1;
/// Upper bound on attempts per step call (each attempt is one SHA-256 compression).
pub const RS_HANDHELD_STAMP_STEP_MAX_ATTEMPTS: u32 = 1 << 20;

/// Search state for the own lxmf.delivery destination stamp. Plain data owned by the caller:
/// persist it verbatim (e.g. every few seconds of search) to resume after a reboot, and persist
/// `stamp` once `state == 1`. Candidates are `0^6 || next_counter (u64 BE)`: no entropy needed,
/// the stamp material (destination hash, public key, name hash) is public and fixed per identity.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RsHandheldDestStamp {
    /// Candidates already tried.
    pub next_counter: u64,
    /// Real value of the found stamp, 8.8 fixed point (state 1 only).
    pub value_fp: u32,
    /// Value searched for (policy `destination_value_fp` at begin).
    pub target_fp: u16,
    /// 0 searching, 1 complete.
    pub state: u8,
    /// [`RS_HANDHELD_DEST_STAMP_JOB_VERSION`].
    pub version: u8,
    /// The lxmf.delivery destination this job belongs to.
    pub destination_hash: [u8; DESTINATION_LENGTH],
    pub stamp: [u8; NETWORK_STAMP_SIZE],
    pub reserved: [u8; 2],
}
const _: () = {
    assert!(core::mem::size_of::<RsHandheldDestStamp>() == 48);
    assert!(core::mem::offset_of!(RsHandheldDestStamp, destination_hash) == 16);
    assert!(core::mem::offset_of!(RsHandheldDestStamp, stamp) == 32);
};

fn own_stamp_material(
    id: &LocalIdentity,
) -> [u8; rns_lite_core::stamps::DESTINATION_STAMP_MATERIAL_LENGTH] {
    destination_stamp_material(
        &id.lxmf_delivery_hash(),
        id.public_key(),
        &name_hash(LXMF_DELIVERY_NAME),
    )
}

fn counter_candidate(counter: u64) -> [u8; NETWORK_STAMP_SIZE] {
    let mut c = [0u8; NETWORK_STAMP_SIZE];
    c[NETWORK_STAMP_SIZE - 8..].copy_from_slice(&counter.to_be_bytes());
    c
}

/// Start a destination-stamp job for the loaded identity at the policy's destination value.
/// `ErrNotReady` without an identity.
///
/// # Safety
/// `ctx` live; `job` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_dest_stamp_begin(
    ctx: *const RsHandheldRns,
    job: *mut RsHandheldDestStamp,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(job)) = (unsafe { ctx.as_ref() }, unsafe { job.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        let Some(id) = &c.identity else {
            return RsHandheldStatus::ErrNotReady;
        };
        *job = RsHandheldDestStamp {
            target_fp: c.stamp_policy.destination_target_value_fp(None),
            version: RS_HANDHELD_DEST_STAMP_JOB_VERSION,
            destination_hash: id.lxmf_delivery_hash(),
            ..RsHandheldDestStamp::default()
        };
        RsHandheldStatus::Ok
    })
}

/// Test at most `attempts` (1..=2^20) further candidates. `Pending` while searching, `Ok` once
/// `state == 1` (also on later calls). `ErrInvalidArg` if the job is not a version-1 job for the
/// loaded identity (identity changed: begin again). Never touches the context.
///
/// # Safety
/// `ctx` live; `job` readable and writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_dest_stamp_step(
    ctx: *const RsHandheldRns,
    job: *mut RsHandheldDestStamp,
    attempts: u32,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(job)) = (unsafe { ctx.as_ref() }, unsafe { job.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        let Some(id) = &c.identity else {
            return RsHandheldStatus::ErrNotReady;
        };
        if job.version != RS_HANDHELD_DEST_STAMP_JOB_VERSION
            || job.destination_hash != id.lxmf_delivery_hash()
            || job.state > 1
            || attempts == 0
            || attempts > RS_HANDHELD_STAMP_STEP_MAX_ATTEMPTS
        {
            return RsHandheldStatus::ErrInvalidArg;
        }
        if job.state == 1 {
            return RsHandheldStatus::Ok;
        }
        let material = own_stamp_material(id);
        let Ok(mut search) = NetworkStampSearch::new(&material, job.target_fp, u64::MAX) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        let mut counter = job.next_counter;
        let progress = search.step(attempts, |candidate| {
            *candidate = counter_candidate(counter);
            counter = counter.wrapping_add(1);
        });
        job.next_counter = counter;
        match progress {
            Progress::Complete { stamp, value_fp } => {
                job.state = 1;
                job.stamp = stamp;
                job.value_fp = value_fp;
                RsHandheldStatus::Ok
            }
            Progress::Searching { .. } => RsHandheldStatus::Pending,
            _ => RsHandheldStatus::ErrInternal,
        }
    })
}

/// Hold `stamp` as the own destination stamp after checking it reaches the policy's destination
/// value over this identity's stamp material (`load_destination_stamp`, Stamps.py). `ErrCrypto`
/// if it does not; the held stamp is unchanged then. Cleared when another identity is loaded.
///
/// # Safety
/// `ctx` live; `stamp` 14 readable bytes; `out_value_fp` null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_dest_stamp_load(
    ctx: *mut RsHandheldRns,
    stamp: *const [u8; NETWORK_STAMP_SIZE],
    out_value_fp: *mut u32,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(stamp)) = (unsafe { ctx.as_mut() }, unsafe { stamp.as_ref() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        let Some(id) = &c.identity else {
            return RsHandheldStatus::ErrNotReady;
        };
        let target = c.stamp_policy.destination_target_value_fp(None);
        match DestinationStamp::verify(&own_stamp_material(id), stamp, target) {
            Some(held) => {
                if let Some(out) = unsafe { out_value_fp.as_mut() } {
                    *out = held.value_fp;
                }
                c.dest_stamp = Some(held);
                RsHandheldStatus::Ok
            }
            None => RsHandheldStatus::ErrCrypto,
        }
    })
}

/// The held destination stamp, if any (`ErrNotReady` when none is held).
///
/// # Safety
/// `ctx` live; `out_stamp` 14 writable bytes; `out_value_fp` null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_dest_stamp_current(
    ctx: *const RsHandheldRns,
    out_stamp: *mut [u8; NETWORK_STAMP_SIZE],
    out_value_fp: *mut u32,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(out)) = (unsafe { ctx.as_ref() }, unsafe { out_stamp.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        match &c.dest_stamp {
            Some(held) => {
                *out = held.stamp;
                if let Some(v) = unsafe { out_value_fp.as_mut() } {
                    *v = held.value_fp;
                }
                RsHandheldStatus::Ok
            }
            None => RsHandheldStatus::ErrNotReady,
        }
    })
}

// ---- Path-request stamps ------------------------------------------------------------------------

pub const RS_HANDHELD_PR_STAMP_IDLE: i32 = 0;
pub const RS_HANDHELD_PR_STAMP_SEARCHING: i32 = 1;
pub const RS_HANDHELD_PR_STAMP_SENT: i32 = 2;
pub const RS_HANDHELD_PR_STAMP_TIMED_OUT: i32 = 3;

/// Advance the node's path-request stamper (queued by `request_path` returning `Pending`) by at
/// most `attempts` (1..=2^20) candidates. `*out_state`: 0 idle (nothing queued), 1 searching,
/// 2 a stamped request was queued (poll outbound_select), 3 the job hit the 15 s timeout and
/// its request was dropped (Transport.py). Call repeatedly while it reports 1 or the queue is
/// non-empty; one call handles one job. `ErrCapacity` if the finished request could not be
/// queued (its stamp stays cached: request the path again). `ErrNotReady` without a node.
///
/// # Safety
/// `ctx` live; `out_state` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_path_request_stamp_step(
    ctx: *mut RsHandheldRns,
    now_ms: u64,
    attempts: u32,
    out_state: *mut i32,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(out_state)) = (unsafe { ctx.as_mut() }, unsafe { out_state.as_mut() })
        else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        if attempts == 0 || attempts > RS_HANDHELD_STAMP_STEP_MAX_ATTEMPTS {
            return RsHandheldStatus::ErrInvalidArg;
        }
        let Some(mut node) = c.node else {
            return RsHandheldStatus::ErrNotReady;
        };
        let node = unsafe { node.as_mut() };
        // Monotonic context counter: each step re-creates the search, so fresh candidates
        // must not depend on caller entropy (PR material already holds the random tag).
        let mut counter = c.stamp_counter;
        let step = node.step_path_request_stamp(now_ms, attempts, |candidate| {
            *candidate = counter_candidate(counter);
            counter = counter.wrapping_add(1);
        });
        c.stamp_counter = counter;
        match step {
            Ok(StamperStep::Idle) => *out_state = RS_HANDHELD_PR_STAMP_IDLE,
            Ok(StamperStep::Searching { .. }) => *out_state = RS_HANDHELD_PR_STAMP_SEARCHING,
            Ok(StamperStep::Ready { .. }) => *out_state = RS_HANDHELD_PR_STAMP_SENT,
            Ok(StamperStep::TimedOut { .. }) => *out_state = RS_HANDHELD_PR_STAMP_TIMED_OUT,
            Err(_) => return RsHandheldStatus::ErrCapacity,
        }
        RsHandheldStatus::Ok
    })
}

// ---- IFAC ---------------------------------------------------------------------------------------

/// Interface ids that can carry IFAC (the pump uses 0..=6).
pub const RS_HANDHELD_IFAC_SLOTS: usize = 8;

/// One interface's IFAC key; wiped on replacement, disable and context drop.
pub(super) struct IfacSlot {
    key: [u8; IFAC_KEY_LENGTH],
    size: u8,
}

/// Per-interface IFAC slots, heap-allocated on the first `ifac_configure`.
pub(super) type IfacTable = [Option<IfacSlot>; RS_HANDHELD_IFAC_SLOTS];

fn ifac_slot(c: &RsHandheldRns, interface_id: u8) -> Result<Option<&IfacSlot>, RsHandheldStatus> {
    if interface_id as usize >= RS_HANDHELD_IFAC_SLOTS {
        return Err(RsHandheldStatus::ErrInvalidArg);
    }
    Ok(c.ifac
        .as_ref()
        .and_then(|t| t[interface_id as usize].as_ref()))
}

impl Drop for IfacSlot {
    fn drop(&mut self) {
        self.key.zeroize();
    }
}

fn optional_str<'a>(ptr: *const u8, len: usize) -> Result<Option<&'a str>, RsHandheldStatus> {
    if len == 0 {
        // Python treats an empty network_name / passphrase like an absent one (Reticulum.py).
        return Ok(None);
    }
    if ptr.is_null() {
        return Err(RsHandheldStatus::ErrInvalidArg);
    }
    let bytes = unsafe { core::slice::from_raw_parts(ptr, len) };
    core::str::from_utf8(bytes)
        .map(Some)
        .map_err(|_| RsHandheldStatus::ErrInvalidArg)
}

/// Configure IFAC on `interface_id` from a network name and/or passphrase (UTF-8, not NUL
/// terminated; length 0 = absent), exactly as Python derives `ifac_key` (Reticulum.py:1458-1470).
/// Both absent disables IFAC on that interface. `ifac_size` is the tag length in BYTES (1..=64;
/// 0 = the RNode default 8; Python config gives bits, divide by 8). The key never leaves Rust.
///
/// # Safety
/// `ctx` live; non-empty strings readable for their lengths.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_ifac_configure(
    ctx: *mut RsHandheldRns,
    interface_id: u8,
    network_name: *const u8,
    network_name_len: usize,
    passphrase: *const u8,
    passphrase_len: usize,
    ifac_size: u8,
) -> RsHandheldStatus {
    guard(|| {
        let Some(c) = (unsafe { ctx.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        let slot = interface_id as usize;
        if slot >= RS_HANDHELD_IFAC_SLOTS || ifac_size as usize > SIGNATURE_LENGTH {
            return RsHandheldStatus::ErrInvalidArg;
        }
        let name = match optional_str(network_name, network_name_len) {
            Ok(v) => v,
            Err(e) => return e,
        };
        let pass = match optional_str(passphrase, passphrase_len) {
            Ok(v) => v,
            Err(e) => return e,
        };
        if name.is_none() && pass.is_none() {
            if let Some(table) = c.ifac.as_mut() {
                table[slot] = None;
            }
            return RsHandheldStatus::Ok;
        }
        let Ok(key) = derive_ifac_key(name, pass) else {
            return RsHandheldStatus::ErrInternal;
        };
        let size = if ifac_size == 0 {
            IFAC_LORA_DEFAULT_SIZE
        } else {
            ifac_size
        };
        let table = c
            .ifac
            .get_or_insert_with(|| Box::new([const { None }; RS_HANDHELD_IFAC_SLOTS]));
        table[slot] = Some(IfacSlot { key, size });
        RsHandheldStatus::Ok
    })
}

/// IFAC tag length on `interface_id` in bytes, 0 when IFAC is off. Masked frames are this much
/// longer than the clear packet: budget the interface's clear MTU accordingly.
///
/// # Safety
/// `ctx` live; `out_size` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_ifac_size(
    ctx: *const RsHandheldRns,
    interface_id: u8,
    out_size: *mut u8,
) -> RsHandheldStatus {
    guard(|| {
        let (Some(c), Some(out)) = (unsafe { ctx.as_ref() }, unsafe { out_size.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        match ifac_slot(c, interface_id) {
            Ok(slot) => *out = slot.map_or(0, |s| s.size),
            Err(e) => return e,
        }
        RsHandheldStatus::Ok
    })
}

fn ifac_failure(e: IfacError) -> RsHandheldStatus {
    match e {
        IfacError::ExceedsMtu | IfacError::Buffer(_) => RsHandheldStatus::ErrCapacity,
        IfacError::InvalidSize => RsHandheldStatus::ErrInvalidArg,
        IfacError::Hkdf => RsHandheldStatus::ErrInternal,
        // TooShort / MissingFlag / AuthenticationFailed: not a frame of this network.
        _ => RsHandheldStatus::ErrCrypto,
    }
}

/// Outbound: write the frame to send on `interface_id` into `out`. With IFAC on, the packet is
/// tagged and masked (Transport.handle_outgoing_ifac); with IFAC off it is copied unchanged, so
/// the pump can call this for every frame. `ErrCapacity` if `out_cap` is too small or the
/// packet exceeds the 500-byte MTU. `raw` and `out` must not overlap.
///
/// # Safety
/// `ctx` live; `raw` readable for `raw_len`; `out` writable for `out_cap`; `out_len` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_ifac_mask(
    ctx: *const RsHandheldRns,
    interface_id: u8,
    raw: *const u8,
    raw_len: usize,
    out: *mut u8,
    out_cap: usize,
    out_len: *mut usize,
) -> RsHandheldStatus {
    guard(|| {
        let Some(c) = (unsafe { ctx.as_ref() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        if raw.is_null() || out.is_null() || out_len.is_null() {
            return RsHandheldStatus::ErrInvalidArg;
        }
        let slot = match ifac_slot(c, interface_id) {
            Ok(slot) => slot,
            Err(e) => return e,
        };
        let raw = unsafe { core::slice::from_raw_parts(raw, raw_len) };
        let out = unsafe { core::slice::from_raw_parts_mut(out, out_cap) };
        let Some(slot) = slot else {
            if raw.len() > out.len() {
                return RsHandheldStatus::ErrCapacity;
            }
            out[..raw.len()].copy_from_slice(raw);
            unsafe { *out_len = raw.len() };
            return RsHandheldStatus::Ok;
        };
        let mut wire = WireBuffer::default();
        if let Err(e) = ifac_sign_into(raw, &slot.key, slot.size, &mut wire) {
            return ifac_failure(e);
        }
        if wire.len() > out.len() {
            return RsHandheldStatus::ErrCapacity;
        }
        out[..wire.len()].copy_from_slice(wire.as_slice());
        unsafe { *out_len = wire.len() };
        RsHandheldStatus::Ok
    })
}

/// Inbound: authenticate and unmask a received frame from `interface_id` into the clear packet
/// to pass to packet_ingest. With IFAC on: `ErrCrypto` for a frame without the IFAC flag, too
/// short, or with a wrong tag (drop it). With IFAC off: a frame WITH the IFAC flag is `ErrCrypto`
/// (Python drops it too), any other frame is copied unchanged. `raw` and `out` must not overlap.
///
/// # Safety
/// `ctx` live; `raw` readable for `raw_len`; `out` writable for `out_cap`; `out_len` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_ifac_unmask(
    ctx: *const RsHandheldRns,
    interface_id: u8,
    raw: *const u8,
    raw_len: usize,
    out: *mut u8,
    out_cap: usize,
    out_len: *mut usize,
) -> RsHandheldStatus {
    guard(|| {
        let Some(c) = (unsafe { ctx.as_ref() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        if raw.is_null() || out.is_null() || out_len.is_null() {
            return RsHandheldStatus::ErrInvalidArg;
        }
        let slot = match ifac_slot(c, interface_id) {
            Ok(slot) => slot,
            Err(e) => return e,
        };
        let raw = unsafe { core::slice::from_raw_parts(raw, raw_len) };
        let out = unsafe { core::slice::from_raw_parts_mut(out, out_cap) };
        let Some(slot) = slot else {
            if has_ifac_flag(raw) {
                return RsHandheldStatus::ErrCrypto;
            }
            if raw.len() > out.len() {
                return RsHandheldStatus::ErrCapacity;
            }
            out[..raw.len()].copy_from_slice(raw);
            unsafe { *out_len = raw.len() };
            return RsHandheldStatus::Ok;
        };
        let mut plain = PacketBuffer::default();
        if let Err(e) = ifac_verify_into(raw, &slot.key, slot.size, &mut plain) {
            return ifac_failure(e);
        }
        if plain.len() > out.len() {
            return RsHandheldStatus::ErrCapacity;
        }
        out[..plain.len()].copy_from_slice(plain.as_slice());
        unsafe { *out_len = plain.len() };
        RsHandheldStatus::Ok
    })
}

// ---- Ratchet enforcement ------------------------------------------------------------------------

/// When on (1), inbound opportunistic LXMF to the own destination is accepted only if it was
/// encrypted to one of the retained own ratchets: a message sealed to the base identity key is
/// rejected with `ErrCrypto` by lxmf_parse / parse_hint / parse_auto / peek_source(_hint) /
/// parse_hint_media / relay_decrypt (Python `Destination.enforce_ratchets`; with an empty ring
/// every such message is rejected, as in Python). Link-delivered LXMF is unaffected (Links have
/// their own ephemeral keys). Default off (LXMRouter `enforce_ratchets=False`).
///
/// # Safety
/// `ctx` live.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rs_handheld_rns_set_enforce_ratchets(
    ctx: *mut RsHandheldRns,
    enabled: i32,
) -> RsHandheldStatus {
    guard(|| {
        let Some(c) = (unsafe { ctx.as_mut() }) else {
            return RsHandheldStatus::ErrInvalidArg;
        };
        if enabled != 0 && enabled != 1 {
            return RsHandheldStatus::ErrInvalidArg;
        }
        c.enforce_ratchets = enabled == 1;
        RsHandheldStatus::Ok
    })
}

/// `true` when a decrypt that used the base key (`ring_index == None`) must be refused.
pub(super) fn ratchet_refused(c: &RsHandheldRns, ring_index: Option<usize>) -> bool {
    c.enforce_ratchets && ring_index.is_none()
}

#[cfg(test)]
#[path = "netpolicy_tests.rs"]
mod netpolicy_tests;
