// (project decision of 12-24): the real Sonivox synth replays a song's section with "-5 s" jumps on a made-up clock; nothing is played. One line per block says how
// loud its sound is and what the synth did. hole_find.js finds the holes in it.
//   midibn-hole-replay SONG.mid BANK.sf2|- OUT.csv START_S RUNS_S VOICE_NS MESSAGE_NS RELIEF AUTO RESERVE_MS
// RUNS_S: how long each run plays before the next jump, for example 5,5,4.6: after each but the last the place goes back 5 s (not before START_S).
// VOICE_NS 0 with AUTO 0: the reference, everything the song asks for. BANK "-": the built-in sounds. The song is read in place.
// HR_LIMIT=n "Voice limit" (65535), HR_KEYS=n "Voices per key" (0 = no limit), HR_LATE=ms "Lateness limit" (0 = none).
// HR_SEED=n (not 0): every block costs up to 15 % more or less, one in 50 up to 2 ms more, and the jumps come up to 20 ms later; the same n gives the same.
//   the song "made-up": 600,000 short notes a second from 1 s to 3 s; then a verdict: while the synth is behind, in no more than 2 blocks may most
// voices in use be cut ones whose new note has yet to start (before an earlier change: hundreds of blocks, next to no sound). HR_RULE=0 to 3: "Voice cutting".
// Exit code 0 = measured or passed, 1 = the made-up song failed, 2 = could not run (RESULT: ERROR).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include "sv_lib_table.h"
#define private public   // its data is read; the synth is worked only through its public functions
#include "sonivox_synth.h"
#undef private
#include "playhead_gap_counter.h"
#include "hole_look.h"

using midibn::android::SonivoxSynth;
using midibn::android::SynthStats;

struct Ev { double us; uint8_t m[3]; uint8_t n; };
#include "song_section.h"   // section()

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 4096);
    if (argc != 11) { std::printf("RESULT: ERROR usage: midibn-hole-replay SONG.mid BANK.sf2|- OUT.csv START_S RUNS_S VOICE_NS MESSAGE_NS RELIEF AUTO RESERVE_MS\n"); return 2; }
    const double start_s = std::atof(argv[4]), voice_ns = std::atof(argv[6]), message_ns = std::atof(argv[7]), reserve_us = std::atof(argv[10]) * 1000;
    const bool relief = std::atoi(argv[8]) != 0, autocap = std::atoi(argv[9]) != 0;
    std::vector<double> runs;
    for (const char* p = argv[5]; *p;) { char* e = nullptr; const double v = std::strtod(p, &e); if (e == p || v <= 0) { std::printf("RESULT: ERROR runs\n"); return 2; } runs.push_back(v); p = *e == ',' ? e + 1 : e; }
    if (runs.empty()) { std::printf("RESULT: ERROR no runs\n"); return 2; }

    // the song's messages from START_S on, and the state messages before each place (as the player sends them after a jump)
    double most_s = start_s, pos = start_s;
    std::vector<double> begin_s;
    for (double r : runs) { begin_s.push_back(pos); most_s = std::max(most_s, pos + r); pos = std::max(start_s, pos + r - 5); }
    uint32_t seed = std::getenv("HR_SEED") ? static_cast<uint32_t>(std::strtoul(std::getenv("HR_SEED"), nullptr, 10)) * 2654435761u : 0;
    auto chance = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed / 4294967296.0; };   // 0 to 1; 0 always without a seed
    if (seed) for (double& r : runs) r += chance() * 0.02;
    std::vector<Ev> all;
    const bool made_up = !std::strcmp(argv[1], "made-up");
    if (made_up) for (int k = 0; k < 1200000; ++k) {
        const double at = 1e6 + k / 0.6; const uint8_t ch = static_cast<uint8_t>((k / 88) % 9), note = static_cast<uint8_t>(20 + (k * 37) % 88);
        all.push_back({at, {static_cast<uint8_t>(0x90 | ch), note, 90}, 3}); all.push_back({at + 100000, {static_cast<uint8_t>(0x80 | ch), note, 0}, 3});
    }
    std::stable_sort(all.begin(), all.end(), [](const Ev& a, const Ev& b) { return a.us < b.us; });
    if (!made_up && !section(argv[1], 0, most_s, all)) { std::printf("RESULT: ERROR no such song or no events there\n"); return 2; }
    struct Item { double us; int what; uint8_t m[3]; uint8_t n; };   // what: 0 a message, 1 a jump (everything waiting is thrown away)
    std::vector<Item> play;
    double wall = 0;
    size_t notes = 0;
    for (size_t r = 0; r < runs.size(); ++r) {
        if (r) {
            play.push_back({wall, 1, {0, 0, 0}, 0});
            for (int ch = 0; ch < 16; ++ch) { play.push_back({wall, 0, {static_cast<uint8_t>(0xB0 | ch), 64, 0}, 3}); play.push_back({wall, 0, {static_cast<uint8_t>(0xB0 | ch), 123, 0}, 3}); }
        }
        std::map<int, Ev> state;
        const double from = begin_s[r] * 1e6, to = from + runs[r] * 1e6;
        for (const Ev& e : all) {
            const int kind = e.m[0] >> 4;
            if (e.us < from) { if (kind > 10 && kind != 13) state[(e.m[0] << 8) | (kind == 11 ? e.m[1] : 0)] = e; continue; }
            for (auto& k : state) play.push_back({wall, 0, {k.second.m[0], k.second.m[1], k.second.m[2]}, k.second.n});
            state.clear();
            if (e.us >= to) break;
            play.push_back({wall + e.us - from, 0, {e.m[0], e.m[1], e.m[2]}, e.n});
            if (kind == 9 && e.m[2]) ++notes;
        }
        wall += runs[r] * 1e6;
    }

    SonivoxSynth s;
    double clock_us = 1000000;
    int64_t work_ns = 0;
    int before_mix = 0;
    s.set_time_source([&] { return static_cast<uint64_t>(clock_us); });
    auto clock = [&] { return work_ns + static_cast<int64_t>(static_cast<double>(s.bytes_rendered_.load()) / 3 * message_ns); };
    s.set_handover_clock_for_test(clock);
    s.set_call_time_from_handover_clock_for_test(true);
    // a voice that ends in a block was still mixed in it, so the larger of the counts before and after it is paid
    s.set_mix_cost_for_test([&] { const int now = static_cast<int>(s.lib_->StreamActiveVoices(static_cast<EAS_HANDLE>(s.stream_)));
        double ns = (voice_ns > 0 ? 200000 : 0) + voice_ns * std::max(now, before_mix); if (seed) { ns *= 0.85 + 0.3 * chance(); if (chance() < 0.02) ns += 2e6 * chance(); } work_ns += static_cast<int64_t>(ns); before_mix = now; });
    std::vector<int32_t> late;
    s.set_late_tap_for_test(&late);
    s.set_timed_events(true);
    s.set_overload_governor(true);
    auto& c = s.settings();
    c.set_evbuf_intake(1); c.set_evbuf_size(20000); c.set_evbuf_when_full(static_cast<int>(midibn::output::WhenFull::DropOldest));
    c.set_queue_messages(voice_ns > 0 || message_ns > 0 ? 6000 : 60000);
    c.set_keep_block_on_time(true); c.set_overload_relief_on(relief); c.set_voice_limit(65535); c.set_auto_voices(autocap); c.late_drop_ms.store(0); c.set_mono(0); c.set_rate16k(0);
    if (const char* e = std::getenv("HR_FADE")) c.set_stop_cut(std::atoi(e) == 0);
    if (const char* e = std::getenv("HR_RULE")) c.set_steal_rule(std::atoi(e));
    c.set_same_key_limit(std::getenv("HR_KEYS") ? std::atoi(std::getenv("HR_KEYS")) : 0);
    if (const char* e = std::getenv("HR_LIMIT")) c.set_voice_limit(std::atoi(e));
    if (const char* e = std::getenv("HR_LATE")) c.set_late_drop_ms(std::atoi(e));
    if (const char* e = std::getenv("HR_CHEAP")) c.cheap_steal_when_behind.store(std::atoi(e) != 0);
    std::string error;
    if (!s.init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); return 2; }
    if (std::strcmp(argv[2], "-") != 0) {
        std::ifstream f(argv[2], std::ios::binary | std::ios::ate);
        const uint64_t size = f ? static_cast<uint64_t>(f.tellg()) : 0;
        if (!size || !c.dls.load_sf2([&](uint64_t at, void* to, size_t n) { if (at > size || n > size - at) return false; f.seekg(static_cast<std::streamoff>(at)); return static_cast<bool>(f.read(static_cast<char*>(to), static_cast<std::streamsize>(n))); }, size, "bank", error)) {
            std::printf("RESULT: ERROR the soundfont did not load: %s\n", error.c_str()); return 2; }
    }
    std::FILE* out = std::fopen(argv[3], "w");
    if (!out) { std::printf("RESULT: ERROR cannot write %s\n", argv[3]); return 2; }
    std::fprintf(out, "ms,run,song_s,gap_ms,db_a,db_b,held,release,muting,waiting,fresh,limit,started,stolen,refused,shed,pending,dropped,late_ms,busy_ms,reserve_ms,limiter_db,behind,counted_gaps,gain_sum,in_buffer\n");

    const int frames = s.block_;
    const double period = frames * 1e6 / s.rate_, start = clock_us;
    std::vector<int16_t> buf(static_cast<size_t>(frames) * 2);
    midibn::android::PlayheadGapCounter counter;
    HoleLook was{}, now{};
    uint64_t shed_was = 0, drop_was = 0;
    size_t next = 0, late_at = 0, run = 0;
    double run_at = 0, free_at = start, runs_out = start, look_at = start, gap_all = 0;
    int gaps = 0, behind_blocks = 0, waiting_blocks = 0;
    const double step_us = 20000;   // the mixer takes sound in steps
    auto rms = [&](int from, int n) { double q = 0; for (int i = from * 2; i < (from + n) * 2; ++i) q += static_cast<double>(buf[static_cast<size_t>(i)]) * buf[static_cast<size_t>(i)]; return q > 0 ? 10 * std::log10(q / (2 * n) / (32768.0 * 32768.0)) : -120.0; };
    s.render(buf.data(), frames);   // anchors the audio clock
    runs_out += period;
    double at = std::max(free_at, runs_out - reserve_us);
    while (at - start < wall + 200000) {   // ends with the runs
        for (; next < play.size() && start + play[next].us <= at; ++next) {
            clock_us = std::max(clock_us, start + play[next].us);
            if (play[next].what == 1) { s.discard_pending(); ++run; run_at = play[next].us; } else s.push(play[next].m, play[next].n);
        }
        clock_us = at;
        work_ns += static_cast<int64_t>(at * 1000) - clock();
        s.render(buf.data(), frames);
        const double busy = (clock() - static_cast<int64_t>(at * 1000)) / 1000.0;
        free_at = at + busy;
        for (; look_at <= at; look_at += 25000) counter.observe(static_cast<int64_t>(look_at), static_cast<int64_t>(std::max(0.0, std::floor((look_at - start - gap_all) / step_us) * step_us / 1000)));
        double gap = 0;
        if (free_at > runs_out) { gap = free_at - runs_out; runs_out = free_at; ++gaps; gap_all += gap; }
        const double plays_at = runs_out;   // this block is heard from here on
        runs_out += period;
        hole_look(s.eas_, &now);
        if (now.behind) { ++behind_blocks; if (now.waiting * 2 > now.held + now.release + now.waiting) ++waiting_blocks; }
        const SynthStats st = s.stats();
        const uint64_t drop = s.queue_dropped_total() + st.evbuf.dropped;
        double worst = 0;
        for (; late_at < late.size(); ++late_at) worst = std::max(worst, late[late_at] / 1000.0);
        const int half = frames / 2;
        std::fprintf(out, "%.2f,%zu,%.3f,%.1f,%.1f,%.1f,%d,%d,%d,%d,%d,%d,%u,%u,%u,%llu,%u,%llu,%.1f,%.2f,%.1f,%.1f,%d,%lld,%lld,%llu\n", (plays_at - start) / 1000, run, begin_s[run] + (at - start - run_at) / 1e6, gap / 1000,
            rms(0, half), rms(half, frames - half), now.held, now.release, now.muting, now.waiting, now.fresh, s.applied_voices_, now.started - was.started, now.stolen - was.stolen, now.refused - was.refused,
            static_cast<unsigned long long>(st.voices_shed - shed_was), st.queue_pending, static_cast<unsigned long long>(drop - drop_was), worst, busy / 1000, (runs_out - free_at) / 1000,
            now.limiter > 0 ? 20 * std::log10(now.limiter / 65536.0) : -120.0, now.behind, counter.gaps(), now.gain_sum, static_cast<unsigned long long>(st.evbuf.queued - st.evbuf.delivered - st.evbuf.discarded));
        was = now; shed_was = st.voices_shed; drop_was = drop;
        at = std::max(free_at, runs_out - reserve_us);
    }
    std::fclose(out);
    const SynthStats st = s.stats();
    std::printf("%zu notes sent in %zu runs; block %.2f ms; limit lowered %llu times; stolen %llu, shed %llu, dropped %llu; real gaps %d, %.0f ms in all, counted by the page %lld\n", notes, runs.size(), period / 1000,
        static_cast<unsigned long long>(s.auto_cap_lowered_.load()), static_cast<unsigned long long>(st.notes_stolen), static_cast<unsigned long long>(st.voices_shed), static_cast<unsigned long long>(s.queue_dropped_total() + st.evbuf.dropped), gaps, gap_all / 1000, counter.gaps());
    std::printf("real time on this PC: hand-over %.0f ms, mixing %.0f ms, longest hand-over of a block %.1f ms\n", s.drain_us_.load() / 1000.0, s.eas_us_.load() / 1000.0, s.max_drain_us_.load() / 1000.0);
    std::printf("%d blocks while behind; in %d of them most voices only waited to start\n", behind_blocks, waiting_blocks);
    if (made_up && now.stolen + now.refused < 10000) { std::printf("RESULT: ERROR the made-up song did not fill every voice\n"); return 2; }
    const bool bad = made_up && waiting_blocks > 2;
    std::printf("RESULT: %s\n", !made_up ? "MEASURED" : bad ? "FAIL" : "PASS");
    s.shutdown();
    return bad ? 1 : 0;
}
