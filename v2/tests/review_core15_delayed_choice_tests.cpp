// (12-23): the Delayed Note Off gate chooses the notes to leave out above its interval limit. The quicker choice
// must give the same notes in the same order as going over all of them for each one left out.
// Usage: review_core15_delayed_choice_tests <expected checksum> [passes to time]    Exit 0 = passed, 1 = failed, 2 = could not run.
#include "midibn/models/delayed_note_off_gate.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace midibn;
using models::EventView;

namespace {

uint64_t g_random = 20261223;
uint32_t pick(uint32_t below)   // the same numbers on every compiler
{
    g_random = g_random * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<uint32_t>(g_random >> 33) % below;
}
struct Digest {
    uint64_t value = 1469598103934665603ull;
    void add(int64_t v) { value = (value ^ static_cast<uint64_t>(v)) * 1099511628211ull; }
};

EventView note(int64_t at, int32_t index, int32_t track, uint32_t status, uint32_t pitch, uint32_t velocity)
{
    EventView e;
    e.tick = at;
    e.micros = at;
    e.track = track;
    e.valid = true;
    e.kind = (status & 0xF0) == 0x90 ? EventKind::NoteOn : (status & 0xF0) == 0x80 ? EventKind::NoteOff : EventKind::ControlChange;
    e.source_index = index;
    e.source_status = static_cast<uint8_t>(status);
    e.source_channel = static_cast<int32_t>(status & 15);
    e.data_length = 3;
    e.bytes[0] = static_cast<uint8_t>(status);
    e.bytes[1] = static_cast<uint8_t>(pitch);
    e.bytes[2] = static_cast<uint8_t>(velocity);
    return e;
}

int64_t g_left_out = 0, g_largest = 0;

void emit_until(models::DelayedNoteOffGate& gate, int64_t until, std::vector<EventView>& out, Digest& digest)
{
    while (gate.has_pending_transitions() && gate.next_boundary_microseconds() <= until) {
        const int64_t boundary = gate.next_boundary_microseconds();
        const int32_t count = gate.emit_boundary(boundary, out);
        digest.add(boundary);
        for (int32_t i = 0; i < count; ++i) {
            const EventView& e = out[static_cast<size_t>(i)];
            digest.add(e.event_index()); digest.add(e.data_byte(0)); digest.add(e.data_byte(1)); digest.add(e.data_byte(2));
        }
        const int64_t filtered = gate.take_filtered_event_count();
        digest.add(filtered);
        g_left_out += filtered;
    }
}

void random_song(Digest& digest)
{
    const int32_t limit = static_cast<int32_t>(1 + pick(pick(2) ? 8 : 100));
    const int64_t active = 1 + pick(pick(2) ? 50 : 5000);
    models::DelayedNoteOffGate gate(active, true, limit);
    std::vector<EventView> out;
    const uint32_t velocities = 1 + pick(6), tracks = 1 + pick(5), channels = 1 + pick(16);
    int64_t now = 0;
    int32_t index = 0;
    for (int chord = 0; chord < 30; ++chord) {
        const uint32_t low = pick(40), high = 90 + pick(38);
        const uint32_t skip = pick(4);
        for (uint32_t p = low; p <= high; ++p) {
            if (skip != 0 && pick(12) < skip) continue;
            const uint32_t track = pick(tracks), channel = pick(channels);
            gate.admit(note(now, index++, static_cast<int32_t>(track), 0x90 | channel, p, 40 + 10 * pick(velocities)));
            if (pick(5) == 0) gate.admit(note(now, index++, static_cast<int32_t>(track), 0x80 | channel, p, 0));   // no length
        }
        g_largest = std::max<int64_t>(g_largest, high - low + 1);
        emit_until(gate, now, out, digest);
        now += 1 + pick(static_cast<uint32_t>(active) * 2);
        if (pick(3) != 0) {
            for (uint32_t p = low; p <= high; ++p) gate.admit(note(now, index++, 0, 0x80 | pick(channels), p, 0));
            emit_until(gate, now, out, digest);
            now += pick(static_cast<uint32_t>(active) * 3);
        }
        emit_until(gate, now, out, digest);
    }
    gate.complete_source(now);
    emit_until(gate, INT64_MAX - 1, out, digest);
}

void time_chords(int passes)   // one thread; the figure of a busy PC is only a rough one
{
    models::DelayedNoteOffGate gate(100, true, 1);
    std::vector<EventView> out;
    int64_t now = 0, spent = 0;
    int32_t index = 0;
    for (int pass = 0; pass < passes; ++pass) {
        for (uint32_t p = 0; p < 128; ++p) gate.admit(note(now, index++, static_cast<int32_t>(p % 4), 0x90 | (p % 16), p, 100));
        const auto from = std::chrono::steady_clock::now();
        gate.emit_boundary(now, out);
        spent += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count();
        for (uint32_t p = 0; p < 128; ++p) gate.admit(note(now + 200, index++, static_cast<int32_t>(p % 4), 0x80 | (p % 16), p, 0));
        Digest unused;
        emit_until(gate, now + 1000000, out, unused);
        now += 2000000;
    }
    std::printf("128 notes at once, 127 left out: %.1f microseconds a time (%d times)\n", static_cast<double>(spent) / 1000.0 / passes, passes);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR usage: review_core15_delayed_choice_tests <expected checksum> [passes to time]\n"); return 2; }
    Digest digest;
    for (int i = 0; i < 1500; ++i) random_song(digest);
    const int64_t leftOut = g_left_out;
    if (argc > 2) time_chords(std::atoi(argv[2]));
    std::printf("1500 random songs, %lld events left out, up to %lld keys at once, checksum %llu\n", static_cast<long long>(leftOut),
        static_cast<long long>(g_largest), static_cast<unsigned long long>(digest.value));
    const bool ok = digest.value == std::strtoull(argv[1], nullptr, 10) && leftOut > 100000;
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
