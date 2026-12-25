// Windows 98 fork only (player and console tests): 64-bit atomic operations that also run on a 486 (trial 12).
//
// Trial 11 on Windows 95 (an emulated 486 DX4-100): every crash (starting Sonivox, opening the channel monitor, tests 2-4) was
// "invalid instruction" on bytes F0 0F C7 = LOCK CMPXCHG8B, the instruction GCC uses for 64-bit std::atomic when built for the
// Pentium (-march=i586). The 486 has no CMPXCHG8B. The fork is now compiled for the 486 (-march=i486, still tuned for the
// Pentium); GCC then calls the functions below for every 64-bit atomic operation instead of inlining CMPXCHG8B.
// On a processor with CMPXCHG8B (every Pentium: the Windows 98 machines) they use that instruction as before; on a 486 they
// use one process-wide lock (a 32-bit XCHG spin lock, 486-safe) around plain reads and writes. The choice is made once.
// The memory-order argument is ignored: both ways are full barriers on x86.
#include <windows.h>
#include <stdint.h>

namespace {

bool detect_cx8()
{
    uint32_t a, b;
    __asm__ __volatile__("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %0\n\tpushl %0\n\tpopfl\n\tpushfl\n\tpopl %0\n\t"
                         "pushl %1\n\tpopfl" : "=&r"(a), "=&r"(b) : : "cc");
    if (((a ^ b) & 0x200000) == 0) return false;   // no CPUID instruction: an older 486
    uint32_t eax = 1, ebx, ecx = 0, edx;
    __asm__ __volatile__("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return (edx & 0x100) != 0;                     // CPUID 1, EDX bit 8: CMPXCHG8B
}

int cx8_state = 0;   // 0 unknown, 1 yes, 2 no (a race on first use only repeats the same detection)
inline bool have_cx8()
{
    int s = cx8_state;
    if (s == 0) { s = detect_cx8() ? 1 : 2; cx8_state = s; }
    return s == 1;
}

inline uint64_t cas8(volatile void* p, uint64_t expected, uint64_t desired)
{
    uint64_t prev;
    __asm__ __volatile__("lock; cmpxchg8b %1"
                         : "=A"(prev), "+m"(*static_cast<volatile uint64_t*>(p))
                         : "b"(static_cast<uint32_t>(desired)), "c"(static_cast<uint32_t>(desired >> 32)), "0"(expected)
                         : "memory", "cc");
    return prev;
}

volatile LONG spin = 0;
struct Hold {
    Hold() { for (int n = 0; InterlockedExchange(&spin, 1) != 0; ++n) Sleep(n < 4 ? 0 : 1); }
    ~Hold() { InterlockedExchange(&spin, 0); }
};
inline uint64_t& at(volatile void* p) { return *const_cast<uint64_t*>(static_cast<volatile uint64_t*>(p)); }

template <class Op> uint64_t rmw(volatile void* p, Op op, bool returnNew)
{
    if (have_cx8()) {
        uint64_t old = cas8(p, 0, 0);
        for (;;) {
            uint64_t seen = cas8(p, old, op(old));
            if (seen == old) return returnNew ? op(old) : old;
            old = seen;
        }
    }
    Hold h;
    uint64_t old = at(p);
    at(p) = op(old);
    return returnNew ? at(p) : old;
}

} // namespace

#define W98_ATOMIC(ret, name, args) extern "C" ret name args __asm__("___atomic_" #name); extern "C" ret name args

W98_ATOMIC(uint64_t, load_8, (const volatile void* p, int))
{
    if (have_cx8()) return cas8(const_cast<volatile void*>(p), 0, 0);
    Hold h;
    return at(const_cast<volatile void*>(p));
}
W98_ATOMIC(void, store_8, (volatile void* p, uint64_t v, int))
{
    rmw(p, [v](uint64_t) { return v; }, false);
}
W98_ATOMIC(uint64_t, exchange_8, (volatile void* p, uint64_t v, int))
{
    return rmw(p, [v](uint64_t) { return v; }, false);
}
W98_ATOMIC(bool, compare_exchange_8, (volatile void* p, void* expected, uint64_t desired, bool, int, int))
{
    uint64_t& e = *static_cast<uint64_t*>(expected);
    if (have_cx8()) {
        uint64_t seen = cas8(p, e, desired);
        if (seen == e) return true;
        e = seen;
        return false;
    }
    Hold h;
    if (at(p) == e) { at(p) = desired; return true; }
    e = at(p);
    return false;
}
#define W98_RMW(name, expr, returnNew) \
    W98_ATOMIC(uint64_t, name, (volatile void* p, uint64_t v, int)) { return rmw(p, [v](uint64_t o) { return expr; }, returnNew); }
W98_RMW(fetch_add_8, o + v, false)
W98_RMW(fetch_sub_8, o - v, false)
W98_RMW(fetch_and_8, o & v, false)
W98_RMW(fetch_or_8, o | v, false)
W98_RMW(fetch_xor_8, o ^ v, false)
W98_RMW(fetch_nand_8, ~(o & v), false)
W98_RMW(add_fetch_8, o + v, true)
W98_RMW(sub_fetch_8, o - v, true)
W98_RMW(and_fetch_8, o & v, true)
W98_RMW(or_fetch_8, o | v, true)
W98_RMW(xor_fetch_8, o ^ v, true)
W98_RMW(nand_fetch_8, ~(o & v), true)
