// Host-only harness. Include the actual firmware wire codec, unchanged.
#[repr(i32)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum RsHandheldStatus {
    Ok=0, ErrInvalidArg=1, ErrCapacity=2, ErrUnsupported=5, ErrInternal=255,
}
fn guard<F: FnOnce() -> RsHandheldStatus>(f: F) -> RsHandheldStatus {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)).unwrap_or(RsHandheldStatus::ErrInternal)
}
#[path = "../../../protocol/src/rrc.rs"]
mod rrc;
