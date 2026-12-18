// NoVoice — live voice calls over Reticulum are not built: LXST (rsLXST) is non-commercial with no derivatives (D3),
// and LXST calls are on hold (D22). ratspeak's ProtocolRuntime still owns a RustVoiceEngine, whose live-call C ABI
// (rs_handheld_voice_session_* / _packet_*, Rust only behind the `lxst` feature) is defined here as
// RS_HANDHELD_ERR_UNSUPPORTED. ProtocolRuntime starts voice as unavailable (_voice.configure(unavailable)).
// Voice notes are real (D21): src/core/voice is built and the codec comes from src/audio (upstream Codec2).

#include "ratspeak_protocol.h"

extern "C" {

size_t rs_handheld_voice_session_size(void) { return 0; }
size_t rs_handheld_voice_session_align(void) { return 1; }
rs_handheld_status_t rs_handheld_voice_session_init(uint8_t*, size_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                                    uint32_t, uint64_t) {
    return RS_HANDHELD_ERR_UNSUPPORTED;
}
rs_handheld_status_t rs_handheld_voice_session_apply(uint8_t*, uint32_t, uint32_t, uint32_t, uint64_t,
                                                     rs_handheld_voice_result_t*) {
    return RS_HANDHELD_ERR_UNSUPPORTED;
}
rs_handheld_status_t rs_handheld_voice_packet_view(const uint8_t*, size_t, rs_handheld_voice_packet_t*) {
    return RS_HANDHELD_ERR_UNSUPPORTED;
}
rs_handheld_status_t rs_handheld_voice_packet_encode(const uint32_t*, size_t, uint32_t, const uint8_t*, size_t,
                                                     uint8_t*, size_t, size_t*) {
    return RS_HANDHELD_ERR_UNSUPPORTED;
}

}  // extern "C"
