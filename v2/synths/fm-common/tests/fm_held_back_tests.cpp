// does the FM synth play late, or drop, what a dense passage sends while the "Automatic voice limit" is on? The real FM engine
// and the real sound callback (FmCore::render) on a made-up clock: making a voice and giving a message to the engine cost chosen times, and
// the sound output is a queue that plays in real time, so every run is the same on any PC and nothing is played.
//   midibn-fm-held-back-tests                       made-up dense passages, measured only (no checks yet: see the hand-over of an earlier change)
//   midibn-fm-held-back-tests --real VOICES         this PC's own cost of a voice and of a message (measured, for choosing the costs)
//   midibn-fm-held-back-tests SONG.mid FROM TO VOICES VOICE_NS MESSAGE_NS   a song's section, read in place; VOICE_NS for 1 ms of sound
// Built twice: midibn-fm-held-back-before-tests has the rule from before 24 Dec 2026 (FM_RULE_BEFORE) and only measures.
// Exit code 0 = measured, 2 = could not run (RESULT: ERROR).
#include <algorithm>
#include <atomic>
#include <chrono>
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
#include "../../../tests/auto_voice_cap_before.h"
#include "fmsynth.h"
#include "fm_voice_keep.h"

static double g_t = 0;                       // the made-up clock, seconds
static double g_voice_ns = 0, g_message_ns = 0;   // a voice for 1 ms of sound; a message
static bool g_real = false; static double g_real_event = 0, g_real_render = 0; static uint64_t g_events = 0;
static std::function<void()> g_given;        // before each message given to the engine
static unsigned g_rate = 44100;

static double real_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static int counted_event(uint8_t s, uint8_t a, uint8_t b, uint32_t at)
{
    if (g_given) g_given();
    g_t += g_message_ns * 1e-9;
    if (!g_real) return fmsynth_event(s, a, b, at);
    const double t0 = real_s(); const int r = fmsynth_event(s, a, b, at); g_real_event += real_s() - t0; ++g_events; return r;
}
static void counted_render(int16_t* out, uint32_t n, uint32_t gain)
{
    const double t0 = g_real ? real_s() : 0;
    fmsynth_render_s16_gain(out, n, gain);
    if (g_real) g_real_render += real_s() - t0;
    g_t += midibn_fm_pool_active() * g_voice_ns * 1e-9 * (1000.0 * n / g_rate);
}
#ifdef FM_RULE_BEFORE
namespace midibn { struct CapBefore : AutoVoiceCapBefore {
    typedef AutoVoiceCap::Held Held;
    CapBefore() : AutoVoiceCapBefore(1) {}
    int step(int64_t b, int64_t l, int v, int u) { return AutoVoiceCapBefore::step(b, l, v, u); }
    int step(int64_t b, int64_t l, int v, int u, const Held&) { return AutoVoiceCapBefore::step(b, l, v, u); }
}; }
#define AutoVoiceCap CapBefore
#define midibn_fm_pool_shed(cap, most) ((void)0)
#endif
#define fmsynth_event counted_event
#define fmsynth_render_s16_gain counted_render
#define private public
#define protected public
#include "../fm_core.cpp"
#undef private
#undef protected
#undef fmsynth_event
#undef fmsynth_render_s16_gain

using namespace midibn::synths;

struct Ev { double s; uint8_t m[3]; uint8_t n; };
struct Out { double worst = 0, p95 = 0, median = 0, gap_ms = 0, voices = 0, back_s = 0; uint64_t notplayed = 0; int lowest = 0, lowered = 0; size_t given = 0; std::vector<std::string> line; };
struct Device { double queue_ms, piece_ms; bool reads_fill; };   // reads_fill: Windows; the others always report the queue less one piece

struct Fm : FmCore {
    double dry_at = 0, queue_s = 0.06, piece_s = 0.01; bool reads_fill = true;
    uint64_t dropped = 0;
    double now_frames() const override { return g_t * kClockHz; }
    bool load_ticks(int64_t& t) const override { t = static_cast<int64_t>(g_t * 1e9); return true; }
    int64_t load_ticks_per_s() const override { return 1000000000; }
    uint32_t thread_tag() const override { return 1; }
    void sleep_ms(unsigned) override {}
    bool start_sink(std::string&, std::string&) override { return true; }
    void stop_sink() override {}
    double sink_queued_frames() override { return std::max(0.0, reads_fill ? dry_at - g_t : queue_s - piece_s) * rate_.load(); }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t n) override { dropped += n; }
    uint64_t dropped_count() const override { return dropped; }
    void reset_output_counters() override { dropped = 0; }
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override { fm_close(); }
};

static Out play(const std::vector<Ev>& ev, const Device& d, int voices, bool automatic, int when_full, double from_s, double to_s)
{
    Out o;
    Fm s;
    g_t = 10; g_given = nullptr;
    s.test_cheap_off_ = true; s.wf_override_ = true; s.set_when_full(when_full);
    s.wait_backlog_ = INT64_MAX / 4;   // one thread here: the sender never waits
    s.put_setting(0x0400, voices); s.put_setting(0x0401, automatic ? 1 : 0);
    s.piece_s = d.piece_ms / 1000; s.queue_s = d.queue_ms / 1000; s.reads_fill = d.reads_fill;
    std::string e, det;
    if (s.fm_open(e, det) != 0) { std::printf("RESULT: ERROR the engine did not start: %s\n", e.c_str()); std::exit(2); }
    g_rate = s.rate_.load();
    const uint32_t frames = static_cast<uint32_t>(s.piece_s * g_rate + 0.5);
    const double piece = static_cast<double>(frames) / g_rate;
    std::vector<int16_t> buf(frames * 2);
    s.dry_at = g_t;
    for (int i = 0; i < 100; ++i) { g_t = std::max(g_t, s.dry_at - (s.queue_s - piece)); s.render(buf.data(), frames); s.dry_at = std::max(s.dry_at, g_t) + piece; }   // the engine's start
    const double start = g_t;
    const uint64_t dropped0 = s.dropped;
    uint64_t given = 0, made = 0;
    struct Give { size_t at; double offset; };
    std::vector<Give> now;
    std::vector<double> late(ev.size(), -1e9);
    g_given = [&] { now.push_back({static_cast<size_t>(given + s.dropped - dropped0), static_cast<double>(s.frames_.load() - made) / g_rate}); ++given; };
    size_t next = 0; int cap = voices; double vsum = 0; uint64_t vn = 0; double last_low = 0;
    o.lowest = voices;
    int q = 0, q_low = voices, q_voices = 0; double q_late = 0; uint64_t q_drop = dropped0;
    const double end = start + (ev.empty() ? 0 : ev.back().s) + 0.5;
    while (g_t < end || s.waiting_now() > 0) {
        const double at = std::max(g_t, s.dry_at - (s.queue_s - piece));
        for (; next < ev.size() && start + ev[next].s <= at; ++next) { g_t = start + ev[next].s; if (!s.fm_deliver(ev[next].m, ev[next].n)) { std::printf("RESULT: ERROR a message was refused\n"); std::exit(2); } }
        g_t = at;
        now.clear(); made = s.frames_.load();
        s.render(buf.data(), frames);
        if (g_t > s.dry_at) { o.gap_ms += (g_t - s.dry_at) * 1000; s.dry_at = g_t; }
        for (const Give& g : now) if (g.at < ev.size()) { late[g.at] = (s.dry_at + g.offset - start - ev[g.at].s) * 1000; q_late = std::max(q_late, late[g.at]); }
        s.dry_at += piece;
        const int c = automatic ? s.auto_cap_.cap() : voices, v = static_cast<int>(midibn_fm_pool_active());
        if (c < cap) ++o.lowered;
        cap = c; o.lowest = std::min(o.lowest, c);
        const double t = at - start;
        if (c < voices) last_low = t;
        if (t >= from_s && t < to_s) { vsum += v; ++vn; }
        q_low = std::min(q_low, c); q_voices = std::max(q_voices, v);
        if (static_cast<int>(t * 4) != q) {
            char b[200]; std::snprintf(b, sizeof b, "%6.2f s: limit %5d, voices at most %5d, worst late %6.1f ms, not played %7llu, waiting %lld, gaps so far %.0f ms", q / 4.0, q_low, q_voices, q_late, static_cast<unsigned long long>(s.dropped - q_drop), static_cast<long long>(s.waiting_now()), o.gap_ms);
            o.line.push_back(b); q = static_cast<int>(t * 4); q_low = voices; q_voices = 0; q_late = 0; q_drop = s.dropped;
        }
        if (t > end - start + 60) break;
    }
    o.notplayed = s.dropped - dropped0; o.back_s = std::max(0.0, last_low - to_s); o.voices = vn ? vsum / vn : 0;
    if (given + o.notplayed != ev.size()) std::printf("  NOTE: %llu given + %llu dropped of %zu messages: the lateness of single messages is not exact\n", static_cast<unsigned long long>(given), static_cast<unsigned long long>(o.notplayed), ev.size());
    std::vector<double> l;
    for (double x : late) if (x > -1e8) l.push_back(x);
    std::sort(l.begin(), l.end());
    o.given = l.size();
    if (!l.empty()) { const double z = d.queue_ms; o.worst = l.back() - z; o.p95 = l[l.size() * 95 / 100] - z; o.median = l[l.size() / 2] - z; }   // against the sound buffer's own delay
    g_given = nullptr;
    s.fm_close();
    return o;
}

static void show(const char* what, const Out& o)
{
    std::printf("  %-14s late: worst %7.1f ms, 95 %% under %6.1f, middle %6.1f; not played %7llu; lowest limit %5d, lowered %2d; voices %6.1f on average; low until %4.1f s after; gaps %5.0f ms\n", what, o.worst, o.p95, o.median,
        static_cast<unsigned long long>(o.notplayed), o.lowest, o.lowered, o.voices, o.back_s, o.gap_ms);
    if (std::getenv("HB_LINES")) for (const std::string& l : o.line) std::printf("      %s\n", l.c_str());
}

// Notes of 0.25 s, light (40 a second) but for `on_s` seconds from 1 s on (`rate` a second).
static std::vector<Ev> passage(double rate, double on_s, double total_s)
{
    std::vector<Ev> v;
    int k = 0;
    for (double t = 0; t < total_s;) {
        const bool heavy = t >= 1 && t < 1 + on_s;
        const uint8_t ch = static_cast<uint8_t>((k / 88) % 9), note = static_cast<uint8_t>(20 + (k * 37) % 88);
        v.push_back({t, {static_cast<uint8_t>(0x90 | ch), note, 90}, 3});
        v.push_back({t + 0.25, {static_cast<uint8_t>(0x80 | ch), note, 0}, 3});
        ++k; t += 1 / (heavy ? rate : 40);
    }
    std::stable_sort(v.begin(), v.end(), [](const Ev& a, const Ev& b) { return a.s < b.s; });
    return v;
}

static uint32_t be(const std::vector<uint8_t>& b, size_t p, int n) { uint32_t r = 0; for (int i = 0; i < n; ++i) r = r << 8 | (p + i < b.size() ? b[p + i] : 0); return r; }

static bool section(const char* path, double from, double to, std::vector<Ev>& out)
{
    std::ifstream f(path, std::ios::binary);
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 22 || std::memcmp(b.data(), "MThd", 4) != 0) return false;
    struct T { uint32_t tick; uint8_t m[3], n; uint32_t tempo; };
    std::vector<T> all;
    const uint32_t div = be(b, 12, 2);
    for (size_t p = 8 + be(b, 4, 4); p + 8 <= b.size();) {
        const size_t e = std::min(b.size(), p + 8 + be(b, p + 4, 4));
        size_t q = p + 8;
        auto var = [&] { uint32_t r = 0; while (q < e) { const uint8_t c = b[q++]; r = r << 7 | (c & 127); if (!(c & 128)) break; } return r; };
        uint32_t t = 0; uint8_t st = 0;
        if (std::memcmp(&b[p], "MTrk", 4) == 0) while (q + 3 < e) {
            t += var();
            uint8_t c = b[q];
            if (c & 128) { ++q; if (c < 240) st = c; } else c = st;
            if (c == 255) { const uint8_t ty = b[q++]; const uint32_t n = var(); if (ty == 81) all.push_back({t, {0, 0, 0}, 0, be(b, q, 3)}); q += n; if (ty == 47) break; }
            else if (c >= 240) { const uint32_t n = var(); q += n; }
            else { const int n = (c >> 4) == 12 || (c >> 4) == 13 ? 1 : 2; all.push_back({t, {c, b[q], static_cast<uint8_t>(n == 2 ? b[q + 1] : 0)}, static_cast<uint8_t>(n + 1), 0}); q += n; }
        }
        p = e;
    }
    std::stable_sort(all.begin(), all.end(), [](const T& x, const T& y) { return x.tick < y.tick; });
    double us = 0, tempo = 500000; uint32_t last = 0;
    for (const T& x : all) {
        us += (x.tick - last) * tempo / div; last = x.tick;
        if (!x.n) { tempo = x.tempo; continue; }
        if (us >= to * 1e6) break;
        const bool note = (x.m[0] >> 5) == 4;
        if (us < from * 1e6 && note) continue;
        out.push_back({std::max(0.0, us / 1e6 - from), {x.m[0], x.m[1], x.m[2]}, x.n});
    }
    return !out.empty();
}


int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 4096);
#ifdef FM_RULE_BEFORE
    const char* const on = "earlier rule";
#else
    const char* const on = "limit on";
#endif
    const Device devices[] = {{60, 10, true}, {60, 5, false}, {20, 5, true}, {20, 5, false}};
    const char* const names[] = {"60 ms buffer (Windows)", "60 ms buffer (Android, Linux)", "20 ms buffer (Windows)", "20 ms buffer (Android, Linux)"};
    if (argc == 3 && !std::strcmp(argv[1], "--real")) {
        const int voices = std::atoi(argv[2]);
        g_real = true;
        const std::vector<Ev> ev = passage(voices * 8.0, 2, 3.2);
        const Out o = play(ev, devices[0], voices, false, 2, 1.2, 3);
        std::printf("%d voices allowed, %.0f sounding on average in the dense part: a message %.0f ns; all sound made %.0f ms for %.1f s, about %.0f ns a voice for 1 ms\n", voices, o.voices, g_real_event / g_events * 1e9, g_real_render * 1000, 3.7, o.voices > 0 ? g_real_render * 1e9 / (2100 * o.voices) : 0);
        std::printf("RESULT: MEASURED\n");
        return 0;
    }
    if (argc == 7) {
        std::vector<Ev> ev;
        const double from = std::atof(argv[2]), to = std::atof(argv[3]);
        if (!section(argv[1], from, to, ev)) { std::printf("RESULT: ERROR no such song or no events there\n"); return 2; }
        const int voices = std::atoi(argv[4]); g_voice_ns = std::atof(argv[5]); g_message_ns = std::atof(argv[6]);
        std::printf("%zu messages; at most %d voices, a voice %g ns for 1 ms of sound, a message %g ns\n", ev.size(), voices, g_voice_ns, g_message_ns);
        for (int k = 0; k < 4; ++k) for (int wf : {2, 1}) {
            std::printf("%s, %s\n", names[k], wf == 2 ? "Drop oldest" : "Wait");
#ifndef FM_RULE_BEFORE
            show("limit off", play(ev, devices[k], voices, false, wf, 0, to - from));
#endif
            show(on, play(ev, devices[k], voices, true, wf, 0, to - from));
        }
        std::printf("RESULT: MEASURED\n");
        return 0;
    }
    if (argc != 1) { std::printf("RESULT: ERROR usage: midibn-fm-held-back-tests [--real VOICES | SONG.mid FROM TO VOICES VOICE_NS MESSAGE_NS]\n"); return 2; }
    // voices %: of the time, with every allowed voice sounding; messages %: of the time, in the dense part
    struct Case { const char* what; int voices; double rate, on_s, voices_pct, messages_pct; };
    const Case cases[] = {
        {"costly voices, few messages", 64, 600, 2, 160, 1},
        {"costly voices, some messages", 256, 4000, 2, 95, 25},
        {"voices and messages alike", 256, 8000, 2, 65, 65},
        {"many voices, many messages", 1000, 20000, 2, 150, 40},
        {"a short burst", 1000, 20000, 0.3, 90, 40},
        {"a flood of messages", 256, 50000, 2, 50, 200},
        {"it all fits", 256, 4000, 2, 50, 10},
    };
    for (double cost : {1.0, 1.15}) for (const Case& k : cases) for (int dev = 0; dev < 4; ++dev) for (int wf : {2, 1}) {
        g_voice_ns = k.voices_pct * cost * 1e4 / k.voices;
        g_message_ns = k.messages_pct * cost * 1e7 / (2 * k.rate);
        const std::vector<Ev> ev = passage(k.rate, k.on_s, 1 + k.on_s + 3);
        std::printf("%s: %d voices = %.0f %% of the time, messages %.0f %%; %s, %s\n", k.what, k.voices, k.voices_pct * cost, k.messages_pct * cost, names[dev], wf == 2 ? "Drop oldest" : "Wait");
        const Out b = play(ev, devices[dev], k.voices, true, wf, 1, 1 + k.on_s);
#ifndef FM_RULE_BEFORE
        const Out a = play(ev, devices[dev], k.voices, false, wf, 1, 1 + k.on_s);
        show("limit off", a);
#endif
        show(on, b);
    }
    std::printf("RESULT: MEASURED\n");
    return 0;
}
