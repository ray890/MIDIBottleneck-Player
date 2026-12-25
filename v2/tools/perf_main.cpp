// midibn-perf: one timed load in a fresh process; key=value output that
// matches the v1 harness `perf-load` keys.
//
//   midibn-perf <midi>               load only
//   midibn-perf --analysis <midi>    load, then three timed Analysis runs with
//                                    fixed configurations (measurement only)
//   midibn-perf --micro <midi>       load, then time small simple workloads (event views, copies, 64-bit
//                                    division, double conversion) for build-to-build A/B comparisons
//   midibn-perf --stages <midi>      load with the time spent in each load stage
//                                    (options may be combined)
//   midibn-perf --routing <midi>    load, then time track-routing compile_route with default settings
//   midibn-perf --engine <midi>      load, then play the song to its end in Queue mode on the real engine
//                                    under the lock-step virtual clock into a recording no-device output;
//                                    prints wall time and events per second (see run_engine)
//   midibn-perf --engine-real <midi> load, then play the song on the real engine with the REAL clock sped up
//                                    1000-fold (all events are due at once, so the engine, not the song, sets
//                                    the pace) into the same counting output; prints events per second
//                                    (--null-output: into an output that does nothing, the engine's own cost;
//                                    --from-ms=N --length-ms=M: play only the window starting at song time N ms with M ms of
//                                    events (either may be left out); events/s and the hash are of that window
//                                    --densest=S: print the start (ms) of the densest S-second window by note-ons (any mode)
//                                    --output=kdmapi|winmm|winmm-direct[:name]: also send every message to that real output (WinMM: the
//                                    first device whose name contains `name`, default OmniMIDI); prints the time spent
//                                    inside its calls (sound plays; never changes a device or setting)
//                                    --repeat=N: N plays after one load, one result block each;
//                                    --profile: also sample where the threads spend their time, see
//                                    sampling_profiler.h; needs a build with symbols; with --analysis it
//                                    samples the queue and gates runs instead; does nothing in XP builds)
//
// The Analysis mode runs midibn::analysis::analyze at the default resolution
// for the song, each time with a fresh cache so the base scan is included:
//   base    no configuration: the workload scan only
//   queue   queue projection: slowdown simulation, 1024-event and 5 ms limits
//   gates   gate projection: Per-note interval, Delayed NoteOff, Note start
//           rate and Output rate gates all on (all four gate projections)
// It prints each run's time and a hash of every result field (including the
// bit patterns of the doubles), so two builds can be compared bit for bit.
#include "midibn/analysis/workload_analysis.h"
#if defined(MIDIBN_IA32_SSE2_COPIES_BUILT)
#include "../core/src/sse2/sse2_bridge.h"
#endif
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "midibn/routing/track_routing.h"
#include "midibn/routing/route_plan_view.h"
#include "lockstep_services.h"
#include "densest_window.h"
#include "sampling_profiler.h"
#include "tool_support.h"
#include "win32_timing.h"
#include "kdmapi_midi_output.h"
#include "winmm_direct_output.h"
#include "winmm_midi_output.h"
#include <mmsystem.h>   // MIDIHDR for --output=winmm-fake

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {

using namespace midibn;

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

std::string run_analysis(const char* name, const Song& song, std::shared_ptr<const analysis::AnalysisConfiguration> configuration,
    bool profile = false)
{
    analysis::AnalysisSong input;
    input.events = models::EventSource(&song.store);
    input.duration_us = song.duration_us;
    int64_t bucket = analysis::default_resolution(song.duration_us);
    analysis::WorkloadCache cache;
    analysis::AnalysisControl control;
    tools::SamplingProfiler profiler;
    // --profile with --analysis: the Analysis runs on this thread, so no thread is left out (0).
    if (profile) profiler.start(0, 100);
    int64_t start = win32::performance_counter();
    analysis::WorkloadAnalysis result = analysis::analyze(input, bucket, configuration, cache, control);
    double elapsed = win32::milliseconds_since(start);
    if (profile) {
        profiler.stop();
        std::printf("profile-analysis=%s\n", name);
        if (!profiler.report(30)) std::printf("profile-unavailable=dbghelp could not be loaded\n");
    }
    uint64_t doubleHash = 0;
    std::string hash = result_hash(result, doubleHash);
    std::printf("analysis-%s-ms=%.1f\n", name, elapsed);
    std::printf("analysis-%s-buckets=%lld\n", name, static_cast<long long>(result.buckets.size()));
    std::printf("analysis-%s-state=%d\n", name, static_cast<int>(result.projection_state));
    std::printf("analysis-%s-hash=%s\n", name, hash.c_str());
    std::printf("analysis-%s-doubles-hash=%016llx\n", name, static_cast<unsigned long long>(doubleHash));
    char d[24];
    std::snprintf(d, sizeof d, "%016llx", static_cast<unsigned long long>(doubleHash));
    return hash + d;
}

// --micro: small, simple workloads timed one by one, to locate where one x86 build (for instance the XP release
// build, /arch:IA32) is slower than another (the SSE2 build). Each prints its time and a checksum (the checksums must
// be equal between builds). See XP_COST_LOG.md, 2026-10-16.
void run_micro(const Song& song)
{
    using models::EventSource;
    using models::EventView;
    EventSource events(&song.store);
    const int32_t count = events.count();
    volatile uint32_t sink = 0;
    auto timed = [&](const char* name, auto&& body) {
        int64_t start = win32::performance_counter();
        uint64_t check = body();
        double elapsed = win32::milliseconds_since(start);
        sink = sink + static_cast<uint32_t>(check);
        std::printf("micro-%s-ms=%.1f\nmicro-%s-check=%016llx\n", name, elapsed, name, static_cast<unsigned long long>(check));
    };
    // Reading every event as a decoded 48-byte view (what the Analysis projections and the gates do per event).
    timed("view-read", [&]() -> uint64_t {
        uint64_t sum = 0;
        for (int32_t i = 0; i < count; ++i) {
            EventView v = events.at(i);
            sum += static_cast<uint64_t>(v.micros) + v.data_length + v.bytes[1];
        }
        return sum;
    });
    // Reading only the time of every event (no view).
    timed("micros-read", [&]() -> uint64_t {
        uint64_t sum = 0;
        for (int32_t i = 0; i < count; ++i) sum += static_cast<uint64_t>(events.micros_at(i));
        return sum;
    });
    // Copying views between two arrays of 128 (the gates' per-pitch arrays and emission buffers).
    timed("view-copy", [&]() -> uint64_t {
        std::vector<EventView> a(128), b(128);
        for (int32_t i = 0; i < 128; ++i) a[static_cast<size_t>(i)] = events.at(i % std::max(1, count));
        uint64_t sum = 0;
        for (int round = 0; round < 40000; ++round) {
            for (size_t i = 0; i < 128; ++i) b[i] = a[(i + static_cast<size_t>(round)) & 127];
            sum += static_cast<uint64_t>(b[static_cast<size_t>(round) & 127].micros);
            std::swap(a, b);
        }
        return sum;
    });
    // The same copies with a plain 48-byte structure that keeps the compiler's own copy (what EventView did on every
    // build before DD-095; on /arch:IA32 a `rep movs`).
    timed("pod48-copy", [&]() -> uint64_t {
        struct Pod48 { int64_t a, micros; int32_t c[8]; };
        static_assert(sizeof(Pod48) == 48, "48 bytes like EventView");
        std::vector<Pod48> a(128), b(128);
        for (int32_t i = 0; i < 128; ++i) {
            a[static_cast<size_t>(i)] = Pod48();
            a[static_cast<size_t>(i)].micros = events.micros_at(i % std::max(1, count));
        }
        uint64_t sum = 0;
        for (int round = 0; round < 40000; ++round) {
            for (size_t i = 0; i < 128; ++i) b[i] = a[(i + static_cast<size_t>(round)) & 127];
            sum += static_cast<uint64_t>(b[static_cast<size_t>(round) & 127].micros);
            std::swap(a, b);
        }
        return sum;
    });
    // 64-bit division and remainder by a run-time divisor (a library call on every 32-bit build).
    timed("div64", [&]() -> uint64_t {
        int64_t divisor = 5000 + (count & 1);
        uint64_t sum = 0;
        for (int32_t i = 0; i < count; ++i) {
            int64_t m = events.micros_at(i);
            sum += static_cast<uint64_t>(m / divisor) + static_cast<uint64_t>(m % divisor);
        }
        return sum;
    });
    // Integer to double and back, and double division (x87 on /arch:IA32, SSE2 otherwise).
    timed("double-convert", [&]() -> uint64_t {
        double acc = 0;
        uint64_t sum = 0;
        for (int32_t i = 0; i < count; ++i) {
            double seconds = static_cast<double>(events.micros_at(i)) / 1000000.0;
            acc += seconds;
            sum += static_cast<uint64_t>(static_cast<int64_t>(seconds * 1000.0));
        }
        uint64_t bits;
        std::memcpy(&bits, &acc, sizeof bits);
        return sum ^ bits;
    });
}

// --stages: wall time between the first progress report of each load stage
// (the monitor adds a small, constant cost per report).
struct StageTimer : midibn::LoadMonitor {
    int64_t start = 0;
    std::vector<std::pair<std::string, int64_t>> firsts;
    void progress(const midibn::LoadProgress& p) override
    {
        if (firsts.empty() || firsts.back().first != p.stage) firsts.push_back({ p.stage, win32::performance_counter() });
    }
    bool cancellation_requested() override { return false; }
    void print(int64_t end) const
    {
        for (size_t i = 0; i < firsts.size(); ++i) {
            int64_t stop = i + 1 < firsts.size() ? firsts[i + 1].second : end;
            if (stop < firsts[i].second) continue;
            std::string key = firsts[i].first;
            for (char& c : key) if (c == ' ') c = '-';
            std::printf("stage-%s-ms=%.1f\n", key.c_str(), (stop - firsts[i].second) * 1000.0 / frequency());
        }
    }
    static double frequency()
    {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }
};

// --engine: plays the whole song to its end in Queue mode (default settings: Simulate slowdown with a
// 0 us processing time, so every due event is sent immediately) on the real engine and its real worker
// thread, under the lock-step virtual clock (platform/virtual/lockstep_services.h), into a recording
// no-device output that counts what it receives and hashes it. Virtual time moves only when the driver
// releases the worker's timed waits, so the wall time measures the engine's own work (admission,
// dispatch, publication) plus the thread hand-off at each timed wait, never a real sleep. The hash lets
// two builds be compared for identical output.
class CountingOutput : public platform::NullMidiOutput {
public:
    uint64_t shorts = 0, longs = 0;
    Fnv hash;
    // (--from-ms/--length-ms): with a limit, the first `limit` messages are counted and hashed, the rest are
    // ignored and `window_done` is set, so the window ends at the same message every run (the hash is of the window only).
    uint64_t limit = 0;
    std::atomic<int> window_done{ 0 };
    // (--output=kdmapi|winmm): every message is also handed to this real output, and the time spent in
    // its calls is counted (QueryPerformanceCounter around each call), so the wall time splits into ours and the output's.
    std::shared_ptr<platform::MidiOutput> inner;
    int64_t innerTicks = 0;
    uint64_t innerCalls = 0, innerSlowCalls = 0;   // slow: over 100 microseconds
    int64_t slowLimitTicks = 0;
    bool timeCalls = true;   // --output-untimed: false (two clock reads per message cost about 30 ns)
    // (measurement only; --output=kdmapi-raw|kdmapi-nobuf with --output-untimed): OmniMIDI's SendDirectData or
    // SendDirectDataNoBuf called straight from here, without the KDMAPI output object, to split the cost between ours and OmniMIDI's.
    void(__stdcall* rawShort)(unsigned long) = nullptr;
    // one status object for the whole run, as the engine's send_failure_ (a status built per message is not
    // part of the player's send path; it cost this harness a string construction and destruction per message).
    platform::OutputStatus innerFailure;
    // (--output=kdmapi-array): the window's messages, collected instead of sent.
    std::vector<uint32_t> capture;
    bool capturing = false;
    // (--output=kdmapi-fast --output-untimed): the engine's direct entry path (KDMAPI's direct_short_entry) with the
    // counting kept: the engine calls fast_entry, which counts and hashes as try_send_short does, then OmniMIDI's SendDirectData.
    static CountingOutput*& fast_self() { static CountingOutput* self = nullptr; return self; }
    static void __stdcall fast_entry(unsigned long message)
    {
        CountingOutput* s = fast_self();
        if (s->over_limit()) return;
        ++s->shorts;
        s->hash.add(static_cast<uint32_t>(message));
        s->rawShort(message);
        ++s->innerCalls;
    }
    DirectShortEntry direct_short_entry() const override { return fast_self() == this ? &fast_entry : nullptr; }
    // (--output=winmm-direct --output-untimed): the engine's call form (the direct WinMM output's
    // direct_short_call) with the counting kept, as the player's engine uses it on that output: the engine calls
    // call_entry with the output's fixed arguments, which counts and hashes as try_send_short does, then the driver's entry.
    static CountingOutput*& call_self() { static CountingOutput* self = nullptr; return self; }
    mutable DirectShortCall innerCall;
    uint64_t directCalls = 0;
    static uint32_t __stdcall call_entry(uint32_t first, uint32_t second, uintptr_t third, uintptr_t message, uintptr_t last)
    {
        CountingOutput* s = call_self();
        if (s->over_limit()) return 0;
        ++s->shorts;
        s->hash.add(static_cast<uint32_t>(message));
        ++s->innerCalls;
        ++s->directCalls;
        return s->innerCall.function(first, second, third, message, last);
    }
    bool direct_short_call(DirectShortCall& call) const override
    {
        if (call_self() != this || !inner || !inner->direct_short_call(innerCall)) return false;
        call = innerCall;
        call.function = &call_entry;
        return true;
    }
    bool finish_direct_short_call(uint32_t packed, uint32_t answer, platform::OutputStatus&) override
    {
        inner->finish_direct_short_call(packed, answer, innerFailure);   // counted and hashed by call_entry already
        return true;
    }
    void timed_inner(uint32_t packed)
    {
        if (!timeCalls) {
            if (capturing) { capture.push_back(packed); return; }
            if (rawShort != nullptr) { rawShort(packed); ++innerCalls; return; }
            inner->try_send_short(packed, innerFailure);
            ++innerCalls;
            return;
        }
        const int64_t a = win32::performance_counter();
        inner->try_send_short(packed, innerFailure);
        const int64_t d = win32::performance_counter() - a;
        innerTicks += d;
        ++innerCalls;
        if (d > slowLimitTicks) ++innerSlowCalls;
    }
    void begin_send_batch() override { if (inner) inner->begin_send_batch(); }
    void end_send_batch() override { if (inner) inner->end_send_batch(); }
    void flush_send_batch() override { if (inner) inner->flush_send_batch(); }
    bool over_limit()
    {
        if (limit == 0) return false;
        if (shorts + longs >= limit) { window_done.store(1); return true; }
        return false;
    }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (over_limit()) return platform::OutputStatus::success();
        ++shorts;
        hash.add(packed);
        if (inner) timed_inner(packed);
        return platform::OutputStatus::success();
    }
    // the engine's burst path calls this form; same counting, no status object (as the None output).
    bool try_send_short(uint32_t packed, platform::OutputStatus&) override
    {
        if (over_limit()) return true;
        ++shorts;
        hash.add(packed);
        if (inner) timed_inner(packed);
        return true;
    }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override
    {
        if (over_limit()) return platform::OutputStatus::success();
        ++longs;
        hash.add(0x100000000ull | fragment.length);
        for (size_t i = 0; i < fragment.length; ++i) hash.add(fragment.data[i]);
        if (inner) inner->send_long(fragment);
        return platform::OutputStatus::success();
    }
};

int run_engine(const Song& song, const std::string& path)
{
    std::shared_ptr<lockstep::LockStepEngineServices> services = std::make_shared<lockstep::LockStepEngineServices>(120000);
    std::shared_ptr<CountingOutput> output = std::make_shared<CountingOutput>();
    std::atomic<int> ended(0), failed(0);
    std::string failure;
    engine::PlaybackSnapshot snapshot;
    engine::EngineError error;
    bool idle = false;
    double elapsed = 0;
    {
        engine::PlaybackEngine playback(services);
        playback.set_playback_ended_handler([&] { ended++; });
        playback.set_playback_failed_handler([&](const engine::EngineError& e) { failure = e.message; failed++; });
        std::shared_ptr<engine::PlaybackSong> playbackSong = engine::make_playback_song(song, path, nullptr);
        int64_t start = win32::performance_counter();
        services->command([&] { error = playback.start(playbackSong, output, engine::ProcessingMode::Queue, 0, false); });
        idle = services->run_until_idle();
        elapsed = win32::milliseconds_since(start);
        snapshot = playback.snapshot();
    }
    std::printf("engine-mode=queue-lockstep-virtual-clock\n");
    std::printf("engine-start-ok=%d\n", error.ok() ? 1 : 0);
    std::printf("engine-finished=%d\n", idle && !services->hung() && ended.load() == 1 && failed.load() == 0 ? 1 : 0);
    if (failed.load() != 0) std::printf("engine-failure=%s\n", failure.c_str());
    std::printf("engine-wall-ms=%.1f\n", elapsed);
    std::printf("engine-events-processed=%lld\n", static_cast<long long>(snapshot.processed_events));
    std::printf("engine-events-per-second=%.0f\n", elapsed > 0 ? snapshot.processed_events * 1000.0 / elapsed : 0.0);
    std::printf("engine-virtual-us=%lld\n", static_cast<long long>(services->now()));
    std::printf("engine-timed-waits=%lld\n", static_cast<long long>(services->parks()));
    std::printf("engine-spins=%lld\n", static_cast<long long>(services->spins()));
    std::printf("engine-output-short=%llu\n", static_cast<unsigned long long>(output->shorts));
    std::printf("engine-output-long=%llu\n", static_cast<unsigned long long>(output->longs));
    std::printf("engine-output-hash=%016llx\n", static_cast<unsigned long long>(output->hash.h));
    return error.ok() && idle && ended.load() == 1 && failed.load() == 0 ? 0 : 1;
}

// --engine-real: the real Win32 services (QueryPerformanceCounter, kernel events, waitable timer, worker thread
// at above-normal priority) with the clock running 1000 times faster than real time, so a song of minutes is
// due within a fraction of a second and the worker is busy all the time: wall time per event is the engine's own
// per-event cost (locks, clock reads, publication, dispatch) without the lock-step hand-offs.
class FastClock : public platform::Clock {
public:
    FastClock() : origin_(base_.now_ticks()) {}
    int64_t now_ticks() const override { return origin_ + (base_.now_ticks() - origin_) * 1000; }
    int64_t frequency() const override { return base_.frequency(); }
private:
    win32::QpcClock base_;
    int64_t origin_;
};

class FastServices : public platform::EngineServices {
public:
    platform::Clock& clock() override { return clock_; }
    std::unique_ptr<platform::WakeEvent> create_wake_event(platform::WakeEventRole role, bool initiallySet,
        bool autoReset) override { return inner_.create_wake_event(role, initiallySet, autoReset); }
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override
    { return inner_.create_waiter(wake, error); }
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority,
        const char* name, platform::PlatformError& error) override
    { return inner_.start_thread(std::move(body), priority, name, error); }
private:
    win32::Win32EngineServices inner_;
    FastClock clock_;
};

// the song time (ms) of the densest window of `seconds` seconds, by note-on events (velocity above 0), and by all
// events; the window starts at an event. For choosing --from-ms of a playback measurement.
void run_densest(const Song& song, double seconds)
{
    const int32_t count = static_cast<int32_t>(song.store.count());
    std::vector<int64_t> noteOn, all;
    all.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        const models::EventView v = models::EventView::from_store(song.store, i);
        all.push_back(v.micros);
        if (v.kind == EventKind::NoteOn && v.bytes[2] != 0) noteOn.push_back(v.micros);
    }
    const int64_t span = static_cast<int64_t>(seconds * 1e6);
    int64_t startNotes, startAll;
    long long countNotes, countAll;
    tools::densest_window(noteOn, span, startNotes, countNotes);
    tools::densest_window(all, span, startAll, countAll);
    long long eventsInNoteWindow = 0;
    for (int64_t t : all) if (t >= startNotes && t < startNotes + span) ++eventsInNoteWindow;
    std::printf("densest-window-seconds=%.3f\n", seconds);
    std::printf("densest-note-on-start-ms=%lld\n", static_cast<long long>(startNotes / 1000));
    std::printf("densest-note-on-count=%lld\n", countNotes);
    std::printf("densest-note-on-window-events=%lld\n", eventsInNoteWindow);
    std::printf("densest-events-start-ms=%lld\n", static_cast<long long>(startAll / 1000));
    std::printf("densest-events-count=%lld\n", countAll);
    std::printf("song-duration-ms=%lld\n", static_cast<long long>(song.duration_us / 1000));
}

// the real output for --output=kdmapi|winmm[:device name] (default name OmniMIDI), or null.
std::string g_realOutput;
bool g_outputUntimed = false;   // --output-untimed: no clock reads around the real output's calls
int64_t qpc_frequency() { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }

// --output=winmm-fake: the standard WinMM output (the 9x player's output) on an injected no-op driver
// table, handed to the engine directly (no counting wrapper), so the engine takes exactly the player's WinMM path
// (the call form inside a batch) and no device is opened. The no-op calls hash what they get, so two builds can be
// compared for identical output.
uint64_t g_fakeWinmmHash = 1469598103934665603ull;
uint64_t g_fakeWinmmShorts = 0;
uint64_t g_fakeWinmmLongs = 0;
void fake_winmm_take(uint32_t message) { g_fakeWinmmHash = (g_fakeWinmmHash ^ message) * 1099511628211ull; ++g_fakeWinmmShorts; }
uint32_t __stdcall fake_winmm_short_call(uint32_t, uint32_t, uintptr_t, uintptr_t message, uintptr_t)
{ fake_winmm_take(static_cast<uint32_t>(message)); return 0; }
std::shared_ptr<platform::MidiOutput> make_fake_winmm()
{
    win32::WinMmMidiOutput::Api table;
    table.short_msg = [](void*, uint32_t message) -> uint32_t { fake_winmm_take(message); return 0; };
    table.prepare_header = [](void*, void*, uint32_t) -> uint32_t { return 0; };
    table.long_msg = [](void*, void* header, uint32_t) -> uint32_t {
        MIDIHDR* h = static_cast<MIDIHDR*>(header);
        for (DWORD i = 0; i < h->dwBufferLength; ++i) g_fakeWinmmHash = (g_fakeWinmmHash ^ static_cast<uint8_t>(h->lpData[i])) * 1099511628211ull;
        ++g_fakeWinmmLongs;
        h->dwFlags |= MHDR_DONE;
        return 0;
    };
    table.unprepare_header = [](void*, void*, uint32_t) -> uint32_t { return 0; };
    table.reset = [](void*) -> uint32_t { return 0; };
    table.error_text = [](uint32_t code) -> std::wstring { return L"fake " + std::to_wstring(code); };
    table.short_call = fake_winmm_short_call;
    return std::make_shared<win32::WinMmMidiOutput>(table);
}
// QueryProcessCycleTime is a Vista API (missing from the XP toolset's SDK): looked up at run time; 0 when absent.
bool g_cyclesAvailable = true;
uint64_t process_cycles()
{
    using Fn = BOOL(WINAPI*)(HANDLE, PULONG64);
    static Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryProcessCycleTime")));
    ULONG64 c = 0;
    if (!fn || !fn(GetCurrentProcess(), &c)) { g_cyclesAvailable = false; return 0; }
    return c;
}

// measurement only: --omni-probe with a kdmapi output, x64): how many of the messages handed to
// OmniMIDI its event thread really passes on. OmniMIDI 14.8.5 (x64, from its disassembly, offsets from the module base):
// SendDirectData (0x19320) calls the pointer at 0xB5C98 (0xE740 when buffered), which writes the message into a ring of
// 64-byte slots (base pointer 0xB95A8, slot count 0xB95B0, read index 0xB95B8, write index 0xB95C0); with DontMissNotes
// (0xB5D10) off, a full ring overwrites the slot at the write index. The event thread's ring readers (0xE4D0, 0xE540) hand each
// message read to the function at 0xB5E78. The probe checks those instruction bytes, then (in this process's memory only; no
// file, setting or registry is touched) puts a counting forwarder in that pointer for the run and restores it afterwards.
// Any other OmniMIDI build: the probe reports itself unavailable and changes nothing.
struct OmniProbe {
    typedef uint64_t(*EventFn)(uint32_t);
    static std::atomic<uint64_t>& consumed() { static std::atomic<uint64_t> c{ 0 }; return c; }
    static EventFn& original() { static EventFn f = nullptr; return f; }
    static uint64_t counting(uint32_t message)
    {
        consumed().store(consumed().load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);   // the event thread only
        return original()(message);
    }
    uintptr_t base = 0;
    bool installed = false;
    static bool rip_target_is(uintptr_t base, uintptr_t at, const unsigned char* prefix, size_t n, uintptr_t target)
    {
        if (std::memcmp(reinterpret_cast<const void*>(base + at), prefix, n) != 0) return false;
        int32_t disp;
        std::memcpy(&disp, reinterpret_cast<const void*>(base + at + n), 4);
        return base + at + n + 4 + static_cast<intptr_t>(disp) == base + target;
    }
    std::string install()
    {
#ifdef _WIN64
        HMODULE omni = GetModuleHandleW(L"OmniMIDI.dll");
        if (omni == nullptr) return "OmniMIDI.dll not loaded";
        base = reinterpret_cast<uintptr_t>(omni);
        static const unsigned char sendData[] = { 0x89, 0x4C, 0x24, 0x08, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x05 };
        static const unsigned char readOne[] = { 0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x05 };
        static const unsigned char loadFn[] = { 0x48, 0x8B, 0x05 };
        if (!rip_target_is(base, 0x19320, sendData, sizeof sendData, 0xB5C98) || !rip_target_is(base, 0xE4D0, readOne, sizeof readOne, 0xB95B8)
            || !rip_target_is(base, 0xE519, loadFn, sizeof loadFn, 0xB5E78) || !rip_target_is(base, 0xE5CB, loadFn, sizeof loadFn, 0xB5E78))
            return "not the OmniMIDI 14.8.5 x64 layout";
        if (*reinterpret_cast<uintptr_t*>(base + 0xB5C98) != base + 0xE740) return "OmniMIDI is not in its buffered mode";
        original() = *reinterpret_cast<EventFn*>(base + 0xB5E78);
        if (original() == nullptr) return "no event function";
        consumed().store(0);
        InterlockedExchangePointer(reinterpret_cast<PVOID*>(base + 0xB5E78), reinterpret_cast<PVOID>(&counting));
        installed = true;
        return std::string();
#else
        return "x64 only";
#endif
    }
    void remove()
    {
        if (!installed) return;
        InterlockedExchangePointer(reinterpret_cast<PVOID*>(base + 0xB5E78), reinterpret_cast<PVOID>(original()));
        installed = false;
    }
    uint64_t read_index() const { return *reinterpret_cast<volatile uint64_t*>(base + 0xB95B8); }
    uint64_t write_index() const { return *reinterpret_cast<volatile uint64_t*>(base + 0xB95C0); }
    uint64_t slots() const { return *reinterpret_cast<volatile uint64_t*>(base + 0xB95B0); }
    uint32_t setting(uintptr_t at) const { return *reinterpret_cast<volatile uint32_t*>(base + at); }
};
bool g_omniProbe = false;
size_t g_arrayPace = 0;   // --array-rate=R (kdmapi-array): at most R messages per second
// What OmniMIDI's event thread had passed on when the sending ended, then waits (at most 60 s) until its ring is empty and the
// count has stopped for 200 ms: the total it passed on and how long it took after the sending ended.
void probe_report(const OmniProbe& probe, uint64_t sent, double sendMs, int64_t sendStart, const char* label)
{
    const uint64_t atEnd = OmniProbe::consumed().load();
    const int64_t endTicks = win32::performance_counter();
    uint64_t last = atEnd;
    int64_t lastChange = endTicks;
    const int64_t f = qpc_frequency();
    for (;;) {
        Sleep(1);
        const uint64_t now = OmniProbe::consumed().load();
        const int64_t t = win32::performance_counter();
        if (now != last) { last = now; lastChange = t; }
        if (probe.read_index() == probe.write_index() && t - lastChange > f / 5) break;
        if (t - endTicks > 60 * f) break;
    }
    const double drainMs = (lastChange - endTicks) * 1000.0 / f;
    const double totalMs = (lastChange - sendStart) * 1000.0 / f;
    std::printf("%s-sent=%llu\n%s-passed-on-by-send-end=%llu\n%s-passed-on-total=%llu\n%s-lost=%lld\n%s-drain-ms-after-send=%.1f\n"
        "%s-passed-on-per-second-during-send=%.0f\n%s-passed-on-per-second-overall=%.0f\n",
        label, static_cast<unsigned long long>(sent), label, static_cast<unsigned long long>(atEnd), label, static_cast<unsigned long long>(last),
        label, static_cast<long long>(sent) - static_cast<long long>(last), label, drainMs,
        label, sendMs > 0 ? atEnd * 1000.0 / sendMs : 0.0, label, totalMs > 0 ? last * 1000.0 / totalMs : 0.0);
}
std::shared_ptr<platform::MidiOutput> open_real_output(std::string& identity)
{
    if (g_realOutput.empty()) return nullptr;
    const size_t colon = g_realOutput.find(':');
    const std::string kind = g_realOutput.substr(0, colon);
    const std::string name = colon == std::string::npos ? std::string("OmniMIDI") : g_realOutput.substr(colon + 1);
    if (kind == "kdmapi" || kind == "kdmapi-raw" || kind == "kdmapi-nobuf" || kind == "kdmapi-fast" || kind == "kdmapi-array") {
        std::shared_ptr<win32::KdmApiMidiOutput> out = std::make_shared<win32::KdmApiMidiOutput>();
        platform::OutputStatus s = out->open(0);
        if (!s.ok()) { std::fprintf(stderr, "KDMAPI open failed: %s\n", s.message.c_str()); return nullptr; }
        identity = "kdmapi provider=" + out->provider_path();
        return out;
    }
    if (kind == "winmm-direct") {   // the driver's own modMessage, without winmm.dll in between (DD-085)
        std::shared_ptr<win32::WinMmDirectOutput> out = std::make_shared<win32::WinMmDirectOutput>();
        int64_t id = -1;
        for (const platform::OutputDeviceInfo& d : win32::WinMmMidiOutput::enumerate_devices())
            if (d.name.find(name) != std::string::npos) { id = d.device_id; break; }
        if (id < 0) { std::fprintf(stderr, "WinMM device '%s' not found\n", name.c_str()); return nullptr; }
        platform::OutputStatus s = out->open(static_cast<uint32_t>(id));
        if (!s.ok()) { std::fprintf(stderr, "direct WinMM open failed: %s\n", s.message.c_str()); return nullptr; }
        identity = "winmm-direct device=" + std::to_string(id) + " driver=" + out->driver_file();
        return out;
    }
    if (kind == "winmm") {
        std::shared_ptr<win32::WinMmMidiOutput> out = std::make_shared<win32::WinMmMidiOutput>();
        int64_t id = -1;
        for (const platform::OutputDeviceInfo& d : win32::WinMmMidiOutput::enumerate_devices())
            if (d.name.find(name) != std::string::npos) { id = d.device_id; break; }
        if (id < 0) { std::fprintf(stderr, "WinMM device '%s' not found\n", name.c_str()); return nullptr; }
        platform::OutputStatus s = out->open(static_cast<uint32_t>(id));
        if (!s.ok()) { std::fprintf(stderr, "WinMM open failed: %s\n", s.message.c_str()); return nullptr; }
        identity = "winmm device=" + std::to_string(id) + " identity=" + out->output_identity() + " module=" + win32::WinMmMidiOutput::loaded_module_path();
        return out;
    }
    std::fprintf(stderr, "unknown --output kind '%s'\n", kind.c_str());
    return nullptr;
}

int run_engine_real(const Song& song, const std::string& path, bool nullOutput = false, bool profile = false,
    long long fromMs = -1, long long lengthMs = -1)
{
    const bool windowed = fromMs >= 0 || lengthMs >= 0;
    const int64_t fromUs = fromMs > 0 ? fromMs * 1000 : 0;
    int64_t windowEvents = 0;
    if (windowed) {
        models::EventSource source(&song.store);
        const int32_t first = source.lower_bound_by_time(fromUs);
        const int32_t last = lengthMs >= 0 ? source.lower_bound_by_time(fromUs + lengthMs * 1000) : source.count();
        windowEvents = last - first;
    }
    tools::SamplingProfiler profiler;
    std::shared_ptr<FastServices> services = std::make_shared<FastServices>();
    // The counting output hashes every message (about 10 ns each); the null output does nothing, so with it the
    // figure is the engine's own cost per event (register entry DD-065).
    std::shared_ptr<CountingOutput> output = std::make_shared<CountingOutput>();
    std::shared_ptr<platform::MidiOutput> sink = output;
    std::string realIdentity;
    const bool fakeWinmm = g_realOutput == "winmm-fake";
    if (!g_realOutput.empty() && !fakeWinmm) {
        output->inner = open_real_output(realIdentity);
        if (!output->inner) return 1;
        output->slowLimitTicks = qpc_frequency() / 10000;
        output->timeCalls = !g_outputUntimed;
        const std::string kind = g_realOutput.substr(0, g_realOutput.find(':'));
        if (kind == "winmm-direct" && g_outputUntimed) CountingOutput::call_self() = output.get();   //
        if (kind == "kdmapi-raw" || kind == "kdmapi-nobuf" || kind == "kdmapi-fast" || kind == "kdmapi-array") {
            HMODULE omni = GetModuleHandleW(L"OmniMIDI.dll");
            FARPROC entry = omni ? GetProcAddress(omni, kind == "kdmapi-nobuf" ? "SendDirectDataNoBuf" : "SendDirectData") : nullptr;
            if (kind == "kdmapi-fast") CountingOutput::fast_self() = output.get();
            if (!entry || !g_outputUntimed) { std::fprintf(stderr, "%s needs OmniMIDI.dll and --output-untimed\n", kind.c_str()); return 1; }
            output->rawShort = reinterpret_cast<void(__stdcall*)(unsigned long)>(entry);
            realIdentity += " entry=" + kind;
            // kdmapi-array collects the window's messages during the engine run (nothing sent), then hands
            // them to SendDirectData from the array in a bare loop: OmniMIDI's own ceiling on this window.
            if (kind == "kdmapi-array") { output->capture.reserve(static_cast<size_t>(windowEvents > 0 ? windowEvents : 0)); output->capturing = true; }
        }
    }
    OmniProbe probe;
    if (g_omniProbe) {
        const std::string why = output->inner ? probe.install() : std::string("needs a kdmapi output");
        if (!why.empty()) std::printf("omni-probe=unavailable (%s)\n", why.c_str());
        else std::printf("omni-probe=on slots=%llu dont-miss-notes=%u velocity-filter=%u key-filter=%u\n", static_cast<unsigned long long>(probe.slots()),
            probe.setting(0xB5D10), probe.setting(0xB5D28), probe.setting(0xB5D30));
    }
    // A window with a length needs the counting output to find its end (also with --null-output).
    if (nullOutput && !(windowed && lengthMs >= 0)) sink = std::make_shared<platform::NullMidiOutput>();
    if (windowed && lengthMs >= 0) output->limit = static_cast<uint64_t>(windowEvents > 0 ? windowEvents : 1);
    if (fakeWinmm) {
        if (windowed && lengthMs >= 0) { std::fprintf(stderr, "winmm-fake plays the whole song (no --length-ms)\n"); return 1; }
        g_fakeWinmmHash = 1469598103934665603ull;
        g_fakeWinmmShorts = g_fakeWinmmLongs = 0;
        sink = make_fake_winmm();
    }
    uint64_t cyclesAtStart = 0;
    std::atomic<int> ended(0), failed(0);
    std::string failure;
    engine::PlaybackSnapshot snapshot;
    engine::EngineError error;
    double elapsed = 0;
    {
        engine::PlaybackEngine playback(services);
        playback.set_playback_ended_handler([&] { ended++; });
        playback.set_playback_failed_handler([&](const engine::EngineError& e) { failure = e.message; failed++; });
        std::shared_ptr<engine::PlaybackSong> playbackSong = engine::make_playback_song(song, path, nullptr);
        int64_t start = win32::performance_counter();
        if (profile) profiler.start(GetCurrentThreadId(), 100);
        cyclesAtStart = process_cycles();
        error = playback.start(playbackSong, sink, engine::ProcessingMode::Queue, fromUs, false);
        while (error.ok() && ended.load() == 0 && failed.load() == 0 && output->window_done.load() == 0 && win32::milliseconds_since(start) < 120000) Sleep(windowed ? 0 : 1);
        elapsed = win32::milliseconds_since(start);
        cyclesAtStart = process_cycles() - cyclesAtStart;   // (from here: the cycles the process used during the run)
        if (probe.installed) probe_report(probe, output->innerCalls, elapsed, start, "omni");
        if (profile) profiler.stop();
        snapshot = playback.snapshot();
        if (output->window_done.load() != 0) playback.stop();
    }
    if (output->capturing) {
        // kdmapi-array: the collected window straight from the array (the engine's run above sent nothing).
        output->capturing = false;
        if (probe.installed) OmniProbe::consumed().store(0);
        const std::vector<uint32_t>& v = output->capture;
        const int64_t a = win32::performance_counter();
        if (g_arrayPace == 0) for (uint32_t m : v) output->rawShort(m);
        else {
            // --array-rate=R: message i is sent no earlier than i / R seconds after the start (spinning; groups of 16),
            // so the probe shows how much OmniMIDI passes on at a steady rate.
            const int64_t f = qpc_frequency();
            for (size_t i = 0; i < v.size(); ++i) {
                if ((i & 15) == 0) {
                    const int64_t due = a + static_cast<int64_t>(static_cast<double>(i) * f / static_cast<double>(g_arrayPace));
                    while (win32::performance_counter() < due) YieldProcessor();
                }
                output->rawShort(v[i]);
            }
        }
        const double ms = win32::milliseconds_since(a);
        std::printf("array-messages=%llu\narray-ms=%.1f\narray-events-per-second=%.0f\n", static_cast<unsigned long long>(v.size()), ms, ms > 0 ? v.size() * 1000.0 / ms : 0.0);
        if (probe.installed) probe_report(probe, v.size(), ms, a, "array-omni");
    }
    probe.remove();
    if (profile && !profiler.report(25)) std::printf("profile-unavailable=dbghelp could not be loaded\n");
    std::printf("engine-mode=queue-real-clock-x1000%s\n", nullOutput ? "-null-output" : "");
    std::printf("engine-start-ok=%d\n", error.ok() ? 1 : 0);
    if (windowed) {
        std::printf("engine-window-from-ms=%lld\nengine-window-length-ms=%lld\n", fromMs > 0 ? fromMs : 0LL, lengthMs);
        std::printf("engine-window-events=%lld\nengine-window-messages=%llu\n", static_cast<long long>(windowEvents),
            static_cast<unsigned long long>(output->shorts + output->longs));
        std::printf("engine-window-note=events/s and the output hash cover this window only: the first %lld messages from the start time (the wall time includes the start of playback at that time)\n", static_cast<long long>(windowEvents));
    }
    std::printf("engine-finished=%d\n", (ended.load() == 1 || output->window_done.load() == 1) && failed.load() == 0 ? 1 : 0);
    if (failed.load() != 0) std::printf("engine-failure=%s\n", failure.c_str());
    std::printf("engine-wall-ms=%.1f\n", elapsed);
    // A window with a length counts the messages of the window (the snapshot, read at the stop, may be a few events past it).
    const long long counted = windowed && lengthMs >= 0 ? static_cast<long long>(output->shorts + output->longs) : static_cast<long long>(snapshot.processed_events);
    std::printf("engine-events-processed=%lld\n", counted);
    std::printf("engine-events-per-second=%.0f\n", elapsed > 0 ? counted * 1000.0 / elapsed : 0.0);
    std::printf("engine-ns-per-event=%.1f\n", counted > 0 ? elapsed * 1e6 / counted : 0.0);
    std::printf("engine-output-hash=%016llx\n", static_cast<unsigned long long>(output->hash.h));
    // processor cycles of the whole process during the run (QueryProcessCycleTime) per event: the worker's
    // work, the waiting main thread's polls and the start of playback; unlike the wall time, not raised by other
    // programs taking the processor.
    if (g_cyclesAvailable)
        std::printf("engine-cycles-per-event=%.1f\n", counted > 0 ? static_cast<double>(cyclesAtStart) / counted : 0.0);
    else
        std::printf("engine-cycles-per-event=not available\n");
    if (fakeWinmm)
        std::printf("winmm-fake-shorts=%llu\nwinmm-fake-longs=%llu\nwinmm-fake-hash=%016llx\n", static_cast<unsigned long long>(g_fakeWinmmShorts),
            static_cast<unsigned long long>(g_fakeWinmmLongs), static_cast<unsigned long long>(g_fakeWinmmHash));
    if (output->inner) {
        const double innerMs = output->innerTicks * 1000.0 / qpc_frequency();
        std::printf("real-output=%s\n", realIdentity.c_str());
        std::printf("real-output-calls=%llu\nreal-output-ms=%.1f\nreal-output-share=%.3f\nreal-output-ns-per-call=%.1f\nreal-output-calls-over-100us=%llu\n",
            static_cast<unsigned long long>(output->innerCalls), innerMs, elapsed > 0 ? innerMs / elapsed : 0.0,
            output->innerCalls ? innerMs * 1e6 / output->innerCalls : 0.0, static_cast<unsigned long long>(output->innerSlowCalls));
        // how many of the calls the engine made by the output's call form (the direct WinMM shortcut)
        std::printf("real-output-direct-calls=%llu\n", static_cast<unsigned long long>(output->directCalls));
        output->inner->close();
    }
    return error.ok() && (ended.load() == 1 || output->window_done.load() == 1) && failed.load() == 0 ? 0 : 1;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    using namespace midibn;
    std::vector<std::string> args = tools::utf8_arguments(argc, argv);
    bool withAnalysis = false, withStages = false, withEngine = false, withRouting = false, withEngineReal = false, compareSse2 = false;
    bool nullOutput = false, profile = false, withMicro = false;
    int repeat = 1;
    int routeTier = -1, routeCapacity = -1;
    double densestSeconds = -1;   //
    long long fromMs = -1, lengthMs = -1;
    for (size_t i = 1; i + 1 < args.size(); ++i) {
        if (args[i] == "--null-output") nullOutput = true;
        else if (args[i].compare(0, 9, "--output=") == 0) g_realOutput = args[i].substr(9);
        else if (args[i] == "--output-untimed") g_outputUntimed = true;
        else if (args[i] == "--omni-probe") g_omniProbe = true;
        else if (args[i].compare(0, 13, "--array-rate=") == 0) g_arrayPace = static_cast<size_t>(std::max(0.0, std::atof(args[i].c_str() + 13)));
        else if (args[i] == "--profile") profile = true;
        else if (args[i].compare(0, 9, "--repeat=") == 0) repeat = std::max(1, std::atoi(args[i].c_str() + 9));
        else if (args[i] == "--analysis") withAnalysis = true;
        else if (args[i] == "--micro") withMicro = true;
        else if (args[i] == "--stages") withStages = true;
        else if (args[i] == "--engine") withEngine = true;
        else if (args[i] == "--routing") withRouting = true;
        else if (args[i].compare(0, 13, "--route-tier=") == 0) { withRouting = true; routeTier = std::atoi(args[i].c_str() + 13); }
        else if (args[i].compare(0, 17, "--route-capacity=") == 0) { withRouting = true; routeCapacity = std::atoi(args[i].c_str() + 17); }
        else if (args[i] == "--engine-real") withEngineReal = true;
        else if (args[i] == "--compare-sse2") { withAnalysis = true; compareSse2 = true; }
        else if (args[i].compare(0, 10, "--densest=") == 0) densestSeconds = std::max(0.1, std::atof(args[i].c_str() + 10));
        else if (args[i].compare(0, 10, "--from-ms=") == 0) fromMs = std::max(0, std::atoi(args[i].c_str() + 10));
        else if (args[i].compare(0, 12, "--length-ms=") == 0) lengthMs = std::max(1, std::atoi(args[i].c_str() + 12));
        else { args.clear(); break; }
    }
    if (args.size() < 2) { std::fprintf(stderr, "usage: midibn-perf [--analysis] [--micro] [--stages] [--routing] [--engine] [--engine-real] [--densest=SECONDS] [--from-ms=N] [--length-ms=N] <midi>\n"); return 2; }
    const std::string& path = args.back();
    win32::Win32FileSystem files;
    std::string error;
    std::unique_ptr<platform::ByteSource> source = files.open_read(path, error);
    if (!source) { std::fprintf(stderr, "%s\n", error.c_str()); return 3; }
    std::unique_ptr<Song> song(new Song());
    LoadError loadError;
    StageTimer stages;
    LoadOptions options;
    if (withStages) options.monitor = &stages;
    win32::Win32EngineServices loadThreads;   // the player's track-parsing helpers (prompt 019)
    options.threads = &loadThreads;
    int64_t start = win32::performance_counter();
    stages.start = start;
    bool ok = load_song(*source, options, *song, loadError);
    double elapsed = win32::milliseconds_since(start);
    if (withStages) stages.print(win32::performance_counter());
    if (!ok) { std::fprintf(stderr, "%s: %s\n", loadError.type.c_str(), loadError.message.c_str()); return 1; }
    std::printf("implementation=v2-core\n");
    std::printf("architecture=%s\n", sizeof(void*) == 8 ? "x64" : "x86");
    std::printf("build=%s\n", tools::build_description().c_str());
    std::printf("events=%lld\n", static_cast<long long>(song->store.count()));
    std::printf("load-ms=%.1f\n", elapsed);
    win32::ProcessMemory memory = win32::process_memory();
    std::printf("peak-working-set-bytes=%llu\n", static_cast<unsigned long long>(memory.peak_working_set));
    std::printf("peak-private-bytes=%llu\n", static_cast<unsigned long long>(memory.peak_private));
    std::printf("private-bytes-after-load=%llu\n", static_cast<unsigned long long>(memory.current_private));
    if (withMicro) run_micro(*song);
    if (withAnalysis) {
#if defined(MIDIBN_IA32_SSE2_COPIES_BUILT)
        std::printf("analysis-path=%s\n", midibn_ia32_bridge::sse2_copies_enabled() ? "sse2" : "plain-x86");
#endif
        run_analysis("base", *song, nullptr);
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
        run_analysis("queue", *song, queue, profile);
        auto gates = std::make_shared<analysis::AnalysisConfiguration>(*queue);
        gates->per_note_interval_gate_enabled = true;
        gates->delayed_note_off_enabled = true;
        gates->note_attack_limit_enabled = true;
        gates->output_rate_limit_enabled = true;
        run_analysis("gates", *song, gates, profile);
        if (compareSse2) {
            // the XP build's two paths (plain x86 and the SSE2 copies) on the same song: results must be identical.
#if defined(MIDIBN_IA32_SSE2_COPIES_BUILT)
            bool same = true, skipped = false;
            for (int round = 0; round < 2; ++round) {
                midibn_ia32_bridge::force_sse2_copies(0);
                std::string q0 = run_analysis("queue-ia32", *song, queue), g0 = run_analysis("gates-ia32", *song, gates);
                midibn_ia32_bridge::force_sse2_copies(1);
                if (!midibn_ia32_bridge::sse2_copies_enabled()) { std::printf("sse2-copy-compare=SKIPPED (no SSE2)\n"); skipped = true; break; }
                std::string q1 = run_analysis("queue-sse2", *song, queue), g1 = run_analysis("gates-sse2", *song, gates);
                midibn_ia32_bridge::force_sse2_copies(-1);
                same = same && q0 == q1 && g0 == g1;
            }
            if (!skipped) std::printf("sse2-copy-compare=%s\n", same ? "PASS" : "FAIL");
            if (!skipped && !same) return 5;
#else
            std::printf("sse2-copy-compare=SKIPPED (not the XP IA32 build)\n");
#endif
        }
        win32::ProcessMemory after = win32::process_memory();
        std::printf("peak-working-set-bytes-after-analysis=%llu\n", static_cast<unsigned long long>(after.peak_working_set));
    }
    if (withRouting) {
        routing::RoutingSong rs;
        rs.events = models::EventSource(&song->store);
        rs.track_count = song->track_count;
        rs.duration_us = song->duration_us;
        rs.tracks = &song->tracks;
        rs.identity = &song->store;
        int64_t routeStart = win32::performance_counter();
        routing::TrackRoutingSettings routeSettings;
        if (routeTier >= 0 && routeTier <= 2) routeSettings.maximum_automatic_tier = static_cast<routing::TrackRoutingTier>(routeTier);
        if (routeCapacity >= 1 && routeCapacity <= 16) routeSettings.target_capacity = routeCapacity;
        std::shared_ptr<routing::CompiledTrackRoute> route = routing::compile_route(rs, routeSettings);
        std::printf("routing-compile-ms=%.1f\n", win32::milliseconds_since(routeStart));
        std::printf("routing-tier=%d routing-capacity=%d\n", static_cast<int>(routeSettings.maximum_automatic_tier), routeSettings.target_capacity);
        std::printf("routing-valid=%d lanes=%lld output-events=%d\n", route->is_valid() ? 1 : 0, static_cast<long long>(route->lanes.size()), route->statistics.routed_output_event_count);
        routing::RouteApplyState applyState = routing::route_apply_state(route.get(), false);
        std::printf("routing-confirmation-visible=%d apply-enabled-unchecked=%d explicit=%d errors=%lld\n",
            applyState.lossy_confirmation_visible ? 1 : 0, applyState.apply_enabled ? 1 : 0,
            route->requires_explicit_apply ? 1 : 0, static_cast<long long>(route->errors.size()));
        for (size_t e = 0; e < route->errors.size() && e < 12; ++e) std::printf("routing-error=%s\n", route->errors[e].c_str());
        win32::ProcessMemory after = win32::process_memory();
        std::printf("peak-private-bytes-after-routing=%llu\n", static_cast<unsigned long long>(after.peak_private));
        std::printf("private-bytes-after-routing=%llu\n", static_cast<unsigned long long>(after.current_private));
        if (route->is_valid()) {
            // Applying the route builds the routed event view (what playback reads).
            int64_t viewStart = win32::performance_counter();
            routing::TrackRoutedEventStore view(rs, route);
            std::printf("routed-view-ms=%.1f\n", win32::milliseconds_since(viewStart));
            std::printf("routed-view-events=%d\n", view.count());
            win32::ProcessMemory applied = win32::process_memory();
            std::printf("peak-private-bytes-after-routed-view=%llu\n", static_cast<unsigned long long>(applied.peak_private));
            std::printf("private-bytes-after-routed-view=%llu\n", static_cast<unsigned long long>(applied.current_private));
        }
    }
    if (densestSeconds > 0) run_densest(*song, densestSeconds);
    if (withEngine) return run_engine(*song, path);
    if (withEngineReal) {
        int result = 0;
        for (int i = 0; i < repeat; ++i) result |= run_engine_real(*song, path, nullOutput, profile, fromMs, lengthMs);
        return result;
    }
    return 0;
}
