// the "Automatic" box beside Sound buffer (project decision part 2: "automatically determining a synth buffer setting with the
// assistance of audio underrun/overrun readings"). Off by default.
//
// The rule, shared by every synth: no clock, no threads, no system calls, integers only. The synth's helper thread gives it a reading
// about four times a second; the answer is the sound buffer to use from now on, or 0 for no change.
//   1. A sound gap (the device ran dry) starts a trial of 1.5 seconds. It counts only when making the sound took less time than the sound
//      lasts over that trial: a synth that is too slow for that long cannot be helped by a larger buffer (at most 0.3 seconds).
//      Everything within the trial is one gap, so one hiccup of the PC never counts twice.
//   2. Three gaps that count within 60 seconds raise the buffer by half, to a whole 10 ms, at most to 300 ms. It is never lowered.
//   3. Not counted: gaps in the first 2 seconds after the start, a jump or a stop, the first 5 seconds after the buffer changed (the pause
//      between two steps), gaps while no voice sounds. A new device, a changed buffer and a sleep of the PC also forget the earlier gaps.
//   4. The step starts from what the device really keeps ready when that is more than the setting (Windows XP's sound output keeps at
//      least 200 ms). A device that gives clearly less than the setting cannot give more: no step.
// The numbers are Claude's choice.
#ifndef MIDIBN_AUTO_SOUND_BUFFER_H
#define MIDIBN_AUTO_SOUND_BUFFER_H

#include <cstdint>

namespace midibn {

class AutoSoundBuffer {
public:
    static const int kLimitMs = 300;
    static const int kGaps = 3;
    static const int kTrialMs = 1500, kGapsWithinMs = 60000, kSettleMs = 2000, kPauseMs = 5000, kSleepMs = 5000;

    struct Reading {
        int64_t now_ms = 0;
        uint64_t gaps = 0;                   // the device's count since it was opened
        uint64_t busy_us = 0, audio_us = 0;  // totals: the time spent making the sound, and how long that sound lasts
        uint64_t jumps = 0;                  // a count that moves at every jump, stop and "Reset statistics"
        uint64_t devices = 0;                // a count that moves when the sound goes to another device or the device comes back
        int setting_ms = 0;                  // the Sound buffer setting
        int ahead_ms = 0;                    // what the device keeps ready; 0: not known
        bool sounding = false;               // a voice sounds
    };

    // The box was turned on, or the output opened.
    void reset() { *this = AutoSoundBuffer(); }

    static int next_step(int setting_ms, int ahead_ms)
    {
        if (ahead_ms > 0 && ahead_ms + 10 < setting_ms) return 0;
        const int from = ahead_ms > setting_ms + 10 ? ahead_ms : setting_ms;
        if (from >= kLimitMs) return 0;
        const int next = (from * 3 / 2 + 9) / 10 * 10;
        return next > kLimitMs ? kLimitMs : next;
    }

    // One reading. The same answer comes again until the setting has changed, so a step that could not be taken now is taken later.
    int step(const Reading& r)
    {
        const Reading before = last_;
        const bool first = !started_, was_sounding = before.sounding, changed = started_ && r.setting_ms != before.setting_ms;
        started_ = true;
        last_ = r;
        if (first || r.devices != before.devices || r.gaps < before.gaps || r.audio_us < before.audio_us || r.busy_us < before.busy_us
            || r.now_ms < before.now_ms || r.now_ms - before.now_ms > kSleepMs) {
            count_ = 0;
            return wait(r.now_ms + (changed ? kPauseMs : kSettleMs));   // a new buffer opens the device again: its counts start at 0
        }
        if (changed) { count_ = 0; return wait(r.now_ms + kPauseMs); }
        if (r.jumps != before.jumps) return wait(r.now_ms + kSettleMs);
        if (r.now_ms < quiet_until_) return 0;
        if (!trial_) {
            if (r.gaps == before.gaps || !(r.sounding || was_sounding)) return due(r);
            trial_ = true;
            from_ = before;
            return 0;
        }
        if (r.now_ms - from_.now_ms < kTrialMs) return 0;
        trial_ = false;
        const uint64_t busy = r.busy_us - from_.busy_us, audio = r.audio_us - from_.audio_us;
        if (audio == 0 || busy >= audio) count_ = 0;   // too slow by itself: what came before was the way into it
        else {
            if (count_ == kGaps) drop_oldest();
            at_[count_++] = r.now_ms;
        }
        return due(r);
    }

private:
    int wait(int64_t until)
    {
        trial_ = false;
        if (until > quiet_until_) quiet_until_ = until;
        return 0;
    }
    void drop_oldest() { for (int i = 1; i < count_; ++i) at_[i - 1] = at_[i]; --count_; }
    int due(const Reading& r)
    {
        while (count_ > 0 && r.now_ms - at_[0] > kGapsWithinMs) drop_oldest();
        return count_ < kGaps ? 0 : next_step(r.setting_ms, r.ahead_ms);
    }

    Reading last_, from_;               // the reading before, and the one before the trial's gap
    bool started_ = false, trial_ = false;
    int64_t quiet_until_ = 0;
    int64_t at_[kGaps] = {};
    int count_ = 0;
};

}  // namespace midibn

#endif
