// P21-9XSSE2 (project decision of 12-13): the 9x console check of the SSE2 copies (core/src/sse2). Prints the start choice (CPUID, Windows version, trial
// instruction, MIDIBN_NO_SSE2), then runs the Analysis of one song with the queue and the gates configurations (as midibn-perf
// --analysis --compare-sse2) on the plain x86 code and, when the processor and Windows allow it, on the SSE2 copies, and
// compares their result hashes (the same hashes as midibn-perf). Plain i486/i386 code; built by build-tests-port-b-i586.sh.
//   midibn-sse2check-9x.exe <song.mid> [rounds]     exit 0 = PASS or SKIPPED (no SSE2), 5 = the two paths differ, 2/3 = usage/load
#include "midibn/analysis/workload_analysis.h"
#include "midibn/midi_loader.h"
#include "win32_platform.h"
#include "../../core/src/sse2/sse2_bridge.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace {

using namespace midibn;

// Fnv and result_hash: copied unchanged from tools/perf_main.cpp, so the hashes can be compared with midibn-perf's.
struct Fnv {
    uint64_t h = 1469598103934665603ull;
    void add(uint64_t v)
    {
        for (int i = 0; i < 8; ++i) { h ^= (v >> (i * 8)) & 0xff; h *= 1099511628211ull; }
    }
    void add_double(double d)
    {
        uint64_t bits;
        std::memcpy(&bits, &d, sizeof bits);
        add(bits);
    }
};

std::string result_hash(const analysis::WorkloadAnalysis& a, uint64_t& doubleHash)
{
    Fnv all, doubles;
    all.add(static_cast<uint64_t>(a.total_events));
    all.add(static_cast<uint64_t>(a.total_bytes));
    all.add(static_cast<uint64_t>(a.unique_timestamps));
    all.add(static_cast<uint64_t>(a.largest_timestamp_cluster));
    all.add(static_cast<uint64_t>(a.events_in_clusters_at_least_2));
    all.add(static_cast<uint64_t>(a.events_in_clusters_at_least_10));
    all.add(static_cast<uint64_t>(a.events_in_clusters_at_least_50));
    all.add(static_cast<uint64_t>(a.events_in_clusters_at_least_100));
    all.add(static_cast<uint64_t>(a.bucket_us));
    all.add(static_cast<uint64_t>(a.duration_us));
    for (const analysis::WorkloadBucket& b : a.buckets) {
        all.add(static_cast<uint64_t>(b.event_count));
        all.add(static_cast<uint64_t>(b.largest_cluster));
        all.add(static_cast<uint64_t>(b.byte_count));
        all.add(static_cast<uint64_t>(b.service_demand_us));
        all.add(static_cast<uint64_t>(b.predicted_peak_queue_age_us));
        all.add(static_cast<uint64_t>(b.predicted_peak_occupancy));
        all.add(static_cast<uint64_t>(b.predicted_dropped_events));
        all.add(static_cast<uint64_t>(b.predicted_buffer_clears));
    }
    all.add(static_cast<uint64_t>(a.predicted_maximum_occupancy));
    all.add(static_cast<uint64_t>(a.predicted_peak_queue_age_us));
    all.add(static_cast<uint64_t>(a.predicted_dropped_events));
    all.add(static_cast<uint64_t>(a.predicted_buffer_clears));
    all.add(static_cast<uint64_t>(a.predicted_output_completion_us));
    for (int64_t v : a.gate_output_buckets) all.add(static_cast<uint64_t>(v));
    all.add(static_cast<uint64_t>(a.gate_output_events));
    all.add(static_cast<uint64_t>(a.gate_output_note_transitions));
    all.add(static_cast<uint64_t>(a.gate_output_non_note_events));
    all.add(static_cast<uint64_t>(a.gate_filtered_note_events));
    all.add(static_cast<uint64_t>(a.musical_limit_rejected_attacks));
    all.add(static_cast<uint64_t>(a.musical_limit_suppressed_releases));
    all.add(static_cast<uint64_t>(a.output_rate_rejected_attacks));
    all.add(static_cast<uint64_t>(a.output_rate_suppressed_releases));
    all.add(static_cast<uint64_t>(a.output_rate_rejected_other_messages));
    all.add(static_cast<uint64_t>(a.output_rate_safety_soft_excess));
    all.add(static_cast<uint64_t>(a.gate_output_completion_us));
    all.add(static_cast<uint64_t>(a.projection_state));
    doubles.add_double(a.average_events_per_second);
    doubles.add_double(a.peak_events_per_second);
    doubles.add_double(a.peak_bytes_per_second);
    doubles.add_double(a.event_service_capacity_per_second);
    doubles.add_double(a.byte_service_capacity_per_second);
    doubles.add_double(a.gate_peak_events_per_second);
    doubleHash = doubles.h;
    char text[40];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(all.h));
    return text;
}

double now_ms()
{
    LARGE_INTEGER f, c;
    if (QueryPerformanceFrequency(&f) && f.QuadPart > 0 && QueryPerformanceCounter(&c))
        return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
    return static_cast<double>(GetTickCount());
}

std::string run(const char* name, const Song& song, std::shared_ptr<const analysis::AnalysisConfiguration> configuration, double& ms)
{
    analysis::AnalysisSong input;
    input.events = models::EventSource(&song.store);
    input.duration_us = song.duration_us;
    const int64_t bucket = analysis::default_resolution(song.duration_us);
    analysis::WorkloadCache cache;
    analysis::AnalysisControl control;
    const double start = now_ms();
    analysis::WorkloadAnalysis result = analysis::analyze(input, bucket, configuration, cache, control);
    const double elapsed = now_ms() - start;
    ms += elapsed;
    uint64_t doubleHash = 0;
    std::string hash = result_hash(result, doubleHash);
    char d[24];
    std::snprintf(d, sizeof d, "%016llx", static_cast<unsigned long long>(doubleHash));
    std::printf("analysis-%s-ms=%.1f hash=%s doubles-hash=%s buckets=%lu\n", name, elapsed, hash.c_str(), d,
        static_cast<unsigned long>(result.buckets.size()));
    std::fflush(stdout);
    return hash + d;
}

} // namespace

int main(int argc, char** argv)
{
    std::printf("sse2-start-check=%s\n", midibn_ia32_bridge::sse2_choice_report());
    std::printf("analysis-path=%s\n", midibn_ia32_bridge::sse2_copies_enabled() ? "sse2" : "plain-x86");
    std::fflush(stdout);
    if (argc < 2) { std::printf("usage: midibn-sse2check-9x <song.mid> [rounds]\n"); return 2; }
    const int rounds = argc > 2 ? std::atoi(argv[2]) : 1;
    win32::Win32FileSystem files;
    std::string error;
    std::unique_ptr<platform::ByteSource> source = files.open_read(argv[1], error);
    if (!source) { std::printf("load-error=%s\n", error.c_str()); return 3; }
    std::unique_ptr<Song> song(new Song());
    LoadError loadError;
    LoadOptions options;
    if (!load_song(*source, options, *song, loadError)) { std::printf("load-error=the song could not be loaded\n"); return 3; }
    std::printf("song-events=%ld duration-us=%lld\n", static_cast<long>(models::EventSource(&song->store).count()),
        static_cast<long long>(song->duration_us));
    auto queue = std::make_shared<analysis::AnalysisConfiguration>();
    queue->simulate_slowdown = true;
    queue->service_duration_mode = models::ServiceDurationMode::ProcessingTime;
    queue->processing_us = 250;
    queue->midi_bitrate = 31250;
    queue->events_per_second = 1000;
    queue->queue_length_limit_enabled = true;
    queue->queue_length_limit = 1024;
    queue->queue_age_limit_enabled = true;
    queue->queue_age_limit_us = 5000;
    queue->overflow_policy = models::OverflowPolicy::DropNewest;
    auto gates = std::make_shared<analysis::AnalysisConfiguration>(*queue);
    gates->per_note_interval_gate_enabled = true;
    gates->delayed_note_off_enabled = true;
    gates->note_attack_limit_enabled = true;
    gates->output_rate_limit_enabled = true;
    bool same = true, skipped = false;
    double plainMs = 0, sse2Ms = 0;
    std::string chosenQ, chosenG;
    {
        double ignored = 0;   // the path chosen at start, as the player uses it
        chosenQ = run("queue-start", *song, queue, ignored);
        chosenG = run("gates-start", *song, gates, ignored);
    }
    for (int round = 0; round < rounds && !skipped; ++round) {
        midibn_ia32_bridge::force_sse2_copies(0);
        const std::string q0 = run("queue-plain", *song, queue, plainMs), g0 = run("gates-plain", *song, gates, plainMs);
        midibn_ia32_bridge::force_sse2_copies(1);
        if (!midibn_ia32_bridge::sse2_copies_enabled()) { skipped = true; same = same && q0 == chosenQ && g0 == chosenG; break; }
        const std::string q1 = run("queue-sse2", *song, queue, sse2Ms), g1 = run("gates-sse2", *song, gates, sse2Ms);
        same = same && q0 == q1 && g0 == g1 && q0 == chosenQ && g0 == chosenG;
    }
    midibn_ia32_bridge::force_sse2_copies(-1);
    if (!skipped) std::printf("time-plain-ms=%.1f time-sse2-ms=%.1f rounds=%d\n", plainMs, sse2Ms, rounds);
    std::printf("sse2-copy-compare=%s\n", !same ? "FAIL" : (skipped ? "SKIPPED (no SSE2 path here; the start path matches the plain run)" : "PASS"));
    std::fflush(stdout);
    return same ? 0 : 5;
}
