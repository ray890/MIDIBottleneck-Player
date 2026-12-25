// checks of the synth event buffer as the desktop integrated synths use it (fill, drop count, wait release on
// Stop, thread choice, reset / panic markers, settings file), and the slowdown measurement on the real synth. Included by
// v2/synths/win-integrated/tests/synths_tests.cpp and v2/synths/linux-integrated/tests/synths_tests.cpp, which define
// CHECK / CHECK_MSG first. `Out` is SonivoxWinOutput or SonivoxLinuxOutput (open_offline, render_offline, event_stage,
// event_buffer / set_event_buffer, send_short, reset, panic, close, save_settings / load_settings, synth()).
#pragma once

#include "midibn/synth_event_stage.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

namespace evbuf_checks {

using midibn::output::EventBufferSettings;
using midibn::output::EventThreadMode;
using midibn::output::WhenFull;

inline EventBufferSettings make(uint32_t size, WhenFull full, EventThreadMode thread, bool omni = false)
{
    EventBufferSettings s;
    s.size = size;
    s.when_full = full;
    s.intake = thread == EventThreadMode::SameAsAudio ? midibn::output::IntakeMode::PerBlock : omni ? midibn::output::IntakeMode::Steady : midibn::output::IntakeMode::Immediately;
    return s;
}

inline int64_t ms_since(std::chrono::steady_clock::time_point t0)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

// A PC busy with other work can stop any thread here for seconds. So a limit that only guards against a hang is long
// (kHangMs), and a send that should not wait, or whose wait should be ended by something else, gets the longest wait limit the
// buffer takes (kLongWaitMs): the fault then shows as a time near that limit (kPromptMs tells the two apart).
constexpr int64_t kHangMs = 30000;
constexpr uint32_t kLongWaitMs = 10000;
constexpr int64_t kPromptMs = 8000;

inline EventBufferSettings long_wait(EventBufferSettings s) { s.wait_limit_ms = kLongWaitMs; return s; }

// A note-on, packed as the player sends it.
inline uint32_t note_on(int i) { return 0x90u | (static_cast<uint32_t>(60 + i % 12) << 8) | (1u << 16); }

template <class Out> void panic_with_overdue_backlog_leaves_no_hanging_note();   // below

// Thread choice: its own thread empties the buffer without any rendering; switching to the audio thread and back while
// messages flow loses nothing (Wait mode). `report`: print where it stands if it makes no progress for 10 s (diagnosis).
template <class Out> void thread_choice_while_waiting(bool report = false)
{
    std::string err;
    std::vector<int16_t> pcm(2 * 256);
    Out a;
    a.set_event_buffer(long_wait(make(16, WhenFull::Wait, EventThreadMode::Separate)));
    CHECK(a.open_offline(err));
    CHECK(a.event_stage().event_thread_running() && !a.event_stage().audio_thread_drains());
    for (int i = 0; i < 10; ++i) a.send_short(note_on(i));
    const auto t0 = std::chrono::steady_clock::now();
    while (a.event_stage().stats().delivered < 10 && ms_since(t0) < kHangMs) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(a.event_stage().stats().delivered == 10);
    const int n = 4000;
    std::atomic<bool> done{false}, watching{true};
    std::atomic<bool> give_up{false};   // the check has failed: the sender stops, or each hundred still to send would wait its 30 s (15 minutes)
    std::atomic<int> sent{0}, phase{0}, switches{0};
    std::thread sender([&] {
        for (int i = 0; i < n && !give_up.load(); ++i) {
            // Never more than one switch behind (a starved main thread would otherwise switch only a few times): every 100
            // messages the sender lets the switch for the previous hundred happen first (at most 30 s, so it never hangs).
            if (i >= 200 && i % 100 == 0) {
                const auto tw = std::chrono::steady_clock::now();
                while (switches.load() < i / 100 - 1 && !give_up.load() && ms_since(tw) < kHangMs) std::this_thread::yield();
            }
            a.send_short(note_on(i));
            sent.store(i + 1);
        }
        done = true;
    });
    std::thread watch([&] {
        if (!report) return;
        int last = -1;
        auto since = std::chrono::steady_clock::now();
        while (watching.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const int now_sent = sent.load() + 100000 * switches.load();
            if (now_sent != last) { last = now_sent; since = std::chrono::steady_clock::now(); continue; }
            if (ms_since(since) < 10000) continue;
            const auto s = a.event_stage().stats();
            const auto y = a.synth().stats();
            std::printf("  STALL: sent %d of %d, phase %d, switches %d, thread %d, audio drains %d, fill %llu, queued %llu, delivered %llu, waited %llu, "
                "synth bytes_in %llu, pending bytes %llu\n", sent.load(), n, phase.load(), switches.load(), a.event_stage().event_thread_running() ? 1 : 0,
                a.event_stage().audio_thread_drains() ? 1 : 0, (unsigned long long)s.fill, (unsigned long long)s.queued, (unsigned long long)s.delivered,
                (unsigned long long)s.waited, (unsigned long long)y.bytes_in, (unsigned long long)a.synth().pending_bytes());
            since = std::chrono::steady_clock::now();
        }
    });
    // the audio thread runs until the sender has finished, as a sound card does while the player sends. (This check
    // used to switch every 8 blocks and stop "the audio" after 20 s: on a fully loaded PC a switch costs tens of ms of thread
    // scheduling, the 20 s ran out with the buffer left to "the audio thread", and every message still to come waited out the
    // 2 s limit: the stall seen under load. A switch every 100 messages keeps the work the same on a slow and a fast PC.)
    const auto t1 = std::chrono::steady_clock::now();
    int k = 0, next_switch = 100;
    int64_t switch_us = 0;
    while (!done.load() && ms_since(t1) < 120000) {
        phase = 1;
        a.render_offline(pcm.data(), 128);   // the audio thread runs all the time, as a real sound card would
        ++k;
        if (sent.load() >= next_switch) {
            next_switch += 100;
            phase = 2;
            const auto r1 = std::chrono::steady_clock::now();
            a.set_event_buffer(long_wait(make(16, WhenFull::Wait, switches.load() % 2 ? EventThreadMode::Separate : EventThreadMode::SameAsAudio)));
            switches.fetch_add(1);
            switch_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - r1).count();
        }
    }
    if (report) std::printf("  %d blocks, %d switches; %lld ms switching, %lld ms in all\n", k, switches.load(),
        (long long)(switch_us / 1000), (long long)ms_since(t1));
    phase = 3;
    const bool finished = done.load();
    if (!finished) { give_up = true; a.release_blocked_sender(); }   // never hang here: the check below reports it
    sender.join();
    phase = 4;
    watching = false;
    watch.join();
    CHECK_MSG(finished, "thread choice: the sender had sent %d of %d after 120 s", sent.load(), n);
    CHECK_MSG(switches.load() >= 38, "%d switches", switches.load());   // one per 100 messages
    a.set_event_buffer(long_wait(make(16, WhenFull::Wait, EventThreadMode::SameAsAudio)));
    CHECK(!a.event_stage().event_thread_running() && a.event_stage().audio_thread_drains());
    a.render_offline(pcm.data(), 128);
    const auto s = a.event_stage().stats();
    CHECK_MSG(s.delivered == static_cast<uint64_t>(10 + n) && s.dropped == 0 && s.timed_out == 0, "delivered %llu", (unsigned long long)s.delivered);
    CHECK(s.waited > 0);   // the sender really waited (the switches happened while it waited)
    CHECK(a.synth().stats().bytes_in == static_cast<uint64_t>(3 * (10 + n)));
    a.close();
}

// Renders blocks until `bytes` have reached Sonivox's renderer (the synth places messages by the clock, so they wait out its delay).
template <class Out> void play_until_tap(Out& a, const std::vector<uint8_t>& tap, size_t bytes)
{
    std::vector<int16_t> pcm(2 * 128);
    const auto t0 = std::chrono::steady_clock::now();
    while (tap.size() < bytes && ms_since(t0) < kHangMs) { a.render_offline(pcm.data(), 128); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
}

template <class Out, class Ini> void run_integration_checks()
{
    using namespace midibn;
    std::vector<int16_t> pcm(2 * 256);

    // Defaults: 4096, Drop oldest events, its own thread, OmniMIDI timing off.
    {
        Out a;
        const EventBufferSettings d = a.event_buffer();
        CHECK(d.size == 4096 && d.when_full == WhenFull::DropOldest && d.intake == midibn::output::IntakeMode::Immediately);
    }
    // the stored "When full" numbers keep their meaning (0 Drop newest events, 1 Wait, 2 Drop oldest events,
    // 3 Drop newest notes); the new Drop oldest notes is stored as 4 and loads back; a damaged or unknown number (above 4 or below 0) falls back to the default, Drop oldest events.
    {
        Out a;
        Ini ini;
        a.save_settings(ini);
        const WhenFull expect[] = { WhenFull::Drop, WhenFull::Wait, WhenFull::DropOldest, WhenFull::KeepNoteOffs, WhenFull::DropOldestNotes };
        for (int v = 0; v <= 4; ++v) {
            ini.set_int("sonivox.event_buffer_full", v);
            Out b;
            b.load_settings(ini);
            CHECK(b.event_buffer().when_full == expect[v]);
        }
        ini.set_int("sonivox.event_buffer_full", 9);
        Out c;
        c.load_settings(ini);
        CHECK(c.event_buffer().when_full == WhenFull::DropOldest);
        ini.set_int("sonivox.event_buffer_full", -3);
        Out c2;
        c2.load_settings(ini);
        CHECK(c2.event_buffer().when_full == WhenFull::DropOldest);
        ini.set_int("sonivox.event_buffer_full", 0);
        Out c4;
        c4.load_settings(ini);
        CHECK(c4.event_buffer().when_full == WhenFull::Drop);
        a.set_event_buffer(make(64, WhenFull::DropOldestNotes, EventThreadMode::SameAsAudio));
        Ini saved;
        a.save_settings(saved);
        CHECK(saved.get_int("sonivox.event_buffer_full", -1, -1, 99) == 4);
    }
    // Remembered in the settings file, and a missing / out-of-range value falls back or is clamped.
    {
        Out a;
        a.set_event_buffer(make(2, WhenFull::Wait, EventThreadMode::SameAsAudio, true));
        Ini ini;
        a.save_settings(ini);
        Out b;
        b.load_settings(ini);
        CHECK(b.event_buffer() == make(2, WhenFull::Wait, EventThreadMode::SameAsAudio, true));
        ini.set_int("sonivox.event_buffer_size", 999999);
        b.load_settings(ini);
        CHECK(b.event_buffer().size == std::min<uint32_t>(999999u, midibn::output::max_event_buffer_size()));
        Ini empty;
        Out c;
        c.load_settings(empty);
        CHECK(c.event_buffer() == EventBufferSettings());
    }
    std::string err;
    // Fill and drop count (audio thread empties it, nothing rendered yet): size 3 holds 2, the other 3 are dropped and counted.
    {
        Out a;
        a.set_event_buffer(make(3, WhenFull::Drop, EventThreadMode::SameAsAudio));
        CHECK(a.open_offline(err));
        CHECK(a.event_stage().audio_thread_drains() && !a.event_stage().event_thread_running());
        for (int i = 0; i < 5; ++i) CHECK(a.send_short(note_on(i)).ok());   // a full buffer is counted, never an error that stops playback
        auto s = a.event_stage().stats();
        CHECK(s.fill == 2 && s.size == 2 && s.dropped == 3 && s.queued == 2);
        CHECK(a.messages_dropped() == 3 && a.messages_in() == 5);
        a.render_offline(pcm.data(), 256);
        s = a.event_stage().stats();
        CHECK(s.fill == 0 && s.delivered == 2);
        CHECK(a.synth().stats().bytes_in == 6);
        // The shared synth's own event buffer is only a pass-through here: emptied by render(), never waits.
        CHECK(a.synth().stats().evbuf_same_thread && !a.synth().stats().evbuf_wait && a.synth().stats().evbuf.refused() == 0);
        bool listed = false;
        for (const std::string& line : a.statistics().lines) if (line.find("Dropped because the buffer was full: 3") != std::string::npos) listed = true;
        CHECK(listed);
        a.close();
    }
    // Size 1 with a Drop rule (project decision of 11-20: size 1 behaves like size 2): one waiting message, the next is dropped at
    // once and counted, nobody waits.
    {
        Out a;
        a.set_event_buffer(long_wait(make(1, WhenFull::Drop, EventThreadMode::SameAsAudio)));
        CHECK(a.open_offline(err));
        const auto t0 = std::chrono::steady_clock::now();
        a.send_short(note_on(0));
        a.send_short(note_on(1));
        CHECK_MSG(ms_since(t0) < kPromptMs, "a send under a Drop rule took %lld ms", (long long)ms_since(t0));
        const auto s = a.event_stage().stats();
        CHECK(s.queued == 1 && s.dropped == 1 && s.waited == 0);
        a.close();
    }
    // Size 1 in Wait with a dense stream (project decision of 11-20): 2,000 messages sent as fast as possible, emptied by the "audio thread"; every one
    // reaches the synth, none dropped or timed out, and at most one ever waits.
    {
        Out a;
        a.set_event_buffer(long_wait(make(1, WhenFull::Wait, EventThreadMode::SameAsAudio)));
        CHECK(a.open_offline(err));
        CHECK(a.event_stage().buffer().when_full() == WhenFull::Wait);
        const int n = 2000;
        std::atomic<bool> done{false};
        std::thread sender([&] {
            for (int i = 0; i < n; ++i) a.send_short(note_on(i));
            done = true;
        });
        const auto t0 = std::chrono::steady_clock::now();
        while (!done.load() && ms_since(t0) < 60000) a.render_offline(pcm.data(), 128);
        if (!done.load()) a.release_blocked_sender();   // never hang: the checks below report it
        sender.join();
        a.render_offline(pcm.data(), 128);
        const auto s = a.event_stage().stats();
        CHECK_MSG(s.queued == static_cast<uint64_t>(n) && s.dropped == 0 && s.timed_out == 0 && s.delivered == static_cast<uint64_t>(n),
            "size 1 Wait: queued %llu dropped %llu timed out %llu delivered %llu", (unsigned long long)s.queued, (unsigned long long)s.dropped,
            (unsigned long long)s.timed_out, (unsigned long long)s.delivered);
        CHECK(s.waited > 0 && s.peak_fill == 1);
        CHECK(a.synth().stats().bytes_in == static_cast<uint64_t>(3 * n) && a.synth().stats().overflow_writes == 0);
        CHECK(a.messages_dropped() == 0);
        a.close();
    }
    // Wait: nothing is missed. Size 2 (one waiting message), emptied by the "audio thread" (the test renders blocks).
    {
        Out a;
        a.set_event_buffer(long_wait(make(2, WhenFull::Wait, EventThreadMode::SameAsAudio)));
        CHECK(a.open_offline(err));
        const int n = 300;
        std::atomic<bool> done{false};
        std::thread sender([&] {
            for (int i = 0; i < n; ++i) a.send_short(note_on(i));
            done = true;
        });
        const auto t0 = std::chrono::steady_clock::now();
        while (!done.load() && ms_since(t0) < 60000) a.render_offline(pcm.data(), 128);
        if (!done.load()) a.release_blocked_sender();
        sender.join();
        a.render_offline(pcm.data(), 128);
        const auto s = a.event_stage().stats();
        CHECK_MSG(s.queued == static_cast<uint64_t>(n) && s.dropped == 0 && s.timed_out == 0 && s.delivered == static_cast<uint64_t>(n),
            "queued %llu dropped %llu delivered %llu", (unsigned long long)s.queued, (unsigned long long)s.dropped, (unsigned long long)s.delivered);
        CHECK(s.waited > 0 && s.peak_fill == 1);
        CHECK(a.synth().stats().bytes_in == static_cast<uint64_t>(3 * n) && a.synth().stats().overflow_writes == 0);
        CHECK(a.messages_dropped() == 0);
        a.close();
    }
    // Stop releases a waiting player at once: the buffer is full and nobody empties it; closing the synth (and the engine's
    // reset + panic before that) must not hang the sender.
    {
        Out a;
        a.set_event_buffer(long_wait(make(2, WhenFull::Wait, EventThreadMode::SameAsAudio)));
        CHECK(a.open_offline(err));
        a.send_short(note_on(0));   // fills it
        std::atomic<int64_t> returned_after{-1};
        std::atomic<bool> about_to_send{false};
        const auto t0 = std::chrono::steady_clock::now();
        std::thread sender([&] {
            about_to_send = true;
            a.send_short(note_on(1));   // waits
            returned_after = ms_since(t0);
        });
        while (!about_to_send.load() && ms_since(t0) < kHangMs) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));   // into its wait (aborted == 1 below shows that it was)
        CHECK(returned_after.load() < 0);       // still waiting
        // The panic marker gets through a full buffer without waiting (the engine silences the synth when it stops).
        const auto tp = std::chrono::steady_clock::now();
        CHECK(a.event_stage().push_panic());
        CHECK_MSG(ms_since(tp) < kPromptMs, "the panic marker took %lld ms", (long long)ms_since(tp));
        const auto tc = std::chrono::steady_clock::now();
        a.close();                               // the synth goes away: the wait ends now
        sender.join();
        CHECK_MSG(returned_after.load() >= 0 && ms_since(tc) < kPromptMs, "released %lld ms after the close", (long long)ms_since(tc));
        CHECK(a.event_stage().stats().aborted == 1);
    }
    // The 2 s limit: a wait that gets no room is refused and counted (the audio stopped), it never hangs.
    // A busy PC can only make the wait longer, never shorter: a long time is tried again (3 times in all), a short one is not.
    for (int attempt = 1; attempt <= 3; ++attempt) {
        Out a;
        a.set_event_buffer(make(2, WhenFull::Wait, EventThreadMode::SameAsAudio));
        CHECK(a.open_offline(err));
        a.send_short(note_on(0));
        const auto t0 = std::chrono::steady_clock::now();
        a.send_short(note_on(1));
        const int64_t took = ms_since(t0);
        if (took >= 4000 && attempt < 3) { std::printf("  the 2 s wait took %lld ms: tried again\n", (long long)took); a.close(); continue; }
        CHECK_MSG(took >= 1900 && took < 4000, "took %lld ms", (long long)took);
        CHECK(a.event_stage().stats().timed_out == 1 && a.messages_dropped() == 1);
        bool listed = false;
        for (const std::string& line : a.statistics().lines) if (line.find("Waits that hit the 2 s limit: 1") != std::string::npos) listed = true;
        CHECK(listed);
        a.close();
        break;
    }
    thread_choice_while_waiting<Out>();
    // Honest size: the user-visible buffer is the only queue in front of the synth. 40,000 messages sent while the synth does not
    // render (the old hidden queue held about 5,900) all arrive; with a 9,000 buffer the rest waits in the buffer, not in a smaller one.
    {
        Out a;
        a.set_event_buffer(make(50000, WhenFull::Drop, EventThreadMode::Separate));
        CHECK(a.open_offline(err));
        for (int i = 0; i < 40000; ++i) a.send_short(note_on(i));
        const auto t0 = std::chrono::steady_clock::now();
        while (a.event_stage().stats().delivered < 40000 && ms_since(t0) < kHangMs) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK_MSG(a.event_stage().stats().delivered == 40000 && a.messages_dropped() == 0, "delivered %llu dropped %llu",
            (unsigned long long)a.event_stage().stats().delivered, (unsigned long long)a.messages_dropped());
        a.render_offline(pcm.data(), 128);
        CHECK(a.synth().stats().overflow_writes == 0);
        a.close();
        Out b;
        b.set_event_buffer(make(9001, WhenFull::Drop, EventThreadMode::SameAsAudio));
        CHECK(b.open_offline(err));
        for (int i = 0; i < 20000; ++i) b.send_short(note_on(i));
        const auto s = b.event_stage().stats();
        CHECK_MSG(s.fill == 9000 && s.dropped == 11000 && b.messages_dropped() == 11000, "fill %u dropped %llu", s.fill, (unsigned long long)s.dropped);
        b.render_offline(pcm.data(), 128);
        CHECK(b.event_stage().stats().delivered == 9000 && b.synth().stats().overflow_writes == 0);
        b.close();
    }
    // Drop the oldest on the real synth: the freshest messages arrive, in order.
    {
        std::vector<uint8_t> tap, want;
        Out a;
        EventBufferSettings s = make(5, WhenFull::DropOldest, EventThreadMode::SameAsAudio);
        a.set_event_buffer(s);
        a.synth().set_render_tap_for_test(&tap);
        CHECK(a.open_offline(err));
        for (int i = 0; i < 10; ++i) a.send_short(note_on(i));
        for (int i = 6; i < 10; ++i) for (int b = 0; b < 3; ++b) want.push_back(static_cast<uint8_t>(note_on(i) >> (8 * b)));
        a.render_offline(pcm.data(), 128);
        CHECK_MSG(a.event_stage().stats().delivered == 4 && a.event_stage().stats().dropped_oldest == 6, "delivered %llu oldest %llu",
            (unsigned long long)a.event_stage().stats().delivered, (unsigned long long)a.event_stage().stats().dropped_oldest);
        play_until_tap(a, tap, want.size());
        CHECK_MSG(tap == want, "Drop oldest: %zu bytes played, not the last four notes in order", tap.size());
        a.close();
    }
    // Drop newest notes on the real synth: a full buffer refuses new presses, and every press that got in gets its release.
    {
        std::vector<uint8_t> tap;
        Out a;
        a.set_event_buffer(make(8, WhenFull::KeepNoteOffs, EventThreadMode::SameAsAudio));
        a.synth().set_render_tap_for_test(&tap);
        CHECK(a.open_offline(err));
        for (int i = 0; i < 12; ++i) a.send_short(note_on(i));                                          // 12 keys: more than it holds
        for (int i = 0; i < 12; ++i) a.send_short(0x80u | (static_cast<uint32_t>(60 + i) << 8));        // and all their releases
        a.render_offline(pcm.data(), 128);
        const auto s = a.event_stage().stats();
        play_until_tap(a, tap, static_cast<size_t>(s.delivered) * 3);
        int pressed = 0, released = 0;
        for (int key = 60; key < 72; ++key) {
            bool down = false, up = false;
            for (size_t i = 0; i + 2 < tap.size(); i += 3) {
                if (tap[i] == 0x90 && tap[i + 1] == key) down = true;
                if (tap[i] == 0x80 && tap[i + 1] == key && down) up = true;
            }
            pressed += down; released += up;
        }
        CHECK_MSG(pressed > 0 && pressed < 12 && s.dropped > 0, "Drop newest notes: %d of 12 presses played, %llu messages dropped", pressed, (unsigned long long)s.dropped);
        CHECK_MSG(released == pressed, "Drop newest notes: %d presses played, %d released", pressed, released);
        a.close();
    }
    // The player's reset skips what waits (counted) and clears the synth's own queue at that place; panic reaches the synth.
    {
        Out a;
        a.set_event_buffer(make(64, WhenFull::Drop, EventThreadMode::SameAsAudio));
        CHECK(a.open_offline(err));
        for (int i = 0; i < 5; ++i) a.send_short(note_on(i));
        a.reset();
        a.render_offline(pcm.data(), 128);
        auto s = a.event_stage().stats();
        CHECK(s.discarded == 5 && s.delivered == 0 && a.synth().stats().bytes_in == 0);
        a.panic();
        a.render_offline(pcm.data(), 128);
        // the panic reaches the synth as its one in-band "release every note" marker (as on Android), not as 48
        // separate messages: nothing counts as received, the marker is read, and its releases are in the synth's queue (or applied).
        const auto st = a.synth().stats();
        CHECK(st.bytes_in == 0 && st.evbuf.fill == 0 && (a.synth().pending_bytes() > 0 || st.bytes_rendered > 0));
        a.close();
    }
    panic_with_overdue_backlog_leaves_no_hanging_note<Out>();
}

// "Stop all sound" pressed in the synth's own window while the player is sending. The event buffer has one
// writer; the button used to write its all-notes-off into it from the window's thread beside the player's thread, and with
// Wait, Drop newest events and Drop newest notes accepted messages vanished and the sender could hang until the wait limit.
// Now every accepted message reaches the synth, nothing waits out the limit, and the sender finishes. A stress (the button
// pressed again and again for 0.7 s per mode), so the old race shows in practically every run.
// all five "When full" choices, with the event thread and with "same as audio" (the review of an earlier change found
// only three choices and only "same as audio" covered). The counts: the "newest" choices refuse new messages (accepted +
// dropped = sent, and every accepted one reaches the synth); the "oldest" choices accept every message and throw the oldest
// away (accepted + dropped = sent, delivered + thrown away = accepted); Wait loses nothing.
const WhenFull kAllWhenFull[] = { WhenFull::Wait, WhenFull::Drop, WhenFull::KeepNoteOffs, WhenFull::DropOldest, WhenFull::DropOldestNotes };
const char* const kWhenFullNames[] = { "Wait", "Drop newest events", "Drop newest notes", "Drop oldest events", "Drop oldest notes" };

template <class Out> void stop_all_sound_while_sending()
{
    for (int c = 0; c < 10; ++c) {
        const int m = c % 5;
        const EventThreadMode thread = c < 5 ? EventThreadMode::SameAsAudio : EventThreadMode::Separate;
        const WhenFull modes[] = { kAllWhenFull[m] };
        char name[96];
        std::snprintf(name, sizeof(name), "%s, %s", kWhenFullNames[m], thread == EventThreadMode::SameAsAudio ? "same as audio" : "event thread");
        const char* names[] = { name };
        std::string err;
        Out a;
        a.set_event_buffer(long_wait(make(256, kAllWhenFull[m], thread)));
        CHECK(a.open_offline(err));
        std::vector<int16_t> pcm(2 * 128);
        std::atomic<bool> sending{true}, pressing{true}, sender_done{false};
        std::atomic<int> threads_running{0};   // a thread that a loaded machine starts late must not cost the 400 ms window
        std::atomic<uint64_t> sent{0}, presses{0};
        std::thread sender([&] {
            uint64_t n = 0;
            threads_running.fetch_add(1);
            while (sending.load(std::memory_order_relaxed)) {
                a.send_short(0xB0u | (static_cast<uint32_t>(20 + n % 12) << 8) | (static_cast<uint32_t>(n % 128) << 16));   // controllers 20..31
                ++n;
            }
            sent = n;
            sender_done = true;
        });
        std::thread button([&] {
            uint64_t n = 0;
            threads_running.fetch_add(1);
            while (pressing.load(std::memory_order_relaxed)) { a.stop_all_sound(); ++n; std::this_thread::yield(); }
            presses = n;
        });
        const auto t0 = std::chrono::steady_clock::now();
        while (threads_running.load() < 2 && ms_since(t0) < kHangMs) std::this_thread::sleep_for(std::chrono::milliseconds(1));   // both threads are running: the 400 ms window starts now
        const auto t0b = std::chrono::steady_clock::now();
        while (ms_since(t0b) < 400) a.render_offline(pcm.data(), 128);
        pressing = false;
        button.join();
        sending = false;
        const auto t1 = std::chrono::steady_clock::now();
        while (!sender_done.load() && ms_since(t1) < kHangMs) a.render_offline(pcm.data(), 128);
        const bool finished = sender_done.load();
        if (!finished) a.release_blocked_sender();   // the old race: the sender waits for room the consumer never frees
        sender.join();
        const auto t2 = std::chrono::steady_clock::now();
        // An empty buffer is not enough: the consumer counts what it took only after handing it on.
        auto unfinished = [&a] { const auto s = a.event_stage().stats(); return s.fill != 0 || s.delivered + s.dropped_oldest + s.discarded < s.queued; };
        while (unfinished() && ms_since(t2) < kHangMs) {
            a.render_offline(pcm.data(), 128);
            if (thread == EventThreadMode::Separate) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto s = a.event_stage().stats();
        const unsigned long long sn = sent.load(), q = s.queued, d = s.delivered, dr = s.dropped, dro = s.dropped_oldest, to = s.timed_out, pr = presses.load();
        const bool oldest = modes[0] == WhenFull::DropOldest || modes[0] == WhenFull::DropOldestNotes;
        CHECK_MSG(finished, "%s: the sender still waited 30 s after the end", names[0]);
        if (oldest) CHECK_MSG(d + dro == q && s.discarded == 0, "%s: %llu accepted, %llu reached the synth, %llu thrown away (%llu presses)", names[0], q, d, dro, pr);
        else CHECK_MSG(q == d && dro == 0 && s.discarded == 0, "%s: %llu accepted, %llu reached the synth (%llu presses)", names[0], q, d, pr);
        CHECK_MSG(q + dr == sn && s.timed_out == 0, "%s: %llu sent, %llu accepted, %llu dropped, %llu timed out", names[0], sn, q, dr, to);
        if (modes[0] == WhenFull::Wait) CHECK_MSG(dr == 0 && q == sn, "%s: %llu sent, %llu accepted", names[0], sn, q);
        CHECK(pr > 0 && sn > 0);
        a.close();
    }
}

// (review of an earlier change, P2-1): "Stop all sound" really silences, with the player idle. An organ note held by the
// sustain pedal sounds until the button's all-notes-off and pedal-up end it; a button that did nothing leaves it sounding.
// Every "When full" choice, with the event thread and with "same as audio" (the event thread applies the wish when its buffer
// is empty; "same as audio" at the next audio block).
template <class Out> void stop_all_sound_silences_idle()
{
    std::vector<int16_t> pcm(2 * 128);
    for (int c = 0; c < 10; ++c) {
        const int m = c % 5;
        const EventThreadMode thread = c < 5 ? EventThreadMode::SameAsAudio : EventThreadMode::Separate;
        const char* tn = thread == EventThreadMode::SameAsAudio ? "same as audio" : "event thread";
        std::string err;
        Out a;
        a.set_event_buffer(make(256, kAllWhenFull[m], thread));
        CHECK(a.open_offline(err));
        // Plays about `ms` of sound at about the real speed (the synth places messages by the clock).
        auto play = [&](int ms) {
            const auto t0 = std::chrono::steady_clock::now();
            while (ms_since(t0) < ms) { a.render_offline(pcm.data(), 128); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
        };
        a.send_short(0x13CFu);     // channel 16: church organ (sounds as long as the key is held)
        a.send_short(0x7F40BFu);   // sustain pedal down
        a.send_short(0x643C9Fu);   // note on
        a.send_short(0x003C8Fu);   // note off: the pedal holds the note
        play(300);
        for (int extra = 0; extra < kHangMs && a.synth().stats().voices < 1; extra += 20) play(20);   // a loaded machine may start the event thread late: wait for the note, bounded
        const unsigned before = static_cast<unsigned>(a.synth().stats().voices);
        a.stop_all_sound();
        play(600);
        // A late event thread applies the button late; a button that does nothing leaves the pedal-held organ note for good.
        for (int extra = 0; extra < 10000 && a.synth().stats().voices != 0; extra += 20) play(20);
        const unsigned after = static_cast<unsigned>(a.synth().stats().voices);
        CHECK_MSG(before >= 1 && after == 0, "stop all sound, idle, %s, %s: %u voices before, %u after", kWhenFullNames[m], tn, before, after);
        a.close();
    }
}

// the panic in "Drop" mode while the synth's queue holds more overdue messages than its size (the sound stalled right
// after the panic reached it). The per-block rule drops the newest overdue messages beyond the size but never "all notes off" or
// "all sound off"; a lone "sustain pedal up" was dropped, and an organ note held by the pedal rang on (Sonivox treats "all sound
// off" as "all notes off", which leaves pedal-held notes sounding). The clock is the test's own, so the stall is exact.
inline int64_t& fake_now_us() { static int64_t t = 1000000; return t; }

template <class Out> void panic_with_overdue_backlog_leaves_no_hanging_note()
{
    std::string err;
    Out a;
    a.synth().set_time_source([] { return static_cast<uint64_t>(fake_now_us()); });
    a.set_event_buffer(make(4096, WhenFull::Drop, EventThreadMode::SameAsAudio));
    a.set_queue_messages(64);                 // the smallest size
    CHECK(a.open_offline(err));
    std::vector<int16_t> pcm(2048 * 2);
    const int rate = android::SonivoxSynth::kSampleRate;
    auto render = [&](uint32_t frames) {      // the clock moves with the audio, as with a real sound card
        a.render_offline(pcm.data(), frames);
        fake_now_us() += static_cast<int64_t>(frames) * 1000000 / rate;
    };
    for (int i = 0; i < 4; ++i) render(128);
    a.send_short(0x13CFu);                    // channel 16: church organ (sounds as long as the key is held)
    a.send_short(0x7F40BFu);                  // sustain pedal down
    a.send_short(0x643C9Fu);                  // note on
    a.send_short(0x003C8Fu);                  // note off: the pedal holds the note
    for (int i = 0; i < 20; ++i) render(128);
    CHECK(a.synth().stats().voices >= 1);
    for (int i = 0; i < 200; ++i) a.send_short(0x0014B0u);   // 200 harmless controllers (20) on channel 1: more than the size
    a.panic();
    a.render_offline(pcm.data(), 128);        // all of it reaches the synth's queue and waits out the delay
    fake_now_us() += 200000;                  // the sound stalls for 200 ms: everything waiting is now overdue
    for (int i = 0; i < 6; ++i) render(128);
    const uint64_t dropped = a.synth().stats().queue_dropped();
    CHECK(dropped > 0);                       // the backlog beyond the size was dropped (the test reached the rule)
    for (int i = 0; i < 30; ++i) render(2048);   // about 1.4 s
    CHECK(a.synth().stats().voices == 0);     // the panic's "all notes off" ended the held note
    a.send_short(0x643C9Fu);                  // a new note after the panic, on the same channel
    for (int i = 0; i < 2; ++i) render(2048);
    CHECK_MSG(a.synth().stats().voices >= 1, "the note after the panic does not sound: its end proves nothing");
    a.send_short(0x003C8Fu);                  // and its note off: with the pedal still down it would ring on
    for (int i = 0; i < 30; ++i) render(2048);   // about 1.4 s: a released organ note has ended
    const int voices = static_cast<int>(a.synth().stats().voices);
    if (voices != 0) std::printf("  panic with an overdue backlog beyond the size (Drop): %d voices ring on (%llu dropped)\n", voices, (unsigned long long)dropped);
    CHECK(voices == 0);
    a.close();
}

// (review P3-3): SVFIX's held Wait line on the desktop outputs. Wait with "Keep each audio block on time": while the
// audio thread is behind and more than the synth queue's size waits in the synth, the output's hand-over holds the message in the
// event buffer (counted as a hold; nothing is lost), as the Drop modes drop there. A hand clock (5.805 ms a block), mixing that takes
// 5 ms of each block on the synth's hand-over clock, 5,000 messages sent before each of 40 blocks, queue size 1,000. Without the
// held line (wait_backlog_full in hand_to_synth) the line grows until the synth's ring is full. Then the rest plays out under the same limit:
// everything is played: nothing lost, all in order.
template <class Out> void wait_line_held_at_the_size()
{
    std::string err;
    Out a;
    std::vector<uint8_t> tap;
    android::SonivoxSynth& synth = a.synth();
    synth.set_render_tap_for_test(&tap);
    std::shared_ptr<std::atomic<int64_t>> fake = std::make_shared<std::atomic<int64_t>>(1000000000);
    synth.set_handover_clock_for_test([fake]() { return fake->fetch_add(2000) + 2000; });
    synth.set_mix_cost_for_test([fake]() { fake->fetch_add(5000000); });
    synth.set_time_source([] { return static_cast<uint64_t>(fake_now_us()); });
    EventBufferSettings s = make(400000, WhenFull::Wait, EventThreadMode::SameAsAudio);
    s.keep_block_on_time = true;
    a.set_event_buffer(s);
    a.set_queue_messages(1000);
    CHECK(a.open_offline(err));
    synth.set_timed_events(true);
    synth.set_event_delay_frames(128);
    std::vector<int16_t> pcm(128 * 2);
    a.render_offline(pcm.data(), 128);
    std::vector<uint8_t> sent;
    int n = 0;
    size_t most_shown = 0;
    for (int k = 0; k < 40; ++k) {
        for (int i = 0; i < 5000; ++i, ++n) {
            const int j = n / 2;
            const uint32_t status = (n & 1) ? 0x80u : 0x90u, ch = static_cast<uint32_t>(j % 16), key = static_cast<uint32_t>(36 + (j * 7) % 60);
            const uint32_t vel = (n & 1) ? 0u : static_cast<uint32_t>(64 + j % 60);
            a.send_short((status | ch) | (key << 8) | (vel << 16));
            sent.push_back(static_cast<uint8_t>(status | ch)); sent.push_back(static_cast<uint8_t>(key)); sent.push_back(static_cast<uint8_t>(vel));
        }
        fake_now_us() += 5805;
        a.render_offline(pcm.data(), 128);
        // "waiting now" (the overdue line at the block's start) over the last 10 blocks: the line swings while the event buffer's
        // backlog is let in after the line has run empty, then settles at the size (1,000 plus the message that found it full).
        if (k >= 30) most_shown = std::max(most_shown, synth.overdue_shown());
    }
    const uint64_t holds = synth.stats().ev_synth_holds;
    CHECK_MSG(holds > 0, "Wait line held: the sender was held %llu times", (unsigned long long)holds);
    CHECK_MSG(most_shown <= 1000 + 8, "Wait line held: waiting now at most %zu in the last 10 blocks (size 1,000)", most_shown);
    const uint64_t total = static_cast<uint64_t>(n) * 3u;
    int calls = 0;
    while (synth.stats().bytes_rendered < total && calls < 4000) { fake_now_us() += 5805; a.render_offline(pcm.data(), 128); ++calls; }
    const android::SynthStats st = synth.stats();
    const auto live = a.live();
    CHECK_MSG(st.bytes_rendered == total && live.event_buffer.refused() == 0 && live.dropped_queue == 0, "Wait line held: all %llu bytes played (%llu), none refused at the event buffer (%llu) or dropped by the queue (%llu)", (unsigned long long)total, (unsigned long long)st.bytes_rendered, (unsigned long long)live.event_buffer.refused(), (unsigned long long)live.dropped_queue);
    std::printf("  Wait line held: inner pass-through refusals (holds) %llu, Not played %llu\n", (unsigned long long)st.evbuf.refused(), (unsigned long long)live.dropped);
    // the earlier change's finding): the synth's own inner pass-through buffer refused some messages while the line was
    // held (17 to 74 in that run); each was handed over again and played, so Not played must stay 0 (it showed them before).
    CHECK_MSG(live.dropped == 0 && live.dropped_evbuf == 0, "Wait line held: Not played %llu (event buffer part %llu) although everything played",
        (unsigned long long)live.dropped, (unsigned long long)live.dropped_evbuf);
    CHECK(tap == sent);
    a.close();
}

// ---- the slowdown on the real synth (sound on; --evbuf-measure) ---------------------------------------------------------

struct SongMessage { int64_t due_us; uint32_t packed; };

// Generated dense songs (never a user file): "ctrl-50k" = controllers 20..31 on 16 channels, 50,000 per second (almost no
// synth work); "notes-40k" = 20 ms notes on all 16 channels, 20,000 notes per second (40,000 messages per second).
inline std::vector<SongMessage> make_song(const std::string& name, double seconds)
{
    std::vector<SongMessage> v;
    if (name == "ctrl-50k") {
        const int64_t n = static_cast<int64_t>(50000 * seconds);
        v.reserve(static_cast<size_t>(n));
        for (int64_t i = 0; i < n; ++i)
            v.push_back({ i * 20, 0xB0u | static_cast<uint32_t>(i % 16) | (static_cast<uint32_t>(20 + (i / 16) % 12) << 8) | (static_cast<uint32_t>(i % 128) << 16) });
    } else {   // notes-40k
        const int64_t n = static_cast<int64_t>(20000 * seconds);
        std::vector<SongMessage> offs;
        for (int64_t i = 0; i < n; ++i) {
            const uint32_t ch = static_cast<uint32_t>(i % 16), key = static_cast<uint32_t>(36 + (i * 7) % 60);
            v.push_back({ i * 50, 0x90u | ch | (key << 8) | (100u << 16) });
            offs.push_back({ i * 50 + 20000, 0x80u | ch | (key << 8) });
        }
        v.insert(v.end(), offs.begin(), offs.end());
        std::stable_sort(v.begin(), v.end(), [](const SongMessage& a, const SongMessage& b) { return a.due_us < b.due_us; });
    }
    return v;
}

struct RunResult {
    double speed = 0, seconds = 0, max_lag_ms = 0, sent_per_s = 0;
    bool capped = false;
    uint64_t sent = 0, dropped = 0, timed_out = 0, waited = 0, synth_overflow = 0, delivered = 0;
    double wait_total_ms = 0;
    uint32_t peak = 0;
};

// Plays the song like the engine in Queue mode (each message at its due time; when held, the next ones follow at once and the
// lag grows; nothing is skipped by the sender), into an open synth. Stops at `cap_s` of real time.
template <class Out> RunResult play_song(Out& out, const std::vector<SongMessage>& song, double cap_s)
{
    RunResult r;
    const auto t0 = std::chrono::steady_clock::now();
    const auto clock_us = [&] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count(); };
    int64_t max_lag = 0;
    size_t i = 0;
    for (; i < song.size(); ++i) {
        int64_t now = clock_us();
        if (now > static_cast<int64_t>(cap_s * 1e6)) { r.capped = true; break; }
        if (song[i].due_us > now + 1500) std::this_thread::sleep_for(std::chrono::microseconds(song[i].due_us - now - 1000));
        while ((now = clock_us()) < song[i].due_us) {}
        max_lag = std::max(max_lag, now - song[i].due_us);
        out.send_short(song[i].packed);
    }
    const int64_t end = clock_us();
    const int64_t song_us = i < song.size() ? song[i].due_us : (song.empty() ? 0 : song.back().due_us);
    r.sent = i;
    r.seconds = end / 1e6;
    r.speed = end > 0 ? std::min(1.0, static_cast<double>(song_us) / static_cast<double>(end)) : 1.0;
    if (!r.capped && end <= song_us + 5000) r.speed = 1.0;
    r.max_lag_ms = max_lag / 1000.0;
    r.sent_per_s = end > 0 ? static_cast<double>(i) * 1e6 / static_cast<double>(end) : 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(150));   // let the last messages through before reading
    const auto s = out.event_stage().stats();
    r.dropped = s.dropped;
    r.timed_out = s.timed_out;
    r.waited = s.waited;
    r.wait_total_ms = s.wait_total_us / 1000.0;
    r.peak = s.peak_fill;
    r.delivered = s.delivered;
    r.synth_overflow = out.synth().stats().overflow_writes;
    return r;
}

// ---- Even against Bursts on the real synth (prompt 016; `--evbuf-measure <secs> <cap> modes [csv]`) ------------------------------------
// Wait mode, sizes 64 and 4096, steady intake 2 ms and 18 ms and immediately, each with Even and with Bursts timing, on the two
// generated songs. Per run: speed, events per second through, the render cost of the real synth (share of the audio time, worst
// block) and the processor time of the whole test program as a share of one core. (The timing of each event is measured on the
// simulated synth: `midibn-evbuf-tests --timing`.)
inline double process_cpu_seconds()
{
#if defined(_WIN32)
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
    auto ft = [](const FILETIME& f) { return static_cast<double>((static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e7; };
    return ft(k) + ft(u);
#else
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
#endif
}

template <class Out, class Setup> int measure_modes(double seconds, double cap_s, FILE* csv, Setup setup)
{
    using namespace midibn;
    struct Case { const char* name; output::IntakeMode intake; uint32_t step_us; };
    const Case cases[3] = { { "steady 2 ms", output::IntakeMode::Steady, 2000 }, { "steady 18 ms", output::IntakeMode::Steady, 18000 }, { "immediately", output::IntakeMode::Immediately, 1000 } };
    if (csv) std::fprintf(csv, "song,size,intake,timing,speed,seconds,sent_per_s,render_load_pct,render_worst_pct,slowest_block_ms,blocks,process_cpu_pct,waited,delivered\n");
    std::printf("%-9s %5s %-13s %-6s %7s %9s %8s %8s %9s %7s\n", "song", "size", "intake", "timing", "speed", "sent/s", "render%", "worst%", "slowest", "cpu%");
    for (const char* songName : { "notes-40k", "ctrl-50k" }) {
        const std::vector<SongMessage> song = make_song(songName, seconds);
        for (uint32_t size : { 64u, 4096u }) {
            for (const Case& cs : cases) {
                for (output::EventTiming tm : { output::EventTiming::Even, output::EventTiming::Bursts }) {
                    Out out; setup(out);
                    EventBufferSettings s;
                    s.size = size; s.when_full = WhenFull::Wait; s.wait_limit_ms = 0; s.intake = cs.intake; s.intake_step_us = cs.step_us; s.timing = tm;
                    out.event_stage().apply(s);
                    platform::OutputStatus st = out.open(0);
                    if (!st.ok()) { std::printf("the synth could not be opened: %s\n", st.message.c_str()); return 1; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(300));
                    const double cpu0 = process_cpu_seconds();
                    const auto w0 = std::chrono::steady_clock::now();
                    const RunResult r = play_song(out, song, cap_s);
                    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
                    const double cpu = process_cpu_seconds() - cpu0;
                    const auto live = out.live();
                    out.reset();
                    out.panic();
                    out.close();
                    const double cpuPct = wall > 0 ? 100.0 * cpu / wall : 0;
                    const char* tmn = tm == output::EventTiming::Even ? "even" : "bursts";
                    std::printf("%-9s %5u %-13s %-6s %7.3f %9.0f %7.1f%% %7.1f%% %7.2fms %6.0f%%%s\n", songName, size, cs.name, tmn, r.speed, r.sent_per_s,
                        live.load_percent, live.render_worst_percent, live.s.max_render_us / 1000.0, cpuPct, r.capped ? "  (capped)" : "");
                    if (csv) {
                        std::fprintf(csv, "%s,%u,%s,%s,%.4f,%.3f,%.0f,%.2f,%.2f,%.3f,%llu,%.1f,%llu,%llu\n", songName, size, cs.name, tmn, r.speed, r.seconds, r.sent_per_s,
                            live.load_percent, live.render_worst_percent, live.s.max_render_us / 1000.0, (unsigned long long)live.s.blocks_rendered, cpuPct,
                            (unsigned long long)r.waited, (unsigned long long)r.delivered);
                        std::fflush(csv);
                    }
                }
            }
        }
    }
    return 0;
}

// The matrix: sizes 1, 2, 16, 64, 4096 x its own thread / audio thread x Wait / Drop, plus OmniMIDI timing rows; each on both
// songs. Then the throughput cost of Wait against Drop (a sender as fast as it can) and how soon Stop releases a waiting
// player. Writes one CSV line per run to `csv` (may be null) and prints a table.
template <class Out, class Setup> int measure(double seconds, double cap_s, const std::string& only, FILE* csv, Setup setup)
{
    using namespace midibn;
    if (!(seconds > 0) || !(cap_s > 0) || (!only.empty() && only != "modes" && only != "ctrl-50k" && only != "notes-40k")) {
        std::printf("NOT MEASURED: wanted --evbuf-measure [song seconds] [cap seconds] [ctrl-50k|notes-40k|modes|all] [csv file]\n");
        return 2;
    }
    if (only == "modes") return measure_modes<Out>(seconds, cap_s, csv, setup);
    struct Row { uint32_t size; EventThreadMode thread; WhenFull full; bool omni; };
    std::vector<Row> rows;
    for (uint32_t size : { 1u, 2u, 16u, 64u, 4096u })
        for (EventThreadMode t : { EventThreadMode::Separate, EventThreadMode::SameAsAudio })
            for (WhenFull f : { WhenFull::Wait, WhenFull::Drop }) rows.push_back({ size, t, f, false });
    for (uint32_t size : { 2u, 16u, 64u }) rows.push_back({ size, EventThreadMode::Separate, WhenFull::Wait, true });
    if (csv) std::fprintf(csv, "song,size,thread,when_full,steady_1ms,speed,seconds,capped,max_lag_ms,sent,sent_per_s,dropped_full,waited,wait_total_ms,timed_out,peak_fill,delivered,synth_queue_full\n");
    std::printf("%-9s %5s %-6s %-4s %-4s %7s %9s %10s %10s %9s %9s\n", "song", "size", "thread", "full", "omni", "speed", "max lag", "sent/s", "dropped", "waited", "timedout");
    for (const char* songName : { "ctrl-50k", "notes-40k" }) {
        if (!only.empty() && only != songName) continue;
        const std::vector<SongMessage> song = make_song(songName, seconds);
        for (const Row& row : rows) {
            Out out; setup(out);
            out.set_event_buffer(make(row.size, row.full, row.thread, row.omni));
            platform::OutputStatus st = out.open(0);
            if (!st.ok()) { std::printf("the synth could not be opened: %s\n", st.message.c_str()); return 1; }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));   // the sound output is running
            const RunResult r = play_song(out, song, cap_s);
            out.reset();
            out.panic();
            out.close();
            const char* th = row.thread == EventThreadMode::SameAsAudio ? "audio" : "own";
            const char* fu = row.full == WhenFull::Wait ? "wait" : "drop";
            std::printf("%-9s %5u %-6s %-4s %-4s %7.3f %7.0f ms %10.0f %10llu %9llu %9llu%s\n", songName, row.size, th, fu, row.omni ? "yes" : "no", r.speed,
                r.max_lag_ms, r.sent_per_s, (unsigned long long)r.dropped, (unsigned long long)r.waited, (unsigned long long)r.timed_out, r.capped ? "  (capped)" : "");
            if (csv) {
                std::fprintf(csv, "%s,%u,%s,%s,%s,%.4f,%.3f,%s,%.1f,%llu,%.0f,%llu,%llu,%.1f,%llu,%u,%llu,%llu\n", songName, row.size, th, fu, row.omni ? "yes" : "no",
                    r.speed, r.seconds, r.capped ? "yes" : "no", r.max_lag_ms, (unsigned long long)r.sent, r.sent_per_s, (unsigned long long)r.dropped,
                    (unsigned long long)r.waited, r.wait_total_ms, (unsigned long long)r.timed_out, r.peak, (unsigned long long)r.delivered,
                    (unsigned long long)r.synth_overflow);
                std::fflush(csv);
            }
        }
    }
    // Throughput: the sender as fast as it can for one second, size 4096, its own thread.
    std::printf("\nthroughput (sender as fast as it can, 1 s, size 4096, own thread):\n");
    for (WhenFull f : { WhenFull::Drop, WhenFull::Wait }) {
        Out out; setup(out);
        out.set_event_buffer(make(4096, f, EventThreadMode::Separate));
        if (!out.open(0).ok()) { std::printf("NOT MEASURED: the synth could not be opened\n"); return 1; }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t n = 0;
        while (ms_since(t0) < 1000) { out.send_short(0xB0u | (static_cast<uint32_t>(n % 16)) | (21u << 8) | (static_cast<uint32_t>(n % 128) << 16)); ++n; }
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const auto s = out.event_stage().stats();
        const uint64_t synthFull = out.synth().stats().overflow_writes;
        std::printf("  %s: offered %.0f per second, accepted %.0f per second, taken by the synth's queue %.0f per second, dropped at the event buffer %llu, "
            "lost at the synth's full queue %llu, waited %llu times (%.0f ms in all)\n",
            f == WhenFull::Wait ? "Wait" : "Drop", n / secs, s.queued / secs, (s.delivered - std::min<uint64_t>(s.delivered, synthFull)) / secs,
            (unsigned long long)s.dropped, (unsigned long long)synthFull, (unsigned long long)s.waited, s.wait_total_us / 1000.0);
        if (csv) std::fprintf(csv, "throughput,4096,own,%s,no,,%.3f,,,%llu,%.0f,%llu,%llu,%.1f,%llu,%u,%llu,%llu\n", f == WhenFull::Wait ? "wait" : "drop", secs,
            (unsigned long long)n, s.queued / secs, (unsigned long long)s.dropped, (unsigned long long)s.waited, s.wait_total_us / 1000.0,
            (unsigned long long)s.timed_out, s.peak_fill, (unsigned long long)s.delivered, (unsigned long long)out.synth().stats().overflow_writes);
        out.reset();
        out.panic();
        out.close();
    }
    // Stop during the strongest slowdown (size 2, audio thread, Wait): the sender checks "stop" before every send, as the
    // engine does; how long until it is out, then the engine's reset + panic, then close.
    std::printf("\nStop during the strongest slowdown (size 2, audio thread, Wait):\n");
    for (int k = 0; k < 3; ++k) {
        Out out; setup(out);
        out.set_event_buffer(make(2, WhenFull::Wait, EventThreadMode::SameAsAudio));
        if (!out.open(0).ok()) { std::printf("NOT MEASURED: the synth could not be opened\n"); return 1; }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::atomic<bool> stop{false};
        std::thread sender([&] {
            uint64_t n = 0;
            while (!stop.load()) { out.send_short(0xB0u | (static_cast<uint32_t>(n % 16)) | (21u << 8)); ++n; }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        const auto t0 = std::chrono::steady_clock::now();
        stop = true;
        sender.join();
        const auto t1 = std::chrono::steady_clock::now();
        out.reset();
        out.panic();
        const auto t2 = std::chrono::steady_clock::now();
        out.close();
        const auto t3 = std::chrono::steady_clock::now();
        auto us = [](std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
            return std::chrono::duration_cast<std::chrono::microseconds>(b - a).count() / 1000.0;
        };
        std::printf("  run %d: sender out after %.1f ms, reset + panic %.1f ms, close %.1f ms\n", k + 1, us(t0, t1), us(t1, t2), us(t2, t3));
        if (csv) std::fprintf(csv, "stop,2,audio,wait,no,,%.4f,,%.1f,,,,,%.1f,,,,\n", us(t0, t3) / 1000.0, us(t0, t1), us(t1, t2));
    }
    return 0;
}

} // namespace evbuf_checks
