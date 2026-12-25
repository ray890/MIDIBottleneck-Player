// midibn-load-scan: loads each file in a list through the player's load flow and appends one TSV line per file.
//   midibn-load-scan [--no-cut] <list> <out.tsv> [startIndex]   (--no-cut: lenient loading's retry 3 off;
//   --inspect-only: only the inspection pass, timed; --one-thread: that pass without helper threads)
// list lines: size<TAB>path (UTF-8). A line "idx" is written to <out>.cur before each file so a wrapper can find a crash.
// Output columns: path, size, result, error, events, seconds taken, notes, song length in seconds, repairs (DD-566),
// tracks, song length in microseconds, checksum of the whole loaded song, milliseconds taken.
#include "midibn/midi_loader.h"
#include "song_checksum.h"
#include "midibn/app/error_text.h"
#include "midibn/format/display_format.h"
#include "tool_support.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>

using namespace midibn;

namespace {
class Limit : public LoadMonitor {
public:
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    bool timed_out = false;
    void progress(const LoadProgress&) override {}
    bool cancellation_requested() override
    {
        if (std::chrono::steady_clock::now() - start > std::chrono::seconds(120)) timed_out = true;
        return timed_out;
    }
};
std::string clean(std::string s)
{
    for (char& c : s) if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    return s;
}
}

int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args = tools::utf8_arguments(argc, argv);
    bool inspectOnly = false;   // --inspect-only: only the inspection pass (events = events it counted)
    bool oneThread = false;
    for (size_t i = 1; i < args.size();) {
        if (args[i] == "--no-cut") set_cut_tracks_at_damage(false);   // lenient loading's retry 3 off
        else if (args[i] == "--inspect-only") inspectOnly = true;
        else if (args[i] == "--one-thread") oneThread = true;   // the inspection on one thread (for comparison)
        else { ++i; continue; }
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (args.size() < 3) { std::fprintf(stderr, "usage: midibn-load-scan [--no-cut] <list> <out.tsv> [start]\n"); return 2; }
    size_t startIndex = args.size() > 3 ? static_cast<size_t>(std::atoll(args[3].c_str())) : 0;
    std::ifstream in(args[1], std::ios::binary);
    std::string line;
    size_t index = 0;
    win32::Win32FileSystem files;
    win32::Win32EngineServices threads;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (index++ < startIndex) continue;
        size_t tab = line.find('\t');
        std::string size = line.substr(0, tab), path = line.substr(tab + 1);
        { std::ofstream cur(args[2] + ".cur", std::ios::trunc); cur << (index - 1) << "\n"; }
        std::string result, errType, errText, openError;
        long long events = 0, notes = 0, songSeconds = 0;
        std::string repairs;
        long long tracks = 0, songMicros = 0;
        unsigned long long checksum = 0;
        double loadMs = 0;   // the load alone, without the checksum
        auto t0 = std::chrono::steady_clock::now();
        std::unique_ptr<platform::ByteSource> source = files.open_read(path, openError);
        if (!source) {
            result = "FAIL"; errType = "IOException"; errText = openError;
            app::ErrorText t = app::explain_load_error(errType, errText);
            errText = t.plain + " | Details: " + t.details;
        } else if (inspectOnly) {
            PreflightCounts counts;
            LoadError le;
            Limit limit;   // as in the player: progress reports and cancellation checks
            LoadOptions parallel;
            parallel.threads = oneThread ? nullptr : &threads;
            if (preflight_scan(*source, counts, le, &limit, &parallel)) {
                result = "OK";
                events = counts.dispatchable_events;
                notes = counts.note_ons;
            }
            else { result = "FAIL"; errType = le.type; errText = le.message; }
        } else {
            std::unique_ptr<Song> song(new Song());
            LoadError le;
            Limit limit;
            LoadFlowOptions options;
            options.monitor = &limit;
            options.collect_tempo_map = true;
            options.threads = &threads;
            options.decision = [](const PreflightCounts&, const MemoryProjection&) { return true; };
            LoadFlowResult r = load_with_preflight(*source, static_cast<int>(sizeof(void*)), options, *song, le);
            loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (r == LoadFlowResult::Loaded) {
                result = "OK";
                tracks = song->track_count;
                songMicros = static_cast<long long>(song->duration_us);
                checksum = song_checksum(*song);
                events = static_cast<long long>(song->store.count());
                notes = static_cast<long long>(song->note_count);
                songSeconds = static_cast<long long>(song->duration_us / 1000000);
                repairs = format::format_load_repairs(song->repairs);
            }
            else if (limit.timed_out) result = "timeout";
            else {
                result = "FAIL"; errType = le.type;
                app::ErrorText t = app::explain_load_error(le.type, le.message);
                errText = t.plain + " | Details: " + t.details + " | raw: " + le.message;
            }
        }
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.2f", sec);
        std::ofstream out(args[2], std::ios::app | std::ios::binary);
        out << path << '\t' << size << '\t' << result << '\t' << clean(errType + ": " + errText) << '\t' << events << '\t' << buf << '\t' << notes << '\t'
            << songSeconds << '\t' << clean(repairs) << '\t' << tracks << '\t' << songMicros << '\t' << checksum << '\t' << loadMs << '\n';
    }
    { std::ofstream cur(args[2] + ".cur", std::ios::trunc); cur << "done\n"; }
    return 0;
}
