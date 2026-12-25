// (project decision of 12-09): the FM output's group path (the player's send group listed
// under one lock with one due-time reading, FmCore::fm_deliver_group) against the one-by-one path (fm_deliver), with no sound card
// (the self-test engine and its clock). The same stream is sent three ways: as arrays outside a send group (every message through
// fm_deliver, the path before this change), one call per message, and as arrays inside a send group (the group path). After every
// send group the listed bytes (messages, their order, their stamp and due marks) and the counters must be equal, and after every
// stretch of sound the sound itself and what was given, skipped as too late, dropped and left waiting: in each "When full" choice,
// with and without a Fixed delay and "Exact note timing". Then a flood in the Drop choices (messages skipped as too late), Wait
// released by Stop at its limit (the same message is refused), and a Wait flood (nothing lost, never more than the limit waiting).
// "midibn-fm-group-tests bench <seconds> <when full 0..4> <exact 0|1> <group 0|1>" is a silent measurement instead: one thread sends
// as fast as it can, a second makes 10 ms of sound every 10 ms; prints messages per second and how many messages waited at most.
#include "fm_win_output.h"
#include "fmsynth.h"
#include "midibn/sha256.h"

#include <windows.h>
#include <psapi.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace synths {
struct FmOfflineProbe {
    // the output with a counter on the group path. Without it the test could not tell a group path that is never taken
    // (every message then goes one by one, and all three ways are equal) from one that works.
    struct Counted : FmWinOutput {
        uint64_t groups = 0, grouped = 0;
        size_t largest = 0;
        size_t deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count) override
        {
            ++groups; grouped += count;
            if (count > largest) largest = count;
            return FmWinOutput::deliver_group(msgs, count);
        }
    };
    enum Path { Single = 0, OneByOne = 1, Group = 2 };
    struct Trace {
        Sha256 lists, counts, pcm;
        uint64_t given = 0, late = 0, in = 0, dropped = 0, list_bytes = 0, refused_at = 0;
        int64_t waiting = 0;
        uint64_t groups = 0, grouped = 0, largest = 0, sent = 0;   // the group path itself; sent: song messages (not System Exclusive or all notes off)
        std::string l, c, p;
        void close() { l = lists.hex_digest(); c = counts.hex_digest(); p = pcm.hex_digest(); }
    };

    static uint32_t word(uint64_t k)
    {
        const uint32_t ch = static_cast<uint32_t>(k % 16u);
        switch (k % 11u) {
        case 3: return (0xB0u | ch) | (static_cast<uint32_t>(7u + k % 4u) << 8) | (static_cast<uint32_t>((k * 13u) % 128u) << 16);
        case 7: return (0xC0u | ch) | (static_cast<uint32_t>((k * 5u) % 128u) << 8);
        case 9: return (0xE0u | ch) | (static_cast<uint32_t>(k % 128u) << 8) | (static_cast<uint32_t>((k * 3u) % 128u) << 16);
        default: return (0x90u | ch) | (static_cast<uint32_t>(36u + ((k / 2u) * 7u) % 48u) << 8) | (((k & 1u) ? 0u : 100u) << 16);
        }
    }

    // Messages first..first+count-1 in arrays of `array`. Returns how many the output took (fewer: Stop released a waiting one).
    static uint64_t send(FmWinOutput& o, Path path, uint64_t first, uint64_t count, uint32_t array)
    {
        uint32_t buf[256];
        platform::OutputStatus st;
        uint64_t i = 0;
        while (i < count) {
            const uint32_t n = static_cast<uint32_t>(count - i < array ? count - i : array);
            for (uint32_t j = 0; j < n; ++j) buf[j] = word(first + i + j);
            if (path == OneByOne) {
                for (uint32_t j = 0; j < n; ++j) {
                    o.try_send_short(buf[j], st);
                    if (o.take_refused_on_release()) return i + j;
                }
                i += n;
            } else {
                uint32_t done = 0;
                o.try_send_short_group(buf, n, done, st);
                const bool refused = o.take_refused_on_release();
                i += refused && done > 0 ? done - 1 : done;   // the released message itself is sent again
                if (refused) return i;
            }
        }
        return i;
    }

    static void snap_lists(FmWinOutput& o, Trace& t)
    {
        std::lock_guard<std::mutex> g(o.lock_);
        for (size_t k = 0; k < o.full_.size(); ++k) { t.lists.update(o.full_[k].first.data(), o.full_[k].first.size()); t.list_bytes += o.full_[k].first.size(); }
        if (!o.pending_.empty()) t.lists.update(o.pending_.data(), o.pending_.size());
        t.list_bytes += o.pending_.size();
        const uint64_t v[3] = { static_cast<uint64_t>(o.handed_.load()), o.messages_in(), o.messages_dropped() };
        t.counts.update(v, sizeof v);
    }
    static void snap_counts(FmWinOutput& o, Trace& t)
    {
        const uint64_t v[6] = { o.test_given_, o.late_skipped_.load(), o.stop_discarded_.load(), o.messages_in(), o.messages_dropped(), static_cast<uint64_t>(o.waiting_now()) };
        t.counts.update(v, sizeof v);
    }
    static void finish(FmWinOutput& o, Trace& t)
    {
        const Counted& c = static_cast<const Counted&>(o);
        t.groups = c.groups; t.grouped = c.grouped; t.largest = c.largest;
        t.given = o.test_given_; t.late = o.late_skipped_.load(); t.in = o.messages_in(); t.dropped = o.messages_dropped(); t.waiting = o.waiting_now();
        t.close();
    }
    static bool start(FmWinOutput& o, int wf, int exact, int delay)
    {
        if (!o.test_open()) return false;
        o.wf_override_ = true;
        o.when_full_.store(wf);
        o.exact_timing_.store(exact);
        o.delay_ms_.store(delay);
        o.test_queued_ = 0;   // the self-test's virtual clock: nothing depends on the PC's speed
        return true;
    }

    // timing 0: no Fixed delay, Exact note timing off (arrival stamps); 1: Fixed delay 30 ms (due marks); 2: Exact note timing on.
    static bool steady(Path path, int wf, int timing, Trace& t)
    {
        Counted o;
        if (!start(o, wf, timing == 2 ? 1 : 0, timing == 1 ? 30 : 0)) return false;
        const uint32_t blk = fmsynth_block_frames(nullptr);
        std::vector<int16_t> pcm(2u * 8u * blk);
        double wall = 0;
        auto sound = [&](uint32_t frames) {
            if (timing != 0) o.test_wall_ = wall;
            o.render(pcm.data(), frames);
            t.pcm.update(pcm.data(), 2u * frames * sizeof(int16_t));
            wall += frames;
        };
        sound(8u * blk);
        uint64_t k = 0;
        static const uint8_t volume[8] = { 0xF0, 0x7F, 0x7F, 0x04, 0x01, 0x00, 0x60, 0xF7 };
        for (int b = 0; b < 60; ++b) {
            if (timing != 0) o.test_now_ = wall + blk / 2.0 + b % 3;   // one sender clock per send group (a group is listed with one reading)
            const uint64_t count = 50u + static_cast<uint64_t>(b * 37 % 400);
            const uint32_t array = 1u + static_cast<uint32_t>(b * 7 % 150);
            if (path == Group) o.begin_send_batch();
            const uint64_t half = count / 3u;
            k += send(o, path, k, half, array);
            if (b % 5 == 2) {   // a System Exclusive message in the middle of the send group keeps its place
                output::SystemExclusiveEvent ev;
                ev.status = 0xF0; ev.data = volume + 1; ev.length = sizeof volume - 1;
                o.send_long(ev);
            }
            if (b % 7 == 3) o.panic();   // all notes off in the middle keeps its place
            if (b % 4 == 1) { platform::OutputStatus st; o.try_send_short(word(k), st); ++k; }   // a single send inside the group
            k += send(o, path, k, count - half, array);
            if (path == Group) { if (b % 2) o.flush_send_batch(); o.end_send_batch(); }
            snap_lists(o, t);
            sound(blk * (1u + static_cast<uint32_t>(b % 4)));
            snap_counts(o, t);
        }
        t.sent = k;
        sound(8u * blk);
        snap_lists(o, t);
        snap_counts(o, t);
        finish(o, t);
        o.test_now_ = -1; o.test_wall_ = -1;
        o.test_close();
        return true;
    }

    // The self-test's flood (FmCore::test_flood): 20,000 messages per callback, the engine is given 2,000, the rest wait or are skipped.
    static bool flood(Path path, int wf, Trace& t)
    {
        Counted o;
        if (!start(o, wf, 0, 0)) return false;
        const uint32_t blk = fmsynth_block_frames(nullptr);
        o.test_pump(blk);
        o.test_past_after_ = 2000;
        uint64_t k = 0;
        for (int round = 0; round < 40; ++round) {
            if (path == Group) o.begin_send_batch();
            k += send(o, path, k, 20000, 64);
            if (path == Group) o.end_send_batch();
            snap_lists(o, t);
            o.test_pump(blk);
            snap_counts(o, t);
        }
        t.sent = k;
        finish(o, t);
        o.fm_discard_queued();
        o.test_past_after_ = 0;
        o.test_close();
        return true;
    }

    // Wait at its limit with the sender released (Stop or Pause): the same message is refused; after the release everything is listed.
    static bool wait_release(Path path, Trace& t)
    {
        Counted o;
        if (!start(o, static_cast<int>(output::WhenFull::Wait), 0, 0)) return false;
        const uint32_t blk = fmsynth_block_frames(nullptr);
        o.test_pump(blk);
        const int64_t keep = o.wait_backlog_;
        o.wait_backlog_ = 1000;
        o.test_wait_ = true;
        o.behind_.store(true);
        o.release_blocked_sender();
        if (path == Group) o.begin_send_batch();
        uint64_t k = send(o, path, 0, 3000, 64);
        t.refused_at = k;
        if (path == Group) o.end_send_batch();
        snap_lists(o, t);
        o.resume_blocked_sender();
        o.wait_backlog_ = keep;
        if (path == Group) o.begin_send_batch();
        k += send(o, path, k, 3000 - k, 64);
        if (path == Group) o.end_send_batch();
        snap_lists(o, t);
        o.test_wait_ = false;
        o.test_pump(blk);
        snap_counts(o, t);
        t.sent = k;
        finish(o, t);
        o.fm_discard_queued();
        o.test_close();
        return k == 3000;
    }

    // Wait under a flood: a second thread makes the sound; nothing is lost. past_after 2000 (FmCore::test_flood's setting: the engine is
    // given 2,000 messages a callback, so it is always behind): the limit holds. past_after 0 (the real clock: the engine is behind only
    // at times, and the rule slows the sender only while it is): printed for both paths, not checked (it depends on the PC's speed).
    static std::string wait_flood(Path path, uint32_t past_after)
    {
        Counted o;
        if (!start(o, static_cast<int>(output::WhenFull::Wait), 0, 0)) return "the engine did not start";
        const uint32_t blk = fmsynth_block_frames(nullptr);
        const int64_t keep = o.wait_backlog_;
        o.wait_backlog_ = 50000;
        o.test_wait_ = true;
        o.test_pump(blk);
        o.test_past_after_ = past_after;
        const uint64_t g0 = o.test_given_, d0 = o.messages_dropped();
        const uint64_t n = 1000000;
        int64_t most = 0;
        uint64_t k = 0;
        // Wait slows the sender only while the engine is behind (the last callback left messages: behind_). Before, the
        // flood began with behind_ false and the second thread was started right after, so on a loaded PC that thread's first callback
        // came after the sender had listed 100,000-240,000 messages (the sender is not slowed before the first callback has shown the
        // engine is behind, by design). The test now gives the engine its first callback with more than it takes (past_after 2000)
        // before the flood goes on: behind_ is true from the start. (Later stretches with behind_ false are not judged: see `armed`.)
        if (past_after != 0) {
            if (path == Group) o.begin_send_batch();
            k += send(o, path, k, 5000, 64);
            if (path == Group) o.end_send_batch();
            o.test_pump(blk);
            if (!o.behind_.load()) { o.test_wait_ = false; o.wait_backlog_ = keep; o.test_past_after_ = 0; o.test_close(); return "the engine was not behind after 5000 messages and one callback (test setup)"; }
        }
        std::atomic<bool> stop{false};
        std::thread pumper([&] { while (!stop.load()) o.test_pump(blk); });
        // What is proved: while the engine is behind and the list is within the limit, one more batch never takes it past the limit (+1),
        // so a Wait that did not slow the sender fails at the first batch that crosses the limit. The sender may legitimately run past the
        // limit while the engine is not behind (the last callback left nothing: the pumper thread drained the list while this thread was
        // not running, the PC being busy); that stretch is not counted, because it depends on which thread the PC runs when. `armed`
        // counts the batches that were judged; none would mean the test judged nothing.
        int64_t held_worst = 0;
        uint64_t armed = 0, crossed = 0;
        while (k < n) {
            const bool behind_before = o.behind_.load();
            const int64_t w_before = o.waiting_now();
            if (path == Group) o.begin_send_batch();
            k += send(o, path, k, n - k < 640 ? n - k : 640, 64);
            if (path == Group) o.end_send_batch();
            const int64_t w = o.waiting_now();
            if (w > most) most = w;
            if (behind_before && o.behind_.load() && w_before <= 50000 + 1) {
                ++armed;
                if (w > held_worst) held_worst = w;
                if (w > 50000 + 1) ++crossed;
            }
        }
        for (int ms = 0; ms < 30000 && o.behind_now() != 0; ++ms) Sleep(1);
        stop = true;
        pumper.join();
        o.test_wait_ = false;
        o.wait_backlog_ = keep;
        std::string bad;
        if (o.test_given_ - g0 != n || o.messages_dropped() != d0) bad = std::to_string(o.test_given_ - g0) + " of " + std::to_string(n) + " given, " + std::to_string(o.messages_dropped() - d0) + " dropped";
        else if (past_after != 0 && crossed != 0) bad = "the sender was not slowed (" + std::to_string(held_worst) + " waiting at most, " + std::to_string(crossed) + " batches crossed the limit while the engine was behind)";
        else if (past_after != 0 && armed < 100) bad = "too few batches judged (" + std::to_string(armed) + "): the engine was not behind long enough (test setup)";
        std::printf("  Wait flood, %s, %s: %llu given, most waiting %lld (limit 50000; %llu batches judged, worst %lld)\n", path == Group ? "send groups" : "arrays outside a send group",
            past_after ? "engine always behind" : "real clock (not checked)", static_cast<unsigned long long>(o.test_given_ - g0), static_cast<long long>(most),
            static_cast<unsigned long long>(armed), static_cast<long long>(held_worst));
        if (bad.empty() && path == Group && o.grouped == 0) bad = "no message took the group path";
        if (bad.empty() && path != Group && o.groups != 0) bad = "messages outside a send group took the group path";
        o.test_past_after_ = 0;
        o.test_close();
        return bad;
    }

    // door = the door's size in lists of 256 KB (-1: the default, 0: off = the list without the door); prints the waiting
    // messages once a second, the longest time between two sound callbacks and the process's peak memory.
    static int bench(double seconds, int wf, bool exact, bool group, int door)
    {
        FmWinOutput o;
        if (!start(o, wf, exact ? 1 : 0, 0)) { std::printf("open failed\n"); return 2; }
        if (door >= 0) o.door_chunks_ = static_cast<size_t>(door);
        o.test_queued_ = -1;
        o.test_wait_ = true;   // Wait may wait (the second thread makes the sound)
        std::atomic<bool> stop{false};
        double gap_ms = 0;
        unsigned long long callbacks = 0;
        std::thread sound([&] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);   // as a sound thread
            LARGE_INTEGER qf, q0, q1;
            QueryPerformanceFrequency(&qf);
            QueryPerformanceCounter(&q0);
            while (!stop.load()) {
                if (exact) o.test_wall_ = o.now_frames();
                o.test_pump(441);
                Sleep(10);
                QueryPerformanceCounter(&q1);
                const double ms = static_cast<double>(q1.QuadPart - q0.QuadPart) * 1000.0 / static_cast<double>(qf.QuadPart);
                if (ms > gap_ms) gap_ms = ms;
                q0 = q1;
                ++callbacks;
            }
        });
        uint32_t words[64];
        for (uint32_t i = 0; i < 64; ++i) words[i] = word(i);
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const long long end = a.QuadPart + static_cast<long long>(seconds * static_cast<double>(f.QuadPart));
        unsigned long long sent = 0;
        long long most = 0, next_s = 1;
        double most_ms = 0;
        bool most_behind = false;
        platform::OutputStatus st;
        do {
            if (group) o.begin_send_batch();
            for (int k = 0; k < 16; ++k) { uint32_t done = 0; o.try_send_short_group(words, 64, done, st); sent += done; }
            if (group) o.end_send_batch();
            const long long w = o.waiting_now();
            QueryPerformanceCounter(&b);
            if (w > most) { most = w; most_ms = static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart); most_behind = o.behind_.load(); }
            if (b.QuadPart - a.QuadPart >= next_s * f.QuadPart) {   // once a second: messages waiting, their bytes, the process's memory
                PROCESS_MEMORY_COUNTERS now;
                std::memset(&now, 0, sizeof now);
                now.cb = sizeof now;
                GetProcessMemoryInfo(GetCurrentProcess(), &now, sizeof now);
                size_t bytes;
                { std::lock_guard<std::mutex> g(o.lock_); bytes = o.listed_bytes_locked(); }
                std::printf("%llds:%.1fM/%lluMB/%lluMB ", next_s, static_cast<double>(w) / 1e6, static_cast<unsigned long long>(bytes >> 20), static_cast<unsigned long long>(now.WorkingSetSize >> 20));
                ++next_s;
            }
        } while (b.QuadPart < end);
        PROCESS_MEMORY_COUNTERS pmc;
        std::memset(&pmc, 0, sizeof pmc);
        pmc.cb = sizeof pmc;
        GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
        FILETIME ct, et, kt, ut;
        unsigned long long sound_cpu = 0;
        if (GetThreadTimes(sound.native_handle(), &ct, &et, &kt, &ut))
            sound_cpu = ((static_cast<unsigned long long>(kt.dwHighDateTime) << 32 | kt.dwLowDateTime) + (static_cast<unsigned long long>(ut.dwHighDateTime) << 32 | ut.dwLowDateTime)) / 10000ull;
        {
            const unsigned long long dn = o.door_ns_.load(), ds = o.door_seen_.load(), ls = o.late_skipped_.load(), dd = o.door_dropped_.load();
            std::printf("\n(per second: messages waiting / listed MB / process MB)\ndoor_read=%llu door_ms=%.1f door_ns_per_message_read=%.2f skipped_by_sound_thread=%llu\n", ds, static_cast<double>(dn) / 1e6,
                ds ? static_cast<double>(dn) / static_cast<double>(ds) : 0.0, ls > dd ? ls - dd : 0ull);
        }
        std::printf("door=%d door_dropped=%llu peak_memory_MB=%llu sound_thread_cpu_ms=%llu callbacks=%llu longest_callback_gap_ms=%.1f\n", door,
            static_cast<unsigned long long>(o.door_dropped_.load()), static_cast<unsigned long long>(pmc.PeakWorkingSetSize >> 20), sound_cpu, callbacks, gap_ms);
        std::printf("most waiting at %.1f ms after the start (engine behind then: %d)\n", most_ms, most_behind ? 1 : 0);
        const double secs = static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart);
        const long long waiting = o.waiting_now();
        size_t bytes = 0;
        { std::lock_guard<std::mutex> g(o.lock_); bytes = o.listed_bytes_locked() + o.taken_.capacity(); }
        o.release_blocked_sender();
        stop.store(true);
        sound.join();
        std::printf("group=%d wf=%d exact=%d sent=%llu msgs_per_s=%.0f ns_per_msg=%.2f most_waiting=%lld waiting_end=%lld list_bytes_end=%zu given=%llu skipped_late=%llu\n",
            group ? 1 : 0, wf, exact ? 1 : 0, sent, static_cast<double>(sent) / secs, secs * 1e9 / static_cast<double>(sent ? sent : 1), most, waiting, bytes,
            static_cast<unsigned long long>(o.test_given_), static_cast<unsigned long long>(o.late_skipped_.load()));
        o.fm_discard_queued();
        o.test_wait_ = false; o.test_wall_ = -1;
        o.test_close();
        return 0;
    }
};
} // namespace synths
} // namespace midibn

int main(int argc, char** argv)
{
    using midibn::synths::FmOfflineProbe;
    typedef FmOfflineProbe P;
    if (argc > 1 && std::strcmp(argv[1], "bench") == 0)
        return P::bench(argc > 2 ? std::atof(argv[2]) : 1.0, argc > 3 ? std::atoi(argv[3]) : 2, argc > 4 ? std::atoi(argv[4]) != 0 : true, argc > 5 ? std::atoi(argv[5]) != 0 : true, argc > 6 ? std::atoi(argv[6]) : -1);
    static const char* const wfName[5] = { "Drop", "Wait", "Drop oldest", "Keep note-offs", "Drop oldest notes" };
    static const char* const timingName[3] = { "no delay", "Fixed delay 30 ms", "Exact note timing" };
    int checks = 0, failures = 0, not_run = 0;
    auto compare = [&](const std::string& what, const P::Trace& a, const P::Trace& b, const char* against) {
        ++checks;
        const bool same = a.l == b.l && a.c == b.c && a.p == b.p && a.given == b.given && a.late == b.late && a.in == b.in && a.dropped == b.dropped
            && a.waiting == b.waiting && a.list_bytes == b.list_bytes && a.refused_at == b.refused_at;
        if (!same) {
            ++failures;
            std::printf("FAIL %s: the group path differs from %s (lists %s, counters %s, sound %s; given %llu/%llu, too late %llu/%llu, in %llu/%llu, dropped %llu/%llu)\n",
                what.c_str(), against, a.l == b.l ? "equal" : "DIFFER", a.c == b.c ? "equal" : "DIFFER", a.p == b.p ? "equal" : "DIFFER",
                static_cast<unsigned long long>(a.given), static_cast<unsigned long long>(b.given), static_cast<unsigned long long>(a.late), static_cast<unsigned long long>(b.late),
                static_cast<unsigned long long>(a.in), static_cast<unsigned long long>(b.in), static_cast<unsigned long long>(a.dropped), static_cast<unsigned long long>(b.dropped));
        }
    };
    auto must = [&](bool ok, const std::string& what) { ++checks; if (!ok) { ++failures; std::printf("FAIL %s\n", what.c_str()); } };
    // the group path was taken, many messages at a time, and only inside a send group. `all`: by every message sent
    // (all notes off and System Exclusive go their own way).
    auto taken = [&](const std::string& what, const P::Trace* t, bool all) {
        const P::Trace& g = t[P::Group];
        must(t[P::Single].groups == 0 && t[P::OneByOne].groups == 0, what + ": messages outside a send group took the group path");
        must(g.groups > 0 && g.largest > 1 && (!all || (g.sent > 0 && g.grouped == g.sent)), what + ": the group path was not taken as it must be (" + std::to_string(g.grouped)
            + " of " + std::to_string(g.sent) + " messages in " + std::to_string(g.groups) + " groups, the largest of " + std::to_string(g.largest) + ")");
        std::printf("  %s: %llu of %llu messages took the group path, in %llu groups\n", what.c_str(), static_cast<unsigned long long>(g.grouped), static_cast<unsigned long long>(g.sent), static_cast<unsigned long long>(g.groups));
    };
    for (int wf = 0; wf < 5; ++wf) {
        for (int timing = 0; timing < 3; ++timing) {
            P::Trace t[3];
            bool ok = true;
            for (int p = 0; p < 3; ++p) ok = P::steady(static_cast<P::Path>(p), wf, timing, t[p]) && ok;
            const std::string what = std::string("steady, ") + wfName[wf] + ", " + timingName[timing];
            must(ok, what + ": the engine did not start");
            compare(what, t[P::Group], t[P::Single], "arrays outside a send group");
            compare(what, t[P::Group], t[P::OneByOne], "one call per message");
            taken(what, t, true);
            must(t[P::Group].given > 0 && t[P::Group].in > 0, what + ": nothing was given to the engine");
            std::printf("  %s: in %llu, given %llu, dropped %llu, listed bytes %llu, sound %.16s\n", what.c_str(), static_cast<unsigned long long>(t[2].in),
                static_cast<unsigned long long>(t[2].given), static_cast<unsigned long long>(t[2].dropped), static_cast<unsigned long long>(t[2].list_bytes), t[2].p.c_str());
        }
        if (wf != 1) {
            P::Trace t[3];
            bool ok = true;
            for (int p = 0; p < 3; ++p) ok = P::flood(static_cast<P::Path>(p), wf, t[p]) && ok;
            const std::string what = std::string("flood, ") + wfName[wf];
            must(ok, what + ": the engine did not start");
            compare(what, t[P::Group], t[P::Single], "arrays outside a send group");
            compare(what, t[P::Group], t[P::OneByOne], "one call per message");
            taken(what, t, true);
            must(t[P::Group].late > 0 && t[P::Group].late == t[P::Group].dropped, what + ": no message was skipped as too late, or the skipped ones were not the dropped ones");
            std::printf("  %s: in %llu, given %llu, too late %llu, waiting %lld\n", what.c_str(), static_cast<unsigned long long>(t[2].in),
                static_cast<unsigned long long>(t[2].given), static_cast<unsigned long long>(t[2].late), static_cast<long long>(t[2].waiting));
        }
    }
    {
        P::Trace t[3];
        bool ok = true;
        for (int p = 0; p < 3; ++p) ok = P::wait_release(static_cast<P::Path>(p), t[p]) && ok;
        must(ok, "Wait released: not every message was taken after the release");
        compare("Wait released", t[P::Group], t[P::Single], "arrays outside a send group");
        compare("Wait released", t[P::Group], t[P::OneByOne], "one call per message");
        taken("Wait released", t, false);
        must(t[P::Group].refused_at == 1001, "Wait released: the sender was refused at message " + std::to_string(t[P::Group].refused_at) + ", not at 1001 (the limit of 1000 plus one)");
        std::printf("  Wait released: refused at message %llu, in %llu, given %llu\n", static_cast<unsigned long long>(t[2].refused_at), static_cast<unsigned long long>(t[2].in), static_cast<unsigned long long>(t[2].given));
    }
    {
        for (int p = 0; p < 4; ++p) {
            const P::Path path = (p & 1) ? P::Group : P::Single;
            std::string bad = P::wait_flood(path, p < 2 ? 2000u : 0u);
            // too few judged batches come from a PC that let the engine catch up: played again, then NOT RUN (exit code 2), not a failure
            for (int again = 0; again < 2 && bad.compare(0, 22, "too few batches judged") == 0; ++again) bad = P::wait_flood(path, 2000u);
            if (bad.compare(0, 22, "too few batches judged") == 0) { ++not_run; std::printf("NOT RUN Wait flood (%s): %s\n", path == P::Group ? "send groups" : "arrays outside a send group", bad.c_str()); continue; }
            must(bad.empty(), std::string("Wait flood (") + (path == P::Group ? "send groups" : "arrays outside a send group") + "): " + bad);
        }
    }
    std::printf("fm group tests: %d checks, %d failures, %d not run\n", checks, failures, not_run);
    return failures ? 1 : not_run ? 2 : 0;
}
