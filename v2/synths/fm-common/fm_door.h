// (prototype on its branch; the user has not decided yet). project decision of 12-10; 11-26: "There should be no
// artificial message limit". In the Drop choices the FM list has no size limit and the sound thread skips what waited too long
// (FmCore::skip_late_here, dsynth::LateSkipper). A sender faster than that skip made the list grow without end. Here the SENDER applies
// the same late rule to the oldest listed messages once they are ALREADY too late by the sound thread's own cut-off (never to a message
// that could still be played in time), and keeps of them only what the rule keeps. In the events choices (project decision of 12-10:
// "on event-based drop policies, bookkeeping should be skipped too") the rule keeps nothing, so the door only counts those messages and
// never calls feed. In the notes choices:
//   - what the rule plays in place, in order: parameter messages (data entry and its selectors) and
//     releases and System Exclusive too. A release that repeats one already kept, with nothing given in between, is left out (a second
//     note-off of a key no late note-on can have started; the same for pedal up, all notes / sound off, reset all controllers);
//   - the last value of every controller, program (with the bank in force at the program change, when the bank was set here), channel
//     pressure and pitch bend a late message set, written after them, as LateSkipper sends them again.
// The result stays in the list as late messages; the sound thread's own skipper then gives it exactly as it gives any late stretch.
// No OS calls. One sender at a time (FmCore::door_locked).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "../desktop-common/src/late_skip.h"

namespace midibn {
namespace synths {

class FmDoorDigest {
public:
    // One late message. What stays is appended to out as list entries; returns how many messages were appended.
    uint32_t feed(const uint8_t* b, size_t n, std::vector<uint8_t>& out)
    {
        if (n == 0) return 0;
        const uint8_t st = b[0], kind = st & 0xF0, ch = st & 0x0F;
        if (st == 0xF0 || st == 0xFF) {   // in place, after the state before it (LateSkipper)
            const uint32_t k = flush(out);
            put(out, b, n);
            return k + 1;
        }
        if (kind == 0xB0 && n >= 3) {
            const uint8_t cc = b[1] & 0x7F;
            if (cc == 6 || cc == 38 || (cc >= 96 && cc <= 101)) { put(out, b, n); return 1; }   // order matters: in place
            if (dsynth::late_is_release(b, n)) {
                bool* seen;
                if (cc == 121) { clear_channel(ch); seen = &seen121_[ch]; }
                else if (cc == 64 || cc == 66) { ccDirty_[ch][cc] = false; seen = &seenUp_[ch][cc == 66 ? 1 : 0]; }
                else seen = &seenOff_[ch][cc == 120 ? 0 : 1];
                if (*seen) return 0;
                *seen = true;
                put(out, b, n);
                return 1;
            }
            ccVal_[ch][cc] = b[2] & 0x7F; ccDirty_[ch][cc] = true;
            if (cc >= 124 && cc <= 127) ccDirty_[ch][cc ^ 1] = false;   // as LateSkipper: the later one counts
            if (cc == 0 || cc == 32) { bank_[ch][cc == 0 ? 0 : 1] = ccVal_[ch][cc]; bankKnown_[ch][cc == 0 ? 0 : 1] = true; }
            return 0;
        }
        if (kind == 0xC0 && n >= 2) {
            prog_[ch] = b[1] & 0x7F; progDirty_[ch] = true;
            for (int k = 0; k < 2; ++k) { bankAtProg_[ch][k] = bank_[ch][k]; bankAtProgKnown_[ch][k] = bankKnown_[ch][k]; }
            return 0;
        }
        if (kind == 0xD0 && n >= 2) { press_[ch] = b[1] & 0x7F; pressDirty_[ch] = true; return 0; }
        if (kind == 0xE0 && n >= 3) { bend_[ch][0] = b[1] & 0x7F; bend_[ch][1] = b[2] & 0x7F; bendDirty_[ch] = true; return 0; }
        if (dsynth::late_is_release(b, n)) {   // note-off
            if (n >= 2 && (kind == 0x80 || kind == 0x90)) {
                bool& seen = offSeen_[ch][b[1] & 0x7F];
                if (seen) return 0;
                seen = true;
            }
            put(out, b, n);
            return 1;
        }
        return 0;   // note-on, key pressure, anything else
    }

    // The kept state as messages (LateSkipper::flush's order; the bank before a program only when it was set here: otherwise the
    // sound thread's skipper still knows the bank in force). The state is kept.
    uint32_t tail(std::vector<uint8_t>& out) const
    {
        uint32_t sent = 0;
        uint8_t m[3];
        for (uint8_t ch = 0; ch < 16; ++ch) {
            const uint8_t cs = static_cast<uint8_t>(0xB0 | ch);
            if (progDirty_[ch]) {
                for (int k = 0; k < 2; ++k) if (bankAtProgKnown_[ch][k]) { m[0] = cs; m[1] = k ? 32 : 0; m[2] = bankAtProg_[ch][k]; put(out, m, 3); ++sent; }
                m[0] = static_cast<uint8_t>(0xC0 | ch); m[1] = prog_[ch]; put(out, m, 2); ++sent;
            }
            for (int c = 0; c < 128; ++c) {
                if (!ccDirty_[ch][c]) continue;
                m[0] = cs; m[1] = static_cast<uint8_t>(c); m[2] = ccVal_[ch][c]; put(out, m, 3); ++sent;
            }
            if (pressDirty_[ch]) { m[0] = static_cast<uint8_t>(0xD0 | ch); m[1] = press_[ch]; put(out, m, 2); ++sent; }
            if (bendDirty_[ch]) { m[0] = static_cast<uint8_t>(0xE0 | ch); m[1] = bend_[ch][0]; m[2] = bend_[ch][1]; put(out, m, 3); ++sent; }
        }
        return sent;
    }

    // The kept state written out and forgotten (before a message that is played in place, or "all notes off"); the repeated-release
    // marks start afresh, because messages are given at this point.
    uint32_t flush(std::vector<uint8_t>& out)
    {
        const uint32_t sent = tail(out);
        for (int ch = 0; ch < 16; ++ch) {
            for (int c = 0; c < 128; ++c) { ccDirty_[ch][c] = false; offSeen_[ch][c] = false; }
            progDirty_[ch] = pressDirty_[ch] = bendDirty_[ch] = seen121_[ch] = false;
            bankKnown_[ch][0] = bankKnown_[ch][1] = false;   // written out; the message that follows may reset the banks
            seenUp_[ch][0] = seenUp_[ch][1] = seenOff_[ch][0] = seenOff_[ch][1] = false;
        }
        return sent;
    }

private:
    static void put(std::vector<uint8_t>& o, const uint8_t* b, size_t n)
    {
        o.push_back(static_cast<uint8_t>(n & 0xFF));
        o.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
        o.insert(o.end(), b, b + n);
    }
    void clear_channel(uint8_t ch)
    {
        // what the engine puts back (part_cc.c, reset_ctrl), and the pedals; volume, pan, effect sends and the rest stay as the
        // song set them, so they are still sent (all were forgotten: the channel kept its old volume)
        static const uint8_t back[] = { 1, 2, 4, 11, 64, 65, 66, 67, 68, 69 };
        for (uint8_t c : back) ccDirty_[ch][c] = false;
        pressDirty_[ch] = bendDirty_[ch] = false;
    }

    bool ccDirty_[16][128] = {};
    uint8_t ccVal_[16][128] = {};
    bool progDirty_[16] = {}, pressDirty_[16] = {}, bendDirty_[16] = {};
    uint8_t prog_[16] = {}, press_[16] = {}, bend_[16][2] = {};
    uint8_t bank_[16][2] = {}, bankAtProg_[16][2] = {};
    bool bankKnown_[16][2] = {}, bankAtProgKnown_[16][2] = {};
    bool offSeen_[16][128] = {}, seenUp_[16][2] = {}, seenOff_[16][2] = {}, seen121_[16] = {};
};

} // namespace synths
} // namespace midibn
