// Analysis against the engine for "Clear buffer and jump to realtime" (12-23): the messages the analysis
// predicts as dropped are the messages the engine drops. The engine runs on the harness's virtual clock, so both counts are exact.
// Argument: the fixtures folder. Exit 0 = passed, 1 = a check failed, 2 = the test could not run. "list" after it: every case.
#include "midibn/analysis/workload_analysis.h"
#include "midibn/midi_loader.h"
#include "scenario_runner.h"
#include "win32_platform.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace midibn;

namespace {

struct Case { int32_t limit; int64_t service, age; bool paced; };

int64_t engine_drops(const std::shared_ptr<Song>& song, const std::string& fixture, const Case& c, bool preserve)
{
    std::string text = "format 1\nscenario clear\n  set preserve-playback-queue-on-pause-seek " + std::string(preserve ? "on" : "off") +
        "\n  set simulate-slowdown on\n  service processing-time " + std::to_string(c.service) + " 31250 10000\n  set queue-length-limit " +
        std::to_string(c.limit) + "\n";
    if (c.age > 0) text += "  set queue-age-limit-enabled on\n  set queue-age-limit-microseconds " + std::to_string(c.age) + "\n";
    if (c.paced) text += "  set output-paced-timeline on\n";
    text += "  set overflow-policy clear-buffer-and-catch-up\n  at 0 start drop 0\n";
    std::vector<harness::ScenarioDefinition> definitions;
    std::string error;
    if (!harness::load_scenario_file(text, "(test)", definitions, error)) { std::printf("ERROR: %s\n", error.c_str()); return -1; }
    definitions[0].sends_take_time = false;
    harness::EngineRunResult result;
    if (!harness::run_engine_scenario(song, fixture, definitions[0], result)) { std::printf("ERROR: %s: %s\n", fixture.c_str(), result.error.c_str()); return -1; }
    const size_t final = result.out.rfind("FINAL "), at = final == std::string::npos ? final : result.out.find(" dropped=", final);
    if (at == std::string::npos) { std::printf("ERROR: %s: no FINAL line\n", fixture.c_str()); return -1; }
    return std::atoll(result.out.c_str() + at + 9);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: name the fixtures folder\n"); return 2; }
    const bool list = argc > 2 && !std::strcmp(argv[2], "list");
    const Case cases[] = { { 2, 1500, 0, false }, { 8, 1500, 0, false }, { 32, 1500, 0, false }, { 1, 3000, 0, false }, { 8, 3000, 0, false },
        { 32, 1500, 20000, false }, { 8, 1500, 0, true } };
    win32::Win32FileSystem files;
    int checks = 0, failures = 0, clears = 0, errors = 0;
    for (const char* name : { "models-dense.mid", "models-notes.mid", "many-tracks-ties.mid", "index-chase-rich.mid", "many-events-segments.mid" }) {
        std::string message;
        std::unique_ptr<platform::ByteSource> source = files.open_read(std::string(argv[1]) + "/" + name, message);
        auto song = std::make_shared<Song>();
        LoadError loadError;
        if (!source || !load_song(*source, LoadOptions(), *song, loadError)) { std::printf("ERROR: %s cannot be loaded\n", name); errors++; continue; }
        analysis::AnalysisSong input;
        input.events = models::EventSource(&song->store);
        input.duration_us = song->duration_us;
        for (const Case& c : cases) {
            auto configuration = std::make_shared<analysis::AnalysisConfiguration>();
            configuration->simulate_slowdown = true;
            configuration->processing_us = c.service;
            configuration->queue_length_limit_enabled = true;
            configuration->queue_length_limit = c.limit;
            configuration->queue_age_limit_enabled = c.age > 0;
            configuration->queue_age_limit_us = c.age;
            configuration->output_paced_timeline = c.paced;
            configuration->overflow_policy = models::OverflowPolicy::ClearBufferAndCatchUp;
            const analysis::WorkloadAnalysis predicted = analysis::analyze_uncached(input, 100000, configuration, analysis::AnalysisControl());
            if (c.paced) {   // the song waits for the output, so no message is late (the engine's lag is 0 here)
                checks++;
                if (predicted.predicted_peak_queue_age_us != 0) { failures++; std::printf("FAIL %s, song waits: longest wait %lld us instead of 0\n", name, static_cast<long long>(predicted.predicted_peak_queue_age_us)); }
            }
            clears += static_cast<int>(predicted.predicted_buffer_clears);
            // With Preserve on the engine takes in a whole chord before it sends the first message of it, so a chord above the limit
            // is dropped whole; the analysis follows the other way. "list" shows both.
            for (bool preserve : { false, true }) {
                if (preserve && !list) continue;
                const int64_t engine = engine_drops(song, name, c, preserve);
                if (engine < 0) { errors++; continue; }
                if (!preserve) checks++;
                const bool same = engine == predicted.predicted_dropped_events;
                if (!same && !preserve) failures++;
                if (!same || list) std::printf("%s %s limit %d, %d us per message, %d us waiting, %s, Preserve %s: engine %lld, analysis %lld\n",
                    same ? "ok  " : preserve ? "note" : "FAIL", name, c.limit, static_cast<int>(c.service), static_cast<int>(c.age), c.paced ? "song waits" : "song goes on",
                    preserve ? "on" : "off", static_cast<long long>(engine), static_cast<long long>(predicted.predicted_dropped_events));
            }
        }
    }
    if (errors > 0 || clears == 0) { std::printf("ERROR: %d runs could not be made, %d clears\n", errors, clears); return 2; }
    std::printf("review core 4 analysis: %d checks, %d failures (%d clears)\n", checks, failures, clears);
    return failures == 0 ? 0 : 1;
}
