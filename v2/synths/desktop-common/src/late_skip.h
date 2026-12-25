// the late-note rule of the Android BASSMIDI companion for the desktop synth apps (the
// Windows synth app and the Linux synth app). Header only, no OS calls, no allocation; audio thread only.
//
// project decision Decisions: "A, by default, but also C (under advanced)" (automatic allowance max(2 blocks, 20 ms), an
// Advanced box "Late note allowance", 0 = Automatic); "(b) ... overdue rule also in 'Drop newest events' and 'Drop oldest
// events', but event-based there: no note-off/release protection and no conversion of an events choice into a notes one".
//
// At the start of an audio block after a block that was behind ("Keep each audio block on time" on, a Drop choice), every message at the
// front of the synth's timed queue that is due more than the allowance before the block's start is skipped instead of played late:
//   notes choices (Drop newest notes, Drop oldest notes; the Linux app, whose box keeps releases): a release (note-off, sustain or
//     sostenuto up, all notes / sound off, reset all controllers, reset) and System Exclusive are played in their place and the skip goes
//     on behind them (on every port);
//   events choices (Drop newest events, Drop oldest events): event-based, every late message goes and is only counted. (user,
//     11:21 PM 12-10: "on event-based drop policies, bookkeeping should be skipped too"): no last controller, program, pressure or bend
//     is kept or sent again and parameter messages are not played in place; those stay at the last value given before the skip.
// In the notes choices the channel state a skipped message set (controllers, program and bank, pitch bend, channel pressure) is not
// lost: only the last value of each is kept and sent before the first message that is played after the skip (in order with what was
// played in place, so a pedal pressed and let go is let go). Registered / non-registered parameter messages (data entry and its
// selectors) are played in place, because their meaning depends on the order.
// What a skip plays in place is limited to kMaxKept messages per block; past that the skip stops for this block (the next one goes on).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsynth {

// The allowance: 0 (Automatic) = two audio blocks, at least 20 ms; a set value in ms, never below one block.
inline int64_t late_allowance_ns(int settingMs, uint32_t frames, uint32_t rate)
{
    const int64_t block = rate ? static_cast<int64_t>(frames) * 1000000000LL / rate : 0;
    if (settingMs <= 0) return 2 * block > 20000000LL ? 2 * block : 20000000LL;
    const int64_t set = static_cast<int64_t>(settingMs) * 1000000LL;
    return set > block ? set : block;
}

inline bool late_is_release(const uint8_t* d, size_t n)
{
    if (n == 0) return false;
    const uint8_t st = d[0] & 0xF0;
    if (st == 0x80) return true;
    if (st == 0x90) return n >= 3 && d[2] == 0;
    if (st == 0xB0 && n >= 3) {
        if (d[1] == 64 || d[1] == 66) return d[2] < 64;
        return d[1] == 120 || d[1] == 121 || d[1] == 123;
    }
    return d[0] == 0xFF;
}

class LateSkipper {
public:
    static constexpr uint32_t kMaxKept = 256;
    struct Result {
        uint32_t skipped = 0;    // thrown away (a controller whose last value is sent again counts here too, as on the companion)
        uint32_t kept = 0;       // played in place (releases and System Exclusive in notes choices, parameter messages)
        uint32_t restored = 0;   // channel state messages sent again after the skip
        bool stopped = false;    // the kMaxKept limit ended the skip for this block
    };

    // take(std::vector-free): bool take(const uint8_t*& bytes, size_t& len) removes the front message of the queue if it is due before
    // the cut-off and gives its bytes (valid until the next take); false: nothing (more) is that late. send(bytes, len) hands a message
    // to the synthesizer. notes: a notes choice.
    template <class Take, class Send>
    Result run(bool notes, Take&& take, Send&& send)
    {
        Result r;
        clear_state();
        const uint8_t* b = nullptr;
        size_t n = 0;
        while (r.kept < kMaxKept && take(b, n)) {
            if (n == 0) continue;
            const uint8_t st = b[0];
            const uint8_t kind = st & 0xF0;
            const uint8_t ch = st & 0x0F;
            if (!notes) { ++r.skipped; continue; }   // events choices: only counted, no bookkeeping (project decision of 12-10)
            if ((st == 0xF0 || st == 0xFF)) {          // System Exclusive or reset: in place, after the state before it
                r.restored += flush(send);
                send(b, n); ++r.kept;
                bank_unknown();   // it may have reset the banks
                if (st == 0xFF) clear_state();
                continue;
            }
            if (kind == 0xB0 && n >= 3) {
                const uint8_t cc = b[1] & 0x7F;
                if (is_param_cc(cc)) { send(b, n); ++r.kept; continue; }   // order matters: in place, in both choices
                if (late_is_release(b, n)) {
                    // reset all controllers leaves volume, pan, effect sends and the program as they are, so what a skipped
                    // message set is sent before it, in the song's order (it was forgotten: the channel kept its old volume)
                    if (cc == 121) r.restored += flush(send);
                    else if (cc == 64 || cc == 66) ccDirty_[ch][cc] = false;   // the pedal goes up now: an older "down" must not follow
                    send(b, n); ++r.kept;
                    continue;
                }
                ccVal_[ch][cc] = b[2] & 0x7F; ccDirty_[ch][cc] = true; any_ = true; ++r.skipped;
                if (cc >= 124 && cc <= 127) ccDirty_[ch][cc ^ 1] = false;   // omni off / on, mono / poly: the later one counts
                if (cc == 0 || cc == 32) { bank_[ch][cc == 0 ? 0 : 1] = ccVal_[ch][cc]; bankUnknown_[ch][cc == 0 ? 0 : 1] = false; }   // the bank a later program change uses
                continue;
            }
            if (kind == 0xC0 && n >= 2) {
                prog_[ch] = b[1] & 0x7F; progDirty_[ch] = true;
                bankAtProg_[ch][0] = bank_[ch][0]; bankAtProg_[ch][1] = bank_[ch][1];
                bankAtProgUnknown_[ch][0] = bankUnknown_[ch][0]; bankAtProgUnknown_[ch][1] = bankUnknown_[ch][1];
                any_ = true; ++r.skipped;
                continue;
            }
            if (kind == 0xD0 && n >= 2) { press_[ch] = b[1] & 0x7F; pressDirty_[ch] = true; any_ = true; ++r.skipped; continue; }
            if (kind == 0xE0 && n >= 3) { bend_[ch][0] = b[1] & 0x7F; bend_[ch][1] = b[2] & 0x7F; bendDirty_[ch] = true; any_ = true; ++r.skipped; continue; }
            if (late_is_release(b, n)) { send(b, n); ++r.kept; continue; }   // note-off
            ++r.skipped;                                                             // note-on, key pressure, anything else
        }
        if (r.kept >= kMaxKept) r.stopped = true;
        r.restored += flush(send);
        return r;
    }

    // The bank a program change used is the bank in force at that moment; tell the skipper the bank of each channel as messages are
    // played (call with every message handed over), so a skipped program change is sent again with its own bank. a System
    // Exclusive or reset may have put the banks back, so after one the program is sent alone (the synth's own bank is in force) until
    // the song sets a bank again; before, the bank from before the reset came back with it and the wrong instrument played.
    void note_played(const uint8_t* b, size_t n)
    {
        if (n >= 3 && (b[0] & 0xF0) == 0xB0 && (b[1] == 0 || b[1] == 32)) {
            bank_[b[0] & 0x0F][b[1] == 0 ? 0 : 1] = b[2] & 0x7F;
            bankUnknown_[b[0] & 0x0F][b[1] == 0 ? 0 : 1] = false;
        } else if (n >= 1 && (b[0] == 0xF0 || b[0] == 0xFF)) bank_unknown();
    }

private:
    static bool is_param_cc(uint8_t cc) { return cc == 6 || cc == 38 || (cc >= 96 && cc <= 101); }

    void bank_unknown() { std::memset(bankUnknown_, 1, sizeof bankUnknown_); }
    void clear_state()
    {
        std::memset(ccDirty_, 0, sizeof ccDirty_);
        std::memset(progDirty_, 0, sizeof progDirty_);
        std::memset(pressDirty_, 0, sizeof pressDirty_);
        std::memset(bendDirty_, 0, sizeof bendDirty_);
        any_ = false;
    }

    // Sends the last value of every state a skipped message set (per channel: the program with its
    // bank, the controllers, pressure, bend) and forgets it. Returns how many messages were sent.
    template <class Send>
    uint32_t flush(Send&& send)
    {
        if (!any_) return 0;
        uint32_t sent = 0;
        uint8_t m[3];
        for (uint8_t ch = 0; ch < 16; ++ch) {
            const uint8_t cs = static_cast<uint8_t>(0xB0 | ch);
            if (progDirty_[ch]) {
                for (int k = 0; k < 2; ++k) if (!bankAtProgUnknown_[ch][k]) { m[0] = cs; m[1] = k ? 32 : 0; m[2] = bankAtProg_[ch][k]; send(m, 3); ++sent; }
                m[0] = static_cast<uint8_t>(0xC0 | ch); m[1] = prog_[ch]; send(m, 2); ++sent;
            }
            for (int c = 0; c < 128; ++c) {
                if (!ccDirty_[ch][c]) continue;
                m[0] = cs; m[1] = static_cast<uint8_t>(c); m[2] = ccVal_[ch][c]; send(m, 3); ++sent;
            }
            if (pressDirty_[ch]) { m[0] = static_cast<uint8_t>(0xD0 | ch); m[1] = press_[ch]; send(m, 2); ++sent; }
            if (bendDirty_[ch]) { m[0] = static_cast<uint8_t>(0xE0 | ch); m[1] = bend_[ch][0]; m[2] = bend_[ch][1]; send(m, 3); ++sent; }
        }
        clear_state();
        return sent;
    }

    bool any_ = false;
    bool ccDirty_[16][128] = {};
    uint8_t ccVal_[16][128] = {};
    bool progDirty_[16] = {}, pressDirty_[16] = {}, bendDirty_[16] = {};
    uint8_t prog_[16] = {}, press_[16] = {}, bend_[16][2] = {};
    uint8_t bank_[16][2] = {}, bankAtProg_[16][2] = {};
    bool bankUnknown_[16][2] = {}, bankAtProgUnknown_[16][2] = {};   // the bank in force is the synth's own (after a reset)
};

} // namespace dsynth
