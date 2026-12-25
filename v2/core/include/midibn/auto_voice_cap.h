// "Automatic voice limit" (project decision of 12-10; design: internal design notes section 3).
// The rule was rewritten in an earlier change (project decision of 12-24).
//
// The control rule, shared by every synth: a pure, deterministic step function with no clock, no threads, no OS calls and integer
// arithmetic only (so it also builds for the 9x player and a processor without floating point; it divides only about ten times a second).
// One instance per synth, used by the sound thread only. The Java companion has a line-for-line twin
// (android/companion-bass/.../AutoVoiceCap.java); both are tested against the same table, v2/tests/auto_voice_cap_table.txt, so the two
// cannot drift apart. tests/auto_voice_cap_tests.cpp also plays made-up loads through this rule and the one before it.
//
// Per block (or per sound call) the synth gives: the wall time it spent making the sound (busy), the length of that sound (block),
// the voices sounding now and the user's own voice limit. The rule returns the limit to put in force, always within floor..user limit.
//   1. Behind: every block that takes longer than it lasts adds the difference, every faster block takes its difference off again, never
//      below 0. This is what the sound buffer has lost. One block adds at most 12 ms: a single slow block, however long, is
//      never enough. An interruption by the system can span more blocks and also make messages late: see 9.
//   2. Lower: 24 ms behind (so at least two slow blocks; before the 40 ms most outputs keep ready are used up). The new limit is the voices that sounded while it fell behind * 80 % / load,
//      both averaged over that stretch, the slowest block left out of the load (it may be an interruption). Then "behind" starts at 0.
//      Bounds of one step: at least to 80 %, at most to an eighth of those voices, never below the floor. Voices over the limit may take a
//      moment to end (FM): they still count, so the same overload does not lower the limit twice.
//   3. Known to fit: from every 100 ms of sound that kept well in time, the voices that would have filled 80 % of the time. It fades within
//      a few seconds. A lowering does not go below it: ten voices that took 7 % a moment ago are not the reason for a stop of the PC.
//      It is used once: if the synth falls behind again, the limit is lowered.
//   4. Raise, judged on every 100 ms of sound with a load under 70 %, by up to a quarter of the limit (at least 1):
//      while the limit is reached (7/8 of it sounds): at once, but only so far that the load stays about 75 %;
//      while it is not reached: after a wait of 0.5 s of such sound (sound with a higher load takes its length off again). When a raised limit has to be lowered again within 10 s of the
//      last lowering, the wait doubles, up to 4 s; after 10 s without a lowering it is 0.5 s again: a song with short heavy parts does not swing up and down.
//      A single slow block at most delays this by its own 100 ms.
//   5. Floor: 4 voices (melody, bass and a chord still sound), or the user's limit when lower.
//   6. The user's limit changes: the limit in force becomes the new limit and the state is cleared.
//   7. reset(): Stop, a jump, a new song, the output opening: every song starts again from the user's limit.
//   8. A block with no voices sounding never adds to "behind"; one with no length changes nothing.
//   9. (project decision of 12-24): a synth that keeps every block on time hands MIDI messages over only in the time its voices
//      leave, and holds the rest back: its blocks never take too long, but the notes come late or are dropped. Such a synth also gives
//      (Held) what was held back, and while messages wait "behind" also grows by it: by the time they would have taken, or by what the
//      oldest of them grew later, whichever is more, and by at least a quarter of the block while they do not get less late.
//      One interruption makes a block slow and messages late: both together put the synth 24 ms behind at the second block (seen
//      on an LG G6, 25 Dec 2026). So when as many voices as sounded in the stretch are known to fit (3), the first time behind lowers nothing: it
//      only uses that knowledge up. An interruption is over by then; an overload puts the synth 24 ms behind again, and that lowers.
//      The new limit then leaves the messages the time they need: voices * (80 % of the time - messages) / the voices' own time. The voices
//      keep at least 40 % of the time: when the messages alone would fill it, a lower limit wins little, so it goes no further.
//      After such a lowering a limit that is not reached doubles per 100 ms instead (from 700 to 65,535 voices within 1.2 s).
//      With nothing held back every number is as without it.
// The numbers are Claude's choice, tried on made-up loads, with BASSMIDI on an LG G6 and on a busy PC (24 Dec 2026): with 60 ms the PC's 40 ms
// were used up first (10 gaps; on the phone 75 ms of sound missing); on the phone ordinary interruptions put the synth at most 9 ms behind.
#ifndef MIDIBN_AUTO_VOICE_CAP_H
#define MIDIBN_AUTO_VOICE_CAP_H

#include <cstdint>

namespace midibn {

class AutoVoiceCap {
public:
    static const int64_t kBlockAtMostNs = 12000000;   // one block puts the synth at most this far behind
    static const int64_t kBehindNs = 24000000;        // this far behind: lower
    static const int64_t kStretchNs = 500000000;      // a longer stretch forgets its older half
    static const int64_t kWindowNs = 100000000;       // the load for "known to fit" and the raise is judged on this much sound
    static const int64_t kWaitNs = 500000000, kWaitMostNs = 4000000000LL, kSoonNs = 10000000000LL;
    static const int64_t kLongestNs = 10000000000LL;  // a longer block or busy time counts as this
    static const int kTargetPermille = 800;           // the load a lowering aims at
    static const int kRaisePermille = 700;            // under this: raise
    static const int kRaiseToPermille = 750;          // a raise while the limit is reached aims at this load
    static const int kVoicesLeastPermille = 400;      // held-back messages never press the voices under this share of the time
    static const int kFloor = 4;                      // never lower than this (or the user's limit when that is lower)

    // What a synth that holds messages back says about a block (all 0: it held none back).
    struct Held {
        int64_t voice_ns = 0;   // the voices' part of the busy time
        int64_t owed_ns = 0;    // the time the messages newly held back or dropped would have taken; below 0 when some were caught up
        int64_t late_ns = 0;    // how late the oldest message still waiting after the block is; 0 = none waits
    };

    AutoVoiceCap() {}
    explicit AutoVoiceCap(int user_limit) { reset(user_limit); }

    // The limit in force becomes the user's limit; the state is cleared.
    void reset(int user_limit)
    {
        user_ = user_limit < 1 ? 1 : user_limit;
        cap_ = user_;
        clear_stretch();
        clear_window();
        fits_ = 0;
        late_ns_ = 0;
        raise_ns_ = calm_ns_ = 0;
        wait_ns_ = kWaitNs;
        since_lower_ns_ = kSoonNs;
        raised_ = false;
        for_held_ = false;
        late_ns_ = 0;
    }

    int cap() const { return cap_; }
    int user_limit() const { return user_; }

    static int floor_for(int user_limit) { return user_limit < kFloor ? (user_limit < 1 ? 1 : user_limit) : kFloor; }

    // One block. Returns the limit to put in force.
    int step(int64_t busy_ns, int64_t block_ns, int voices_now, int user_limit) { return step(busy_ns, block_ns, voices_now, user_limit, Held()); }
    int step(int64_t busy_ns, int64_t block_ns, int voices_now, int user_limit, const Held& h)
    {
        if (user_limit < 1) user_limit = 1;
        if (user_limit != user_) reset(user_limit);
        if (block_ns <= 0) return cap_;
        if (block_ns > kLongestNs) block_ns = kLongestNs;
        if (busy_ns < 0) busy_ns = 0;
        if (busy_ns > kLongestNs) busy_ns = kLongestNs;
        if (voices_now < 0) voices_now = 0;
        int64_t over = busy_ns - block_ns;
        const int64_t most = voices_now > 0 ? kBlockAtMostNs : 0;   // no voice sounds: the time went elsewhere
        int64_t need = 0;                                            // held back: what the messages needed of this block
        const bool held = h.late_ns > 0 && voices_now > 0;
        if (held) {
            const int64_t later = h.late_ns - late_ns_, owed = h.owed_ns > kLongestNs ? kLongestNs : h.owed_ns;
            over += owed > later ? owed : later;
            if (later >= 0 && over < block_ns / 4) over = block_ns / 4;
            need = busy_ns - h.voice_ns + (owed > 0 ? owed : 0);
            if (need < 0) need = 0;
        }
        late_ns_ = held ? h.late_ns : 0;
        if (over > most) over = most;

        if (behind_ns_ > 0 || over > 0) {
            behind_ns_ += over;
            if (behind_ns_ <= 0) clear_stretch();
            else {
                ++blocks_;
                stretch_busy_ns_ += busy_ns;
                stretch_len_ns_ += block_ns;
                stretch_voice_ns_ += voices_now * block_ns;
                if (held) { held_len_ns_ += block_ns; held_need_ns_ += need; held_voice_ns_ += h.voice_ns; held_sum_ns_ += voices_now * block_ns; }
                if (busy_ns - block_ns > slow_busy_ns_ - slow_len_ns_) { slow_busy_ns_ = busy_ns; slow_len_ns_ = block_ns; }
                if (behind_ns_ >= kBehindNs && blocks_ >= 2) {
                    if (held_len_ns_ > 0 && fits_ * stretch_len_ns_ >= stretch_voice_ns_) put(cap_);   // so many voices fitted a moment ago: starts again, once
                    else if (held_len_ns_ * 2 > stretch_len_ns_) lower_held();
                    else lower();
                    return cap_;
                }
                if (stretch_len_ns_ > kStretchNs) { stretch_busy_ns_ /= 2; stretch_len_ns_ /= 2; stretch_voice_ns_ /= 2; slow_busy_ns_ /= 2; slow_len_ns_ /= 2;
                    held_len_ns_ /= 2; held_need_ns_ /= 2; held_voice_ns_ /= 2; held_sum_ns_ /= 2; }
            }
        }
        win_busy_ns_ += block_ns + over;
        win_len_ns_ += block_ns;
        win_voice_ns_ += voices_now * block_ns;
        if (win_len_ns_ >= kWindowNs) end_window();
        return cap_;
    }

private:
    void clear_stretch() { behind_ns_ = stretch_busy_ns_ = stretch_len_ns_ = stretch_voice_ns_ = slow_busy_ns_ = slow_len_ns_ = 0; held_len_ns_ = held_need_ns_ = held_voice_ns_ = held_sum_ns_ = 0; blocks_ = 0; }
    void clear_window() { win_busy_ns_ = win_len_ns_ = win_voice_ns_ = 0; }

    void lower()
    {
        const int64_t voices = (stretch_voice_ns_ + stretch_len_ns_ / 2) / stretch_len_ns_;
        const int64_t busy = stretch_busy_ns_ - slow_busy_ns_, len = stretch_len_ns_ - slow_len_ns_;
        int64_t load = len > 0 ? busy * 1000 / len : 0;
        if (load < 1000) load = 1000;
        int64_t want = voices * kTargetPermille / load;
        if (want < voices / 8) want = voices / 8;
        if (want < fits_) want = fits_;
        put(want);
    }

    // Mostly by messages held back: the voices keep what the messages leave of 80 % of the time, at least 40 % of it.
    void lower_held()
    {
        const int64_t voices = (held_sum_ns_ + held_len_ns_ / 2) / held_len_ns_, len = held_len_ns_ / 1000 + 1;
        int64_t room = len * kTargetPermille - held_need_ns_;
        if (room < len * kVoicesLeastPermille) room = len * kVoicesLeastPermille;
        int64_t want = held_voice_ns_ > room ? voices * (room / 1000) / (held_voice_ns_ / 1000) : cap_;   // else fewer voices win nothing
        if (want < voices / 8) want = voices / 8;
        const int before = cap_;
        put(want);
        if (cap_ < before) for_held_ = true;
    }

    void put(int64_t want)
    {
        const int floor = floor_for(user_);
        if (want < floor) want = floor;
        fits_ = 0;
        clear_stretch();
        clear_window();
        raise_ns_ = calm_ns_ = 0;
        if (want >= cap_) return;
        cap_ = static_cast<int>(want);
        for_held_ = false;
        if (since_lower_ns_ >= kSoonNs) wait_ns_ = kWaitNs;
        else if (raised_ && wait_ns_ < kWaitMostNs) wait_ns_ *= 2;   // not raised in between: still the same overload
        since_lower_ns_ = 0;
        raised_ = false;
    }

    void end_window()
    {
        const int64_t load = win_busy_ns_ * 1000 / win_len_ns_, len = win_len_ns_;
        const int voices = static_cast<int>((win_voice_ns_ + len / 2) / len);
        clear_window();
        fits_ -= (fits_ + 15) / 16;
        if (load < kTargetPermille) {
            const int64_t fit = static_cast<int64_t>(voices) * kTargetPermille / (load < 50 ? 50 : load);
            if (fit > fits_) fits_ = fit;
        }
        if (since_lower_ns_ < kSoonNs) since_lower_ns_ += len;
        if (cap_ >= user_) return;
        if (load >= kRaisePermille) { calm_ns_ = calm_ns_ > len ? calm_ns_ - len : 0; return; }
        const bool reached = static_cast<int64_t>(voices) * 8 >= static_cast<int64_t>(cap_) * 7;
        calm_ns_ += len;
        if (!reached && calm_ns_ < wait_ns_) return;
        int64_t most = user_;
        if (reached && load > 0) {
            const int64_t room = static_cast<int64_t>(cap_) * kRaiseToPermille / load;
            if (room < most) most = room;
        }
        raise_ns_ += len;
        while (raise_ns_ >= kWindowNs) {
            raise_ns_ -= kWindowNs;
            if (cap_ >= most) { raise_ns_ = 0; break; }
            const int up = cap_ < 4 ? 1 : for_held_ && !reached ? cap_ : cap_ / 4;
            cap_ = cap_ > most - up ? static_cast<int>(most) : cap_ + up;
            raised_ = true;
        }
    }

    int user_ = 1;
    int cap_ = 1;
    // the stretch since the synth began to fall behind
    int64_t behind_ns_ = 0, stretch_busy_ns_ = 0, stretch_len_ns_ = 0, stretch_voice_ns_ = 0;
    int64_t slow_busy_ns_ = 0, slow_len_ns_ = 0;   // its slowest block
    int64_t late_ns_ = 0;                          // how late the oldest waiting message was after the last block
    int64_t held_len_ns_ = 0, held_need_ns_ = 0, held_voice_ns_ = 0, held_sum_ns_ = 0;   // the stretch's blocks with messages held back
    int blocks_ = 0;
    // the last 100 ms of sound
    int64_t win_busy_ns_ = 0, win_len_ns_ = 0, win_voice_ns_ = 0;
    int64_t fits_ = 0;                             // voices known to fit
    int64_t raise_ns_ = 0, calm_ns_ = 0, wait_ns_ = kWaitNs, since_lower_ns_ = kSoonNs;
    bool for_held_ = false;                        // the last lowering was for messages held back
    bool raised_ = false;                          // since the last lowering
};

}  // namespace midibn

#endif
