// the partial load (32-bit players, memory short) of a damaged song. The pass that counts how much of the
// song fits has to find the tracks where the repairing load finds them, not where the damaged file says they are:
// before, such a song was refused for lack of memory, or cut much too early.
//
// No arguments; prints the failed checks and one summary line; exit code 0 when all pass.

#include "midibn/midi_loader.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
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
    const Bytes& bytes;
};

const int kNotes = 1200000;   // 8 bytes and 2 ticks each

Bytes notes(int count)   // a tempo change (7 bytes), then the notes, then the end marker
{
    Bytes b;
    put(b, { 0, 0xFF, 0x51, 3, 0x0F, 0x42, 0x40 });
    for (int i = 0; i < count; ++i) put(b, { 1, 0x90, 40 + i % 40, 100, 1, 0x80, 40 + i % 40, 64 });
    put(b, { 0, 0xFF, 0x2F, 0 });
    return b;
}

void track(Bytes& file, const Bytes& data, uint32_t stated)
{
    put(file, { 'M', 'T', 'r', 'k' });
    put32(file, stated);
    file.insert(file.end(), data.begin(), data.end());
}

// Three tracks, the long one in the middle or at the end.
Bytes song_file(const Bytes& big, uint32_t stated, bool bigLast)
{
    Bytes file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 3, 0, 96 };
    const Bytes small = notes(10);
    const uint32_t smallSize = static_cast<uint32_t>(small.size());
    track(file, small, smallSize);
    if (bigLast) track(file, small, smallSize);
    track(file, big, stated);
    if (!bigLast) track(file, small, smallSize);
    return file;
}

struct Outcome {
    bool loaded = false;
    int64_t notes = 0;
};

// Loads the whole file, then the part of it that fits in slightly less than the lowest estimate of its need.
Outcome load_part(const std::string& name, const Bytes& file, bool damaged)
{
    Outcome out;
    MemorySource source(file);
    Song full;
    LoadError error;
    check(load_song(source, LoadOptions(), full, error), name + ": the whole song loads: " + error.message);
    check(full.repairs.any() == damaged, name + ": repairs");

    PreflightCounts counts;
    check(preflight_scan(source, counts, error), name + ": inspection: " + error.message);
    const MemoryProjection projection = preflight_estimate(counts, 4);
    check(projection.peak_low * 9 / 10 > (int64_t(20) << 20), name + ": the test song is large enough");
    LoadFlowOptions options;
    options.partial_load = true;
    options.force_preflight = true;
    options.free_memory = [&]() { return projection.peak_low - 1; };
    Song song;
    error = LoadError();
    const LoadFlowResult result = load_with_preflight(source, 4, options, song, error);
    check(result == LoadFlowResult::Loaded, name + ": the first part loads: " + error.message);
    if (result != LoadFlowResult::Loaded) return out;
    check(song.partial, name + ": it is a part");
    check(song.full_duration_us == full.duration_us, name + ": the whole song's length, " +
        std::to_string(song.full_duration_us) + " for " + std::to_string(full.duration_us));
    out.loaded = true;
    out.notes = song.note_count;
    std::printf("%s: %lld of %lld notes\n", name.c_str(), static_cast<long long>(song.note_count),
        static_cast<long long>(full.note_count));
    return out;
}

// ---- how much of a file is read, counted instead of timed.
class CountingSource : public MemorySource {
public:
    explicit CountingSource(const Bytes& b) : MemorySource(b) {}
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        const size_t n = MemorySource::read_at(offset, buffer, count);
        read += static_cast<int64_t>(n);
        return n;
    }
    double passes() const { return static_cast<double>(read) / static_cast<double>(size()); }
    int64_t read = 0;
};

// Cancels when it has been asked that often; counts the reports.
struct Watch : public LoadMonitor {
    int64_t asked = 0, cancel_at = INT64_MAX, reports = 0;
    LoadProgress last;
    void progress(const LoadProgress& p) override { ++reports; last = p; }
    bool cancellation_requested() override { return ++asked >= cancel_at; }
};

// A damaged song is read up to the damage and then once with repairs, not twice.
// `looks`: the repairing reading looks through the whole file first (only when it holds no 0D at all).
void test_passes(const std::string& name, const Bytes& file, bool refused, int looks)
{
    CountingSource source(file);
    PreflightCounts counts, silent;
    LoadError error, other;
    Watch watch;
    const bool ok = preflight_scan(source, counts, error, &watch);
    std::printf("%s: the inspection reads the file %.2f times, %lld reports\n", name.c_str(), source.passes(), static_cast<long long>(watch.reports));
    check(ok == !refused, name + ": inspection: " + error.message);
    check(source.passes() < 1.2 + looks, name + ": one repairing reading, " + std::to_string(source.passes()));
    if (refused) return;
    check(watch.last.overall_completed == watch.last.overall_total, name + ": the last report says it is done");
    preflight_scan(source, silent, other);
    check(counts.note_ons == kNotes + 20 && counts.track_count == 3 && silent.note_ons == counts.note_ons &&
        silent.events_by_track == counts.events_by_track, name + ": every note is counted");

    // The whole load of a large file: one repairing reading for the inspection and one for the load.
    CountingSource flow(file);
    LoadFlowOptions options;
    options.force_preflight = true;
    Song song;
    error = LoadError();
    check(load_with_preflight(flow, 8, options, song, error) == LoadFlowResult::Loaded, name + ": loads: " + error.message);
    std::printf("%s: inspection and load read the file %.2f times\n", name.c_str(), flow.passes());
    check(flow.passes() < 2.2 + 2 * looks, name + ": two repairing readings, " + std::to_string(flow.passes()));
    check(song.note_count == kNotes + 20 && song.repairs.any(), name + ": all notes, repaired");
}

// Cancel while going over very many empty chunks.
void test_empty_chunks()
{
    const int chunks = 300000;
    Bytes plain = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 1, 0, 96 };
    for (int i = 0; i < chunks; ++i) put(plain, { 'N', 'o', 'n', 'e', 0, 0, 0, 0 });
    track(plain, notes(5), static_cast<uint32_t>(notes(5).size()));
    Bytes riff = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'R', 'M', 'I', 'D' };
    for (int i = 0; i < chunks; ++i) put(riff, { 'N', 'o', 'n', 'e', 0, 0, 0, 0 });
    for (int s = 0; s < 4; ++s) riff[4 + s] = static_cast<uint8_t>((riff.size() - 8) >> (8 * s));
    struct Case { const char* name; const Bytes& bytes; bool loads; };
    const Case cases[] = { { "empty chunks", plain, true }, { "empty chunks in a RIFF file", riff, false } };
    for (const Case& c : cases) {
        CountingSource whole(c.bytes), stopped(c.bytes);
        Song song;
        LoadError error;
        LoadOptions options;
        Watch asked, cancel;
        options.monitor = &asked;
        check(load_song(whole, options, song, error) == c.loads, std::string(c.name) + ": " + error.message);
        check(!c.loads || song.note_count == 5, std::string(c.name) + ": the notes behind them");
        cancel.cancel_at = 20;
        options.monitor = &cancel;
        error = LoadError();
        check(!load_song(stopped, options, song, error) && error.type == kCancellationType, std::string(c.name) + ": Cancel: " + error.message);
        std::printf("%s: read %.2f times, asked about Cancel %lld times; cancelled after %.3f of the file\n", c.name, whole.passes(),
            static_cast<long long>(asked.asked), stopped.passes());
        check(whole.passes() < 8, std::string(c.name) + ": passes " + std::to_string(whole.passes()));
        check(stopped.passes() < 2.5, // the look for repairs asks only after its first 64 checks (kLookUnasked)
            std::string(c.name) + ": Cancel ends it at once, " + std::to_string(stopped.passes()));
    }
}

// Damaged tracks without end markers: each one's real end is searched for, far behind the tracks that follow it.
void test_track_ends()
{
    for (const int tracks : { 200, 400 }) {
        Bytes file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, static_cast<uint8_t>((tracks + 2) >> 8), static_cast<uint8_t>(tracks + 2), 0, 96 };
        Bytes damaged;   // a note, then a text that claims to go on past the end of the file
        put(damaged, { 0, 0x90, 60, 100, 1, 0x80, 60, 0, 0, 0xFF, 1, 0xFF, 0xFF, 0xFF, 0x7F, 'x' });
        for (int i = 0; i < tracks; ++i) track(file, damaged, static_cast<uint32_t>(damaged.size()));
        const Bytes whole = notes(100000);
        track(file, whole, static_cast<uint32_t>(whole.size()));
        track(file, notes(10), static_cast<uint32_t>(notes(10).size()));
        CountingSource source(file);
        Song song;
        LoadError error;
        check(load_song(source, LoadOptions(), song, error), "tracks without end markers: " + error.message);
        std::printf("%d damaged tracks without end markers: read %.1f times\n", tracks, source.passes());
        check(song.note_count == 100010 + tracks && song.repairs.tracks_cut_at_damage == tracks, "tracks without end markers: every note");
        // every try at a track reads one buffer of 64 KB: two readings of the song, three tries each
        const double searched = source.passes() - tracks * 6 * 65536.0 / static_cast<double>(file.size());
        check(searched < 12, "tracks without end markers: the readings do not grow with the tracks, " + std::to_string(searched));
    }
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const Bytes good = notes(kNotes);
    const uint32_t size = static_cast<uint32_t>(good.size());
    Bytes marked = good;                    // a data byte above 127 at the tenth note: only the repairing reading loads it
    marked[7 + 8 * 10 + 3] = 0xC8;
    Bytes cut = good;                       // an unknown message in the last note: the first try fails, a later one cuts the track there
    cut[7 + size_t(8) * (kNotes - 1) + 1] = 0xF4;
    const Outcome control = load_part("no damage", song_file(good, size, false), false);
    check(control.notes > kNotes / 100 && control.notes < kNotes, "no damage: a part, " + std::to_string(control.notes));
    const int64_t allowed = kNotes / 1000;   // the cut lies on a slice of the song's time

    struct Case { const char* name; const Bytes& data; uint32_t stated; bool last; };
    const Case cases[] = {
        { "one data byte", marked, size, false },
        { "damage at the end, read again", cut, size, false },
        { "stated length 0", good, 0, false },
        { "stated length too short", good, 7 + 8 * 1000, false },
        { "stated length 4 GB", good, 0xFFFFFFFFu, false },
        { "stated length 4 GB, one data byte", marked, 0xFFFFFFFFu, false },
        { "last track, stated length 4 GB, one data byte", marked, 0xFFFFFFFFu, true },
    };
    for (const Case& c : cases) {
        const Outcome part = load_part(c.name, song_file(c.data, c.stated, c.last), true);
        if (part.loaded)
            check(std::llabs(part.notes - control.notes) <= allowed, std::string(c.name) + ": the same part as without damage, " +
                std::to_string(part.notes) + " for " + std::to_string(control.notes));
    }
    test_passes("one data byte", song_file(marked, size, false), false, 1);
    Bytes usual = song_file(marked, size, false);   // as nearly every song: a 0A and a 0D soon show that this is no text copy
    usual[14 + 8 + 7 + 3] = 0x0A; usual[14 + 8 + 7 + 8 + 3] = 0x0D;
    test_passes("one data byte, a usual song", usual, false, 0);
    Bytes lost = song_file(good, size, true);   // bytes that are no chunk at all where the last track should start
    const size_t last = lost.size() - good.size() - 8;
    lost[last] = 1; lost[last + 1] = 2;
    test_passes("no chunk where one should start", lost, true, 2);
    test_empty_chunks();
    test_track_ends();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "PASS", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
