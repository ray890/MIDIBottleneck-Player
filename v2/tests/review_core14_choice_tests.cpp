// (12-23): many notes at one tick and a limit that lets few through. LeastImportantPicker must leave out the
// very notes, in the very order, that MusicalNotePrioritySelector::select_least_important gives one at a time, the fairness
// cursor included; and the two gates that use it (Note start rate, Output rate limit) must send what they sent before.
// The checksum of the gates before the change: 12572167790455462006.
// Usage: review_core14_choice_tests <expected gate checksum, or 0 to print it only> <notes in the timed tick, 0: none>
// Exit 0 = passed, 1 = failed, 2 = could not run.
#include "midibn/models/priority.h"
#include "midibn/models/rate_gates.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace midibn;
using namespace midibn::models;

namespace {
int g_failures = 0;
std::mt19937 g_random(20261223);
int pick(int low, int high) { return low + static_cast<int>(g_random() % static_cast<uint32_t>(high - low + 1)); }

// One case: `count` notes, all left out one after the other. The old way is the loop of rate_gates.cpp before 12-23.
bool same_choice(int count, int tracks, int channels, int pitches, int velocities, int removed)
{
    std::vector<MusicalNotePriorityCandidate> notes(static_cast<size_t>(count)), left;
    const int trackStep = pick(0, 3) == 0 ? 5410000 : 1;   // now and then track numbers whose identities wrap round
    for (int i = 0; i < count; ++i) {
        MusicalNotePriorityCandidate& n = notes[static_cast<size_t>(i)];
        n.track = pick(0, tracks - 1) * trackStep;
        n.channel = channels == 1 ? 9 : pick(0, channels - 1);
        n.pitch = 40 + pick(0, pitches - 1);
        n.velocity = 1 + pick(0, velocities - 1);
        n.source_order = i * 2 + 1;
        n.intended_microseconds = 5000000;
        n.duration_microseconds = kInt64Max;
    }
    std::vector<int32_t> active(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) active[static_cast<size_t>(i)] = i;
    MusicalNotePrioritySelector selector;
    LeastImportantPicker picker;
    picker.begin(notes.data(), count);
    int32_t cursor = pick(0, 2) == 0 ? 0 : static_cast<int32_t>(g_random() & kInt32Max), newCursor = cursor;
    for (int32_t n = count; n > count - removed; --n) {
        left.clear();
        for (int32_t i = 0; i < n; ++i) left.push_back(notes[static_cast<size_t>(active[static_cast<size_t>(i)])]);
        const int32_t at = selector.select_least_important(left.data(), n, n, cursor);
        const int32_t old = active[static_cast<size_t>(at)];
        cursor = selector.next_fairness_cursor(left[static_cast<size_t>(at)]);
        active[static_cast<size_t>(at)] = active[static_cast<size_t>(n - 1)];
        const int32_t now = picker.next(newCursor);
        newCursor = selector.next_fairness_cursor(notes[static_cast<size_t>(now)]);
        if (old != now || cursor != newCursor) {
            std::printf("FAIL %d notes, %d tracks, %d channels, %d pitches, %d velocities: step %d takes note %d, before %d\n",
                count, tracks, channels, pitches, velocities, count - n, now, old);
            return false;
        }
    }
    return true;
}

struct Sum {
    uint64_t value = 1469598103934665603ull;
    void add(int64_t v) { value = (value ^ static_cast<uint64_t>(v)) * 1099511628211ull; }
};

EventView note(int64_t at, int32_t track, uint32_t status, uint32_t pitch, uint32_t velocity)
{
    EventView e;
    e.tick = at;
    e.micros = at;
    e.track = track;
    e.valid = true;
    e.kind = (status & 0xF0) == 0x90 ? EventKind::NoteOn : (status & 0xF0) == 0x80 ? EventKind::NoteOff : EventKind::ControlChange;
    e.source_status = static_cast<uint8_t>(status);
    e.source_channel = static_cast<int32_t>(status & 15);
    e.data_length = 3;
    e.bytes[0] = static_cast<uint8_t>(status);
    e.bytes[1] = static_cast<uint8_t>(pitch);
    e.bytes[2] = static_cast<uint8_t>(velocity);
    return e;
}

void tick(std::vector<EventView>& events, int64_t at, int count, int tracks)
{
    events.clear();
    for (int i = 0; i < count; ++i) {
        const int kind = pick(0, 19);
        const uint32_t channel = static_cast<uint32_t>(pick(0, 15));
        if (kind == 0) events.push_back(note(at, pick(0, tracks - 1), 0xB0u | channel, 7, static_cast<uint32_t>(pick(0, 127))));
        else if (kind < 6) events.push_back(note(at, pick(0, tracks - 1), 0x80u | channel, static_cast<uint32_t>(pick(40, 60)), 0));
        else events.push_back(note(at, pick(0, tracks - 1), 0x90u | channel, static_cast<uint32_t>(pick(40, 60)), static_cast<uint32_t>(pick(1, 5))));
    }
}

template <class Gate, class End> void run_gate(Gate& gate, Sum& sum, End end)
{
    std::vector<EventView> events, sent;
    int64_t at = 0;
    for (int t = 0; t < 60; ++t) {
        at += pick(1000, 200000);
        tick(events, at, pick(0, 4) == 0 ? pick(1, 80) : pick(60, 700), pick(1, 40));
        gate.begin_source_tick(at);
        for (const EventView& e : events) gate.admit(e);
        end(gate, sent, at);
        sum.add(static_cast<int64_t>(sent.size()));
        for (const EventView& e : sent) { sum.add(e.bytes[0] | (e.bytes[1] << 8) | (e.bytes[2] << 16)); sum.add(e.track); }
        sum.add(gate.take_rejected_attacks());
        sum.add(gate.take_suppressed_releases());
    }
}

uint64_t gates()
{
    Sum sum;
    const int64_t rates[] = { 1, 50, 700, 5000, 100000 };
    for (int64_t rate : rates) {
        MusicalAttackRateLimiter starts(rate);
        run_gate(starts, sum, [](MusicalAttackRateLimiter& g, std::vector<EventView>& sent, int64_t) { g.end_source_tick(sent); });
        OutputRateGate output(rate, 1000000);
        run_gate(output, sum, [](OutputRateGate& g, std::vector<EventView>& sent, int64_t at) { g.end_source_tick(sent, at); });
    }
    return sum.value;
}

void timed(int count)
{
    std::vector<EventView> events, sent;
    tick(events, 1000000, count, 40);
    MusicalAttackRateLimiter gate(50);
    gate.begin_source_tick(1000000);
    for (const EventView& e : events) gate.admit(e);
    const auto start = std::chrono::steady_clock::now();
    gate.end_source_tick(sent);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("one tick of %d messages, 50 note starts a second: %.1f ms (other programs were running)\n", count, ms);
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 3) { std::printf("ERROR usage: review_core14_choice_tests <expected checksum or 0> <notes in the timed tick>\n"); return 2; }
    const uint64_t got = gates(), wanted = std::strtoull(argv[1], nullptr, 10);
    std::printf("gate checksum %llu\n", static_cast<unsigned long long>(got));
    if (wanted != 0 && got != wanted) { ++g_failures; std::printf("FAIL the gates send something else than before (%s)\n", argv[1]); }
    int cases = 0;
    for (; cases < 3000; ++cases) {
        const int count = pick(1, cases % 10 == 0 ? 600 : 150);
        if (!same_choice(count, pick(1, 60), pick(1, 16), pick(1, 40), pick(1, 6), pick(0, 1) ? count : pick(1, count))) ++g_failures;
        if (g_failures > 5) break;
    }
    std::printf("%d random cases compared\n", cases);
    if (std::atoi(argv[2]) > 0) timed(std::atoi(argv[2]));
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
