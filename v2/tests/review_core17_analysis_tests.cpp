// the Analysis window's logic, faults found by reading it.
// Usage: review_core17_analysis_tests <folder for the two small songs it writes>
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "midibn/app/analysis_cache.h"
#include "midibn/app/analysis_format.h"
#include "midibn/app/analysis_graph.h"
#include "midibn/app/analysis_resolution.h"
#include "midibn/app/analysis_window_model.h"
#include "midibn/app/player_controller.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::app;

namespace {

int g_checks = 0, g_failures = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("FAIL %s\n", what.c_str());
}

void same(int64_t expected, int64_t actual, const std::string& what)
{
    check(expected == actual, what + ": expected " + std::to_string(expected) + ", got " + std::to_string(actual));
}

// One note a second for `seconds` seconds (96 ticks per quarter note, the default 120 beats per minute).
bool write_song(const std::string& path, int seconds)
{
    std::string track;
    for (int i = 0; i < seconds; ++i) {
        track += std::string("\x00\x90\x3C\x40", 4);
        track += std::string("\x81\x40\x80\x3C\x40", 5);
    }
    track += std::string("\x00\xFF\x2F\x00", 4);
    std::string file("MThd\x00\x00\x00\x06\x00\x00\x00\x01\x00\x60MTrk", 18);
    for (int shift = 24; shift >= 0; shift -= 8) file += static_cast<char>((track.size() >> shift) & 0xFF);
    file += track;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(file.data(), 1, file.size(), f) == file.size();
    return std::fclose(f) == 0 && ok;
}

struct Rig {
    win32::Win32FileSystem files;
    std::unique_ptr<PlayerController> controller;
    std::atomic<int64_t> clock_us{ 1000000 };
    std::unique_ptr<AnalysisWindowModel> model;

    Rig()
    {
        PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
        env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<platform::RecordingMidiOutput>()); };
        env.create_kdmapi = env.create_winmm;
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [] {};
        controller.reset(new PlayerController(env));
        controller->select_output(0);   // None
        AnalysisWindowHost host;
        host.now_us = [this] { return clock_us.load(); };
        model.reset(new AnalysisWindowModel(*controller, host));
        model->graph_resized(884, 400);
    }
    ~Rig() { model.reset(); controller->shutdown(); }

    template <class F> static bool wait_until(F done)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!done()) {
            if (std::chrono::steady_clock::now() > end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }
    bool load(const std::string& path)
    {
        controller->open_file(path);
        wait_until([this] { controller->pump(); return !controller->loading(); });
        return controller->has_song();
    }
    // Lets every due timer and every calculation finish.
    bool settle()
    {
        for (int i = 0; i < 3; ++i) {
            clock_us += 250000;
            if (!wait_until([this] { model->poll(); return !model->calculation_pending(); })) return false;
        }
        return model->has_completed_analysis();
    }
};

void zoom_back_while_calculating(const std::string& song)
{
    Rig r;
    if (!r.load(song)) { check(false, "zoom back: the song did not load"); return; }
    r.model->start();
    check(r.settle(), "zoom back: first analysis finishes");
    same(1000000, r.model->analysis().bucket_us(), "zoom back: whole song resolution");
    std::shared_ptr<SongAnalysisCaches> caches = song_analysis_caches(r.model->song());
    check(caches->workloads.try_enter(1000), "zoom back: hold the worker");
    r.model->zoom_step(20);
    r.clock_us += 250000;
    r.model->poll();
    check(r.model->calculation_pending(), "zoom back: the finer calculation runs");
    r.model->reset_zoom();
    check(!r.model->calculation_pending() && !r.model->analysis_busy(), "zoom back: a calculation nobody needs any more is stopped");
    caches->workloads.leave();
    check(r.settle(), "zoom back: calculations finish");
    same(1000000, r.model->analysis().bucket_us(), "zoom back: the whole song is shown at its own resolution again");
    // The other direction still works: zooming in and staying there gives the finer resolution.
    r.model->zoom_step(20);
    check(r.settle(), "zoom in: finishes");
    check(r.model->analysis().bucket_us() < 1000000, "zoom in: a finer resolution is shown");
}

void reset_zoom_before_first_result(const std::string& song)
{
    Rig r;
    if (!r.load(song)) { check(false, "reset zoom: the song did not load"); return; }
    std::shared_ptr<SongAnalysisCaches> caches = song_analysis_caches(r.controller->effective_song());
    check(caches->workloads.try_enter(1000), "reset zoom: hold the worker");
    r.model->start();
    r.model->reset_zoom();
    r.clock_us += 250000;
    r.model->poll();
    check(r.model->calculation_pending(), "reset zoom: still calculating");
    caches->workloads.leave();
    check(r.settle(), "reset zoom: finishes");
    same(1000000, r.model->analysis().bucket_us(), "reset zoom before the first result: resolution for the whole song");
}

void settings_change_then_new_song(const std::string& first, const std::string& second)
{
    Rig r;
    if (!r.load(first)) { check(false, "new song: the first song did not load"); return; }
    r.model->start();
    check(r.settle(), "new song: first analysis finishes");
    r.controller->select_rate_choice(RateModelChoice::ProcessingTime);
    r.controller->set_processing_value(777);
    r.model->on_refresh();               // the new calculation is due in 200 ms
    if (!r.load(second)) { check(false, "new song: the second song did not load"); return; }
    std::shared_ptr<SongAnalysisCaches> caches = song_analysis_caches(r.controller->effective_song());
    check(caches->workloads.try_enter(1000), "new song: hold the worker");
    r.model->on_refresh();               // attaches the second song and asks with the settings of now
    check(r.model->calculation_pending(), "new song: its calculation runs");
    const int jobs = r.model->started_job_count();
    r.clock_us += 250000;
    r.model->poll();
    same(jobs, r.model->started_job_count(), "new song: the calculation is not thrown away and started again");
    caches->workloads.leave();
    check(r.settle(), "new song: finishes");
    // A later settings change still gives a new calculation.
    r.controller->set_processing_value(888);
    r.model->on_refresh();
    check(r.settle(), "new song: a later settings change finishes");
    check(r.model->analysis().configuration && r.model->analysis().configuration->processing_us == 888, "new song: the later setting is shown");
}

void auto_resolution_fits()
{
    ResolutionSelector selector;
    const int64_t second = 1000000;
    const int64_t durations[] = { 10 * second, 19999 * second, 20000 * second, 40000 * second, 1000000 * second, 3000000 * second, 9000000000000000LL };
    for (int64_t duration : durations) {
        const int64_t chosen = selector.selected_microseconds(second, duration, 800, 0);
        check(validate_custom_resolution_microseconds(true, duration, chosen).ok,
            "auto resolution of a song of " + std::to_string(duration / second) + " s fits the limit (" + std::to_string(chosen) + ")");
        same(chosen, selector.selected_microseconds(second, duration, 800, chosen), "auto resolution stays");
    }
    same(10000, selector.selected_microseconds(second, 10 * second, 800, 0), "auto resolution of an ordinary song");
    same(10000, selector.selected_microseconds(second, 19999 * second, 800, 0), "auto resolution just inside the limit");
}

void big_zoom_out(const std::string& song)
{
    Rig r;
    if (!r.load(song)) { check(false, "big zoom: the song did not load"); return; }
    r.model->start();
    check(r.settle(), "big zoom: first analysis finishes");
    r.model->zoom_step(20);
    r.model->zoom_step(-300);
    same(r.model->analysis().duration_us(), r.model->graph().view_end() - r.model->graph().view_start(), "one very big zoom out shows the whole song");
}

void names()
{
    check(analysis_file_name("/home/me/Song: remix.mid") == "Song: remix.mid", "a colon in a Linux file name");
    check(analysis_file_name("C:\\Music\\a.mid") == "a.mid", "a Windows path");
    check(analysis_file_name("C:a.mid") == "a.mid", "a drive and a name");
    check(analysis_file_name("a.mid") == "a.mid", "a bare name");
}

void shared_order()
{
    SharedAnalysisResults results;
    results.remember("a", std::make_shared<analysis::WorkloadAnalysis>());   // gone at once: only a weak reference is kept
    check(results.find("a") == nullptr, "shared results: a released analysis is not found");
    same(0, static_cast<int64_t>(results.order().size()), "shared results: a released analysis leaves no place in the order");
}

// ----
AnalysisResultView made_up(int64_t duration, const analysis::AnalysisConfiguration& configuration)
{
    auto data = std::make_shared<analysis::WorkloadAnalysis>();
    data->bucket_us = 100000;
    data->duration_us = duration;
    data->buckets.resize(static_cast<size_t>(duration / data->bucket_us + 1));
    data->configuration = std::make_shared<analysis::AnalysisConfiguration>(configuration);
    data->projection_state = analysis::ProjectionState::Complete;
    return AnalysisResultView::of(data);
}

// A gate's result can end after the song (a delayed note end); the preview before it ends with the song.
void whole_view_follows_a_longer_result()
{
    const analysis::AnalysisConfiguration plain;
    WorkloadGraphModel graph;
    graph.set_client_size(900, 400);
    graph.set_whole_view_follows(true);   // as the Analysis window does
    graph.set_analysis(made_up(10000000, plain));
    graph.set_analysis(made_up(10400000, plain));
    same(0, graph.view_start(), "longer result: the view starts at 0");
    same(10400000, graph.view_end(), "longer result: the whole song stays in view");
    check(graph.static_frame().scope.text.compare(0, 10, "WHOLE FILE") == 0, "longer result: still called the whole file");
    graph.set_analysis(made_up(10000000, plain));
    same(10000000, graph.view_end(), "shorter result: the view ends with it");
    graph.zoom_at(450, 120);
    const int64_t start = graph.view_start(), end = graph.view_end();
    check(start > 0 && end < 10000000, "zoomed in");
    graph.set_analysis(made_up(10400000, plain));
    same(start, graph.view_start(), "zoomed in: a longer result keeps the start");
    same(end, graph.view_end(), "zoomed in: a longer result keeps the end");
}

std::string report_row(const std::string& report, const std::string& label)
{
    const size_t at = report.find("\n" + label + " ");
    if (at == std::string::npos) return "(no row)";
    const size_t from = report.find_first_not_of(' ', at + 1 + label.size());
    return report.substr(from, report.find('\r', from) - from);
}

void maximum_rate_without_slowdown()
{
    analysis::AnalysisConfiguration c;
    c.queue_length_limit_enabled = false;
    c.midi_bitrate = 31250;
    c.events_per_second = 5000;
    c.simulate_slowdown = false;
    c.service_duration_mode = models::ServiceDurationMode::MidiBitrate;
    const format::NumberCulture culture;
    check(report_row(build_analysis_summary(AnalysisSongInfo(), made_up(1000000, c), culture), "Maximum rate") == "Immediate (simulated)",
        "slowdown off, bitrate: not a maximum of 0.0 bytes/sec, got " + report_row(build_analysis_summary(AnalysisSongInfo(), made_up(1000000, c), culture), "Maximum rate"));
    c.service_duration_mode = models::ServiceDurationMode::EventsPerSecond;
    check(report_row(build_analysis_summary(AnalysisSongInfo(), made_up(1000000, c), culture), "Maximum rate") == "Immediate (simulated)",
        "slowdown off, events per second: no maximum, got " + report_row(build_analysis_summary(AnalysisSongInfo(), made_up(1000000, c), culture), "Maximum rate"));
    c.simulate_slowdown = true;
    check(report_row(build_analysis_summary(AnalysisSongInfo(), made_up(1000000, c), culture), "Maximum rate") == "5,000 events/sec", "slowdown on: the set rate");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: NOT RUN, no folder given\n"); return 2; }
    const std::string folder = argv[1];
    const std::string first = folder + "/review17-a.mid", second = folder + "/review17-b.mid";
    if (!write_song(first, 1000) || !write_song(second, 900)) { std::printf("ERROR: NOT RUN, cannot write into the folder\n"); return 2; }
    zoom_back_while_calculating(first);
    reset_zoom_before_first_result(first);
    settings_change_then_new_song(first, second);
    auto_resolution_fits();
    big_zoom_out(first);
    names();
    shared_order();
    whole_view_follows_a_longer_result();
    maximum_rate_without_slowdown();
    std::remove(first.c_str());
    std::remove(second.c_str());
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
