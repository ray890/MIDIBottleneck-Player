// the Windows 9x player's 64-bit atomic functions (platform/win9x/w98_atomic64.cpp), both ways, on a modern PC:
// the CMPXCHG8B way (Pentium and later) and the one-lock way (386 and 486). Each is checked against plain arithmetic, then from
// four threads at once. Built as the 9x player is (-march=i486), so GCC calls these functions instead of inlining them.
//   g++ -std=c++17 -O2 -march=i486 -static w98_atomic64_tests.cpp      Exit 0 pass, 1 a check failed.
//   -DW98_ATOMIC64_PLANT=1: the lock is left out, so the four-thread checks of the lock way must fail (proves the test sees it).
#include <windows.h>
#ifdef W98_ATOMIC64_PLANT
#undef InterlockedExchange   // after windows.h, which defines the name itself
#define InterlockedExchange(p, v) (*(p) = (v), 0L)
#endif
#include "../platform/win9x/w98_atomic64.cpp"
#include <atomic>
#include <cstdio>

static int g_failed = 0;
static void check(bool ok, const char* way, const char* what) { std::printf("%s [%s] %s\n", ok ? "ok  " : "FAIL", way, what); if (!ok) ++g_failed; }

struct Pair { uint32_t before; std::atomic<uint64_t> v; uint32_t after; };
static Pair g_pair;
static std::atomic<uint64_t> g_sum, g_cas, g_torn;
static volatile LONG g_go = 0, g_tornSeen = 0;
static const int kThreads = 4, kLoops = 300000;

static DWORD WINAPI worker(LPVOID arg)
{
    const uint64_t half = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(arg)) + 1;
    while (!g_go) Sleep(0);
    for (int i = 0; i < kLoops; ++i) {
        g_sum.fetch_add(0x80000001ull);                                   // carries into the upper half
        uint64_t e = g_cas.load(); while (!g_cas.compare_exchange_strong(e, e + 0xFFFFFFFFull)) {}
        g_torn.store(half * 0x0000000100000001ull);                       // both halves always equal
        const uint64_t t = g_torn.load(); if (static_cast<uint32_t>(t) != static_cast<uint32_t>(t >> 32)) InterlockedIncrement(&g_tornSeen);
    }
    return 0;
}

static void run(int state, const char* way)
{
    cx8_state = state;
    std::atomic<uint64_t>& v = g_pair.v; g_pair.before = g_pair.after = 0xA5A5A5A5u;
    v.store(0x1122334455667788ull); check(v.load() == 0x1122334455667788ull, way, "store and load");
    check(v.exchange(0xFFFFFFFFull) == 0x1122334455667788ull && v.load() == 0xFFFFFFFFull, way, "exchange");
    check(v.fetch_add(1) == 0xFFFFFFFFull && v.load() == 0x100000000ull, way, "add with a carry");
    check(v.fetch_sub(1) == 0x100000000ull && v.load() == 0xFFFFFFFFull, way, "subtract with a borrow");
    check(--v == 0xFFFFFFFEull && ++v == 0xFFFFFFFFull, way, "new value returned");
    v = 0xF0F0F0F00F0F0F0Full; v &= 0xFF00FF00FF00FF00ull; v |= 1; v ^= 0x8000000000000001ull;
    check(v.load() == ((0xF0F0F0F00F0F0F0Full & 0xFF00FF00FF00FF00ull) ^ 0x8000000000000000ull), way, "and, or, exclusive or");
    uint64_t e = 5; const uint64_t now = v.load();
    check(!v.compare_exchange_strong(e, 9) && e == now && v.load() == now, way, "compare-exchange refused, value handed back");
    check(v.compare_exchange_strong(e, 9) && v.load() == 9, way, "compare-exchange done");
    check(g_pair.before == 0xA5A5A5A5u && g_pair.after == 0xA5A5A5A5u, way, "the neighbours are untouched");
    g_sum = 0; g_cas = 0; g_torn = 0; g_tornSeen = 0; g_go = 0;
    HANDLE h[kThreads];
    for (int i = 0; i < kThreads; ++i) h[i] = CreateThread(nullptr, 0, worker, reinterpret_cast<LPVOID>(static_cast<uintptr_t>(i)), 0, nullptr);
    g_go = 1;
    if (WaitForMultipleObjects(kThreads, h, TRUE, 60000) != WAIT_OBJECT_0) { std::puts("ERROR: the threads did not end"); ExitProcess(2); }
    for (HANDLE t : h) CloseHandle(t);
    const uint64_t n = static_cast<uint64_t>(kThreads) * kLoops;
    check(g_sum.load() == n * 0x80000001ull, way, "four threads adding: no addition lost");
    check(g_cas.load() == n * 0xFFFFFFFFull, way, "four threads with compare-exchange: none lost");
    check(g_tornSeen == 0, way, "no half-written value seen");
}

int main()
{
    run(1, "CMPXCHG8B"); run(2, "one lock");
    std::printf("%s (%d failed)\n", g_failed ? "FAIL" : "PASS", g_failed);
    return g_failed ? 1 : 0;
}
