/* fm_msvc_compat.h - force-included (/FI) when MSVC compiles FM1's engine sources. The engine's voice pool (VP_MAPS, wide builds)
   uses the GCC built-in __builtin_ctz; MSVC has none, so it is provided here with _BitScanForward. The engine files stay
   exactly as FM1 ships them. Only called with a nonzero argument (as the engine does). */
#ifndef FM_MSVC_COMPAT_H
#define FM_MSVC_COMPAT_H
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static __inline unsigned fm_msvc_ctz(unsigned long x) { unsigned long i = 0; _BitScanForward(&i, x); return (unsigned)i; }
#define __builtin_ctz(x) fm_msvc_ctz((unsigned long)(x))
#endif
#endif
