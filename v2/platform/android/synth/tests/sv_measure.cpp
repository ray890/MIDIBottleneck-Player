// measurement only (never a pass/fail test, never part of the unit tests). Measures, on the PC, three points of the
// read-only review of the Sonivox per-block mixing-time limit (prompt 019, reviews/fable-sonivox.md):
//   count   P1-1: the cost of walking the synth's timed queue record by record, as count_overdue does at the start of every block,
//           with the ring full at the sizes 2,000 / 8,192 / 100,000 / 400,000 (warm and cold caches).
//   wait    P1-1 and P2-1: Wait with "Keep each audio block on time" on, a generated dense stream sent at song time by a sender
//           thread (through the event buffer and its own event thread, as in the app), an audio thread called every 128 frames on
//           the wall clock, and the mixing made to take a chosen time per block (the test hook set_mix_cost_for_test, a busy wait
//           after the real EAS_Render). Per audio call: messages handed over, hand-over time (drain_us), mixing time, what the synth
//           counted as overdue ("waiting now"), the records in its ring, and the song position (last message sent) against the
//           sound position (last message handed to Sonivox).
//   scan / voices   P2-4: lowering the voice limit to 64 while 4,096 or 16,384 voices sound: the time of that audio call.
// The MIDI is generated here; no user file is read.
// Build (WSL, after build-host.sh has made the objects in <build>):
//   g++ -std=c++17 -O2 <same -I and -D as build-host.sh> -c sv_measure.cpp -o <build>/obj/test_sv_measure.o
//   g++ -pthread <build>/obj/lib_*.o <build>/obj/plat_*.o <build>/obj/test_sv_measure.o -o <build>/sv-measure
// (sv_measure_build.sh next to this file does exactly that.)
#include "sonivox_synth.h"
#include "timed_event_queue.h"
#include "eas.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::android;

typedef std::chrono::steady_clock Clock;
static int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
static void spin_until(int64_t t) { while (now_ns() < t) {} }
static void wait_until(int64_t t)
{
    const int64_t early = t - 300000;   // sleep until 0.3 ms before, then spin (the sleep is not precise enough)
    if (now_ns() < early) std::this_thread::sleep_for(std::chrono::nanoseconds(early - now_ns()));
    spin_until(t);
}
static double median(std::vector<double> v) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
static double pct(std::vector<double> v, double p) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[std::min(v.size() - 1, static_cast<size_t>(p * v.size()))]; }

static const int kSizes[4] = {2000, 8192, 100000, 400000};
static const int64_t kBlockNs = 128LL * 1000000000LL / 22050;   // 5,804,988 ns
static const int64_t kBlockUs = 128LL * 1000000LL / 22050;      // 5,804 us

// ---- count: the record-by-record walk of count_overdue over a full ring ------------------------------------------------------
// The queue is the product's TimedEventQueue and the walk its count_front_while; the test inside mirrors count_overdue and
// is_overdue_ts (timed): stamp widened against "now", records from before the first callback skipped, overdue when the place
// (stamp + offset + delay) is more than one block before the block start. Every record is overdue here, so all are counted.
static void bench_count(int reps)
{
    std::printf("COUNT: time to count the overdue records of a full ring, record by record (count_overdue's walk)\n");
    std::vector<uint8_t> evict(64u << 20, 1);
    for (int size : kSizes) {
        const size_t ring = TimedEventQueue::ring_size_for(SonivoxSynth::ring_bytes_for(static_cast<size_t>(size)));
        TimedEventQueue q(ring);
        uint32_t ts = 1000000;
        size_t n = 0;
        for (;;) {
            const uint8_t m[3] = {static_cast<uint8_t>(0x90 | (n % 16)), static_cast<uint8_t>(36 + n % 60), 100};
            if (!q.push(ts, m, 3)) break;
            ++n;
            if ((n & 7) == 0) ++ts;   // about 8 messages a microsecond
        }
        const int64_t now = static_cast<int64_t>(ts) + 2000000, first = 500000, offset = 0, delay = 5804, bstart = now;
        for (int cold = 0; cold < 2; ++cold) {
            std::vector<double> ms;
            for (int r = 0; r < reps; ++r) {
                if (cold) { volatile uint64_t sum = 0; for (size_t i = 0; i < evict.size(); i += 64) { evict[i]++; sum += evict[i]; } }
                size_t overdue = 0;
                const int64_t t0 = now_ns();
                const size_t walked = q.count_front_while([&](uint32_t ts32, bool) {
                    const int32_t age = static_cast<int32_t>(static_cast<uint32_t>(now) - ts32);
                    const int64_t t = now - age;
                    if (t < first) return true;
                    if (!(t + offset + delay < bstart - kBlockUs)) return false;
                    ++overdue;
                    return true;
                });
                const int64_t t1 = now_ns();
                if (walked != n || overdue != n) std::printf("  (unexpected: walked %zu, overdue %zu of %zu)\n", walked, overdue, n);
                ms.push_back((t1 - t0) / 1e6);
            }
            std::sort(ms.begin(), ms.end());
            std::printf("  size %6d: ring %8zu bytes, %7zu records; %s cache: %.3f / %.3f / %.3f ms per count (min / median / max of %d), %.2f ns a record (median)\n",
                size, ring, n, cold ? "cold" : "warm", ms.front(), median(ms), ms.back(), reps, median(ms) * 1e6 / static_cast<double>(n));
        }
    }
}

// ---- wait: Wait with "Keep each audio block on time", real time --------------------------------------------------------------
struct CallRow {
    double t_ms;          // wall time since the start, at the call
    double call_us;       // the render() call
    double late_us;       // how late the call started against its place on the wall clock
    uint64_t handed;      // messages handed to Sonivox in this call
    uint64_t drain_us;    // hand-over time in this call (count + hand-over), the synth's own figure
    uint64_t mix_us;      // mixing time in this call (EAS_Render plus the busy wait), the synth's own figure
    uint64_t overdue;     // "waiting now": what the synth counted as overdue at the start of its block
    uint64_t pending;     // records in the synth's ring after the call
    uint64_t cut;         // blocks cut at the time limit in this call
    uint64_t pushed;      // messages the sender had sent (song position, in messages)
    uint64_t done;        // messages handed so far (sound position, in messages)
    double probe_us;      // (probe runs) the time of a separate count_overdue call at the start of this call
    uint64_t probe_n;     // (probe runs) what that call counted
};

static std::atomic<uint64_t> g_pushed{0};
static std::atomic<uint64_t> g_refused{0};
static std::atomic<int64_t> g_held_ns{0};
static std::atomic<bool> g_sender_done{false};

static void make_msg(uint64_t i, uint8_t m[3])
{
    const uint64_t j = i / 2;   // pairs: a note-on, then its note-off (the note is then in its release)
    const uint8_t ch = static_cast<uint8_t>(j % 16);
    const uint8_t key = static_cast<uint8_t>(36 + (j * 7) % 60);
    if ((i & 1) == 0) { m[0] = static_cast<uint8_t>(0x90 | ch); m[1] = key; m[2] = static_cast<uint8_t>(64 + j % 60); }
    else { m[0] = static_cast<uint8_t>(0x80 | ch); m[1] = key; m[2] = 0; }
}

static void sender(SonivoxSynth* synth, int64_t t_start, double rate, uint64_t total)
{
    // The player sends each message at its song time. A push that waits (Wait: the event buffer is full) stops the player's clock
    // for that long ("the player waits"), so the song position is held, not skipped.
    int64_t held = 0;
    for (uint64_t i = 0; i < total; ++i) {
        const int64_t due = t_start + static_cast<int64_t>(static_cast<double>(i) * 1e9 / rate) + held;
        if (now_ns() < due) {
            if (due - now_ns() > 200000) std::this_thread::sleep_for(std::chrono::nanoseconds(due - now_ns() - 100000));
            spin_until(due);
        }
        uint8_t m[3];
        make_msg(i, m);
        const int64_t p0 = now_ns();
        if (!synth->push(m, 3)) g_refused.fetch_add(1);
        const int64_t p1 = now_ns();
        if (p1 - p0 > 100000) held += p1 - p0;
        g_held_ns.store(held, std::memory_order_relaxed);
        g_pushed.store(i + 1, std::memory_order_release);
    }
    g_sender_done.store(true);
}

static void run_wait(int size, double mix_ms, double rate, double dense_s, double wall_s, bool probe, const char* csv, int frames)
{
    SynthSettings::same_thread_default() = false;   // the app's default: the event buffer has its own thread
    g_pushed = 0; g_refused = 0; g_held_ns = 0; g_sender_done = false;
    SonivoxSynth synth;
    synth.set_timed_events(true);                    // the phone plays files timed
    SynthSettings& st = synth.settings();
    st.set_queue_messages(size);
    st.set_evbuf_when_full(1);                       // Wait
    st.set_keep_block_on_time(true);                 // "Keep each audio block on time" (the per-block mixing-time budget)
    const int64_t spin_ns = static_cast<int64_t>(mix_ms * 1e6);
    synth.set_mix_cost_for_test([spin_ns]() { spin_until(now_ns() + spin_ns); });   // mixing takes this much longer than EAS_Render alone
    double probe_us = 0; uint64_t probe_n = 0;
    if (probe) synth.set_render_hook([&]() {
        const int64_t bstart = static_cast<int64_t>(synth.blocks_rendered_count() * 128) * 1000000 / 22050;
        const int64_t t0 = now_ns();
        probe_n = synth.count_overdue(bstart);
        probe_us = (now_ns() - t0) / 1000.0;
    });
    std::string error;
    if (!synth.init(error)) { std::printf("init failed: %s\n", error.c_str()); return; }
    const uint64_t total = static_cast<uint64_t>(rate * dense_s);
    std::vector<int16_t> out(static_cast<size_t>(frames) * 2);
    std::vector<CallRow> rows;
    rows.reserve(static_cast<size_t>(wall_s * 22050 / frames) + 16);
    const int64_t period = static_cast<int64_t>(frames) * 1000000000LL / 22050;
    synth.render(out.data(), frames);   // anchors the audio clock
    const int64_t t_start = now_ns() + period;
    std::thread snd(sender, &synth, t_start, rate, total);
    int64_t next = t_start;
    SynthStats prev = synth.stats();
    int64_t t_done = 0, t_sender_done = 0;
    while (true) {
        wait_until(next);
        const int64_t c0 = now_ns();
        synth.render(out.data(), frames);
        const int64_t c1 = now_ns();
        const SynthStats s = synth.stats();
        CallRow r;
        r.t_ms = (c0 - t_start) / 1e6;
        r.call_us = (c1 - c0) / 1e3;
        r.late_us = (c0 - next) / 1e3;
        r.handed = (s.bytes_rendered - prev.bytes_rendered) / 3;
        r.drain_us = s.drain_us - prev.drain_us;
        r.mix_us = s.eas_us - prev.eas_us;
        r.overdue = synth.overdue_shown();
        r.pending = synth.pending_records();
        r.cut = s.handover_cut_blocks - prev.handover_cut_blocks;
        r.pushed = g_pushed.load(std::memory_order_acquire);
        r.done = s.bytes_rendered / 3;
        r.probe_us = probe_us; r.probe_n = probe_n;
        rows.push_back(r);
        prev = s;
        if (!t_sender_done && g_sender_done.load()) t_sender_done = c1;
        if (r.done >= total) { t_done = c1; break; }
        if ((c1 - t_start) / 1e9 > wall_s) break;
        next += period;
    }
    const uint64_t refused_in_run = g_refused.load();   // refusals while measured (Wait refuses only after its wait limit)
    const uint64_t timed_out_in_run = synth.stats().evbuf.timed_out;
    // stop the sender if it is still going: release it and let it finish refusing (Wait never drops; the release ends its waits)
    if (!g_sender_done.load()) { synth.release_waiting_senders(); }
    // keep rendering (not recorded) until the sender is done, so its pushes are not stuck
    while (!g_sender_done.load()) { synth.release_waiting_senders(); synth.render(out.data(), frames); }
    snd.join();
    const SynthStats fin = synth.stats();

    if (csv && *csv) {
        if (FILE* f = std::fopen(csv, "w")) {
            std::fprintf(f, "wall_ms,call_us,late_us,handed,handover_us,mixing_us,waiting_now,ring_records,cut,sent_msgs,handed_total,song_pos_s,sound_pos_s,lead_s,probe_count_us,probe_counted\n");
            for (const CallRow& r : rows)
                std::fprintf(f, "%.2f,%.0f,%.0f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.4f,%.4f,%.4f,%.1f,%llu\n", r.t_ms, r.call_us, r.late_us,
                    (unsigned long long)r.handed, (unsigned long long)r.drain_us, (unsigned long long)r.mix_us, (unsigned long long)r.overdue,
                    (unsigned long long)r.pending, (unsigned long long)r.cut, (unsigned long long)r.pushed, (unsigned long long)r.done,
                    r.pushed / rate, r.done / rate, (r.pushed - std::min(r.pushed, r.done)) / rate, r.probe_us, (unsigned long long)r.probe_n);
            std::fclose(f);
        }
    }
    // Summary. "Busy" = calls while at least 9 messages were waiting in the ring (a block could have taken more than the 8 always let through).
    std::vector<double> handed, drain, mix, call, prb;
    size_t floor_calls = 0, busy = 0, late_calls = 0;
    uint64_t max_overdue = 0, max_pending = 0;
    double max_lead = 0;
    int64_t first_full_ms = -1;
    const size_t ring_records = synth.ring_capacity() / 11;
    for (const CallRow& r : rows) {
        max_overdue = std::max(max_overdue, r.overdue);
        max_pending = std::max(max_pending, r.pending);
        max_lead = std::max(max_lead, (r.pushed - std::min(r.pushed, r.done)) / rate);
        if (r.call_us * 1000.0 > static_cast<double>(period)) ++late_calls;   // the call took longer than the audio it made
        if (first_full_ms < 0 && r.pending + 2000 >= ring_records) first_full_ms = static_cast<int64_t>(r.t_ms);
        if (r.pending + r.handed > 8 + 8) {
            ++busy;
            handed.push_back(static_cast<double>(r.handed)); drain.push_back(static_cast<double>(r.drain_us));
            mix.push_back(static_cast<double>(r.mix_us)); call.push_back(r.call_us);
            if (probe) prb.push_back(r.probe_us);
            if (r.handed <= 8) ++floor_calls;
        }
    }
    // the steady state: the last third of the calls while messages waited and the sender was still sending
    std::vector<double> late_handed, late_drain, late_overdue;
    {
        std::vector<const CallRow*> sel;
        for (const CallRow& r : rows) if (r.pending + r.handed > 16 && (t_sender_done == 0 || r.t_ms < (t_sender_done - t_start) / 1e6)) sel.push_back(&r);
        for (size_t k = sel.size() * 2 / 3; k < sel.size(); ++k) { late_handed.push_back(static_cast<double>(sel[k]->handed)); late_drain.push_back(static_cast<double>(sel[k]->drain_us)); late_overdue.push_back(static_cast<double>(sel[k]->overdue)); }
    }
    const double wall_total = rows.empty() ? 0 : rows.back().t_ms / 1000.0;
    const double song_heard = rows.empty() ? 0 : rows.back().done / rate;
    std::printf("WAIT size %d, mixing +%.2f ms a block, %.0f messages/s for %.1f s (%llu messages), %d-frame calls%s\n", size, mix_ms, rate, dense_s,
        (unsigned long long)total, frames, probe ? ", PROBE (a second count each call; times distorted)" : "");
    std::printf("  ring holds about %zu short messages; ring first (nearly) full at %lld ms; most records in the ring %llu; most 'waiting now' %llu\n",
        ring_records, (long long)first_full_ms, (unsigned long long)max_pending, (unsigned long long)max_overdue);
    std::printf("  calls with messages waiting: %zu; of them at the floor (8 or fewer handed) %zu (%.1f %%); calls longer than their block %zu\n",
        busy, floor_calls, busy ? 100.0 * floor_calls / busy : 0.0, late_calls);
    std::printf("  messages handed per call: median %.0f, 10th pct %.0f, 90th pct %.0f; hand-over time median %.0f us (90th pct %.0f); mixing median %.0f us; call median %.0f us\n",
        median(handed), pct(handed, 0.1), pct(handed, 0.9), median(drain), pct(drain, 0.9), median(mix), median(call));
    std::printf("  steady state (last third while sending): handed per call median %.0f, hand-over %.0f us, waiting now %.0f\n",
        median(late_handed), median(late_drain), median(late_overdue));
    if (probe) std::printf("  probe count time median %.0f us, 90th pct %.0f us, max %.0f us\n", median(prb), pct(prb, 0.9), prb.empty() ? 0.0 : *std::max_element(prb.begin(), prb.end()));
    std::printf("  song ahead of the sound: at most %.2f s of song; sender held %.2f s in total; refused while measured %llu (waits that hit the limit %llu); refused after the stop (the release that ends the run) %llu; dropped by the synth %llu\n",
        max_lead, g_held_ns.load() / 1e9, (unsigned long long)refused_in_run, (unsigned long long)timed_out_in_run,
        (unsigned long long)(g_refused.load() - refused_in_run), (unsigned long long)fin.queue_dropped());
    if (t_done) std::printf("  all %llu messages heard after %.2f s of wall time for %.2f s of song (%.2f x slower); after the sender finished: %.2f s\n",
        (unsigned long long)total, (t_done - t_start) / 1e9, dense_s, (t_done - t_start) / 1e9 / dense_s, t_sender_done ? (t_done - t_sender_done) / 1e9 : -1.0);
    else std::printf("  stopped at the wall limit %.1f s: %.2f s of song heard of %.2f s (%.2f x slower so far), %llu messages still waiting\n",
        wall_total, song_heard, dense_s, song_heard > 0 ? wall_total / song_heard : 0.0, (unsigned long long)(total - (rows.empty() ? 0 : rows.back().done)));
    synth.set_render_hook(nullptr);
    synth.shutdown();
}

// ---- scan / voices: lowering the voice limit while many voices sound (P2-4) ------------------------------------------------
static SonivoxSynth* make_voice_synth()
{
    SynthSettings::same_thread_default() = true;
    SonivoxSynth* s = new SonivoxSynth();
    s->set_timed_events(false);
    s->set_handover_time_limit(false);
    s->settings().set_voice_limit(SonivoxSynth::max_voices());
    s->settings().set_evbuf_size(400000);
    s->settings().set_evbuf_when_full(1);
    s->settings().set_queue_messages(400000);
    std::string e;
    if (!s->init(e)) { std::printf("init failed: %s\n", e.c_str()); delete s; return nullptr; }
    return s;
}

static void scan_programs()
{
    std::printf("SCAN: voices started by 16 note-ons of the same key (60) on one channel, per program (more than 2 = this program's notes are not limited to two)\n");
    std::vector<int16_t> out(256);
    for (int p = 0; p < 129; ++p) {
        SonivoxSynth* s = make_voice_synth();
        if (!s) return;
        const uint8_t ch = p == 128 ? 9 : 0;
        if (p < 128) { const uint8_t pc[2] = {0xC0, static_cast<uint8_t>(p)}; s->push(pc, 2); }
        for (int k = 0; k < 16; ++k) { const uint8_t m[3] = {static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(p == 128 ? 42 : 60), 100}; s->push(m, 3); }
        s->render(out.data(), 128);
        s->render(out.data(), 128);
        std::printf("  %s %3d: %u voices\n", p == 128 ? "drums key" : "program", p == 128 ? 42 : p, s->stats().voices);
        delete s;
    }
}

static void bench_voices(int program, int reps)
{
    std::printf("VOICES: lowering the voice limit to 64 while many voices sound (build maximum %d), program %d on 15 channels plus the drum channel, all 128 keys\n", SonivoxSynth::max_voices(), program);
    std::vector<int16_t> out(256);
    const int targets[2] = {4096, 16384};
    for (int target : targets) {
        for (int r = 0; r < reps; ++r) {
            SonivoxSynth* s = make_voice_synth();
            if (!s) return;
            for (int ch = 0; ch < 16; ++ch) if (ch != 9) { const uint8_t pc[2] = {static_cast<uint8_t>(0xC0 | ch), static_cast<uint8_t>(program)}; s->push(pc, 2); }
            s->render(out.data(), 128);
            int sent = 0;
            for (int pass = 0; pass < 400 && static_cast<int>(s->stats().voices) < target; ++pass) {
                for (int ch = 0; ch < 16 && static_cast<int>(s->stats().voices) < target; ++ch) {
                    // a few notes at a time, then one block, until the target is reached (the last batch may pass it a little)
                    const int left = target - static_cast<int>(s->stats().voices);
                    const int batch = std::max(1, std::min(64, left));
                    for (int k = 0; k < batch; ++k) { const uint8_t m[3] = {static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>((pass * 13 + k) % 128), 90}; s->push(m, 3); ++sent; }
                    s->render(out.data(), 128);
                }
            }
            for (int i = 0; i < 4; ++i) s->render(out.data(), 128);
            const uint32_t before = s->stats().voices;
            { const SynthStats b = s->stats(); std::printf("    (voice limit in force %u, peak voices %u, notes stolen %llu, notes that could not start %llu)\n", b.voice_limit, b.peak_voices, (unsigned long long)b.notes_stolen, (unsigned long long)b.notes_dropped); }
            std::vector<double> base;
            for (int i = 0; i < 5; ++i) { const int64_t t0 = now_ns(); s->render(out.data(), 128); base.push_back((now_ns() - t0) / 1e6); }
            s->settings().set_voice_limit(64);
            const int64_t t0 = now_ns();
            s->render(out.data(), 128);
            const double lower_ms = (now_ns() - t0) / 1e6;
            const uint32_t after = s->stats().voices;
            std::printf("  target %5d, run %d: %5u voices sounding (%d note-ons sent); a normal call %.3f ms; the call that lowered the limit to 64: %.3f ms; %u voices after\n",
                target, r + 1, before, sent, median(base), lower_ms, after);
            delete s;
        }
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "count") { bench_count(argc > 2 ? std::atoi(argv[2]) : 9); return 0; }
    if (mode == "scan") { scan_programs(); return 0; }
    if (mode == "voices") { bench_voices(argc > 2 ? std::atoi(argv[2]) : 0, argc > 3 ? std::atoi(argv[3]) : 3); return 0; }
    if (mode == "wait" && argc >= 8) {
        // wait <size> <extra mixing ms a block> <messages/s> <dense seconds> <wall seconds> <probe 0|1> [csv] [frames]
        run_wait(std::atoi(argv[2]), std::atof(argv[3]), std::atof(argv[4]), std::atof(argv[5]), std::atof(argv[6]), std::atoi(argv[7]) != 0,
                 argc > 8 ? argv[8] : "", argc > 9 ? std::atoi(argv[9]) : 128);
        return 0;
    }
    std::printf("usage: sv-measure count [reps] | scan | voices <program> [reps] | wait <size> <mix ms> <msgs/s> <dense s> <wall s> <probe> [csv] [frames]\n");
    return 1;
}
