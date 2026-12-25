/* fm_bigpool_engine.c - FM1's port/fmsynth.c, unchanged, compiled with its memory calls going to the test allocator of
 * tests/fm_bigpool_test.c (which can refuse memory on request), for midibn-fm-bigpool-test only. The player uses the plain file. */
#include <stdlib.h>   /* first, so the C library's own realloc declaration is not renamed */
#include <stddef.h>
void *fm_test_realloc(void *p, size_t n);
#define realloc fm_test_realloc
#include "fmsynth.c"
