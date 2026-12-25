// Writes v2/harness/expected/ui/drawing-rule-table.txt: the shared drawing rule's decisions (DisplayPacingShell, as Android
// uses it) for scripted runs. Both the Player's tests (tests/ui_tests.cpp) and the MIDIBottleneck Synth's own copy of the rule
// (android/companion-bass DrawingRule.java, tested by DrawingRuleHostTest) must give these decisions line by line.
// Build and run from the repository root (any C++11 compiler, no other file):
//   g++ -std=c++17 -Iv2/core/include v2/tools/drawing_rule_table_gen.cpp -o gen && ./gen > v2/harness/expected/ui/drawing-rule-table.txt
// Source: project decision of 12-10 and 4:40 PM 12-10 (the project decisions): the rule is written a second time for the Synth app, kept equal by a test table.
//
// Format (lines starting with # are comments):
//   S <name> <processors> <screenHz>         a new scripted run: a fresh rule (DisplayPacingShell(processors, screenHz))
//   I | <tier> <half> <rate> <budget>        its state before any call
//   B <t> | <tier> <half> <rate>             begin_run at t ns
//   F <t> <overrun> <hz> | <run> <window> <tier> <half> <rate>   a display frame (hz 0 = not measured)
//   E <t> <moving> <stats> <lagUs> <draw> | <tier> <half> <rate>  end of an update (costs in ns)
#include <cstdint>
#include <cstdio>

#include "midibn/app/display_pacing_shell.h"

using midibn::app::DisplayPacingShell;

static int64_t g_seed = 12345;
static int64_t jitter(int64_t range)   // deterministic, -range..range
{
    g_seed = (g_seed * 6364136223846793005LL + 1442695040888963407LL);
    return static_cast<int64_t>((static_cast<uint64_t>(g_seed) >> 33) % static_cast<uint64_t>(2 * range + 1)) - range;
}

struct Script {
    const char* name;
    int processors, ruleHz, frameHz, seconds;
    int64_t movingNs, statsNs, drawNs;   // per update (the statistics cost is the full block's; half at a half-statistics tier)
    int64_t lagFrom, lagTo, lagUs;       // playback behind between these seconds (ms resolution is not needed)
    int64_t heavyUntilS;                 // costs apply times 1 until this second, then divided by 20 (0 = no change)
    int64_t reportHzAfterS, reportHz;    // the screen's measured rate changes (0 = never)
    int64_t newRunAtS;                   // begin_run again at this second (0 = never)
};

static void run(const Script& s)
{
    DisplayPacingShell shell(s.processors, s.ruleHz);
    std::printf("S %s %d %d\n", s.name, s.processors, s.ruleHz);
    std::printf("I | %d %d %d %d\n", int(shell.state() & 0xFF), (shell.state() & DisplayPacingShell::StateHalf) ? 1 : 0,
        int(shell.state() >> 16 & 0xFFFF), int(shell.state() >> 32 & 0xFFFF));
    const int64_t period = 1000000000LL / s.frameHz;
    int64_t t = 1000000000LL;
    auto fields = [](int64_t st, bool withRun) {
        if (withRun) std::printf(" %d %d", (st & DisplayPacingShell::StateRun) ? 1 : 0, (st & DisplayPacingShell::StateWindow) ? 1 : 0);
        std::printf(" %d %d %d\n", int(st & 0xFF), (st & DisplayPacingShell::StateHalf) ? 1 : 0, int(st >> 16 & 0xFFFF));
    };
    std::printf("B %lld |", static_cast<long long>(t));
    fields(shell.begin_run(t), false);
    bool newRunDone = false;
    const int64_t end = t + int64_t(s.seconds) * 1000000000LL;
    int64_t pendingOverrun = 0;
    while (t < end) {
        t += period + jitter(period / 10);
        const int64_t sec = (t - 1000000000LL) / 1000000000LL;
        if (s.newRunAtS > 0 && sec >= s.newRunAtS && !newRunDone) {
            newRunDone = true;
            std::printf("B %lld |", static_cast<long long>(t));
            fields(shell.begin_run(t), false);
        }
        const int hz = (s.reportHzAfterS > 0 && sec >= s.reportHzAfterS) ? int(s.reportHz) : (sec >= 1 ? s.frameHz : 0);
        if (jitter(20) == 0) pendingOverrun = 300000;   // an occasional late frame
        std::printf("F %lld %lld %d |", static_cast<long long>(t), static_cast<long long>(pendingOverrun), hz);
        const int64_t st = shell.frame(t, pendingOverrun, hz);
        pendingOverrun = 0;
        fields(st, true);
        if (!(st & DisplayPacingShell::StateRun)) continue;
        const int64_t scale = (s.heavyUntilS > 0 && sec >= s.heavyUntilS) ? 20 : 1;
        const int64_t stats = (st & DisplayPacingShell::StateHalf) ? s.statsNs / 2 : s.statsNs;
        const int64_t moving = s.movingNs / scale + jitter(s.movingNs / 20 + 1);
        const int64_t lag = (sec >= s.lagFrom && sec < s.lagTo) ? s.lagUs : 1000;
        const int64_t draw = (st & DisplayPacingShell::StateWindow) ? s.drawNs / scale : 0;
        t += (moving + stats + draw) / 4;   // time passes while drawing (a quarter: the rest overlaps the frame)
        std::printf("E %lld %lld %lld %lld %lld |", static_cast<long long>(t), static_cast<long long>(moving), static_cast<long long>(stats),
            static_cast<long long>(lag), static_cast<long long>(draw));
        fields(shell.end_update(t, moving, stats, lag, draw), false);
    }
}

int main()
{
    std::printf("# The shared drawing rule's decisions (see v2/tools/drawing_rule_table_gen.cpp). Do not edit by hand.\n");
    //            name              proc rule frame secs  moving    stats    draw    lagFrom lagTo lag  heavyUntil repHzAfter repHz newRun
    run(Script{ "cheap-60hz-8cpu",     8, 60,  60,   6,    300000,   200000,  100000, 0, 0, 0,     0,   0,   0,  0 });
    run(Script{ "heavy-60hz-1cpu",     1, 60,  60,  12,   4000000,  5000000, 1000000, 0, 0, 0,     0,   0,   0,  0 });
    run(Script{ "heavy-then-light-4cpu", 4, 60, 60, 30,  14000000, 12000000, 3000000, 0, 0, 0,     8,   0,   0,  0 });
    run(Script{ "behind-120hz-2cpu",   2, 120, 120, 8,    1500000,   800000,  300000, 3, 6, 30000, 0,   0,   0,  0 });
    run(Script{ "wearing-90hz-4cpu",   4, 90,  90,  14,  16000000,  9000000, 4000000, 0, 0, 0,     0,   0,   0,  0 });
    run(Script{ "screen-rate-change",  8, 60,  60,  8,    500000,   300000,  100000, 0, 0, 0,     0,   3, 120,  0 });
    run(Script{ "unknown-rate-3cpu",   3, 0,   60,  6,   9000000,  6000000, 2000000, 0, 0, 0,     0,   0,   0,  0 });
    run(Script{ "new-run-after-step-down", 8, 60, 60, 16, 16000000, 9000000, 4000000, 0, 0, 0,    0,   0,   0, 10 });
    return 0;
}
