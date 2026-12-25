// the built-in Sonivox synth closed and opened again (a setting that restarts it, a new sound output), and two counts that
// ran out of room in a long play: Sonivox's own count of voices (16 bit) and the figure "notes cut off" (32 bit).
//   midibn-restart-tests                 the checks (a made-up clock; nothing is played, no file is needed)
//   midibn-restart-tests --time-drop     only measures how long one block takes that drops a full buffer (Drop oldest), single-threaded
//   midibn-restart-tests --sp-midi       only shows which voices are cut after an SP-MIDI message that names all channels, and two
//   midibn-restart-tests --time          only measures the overload relief's search on this PC, single-threaded, for a few seconds
// Exit code 0 = passed, 1 = a check failed, 2 = could not run (RESULT: ERROR).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include "sv_lib_table.h"
#define private public   // its data is read; the synth is worked only through its public functions
#include "sonivox_synth.h"
#undef private
#include "relief_voices.h"

using midibn::android::SonivoxSynth;
using midibn::android::SynthStats;

static int g_checks = 0, g_failures = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_failures; std::printf("  FAIL line %d: %s\n", __LINE__, #x); } } while (0)

struct Rig {
    SonivoxSynth s;
    uint64_t clock_us = 1000000;
    int64_t work_ns = 1000000, mix_cost_ns = 0;   // the clock of the hand-over time limit, and what mixing one block costs on it
    std::vector<uint8_t> tap;
    int16_t buf[256];
    explicit Rig(bool timed = false)
    {
        s.set_time_source([this] { return clock_us; });
        s.set_handover_clock_for_test([this] { return work_ns; });
        s.set_mix_cost_for_test([this] { work_ns += mix_cost_ns; });
        s.set_render_tap_for_test(&tap);
        s.set_timed_events(timed);
        s.settings().set_evbuf_intake(1);   // taken in render(), so no thread's turn matters
        s.settings().set_mono(0); s.settings().set_rate16k(0);
        open();
    }
    void open()
    {
        std::string error;
        if (!s.init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    }
    void again() { s.shutdown(); open(); tap.clear(); }
    bool send(std::vector<uint8_t> m) { return s.push(m.data(), m.size()); }
    bool live(std::vector<uint8_t> m) { return s.push_live(m.data(), m.size()); }
    bool block()   // true: something sounds in it
    {
        s.render(buf, 128);
        clock_us += 5805;
        for (int16_t v : buf) if (v > 8 || v < -8) return true;
        return false;
    }
    void blocks(int n) { while (n-- > 0) block(); }
    int sounding(int ch, int note)
    {
        static std::vector<ReliefVoice> v(65535);
        const int n = relief_voices(s.eas_, v.data(), 65535);
        int c = 0;
        for (int i = 0; i < n; ++i) if (v[i].state == RV_OTHER && v[i].channel == ch && v[i].note == note) ++c;
        return c;
    }
};

static int blocks_until_sound(Rig& r)
{
    r.blocks(4);
    r.send({0x90, 60, 127});
    for (int k = 0; k < 400; ++k) if (r.block()) return k;
    return -1;
}

static void test_catch_up()
{
    std::printf("the catch-up's delay of the last session does not hold back the next one\n");
    auto on = [](Rig& r) { r.s.settings().set_smooth_catchup(25, 1000); };
    Rig fresh(true); on(fresh);
    const int want = blocks_until_sound(fresh);
    Rig r(true); on(r);
    r.blocks(10);
    r.send({0xB0, 7, 100});
    r.clock_us += 400000;   // the sound thread stood still: the message is late and the catch-up starts
    r.block();
    CHECK(r.s.smooth_lag().lag_us > 200000);
    r.again();
    const int got = blocks_until_sound(r);
    std::printf("  first sound after %d blocks, a new synth %d\n", got, want);
    CHECK(want >= 0 && got == want);
}

static void test_budget()
{
    std::printf("the mixing time of the last session does not cut the first block of the next one\n");
    Rig r;
    r.s.settings().set_keep_block_on_time(true);
    r.mix_cost_ns = 50000000;   // far too slow
    r.blocks(30);
    r.mix_cost_ns = 0;
    r.again();
    for (int i = 0; i < 100; ++i) r.send({0x90, static_cast<uint8_t>(20 + i), 90});
    r.block();
    std::printf("  %u of 300 bytes in the first block\n", static_cast<unsigned>(r.tap.size()));
    CHECK(r.tap.size() == 300);
    CHECK(r.s.stats().handover_cut_blocks == 0);
}

static void test_cut_rule()
{
    std::printf("no voice was cut yet in a new session\n");
    Rig r;
    r.s.settings().set_voice_limit(4);
    r.s.settings().set_steal_rule(2);   // Oldest note: every new note cuts one ("Least audible" refuses new notes as quiet as the rest)
    r.block();
    for (int i = 0; i < 40; ++i) r.send({0x90, static_cast<uint8_t>(30 + i), 90});
    r.blocks(2);
    std::printf("  cut in the session before: %u (%u sounding, limit %u, not started %u)\n", static_cast<unsigned>(r.s.stats().notes_stolen), r.s.stats().voices, r.s.stats().voice_limit, static_cast<unsigned>(r.s.stats().notes_dropped));
    CHECK(r.s.stats().notes_stolen > 10);
    r.again();
    r.block();
    uint32_t cut = 0;
    for (uint32_t v : r.s.behind_stolen_) cut += v;
    CHECK(cut == 0);
}

// the same, by what Sonivox is told in the 17 blocks the rule looks at: far too slow, but nothing cut, is not "behind"
static int g_behind = 0;
static void test_behind()
{
    std::printf("a slow new session with no note cut never uses the cheaper cutting rule\n");
    Rig r;
    r.s.settings().set_voice_limit(4);
    r.s.settings().set_steal_rule(2);
    r.mix_cost_ns = 50000000;
    static MIDIBN_SvLib spy;
    auto listen = [&] { spy = *r.s.lib_; spy.SetBehind = [](EAS_DATA_HANDLE, EAS_I32 b) { if (b) ++g_behind; }; r.s.lib_ = &spy; g_behind = 0; };
    const MIDIBN_SvLib* own = r.s.lib_;
    listen();
    for (int i = 0; i < 40; ++i) { r.send({0x90, static_cast<uint8_t>(30 + i), 90}); if (i % 4 == 3) r.block(); }
    CHECK(g_behind > 0);   // notes were cut in slow blocks: the rule is on
    r.s.lib_ = own;
    r.again();
    listen();
    r.blocks(40);
    std::printf("  told \"behind\" in %d of 40 blocks\n", g_behind);
    CHECK(g_behind == 0);
    r.s.lib_ = own;
}

// a request for more voice memory that fails after a restart must not end the new session's request. The library is a copy
// whose first request runs out of memory; both wait for the test.
static std::atomic<int> g_room_calls{0}, g_room_gate{0};
static void* (*g_room_real)(EAS_I32) = nullptr;
static bool until(const std::function<bool()>& ok) { for (int i = 0; i < 5000; ++i) { if (ok()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(1)); } return false; }
static void test_room_request()
{
    std::printf("a voice memory request of the last session that failed does not end the new session's\n");
    for (int late : {1, 0}) {   // 1: it fails after the new request was made, 0: before
        Rig r;
        g_room_calls = g_room_gate = 0;
        const MIDIBN_SvLib* own = r.s.lib_;
        static MIDIBN_SvLib poor;
        poor = *own;
        g_room_real = own->PrepareVoiceRoom;
        poor.PrepareVoiceRoom = [](EAS_I32 n) -> void* { const int k = ++g_room_calls; until([&] { return g_room_gate >= k; }); return k == 1 ? nullptr : g_room_real(n); };
        r.block();
        r.s.lib_ = &poor;
        r.s.settings().set_voice_limit(3000);
        r.block();
        CHECK(until([] { return g_room_calls == 1; }));
        r.s.lib_ = own;
        r.again();
        r.s.lib_ = &poor;
        auto first_done = [&] { std::lock_guard<std::mutex> g(r.s.room_lock_); return r.s.room_failed_ || g_room_calls == 2; };
        if (!late) { g_room_gate = 1; CHECK(until(first_done)); }
        r.s.settings().set_voice_limit(20000);
        r.block();
        if (late) { g_room_gate = 1; CHECK(until(first_done)); }
        r.blocks(3);
        CHECK(until([] { return g_room_calls == 2; }));
        g_room_gate = 2;
        const bool there = until([&] { r.block(); return r.s.voice_room_for_test() >= 40000; });
        std::printf("  room for %d voices without a note (wanted: 40000)\n", r.s.voice_room_for_test());
        CHECK(there);
        r.s.lib_ = own;
    }
}

// a request that fails after the limit was raised again: the larger one is still tried (memory may be free again)
static void test_room_request_raised()
{
    std::printf("a voice memory request that failed does not end the larger one wanted meanwhile\n");
    Rig r;
    g_room_calls = g_room_gate = 0;
    const MIDIBN_SvLib* own = r.s.lib_;
    static MIDIBN_SvLib poor;
    poor = *own;
    g_room_real = own->PrepareVoiceRoom;
    poor.PrepareVoiceRoom = [](EAS_I32 n) -> void* { const int k = ++g_room_calls; until([&] { return g_room_gate >= k; }); return k == 1 ? nullptr : g_room_real(n); };
    r.block();
    r.s.lib_ = &poor;
    r.s.settings().set_voice_limit(3000);
    r.block();
    CHECK(until([] { return g_room_calls == 1; }));
    r.s.settings().set_voice_limit(20000);
    r.block();
    g_room_gate = 2;
    CHECK(until([&] { std::lock_guard<std::mutex> g(r.s.room_lock_); return r.s.room_failed_; }));
    bool there = false;
    for (int i = 0; i < 500 && !there; ++i) { r.block(); there = r.s.voice_room_for_test() >= 40000; std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    std::printf("  room for %d voices without a note (wanted: 40000), %d request(s)\n", r.s.voice_room_for_test(), g_room_calls.load());
    CHECK(there);
    r.s.lib_ = own;
}

static const std::vector<uint8_t> kSpGood = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0, 12, 1, 18, 0xF7};
static void test_sp_midi_unmute()   //
{
    std::printf("a faulty SP-MIDI message lets the channels play again that the last good one muted\n");
    const std::vector<uint8_t> bad_channel = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0x20, 0xF7}, half = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0, 12, 1, 0xF7},
        broken = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6}, broken_half = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0};   // no F7, a note comes next
    struct Case { const char* name; const std::vector<uint8_t>* then; int want; };
    for (const Case& c : {Case{"nothing", nullptr, 0}, Case{"the same again", &kSpGood, 0}, Case{"a channel that does not exist", &bad_channel, 1}, Case{"half a message", &half, 1},
                          Case{"a message without its end", &broken, 1}, Case{"a message without its end, in half an entry", &broken_half, 1}}) {
        Rig r;
        r.send(kSpGood);
        if (c.then) r.send(*c.then);
        r.send({0x95, 60, 100}); r.send({0x90, 62, 100}); r.blocks(3);
        std::printf("  then %s: channel 6 plays %d voice(s)\n", c.name, r.sounding(5, 60));
        CHECK(r.sounding(5, 60) == c.want);
        CHECK(r.sounding(0, 62) == 1);
        CHECK(((r.s.eas_ && relief_sp_midi_on(r.s.eas_)) ? 0 : 1) == c.want);   // SP-MIDI is off for the notes that follow a faulty message
    }
}

// midibn-restart-tests --sp-midi: which voices go when an SP-MIDI message names all 16 channels, and when it names only the two that play
static void show_sp_midi()
{
    for (int rule = 0; rule < 4; ++rule) for (bool full : {true, false}) {
        Rig r;
        r.s.settings().set_voice_limit(12); r.s.settings().set_steal_rule(rule); r.s.settings().set_same_key_limit(0);
        std::vector<uint8_t> m = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 0, 6, 1, 12};
        if (full) for (uint8_t ch = 2; ch < 16; ++ch) { m.push_back(ch); m.push_back(127); }
        m.push_back(0xF7);
        r.send({0xC0, 19}); r.send({0xC1, 19}); r.send(m); r.blocks(2);
        for (int i = 0; i < 6; ++i) r.send({0x90, static_cast<uint8_t>(50 + i), 100});
        r.blocks(4);
        for (int i = 0; i < 12; ++i) { r.send({0x91, static_cast<uint8_t>(60 + i), 100}); r.block(); }
        r.blocks(4);
        int first = 0, second = 0;
        for (int i = 0; i < 6; ++i) first += r.sounding(0, 50 + i);
        for (int i = 0; i < 12; ++i) second += r.sounding(1, 60 + i);
        std::printf("rule %d, %s: voices left of the first channel %d (its share: 6), of the second %d\n", rule, full ? "all 16 named" : "only 2 named ", first, second);
    }
}

// Sonivox's SP-MIDI message (which channels play with how many voices), broken off or with a channel that does not exist
static void test_bad_sp_midi()
{
    std::printf("\"Voices per key\" 1 after a faulty SP-MIDI message\n");
    const std::vector<uint8_t> good = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0, 12, 1, 18, 0xF7};
    const std::vector<uint8_t> bad_channel = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0x20, 0xF7}, half = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0, 12, 1, 0xF7};
    struct Case { const char* name; bool before; const std::vector<uint8_t>* then; int want_first; };
    for (const Case& c : {Case{"a good one, nothing after", true, nullptr, 1}, Case{"a good one, then a channel that does not exist", true, &bad_channel, 1},
                          Case{"a good one, then half a one", true, &half, 1}, Case{"half a one", false, &half, 1}}) {
        Rig r;
        r.s.settings().set_voice_limit(512); r.s.settings().set_same_key_limit(1);
        if (c.before) r.send(good);
        r.send({0x90, 64, 100}); r.blocks(3);
        CHECK(r.sounding(0, 64) == 1);
        if (c.then) r.send(*c.then);
        r.send({0x80, 64, 0});
        for (int i = 0; i < 4000 && r.s.stats().voices; ++i) r.block();
        CHECK(r.s.stats().voices == 0);
        r.send({0x90, 60, 100}); r.block(); r.send({0x90, 60, 100}); r.blocks(2);
        std::printf("  %s: one key pressed twice: %d voice(s)\n", c.name, r.sounding(0, 60));
        CHECK(r.sounding(0, 60) == 1);
    }
}

static void test_sysex_piece()
{
    std::printf("the rest of a System Exclusive message begun before the restart is not handed to the new Sonivox\n");
    Rig r;
    r.send({0xF0, 0x41, 0x10, 0x42});
    r.block();
    CHECK(r.tap.size() == 4);
    r.again();
    r.send({0x12, 0x40, 0x00, 0xF7});
    r.block();
    CHECK(r.tap.empty());
    r.send({0xF0, 0x41, 0x10}); r.send({0x42, 0xF7});   // a whole one in two pieces still goes through
    r.block();
    CHECK(r.tap.size() == 5);
}

static void test_lost_live_release()
{
    std::printf("a live release lost before the restart does not cut the first live note after it\n");
    Rig r;
    while (r.live({0x90, 60, 90})) {}
    for (int i = 0; i < 4000 && r.live({0x80, 60, 0}); ++i) {}
    CHECK(r.s.live_lost_release_.load());
    r.again();
    r.live({0x90, 64, 100});
    r.blocks(3);
    CHECK(r.sounding(0, 64) == 1);
}

static void test_closed()
{
    std::printf("a closed synth shows no voices\n");
    Rig r;
    for (int i = 0; i < 10; ++i) r.send({0x90, static_cast<uint8_t>(50 + i), 90});
    r.blocks(3);
    CHECK(r.s.stats().voices == 10);
    r.s.shutdown();
    CHECK(r.s.stats().voices == 0);
}

static void test_long_count()
{
    std::printf("notes cut off: past 4,294,967,295\n");
    Rig r;
    r.block();
    relief_set_stolen(r.s.eas_, 0x80000000u); r.block();
    relief_set_stolen(r.s.eas_, 0x00000100u); r.block();   // the 32-bit count in Sonivox has gone round
    CHECK(r.s.stats().notes_stolen == 0x100000100ull);
    r.s.reset_statistics(); r.block();
    CHECK(r.s.stats().notes_stolen == 0);
    relief_set_stolen(r.s.eas_, 0x00000105u); r.block();
    CHECK(r.s.stats().notes_stolen == 5);
}

static void test_pool_count()   // judged by what plays, not by the count itself
{
    std::printf("the same key and the hi-hats after 65,535 notes cut by Stops (\"Cut at once\")\n");
    for (int hats : {0, 1}) {
        Rig r;
        r.s.settings().set_voice_limit(512);
        r.s.settings().set_same_key_limit(1);   // a repeated key cuts the note before it
        auto stop = [&] { r.send({0xB0, 123, 0}); r.send({0xB9, 123, 0}); r.blocks(3); };
        auto low = [&] { return relief_counted(r.s.eas_) & 0xFFFF; };
        for (int k = 0; k < 3000 && low() < 65300; ++k) { for (int n = 0; n < 128; ++n) r.send({0x90, static_cast<uint8_t>(n), 90}); r.block(); stop(); }
        for (int k = 0; k < 400 && low() != 0xFFFF; ++k) { r.send({0x90, 70, 90}); r.block(); stop(); }
        std::printf("  counted: %d\n", relief_counted(r.s.eas_));
        CHECK(low() == 0xFFFF);   // else this proves nothing: the next note brings a 16-bit count round to 0
        if (hats) { r.send({0x99, 46, 90}); r.block(); r.send({0x99, 42, 90}); }   // the closed hi-hat ends the open one
        else { r.send({0x90, 60, 90}); r.block(); r.send({0x90, 60, 90}); }
        r.blocks(2);
        const int there = hats ? r.sounding(9, 46) : r.sounding(0, 60);
        std::printf(hats ? "  the open hi-hat after the closed one: %d voice(s)\n" : "  one key pressed twice with \"Voices per key\" 1: %d voice(s)\n", there);
        CHECK(there == (hats ? 0 : 1));
    }
}

static void measure_drop()
{
    for (int waiting : {23000, 370000}) for (int rule : {2, 4}) {   // Drop oldest events, Drop oldest notes
        Rig r(true);
        r.s.settings().set_queue_messages(waiting + 100); r.s.apply_queue_size();
        r.blocks(200);
        r.s.settings().set_queue_rule(rule);
        const uint32_t late = static_cast<uint32_t>(r.clock_us - 1000000);
        int in = 0;
        for (; in < waiting; ++in) { const uint8_t m[3] = {static_cast<uint8_t>(in & 1 ? 0x80 : 0x90), static_cast<uint8_t>(in / 2 % 128), 90}; if (!r.s.queue_.push(late, m, 3)) break; }
        r.s.settings().set_queue_messages(1);
        r.s.apply_queue_size();
        const auto t0 = std::chrono::steady_clock::now();
        r.block();
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        std::printf("rule %d, %6d waiting, size lowered to 1: %llu dropped in one block of %.0f us   [one block of sound: 5805 us]\n", rule, in,
            static_cast<unsigned long long>(r.s.stats().queue_drops[SynthStats::kDropOldest][SynthStats::kAll]), us);
    }
}

static void measure()
{
    for (int want : {1000, 8000, 32000, 65000}) {
        Rig r;
        r.s.settings().set_voice_limit(want); r.s.settings().set_same_key_limit(0); r.s.settings().set_keep_block_on_time(false);
        int left = want;
        for (int round = 0; left > 0; ++round) {
            for (int ch = 0; ch < 16 && left > 0; ++ch) { if (ch == 9) continue; for (int n = 20; n < 100 && left > 0; ++n, --left) r.send({static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(n), static_cast<uint8_t>(1 + (n * 7 + round * 13) % 127)}); }
            r.block();
        }
        for (int round = 0; round < want / 1200 + 1; ++round) {
            for (int ch = 0; ch < 16; ++ch) for (int n = 20; n < 100; ++n) r.send({static_cast<uint8_t>(0x80 | ch), static_cast<uint8_t>(n), 0});
            r.block();
        }
        std::printf("%5d voices asked for, %5u there:", want, r.s.stats().voices);
        for (int k = 0; k < 6; ++k) {
            EAS_I32 fading = 0;
            const auto t0 = std::chrono::steady_clock::now();
            const EAS_I32 shed = r.s.lib_->ShedReleasingVoices(static_cast<EAS_DATA_HANDLE>(r.s.eas_), static_cast<EAS_HANDLE>(r.s.stream_), want / 8, &fading);
            const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            std::printf("  %.0f us (%d of %d)", us, static_cast<int>(shed), static_cast<int>(fading));
        }
        std::printf("   [one block of sound: 5805 us]\n");
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 2 && !std::strcmp(argv[1], "--time")) { measure(); std::printf("RESULT: MEASURED\n"); return 0; }
    if (argc == 2 && !std::strcmp(argv[1], "--time-drop")) { measure_drop(); std::printf("RESULT: MEASURED\n"); return 0; }
    if (argc == 2 && !std::strcmp(argv[1], "--sp-midi")) { show_sp_midi(); std::printf("RESULT: MEASURED\n"); return 0; }
    if (argc != 1) { std::printf("RESULT: ERROR usage: midibn-restart-tests [--time | --time-drop | --sp-midi]\n"); return 2; }
    test_catch_up(); test_budget(); test_cut_rule(); test_behind(); test_room_request(); test_room_request_raised(); test_bad_sp_midi(); test_sp_midi_unmute(); test_sysex_piece(); test_lost_live_release(); test_closed(); test_long_count(); test_pool_count();
    std::printf("RESULT: %s (%d checks, %d failed)\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
