// midibn-fm-review-tests: faults found by the fresh review of the FM synth's shared code. No sound card and no real clock:
// FmCore runs with a stand-in output whose clock the test moves, so nothing depends on the PC's speed.
//   fm_review_test                      the checks; exit 0 = all passed, 1 = a check failed, 2 = could not run
//   fm_review_test --render <file.mid>  renders the song's first 90 s offline and prints a checksum (before / after comparison)
#include "fm_core.h"
#include "fmsynth.h"
#include "fm_voice_keep.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace midibn::synths;
typedef std::vector<uint8_t> Msg;

static int checks = 0, failed = 0;
static void check(bool ok, const char* what) { ++checks; if (!ok) ++failed; std::printf("%s: %s\n", ok ? "ok" : "FAIL", what); }

struct StandIn : FmCore {
    double t = 1000.0;                       // the clock, 1/44,100 s
    std::function<void()> while_stopped;     // what happens between the sound output's stop and its next start
    std::vector<uint32_t> given;
    uint64_t dropped = 0;
    std::vector<int16_t> buf;
    double now_frames() const override { return t; }
    bool load_ticks(int64_t&) const override { return false; }
    int64_t load_ticks_per_s() const override { return 0; }
    uint32_t thread_tag() const override { return 1; }
    void sleep_ms(unsigned) override {}
    bool start_sink(std::string&, std::string&) override { return true; }
    void stop_sink() override { if (while_stopped) { std::function<void()> f = while_stopped; while_stopped = nullptr; f(); } }
    double sink_queued_frames() override { return 2205; }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t n) override { dropped += n; }
    uint64_t dropped_count() const override { return dropped; }
    void reset_output_counters() override { dropped = 0; }
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override { fm_close(); }

    bool begin(int whenFull)
    {
        test_cheap_off_ = true;
        wf_override_ = true;
        set_when_full(whenFull);
        std::string e, d;
        if (fm_open(e, d) != 0) { std::printf("ERROR: the engine did not start: %s\n", e.c_str()); return false; }
        test_log_ = &given;
        return true;
    }
    void callbacks(int n) { buf.resize(882); while (n-- > 0) { t += 441; render(buf.data(), 441); } }
    void send(const Msg& m) { (void)fm_deliver(m.data(), m.size()); }
    void end() { test_log_ = nullptr; fm_close(); }
    bool was_given(uint32_t w) const { return std::find(given.begin(), given.end(), w) != given.end(); }
    unsigned sounding() const { return midibn_fm_pool_active(); }
    std::vector<uint32_t> replayed(unsigned rate) { std::vector<uint32_t> r; test_replay_ = &r; put_setting(kFmRateHz, static_cast<int>(rate)); test_replay_ = nullptr; return r; }
};

// The user moves "Sound buffer" (or "Sample rate") while a song plays: the output is closed and opened again (300 ms here). What the
// song sent meanwhile is not late because the synth was too slow, so the Drop choices must not throw it away.
static bool live_change(int whenFull, bool rate)
{
    StandIn s;
    if (!s.begin(whenFull)) return false;
    s.callbacks(20);
    s.send({ 0xC0, 16 });                    // an organ: sounds until its note-off
    s.send({ 0x90, 60, 100 });
    s.callbacks(20);
    check(s.sounding() > 0, "the note sounds before the change");
    s.while_stopped = [&s] { s.t += 441; s.send({ 0x80, 60, 0 }); s.send({ 0xC1, 40 }); s.send({ 0xB1, 7, 90 }); s.t += 44100 * 0.3; };
    s.put_setting(rate ? kFmRateHz : kFmBufferMs, rate ? 48000 : 120);
    s.callbacks(300);
    const std::string n = std::string(rate ? "Sample rate" : "Sound buffer") + " changed while playing (When full " + std::to_string(whenFull) + "): ";
    check(s.was_given(0x803C00), (n + "the note-off sent meanwhile reaches the synth").c_str());
    check(s.sounding() == 0, (n + "no note is left sounding").c_str());
    check(s.was_given(0xC12800) && s.was_given(0xB1075Au), (n + "the instrument and volume sent meanwhile are kept").c_str());
    const uint64_t late0 = s.late_skipped();
    // the late rule itself is unchanged: the PC stalls for 500 ms with messages waiting
    s.send({ 0x92, 50, 90 }); s.t += 44100 * 0.5; s.callbacks(50);
    check(s.late_skipped() > late0, (n + "a real stall afterwards still skips late notes").c_str());
    s.end();
    return true;
}

static bool replay_state()
{
    StandIn s;
    if (!s.begin(2)) return false;
    s.callbacks(5);
    s.send({ 0xB0, 0, 1 }); s.send({ 0xC0, 5 }); s.send({ 0xB0, 0, 0 });    // bank 1 for this program only
    s.send({ 0xB1, 126, 1 });                                               // a mono lead
    s.send({ 0xB2, 2, 0 }); s.send({ 0xB2, 121, 0 });                       // breath 0, then Reset All Controllers
    s.send({ 0xB3, 126, 1 }); s.send({ 0xB3, 127, 0 });                     // mono, then poly again
    s.callbacks(30);
    const std::vector<uint32_t> r = s.replayed(48000);
    auto at = [&](uint32_t w) { for (size_t i = 0; i < r.size(); ++i) if (r[i] == w) return static_cast<int>(i); return -1; };
    check(!r.empty(), "Sample rate change: the channels' state is given again");
    check(at(0xB00001) >= 0 && at(0xB00001) < at(0xC00500), "Sample rate change: a program comes back with the bank it was chosen with");
    check(at(0xB00000) > at(0xC00500), "Sample rate change: the bank set after the program comes back after it");
    check(at(0xB17E01) >= 0, "Sample rate change: a mono channel stays mono");
    check(at(0xB20200) < 0, "Sample rate change: a breath value undone by Reset All Controllers stays undone");
    check(at(0xB37E01) < 0, "Sample rate change: a channel back in poly mode stays poly");
    s.end();
    return true;
}

// The late rule against a plain synth model: after a skip the model must be where it would be had every message been played.
struct Model {
    int bank = 0, prog = 0, prog_bank = 0, vol = 100, mod = 0; bool mono = false;
    void play(const uint8_t* m, size_t n)
    {
        if (m[0] == 0xF0) { *this = Model(); return; }                        // General MIDI System On
        if ((m[0] & 0xF0) == 0xC0 && n >= 2) { prog = m[1]; prog_bank = bank; return; }
        if ((m[0] & 0xF0) != 0xB0 || n < 3) return;
        switch (m[1]) {
        case 0: bank = m[2]; break;
        case 1: mod = m[2]; break;
        case 7: vol = m[2]; break;
        case 121: mod = 0; break;
        case 126: mono = true; break;
        case 127: mono = false; break;
        default: break;
        }
    }
    bool operator==(const Model& o) const { return bank == o.bank && prog == o.prog && prog_bank == o.prog_bank && vol == o.vol && mod == o.mod && mono == o.mono; }
};

static void run_late(dsynth::LateSkipper& sk, Model& m, const std::vector<Msg>& late)
{
    size_t i = 0;
    (void)sk.run(true, [&](const uint8_t*& b, size_t& n) { if (i >= late.size()) return false; b = late[i].data(); n = late[i].size(); ++i; return true; },
                 [&](const uint8_t* b, size_t n) { sk.note_played(b, n); m.play(b, n); });
}

static void late_case(const char* name, const std::vector<Msg>& played, const std::vector<Msg>& late)
{
    Model want;
    for (const Msg& m : played) want.play(m.data(), m.size());
    for (const Msg& m : late) want.play(m.data(), m.size());
    for (int door = 0; door < 2; ++door) {
        dsynth::LateSkipper sk;
        Model got;
        for (const Msg& m : played) { sk.note_played(m.data(), m.size()); got.play(m.data(), m.size()); }
        std::vector<Msg> q = late;
        if (door) {   // the sender's door first, what it keeps then goes through the sound thread's rule
            FmDoorDigest d;
            std::vector<uint8_t> out;
            for (const Msg& m : late) (void)d.feed(m.data(), m.size(), out);
            (void)d.tail(out);
            q.clear();
            for (size_t i = 0; i + 2 <= out.size();) { const size_t n = out[i] | (out[i + 1] << 8); q.push_back(Msg(out.begin() + i + 2, out.begin() + i + 2 + n)); i += 2 + n; }
        }
        run_late(sk, got, q);
        check(got == want, (std::string("Late messages, ") + (door ? "sender's door, " : "") + name).c_str());
    }
}

static void late_rule()
{
    const Msg gm = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    late_case("bank, program and volume", { { 0xB0, 0, 8 } }, { { 0xC0, 5 }, { 0xB0, 7, 40 }, { 0xB0, 0, 3 } });
    late_case("a reset played before a late program (the old bank must not return)", { { 0xB0, 0, 8 }, gm }, { { 0xC0, 5 } });
    late_case("a late reset before a late program", { { 0xB0, 0, 8 } }, { gm, { 0xC0, 5 } });
    late_case("a late bank, a late reset, a late program", {}, { { 0xB0, 0, 8 }, gm, { 0xC0, 5 } });
    late_case("a late volume before a late Reset All Controllers", {}, { { 0xB0, 7, 20 }, { 0xB0, 1, 90 }, { 0xB0, 121, 0 } });
    late_case("poly then mono", {}, { { 0xB0, 127, 0 }, { 0xB0, 126, 1 } });
    late_case("mono then poly", {}, { { 0xB0, 126, 1 }, { 0xB0, 127, 0 } });
}

// ---- --render: a small Standard MIDI File reader (tempo and channel messages, SysEx F0), enough for the before / after comparison
static bool read_song(const char* path, std::vector<FmTimedMessage>& out)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::vector<uint8_t> d;
    uint8_t b[65536];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n);
    std::fclose(f);
    if (d.size() < 14 || std::memcmp(d.data(), "MThd", 4) != 0) return false;
    const unsigned div = d[12] << 8 | d[13];
    if (div == 0 || (div & 0x8000)) return false;
    struct Ev { uint64_t tick; size_t order; int tempo; Msg m; };
    std::vector<Ev> ev;
    size_t p = 14;
    while (p + 8 <= d.size()) {
        const size_t len = static_cast<size_t>(d[p + 4]) << 24 | d[p + 5] << 16 | d[p + 6] << 8 | d[p + 7];
        const bool trk = std::memcmp(&d[p], "MTrk", 4) == 0;
        p += 8;
        const size_t end = std::min(d.size(), p + len);
        uint64_t tick = 0;
        uint8_t run = 0;
        size_t q = p;
        auto var = [&] { uint32_t v = 0; while (q < end) { const uint8_t c = d[q++]; v = v << 7 | (c & 0x7F); if (!(c & 0x80)) break; } return v; };
        while (trk && q < end) {
            tick += var();
            if (q >= end) break;
            uint8_t st = d[q];
            if (st & 0x80) ++q; else st = run;
            if (st == 0xFF) {
                const uint8_t type = q < end ? d[q++] : 0;
                const size_t l = var();
                if (type == 0x51 && l == 3 && q + 3 <= end) ev.push_back({ tick, ev.size(), d[q] << 16 | d[q + 1] << 8 | d[q + 2], Msg() });
                q += l;
            } else if (st == 0xF0 || st == 0xF7) {
                const size_t l = var();
                if (st == 0xF0 && q + l <= end) { Msg m(1, 0xF0); m.insert(m.end(), d.begin() + q, d.begin() + q + l); ev.push_back({ tick, ev.size(), 0, m }); }
                q += l;
            } else if (st >= 0x80) {
                run = st;
                const size_t l = (st & 0xE0) == 0xC0 ? 1 : 2;
                if (q + l > end) break;
                Msg m(1, st);
                m.insert(m.end(), d.begin() + q, d.begin() + q + l);
                ev.push_back({ tick, ev.size(), 0, m });
                q += l;
            } else break;
        }
        p = end;
    }
    std::sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& c) { return a.tick != c.tick ? a.tick < c.tick : a.order < c.order; });
    double at = 0, us = 500000;
    uint64_t last = 0;
    for (const Ev& e : ev) {
        at += static_cast<double>(e.tick - last) * us / div * 44100.0 / 1e6;
        last = e.tick;
        if (e.tempo) us = e.tempo;
        else out.push_back({ static_cast<uint64_t>(at), e.m });
    }
    return !out.empty();
}

// "Reset statistics": the engine's own totals never start again by themselves, so Given to engine, Played and the most
// voices kept their figures.
static bool reset_counts()
{
    StandIn s;
    if (!s.begin(2)) return false;
    FmCore::EngineCounts c;
    auto play = [&s](int notes) {
        for (int i = 0; i < notes; i++) s.send({ 0x90, static_cast<uint8_t>(40 + 3 * i), 100 });
        s.callbacks(5);
        for (int i = 0; i < notes; i++) s.send({ 0x80, static_cast<uint8_t>(40 + 3 * i), 0 });
        s.callbacks(5);
    };
    s.send({ 0xC0, 16 });                    // an organ: ends soon after its note-off
    play(9);
    check(s.engine_counts(c) && c.received == 19 && c.played == 19 && c.most >= 9, "reset: before it the engine's counts are there");
    check(s.load_reading().voices_peak == c.most, "reset: the FM page's Most is the statistics' Most");
    s.callbacks(300);
    s.reset_core_counts();
    s.callbacks(5);
    check(s.engine_counts(c) && c.received == 0 && c.played == 0 && c.refused == 0 && c.late == 0, "reset: the engine's counts are 0");
    check(c.voices == 0 && c.most == 0 && s.load_reading().voices_peak == 0, "reset: the most voices is 0 with none sounding");
    play(2);
    check(s.engine_counts(c) && c.received == 4 && c.played == 4, "reset: afterwards only new messages are counted");
    check(c.most >= 2 && c.most < 9, "reset: the most voices is the most since the reset");
    s.send({ 0x90, 60, 100 }); s.callbacks(5);
    s.reset_core_counts();
    check(s.engine_counts(c) && c.voices > 0 && c.most == c.voices, "reset while a note sounds: the most is never below the voices sounding");
    s.callbacks(5);
    check(s.engine_counts(c) && c.received == 0 && c.most >= 1, "reset while a note sounds: it is counted in the most");
    s.send({ 0x80, 60, 0 }); s.callbacks(5);
    // a new engine counts from 0: the figure at the reset is not taken off it, also once it has counted further than that
    play(9); s.reset_core_counts();
    s.put_setting(kFmRateHz, 48000);
    s.callbacks(5);
    check(s.engine_counts(c), "reset, then another sample rate: still open");
    const uint32_t given = c.received, played = c.played;
    check(given < 1000 && played < 1000, "reset, then another sample rate: no wrapped figure");
    for (int i = 0; i < 6; i++) play(9);
    check(s.engine_counts(c) && c.received == given + 108 && c.played == played + 108, "reset, then another sample rate: every message is counted");
    s.end();
    check(!s.engine_counts(c), "closed: no engine counts");
    s.reset_core_counts();                   // a reset while closed
    if (!s.begin(2)) return false;
    play(3);
    check(s.engine_counts(c) && c.received == 6 && c.played == 6 && c.most >= 3 && c.most < 9, "reset while closed, then opened: counted from 0");
    s.end();
    // a reset right after opening, before the engine has made a block: it still gives the totals of the run before then
    if (!s.begin(2)) return false;
    s.reset_core_counts();
    check(s.engine_counts(c) && c.received == 0 && c.played == 0, "opened, nothing played yet: the counts are 0");
    play(3);
    check(s.engine_counts(c) && c.received == 6 && c.played == 6, "reset right after opening: counted from 0");
    s.end();
    return true;
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--render") == 0) {
        std::vector<FmTimedMessage> song;
        if (!read_song(argv[2], song)) { std::printf("ERROR: not a readable MIDI file\n"); return 2; }
        StandIn s;
        const std::vector<int16_t> pcm = s.offline_render(song, 44100u * 90u);
        if (pcm.empty()) { std::printf("ERROR: the engine did not start\n"); return 2; }
        uint64_t h = 1469598103934665603ull;
        int peak = 0;
        for (int16_t v : pcm) { h = (h ^ static_cast<uint16_t>(v)) * 1099511628211ull; peak = std::max(peak, v < 0 ? -v : +v); }
        std::printf("%u messages, %u frames, peak %d, checksum %016llx\n", static_cast<unsigned>(song.size()), static_cast<unsigned>(pcm.size() / 2), peak, static_cast<unsigned long long>(h));
        return peak > 0 ? 0 : 2;
    }
    if (argc != 1) { std::printf("ERROR: usage: fm_review_test [--render file.mid]\n"); return 2; }
    for (int wf = 0; wf < 5; ++wf) for (int rate = 0; rate < 2; ++rate) {
        if (wf == static_cast<int>(midibn::output::WhenFull::Wait)) continue;
        if (!live_change(wf, rate != 0)) return 2;
    }
    if (!replay_state()) return 2;
    if (!reset_counts()) return 2;
    late_rule();
    std::printf("fm-review: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
