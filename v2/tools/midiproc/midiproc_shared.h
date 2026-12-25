// an offline experiment. Shared by the sending program (midiproc-send, stands for the player) and the
// receiving program (midiproc-helper, stands for a process that holds a MIDI driver). NO MIDI device or driver is opened anywhere:
// the "driver" is MadeUpOutput below, which counts, checks the order, and on order crashes or hangs.
// Fixed-width fields only, so a 32-bit helper and a 64-bit sender see the same bytes.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <atomic>
#pragma warning(disable : 4324)   // padding is wanted: each side writes its own cache line

namespace midiproc {

const uint32_t kMagic = 0x4350444Du;
const uint32_t kRingEntries = 65536;

enum Fault { kNone = 0, kCrash = 1, kHang = 2, kSkip = 3 /* self-test: one message is not counted, so the check must fail */ };

// Times in a histogram with 32 steps per doubling (about 3 % wide), so no list of samples has to be kept.
struct Histogram {
    static const int kSub = 32, kBuckets = 64 * kSub;
    uint32_t bucket[kBuckets];
    uint64_t largest;
    void add(uint64_t v)
    {
        if (v > largest) largest = v;
        int i;
        if (v < kSub) i = static_cast<int>(v);
        else {
            int top = 0;
            for (uint64_t t = v; t >>= 1;) ++top;
            i = (top - 4) * kSub + static_cast<int>((v >> (top - 5)) - kSub);
        }
        ++bucket[i];
    }
    uint64_t at(double share) const
    {
        uint64_t total = 0;
        for (int i = 0; i < kBuckets; ++i) total += bucket[i];
        if (total == 0) return 0;
        uint64_t want = static_cast<uint64_t>(share * static_cast<double>(total - 1)) + 1, seen = 0;
        for (int i = 0; i < kBuckets; ++i) {
            seen += bucket[i];
            if (seen >= want) {
                if (i < kSub) return i;
                const int top = i / kSub + 4;
                return static_cast<uint64_t>(kSub + i % kSub) << (top - 5);
            }
        }
        return largest;
    }
};

struct Entry {          // 16 bytes
    uint64_t stamp;     // processor time stamp just before the message was sent (0: this run takes no times)
    uint32_t message;   // the message's number, so the receiver can check the order
    uint32_t lateTicks; // how late it was already when it was sent, in 64ths of the time stamp counter
};

struct Settings {
    uint64_t ticksPerSecond;
    uint32_t workNanoseconds; // time the made-up driver needs for one message
    uint32_t fault;
    uint32_t faultAt;         // at this message (counted from 0)
    uint32_t timing;          // 1: measure times; 0: only count (speed runs)
    uint32_t spinOnly;        // 1: the helper never sleeps while it waits
    uint32_t lifeSeconds;     // the helper ends itself after this long, whatever happens
};

struct Results {
    uint32_t count, orderErrors;
    uint64_t faultStamp;
    Histogram transit; // from just before the send to the start of the driver's work
    Histogram lag;     // from the moment the song wanted the message to the start of the driver's work
};

struct Shared {
    uint32_t magic, bits;
    Settings settings;
    alignas(64) std::atomic<uint32_t> head;     // written by the sender
    alignas(64) std::atomic<uint32_t> tail;     // written by the helper AFTER the driver has returned: messages finished
    alignas(64) std::atomic<uint32_t> sleeping; // the helper waits on the event
    std::atomic<uint32_t> ready, stop;
    alignas(64) Results results;
    alignas(64) Entry ring[kRingEntries];
};

struct MadeUpOutput {
    const Settings* set;
    Results* out;
    uint64_t workTicks;
    void init(const Settings* s, Results* r)
    {
        set = s; out = r;
        workTicks = s->ticksPerSecond * s->workNanoseconds / 1000000000ull;
    }
};

// Called through a pointer, as a driver's entry point is.
__declspec(noinline) inline void __stdcall made_up_send(MadeUpOutput* o, uint32_t message, uint64_t stamp, uint32_t lateTicks)
{
    Results& r = *o->out;
    const Settings& s = *o->set;
    if (s.fault != kNone && message == s.faultAt) {
        r.faultStamp = __rdtsc();
        if (s.fault == kCrash) *reinterpret_cast<volatile int*>(static_cast<uintptr_t>(16)) = 1;
        if (s.fault == kHang) for (;;) Sleep(1000);
        if (s.fault == kSkip) return;
    }
    uint64_t now = 0;
    if (stamp != 0) {
        now = __rdtsc();
        const uint64_t transit = now > stamp ? now - stamp : 0;
        r.transit.add(transit);
        r.lag.add(transit + static_cast<uint64_t>(lateTicks) * 64);
    }
    if (message != r.count) ++r.orderErrors;
    r.count = message + 1;
    if (o->workTicks != 0) {
        const uint64_t until = (now ? now : __rdtsc()) + o->workTicks;
        while (__rdtsc() < until) _mm_pause();
    }
}
typedef void(__stdcall* SendEntry)(MadeUpOutput*, uint32_t, uint64_t, uint32_t);

} // namespace midiproc
