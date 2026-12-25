// midibn-load-flow: one timed load THROUGH THE PLAYER'S LOAD FLOW in a fresh process (DD-055). midibn-perf times the
// parser alone; the player first inspects a big file (the preflight scan, for files of 15 MiB and more in a 32-bit
// build and 63 MiB and more in a 64-bit one) and only then parses it. This tool runs both steps as the player does and
// prints, with the same keys as midibn-perf, the time of the whole flow, of the inspection and of the parse:
//
//   midibn-load-flow [--force-preflight] <midi>
//
//   flow-ms        the whole load flow (inspection + parse), what the person waits for
//   preflight-ms   the inspection pass (0 when the file is below the size that needs one)
//   load-ms        the parse pass (the figure midibn-perf calls load-ms)
//
// The large-file question is answered "continue" automatically; nothing is played and no device is touched.
#include "midibn/midi_loader.h"
#include "song_checksum.h"
#include "midibn/synth_event_buffer.h"
#include "tool_support.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>
#include <tlhelp32.h>
#include <string>

namespace {

using namespace midibn;

// Time at which the flow first reaches each stage name.
class FlowTimer : public LoadMonitor {
public:
    int64_t inspection_end = 0;
    int64_t parse_begin = 0;
    // Test-only stage log (--phases): the first and last time each stage name was reported.
    // and the overall progress (0 to 10000) at the stage's first and last report.
    struct Stage { std::string name; int64_t first, last, from, to; };
    std::vector<Stage> stages;
    // Test only (--cancel-at <stage> <n>): cancellation is asked for from the first report of that
    // stage whose overall progress is at least n (0 to 10000).
    std::string cancel_stage;
    int64_t cancel_from = 0;
    bool cancelled = false;
    int64_t last_value = 0, drops = 0, biggest_drop = 0;   // reports whose overall progress went back
    void progress(const LoadProgress& p) override
    {
        {
            const int64_t now = win32::performance_counter();
            const int64_t value = p.overall_total > 0 ? p.overall_completed * 10000 / p.overall_total : 0;
            if (value < last_value) { ++drops; biggest_drop = std::max(biggest_drop, last_value - value); }
            last_value = value;
            if (!cancel_stage.empty() && p.stage == cancel_stage && value >= cancel_from) cancelled = true;
            if (stages.empty() || stages.back().name != p.stage) stages.push_back({p.stage, now, now, value, value});
            else { stages.back().last = now; stages.back().to = value; }
        }
        const bool inspecting = p.stage == "Inspecting large MIDI" || p.stage == "Waiting for confirmation";
        if (!inspecting && parse_begin == 0) {
            parse_begin = win32::performance_counter();
            if (inspection_end == 0) inspection_end = parse_begin;
        }
        if (inspecting) inspection_end = win32::performance_counter();
    }
    bool cancellation_requested() override { return cancelled; }
};

bool same_counts(const PreflightCounts& a, const PreflightCounts& b)
{
    return a.file_size == b.file_size && a.format == b.format && a.track_count == b.track_count &&
        a.division == b.division && a.dispatchable_events == b.dispatchable_events && a.note_ons == b.note_ons &&
        a.final_long_payload_bytes == b.final_long_payload_bytes &&
        a.final_long_payload_events == b.final_long_payload_events &&
        a.provisional_payload_bytes == b.provisional_payload_bytes && a.tempo_changes == b.tempo_changes &&
        a.source_value_entries == b.source_value_entries && a.chase_state_entries == b.chase_state_entries &&
        a.chase_parameter_value_entries == b.chase_parameter_value_entries &&
        a.running_status_repairs == b.running_status_repairs && a.routing_lanes == b.routing_lanes &&
        a.routing_patch_state_events == b.routing_patch_state_events &&
        a.routing_patch_timeline_upper_bound == b.routing_patch_timeline_upper_bound &&
        a.routing_generated_state_upper_bound == b.routing_generated_state_upper_bound &&
        a.events_by_track == b.events_by_track && a.payload_bytes_by_track == b.payload_bytes_by_track &&
        a.tempo_changes_by_track == b.tempo_changes_by_track && a.source_entries_by_slot == b.source_entries_by_slot &&
        a.routing_note_lanes_by_channel == b.routing_note_lanes_by_channel &&
        a.routing_patch_state_events_by_channel == b.routing_patch_state_events_by_channel;
}

bool same_projection(const MemoryProjection& a, const MemoryProjection& b)
{
    return a.retained == b.retained && a.peak_low == b.peak_low && a.peak_high == b.peak_high &&
        a.provisional == b.provisional && a.merge_workspace == b.merge_workspace &&
        a.retained_names == b.retained_names && a.routing_retained == b.routing_retained &&
        a.routing_peak == b.routing_peak && a.retained_with_routing == b.retained_with_routing &&
        a.routing_peak_total == b.routing_peak_total && a.pointer_size == b.pointer_size &&
        a.architecture_risk == b.architecture_risk && a.warning_threshold == b.warning_threshold;
}

// --compare-preflight N (test only): the inspection pass with the previous counting (reference) and the
// lean one, alternately N times each, with the player's helper threads; prints each time and whether every count,
// every warning figure (64-bit, 32-bit 1 GiB and 2 GiB lines) and the warning decision are identical.
int compare_preflight(platform::ByteSource& source, int rounds, int threadsWanted)
{
    win32::Win32EngineServices threads;
    LoadOptions parallel;
    parallel.threads = &threads;
    parallel.parse_threads = threadsWanted;
    LARGE_INTEGER frequencyValue;
    QueryPerformanceFrequency(&frequencyValue);
    const double frequency = static_cast<double>(frequencyValue.QuadPart);
    bool identical = true;
    PreflightCounts first;
    for (int round = 0; round < rounds; ++round) {
        for (int lean = 0; lean < 2; ++lean) {
            PreflightCounts counts;
            LoadError error;
            const int64_t start = win32::performance_counter();
            const bool ok = lean ? preflight_scan(source, counts, error, nullptr, &parallel)
                                 : preflight_scan_reference(source, counts, error, nullptr, &parallel);
            const int64_t end = win32::performance_counter();
            std::printf("round=%d|scan=%s|ok=%d|ms=%.1f|events=%lld%s%s\n", round + 1, lean ? "lean" : "reference",
                ok ? 1 : 0, (end - start) * 1000.0 / frequency, static_cast<long long>(counts.dispatchable_events),
                ok ? "" : "|error=", ok ? "" : error.message.c_str());
            if (round == 0 && lean == 0) { first = counts; continue; }
            bool same = same_counts(first, counts);
            for (int64_t line : { int64_t(0), int64_t(1) << 30, int64_t(2) << 30 })
                for (int ps : { 8, 4 }) {
                    const MemoryProjection a = preflight_estimate(first, ps, line);
                    const MemoryProjection b = preflight_estimate(counts, ps, line);
                    same = same && same_projection(a, b) && preflight_requires_warning(a) == preflight_requires_warning(b);
                }
            identical = identical && same;
        }
    }
    const MemoryProjection p = preflight_estimate(first, static_cast<int>(sizeof(void*)));
    std::printf("tracks=%d|note-ons=%lld|sysex-bytes=%lld|tempo=%lld|retained=%lld|peak=%lld-%lld|with-routing=%lld|"
        "routing-peak=%lld|warning=%d\n", first.track_count, static_cast<long long>(first.note_ons),
        static_cast<long long>(first.provisional_payload_bytes), static_cast<long long>(first.tempo_changes),
        static_cast<long long>(p.retained), static_cast<long long>(p.peak_low), static_cast<long long>(p.peak_high),
        static_cast<long long>(p.retained_with_routing), static_cast<long long>(p.routing_peak_total),
        preflight_requires_warning(p) ? 1 : 0);
    std::printf("identical=%s\n", identical ? "yes" : "NO");
    return identical ? 0 : 1;
}


} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args = tools::utf8_arguments(argc, argv);
    bool force = false, phases = false, checksum = false;
    int threadsWanted = 0, compareRounds = 0;
    long long cutTick = INT64_MAX, freeBytes = -1;   //
    bool partial = false;
    std::string cancelStage;
    long long cancelFrom = 0;
    for (size_t i = 1; i + 1 < args.size(); ++i) {
        if (args[i] == "--force-preflight") force = true;
        else if (args[i] == "--compare-preflight" && i + 2 < args.size()) compareRounds = std::atoi(args[++i].c_str());
        else if (args[i] == "--checksum") checksum = true;   // test only: hash of the whole loaded song
        else if (args[i] == "--cut-tick" && i + 2 < args.size()) cutTick = std::atoll(args[++i].c_str());   // test only
        else if (args[i] == "--free-bytes" && i + 2 < args.size()) freeBytes = std::atoll(args[++i].c_str());   // test only
        else if (args[i] == "--partial") partial = true;   // the 32-bit players' partial load, with the real free memory
        else if (args[i] == "--phases") phases = true;
        else if (args[i] == "--cancel-at" && i + 3 < args.size()) {   // test only
            cancelStage = args[++i];
            cancelFrom = std::atoll(args[++i].c_str());
        }
        else if (args[i] == "--threads" && i + 2 < args.size()) threadsWanted = std::atoi(args[++i].c_str());
        else { args.clear(); break; }
    }
    if (args.size() < 2) { std::fprintf(stderr, "usage: midibn-load-flow [--force-preflight] <midi>\n"); return 2; }
    win32::Win32FileSystem files;
    std::string error;
    std::unique_ptr<platform::ByteSource> source = files.open_read(args.back(), error);
    if (!source) { std::fprintf(stderr, "%s\n", error.c_str()); return 3; }
    if (compareRounds > 0) return compare_preflight(*source, compareRounds, threadsWanted);
    std::unique_ptr<Song> song(new Song());
    LoadError loadError;
    FlowTimer timer;
    LoadFlowOptions options;
    timer.cancel_stage = cancelStage;
    timer.cancel_from = cancelFrom;
    options.monitor = &timer;
    options.force_preflight = force;
    options.parse_threads = threadsWanted;
    options.cut_tick = cutTick;
    SplitStatistics splitStats;   // shows whether long tracks were parsed in parts
    options.split_statistics = &splitStats;
    if (partial || freeBytes >= 0) {
        options.partial_load = true;
        options.free_memory = freeBytes >= 0 ? std::function<int64_t()>([freeBytes]() { return int64_t(freeBytes); })
                                             : std::function<int64_t()>(output::free_memory_for_loading);
    }
    std::atomic<bool> stopSampler(false);
    std::atomic<int> maxThreads(0);
    std::thread sampler([&]() {
        while (!stopSampler) {
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snap != INVALID_HANDLE_VALUE) {
                THREADENTRY32 te; te.dwSize = sizeof te; int n = 0;
                const DWORD pid = GetCurrentProcessId();
                if (Thread32First(snap, &te)) do { if (te.th32OwnerProcessID == pid) ++n; } while (Thread32Next(snap, &te));
                CloseHandle(snap);
                if (n > maxThreads) maxThreads = n;
            }
            Sleep(20);
        }
    });
    win32::Win32EngineServices loadThreads;   // the player's track-parsing helpers (prompt 019)
    options.threads = &loadThreads;
    options.decision = [](const PreflightCounts&, const MemoryProjection&) { return true; };
    LARGE_INTEGER frequencyValue;
    QueryPerformanceFrequency(&frequencyValue);
    const double frequency = static_cast<double>(frequencyValue.QuadPart);
    const uint64_t startPrivate = win32::process_memory().current_private;   // the load's own share
    const int64_t startFree = output::free_memory_for_loading();               // as the 32-bit player reads it
    const int64_t start = win32::performance_counter();
    LoadFlowResult result = load_with_preflight(*source, static_cast<int>(sizeof(void*)), options, *song, loadError);
    const int64_t end = win32::performance_counter();
    stopSampler = true; sampler.join();
    if (result != LoadFlowResult::Loaded) {
        std::fprintf(stderr, "%s: %s\n", loadError.type.c_str(), loadError.message.c_str());
        return 1;
    }
    const bool inspected = timer.inspection_end != 0 && timer.parse_begin != 0 && timer.inspection_end > start;
    std::printf("implementation=v2-core-flow\n");
    std::printf("architecture=%s\n", sizeof(void*) == 8 ? "x64" : "x86");
    std::printf("build=%s\n", tools::build_description().c_str());
    std::printf("events=%lld\n", static_cast<long long>(song->store.count()));
    std::printf("flow-ms=%.1f\n", (end - start) * 1000.0 / frequency);
    std::printf("preflight-ms=%.1f\n", inspected ? (timer.parse_begin - start) * 1000.0 / frequency : 0.0);
    std::printf("load-ms=%.1f\n", inspected ? (end - timer.parse_begin) * 1000.0 / frequency : (end - start) * 1000.0 / frequency);
    if (phases) {
        for (const FlowTimer::Stage& st : timer.stages)
            std::printf("stage-ms|%s|first=%.1f|last=%.1f|from=%lld|to=%lld\n", st.name.c_str(),
                (st.first - start) * 1000.0 / frequency, (st.last - start) * 1000.0 / frequency,
                static_cast<long long>(st.from), static_cast<long long>(st.to));
        std::printf("max-process-threads=%d\n", maxThreads.load());
        std::printf("progress-drops=%lld\nprogress-biggest-drop=%lld\n", static_cast<long long>(timer.drops),
            static_cast<long long>(timer.biggest_drop));
    }
    if (checksum) std::printf("song-checksum=%016llx\n", static_cast<unsigned long long>(song_checksum(*song)));
    std::printf("split-tracks=%lld\nsplit-parts=%lld\nsplit-rest-here=%lld\n", static_cast<long long>(splitStats.tracks),
        static_cast<long long>(splitStats.parts), static_cast<long long>(splitStats.rest_here));
    std::printf("partial=%d\ncut-tick=%lld\nduration-us=%lld\nfull-duration-us=%lld\n", song->partial ? 1 : 0,
        static_cast<long long>(song->cut_tick), static_cast<long long>(song->duration_us),
        static_cast<long long>(song->full_duration_us));
    win32::ProcessMemory memory = win32::process_memory();
    std::printf("peak-working-set-bytes=%llu\n", static_cast<unsigned long long>(memory.peak_working_set));
    std::printf("peak-private-bytes=%llu\n", static_cast<unsigned long long>(memory.peak_private));
    std::printf("start-private-bytes=%llu\n", static_cast<unsigned long long>(startPrivate));
    std::printf("free-bytes-at-start=%lld\n", static_cast<long long>(startFree));
    return 0;
}
