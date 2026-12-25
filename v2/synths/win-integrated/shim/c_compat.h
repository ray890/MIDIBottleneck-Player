// Force-included into the vendored Sonivox C files on MSVC: the compiler attribute and the overflow-checking builtins used by one
// function each are GCC/Clang syntax, not MSVC. The only uses are in eas_smf.c, always with a 64-bit unsigned result.
#pragma once
#include <stdint.h>
#define __attribute__(x)
// Sonivox's inline helpers (EAS_INLINE: GetSynthPtr, GetRegionPtr, VMKeyOf, PtrOfs, ...) are static here, as eas_types.h
// already makes them under GCC/Clang ("inline static"). Its MSVC default, a plain __inline, gives each one an external name that the
// linker merges into ONE copy for the whole program. The speed variants (mono, 16,000 Hz; sonivox.cmake) are the same sources built
// again under prefixed names, and sv_variant_names.h (made from GCC's global names) does not list these helpers, so the four builds
// shared them. In the whole-program-optimised XP IA32 build (/GL) the one surviving GetSynthPtr, which returns the STANDARD build's
// voice code, was inlined into every variant's voice manager: the mono build then mixed two channels into its one-channel mix buffer
// (a heap overrun of 512 bytes per block) and the 16,000 Hz build ran 22,050 Hz voice code. eas_types.h keeps a definition given first.
#define EAS_INLINE static __inline
static __inline int midibn_mul_overflow_u64(uint64_t a, uint64_t b, uint64_t* r) { *r = a * b; return a != 0 && *r / a != b; }
static __inline int midibn_add_overflow_u64(uint64_t a, uint64_t b, uint64_t* r) { *r = a + b; return *r < a; }
#define __builtin_mul_overflow(a, b, r) midibn_mul_overflow_u64((uint64_t)(a), (uint64_t)(b), (uint64_t*)(r))
#define __builtin_add_overflow(a, b, r) midibn_add_overflow_u64((uint64_t)(a), (uint64_t)(b), (uint64_t*)(r))
