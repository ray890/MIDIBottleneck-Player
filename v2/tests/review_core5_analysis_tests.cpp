// the analysis' "Peak waiting time" when the song waits for the output (DD-607), with the engine as the judge: the engine's
// drops, and its longest queue age (read in a trial build), on the virtual clock, for the two recorded reports that changed, Preserve off.
// Usage: review_core5_analysis_tests <fixtures folder>
#include "midibn/analysis/workload_analysis.h"
#include "midibn/midi_loader.h"
#include "scenario_file.h"
#include "scenario_runner.h"
#include "win32_platform.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace midibn;

namespace {

int64_t field(const std::string& line, const char* name)
{
    const size_t at = line.find(std::string(" ") + name + "=");
    return at == std::string::npos ? -1 : std::atoll(line.c_str() + at + std::string(name).size() + 2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: name the fixtures folder\n"); return 2; }
    win32::Win32FileSystem files;
    int checks = 0, failures = 0, errors = 0;
    for (const char* name : { "models-notes.mid", "f0-all-message-types.mid" }) {
        std::string message;
        std::unique_ptr<platform::ByteSource> source = files.open_read(std::string(argv[1]) + "/" + name, message);
        auto song = std::make_shared<Song>();
        LoadError loadError;
        if (!source || !load_song(*source, LoadOptions(), *song, loadError)) { std::printf("ERROR: %s cannot be loaded\n", name); errors++; continue; }
        analysis::AnalysisSong input;
        input.events = models::EventSource(&song->store);
        input.duration_us = song->duration_us;
        for (bool paced : { true, false }) {
            auto c = std::make_shared<analysis::AnalysisConfiguration>();
            c->simulate_slowdown = true;
            c->processing_us = 7;
            c->midi_bitrate = 300;
            c->queue_length_limit_enabled = c->queue_age_limit_enabled = true;
            c->queue_length_limit = 1;
            c->queue_age_limit_us = 1;
            c->overflow_policy = models::OverflowPolicy::DropOldest;
            c->output_paced_timeline = paced;
            const analysis::WorkloadAnalysis predicted = analysis::analyze_uncached(input, 100000, c, analysis::AnalysisControl());
            for (bool preserve : { false }) {   // on: the engine takes a due chord in whole, the analysis has no such input yet
                const std::string text = std::string("format 1\nscenario wait\n  set preserve-playback-queue-on-pause-seek ") + (preserve ? "on" : "off") +
                    "\n  set simulate-slowdown on\n  service processing-time 7 300 10000\n  set queue-length-limit 1\n  set queue-age-limit-enabled on\n"
                    "  set queue-age-limit-microseconds 1\n" + (paced ? "  set output-paced-timeline on\n" : "") +
                    "  set overflow-policy drop-oldest\n  at 0 start drop 0\n";
                std::vector<harness::ScenarioDefinition> definitions;
                std::string error;
                harness::EngineRunResult result;
                if (!harness::load_scenario_file(text, "(test)", definitions, error)) { std::printf("ERROR: %s\n", error.c_str()); errors++; continue; }
                definitions[0].sends_take_time = false;
                if (!harness::run_engine_scenario(song, name, definitions[0], result)) { std::printf("ERROR: %s: %s\n", name, result.error.c_str()); errors++; continue; }
                const size_t at = result.out.rfind("FINAL ");
                const std::string line = at == std::string::npos ? "" : result.out.substr(at, result.out.find('\n', at) - at);
                const int64_t dropped = field(line, "dropped");
                checks += 2;
                if (dropped != predicted.predicted_dropped_events) { failures++; std::printf("FAIL %s, %s: engine drops %lld, analysis %lld\n", name, paced ? "song waits" : "song goes on",
                    static_cast<long long>(dropped), static_cast<long long>(predicted.predicted_dropped_events)); }
                // One message of 7 us: the next is looked at 7 us late and goes. The engine's own longest queue age is 7 us in all four cases.
                if (predicted.predicted_peak_queue_age_us != 7) { failures++; std::printf("FAIL %s, %s: longest wait %lld us instead of 7\n", name, paced ? "song waits" : "song goes on",
                    static_cast<long long>(predicted.predicted_peak_queue_age_us)); }
            }
        }
    }
    std::printf("review core 5 analysis: %d checks, %d failures, %d errors\n", checks, failures, errors);
    return errors != 0 ? 2 : failures == 0 ? 0 : 1;
}
