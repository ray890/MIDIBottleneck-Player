// Note timing of the built-in synthesizer, measured offline and deterministically (DD-239).
//
// Question: with a larger "Sound buffer" does a note start later or less regularly than the MIDI that asked for it? The test
// renders the real SonivoxSynth in callback-sized chunks (256, 512, 1024 frames = Normal, Larger, Largest) against a simulated
// clock, feeds it note-on events at known arrival times between the callbacks, and finds where each note really starts in the
// audio. "Delay" = the time the note is heard (position in the audio, as a speaker queue of fixed depth plays it) minus the time
// its MIDI arrived. A perfect synth has a constant delay (zero jitter); the spread (jitter) is what the ear hears as uneven timing.
//
// Model of the audio pipeline (like OpenSL ES / AAudio with 3 buffers): buffers 0 to 2 are rendered at once at the start (the
// queue is filled), then one callback per buffer period; buffer k is heard at k * B / rate. Scenarios: steady callbacks, and
// callbacks that come up to 25 percent of a buffer late (a busy phone; deterministic pseudo-random), and a stall (one callback
// 150 ms late; only the notes after the recovery are measured).
// Modes: "old" = timed events off (a chunk takes effect at the start of the next callback), "timed" = the new behaviour.
//
// Usage: timing-test            prints the table and checks it (exit code 0 = pass)
//        timing-test --quick    fewer notes
#include "sonivox_synth.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace midibn::android;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static uint64_t g_now_us = 0;
static const double kRate = SonivoxSynth::kSampleRate;
static const int kQueue = 3;            // buffers queued ahead of the speaker
static const uint64_t kEpochUs = 1000000;

struct Lcg {
    uint32_t s;
    explicit Lcg(uint32_t seed) : s(seed) {}
    double next() { s = s * 1664525u + 1013904223u; return (s >> 8) / 16777216.0; }   // 0 <= x < 1
};

static int onset_in(const std::vector<int16_t>& audio, size_t from, size_t to, int threshold)
{
    for (size_t f = from; f < to && f * 2 + 1 < audio.size(); ++f) {
        const int a = std::abs(audio[f * 2]), b = std::abs(audio[f * 2 + 1]);
        if (a > threshold || b > threshold) return static_cast<int>(f);
    }
    return -1;
}

// Frames from the start of a block to the first audible sample of the test note (Sonivox's own attack), measured once.
static int calibrate()
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    std::string error;
    if (!synth.init(error)) { std::printf("init failed: %s\n", error.c_str()); std::exit(2); }
    const uint8_t setup[] = {0xC0, 115};
    const uint8_t note[] = {0x90, 72, 110};
    synth.push(setup, sizeof(setup));
    std::vector<int16_t> warm(256 * 2);
    synth.render(warm.data(), 256);
    synth.push(note, sizeof(note));
    std::vector<int16_t> audio(2048 * 2);
    synth.render(audio.data(), 2048);
    const int f = onset_in(audio, 0, 2048, 300);
    synth.shutdown();
    return f;
}

struct Result {
    int notes = 0, measured = 0;
    double mean_ms = 0, std_ms = 0, min_ms = 0, max_ms = 0;
    uint64_t late = 0, late_max_us = 0;
    double delay_setting_ms = 0;
};

// kW98: the callback pattern measured on Windows 98 (trial 13, 86Box and PCem, Pentium 200): the sound thread
// wakes every 62.5 ms and makes the 20 ms buffers that are due back to back (each takes kW98RenderMs): 3 per wake-up, and once in
// 16 wake-ups 2 and then 6 (average 3.125 = real time, the most 6, as in the log).
enum Scenario { kSteady = 0, kJitter = 1, kStall = 2, kW98 = 3 };
static const double kW98WakeS = 0.0625, kW98RenderMs = 1.5;
static const int kW98Pattern[16] = {3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 6};

static Result run(int frames, bool timed, Scenario scenario, int notes, int baseline, int mapping = 0, int delay_ms = 0)
{
    SonivoxSynth synth;
    synth.set_timed_events(timed);
    synth.set_burst_mapping(mapping);
    if (delay_ms > 0) synth.set_event_delay_frames(static_cast<int>(delay_ms * kRate / 1000));
    synth.set_time_source([]() { return g_now_us; });
    std::string error;
    if (!synth.init(error)) { std::printf("init failed: %s\n", error.c_str()); std::exit(2); }
    const double buffer_s = frames / kRate;

    // events: note-on arrival times (seconds from the start), spread so that arrival is not tied to the buffer grid
    Lcg rng(12345u + frames);
    struct Ev { double t; bool on; };
    std::vector<Ev> events;
    events.push_back({0.0, false});   // program change (handled as an "off" marker below)
    std::vector<double> arrivals;
    double t = 0.6;
    for (int i = 0; i < notes; ++i) {
        t += (scenario == kW98 ? 0.70 : 0.30) + 0.25 * rng.next();   // kW98: room for a later sound (up to about 0.4 s)
        arrivals.push_back(t);
        events.push_back({t, true});
        events.push_back({t + 0.060, false});
    }
    std::sort(events.begin() + 1, events.end(), [](const Ev& a, const Ev& b) { return a.t < b.t; });
    const double total_s = t + 1.0;
    const int total_buffers = static_cast<int>(total_s / buffer_s) + 1;
    const int stall_at = total_buffers / 3;   // buffer index of the stalled callback

    // callback wall times
    Lcg jrng(777u + frames);
    std::vector<double> callback_s(total_buffers);
    for (int k = 0; k < total_buffers; ++k) {
        double base = std::max(0, k - (kQueue - 1)) * buffer_s;
        if (k >= kQueue - 1 && scenario == kJitter) base += 0.25 * buffer_s * jrng.next();
        if (scenario == kStall && k == stall_at) base += 0.150;   // one callback 150 ms late; the next ones then come back to back until they catch up
        callback_s[k] = base;
    }
    if (scenario == kW98) {   // wake-ups of 62.5 ms with bursts (see kW98Pattern); the first wake-up fills the queue
        int k = 0;
        for (int w = 0; k < total_buffers; ++w) {
            const int n = w == 0 ? kQueue : kW98Pattern[(w - 1) % 16];
            for (int i = 0; i < n && k < total_buffers; ++i, ++k) callback_s[k] = w * kW98WakeS + i * kW98RenderMs / 1000.0;
        }
    }
    for (int k = 1; k < total_buffers; ++k) callback_s[k] = std::max(callback_s[k], callback_s[k - 1]);

    std::vector<int16_t> audio;
    audio.reserve(static_cast<size_t>(total_buffers) * frames * 2);
    std::vector<int16_t> buf(static_cast<size_t>(frames) * 2);
    // the program change goes in first (arrival 0 = before the first callback)
    g_now_us = kEpochUs;
    const uint8_t setup[] = {0xC0, 115};
    synth.push(setup, sizeof(setup));
    size_t next_event = 1;
    for (int k = 0; k < total_buffers; ++k) {
        const uint64_t cb_us = kEpochUs + static_cast<uint64_t>(callback_s[k] * 1e6);
        // events that arrived before this callback
        while (next_event < events.size() && kEpochUs + static_cast<uint64_t>(events[next_event].t * 1e6) <= cb_us) {
            g_now_us = kEpochUs + static_cast<uint64_t>(events[next_event].t * 1e6);
            const uint8_t on[] = {0x90, 72, 110}, off[] = {0x80, 72, 0};
            if (events[next_event].on) synth.push(on, 3); else synth.push(off, 3);
            ++next_event;
        }
        g_now_us = cb_us;
        synth.render(buf.data(), static_cast<size_t>(frames));
        audio.insert(audio.end(), buf.begin(), buf.end());
    }

    Result r;
    r.notes = notes;
    std::vector<double> delays;
    for (size_t i = 0; i < arrivals.size(); ++i) {
        const double arrive = arrivals[i];
        if (scenario == kStall) {
            const double stall_s = std::max(0, stall_at - (kQueue - 1)) * buffer_s;
            if (arrive > stall_s - 0.4 && arrive < stall_s + 0.150 + 1.0) continue;   // around the stall: not part of the table
        }
        const size_t from = static_cast<size_t>(std::max(0.0, arrive * kRate - frames));
        const size_t to = static_cast<size_t>((arrive + (scenario == kW98 ? 0.6 : 0.25)) * kRate + 3 * frames);
        const int f = onset_in(audio, from, to, 300);
        if (f < 0) continue;
        delays.push_back(((f - baseline) / kRate - arrive) * 1000.0);
    }
    r.measured = static_cast<int>(delays.size());
    if (!delays.empty()) {
        double sum = 0;
        r.min_ms = r.max_ms = delays[0];
        for (double d : delays) { sum += d; r.min_ms = std::min(r.min_ms, d); r.max_ms = std::max(r.max_ms, d); }
        r.mean_ms = sum / delays.size();
        double var = 0;
        for (double d : delays) var += (d - r.mean_ms) * (d - r.mean_ms);
        r.std_ms = std::sqrt(var / delays.size());
    }
    const SynthStats s = synth.stats();
    r.late = s.late_events; r.late_max_us = s.late_max_us;
    r.delay_setting_ms = s.event_delay_us / 1000.0;
    synth.shutdown();
    return r;
}

int main(int argc, char** argv)
{
    midibn::android::SynthSettings::same_thread_default() = true;   // deterministic: no event thread between a push and the next render
    const bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
    const int notes = quick ? 60 : 200;
    const int baseline = calibrate();
    std::printf("Note timing of the built-in synth (offline; %d notes per row; Sonivox's own attack %d frames = %.2f ms removed)\n", notes, baseline, baseline * 1000.0 / kRate);
    CHECK(baseline >= 0 && baseline < 256);
    std::printf("delay = time the note is heard minus the time its MIDI arrived, in ms (it includes the %d-buffer queue of the speaker, the same in both modes)\n\n", kQueue - 1);
    std::printf("%-8s %-8s %-8s | %8s %8s %8s %8s %8s | %6s %9s\n", "buffer", "mode", "callbacks", "mean", "jitter", "min", "max", "max-min", "late", "set delay");
    std::printf("%-8s %-8s %-8s | %8s %8s %8s %8s %8s | %6s %9s\n", "(ms)", "", "", "(ms)", "(std ms)", "(ms)", "(ms)", "(ms)", "events", "(ms)");
    const int sizes[] = {256, 512, 1024};
    const char* names[] = {"steady", "late 25%", "stall"};
    for (int frames : sizes) {
        for (int sc = 0; sc < 3; ++sc) {
            for (int timed = 0; timed < 2; ++timed) {
                const Result r = run(frames, timed != 0, static_cast<Scenario>(sc), notes, baseline);
                std::printf("%-8.1f %-8s %-8s | %8.2f %8.2f %8.2f %8.2f %8.2f | %6llu %9.1f\n", frames * 1000.0 / kRate, timed ? "timed" : "old", names[sc],
                            r.mean_ms, r.std_ms, r.min_ms, r.max_ms, r.max_ms - r.min_ms, static_cast<unsigned long long>(r.late), r.delay_setting_ms);
                if (r.late) std::printf("           (late events: worst %.1f ms)\n", r.late_max_us / 1000.0);
                const double block_ms = SonivoxSynth::kBlockFrames * 1000.0 / kRate;
                const double buffer_ms = frames * 1000.0 / kRate;
                CHECK(r.measured >= notes / 2);
                if (!timed && sc == kSteady) CHECK(r.max_ms - r.min_ms > 0.7 * buffer_ms);              // before: the spread is about one buffer
                if (timed && sc != kStall) CHECK(r.max_ms - r.min_ms <= block_ms + 1.0);                 // after: within one Sonivox block
                if (timed && sc == kStall) CHECK(r.max_ms - r.min_ms <= block_ms + 1.0);                 // and again after the stall
                if (timed && sc == kSteady) CHECK(r.late == 0);
            }
        }
    }
    // the clock-to-sound mapping with bursts of callbacks (sonivox.burst_mapping: 0 = as before, 1 = steady, 2 = only
    // the first callback of a wake-up). Timed events in every row. "late" = events applied more than one block after their place.
    std::printf("\nClock mapping with wake-ups (timed events; mapping 0 = as before, 1 = steady, 2 = first callback of a wake-up only)\n");
    std::printf("%-8s %-10s %-7s %-7s | %8s %8s %8s %8s %8s | %6s %7s\n", "buffer", "callbacks", "delay", "mapping", "mean", "jitter", "min", "max", "max-min", "late", "late");
    std::printf("%-8s %-10s %-7s %-7s | %8s %8s %8s %8s %8s | %6s %7s\n", "(ms)", "", "(ms)", "", "(ms)", "(std ms)", "(ms)", "(ms)", "(ms)", "events", "(%)");
    struct Row { int frames; Scenario sc; int delay_ms; };
    const Row rows[] = {{256, kSteady, 0}, {256, kJitter, 0}, {256, kStall, 0}, {512, kSteady, 0}, {512, kJitter, 0}, {512, kStall, 0},
                        {1024, kSteady, 0}, {1024, kJitter, 0}, {1024, kStall, 0}, {441, kW98, 0}, {441, kW98, 200}};
    const char* scn[] = {"steady", "late 25%", "stall", "98 wakes"};
    for (const Row& row : rows) {
        double old_spread = 0;
        for (int mapping = 0; mapping <= 2; ++mapping) {
            const Result r = run(row.frames, true, row.sc, notes, baseline, mapping, row.delay_ms);
            const double pct = 100.0 * static_cast<double>(r.late) / (2.0 * notes);
            std::printf("%-8.1f %-10s %-7s %-7d | %8.2f %8.2f %8.2f %8.2f %8.2f | %6llu %7.1f\n", row.frames * 1000.0 / kRate, scn[row.sc],
                        row.delay_ms ? std::to_string(row.delay_ms).c_str() : "auto", mapping, r.mean_ms, r.std_ms, r.min_ms, r.max_ms,
                        r.max_ms - r.min_ms, static_cast<unsigned long long>(r.late), pct);
            const double block_ms = SonivoxSynth::kBlockFrames * 1000.0 / kRate;
            CHECK(r.measured >= notes / 2);
            if (mapping == 0) old_spread = r.max_ms - r.min_ms;
            if (mapping == 1) {
                CHECK(r.max_ms - r.min_ms <= std::max(old_spread, block_ms + 1.0));   // steady never spreads the notes more than before
                if (row.sc != kStall) CHECK(r.late == 0);                             // and leaves no note late
            }
        }
    }
    std::printf("\n%s\n", g_failures == 0 ? "RESULT: PASS" : "RESULT: FAIL");
    return g_failures == 0 ? 0 : 1;
}
