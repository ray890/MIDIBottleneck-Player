// Windows 98 console parity program only (tools/capability_probe.cpp): two symbols the 486 build of std::atomic<int64_t>
// still asks for besides the own ___atomic_*_8 functions in w98_atomic64.cpp. Not part of the players.
#include <stdint.h>

extern "C" bool w98p_cx8(volatile void*, void*, uint64_t, bool, int, int) __asm__("___atomic_compare_exchange_8");

extern "C" uint64_t __sync_val_compare_and_swap_8(volatile void* p, uint64_t expected, uint64_t desired)
{
    uint64_t e = expected;
    w98p_cx8(p, &e, desired, false, 5, 5);
    return e;
}

// The 8-byte atomics are our own functions that fall back to a lock on a CPU without CMPXCHG8B, so they are not
// reported as lock-free (the probe only prints this).
// Weak: the 386 test build also has w386_atomic.cpp, which defines the real one (strong wins; was a link error).
extern "C" __attribute__((weak)) bool __atomic_is_lock_free(unsigned, const volatile void*)
{
    return false;
}
