// MIDI files that hold several separate songs (format 2). The main check: a song of such a file loads exactly
// (song_checksum: every event, time, name, count and index) as an ordinary file holding only that track does, so nothing
// of the other songs is in it. Every file is made here; nothing is read from outside but the temporary files it writes.
// Exit code 0 when every check passes.
#include "midibn/app/player_controller.h"
#include "midibn/midi_loader.h"
#include "midibn/zip_archive.h"
#include "../tools/song_checksum.h"
#ifdef _WIN32
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace midibn;

namespace {

using Bytes = std::vector<uint8_t>;
int g_checks = 0, g_failures = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
Bytes text(const std::string& s) { return Bytes(s.begin(), s.end()); }
Bytes be(uint32_t v, int n)
{
    Bytes b;
    for (int i = n - 1; i >= 0; --i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
    return b;
}
Bytes le(uint32_t v, int n) { Bytes b = be(v, n); std::reverse(b.begin(), b.end()); return b; }
Bytes header(int format, int tracks, int division = 480)
{ return text("MThd") + be(6, 4) + be(static_cast<uint32_t>(format), 2) + be(static_cast<uint32_t>(tracks), 2) + be(static_cast<uint32_t>(division), 2); }
Bytes chunk(const Bytes& data, int64_t stated = -1)
{ return text("MTrk") + be(static_cast<uint32_t>(stated < 0 ? static_cast<int64_t>(data.size()) : stated), 4) + data; }

const Bytes kEnd = { 0, 0xFF, 0x2F, 0 };
Bytes name(const std::string& s) { return Bytes{ 0, 0xFF, 3, static_cast<uint8_t>(s.size()) } + text(s); }
Bytes tempo(int us) { return Bytes{ 0, 0xFF, 0x51, 3 } + be(static_cast<uint32_t>(us), 3); }
Bytes notes(int count, int key, int channel)   // each half a quarter long (240 ticks)
{
    Bytes b;
    for (int i = 0; i < count; ++i)
        for (const int v : { 0, 0x90 | channel, key, 100, 0x81, 0x70, 0x80 | channel, key, 0 }) b.push_back(static_cast<uint8_t>(v));
    return b;
}

class Memory : public platform::ByteSource {
public:
    explicit Memory(Bytes b) : bytes_(std::move(b)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size()) return 0;
        const size_t n = std::min(count, bytes_.size() - static_cast<size_t>(offset));
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }

private:
    Bytes bytes_;
};

struct Run {
    LoadFlowResult result = LoadFlowResult::Failed;
    Song song;
    LoadError error;
    bool ok() const { return result == LoadFlowResult::Loaded; }
};

Run flow(const Bytes& file, int sequence = -1, const std::function<void(LoadFlowOptions&)>& change = nullptr)
{
    Run r;
    Memory source(file);
    LoadFlowOptions options;
    options.collect_tempo_map = true;
    options.sequence = sequence;
    if (change) change(options);
    r.result = load_with_preflight(source, static_cast<int>(sizeof(void*)), options, r.song, r.error);
    return r;
}

// The same music and the same tempo map.
bool same_music(const Song& a, const Song& b)
{
    if (song_checksum(a) != song_checksum(b) || a.tempo_map.size() != b.tempo_map.size() || a.division != b.division ||
        a.track_count != b.track_count) return false;
    for (size_t i = 0; i < a.tempo_map.size(); ++i)
        if (a.tempo_map[i].tick != b.tempo_map[i].tick || a.tempo_map[i].time_us != b.tempo_map[i].time_us ||
            a.tempo_map[i].microseconds_per_quarter != b.tempo_map[i].microseconds_per_quarter) return false;
    return true;
}

// Song `sequence` of `file` is what an ordinary file with only `track` in it is.
void check_alone(const Bytes& file, int sequence, const Bytes& track, const std::string& what)
{
    const Run ours = flow(file, sequence), alone = flow(header(0, 1) + chunk(track));
    check(alone.ok(), what + ": the track alone loads");
    check(ours.ok() && same_music(ours.song, alone.song), what + ": exactly the track alone " + ours.error.message);
    check(ours.song.format == 2 && ours.song.track_count == 1 && ours.song.file_size == static_cast<int64_t>(file.size()),
        what + ": format 2, one track, the file's own size");
    // The plain loader (tools) and the inspection agree with the player's flow.
    Memory source(file);
    LoadOptions options;
    options.sequence = sequence;
    options.collect_tempo_map = true;
    Song song;
    LoadError error;
    check(load_song(source, options, song, error) && same_music(song, alone.song), what + ": load_song too");
    PreflightCounts counts, reference;
    check(preflight_scan(source, counts, error, nullptr, &options) && counts.format == 2 && counts.track_count == 1 &&
        counts.note_ons == alone.song.note_count && counts.dispatchable_events == alone.song.store.count() &&
        preflight_scan_reference(source, reference, error, nullptr, &options) && reference.note_ons == counts.note_ons,
        what + ": the inspection counts that song");
    const Run forced = flow(file, sequence, [](LoadFlowOptions& o) { o.force_preflight = true; });
    check(forced.ok() && same_music(forced.song, alone.song), what + ": with the big-file inspection too");
}

std::string narrow(const std::u16string& s)
{
    std::string out;
    for (const char16_t c : s) out.push_back(static_cast<char>(c));
    return out;
}

const Bytes kSlow = name("Slow one") + tempo(1000000) + notes(4, 60, 0) + kEnd;              // 4 x 0.5 s = 2 s
const Bytes kFast = name("Fast one") + tempo(250000) + Bytes{ 0, 0xC1, 40 } + notes(12, 72, 1) + kEnd;   // 12 x 0.125 s = 1.5 s
const Bytes kPlain = notes(2, 50, 2) + kEnd;                                                // default tempo: 2 x 0.25 s
const Bytes kSilent = name("Only a tempo") + tempo(100000) + Bytes{ 0, 0xB0, 7, 10, 0, 0x90, 60, 0 } + kEnd;   // no note

void test_songs()
{
    const Bytes one = header(2, 1) + chunk(kSlow);
    check_alone(one, -1, kSlow, "one song");
    check(flow(one).song.sequences.empty() && flow(one).song.sequence_index == -1, "one song: nothing to choose");

    const Bytes two = header(2, 2) + chunk(kSlow) + chunk(kFast);
    check_alone(two, -1, kSlow, "two songs, no choice: the first");
    check_alone(two, 0, kSlow, "two songs: the first");
    check_alone(two, 1, kFast, "two songs: the second");
    check_alone(two, 2, kSlow, "two songs: a place it does not have gives the first");
    const Run first = flow(two), second = flow(two, 1);
    check(first.song.duration_us == 2000000 && second.song.duration_us == 1500000, "two songs: each at its own tempo from the start");
    check(second.song.sequence_index == 1 && second.song.sequences.size() == 2 && narrow(second.song.sequences[0].name) == "Slow one" &&
        narrow(second.song.sequences[1].name) == "Fast one" && second.song.sequences[1].notes == 12, "two songs: the list with names and notes");
    check(!first.song.repairs.any(), "two songs: no repairs");

    const Bytes three = header(2, 3) + chunk(kFast) + chunk(kPlain) + chunk(kSlow);
    check_alone(three, 0, kFast, "three songs: 1");
    check_alone(three, 1, kPlain, "three songs: 2 (the default tempo, not the one before it)");
    check_alone(three, 2, kSlow, "three songs: 3");
    check(flow(three, 1).song.duration_us == 500000 && flow(three).song.sequences[1].name.empty(), "three songs: the unnamed one has no name");

    const Bytes empty = header(2, 3) + chunk(kSilent) + chunk(kFast) + chunk(kPlain);
    check_alone(empty, -1, kFast, "an empty first song: the first with notes opens");
    check(flow(empty).song.sequences.size() == 2 && flow(empty, 1).song.note_count == 2, "an empty first song: not in the list");
    const Bytes single = header(2, 2) + chunk(kSilent) + chunk(kFast);
    check_alone(single, -1, kFast, "one song with notes among two");
    check(flow(single).song.sequences.empty(), "one song with notes among two: nothing to choose");
    const Run none = flow(header(2, 2) + chunk(kSilent) + chunk(kSilent));
    check(none.ok() && none.song.note_count == 0 && none.song.sequences.empty(), "no notes anywhere: opens with nothing to play");

    Bytes many = header(2, 300);   // more songs than one byte counts
    for (int i = 0; i < 300; ++i) many = many + chunk(name("n" + std::to_string(i)) + notes(1 + i % 5, 60, 0) + kEnd);
    check(flow(many).song.sequences.size() == 300 && flow(many, 299).song.note_count == 5 && narrow(flow(many, 299).song.tracks[0].name) == "n299",
        "300 songs: the last one loads");
    const Bytes late = Bytes{ 0, 0xF0, 3, 1, 2, 0xF7, 0, 0xC0, 5, 0, 0xB0, 7, 90, 0, 8, 90 } + name("After a setup") + notes(1, 60, 0) + kEnd;
    check(narrow(flow(header(2, 2) + chunk(kSlow) + chunk(late)).song.sequences[1].name) == "After a setup", "a name after set-up messages is found");
}

void test_wrapped_and_damaged()
{
    const Bytes two = header(2, 2) + chunk(kSlow) + chunk(kFast);
    const Bytes riff = text("RIFF") + le(static_cast<uint32_t>(two.size() + (two.size() & 1) + 12), 4) + text("RMID") + text("data") +
        le(static_cast<uint32_t>(two.size()), 4) + two + Bytes(two.size() & 1, 0);
    check_alone(riff, 1, kFast, "RIFF wrapper");

    auto repaired = [](const Bytes& file, int sequence, const Bytes& track, const std::string& what, const std::function<bool(const LoadRepairs&)>& note) {
        const Run ours = flow(file, sequence), alone = flow(header(0, 1) + chunk(track));
        check(ours.ok() && ours.song.note_count == alone.song.note_count && ours.song.duration_us == alone.song.duration_us &&
            ours.song.store.count() == alone.song.store.count(), what + ": the song is whole " + ours.error.message);
        check(note(ours.song.repairs), what + ": the repair is reported");
    };
    repaired(Bytes(128, 1) + two, 1, kFast, "bytes before the header", [](const LoadRepairs& r) { return r.leading_bytes; });
    repaired(header(2, 2) + chunk(kSlow) + text("XYZa") + be(3, 4) + Bytes{ 1, 2, 3 } + chunk(kFast), 1, kFast, "an unknown section between songs",
        [](const LoadRepairs& r) { return r.unknown_chunks == 1; });
    repaired(header(2, 5) + chunk(kSlow) + chunk(kFast), 1, kFast, "fewer songs than the header names", [](const LoadRepairs& r) { return r.missing_tracks == 3; });
    repaired(header(2, 2) + chunk(kSlow, 9) + chunk(kFast), 0, kSlow, "a length too short: the song itself", [](const LoadRepairs& r) { return r.lengths_corrected == 1; });
    repaired(header(2, 2) + chunk(kSlow, 9) + chunk(kFast), 1, kFast, "a length too short: the next song", [](const LoadRepairs& r) { return r.lengths_corrected == 1; });
    repaired(header(2, 2) + chunk(kSlow, 60) + chunk(kFast), 1, kFast, "a length into the next song", [](const LoadRepairs& r) { return r.lengths_corrected == 1; });
    repaired(header(2, 2) + chunk(kSlow, 1000000) + chunk(kFast), 1, kFast, "a length past the file's end", [](const LoadRepairs& r) { return r.lengths_corrected == 1; });

    Bytes badTrack = kSlow;
    badTrack[badTrack.size() - 12] = 0xF9;   // an unknown message in the last note
    const Run bad = flow(header(2, 2) + chunk(badTrack) + chunk(kFast));
    check(bad.ok() && bad.song.repairs.any(), "a damaged song still opens up to its damage");
    const Run other = flow(header(2, 2) + chunk(badTrack) + chunk(kFast), 1), fast = flow(header(0, 1) + chunk(kFast));
    check(other.ok() && same_music(other.song, fast.song), "its sound neighbour is untouched by it");
    set_cut_tracks_at_damage(false);
    const Run left = flow(header(2, 2) + chunk(badTrack) + chunk(kFast)), refused = flow(header(2, 1) + chunk(badTrack));
    set_cut_tracks_at_damage(true);
    check(left.ok() && left.song.note_count == 12 && left.song.repairs.missing_tracks == 1, "a song damaged beyond repair is left out, the other opens");
    check(!refused.ok() && !refused.error.message.empty() && refused.error.message.find("ormat 2") == std::string::npos,
        "the only song damaged beyond repair: refused in the usual words");

    // As a text copy: 0D before every 0A (the songs hold 0A as a note and in a length).
    const Bytes ten = name("Ten") + notes(3, 10, 0) + Bytes{ 0, 0xB0, 10, 10 } + kEnd;
    const Bytes clean = header(2, 2) + chunk(ten) + chunk(kFast);
    Bytes copied;
    for (const uint8_t b : clean) { if (b == 0x0A) copied.push_back(0x0D); copied.push_back(b); }
    repaired(copied, 0, ten, "a file copied as text: first song", [](const LoadRepairs& r) { return r.spare_bytes == 8; });
    repaired(copied, 1, kFast, "a file copied as text: second song", [](const LoadRepairs& r) { return r.spare_bytes == 8; });

    auto message = [](const Bytes& file) { const Run r = flow(file); return r.ok() ? std::string("loaded") : r.error.message; };
    check(message(header(2, 2, 0xE728) + chunk(kSlow) + chunk(kFast)).find("SMPTE") == 0, "SMPTE timing: refused as in other files");
    check(message(header(2, 1, 0) + chunk(kSlow)).find("zero ticks") != std::string::npos, "no ticks per quarter: refused as in other files");
    check(message(header(2, 0)).find("no tracks") != std::string::npos && message(header(2, 2)).find("no tracks") != std::string::npos, "no tracks: refused as in other files");
    check(message(header(2, 1) + Bytes(30, 0x55)) == "Expected MIDI chunk MTrk.", "no track where one should be: refused as in other files");

    // Cut at every byte, and every byte damaged in turn: an answer each time, never a crash; a song kept is never longer.
    int opened = 0, odd = 0;
    for (size_t n = 0; n <= two.size(); ++n)
        for (int s = 0; s < 2; ++s) {
            const Run r = flow(Bytes(two.begin(), two.begin() + static_cast<std::ptrdiff_t>(n)), s);
            if (r.ok()) { ++opened; if (r.song.note_count > 12 || r.song.track_count != 1) ++odd; }
            else if (r.error.message.empty() || r.error.message.find("Format 2") == 0) ++odd;
        }
    check(opened > 100 && odd == 0, "cut at every byte: opens what is there or says why not");
    for (size_t n = 0; n < two.size(); ++n)
        for (const int flip : { 0xFF, 0x80, 0x01 }) {
            Bytes b = two;
            b[n] = static_cast<uint8_t>(b[n] ^ flip);
            const Run r = flow(b, 1);
            if (!r.ok() && (r.error.message.empty() || r.error.message.find("Format 2") == 0)) ++odd;
        }
    check(odd == 0, "every byte damaged in turn: opens or says why not");
}

struct CancelAfter : public LoadMonitor {
    int left;
    explicit CancelAfter(int n) : left(n) {}
    void progress(const LoadProgress&) override {}
    bool cancellation_requested() override { return left-- <= 0; }
};

void test_partial_and_cancel()
{
    const Bytes two = header(2, 2) + chunk(kSlow) + chunk(kFast);
    const auto cut = [](LoadFlowOptions& o) { o.cut_tick = 700; };
    const Run part = flow(two, 1, cut), alone = flow(header(0, 1) + chunk(kFast), -1, cut);
    check(part.ok() && part.song.partial && same_music(part.song, alone.song), "the first part of a song (32-bit players)");
    // Memory that the inspection says is too little: the flow cuts at once, as for other files.
    Bytes longer = tempo(300000);
    longer = longer + notes(1500000, 60, 0) + kEnd;
    const Bytes big = header(2, 2) + chunk(kSlow) + chunk(longer), small = header(2, 2) + chunk(kSlow) + chunk(notes(20000, 60, 0) + kEnd);
    PreflightCounts counts;
    LoadError problem;
    Memory lone(header(0, 1) + chunk(longer));
    check(preflight_scan(lone, counts, problem), "too little memory: the inspection");
    const int64_t below = preflight_estimate(counts, static_cast<int>(sizeof(void*))).peak_low - 1;   // just under the lowest estimate
    const auto little = [below](LoadFlowOptions& o) { o.force_preflight = true; o.partial_load = true; o.free_memory = [below] { return below; }; };
    const Run some = flow(big, 1, little), someAlone = flow(header(0, 1) + chunk(longer), -1, little);
    check(some.result == someAlone.result && some.song.partial == someAlone.song.partial && some.song.store.count() == someAlone.song.store.count(),
        "too little memory: the same answer as for the track alone");
    check(someAlone.ok() && someAlone.song.partial, "too little memory: that case does cut the song");
    int cancelled = 0, loaded = 0, other = 0;
    for (int n = 0; n < 400; ++n) {
        CancelAfter monitor(n);
        const Run r = flow(small, 1, [&](LoadFlowOptions& o) { o.monitor = &monitor; });
        if (r.ok()) ++loaded; else if (is_cancellation(r.error)) ++cancelled; else ++other;
    }
    check(cancelled > 20 && loaded > 0 && other == 0, "cancelled at every point: always reported as cancelled");
    const Run declined = flow(two, 1, [](LoadFlowOptions& o) { o.force_preflight = o.force_warning = true; });
    check(declined.result == LoadFlowResult::Declined, "the large-file question: no is no");
}

Bytes zip_of(const std::vector<std::pair<std::string, Bytes>>& members)
{
    Bytes z, cd;
    for (const auto& m : members) {   // stored entries
        const uint32_t crc = zip::crc32_update(0, m.second.data(), m.second.size()), size = static_cast<uint32_t>(m.second.size());
        const Bytes sizes = le(crc, 4) + le(size, 4) + le(size, 4) + le(static_cast<uint32_t>(m.first.size()), 2) + le(0, 2);
        cd = cd + le(0x02014b50, 4) + le(20, 2) + le(10, 2) + le(0, 4) + le(0, 2) + le(0x21, 2) + sizes + le(0, 2) + le(0, 4) + le(0, 4) +
            le(static_cast<uint32_t>(z.size()), 4) + text(m.first);
        z = z + le(0x04034b50, 4) + le(10, 2) + le(0, 4) + le(0, 2) + le(0x21, 2) + sizes + text(m.first) + m.second;
    }
    const uint32_t start = static_cast<uint32_t>(z.size()), n = static_cast<uint32_t>(members.size());
    return z + cd + le(0x06054b50, 4) + le(0, 4) + le(n, 2) + le(n, 2) + le(static_cast<uint32_t>(cd.size()), 4) + le(start, 4) + le(0, 2);
}

// --write <folder>: the song files with which the Linux and Android players' own menus are checked (tools/linux-check.sh).
int write_files(const std::string& folder)
{
    const Bytes two = header(2, 2) + chunk(kSlow) + chunk(kFast), plain = header(1, 1) + chunk(kPlain);
    std::vector<std::pair<std::string, Bytes>> many;
    for (int i = 1; i <= 1200; ++i) {
        char number[16];
        std::snprintf(number, sizeof(number), "%04d", i);
        many.push_back({ "Collection of evening pieces/Volume " + std::to_string((i + 99) / 100) + "/" + number + " A rather long name for a song, as collections from the web often have.mid",
                         i == 700 ? header(1, 1) + chunk(kSlow) : plain });   // the largest, so the one that opens
    }
    const std::string longName = "A song with a name as long as a whole line of text, so long that it does not fit in a narrow window or on a phone";
    const std::pair<const char*, Bytes> files[] = {
        { "plain.mid", plain }, { "one.mid", header(2, 1) + chunk(kSlow) }, { "two.mid", two },
        { "names.mid", header(2, 5) + chunk(kPlain) + chunk(name("Same") + notes(1, 60, 0) + kEnd) + chunk(name("Same") + notes(2, 60, 0) + kEnd) +
              chunk(name("Rock_& Roll") + notes(3, 60, 0) + kEnd) + chunk(name(longName) + notes(3, 60, 0) + kEnd) },
        { "one.zip", zip_of({ { "folder/pair.mid", two } }) },
        { "two.zip", zip_of({ { "a.mid", plain }, { "folder/pair.mid", two }, { "z.mid", plain } }) }, { "many.zip", zip_of(many) } };
    for (const auto& f : files) {
        std::ofstream out(folder + "/" + f.first, std::ios::binary);
        out.write(reinterpret_cast<const char*>(f.second.data()), static_cast<std::streamsize>(f.second.size()));
        out.close();
        if (!out) { std::printf("ERROR cannot write %s/%s\n", folder.c_str(), f.first); return 2; }
        std::printf("wrote %s\n", f.first);
    }
    return 0;
}

void test_menu_names()
{
    typedef std::vector<std::string> Names;
    const std::string dots = "\xE2\x80\xA6", a50(50, 'a'), b50(50, 'b'), umlaut = "\xC3\xBC";
    const auto is = [](const Names& labels, const Names& want, const std::string& what) {
        const Names got = app::song_menu_names(labels);
        std::string all;
        for (const std::string& s : got) all += "|" + s;
        check(got == want, "menu names: " + what + ": got " + all);
    };
    is({}, {}, "none");
    is({ "One", "Two\tand\nthree", std::string(80, 'x') }, { "One", "Two and three", std::string(80, 'x') }, "short ones stay, a tab becomes a space");
    is({ a50 + b50, "One" }, { std::string(40, 'a') + dots + std::string(39, 'b'), "One" }, "a long one is shortened in the middle");
    std::string wide;
    for (int i = 0; i < 81; ++i) wide += umlaut;
    std::string cut;
    for (int i = 0; i < 40; ++i) cut += umlaut;
    is({ wide }, { cut + dots + cut.substr(0, 78) }, "characters of two bytes are counted once and never cut");
    is({ a50 + "1" + b50, a50 + "2" + b50 }, { std::string(26, 'a') + dots + "aaaaaa1" + std::string(19, 'b') + dots + std::string(26, 'b'),
        std::string(26, 'a') + dots + "aaaaaa2" + std::string(19, 'b') + dots + std::string(26, 'b') }, "the part in which two differ is kept");
    is({ a50 + "1" + b50, a50 + "1" + b50 }, { std::string(40, 'a') + dots + std::string(39, 'b'), std::string(40, 'a') + dots + std::string(39, 'b') }, "names that are the same in full stay the same");
    is({ std::string(100, 'a'), std::string(120, 'a') }, { std::string(35, 'a') + dots + std::string(35, 'a') + " (song 1)",
        std::string(35, 'a') + dots + std::string(35, 'a') + " (song 2)" }, "names that differ only in length are numbered");
    Names many, deep;
    for (int i = 0; i < 1200; ++i) many.push_back("Collection/" + a50 + std::to_string(i) + " " + b50);
    for (int i = 0; i < 60; ++i) deep.push_back(a50 + std::string(static_cast<size_t>(i * 5), 'c') + "d" + std::string(static_cast<size_t>(300 - i * 5), 'c') + b50);
    for (const Names& list : { many, deep }) {
        Names got = app::song_menu_names(list);
        size_t longest = 0;
        for (const std::string& s : got) longest = std::max(longest, s.size());
        std::sort(got.begin(), got.end());
        check(std::adjacent_find(got.begin(), got.end()) == got.end() && longest <= 84, "menu names: all of " + std::to_string(list.size()) + " different, the longest " + std::to_string(longest) + " bytes");
    }
}

#ifdef _WIN32
struct File {
    std::string path;
    File(const std::string& name, const Bytes& bytes)
    {
        const char* t = std::getenv("TEMP");
        path = std::string(t ? t : ".") + "\\midibn-format2-" + name;
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    ~File() { std::remove(path.c_str()); }
};

struct Player {
    win32::Win32FileSystem files;
    std::unique_ptr<app::PlayerController> c;
    Player()
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
        const auto out = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<platform::RecordingMidiOutput>()); };
        env.create_winmm = env.create_kdmapi = env.create_winmm_direct = out;
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [] {};
        c.reset(new app::PlayerController(env));
    }
    bool wait()
    {
        for (int i = 0; i < 4000; ++i) {
            c->pump();
            if (!c->loading()) return c->has_song();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }
    std::string list() const   // "title|*first|second"
    {
        std::string s = c->listed_songs().empty() ? std::string() : c->listed_songs_title();
        for (size_t i = 0; i < c->listed_songs().size(); ++i)
            s += std::string("|") + (static_cast<int>(i) == c->listed_song_index() ? "*" : "") + c->listed_songs()[i].label;
        return s;
    }
    std::string shown() { return c->view().file_text; }
    int64_t length() { return static_cast<int64_t>(c->view().duration_us); }
};

void expect(const std::string& got, const std::string& want, const std::string& what)
{ check(got == want, what + ": got \"" + got + "\", wanted \"" + want + "\""); }

void test_player()
{
    const Bytes two = header(2, 2) + chunk(kSlow) + chunk(kFast), plain = header(1, 1) + chunk(kPlain);
    const File one("one.mid", header(2, 1) + chunk(kSlow)), both("two.mid", two), ordinary("plain.mid", plain),
        names("names.mid", header(2, 4) + chunk(kPlain) + chunk(name("Same") + notes(1, 60, 0) + kEnd) + chunk(name("Same") + notes(2, 60, 0) + kEnd) +
            chunk(name("Song 1") + notes(3, 60, 0) + kEnd)),
        zipOne("one.zip", zip_of({ { "folder/pair.mid", two } })),
        zipTwo("two.zip", zip_of({ { "a.mid", plain }, { "folder/pair.mid", two }, { "z.mid", plain } }));
    Player p;
    p.c->open_file(one.path);
    check(p.wait() && p.length() == 2000000, "player: a file with one song opens");
    expect(p.list(), "", "player: a file with one song has no list");
    expect(p.shown(), "midibn-format2-one.mid", "player: and shows only its name");

    p.c->open_file(both.path);
    check(p.wait() && p.length() == 2000000, "player: the first of two songs opens");
    expect(p.list(), "Songs in this file|*Slow one|Fast one", "player: the list of two songs");
    expect(p.shown(), "Slow one (in midibn-format2-two.mid)", "player: the song and the file are named");
    p.c->open_listed_song(2);
    p.c->open_listed_song(-1);
    check(!p.c->loading() && p.c->listed_song_index() == 0, "player: a place outside the list does nothing");
    p.c->open_listed_song(1);
    check(p.wait() && p.length() == 1500000 && p.c->song_path() == both.path, "player: the second song opens from the list");
    expect(p.list(), "Songs in this file|Slow one|*Fast one", "player: the tick moves");
    check(p.c->view().file_tooltip.find("Fast one (song 2 of 2 in this file)") != std::string::npos, "player: the tooltip says which");
    p.c->open_file(names.path);
    p.wait();
    expect(p.list(), "Songs in this file|*Song 1|Same (song 2)|Same (song 3)|Song 1 (song 4)", "player: no name, and names that several share");

    p.c->open_file(ordinary.path);
    p.wait();
    expect(p.list(), "", "player: an ordinary file clears the list");
    expect(p.shown(), "midibn-format2-plain.mid", "player: an ordinary file shows its name");

    p.c->open_file(zipOne.path);
    check(p.wait() && p.length() == 2000000, "player: in a zip");
    expect(p.list(), "Songs in this file|*Slow one|Fast one", "player: a zip with one MIDI file: that file's songs");
    p.c->open_listed_song(1);
    check(p.wait() && p.length() == 1500000, "player: the second song in the zip opens");
    expect(p.shown(), "Fast one (in pair.mid in midibn-format2-one.zip)", "player: song, file and zip are named");

    p.c->open_file(zipTwo.path);
    p.wait();
    const std::string zipList = "Songs in this zip|a.mid  (1 KB)|";
    expect(p.list(), zipList + "*folder/pair.mid: Slow one|folder/pair.mid: Fast one|z.mid  (1 KB)", "player: a zip with several MIDI files");
    p.c->open_listed_song(2);
    check(p.wait() && p.length() == 1500000, "player: a song of a file in a zip with several");
    p.c->open_listed_song(3);
    check(p.wait() && p.length() == 500000, "player: another file of that zip");
    expect(p.list(), zipList + "folder/pair.mid  (1 KB)|*z.mid  (1 KB)", "player: the file with two songs is one line again");
    p.c->open_listed_song(1);
    check(p.wait() && p.length() == 2000000 && p.c->listed_song_index() == 1, "player: and opens its first song");
}
#endif

#ifdef _WIN32
// --list <file of paths, UTF-8>: for each MIDI file, every song it offers, for comparison with an independent reader
// (v2/tools/format2/f2read.js). Reads only. Lines: S, path, song, songs, notes, length in microseconds, repaired, name.
int list_files(const std::string& listPath)
{
    std::ifstream in(listPath, std::ios::binary);
    if (!in) { std::printf("ERROR cannot read %s\n", listPath.c_str()); return 2; }
    win32::Win32FileSystem files;
    std::string path;
    while (std::getline(in, path)) {
        while (!path.empty() && path.back() == '\r') path.pop_back();
        if (path.empty()) continue;
        for (int i = 0, songs = 1; i < songs; ++i) {
            std::string problem;
            const std::unique_ptr<platform::ByteSource> source = files.open_read(path, problem);
            Song song;
            LoadError error;
            LoadFlowOptions options;
            options.sequence = i;
            if (!source || load_with_preflight(*source, static_cast<int>(sizeof(void*)), options, song, error) != LoadFlowResult::Loaded) {
                std::printf("E\t%s\t%s\n", path.c_str(), source ? error.message.c_str() : problem.c_str());
                break;
            }
            songs = std::max(1, static_cast<int>(song.sequences.size()));
            std::string label;
            for (const char16_t c : song.tracks[0].name) label.push_back(c < 0x7F ? static_cast<char>(c) : '?');
            std::printf("S\t%s\t%d\t%d\t%lld\t%lld\t%d\t%s\n", path.c_str(), i, songs, static_cast<long long>(song.note_count),
                static_cast<long long>(song.duration_us), song.repairs.any() ? 1 : 0, label.c_str());
        }
    }
    return 0;
}
#endif

} // namespace

int main(int argc, char** argv)
{
#ifdef _WIN32
    if (argc == 3 && std::string(argv[1]) == "--list") return list_files(argv[2]);
#endif
    if (argc == 3 && std::string(argv[1]) == "--write") return write_files(argv[2]);
    if (argc > 1) { std::printf("ERROR usage: midibn-format2-tests [--list <file of paths> (Windows) | --write <folder>]\n"); return 2; }
    test_songs();
    test_wrapped_and_damaged();
    test_partial_and_cancel();
    test_menu_names();
#ifdef _WIN32
    test_player();
#else
    std::printf("the player's song list: not run here (Linux: the player's own menu, tools/linux-check.sh gtk; Android: checked in the app)\n");
#endif
    std::printf("format2: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
