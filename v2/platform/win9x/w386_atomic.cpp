// Windows 9x program that also runs on a 386 ("386-compatible" build): the 1-, 2- and 4-byte atomic library
// functions. Only linked into programs built with the i386 toolchain (v2/tools/win9x/build-386compat.sh); the normal
// Windows 98 programs (built for the 486) inline these operations and never call them.
//
// project decision of 11-27 Built for the 386, GCC has no compare-and-swap (CMPXCHG) or exchange-and-add (XADD)
// instruction, so it calls the functions below. Every one of them chooses, once per process, silently:
//   - 486 or later (the processor can toggle the EFLAGS AC bit, bit 18): LOCK CMPXCHG / LOCK XADD / XCHG, lock-free, the
//     same instructions the normal build inlines; the extra cost is the call and one well-predicted test.
//   - 386 (the AC bit is fixed at 0): one process-wide XCHG spin lock (XCHG with memory is locked on every x86) around plain
//     reads and writes. The 386 build routes EVERY atomic write through these functions (the compiler flag
//     -fno-inline-atomics and the forced header w386_force.h, which turns __sync_lock_test_and_set, the Windows
//     InterlockedExchange, into a call too), so no write can slip between a locked read and write on the same variable.
//     Loads stay plain reads on both ways: an aligned read of 1, 2 or 4 bytes is atomic on every x86.
// Test aid: the environment variable MIDIBN_TEST_ATOMICS=lock forces the 386 way on any processor (used on Windows 10 to
// run the self-test, the unit tests and the benchmark through the lock code). The 8-byte functions are in w98_atomic64.cpp.
// This file is compiled WITHOUT w386_force.h and without -fno-inline-atomics (it is the implementation).
#include <windows.h>
#include <stdint.h>

// P21-9XONE: exported, so w386_force.h can test it inline and write the 486 instruction out on the 486-or-later way.
extern "C" { int w386_atomics_way = 0; }

namespace {

int& level = w386_atomics_way;   // 0 not yet known, 3 = 386 way (lock), 4 = 486 or later (lock-free); a race on first use repeats the same answer

__attribute__((noinline)) int detect_level()
{
    char buffer[16];
    DWORD n = GetEnvironmentVariableA("MIDIBN_TEST_ATOMICS", buffer, sizeof buffer);
    int result;
    if (n > 0 && n < sizeof buffer && (buffer[0] == 'l' || buffer[0] == 'L')) {
        result = 3;
    } else {
        // The 386 cannot change EFLAGS bit 18 (AC, alignment check); the 486 and later can. The flag is restored at once.
        uint32_t a, b;
        __asm__ __volatile__("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x40000, %0\n\tpushl %0\n\tpopfl\n\tpushfl\n\tpopl %0\n\t"
                             "pushl %1\n\tpopfl" : "=&r"(a), "=&r"(b) : : "cc");
        result = ((a ^ b) & 0x40000) != 0 ? 4 : 3;
    }
    level = result;
    return result;
}

inline bool lock_free()
{
    int l = level;
    if (__builtin_expect(l == 4, 1)) return true;
    if (l == 0) return detect_level() == 4;
    return false;
}

volatile LONG spin = 0;
struct Hold {
    Hold() { for (int n = 0; xchg_long(&spin, 1) != 0; ++n) Sleep(n < 4 ? 0 : 1); }
    ~Hold() { xchg_long(&spin, 0); }
    static LONG xchg_long(volatile LONG* p, LONG v) { __asm__ __volatile__("xchgl %0, %1" : "+r"(v), "+m"(*p) : : "memory"); return v; }
};

// 486-or-later instructions: only reached when lock_free() said so.
template <class T> inline T cas_486(volatile T* p, T expected, T desired)
{
    T prev;
    __asm__ __volatile__("lock; cmpxchg %2, %1" : "=a"(prev), "+m"(*p) : "q"(desired), "0"(expected) : "memory", "cc");
    return prev;
}
template <class T> inline T xadd_486(volatile T* p, T v)
{
    __asm__ __volatile__("lock; xadd %0, %1" : "+q"(v), "+m"(*p) : : "memory", "cc");
    return v;
}
template <class T> inline T xchg_any(volatile T* p, T v)   // XCHG exists on the 386 too
{
    __asm__ __volatile__("xchg %0, %1" : "+q"(v), "+m"(*p) : : "memory");
    return v;
}

template <class T> inline T load(const volatile void* vp)
{
    __asm__ __volatile__("" : : : "memory");
    T v = *static_cast<const volatile T*>(vp);
    __asm__ __volatile__("" : : : "memory");
    return v;
}
template <class T> inline void store(volatile void* vp, T v, int order)
{
    volatile T* p = static_cast<volatile T*>(vp);
    if (lock_free()) {
        if (order == __ATOMIC_SEQ_CST) { xchg_any(p, v); return; }
        __asm__ __volatile__("" : : : "memory");
        *p = v;
        __asm__ __volatile__("" : : : "memory");
        return;
    }
    Hold h;
    *p = v;
}
template <class T> inline T exchange(volatile void* vp, T v)
{
    volatile T* p = static_cast<volatile T*>(vp);
    if (lock_free()) return xchg_any(p, v);
    Hold h;
    T o = *p;
    *p = v;
    return o;
}
template <class T> inline T cas(volatile void* vp, T expected, T desired)   // returns the previous value
{
    volatile T* p = static_cast<volatile T*>(vp);
    if (lock_free()) return cas_486(p, expected, desired);
    Hold h;
    T o = *p;
    if (o == expected) *p = desired;
    return o;
}
template <class T> inline T fetch_add(volatile void* vp, T v)   // returns the old value
{
    volatile T* p = static_cast<volatile T*>(vp);
    if (lock_free()) return xadd_486(p, v);
    Hold h;
    T o = *p;
    *p = static_cast<T>(o + v);
    return o;
}
template <class T, class F> inline T fetch_op(volatile void* vp, T v, F f)   // returns the old value
{
    volatile T* p = static_cast<volatile T*>(vp);
    if (lock_free()) {
        T o = *p;
        for (;;) {
            T prev = cas_486(p, o, f(o, v));
            if (prev == o) return o;
            o = prev;
        }
    }
    Hold h;
    T o = *p;
    *p = f(o, v);
    return o;
}

template <class T> struct Ops {
    static T add(T o, T v) { return static_cast<T>(o + v); }
    static T sub(T o, T v) { return static_cast<T>(o - v); }
    static T band(T o, T v) { return static_cast<T>(o & v); }
    static T bor(T o, T v) { return static_cast<T>(o | v); }
    static T bxor(T o, T v) { return static_cast<T>(o ^ v); }
    static T bnand(T o, T v) { return static_cast<T>(~(o & v)); }
};

}  // namespace

extern "C" int w386_atomics_level() { lock_free(); return level; }
// P21-9XONE: choose the way before the program's other start-up code, so the inline 486 instructions apply from the start
// (any atomic used earlier simply takes the call, which chooses then).
__attribute__((constructor(101))) static void w386_choose_at_start() { lock_free(); }

// P21-9XONE5: libstdc++'s reference counts (shared_ptr, std::locale, exception objects). The i386 toolchain's libstdc++ is
// configured without atomic builtins (_GLIBCXX_ATOMIC_BUILTINS unset, because it is built for the 386), so every count
// change in the program, ours and libstdc++'s own, is a call to one of these two functions (1,839 call sites in the
// player). The library's own copies (atomicity.o) take one process-wide XCHG spin lock on every processor, where the 486
// program inlines LOCK XADD (shared_ptr copy bench 11.6 ms against 8.55; its share of the engine-play gap is not measured). Defined here (this object is linked before
// libstdc++.a, so atomicity.o is never pulled in), they take LOCK XADD on the 486-or-later way and this file's lock on the
// 386 way. All count changes go through these two, so every count uses the same way.
namespace __gnu_cxx {
int __exchange_and_add(volatile int* p, int v) noexcept { return fetch_add<int>(p, v); }
void __atomic_add(volatile int* p, int v) noexcept { fetch_add<int>(p, v); }
}

#define W386_BASIC(T, N)                                                                                                   \
extern "C" T w386_ld##N(const volatile void* p, int) __asm__("___atomic_load_" #N);                                      \
extern "C" T w386_ld##N(const volatile void* p, int) { return load<T>(p); }                                              \
extern "C" void w386_st##N(volatile void* p, T v, int o) __asm__("___atomic_store_" #N);                                 \
extern "C" void w386_st##N(volatile void* p, T v, int o) { store<T>(p, v, o); }                                          \
extern "C" T w386_xc##N(volatile void* p, T v, int) __asm__("___atomic_exchange_" #N);                                   \
extern "C" T w386_xc##N(volatile void* p, T v, int) { return exchange<T>(p, v); }                                        \
extern "C" bool w386_ce##N(volatile void* p, void* e, T d, bool, int, int) __asm__("___atomic_compare_exchange_" #N);    \
extern "C" bool w386_ce##N(volatile void* p, void* e, T d, bool, int, int) {                                             \
    T expected = *static_cast<T*>(e); T o = cas<T>(p, expected, d);                                                       \
    if (o == expected) return true; *static_cast<T*>(e) = o; return false; }                                              \
extern "C" T w386_sv##N(volatile void* p, T e, T d) __asm__("___sync_val_compare_and_swap_" #N);                          \
extern "C" T w386_sv##N(volatile void* p, T e, T d) { return cas<T>(p, e, d); }                                          \
extern "C" bool w386_sb##N(volatile void* p, T e, T d) __asm__("___sync_bool_compare_and_swap_" #N);                      \
extern "C" bool w386_sb##N(volatile void* p, T e, T d) { return cas<T>(p, e, d) == e; }                                  \
extern "C" T w386_ts##N(volatile void* p, T v) __asm__("___sync_lock_test_and_set_" #N);                                  \
extern "C" T w386_ts##N(volatile void* p, T v) { return exchange<T>(p, v); }

#define W386_OP(T, N, name, fn, FETCH)                                                                                   \
extern "C" T w386_af_##name##N(volatile void* p, T v, int) __asm__("___atomic_fetch_" #name "_" #N);                    \
extern "C" T w386_af_##name##N(volatile void* p, T v, int) { return FETCH; }                                             \
extern "C" T w386_aa_##name##N(volatile void* p, T v, int) __asm__("___atomic_" #name "_fetch_" #N);                    \
extern "C" T w386_aa_##name##N(volatile void* p, T v, int) { return Ops<T>::fn(FETCH, v); }                              \
extern "C" T w386_sf_##name##N(volatile void* p, T v) __asm__("___sync_fetch_and_" #name "_" #N);                       \
extern "C" T w386_sf_##name##N(volatile void* p, T v) { return FETCH; }                                                  \
extern "C" T w386_sa_##name##N(volatile void* p, T v) __asm__("___sync_" #name "_and_fetch_" #N);                       \
extern "C" T w386_sa_##name##N(volatile void* p, T v) { return Ops<T>::fn(FETCH, v); }

#define W386_ALL(T, N) W386_BASIC(T, N)                                                                                    \
    W386_OP(T, N, add, add, fetch_add<T>(p, v))                                                                          \
    W386_OP(T, N, sub, sub, fetch_add<T>(p, static_cast<T>(0 - v)))                                                      \
    W386_OP(T, N, and, band, fetch_op<T>(p, v, Ops<T>::band))                                                            \
    W386_OP(T, N, or, bor, fetch_op<T>(p, v, Ops<T>::bor))                                                               \
    W386_OP(T, N, xor, bxor, fetch_op<T>(p, v, Ops<T>::bxor))                                                            \
    W386_OP(T, N, nand, bnand, fetch_op<T>(p, v, Ops<T>::bnand))

W386_ALL(uint8_t, 1)
W386_ALL(uint16_t, 2)
W386_ALL(uint32_t, 4)

// std::atomic_flag and the lock-free query, called instead of inlined under -fno-inline-atomics.
extern "C" bool w386_tas(volatile void* p, int) __asm__("___atomic_test_and_set");
extern "C" bool w386_tas(volatile void* p, int) { return exchange<uint8_t>(p, 1) != 0; }
extern "C" void w386_clear(volatile void* p, int o) __asm__("___atomic_clear");
extern "C" void w386_clear(volatile void* p, int o) { store<uint8_t>(p, 0, o); }
extern "C" bool w386_ilf(unsigned size, const volatile void*) __asm__("___atomic_is_lock_free");
extern "C" bool w386_ilf(unsigned size, const volatile void*) { return size <= 4 && lock_free(); }
