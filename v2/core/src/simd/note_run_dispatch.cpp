// Choosing the note-run kernels once (see note_run.h). Compiled for the baseline target.
#include "note_run.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#if defined(_MSC_VER)
#include <intrin.h>
#include <immintrin.h>
#endif

namespace midibn::simd {

// The selection rule on given CPUID values; read_xcr0 is called only after OSXSAVE and AVX are seen (XGETBV faults
// without OSXSAVE).
bool avx2_from_cpu_bits(uint32_t max_leaf, uint32_t ecx1, uint32_t ebx7, uint64_t (*read_xcr0)())
{
    if (max_leaf < 7) return false;
    if ((ecx1 & (1u << 27)) == 0 || (ecx1 & (1u << 28)) == 0) return false;   // OSXSAVE and AVX
    if ((read_xcr0() & 0x6) != 0x6) return false;   // the system saves the XMM and YMM registers
    return (ebx7 & (1u << 5)) != 0;                  // leaf 7, EBX bit 5: AVX2
}

namespace {

bool detect_avx2()
{
#if defined(_MSC_VER)
    int r[4];
    __cpuid(r, 0);
    const uint32_t maxLeaf = static_cast<uint32_t>(r[0]);
    __cpuid(r, 1);
    const uint32_t ecx1 = static_cast<uint32_t>(r[2]);
    uint32_t ebx7 = 0;
    if (maxLeaf >= 7) { __cpuidex(r, 7, 0); ebx7 = static_cast<uint32_t>(r[1]); }
    return avx2_from_cpu_bits(maxLeaf, ecx1, ebx7, [] { return static_cast<uint64_t>(_xgetbv(0)); });
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") != 0;    // includes the system's YMM state (GCC and Clang check XGETBV)
#endif
}

bool scalar_requested()
{
#if defined(_MSC_VER)
#pragma warning(disable : 4996)   // getenv: read once, at the first load (this file only)
#endif
    const char* v = std::getenv("MIDIBN_SCALAR");
    return v && *v && std::strcmp(v, "0") != 0;
}

const Kernels kScalar{};
const Kernels kAvx2{ &scan_note_run_avx2, &parse_note_run_avx2, "avx2" };

std::atomic<const Kernels*>& chosen()
{
    static std::atomic<const Kernels*> value{ nullptr };
    return value;
}

} // namespace

bool avx2_supported()
{
    static const bool supported = detect_avx2();
    return supported;
}

const Kernels& kernels()
{
    const Kernels* k = chosen().load(std::memory_order_acquire);
    if (!k) {
        k = avx2_supported() && !scalar_requested() ? &kAvx2 : &kScalar;
        chosen().store(k, std::memory_order_release);
    }
    return *k;
}

void set_vector_paths(bool on)
{
    chosen().store(on && avx2_supported() ? &kAvx2 : &kScalar, std::memory_order_release);
}

} // namespace midibn::simd
