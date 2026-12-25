// what the built-in Sonivox synth plays, as one checksum per block of sound, so two versions of its code can be compared sample
// for sample (compare_sound.js reads two such files). A made-up clock; nothing is played aloud.
//   midibn-sound-compare <result file> [--soundfont <file.sf2>] [song.mid ...]     (the soundfont is read in place and plays every case)
//   midibn-sound-compare --sp-midi-songs <list of songs, one per line> [seconds per song (600)]
//     plays each song with the Player's default settings, once as it is and once with its SP-MIDI messages completed to all 16
//     channels, and says how many voices sounded, how many notes took over a voice, and where the two differ.
//   midibn-sound-compare --timed <VOICE_NS> <result file> [song.mid ...]
//     the Player's own settings, time limits on ("Keep each audio block on time", "Keep up under heavy load"), automatic voice
//     limit off; a sounding voice costs VOICE_NS a block on the made-up clock, so the same song is an ordinary load or far too much.
// Cases: made-up music with All Sound Off / All Notes Off in the middle, Stop and play again, the same key again in the same block, drums
// with key groups, an SP-MIDI song, a long play with many Stops; and the songs given, with the same interruptions. Each with several
// settings (rule for cutting voices, "Voices per key", voice limit, "Stop and jump").
// Exit code 0 = written, 2 = could not run (RESULT: ERROR).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "sv_lib_table.h"
#define private public   // Sonivox's count of voices is read
#include "sonivox_synth.h"
#undef private
#include "relief_voices.h"

using midibn::android::SonivoxSynth;
using midibn::android::SynthSettings;
using Bytes = std::vector<uint8_t>;

[[noreturn]] static void stop_with(const std::string& why) { std::printf("RESULT: ERROR %s\n", why.c_str()); std::exit(2); }

struct Setting { int rule, per_key, limit; bool cut; };
static Bytes g_soundfont;
static double g_voice_ns = 0;   // --timed
static Bytes read_whole(const char* path, const char* why)
{
    std::FILE* f = std::fopen(path, "rb");
    if (!f) stop_with(why);
    Bytes d; std::vector<uint8_t> part(1 << 20); size_t got;
    while ((got = std::fread(part.data(), 1, part.size(), f)) > 0) d.insert(d.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(got));
    std::fclose(f);
    return d;
}

struct Rig {
    SonivoxSynth s;
    uint64_t clock_us = 1000000;
    int64_t work_ns = 0;   // --timed: the time used by the voices
    int behind = 0;        // --timed: blocks in which Sonivox was told that it is behind
    int64_t clock_ns() { return work_ns + static_cast<int64_t>(s.bytes_rendered_.load()) * 100; }
    int16_t buf[256];
    std::vector<uint32_t> sums;
    size_t loud = 0;
    explicit Rig(const Setting& t)
    {
        s.set_time_source([this] { return clock_us; });
        s.set_handover_clock_for_test([] { return int64_t(1000000); });
        s.set_behind_for_test(0);        // nothing here follows the real speed of the PC
        s.set_overload_governor(false);
        s.set_timed_events(false);
        if (g_voice_ns > 0) {
            s.set_handover_clock_for_test([this] { return clock_ns(); });
            s.set_mix_cost_for_test([this] { work_ns += static_cast<int64_t>(200000 + g_voice_ns * s.lib_->StreamActiveVoices(static_cast<EAS_HANDLE>(s.stream_))); });
            s.set_behind_for_test(-1);
            s.set_overload_governor(true);
            s.set_load_override(0.5);   // the relief follows this, not the speed of the PC
        }
        auto& o = s.settings();
        o.set_evbuf_intake(1); o.set_mono(0); o.set_rate16k(0); o.set_keep_block_on_time(false); o.set_auto_voices(false);
        o.set_overload_relief_on(false);
        if (g_voice_ns > 0) { o.set_keep_block_on_time(true); o.set_overload_relief_on(true); }
        o.set_steal_rule(t.rule); o.set_same_key_limit(t.per_key); o.set_voice_limit(t.limit); o.set_stop_cut(t.cut);
        std::string error;
        if (!s.init(error)) stop_with("the synth did not start: " + error);
        if (!g_soundfont.empty() && !o.dls.load_sf2([](uint64_t at, void* to, size_t n) {
                if (at > g_soundfont.size() || n > g_soundfont.size() - at) return false;
                std::memcpy(to, g_soundfont.data() + at, n); return true; }, g_soundfont.size(), "test", error))
            stop_with("the soundfont did not load: " + error);
    }
    void send(const Bytes& m) { if (!s.push(m.data(), m.size())) stop_with("a message was refused"); }
    void block()
    {
        if (g_voice_ns > 0) work_ns += static_cast<int64_t>(clock_us) * 1000 - clock_ns();
        s.render(buf, 128);
        clock_us += 5805;
        if (g_voice_ns > 0) behind += s.behind_sum_ns_ > static_cast<int64_t>(SonivoxSynth::kBehindWindow) * 5805000;
        uint32_t h = 2166136261u;
        bool any = false;
        for (int16_t v : buf) { h = (h ^ static_cast<uint16_t>(v)) * 16777619u; any = any || v > 8 || v < -8; }
        sums.push_back(h);
        loud += any;
    }
    void blocks(int n) { while (n-- > 0) block(); }
    void all(uint8_t cc) { for (int ch = 0; ch < 16; ++ch) send({static_cast<uint8_t>(0xB0 | ch), cc, 0}); }
    void stop() { for (int ch = 0; ch < 16; ++ch) for (uint8_t cc : {64, 66, 123}) send({static_cast<uint8_t>(0xB0 | ch), cc, 0}); }
};

struct Random { uint32_t x; uint32_t next() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; } int below(int n) { return static_cast<int>(next() % static_cast<uint32_t>(n)); } };

static void mip(Rig& r)   // the SP-MIDI message: channels 10, 1, 2, 3, 4 ... each with the voices needed up to it
{
    Bytes m = {0xF0, 0x7F, 0x7F, 0x0B, 0x01, 9, 6, 0, 12, 1, 18, 2, 24, 3, 24, 4, 40, 5, 60, 6, 100, 0xF7};
    r.send(m);
}

// made-up music; interrupt: one All Sound Off or All Notes Off, on one channel or all, about every 40 blocks, notes going on in the same block
static void music(Rig& r, uint32_t seed, int count, int channels, bool sp, bool interrupt)
{
    Random q{seed};
    std::vector<std::pair<int, int>> held;
    for (int ch = 0; ch < channels; ++ch) if (ch != 9) r.send({static_cast<uint8_t>(0xC0 | ch), static_cast<uint8_t>(q.below(128))});
    if (sp) mip(r);
    for (int b = 0; b < count; ++b) {
        if (sp && b % 200 == 150) mip(r);
        if (interrupt && q.below(40) == 0) {
            const uint8_t cc = q.below(2) ? 120 : 123;
            if (q.below(2)) r.all(cc); else r.send({static_cast<uint8_t>(0xB0 | q.below(channels)), cc, 0});
        }
        if (q.below(60) == 0) r.send({static_cast<uint8_t>(0xB0 | q.below(channels)), 64, static_cast<uint8_t>(q.below(2) ? 127 : 0)});
        for (int n = q.below(5); n > 0; --n) {
            const int ch = q.below(3) == 0 && channels > 9 ? 9 : q.below(channels);
            const int note = ch == 9 ? (q.below(2) ? 42 + 2 * q.below(3) : 35 + q.below(46)) : 48 + q.below(14);   // 42, 44, 46: the hi-hats' key group
            r.send({static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(note), static_cast<uint8_t>(1 + q.below(127))});
            held.push_back({ch, note});
        }
        while (held.size() > 24 || (!held.empty() && q.below(4) == 0)) {
            r.send({static_cast<uint8_t>(0x80 | held.front().first), static_cast<uint8_t>(held.front().second), 0});
            held.erase(held.begin());
        }
        r.block();
    }
}

static void same_key(Rig& r, bool sp)   // one key alone, ended by All Notes Off or All Sound Off and pressed again in the same block
{
    if (sp) mip(r);
    for (int ch : {0, 9}) for (uint8_t cc : {120, 123}) for (int before : {1, 2}) for (int after : {1, 2, 3}) {
        const uint8_t note = ch == 9 ? 46 : 60;
        for (int i = 0; i < before; ++i) r.send({static_cast<uint8_t>(0x90 | ch), note, 100});
        r.blocks(5);
        r.send({static_cast<uint8_t>(0xB0 | ch), cc, 0});
        for (int i = 0; i < after; ++i) { r.send({static_cast<uint8_t>(0x90 | ch), note, 100}); if (i == 1) r.block(); }
        if (ch == 9) r.send({0x99, 42, 100});
        r.blocks(20);
        r.all(120);
        r.blocks(4);
    }
}

// notes ended by Stops until Sonivox's count of them stands just under 65,536 (the input follows the count only up to there), then one key
// pressed three times, 200 times over, or the hi-hats open and closed. The number of blocks does not depend on the count.
static void many_stops(Rig& r, bool hats)
{
    auto low = [&] { return relief_counted(r.s.eas_) & 0xFFFF; };
    for (int k = 0; k < 3000; ++k) { for (int n = 0; n < 100 && low() < 65200; ++n) r.send({static_cast<uint8_t>(0x90 | (n & 7)), static_cast<uint8_t>(20 + n), 90}); r.block(); r.all(123); r.blocks(3); }
    for (int k = 0; k < 400; ++k) { if (low() < 65400 || (low() & 1)) r.send({0x90, 70, 90}); r.block(); r.all(123); r.blocks(3); }
    const int start = low();
    for (int k = 0; k < 200; ++k) {
        if (hats) { r.send({0x99, 46, 90}); r.block(); r.send({0x99, 42, 90}); r.blocks(4); }
        else { for (int i = 0; i < 3; ++i) { r.send({0x90, 60, 90}); r.block(); } r.blocks(2); }
        r.all(123); r.blocks(3);
    }
    if (start < 65400 || start > 65500 || low() > 1000) std::printf("RESULT: NOTE many-stops did not pass the 65,536th note (%d to %d)\n", start, low());
}

struct Event { uint64_t tick; double us; Bytes m; uint32_t tempo; };

static std::vector<Event> read_song(const char* path)
{
    const Bytes d = read_whole(path, "a song file is not there");
    if (d.size() < 14 || std::memcmp(d.data(), "MThd", 4) != 0) stop_with("a song file is no MIDI file");
    const int division = d[12] << 8 | d[13];
    if (division == 0 || division & 0x8000) stop_with("a song file's time format is not handled here");
    std::vector<Event> all;
    for (size_t at = 14; at + 8 <= d.size();) {
        const size_t size = static_cast<size_t>(d[at + 4]) << 24 | d[at + 5] << 16 | d[at + 6] << 8 | d[at + 7];
        const bool track = std::memcmp(&d[at], "MTrk", 4) == 0;
        size_t p = at + 8;
        const size_t end = std::min(d.size(), p + size);
        at = p + size;
        if (!track) continue;
        auto number = [&] { uint32_t v = 0; while (p < end) { const uint8_t c = d[p++]; v = v << 7 | (c & 127); if (!(c & 128)) break; } return v; };
        uint64_t tick = 0; uint8_t status = 0;
        while (p < end) {
            tick += number();
            if (p >= end) break;
            if (d[p] == 0xFF) {
                if (p + 2 > end) break;
                const uint8_t kind = d[p + 1]; p += 2;
                const uint32_t n = number();
                if (kind == 0x51 && n == 3 && p + 3 <= end) all.push_back({tick, 0, {}, static_cast<uint32_t>(d[p] << 16 | d[p + 1] << 8 | d[p + 2])});
                p += n;
            } else if (d[p] == 0xF0 || d[p] == 0xF7) {
                const bool whole = d[p] == 0xF0; ++p;
                const uint32_t n = number();
                if (whole && p + n <= end && n > 0 && d[p + n - 1] == 0xF7) { Bytes m = {0xF0}; m.insert(m.end(), &d[p], &d[p] + n); all.push_back({tick, 0, m, 0}); }
                p += n;
            } else {
                if (d[p] & 0x80) status = d[p++];
                const size_t n = (status & 0xE0) == 0xC0 ? 1 : 2;
                if (status < 0x80 || p + n > end) break;
                Bytes m = {status}; m.insert(m.end(), &d[p], &d[p] + n); p += n;
                all.push_back({tick, 0, m, 0});
            }
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const Event& a, const Event& b) { return a.tick < b.tick; });
    double us = 0, per_tick = 500000.0 / division; uint64_t last = 0;
    for (Event& e : all) { us += static_cast<double>(e.tick - last) * per_tick; last = e.tick; e.us = us; if (e.tempo) per_tick = static_cast<double>(e.tempo) / division; }
    return all;
}

static void song(Rig& r, const std::vector<Event>& all)   // its first 40 seconds, interrupted every 300 blocks; Stop; again from the start
{
    for (int turn = 0; turn < 2; ++turn) {
        size_t i = 0;
        const double first = [&] { for (const Event& e : all) if (!e.m.empty() && (e.m[0] & 0xF0) == 0x90) return e.us; return 0.0; }();
        for (int b = 0; b < (turn ? 1500 : 7000); ++b) {
            if (b % 300 == 299) { if (b % 600 == 299) r.all(120); else r.all(123); }
            for (; i < all.size() && all[i].us - first <= b * 5805.0; ++i) if (!all[i].m.empty()) r.send(all[i].m);
            r.block();
        }
        r.stop(); r.blocks(turn ? 200 : 2);
    }
}

static bool is_mip(const Bytes& m) { return m.size() >= 6 && m[0] == 0xF0 && m[1] == 0x7F && m[2] == 0x7F && m[3] == 0x0B && m[4] == 1 && m.back() == 0xF7; }

static int sp_midi_songs(const char* list, int seconds)
{
    const Bytes text = read_whole(list, "the list of songs is not there");
    std::vector<std::string> names(1);
    for (uint8_t c : text) { if (c == '\n') names.emplace_back(); else if (c != '\r') names.back() += static_cast<char>(c); }
    int played = 0, full = 0, different = 0;
    for (const std::string& name : names) {
        if (name.empty()) continue;
        std::FILE* f = std::fopen(name.c_str(), "rb");
        if (!f) { std::printf("NOT READ\t%s\n", name.c_str()); continue; }
        std::fclose(f);
        const std::vector<Event> all = read_song(name.c_str());
        uint32_t most[2] = {0, 0}; uint64_t stolen[2] = {0, 0}; std::vector<int16_t> sound[2];
        for (int completed = 0; completed < 2; ++completed) {
            Rig r({0, 2, SynthSettings::kDefaultVoices, true});
            size_t i = 0;
            const int end = all.empty() ? 0 : static_cast<int>(std::min(all.back().us / 5805.0 + 200, seconds * 1e6 / 5805.0));
            for (int b = 0; b < end; ++b) {
                for (; i < all.size() && all[i].us <= b * 5805.0; ++i) {
                    if (all[i].m.empty()) continue;
                    Bytes m = all[i].m;
                    if (completed && is_mip(m)) {
                        bool named[16] = {};
                        for (size_t k = 5; k + 2 < m.size(); k += 2) named[m[k] & 15] = true;
                        m.pop_back();
                        for (uint8_t ch = 0; ch < 16; ++ch) if (!named[ch]) { m.push_back(ch); m.push_back(127); }
                        m.push_back(0xF7);
                    }
                    r.send(m);
                }
                r.block();
                sound[completed].insert(sound[completed].end(), r.buf, r.buf + 256);
                most[completed] = std::max(most[completed], static_cast<uint32_t>(r.s.stats().voices));
            }
            stolen[completed] = r.s.stats().notes_stolen;
        }
        size_t blocks = 0, first = 0; int peak = 0, loudest = 0;
        for (size_t k = 0; k < sound[0].size(); k += 256) {
            int most_here = 0;
            for (size_t j = k; j < k + 256; ++j) { most_here = std::max(most_here, std::abs(sound[0][j] - sound[1][j])); loudest = std::max(loudest, std::abs(static_cast<int>(sound[0][j]))); }
            if (most_here && !blocks++) first = k / 256;
            peak = std::max(peak, most_here);
        }
        ++played; full += stolen[0] > 0; different += blocks > 0;
        std::printf("%u\t%llu\t%llu\t%zu\t%zu\t%.1f\t%d\t%d\t%s\n", most[0], static_cast<unsigned long long>(stolen[0]), static_cast<unsigned long long>(stolen[1]),
                    blocks, sound[0].size() / 256, static_cast<double>(first) * 5805.0 / 1e6, peak, loudest, name.c_str());
    }
    std::printf("RESULT: MEASURED %d songs, %d reach the voice limit, %d sound different with the messages completed\n", played, full, different);
    return played ? 0 : 2;
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 3 && !std::strcmp(argv[1], "--sp-midi-songs")) return sp_midi_songs(argv[2], argc > 3 ? std::max(1, std::atoi(argv[3])) : 600);
    if (argc >= 4 && !std::strcmp(argv[1], "--timed")) { g_voice_ns = std::atof(argv[2]); if (g_voice_ns <= 0) stop_with("--timed needs a cost above 0"); argv += 2; argc -= 2; }
    if (argc < 2) stop_with("usage: midibn-sound-compare <result file> [song.mid ...]");
    std::vector<std::vector<Event>> songs;
    int first = 2;
    if (argc >= 4 && !std::strcmp(argv[2], "--soundfont")) { g_soundfont = read_whole(argv[3], "the soundfont is not there"); if (g_soundfont.empty()) stop_with("the soundfont is empty"); first = 4; }
    for (int i = first; i < argc; ++i) songs.push_back(read_song(argv[i]));
    std::FILE* out = std::fopen(argv[1], "wb");
    if (!out) stop_with("the result file cannot be written");
    int cases = 0;
    auto run = [&](const std::string& name, const Setting& t, const auto& play) {
        Rig r(t);
        play(r);
        if (g_voice_ns > 0) std::printf("  %s rule=%d limit=%d: behind in %d of %zu blocks, %llu voices cut\n", name.c_str(), t.rule, t.limit, r.behind, r.sums.size(), static_cast<unsigned long long>(r.s.stats().notes_stolen));
        std::fprintf(out, "%s rule=%d per_key=%d limit=%d stop=%s\t%zu\t", name.c_str(), t.rule, t.per_key, t.limit, t.cut ? "cut" : "fade", r.loud);
        for (uint32_t h : r.sums) std::fprintf(out, "%08x", h);
        std::fprintf(out, "\n");
        ++cases;
    };
    if (g_voice_ns > 0) for (int rule = 0; rule < 4; ++rule) for (int limit : {64, 512}) {
        const Setting t{rule, 2, limit, true};
        run("music1", t, [&](Rig& r) { music(r, 7919, 1500, 16, false, true); });
        for (size_t n = 0; n < songs.size(); ++n) run("song" + std::to_string(n + 1), t, [&](Rig& r) { song(r, songs[n]); });
    }
    else for (int rule = 0; rule < 4; ++rule) for (int per_key : {1, 2}) for (int cut = 1; cut >= 0; --cut) {
        for (int limit : {16, 64, 512}) {
            const Setting t{rule, per_key, limit, cut != 0};
            for (uint32_t seed = 1; seed <= 3; ++seed) {
                run("music" + std::to_string(seed), t, [&](Rig& r) { music(r, seed * 7919, 1500, 16, false, true); r.stop(); r.blocks(1); music(r, seed * 104729, 500, 16, false, true); });
                run("spmidi" + std::to_string(seed), t, [&](Rig& r) { music(r, seed * 7919, 1500, 16, true, true); r.stop(); r.blocks(1); music(r, seed * 104729, 500, 16, true, true); });
            }
            run("music-without-interruption", t, [&](Rig& r) { music(r, 31, 1500, 16, false, false); });
            run("one-channel", t, [&](Rig& r) { music(r, 5, 1500, 1, false, true); });
            run("same-key", t, [&](Rig& r) { same_key(r, false); });
            run("same-key-spmidi", t, [&](Rig& r) { same_key(r, true); });
        }
        if (cut) run("many-stops-key", {rule, per_key, 512, true}, [](Rig& r) { many_stops(r, false); });
        if (cut) run("many-stops-hihat", {rule, per_key, 512, true}, [](Rig& r) { many_stops(r, true); });
    }
    for (size_t n = 0; g_voice_ns <= 0 && n < songs.size(); ++n) for (int rule = 0; rule < 4; ++rule) for (int per_key : {1, 2}) for (int limit : {24, 512})
        run("song" + std::to_string(n + 1), {rule, per_key, limit, true}, [&](Rig& r) { song(r, songs[n]); });
    if (std::fclose(out) != 0) stop_with("the result file could not be finished");
    std::printf("RESULT: WRITTEN %d cases\n", cases);
    return 0;
}
