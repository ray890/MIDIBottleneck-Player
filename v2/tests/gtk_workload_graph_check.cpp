// the workload graph's "size-allocate" queues an idle that reads the control. Closing the Analysis window before that
// idle runs (resize, then close) must not leave the idle behind: it used a freed object. This test emits the allocation, destroys
// the control, then runs the main loop. Build it with -fsanitize=address to see the old code fail; the plain run only checks that
// the closed control is never called back. Exit code 0 when every check passes (also 0, "skipped", with no display).
#include "workload_graph.h"

#include "midibn/app/player_controller.h"
#include "linux_platform.h"

#include <cstdio>
#include <memory>

using namespace midibn;

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) { std::printf("gtk workload graph: skipped (no display)\n"); return 0; }

    posix::PosixFileSystem files;
    app::PlayerEnvironment env;
    env.services = std::make_shared<posix::PosixEngineServices>();
    env.files = &files;
    env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
    env.wake_ui = [] {};
    app::PlayerController controller(env);
    app::AnalysisWindowHost host;
    host.wake = [] {};
    app::AnalysisWindowModel model(controller, host);

    int failures = 0;
    for (int round = 0; round < 3; ++round) {
        int changed = 0;
        std::unique_ptr<gtkui::WorkloadGraphWidget> graph(new gtkui::WorkloadGraphWidget(&model, [&] { ++changed; }));
        g_object_ref_sink(graph->widget());
        GdkRectangle r = { 0, 0, 300 + round, 200 };
        g_signal_emit_by_name(graph->widget(), "size-allocate", &r);
        g_signal_emit_by_name(graph->widget(), "size-allocate", &r);   // a second allocation before the idle runs
        graph.reset();                                                  // the window closes before the idle
        const int before = changed;
        while (g_main_context_iteration(nullptr, FALSE)) {}             // the old code ran the idle on freed memory here
        if (changed != before) { ++failures; std::printf("FAIL round %d: the closed control was called back\n", round); }
    }
    std::printf("gtk workload graph: %s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}
