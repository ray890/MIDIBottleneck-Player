// (Step 2.4): "Live notes skip the song's queue" on the built-in synth of the Windows and Linux players. Included by the two synth
// test programs after CHECK / CHECK_MSG are defined; templated on the output (SonivoxWinOutput, SonivoxLinuxOutput).
//
// The synth's fixed delay is set to 200 ms, so a song message cannot be rendered within the few blocks the test renders, while a live
// message that skips the queue is written at the next block. What reaches the synth's renderer is counted in stats().bytes_rendered.
#pragma once

#include "midibn/app/live_input.h"
#include "midibn/sysex_assembler.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>
#include <string>
#include <vector>

namespace live_skip_checks {

// The synth's clock is the test's own: it moves only with the audio the test renders (and where a check says so), so a PC that
// stops the test for a while never makes the 200 ms delay run out early.
inline std::atomic<uint64_t>& hand_clock_us() { static std::atomic<uint64_t> t{1000000}; return t; }

template <class Out>
void use_hand_clock(Out& out) { out.synth().set_time_source([] { return hand_clock_us().load(); }); }

template <class Out>
void render_block(Out& out)
{
    std::vector<int16_t> pcm(256 * 2);
    out.render_offline(pcm.data(), 256);
    hand_clock_us() += 256ull * 1000000 / midibn::android::SonivoxSynth::kSampleRate;
}

// A wait for something that should happen: this long only when it never does.
constexpr std::chrono::seconds kHang{30};

// Waits until the event buffer's own thread has handed `n` messages to the synth. Without it the few blocks below were rendered before the
// messages were there, and "it waits out its delay" was true of nothing at all.
template <class Out>
void wait_handed_over(Out& out, uint64_t n)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (out.event_stage().stats().delivered < n && std::chrono::steady_clock::now() - t0 < kHang) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK_MSG(out.event_stage().stats().delivered == n, "live skip: %llu messages handed to the synth (want %llu)", (unsigned long long)out.event_stage().stats().delivered, (unsigned long long)n);
}

template <class Out>
uint64_t rendered_after_blocks(Out& out, int blocks)
{
    for (int i = 0; i < blocks; ++i) render_block(out);
    return out.live().s.bytes_rendered;
}

// Where the 3-byte message a b c was first written to Sonivox (the synth's render tap), or SIZE_MAX when it never was.
inline size_t find_in_tap(const std::vector<uint8_t>& tap, uint8_t a, uint8_t b, uint8_t c)
{
    for (size_t i = 0; i + 2 < tap.size(); ++i)
        if (tap[i] == a && tap[i + 1] == b && tap[i + 2] == c) return i;
    return SIZE_MAX;
}

// Renders audio blocks (about 2 ms apart) until `done` says so, at most about 30 s.
template <class Out, class Done>
void render_until(Out& out, Done done)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (!done() && std::chrono::steady_clock::now() - t0 < kHang) {
        render_block(out);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

// (review P1-1): switch off, the event buffer's rule "Drop the oldest, keep releases" (Drop oldest notes). A played key's
// press reaches the synth; then its release waits in a small, full event buffer and is the oldest message when the song needs room. It
// must be kept (owed and played in order, as a song's release is), never thrown away: nothing else would end that note.
template <class Out>
void release_kept_by_drop_oldest_notes()
{
    using midibn::app::SharedOutputHub;
    midibn::app::set_live_skips_queue(false);
    std::shared_ptr<Out> real(new Out());
    use_hand_clock(*real);
    std::string err;
    if (!real->open_offline(err)) { CHECK_MSG(false, "live release kept: output did not open: %s", err.c_str()); midibn::app::set_live_skips_queue(true); return; }
    midibn::output::EventBufferSettings e = real->event_buffer();
    e.size = 4;
    e.when_full = midibn::output::WhenFull::DropOldestNotes;
    e.intake = midibn::output::IntakeMode::PerBlock;   // emptied only at an audio block, so the flood below really fills it
    real->set_event_buffer(e);
    std::vector<uint8_t> tap;
    real->synth().set_render_tap_for_test(&tap);
    std::shared_ptr<SharedOutputHub> hub = std::make_shared<SharedOutputHub>(real);
    std::shared_ptr<midibn::platform::MidiOutput> live = hub->live_view();
    std::shared_ptr<midibn::platform::MidiOutput> song = hub->song_view();
    CHECK(live->send_short(0x90u | (60u << 8) | (100u << 16)).ok());
    render_until(*real, [&tap]() { return find_in_tap(tap, 0x90, 60, 100) != SIZE_MAX; });   // the press is played
    CHECK_MSG(find_in_tap(tap, 0x90, 60, 100) != SIZE_MAX, "live release kept: the press was not played");
    CHECK(live->send_short(0x80u | (60u << 8)).ok());                  // the release waits in the event buffer
    for (int i = 0; i < 8; ++i) song->send_short(0xB0u | (7u << 8) | (100u << 16));   // the song needs room: the oldest goes
    render_until(*real, [&tap]() { return find_in_tap(tap, 0x80, 60, 0) != SIZE_MAX && find_in_tap(tap, 0xB0, 7, 100) != SIZE_MAX; });
    const size_t on = find_in_tap(tap, 0x90, 60, 100), off = find_in_tap(tap, 0x80, 60, 0);
    CHECK_MSG(real->event_stage().stats().owed_releases == 1, "live release kept: %llu releases gave up their place in the buffer (want 1: the case was not reached)",
              (unsigned long long)real->event_stage().stats().owed_releases);
    CHECK_MSG(on != SIZE_MAX && off != SIZE_MAX && off > on, "live release kept: Drop oldest notes threw the live release away (stuck note); tap %zu bytes",
              tap.size());
    real->synth().set_render_tap_for_test(nullptr);
    real->close();
    midibn::app::set_live_skips_queue(true);
}

// (review P1-2): switch off, a played key's press joins the song's queue (200 ms fixed delay); no audio block runs for 300 ms
// (the synth is late); then the switch goes on and the key is released. The release must never be written before its own press.
// The press can be in two places by then, and each has its own guard: in_synth: handed to the synth (the synth's count of joined keys,
// and its own rule in push_live_routed); otherwise still in the output's event buffer (the output's count, live_join_). With only the
// first place tested, the output could ask neither count and the check still passed: the synth's own rule kept the order.
template <class Out>
void switch_on_while_synth_late(bool in_synth)
{
    using midibn::app::SharedOutputHub;
    const char* where = in_synth ? "press handed to the synth" : "press still in the output's buffer";
    midibn::app::set_live_skips_queue(false);
    std::shared_ptr<Out> real(new Out());
    std::string err;
    CHECK(real->set_delay_ms(200, err));
    use_hand_clock(*real);
    if (!real->open_offline(err)) { CHECK_MSG(false, "switch on while late: output did not open: %s", err.c_str()); midibn::app::set_live_skips_queue(true); return; }
    if (!in_synth) {
        midibn::output::EventBufferSettings e = real->event_buffer();
        e.intake = midibn::output::IntakeMode::PerBlock;   // emptied only at an audio block, and none runs before the release is sent
        real->set_event_buffer(e);
    }
    std::vector<uint8_t> tap;
    real->synth().set_render_tap_for_test(&tap);
    std::shared_ptr<SharedOutputHub> hub = std::make_shared<SharedOutputHub>(real);
    std::shared_ptr<midibn::platform::MidiOutput> live = hub->live_view();
    CHECK(live->send_short(0x90u | (60u << 8) | (100u << 16)).ok());
    const auto t0 = std::chrono::steady_clock::now();
    auto ms = [&t0]() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
    while (in_synth && real->event_stage().stats().delivered < 1 && ms() < 30000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (in_synth) CHECK_MSG(real->event_stage().stats().delivered >= 1, "switch on while late: the press was not handed to the synth");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));       // real time too: a guess by the real clock shows
    hand_clock_us() += 300000;                                         // 300 ms pass with no audio block: the synth is behind
    midibn::app::set_live_skips_queue(true);
    if (!in_synth) CHECK_MSG(real->event_stage().stats().delivered == 0, "switch on while late: the press left the output's buffer without an audio block");
    CHECK(live->send_short(0x80u | (60u << 8)).ok());
    const auto t1 = std::chrono::steady_clock::now();
    while ((find_in_tap(tap, 0x90, 60, 100) == SIZE_MAX || find_in_tap(tap, 0x80, 60, 0) == SIZE_MAX) &&
           std::chrono::steady_clock::now() - t1 < kHang) {
        render_block(*real);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const size_t on = find_in_tap(tap, 0x90, 60, 100), off = find_in_tap(tap, 0x80, 60, 0);
    CHECK_MSG(on != SIZE_MAX && off != SIZE_MAX && on < off,
              "switch on while late (%s): the release overtook its own press (press at %lld, release at %lld; -1 = never written)", where,
              on == SIZE_MAX ? -1LL : (long long)on, off == SIZE_MAX ? -1LL : (long long)off);
    real->synth().set_render_tap_for_test(nullptr);
    real->close();
}

// (review P3-1, P3-5): switch on, one played System Exclusive message too long for the synth's live queue is refused. It
// must add exactly 1 to "Not played" (Linux used to add 2: the synth's count and the output's own failure count).
template <class Out>
void refused_live_counts_once()
{
    using midibn::app::SharedOutputHub;
    midibn::app::set_live_skips_queue(true);
    std::shared_ptr<Out> real(new Out());
    std::string err;
    if (!real->open_offline(err)) { CHECK_MSG(false, "refused live counts once: output did not open: %s", err.c_str()); return; }
    std::shared_ptr<SharedOutputHub> hub = std::make_shared<SharedOutputHub>(real);
    std::shared_ptr<midibn::platform::MidiOutput> live = hub->live_view();
    std::vector<uint8_t> sx(20000, 0x11);   // longer than the synth's live queue can ever hold (16 KiB)
    sx.front() = 0xF0;
    sx.back() = 0xF7;
    midibn::output::SystemExclusiveEvent e;
    e.status = 0xF0;
    e.data = sx.data();
    e.length = sx.size();
    const uint64_t before = real->live().dropped;
    live->send_long(e);
    const uint64_t after = real->live().dropped;
    CHECK_MSG(after == before + 1, "refused live counts once: one refused live message added %llu to Not played (want 1)",
              (unsigned long long)(after - before));
    real->close();
}

// (review P3-2, P3-5): switch off, the player's reset (Stop, a jump) and at once a played key, which joins the song's queue
// behind the reset. The reset must not wipe the count of that waiting key: its release, sent after the switch went on, must join behind
// it, never be written first (a stuck note). hold_in_output: the key is still in the output's own event buffer when that buffer's
// consumer applies the reset (60,000 song messages before it fill the synth's pass-through limit for that block: the output's count);
// otherwise it is handed to the synth right behind the synth's own reset marker (the synth's count).
template <class Out>
void join_after_reset_keeps_order(bool hold_in_output)
{
    using midibn::app::SharedOutputHub;
    const char* what = hold_in_output ? "key still in the output's buffer" : "key handed to the synth";
    midibn::app::set_live_skips_queue(false);
    std::shared_ptr<Out> real(new Out());
    std::string err;
    CHECK(real->set_delay_ms(200, err));
    use_hand_clock(*real);
    if (!real->open_offline(err)) { CHECK_MSG(false, "join after reset: output did not open: %s", err.c_str()); midibn::app::set_live_skips_queue(true); return; }
    midibn::output::EventBufferSettings e = real->event_buffer();
    e.intake = midibn::output::IntakeMode::PerBlock;   // the reset marker is applied only at an audio block
    if (hold_in_output) { e.size = 65536; e.when_full = midibn::output::WhenFull::Wait; }   // Wait: nothing is dropped or time-limited
    real->set_event_buffer(e);
    std::vector<uint8_t> tap;
    real->synth().set_render_tap_for_test(&tap);
    std::shared_ptr<SharedOutputHub> hub = std::make_shared<SharedOutputHub>(real);
    std::shared_ptr<midibn::platform::MidiOutput> live = hub->live_view();
    std::shared_ptr<midibn::platform::MidiOutput> song = hub->song_view();
    CHECK(song->reset().ok());
    if (hold_in_output) for (int i = 0; i < 60000; ++i) song->send_short(0xB1u | (7u << 8) | (100u << 16));
    CHECK(live->send_short(0x90u | (60u << 8) | (100u << 16)).ok());
    render_block(*real);                                // the reset is applied; the press waits (out the fixed delay, or for room)
    midibn::app::set_live_skips_queue(true);
    CHECK(live->send_short(0x80u | (60u << 8)).ok());
    const auto t1 = std::chrono::steady_clock::now();
    while ((find_in_tap(tap, 0x90, 60, 100) == SIZE_MAX || find_in_tap(tap, 0x80, 60, 0) == SIZE_MAX) &&
           std::chrono::steady_clock::now() - t1 < kHang) {
        render_block(*real);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const size_t on = find_in_tap(tap, 0x90, 60, 100), off = find_in_tap(tap, 0x80, 60, 0);
    CHECK_MSG(on != SIZE_MAX && off != SIZE_MAX && on < off,
              "join after reset (%s): the release overtook its own press (press at %lld, release at %lld; -1 = never written)", what,
              on == SIZE_MAX ? -1LL : (long long)on, off == SIZE_MAX ? -1LL : (long long)off);
    real->synth().set_render_tap_for_test(nullptr);
    real->close();
    midibn::app::set_live_skips_queue(true);
}

// the other side of the same change. A reset that really throws joined keys away (one already in the synth's song queue,
// one still in the output's event buffer) gives the switch back within two audio blocks: their counts are taken off as they are
// skipped (they used to be set to 0 at the reset). A key played then skips the queue and sounds at the next block.
template <class Out>
void reset_frees_the_switch()
{
    using midibn::app::SharedOutputHub;
    midibn::app::set_live_skips_queue(false);
    std::shared_ptr<Out> real(new Out());
    std::string err;
    CHECK(real->set_delay_ms(200, err));
    use_hand_clock(*real);
    if (!real->open_offline(err)) { CHECK_MSG(false, "reset frees the switch: output did not open: %s", err.c_str()); midibn::app::set_live_skips_queue(true); return; }
    midibn::output::EventBufferSettings e = real->event_buffer();
    e.intake = midibn::output::IntakeMode::PerBlock;
    real->set_event_buffer(e);
    std::vector<uint8_t> tap;
    real->synth().set_render_tap_for_test(&tap);
    std::shared_ptr<SharedOutputHub> hub = std::make_shared<SharedOutputHub>(real);
    std::shared_ptr<midibn::platform::MidiOutput> live = hub->live_view();
    std::shared_ptr<midibn::platform::MidiOutput> song = hub->song_view();
    CHECK(live->send_short(0x90u | (61u << 8) | (100u << 16)).ok());
    render_block(*real);                                // in the synth's song queue, waiting out the fixed delay
    CHECK_MSG(!real->synth().joined_live_idle(), "reset frees the switch: the synth does not count the joined key that waits in it");
    CHECK(live->send_short(0x90u | (62u << 8) | (100u << 16)).ok());   // still in the output's event buffer
    CHECK(song->reset().ok());
    render_block(*real);                                // both are skipped
    render_block(*real);                                // their counts are taken off
    CHECK_MSG(real->synth().joined_live_idle(), "reset frees the switch: the synth still counts a joined key that the reset threw away");
    midibn::app::set_live_skips_queue(true);
    CHECK(live->send_short(0x90u | (63u << 8) | (100u << 16)).ok());
    render_block(*real);
    CHECK_MSG(find_in_tap(tap, 0x90, 63, 100) != SIZE_MAX, "reset frees the switch: a key played after the reset did not skip the queue");
    CHECK_MSG(find_in_tap(tap, 0x90, 61, 100) == SIZE_MAX && find_in_tap(tap, 0x90, 62, 100) == SIZE_MAX,
              "reset frees the switch: a key thrown away by the reset was played");
    real->synth().set_render_tap_for_test(nullptr);
    real->close();
}

template <class Out>
void run()
{
    using midibn::app::SharedOutputHub;
    const uint32_t kOn = 0x90u | (60u << 8) | (100u << 16), kOff = 0x80u | (60u << 8);
    for (int pass = 0; pass < 4; ++pass) {
        // pass 0: skip on, a live key sounds at the next block; the song's message waits out its fixed delay
        // pass 1: skip off, the live key joins the song's queue and waits too
        // pass 2: joined while off, then switched on: the release joins as well (it never overtakes its own press)
        // pass 3: skip on, the live release is written too
        midibn::app::set_live_skips_queue(pass == 0 || pass == 3);
        // not make_shared: the output holds 64-byte-aligned members, and the v141_xp toolset's make_shared (std::aligned_union) refuses that
        std::shared_ptr<Out> real(new Out());
        std::string err;
        CHECK(real->set_delay_ms(200, err));
        use_hand_clock(*real);
        if (!real->open_offline(err)) { CHECK_MSG(false, "live skip: output did not open: %s", err.c_str()); midibn::app::set_live_skips_queue(true); return; }
        std::shared_ptr<SharedOutputHub> hub = std::make_shared<SharedOutputHub>(real);
        std::shared_ptr<midibn::platform::MidiOutput> live = hub->live_view();
        std::shared_ptr<midibn::platform::MidiOutput> song = hub->song_view();
        CHECK(song->send_short(0x90u | (64u << 8) | (100u << 16)).ok());   // a song message: waits out the 200 ms
        CHECK(live->send_short(kOn).ok());
        const bool skips = pass == 0 || pass == 3;
        wait_handed_over(*real, skips ? 1 : 2);   // a skipping key does not pass the event buffer
        uint64_t rendered = rendered_after_blocks(*real, 4);   // about 46 ms of audio
        if (pass == 0) CHECK_MSG(rendered == 3, "skip on: only the live key reaches the renderer within one block (got %llu bytes)", (unsigned long long)rendered);
        if (pass == 1) CHECK_MSG(rendered == 0, "skip off: the live key waits in the song's queue (got %llu bytes)", (unsigned long long)rendered);
        if (pass == 2) {
            midibn::app::set_live_skips_queue(true);   // switched on while the joined press still waits
            CHECK(live->send_short(kOff).ok());
            wait_handed_over(*real, 3);
            rendered = rendered_after_blocks(*real, 4);
            CHECK_MSG(rendered == 0, "release behind a joined press must join too (got %llu bytes)", (unsigned long long)rendered);
        }
        if (pass == 3) {
            CHECK(live->send_short(kOff).ok());
            rendered = rendered_after_blocks(*real, 2);
            CHECK_MSG(rendered == 6, "skip on: the live release is written too (got %llu bytes)", (unsigned long long)rendered);
        }
        // What waited is played once the 200 ms are over (30 blocks are about 350 ms): "it waits" must not also be true of a lost message.
        const uint64_t all = pass < 2 ? 6 : 9;   // the song's message and the live key, with its release in passes 2 and 3
        rendered = rendered_after_blocks(*real, 30);
        CHECK_MSG(rendered == all, "pass %d: %llu bytes played once the fixed delay was over (want %llu)", pass, (unsigned long long)rendered, (unsigned long long)all);
        real->close();
    }
    midibn::app::set_live_skips_queue(true);
    release_kept_by_drop_oldest_notes<Out>();
    switch_on_while_synth_late<Out>(true);
    switch_on_while_synth_late<Out>(false);
    refused_live_counts_once<Out>();
    join_after_reset_keeps_order<Out>(false);
    join_after_reset_keeps_order<Out>(true);
    reset_frees_the_switch<Out>();
}

} // namespace live_skip_checks
