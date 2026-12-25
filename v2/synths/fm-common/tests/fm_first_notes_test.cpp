// midibn-fm-first-notes-test: what a song sends right after the synth opened, after a live sample rate change, or after
// settings that switch General MIDI mode, must sound: note, instrument and volume. The engine takes its settings 12 per block and the
// mode silences every voice and resets every channel, so what came in the first blocks was lost (fm_core.cpp apply_sets, settle).
// a sound picked for the time General MIDI mode is off (bank of the parts) must reach all 16 parts, with the song's own
// programs, whichever way it is picked, and must not touch a song that plays with the mode on.
// Offline, on a clock made of the sound itself: nothing depends on the PC's speed. Argument: a start rate (44100).
// Exit 0 = passed, 1 = something was lost, 2 = could not run.
#include "fm_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
using namespace midibn::synths;

class Fm : public FmCore {
public:
    ~Fm() override { test_close(); }
    // renders `blocks` engine-sized pieces; returns the level (root mean square) of all of it
    double sound(int blocks)
    {
        double sum = 0; std::vector<int16_t> b(64u * 2u);
        for (int k = 0; k < blocks; ++k) { render(b.data(), 64); clock_ += 64.0 * kClockHz / setting(kFmRateHz); for (int16_t v : b) sum += static_cast<double>(v) * v; }
        return std::sqrt(sum / (128.0 * (blocks ? blocks : 1)));
    }
    void send(uint8_t a, uint8_t b, uint8_t c, size_t n) { const uint8_t m[3] = { a, b, c }; (void)fm_deliver(m, n); }
    void song() { send(0xC0, 19, 0, 2); send(0xB0, 7, 60, 3); }   // an organ (it holds), at a low volume
    double note() { send(0x90, 60, 100, 3); (void)sound(400); return sound(200); }
protected:
    double now_frames() const override { return clock_; }
    bool load_ticks(int64_t&) const override { return false; }
    int64_t load_ticks_per_s() const override { return 0; }
    uint32_t thread_tag() const override { return 1; }
    void sleep_ms(unsigned) override {}
    bool start_sink(std::string& error, std::string&) override { error = "no sound output (offline test)"; return false; }
    void stop_sink() override {}
    double sink_queued_frames() override { return 0; }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t) override {}
    uint64_t dropped_count() const override { return 0; }
    void reset_output_counters() override {}
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override {}
private:
    double clock_ = 44100;
};

int bad = 0;
bool same(double a, double b) { return std::fabs(a - b) <= 0.05 * b; }
template <class F> void lost(const char* what, double want, F level)
{
    int n = 0, last = -1, silent = 0;
    for (int k = 0; k <= 60; ++k) { const double v = level(k); if (!same(v, want)) { ++n; last = k; if (v < 1) ++silent; } }
    std::printf("%s %s: wrong sound in %d of the first 61 blocks (the last: %d), silent in %d\n", n ? "FAIL" : "PASS", what, n, last, silent);
    if (n) ++bad;
}

// what every part's rows say: the bank, and the song's program (20 + part) or 0 without a song
void parts(const std::string& what, Fm& fm, int bank, bool song)
{
    std::string wrong;
    for (int p = 0; p < 16; ++p) {
        const int b = fm.test_get(0x0211, p), g = fm.test_get(0x0212, p);
        if (b != bank || g != (song ? 20 + p : 0)) wrong += " " + std::to_string(p + 1) + " (bank " + std::to_string(b) + " program " + std::to_string(g) + ")";
    }
    std::printf("%s %s%s%s\n", wrong.empty() ? "PASS" : "FAIL", what.c_str(), wrong.empty() ? "" : ": wrong on channel", wrong.c_str());
    if (!wrong.empty()) ++bad;
}
void level(const std::string& what, double v, double want)
{
    const bool ok = std::fabs(v - want) <= 0.12 * want;   // a voice with vibrato reads 154 to 163 by the moment it starts alone
    std::printf("%s %s: level %.0f, expected %.0f\n", ok ? "PASS" : "FAIL", what.c_str(), v, want);
    if (!ok) ++bad;
}
// kind 0 = nothing sent, 1 = programs, 2 = bank selects and programs; the volume low on all channels
void sixteen(Fm& fm, int kind)
{
    if (kind == 0) return;
    for (int c = 0; c < 16; ++c) {
        const uint8_t cc = static_cast<uint8_t>(0xB0 | c);
        if (kind == 2) { fm.send(cc, 0, 1, 3); fm.send(cc, 32, 2, 3); }
        fm.send(static_cast<uint8_t>(0xC0 | c), static_cast<uint8_t>(20 + c), 0, 2); fm.send(cc, 7, 60, 3);
    }
}
void picks(int start, int other)
{
    // the pick -> the bank of the engine's that carries it: DMXOPL, the example DX7 voices, Apogee
    const int pick[1][2] = { { 0, 0 } };   // the one set left below the divider
    const char* const songs[3] = { "no song", "a song's programs", "a song's bank selects and programs" };
    for (const auto& k : pick) for (int kind = 0; kind < 3; ++kind) {
        const std::string t = "bank " + std::to_string(k[0]) + ", " + songs[kind] + ": ";
        double ref = 0;
        {   // what it should sound like: the pick first, then the program given inside its bank (part_program_direct)
            Fm fm; fm.put_setting(kFmRateHz, start); fm.put_setting(0x0C00, 0); fm.put_setting(kFmPartBank, k[0]);
            if (!fm.test_open()) { std::printf("ERROR: the engine did not start\n"); std::exit(2); }
            (void)fm.sound(50);
            parts(t + "opened with the mode off", fm, k[1], false);
            if (kind) { fm.send(0xC0, 20, 0, 2); fm.send(0xB0, 7, 60, 3); }
            (void)fm.sound(50);
            ref = fm.note();
        }
        for (int way = 0; way < 3; ++way) {   // the page's order; a loaded file's other order; Defaults and back (both rows change again)
            Fm fm; fm.put_setting(kFmRateHz, start); fm.test_open();
            (void)fm.sound(300); sixteen(fm, kind); (void)fm.sound(100);
            if (way == 1) { fm.put_setting(kFmPartBank, k[0]); fm.put_setting(0x0C00, 0); }
            else { fm.put_setting(0x0C00, 0); (void)fm.sound(way); fm.put_setting(kFmPartBank, k[0]); }
            if (way == 2) { (void)fm.sound(5); fm.reset_settings(); fm.put_setting(kFmRateHz, start); (void)fm.sound(5); fm.put_setting(0x0C00, 0); fm.put_setting(kFmPartBank, k[0]); }
            (void)fm.sound(1);
            const char* const names[3] = { "picked", "loaded, the bank first", "Defaults, then picked again" };
            const double v = fm.note();
            parts(t + names[way], fm, k[1], kind != 0);
            // (the example bank has no voice 21: the engine then keeps the voice the part had, so with a song only its rows are looked at)
            if (k[0] != 5 || kind == 0) level(t + names[way] + ", heard", v, ref);
            if (way == 0) {
                fm.put_setting(kFmRateHz, other); (void)fm.sound(5);
                parts(t + "after a sample rate change", fm, k[1], kind != 0);
                fm.put_setting(0x0C00, 1); (void)fm.sound(5);
                bool gm = fm.test_get(0x0C00) == 1;
                std::printf("%s %sthe mode on again\n", gm ? "PASS" : "FAIL", t.c_str()); if (!gm) ++bad;
            }
        }
    }
}
}

int main(int argc, char** argv)
{
    const int start = argc > 1 ? std::atoi(argv[1]) : 44100;
    const int other = start == 48000 ? 44100 : 48000;
    auto open = [](Fm& fm, int rate) { fm.put_setting(kFmRateHz, rate); return fm.setting(kFmRateHz) == rate && fm.test_open(); };
    auto plain = [&](int rate, int wait, bool song) { Fm fm; if (!open(fm, rate)) return -1.0; (void)fm.sound(wait); if (song) fm.song(); return fm.note(); };
    const double want = plain(start, 2000, true), want2 = plain(other, 2000, true), piano = plain(start, 2000, false);
    if (want < 1 || want2 < 1) { std::printf("ERROR: the engine did not start at %d and %d Hz\n", start, other); return 2; }
    if (same(piano, want)) { std::printf("ERROR: the level does not tell the organ from the first instrument (%.0f, %.0f)\n", want, piano); return 2; }
    lost("a song's start right after opening", want, [&](int k) { return plain(start, k, true); });
    lost("a note after a live sample rate change", want2, [&](int k) {
        Fm fm; if (!open(fm, start)) return -1.0;
        (void)fm.sound(500); fm.song(); (void)fm.sound(100); fm.put_setting(kFmRateHz, other); (void)fm.sound(k); return fm.note(); });
    lost("a note after Defaults switched General MIDI mode on", want, [&](int k) {
        Fm fm; fm.put_setting(0x0C00, 0); fm.put_setting(0x0C04, 0); if (!open(fm, start)) return -1.0;
        (void)fm.sound(500); fm.song(); (void)fm.sound(100);
        for (const FmRow& r : fm_rows()) if (r.id != kFmRateHz) fm.put_setting(r.id, r.def);
        (void)fm.sound(k); return fm.note(); });
    picks(start, other);
    {   // Defaults, or a loaded file, change the bank of the parts while the song plays with the mode on: nothing is heard of it
        Fm fm; fm.put_setting(kFmPartBank, 5); if (!open(fm, start)) return 2;
        (void)fm.sound(500); fm.song(); (void)fm.sound(100); fm.put_setting(kFmPartBank, 0); (void)fm.sound(20);
        level("a playing song when the other mode's bank changes", fm.note(), want);
    }
    {   // the song goes back from a pick to General MIDI: its instrument is back
        Fm fm; if (!open(fm, start)) return 2;
        (void)fm.sound(500); fm.song(); (void)fm.sound(100); fm.put_setting(0x0C00, 0); fm.put_setting(kFmPartBank, 0); (void)fm.sound(100);
        fm.put_setting(0x0C00, 1); (void)fm.sound(1);
        level("a playing song after a pick and General MIDI again", fm.note(), want);
    }
    for (int gap = 0; gap <= 5; ++gap) {   // two programs shortly after each other: the second stays (once the first came back, and so on for ever)
        Fm fm; if (!open(fm, start)) return 2;
        (void)fm.sound(100); fm.send(0xC0, 10, 0, 2); (void)fm.sound(gap); fm.send(0xC0, 20, 0, 2); (void)fm.sound(4);
        int flips = 0; for (int k = 0; k < 40; ++k) { (void)fm.sound(1); if (fm.test_get(0x0212, 0) != 20) ++flips; }
        std::printf("%s two programs %d blocks apart: the first came back in %d of 40 blocks\n", flips ? "FAIL" : "PASS", gap, flips); if (flips) ++bad;
    }
    return bad ? 1 : 0;
}
