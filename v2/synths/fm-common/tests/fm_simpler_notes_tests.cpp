// midibn-fm-simpler-notes-tests: with "Automatic voice limit" ticked, new FM notes start with at most 2 operators when a block
// is nearly full, and never otherwise. The real engine and the real sound callback (FmCore::render) on a made-up clock: every reading of the
// load clock costs a chosen time for each unit of sounding voices, so a busy PC changes nothing and nothing is played.
//   midibn-fm-simpler-notes-tests           the checks, then the same checks with one thing broken at a time: each must then fail
//   midibn-fm-simpler-notes-tests --print   the sound's checksums with the box off (to compare two builds)
// Exit code 0 = all passed, 1 = a check failed, 2 = could not run (RESULT: ERROR).
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "midibn/auto_voice_cap.h"
#include "fmsynth.h"
#include "fm_voice_keep.h"

// The engine's own figures (engine/src/core/fmx_opsteps.h, voice_pool): notes started simpler, and the cost units now sounding.
extern "C" {
struct FmOpsMirror { uint32_t load, unit_q8, first, count, last_used, thinned; };
extern FmOpsMirror g_fmx_ops;
uint32_t vpool_active_units(void);
}

enum Broken { kNothing, kNoClock, kAlways, kNeverOff, kLoadStays, kEffectsLost };
static Broken g_broken = kNothing;
static uint32_t (*g_last_fn)(void*) = nullptr;
static void* g_last_user = nullptr;
#ifndef FM_NO_SIMPLER   // set to build this file against the code from before the change (--print only)
static uint32_t always_clock(void* u);
static void test_clock(uint32_t (*fn)(void*), void* u)
{
    if (g_broken == kNoClock) fn = nullptr;
    if (g_broken == kAlways && g_last_user) { fn = always_clock; u = g_last_user; }
    if (g_broken == kNeverOff) { if (fn) { g_last_fn = fn; g_last_user = u; } else if (g_last_user) { fn = g_last_fn; u = g_last_user; } }
    fmsynth_set_load_clock(fn, u);
}
static void test_simpler(uint32_t pct)
{
    static uint32_t last = 0;
    if (g_broken == kAlways) pct = 87;
    if (g_broken == kNeverOff) { if (pct) last = pct; else if (g_last_user) pct = last; }
    fmsynth_simpler_notes(pct);
}
#define fmsynth_set_load_clock test_clock
#define fmsynth_simpler_notes test_simpler
#endif
static int test_set(uint16_t id, int part, int32_t v)
{
    if (g_broken == kEffectsLost && (id == 0x0550 || id == 0x0540)) return 0;
    return fmsynth_set(id, part, v);
}
#define fmsynth_set test_set
#define private public
#define protected public
#include "../fm_core.cpp"
#undef private
#undef protected
#undef fmsynth_set
#undef fmsynth_set_load_clock
#undef fmsynth_simpler_notes

using namespace midibn::synths;

struct Fm : FmCore {
    double t = 1000.0;                      // the sound's clock, 1/44,100 s
    mutable int64_t load_ns = 1000000;      // the made-up load clock
    double unit_ns = 0;                     // what one reading costs for each unit sounding
    mutable uint64_t reads = 0;
    mutable uint32_t most_units = 0;
    uint64_t dropped = 0;
    double expected = 0;                    // the engine's own prediction, % of a block, the highest so far (box on only)
    double busy = 0;                        // the last callback's time over its sound's length
    std::vector<int16_t> pcm;
    uint64_t sum = 1469598103934665603ull;
    double now_frames() const override { return t; }
    bool load_ticks(int64_t& v) const override
    {
        ++reads;
        uint32_t u = vpool_active_units();
        most_units = std::max(most_units, u);
        if (g_broken == kLoadStays) u = most_units;
        load_ns += static_cast<int64_t>(u * unit_ns);
        v = load_ns;
        return true;
    }
    int64_t load_ticks_per_s() const override { return 1000000000; }
    uint32_t thread_tag() const override { return 1; }
    void sleep_ms(unsigned) override {}
    bool start_sink(std::string&, std::string&) override { return true; }
    void stop_sink() override {}
    double sink_queued_frames() override { return 2205; }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t n) override { dropped += n; }
    uint64_t dropped_count() const override { return dropped; }
    void reset_output_counters() override { dropped = 0; }
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override { fm_close(); }

#ifndef FM_NO_SIMPLER
    ~Fm() { g_last_user = nullptr; g_last_fn = nullptr; fmsynth_set_load_clock(nullptr, nullptr); fmsynth_simpler_notes(0); }   // a broken mode must not leave this object's clock behind
#endif
    void begin(bool gm, int voices, bool box)
    {
        test_cheap_off_ = true; wf_override_ = true; set_when_full(0);
        put_setting(0x0C00, gm ? 1 : 0); put_setting(0x0400, voices); put_setting(0x0401, box ? 1 : 0);
        start();
    }
    void start()
    {
        g_last_user = g_broken == kAlways ? this : nullptr; g_last_fn = nullptr;
        std::string e, d;
        if (fm_open(e, d) != 0) { std::printf("RESULT: ERROR the engine did not start: %s\n", e.c_str()); std::exit(2); }
        go(60);
    }
    void go(int callbacks)
    {
        pcm.resize(882);
        while (callbacks-- > 0) {
            const int64_t a = load_ns;
            t += 441;
            render(pcm.data(), 441);
            if (g_fmx_ops.first != 0xFFFFFFFFu) expected = std::max(expected, 87.0 * g_fmx_ops.load / g_fmx_ops.first);
            busy = static_cast<double>(load_ns - a) / (441.0 / rate_.load() * 1e9);
            for (int16_t v : pcm) { sum ^= static_cast<uint16_t>(v); sum *= 1099511628211ull; }
        }
    }
    void send(uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] = { a, b, c }; if (!fm_deliver(m, (a & 0xE0) == 0xC0 ? 2 : 3)) { std::printf("RESULT: ERROR a message was refused\n"); std::exit(2); } }
    void programs() { static const uint8_t pg[15] = { 16, 48, 19, 61, 52, 73, 56, 89, 81, 17, 49, 20, 62, 53, 90 }; for (int c = 0; c < 15; ++c) send(static_cast<uint8_t>(0xC0 | (c < 9 ? c : c + 1)), pg[c], 0); }
    void notes(int from, int n) { const int some = std::max(32, n / 8); for (int i = from; i < from + n; ++i) { const int c = i % 15; send(static_cast<uint8_t>(0x90 | (c < 9 ? c : c + 1)), static_cast<uint8_t>(30 + (i / 15 * 37 + c) % 74), 100); if ((i - from) % some == some - 1) go(1); } }
    // `share` of real time with every place of the limit taken: how many readings a callback makes is counted, not assumed. The engine
    // counts only the readings around its voice work as the voices' cost, about a third of them, so it expects about a third of `share`:
    // kHeavy is an overload for it too (checked below by its own prediction), kLight is far from one.
    static constexpr double kHeavy = 6.0, kLight = 0.6;
    void load_at(double share, uint32_t full_units)
    {
        const uint64_t r = reads; go(10);
        const double per = static_cast<double>(reads - r) / 10.0;
        unit_ns = share * (441.0 / rate_.load() * 1e9) / (per * full_units);
    }
    static uint32_t simpler() { return g_fmx_ops.count; }
};

static int checks = 0, failed = 0;
static std::map<char, int> bad_in;
static void check(char group, bool ok, const std::string& what)
{
    if (!ok) ++bad_in[group];
    if (g_broken != kNothing) return;
    ++checks; if (!ok) ++failed;
    std::printf("%s (%c): %s\n", ok ? "ok" : "FAIL", group, what.c_str());
}

// A dense passage: programs, more notes than the limit has places, half of them ended, drums, more notes.
static void passage(Fm& s, int voices)
{
    s.programs(); s.go(3);
    s.notes(0, voices + voices / 8); s.go(5);
    for (int i = 0; i < voices; i += 2) { const int c = i % 15; s.send(static_cast<uint8_t>(0x80 | (c < 9 ? c : c + 1)), static_cast<uint8_t>(30 + (i / 15 * 37 + c) % 74), 0); }
    for (int i = 0; i < 24; ++i) { s.send(0x99, static_cast<uint8_t>(35 + i % 12), 110); if (i % 3 == 0) s.go(1); }
    s.notes(voices * 2, voices / 2); s.go(10);
}
static uint32_t full_units(bool gm, int voices) { Fm s; s.begin(gm, voices, false); s.programs(); s.go(3); s.notes(0, voices); s.go(2); const uint32_t u = vpool_active_units(); s.fm_close(); if (!u) { std::printf("RESULT: ERROR no voices\n"); std::exit(2); } return u; }

struct Played { uint64_t sum; uint32_t simpler; double busy, expected; };
static Played play(bool gm, int voices, bool box, double share, uint32_t units)
{
    Fm s; s.begin(gm, voices, box);
    if (share > 0) s.load_at(share, units); else s.go(10);
    const uint32_t c0 = Fm::simpler();
    double most = 0;
    passage(s, voices); most = s.busy;
    const Played p = { s.sum, Fm::simpler() - c0, most, s.expected };
    s.fm_close();
    return p;
}

// Six organ notes from silence: how dear they are tells whether they have all their operators.
static uint32_t small_chord(Fm& s) { s.send(0xC0, 16, 0); s.go(3); for (uint8_t k = 0; k < 6; ++k) s.send(0x90, static_cast<uint8_t>(48 + k * 4), 100); s.go(3); return vpool_active_units(); }
static uint32_t full_chord(bool gm) { Fm s; s.begin(gm, 256, false); s.programs(); s.go(3); const uint32_t u = small_chord(s); s.fm_close(); return u; }
static void quiet(Fm& s) { for (int c = 0; c < 16; ++c) s.send(static_cast<uint8_t>(0xB0 | c), 120, 0); s.go(30); }

static void run_checks()
{
    bad_in.clear();
    const int sizes[3] = { 64, 256, 1000 };
    for (int gm = 0; gm < 2; ++gm) {
        const std::string mode = gm ? "General MIDI, " : "native FM, ";
        for (int v : sizes) {
            const uint32_t u = full_units(gm != 0, v);
            const std::string n = mode + std::to_string(v) + " voices: ";
            const Played calm = play(gm != 0, v, false, 0, u), off = play(gm != 0, v, false, Fm::kHeavy, u), on = play(gm != 0, v, true, Fm::kHeavy, u), light = play(gm != 0, v, true, Fm::kLight, u);
            check('a', off.simpler == 0 && off.sum == calm.sum, n + "box off, " + std::to_string(static_cast<int>(off.busy * 100)) + " % load: no simpler note, the same sound as with no load");
            check('b', on.expected > 87 && on.simpler > 0 && on.sum != off.sum, n + "box on, overload (the engine expects " + std::to_string(static_cast<int>(on.expected)) + " % of a block): " + std::to_string(on.simpler) + " simpler notes");
            check('b', light.expected > 5 && light.expected < 87 && light.simpler == 0, n + "box on, light load (the engine expects " + std::to_string(static_cast<int>(light.expected)) + " %): no simpler note");
        }
        const uint32_t u = full_units(gm != 0, 256), chord = full_chord(gm != 0);
        // after an overload: what happens then, and whether a small chord has all its operators
        struct After { char group; const char* name; std::function<void(Fm&)> act; };
        const After after[] = {
            { 'b', "the load has gone (the notes ended)", [](Fm& s) { quiet(s); for (int i = 0; i < 3000 && s.voices_cap_now() < 256; ++i) s.go(1); } },   // our own limit comes back too
            { 'c', "the box switched off, the load still there", [](Fm& s) { s.put_setting(0x0401, 0); s.go(2); s.notes(4000, 256); s.notes(5000, 64); s.go(2); } },
            { 'c', "Stop", [](Fm& s) { s.fm_discard_queued(); s.go(30); } },
            { 'c', "a jump (Stop, the song's instruments again)", [](Fm& s) { s.fm_discard_queued(); s.programs(); s.send(0xB0, 7, 100); s.go(30); } },
            { 'c', "a new song (Stop, General MIDI reset)", [](Fm& s) { s.fm_discard_queued(); s.send_gm_reset(); s.go(30); } },
            { 'c', "closed and opened again", [](Fm& s) { s.fm_close(); s.start(); } },
        };
        for (const After& a : after) {
            Fm s; s.begin(gm != 0, 256, true); s.load_at(Fm::kHeavy, u);
            const uint32_t c0 = Fm::simpler();
            passage(s, 256); s.notes(3000, 32); s.go(1);
            const bool acted = Fm::simpler() != c0;
            const bool is_off = std::strstr(a.name, "switched off") != nullptr;
            uint32_t c1 = Fm::simpler();
            if (is_off) { s.put_setting(0x0401, 0); s.go(1); c1 = Fm::simpler(); }   // the callback that takes the box over is not judged
            a.act(s);
            if (std::strstr(a.name, "opened again")) c1 = Fm::simpler();
            if (is_off) { check(a.group, Fm::simpler() == c1, mode + "after an overload, " + a.name + ": 320 new notes, none simpler"); quiet(s); c1 = Fm::simpler(); }
            const uint32_t got = small_chord(s);
            check(a.group, (acted || g_broken != kNothing) && got == chord && Fm::simpler() == c1, mode + "after an overload, " + a.name + ": new notes are full (cost " + std::to_string(got) + " of " + std::to_string(chord) + ")");
            s.fm_close();
        }
        // the offline render: the load clock runs heavy meanwhile
        std::vector<int16_t> pcm[2];
        uint32_t made = 0;
        for (int box = 0; box < 2; ++box) {
            Fm s; s.test_cheap_off_ = true; s.wf_override_ = true; s.set_when_full(0);
            g_last_user = g_broken == kAlways ? &s : nullptr;
            s.put_setting(0x0C00, gm); s.put_setting(0x0400, 256); s.put_setting(0x0401, box); s.unit_ns = 1e7 / 6 / u;
            std::vector<FmTimedMessage> ev;
            auto add = [&](uint64_t f, uint8_t a, uint8_t b, uint8_t c) { FmTimedMessage m; m.frame = f; m.bytes.push_back(a); m.bytes.push_back(b); if ((a & 0xE0) != 0xC0) m.bytes.push_back(c); ev.push_back(m); };
            for (int c = 0; c < 8; ++c) add(0, static_cast<uint8_t>(0xC0 | c), static_cast<uint8_t>(16 + c * 8), 0);
            for (int i = 0; i < 600; ++i) add(4410 + i * 60u, static_cast<uint8_t>(0x90 | i % 8), static_cast<uint8_t>(30 + (i / 8 * 37 + i) % 74), 100);
            const uint32_t c0 = Fm::simpler();
            pcm[box] = s.offline_render(ev, 60000);
            made += Fm::simpler() - c0;
        }
        const bool sounds = std::any_of(pcm[0].begin(), pcm[0].end(), [](int16_t v) { return v != 0; });
        check('d', sounds && pcm[0] == pcm[1] && made == 0, mode + "an offline render with a heavy load: " + std::to_string(made) + " simpler notes, " + (pcm[0] == pcm[1] ? "bit-identical" : "NOT the same") + " with the box on and off");
    }
    // reverb and delay read back from the engine
    for (int on = 0; on < 2; ++on) {
        Fm s; s.put_setting(0x0550, on); s.put_setting(0x0540, on); s.begin(true, 256, true);
        const std::string n = on ? "reverb and delay on: " : "reverb and delay off: ";
        auto both = [&](const char* when, int want) { check('e', s.test_get(0x0550) == want && s.test_get(0x0540) == want, n + when); };
        both("after the start", on);
        s.reset_settings(); s.go(5); both("Restore Defaults switches both off", 0);
        s.put_setting(0x0550, on); s.put_setting(0x0540, on); s.go(5); both("set again", on);
        s.fm_discard_queued(); s.programs(); s.go(5); both("after a jump", on);
        s.fm_discard_queued(); s.send_gm_reset(); s.go(20); both("after a new song's General MIDI reset", on);
        s.put_setting(0x0400, 1000); s.go(5); both("after a changed voice limit", on);
        s.put_setting(kFmRateHz, 48000); s.go(20); both("after a changed sample rate", on);
        s.fm_close();
    }
}

#ifndef FM_NO_SIMPLER
static uint32_t always_clock(void* u) { int64_t t = 0; static_cast<Fm*>(u)->load_ticks(t); return static_cast<uint32_t>(static_cast<uint64_t>(t) * 24u / 1000u); }
#endif

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 2 && std::string(argv[1]) == "--print") {
        for (int gm = 0; gm < 2; ++gm) for (int v : { 64, 256, 1000 }) std::printf("%s %d voices, box off: %016llx\n", gm ? "General MIDI" : "native FM", v, static_cast<unsigned long long>(play(gm != 0, v, false, 0, 1).sum));
        return 0;
    }
    if (argc != 1) { std::printf("RESULT: ERROR unknown argument %s\n", argv[1]); return 2; }
#ifdef FM_NO_SIMPLER
    std::printf("RESULT: ERROR built without the change: --print only\n"); return 2;
#else
    run_checks();
    const struct { Broken b; const char* name; const char* groups; } broken[] = {
        { kNoClock, "the engine gets no load clock", "b" },
        { kAlways, "clock and mark always given, box on or off", "acd" },
        { kNeverOff, "the mark stays after the box is switched off", "c" },
        { kLoadStays, "the load stays after the notes have ended", "bc" },
        { kEffectsLost, "reverb and delay do not reach the engine", "e" },
    };
    for (const auto& x : broken) {
        g_broken = x.b; run_checks(); g_broken = kNothing;
        for (const char* g = x.groups; *g; ++g) { ++checks; const int n = bad_in[*g]; if (!n) ++failed; std::printf("%s (broken on purpose: %s): %d checks of (%c) fail\n", n ? "ok" : "FAIL", x.name, n, *g); }
    }
    std::printf("RESULT: %s (%d checks, %d failed)\n", failed ? "FAIL" : "PASS", checks, failed);
    return failed ? 1 : 0;
#endif
}
