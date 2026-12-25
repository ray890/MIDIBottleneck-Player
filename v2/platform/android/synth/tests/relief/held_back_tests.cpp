// (project decision of 12-24 with "Keep each audio block on time" and the automatic voice limit
// on): the real Sonivox synth on a made-up clock. Mixing a voice and handing over a message cost chosen times, so a dense passage makes
// the synth hold messages back on any PC, always the same way; nothing is played.
//   midibn-held-back-tests                          the checks (made-up dense passages)
//   midibn-held-back-tests SONG.mid FROM TO VOICE_NS MESSAGE_NS LATE_LIMIT_MS [SOUNDFONT.sf2]   measures a song's section, read in place, from FROM to TO seconds
//   midibn-held-back-tests --chords NOTES_A_SECOND CHORDS_A_SECOND VOICE_NS MESSAGE_NS   measures 1.5 s of chords
//   midibn-held-back-tests --lower                  measures, on the real clock, the block in which a limit is lowered to an eighth
// Three rules side by side: "old" (until 24 Dec 2026), "present" (sees only the time used) and "new" (the synth's own).
// Exit code 0 = passed or measured, 1 = a check failed, 2 = could not run (RESULT: ERROR).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>
#include "sv_lib_table.h"
#define private public   // its data is read; the synth is worked only through its public functions
#include "sonivox_synth.h"
#undef private
#include "relief_voices.h"
#include "../../../../../tests/auto_voice_cap_before.h"

using midibn::android::SonivoxSynth;
using midibn::android::SynthStats;

struct Ev { double us; uint8_t m[3]; uint8_t n; };
enum { kOff, kOld, kPresent, kNew };
static const char* const kNames[] = {"no automatic limit", "old rule", "present rule", "repaired rule"};

// keys, user: "Voices per key" (0 = no limit) and "Voice limit". The checks were written for 2 per key, the starting value until 25 Dec 2026.
struct Setup { int keys = 2, user = 65535; double voice_ns = 10000, message_ns = 1000; int late_ms = 0; bool keep = true, relief = true; int queue = 6000; midibn::output::WhenFull full = midibn::output::WhenFull::DropOldest; double tail_s = 0; };
struct Out {
    double voices = 0;    // in use, on average until the burst ends
    int over_limit = 0;   // blocks after which clearly more voices sounded than the limit in force allows
    double slip_ms = 0;   // Wait: how long the song was held back in all
    double worst = 0, median = 0, p95 = 0; uint64_t stolen = 0, dropped = 0, notes = 0; int lowest = 0; double back_s = -1, gap_ms = 0; int lowered = 0;
    std::vector<std::string> line;   // every quarter second
};

static Out play(const std::vector<Ev>& ev, const Setup& u, int rule, const std::vector<uint8_t>* sf2, double burst_end_s)
{
    Out o;
    SonivoxSynth s;
    double clock_us = 1000000;
    int64_t work_ns = 0;
    const int user = u.user;
    std::vector<int32_t> late;
    double voice_sum = 0;
    int voice_blocks = 0;
    s.set_time_source([&] { return static_cast<uint64_t>(clock_us); });
    auto clock = [&] { return work_ns + static_cast<int64_t>(static_cast<double>(s.bytes_rendered_.load()) / 3 * u.message_ns); };
    s.set_handover_clock_for_test(clock);
    s.set_call_time_from_handover_clock_for_test(true);
    s.set_mix_cost_for_test([&] { work_ns += static_cast<int64_t>(200000 + u.voice_ns * s.lib_->StreamActiveVoices(static_cast<EAS_HANDLE>(s.stream_))); });
    s.set_late_tap_for_test(&late);
    s.set_timed_events(true);
    s.set_overload_governor(true);
    auto& c = s.settings();
    c.set_evbuf_intake(1); c.set_evbuf_size(20000); c.set_evbuf_when_full(static_cast<int>(u.full)); c.set_queue_messages(u.queue);
    c.set_keep_block_on_time(u.keep); c.set_overload_relief_on(u.relief); c.set_voice_limit(user); c.set_same_key_limit(u.keys); c.set_auto_voices(rule == kNew);
    c.late_drop_ms.store(u.late_ms); c.set_mono(0); c.set_rate16k(0);
    std::string error;
    if (!s.init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    if (sf2 && !c.dls.load_sf2([sf2](uint64_t at, void* to, size_t n) { if (at > sf2->size() || n > sf2->size() - at) return false; std::memcpy(to, sf2->data() + at, n); return true; }, sf2->size(), "bank", error)) {
        std::printf("RESULT: ERROR the soundfont did not load: %s\n", error.c_str()); std::exit(2); }
    const int frames = s.block_;
    const double period = frames * 1e6 / s.rate_, start = clock_us;
    std::vector<int16_t> buf(static_cast<size_t>(frames) * 2);
    midibn::AutoVoiceCapBefore old_rule(user);
    midibn::AutoVoiceCap present(user);
    int64_t old_busy = 0, old_len = 0;
    int cap = user;
    size_t next = 0, late_at = 0;
    double end = (ev.empty() ? 0 : ev.back().us) + u.tail_s * 1e6;
    double free_at = start;
    int q_low = user, q_voices = 0; double q_late = 0; uint64_t q_drop = 0; int q = 0;
    o.lowest = user;
    s.render(buf.data(), frames);   // anchors the audio clock
    for (int64_t i = 1; (i - 1) * period < end + o.slip_ms * 1000; ++i) {
        const double due = start + i * period, at = std::max(due, free_at);
        if (at - due > 40000) { o.gap_ms = std::max(o.gap_ms, (at - due) / 1000 - 40); }
        const bool waits = u.full == midibn::output::WhenFull::Wait;
        uint64_t room = ~0ull;
        if (waits) { const auto e = s.stats().evbuf; const uint64_t in = e.queued - e.delivered - e.discarded; room = in < 19000 ? 19000 - in : 0; }   // never full: a full buffer would stop this one thread
        for (; next < ev.size() && start + ev[next].us + o.slip_ms * 1000 <= at; ++next) {
            if (room-- == 0) { o.slip_ms = (at - start - ev[next].us) / 1000; break; }
            clock_us = std::max(start + ev[next].us + o.slip_ms * 1000, clock_us); s.push(ev[next].m, ev[next].n); if ((ev[next].m[0] & 0xF0) == 0x90 && ev[next].m[2]) ++o.notes; }
        clock_us = at;
        work_ns += static_cast<int64_t>(at * 1000) - clock();
        if (rule == kOld || rule == kPresent) c.set_voice_limit(cap);
        s.render(buf.data(), frames);
        const int64_t busy = clock() - static_cast<int64_t>(at * 1000), len = static_cast<int64_t>(period * 1000);
        free_at = at + busy / 1000.0;
        const int voices = static_cast<int>(s.voices_.load()), before = cap;
        if (rule == kOld) { old_busy += busy; old_len += len; if (old_len >= 50000000) { cap = old_rule.step(old_busy, old_len, voices, user); old_busy = old_len = 0; } }
        else if (rule == kPresent) cap = present.step(busy, len, voices, user);
        else if (rule == kNew) cap = s.auto_cap_.cap();
        if (cap < before) ++o.lowered;
        o.lowest = std::min(o.lowest, cap);
        const double t = (at - start) / 1e6;
        if (s.lib_ && voices > s.applied_voices_ + s.applied_voices_ / 4 + 200) ++o.over_limit;
        if (clock_us - 1000000 < burst_end_s * 1e6) { voice_sum += voices; ++voice_blocks; o.voices = voice_sum / voice_blocks; }
        if (cap < user) o.back_s = -1; else if (o.back_s < 0) o.back_s = t;
        q_low = std::min(q_low, cap); q_voices = std::max(q_voices, voices);
        for (; late_at < late.size(); ++late_at) q_late = std::max(q_late, late[late_at] / 1000.0);
        const int qn = static_cast<int>(t * 4);
        if (qn != q) {
            uint64_t d = s.queue_dropped_total();
            static std::vector<ReliefVoice> rv(65535);
            int by[4] = {0, 0, 0, 0};
            for (int k = 0, n = relief_voices(s.eas_, rv.data(), 65535); k < n; ++k) ++by[rv[static_cast<size_t>(k)].state];
            char b[240]; std::snprintf(b, sizeof b, "%6.2f s: limit %5d, voices at most %5d, worst late %6.1f ms, not played %7llu; at its end %d sound, %d in release, %d ending, limit in force %d, room %d", q / 4.0, q_low, q_voices, q_late, static_cast<unsigned long long>(d - q_drop), by[RV_OTHER], by[RV_RELEASE], by[RV_MUTING], s.applied_voices_, by[0] + by[1] + by[2] + by[3]);
            o.line.push_back(b); q = qn; q_low = user; q_voices = 0; q_late = 0; q_drop = d;
        }
    }
    const SynthStats st = s.stats();
    o.stolen = st.notes_stolen; o.dropped = s.queue_dropped_total() + st.evbuf.dropped;
    o.back_s = o.back_s < 0 ? 999 : o.lowest == user ? 0 : std::max(0.0, o.back_s - burst_end_s);   // 999: not by the end
    std::sort(late.begin(), late.end());
    if (!late.empty()) { o.worst = late.back() / 1000.0; o.median = late[late.size() / 2] / 1000.0; o.p95 = late[late.size() * 95 / 100] / 1000.0; }
    s.shutdown();
    return o;
}

static void show(const char* what, const Out& o)
{
    std::printf("  %-20s worst %6.1f ms, 95 %% under %6.1f, middle %5.1f; stolen %7llu, not played %8llu; lowest limit %5d, lowered %2d, back to full %5.1f s after; gap %.0f ms, song held back %.0f ms\n", what, o.worst, o.p95, o.median,
        static_cast<unsigned long long>(o.stolen), static_cast<unsigned long long>(o.dropped), o.lowest, o.lowered, o.back_s, o.gap_ms, o.slip_ms);
}

// Notes of 0.25 s, light (60 a second) but for `on_s` seconds from 1 s on (`rate` a second).
// `chords` a second: the heavy notes start together, that many times a second (0 = evenly).
static std::vector<Ev> passage(double rate, double on_s, double total_s, double held_s = 0.25, double chords = 0)
{
    std::vector<Ev> v;
    int k = 0;
    for (double at = 0; at < total_s;) {
        const bool heavy = at >= 1 && at < 1 + on_s;
        const double t = heavy && chords > 0 ? std::floor(at * chords) / chords : at;
        const uint8_t ch = static_cast<uint8_t>((k / 88) % 9), note = static_cast<uint8_t>(20 + (k * 37) % 88);
        v.push_back({t * 1e6, {static_cast<uint8_t>(0x90 | ch), note, 90}, 3});
        v.push_back({(t + held_s) * 1e6, {static_cast<uint8_t>(0x80 | ch), note, 0}, 3});
        ++k; at += 1 / (heavy ? rate : 60);
    }
    std::stable_sort(v.begin(), v.end(), [](const Ev& a, const Ev& b) { return a.us < b.us; });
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
        if (std::memcmp(&b[p], "MTrk", 4) == 0) while (q < e) {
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
        out.push_back({std::max(0.0, us - from * 1e6), {x.m[0], x.m[1], x.m[2]}, x.n});
    }
    return !out.empty();
}

// The real time of the block in which the limit goes from none to an eighth of the sounding voices, against the block before it.
static void lower_time(int notes)
{
    SonivoxSynth s;
    double clock_us = 1000000;
    s.set_time_source([&] { return static_cast<uint64_t>(clock_us); });
    s.set_behind_for_test(0); s.set_overload_governor(false); s.set_timed_events(false);
    auto& c = s.settings();
    c.set_evbuf_intake(1); c.set_evbuf_size(20000); c.set_keep_block_on_time(false); c.set_overload_relief_on(false); c.set_auto_voices(false);
    c.set_voice_limit(65535); c.set_same_key_limit(0); c.set_mono(0); c.set_rate16k(0);
    std::string error;
    if (!s.init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    std::vector<int16_t> buf(static_cast<size_t>(s.block_) * 2);
    auto block = [&] { const auto t0 = std::chrono::steady_clock::now(); s.render(buf.data(), s.block_); clock_us += s.block_ * 1e6 / s.rate_; return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    for (int ch = 0; ch < 16; ++ch) { const uint8_t m[2] = {static_cast<uint8_t>(0xC0 | ch), 16}; s.push(m, 2); }   // an organ: its notes hold
    for (int k = 0; k < notes; ++k) {
        const int ch = k % 15; const uint8_t m[3] = {static_cast<uint8_t>(0x90 | (ch >= 9 ? ch + 1 : ch)), static_cast<uint8_t>(30 + (k / 15) % 70), 90};
        s.push(m, 3);
        if (k % 1000 == 999) block();
    }
    for (int k = 0; k < 30; ++k) block();
    double usual = 0; for (int k = 0; k < 10; ++k) usual = std::max(usual, block());
    const int voices = static_cast<int>(s.voices_.load());
    c.set_voice_limit(std::max(1, voices / 8));
    const double cut = block(), after = block();
    std::printf("  %6d voices: a block takes at most %.2f ms; the one that lowers the limit to %d takes %.2f ms, the next %.2f ms; then %d voices\n", voices, usual, std::max(1, voices / 8), cut, after, static_cast<int>(s.voices_.load()));
    s.shutdown();
}

// The engine alone: 2,000 held notes, Sonivox told that it is behind, the limit lowered to 500, and notes arriving in the same block and after
// it. Returns the voices in use three blocks later: about the limit. Before 24 Dec 2026 the new notes took over the voices that were just
// being ended, so those went on sounding and all 2,000 stayed in use.
static int voices_after_lowering(int rule)
{
    SonivoxSynth s;
    double clock_us = 1000000;
    s.set_time_source([&] { return static_cast<uint64_t>(clock_us); });
    s.set_behind_for_test(1); s.set_overload_governor(false); s.set_timed_events(false);
    auto& c = s.settings();
    c.set_evbuf_intake(1); c.set_evbuf_size(20000); c.set_keep_block_on_time(false); c.set_overload_relief_on(false); c.set_auto_voices(false);
    c.set_voice_limit(65535); c.set_same_key_limit(0); c.set_mono(0); c.set_rate16k(0); c.set_steal_rule(rule);
    std::string error;
    if (!s.init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    std::vector<int16_t> buf(static_cast<size_t>(s.block_) * 2);
    int k = 0;
    auto notes = [&](int n) { for (; n > 0; --n, ++k) { const int ch = k % 15; const uint8_t m[3] = {static_cast<uint8_t>(0x90 | (ch >= 9 ? ch + 1 : ch)), static_cast<uint8_t>(30 + (k / 15) % 70), 90}; s.push(m, 3); } };
    auto block = [&] { s.render(buf.data(), s.block_); clock_us += s.block_ * 1e6 / s.rate_; };
    for (int ch = 0; ch < 16; ++ch) { const uint8_t m[2] = {static_cast<uint8_t>(0xC0 | ch), 16}; s.push(m, 2); }   // an organ: its notes hold
    notes(1000); block(); notes(1000); block(); block();
    const int before = static_cast<int>(s.voices_.load());
    if (before < 2000) { std::printf("RESULT: ERROR only %d voices sound\n", before); std::exit(2); }
    c.set_voice_limit(500);
    for (int b = 0; b < 4; ++b) { notes(1600); block(); }
    const int after = static_cast<int>(s.voices_.load());
    std::printf("the engine alone, voice-cutting rule %d: %d voices, limit lowered to 500 while behind: %d voices four blocks later\n", rule, before, after);
    s.shutdown();
    return after;
}

static int g_checks = 0, g_failures = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_failures; std::printf("  FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 4096);
    if (argc == 2 && !std::strcmp(argv[1], "--lower")) { for (int n : {1000, 2500, 5000, 10000, 20000}) lower_time(n); std::printf("RESULT: MEASURED\n"); return 0; }
    if (argc == 6 && !std::strcmp(argv[1], "--chords")) {
        Setup u; u.voice_ns = std::atof(argv[4]); u.message_ns = std::atof(argv[5]);
        const std::vector<Ev> ev = passage(std::atof(argv[2]), 1.5, 6.5, 0.25, std::atof(argv[3]));
        for (int r = kPresent; r <= kNew; ++r) { const Out o = play(ev, u, r, nullptr, 2.5); show(kNames[r], o); std::printf("  blocks with far more voices than the limit: %d\n", o.over_limit); }
        std::printf("RESULT: MEASURED\n");
        return 0;
    }
    if (argc != 1 && argc != 7 && argc != 8) { std::printf("RESULT: ERROR usage: midibn-held-back-tests [SONG.mid FROM TO VOICE_NS MESSAGE_NS LATE_LIMIT_MS [SOUNDFONT.sf2]]\n"); return 2; }
    if (argc > 1) {
        std::vector<Ev> ev;
        Setup u; u.voice_ns = std::atof(argv[4]); u.message_ns = std::atof(argv[5]); u.late_ms = std::atoi(argv[6]);
        if (!section(argv[1], std::atof(argv[2]), std::atof(argv[3]), ev)) { std::printf("RESULT: ERROR no such song or no events there\n"); return 2; }
        std::vector<uint8_t> sf2;
        if (argc == 8) { std::ifstream f(argv[7], std::ios::binary); sf2.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); if (sf2.empty()) { std::printf("RESULT: ERROR no soundfont\n"); return 2; } }
        if (std::getenv("HB_FULL")) u.full = static_cast<midibn::output::WhenFull>(std::atoi(std::getenv("HB_FULL")));   // 0 to 4
        const double burst_end = std::getenv("HB_END") ? std::atof(std::getenv("HB_END")) : 0;
        std::printf("%zu messages; a voice %g ns a block, a message %g ns, lateness limit %d ms\n", ev.size(), u.voice_ns, u.message_ns, u.late_ms);
        const char* only = std::getenv("HB_RULES");
        for (int r = kOff; r <= kNew; ++r) {
            if (only && !std::strchr(only, '0' + r)) continue;
            const Out o = play(ev, u, r, sf2.empty() ? nullptr : &sf2, burst_end);
            show(kNames[r], o);
            if (std::getenv("HB_LINES")) for (const std::string& l : o.line) std::printf("      %s\n", l.c_str());
        }
        std::printf("RESULT: MEASURED\n");
        return 0;
    }
    for (int rule = 0; rule < 4; ++rule) { const int left = voices_after_lowering(rule); CHECK(left >= 400 && left <= 1000); }
    struct Case { const char* what; double rate, on_s, voice_ns, message_ns; int late_ms; bool flood, quiet; };
    const Case cases[] = {
        {"costly voices, 2 s of 8,000 notes a second", 8000, 2, 6000, 1000, 0, false, false},
        {"the same with the 10 ms lateness limit", 8000, 2, 6000, 1000, 10, false, false},
        {"a short burst, 0.3 s of 20,000 notes a second", 20000, 0.3, 6000, 1000, 0, false, false},
        {"costly voices and many messages, 1.5 s of 120,000 notes a second", 120000, 1.5, 6000, 100, 0, false, false},
        {"a flood of messages, 2 s of 600,000 notes a second", 600000, 2, 1500, 1000, 0, true, false},
        {"nothing held back: 2 s of 1,500 notes a second", 1500, 2, 6000, 1000, 0, false, true},
    };
    for (double cost : {1.0, 1.15}) for (const Case& k : cases) {
        Setup u; u.voice_ns = k.voice_ns * cost; u.message_ns = k.message_ns * cost; u.late_ms = k.late_ms;
        const std::vector<Ev> ev = passage(k.rate, k.on_s, 1 + k.on_s + 4);
        const Out a = play(ev, u, kPresent, nullptr, 1 + k.on_s), b = play(ev, u, kNew, nullptr, 1 + k.on_s);
        std::printf("%s%s\n", k.what, cost > 1 ? ", every cost 15 % higher" : "");
        show(kNames[kPresent], a); show(kNames[kNew], b);
        if (std::getenv("HB_LINES")) for (const std::string& l : b.line) std::printf("      %s\n", l.c_str());
        CHECK(b.gap_ms == 0);
        std::printf("  blocks with far more voices than the limit: %d\n", b.over_limit);
        CHECK(b.over_limit <= 2);   // the voices follow a lowered limit at once
        CHECK(b.back_s <= 2);
        if (k.quiet) { CHECK(b.lowered == 0 && a.lowered == 0 && b.dropped == 0 && a.worst == b.worst); continue; }
        if (k.flood) { CHECK(b.lowest >= 1000); CHECK(b.dropped <= a.dropped); continue; }   // the messages alone fill the time: the voices keep their share
        CHECK(b.worst <= 60 && (k.late_ms || b.worst * 2 <= a.worst || (k.rate > 100000 && b.worst < a.worst)));   // (that case is about the engine, whose repair helps both rules)
        CHECK(b.dropped * 3 <= a.dropped || b.dropped == 0);
    }
    // The starting value since 25 Dec 2026, no limit of voices per key: printed, not judged. In the flood the repaired rule does not play more
    // messages than the one before when the voice limit is far above what the load allows.
    for (int user : {65535, 1024, 512}) for (int flood = 0; flood < 2; ++flood) {
        Setup u; u.keys = 0; u.user = user; u.voice_ns = flood ? 1500 : 6000; u.message_ns = flood ? 1000 : 100;
        const std::vector<Ev> ev = passage(flood ? 600000 : 120000, 2, 7);
        const Out a = play(ev, u, kPresent, nullptr, 3), b = play(ev, u, kNew, nullptr, 3);
        std::printf("no limit of voices per key, voice limit %d, 2 s of %s notes a second (compared, not judged)\n", user, flood ? "600,000" : "120,000");
        show(kNames[kPresent], a); show(kNames[kNew], b);
        std::printf("  voices in use until the burst ends: %.0f before, %.0f now\n", a.voices, b.voices);
    }
    std::printf("RESULT: %s (%d checks, %d failed)\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
