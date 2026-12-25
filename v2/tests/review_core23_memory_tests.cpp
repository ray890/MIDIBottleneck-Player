// memory runs out at every single allocation in turn while the song's long messages and the channel index
// grow: everything taken so far must be given back. (The block was taken before its list grew, and lost when the list
// could not.) No arguments.
#include "midibn/channel_index.h"
#include "midibn/event_store.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

static long g_live = 0, g_left = -1;   // blocks held; allocations still allowed (-1: no limit)
static void* take(size_t n)
{
    if (g_left == 0) return nullptr;
    if (g_left > 0) --g_left;
    void* p = std::malloc(n ? n : 1);
    if (p) ++g_live;
    return p;
}
void* operator new(size_t n) { void* p = take(n); if (!p) throw std::bad_alloc(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return take(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return take(n); }
void operator delete(void* p) noexcept { if (p) { --g_live; std::free(p); } }
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

template <typename Body>
static int run(const char* name, Body body)
{
    int lost = 0, failures = 0;
    for (long allowed = 0; allowed < 100000; ++allowed) {
        const long before = g_live;
        bool ended = false;
        g_left = allowed;
        try { body(); ended = true; } catch (const std::bad_alloc&) { ++failures; }
        g_left = -1;
        if (g_live != before) ++lost;
        if (ended) break;
    }
    const bool ok = lost == 0 && failures > 5;
    std::printf("%s %s: memory ran out in %d places, blocks lost in %d of them\n", ok ? "ok" : "FAIL", name, failures, lost);
    return ok ? 0 : 1;
}

int main()
{
    using namespace midibn;
    static uint8_t data[100000];
    int bad = run("long messages, in pieces", [] { PayloadSegments p; for (int i = 0; i < 200; ++i) p.append(data, sizeof data); });
    bad += run("long messages, byte by byte", [] { PayloadSegments p; for (int i = 0; i < 9000000; ++i) p.append(static_cast<uint8_t>(i)); });
    bad += run("channel index", [] { IndexSeries s; for (int i = 0; i < 60000; ++i) s.append(IndexEntry()); });
    std::printf("%s: %d failures\n", bad ? "FAILED" : "PASSED", bad);
    return bad ? 1 : 0;
}
