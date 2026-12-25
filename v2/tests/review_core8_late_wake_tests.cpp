// the song waits for the output with an allowance, a limited waiting time, and wake-ups that come late (a busy PC).
// The lateness must not change the simulated output's pace, and no message may go out later than the limit allows.
// Usage: review_core8_late_wake_tests <fixtures folder> [list]    Exit 0 = passed, 1 = a check failed, 2 = could not run.
#define main review_core7_main
#include "review_core7_analysis_tests.cpp"
#undef main
#include <algorithm>
#include <sstream>

namespace {
struct Sends { int64_t count = 0, end = 0, latest = 0; };

// The worker's sends of song messages: how many, when the last one went, and the most a message went out after its time.
Sends read_sends(const std::string& log, const Song& song)
{
    Sends r;
    std::istringstream in(log);
    for (std::string line; std::getline(in, line); ) {
        long long at = 0, source = -1;
        char who = 0, kind[40] = "";
        if (std::sscanf(line.c_str(), "%lld %c SEND %39s src=%lld", &at, &who, kind, &source) != 4 || who != 'W' || !std::strcmp(kind, "Unobserved")) continue;
        r.count++;
        r.end = at - harness::kBaseTime;
        if (source >= 0 && source < models::EventSource(&song.store).count())
            r.latest = std::max<int64_t>(r.latest, r.end - models::EventSource(&song.store).song_micros_at(static_cast<int32_t>(source)));
    }
    return r;
}
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: name the fixtures folder\n"); return 2; }
    const bool list = argc > 2 && !std::strcmp(argv[2], "list");
    using P = models::OverflowPolicy;
    const Policy policies[] = { { P::DropOldest, "drop-oldest", true }, { P::DropOldestCompleteNote, "drop-oldest-complete-note", true },
        { P::ClearBufferAndCatchUp, "clear-buffer-and-catch-up", true } };
    win32::Win32FileSystem files;
    int checks = 0, failures = 0, errors = 0;
    int64_t drops = 0;
    for (const char* name : { "models-dense.mid", "models-notes.mid" }) {
        std::string message;
        std::unique_ptr<platform::ByteSource> source = files.open_read(std::string(argv[1]) + "/" + name, message);
        auto song = std::make_shared<Song>();
        LoadError loadError;
        if (!source || !load_song(*source, LoadOptions(), *song, loadError)) { std::printf("ERROR: %s cannot be loaded\n", name); errors++; continue; }
        for (const Policy& p : policies) for (int64_t allowance : { 5000, 125000 }) for (int64_t service : { 300, 1500 }) for (int64_t late : { 0, 700, 1200 }) {
            harness::wake_late_us = late;
            // The judge: no limit that is ever met (no waiting-time limit, a queue longer than the song).
            const Measured free = run_engine(song, name, { 1000000, service, 0, true, true, allowance, false }, p);
            const Measured wide = run_engine(song, name, { 1000000, service, 600000000, true, true, allowance, false }, p);
            const Measured tight = run_engine(song, name, { 1000000, service, 20000, true, true, allowance, false }, p);
            harness::wake_late_us = 0;
            if (free.dropped != 0 || wide.dropped < 0 || tight.dropped < 0) { errors++; std::printf("ERROR: %s: a run failed\n", name); continue; }
            const Sends f = read_sends(free.sent, *song), w = read_sends(wide.sent, *song), t = read_sends(tight.sent, *song);
            drops += tight.dropped;
            char text[200];
            std::snprintf(text, sizeof text, "%s %s allowance %d, %d us, wake-ups %d us late", name, p.key, static_cast<int>(allowance), static_cast<int>(service), static_cast<int>(late));
            auto check = [&](bool ok, const char* what) { checks++; if (!ok) failures++; if (!ok) std::printf("FAIL %s: %s\n", text, what); };
            check(f.count > 100 && wide.dropped == 0 && wide.sent == free.sent, "a waiting-time limit that is never met leaves every send at its time");
            // A message taken within the limit goes out one service (and its wake-up) later.
            if (p.value == P::DropOldest) check(allowance <= 20000 || t.latest <= 20000 + 2 * (service + late) + 5000, "no message goes out later than the limit allows");
            check(allowance > 20000 || tight.dropped == 0, "nothing is dropped while no message is later than the allowance");
            if (list) std::printf("     %s: free %lld sends, end %lld, latest %lld; limit 20 ms: %lld dropped, %lld sends, end %lld, latest %lld\n", text,
                static_cast<long long>(f.count), static_cast<long long>(f.end), static_cast<long long>(f.latest), static_cast<long long>(tight.dropped),
                static_cast<long long>(t.count), static_cast<long long>(t.end), static_cast<long long>(t.latest));
        }
    }
    std::printf("review core 8 late wake-ups: %d checks, %d failures, %d errors (%lld drops)\n", checks, failures, errors, static_cast<long long>(drops));
    return errors != 0 || drops == 0 ? 2 : failures == 0 ? 0 : 1;
}
