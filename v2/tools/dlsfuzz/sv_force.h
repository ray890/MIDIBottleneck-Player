/* force-included into the Sonivox C files of the damage test: the Windows build's own compatibility lines, and the C
   library's memory calls replaced by the test's counted and guarded ones (dlsfuzz.cpp). */
#pragma once
#include <stdlib.h>
#include <stdint.h>
#ifdef __clang__
#define EAS_INLINE static __inline
#else
#include "c_compat.h"
#endif
void* df_malloc(size_t n);
void df_free(void* p);
#define malloc df_malloc
#define free df_free
