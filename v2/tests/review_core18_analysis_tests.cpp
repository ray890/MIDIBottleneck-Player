// a running Analysis calculation is not started again for a setting that does not change its result; zooming back while
// only a preview is shown; shortened numbers with decimals.
// Usage: review_core18_analysis_tests <folder for the small song it writes>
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
    std::atomic<bool> hold{ false };   // holds the calculation at its next message (the preview is the first)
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
        host.wake = [this] {
            for (int i = 0; i < 10000 && hold; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        };
        model.reset(new AnalysisWindowModel(*controller, host));
        model->graph_resized(884, 400);
    }
    ~Rig() { hold = false; model.reset(); controller->shutdown(); }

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

// "Scale by traffic" counts only for the two interval modes; without them the result is the same, so the running calculation stays.
void setting_without_effect(const std::string& song)
{
    Rig r;
    if (!r.load(song)) { check(false, "no effect: the song did not load"); return; }
    std::shared_ptr<SongAnalysisCaches> caches = song_analysis_caches(r.controller->effective_song());
    check(caches->workloads.try_enter(1000), "no effect: hold the worker");
    r.model->start();
    check(r.model->calculation_pending(), "no effect: the calculation runs");
    const int jobs = r.model->started_job_count();
    const bool before = r.controller->analysis_configuration().scale_note_interval_by_traffic;
    r.controller->toggle_scale_note_interval_by_traffic();
    check(r.controller->analysis_configuration().scale_note_interval_by_traffic != before, "no effect: the setting changed");
    r.model->on_refresh();
    r.clock_us += 250000;
    r.model->poll();
    same(jobs, r.model->started_job_count(), "no effect: the running calculation is kept");
    check(r.model->calculation_pending() && r.model->analysis_busy(), "no effect: it still runs");
    caches->workloads.leave();
    check(r.settle(), "no effect: finishes");
    check(!r.model->analysis_busy(), "no effect: no longer busy");
    check(r.model->analysis().configuration && r.model->analysis().configuration->scale_note_interval_by_traffic != before,
        "no effect: the settings of now are shown with it");
    // A setting that does change the result still starts a new one, also while one runs.
    check(caches->workloads.try_enter(1000), "effect: hold the worker");
    r.controller->select_rate_choice(RateModelChoice::ProcessingTime);
    for (int value : { 777, 888 }) {
        r.controller->set_processing_value(value);
        r.model->on_refresh();
        r.clock_us += 250000;
        r.model->poll();
    }
    same(jobs + 2, r.model->started_job_count(), "effect: each change starts a calculation");
    caches->workloads.leave();
    check(r.settle(), "effect: finishes");
    check(r.model->analysis().configuration && r.model->analysis().configuration->processing_us == 888, "effect: the last setting is shown");
}

// Leaves the first calculation held right after its preview, and shows that preview.
bool show_preview(Rig& r, const std::string& song, const std::string& what)
{
    if (!r.load(song)) { check(false, what + ": the song did not load"); return false; }
    r.controller->select_rate_choice(RateModelChoice::ProcessingTime);
    r.controller->set_processing_value(777);
    r.hold = true;
    r.model->start();
    const bool shown = Rig::wait_until([&r] { r.model->poll(); return r.model->preview_publication_count() > 0; });
    check(shown && !r.model->has_completed_analysis() && r.model->calculation_pending(), what + ": only the preview is shown");
    return shown;
}

void setting_without_effect_in_preview(const std::string& song)
{
    Rig r;
    if (!show_preview(r, song, "preview setting")) return;
    const int jobs = r.model->started_job_count();
    const bool before = r.model->analysis().configuration->scale_note_interval_by_traffic;
    r.controller->toggle_scale_note_interval_by_traffic();
    r.model->on_refresh();
    r.clock_us += 250000;
    r.model->poll();
    same(jobs, r.model->started_job_count(), "preview setting: the running calculation is kept");
    check(r.model->analysis().configuration->scale_note_interval_by_traffic != before, "preview setting: the preview shows the settings of now");
    check(!r.model->has_completed_analysis(), "preview setting: still a preview");
    r.hold = false;
    check(r.settle(), "preview setting: finishes");
}

void zoom_back_in_preview(const std::string& song)
{
    Rig r;
    if (!show_preview(r, song, "preview zoom")) return;
    const int64_t whole = r.model->analysis().bucket_us();
    const int jobs = r.model->started_job_count();
    r.model->zoom_step(20);
    r.clock_us += 250000;
    r.model->poll();
    same(jobs + 1, r.model->started_job_count(), "preview zoom: the finer calculation runs");
    r.model->reset_zoom();
    check(r.model->analysis_busy(), "preview zoom: the whole song's calculation is still wanted");
    r.hold = false;
    check(r.settle(), "preview zoom: finishes");
    same(whole, r.model->analysis().bucket_us(), "preview zoom: the whole song is shown at its own resolution");
    check(r.model->analysis().configuration && r.model->analysis().configuration->processing_us == 777, "preview zoom: with its settings");
}

void shortened(const char* text, const char* expected, const format::NumberCulture& culture = format::NumberCulture())
{
    const std::string got = abbreviate_playback_counts(text, culture, true);
    check(got == expected, std::string("shortened \"") + text + "\": expected \"" + expected + "\", got \"" + got + "\"");
}

void shortened_numbers()
{
    shortened("12,345.6 ev/s", "12.3k ev/s");
    shortened("1,234,567.8 ev/s", "1.2M ev/s");
    shortened("12,345.678 ms / 23,456.789 ms", "12.3k ms / 23.5k ms");
    shortened("9,999.9 ev/s", "9,999.9 ev/s");
    shortened("123.456 ms", "123.456 ms");
    shortened("12,345. Next", "12.3k. Next");
    shortened("12,345", "12.3k");
    format::NumberCulture german;
    german.group_separator = ".";
    german.decimal_separator = ",";
    shortened("12.345,6 ev/s", "12,3k ev/s", german);
}

// The same in the statistics panel itself, in a graph too narrow for the whole numbers.
void statistics_panel(const std::string& song)
{
    Rig r;
    if (!r.load(song)) { check(false, "panel: the song did not load"); return; }
    r.model->start();
    check(r.settle(), "panel: analysis finishes");
    WorkloadGraphModel& graph = r.model->graph();
    graph.set_text_measure([](const std::string& text, bool) { GraphSize s; s.width = static_cast<int>(text.size()) * 8; s.height = 14; return s; });
    r.model->graph_resized(230, 400);
    PlaybackOverlay overlay;
    overlay.active = true;
    overlay.state = "Playing";
    overlay.output_rate = "12,345.6 events/sec";
    overlay.lag = "12,345.678 ms / 23,456.789 ms";
    graph.set_playback_statistics_visible(true);
    graph.set_playback_overlay(overlay);
    const GraphDynamicFrame frame = graph.dynamic_frame();
    check(frame.overlay_lines.size() == 7, "panel: seven lines");
    if (frame.overlay_lines.size() != 7) return;
    const std::string rate = frame.overlay_lines[4].text, lag = frame.overlay_lines[6].text;
    check(rate.find("12.3k ev/s") != std::string::npos, "panel: the output rate is shortened (" + rate + ")");
    check(lag.find("12.3k ms/23.5k ms") != std::string::npos, "panel: the lag is shortened (" + lag + ")");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: NOT RUN, no folder given\n"); return 2; }
    const std::string song = std::string(argv[1]) + "/review18-a.mid";
    if (!write_song(song, 1000)) { std::printf("ERROR: NOT RUN, cannot write into the folder\n"); return 2; }
    setting_without_effect(song);
    setting_without_effect_in_preview(song);
    zoom_back_in_preview(song);
    shortened_numbers();
    statistics_panel(song);
    std::remove(song.c_str());
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
