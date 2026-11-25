/* Forced include for every upstream Codec2 source Bothy compiles (-include, see src/audio/codec2.cmake).
 *
 * Upstream Codec2 allocates with three spellings: MALLOC/CALLOC/FREE (src/debug_alloc.h, which calls
 * codec2_malloc/codec2_calloc/codec2_free when __EMBEDDED__ is defined), KISS_FFT_MALLOC/KISS_FFT_FREE
 * (src/kiss_fft.h:32-33, plain malloc/free) and plain malloc/free (src/nlp.c:117, src/mbest.c:43-62; mbest
 * allocates and frees twice per 700C encoded frame, src/newamp1.c:182-209). This header routes all three to
 * Bothy's arena allocator in src/audio/Codec2Voice.cpp, which places Codec2's state inside the caller-owned
 * codec storage (rs_handheld_voice_codec_size bytes) and per-frame scratch after it. No heap is used.
 *
 * <stdlib.h> is included first so its declarations keep the real names; the function-like macros below only
 * rewrite calls in the Codec2 sources (KISS_FFT_MALLOC(n) expands to malloc(n), which is rescanned).
 * The upstream sources are not modified.
 */
#ifndef BOTHY_CODEC2_ALLOC_H
#define BOTHY_CODEC2_ALLOC_H

#include <stddef.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif
void *bothy_codec2_malloc(size_t size);
void *bothy_codec2_calloc(size_t count, size_t size);
void bothy_codec2_free(void *pointer);
#ifdef __cplusplus
}
#endif

/* debug_alloc.h declares these as extern functions under __EMBEDDED__. */
#define codec2_malloc bothy_codec2_malloc
#define codec2_calloc bothy_codec2_calloc
#define codec2_free bothy_codec2_free

#define malloc(size) bothy_codec2_malloc(size)
#define calloc(count, size) bothy_codec2_calloc(count, size)
#define free(pointer) bothy_codec2_free(pointer)

#endif
