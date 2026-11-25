/* Deterministic speech-like test signal for the Codec2 tests (tests/audio) and the interop harness (tools/interop).
 * Synthetic, so no recording with an unclear licence is needed: a glottal pulse train with a moving pitch through three
 * formant resonators (vowels a / i / u / e / o), noise fricatives, and silent gaps. Mono, 8 kHz, signed 16-bit. */
#ifndef BOTHY_TESTS_SPEECH_SIGNAL_H
#define BOTHY_TESTS_SPEECH_SIGNAL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fill `out` with `samples` samples; the same seed always gives the same samples on every platform that has IEEE-754
 * binary64 and a correctly rounded sqrt (only + - * / sqrt are used, no libm transcendental functions). */
void bothy_speech_signal(int16_t *out, size_t samples, uint32_t seed);

#ifdef __cplusplus
}
#endif

#endif
