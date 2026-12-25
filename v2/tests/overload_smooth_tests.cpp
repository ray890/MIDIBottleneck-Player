// unit tests for midibn/overload_smooth.h (header-only; no platform code). Build and run (WSL or any g++/clang):
//   g++ -std=c++17 -O2 -I v2/core/include v2/tests/overload_smooth_tests.cpp -o /tmp/os-tests && /tmp/os-tests
#include "midibn/overload_smooth.h"
#include <chrono>
#include <cstdio>
#include <vector>

using namespace midibn::smooth;
static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// The scheduling loop of SonivoxSynth::apply_due_events in miniature: messages with places `place` (us) arrive at `arrive` (us);
// each block of `blk` us hands over the arrived ones whose (lagged) place is before the block's middle. Returns the block start each
// message sounded at.
static std::vector<int64_t> schedule(const std::vector<int64_t>& place, const std::vector<int64_t>& arrive, int pct, int max_ms, int64_t blk,
                                     SmoothLag* out = nullptr)
{
    SmoothLag sl;
    sl.configure(pct, max_ms);
    std::vector<int64_t> sounded(place.size(), -1);
    size_t next = 0;
    for (int64_t t = 0; next < place.size() && t < 100000000; t += blk) {
        sl.block(blk);
        while (next < place.size() && arrive[next] <= t) {
            if (place[next] + sl.lag_us >= t + blk / 2) break;
            if (sl.on()) (void)sl.shifted(place[next], t, blk / 2);
            sounded[next++] = t;
        }
    }
    if (out) *out = sl;
    return sounded;
}

int main()
{
    const int64_t blk = 5805;
    {   // off: lag stays 0, nothing changes
        SmoothLag sl;
        sl.configure(0, 1000);
        CHECK(!sl.on());
        CHECK(sl.shifted(1000, 500000, 2900) == 1000);
        CHECK(sl.lag_us == 0);
    }
    {   // a 200 ms stall: 20 notes 10 ms apart all arrive at once, 200 ms late
        std::vector<int64_t> place, arrive;
        for (int i = 0; i < 20; ++i) { place.push_back(100000 + i * 10000); arrive.push_back(300000 + 190000); }
        const std::vector<int64_t> off = schedule(place, arrive, 0, 1000, blk);
        SmoothLag sl;
        const std::vector<int64_t> on = schedule(place, arrive, 10, 1000, blk, &sl);
        int stacked_off = 0, stacked_on = 0;
        for (size_t i = 1; i < place.size(); ++i) { stacked_off += off[i] == off[i - 1]; stacked_on += on[i] == on[i - 1]; }
        CHECK(stacked_off == 19);   // today: every late note goes in the same block
        CHECK(stacked_on == 0);     // catch-up: none stacked
        for (size_t i = 1; i < place.size(); ++i) {   // spacing kept within one block, shrinking by at most 10 %
            const int64_t d = on[i] - on[i - 1];
            CHECK(d >= 10000 * 9 / 10 - blk && d <= 10000 + blk);
        }
        CHECK(sl.raised >= 1 && sl.lag_peak_us >= 380000 && sl.lag_peak_us <= 400000);
    }
    {   // the lag never exceeds max_ms: beyond it, notes stack as before
        std::vector<int64_t> place, arrive;
        for (int i = 0; i < 5; ++i) { place.push_back(i * 10000); arrive.push_back(500000); }
        SmoothLag sl;
        (void)schedule(place, arrive, 10, 100, blk, &sl);
        CHECK(sl.lag_peak_us == 100000);
    }
    {   // the lag shrinks to 0 at pct % of the sound made
        SmoothLag sl;
        sl.configure(10, 1000);
        (void)sl.shifted(0, 100000, 2900);
        CHECK(sl.lag_us == 100000);
        for (int i = 0; i < 1000; ++i) sl.block(1000);   // 1 s of sound: 100 ms less
        CHECK(sl.lag_us == 0);
    }
    {   // GapModel: on time, no gaps; one late callback = one gap of its lateness
        GapModel g;
        int64_t t = 0;
        for (int i = 0; i < 10; ++i) { g.callback(t + 1000, 50000, 1000); t += 50000; }
        CHECK(g.gaps == 0);
        g.callback(t + 80000, 50000, 1000);   // the queued sound ran out at t + 1,000; this one ended 79 ms after that
        CHECK(g.gaps == 1);
        CHECK(g.gap_us == 79000);
        g.resync(0, 0);
        CHECK(g.end_us == 0);
    }
    {   // batch_stats: 3 blocks; the 2nd holds 3 notes meant 10 ms apart (2 belong to later blocks)
        const int64_t s[] = {0, 5805, 5805, 5805, 11610};
        const int64_t p[] = {0, 0, 10000, 20000, 11610};
        const BatchStats b = batch_stats(s, p, 5, 5805);
        CHECK(b.blocks == 3);
        CHECK(b.max_notes == 3);
        CHECK(b.mixed_blocks == 1);
        CHECK(b.mixed_notes == 2);
        CHECK(b.widest_us == 20000);
    }
    {   // cost: SmoothLag per message (the work the option adds per handed message)
        SmoothLag sl;
        sl.configure(10, 1000);
        volatile int64_t sink = 0;
        const auto a = std::chrono::steady_clock::now();
        const int N = 20000000;
        for (int i = 0; i < N; ++i) { if ((i & 63) == 0) sl.block(5805); sink = sink + sl.shifted(i * 100, i * 101, 2900); }
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / N;
        std::printf("cost: %.2f ns per message on this PC (catch-up on)\n", ns);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
