// The automatic voice limit's rule as it was until 24 Dec 2026, kept only for the tests: auto_voice_cap_tests.cpp plays the same made-up
// loads through it and through the present rule (midibn/auto_voice_cap.h) and shows where they differ. No program uses it.
#ifndef MIDIBN_TESTS_AUTO_VOICE_CAP_BEFORE_H
#define MIDIBN_TESTS_AUTO_VOICE_CAP_BEFORE_H

#include <cstdint>

namespace midibn {

class AutoVoiceCapBefore {
public:
    static const int kHighPermille = 900;     // above this in two blocks in a row: lower
    static const int kTargetPermille = 800;   // the load a lowering aims at
    static const int kLowPermille = 600;      // under this: calm time adds up
    static const int64_t kRaiseEveryNs = 100000000;   // 100 ms of calm sound per raise
    static const int kRaiseDivisor = 16;      // a raise adds 1/16 of the limit in force (at least 1)
    static const int kFloor = 4;              // never lower than this (or the user's limit when that is lower)

    AutoVoiceCapBefore() {}
    explicit AutoVoiceCapBefore(int user_limit) { reset(user_limit); }

    // The limit in force becomes the user's limit; the state is cleared.
    void reset(int user_limit)
    {
        user_ = user_limit < 1 ? 1 : user_limit;
        cap_ = user_;
        hot_ = false;
        calm_ns_ = 0;
    }

    int cap() const { return cap_; }
    int user_limit() const { return user_; }

    static int floor_for(int user_limit) { return user_limit < kFloor ? (user_limit < 1 ? 1 : user_limit) : kFloor; }

    // One block. Returns the limit to put in force.
    int step(int64_t busy_ns, int64_t block_ns, int voices_now, int user_limit)
    {
        if (user_limit < 1) user_limit = 1;
        if (user_limit != user_) reset(user_limit);
        if (block_ns <= 0) return cap_;
        if (busy_ns < 0) busy_ns = 0;
        // permille, without overflow (a busy time above 9,000 s simply counts as a very large overrun)
        const int64_t load = busy_ns > INT64_C(9000000000000) ? INT64_C(1000000) : busy_ns * 1000 / block_ns;
        if (load < kLowPermille) {
            hot_ = false;
            calm_ns_ += block_ns;
            while (calm_ns_ >= kRaiseEveryNs) {
                calm_ns_ -= kRaiseEveryNs;
                if (cap_ >= user_) { calm_ns_ = 0; break; }
                int up = cap_ / kRaiseDivisor;
                if (up < 1) up = 1;
                cap_ = (cap_ > user_ - up) ? user_ : cap_ + up;
            }
            return cap_;
        }
        calm_ns_ = 0;
        if (load <= kHighPermille) { hot_ = false; return cap_; }
        if (voices_now <= 0) { hot_ = false; return cap_; }   // the time went elsewhere (messages, the output): no voice to take
        const bool overrun = load > 1000;
        if (!overrun && !hot_) { hot_ = true; return cap_; }  // the first block above 90 %: wait for a second one
        hot_ = false;
        const int base = voices_now < cap_ ? voices_now : cap_;
        int64_t want = static_cast<int64_t>(base) * kTargetPermille / load;
        if (want > base - 1) want = base - 1;
        const int floor = floor_for(user_);
        if (want < floor) want = floor;
        if (want < cap_) cap_ = static_cast<int>(want);
        return cap_;
    }

private:
    int user_ = 1;
    int cap_ = 1;
    bool hot_ = false;      // the previous block was above HIGH (without an overrun)
    int64_t calm_ns_ = 0;   // calm sound since the last raise
};

}  // namespace midibn

#endif
