// Review tests of the song loader. No arguments; exit 0: all pass, 1: a check failed.
// 1. The partial load's counting pass (32-bit players, memory short) ends for a song with one event longer than its
//    4 MB buffer, and the cut song keeps that event.
// 2. A track whose stated length is far too short is read in blocks, not with one read of the file per event and byte.
// 3. Cancel is seen while a refused file is looked at for repairs, also when it cannot be repaired.
// 4. A failed try at a damaged track takes back its own tempo changes only.
#include "midibn/midi_loader.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace midibn;

namespace {

int g_checks = 0, g_failed = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAIL %s\n", what.c_str()); }
}

typedef std::vector<uint8_t> Bytes;
void put32(Bytes& b, uint32_t v) { for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s)); }
void put(Bytes& b, std::initializer_list<int> v) { for (int x : v) b.push_back(static_cast<uint8_t>(x)); }
Bytes header(int tracks)
{
    Bytes b = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1 };
    put(b, { tracks >> 8, tracks & 255, 0, 96 });
    return b;
}
void track(Bytes& file, const Bytes& data, uint32_t stated)
{
    put(file, { 'M', 'T', 'r', 'k' });
    put32(file, stated);
    file.insert(file.end(), data.begin(), data.end());
}
Bytes notes(int count)   // 8 bytes a note, then the end marker
{
    Bytes b;
    for (int i = 0; i < count; ++i) put(b, { 1, 0x90, 40 + i % 40, 100, 1, 0x80, 40 + i % 40, 64 });
    put(b, { 0, 0xFF, 0x2F, 0 });
    return b;
}

class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(const Bytes& b) : bytes(b) {}
    int64_t size() const override { return static_cast<int64_t>(bytes.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        ++reads;
        if (offset < 0 || offset >= size()) return 0;
        const size_t n = std::min(count, bytes.size() - static_cast<size_t>(offset));
        std::memcpy(buffer, bytes.data() + offset, n);
        if (cancelled) after_cancel += static_cast<int64_t>(n);
        if (cancel_from >= 0 && offset + static_cast<int64_t>(n) > cancel_from) cancelled = true;
        return n;
    }
    const Bytes& bytes;
    int64_t reads = 0, cancel_from = -1, after_cancel = 0;
    bool cancelled = false;
};

struct SourceMonitor : LoadMonitor {   // Cancel is pressed when the source says so
    explicit SourceMonitor(const MemorySource& s) : source(s) {}
    void progress(const LoadProgress&) override {}
    bool cancellation_requested() override { return source.cancelled; }
    const MemorySource& source;
};
struct TimeMonitor : LoadMonitor {   // stops a load that does not end
    void progress(const LoadProgress&) override {}
    bool cancellation_requested() override
    { return std::chrono::steady_clock::now() - start > std::chrono::seconds(20); }
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

void long_event(int status, const char* name)
{
    const uint32_t length = 5u << 20;
    Bytes data;
    put(data, { 0, 0x90, 60, 100, 1, 0x80, 60, 64 });
    put(data, { 2, status });
    if (status == 0xFF) data.push_back(1);   // a text
    put(data, { 0x80 | (length >> 21 & 127), 0x80 | (length >> 14 & 127), 0x80 | (length >> 7 & 127), int(length & 127) });
    data.insert(data.end(), length, uint8_t(65));
    if (status != 0xFF) data.back() = 0xF7;
    // A tempo change right after the long event, then notes over a long time.
    put(data, { 3, 0xFF, 0x51, 3, 0x0F, 0x42, 0x40 });
    const Bytes tail = notes(1500000);
    data.insert(data.end(), tail.begin(), tail.end());
    Bytes file = header(1);
    track(file, data, static_cast<uint32_t>(data.size()));

    MemorySource whole(file);
    Song full;
    LoadError error;
    LoadOptions plain;
    check(load_song(whole, plain, full, error), std::string(name) + ": the whole song loads: " + error.message);

    MemorySource source(file);
    TimeMonitor monitor;
    PreflightCounts counts;
    check(preflight_scan(source, counts, error), std::string(name) + ": inspection");
    const MemoryProjection projection = preflight_estimate(counts, 4);
    LoadFlowOptions options;
    options.monitor = &monitor;
    options.partial_load = true;
    options.force_preflight = true;
    // Just under the lowest estimate, plus what the cut leaves free: the song is cut at once.
    options.free_memory = [&]() { return projection.peak_low - 1; };
    Song song;
    const LoadFlowResult result = load_with_preflight(source, 4, options, song, error);
    if (projection.peak_low * 9 / 10 <= (int64_t(20) << 20)) check(false, std::string(name) + ": the test song is too small");
    check(result == LoadFlowResult::Loaded, std::string(name) + ": the first part loads: " + error.message);
    if (result != LoadFlowResult::Loaded) return;
    check(song.partial && song.cut_tick > 6, std::string(name) + ": it is a part");
    check(song.full_duration_us == full.duration_us, std::string(name) + ": the whole song's length, " +
        std::to_string(song.full_duration_us) + " for " + std::to_string(full.duration_us));
    check(song.store.payloads.length() == full.store.payloads.length(), std::string(name) + ": the long event is kept");
}

void short_length(uint32_t stated)
{
    const Bytes data = notes(250000);   // 2 MB
    Bytes file = header(2);
    track(file, data, stated);
    const Bytes second = notes(10);
    track(file, second, static_cast<uint32_t>(second.size()));
    MemorySource source(file);
    Song song;
    LoadError error;
    const std::string name = "stated length " + std::to_string(stated);
    check(load_song(source, LoadOptions(), song, error), name + ": loads: " + error.message);
    check(song.note_count == 250010 && song.track_count == 2, name + ": all notes, " + std::to_string(song.note_count));
    check(song.repairs.lengths_corrected == 1, name + ": one length corrected");
    std::printf("%s: %lld reads\n", name.c_str(), static_cast<long long>(source.reads));
    check(source.reads < 5000, name + ": read in blocks");
}

// The first track runs into the second one's "MTrk" (every place in a block is tried): still refused.
void runs_into(int before)
{
    Bytes data = notes(before);
    data.resize(data.size() - 4);            // no end marker
    put(data, { 0, 0xF0, 40 });              // a SysEx that swallows the next header
    Bytes file = header(2);
    track(file, data, 4);
    const Bytes second = notes(10);
    track(file, second, static_cast<uint32_t>(second.size()));
    MemorySource source(file);
    Song song;
    LoadError error;
    set_cut_tracks_at_damage(false);
    check(!load_song(source, LoadOptions(), song, error), "a track over the next header is refused, " + std::to_string(before));
    set_cut_tracks_at_damage(true);
}

void cancel_in_the_look(bool repairable)
{
    Bytes first = notes(10);
    if (repairable) first[2] = 0xC8;   // a data byte above 127
    else { first[8] = 0xF4; }          // an unknown system message
    Bytes file = header(3);
    track(file, first, static_cast<uint32_t>(first.size()));
    const int64_t second = static_cast<int64_t>(file.size());
    const Bytes big = notes(2500000);   // 20 MB
    track(file, big, static_cast<uint32_t>(big.size()));
    if (repairable) track(file, first, static_cast<uint32_t>(first.size()));
    else {
        const Bytes junk = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };   // nothing a repair knows
        file.insert(file.end(), junk.begin(), junk.end());
    }
    const std::string name = repairable ? "a file with repairs" : "a file no repair opens";
    {
        MemorySource source(file);
        Song song;
        LoadError error;
        const bool loaded = load_song(source, LoadOptions(), song, error);
        check(loaded == repairable, name + ": without Cancel: " + error.message);
    }
    MemorySource source(file);
    SourceMonitor monitor(source);
    source.cancel_from = second + 300000;
    LoadOptions options;
    options.monitor = &monitor;
    Song song;
    LoadError error;
    check(!load_song(source, options, song, error) && is_cancellation(error), name + ": cancelled: " + error.message);
    std::printf("%s: %lld bytes read after Cancel\n", name.c_str(), static_cast<long long>(source.after_cancel));
    check(source.after_cancel < 9000000, name + ": Cancel is seen soon");
}

void tempo_changes()
{
    Bytes good;
    for (int i = 0; i < 5; ++i) put(good, { 10, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20 + i });
    put(good, { 0, 0xFF, 0x2F, 0 });
    Bytes bad;
    for (int i = 0; i < 3; ++i) put(bad, { 12, 0xFF, 0x51, 3, 0x06, 0xA1, 0x20 + i });
    put(bad, { 0, 0x90, 60, 100, 0, 0xF4, 1, 1, 1 });   // damaged here: cut
    put(bad, { 0, 0xFF, 0x2F, 0 });
    Bytes file = header(3);
    track(file, good, static_cast<uint32_t>(good.size()));
    track(file, bad, static_cast<uint32_t>(bad.size()));
    track(file, good, static_cast<uint32_t>(good.size()));
    MemorySource source(file);
    LoadOptions options;
    options.collect_tempo_map = true;
    Song song;
    LoadError error;
    check(load_song(source, options, song, error), "tempo changes: loads: " + error.message);
    int per_track[3] = { 0, 0, 0 };
    for (const TempoMapEntry& e : song.tempo_map) if (e.track >= 0 && e.track < 3) ++per_track[e.track];
    check(per_track[0] == 5 && per_track[1] == 3 && per_track[2] == 5 && song.tempo_map.size() == 13,
        "tempo changes: each once, " + std::to_string(song.tempo_map.size()));
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    long_event(0xF0, "long SysEx");
    long_event(0xFF, "long text");
    short_length(0);
    short_length(1000001);
    for (int before : { 1, 7, 8189, 8190, 8191, 8192, 16380 }) runs_into(before);
    cancel_in_the_look(true);
    cancel_in_the_look(false);
    tempo_changes();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "PASS", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
