// Tests of the synth event buffer (midibn/synth_event_buffer.h, prompt 015 Step 6) and a simulated synth whose costs
// can be set, showing how the sender slows down with the buffer size and the thread that empties the buffer.
//
//   midibn-evbuf-tests              the checks (exit code 0 when every check passes; about 10 seconds)
//   midibn-evbuf-tests --matrix [--csv FILE] [--seconds S] [--cap S]
//                                   the slowdown table: sizes x thread modes x when-full, with a normal and an
//                                   overloaded synth (render longer than the audio block); no checks
//
// The simulated synth: an audio device that asks for a block every block_us (5 ms = 240 frames at 48 kHz), a render
// that takes render_us of processor time per block, and a cost per message handed to the synth (event_cost_us, what
// BASSMIDI's event call or Sonivox's parser costs). The "player" sends a song of song_rate messages per second at
// their due times, as the engine does, and its lag and effective speed are measured as in the player's statistics.
// No device, no sound, no file.
#include "midibn/synth_event_buffer.h"
#include "midibn/synth_event_stage.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <deque>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <mmsystem.h>
#endif

using namespace midibn::output;
using Clock = std::chrono::steady_clock;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* section, const std::string& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL [%s] %s\n", section, what.c_str());
    }
}

double us_since(Clock::time_point t0);
// A busy PC starts a new thread late: waits (at most 30 s) until the thread has reached its call, so a fixed look after it means something.
static void wait_started(const std::atomic<bool>& started)
{
    for (const auto t0 = Clock::now(); !started.load() && us_since(t0) < 30e6;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}
double us_since(Clock::time_point t0) { return std::chrono::duration<double, std::micro>(Clock::now() - t0).count(); }

void busy_us(double us)
{
    if (us <= 0) return;
    const auto end = Clock::now() + std::chrono::nanoseconds(static_cast<int64_t>(us * 1000.0));
    while (Clock::now() < end) {}
}

void wait_until(Clock::time_point t)
{
    for (;;) {
        const auto now = Clock::now();
        if (now >= t) return;
        if (t - now > std::chrono::milliseconds(3)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        else std::this_thread::yield();
    }
}

// A message whose bytes encode its index, so order and integrity can be checked.
struct Msg {
    uint8_t b[64];
    size_t n;
};
Msg make_msg(uint32_t i, bool long_one)
{
    Msg m;
    if (!long_one) {
        m.n = 3;
        m.b[0] = static_cast<uint8_t>(0xB0 | (i & 15));
        m.b[1] = static_cast<uint8_t>((i >> 4) & 127);
        m.b[2] = static_cast<uint8_t>((i >> 11) & 127);
    } else {
        m.n = 12 + (i % 40);
        m.b[0] = 0xF0;
        for (size_t k = 1; k + 1 < m.n; ++k) m.b[k] = static_cast<uint8_t>((i + k) & 127);
        m.b[m.n - 1] = 0xF7;
    }
    return m;
}
bool same(const BufferedEvent& e, const Msg& m) { return e.length == m.n && std::memcmp(e.bytes, m.b, m.n) == 0; }

// ---- deterministic checks (one thread) --------------------------------------------------------------------------------

void test_order_and_wrap()
{
    const char* sec = "order";
    for (uint32_t size : {1u, 2u, 3u, 5u, 64u}) {
        SynthEventBuffer buf(size, 1024);   // small long ring: long messages wrap often
        uint32_t next_in = 0, next_out = 0;
        bool ok = true;
        for (int round = 0; round < 2000 && ok; ++round) {
            const uint32_t burst = 1 + (round % (size + 1));
            for (uint32_t k = 0; k < burst; ++k) {
                const Msg m = make_msg(next_in, (next_in % 3) == 0);
                const PushResult r = buf.push(next_in, m.b, m.n);
                if (accepted(r)) ++next_in;
                else break;
            }
            buf.drain([&](const BufferedEvent& e) {
                const Msg m = make_msg(next_out, (next_out % 3) == 0);
                if (!same(e, m) || e.ts_us != next_out) ok = false;
                ++next_out;
            });
        }
        check(ok, sec, "size " + std::to_string(size) + ": messages come out in order and intact");
        check(next_in == next_out && next_in > 1000, sec, "size " + std::to_string(size) + ": every accepted message delivered (" + std::to_string(next_out) + ")");
    }
}

void test_drop()
{
    const char* sec = "drop";
    SynthEventBuffer buf(16);
    buf.set_size(4);
    int queued = 0, dropped = 0;
    for (uint32_t i = 0; i < 10; ++i) {
        const Msg m = make_msg(i, false);
        const PushResult r = buf.push(i, m.b, m.n);
        if (r == PushResult::Queued) ++queued;
        if (r == PushResult::Dropped) ++dropped;
    }
    check(queued == 4 && dropped == 6, sec, "size 4 holds 4, the other 6 are dropped (" + std::to_string(queued) + "/" + std::to_string(dropped) + ")");
    SynthEventBufferStats s = buf.stats();
    check(s.queued == 4 && s.dropped == 6 && s.fill == 4 && s.peak_fill == 4, sec, "statistics count them");
    std::vector<uint32_t> got;
    buf.drain([&](const BufferedEvent& e) { got.push_back(e.ts_us); });
    check(got.size() == 4 && got[0] == 0 && got[3] == 3, sec, "the oldest four are kept (the newest are dropped)");
    // size 1: one waiting message, never a "mailbox" that overwrites
    buf.set_size(1);
    const Msg a = make_msg(100, false), b = make_msg(101, false);
    check(buf.push(100, a.b, a.n) == PushResult::Queued && buf.push(101, b.b, b.n) == PushResult::Dropped, sec, "size 1 holds exactly one");
    got.clear();
    buf.drain([&](const BufferedEvent& e) { got.push_back(e.ts_us); });
    check(got.size() == 1 && got[0] == 100, sec, "size 1 keeps the first, not the last");
    const std::string text = describe(buf.stats(), WhenFull::Drop);
    check(text.find("refused 7 (7 full)") != std::string::npos, sec, "statistics text: " + text);
}

void test_live_reset()
{
    // "Clear the counters" while playing: every count reads 0 afterwards, nothing is lost or reordered, counting goes on.
    const char* sec = "live reset";
    SynthEventBuffer buf(4);
    uint32_t next_in = 0, next_out = 0;
    bool ok = true;
    for (uint32_t i = 0; i < 10; ++i) {   // 4 queued, 6 dropped
        const Msg m = make_msg(next_in, false);
        if (accepted(buf.push(next_in, m.b, m.n))) ++next_in;
    }
    buf.drain([&](const BufferedEvent& e) { if (e.ts_us != next_out++) ok = false; });
    const Msg m0 = make_msg(next_in, false);
    check(accepted(buf.push(next_in, m0.b, m0.n)), sec, "one message waits while the counts are cleared");
    ++next_in;
    const SynthEventBufferStats before = buf.stats();
    check(before.queued == 5 && before.dropped == 6 && before.delivered == 4, sec, "counts before the clear");
    buf.reset_statistics_live();
    const SynthEventBufferStats z = buf.stats();
    check(z.queued == 0 && z.dropped == 0 && z.delivered == 0 && z.discarded == 0 && z.waited == 0 && z.timed_out == 0 && z.aborted == 0
              && z.invalid == 0 && z.dropped_oldest == 0 && z.wait_total_us == 0 && z.wait_max_us == 0 && z.largest_drain == 0,
          sec, "every count reads 0 right after the clear");
    check(z.fill == 1, sec, "the waiting message is still there (fill is not a count)");
    buf.drain([&](const BufferedEvent& e) { if (e.ts_us != next_out++) ok = false; });
    const SynthEventBufferStats a = buf.stats();
    check(a.delivered == 1 && a.queued == 0 && a.fill == 0, sec, "counting goes on from 0 (delivered 1)");
    check(ok && next_out == next_in, sec, "order intact, nothing lost by the clear");
}

void test_invalid_and_long_room()
{
    const char* sec = "long";
    SynthEventBuffer buf(8, 1024);
    std::vector<uint8_t> big(600, 0x10);
    big[0] = 0xF0; big.back() = 0xF7;
    check(buf.push(0, big.data(), big.size()) == PushResult::Invalid, sec, "a message over half the long ring is refused as invalid");
    check(buf.push(0, big.data(), 0) == PushResult::Invalid, sec, "an empty message is refused");
    std::vector<uint8_t> mid(400, 0x10);
    mid[0] = 0xF0; mid.back() = 0xF7;
    check(buf.push(1, mid.data(), mid.size()) == PushResult::Queued, sec, "400 bytes fit");
    check(buf.push(2, mid.data(), mid.size()) == PushResult::Queued, sec, "800 bytes fit");
    check(buf.push(3, mid.data(), mid.size()) == PushResult::Dropped, sec, "1200 bytes do not (long ring full, Drop)");
    bool intact = true;
    const size_t n = buf.drain([&](const BufferedEvent& e) { if (e.length != 400 || e.bytes[0] != 0xF0 || e.bytes[399] != 0xF7) intact = false; });
    check(n == 2 && intact, sec, "both long messages delivered intact");
    for (int i = 0; i < 50; ++i) {   // the ring end is crossed many times: each message stays in one piece
        bool ok = buf.push(10 + i, mid.data(), mid.size()) == PushResult::Queued;
        size_t got = buf.drain([&](const BufferedEvent& e) { if (e.length != 400 || e.bytes[0] != 0xF0 || e.bytes[399] != 0xF7) ok = false; });
        if (!ok || got != 1) { check(false, sec, "long message " + std::to_string(i) + " across the ring end"); break; }
    }
    check(buf.stats().invalid == 2, sec, "two invalid counted");
}

// (fable-report): one take hands over at most what was waiting when it began, in every "when full" mode, also
// while the sender keeps pushing during the take (here: one new message for every one taken). Before the fix the Drop-the-oldest
// modes took on until the buffer was empty at that instant, which never happens while the sender pushes as fast as it can.
void test_take_ends_at_head()
{
    const char* sec = "take ends at head";
    const WhenFull modes[] = { WhenFull::Drop, WhenFull::Wait, WhenFull::KeepNoteOffs, WhenFull::DropOldest, WhenFull::DropOldestNotes };
    for (WhenFull m : modes) {
        SynthEventBuffer buf(64);
        buf.set_when_full(m);
        const uint8_t on[3] = {0x90, 60, 100};
        for (int i = 0; i < 63; ++i) buf.push(static_cast<uint32_t>(i), on, 3);
        int pushed_during = 0;
        const size_t got = buf.drain([&](const BufferedEvent&) {
            if (pushed_during < 1000) { buf.push(1000u + static_cast<uint32_t>(pushed_during), on, 3); ++pushed_during; }
        });
        char what[96];
        std::snprintf(what, sizeof what, "mode %d: one take hands over at most the 63 that waited (took %zu)", static_cast<int>(m), got);
        check(got <= 63, sec, what);
        std::snprintf(what, sizeof what, "mode %d: the messages pushed during the take wait for the next take", static_cast<int>(m));
        check(buf.drain([](const BufferedEvent&) {}) > 0, sec, what);
    }
}

// in Drop-the-oldest mode the consumer copies a long message into a scratch vector. That vector is
// reserved at construction (and in set_capacity), so even the longest message ever sent never makes the audio thread
// allocate: the address of the delivered bytes stays the same for every long message, the first one included.
void test_scratch_no_allocation()
{
    const char* sec = "scratch";
    SynthEventBuffer buf(8, 4096);
    buf.set_when_full(WhenFull::DropOldest);
    const size_t longest = buf.longest_message();
    check(longest >= 2000, sec, "the longest message is large enough to be a real test");
    std::vector<uint8_t> big(longest, 0x11);
    big[0] = 0xF0; big.back() = 0xF7;
    std::vector<uint8_t> mid(200, 0x22);
    mid[0] = 0xF0; mid.back() = 0xF7;
    auto run = [&](const std::vector<uint8_t>& m, const uint8_t*& addr, bool& intact) {
        const bool pushed = buf.push(1, m.data(), m.size()) == PushResult::Queued;
        size_t got = buf.drain([&](const BufferedEvent& e) {
            addr = e.bytes;
            if (e.length != m.size() || std::memcmp(e.bytes, m.data(), m.size()) != 0) intact = false;
        });
        if (!pushed || got != 1) intact = false;
    };
    const uint8_t* a_mid = nullptr; const uint8_t* a_big1 = nullptr; const uint8_t* a_big2 = nullptr; const uint8_t* a_big3 = nullptr;
    bool intact = true;
    run(mid, a_mid, intact);   // a short long-message first
    run(big, a_big1, intact);  // then the longest one ever
    run(big, a_big2, intact);
    check(intact, sec, "all long messages arrive intact in Drop the oldest");
    check(a_mid == a_big1 && a_big1 == a_big2, sec, "the longest message needs no new buffer (same address as the first long message)");
    check(buf.set_capacity(64), sec, "grow");
    run(mid, a_mid, intact);
    run(big, a_big3, intact);
    check(intact && a_mid == a_big3, sec, "after set_capacity the longest message still needs no new buffer");
}

// (review P3-2, P3-5): the live (source 1) records a reset really skips are counted, when the consumer skips them; a live
// record pushed after the reset is never in that count. An owed live release skipped at the reset counts too.
void test_discard_counts_live()
{
    const char* sec = "discard counts live";
    const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0}, cc[3] = {0xB0, 7, 100};
    auto stamp = [] { return 1u; };
    {
        SynthEventBuffer buf(8);
        buf.push_stamped(stamp, on, 3, 1);
        buf.push_stamped(stamp, cc, 3, 0);
        buf.push_stamped(stamp, off, 3, 1);
        buf.discard_pending();
        buf.push_stamped(stamp, on, 3, 1);   // after the reset
        check(buf.discarded_live_records() == 0, sec, "nothing is counted before the consumer skips");
        size_t live_got = 0;
        buf.drain([&](const BufferedEvent& e) { if (e.source != 0) ++live_got; });
        check(buf.discarded_live_records() == 2 && buf.gone_live_records() == 2 && live_got == 1, sec,
              "the two live records before the reset are counted, the one after it is delivered (counted " +
              std::to_string(buf.discarded_live_records()) + ", delivered " + std::to_string(live_got) + ")");
    }
    {
        SynthEventBuffer buf(2);
        buf.set_when_full(WhenFull::DropOldestNotes);
        buf.set_owe_live_releases(true);
        buf.push_stamped(stamp, off, 3, 1);   // a live release, thrown away to make room below: owed
        buf.push_stamped(stamp, cc, 3, 0);
        buf.push_stamped(stamp, cc, 3, 0);
        check(buf.stats().owed_releases == 1 && buf.evicted_live_records() == 0, sec, "the live release is owed, not lost");
        buf.discard_pending();
        size_t got = 0;
        buf.drain([&](const BufferedEvent& e) { if (e.length != 0) ++got; });
        check(got == 0 && buf.discarded_live_records() == 1 && buf.gone_live_records() == 1, sec,
              "the owed live release skipped at the reset is counted (counted " + std::to_string(buf.discarded_live_records()) + ")");
    }
    // (post-merge review P2-1): "Drop the oldest" throws away live records that are still before the reset mark (the
    // consumer has not skipped them yet). They must be counted as gone, or the desktop output's count of joined played keys never
    // returns to 0 and "Live notes skip the song's queue" stops skipping. Both modes, and both the single push and the batch push.
    for (int mode = 0; mode < 2; ++mode) {
        for (int batch = 0; batch < 2; ++batch) {
            const std::string what = std::string(mode == 0 ? "Drop the oldest" : "Drop oldest notes") + (batch ? ", batch push" : ", single push");
            SynthEventBuffer buf(8);
            buf.set_size(2);
            buf.set_when_full(mode == 0 ? WhenFull::DropOldest : WhenFull::DropOldestNotes);
            buf.set_owe_live_releases(true);
            const uint8_t song[3] = {0xB1, 7, 90};
            buf.push_stamped(stamp, on, 3, 1);   // two played keys join the song's queue
            buf.push_stamped(stamp, cc, 3, 1);
            buf.discard_pending();               // Stop or a jump: the reset mark
            if (batch) {
                const SynthEventBuffer::BatchMessage two[2] = {{song, 3}, {song, 3}};
                buf.push_batch_stamped(stamp, two, 2);
            } else {
                buf.push_stamped(stamp, song, 3, 0);   // full: the oldest (before the mark) are thrown away
                buf.push_stamped(stamp, song, 3, 0);
            }
            size_t got = 0, live_got = 0;
            buf.drain([&](const BufferedEvent& e) { if (e.length != 0) ++got; if (e.source != 0) ++live_got; });
            check(got == 2 && live_got == 0 && buf.gone_live_records() == 2 && buf.evicted_live_records() == 0 &&
                  buf.stats().discarded == 2, sec,
                  what + ": the two played keys thrown away before the reset are counted once, as skipped (gone " +
                  std::to_string(buf.gone_live_records()) + ", evicted " + std::to_string(buf.evicted_live_records()) +
                  ", discarded " + std::to_string(buf.stats().discarded) + ", delivered " + std::to_string(got) + ")");
            buf.drain([](const BufferedEvent&) {});
            check(buf.gone_live_records() == 2, sec, what + ": a later drain does not count them again");
        }
    }
}

void test_discard()
{
    const char* sec = "discard";
    SynthEventBuffer buf(8, 1024);
    for (uint32_t i = 0; i < 3; ++i) { const Msg m = make_msg(i, i == 1); buf.push(i, m.b, m.n); }
    buf.discard_pending();
    for (uint32_t i = 3; i < 5; ++i) { const Msg m = make_msg(i, true); buf.push(i, m.b, m.n); }
    std::vector<uint32_t> got;
    bool intact = true;
    buf.drain([&](const BufferedEvent& e) { got.push_back(e.ts_us); if (!same(e, make_msg(e.ts_us, true))) intact = false; });
    check(got.size() == 2 && got[0] == 3 && got[1] == 4 && intact, sec, "only the messages after the reset are delivered, intact");
    check(buf.stats().discarded == 3, sec, "three skipped and counted");

    // A reset marker gets through a full buffer and keeps its place; markers are not counted as messages.
    SynthEventBuffer tiny(2);
    for (uint32_t i = 0; i < 2; ++i) { const Msg m = make_msg(i, false); tiny.push(i, m.b, m.n); }
    const Msg late = make_msg(9, false);
    check(tiny.push(9, late.b, late.n) == PushResult::Dropped, sec, "size 2 is full");
    tiny.discard_pending();
    check(tiny.push_marker(77, 5), sec, "the reset marker is accepted although the size is full");
    const Msg after = make_msg(10, false);
    check(tiny.push(10, after.b, after.n) == PushResult::Dropped, sec, "messages still respect the size until the consumer catches up");
    std::vector<std::string> seen;
    tiny.drain([&](const BufferedEvent& e) { seen.push_back(e.length == 0 ? "marker " + std::to_string(e.marker) : "msg " + std::to_string(e.ts_us)); });
    check(seen.size() == 1 && seen[0] == "marker 77", sec, "after the reset only the marker comes out");
    const SynthEventBufferStats ms = tiny.stats();
    check(ms.queued == 2 && ms.delivered == 0 && ms.discarded == 2, sec, "statistics: 2 queued, 0 delivered, 2 skipped (markers not counted)");

    // push_stamped: the timestamp is taken when the message is written (after a wait), not before.
    SynthEventBuffer one(1);
    uint32_t calls = 0;
    const Msg x = make_msg(1, false);
    one.push_stamped([&calls] { ++calls; return 1234u; }, x.b, x.n);
    check(one.push_stamped([&calls] { ++calls; return 5678u; }, x.b, x.n) == PushResult::Dropped && calls == 1, sec, "a refused message never asks the clock");
    uint32_t ts = 0;
    one.drain([&](const BufferedEvent& e) { ts = e.ts_us; });
    check(ts == 1234, sec, "the stamped time is the one at writing");
}

// ---- threaded checks ----------------------------------------------------------------------------------------------------

void test_wait_no_loss()
{
    const char* sec = "wait";
    for (uint32_t size : {1u, 2u, 16u}) {
        SynthEventBuffer buf(size);
        buf.set_when_full(WhenFull::Wait);
        std::atomic<uint32_t> next_out{0};
        std::atomic<bool> ok{true};
        SynthEventPump pump;
        pump.start(buf, [&](const BufferedEvent& e) {
            const uint32_t i = next_out.load();
            if (!same(e, make_msg(i, (i % 7) == 0))) ok = false;
            next_out.store(i + 1);
            if ((i % 1000) == 0) busy_us(200);   // now and then a slow synth, so the sender has to wait
        });
        const uint32_t total = 50000;
        uint32_t refused = 0;
        for (uint32_t i = 0; i < total; ++i) {
            const Msg m = make_msg(i, (i % 7) == 0);
            if (!accepted(buf.push(i, m.b, m.n))) ++refused;
        }
        const auto t0 = Clock::now();
        while (next_out.load() < total && us_since(t0) < 2e6) std::this_thread::yield();
        pump.stop();
        const SynthEventBufferStats s = buf.stats();
        check(refused == 0 && next_out.load() == total && ok.load(), sec,
              "size " + std::to_string(size) + ": all " + std::to_string(total) + " delivered in order (" + std::to_string(next_out.load()) + ", refused " + std::to_string(refused) + ")");
        check(s.waited > 0 && s.peak_fill <= size, sec, "size " + std::to_string(size) + ": the sender waited (" + std::to_string(s.waited) + " times), never more than the size waiting");
    }
}

// (owed review of prompt 018, section 3, P3-1): the desktop synth app's pump asks for room, then delivers; the user can
// switch "When full" from a Drop choice to Wait in between. The pump's delivery (push_without_waiting) reads the rule once and never
// waits: with no room in Wait it takes and counts nothing and says "kept" (the message stays in the sending program's ring).
void test_push_without_waiting()
{
    const char* sec = "never wait";
    SynthEventBuffer buf(4);
    buf.set_size(1);
    buf.set_max_wait_ms(0);   // no limit: a wait here would hang the test
    const Msg m = make_msg(1, false);
    buf.set_when_full(WhenFull::Drop);
    bool kept = true;
    check(buf.push_without_waiting(0, m.b, m.n, kept) == PushResult::Queued && !kept, sec, "room: taken");
    check(!buf.room_for(m.n), sec, "now full");
    buf.set_when_full(WhenFull::Wait);   // the switch after the pump's room check
    auto t0 = Clock::now();
    check(buf.push_without_waiting(1, m.b, m.n, kept) == PushResult::Dropped && kept && us_since(t0) < 500000, sec, "Wait, full: kept at once, not waited");
    const SynthEventBufferStats s = buf.stats();
    check(s.queued == 1 && s.dropped == 0 && s.waited == 0 && s.timed_out == 0, sec, "kept: nothing taken or counted");
    buf.set_when_full(WhenFull::Drop);
    check(buf.push_without_waiting(2, m.b, m.n, kept) == PushResult::Dropped && !kept && buf.stats().dropped == 1, sec, "Drop, full: dropped by the rule and counted");
    // The rule flips between Drop and Wait as fast as possible while the pump delivers into the full buffer: no call ever waits.
    std::atomic<bool> run{true};
    std::thread flipper([&] { int i = 0; while (run.load()) buf.set_when_full(++i % 2 ? WhenFull::Wait : WhenFull::Drop); });
    double longest = 0;
    uint64_t kept_n = 0, dropped_n = 0;
    for (int i = 0; i < 200000; ++i) {
        t0 = Clock::now();
        const PushResult r = buf.push_without_waiting(3, m.b, m.n, kept);
        longest = std::max(longest, us_since(t0));
        if (kept) ++kept_n; else if (r == PushResult::Dropped) ++dropped_n;
    }
    run = false;
    flipper.join();
    const SynthEventBufferStats s2 = buf.stats();
    check(s2.waited == 0 && s2.timed_out == 0 && s2.wait_total_us == 0 && s2.queued == 1, sec, "200,000 deliveries while the rule flips: none waited, none taken (" +
        std::to_string(kept_n) + " kept, " + std::to_string(dropped_n) + " dropped, longest " + std::to_string(static_cast<int>(longest / 1000)) + " ms)");
    check(s2.dropped == 1 + dropped_n && kept_n + dropped_n == 200000, sec, "each one either kept (Wait) or dropped and counted (Drop)");
}

void test_timeout_and_abort()
{
    const char* sec = "timeout";
    SynthEventBuffer buf(4);
    buf.set_size(1);
    buf.set_when_full(WhenFull::Wait);
    buf.set_max_wait_ms(30);
    const Msg m = make_msg(1, false);
    buf.push(0, m.b, m.n);
    auto t0 = Clock::now();
    const PushResult r = buf.push(1, m.b, m.n);   // nobody empties the buffer
    const double waited = us_since(t0);
    check(r == PushResult::TimedOut && waited >= 29000 && waited < 1000000, sec, "a full buffer with no reader gives up after the longest wait (" + std::to_string(static_cast<int>(waited / 1000)) + " ms)");
    check(buf.stats().timed_out == 1, sec, "counted as waited too long");

    buf.set_max_wait_ms(5000);
    std::atomic<bool> sending{false};
    std::thread stopper([&] { wait_started(sending); std::this_thread::sleep_for(std::chrono::milliseconds(40)); buf.abort_waits(); });
    t0 = Clock::now();
    sending = true;
    const PushResult r2 = buf.push(2, m.b, m.n);
    const double waited2 = us_since(t0);
    stopper.join();
    check(r2 == PushResult::Aborted && waited2 < 1000000, sec, "Stop releases a waiting sender at once (" + std::to_string(static_cast<int>(waited2 / 1000)) + " ms)");
    check(buf.push(3, m.b, m.n) == PushResult::Aborted, sec, "while stopping, a full buffer refuses at once");
    // "at once" also on a fully loaded PC: the short spin before a wait no longer yields 64 times first (each yield
    // can hand the processor away for a whole time slice). 2,000 messages after Stop, each refused without waiting.
    {
        t0 = Clock::now();
        int refused = 0;
        for (int i = 0; i < 2000; ++i) refused += buf.push(5, m.b, m.n) == PushResult::Aborted;
        const double took = us_since(t0);
        check(refused == 2000 && took < 2000000, sec, "2,000 messages after Stop are refused at once (" + std::to_string(static_cast<int>(took / 1000)) + " ms)");
    }
    buf.resume_waits();
    buf.set_when_full(WhenFull::Drop);
    check(buf.push(4, m.b, m.n) == PushResult::Dropped, sec, "Drop mode after the switch");
}

// ---- (review fable-wait F2): leaving Wait while the sender waits ------------------------------------------------
// The waiting message used to come back "dropped" whatever the new rule was: a note-off refused that "Drop newest notes" or the
// "Drop oldest" choices would have kept, so its note kept sounding (in a "notes" choice, which promises never to do that).
void test_wait_switch_redecides()
{
    const char* sec = "wait switch";
    const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 };
    struct Case { WhenFull to; bool kept; const char* name; };
    const Case cases[] = {
        { WhenFull::KeepNoteOffs, true, "Drop newest notes keeps it (the release reserve)" },
        { WhenFull::DropOldest, true, "Drop oldest events keeps it (the oldest goes)" },
        { WhenFull::DropOldestNotes, true, "Drop oldest notes keeps it (the oldest goes)" },
        { WhenFull::Drop, false, "Drop newest events refuses it (the only rule that does)" },
    };
    for (const Case& c : cases) {
        SynthEventBuffer buf(8);
        buf.set_size(1);
        buf.set_when_full(WhenFull::Wait);
        buf.set_max_wait_ms(5000);
        buf.push(0, on, 3);   // full; nobody empties it
        std::atomic<int> result{-1};
        std::atomic<bool> started{false};
        std::thread sender([&] { started = true; result = static_cast<int>(buf.push(1, off, 3)); });
        wait_started(started);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        const bool was_waiting = result.load() < 0;
        buf.set_when_full(c.to);
        sender.join();
        const PushResult r = static_cast<PushResult>(result.load());
        const SynthEventBufferStats s = buf.stats();
        check(was_waiting && accepted(r) == c.kept, sec, std::string("a waiting note-off, Wait switched away: ") + c.name +
            " (result " + push_result_name(r) + ")");
        check(s.dropped == (c.kept ? 0u : 1u), sec, std::string(c.name) + ": counted once at most (dropped " + std::to_string(s.dropped) + ")");
        // what reaches the synth: the note-off is there, after the note-on unless the oldest was thrown away (a "notes" choice owes it)
        std::vector<uint8_t> got;
        buf.drain([&](const BufferedEvent& ev) { if (ev.length == 3) got.push_back(ev.bytes[0]); });
        const bool off_played = std::find(got.begin(), got.end(), uint8_t(0x80)) != got.end();
        check(off_played == c.kept, sec, std::string(c.name) + ": the note-off reaches the synth");
    }
    // A waiting note-on is decided by the new rule too: "Drop newest notes" refuses it (and counts it once).
    {
        SynthEventBuffer buf(8);
        buf.set_size(1);
        buf.set_when_full(WhenFull::Wait);
        buf.set_max_wait_ms(5000);
        buf.push(0, on, 3);
        std::atomic<int> result{-1};
        std::atomic<bool> started{false};
        std::thread sender([&] { started = true; result = static_cast<int>(buf.push(1, on, 3)); });
        wait_started(started);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        buf.set_when_full(WhenFull::KeepNoteOffs);
        sender.join();
        check(static_cast<PushResult>(result.load()) == PushResult::Dropped && buf.stats().dropped == 1, sec,
            "a waiting note-on, switched to Drop newest notes: refused and counted once");
    }
    // A batch (the phone's synth sends batches): the rest of the batch is decided under the new rule, not refused one by one.
    for (int k = 0; k < 2; ++k) {
        const WhenFull to = k == 0 ? WhenFull::DropOldestNotes : WhenFull::KeepNoteOffs;
        SynthEventBuffer buf(8);
        buf.set_size(1);
        buf.set_when_full(WhenFull::Wait);
        buf.set_max_wait_ms(5000);
        buf.push(0, on, 3);
        const uint8_t x[3] = { 0x80, 60, 0 }, y[3] = { 0x80, 61, 0 }, z[3] = { 0x90, 62, 90 };
        const SynthEventBuffer::BatchMessage msgs[3] = { { x, 3 }, { y, 3 }, { z, 3 } };
        std::atomic<int> got{-1};
        std::atomic<bool> started{false};
        std::thread sender([&] { started = true; got = static_cast<int>(buf.push_batch_stamped([] { return 5u; }, msgs, 3)); });
        wait_started(started);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        buf.set_when_full(to);
        sender.join();
        const SynthEventBufferStats s = buf.stats();
        if (k == 0)
            check(got.load() == 3 && s.dropped == 0 && s.owed_releases == 2, sec, "batch, switched to Drop oldest notes: all 3 taken, both note-offs owed, none dropped (taken " +
                std::to_string(got.load()) + ", owed " + std::to_string(s.owed_releases) + ", dropped " + std::to_string(s.dropped) + ")");
        else
            check(got.load() == 2 && s.dropped == 1 && s.kept_releases == 2, sec, "batch, switched to Drop newest notes: both note-offs kept in the reserve, the note-on dropped (taken " +
                std::to_string(got.load()) + ", kept " + std::to_string(s.kept_releases) + ", dropped " + std::to_string(s.dropped) + ")");
    }
}

// ---- (review fable-wait F7): a release refused by the Wait limit leaves no note sounding --------------------------
void test_wait_limit_release_repair()
{
    const char* sec = "wait limit repair";
    const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 }, on2[3] = { 0x90, 64, 100 };
    {   // the buffer: the marker takes the refused release's place
        SynthEventBuffer buf(8);
        buf.set_size(1);
        buf.set_when_full(WhenFull::Wait);
        buf.set_max_wait_ms(30);
        buf.set_timeout_release_marker(77);
        buf.push(0, on, 3);
        check(buf.push(1, off, 3) == PushResult::TimedOut, sec, "the note-off waits out the limit and is refused");
        check(buf.push(2, on2, 3) == PushResult::TimedOut, sec, "a note-on refused the same way");
        std::vector<int> seen;   // 3-byte messages: their status; markers: -code
        buf.drain([&](const BufferedEvent& ev) { seen.push_back(ev.length == 0 ? -static_cast<int>(ev.marker) : ev.bytes[0]); });
        check(seen.size() == 2 && seen[0] == 0x90 && seen[1] == -77, sec, "the synth gets the note-on, then the release-every-note marker in the note-off's place, and nothing for the refused note-on (" +
            std::to_string(seen.size()) + " items)");
        check(buf.stats().timed_out == 2, sec, "both refusals are still counted as waits that hit the limit");
    }
    {   // through the stage, as every built-in synth uses it: the synth's "release every note" runs after the note-on
        SynthEventStage stage(3);
        EventBufferSettings set;
        set.size = 3;   // two can wait
        set.when_full = WhenFull::Wait;
        set.wait_limit_ms = 30;
        set.intake = IntakeMode::PerBlock;   // nothing is taken until on_audio_block(): a stalled synth
        stage.apply(set);
        std::vector<std::string> order;
        stage.start([&](const BufferedEvent& ev) { order.push_back(ev.bytes[0] == 0x90 ? "on" : "off"); return true; }, nullptr,
            [&] { order.push_back("release every note"); });
        stage.push(on, 3);
        stage.push(on2, 3);
        const PushResult r = stage.push(off, 3);
        stage.on_audio_block();
        std::string seq;
        for (const std::string& s : order) seq += s + "; ";
        check(r == PushResult::TimedOut && order.size() == 3 && order[2] == "release every note", sec, "stage: the timed-out note-off is replaced by releasing every note, in its place: " + seq);
        stage.stop();
    }
}

// ---- (review fable-wait F3): "Drop oldest": a marker in a claimed run the synth refused is applied, not lost ------
// The synth refuses in the middle of a run of messages taken together while the sender has pushed past them (so the run cannot go
// back): the messages are thrown away (or owed), but a "Stop all sound" or reset marker among them must still act, once, before
// anything newer. Removing that repair left every other test green.
void test_marker_in_refused_run()
{
    const char* sec = "marker in refused run";
    for (int notes = 0; notes < 2; ++notes) {
        SynthEventBuffer buf(16);
        buf.set_size(8);
        buf.set_when_full(notes ? WhenFull::DropOldestNotes : WhenFull::DropOldest);
        const uint8_t a[3] = { 0x90, 60, 100 }, b[3] = { 0x90, 61, 100 };
        const uint8_t c[3] = { uint8_t(notes ? 0x80 : 0x90), 60, uint8_t(notes ? 0 : 100) };
        const uint8_t d[3] = { uint8_t(notes ? 0x80 : 0x90), 61, uint8_t(notes ? 0 : 100) };
        buf.push(0, a, 3);
        buf.push(0, b, 3);
        buf.push(0, c, 3);
        check(buf.push_marker(9), sec, "the marker is placed");
        buf.push(0, d, 3);
        std::vector<int> seen;   // note-on: +key, note-off: -key, marker: 1000 + code
        int calls = 0;
        auto sink = [&](const BufferedEvent& ev) -> bool {
            if (ev.length == 0) { seen.push_back(1000 + static_cast<int>(ev.marker)); return true; }   // markers are never refused
            if (++calls == 3) {   // the third message (c): the synth's queue is full, and meanwhile the sender pushes 9 new notes
                for (int k = 0; k < 9; ++k) { const uint8_t e[3] = { 0x90, uint8_t(70 + k), 100 }; buf.push(0, e, 3); }
                return false;
            }
            seen.push_back((ev.bytes[0] & 0xF0) == 0x80 ? -ev.bytes[1] : ev.bytes[1]);
            return true;
        };
        buf.drain_while(sink);
        buf.drain_while(sink);
        int markers = 0;
        size_t marker_at = 0, first_new = seen.size();
        for (size_t i = 0; i < seen.size(); ++i) {
            if (seen[i] == 1009) { ++markers; marker_at = i; }
            if (seen[i] >= 70 && seen[i] < 80 && first_new == seen.size()) first_new = i;
        }
        std::string list;
        for (int v : seen) list += std::to_string(v) + " ";
        const char* mode = notes ? "Drop oldest notes" : "Drop oldest events";
        check(markers == 1 && marker_at < first_new, sec, std::string(mode) + ": the marker acts exactly once, before any newer message (seen: " + list + ")");
        if (notes) {
            const bool both_offs = std::find(seen.begin(), seen.end(), -60) != seen.end() && std::find(seen.begin(), seen.end(), -61) != seen.end();
            check(both_offs, sec, "Drop oldest notes: the two note-offs around the marker are still played (owed)");
        }
    }
}

// ---- the simulated synth ------------------------------------------------------------------------------------------------

struct SimConfig {
    uint32_t size = 4096;
    WhenFull when_full = WhenFull::Wait;
    EventThreadMode mode = EventThreadMode::Separate;   // Separate = immediately; SameAsAudio = once per audio block
    IntakeMode intake = IntakeMode::Immediately;        // Steady overrides `mode`
    uint32_t step_us = 1000;       // Steady: one take every step
    EventTiming timing = EventTiming::Even;
    uint32_t wait_limit_ms = 5000;
    uint32_t block_us = 5000;      // audio block period
    double render_us = 1000;       // processor time to render one block
    double event_cost_us = 1.0;    // processor time to hand one message to the synth
    double song_rate = 20000;      // messages per second in the song
    double song_seconds = 0.5;
    double wall_cap_s = 1.5;       // the run stops here even if the song is not finished (then "capped")
    uint32_t poll_us = 0;          // old name of a 1 ms steady intake: N > 0 means Steady with step N
    uint32_t cluster = 1;          // messages that share one due time (a chord)
    bool record = false;           // keep the time each message was applied (timing report)
};

struct SimResult {
    uint64_t due = 0, sent = 0, accepted_n = 0, refused = 0, delivered = 0;
    double wall_s = 0, song_reached_s = 0, speed = 0, max_lag_ms = 0, end_lag_ms = 0, events_per_s = 0;
    uint64_t blocks = 0, late_blocks = 0, largest_per_block = 0;
    bool capped = false;
    // Timing (record): applied time minus intended time, microseconds; gaps between consecutive applied times.
    double err_median_us = 0, err_p95_us = 0, err_max_us = 0, jitter_p95_us = 0, shift_median_us = 0, shift_p95_us = 0, shift_max_us = 0;
    uint64_t gap_hist[10] = {};
    SynthEventBufferStats buffer;
};

const char* const kGapLabels[10] = { "0 us", "<50 us", "<100 us", "<250 us", "<500 us", "<1 ms", "<2 ms", "<5 ms", "<10 ms", ">=10 ms" };

SimResult simulate(const SimConfig& c)
{
    SynthEventStage stage(std::max<uint32_t>(c.size, 1) + 1);   // c.size = messages that can wait (the stage counts as OmniMIDI: one more)
    EventBufferSettings set;
    set.size = std::max<uint32_t>(c.size, 1) + 1;
    set.when_full = c.when_full;
    set.wait_limit_ms = c.wait_limit_ms;
    set.intake = c.poll_us ? IntakeMode::Steady : c.intake != IntakeMode::Immediately ? c.intake
        : (c.mode == EventThreadMode::SameAsAudio ? IntakeMode::PerBlock : IntakeMode::Immediately);
    set.intake_step_us = c.poll_us ? c.poll_us : c.step_us;
    set.timing = c.timing;
    stage.apply(set);
    std::atomic<bool> running{true};
    std::atomic<uint64_t> delivered{0};
    SimResult res;
    const uint64_t total = static_cast<uint64_t>(c.song_rate * c.song_seconds);
    std::vector<uint64_t> applied, accepted_at;
    if (c.record) { applied.reserve(static_cast<size_t>(total) + 16); accepted_at.reserve(static_cast<size_t>(total) + 16); }
    stage.start([&](const BufferedEvent& ev) {
        busy_us(c.event_cost_us);
        if (c.record) { applied.push_back(stage.event_time_us(ev)); accepted_at.push_back(widen_stamp(ev.ts_us, precise_clock_us())); }
        delivered.fetch_add(1, std::memory_order_relaxed);
        return true;
    }, nullptr, nullptr);

    std::atomic<uint64_t> blocks{0}, late{0};
    std::thread audio([&] {
        const auto start = Clock::now();
        uint64_t k = 0;
        while (running.load()) {
            const auto deadline = start + std::chrono::microseconds(static_cast<int64_t>(k * c.block_us));
            wait_until(deadline);
            stage.on_audio_block();
            busy_us(c.render_us);
            ++k;
            blocks.store(k);
            // The device wants the next block at start + k * block: finishing after that is an audible gap.
            if (Clock::now() > start + std::chrono::microseconds(static_cast<int64_t>(k * c.block_us))) late.fetch_add(1);
        }
    });

    const auto t0 = Clock::now();
    const uint64_t t0_us = precise_clock_us();
    const double cap_us = c.wall_cap_s * 1e6;
    std::vector<double> due_list;
    if (c.record) due_list.reserve(static_cast<size_t>(total) + 16);
    uint64_t i = 0;
    for (; i < total; ++i) {
        const double due_us = static_cast<double>((i / c.cluster) * c.cluster) * 1e6 / c.song_rate;
        const auto due = t0 + std::chrono::nanoseconds(static_cast<int64_t>(due_us * 1000.0));
        if (Clock::now() < due) wait_until(due);
        if (us_since(t0) > cap_us) { res.capped = true; break; }
        const Msg m = make_msg(static_cast<uint32_t>(i), false);
        const PushResult r = stage.push(m.b, m.n);
        if (accepted(r)) { ++res.accepted_n; if (c.record) due_list.push_back(due_us); } else ++res.refused;
        const double lag_ms = (us_since(t0) - due_us) / 1000.0;
        res.max_lag_ms = std::max(res.max_lag_ms, lag_ms);
        res.end_lag_ms = lag_ms;
        res.song_reached_s = due_us / 1e6;
    }
    res.sent = i;
    res.due = total;
    res.wall_s = us_since(t0) / 1e6;
    res.events_per_s = res.wall_s > 0 ? static_cast<double>(res.accepted_n) / res.wall_s : 0;
    // Effective speed as the player shows it: song time played / real time taken.
    res.speed = res.wall_s > 0 ? (res.capped ? res.song_reached_s : c.song_seconds) / std::max(res.wall_s, c.song_seconds) : 0;
    const auto drain_t0 = Clock::now();
    while (delivered.load() < res.accepted_n && us_since(drain_t0) < 2e6) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    running.store(false);
    audio.join();
    stage.stop();
    res.buffer = stage.stats();
    res.delivered = delivered.load();
    res.blocks = blocks.load();
    res.late_blocks = late.load();
    res.largest_per_block = res.buffer.largest_drain;
    if (c.record && applied.size() == due_list.size() && !applied.empty()) {
        std::vector<double> err(applied.size());
        for (size_t k = 0; k < applied.size(); ++k) err[k] = static_cast<double>(static_cast<int64_t>(applied[k]) - static_cast<int64_t>(t0_us)) - due_list[k];
        std::vector<double> sorted = err;
        std::sort(sorted.begin(), sorted.end());
        res.err_median_us = sorted[sorted.size() / 2];
        res.err_p95_us = sorted[static_cast<size_t>(static_cast<double>(sorted.size() - 1) * 0.95)];
        res.err_max_us = sorted.back();
        // Jitter: how far the error moves from message to message (the spread around the median error).
        std::vector<double> dev(err.size());
        for (size_t k = 0; k < err.size(); ++k) dev[k] = std::fabs(err[k] - res.err_median_us);
        std::sort(dev.begin(), dev.end());
        res.jitter_p95_us = dev[static_cast<size_t>(static_cast<double>(dev.size() - 1) * 0.95)];
        // How far the take moved each event from the moment the buffer accepted it (0 for Even by definition).
        std::vector<double> shift(applied.size());
        for (size_t k = 0; k < applied.size(); ++k) shift[k] = static_cast<double>(static_cast<int64_t>(applied[k]) - static_cast<int64_t>(accepted_at[k]));
        std::sort(shift.begin(), shift.end());
        res.shift_median_us = shift[shift.size() / 2];
        res.shift_p95_us = shift[static_cast<size_t>(static_cast<double>(shift.size() - 1) * 0.95)];
        res.shift_max_us = shift.back();
        static const double edges[9] = { 0.5, 50, 100, 250, 500, 1000, 2000, 5000, 10000 };
        for (size_t k = 1; k < applied.size(); ++k) {
            const double g = static_cast<double>(applied[k] - applied[k - 1]);
            int b = 9;
            for (int e = 0; e < 9; ++e) if (g < edges[e]) { b = e; break; }
            ++res.gap_hist[b];
        }
    }
    return res;
}

std::string sim_label(const SimConfig& c)
{
    char b[200];
    const bool steady = c.poll_us || c.intake == IntakeMode::Steady;
    std::string intake = steady ? "steady " + std::to_string((c.poll_us ? c.poll_us : c.step_us)) + " us"
        : (c.intake == IntakeMode::PerBlock || c.mode == EventThreadMode::SameAsAudio) ? "once per block" : "immediately";
    std::snprintf(b, sizeof b, "size %u, %s, %s, render %.1f of %.1f ms", c.size, when_full_name(c.when_full), intake.c_str(), c.render_us / 1000.0, c.block_us / 1000.0);
    return b;
}

void test_simulation()
{
    const char* sec = "sim";
    SimConfig base;
    base.song_seconds = 0.4;
    base.wall_cap_s = 0.8;

    SimConfig same1 = base; same1.size = 1; same1.mode = EventThreadMode::SameAsAudio;
    const SimResult r_same1 = simulate(same1);
    // Hard limit by construction: the audio thread takes at most `size` messages per block.
    check(r_same1.largest_per_block <= 1, sec, sim_label(same1) + ": at most 1 message per audio block (" + std::to_string(r_same1.largest_per_block) + ")");
    check(r_same1.refused == 0 && r_same1.delivered == r_same1.accepted_n, sec, sim_label(same1) + ": nothing missed (" + std::to_string(r_same1.delivered) + ")");
    check(r_same1.capped && r_same1.speed < 0.05, sec, sim_label(same1) + ": a very strong slowdown (speed " + std::to_string(r_same1.speed) + ")");

    SimConfig same64 = same1; same64.size = 64;
    const SimResult r_same64 = simulate(same64);
    check(r_same64.largest_per_block <= 64 && r_same64.speed > r_same1.speed * 5, sec, sim_label(same64) + ": a bigger buffer slows down much less (speed " + std::to_string(r_same64.speed) + ")");

    SimConfig sep1 = base; sep1.size = 1; sep1.mode = EventThreadMode::Separate;
    const SimResult r_sep1 = simulate(sep1);
    check(r_sep1.refused == 0 && r_sep1.delivered == r_sep1.accepted_n, sec, sim_label(sep1) + ": nothing missed");
    check(r_sep1.speed > r_same1.speed * 5, sec, sim_label(sep1) + ": the separate thread slows down far less than the same thread at the same size ("
                                                  + std::to_string(r_sep1.speed) + " vs " + std::to_string(r_same1.speed) + ")");

    SimConfig poll1 = sep1; poll1.poll_us = 1000;
    const SimResult r_poll1 = simulate(poll1);
    check(r_poll1.refused == 0 && r_poll1.delivered == r_poll1.accepted_n, sec, sim_label(poll1) + ", OmniMIDI-like hand-over: nothing missed");
    check(r_poll1.speed < 0.25 && r_poll1.speed < r_sep1.speed, sec, sim_label(poll1) + ", OmniMIDI-like hand-over (1 ms): the artificial slowdown appears (speed "
                                                  + std::to_string(r_poll1.speed) + " vs " + std::to_string(r_sep1.speed) + " woken at once)");

    SimConfig drop1 = same1; drop1.when_full = WhenFull::Drop;
    const SimResult r_drop1 = simulate(drop1);
    check(!r_drop1.capped && r_drop1.speed > 0.9 && r_drop1.refused > r_drop1.due / 2, sec, sim_label(drop1) + ": Drop keeps time and skips most messages (speed "
                                                  + std::to_string(r_drop1.speed) + ", refused " + std::to_string(r_drop1.refused) + " of " + std::to_string(r_drop1.due) + ")");
}

// ---- prompt 016: the new modes, resize, limits, steady intake --------------------------------------------------------------

void test_drop_oldest()
{
    const char* sec = "oldest";
    SynthEventBuffer buf(4);
    buf.set_when_full(WhenFull::DropOldest);
    for (uint32_t i = 0; i < 10; ++i) { const Msg m = make_msg(i, (i % 3) == 0); buf.push(i, m.b, m.n); }
    std::vector<uint32_t> got;
    bool intact = true;
    buf.drain([&](const BufferedEvent& e) { got.push_back(e.ts_us); if (!same(e, make_msg(e.ts_us, (e.ts_us % 3) == 0))) intact = false; });
    SynthEventBufferStats s = buf.stats();
    check(got.size() == 4 && got[0] == 6 && got[3] == 9 && intact, sec, "size 4 keeps the newest four (6..9), intact");
    check(s.dropped_oldest == 6 && s.dropped == 0 && s.queued == 10 && s.delivered == 4, sec, "six oldest counted as dropped");

    // Threaded conservation: a sender as fast as it can against a slow consumer; every message is played or counted, in order,
    // and the very last one (the freshest) is among those played.
    for (uint32_t size : {2u, 16u, 256u}) {
        SynthEventStage stage(size + 1);
        EventBufferSettings set;
        set.size = size + 1;
        set.when_full = WhenFull::DropOldest;
        stage.apply(set);
        std::atomic<uint64_t> played{0}, last{0};
        std::atomic<bool> ordered{true};
        stage.start([&](const BufferedEvent& e) {
            const uint64_t id = static_cast<uint64_t>(e.bytes[1]) | (static_cast<uint64_t>(e.bytes[2]) << 7) | (static_cast<uint64_t>(e.ts_us) << 14);
            (void)id;
            const uint32_t v = e.ts_us;
            if (played.load() > 0 && v <= last.load()) ordered = false;
            last = v;
            played.fetch_add(1);
            busy_us(3);
            return true;
        }, nullptr, nullptr);
        const uint32_t total = 150000;
        for (uint32_t i = 0; i < total; ++i) {
            // the stamp carries the index so the consumer can check the order
            const Msg m = make_msg(i, (i % 211) == 0);
            stage.buffer().push(i, m.b, m.n);
        }
        const auto t0 = Clock::now();
        while (!stage.buffer().empty() && us_since(t0) < 30e6) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        stage.stop();
        const SynthEventBufferStats st = stage.stats();
        check(played.load() + st.dropped_oldest + st.dropped == total && st.timed_out == 0 && st.aborted == 0, sec,
              "size " + std::to_string(size) + ": every message played or counted (played " + std::to_string(played.load()) + ", oldest dropped " +
              std::to_string(st.dropped_oldest) + ", newest refused " + std::to_string(st.dropped) + " of " + std::to_string(total) + ")");
        check(ordered.load() && last.load() == total - 1, sec, "size " + std::to_string(size) + ": played in order, the freshest message last (ordered " + std::to_string(ordered.load()) + ", last " + std::to_string(last.load()) + ", dropped newest " + std::to_string(st.dropped) + ")");
        check(st.dropped_oldest > 0, sec, "size " + std::to_string(size) + ": the consumer was slower than the sender");
    }
}

// Drop the oldest never leaves a note sounding. A song's release (note-off, pedal up, all notes off, all sound off) that
// is the oldest waiting message when room is needed is set aside ("owed") and still played, with its own time stamp, before anything
// newer; a second release of the same key thrown away while the first is still owed is merged into it (counted as dropped).
struct KeyState {
    bool on[16][128] = {};
    bool pedal[16] = {};
    void apply(const BufferedEvent& e)
    {
        if (e.length != 3) return;
        const int ch = e.bytes[0] & 15, st = e.bytes[0] & 0xF0;
        if (st == 0x90 && e.bytes[2] != 0) on[ch][e.bytes[1]] = true;
        else if (st == 0x80 || st == 0x90) on[ch][e.bytes[1]] = false;
        else if (st == 0xB0 && (e.bytes[1] == 120 || e.bytes[1] == 123)) for (bool& k : on[ch]) k = false;
        else if (st == 0xB0 && e.bytes[1] == 64) pedal[ch] = e.bytes[2] >= 64;
    }
    int sounding() const
    {
        int n = 0;
        for (int ch = 0; ch < 16; ++ch) { if (pedal[ch]) ++n; for (bool k : on[ch]) n += k ? 1 : 0; }
        return n;
    }
};

void test_drop_oldest_owes_releases()
{
    const char* sec = "oldest-owed";
    // The messages of this test, numbered: 0 note-on, 1 its note-off, 2 pedal down, 3 pedal up, 4..7 volume changes (the number is
    // the value). The batch push stamps a whole batch with one clock reading, so the number is read from the bytes.
    static const uint8_t msgs[8][3] = {{0x90, 60, 100}, {0x80, 60, 0}, {0xB0, 64, 127}, {0xB0, 64, 0},
                                       {0xB1, 7, 4}, {0xB1, 7, 5}, {0xB1, 7, 6}, {0xB1, 7, 7}};
    auto number = [](const BufferedEvent& e) {
        for (uint32_t i = 0; i < 8; ++i) if (e.length == 3 && std::memcmp(e.bytes, msgs[i], 3) == 0) return i;
        return 99u;
    };
    for (int batch = 0; batch < 2; ++batch) {
        const std::string how = batch ? "batch push: " : "single push: ";
        SynthEventBuffer buf(4);
        buf.set_when_full(WhenFull::DropOldestNotes);   // the owed releases are kept by Drop oldest notes only
        KeyState keys;
        std::vector<uint32_t> got;
        auto sink = [&](const BufferedEvent& e) { got.push_back(number(e)); keys.apply(e); };
        auto send = [&](uint32_t from, uint32_t to) {
            if (!batch) { for (uint32_t i = from; i < to; ++i) buf.push(i, msgs[i], 3); return; }
            std::vector<SynthEventBuffer::BatchMessage> list;
            for (uint32_t i = from; i < to; ++i) list.push_back({msgs[i], 3});
            buf.push_batch_stamped([from] { return from; }, list.data(), list.size());
        };
        send(0, 1); buf.drain(sink);   // the note starts and is played
        send(1, 8);                    // its note-off, the pedal down and up wait; the volume changes need the room
        buf.drain(sink);
        const SynthEventBufferStats s = buf.stats();
        check(keys.sounding() == 0, sec, how + "the thrown-away note-off and pedal up are still played: no note left sounding (sounding " +
              std::to_string(keys.sounding()) + ")");
        check(got == std::vector<uint32_t>({0, 1, 3, 4, 5, 6, 7}), sec, how + "in their own places, before anything newer (played " +
              std::to_string(got.size()) + ")");
        check(s.dropped_oldest == 1 && s.dropped == 0 && s.queued == 8 && s.delivered == 7, sec,
              how + "only the pedal down counts as dropped; the owed releases count as played (dropped oldest " + std::to_string(s.dropped_oldest) +
              ", played " + std::to_string(s.delivered) + ")");
    }
    // The owed release keeps its own time stamp.
    {
        SynthEventBuffer buf(1);
        buf.set_when_full(WhenFull::DropOldestNotes);
        std::vector<uint32_t> stamps;
        buf.push(10, msgs[1], 3); buf.push(20, msgs[4], 3);
        buf.drain([&](const BufferedEvent& e) { stamps.push_back(e.ts_us); });
        check(stamps == std::vector<uint32_t>({10, 20}), sec, "the owed note-off is played with its own stamp, then the newer message");
    }
    // A second release of the same key, thrown away while the first is still owed, is merged into it: one is played, one counted dropped.
    {
        SynthEventBuffer buf(2);
        buf.set_when_full(WhenFull::DropOldestNotes);
        KeyState keys;
        std::vector<uint32_t> got;
        const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0}, cc[3] = {0xB0, 7, 100};
        buf.push(0, on, 3);
        buf.drain([&](const BufferedEvent& e) { keys.apply(e); });
        buf.push(1, off, 3); buf.push(2, on, 3); buf.push(3, off, 3); buf.push(4, cc, 3); buf.push(5, cc, 3);
        buf.drain([&](const BufferedEvent& e) { got.push_back(e.ts_us); keys.apply(e); });
        const SynthEventBufferStats s = buf.stats();
        check(keys.sounding() == 0 && got == std::vector<uint32_t>({1, 4, 5}) && s.dropped_oldest == 2 && s.delivered == 4, sec,
              "a repeated release of an owed key merges into the first (played " + std::to_string(got.size()) + ", dropped oldest " +
              std::to_string(s.dropped_oldest) + ")");
    }
    // Threaded: note-on and note-off pairs on many keys, as fast as possible, against a slow consumer: every note started is ended,
    // the order of what is played is kept, and every message is played or counted.
    for (uint32_t size : {2u, 16u, 256u}) {
        SynthEventStage stage(size + 1);
        EventBufferSettings set;
        set.size = size + 1;
        set.when_full = WhenFull::DropOldestNotes;
        stage.apply(set);
        std::atomic<uint64_t> played{0};
        std::atomic<bool> ordered{true};
        uint32_t last = 0;
        KeyState keys;
        stage.start([&](const BufferedEvent& e) {
            if (played.load() > 0 && e.ts_us <= last) ordered = false;
            last = e.ts_us;
            keys.apply(e);
            played.fetch_add(1);
            busy_us(3);
            return true;
        }, nullptr, nullptr);
        const uint32_t total = 150000;
        const auto p0 = Clock::now();
        for (uint32_t i = 0; i < total; i += 2) {
            const uint8_t ch = static_cast<uint8_t>((i / 256) & 15), key = static_cast<uint8_t>((i / 2) & 127);
            const uint8_t on[3] = {static_cast<uint8_t>(0x90 | ch), key, 100}, off[3] = {static_cast<uint8_t>(0x80 | ch), key, 0};
            stage.buffer().push(i, on, 3);
            stage.buffer().push(i + 1, off, 3);
        }
        const double push_us = us_since(p0);
        const auto t0 = Clock::now();
        while (!stage.buffer().empty() && us_since(t0) < 30e6) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        stage.stop();
        const SynthEventBufferStats st = stage.stats();
        std::printf("  oldest-owed size %u: %u messages pushed in %.1f ms (%.0f ns each), played %llu, oldest dropped %llu\n", size, total,
                    push_us / 1000.0, push_us * 1000.0 / total, static_cast<unsigned long long>(played.load()),
                    static_cast<unsigned long long>(st.dropped_oldest));
        check(keys.sounding() == 0, sec, "size " + std::to_string(size) + ": no note left sounding after a flood (sounding " +
              std::to_string(keys.sounding()) + ", oldest dropped " + std::to_string(st.dropped_oldest) + ")");
        check(ordered.load() && played.load() + st.dropped_oldest + st.dropped == total, sec, "size " + std::to_string(size) +
              ": in order, every message played or counted (played " + std::to_string(played.load()) + " of " + std::to_string(total) + ")");
    }
    // Drop oldest events is purely event-based: a thrown-away note-off is NOT played afterwards (nothing is owed);
    // it is counted as dropped, the order of what is played is kept, and the note may be left sounding (the user's accepted trade-off).
    for (int batch = 0; batch < 2; ++batch) {
        const std::string how = batch ? "events, batch push: " : "events, single push: ";
        SynthEventBuffer buf(4);
        buf.set_when_full(WhenFull::DropOldest);
        KeyState keys;
        std::vector<uint32_t> got;
        auto sink = [&](const BufferedEvent& e) { got.push_back(number(e)); keys.apply(e); };
        auto send = [&](uint32_t from, uint32_t to) {
            if (!batch) { for (uint32_t i = from; i < to; ++i) buf.push(i, msgs[i], 3); return; }
            std::vector<SynthEventBuffer::BatchMessage> list;
            for (uint32_t i = from; i < to; ++i) list.push_back({msgs[i], 3});
            buf.push_batch_stamped([from] { return from; }, list.data(), list.size());
        };
        send(0, 1); buf.drain(sink);
        send(1, 8);
        buf.drain(sink);
        const SynthEventBufferStats s = buf.stats();
        check(s.owed_releases == 0 && s.dropped_oldest == 3 && s.delivered == 5, sec, how + "the note-off is thrown away and not played later (owed " +
              std::to_string(s.owed_releases) + ", dropped oldest " + std::to_string(s.dropped_oldest) + ", played " + std::to_string(s.delivered) + ")");
        check(got == std::vector<uint32_t>({0, 4, 5, 6, 7}), sec, how + "only the newest four (and the first one) are played, in order (played " +
              std::to_string(got.size()) + ")");
        check(keys.sounding() == 1, sec, how + "the note is left sounding, as the user accepted for the events choices (sounding " +
              std::to_string(keys.sounding()) + ")");
    }
}

void test_keep_note_offs()
{
    const char* sec = "keepoffs";
    SynthEventBuffer buf(8);
    buf.set_when_full(WhenFull::KeepNoteOffs);
    const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 }, off2[3] = { 0x90, 61, 0 }, pedal[3] = { 0xB0, 64, 0 }, cc[3] = { 0xB0, 7, 1 };
    int q = 0;
    for (int i = 0; i < 8; ++i) q += accepted(buf.push(0, on, 3));
    check(q == 8 && buf.push(0, on, 3) == PushResult::Dropped, sec, "a full buffer refuses a note-on");
    check(accepted(buf.push(0, off, 3)) && accepted(buf.push(0, off2, 3)) && accepted(buf.push(0, pedal, 3)), sec, "note-off, note-on with velocity 0 and pedal release use the reserve");
    check(buf.push(0, cc, 3) == PushResult::Dropped, sec, "an ordinary controller does not");
    int extra = 0;
    for (int i = 0; i < 200; ++i) extra += accepted(buf.push(0, off, 3));
    const SynthEventBufferStats s = buf.stats();
    check(s.kept_releases == 3 + static_cast<uint64_t>(extra) && 8 + s.kept_releases == SynthEventBuffer::reserve_for(8) + 8, sec,
          "releases fill exactly the reserve (" + std::to_string(s.kept_releases) + " of " + std::to_string(SynthEventBuffer::reserve_for(8)) + ")");
    check(s.queued + s.dropped == 8 + 1 + 3 + 1 + 200, sec, "every message accepted or counted");
    uint64_t n = buf.drain([](const BufferedEvent&) {});
    check(n == s.queued, sec, "everything accepted is delivered");
}

// a group arriving into a full buffer with Drop oldest makes room for itself in one step (evict_block). It must throw away
// exactly what the one-by-one path throws away: the same messages kept in the same order, owed releases (Drop oldest notes) still
// played in their places, markers never thrown away, messages before a reset mark counted as discarded, the same counters.
// (12-12): Drop the oldest, a sender pushing group after group must not keep the consumer out of the ring. Before the fix the
// sender re-took the ring's mutex at once after each group and the consumer, asleep in the mutex, took 0 to 400 of 10,501 messages
// sent at one moment (size 4,096), so up to 6,406 of the oldest were thrown away; the lock-free modes took about 10,400. Here: 12,800
// messages in groups of 64 as fast as possible against a consumer that is already running; the consumer must take a fair share while
// they arrive (at least a quarter; a busy machine can starve it for an attempt, so up to 40 attempts are made and 3 of them must reach a quarter; 12-12 on a busy PC best-of-5 missed 3 runs in 40, at 960, 1344 and 3072; the old code reached a quarter in 2 of 10 runs of 40 attempts, one attempt in 200, so 3 in 40 is out of its reach), every message is either
// delivered or counted as dropped, and what is delivered keeps its order.
void test_consumer_gets_in()
{
    const char* sec = "consumer-gets-in";
    const uint32_t kGroups = 200, kGroup = 64, kTotal = kGroups * kGroup;
    uint64_t best = 0;
    bool counted = true, ordered = true;
    int attempts = 0, reached = 0;
    for (int attempt = 0; attempt < 40 && reached < 3; ++attempt) {
        ++attempts;
        SynthEventBuffer buf(4095);
        buf.set_size(4095);
        buf.set_when_full(WhenFull::DropOldest);
        std::atomic<bool> run{true}, started{false};
        std::atomic<uint64_t> taken{0};
        int last = -1;
        std::thread consumer([&] {
            while (run.load()) {
                buf.drain([&](const BufferedEvent& e) {
                    const int v = e.bytes[1] | (e.bytes[2] << 7);
                    if (v <= last) ordered = false;
                    last = v;
                    taken.fetch_add(1);
                });
                started.store(true);
            }
        });
        while (!started.load()) std::this_thread::yield();
        uint8_t bytes[kGroup][3];
        SynthEventBuffer::BatchMessage msgs[kGroup];
        for (uint32_t g = 0; g < kGroups; ++g) {
            for (uint32_t k = 0; k < kGroup; ++k) {
                const uint32_t v = g * kGroup + k;
                bytes[k][0] = 0x90; bytes[k][1] = static_cast<uint8_t>(v & 0x7F); bytes[k][2] = static_cast<uint8_t>((v >> 7) & 0x7F);
                msgs[k].data = bytes[k];
                msgs[k].length = 3;
            }
            buf.push_batch_stamped([] { return 1u; }, msgs, kGroup);
        }
        const uint64_t during = taken.load();
        run.store(false);
        consumer.join();
        buf.drain([&](const BufferedEvent&) { taken.fetch_add(1); });
        const SynthEventBufferStats s = buf.stats();
        if (taken.load() + s.dropped_oldest != kTotal || s.queued != kTotal) counted = false;
        best = std::max(best, during);
        if (during * 4 >= kTotal) ++reached;
    }
    check(counted, sec, "every message delivered or counted as dropped");
    check(ordered, sec, "delivered in order");
    check(reached >= 3, sec, "the consumer took at least a quarter of " + std::to_string(kTotal) + " while they arrived in only " + std::to_string(reached) + " of " + std::to_string(attempts) + " attempts (3 needed; best " + std::to_string(best) + ")");
    std::printf("  consumer-gets-in: best %llu of %u, a quarter reached %d times in %d attempt(s)\n", static_cast<unsigned long long>(best), kTotal, reached, attempts);
}

void test_full_group_eviction()
{
    const char* sec = "full-group";
    auto grab = [](std::vector<std::string>& out) {
        return [&out](const BufferedEvent& e) {
            if (e.length == 0) out.push_back("marker " + std::to_string(e.marker));
            else out.push_back(std::to_string(e.ts_us) + ":" + std::string(reinterpret_cast<const char*>(e.bytes), e.length));
        };
    };
    auto same_counters = [](const SynthEventBufferStats& x, const SynthEventBufferStats& y) {
        return x.queued == y.queued && x.dropped == y.dropped && x.dropped_oldest == y.dropped_oldest && x.owed_releases == y.owed_releases &&
               x.invalid == y.invalid && x.delivered == y.delivered && x.discarded == y.discarded;   // (peak_fill: the batch reads it once per group, so a marker can make it differ by one)
    };
    // 1. Explicit: size 8 full with 0..7; a group of 5 (8..12) throws away 0..4 and keeps 5..12 in order; counted once each.
    {
        SynthEventBuffer buf(8);
        buf.set_when_full(WhenFull::DropOldest);
        for (uint32_t i = 0; i < 8; ++i) { const Msg m = make_msg(i, false); buf.push(i, m.b, m.n); }
        std::vector<Msg> g;
        std::vector<SynthEventBuffer::BatchMessage> bm;
        for (uint32_t i = 8; i < 13; ++i) g.push_back(make_msg(i, false));
        for (const Msg& m : g) bm.push_back({ m.b, m.n });
        const size_t got = buf.push_batch_stamped([] { return 8u; }, bm.data(), bm.size());
        std::vector<uint32_t> ts;
        bool intact = true;
        uint32_t idx = 5;
        buf.drain([&](const BufferedEvent& e) { ts.push_back(e.ts_us); if (!same(e, make_msg(idx++, false))) intact = false; });
        const SynthEventBufferStats s = buf.stats();
        check(got == 5 && ts == std::vector<uint32_t>({5, 6, 7, 8, 8, 8, 8, 8}) && intact, sec, "a group of 5 into a full buffer of 8 keeps 5..12 in order, intact");
        check(s.dropped_oldest == 5 && s.dropped == 0 && s.queued == 13 && s.delivered == 8 && s.peak_fill == 8, sec, "five oldest counted as dropped, once each");
    }
    // 2. A marker in front is never thrown away: the group stops there and the rest is refused (counted as dropped), as one by one.
    {
        SynthEventBuffer one(4), buf(4);
        std::vector<Msg> g;
        std::vector<SynthEventBuffer::BatchMessage> bm;
        for (uint32_t i = 5; i < 8; ++i) g.push_back(make_msg(i, false));
        for (const Msg& m : g) bm.push_back({ m.b, m.n });
        for (SynthEventBuffer* b : { &one, &buf }) {
            b->set_when_full(WhenFull::DropOldest);
            const Msg a = make_msg(1, false);
            b->push(1, a.b, a.n);
            b->push_marker(77, 2);
            for (uint32_t i = 3; i < 5; ++i) { const Msg m = make_msg(i, false); b->push(i, m.b, m.n); }
        }
        size_t want = 0;
        for (const Msg& m : g) if (accepted(one.push(5, m.b, m.n))) ++want;
        const size_t got = buf.push_batch_stamped([] { return 5u; }, bm.data(), bm.size());
        std::vector<std::string> out, ref;
        buf.drain(grab(out));
        one.drain(grab(ref));
        const SynthEventBufferStats s = buf.stats();
        check(got == want && out == ref && !out.empty() && out[0] == "marker 77", sec,
              "a marker in front stays; the group throws away only the message before it (as one by one: " + std::to_string(got) + " taken)");
        check(s.dropped_oldest == 1 && s.dropped == 3 - got && same_counters(s, one.stats()), sec, "one thrown away (dropped oldest), the rest refused (dropped)");
    }
    // 3. Drop oldest notes: releases thrown away to make room are owed and played first, in order; nothing left sounding.
    {
        SynthEventBuffer buf(16);
        buf.set_when_full(WhenFull::DropOldestNotes);
        KeyState keys;
        std::vector<uint8_t> played;
        auto sink = [&](const BufferedEvent& e) { keys.apply(e); if (e.length == 3) played.push_back(e.bytes[1]); };
        std::vector<std::array<uint8_t, 3>> notes;
        for (uint8_t n = 40; n < 48; ++n) notes.push_back({ 0x90, n, 100 });
        for (uint8_t n = 40; n < 48; ++n) notes.push_back({ 0x80, n, 0 });
        std::vector<SynthEventBuffer::BatchMessage> first;
        for (auto& m : notes) first.push_back({ m.data(), 3 });
        buf.push_batch_stamped([] { return 1u; }, first.data(), 8);   // the note-ons are played
        buf.drain(sink);
        buf.push_batch_stamped([] { return 2u; }, first.data() + 8, 8);   // their note-offs wait, then 16 controller changes need the room
        std::vector<std::array<uint8_t, 3>> cc;
        for (uint8_t v = 0; v < 16; ++v) cc.push_back({ 0xB2, 7, v });
        std::vector<SynthEventBuffer::BatchMessage> second;
        for (auto& m : cc) second.push_back({ m.data(), 3 });
        buf.push_batch_stamped([] { return 3u; }, second.data(), second.size());
        buf.drain(sink);
        const SynthEventBufferStats s = buf.stats();
        bool releases_first = played.size() == 8 + 8 + 16;
        for (size_t i = 0; releases_first && i < 8; ++i) if (played[8 + i] != 40 + i) releases_first = false;
        check(keys.sounding() == 0 && releases_first, sec, "drop oldest notes: the eight thrown-away note-offs are still played, first and in order");
        check(s.owed_releases == 8 && s.dropped_oldest == 0 && s.queued == 32 && s.delivered == 32, sec, "drop oldest notes: eight owed, none counted as dropped");
    }
    // 4. Against the one-by-one path, many random rounds: groups of 1..64 (some short, some long, some empty or a release), markers,
    // resets, the synth taking some now and then; sizes from smaller than a group to the default 4,096.
    const WhenFull modes[] = { WhenFull::DropOldest, WhenFull::DropOldestNotes };
    for (int mi = 0; mi < 2; ++mi) {
        for (uint32_t size : {5u, 64u, 200u, 4096u}) {
            SynthEventBuffer one(size), many(size);
            one.set_when_full(modes[mi]);
            many.set_when_full(modes[mi]);
            one.set_size(size);
            many.set_size(size);
            uint32_t seed = 777u + size * 3u + static_cast<uint32_t>(mi);
            auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
            uint32_t next = 0;
            bool all_same = true;
            const int rounds = size >= 4096 ? 400 : 200;
            for (int round = 0; round < rounds; ++round) {
                std::vector<Msg> msgs;
                const int n = 1 + static_cast<int>(rnd() % 64);
                for (int i = 0; i < n; ++i) {
                    Msg m = make_msg(next, (rnd() % 23) == 0);
                    const uint32_t r = rnd() % 11;
                    if (r == 0) { m.b[0] = static_cast<uint8_t>(0x80 | (next & 15)); m.b[2] = 0; m.n = 3; }   // a release
                    else if (r == 1) { m.b[0] = static_cast<uint8_t>(0xB0 | (next & 15)); m.b[1] = 64; m.b[2] = 0; m.n = 3; }   // pedal up
                    else if (r == 2 && (rnd() % 8) == 0) m.n = 0;   // empty: invalid
                    msgs.push_back(m);
                    ++next;
                }
                std::vector<SynthEventBuffer::BatchMessage> bm;
                for (const Msg& m : msgs) { one.push(7, m.b, m.n); bm.push_back({ m.b, m.n }); }
                const size_t got = many.push_batch_stamped([] { return 7u; }, bm.data(), bm.size());
                (void)got;
                const uint32_t ev = rnd() % 20;
                if (ev == 0) { one.push_marker(5, 7); many.push_marker(5, 7); }
                else if (ev == 1 && size < 4096) { one.discard_pending(); many.discard_pending(); }   // (the 4,096 buffer must fill)
                else if (ev < 6) {
                    std::vector<std::string> a, b;
                    const size_t take = rnd() % 40;
                    one.drain(grab(a), take);
                    many.drain(grab(b), take);
                    if (a != b) all_same = false;
                }
            }
            std::vector<std::string> a, b;
            one.drain(grab(a));
            many.drain(grab(b));
            const std::string what = std::string(mi ? "drop oldest notes" : "drop oldest events") + " size " + std::to_string(size);
            check(all_same && a == b, sec, what + ": the same messages as one by one, same order, same bytes");
            check(same_counters(one.stats(), many.stats()), sec, what + ": the same counters as one by one");
            check(many.stats().dropped_oldest + many.stats().owed_releases > 100, sec, what + ": the buffer was full and threw messages away (the case under test)");
        }
    }
}

// push_run_without_waiting decides every message exactly as push_without_waiting does, one by one, in every "when full"
// mode including Wait: the same messages taken, refused or kept (a kept message and the rest of its run go again in the next round,
// as the synth app's pump does), the same stamps, order and counters.
void test_run_push()
{
    const char* sec = "run";
    const WhenFull modes[] = { WhenFull::Drop, WhenFull::KeepNoteOffs, WhenFull::DropOldest, WhenFull::DropOldestNotes, WhenFull::Wait };
    const char* names[] = { "drop", "keep note-offs", "drop oldest events", "drop oldest notes", "wait" };
    for (int mi = 0; mi < 5; ++mi) {
        for (uint32_t size : {3u, 16u, 100u}) {
            SynthEventBuffer one(size), many(size);
            one.set_when_full(modes[mi]);
            many.set_when_full(modes[mi]);
            one.set_size(size);
            many.set_size(size);
            uint32_t seed = 777u + size;
            auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
            uint32_t next = 0;
            std::vector<Msg> waitOne, waitMany;   // kept for the next round (the program's ring)
            std::vector<uint32_t> stampOne, stampMany;
            bool sameRounds = true, sawKept = false;
            for (int round = 0; round < 81; ++round) {   // (the last round is not drained: something is left to compare)
                const int n = 1 + static_cast<int>(rnd() % 40);
                for (int i = 0; i < n; ++i) {
                    Msg m = make_msg(next, false);
                    if ((rnd() % 5) == 0) { m.b[0] = 0x80; m.b[2] = 0; m.n = 3; }   // a release now and then
                    if ((rnd() % 11) == 0) { m.b[0] = 0xB0; m.b[1] = 64; m.n = 3; }   // a pedal now and then
                    waitOne.push_back(m); waitMany.push_back(m);
                    stampOne.push_back(1000 + next); stampMany.push_back(1000 + next);
                    ++next;
                }
                // one by one: stop at the first message kept
                std::vector<uint8_t> takenOne;
                size_t keptOne = waitOne.size();
                for (size_t i = 0; i < waitOne.size(); ++i) {
                    bool kept = false;
                    const bool ok = accepted(one.push_without_waiting(stampOne[i], waitOne[i].b, waitOne[i].n, kept));
                    if (kept) { keptOne = i; break; }
                    takenOne.push_back(ok ? 1 : 0);
                }
                // as a run
                std::vector<SynthEventBuffer::BatchMessage> bm;
                for (const Msg& m : waitMany) bm.push_back({ m.b, m.n });
                std::vector<uint8_t> takenMany(bm.size() + 1, 9);
                size_t keptMany = 0;
                const size_t got = many.push_run_without_waiting(bm.data(), stampMany.data(), bm.size(), takenMany.data(), &keptMany);
                size_t sum = 0;
                for (size_t i = 0; i < keptMany; ++i) sum += takenMany[i];
                takenMany.resize(keptMany);
                if (keptOne != keptMany || takenOne != takenMany || got != sum) sameRounds = false;
                if (keptMany < bm.size()) sawKept = true;
                waitOne.erase(waitOne.begin(), waitOne.begin() + static_cast<std::ptrdiff_t>(keptOne));
                stampOne.erase(stampOne.begin(), stampOne.begin() + static_cast<std::ptrdiff_t>(keptOne));
                waitMany.erase(waitMany.begin(), waitMany.begin() + static_cast<std::ptrdiff_t>(keptMany));
                stampMany.erase(stampMany.begin(), stampMany.begin() + static_cast<std::ptrdiff_t>(keptMany));
                if (round % 3 == 1) {   // a consumer takes some of what waits, the same from both
                    one.drain([](const BufferedEvent&) {}, 5);
                    many.drain([](const BufferedEvent&) {}, 5);
                }
            }
            const std::string what = std::string(names[mi]) + " size " + std::to_string(size);
            check(sameRounds, sec, what + ": every round the same messages taken, refused and kept");
            if (modes[mi] == WhenFull::Wait) check(sawKept, sec, what + ": Wait kept messages for the next round (the test reaches a full buffer)");
            std::vector<std::string> a, b;
            auto grab = [](std::vector<std::string>& out) {
                return [&out](const BufferedEvent& e) { out.push_back(std::to_string(e.ts_us) + ":" + std::string(reinterpret_cast<const char*>(e.bytes), e.length)); };
            };
            one.drain(grab(a));
            many.drain(grab(b));
            const SynthEventBufferStats x = one.stats(), y = many.stats();
            check(a == b && !a.empty(), sec, what + ": the same messages in the same order, same stamps and bytes");
            check(x.queued == y.queued && x.dropped == y.dropped && x.dropped_oldest == y.dropped_oldest && x.kept_releases == y.kept_releases && x.invalid == y.invalid && x.delivered == y.delivered, sec,
                  what + ": the same counters");
        }
    }
    // A figure only (no check): messages per second into the buffer, one by one and in runs of 256 (the pump's run), Wait mode, drained
    // between rounds by this thread.
    {
        SynthEventBuffer one(70000), many(70000);
        one.set_when_full(WhenFull::Wait);
        many.set_when_full(WhenFull::Wait);
        const uint8_t on[3] = { 0x90, 60, 100 };
        std::vector<SynthEventBuffer::BatchMessage> bm(256, SynthEventBuffer::BatchMessage{ on, 3 });
        std::vector<uint32_t> st(256, 5);
        std::vector<uint8_t> taken(256);
        const int rounds = 2000;
        auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < rounds; ++r) {
            for (int i = 0; i < 256; ++i) { bool kept = false; one.push_without_waiting(5, on, 3, kept); }
            one.drain([](const BufferedEvent&) {});
        }
        auto t1 = std::chrono::steady_clock::now();
        for (int r = 0; r < rounds; ++r) {
            size_t kept = 0;
            many.push_run_without_waiting(bm.data(), st.data(), bm.size(), taken.data(), &kept);
            many.drain([](const BufferedEvent&) {});
        }
        auto t2 = std::chrono::steady_clock::now();
        const double a = std::chrono::duration<double>(t1 - t0).count(), b = std::chrono::duration<double>(t2 - t1).count();
        std::printf("run push figure: one by one %.1f M messages/s, runs of 256 %.1f M messages/s (both with the drain)\n",
                    rounds * 256.0 / a / 1e6, rounds * 256.0 / b / 1e6);
    }
    // An empty message in a run is counted invalid and not taken, the others go in.
    {
        SynthEventBuffer buf(8);
        const uint8_t a[3] = { 0x90, 1, 2 }, c[3] = { 0x80, 3, 4 };
        const SynthEventBuffer::BatchMessage bm[3] = { { a, 3 }, { a, 0 }, { c, 3 } };
        const uint32_t st[3] = { 1, 2, 3 };
        uint8_t taken[3] = {};
        size_t kept = 0;
        check(buf.push_run_without_waiting(bm, st, 3, taken, &kept) == 2 && kept == 3 && taken[0] == 1 && taken[1] == 0 && taken[2] == 1 && buf.stats().invalid == 1, sec,
              "an empty message in a run is counted invalid, the others go in");
    }
}

// push_batch_stamped decides every message exactly as push() does: same messages kept, same order, same counters, in
// every "when full" mode; and in Wait mode a batch larger than the buffer loses nothing while a consumer runs.
void test_batch_push()
{
    const char* sec = "batch";
    const WhenFull modes[] = { WhenFull::Drop, WhenFull::KeepNoteOffs, WhenFull::DropOldest, WhenFull::DropOldestNotes };
    const char* names[] = { "drop", "keep note-offs", "drop oldest events", "drop oldest notes" };
    for (int mi = 0; mi < 4; ++mi) {
        for (uint32_t size : {3u, 16u, 100u}) {
            SynthEventBuffer one(size), many(size);
            one.set_when_full(modes[mi]);
            many.set_when_full(modes[mi]);
            one.set_size(size);
            many.set_size(size);
            uint32_t seed = 12345u + size;
            auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
            uint32_t next = 0;
            for (int round = 0; round < 60; ++round) {
                std::vector<Msg> msgs;
                const int n = 1 + static_cast<int>(rnd() % 40);
                for (int i = 0; i < n; ++i) {
                    Msg m = make_msg(next, (rnd() % 7) == 0);
                    if ((rnd() % 5) == 0) { m.b[0] = 0x80; m.b[2] = 0; m.n = 3; }   // a release now and then
                    msgs.push_back(m);
                    ++next;
                }
                std::vector<SynthEventBuffer::BatchMessage> bm;
                size_t want = 0, wantbytes = 0;
                for (const Msg& m : msgs) {
                    if (accepted(one.push(7, m.b, m.n))) { ++want; wantbytes += m.n; }
                    bm.push_back({ m.b, m.n });
                }
                size_t bytes = 0;
                const size_t got = many.push_batch_stamped([] { return 7u; }, bm.data(), bm.size(), &bytes);
                check(got == want && bytes == wantbytes, sec, std::string(names[mi]) + " size " + std::to_string(size) + ": same messages accepted");
                if (round % 3 == 1) {   // a consumer takes some of what waits, the same from both
                    one.drain([](const BufferedEvent&) {}, 5);
                    many.drain([](const BufferedEvent&) {}, 5);
                }
            }
            std::vector<std::string> a, b;
            auto grab = [](std::vector<std::string>& out) {
                return [&out](const BufferedEvent& e) { out.push_back(std::to_string(e.ts_us) + ":" + std::string(reinterpret_cast<const char*>(e.bytes), e.length)); };
            };
            one.drain(grab(a));
            many.drain(grab(b));
            const SynthEventBufferStats x = one.stats(), y = many.stats();
            check(a == b && !a.empty(), sec, std::string(names[mi]) + " size " + std::to_string(size) + ": the same messages in the same order, same bytes");
            check(x.queued == y.queued && x.dropped == y.dropped && x.dropped_oldest == y.dropped_oldest && x.kept_releases == y.kept_releases && x.invalid == y.invalid && x.delivered == y.delivered, sec,
                  std::string(names[mi]) + " size " + std::to_string(size) + ": the same counters");
        }
    }
    // Invalid messages are counted and skipped one by one, never the whole batch.
    {
        SynthEventBuffer buf(8);
        const uint8_t a[3] = { 0x90, 1, 2 }, c[3] = { 0x80, 3, 4 };
        const SynthEventBuffer::BatchMessage bm[3] = { { a, 3 }, { a, 0 }, { c, 3 } };
        check(buf.push_batch_stamped([] { return 1u; }, bm, 3) == 2 && buf.stats().invalid == 1, sec, "an empty message in a batch is counted invalid, the others go in");
    }
    // Wait: a batch many times the buffer size is delivered completely and in order.
    {
        SynthEventBuffer buf(8);
        buf.set_when_full(WhenFull::Wait);
        buf.set_max_wait_ms(0);
        std::atomic<bool> stop{false};
        std::vector<uint32_t> seen;
        std::thread consumer([&] {
            while (!stop.load() || !buf.empty()) {
                if (buf.drain([&](const BufferedEvent& e) { seen.push_back(e.ts_us); }) == 0) std::this_thread::yield();
            }
        });
        std::vector<Msg> msgs;
        std::vector<SynthEventBuffer::BatchMessage> bm;
        for (uint32_t i = 0; i < 5000; ++i) msgs.push_back(make_msg(i, (i % 13) == 0));
        for (const Msg& m : msgs) bm.push_back({ m.b, m.n });
        uint32_t clock = 0;
        const size_t got = buf.push_batch_stamped([&] { return clock++; }, bm.data(), bm.size());
        stop = true;
        consumer.join();
        bool ordered = seen.size() == 5000;
        for (size_t i = 1; i < seen.size(); ++i) if (seen[i] < seen[i - 1]) ordered = false;
        check(got == 5000 && ordered && buf.stats().dropped == 0 && buf.stats().timed_out == 0, sec, "Wait: a batch of 5000 into a buffer of 8 loses nothing and keeps the order");
    }
}

// a Wait batch that Stop or Pause releases ends at the refused message when the caller asks for it (`stopped_at`):
// none of the later messages is tried, so none can overtake the refused one; the caller keeps them.
void test_batch_stops_at_release()
{
    const char* sec = "batchstop";
    SynthEventBuffer buf(2);
    buf.set_size(1);
    buf.set_when_full(WhenFull::Wait);
    buf.set_max_wait_ms(0);
    std::vector<Msg> msgs;
    std::vector<SynthEventBuffer::BatchMessage> bm;
    for (uint32_t i = 0; i < 5; ++i) msgs.push_back(make_msg(i, false));
    for (const Msg& m : msgs) bm.push_back({ m.b, m.n });
    std::atomic<int> got{-1};
    size_t stopped = 99;
    std::atomic<bool> started{false};
    std::thread sender([&] { started = true; got = static_cast<int>(buf.push_batch_stamped([] { return 1u; }, bm.data(), bm.size(), nullptr, &stopped)); });
    wait_started(started);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    check(got.load() < 0, sec, "the second message waits for room");
    buf.abort_waits();
    sender.join();
    check(got.load() == 1 && stopped == 1, sec, "released: one accepted, the batch ends at the second (" + std::to_string(stopped) + ")");
    check(buf.stats().aborted == 1 && buf.stats().dropped == 0 && buf.stats().queued == 1, sec, "only the refused one counted, the rest untried");
    // While released, a batch whose first message finds no room ends there at once.
    stopped = 99;
    check(buf.push_batch_stamped([] { return 2u; }, bm.data() + 1, 4, nullptr, &stopped) == 0 && stopped == 0, sec, "still released: ends at once");
    // Not cut: `count`.
    buf.resume_waits();
    buf.drain([](const BufferedEvent&) {});
    stopped = 99;
    check(buf.push_batch_stamped([] { return 3u; }, bm.data(), 1, nullptr, &stopped) == 1 && stopped == 1, sec, "not cut: count");
}

void test_wait_without_limit()
{
    const char* sec = "nolimit";
    SynthEventBuffer buf(2);
    buf.set_size(1);
    buf.set_when_full(WhenFull::Wait);
    buf.set_max_wait_ms(0);
    const Msg m = make_msg(1, false);
    buf.push(0, m.b, m.n);
    std::atomic<int> result{-1};
    std::atomic<bool> started{false};
    std::thread sender([&] { started = true; result = static_cast<int>(buf.push(1, m.b, m.n)); });
    wait_started(started);
    const auto t0 = Clock::now();   // the 2.4 s count from a sender that has begun
    std::this_thread::sleep_for(std::chrono::milliseconds(2400));
    check(result.load() < 0, sec, "with no limit the sender is still waiting after more than the old 2 s");
    buf.abort_waits();
    sender.join();
    const double ms = us_since(t0) / 1000.0;
    check(result.load() == static_cast<int>(PushResult::Aborted) && ms < 3200, sec, "Stop releases it at once (" + std::to_string(static_cast<int>(ms)) + " ms in all)");
    check(buf.stats().timed_out == 0 && buf.stats().aborted == 1, sec, "counted as stopped, not as timed out");
    // The limits are honoured: 0.5 s.
    buf.resume_waits();
    buf.set_max_wait_ms(500);
    const auto t1 = Clock::now();
    const PushResult r = buf.push(2, m.b, m.n);
    const double w = us_since(t1) / 1000.0;
    check(r == PushResult::TimedOut && w >= 480 && w < 900, sec, "a 0.5 s limit gives up after 0.5 s (" + std::to_string(static_cast<int>(w)) + " ms)");
}

// the stage as the integrated synths use it: Wait, no limit, a synth that never takes anything. Stop/Pause
// call release_waiting_sender() (through MidiOutput::release_blocked_sender); the sender must be back within 100 ms.
// (review of an earlier change, P3-2): a "Stop all sound" pressed while even the buffer's spare marker places are taken (the
// synth stalled, the button pressed again and again, a Drop choice) is kept, not forgotten: it is applied once the buffer is empty.
void test_panic_wish_kept_when_markers_full()
{
    const char* sec = "stop all sound";
    SynthEventStage stage(9);
    EventBufferSettings set;
    set.size = 8;
    set.when_full = WhenFull::Drop;
    set.intake = IntakeMode::PerBlock;   // "same as audio": nothing is taken until on_audio_block()
    stage.apply(set);
    std::atomic<int> panics{0};
    stage.start([](const BufferedEvent&) { return true; }, nullptr, [&] { panics.fetch_add(1); });
    const Msg m = make_msg(1, false);
    int queued = 0;
    while (accepted(stage.push(m.b, m.n)) && queued < 100) ++queued;
    int markers = 0;
    while (stage.push_panic() && markers < 100) ++markers;
    check(queued > 0 && markers > 0 && markers < 100, sec, "the buffer and its marker places are full (" + std::to_string(queued) + " messages, " + std::to_string(markers) + " markers)");
    stage.request_panic();
    check(stage.push(m.b, m.n) == PushResult::Dropped, sec, "the next message finds it full (dropped by the rule)");
    stage.on_audio_block();   // the synth takes everything, then applies the kept wish (the buffer is empty)
    check(panics.load() == markers + 1, sec, "the press is applied once the buffer is empty (" + std::to_string(panics.load()) + " all-notes-off for " + std::to_string(markers) + " markers + 1 press)");
    stage.on_audio_block();
    check(panics.load() == markers + 1, sec, "and only once");
    stage.stop();
}

// the idle event thread waits up to 100 ms (it used to look every 1 ms), so everything it must do while idle has to
// wake it: a "Stop all sound" pressed with nothing playing is applied at once, a pushed message is handed over at once, and Stop
// returns at once.
void test_idle_pump_wakes()
{
    const char* sec = "idle pump";
    SynthEventStage stage(9);
    EventBufferSettings set;
    set.size = 8;
    set.when_full = WhenFull::Drop;
    set.intake = IntakeMode::Immediately;   // the event thread (pump)
    stage.apply(set);
    std::atomic<int> panics{0}, taken{0};
    stage.start([&](const BufferedEvent&) { taken.fetch_add(1); return true; }, nullptr, [&] { panics.fetch_add(1); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));   // the pump is now in its idle wait
    auto waited_ms = [](std::atomic<int>& n, int want) {
        const auto t0 = std::chrono::steady_clock::now();
        while (n.load() < want && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2)) std::this_thread::sleep_for(std::chrono::microseconds(200));
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    // Best of up to 5 presses: a thread woken on a busy PC can wait many milliseconds for a processor (2 of 80 runs
    // at 69 ms with other builds running); a real delay of the wake-up would show on every press.
    double ms = 0;
    int pressed = 0;
    for (; pressed < 5; ++pressed) {
        stage.request_panic();
        ms = waited_ms(panics, pressed + 1);
        if (panics.load() >= pressed + 1 && ms < 50) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    check(pressed < 5, sec, "a Stop all sound pressed while idle is applied at once (" + std::to_string(ms) + " ms, press " + std::to_string(pressed + 1) + ")");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const Msg m = make_msg(1, false);
    check(accepted(stage.push(m.b, m.n)), sec, "a message is accepted");
    ms = waited_ms(taken, 1);
    check(taken.load() == 1 && ms < 50, sec, "and handed over at once (" + std::to_string(ms) + " ms)");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const auto t0 = std::chrono::steady_clock::now();
    stage.stop();
    ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    check(ms < 50, sec, "Stop of an idle pump returns at once (" + std::to_string(ms) + " ms)");
}

void test_release_through_stage()
{
    const char* sec = "release";
    SynthEventStage stage(9);
    EventBufferSettings set;
    set.size = 8;
    set.when_full = WhenFull::Wait;
    set.wait_limit_ms = 0;   // no limit
    stage.apply(set);
    stage.start([](const BufferedEvent&) { return false; }, nullptr, nullptr);   // a synth that never drains
    const Msg m = make_msg(1, false);
    std::atomic<int> result{-1};
    std::atomic<uint32_t> sent{0};
    std::thread sender([&] {
        for (;;) {
            const PushResult r = stage.push(m.b, m.n);
            if (!accepted(r)) { result = static_cast<int>(r); return; }
            sent.fetch_add(1);
        }
    });
    for (const auto w0 = Clock::now(); sent.load() == 0 && us_since(w0) < 30e6;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    check(result.load() < 0 && sent.load() > 0, sec, "the sender is waiting (" + std::to_string(sent.load()) + " accepted, then full)");
    const auto t0 = Clock::now();
    stage.release_waiting_sender();
    sender.join();
    const double ms = us_since(t0) / 1000.0;
    check(result.load() == static_cast<int>(PushResult::Aborted) && ms < 100, sec, "release_waiting_sender: the sender is back after " + std::to_string(ms) + " ms, refused as stopped");
    // Later sends are refused at once until playing resumes; then the sender waits again.
    check(stage.push(m.b, m.n) == PushResult::Aborted, sec, "after the release a new send is refused at once");
    stage.resume_waiting();
    std::atomic<int> again{-1};
    std::atomic<bool> started{false};
    std::thread s2([&] { started = true; again = static_cast<int>(stage.push(m.b, m.n)); });
    wait_started(started);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const bool waiting = again.load() < 0;
    const auto t1 = Clock::now();
    stage.stop();   // closing releases it too
    s2.join();
    check(waiting && us_since(t1) < 100000, sec, "after resume_waiting the sender waits again; stop() (closing) releases it within 100 ms");
}

void test_resize()
{
    const char* sec = "resize";
    SynthEventBuffer buf(16, 1024);
    for (uint32_t i = 0; i < 10; ++i) { const Msg m = make_msg(i, (i % 3) == 0); buf.push(i, m.b, m.n); }
    check(buf.set_capacity(40), sec, "grow");
    for (uint32_t i = 10; i < 40; ++i) { const Msg m = make_msg(i, (i % 3) == 0); buf.set_size(40); buf.push(i, m.b, m.n); }
    check(buf.stats().fill == 40 && buf.max_size() == 40, sec, "capacity 40 holds 40");
    check(buf.set_capacity(5) && buf.max_size() == 5, sec, "shrink below the fill is allowed");
    std::vector<uint32_t> got;
    bool intact = true;
    buf.drain([&](const BufferedEvent& e) { got.push_back(e.ts_us); if (!same(e, make_msg(e.ts_us, (e.ts_us % 3) == 0))) intact = false; });
    bool inorder = got.size() == 40;
    for (size_t i = 0; i < got.size(); ++i) inorder = inorder && got[i] == i;
    check(inorder && intact, sec, "all 40 waiting messages kept their order and bytes through grow and shrink");

    // While running: a sender and a consumer, the capacity changes all the time, nothing is lost in Wait mode.
    SynthEventStage stage(64);
    EventBufferSettings set;
    set.size = 64;
    set.when_full = WhenFull::Wait;
    set.wait_limit_ms = 0;
    stage.apply(set);
    std::atomic<uint32_t> next{0};
    std::atomic<bool> ordered{true};
    stage.start([&](const BufferedEvent& e) {
        const Msg want = make_msg(next.load(), (next.load() % 7) == 0);
        if (!same(e, want)) ordered = false;
        next.fetch_add(1);
        return true;
    }, nullptr, nullptr);
    const uint32_t total = 200000;
    std::atomic<bool> done{false};
    std::thread sender([&] {
        for (uint32_t i = 0; i < total; ++i) { const Msg m = make_msg(i, (i % 7) == 0); stage.push(m.b, m.n); }
        done = true;
    });
    const uint32_t sizes[] = { 8, 4096, 3, 100000, 64, 20000 };
    int k = 0;
    while (!done.load()) {
        set.size = sizes[k++ % 6];
        stage.apply(set);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    sender.join();
    const auto t0 = Clock::now();
    while (next.load() < total && us_since(t0) < 30e6) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    stage.stop();
    check(next.load() == total && ordered.load() && stage.stats().refused() == 0, sec,
          "size changed " + std::to_string(k) + " times while running: all " + std::to_string(total) + " messages delivered in order (" + std::to_string(next.load()) + ")");

    // Switching to and from Drop-the-oldest while running.
    SynthEventStage st2(64);
    EventBufferSettings s2;
    s2.size = 64;
    s2.when_full = WhenFull::Drop;
    st2.apply(s2);
    std::atomic<uint64_t> played{0};
    st2.start([&](const BufferedEvent&) { played.fetch_add(1); return true; }, nullptr, nullptr);
    std::atomic<bool> done2{false};
    std::atomic<uint64_t> sentn{0};
    std::thread sender2([&] { while (!done2.load()) { const Msg m = make_msg(1, false); st2.push(m.b, m.n); sentn.fetch_add(1); } });
    for (int i = 0; i < 40; ++i) {
        s2.when_full = (i % 2) ? WhenFull::DropOldest : WhenFull::KeepNoteOffs;
        st2.apply(s2);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    done2 = true;
    sender2.join();
    for (const auto w0 = Clock::now(); !st2.buffer().empty() && us_since(w0) < 30e6;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    st2.stop();
    const SynthEventBufferStats q = st2.stats();
    check(played.load() + q.dropped + q.dropped_oldest == sentn.load(), sec,
          "switching the mode while running: every message played or counted (" + std::to_string(played.load()) + " + " + std::to_string(q.dropped + q.dropped_oldest) + " of " + std::to_string(sentn.load()) + ")");
}

void test_size_limits()
{
    const char* sec = "limits";
    const uint64_t gb = 1ull << 30;
    const uint64_t ram = 16 * gb;
    const uint32_t most = max_event_buffer_size(ram);
    const uint64_t budget = sizeof(void*) <= 4 ? std::min<uint64_t>(ram / 4, 64ull << 20) : ram / 4;   // 32-bit builds: 64 MB at most
    check(event_buffer_memory_bytes(most) <= budget && event_buffer_memory_bytes(most + 1) > budget, sec, "the largest size is exactly what a quarter of the memory allows (" + group_digits(most) + ")");
    check(judge_event_buffer_size("0", ram).level == SizeVerdict::Refuse, sec, "zero is refused");
    check(judge_event_buffer_size("", ram).level == SizeVerdict::Refuse && judge_event_buffer_size("12ab", ram).level == SizeVerdict::Refuse && judge_event_buffer_size("-5", ram).level == SizeVerdict::Refuse, sec, "non-numbers are refused");
    check(judge_event_buffer_size("99999999999999", ram).level == SizeVerdict::Refuse, sec, "a huge number is refused");
    const SizeVerdict ok = judge_event_buffer_size("4,096", ram);
    check(ok.level == SizeVerdict::Ok && ok.size == 4096 && ok.text.empty() && !ok.memory_text.empty(), sec, "4,096 is fine (" + ok.memory_text + ")");
    const uint64_t small_ram = 256ull << 20;   // a small computer, so the warning is reachable in 32-bit builds too
    const SizeVerdict warn = judge_event_buffer_size(std::to_string(max_event_buffer_size(small_ram) / 2 + 1000), small_ram);
    check(warn.level == SizeVerdict::Warn && warn.text.find("leaves") != std::string::npos, sec, "from 1/8 of the memory a warning: " + warn.text);
    const SizeVerdict over = judge_event_buffer_size(std::to_string(static_cast<uint64_t>(most) + 1), ram);
    check(over.level == SizeVerdict::Refuse && over.text.find(group_digits(most)) != std::string::npos, sec, "above 1/4 refused, with the same number as the label: " + over.text);
    check(format_bytes(12) == "12 B" && format_bytes(48000) == "48 kB" && format_bytes(64000000) == "64 MB" && format_bytes(1500000000ull) == "1.5 GB", sec, "byte units");
    check(max_event_buffer_size(128ull << 20) * 2 <= max_event_buffer_size(256ull << 20) + 2, sec, "the limit follows the memory");
    check(max_event_buffer_size() >= 1 && max_event_buffer_size() == max_event_buffer_size(installed_ram_bytes()), sec, "this computer's limit: " + group_digits(max_event_buffer_size()));
}

struct FakeIni {
    std::vector<std::pair<std::string, std::string>> kv;
    std::string get(const std::string& k, const std::string& d = std::string()) const { for (auto& p : kv) if (p.first == k) return p.second; return d; }
    int get_int(const std::string& k, int d, int lo, int hi) const { const std::string v = get(k); if (v.empty()) return d; int x = std::atoi(v.c_str()); return x < lo ? lo : x > hi ? hi : x; }
    void set(const std::string& k, const std::string& v) { for (auto& p : kv) if (p.first == k) { p.second = v; return; } kv.push_back({ k, v }); }
    void set_int(const std::string& k, int v) { set(k, std::to_string(v)); }
    void erase_prefix(const std::string& pre) { std::vector<std::pair<std::string, std::string>> keep; for (auto& p : kv) if (p.first.compare(0, pre.size(), pre) != 0) keep.push_back(p); kv.swap(keep); }
};

void test_settings_file()
{
    const char* sec = "settings";
    FakeIni old;
    old.set_int("x.event_buffer_size", 64);
    old.set_int("x.event_buffer_wait", 1);
    old.set_int("x.event_buffer_omnimidi_timing", 1);
    EventBufferSettings s = load_event_buffer_settings(old, "x.");
    check(s.size == 64 && s.when_full == WhenFull::Wait && s.intake == IntakeMode::Steady && s.intake_step_us == 1000 && s.wait_limit_ms == 2000, sec, "the old 'imitate timing' key becomes 'steadily, every 1 ms'");
    FakeIni fresh;
    save_event_buffer_settings(fresh, "x.", s);
    check(fresh.get("x.event_buffer_omnimidi_timing").empty() && fresh.get("x.event_buffer_wait").empty() && fresh.get("x.event_buffer_audio_thread").empty(), sec, "the old keys are not written again");
    save_event_buffer_settings(old, "x.", s);
    check(old.get("x.event_buffer_omnimidi_timing").empty() && old.get("x.event_buffer_wait").empty() && old.get("x.event_buffer_wait_limit_ms") == "2000", sec, "saving over an old file drops the old keys");
    check(load_event_buffer_settings(old, "x.") == s && load_event_buffer_settings(fresh, "x.") == s, sec, "new keys round trip");
    FakeIni audio;
    audio.set_int("x.event_buffer_audio_thread", 1);
    check(load_event_buffer_settings(audio, "x.").intake == IntakeMode::PerBlock, sec, "the old 'audio thread' key becomes 'once per audio block'");
    EventBufferSettings all;
    all.size = 2; all.when_full = WhenFull::KeepNoteOffs; all.wait_limit_ms = 0; all.intake = IntakeMode::Steady; all.intake_step_us = 1830; all.timing = EventTiming::Bursts;
    FakeIni a;
    save_event_buffer_settings(a, "y.", all);
    check(load_event_buffer_settings(a, "y.") == all, sec, "every field survives a round trip (no limit, steady 1.83 ms, bursts)");
    FakeIni empty;
    check(load_event_buffer_settings(empty, "z.") == EventBufferSettings(), sec, "a missing file gives the defaults");
    // "Keep each audio block on time" (default kKeepBlockOnTimeDefault; saved as 1 or 0) and any wait limit from 50 ms to 10 s.
    check(EventBufferSettings().keep_block_on_time == kKeepBlockOnTimeDefault, sec, "Keep each audio block on time starts at its default");
    EventBufferSettings kb; kb.when_full = WhenFull::Wait; kb.keep_block_on_time = true; kb.wait_limit_ms = 3500;
    FakeIni k;
    save_event_buffer_settings(k, "s.", kb);
    check(k.get("s.event_buffer_keep_block") == "1" && load_event_buffer_settings(k, "s.") == kb, sec, "keep each block on time and a custom 3.5 s limit round trip");
    kb.keep_block_on_time = false;
    save_event_buffer_settings(k, "s.", kb);
    check(k.get("s.event_buffer_keep_block") == "0" && !load_event_buffer_settings(k, "s.").keep_block_on_time, sec, "turned off, a 0 is saved, so it stays off whatever the default");
    FakeIni old_save; old_save.set_int("o.event_buffer_size", 100);   // an older file without the key: the default
    check(load_event_buffer_settings(old_save, "o.").keep_block_on_time == kKeepBlockOnTimeDefault, sec, "no key: the default");
    // "Per-block time limit in Wait", off by default, saved as 1 or 0, no key = off
    check(!EventBufferSettings().wait_block_limit && !load_event_buffer_settings(old_save, "o.").wait_block_limit, sec, "per-block time limit in Wait: off by default and with no key");
    { EventBufferSettings wb; wb.when_full = WhenFull::Wait; wb.wait_block_limit = true; FakeIni w; save_event_buffer_settings(w, "w.", wb);
      check(w.get("w.event_buffer_wait_block_limit") == "1" && load_event_buffer_settings(w, "w.") == wb, sec, "per-block time limit in Wait round trips"); }
    // the Lateness limit of the Drop choices, saved as event_buffer_late_drop_ms (0 = off, the default; 10 ms to 10 s)
    check(EventBufferSettings().late_drop_ms == 0 && load_event_buffer_settings(old_save, "o.").late_drop_ms == 0, sec, "lateness limit: off by default and with no key");
    { EventBufferSettings ld; ld.when_full = WhenFull::DropOldest; ld.late_drop_ms = 350; FakeIni w; save_event_buffer_settings(w, "l.", ld);
      check(w.get("l.event_buffer_late_drop_ms") == "350" && load_event_buffer_settings(w, "l.") == ld, sec, "lateness limit 350 ms saved and loaded back");
      ld.late_drop_ms = 0; save_event_buffer_settings(w, "l.", ld);
      check(w.get("l.event_buffer_late_drop_ms") == "0" && load_event_buffer_settings(w, "l.").late_drop_ms == 0, sec, "lateness limit off saved as 0 and loaded back off");
      w.set_int("l.event_buffer_late_drop_ms", 3); check(load_event_buffer_settings(w, "l.").late_drop_ms == 10, sec, "a lateness limit below 10 ms becomes 10 ms");
      w.set_int("l.event_buffer_late_drop_ms", 60000); check(load_event_buffer_settings(w, "l.").late_drop_ms == 10000, sec, "a lateness limit above 10 s becomes 10 s"); }
    check(late_drop_list_index(0) == -1 && late_drop_list_index(200) == 2 && late_drop_list_index(1000) == 4 && late_drop_list_index(350) == kLateDropListCount, sec, "lateness limit list positions");
    FakeIni lim;
    lim.set_int("w.event_buffer_wait_limit_ms", 7); check(load_event_buffer_settings(lim, "w.").wait_limit_ms == 50, sec, "a limit below 50 ms becomes 50 ms");
    lim.set_int("w.event_buffer_wait_limit_ms", 60000); check(load_event_buffer_settings(lim, "w.").wait_limit_ms == 10000, sec, "a limit above 10 s becomes 10 s");
    lim.set_int("w.event_buffer_wait_limit_ms", 0); check(load_event_buffer_settings(lim, "w.").wait_limit_ms == 0, sec, "0 stays no limit");
    lim.set_int("w.event_buffer_wait_limit_ms", 1000); check(load_event_buffer_settings(lim, "w.").wait_limit_ms == 1000, sec, "1 s is kept (was 2 s before)");
    check(wait_limit_name(0) == "no limit" && wait_limit_name(250) == "250 ms" && wait_limit_name(2000) == "2 s" && wait_limit_name(3500) == "3.5 s", sec, "wait limit names");
    check(wait_limit_list_index(1000) == 1 && wait_limit_list_index(5000) == 3 && wait_limit_list_index(3500) == kWaitLimitListCount && wait_limit_list_index(0) == -1, sec, "wait limit list positions");
    EventBufferSettings c; c.intake = IntakeMode::Steady; c.size = 4096; c.intake_step_us = 2000;
    check(describe_intake_ceiling(c) == "At most 4,095 events every 2 ms = about 2.0 million per second.", sec, "ceiling text: " + describe_intake_ceiling(c));
    // (look review): at size 2 the buffer takes 1 at a time: "event", not "events".
    c.size = 2;
    check(describe_intake_ceiling(c) == "At most 1 event every 2 ms = about 500 per second.", sec, "ceiling text at size 2: " + describe_intake_ceiling(c));
    c.intake = IntakeMode::PerBlock;
    check(describe_intake_ceiling(c) == "At most 1 event every audio block (the rate follows the sound device's block length).", sec,
          "per-block ceiling text at size 2: " + describe_intake_ceiling(c));
}

// true when other programs visibly keep this PC busy: the median overshoot of a 1 ms sleep over 100 tries is above 0.6 ms
// (a quiet PC with the 1 ms timer gives well under 0.3 ms; the precise-timer check below uses 0.3 ms). Used only after every retry of a
// wall-clock rate check failed, so a quiet PC still fails a real regression.
bool machine_is_busy()
{
    std::vector<double> over;
    for (int i = 0; i < 100; ++i) {
        const auto t0 = Clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        over.push_back(us_since(t0) - 1000.0);
    }
    std::sort(over.begin(), over.end());
    return over[50] > 600.0;
}

void test_steady_intake()
{
    const char* sec = "steady";
    // The rate is (size - 1) per step, within 5 %.
    struct Row { uint32_t holds, step_us; double window_s; };
    for (const Row& r : { Row{ 63, 500, 0.6 }, Row{ 63, 1830, 0.7 }, Row{ 63, 18000, 1.2 }, Row{ 255, 1830, 0.7 } }) {
        for (int attempt = 0; attempt < 6; ++attempt) {
        SynthEventStage stage(r.holds + 1);
        EventBufferSettings set;
        set.size = r.holds + 1;
        set.when_full = WhenFull::Wait;
        set.wait_limit_ms = 0;
        set.intake = IntakeMode::Steady;
        set.intake_step_us = r.step_us;
        stage.apply(set);
        std::atomic<uint64_t> got{0};
        stage.start([&](const BufferedEvent&) { got.fetch_add(1, std::memory_order_relaxed); return true; }, nullptr, nullptr);
        std::atomic<bool> done{false};
        std::thread sender([&] { const Msg m = make_msg(1, false); while (!done.load()) stage.push(m.b, m.n); });
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const uint64_t c0 = got.load();
        const auto t0 = Clock::now();
        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(r.window_s * 1e6)));
        const uint64_t c1 = got.load();
        const double secs = us_since(t0) / 1e6;
        done = true;
        stage.stop();   // releases the waiting sender
        sender.join();
        const double rate = static_cast<double>(c1 - c0) / secs, want = static_cast<double>(r.holds) * 1e6 / r.step_us;
        char b[200];
        std::snprintf(b, sizeof b, "size %u every %.2f ms: %.0f per second against %.0f expected (%.1f %%)", r.holds + 1, r.step_us / 1000.0, rate, want, 100.0 * (rate - want) / want);
        const bool good = std::fabs(rate - want) <= 0.05 * want;
        if (!good && attempt < 5) continue;   // a busy (shared) machine can disturb a run: up to six tries
        if (!good && machine_is_busy()) { std::printf("  note [steady] %s: not counted, the machine is busy (1 ms sleeps overshoot by more than 0.6 ms)\n", b); break; }
        check(good, sec, b);
        check(stage.stats().largest_drain <= r.holds, sec, "never more than size - 1 in one take");
        break;
        }
    }
    // Stop releases a waiting sender in Steady mode too, with no limit.
    {
        SynthEventStage stage(2);
        EventBufferSettings set;
        set.size = 2;
        set.when_full = WhenFull::Wait;
        set.wait_limit_ms = 0;
        set.intake = IntakeMode::Steady;
        set.intake_step_us = 50000;
        stage.apply(set);
        stage.start([](const BufferedEvent&) { return true; }, nullptr, nullptr);
        std::atomic<bool> done{false};
        std::atomic<bool> started{false};
        std::thread sender([&] { started = true; const Msg m = make_msg(1, false); for (int i = 0; i < 100 && !done.load(); ++i) stage.push(m.b, m.n); done = true; });
        wait_started(started);
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        const auto t0 = Clock::now();
        stage.stop();
        sender.join();
        check(us_since(t0) < 500000, sec, "Stop releases a sender waiting on a 50 ms intake (" + std::to_string(static_cast<int>(us_since(t0) / 1000)) + " ms)");
    }
}

void test_timing_modes()
{
    const char* sec = "timing";
    for (EventTiming tm : { EventTiming::Even, EventTiming::Bursts }) {
      // Best of up to 4 runs (one of 80 runs failed on a busy PC when a thread stalled for a while; a real timing fault fails every run).
      for (int attempt = 0; attempt < 4; ++attempt) {
        SynthEventStage stage(1000);
        EventBufferSettings set;
        set.size = 1000;
        set.when_full = WhenFull::Wait;
        set.intake = IntakeMode::Steady;
        set.intake_step_us = 20000;
        set.timing = tm;
        stage.apply(set);
        std::vector<uint64_t> times;
        times.reserve(64);
        std::atomic<int> delivered{0};
        stage.start([&](const BufferedEvent& e) { times.push_back(stage.event_time_us(e)); delivered.fetch_add(1); return true; }, nullptr, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        for (int i = 0; i < 12; ++i) { const Msg m = make_msg(static_cast<uint32_t>(i), false); stage.push(m.b, m.n); busy_us(150); }
        for (const auto w0 = Clock::now(); delivered.load() < 12 && us_since(w0) < 30e6;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        stage.stop();
        std::vector<uint64_t> distinct = times;
        std::sort(distinct.begin(), distinct.end());
        distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
        const uint64_t spread = times.empty() ? 0 : *std::max_element(times.begin(), times.end()) - *std::min_element(times.begin(), times.end());
        const bool ok = tm == EventTiming::Even ? (times.size() == 12 && distinct.size() >= 10 && spread >= 1000) : (times.size() == 12 && distinct.size() <= 2);
        if (!ok && attempt < 3) continue;
        if (tm == EventTiming::Even) check(ok, sec, "Even: the 12 messages keep their own moments (" + std::to_string(distinct.size()) + " different, spread " + std::to_string(spread) + " us, " + std::to_string(times.size()) + " delivered)");
        else check(ok, sec, "Bursts: the messages of one take share its moment (" + std::to_string(distinct.size()) + " different)");
        break;
      }
    }
    // the stamp is widened from one reading per take; it must be the moment of acceptance for any wait up to 71 minutes,
    // also where the 32-bit stamps come round, with the clock moving on during the take (a frozen app that goes on again).
    {
        const uint64_t minute = 60000000u, round = uint64_t{1} << 32;
        int wrong = 0, cases = 0;
        for (uint64_t start : { uint64_t{5} * minute, round - 30, round + 7, 3 * round - 20 * minute, 5 * round + 90 * minute })
          for (uint64_t wait : { uint64_t{0}, uint64_t{1}, minute, 9 * minute, 10 * minute, 11 * minute, 35 * minute, 36 * minute, 61 * minute, 62 * minute, 65 * minute, 71 * minute })
            for (uint64_t during : { uint64_t{0}, uint64_t{40} }) {
                std::atomic<uint64_t> clock{start};
                SynthEventStage stage(1000);
                EventBufferSettings set;
                set.size = 1000;
                set.intake = IntakeMode::PerBlock;
                set.timing = EventTiming::Even;
                stage.set_clock([&clock] { return clock.load(); });
                stage.apply(set);
                std::vector<uint64_t> times;
                stage.start([&](const BufferedEvent& e) { clock += during; times.push_back(stage.event_time_us(e)); return true; }, nullptr, nullptr);
                std::vector<uint64_t> want;
                for (int i = 0; i < 3; ++i) { const Msg m = make_msg(static_cast<uint32_t>(i), false); want.push_back(clock.load()); stage.push(m.b, m.n); clock += 10; }
                clock += wait;
                stage.on_audio_block();
                stage.stop();
                ++cases;
                if (times != want) ++wrong;
            }
        check(wrong == 0, sec, "the widened stamp is the moment of acceptance (" + std::to_string(wrong) + " of " + std::to_string(cases) + " cases wrong)");
    }
    // The precise timer: 1 ms waits land within 0.3 ms.
    std::vector<double> errs;
    for (int i = 0; i < 100; ++i) {
        const uint64_t target = precise_clock_us() + 1000;
        precise_wait_until_us(target);
        errs.push_back(static_cast<double>(precise_clock_us()) - static_cast<double>(target));
    }
    std::sort(errs.begin(), errs.end());
    check(errs[50] >= -5 && errs[50] < 300, sec, "the precise timer: median error of a 1 ms wait " + std::to_string(errs[50]) + " us");
}

// ---- the matrix (no checks) --------------------------------------------------------------------------------------------

void run_steady_rows();

int run_matrix(int argc, char** argv)
{
    std::string csv, onlyLoad, onlyThread, onlyFull;
    double seconds = 0.5, cap = 2.0;
    uint32_t poll = 0;
    std::vector<uint32_t> sizes = {1, 2, 4, 16, 64, 256, 4096};
    for (int a = 2; a + 1 < argc; a += 2) {
        if (!std::strcmp(argv[a], "--csv")) csv = argv[a + 1];
        else if (!std::strcmp(argv[a], "--seconds")) seconds = std::atof(argv[a + 1]);
        else if (!std::strcmp(argv[a], "--cap")) cap = std::atof(argv[a + 1]);
        else if (!std::strcmp(argv[a], "--poll-us")) poll = static_cast<uint32_t>(std::atoi(argv[a + 1]));
        else if (!std::strcmp(argv[a], "--load")) onlyLoad = argv[a + 1];       // normal | overload
        else if (!std::strcmp(argv[a], "--thread")) onlyThread = argv[a + 1];   // separate | same
        else if (!std::strcmp(argv[a], "--full")) onlyFull = argv[a + 1];       // wait | drop
        else if (!std::strcmp(argv[a], "--sizes")) {
            sizes.clear();
            for (const char* p = argv[a + 1]; *p;) { sizes.push_back(static_cast<uint32_t>(std::atoi(p))); while (*p && *p != ',') ++p; if (*p) ++p; }
        }
    }
    FILE* out = nullptr;
#if defined(_WIN32)
    if (!csv.empty() && fopen_s(&out, csv.c_str(), "wb") != 0) out = nullptr;
#else
    if (!csv.empty()) out = std::fopen(csv.c_str(), "wb");
#endif
    if (out) std::fprintf(out, "load,size,when_full,thread,poll_us,render_ms,block_ms,event_cost_us,song_rate,speed,max_lag_ms,end_lag_ms,refused_pct,delivered,late_blocks,blocks,largest_per_block,capped\n");
    std::printf("hand-over: %s\n", poll ? ("look again every " + std::to_string(poll) + " us (OmniMIDI-like)").c_str() : "woken at once");
    std::printf("%-8s %6s %-5s %-9s %8s %10s %9s %9s %11s\n", "load", "size", "full", "thread", "speed", "lag(ms)", "refused", "late blk", "per block");
    for (int load = 0; load < 2; ++load) {
        if (!onlyLoad.empty() && onlyLoad != (load == 0 ? "normal" : "overload")) continue;
        for (int tm = 0; tm < 2; ++tm) {
            if (!onlyThread.empty() && onlyThread != (tm == 0 ? "separate" : "same")) continue;
            for (int wf = 0; wf < 2; ++wf) {
                if (!onlyFull.empty() && onlyFull != (wf == 0 ? "wait" : "drop")) continue;
                for (uint32_t size : sizes) {
                    SimConfig c;
                    c.poll_us = poll;
                    c.size = size;
                    c.when_full = wf == 0 ? WhenFull::Wait : WhenFull::Drop;
                    c.mode = tm == 0 ? EventThreadMode::Separate : EventThreadMode::SameAsAudio;
                    c.render_us = load == 0 ? 1000 : 7000;   // normal, or an overloaded synth (7 ms of work per 5 ms block)
                    c.song_seconds = seconds;
                    c.wall_cap_s = cap;
                    const SimResult r = simulate(c);
                    const double refusedPct = r.sent ? 100.0 * static_cast<double>(r.refused) / static_cast<double>(r.sent) : 0;
                    std::printf("%-8s %6u %-5s %-9s %8.3f %10.1f %8.1f%% %9llu %11llu%s\n", load == 0 ? "normal" : "overload", size,
                                c.when_full == WhenFull::Wait ? "wait" : "drop", tm == 0 ? "separate" : "same", r.speed, r.end_lag_ms, refusedPct,
                                static_cast<unsigned long long>(r.late_blocks), static_cast<unsigned long long>(r.largest_per_block), r.capped ? "  (capped)" : "");
                    std::fflush(stdout);
                    if (out)
                        std::fprintf(out, "%s,%u,%s,%s,%u,%.1f,%.1f,%.2f,%.0f,%.4f,%.2f,%.2f,%.2f,%llu,%llu,%llu,%llu,%s\n", load == 0 ? "normal" : "overload", size,
                                     c.when_full == WhenFull::Wait ? "wait" : "drop", tm == 0 ? "separate" : "same", c.poll_us, c.render_us / 1000.0, c.block_us / 1000.0,
                                     c.event_cost_us, c.song_rate, r.speed, r.max_lag_ms, r.end_lag_ms, refusedPct, static_cast<unsigned long long>(r.delivered),
                                     static_cast<unsigned long long>(r.late_blocks), static_cast<unsigned long long>(r.blocks),
                                     static_cast<unsigned long long>(r.largest_per_block), r.capped ? "yes" : "no");
                }
            }
        }
    }
    if (out) std::fclose(out);
    run_steady_rows();
    return 0;
}

// --timing [csv]: Even against Bursts on the simulated synth (prompt 016). Wait, no limit; size 64 (song 60,000 per second, chords of
// 4) and 4096 (500,000 per second); steady intake 2 ms and 18 ms, and immediately. Per run: events per second through, speed, the
// error of each event's applied time against its intended time (median, 95th percentile, worst), the spread of that error, and how
// evenly the applied times are spaced (share of gaps per size).
int run_timing_report(int argc, char** argv)
{
    FILE* csv = nullptr;
#if defined(_WIN32)
    if (argc >= 3 && fopen_s(&csv, argv[2], "wb") != 0) csv = nullptr;
#else
    if (argc >= 3) csv = std::fopen(argv[2], "wb");
#endif
    if (csv) std::fprintf(csv, "size,intake,timing,song_rate,events_per_s,speed,err_median_ms,err_p95_ms,err_max_ms,jitter_p95_ms,shift_median_ms,shift_p95_ms,shift_max_ms,gap0,gap50us,gap100us,gap250us,gap500us,gap1ms,gap2ms,gap5ms,gap10ms,gapbig\n");
    struct Case { const char* name; IntakeMode intake; uint32_t step_us; };
    const Case cases[3] = { { "steady 2 ms", IntakeMode::Steady, 2000 }, { "steady 18 ms", IntakeMode::Steady, 18000 }, { "immediately", IntakeMode::Immediately, 1000 } };
    std::printf("%5s %-13s %-6s %10s %7s %9s %9s %9s %10s\n", "size", "intake", "timing", "events/s", "speed", "err med", "err p95", "err max", "jitter p95");
    for (uint32_t size : { 64u, 4096u }) {
        for (const Case& cs : cases) {
            for (EventTiming tm : { EventTiming::Even, EventTiming::Bursts }) {
                SimConfig c;
                c.size = size - 1;   // the sim counts messages that can wait
                c.when_full = WhenFull::Wait;
                c.wait_limit_ms = 0;
                c.intake = cs.intake;
                c.step_us = cs.step_us;
                c.timing = tm;
                c.song_rate = size == 64 ? 60000 : 500000;
                c.song_seconds = size == 64 ? 0.6 : 0.4;
                c.wall_cap_s = 6.0;
                c.cluster = 4;
                c.event_cost_us = 0.3;
                c.record = true;
                const SimResult r = simulate(c);
                std::printf("%5u %-13s %-6s %10.0f %7.3f %7.2fms %7.2fms %7.2fms %8.2fms %7.2fms %7.2fms%s\n", size, cs.name, tm == EventTiming::Even ? "even" : "bursts", r.events_per_s,
                            r.speed, r.err_median_us / 1000.0, r.err_p95_us / 1000.0, r.err_max_us / 1000.0, r.jitter_p95_us / 1000.0,
                            r.shift_median_us / 1000.0, r.shift_p95_us / 1000.0, r.capped ? "  (capped)" : "");
                std::fflush(stdout);
                if (csv) {
                    std::fprintf(csv, "%u,%s,%s,%.0f,%.0f,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f", size, cs.name, tm == EventTiming::Even ? "even" : "bursts", c.song_rate, r.events_per_s, r.speed,
                                 r.err_median_us / 1000.0, r.err_p95_us / 1000.0, r.err_max_us / 1000.0, r.jitter_p95_us / 1000.0, r.shift_median_us / 1000.0, r.shift_p95_us / 1000.0, r.shift_max_us / 1000.0);
                    for (int g = 0; g < 10; ++g) std::fprintf(csv, ",%llu", static_cast<unsigned long long>(r.gap_hist[g]));
                    std::fprintf(csv, "\n");
                }
            }
        }
    }
    if (csv) std::fclose(csv);
    return 0;
}

// The steady-intake rows of the matrix: measured rate against (size - 1) / step.
void run_steady_rows()
{
    std::printf("\nsteady intake (Wait, no limit; a sender as fast as it can):\n%6s %9s %12s %12s %7s\n", "size", "step ms", "expected/s", "measured/s", "error");
    for (uint32_t size : { 64u, 4096u }) {
        for (uint32_t step : { 500u, 1830u, 18000u }) {
            SynthEventStage stage(size);
            EventBufferSettings set;
            set.size = size; set.when_full = WhenFull::Wait; set.wait_limit_ms = 0; set.intake = IntakeMode::Steady; set.intake_step_us = step;
            stage.apply(set);
            std::atomic<uint64_t> got{0};
            stage.start([&](const BufferedEvent&) { got.fetch_add(1, std::memory_order_relaxed); return true; }, nullptr, nullptr);
            std::atomic<bool> done{false};
            std::thread sender([&] { const Msg m = make_msg(1, false); while (!done.load()) stage.push(m.b, m.n); });
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const uint64_t c0 = got.load();
            const auto t0 = Clock::now();
            std::this_thread::sleep_for(std::chrono::milliseconds(step > 10000 ? 1200 : 600));
            const uint64_t c1 = got.load();
            const double secs = us_since(t0) / 1e6;
            done = true;
            stage.stop();
            sender.join();
            const double want = static_cast<double>(size - 1) * 1e6 / step, rate = static_cast<double>(c1 - c0) / secs;
            std::printf("%6u %9.2f %12.0f %12.0f %6.1f%%\n", size, step / 1000.0, want, rate, 100.0 * (rate - want) / want);
        }
    }
}

// The cost the buffer itself adds: messages per second through it with nothing else to do.
void throughput_report()
{
    for (int wait = 0; wait < 2; ++wait) {
        for (uint32_t size : {4096u, 64u, 1u}) {
            SynthEventBuffer buf(size);
            buf.set_when_full(wait ? WhenFull::Wait : WhenFull::Drop);
            std::atomic<uint64_t> got{0};
            SynthEventPump pump;
            pump.start(buf, [&](const BufferedEvent&) { got.fetch_add(1, std::memory_order_relaxed); });
            const uint64_t total = size == 1 ? 200000 : 2000000;
            const Msg m = make_msg(1, false);
            uint64_t ok = 0;
            const auto t0 = Clock::now();
            for (uint64_t i = 0; i < total; ++i) if (accepted(buf.push(static_cast<uint32_t>(i), m.b, m.n))) ++ok;
            const double us = us_since(t0);
            pump.stop();
            std::printf("throughput: %s size %u: %.2f million pushes/s, %.1f%% accepted\n", wait ? "Wait" : "Drop", size,
                        static_cast<double>(total) / us, 100.0 * static_cast<double>(ok) / static_cast<double>(total));
        }
    }
}

// --gen-notes <out.mid> <notes-per-second> <seconds>: a dense note file for the OmniMIDI comparison
// (v2/tools/evbuf-omnimidi-measure.ps1). 960 ticks per quarter at 120 BPM (520.8 us per tick), notes of 38 ticks
// (19.8 ms), velocity 100, all 16 channels, keys 36..95; at each tick the note-offs come before the note-ons.
int gen_notes(const char* path, double notesPerSecond, double seconds)
{
    const double tickS = 0.5 / 960.0;
    const long ticks = static_cast<long>(seconds / tickS);
    const long len = 38;
    const double perTick = notesPerSecond * tickS;
    std::vector<long> first(static_cast<size_t>(ticks + len + 1), 0), count(static_cast<size_t>(ticks + len + 1), 0);
    std::vector<uint8_t> trk = {0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20};
    auto vlq = [&trk](long v) {
        uint8_t tmp[5];
        int n = 0;
        tmp[n++] = static_cast<uint8_t>(v & 0x7F);
        while ((v >>= 7) > 0) tmp[n++] = static_cast<uint8_t>(0x80 | (v & 0x7F));
        while (n) trk.push_back(tmp[--n]);
    };
    double carry = 0;
    long n = 0, last = 0;
    for (long t = 0; t < ticks + len; ++t) {
        if (t >= len) {
            const long s = t - len;
            for (long k = 0; k < count[static_cast<size_t>(s)]; ++k) {
                const long m = first[static_cast<size_t>(s)] + k;
                vlq(t - last); last = t;
                trk.push_back(static_cast<uint8_t>(0x80 | (m % 16))); trk.push_back(static_cast<uint8_t>(36 + (m * 7) % 60)); trk.push_back(0);
            }
        }
        if (t < ticks) {
            carry += perTick;
            const long c = static_cast<long>(carry);
            carry -= static_cast<double>(c);
            first[static_cast<size_t>(t)] = n;
            count[static_cast<size_t>(t)] = c;
            for (long i = 0; i < c; ++i, ++n) {
                vlq(t - last); last = t;
                trk.push_back(static_cast<uint8_t>(0x90 | (n % 16))); trk.push_back(static_cast<uint8_t>(36 + (n * 7) % 60)); trk.push_back(100);
            }
        }
    }
    vlq(1);
    trk.push_back(0xFF); trk.push_back(0x2F); trk.push_back(0x00);
    std::vector<uint8_t> file = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x03, 0xC0, 'M', 'T', 'r', 'k'};
    const size_t tl = trk.size();
    for (int s = 24; s >= 0; s -= 8) file.push_back(static_cast<uint8_t>(tl >> s));
    file.insert(file.end(), trk.begin(), trk.end());
    FILE* f = nullptr;
#if defined(_WIN32)
    if (fopen_s(&f, path, "wb") != 0) f = nullptr;
#else
    f = std::fopen(path, "wb");
#endif
    if (!f) { std::printf("cannot write %s\n", path); return 2; }
    std::fwrite(file.data(), 1, file.size(), f);
    std::fclose(f);
    std::printf("notes=%ld events=%ld bytes=%zu\n", n, 2 * n, file.size());
    return 0;
}

// a sustained flood far above what the consumer takes (1,000 note-ons and the 1,000 note-offs of the block before, every
// block; the consumer takes `take` messages per block) at the default size 4,096, for the "notes" choices and Wait. Counts the notes
// left sounding at the consumer (a note-on handed over with no note-off after it) once everything is through. Rule: the "notes" Drop
// choices and Wait never leave a stuck note, whatever the flood. `batch`: the sender hands over each block in one call.
int stuck_after_flood(WhenFull rule, bool batch, int perBlock, int take, uint64_t* kept = nullptr)
{
    SynthEventBuffer buf(4096);
    buf.set_size(4096);
    buf.set_when_full(rule);
    std::vector<int> sounding(16 * 128, 0);
    bool orderOk = true;
    auto sink = [&](const BufferedEvent& e) {
        if (e.length != 3) return;
        const uint32_t st = e.bytes[0] & 0xF0u, k = (e.bytes[0] & 15u) * 128u + e.bytes[1];
        if (st == 0x90 && e.bytes[2] != 0) { if (sounding[k] != 0) orderOk = false; sounding[k] = 1; }
        else if (st == 0x80 || st == 0x90) sounding[k] = 0;
    };
    std::deque<std::vector<uint8_t>> held;   // Wait: what the buffer did not take yet stays with the sender, in order
    auto feed = [&] {
        if (batch && rule != WhenFull::Wait) {
            std::vector<SynthEventBuffer::BatchMessage> m;
            for (const auto& v : held) m.push_back({ v.data(), v.size() });
            buf.push_batch_stamped([] { return 5u; }, m.data(), m.size());
            held.clear();
            return;
        }
        while (!held.empty()) {
            bool keptBack = false;
            buf.push_without_waiting(5, held.front().data(), held.front().size(), keptBack);
            if (keptBack) break;
            held.pop_front();
        }
    };
    const int kBlocks = 50;
    // as in a song, every note-on comes before its own note-off: each block starts its notes, then ends the previous block's
    // (two sets of keys, so a key is never struck again before its own end). Capacity 4,096 (reserve 256) so the reserve can overflow.
    auto keyOf = [](int b, int i) { return static_cast<uint8_t>(2 + (i / 16) % 63 + 63 * (b % 2)); };
    for (int b = 0; b < kBlocks + 1; ++b) {
        if (b < kBlocks) for (int i = 0; i < perBlock; ++i) held.push_back({ static_cast<uint8_t>(0x90 | (i % 16)), keyOf(b, i), 100 });
        if (b > 0) for (int i = 0; i < perBlock; ++i) held.push_back({ static_cast<uint8_t>(0x80 | (i % 16)), keyOf(b - 1, i), 0 });
        feed();
        buf.drain(sink, static_cast<size_t>(take));
    }
    for (int b = 0; b < 10000 && (!held.empty() || !buf.empty()); ++b) { feed(); buf.drain(sink, static_cast<size_t>(take)); }
    buf.drain(sink);
    int stuck = 0;
    for (int v : sounding) stuck += v;
    check(orderOk, "stuck", "a key's order kept");   // a key's note-on never handed over while it was still sounding (its own note-off kept its place)
    if (kept) *kept = buf.stats().kept_releases;
    return stuck;
}

// "Drop oldest notes" with a marker (a reset, or "Stop all sound") still first in line and the buffer full behind it:
// the oldest cannot be thrown away (a marker never is), so the newest used to be refused, releases included, and a note that had
// started after the marker was left sounding. A song release now takes the reserve, as in "Drop newest notes".
void test_release_behind_marker()
{
    const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 }, cc[3] = { 0xB0, 7, 100 };
    for (const bool batch : { false, true }) {
        const std::string how = batch ? "batch" : "single";
        SynthEventBuffer buf(64);
        buf.set_size(16);
        buf.set_when_full(WhenFull::DropOldestNotes);
        check(buf.push_marker(7), "behindmark", how + ": the marker is placed");
        bool kb = false;
        buf.push_without_waiting(5, on, 3, kb);
        for (int i = 0; i < 40; ++i) buf.push_without_waiting(5, cc, 3, kb);   // full behind the marker: these are refused (the newest)
        if (batch) {
            const SynthEventBuffer::BatchMessage m[2] = { { cc, 3 }, { off, 3 } };
            buf.push_batch_stamped([] { return 5u; }, m, 2);
        } else {
            buf.push_without_waiting(5, off, 3, kb);
        }
        int voices = 0;
        buf.drain([&](const BufferedEvent& e) {
            if (e.length == 3 && e.bytes[1] == 60) voices += (e.bytes[0] & 0xF0) == 0x90 ? 1 : -1;
        });
        const SynthEventBufferStats s = buf.stats();
        check(voices == 0, "behindmark", how + ": the note-off behind a marker in a full buffer is kept (voices left " + std::to_string(voices) + ")");
        check(s.kept_releases == 1 && s.dropped_oldest == 0, "behindmark", how + ": counted once as kept in the reserve, nothing as the oldest (kept " +
              std::to_string(s.kept_releases) + ", oldest " + std::to_string(s.dropped_oldest) + ")");
    }
}

// a key struck twice before its note-off keeps BOTH note-offs promised (the buffer counts the starts per key).
void test_keep_double_strike()
{
    SynthEventBuffer buf(4096);
    buf.set_size(4096);
    buf.set_when_full(WhenFull::KeepNoteOffs);
    bool kb = false;
    const uint8_t cc[3] = { 0xB0, 7, 100 };
    for (int i = 0; i < 6000; ++i) buf.push_without_waiting(5, cc, 3, kb);   // full
    int voices = 0;
    buf.drain([](const BufferedEvent&) {}, 300);                              // 300 free slots
    const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 };
    buf.push_without_waiting(5, on, 3, kb);
    buf.push_without_waiting(5, on, 3, kb);
    for (int k = 0; k < 400; ++k) { const uint8_t o2[3] = { 0x80, static_cast<uint8_t>(70 + k % 50), 0 }; buf.push_without_waiting(5, o2, 3, kb); }   // a flood of other ends
    buf.push_without_waiting(5, off, 3, kb);
    buf.push_without_waiting(5, off, 3, kb);
    buf.drain([&](const BufferedEvent& e) {
        if (e.length == 3 && e.bytes[1] == 60) { if ((e.bytes[0] & 0xF0) == 0x90 && e.bytes[2] != 0) ++voices; else if ((e.bytes[0] & 0xF0) == 0x80) --voices; }
    });
    check(voices == 0, "stuck", "a key struck twice before its note-off: both note-offs arrive (voices left " + std::to_string(voices) + ")");
}

void test_notes_choices_never_stuck()
{
    const struct { WhenFull rule; const char* name; } rules[] = {
        { WhenFull::KeepNoteOffs, "Drop newest notes" }, { WhenFull::DropOldestNotes, "Drop oldest notes" }, { WhenFull::Wait, "Wait" } };
    for (const auto& r : rules) {
        for (const bool batch : { false, true }) {
            for (const int per : { 300, 340, 1000 }) {
              for (const int take : { 400, 1100 }) {   // the consumer takes fewer than the block (400) and a bit more than one block's note-ons (1,100)
                uint64_t kept = 0;
                const int stuck = stuck_after_flood(r.rule, batch, per, take, &kept);
                std::printf("  flood %4d note-ons per block, consumer %4d per block, %-17s %s: %d notes left sounding (releases kept %llu)\n", per, take, r.name,
                            batch ? "batch " : "single", stuck, (unsigned long long)kept);
                check(stuck == 0, "stuck", std::string(r.name) + (batch ? " batch " : " single ") + std::to_string(per) + "/" + std::to_string(take) + ": no note left sounding");
              }
            }
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 5 && !std::strcmp(argv[1], "--gen-notes")) return gen_notes(argv[2], std::atof(argv[3]), std::atof(argv[4]));
#if defined(_WIN32)
    timeBeginPeriod(1);   // 1 ms sleeps, as the player itself uses during playback
    // the rate, timer and slowdown checks measure wall-clock time; beside other busy programs they failed at random
    // (steady rates 80-97 % low, the 1 ms timer's median error, the same-thread comparison). A higher priority class for this program
    // (no check weakened, nothing widened) makes the run independent of machine load, as the synths tests already do.
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#endif
    int rc = 0;
    if (argc >= 2 && !std::strcmp(argv[1], "--matrix")) {
        rc = run_matrix(argc, argv);
    } else if (argc >= 2 && !std::strcmp(argv[1], "--timing")) {
        rc = run_timing_report(argc, argv);
    } else if (argc >= 2 && !std::strcmp(argv[1], "--steady")) {
        run_steady_rows();
    } else if (argc >= 2 && !std::strcmp(argv[1], "--throughput")) {
        throughput_report();
    } else if (argc >= 2 && !std::strcmp(argv[1], "--stuck-only")) {   // only its own check (before/after runs)
        test_notes_choices_never_stuck(); test_keep_double_strike(); test_release_behind_marker();
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        rc = g_failures == 0 ? 0 : 1;
    } else if (argc >= 2 && !std::strcmp(argv[1], "--waitfix-only")) {   // only its own checks (before/after runs)
        test_wait_switch_redecides();
        test_wait_limit_release_repair();
        test_marker_in_refused_run();
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        rc = g_failures == 0 ? 0 : 1;
    } else {
        test_order_and_wrap();
        test_notes_choices_never_stuck(); test_keep_double_strike();   //
        test_release_behind_marker();   //
        test_drop();
        test_live_reset();
        test_invalid_and_long_room();
        test_discard();
        test_discard_counts_live();
        test_scratch_no_allocation();
        test_take_ends_at_head();
        test_wait_no_loss();
        test_timeout_and_abort();
        test_push_without_waiting();
        test_simulation();
        test_drop_oldest();
        test_drop_oldest_owes_releases();
        test_keep_note_offs();
        test_batch_push();
        test_run_push();   //
        test_full_group_eviction();   //
        test_consumer_gets_in();      //
        test_batch_stops_at_release();
        test_wait_without_limit();
        test_release_through_stage();
        test_panic_wish_kept_when_markers_full();
        test_idle_pump_wakes();            //
        test_wait_switch_redecides();      // (review fable-wait F2)
        test_wait_limit_release_repair();  // (F7)
        test_marker_in_refused_run();      // (F3)
        test_resize();
        test_size_limits();
        test_settings_file();
        test_steady_intake();
        test_timing_modes();
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        rc = g_failures == 0 ? 0 : 1;
    }
#if defined(_WIN32)
    timeEndPeriod(1);
#endif
    return rc;
}
