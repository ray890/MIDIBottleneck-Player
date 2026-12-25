// Decision 12: the one-line status of a synth page ("Playing normally", "Held by the send limit", "Synth busy", "Synth too slow",
// "Sound gaps"), worked out from the figures the page already shows, and which of the page's boxes explains it (outlined amber or red).
// The rules first came to the Android player's synth tab (android/player/.../SynthStatusLine.java, pure Java); this is the
// same rule set for the desktop players (the Windows player's Synth window; the GTK player can use it later). Header-only
// and portable (no window code), so any frontend can include it without a build-list change.
//
// The Java class stays Android's copy (the Android UI is Java and refreshes this many times a second; a call into native code per
// refresh would cost more than the rules). The two must keep the same order, thresholds, hold and words: ui_tests runs the same
// scenarios as SynthStatusLineHostTest, and that host test reads this file and checks the constants and the words.
//
// The rules (one place; the page and the help say the same):
//  - Synth too slow (render over 100 %): the Render time box is at or above 100 % now, the slowest block of the companion's last report
//    is at or above 100 %, or the slow block count went up.
//  - Sound gaps: the Sound gaps count went up, or the sound output stopped (the playback device went away).
//  - Synth busy: a synth behind a companion (Android's BASSMIDI companion): the companion said it is busy, or the player's busy-synth
//    hold ran (at least 50 ms in a row, or at least 20 ms in the last second). A synth inside the player (Sonivox; Integrated BASSMIDI
//    on Windows): its event buffer is full in Wait, or the player waited for it at least 20 ms in the last second; Android's
//    experimental render wait (a test switch) holding the player at least 20 ms in the last second counts here too.
//  - Held by the send limit (only a synth behind a companion has a send limit): the send limit held the player at least 50 ms in a
//    row, or at least 20 ms in the last second.
//  - Playing normally: none of these.
// Priority when several apply: too slow, then sound gaps, then busy, then send limit (the cause before its consequence). A cause
// counts for kHoldMs after it was last seen, so a state stays at least that long and the line does not flicker; a more important
// state replaces a less important one at once. While the song is paused or stopped the line says "Stopped" (a sixth state, neutral grey;
// handoff question 6); no line while the synth reports no figures. the hold was 2 s; a held time
// counts only on the reading where its total rose (so a state clears kHoldMs after its last cause, not up to 1 s later).
//
// from the review of the Android copy (internal design notes F1-F3, F7); the Android Java copy must
// match after its own fix:
//  - Readings that stopped (the page was closed or hidden: more than kGapMs between two readings) forget the old baselines, so the
//    first reading after the break only sets them, as at a start: what was counted while nobody looked is never shown as "now".
//  - Only the boxes whose own figure explains the state are outlined: Render time only while it is at or above 100 %, the slowest
//    block only while it reads 100 % or more, Slow blocks / Sound gaps / Late messages only while their count went up (within the
//    hold). "Synth too slow" therefore also outlines Sound gaps when gaps are being counted, and never a Late messages box showing 0.
//  - Outlines go on figures, never on a setting box (a choice the user made shows nothing about the state).
#pragma once

#include <cstdint>
#include <string>

namespace midibn {
namespace app {

enum class SynthStatusState { Normal = 0, SendLimit = 1, Busy = 2, TooSlow = 3, Gaps = 4, Stopped = 5 };
const int kSynthStatusStateCount = 6;

// The boxes a state can outline: figures only, never a setting. Each frontend maps them to its own widgets (Android's ids in
// brackets: Sonivox / companion); a page without such a figure outlines nothing for it.
enum class SynthStatusBox {
    RenderNow = 0,      // the Render time box (render.now / render.bass)
    RenderMax,          // the box with the slowest block (render.max)
    SlowBlocks,         // the count of blocks that took too long (load.late "Late buffers" / load.slow)
    LateMessages,       // late MIDI messages (load.midi / load.late)
    SoundGaps,          // the count of sound gaps (load.android / load.gaps)
    SoundOutput,        // the figure line of the sound output in use (Windows: rate and device); not Android's Output choice box
    QueueFill,          // the companion's queue (queue.fill)
    EventBufferFill,    // the event buffer (evbuf.fill)
    Count
};
const int kSynthStatusBoxCount = static_cast<int>(SynthStatusBox::Count);

enum class SynthStatusOutline { None = 0, Warn = 1, Danger = 2 };   // none, amber, red

// The decided words (project decision of 2026-11-17); never renamed without the user.
inline const char* synth_status_name(SynthStatusState s)
{
    static const char* const kNames[kSynthStatusStateCount] = { "Playing normally", "Held by the send limit", "Synth busy", "Synth too slow", "Sound gaps", "Stopped" };
    const int i = static_cast<int>(s);
    return i >= 0 && i < kSynthStatusStateCount ? kNames[i] : "";
}

// One refresh's figures. -1 = not known. Counters and held times are running totals (they may fall on a reset: that is not counted).
struct SynthStatusReading {
    bool known = false;          // the synth reports figures now (false: no line)
    bool companion = false;      // the synth sits behind a companion (Android's BASSMIDI companion; Java: `bass`)
    bool render_over = false;    // the Render time box is at or above 100 % now
    bool peak_over = false;      // companion: the slowest block of its last report is at or above 100 %
    bool render_max_over = false; // the slowest-block figure the page shows reads 100 % or more (outline only, not a cause)
    int64_t slow_blocks = -1;    // blocks that took longer than their own length
    int64_t late_messages = -1;  // late MIDI messages (outline only, not a cause); -1 when the page shows no count ("not timed")
    int64_t gaps = -1;           // sound gaps (the sound output ran dry)
    bool output_lost = false;    // the sound output stopped (device removed or changed)
    bool companion_busy = false; // companion: its BUSY flag
    bool busy_hold_now = false;  // companion: the player's busy-synth hold is running
    int64_t busy_held_ms = -1;   // companion: time held by a busy synth; synth inside the player: time the player waited for the event buffer
    bool buffer_full = false;    // synth inside the player, Wait: the event buffer is full now
    int64_t mix_held_ms = -1;    // Android Sonivox: time the experimental render wait held the player
    bool send_held_now = false;  // companion: the send limit holds the player now
    int64_t send_held_ms = -1;   // companion: time held by the send limit
};

// What the line shows: the state, its words, and the outline of each box.
struct SynthStatusShown {
    SynthStatusState state = SynthStatusState::Normal;
    std::string text;
    SynthStatusOutline outline[kSynthStatusBoxCount] = {};
    SynthStatusOutline box(SynthStatusBox b) const { return outline[static_cast<int>(b)]; }
    bool same(const SynthStatusShown& o) const
    {
        if (o.state != state || o.text != text) return false;
        for (int i = 0; i < kSynthStatusBoxCount; ++i) if (o.outline[i] != outline[i]) return false;
        return true;
    }
};

class SynthStatusLine {
public:
    static const int64_t kHoldMs = 750;             // a cause counts this long after it was last seen (milliseconds); was 2000
    static const int64_t kHeldMsPerSecond = 20;     // a hold counts from this much held time within the last second (milliseconds),
    static const int64_t kHeldRunMs = 50;           // or from one hold running this long without a break (milliseconds)
    static const int64_t kGapMs = 1000;             // more than this between two readings: the readings stopped (baselines forgotten)

    SynthStatusLine() { clear(); }

    // Forgets everything (the synth changed, or nothing plays).
    void clear()
    {
        for (int i = 0; i < kCauseCount; ++i) seen_[i] = kNever;
        slow_count_.clear(); gap_count_.clear(); late_count_.clear();
        busy_rise_.clear(); mix_rise_.clear(); send_rise_.clear(); busy_run_.clear(); send_run_.clear();
        has_shown_ = false;
        last_ms_ = kNever;
    }

    // Takes one refresh. `playing`: the song is playing (paused or stopped: no line). Returns what to show, or nullptr for no line.
    // The pointer stays valid until the next call; it is the same object (and unchanged) while nothing changed.
    const SynthStatusShown* update(const SynthStatusReading& r, bool playing, int64_t now_ms)
    {
        if (!r.known) { clear(); return nullptr; }
        if (!playing) {   // (handoff question 6, C): stopped or paused: the sixth state, "Stopped"
            clear();
            SynthStatusShown s;
            s.state = SynthStatusState::Stopped;
            s.text = synth_status_name(SynthStatusState::Stopped);
            has_shown_ = true;
            if (!s.same(shown_)) { shown_ = s; ++changes_; }
            return &shown_;
        }
        if (r.companion != companion_) { clear(); companion_ = r.companion; }
        if (last_ms_ != kNever && now_ms - last_ms_ > kGapMs) clear();   // the readings stopped: this one only sets the baselines
        last_ms_ = now_ms;
        render_max_over_ = r.render_max_over;
        if (r.render_over) seen_[kRender] = now_ms;
        if (r.peak_over) seen_[kPeak] = now_ms;
        if (slow_count_.rose(r.slow_blocks)) seen_[kSlowBlock] = now_ms;
        if (gap_count_.rose(r.gaps)) seen_[kGaps] = now_ms;
        if (late_count_.rose(r.late_messages)) seen_[kLate] = now_ms;
        if (r.output_lost) seen_[kLost] = now_ms;
        // (a held time counts on the reading where its total rose, so its state clears kHoldMs after the last rise, not up to 1 s later)
        const bool busy_up = busy_rise_.feed(r.busy_held_ms, now_ms), mix_up = mix_rise_.feed(r.mix_held_ms, now_ms), send_up = send_rise_.feed(r.send_held_ms, now_ms);
        const bool busy_long = busy_run_.long_enough(r.busy_hold_now, now_ms);
        if (!r.companion && (r.buffer_full || (busy_up && busy_rise_.last_second(now_ms) >= kHeldMsPerSecond))) seen_[kBuffer] = now_ms;
        if (r.companion && (r.companion_busy || busy_long || (busy_up && busy_rise_.last_second(now_ms) >= kHeldMsPerSecond))) seen_[kCompanion] = now_ms;
        if (mix_up && mix_rise_.last_second(now_ms) >= kHeldMsPerSecond) seen_[kMix] = now_ms;
        if (send_run_.long_enough(r.send_held_now, now_ms) || (send_up && send_rise_.last_second(now_ms) >= kHeldMsPerSecond)) seen_[kSend] = now_ms;

        const SynthStatusShown s = decide(r.companion, now_ms);
        if (!has_shown_ || !s.same(shown_)) { shown_ = s; has_shown_ = true; ++changes_; }
        return &shown_;
    }

    // How many times what is shown changed (a frontend redraws only when this moved).
    uint64_t changes() const { return changes_; }

private:
    static const int64_t kNever = INT64_MIN / 2;

    // A running total of held time: how much it rose within the last second.
    class Rise {
    public:
        // Feeds the total now (-1 = not known); a total that fell (a reset or a restart) starts again without counting.
        bool feed(int64_t total, int64_t now_ms)   // true when the total went up at this reading
        {
            if (total < 0) { last_ = -1; return false; }
            const bool up = last_ >= 0 && total > last_;
            if (up) {
                if (n_ == kSize) { for (int i = 1; i < n_; ++i) { at_[i - 1] = at_[i]; by_[i - 1] = by_[i]; } --n_; }
                at_[n_] = now_ms; by_[n_] = total - last_; ++n_;
            }
            last_ = total;
            return up;
        }
        int64_t last_second(int64_t now_ms) const
        {
            int64_t sum = 0;
            for (int i = 0; i < n_; ++i) if (now_ms - at_[i] < 1000) sum += by_[i];
            return sum;
        }
        void clear() { n_ = 0; last_ = -1; }
    private:
        static const int kSize = 256;   // (Java: 64; 256 keeps a whole second at a 144 Hz screen refresh: review F5)
        int64_t at_[kSize] = {}, by_[kSize] = {};
        int n_ = 0;
        int64_t last_ = -1;
    };

    // A running count: did it go up at this reading.
    class Count {
    public:
        bool rose(int64_t total)
        {
            if (total < 0) { last_ = -1; return false; }
            const bool up = last_ >= 0 && total > last_;
            last_ = total;
            return up;
        }
        void clear() { last_ = -1; }
    private:
        int64_t last_ = -1;
    };

    // A "now" flag: true after it has been set without a break for kHeldRunMs.
    class Run {
    public:
        bool long_enough(bool now, int64_t now_ms)
        {
            if (!now) { since_ = -1; return false; }
            if (since_ < 0) since_ = now_ms;
            return now_ms - since_ >= kHeldRunMs;
        }
        void clear() { since_ = -1; }
    private:
        int64_t since_ = -1;
    };

    // (kLate is only for the outline: late messages are a consequence, not a state of their own)
    enum { kRender, kPeak, kSlowBlock, kGaps, kLost, kCompanion, kBuffer, kMix, kSend, kLate, kCauseCount };

    bool on(int cause, int64_t now_ms) const { return now_ms - seen_[cause] < kHoldMs; }

    static void mark(SynthStatusShown& s, SynthStatusBox b, SynthStatusOutline o)
    {
        SynthStatusOutline& cur = s.outline[static_cast<int>(b)];
        if (static_cast<int>(o) > static_cast<int>(cur)) cur = o;   // red wins over amber (as Java's outline(): danger first)
    }

    SynthStatusShown decide(bool companion, int64_t now_ms) const
    {
        SynthStatusShown s;
        const SynthStatusOutline warn = SynthStatusOutline::Warn, danger = SynthStatusOutline::Danger;
        if (on(kRender, now_ms) || on(kPeak, now_ms) || on(kSlowBlock, now_ms)) {
            s.state = SynthStatusState::TooSlow;
            s.text = "Synth too slow (render over 100 %)";
            if (on(kRender, now_ms)) mark(s, SynthStatusBox::RenderNow, danger);
            // the box with the block over 100 % (only while it reads 100 % or more: F7)
            if (on(kPeak, now_ms) || (!companion && on(kSlowBlock, now_ms) && render_max_over_)) mark(s, SynthStatusBox::RenderMax, danger);
            if (on(kSlowBlock, now_ms)) mark(s, SynthStatusBox::SlowBlocks, danger);
            if (on(kGaps, now_ms)) mark(s, SynthStatusBox::SoundGaps, danger);       // the gaps it makes (F2)
            if (on(kLate, now_ms)) mark(s, SynthStatusBox::LateMessages, warn);      // only while that count goes up (F2)
            return s;
        }
        if (on(kGaps, now_ms) || on(kLost, now_ms)) {
            s.state = SynthStatusState::Gaps;
            s.text = on(kGaps, now_ms) ? "Sound gaps (sound ran dry)" : "Sound gaps (sound output stopped)";
            if (on(kGaps, now_ms)) mark(s, SynthStatusBox::SoundGaps, danger);
            if (on(kLost, now_ms)) mark(s, SynthStatusBox::SoundOutput, danger);
            return s;
        }
        if (companion ? on(kCompanion, now_ms) : (on(kBuffer, now_ms) || on(kMix, now_ms))) {
            s.state = SynthStatusState::Busy;
            if (companion) { s.text = "Synth busy (MIDIBottleneck Synth asked to wait)"; mark(s, SynthStatusBox::QueueFill, warn); }
            else if (on(kBuffer, now_ms)) {
                s.text = "Synth busy (event buffer full)";
                mark(s, SynthStatusBox::EventBufferFill, warn);
                if (on(kMix, now_ms)) mark(s, SynthStatusBox::RenderNow, warn);
            } else { s.text = "Synth busy (mixing near its limit)"; mark(s, SynthStatusBox::RenderNow, warn); }
            return s;
        }
        if (companion && on(kSend, now_ms)) {
            s.state = SynthStatusState::SendLimit;
            s.text = synth_status_name(SynthStatusState::SendLimit);
            mark(s, SynthStatusBox::QueueFill, warn);
            return s;
        }
        s.state = SynthStatusState::Normal;
        s.text = synth_status_name(SynthStatusState::Normal);
        return s;
    }

    int64_t seen_[kCauseCount];
    Count slow_count_, gap_count_, late_count_;
    Rise busy_rise_, mix_rise_, send_rise_;
    Run busy_run_, send_run_;
    bool companion_ = false;
    bool render_max_over_ = false;
    int64_t last_ms_ = kNever;
    bool has_shown_ = false;
    SynthStatusShown shown_;
    uint64_t changes_ = 0;
};

} // namespace app
} // namespace midibn
