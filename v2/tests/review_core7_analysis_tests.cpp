// the song window's Analysis against the engine with "Preserve playback queue" on, and with "the song waits for the
// output" and an allowance above 0 (Preserve on and off). The engine runs on the harness's virtual clock, so the counts are exact.
// Usage: review_core7_analysis_tests <fixtures folder> [list]    Exit 0 = passed, 1 = a check failed, 2 = could not run.
#include "midibn/analysis/workload_analysis.h"
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "scenario_binder.h"
#include "lockstep_scheduler.h"
#include "scenario_file.h"
#include "scenario_runner.h"
#include "win32_platform.h"
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// The harness has no scenario line for the allowance, and its result does not carry the queue figures: the runner is built into this
// test, and its setup steps get one more (extra_setup).
namespace midibn { namespace harness {
SetupAction extra_setup;
int64_t wake_late_us = 0;   // every timed wake-up of the worker comes this much after its time (review_core8)
int64_t late(int64_t deadline) { return wake_late_us > 0 && deadline < INT64_MAX / 2 ? deadline + wake_late_us : deadline; }
bool bind_with_extra(const ScenarioDefinition& definition, int64_t duration, BoundScenario& scenario, std::string& error)
{
    if (!bind_scenario(definition, duration, scenario, error)) return false;
    if (extra_setup) scenario.setup.push_back(extra_setup);
    return true;
}
} }
#define bind_scenario bind_with_extra
#define release_to_deadline(at) release_to_deadline(late(at))
#include "../harness/engine/scenario_runner.cpp"
#undef release_to_deadline
#undef bind_scenario

using namespace midibn;

namespace {

struct Policy { models::OverflowPolicy value; const char* key; bool age; };
struct Case { int32_t limit; int64_t service, age; bool simulate, paced; int64_t allowance; bool preserve; };
struct Measured { int64_t dropped = -1, queue = 0, age = 0; std::string sent; };

Measured run_engine(const std::shared_ptr<Song>& song, const std::string& fixture, const Case& c, const Policy& p)
{
    Measured m;
    std::string text = std::string("format 1\nscenario one\n  set preserve-playback-queue-on-pause-seek ") + (c.preserve ? "on" : "off") + "\n" +
        (c.simulate ? "  set simulate-slowdown on\n" : "  set simulate-slowdown off\n  set apply-queue-limit-without-slowdown on\n") + "  service processing-time " + std::to_string(c.service) + " 31250 10000\n  set queue-length-limit " +
        std::to_string(c.limit) + "\n";
    if (c.age > 0) text += "  set queue-age-limit-enabled on\n  set queue-age-limit-microseconds " + std::to_string(c.age) + "\n";
    if (c.paced) text += "  set output-paced-timeline on\n";
    text += std::string("  set overflow-policy ") + p.key + "\n  at 0 start drop 0\n";
    std::vector<harness::ScenarioDefinition> definitions;
    std::string error;
    if (!harness::load_scenario_file(text, "(test)", definitions, error)) { std::printf("ERROR: %s\n", error.c_str()); return m; }
    definitions[0].sends_take_time = false;
    auto last = std::make_shared<Measured>();
    const int64_t allowance = c.allowance;
    harness::extra_setup = [last, allowance](engine::PlaybackEngine& e) {
        e.set_output_paced_allowance_microseconds(allowance);
        engine::PlaybackEngine* engine = &e;
        e.set_playback_ended_handler([last, engine] {
            const engine::PlaybackSnapshot s = engine->snapshot();
            last->dropped = s.dropped_events;
            last->queue = s.maximum_queue_length;
            last->age = s.maximum_queue_age_microseconds;
        });
        return engine::EngineError();
    };
    harness::EngineRunResult result;
    if (!harness::run_engine_scenario(song, fixture, definitions[0], result)) { std::printf("ERROR: %s: %s\n", fixture.c_str(), result.error.c_str()); return m; }
    last->sent = result.out;
    return *last;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: name the fixtures folder\n"); return 2; }
    const bool list = argc > 2 && !std::strcmp(argv[2], "list");
    const Policy policies[] = { { models::OverflowPolicy::DropNewest, "drop-newest", false }, { models::OverflowPolicy::DropOldest, "drop-oldest", true },
        { models::OverflowPolicy::ClearBufferAndCatchUp, "clear-buffer-and-catch-up", true },
        { models::OverflowPolicy::DropIncomingCompleteNotes, "drop-incoming-complete-notes", false },
        { models::OverflowPolicy::DropOldestCompleteNote, "drop-oldest-complete-note", true }, { models::OverflowPolicy::DropBackgroundNotes, "drop-background-notes", false } };
    const Case cases[] = {
        { 2, 1500, 0, true, false, 0, true }, { 8, 1500, 0, true, false, 0, true }, { 32, 1500, 0, true, false, 0, true }, { 1, 3000, 0, true, false, 0, true },
        { 8, 0, 0, true, false, 0, true }, { 8, 1500, 20000, true, false, 0, true }, { 1, 7, 1, true, false, 0, true },
        { 2, 1500, 0, true, true, 0, true }, { 8, 1500, 0, true, true, 0, true }, { 1, 7, 1, true, true, 0, true }, { 8, 1500, 20000, true, true, 0, true },
        { 2, 1500, 0, true, true, 5000, true }, { 8, 1500, 0, true, true, 5000, true }, { 8, 1500, 0, true, true, 20000, true }, { 8, 1500, 20000, true, true, 5000, true },
        { 2, 1500, 0, true, true, 5000, false }, { 8, 1500, 0, true, true, 5000, false }, { 8, 1500, 0, true, true, 20000, false }, { 8, 1500, 20000, true, true, 5000, false },
        // the default allowance
        { 2, 1500, 0, true, true, 125000, true }, { 8, 1500, 0, true, true, 125000, true }, { 200, 1500, 0, true, true, 125000, true }, { 8, 1500, 20000, true, true, 125000, true }, { 8, 1500, 200000, true, true, 125000, true },
        { 2, 1500, 0, true, true, 125000, false }, { 8, 1500, 0, true, true, 125000, false }, { 200, 1500, 0, true, true, 125000, false }, { 8, 1500, 20000, true, true, 125000, false }, { 8, 1500, 200000, true, true, 125000, false },
        { 4, 1500, 0, false, false, 0, true }, { 4, 1500, 0, false, false, 0, false } };
    win32::Win32FileSystem files;
    int checks = 0, failures = 0, errors = 0;
    int64_t drops = 0;
    for (const char* name : { "models-dense.mid", "models-notes.mid", "many-tracks-ties.mid", "index-chase-rich.mid", "f0-all-message-types.mid" }) {
        std::string message;
        std::unique_ptr<platform::ByteSource> source = files.open_read(std::string(argv[1]) + "/" + name, message);
        auto song = std::make_shared<Song>();
        LoadError loadError;
        if (!source || !load_song(*source, LoadOptions(), *song, loadError)) { std::printf("ERROR: %s cannot be loaded\n", name); errors++; continue; }
        analysis::AnalysisSong input;
        input.events = models::EventSource(&song->store);
        input.duration_us = song->duration_us;
        for (const Case& c : cases) for (const Policy& p : policies) {
            if (c.age > 0 && !p.age) continue;
            if (!c.simulate && p.value != models::OverflowPolicy::DropNewest && p.value != models::OverflowPolicy::DropIncomingCompleteNotes) continue;
            auto a = std::make_shared<analysis::AnalysisConfiguration>();
            a->simulate_slowdown = c.simulate;
            a->processing_us = c.service;
            a->queue_length_limit_enabled = true;
            a->queue_length_limit = c.limit;
            a->queue_age_limit_enabled = c.age > 0;
            a->queue_age_limit_us = c.age;
            a->output_paced_timeline = c.paced;
            a->output_paced_allowance_us = c.allowance;
            a->overflow_policy = p.value;
            a->preserve_playback_queue = c.preserve;
            const analysis::WorkloadAnalysis predicted = analysis::analyze_uncached(input, 100000, a, analysis::AnalysisControl());
            const Measured e = run_engine(song, name, c, p);
            if (e.dropped < 0) { errors++; continue; }
            drops += e.dropped;
            // The largest queue and the longest wait are printed, not judged: the engine also counts the messages that set the
            // channels up before the first note.
            checks++;
            const bool same = e.dropped == predicted.predicted_dropped_events;
            if (!same) failures++;
            if (!same || list) std::printf("%s %s %s limit %d, %d us, age %d, %s%s allowance %d, Preserve %s: dropped engine %lld analysis %lld; queue %lld %d; wait %lld %lld\n",
                same ? "ok  " : "FAIL", name, p.key, c.limit, static_cast<int>(c.service), static_cast<int>(c.age), c.simulate ? "" : "no slowdown, ", c.paced ? "song waits" : "song goes on",
                static_cast<int>(c.allowance), c.preserve ? "on" : "off", static_cast<long long>(e.dropped), static_cast<long long>(predicted.predicted_dropped_events),
                static_cast<long long>(e.queue), predicted.predicted_maximum_occupancy, static_cast<long long>(e.age), static_cast<long long>(predicted.predicted_peak_queue_age_us));
        }
    }
    std::printf("review core 7 analysis: %d checks, %d failures, %d errors (%lld drops)\n", checks, failures, errors, static_cast<long long>(drops));
    return errors != 0 || drops == 0 ? 2 : failures == 0 ? 0 : 1;
}
