// Faults found by reading the shared engine again (12-22/23). No arguments; exit 0 = every check passed.
// The event buffer's "Drop newest notes" rule: it promises the end of every note it has accepted a place.
#include "midibn/synth_event_buffer.h"

#include <cstdint>
#include <cstdio>
#include <vector>

using namespace midibn::output;

namespace {

int g_checks = 0, g_failures = 0;

void check(bool ok, const char* what, long long got, long long wanted)
{
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("FAIL %s: got %lld, wanted %lld\n", what, got, wanted);
}

bool put(SynthEventBuffer& b, uint8_t s, uint8_t d1, uint8_t d2, bool batch)
{
    const uint8_t m[3] = { s, d1, d2 };
    if (!batch) return accepted(b.push(0, m, 3));
    const SynthEventBuffer::BatchMessage one = { m, 3 };
    return b.push_batch_stamped([] { return 0u; }, &one, 1) == 1;
}

void empty_it(SynthEventBuffer& b) { b.drain([](const BufferedEvent&) {}); }

// A pianist's pedal sends many "down" values (64 to 127) and one "up". `pedal_values` of them are played and taken by the synth;
// then the buffer, empty again, is filled with ordinary messages. It must hold what a fresh one holds.
long long holds_after_pedal(int pedal_values, bool batch)
{
    SynthEventBuffer b(4096);
    b.set_when_full(WhenFull::KeepNoteOffs);
    for (int i = 0; i < pedal_values; ++i) {
        put(b, static_cast<uint8_t>(0xB0 | (i & 15)), 64, static_cast<uint8_t>(64 + i % 64), batch);
        if (i % 64 == 63) empty_it(b);
    }
    for (int ch = 0; ch < 16; ++ch) put(b, static_cast<uint8_t>(0xB0 | ch), 64, 0, batch);
    empty_it(b);
    long long n = 0;
    while (n < 10000 && put(b, 0xB0, 1, static_cast<uint8_t>(n & 127), batch)) ++n;
    return n;
}

// The buffer is well filled; the user sets a smaller size while it plays. Every note accepted before must still get its end.
long long ends_lost_after_smaller(uint32_t from, uint32_t to, bool capacity, bool batch)
{
    SynthEventBuffer b(from);
    b.set_when_full(WhenFull::KeepNoteOffs);
    std::vector<int> sounding;
    for (int k = 0; k < 16 * 128; ++k)
        if (put(b, static_cast<uint8_t>(0x90 | (k >> 7)), static_cast<uint8_t>(k & 127), 100, batch)) sounding.push_back(k);
    if (capacity) b.set_capacity(to);
    b.set_size(to);
    long long lost = 0;
    for (int k : sounding)
        if (!put(b, static_cast<uint8_t>(0x80 | (k >> 7)), static_cast<uint8_t>(k & 127), 0, batch)) ++lost;
    // what was accepted comes out complete and in order: every note's start, then every note's end
    long long at = 0, wrong = 0;
    const long long starts = static_cast<long long>(sounding.size());
    b.drain([&](const BufferedEvent& ev) {
        const int k = ((ev.bytes[0] & 15) << 7) | ev.bytes[1];
        if (at < starts && (ev.bytes[0] >> 4 != 9 || k != sounding[static_cast<size_t>(at)])) ++wrong;
        if (at >= starts && ev.bytes[0] >> 4 != 8) ++wrong;
        ++at;
    });
    check(wrong == 0, "order after a smaller size", wrong, 0);
    check(starts > 500, "the case is a real one (notes accepted)", starts, 501);
    return lost;
}

} // namespace

int main()
{
    for (int batch = 0; batch < 2; ++batch) {
        const long long fresh = holds_after_pedal(0, batch != 0);
        check(fresh == 4096, batch ? "fresh buffer, groups" : "fresh buffer", fresh, 4096);
        const long long after = holds_after_pedal(8000, batch != 0);
        check(after == fresh, batch ? "after 8,000 pedal values, groups" : "after 8,000 pedal values", after, fresh);
        for (int capacity = 0; capacity < 2; ++capacity) {
            const long long same = ends_lost_after_smaller(4095, 4095, capacity != 0, batch != 0);
            check(same == 0, "ends lost, size unchanged", same, 0);
            const long long lost = ends_lost_after_smaller(4095, 255, capacity != 0, batch != 0);
            check(lost == 0, capacity ? "ends lost after a smaller size (as the window sets it)" : "ends lost after a smaller size", lost, 0);
        }
    }
    std::printf("review core 2: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
