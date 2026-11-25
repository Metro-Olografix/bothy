// NoVoice — Bothy builds no voice calls and no voice memos (owner decision D3: rsLXST is non-commercial with no
// derivatives, docs/16-decision-log.md). ratspeak's ProtocolRuntime still owns a RustVoiceEngine and a memo
// Controller, and src/core/voice/ is not compiled (src/CMakeLists.txt). This file supplies inert definitions so the
// protocol runtime links:
//  - the rs_handheld_voice_* C ABI functions (declared in protocol/include/ratspeak_protocol.h, implemented in Rust
//    only behind the `lxst` feature) report RS_HANDHELD_ERR_UNSUPPORTED;
//  - the memo Controller refuses every command with AudioUnavailable and is always drained;
//  - VoiceWorker::memoryStatus reports nothing.
// ProtocolRuntime already starts voice as unavailable (ProtocolRuntime.cpp: _voice.configure(unavailable)).
// No LXST code, no audio code. Found by the A9 interop review and a symbol check of src/core (2026-11-25).

#include "ratspeak_protocol.h"
#include "voice/MemoController.h"
#include "voice/VoiceWorker.h"

extern "C" {

rs_handheld_status_t rs_handheld_voice_profile(uint32_t, rs_handheld_voice_profile_t*) {
    return RS_HANDHELD_ERR_UNSUPPORTED;
}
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

namespace handheld::memo {

void Controller::begin(const Deps& d, const uint8_t[16], uint8_t) { _d = d; }
Code Controller::command(const Command&, storage::memo::Command) { return Code::AudioUnavailable; }
void Controller::poll(uint64_t) {}
void Controller::stop() {}
void Controller::configureVolume(uint8_t) {}
void Controller::configureRetention(uint8_t) {}
bool Controller::drained() const { return true; }

}  // namespace handheld::memo

namespace handheld::voice {

// Same behaviour as the host-test seam in voice/VoiceWorker.h (#else branch): no audio hardware is ever claimed.
void VoiceWorker::keepInputAlive() {}
VoiceWorker::MemoryStatus VoiceWorker::memoryStatus() { return {}; }
uint8_t VoiceWorker::capabilities() const { return 0; }
Code VoiceWorker::prepare(uint32_t, uint8_t, uint8_t) { return Code::AudioUnavailable; }
Code VoiceWorker::prepareMemo(uint32_t, AudioUse, uint16_t, uint8_t, uint32_t) { return Code::AudioUnavailable; }
Code VoiceWorker::prepareMemoPlayback(uint32_t, uint16_t, uint8_t, uint32_t, uint16_t) {
    return Code::AudioUnavailable;
}
void VoiceWorker::finishMemo() {}
void VoiceWorker::stop() {}
bool VoiceWorker::drained() { return true; }
AudioStatus VoiceWorker::status() const { return {}; }
void VoiceWorker::capture(bool, uint32_t) {}
void VoiceWorker::flush() {}
void VoiceWorker::volume(uint8_t) {}
bool VoiceWorker::receive(const Encoded&) { return false; }
bool VoiceWorker::take(Encoded&) { return false; }

}  // namespace handheld::voice
