// The shared display adapter as Android's player calls it (step 4 of
// internal design notes: "Android: RefreshPacing becomes a thin shell over the C++ adapter via
// JNI (player_jni.cpp; two calls per update)"). Source: project decision of 12-07
//
// It lives here and not in player_jni.cpp so that the unit tests (v2/tests/ui_tests.cpp, test_display_pacing_shell) run exactly
// the code the phone runs: PacingHostTest is a plain-JVM test and cannot load the native library, so it checks the Java shell's
// calls against a fake, and the numbers are checked here.
//
// Android's choice of the adapter's options: the defaults, with the clock in nanoseconds (Choreographer frame times).
//   - the rate cap is the accumulating deadline (the default; it was written from the Java onFrame logic);
//   - the screen's rate is reported by the frontend (the Java shell measures it from the frame times, as before);
//   - a new run of live updates starts at the top tier with 3 or more processors (the shared rule; Android kept the tier before).
// What is measured stays what the Java code measured: the time of the update, split into the statistics block and the rest, and
// the late-frame overrun, which follows the update rate (moving).
//
// (design step 5, "Whole cost on Android"; project decision of 12-07, to "should the adaptive drawing rule
// also count the work of Android's own drawing thread, or only our interface thread?": "1. Yes" = count both): the cost of an
// update is now the whole of it. The Java shell measures the interface thread from the start of the frame callback to the end
// of the frame's measure/layout/draw (processor time of the thread) and hands it over as before (statistics block and the
// rest); the processor time of Android's drawing thread (RenderThread) comes with the update that closes a window
// (`drawingThreadNs`; bit 10 of frame's answer asks for it) and is counted as Moving: that thread works only when an update
// changed something, so its cost follows the update rate and is scaled with it when a rung is predicted.
//
// Every call returns the state packed in 64 bits (one JNI call gives the Java side all it shows): bits 0-7 the tier, bit 8
// statistics in two halves, bit 9 (frame only) an update is to run on this frame, bit 10 (frame only) the update of this frame
// closes the measuring window (read the drawing thread now), bits 16-31 updates per second at the tier, bits 32-47 the budget
// in thousandths. Keep in step with PlayerBridge.RefreshPacing.Rule (Java).
#pragma once

#include <cstdint>

#include "midibn/app/display_adapter.h"

namespace midibn {
namespace app {

class DisplayPacingShell {
public:
    static constexpr int64_t StateHalf = int64_t(1) << 8;
    static constexpr int64_t StateRun = int64_t(1) << 9;
    static constexpr int64_t StateWindow = int64_t(1) << 10;

    // (project decision of 12-07): on phones the
    // allowed share is one whole processor for the interface thread and Android's drawing thread together (the shared rule's
    // numbers times two, see display_budget_for_processors: 100 % with 3 or more processors, 20 % with 1, 30 % with 2).
    enum { BudgetScalePercent = 200 };

    DisplayPacingShell(int processors, int screenHz)
    {
        DisplayAdapterOptions options;
        options.ticks_per_second = 1000000000;
        options.processors = processors;
        options.budget_scale_percent = BudgetScalePercent;
        adapter_.configure(options);
        adapter_.set_screen_rate(screenHz);
        budget_permille_ = static_cast<int>(display_params_for_processors(processors, BudgetScalePercent).budget * 1000.0 + 0.5);
    }

    int64_t state() const
    {
        return static_cast<int64_t>(adapter_.tier() & 0xFF) | (adapter_.half_statistics() ? StateHalf : 0)
            | (static_cast<int64_t>(adapter_.rate_hz() & 0xFFFF) << 16) | (static_cast<int64_t>(budget_permille_ & 0xFFFF) << 32);
    }

    int64_t begin_run(int64_t nowNs)
    {
        adapter_.begin_run(nowNs);
        return state();
    }

    // One display frame. `overrunNs`: the late-frame cost the Java shell measured since the last update; `screenHz`: the
    // screen's rate it measures from the frame times (the adapter rebuilds its ladder when that differs by more than 15 %).
    int64_t frame(int64_t nowNs, int64_t overrunNs, int screenHz)
    {
        if (screenHz > 0) adapter_.set_screen_rate(screenHz);
        if (overrunNs > 0) adapter_.add_cost(DisplayCost::Moving, overrunNs);
        const bool run = adapter_.frame(nowNs);
        return state() | (run ? StateRun : 0) | (run && adapter_.window_due(nowNs) ? StateWindow : 0);
    }

    // `drawingThreadNs`: processor time the drawing thread used since the last update that closed a window (0 on the others).
    int64_t end_update(int64_t nowNs, int64_t movingNs, int64_t statisticsNs, int64_t lagUs, int64_t drawingThreadNs = 0)
    {
        adapter_.add_cost(DisplayCost::Moving, movingNs);
        adapter_.add_cost(DisplayCost::Statistics, statisticsNs);
        if (drawingThreadNs > 0) adapter_.add_cost(DisplayCost::Moving, drawingThreadNs);
        adapter_.end_update(nowNs, lagUs);
        return state();
    }

    const DisplayAdapter& adapter() const { return adapter_; }

private:
    DisplayAdapter adapter_;
    int budget_permille_ = 0;
};

} // namespace app
} // namespace midibn
