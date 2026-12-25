// the overload relief ("Keep up under heavy load") of the built-in Sonivox synth, on Windows and Linux.
//   midibn-relief-tests <soundfont.sf2>      (v2/tools/make-multi-sf2.js <file> 0 20000 makes one)
// The load is made up (set_load_override) and so is the clock: nothing depends on the speed of the PC and nothing is played.
// Every call of the relief is watched in a playing synth: which voices it muted, against all voices as they were just before.
// Exit code 0 = passed, 1 = a check failed, 2 = could not run (RESULT: ERROR).
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "dls_bank.h"
#include "sv_lib_table.h"
#define private public   // only its data is read and its library table replaced; no function that was private is called
#include "sonivox_synth.h"
#undef private
#include "relief_voices.h"

using midibn::android::SonivoxSynth;
using midibn::android::SynthStats;

static int g_checks = 0, g_failures = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_failures; std::printf("  FAIL line %d: %s\n", __LINE__, #x); } } while (0)

// ---- the watched relief ----
struct Watch {
    unsigned long long calls = 0, muted = 0, partial = 0;   // partial: calls in which some fading notes were left sounding
    unsigned long long wrong_step = 0, wrong_order = 0, not_fading = 0, held = 0, wrong_count = 0;
};
static Watch g_watch;
static const MIDIBN_SvLib* g_real = nullptr;
static MIDIBN_SvLib g_lib;
static bool g_down[16][128];   // notes that must not be muted: the key is down, or let go with the pedal down

static EAS_I32 watched_shed(EAS_DATA_HANDLE eas, EAS_HANDLE stream, EAS_I32 most, EAS_I32* releasing)
{
    static std::vector<ReliefVoice> before(65535), after(65535);
    const int n = relief_voices(eas, before.data(), static_cast<int>(before.size()));
    const EAS_I32 told = g_real->ShedReleasingVoices(eas, stream, most, releasing);
    relief_voices(eas, after.data(), static_cast<int>(after.size()));
    int muted = 0, fading = 0, loudest_muted = -1, quietest_left = 1 << 30;
    for (int i = 0; i < n; ++i) {
        const ReliefVoice& v = before[i];
        if (v.state == RV_RELEASE) ++fading;
        if (after[i].state == RV_MUTING && v.state != RV_MUTING) {
            ++muted;
            if (v.state != RV_RELEASE) ++g_watch.not_fading;
            if (g_down[v.channel][v.note & 127]) ++g_watch.held;
            loudest_muted = std::max(loudest_muted, v.gain);
        } else if (v.state == RV_RELEASE) quietest_left = std::min(quietest_left, v.gain);
    }
    ++g_watch.calls;
    g_watch.muted += static_cast<unsigned long long>(muted);
    if (muted && muted < fading) ++g_watch.partial;
    if (muted && loudest_muted > quietest_left) ++g_watch.wrong_order;
    if (muted && (loudest_muted >> 9) > (quietest_left >> 9)) ++g_watch.wrong_step;
    if (muted != static_cast<int>(told) || muted != std::min(fading, static_cast<int>(most))) ++g_watch.wrong_count;
    return told;
}

static const int kFrames = 128;
struct Player {
    SonivoxSynth s;
    uint64_t clock_us = 1000000;
    std::vector<int16_t> buf = std::vector<int16_t>(kFrames * 2);
    uint64_t hash = 14695981039346656037ull;
    std::vector<uint8_t> bytes;
    bool ok = false;
    Player(bool governor, bool mono, bool r16k)
    {
        std::memset(g_down, 0, sizeof(g_down));
        s.set_time_source([this] { return clock_us; });
        s.set_timed_events(false);
        s.set_overload_governor(governor);
        s.set_behind_for_test(0);   // else the PC's real speed picks between two rules for cutting a voice, and the sound differs
        s.set_load_override(0.1);
        s.settings().set_mono(mono ? 1 : 0);
        s.settings().set_rate16k(r16k ? 1 : 0);
        s.settings().set_evbuf_intake(1);   // the messages are taken in render(), not by a thread of their own whose turn depends on the PC
        s.settings().set_voice_limit(512);
        std::string error;
        ok = s.init(error);
        if (!ok) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
        g_real = s.lib_;
        g_lib = *g_real;
        g_lib.ShedReleasingVoices = watched_shed;
        s.lib_ = &g_lib;
        s.settings().dls.set_library(&g_lib);
    }
    void msg(int a, int b, int c = -1) { bytes.push_back(static_cast<uint8_t>(a)); bytes.push_back(static_cast<uint8_t>(b)); if (c >= 0) bytes.push_back(static_cast<uint8_t>(c)); }
    void on(int ch, int note, int vel) { msg(0x90 | ch, note, vel); }
    void off(int ch, int note) { msg(0x80 | ch, note, 0); }
    void call(double load, int times = 1)
    {
        for (int k = 0; k < times; ++k) {
            if (!bytes.empty()) { s.push(bytes.data(), bytes.size()); bytes.clear(); }
            s.set_load_override(load);
            s.render(buf.data(), kFrames);
            for (int16_t v : buf) { hash ^= static_cast<uint16_t>(v); hash *= 1099511628211ull; }
            clock_us += static_cast<uint64_t>(kFrames) * 1000000u / s.sample_rate();
        }
    }
    uint64_t shed() const { return s.stats().voices_shed; }
    bool sounding(int ch, int note)
    {
        std::vector<ReliefVoice> v(65535);
        const int n = relief_voices(s.eas_, v.data(), static_cast<int>(v.size()));
        for (int i = 0; i < n; ++i) if (v[i].state == RV_OTHER && v[i].channel == ch && v[i].note == note) return true;
        return false;
    }
    // cut: a Pause or Seek with "Cut at once" was made; Sonivox's own all-notes-off (VMAllNotesOff) leaves its count too high then, with or
    // without the relief, so only the voices are looked at
    bool ends_silent(bool cut = false)   // every key and pedal up, then 30 s of sound: no voice may be left, neither sounding nor in Sonivox's own count
    {
        std::memset(g_down, 0, sizeof(g_down));
        for (int ch = 0; ch < 16; ++ch) { msg(0xB0 | ch, 64, 0); for (int n = 0; n < 128; ++n) off(ch, n); }
        call(0.1, static_cast<int>(30 * s.sample_rate() / kFrames));
        const SynthStats st = s.stats();
        const int counted = relief_counted(s.eas_);
        if (st.voices || (counted && !cut)) std::printf("  left over: %u voices, %d counted\n", st.voices, counted);
        return st.voices == 0 && (counted == 0 || cut);
    }
};

// ---- the music: four instruments with random notes and loudness, an organ chord held (channel 4), strings under the pedal (channel 5) ----
static uint32_t g_seed;
static int rnd(int n) { g_seed = g_seed * 1664525u + 1013904223u; return static_cast<int>((g_seed >> 8) % static_cast<uint32_t>(n)); }
static void start_music(Player& p)
{
    g_seed = 12345;
    const int programs[6] = {0, 48, 24, 89, 19, 48};
    for (int c = 0; c < 6; ++c) p.msg(0xC0 | c, programs[c]);
    p.msg(0xB5, 64, 127);
    for (int i = 0; i < 6; ++i) { p.on(4, 48 + 3 * i, 70); g_down[4][48 + 3 * i] = true; p.on(5, 50 + 4 * i, 40 + 10 * i); g_down[5][50 + 4 * i] = true; }
    p.call(0.1, 4);
    for (int i = 0; i < 6; ++i) p.off(5, 50 + 4 * i);   // let go, but the pedal holds them
}
static void music_step(Player& p, std::deque<int>& playing)
{
    for (int k = 0; k < 5; ++k) { const int c = rnd(4), n = 30 + rnd(70); p.on(c, n, 1 + rnd(127)); playing.push_back(c << 8 | n); }
    while (playing.size() > 60) { p.off(playing.front() >> 8, playing.front() & 255); playing.pop_front(); }
}

static void test_order(const char* name, bool mono, bool r16k)
{
    g_watch = Watch();
    Player p(true, mono, r16k);
    std::deque<int> playing;
    start_music(p);
    for (int i = 0; i < 1500; ++i) { music_step(p, playing); p.call(i % 300 < 60 ? 0.2 : 1.5); }
    const Watch w = g_watch;
    std::printf("  %s: %llu calls of the relief, %llu voices muted; calls that left some fading notes %llu, of these a quieter one was left %llu (by a whole loudness step %llu); "
        "not fading %llu, held %llu, wrong count %llu\n", name, w.calls, w.muted, w.partial, w.wrong_order, w.wrong_step, w.not_fading, w.held, w.wrong_count);
    CHECK(w.calls > 500 && w.muted > 1000 && w.partial > 30);   // else it proved nothing
    CHECK(w.wrong_step == 0);
    CHECK(w.wrong_order == 0);
    CHECK(w.not_fading == 0 && w.held == 0);
    CHECK(w.wrong_count == 0);
    CHECK(p.shed() == w.muted);
    for (int i = 0; i < 6; ++i) CHECK(p.sounding(4, 48 + 3 * i));   // the held organ chord plays on
    CHECK(p.ends_silent());
}

static uint64_t calm_run(bool relief, bool mono, bool r16k, SynthStats& st)
{
    Player p(relief, mono, r16k);
    std::deque<int> playing;
    start_music(p);
    for (int i = 0; i < 1500; ++i) { music_step(p, playing); p.call(i % 16 == 15 ? 3.0 : 0.2); }   // one slow call in 16 is no overload
    st = p.s.stats();
    return p.hash;
}
static void test_calm(const char* name, bool mono, bool r16k)
{
    g_watch = Watch();
    SynthStats a, b;
    const uint64_t with = calm_run(true, mono, r16k, a), without = calm_run(false, mono, r16k, b);
    std::printf("  %s, no overload: sound with the relief %016llx, without %016llx; muted %llu; peak %u voices\n", name, (unsigned long long)with, (unsigned long long)without, (unsigned long long)a.voices_shed, a.peak_voices);
    CHECK(with == without && a.voices_shed == 0 && a.governor_buffers == 0 && g_watch.calls == 0 && a.peak_voices > 60);
}

// Overloaded, with many notes fading and many still held: the state every case below starts from.
static void overload(Player& p)
{
    for (int c = 0; c < 2; ++c) { p.msg(0xC0 | c, 48); for (int n = 30; n < 90; ++n) p.on(c, n, 20 + n); }
    p.call(0.1, 20);
    p.call(1.5, 8);
    for (int n = 30; n < 90; ++n) p.off(0, n);
    p.call(1.5, 4);
    CHECK(p.s.stats().governor_active && p.shed() > 0);
}
static void fresh_fading(Player& p) { for (int n = 30; n < 90; ++n) p.off(1, n); }   // sixty more notes start to fade

static void test_switch_off_and_on()   // Windows and Linux: set_keep_up stops the sound output, sets this and starts the output again
{
    Player p(true, false, false);
    overload(p);
    p.s.set_overload_governor(false);
    CHECK(!p.s.stats().governor_active);        // "Keep up" off: nothing is working now
    p.call(1.5, 20);
    CHECK(!p.s.stats().governor_active);
    p.s.set_overload_governor(true);
    fresh_fading(p);
    const uint64_t shed = p.shed();
    p.call(1.0); p.call(0.2, 30);               // the first call of a started output is often slow; that is no overload
    std::printf("  switched off and on again, one slow call: muted %llu\n", (unsigned long long)(p.shed() - shed));
    CHECK(p.shed() == shed);
}

static void test_gap()   // the playback device is lost for 5 seconds, then the output runs again
{
    for (int still = 0; still < 2; ++still) {
        Player p(true, false, false);
        overload(p);
        p.clock_us += 5000000;
        CHECK(!p.s.stats().governor_active);    // no sound is being made
        fresh_fading(p);
        const uint64_t shed = p.shed();
        if (!still) {
            p.call(1.0); p.call(0.2, 30);
            std::printf("  the device was away for 5 s, one slow call: muted %llu\n", (unsigned long long)(p.shed() - shed));
            CHECK(p.shed() == shed);
        } else {
            p.call(1.5, 9);                     // still overloaded: it starts again within 50 ms of sound
            CHECK(p.shed() > shed && p.s.stats().governor_active);
        }
    }
}

static void test_pause_and_seek()
{
    g_watch = Watch();
    for (int fade = 0; fade < 2; ++fade) {
        Player p(true, false, false);
        p.s.settings().set_stop_cut(fade == 0);
        overload(p);
        for (int c = 0; c < 16; ++c) p.msg(0xB0 | c, 123, 0);   // a Pause: every note ends, then the load is gone
        p.call(0.05, 9);
        CHECK(!p.s.stats().governor_active);
        uint64_t shed = p.shed();
        p.call(0.05, 50);
        CHECK(p.shed() == shed);
        for (int n = 40; n < 80; ++n) { p.on(2, n, 90); g_down[2][n] = true; }   // a Seek while overloaded: every note ends, new ones start
        p.call(1.5, 12);
        for (int c = 0; c < 16; ++c) p.msg(0xB0 | c, 123, 0);
        std::memset(g_down, 0, sizeof(g_down));
        for (int n = 40; n < 80; ++n) { p.on(3, n, 90); g_down[3][n] = true; }
        p.call(1.5, 40);
        for (int n = 40; n < 80; ++n) CHECK(p.sounding(3, n));
        CHECK(p.ends_silent(fade == 0));
    }
    CHECK(g_watch.held == 0 && g_watch.not_fading == 0 && g_watch.wrong_order == 0);
}

static void test_bank_change(const std::vector<uint8_t>& sf2)
{
    g_watch = Watch();
    Player p(true, false, false);
    overload(p);
    std::string error;
    const bool loaded = p.s.settings().dls.load_sf2([&sf2](uint64_t at, void* to, size_t n) {
        if (at > sf2.size() || n > sf2.size() - at) return false;
        std::memcpy(to, sf2.data() + at, n); return true; }, sf2.size(), "test", error);
    if (!loaded) { std::printf("RESULT: ERROR the soundfont did not load: %s\n", error.c_str()); std::exit(2); }
    std::deque<int> playing;
    start_music(p);
    for (int i = 0; i < 300; ++i) { music_step(p, playing); p.call(1.5); }
    CHECK(g_watch.calls > 200);                 // (this soundfont's notes fade within a block: hardly any is left to mute)
    p.s.settings().dls.clear();                 // back to the built-in sounds, still overloaded
    start_music(p);
    for (int i = 0; i < 300; ++i) { music_step(p, playing); p.call(1.5); }
    std::printf("  soundfont loaded and removed while overloaded: %llu voices muted, a quieter one left %llu, held %llu\n", g_watch.muted, g_watch.wrong_order, g_watch.held);
    CHECK(g_watch.held == 0 && g_watch.not_fading == 0 && g_watch.wrong_order == 0 && g_watch.wrong_count == 0);
    CHECK(p.ends_silent());
}

static void test_close_and_open()
{
    Player p(true, false, false);
    overload(p);
    p.s.shutdown();
    CHECK(!p.s.stats().governor_active);
    std::string error;
    CHECK(p.s.init(error));
    CHECK(!p.s.stats().governor_active && p.shed() == 0);
}

int main(int argc, char** argv)
{
    std::vector<uint8_t> sf2;
    FILE* f = argc > 1 ? std::fopen(argv[1], "rb") : nullptr;
    if (!f) { std::printf("RESULT: ERROR no soundfont; usage: midibn-relief-tests <soundfont.sf2>\n"); return 2; }
    uint8_t part[65536];
    for (size_t n; (n = std::fread(part, 1, sizeof(part), f)) > 0;) sf2.insert(sf2.end(), part, part + n);
    std::fclose(f);
    test_order("stereo 22,050 Hz", false, false);
    test_order("mono", true, false);
    test_order("16,000 Hz", false, true);
    test_calm("stereo 22,050 Hz", false, false);
    test_calm("mono", true, false);
    test_calm("16,000 Hz", false, true);
    test_switch_off_and_on();
    test_gap();
    test_pause_and_seek();
    test_bank_change(sf2);
    test_close_and_open();
    std::printf("%d checks, %d failures\nRESULT: %s\n", g_checks, g_failures, g_failures ? "FAIL" : "PASS");
    return g_failures ? 1 : 0;
}
