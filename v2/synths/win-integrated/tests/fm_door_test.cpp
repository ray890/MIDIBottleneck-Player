// the sender's late-message door (fm_door.h, FmCore::door_once), with no sound card (the self-test engine and its clock).
// project decision of 12-10 (B = the synth discards what it cannot handle without piling it up in memory).
//   (a) the door at its start size against the door off, the same flood below that size: the same lists, counters and sound;
//   (b) random late streams through the late rule alone (dsynth::LateSkipper) against the door's digest (FmDoorDigest) and then the
//       late rule (notes choices): the same channel state at the end, the same parameter messages in order, the same notes
//       left sounding or held by the pedal and the same System Exclusive messages in order; in the events choices the rule keeps and plays nothing;
//   (c) a small door (2 and 6 lists) under a flood: the list stays small, the count of waiting messages ends at 0 and the channel
//       state after everything is given equals the run without the door (and the state the whole stream sets) in the notes choices; the events choices keep no state;
//   (d) the engine's sound with repeated releases against single ones (what "a repeated release is left out" relies on);
//   (e) "Wait so nothing is missed" and joined live keys still listed: the door never acts.
#include "fm_win_output.h"
#include "fmsynth.h"
#include "midibn/sha256.h"
#include "fm_door.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace midibn {
namespace synths {

struct Model {
    int cc[16][128], prog[16], pb0[16], pb1[16], press[16], bend[16];
    bool on[16][128], held[16][128];
    std::vector<uint8_t> sysex;     // System Exclusive and reset messages given, with the count of notes on at that moment
    std::vector<uint32_t> params;   // parameter messages given, in order
    Model()
    {
        std::memset(cc, 0xFF, sizeof cc); std::memset(prog, 0xFF, sizeof prog); std::memset(pb0, 0xFF, sizeof pb0); std::memset(pb1, 0xFF, sizeof pb1);
        std::memset(press, 0xFF, sizeof press); std::memset(bend, 0xFF, sizeof bend); std::memset(on, 0, sizeof on); std::memset(held, 0, sizeof held);
    }
    int notes_on() const { int n = 0; for (int c = 0; c < 16; ++c) for (int k = 0; k < 128; ++k) n += (on[c][k] ? 1 : 0) + (held[c][k] ? 1 : 0); return n; }
    void apply(const uint8_t* b, size_t n)
    {
        if (n == 0) return;
        const uint8_t st = b[0], kind = st & 0xF0, ch = st & 0x0F;
        if (st == 0xF0 || st == 0xFF) {
            sysex.insert(sysex.end(), b, b + n);
            if (st == 0xFF) { std::memset(on, 0, sizeof on); std::memset(held, 0, sizeof held); }
            return;
        }
        if (kind == 0x80 || (kind == 0x90 && n >= 3 && b[2] == 0)) {
            const int k = b[1] & 0x7F;
            if (on[ch][k]) { on[ch][k] = false; if (cc[ch][64] == 1) held[ch][k] = true; }
            return;
        }
        if (kind == 0x90 && n >= 3) { on[ch][b[1] & 0x7F] = true; return; }
        if (kind == 0xB0 && n >= 3) {
            const int c = b[1] & 0x7F, v = b[2] & 0x7F;
            if (c == 6 || c == 38 || (c >= 96 && c <= 101)) { params.push_back(static_cast<uint32_t>(st) << 16 | static_cast<uint32_t>(c) << 8 | static_cast<uint32_t>(v)); return; }
            if (c == 121) {
                // what the engine puts back (part_cc.c, reset_ctrl) and the pedals; volume, pan and effect sends stay
                static const int back[] = { 1, 2, 4, 11, 64, 65, 66, 67, 68, 69 };
                for (int i : back) cc[ch][i] = -1;
                cc[ch][64] = cc[ch][66] = 0;   // a pedal that is reset is up
                press[ch] = bend[ch] = -1;
                std::memset(held[ch], 0, sizeof held[ch]);
                return;
            }
            if (c == 123) { for (int k = 0; k < 128; ++k) if (on[ch][k]) { on[ch][k] = false; if (cc[ch][64] == 1) held[ch][k] = true; } return; }
            if (c == 120) { std::memset(on[ch], 0, sizeof on[ch]); std::memset(held[ch], 0, sizeof held[ch]); return; }
            if (c == 64 || c == 66) {   // down or up (the value of an "up" is not heard)
                cc[ch][c] = v >= 64 ? 1 : 0;
                if (c == 64 && v < 64) std::memset(held[ch], 0, sizeof held[ch]);
                return;
            }
            cc[ch][c] = v;
            return;
        }
        if (kind == 0xC0 && n >= 2) { prog[ch] = b[1] & 0x7F; pb0[ch] = cc[ch][0]; pb1[ch] = cc[ch][32]; return; }
        if (kind == 0xD0 && n >= 2) { press[ch] = b[1] & 0x7F; return; }
        if (kind == 0xE0 && n >= 3) { bend[ch] = (b[1] & 0x7F) | (b[2] & 0x7F) << 7; return; }
    }
    // what differs from o ("" = nothing); notes: the notes and System Exclusive too
    std::string differs(const Model& o, bool notes) const
    {
        if (std::memcmp(cc, o.cc, sizeof cc) != 0) {
            for (int c = 0; c < 16; ++c) for (int i = 0; i < 128; ++i) if (cc[c][i] != o.cc[c][i]) return "controller " + std::to_string(i) + " of channel " + std::to_string(c + 1) + ": " + std::to_string(cc[c][i]) + " against " + std::to_string(o.cc[c][i]);
        }
        if (std::memcmp(prog, o.prog, sizeof prog) != 0) return "program";
        if (std::memcmp(pb0, o.pb0, sizeof pb0) != 0 || std::memcmp(pb1, o.pb1, sizeof pb1) != 0) return "a program's bank";
        if (std::memcmp(press, o.press, sizeof press) != 0) return "pressure";
        if (std::memcmp(bend, o.bend, sizeof bend) != 0) return "bend";
        if (params != o.params) return "parameter messages";
        if (!notes) return "";
        if (std::memcmp(on, o.on, sizeof on) != 0) return "notes left on";
        if (std::memcmp(held, o.held, sizeof held) != 0) return "notes held by the pedal";
        if (sysex != o.sysex) return "System Exclusive";
        return "";
    }
};

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return static_cast<uint32_t>(s >> 16); }
    uint32_t below(uint32_t n) { return next() % n; }
};

struct Msg { uint8_t b[8]; uint8_t n; };

static Msg random_msg(Rng& r, int channels, int keys)
{
    static const uint8_t ccs[20] = { 0, 32, 7, 10, 11, 1, 64, 64, 66, 6, 38, 98, 99, 100, 101, 120, 121, 123, 91, 64 };
    Msg m;
    std::memset(&m, 0, sizeof m);
    const uint8_t ch = static_cast<uint8_t>(r.below(static_cast<uint32_t>(channels)));
    const uint32_t p = r.below(1000);
    if (p < 250) { m.b[0] = 0x90 | ch; m.b[1] = static_cast<uint8_t>(40 + r.below(static_cast<uint32_t>(keys))); m.b[2] = static_cast<uint8_t>(1 + r.below(127)); m.n = 3; }
    else if (p < 500) { const bool z = r.below(2) != 0; m.b[0] = (z ? 0x90 : 0x80) | ch; m.b[1] = static_cast<uint8_t>(40 + r.below(static_cast<uint32_t>(keys))); m.b[2] = z ? 0 : static_cast<uint8_t>(r.below(128)); m.n = 3; }
    else if (p < 800) { m.b[0] = 0xB0 | ch; m.b[1] = ccs[r.below(20)]; m.b[2] = static_cast<uint8_t>(r.below(128)); m.n = 3; }
    else if (p < 850) { m.b[0] = 0xC0 | ch; m.b[1] = static_cast<uint8_t>(r.below(128)); m.n = 2; }
    else if (p < 880) { m.b[0] = 0xD0 | ch; m.b[1] = static_cast<uint8_t>(r.below(128)); m.n = 2; }
    else if (p < 960) { m.b[0] = 0xE0 | ch; m.b[1] = static_cast<uint8_t>(r.below(128)); m.b[2] = static_cast<uint8_t>(r.below(128)); m.n = 3; }
    else if (p < 980) { m.b[0] = 0xA0 | ch; m.b[1] = static_cast<uint8_t>(40 + r.below(static_cast<uint32_t>(keys))); m.b[2] = static_cast<uint8_t>(r.below(128)); m.n = 3; }
    else if (p < 998) { m.b[0] = 0xF0; m.b[1] = 0x7F; m.b[2] = 0x7F; m.b[3] = 0x04; m.b[4] = 0x01; m.b[5] = 0; m.b[6] = static_cast<uint8_t>(r.below(128)); m.b[7] = 0xF7; m.n = 8; }
    else { m.b[0] = 0xFF; m.n = 1; }
    return m;
}

// The late rule over a list of late messages, into a model; the rule's runs end at random places (a sound callback's end).
static void run_rule(const std::vector<Msg>& in, bool notes, Rng& r, Model& m, dsynth::LateSkipper& ls)
{
    size_t i = 0;
    while (i < in.size()) {
        uint32_t left = 1 + r.below(600);
        ls.run(notes,
            [&](const uint8_t*& b, size_t& n) -> bool { if (i >= in.size() || left == 0) return false; --left; b = in[i].b; n = in[i].n; ++i; return true; },
            [&](const uint8_t* b, size_t n) { m.apply(b, n); ls.note_played(b, n); });
    }
}

// (b) one trial; "" = equal
static std::string digest_trial(uint64_t seed, bool notes, size_t count, uint64_t* kept_out)
{
    Rng r(seed);
    const int channels = 1 + static_cast<int>(r.below(4)), keys = 2 + static_cast<int>(r.below(10));
    Model a, b;
    for (int c = 0; c < channels; ++c) {   // the state before the late stretch: some notes on, some pedals down
        const bool pedal = r.below(3) == 0;
        a.cc[c][64] = b.cc[c][64] = pedal ? 1 : 0;
        for (int k = 0; k < keys; ++k) { const bool on = r.below(2) != 0; a.on[c][40 + k] = b.on[c][40 + k] = on; }
    }
    std::vector<Msg> in(count);
    for (size_t k = 0; k < count; ++k) in[k] = random_msg(r, channels, keys);
    dsynth::LateSkipper la, lb;
    Rng ra(seed + 77), rb(seed + 99);
    if (!notes) {   // an events choice keeps nothing (the door never feeds its digest in this case)
        size_t sent = 0, left_in = in.size();
        dsynth::LateSkipper::Result res;
        for (size_t i = 0; i < in.size(); ++i) {
            size_t at = i;
            res = la.run(false, [&](const uint8_t*& bb, size_t& nn) -> bool { if (at != i) return false; ++at; bb = in[i].b; nn = in[i].n; return true; }, [&](const uint8_t*, size_t) { ++sent; });
            if (res.kept != 0 || res.restored != 0 || res.skipped != 1) return "an events choice kept or played something";
            --left_in;
        }
        return sent == 0 && left_in == 0 ? "" : "an events choice sent a message";
    }
    run_rule(in, notes, ra, a, la);
    // the door: digests that end at random places (the sound thread took the digest, or a list ended in time)
    std::vector<uint8_t> out;
    FmDoorDigest d;
    uint32_t left = 1 + r.below(2000);
    for (size_t k = 0; k < count; ++k) {
        d.feed(in[k].b, in[k].n, out);
        if (--left == 0) { d.tail(out); d = FmDoorDigest(); left = 1 + r.below(2000); }
    }
    d.tail(out);
    std::vector<Msg> dig;
    for (size_t i = 0; i + 2 <= out.size();) {
        const size_t l = static_cast<size_t>(out[i]) | static_cast<size_t>(out[i + 1]) << 8;
        Msg m;
        std::memset(&m, 0, sizeof m);
        if (l == 0 || l > sizeof m.b || i + 2 + l > out.size()) return "the digest is not a list of messages";
        std::memcpy(m.b, &out[i + 2], l);
        m.n = static_cast<uint8_t>(l);
        dig.push_back(m);
        i += 2 + l;
    }
    if (kept_out) *kept_out += dig.size();
    run_rule(dig, notes, rb, b, lb);
    return a.differs(b, notes);
}

struct FmOfflineProbe {
    static bool start(FmWinOutput& o, int wf)
    {
        if (!o.test_open()) return false;
        o.wf_override_ = true;
        o.when_full_.store(wf);
        o.exact_timing_.store(0);
        o.delay_ms_.store(0);
        o.test_queued_ = 0;   // the self-test's virtual clock: nothing depends on the PC's speed
        return true;
    }
    static uint32_t word_a(uint64_t k)   // fm_group_test's stream
    {
        const uint32_t ch = static_cast<uint32_t>(k % 16u);
        switch (k % 11u) {
        case 3: return (0xB0u | ch) | (static_cast<uint32_t>(7u + k % 4u) << 8) | (static_cast<uint32_t>((k * 13u) % 128u) << 16);
        case 7: return (0xC0u | ch) | (static_cast<uint32_t>((k * 5u) % 128u) << 8);
        case 9: return (0xE0u | ch) | (static_cast<uint32_t>(k % 128u) << 8) | (static_cast<uint32_t>((k * 3u) % 128u) << 16);
        default: return (0x90u | ch) | (static_cast<uint32_t>(36u + ((k / 2u) * 7u) % 48u) << 8) | (((k & 1u) ? 0u : 100u) << 16);
        }
    }
    static uint32_t word_c(uint64_t k)   // (c): more kinds (pedal, bank, reset of the controllers, a few parameter messages)
    {
        uint64_t h = k * 0x9E3779B97F4A7C15ull; h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 32;
        const uint32_t ch = static_cast<uint32_t>(h % 16u), p = static_cast<uint32_t>((h >> 8) % 1024u), v = static_cast<uint32_t>((h >> 20) % 128u), w = static_cast<uint32_t>((h >> 28) % 128u);
        static const uint8_t ccs[8] = { 7, 10, 11, 1, 64, 0, 32, 91 };
        if (p < 4) return (0xB0u | ch) | (static_cast<uint32_t>(p == 0 ? 101 : p == 1 ? 100 : p == 2 ? 6 : 38) << 8) | (v << 16);
        if (p < 6) return (0xB0u | ch) | (121u << 8);
        if (p < 8) return (0xB0u | ch) | (123u << 8);
        if (p < 300) return (0xB0u | ch) | (static_cast<uint32_t>(ccs[w % 8u]) << 8) | (v << 16);
        if (p < 360) return (0xC0u | ch) | (v << 8);
        if (p < 400) return (0xD0u | ch) | (v << 8);
        if (p < 480) return (0xE0u | ch) | (v << 8) | (w << 16);
        return ((p & 1u) ? 0x80u : 0x90u) | ch | ((36u + w % 48u) << 8) | (v << 16);
    }
    static void send(FmWinOutput& o, uint32_t (*word)(uint64_t), uint64_t first, uint64_t count)
    {
        uint32_t buf[64];
        platform::OutputStatus st;
        o.begin_send_batch();
        for (uint64_t i = 0; i < count;) {
            const uint32_t n = static_cast<uint32_t>(count - i < 64 ? count - i : 64);
            for (uint32_t j = 0; j < n; ++j) buf[j] = word(first + i + j);
            uint32_t done = 0;
            o.try_send_short_group(buf, n, done, st);
            i += done ? done : 1;
        }
        o.end_send_batch();
    }
    static void hash_lists(FmWinOutput& o, Sha256& h)
    {
        std::lock_guard<std::mutex> g(o.lock_);
        for (size_t k = 0; k < o.full_.size(); ++k) h.update(o.full_[k].first.data(), o.full_[k].first.size());
        if (!o.pending_.empty()) h.update(o.pending_.data(), o.pending_.size());
    }

    // (a) a flood below the door's size (40 rounds of 200,000 messages, the engine given 2,000 per callback): lists, counters, sound
    static bool below_size(int wf, size_t door, std::string& lists, std::string& counts, std::string& pcm_hash, size_t& most_lists, bool& heard)
    {
        FmWinOutput o;
        if (!start(o, wf)) return false;
        o.set_door_lists(door);
        const uint32_t blk = fmsynth_block_frames(nullptr);
        std::vector<int16_t> pcm(2u * blk);
        Sha256 hl, hc, hp;
        o.render(pcm.data(), blk);
        o.test_past_after_ = 2000;
        uint64_t k = 0;
        most_lists = 0;
        heard = false;
        for (int round = 0; round < 40; ++round) {
            send(o, word_a, k, 200000);
            k += 200000;
            hash_lists(o, hl);
            { std::lock_guard<std::mutex> g(o.lock_); if (o.full_.size() > most_lists) most_lists = o.full_.size(); }
            o.render(pcm.data(), blk);
            hp.update(pcm.data(), 2u * blk * sizeof(int16_t));
            for (size_t i = 0; i < pcm.size() && !heard; ++i) heard = pcm[i] != 0;
            const uint64_t v[6] = { o.test_given_, o.late_skipped_.load(), o.door_dropped_.load(), o.messages_in(), o.messages_dropped(), static_cast<uint64_t>(o.waiting_now()) };
            hc.update(v, sizeof v);
        }
        lists = hl.hex_digest(); counts = hc.hex_digest(); pcm_hash = hp.hex_digest();
        o.fm_discard_queued();
        o.test_past_after_ = 0;
        o.test_close();
        return true;
    }

    struct FloodResult { size_t most_lists = 0; uint64_t door_dropped = 0, late = 0, in = 0, dropped = 0, given = 0; int64_t waiting = 0; int callbacks = 0; Model m; };
    // (c) and (e): rounds of `per` messages, one sound callback between them, the clock a second further each time (so everything
    // sent before a callback is too late at the next); then callbacks until nothing waits. join: a joined live key is listed in
    // every round (FmCore::join_mark_, set as fm_deliver sets it).
    static bool flood(int wf, size_t door, int rounds, uint64_t per, bool join, FloodResult& r, Model* truth)
    {
        FmWinOutput o;
        if (!start(o, wf)) return false;
        o.set_door_lists(door);
        const uint32_t blk = fmsynth_block_frames(nullptr);
        std::vector<int16_t> pcm(2u * blk);
        std::vector<uint32_t> log;
        o.test_log_ = &log;
        auto drain_log = [&] {
            for (size_t i = 0; i < log.size(); ++i) { const uint8_t b[3] = { static_cast<uint8_t>(log[i] >> 16), static_cast<uint8_t>(log[i] >> 8 & 0xFF), static_cast<uint8_t>(log[i] & 0xFF) }; if (b[0] < 0xF0) r.m.apply(b, 3); }
            log.clear();
        };
        double wall = 44100.0;
        auto callback = [&] { o.test_wall_ = wall; o.render(pcm.data(), blk); wall += 44100.0; drain_log(); ++r.callbacks; };
        callback();
        uint64_t k = 0;
        for (int round = 0; round < rounds; ++round) {
            send(o, word_c, k, per);
            if (truth) for (uint64_t i = 0; i < per; ++i) { const uint32_t w = word_c(k + i); const uint8_t b[3] = { static_cast<uint8_t>(w & 0xFF), static_cast<uint8_t>(w >> 8 & 0xFF), static_cast<uint8_t>(w >> 16 & 0xFF) }; truth->apply(b, 3); }
            k += per;
            {
                std::lock_guard<std::mutex> g(o.lock_);
                if (o.full_.size() > r.most_lists) r.most_lists = o.full_.size();
                if (join) o.join_mark_ = o.handed_.load();
            }
            callback();
        }
        r.door_dropped = o.door_dropped_.load();
        for (int n = 0; n < 20000; ++n) {
            bool empty;
            { std::lock_guard<std::mutex> g(o.lock_); empty = o.full_.empty() && o.pending_.empty(); }
            if (empty && o.waiting_now() == 0) break;
            callback();
        }
        callback();
        r.late = o.late_skipped_.load(); r.in = o.messages_in(); r.dropped = o.messages_dropped(); r.given = o.test_given_; r.waiting = o.waiting_now();
        if (!join) r.door_dropped = o.door_dropped_.load();
        o.test_log_ = nullptr;
        o.test_wall_ = -1;
        o.test_close();
        return true;
    }

    // (d) `before`, a third of a second of sound, `release`, a second of sound: the sound's hash ("" = could not start)
    static std::string sound_of(const std::vector<uint32_t>& before, const std::vector<uint32_t>& release, bool* silent)
    {
        FmWinOutput o;
        if (!start(o, 2)) return "";
        const uint32_t blk = fmsynth_block_frames(nullptr);
        std::vector<int16_t> pcm(2u * blk);
        Sha256 h;
        bool any = false;
        platform::OutputStatus st;
        auto sound = [&](uint32_t frames) {
            for (uint32_t f = 0; f < frames; f += blk) {
                o.render(pcm.data(), blk);
                h.update(pcm.data(), 2u * blk * sizeof(int16_t));
                for (size_t i = 0; i < pcm.size() && !any; ++i) if (pcm[i] != 0) any = true;
            }
        };
        sound(4u * blk);
        for (size_t i = 0; i < before.size(); ++i) o.try_send_short(before[i], st);
        sound(14700);
        for (size_t i = 0; i < release.size(); ++i) o.try_send_short(release[i], st);
        sound(44100);
        if (silent) *silent = !any;
        o.test_close();
        return h.hex_digest();
    }

    // (f) the cut-offs over four callbacks while the allowance grows (the sound thread's cut-off moves back, then forward)
    struct CutResult { bool ok = false; double a = 0, b = 0, c = 0, use_b = 0, use_c = 0; };
    static CutResult cutoffs()
    {
        CutResult r;
        FmWinOutput o;
        if (!start(o, 0)) return r;
        const uint32_t blk = fmsynth_block_frames(nullptr);
        std::vector<int16_t> pcm(2u * blk);
        auto cb = [&](double wall) { o.test_wall_ = wall; o.render(pcm.data(), blk); };
        o.set_late_ms(0);
        cb(1000000.0); cb(1000100.0);
        r.a = o.late_cut_;
        o.set_late_ms(1000);
        cb(1000200.0);
        r.b = o.late_cut_; r.use_b = o.door_cut_wall_.load();
        cb(1000300.0);
        r.c = o.late_cut_; r.use_c = o.door_cut_wall_.load();
        o.test_wall_ = -1;
        o.test_close();
        r.ok = true;
        return r;
    }
};

} // namespace synths
} // namespace midibn

static uint32_t sh(uint32_t st, uint32_t d1, uint32_t d2) { return st | d1 << 8 | d2 << 16; }

int main(int argc, char** argv)
{
    using namespace midibn::synths;
    typedef FmOfflineProbe P;
    static const char* const wfName[5] = { "Drop newest events", "Wait", "Drop oldest events", "Keep note-offs", "Drop oldest notes" };
    int checks = 0, failures = 0;
    auto check = [&](bool ok, const std::string& what) { ++checks; if (!ok) { ++failures; std::printf("FAIL %s\n", what.c_str()); } };
    const int only = argc > 1 ? std::atoi(argv[1]) : 0;   // 0 = all; 1..6 = (a)..(f)
    if (argc > 1 && (only < 1 || only > 6)) { std::printf("FM door test: NOT RUN: %s is not a part (1 to 6)\n", argv[1]); return 2; }   // 7 checked nothing and said PASS

    if (only == 0 || only == 1) {   // (a)
        static const int wfs[4] = { 0, 2, 3, 4 };
        for (int w = 0; w < 4; ++w) {
            std::string l0, c0, p0, l1, c1, p1;
            size_t m0 = 0, m1 = 0;
            bool h0 = false, h1 = false;
            const bool ok = P::below_size(wfs[w], 0, l0, c0, p0, m0, h0) && P::below_size(wfs[w], 256, l1, c1, p1, m1, h1);
            check(ok, std::string("(a) start, ") + wfName[wfs[w]]);
            check(h0 && h1, std::string("(a) it sounds (two silences would be equal), ") + wfName[wfs[w]]);   //
            check(m0 >= 5 && m0 < 256, std::string("(a) lists wait, fewer than the door's 256: ") + std::to_string(m0) + ", " + wfName[wfs[w]]);
            check(l0 == l1, std::string("(a) the same lists, ") + wfName[wfs[w]]);
            check(c0 == c1, std::string("(a) the same counters, ") + wfName[wfs[w]]);
            check(p0 == p1, std::string("(a) the same sound, ") + wfName[wfs[w]]);
            std::printf("(a) %s: door off / 64 MB below its size: most lists waiting %u / %u, lists %s, counters %s, sound %s\n", wfName[wfs[w]], static_cast<unsigned>(m0), static_cast<unsigned>(m1),
                l0 == l1 ? "equal" : "DIFFERENT", c0 == c1 ? "equal" : "DIFFERENT", p0 == p1 ? "equal" : "DIFFERENT");
        }
    }
    if (only == 0 || only == 2) {   // (b)
        for (int notes = 0; notes < 2; ++notes) {
            int bad = 0;
            uint64_t kept = 0;
            std::string first;
            const int trials = 400;
            for (int t = 0; t < trials; ++t) {
                const std::string d = digest_trial(1000u + static_cast<uint64_t>(t) * 7u + static_cast<uint64_t>(notes), notes != 0, 4000, &kept);
                if (!d.empty()) { if (bad == 0) first = "trial " + std::to_string(t) + ": " + d; ++bad; }
            }
            check(bad == 0, std::string("(b) ") + (notes ? "notes" : "events") + " choices: " + std::to_string(bad) + " of " + std::to_string(trials) + " streams differ; " + first);
            std::printf("(b) %s choices: %d random late streams of 4,000 messages, %d differ; the digests held %.1f %% of the messages\n", notes ? "notes" : "events", trials, bad,
                100.0 * static_cast<double>(kept) / (4000.0 * trials));
        }
    }
    if (only == 0 || only == 3) {   // (c)
        static const int wfs[4] = { 0, 2, 3, 4 };
        for (int w = 0; w < 4; ++w) {
            const int rounds = 40;
            const uint64_t per = 400000;
            P::FloodResult off;
            Model truth;
            check(P::flood(wfs[w], 0, rounds, per, false, off, &truth), std::string("(c) start, ") + wfName[wfs[w]]);
            if (wfs[w] == 3 || wfs[w] == 4)   // the events choices keep no state: only the notes choices end with the stream's state
                check(off.m.differs(truth, false).empty(), std::string("(c) no door: the channel state is the stream's, ") + wfName[wfs[w]] + ": " + off.m.differs(truth, false));
            else
                check(off.in == off.dropped + off.given, std::string("(c) no door, ") + wfName[wfs[w]] + ": a skipped message was given again or lost");
            static const size_t doors[2] = { 2, 6 };
            for (int d = 0; d < 2; ++d) {
                P::FloodResult on;
                check(P::flood(wfs[w], doors[d], rounds, per, false, on, nullptr), "(c) start");
                const std::string tag = std::string("(c) ") + wfName[wfs[w]] + ", door " + std::to_string(doors[d]) + " lists: ";
                check(on.most_lists <= doors[d] + 14, tag + "most lists waiting " + std::to_string(on.most_lists));
                check(off.most_lists >= 100, tag + "the run without the door did not grow (" + std::to_string(off.most_lists) + ")");
                check(on.door_dropped > 0, tag + "the door skipped nothing");
                check(on.waiting == 0, tag + "messages still counted as waiting: " + std::to_string(on.waiting));
                check(on.in == off.in && on.dropped <= on.in && on.in - on.dropped <= on.given, tag + "counters: in " + std::to_string(on.in) + " dropped " + std::to_string(on.dropped) + " given " + std::to_string(on.given));
                const std::string df = on.m.differs(off.m, false), dt = on.m.differs(truth, false);
                const bool notesChoice = wfs[w] == 3 || wfs[w] == 4;
                if (notesChoice) {   // the events choices keep no state: only the notes choices keep it equal
                    check(df.empty(), tag + "channel state against the run without the door: " + df);
                    check(dt.empty(), tag + "channel state against the stream's: " + dt);
                } else {
                    check(on.in == on.dropped + on.given, tag + "a skipped message was given again or lost: in " + std::to_string(on.in) + " dropped " + std::to_string(on.dropped) + " given " + std::to_string(on.given));
                    check(on.late > 0, tag + "nothing was skipped late");
                }
                std::printf("(c) %s, door %u lists: most lists waiting %u (without the door %u); skipped by the door %llu, by the sound thread %llu (without the door %llu); given %llu (%llu); callbacks %d (%d); channel state %s\n",
                    wfName[wfs[w]], static_cast<unsigned>(doors[d]), static_cast<unsigned>(on.most_lists), static_cast<unsigned>(off.most_lists), static_cast<unsigned long long>(on.door_dropped),
                    static_cast<unsigned long long>(on.late - on.door_dropped), static_cast<unsigned long long>(off.late), static_cast<unsigned long long>(on.given), static_cast<unsigned long long>(off.given),
                    on.callbacks, off.callbacks, notesChoice ? (df.empty() && dt.empty() ? "equal" : "DIFFERENT") : "not kept (events choice)");
            }
        }
    }
    if (only == 0 || only == 4) {   // (d)
        struct Case { const char* name; std::vector<uint32_t> before, once, again; };
        std::vector<Case> cases;
        std::vector<uint32_t> prog;
        for (uint32_t ch = 0; ch < 3; ++ch) prog.push_back(sh(0xC0u | ch, ch == 0 ? 0u : ch == 1 ? 48u : 19u, 0));
        {
            Case c; c.name = "note-offs, each key struck once";
            c.before = prog;
            for (uint32_t ch = 0; ch < 3; ++ch) for (uint32_t k = 0; k < 4; ++k) c.before.push_back(sh(0x90u | ch, 48 + 5 * k + ch, 100));
            c.before.push_back(sh(0x99, 38, 110)); c.before.push_back(sh(0x99, 49, 110));
            for (int rep = 0; rep < 3; ++rep) {
                for (uint32_t ch = 0; ch < 3; ++ch) for (uint32_t k = 0; k < 4; ++k) { const uint32_t off = (k & 1u) ? sh(0x80u | ch, 48 + 5 * k + ch, 64) : sh(0x90u | ch, 48 + 5 * k + ch, 0); c.again.push_back(off); if (rep == 0) c.once.push_back(off); }
                c.again.push_back(sh(0x89, 38, 0)); c.again.push_back(sh(0x89, 49, 0));
                if (rep == 0) { c.once.push_back(sh(0x89, 38, 0)); c.once.push_back(sh(0x89, 49, 0)); }
            }
            cases.push_back(c);
        }
        {
            Case c; c.name = "note-offs, a key struck twice before (one release against two)";
            c.before = prog;
            for (uint32_t ch = 0; ch < 3; ++ch) { c.before.push_back(sh(0x90u | ch, 60, 100)); c.before.push_back(sh(0x90u | ch, 60, 90)); }
            for (uint32_t ch = 0; ch < 3; ++ch) { c.once.push_back(sh(0x80u | ch, 60, 0)); c.again.push_back(sh(0x80u | ch, 60, 0)); c.again.push_back(sh(0x80u | ch, 60, 0)); }
            cases.push_back(c);
        }
        {
            Case c; c.name = "pedal up";
            c.before = prog;
            for (uint32_t ch = 0; ch < 3; ++ch) { c.before.push_back(sh(0xB0u | ch, 64, 127)); c.before.push_back(sh(0x90u | ch, 55, 100)); c.before.push_back(sh(0x80u | ch, 55, 0)); }
            for (int rep = 0; rep < 3; ++rep) for (uint32_t ch = 0; ch < 3; ++ch) { c.again.push_back(sh(0xB0u | ch, 64, static_cast<uint32_t>(rep * 20))); if (rep == 0) c.once.push_back(sh(0xB0u | ch, 64, 0)); }
            cases.push_back(c);
        }
        static const uint32_t ccs[3] = { 123, 120, 121 };
        static const char* const ccName[3] = { "all notes off", "all sound off", "reset all controllers" };
        for (int q = 0; q < 3; ++q) {
            Case c; c.name = ccName[q];
            c.before = prog;
            for (uint32_t ch = 0; ch < 3; ++ch) {
                c.before.push_back(sh(0xB0u | ch, 1, 90)); c.before.push_back(sh(0xE0u | ch, 0, 96)); if (q != 0) c.before.push_back(sh(0xB0u | ch, 64, 127));   // "all notes off" is heard only with the pedal up
                c.before.push_back(sh(0x90u | ch, 52, 100)); c.before.push_back(sh(0x90u | ch, 59, 100)); c.before.push_back(sh(0x80u | ch, 59, 0));
            }
            for (int rep = 0; rep < 3; ++rep) for (uint32_t ch = 0; ch < 3; ++ch) { c.again.push_back(sh(0xB0u | ch, ccs[q], 0)); if (rep == 0) c.once.push_back(sh(0xB0u | ch, ccs[q], 0)); }
            cases.push_back(c);
        }
        for (size_t i = 0; i < cases.size(); ++i) {
            bool s1 = false, s2 = false;
            const std::string a = P::sound_of(cases[i].before, cases[i].once, &s1), b = P::sound_of(cases[i].before, cases[i].again, &s2);
            const std::string none = P::sound_of(cases[i].before, std::vector<uint32_t>(), nullptr);
            check(!a.empty() && !s1 && !s2, std::string("(d) ") + cases[i].name + ": no sound was made");
            check(a != none, std::string("(d) ") + cases[i].name + ": the release changed nothing heard (the case proves nothing)");
            check(a == b, std::string("(d) ") + cases[i].name + ": repeated releases sound different from single ones");
            std::printf("(d) %s: single against repeated: sound %s (the release itself is heard: %s)\n", cases[i].name, a == b ? "equal" : "DIFFERENT", a != none ? "yes" : "NO");
        }
    }
    if (only == 0 || only == 5) {   // (e)
        P::FloodResult wait, joined;
        check(P::flood(1, 2, 20, 400000, false, wait, nullptr), "(e) start");
        check(wait.door_dropped == 0 && wait.dropped == 0 && wait.most_lists >= 50, "(e) Wait: the door acted, or the list did not grow: door " + std::to_string(wait.door_dropped) + ", dropped " + std::to_string(wait.dropped) + ", lists " + std::to_string(wait.most_lists));
        check(wait.given == wait.in && wait.waiting == 0, "(e) Wait: not every message was given: " + std::to_string(wait.given) + " of " + std::to_string(wait.in));
        std::printf("(e) Wait so nothing is missed, door 2 lists: skipped by the door %llu, dropped %llu, given %llu of %llu, most lists waiting %u\n", static_cast<unsigned long long>(wait.door_dropped),
            static_cast<unsigned long long>(wait.dropped), static_cast<unsigned long long>(wait.given), static_cast<unsigned long long>(wait.in), static_cast<unsigned>(wait.most_lists));
        check(P::flood(2, 2, 20, 400000, true, joined, nullptr), "(e) start");
        check(joined.door_dropped == 0 && joined.most_lists >= 50, "(e) joined live keys listed: the door acted, or the list did not grow: door " + std::to_string(joined.door_dropped) + ", lists " + std::to_string(joined.most_lists));
        std::printf("(e) Drop oldest events with a joined live key listed in every round, door 2 lists: skipped by the door during the flood %llu, most lists waiting %u\n",
            static_cast<unsigned long long>(joined.door_dropped), static_cast<unsigned>(joined.most_lists));
    }
    if (only == 0 || only == 6) {   // (f) the sound thread's cut-off can move back (a larger allowance); the door goes by the lower of the last two
        const P::CutResult r = P::cutoffs();
        check(r.ok, "(f) start");
        std::printf("(f) cut-offs %.0f -> %.0f -> %.0f; the door's %.0f, then %.0f\n", r.a, r.b, r.c, r.use_b, r.use_c);
        check(r.a > 0 && r.b > 0 && r.b < r.a && r.c > r.b, "(f) the setup: the cut-off moved back, then forward");
        check(r.use_b == r.b, "(f) the cut-off moved back: the door's is the lower one");
        check(r.use_c == r.b, "(f) the cut-off moved forward again: the door's stays at the lower one of the last two");
    }
    std::printf("FM door test: %s (%d checks, %d failures)\n", failures == 0 ? "PASS" : "FAIL", checks, failures);
    return failures == 0 ? 0 : 1;
}
