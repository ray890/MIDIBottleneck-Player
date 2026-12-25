// what a routed song plays, note by note, against what the song itself plays. No arguments.
//   first notes   two parts that start at the same moment and may share a channel exactly: each first note keeps its instrument
//   note-offs     a note-off that stands in another track than its note still ends the note
//   resets        after a GM, GS or XG reset message in the middle of a song the instruments are sent again
//   bank          a bank number without a Program Change behind it changes nothing, as in the song
//   speed         a long note under many short ones does not make the plan scan every short note for every event
//   plain words   a part that shares a channel exactly and keeps its instrument is not shown as playing another one
#include "midibn/app/routing_dialog_model.h"
#include "midibn/app/routing_plain_view.h"
#include "midibn/midi_loader.h"
#include "midibn/routing/track_routing.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace midibn;
using namespace midibn::routing;

namespace {

int g_checks = 0, g_failures = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

typedef std::vector<uint8_t> Bytes;

class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(const Bytes& b) : bytes(b) {}
    int64_t size() const override { return static_cast<int64_t>(bytes.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size()) return 0;
        const size_t n = std::min(count, bytes.size() - static_cast<size_t>(offset));
        std::memcpy(buffer, bytes.data() + offset, n);
        return n;
    }
    Bytes bytes;
};

// One track: events at absolute ticks, in the order they are added.
struct Track {
    Bytes data;
    uint32_t last = 0;
    Track& at(uint32_t tick, std::initializer_list<int> message)
    {
        uint32_t delta = tick - last;
        last = tick;
        uint8_t buffer[5];
        int n = 0;
        do { buffer[n++] = static_cast<uint8_t>(delta & 0x7F); delta >>= 7; } while (delta);
        while (n > 0) { --n; data.push_back(static_cast<uint8_t>(buffer[n] | (n ? 0x80 : 0))); }
        for (int b : message) data.push_back(static_cast<uint8_t>(b));
        return *this;
    }
};

struct Loaded {
    Song song;
    RoutingSong routing;
};

bool load(std::vector<Track> tracks, Loaded& out)
{
    Bytes file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, static_cast<uint8_t>(tracks.size()), 1, 0xE0 };
    for (Track& t : tracks) {
        t.at(t.last, { 0xFF, 0x2F, 0 });
        const char head[] = "MTrk";
        file.insert(file.end(), head, head + 4);
        for (int s = 24; s >= 0; s -= 8) file.push_back(static_cast<uint8_t>(t.data.size() >> s));
        file.insert(file.end(), t.data.begin(), t.data.end());
    }
    MemorySource source(file);
    LoadError error;
    if (!load_song(source, LoadOptions(), out.song, error)) { std::printf("ERROR: the made-up song was refused: %s\n", error.message.c_str()); return false; }
    out.routing.events = models::EventSource(&out.song.store);
    out.routing.track_count = out.song.track_count;
    out.routing.duration_us = out.song.duration_us;
    out.routing.tracks = &out.song.tracks;
    out.routing.identity = &out.song;
    return true;
}

// What a receiver plays: "bank/program:key" for every note-on, in order, and how many notes are never released.
struct Heard {
    std::string notes;
    int hanging = 0;
};

bool is_reset(const EventView& e)
{
    static const uint8_t gm[] = { 0xF0, 0x05, 0x7E }, gs[] = { 0xF0, 0x0A, 0x41 }, xg[] = { 0xF0, 0x08, 0x43 };
    if (e.channel() >= 0) return false;
    for (const uint8_t* want : { gm, gs, xg }) {
        // the loader keeps F0 and the bytes after the length
        if (e.data_length >= 2 && e.data_byte(0) == 0xF0 && e.data_byte(1) == want[2]) return true;
    }
    return false;
}

template <typename At>
Heard listen(int32_t count, At at)
{
    Heard heard;
    int bank[16] = {}, used[16] = {}, program[16] = {}, down[16][128] = {};
    for (int32_t i = 0; i < count; ++i) {
        const EventView e = at(i);
        if (is_reset(e)) { for (int c = 0; c < 16; ++c) bank[c] = used[c] = program[c] = 0; continue; }
        const int c = e.channel(), command = e.status() & 0xF0;
        if (c < 0) continue;
        if (command == 0xB0 && e.data_byte(1) == 0) bank[c] = e.data_byte(2);
        else if (command == 0xC0) { program[c] = e.data_byte(1); used[c] = bank[c]; }
        else if (command == 0x90 && e.data_byte(2) != 0) {
            heard.notes += std::to_string(used[c]) + "/" + std::to_string(program[c]) + ":" + std::to_string(e.data_byte(1)) + " ";
            ++down[c][e.data_byte(1)];
        }
        else if ((command == 0x80 || command == 0x90) && down[c][e.data_byte(1)] > 0) --down[c][e.data_byte(1)];
    }
    for (auto& channel : down) for (int n : channel) heard.hanging += n;
    return heard;
}

void compare(const char* name, const std::vector<Track>& tracks, int capacity, bool wantShared,
    const std::map<TrackLaneKey, int32_t>& byHand = std::map<TrackLaneKey, int32_t>())
{
    Loaded s;
    if (!load(tracks, s)) { check(false, std::string(name) + ": not loaded"); return; }
    TrackRoutingSettings settings;
    settings.target_capacity = capacity;
    settings.manual_destinations = byHand;
    std::shared_ptr<CompiledTrackRoute> route = compile_route(s.routing, settings);
    check(route->is_valid(), std::string(name) + ": the plan is valid");
    if (!route->is_valid()) return;
    check((route->statistics.merged_lane_count > 0) == wantShared, std::string(name) + ": parts share a channel or not, as meant");
    TrackRoutedEventStore routed(s.routing, route);
    const Heard song = listen(s.routing.events.count(), [&](int32_t i) { return s.routing.events.at(i); });
    const Heard after = listen(routed.count(), [&](int32_t i) { return routed.at(i); });
    check(song.notes == after.notes, std::string(name) + ": song " + song.notes + "routed " + after.notes);
    check(song.hanging == after.hanging, std::string(name) + ": notes never released: song " + std::to_string(song.hanging) +
        ", routed " + std::to_string(after.hanging));
}

std::vector<Track> reset_song(std::initializer_list<int> message)
{
    Track a, b;
    a.at(0, { 0xC0, 40 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 }).at(960, message)
        .at(970, { 0xC0, 40 }).at(980, { 0x90, 62, 100 }).at(1200, { 0x80, 62, 0 });
    b.at(0, { 0xC1, 50 }).at(0, { 0x91, 70, 100 }).at(480, { 0x81, 70, 0 }).at(980, { 0x91, 72, 100 }).at(1200, { 0x81, 72, 0 });
    return { a, b };
}

} // namespace

int main()
{
    {   // two parts with the same instrument that both begin with Program Change, note at tick 0
        Track a, b;
        a.at(0, { 0xC0, 48 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 }).at(960, { 0x90, 62, 100 }).at(1000, { 0x80, 62, 0 });
        b.at(0, { 0xC1, 48 }).at(0, { 0x91, 72, 127 }).at(960, { 0x81, 72, 0 }).at(970, { 0x91, 74, 127 }).at(2000, { 0x81, 74, 0 });
        compare("first notes, one channel", { a, b }, 1, true);
        compare("first notes, the other way round", { b, a }, 1, true);
        compare("first notes, two channels", { a, b }, 16, true);
    }
    {   // the note-off of channel 1's note is in a track that has no notes
        Track a, b;
        a.at(0, { 0xC0, 5 }).at(0, { 0x90, 60, 100 }).at(960, { 0x90, 64, 100 }).at(1200, { 0x90, 64, 0 });
        b.at(480, { 0x80, 60, 0 });
        compare("note-off in another track", { a, b }, 16, false);
        Track c;
        c.at(480, { 0x90, 60, 0 });
        compare("note-off (velocity 0) in another track", { a, c }, 16, false);
        Track own;
        own.at(0, { 0xC0, 5 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 });
        compare("note-off in its own track", { own }, 16, false);
    }
    compare("GM reset", reset_song({ 0xF0, 5, 0x7E, 0x7F, 0x09, 0x01, 0xF7 }), 16, false);
    compare("GS reset", reset_song({ 0xF0, 10, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 }), 16, false);
    compare("XG reset", reset_song({ 0xF0, 8, 0x43, 0x10, 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7 }), 16, false);
    {
        Track a;
        a.at(0, { 0xC0, 5 }).at(0, { 0xB0, 0, 8 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 })
            .at(960, { 0xC0, 6 }).at(960, { 0x90, 61, 100 }).at(1200, { 0x80, 61, 0 });
        compare("bank without Program Change", { a }, 16, false);
        Track b;
        b.at(0, { 0xB0, 0, 8 }).at(0, { 0xC0, 5 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 });
        compare("bank with Program Change", { b }, 16, false);
    }
    const std::initializer_list<int> gm = { 0xF0, 5, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    const std::map<TrackLaneKey, int32_t> toFive = { { TrackLaneKey(0, 0), 5 } };
    {   // the usual song: reset first, then bank and instrument, then the notes
        Track a, b;
        a.at(0, gm).at(10, { 0xB0, 0, 8 }).at(10, { 0xB0, 32, 1 }).at(10, { 0xC0, 40 }).at(20, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 });
        b.at(10, { 0xC1, 50 }).at(20, { 0x91, 70, 100 }).at(480, { 0x81, 70, 0 });
        compare("reset at the start", { a, b }, 16, false);
        compare("reset at the start, moved by hand", { a, b }, 16, false, toFive);
        Track c;   // everything at tick 0
        c.at(0, gm).at(0, { 0xB0, 0, 8 }).at(0, { 0xC0, 40 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 });
        compare("reset at the start, all at once", { c }, 16, false);
    }
    {   // the reset stands between notes of one moment
        Track a;
        a.at(0, { 0xC0, 40 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 })
            .at(960, { 0x90, 61, 100 }).at(960, gm).at(960, { 0x90, 62, 100 }).at(960, { 0xC0, 41 }).at(960, { 0x90, 63, 100 })
            .at(1200, { 0x80, 61, 0 }).at(1200, { 0x80, 62, 0 }).at(1200, { 0x80, 63, 0 }).at(1300, { 0x90, 64, 100 }).at(1400, { 0x80, 64, 0 });
        compare("reset among notes of one moment", { a }, 16, false);
        compare("reset among notes of one moment, moved by hand", { a }, 16, false, toFive);
    }
    compare("GM reset, moved by hand", reset_song(gm), 16, false, toFive);
    {
        Track a;
        a.at(0, { 0xC0, 5 }).at(0, { 0xB0, 0, 8 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 })
            .at(960, { 0xC0, 6 }).at(960, { 0x90, 61, 100 }).at(1200, { 0x80, 61, 0 });
        compare("bank without Program Change, moved by hand", { a }, 16, false, toFive);
        Track b;   // the same instrument again, now with the bank
        b.at(0, { 0xC0, 5 }).at(0, { 0xB0, 0, 8 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 })
            .at(960, { 0xC0, 5 }).at(960, { 0x90, 61, 100 }).at(1200, { 0x80, 61, 0 });
        compare("bank taken by the same Program Change", { b }, 16, false);
        compare("bank taken by the same Program Change, moved by hand", { b }, 16, false, toFive);
    }
    {   // exact share of two different instruments, one after the other: nothing sounds different, and the words say so
        Track a, b;
        a.at(0, { 0xC0, 0 }).at(0, { 0x90, 60, 100 }).at(480, { 0x80, 60, 0 });
        b.at(9600, { 0xC1, 40 }).at(9600, { 0x91, 72, 100 }).at(9700, { 0x81, 72, 0 });
        compare("one after the other", { a, b }, 1, true);
        Loaded s;
        if (load({ a, b }, s)) {
            TrackRoutingSettings settings;
            settings.target_capacity = 1;
            app::RoutingDialogModel model(s.routing, settings, false, format::NumberCulture());
            model.recompute_now();
            for (const app::RoutingPartRow& row : app::routing_part_rows(model)) {
                std::string words, tip;
                for (char16_t c : row.what_happens) words += static_cast<char>(c);
                for (char16_t c : row.what_happens_tip) tip += static_cast<char>(c);
                check(words == "Shares channel 1", "plain words: " + words);
                check(tip.find("another part's instrument") == std::string::npos, "plain words, tip: " + tip);
                check((row.filters & app::kRoutingChanged) == 0, "plain words: not listed under Changed");
            }
        }
    }
    {   // one long note, 60,000 short ones under it, then another part's 60,000 notes on the shared channel
        Track a, b;
        a.at(0, { 0x90, 20, 100 });
        const uint32_t many = 60000;
        for (uint32_t i = 0; i < many; ++i) a.at(1 + i * 4, { 0x90, 60, 100 }).at(3 + i * 4, { 0x80, 60, 0 });
        for (uint32_t i = 0; i < many; ++i) b.at(many * 4 + 9 + i * 4, { 0x91, 72, 100 }).at(many * 4 + 11 + i * 4, { 0x81, 72, 0 });
        a.at(many * 8 + 100, { 0x80, 20, 0 });
        Loaded s;
        if (load({ a, b }, s)) {
            TrackRoutingSettings settings;
            settings.target_capacity = 1;
            const auto start = std::chrono::steady_clock::now();
            std::shared_ptr<CompiledTrackRoute> route = compile_route(s.routing, settings);
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            std::printf("speed: %lld ms\n", ms);
            check(route->is_valid() && route->statistics.merged_lane_count == 1, "speed: the two parts share a channel");
            check(ms < 1500, "speed: the plan took " + std::to_string(ms) + " ms");
        }
        else check(false, "speed: not loaded");
    }
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
