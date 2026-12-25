// the automatic voice limit's rule (midibn/auto_voice_cap.h) against the shared table v2/tests/auto_voice_cap_table.txt
// (the Java twin in the companion is tested against the same table), and an earlier change: made-up loads played through the rule before and
// the present one. Run from the repository root, or give the table's path. --loads prints the comparison instead of testing.
#include "auto_voice_cap_before.h"
#include "midibn/auto_voice_cap.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// ---------------------------------------------------------------- made-up loads, the rule before (Old) and the present one (New) side by side
// The cost of a block follows the voices: a fixed part plus a part per voice; voices over the limit end at once, or (slow_end) by a tenth
// per 10 ms, as in the FM synth. An interruption adds time to one block. The sound buffer keeps 40 ms ready, as most outputs do; what is missing is a gap.
namespace {

typedef midibn::AutoVoiceCap New;
typedef midibn::AutoVoiceCapBefore Old;
const double kMs = 1e6;

// The rule before as the Sonivox synth used it: one step per at least 50 ms of sound.
class OldSonivox {
public:
    explicit OldSonivox(int user) : rule_(user) {}
    int cap() const { return rule_.cap(); }
    int step(long long busy, long long block, int voices, int user)
    {
        busy_ += busy; len_ += block;
        if (len_ < 50000000) return rule_.cap();
        const long long b = busy_, n = len_;
        busy_ = len_ = 0;
        return rule_.step(b, n, voices, user);
    }
private:
    Old rule_;
    long long busy_ = 0, len_ = 0;
};

struct Load {
    std::string name;
    double block_ms = 10;
    int user = 1000;
    double fixed = 0.05;                     // the fixed part of the load
    int light = 30, heavy = 200;             // voices the song wants
    double heavy_load = 1.0;                 // the load with all the heavy voices sounding
    double on_s = 0, off_s = 0;              // the heavy part (off_s 0: to the end)
    double swap_s = 0;                       // > 0: heavy and light parts of this length take turns within it
    double hover = 0;                        // the heavy load moves up and down by this much (once in 0.7 s)
    double stop_x = 0, stop_ms = 0;          // an interruption: so many blocks long, or so many ms
    double stop_every_s = 0, stop_at_s = 4;  // 0: a single one
    int stop_blocks = 1;                     // in so many blocks in a row
    bool slow_end = false;
    double total_s = 20;
};

struct Result { int lowest = 0; double over_s = 0, gap_ms = 0, back_s = -1; int down = 0, up = 0; int late_changes = 0; };

template <class Rule> Result play(const Load& l)
{
    Result r;
    Rule rule(l.user);
    r.lowest = l.user;
    const double block = l.block_ms * kMs, per_voice = (l.heavy_load - l.fixed) / l.heavy;
    const double calm_from = l.off_s > 0 ? l.off_s : l.stop_x > 0 || l.stop_ms > 0 ? l.stop_at_s : -1;
    double ready = 40 * kMs, sounding = 0, next_stop = l.stop_x > 0 || l.stop_ms > 0 ? l.stop_at_s : 1e9;
    int left = 0;
    const int blocks = static_cast<int>(l.total_s * 1000 / l.block_ms);
    for (int i = 0; i < blocks; ++i) {
        const double t = i * l.block_ms / 1000;
        bool heavy = t >= l.on_s && (l.off_s <= 0 || t < l.off_s) && l.heavy_load > 0;
        if (heavy && l.swap_s > 0) heavy = static_cast<int>((t - l.on_s) / l.swap_s) % 2 == 0;
        const int wants = heavy ? l.heavy : l.light;
        const double before = sounding;
        sounding = std::min(wants, rule.cap());
        if (l.slow_end && before > rule.cap() && wants > sounding) sounding = std::max(sounding, before - std::max(1.0, before * 0.1 * l.block_ms / 10));
        double part = l.fixed + per_voice * sounding;
        if (heavy && l.hover > 0) part += l.hover * std::sin(t * 2 * 3.14159265 / 0.7);
        double busy = part * block;
        if (t >= next_stop) { left = l.stop_blocks; next_stop = l.stop_every_s > 0 ? next_stop + l.stop_every_s : 1e9; }
        if (left > 0) { busy += l.stop_ms > 0 ? l.stop_ms * kMs : l.stop_x * block; --left; }
        if (busy > block) r.over_s += block / 1e9;
        ready = std::min(40 * kMs, ready - busy + block);
        if (ready < 0) { r.gap_ms -= ready / kMs; ready = 0; }
        const int cap_before = rule.cap();
        const int cap = rule.step(static_cast<long long>(busy), static_cast<long long>(block), static_cast<int>(sounding), l.user);
        if (cap < cap_before) ++r.down;
        if (cap > cap_before) ++r.up;
        if (cap != cap_before && t > l.total_s / 2) ++r.late_changes;
        if (cap < r.lowest) r.lowest = cap;
        if (cap < l.user) r.back_s = -1;
        else if (r.back_s < 0) r.back_s = t;
    }
    if (r.back_s >= 0) r.back_s = r.lowest == l.user ? 0 : calm_from >= 0 ? r.back_s - calm_from : r.back_s;
    return r;
}

std::vector<Load> loads(double ms)
{
    std::vector<Load> v;
    const double x[] = {1.5, 3, 10, 30};
    char n[120];
    auto add = [&](Load l) { l.name = n; l.block_ms = ms; v.push_back(l); };
    for (int h = 0; h < 2; ++h) for (double k : x) {
        Load l; l.stop_x = k; l.heavy_load = h ? 0.90 : 0.40; if (!h) l.on_s = 1e6;
        std::snprintf(n, sizeof n, "one interruption, %g blocks long, %s", k, h ? "heavy passage (90 %)" : "light passage (10 %)"); add(l);
    }
    const double every[] = {0.2, 1, 5};
    for (int h = 0; h < 2; ++h) for (double e : every) {
        Load l; l.stop_ms = 25; l.stop_every_s = e; l.heavy_load = h ? 0.75 : 0.40; if (!h) l.on_s = 1e6;
        std::snprintf(n, sizeof n, "25 ms interruptions every %g s, %s", e, h ? "heavy passage (75 %)" : "light passage (10 %)"); add(l);
    }
    { Load l; l.stop_ms = 60; l.stop_blocks = 2; l.on_s = 1e6; l.heavy_load = 0.40; std::snprintf(n, sizeof n, "two blocks in a row interrupted for 60 ms each, light passage (10 %%)"); add(l); }
    const double over[] = {1.2, 2, 5};
    for (int s = 0; s < 2; ++s) for (double o : over) {
        Load l; l.heavy_load = o; l.on_s = 2; l.slow_end = s != 0; l.light = o > 4 ? 8 : 30;
        std::snprintf(n, sizeof n, "steady %g %% overload from 2 s on%s", o * 100, s ? ", voices end slowly" : ""); add(l);
    }
    for (double o : over) { Load l; l.heavy_load = o; l.on_s = 2; l.off_s = 4; l.light = o > 4 ? 8 : 30; std::snprintf(n, sizeof n, "2 s of %g %%, then a light passage", o * 100); add(l); }
    { Load l; l.heavy_load = 0.90; l.hover = 0.05; l.on_s = 2; std::snprintf(n, sizeof n, "load hovers at 85 to 95 %%"); add(l); }
    { Load l; l.heavy_load = 1.0; l.hover = 0.15; l.on_s = 2; std::snprintf(n, sizeof n, "load hovers at 85 to 115 %%"); add(l); }
    { Load l; l.heavy_load = 2; l.on_s = 2; l.off_s = 60; l.swap_s = 2; l.total_s = 70; std::snprintf(n, sizeof n, "200 %% and light in turns of 2 s, for 1 minute"); add(l); }
    { Load l; l.heavy_load = 1.5; l.on_s = 2; l.off_s = 60; l.swap_s = 0.5; l.total_s = 70; std::snprintf(n, sizeof n, "150 %% and light in turns of 0.5 s, for 1 minute"); add(l); }
    return v;
}

const double kBlocks[] = {2.9, 5.8, 10, 46};

template <class Before> void print_table(const char* title, double only_ms)
{
    std::printf("\n%s\n", title);
    auto back = [](const Result& r) { static char b[2][24]; static int k = 0; k ^= 1; if (r.back_s < 0) return "never"; std::snprintf(b[k], 24, "%.1f s", r.back_s); return static_cast<const char*>(b[k]); };
    std::printf("Each cell: old / new. The user's limit is 1000; the song wants 30 voices (light) or 200 (heavy).\n");
    std::printf("%-72s %6s | %13s | %15s | %17s | %15s | %9s | %9s\n", "load", "block", "lowest limit", "over 100 %, s", "gaps in sound, ms", "back after", "lowered", "raised");
    for (double ms : kBlocks) for (const Load& l : loads(ms)) {
        if (only_ms > 0 && ms != only_ms) continue;
        const Result o = play<Before>(l), n = play<New>(l);
        std::printf("%-72s %6.1f | %5d / %5d | %6.2f / %6.2f | %7.0f / %7.0f | %6s / %6s | %3d / %3d | %3d / %3d\n", l.name.c_str(), ms, o.lowest, n.lowest,
                    o.over_s, n.over_s, o.gap_ms, n.gap_ms, back(o), back(n), o.down, n.down, o.up, n.up);
    }
}

void print_loads()
{
    print_table<Old>("The rule before (one step a block) against the present one", 0);
    print_table<OldSonivox>("As the Sonivox synth used it before (one step per 50 ms of sound) against the present one", 5.8);
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && std::strcmp(argv[1], "--loads") == 0) { print_loads(); return 0; }
    const char* path = argc > 1 ? argv[1] : "v2/tests/auto_voice_cap_table.txt";
    std::ifstream in(path);
    if (!in) { std::printf("FAIL: cannot open %s (run from the repository root)\n", path); return 1; }
    midibn::AutoVoiceCap cap;
    std::string line;
    int row = 0, steps = 0;
    while (std::getline(in, line)) {
        ++row;
        if (line.empty() || line[0] == '#') continue;
        std::istringstream s(line);
        std::string op;
        s >> op;
        if (op == "reset") {
            int user = 0;
            s >> user;
            cap.reset(user);
            ++g_checks;
            if (cap.cap() != user) { ++g_fail; std::printf("FAIL table row %d: reset gives %d\n", row, cap.cap()); }
        } else if (op == "step" || op == "steps") {
            long long busy = 0, block = 0;
            int count = 1, voices = 0, user = 0, want = 0;
            if (op == "steps") s >> count;
            s >> busy >> block >> voices >> user >> want;
            for (int i = 1; i < count; ++i) cap.step(busy, block, voices, user);
            const int got = cap.step(busy, block, voices, user);
            ++g_checks; ++steps;
            if (got != want || cap.cap() != got) { ++g_fail; std::printf("FAIL table row %d: %s -> %d (expected %d)\n", row, line.c_str(), got, want); }
        } else {
            ++g_checks; ++g_fail;
            std::printf("FAIL table row %d: unknown line '%s'\n", row, line.c_str());
        }
    }
    CHECK(steps >= 35);   // the table was read whole
    // Determinism: the same inputs give the same limits.
    {
        midibn::AutoVoiceCap a(128), b(128);
        bool same = true;
        for (int i = 0; i < 1000; ++i) {
            const long long busy = (i * 7919) % 15000000;
            const int voices = (i * 31) % 140;
            if (a.step(busy, 10000000, voices, 128) != b.step(busy, 10000000, voices, 128)) same = false;
            if (a.cap() < midibn::AutoVoiceCap::floor_for(128) || a.cap() > 128) same = false;   // always within floor..user limit
        }
        CHECK(same);
    }
    // messages held back while every block keeps its time (blocks of 10 ms, 1000 voices sounding of 65535 allowed).
    {
        auto run = [](long long busy, long long voice, long long owed, long long late0, long long later, int blocks) {
            midibn::AutoVoiceCap c(65535);
            midibn::AutoVoiceCap::Held h;
            h.voice_ns = voice; h.owed_ns = owed;
            int n = 0;
            for (; n < blocks && c.cap() == 65535; ++n) { h.late_ns = late0 + later * n; c.step(busy, 10000000, 1000, 65535, h); }
            return std::make_pair(c.cap(), n);
        };
        const std::pair<int, int> none = run(9900000, 8900000, 0, 0, 0, 100), behind = run(9900000, 8000000, 3000000, 3000000, 3000000, 100);
        const std::pair<int, int> starved = run(9900000, 9800000, 10000, 1000000, 6000000, 100), waits = run(9900000, 9000000, 0, 5000000, 0, 100);
        const std::pair<int, int> flood = run(9900000, 3500000, 50000000, 3000000, 1000000, 100), better = run(9900000, 9000000, -500000, 90000000, -800000, 100);
        CHECK(none.first == 65535);                                // nothing held back: 99 % is no overload, as before
        CHECK(behind.first == 500 && behind.second <= 9);          // the messages need half the time: the voices keep 40 %
        CHECK(starved.first >= 790 && starved.first <= 820 && starved.second <= 5);   // few messages, much later: 80 % is left to the voices
        CHECK(waits.first < 1000 && waits.second <= 11);           // they wait and never get less late
        CHECK(flood.first == 65535);                               // the voices take only 35 %: fewer of them win nothing
        CHECK(better.first == 65535);                              // it is catching up
    }
    // two real interruptions on an LG G6 (12:19 AM 12-25, the Sonivox synth, a limit of 16,000), as the rule got them: each spans two or
    // three sound calls of 11.609 ms while messages wait. Microseconds: the call's time, the voices, its messages, what they owe, how late the oldest is.
    {
        struct Call { int busy, voices, messages, owed, late; };
        static const Call first[] = {
            {2699, 1404, 37, 0, 0}, {2687, 1404, 38, 0, 0}, {2892, 1403, 73, 0, 0}, {2696, 1403, 46, 0, 0}, {4058, 1404, 99, 0, 0}, {4800, 1403, 137, 0, 0},
            {6116, 1403, 122, 0, 0}, {7276, 1404, 138, 0, 0}, {7166, 1404, 172, 0, 0}, {23614, 1403, 274, 0, 0}, {15227, 1228, 175, 500, 46114},
            {2656, 1214, 292, -492, 0}, {2258, 1214, 16, 0, 0}, {2413, 1233, 56, 0, 0}, {2364, 1233, 16, 0, 0}, {3965, 1233, 15, 0, 0}, {2655, 1260, 81, 0, 0}};
        static const Call second[] = {
            {5006, 1403, 212, 0, 0}, {4714, 1403, 114, 0, 0}, {2965, 1404, 70, 0, 0}, {2733, 1423, 79, 0, 0}, {2683, 1403, 40, 0, 0}, {2656, 1384, 6, 0, 0},
            {3751, 1404, 162, 0, 0}, {3570, 1403, 68, 0, 0}, {3808, 1403, 51, 0, 0}, {21763, 1384, 117, 0, 2419}, {18995, 1348, 236, 483, 51048},
            {11377, 595, 404, 63, 53290}, {7363, 595, 1325, -561, 0}, {3212, 541, 259, 0, 0}, {3316, 561, 109, 0, 0}, {2733, 561, 29, 0, 0}, {2708, 580, 95, 0, 0}};
        const int kCalls = 17, kLate = 9;   // the interruption begins with call 9 (from 0)
        midibn::AutoVoiceCap c;
        auto call = [&c](const Call& k) {
            midibn::AutoVoiceCap::Held h;
            h.voice_ns = (k.busy - k.messages) * 1000LL; h.owed_ns = k.owed * 1000LL; h.late_ns = k.late * 1000LL;
            return c.step(k.busy * 1000LL, 11609000, k.voices, 16000, h);
        };
        for (const Call* t : {first, second}) {
            c.reset(16000);
            int lowest = 16000;
            for (int i = 0; i < kCalls; ++i) lowest = std::min(lowest, call(t[i]));
            CHECK(lowest == 16000);
            // a real overload that begins with the same two late calls and goes on is still answered: by the fifth late call
            c.reset(16000);
            int late_calls = 0;
            for (int i = 0; i < kLate + 2; ++i) { call(t[i]); if (i >= kLate) ++late_calls; }
            Call on = t[kLate + 1];
            while (c.cap() == 16000 && late_calls < 50) { on.late += 7000; call(on); ++late_calls; }
            CHECK(c.cap() < 16000 && late_calls <= 5);
        }
    }
    // the loads. The rule before must fail each of the three complaints (project decision of 12-24), or the loads show nothing.
    {
        int sensitive = 0, overreacts = 0, slow = 0;
        for (double ms : kBlocks) for (const Load& l : loads(ms)) {
            const Result o = play<Old>(l), n = play<New>(l);
            const bool one = l.name.compare(0, 16, "one interruption") == 0, many = l.name.compare(0, 5, "25 ms") == 0;
            const bool two = l.name.compare(0, 10, "two blocks") == 0, hovers = l.name.compare(0, 11, "load hovers") == 0 && l.hover < 0.1;
            const bool edge = l.hover >= 0.1;   // 85 to 115 %: takes 33 of the 40 ms ready again and again: lowered once, by about a quarter, then quiet
            const bool steady = l.name.compare(0, 6, "steady") == 0, passes = l.name.compare(0, 6, "2 s of") == 0;
            const bool turns = l.swap_s > 0;
            bool good = n.lowest >= New::kFloor;
            if (one || many || hovers) { good = good && n.down == 0; if (o.down > 0) ++sensitive; }   // too sensitive
            if (edge) good = good && n.down <= 1 && n.lowest >= 140 && n.gap_ms == 0;
            if (two) { good = good && n.lowest >= 100 && n.back_s >= 0 && n.back_s <= 2; if (o.lowest < l.light) ++overreacts; }   // overreacts
            if (passes) { good = good && n.down >= 1 && n.back_s >= 0 && n.back_s <= 3; if (o.back_s < 0 || o.back_s > 3) ++slow; }   // recovers slowly
            if (steady) {   // still acts: the gaps end soon (the least two blocks cost, and a third of a second), no swinging afterwards
                const double two_blocks = std::max(0.0, 2 * (l.heavy_load - 1) * ms - 40);
                good = good && n.down >= 1 && n.down <= 4 && n.gap_ms <= two_blocks + 330 && n.late_changes == 0;
            }
            if (turns) good = good && n.down <= 10 && n.down * 3 <= o.down && n.back_s >= 0 && n.back_s <= 7;
            ++g_checks;
            if (!good) { ++g_fail; std::printf("FAIL load '%s', blocks of %.1f ms: lowest %d, back %.1f s, gaps %.0f ms, lowered %d, late changes %d\n", l.name.c_str(), ms, n.lowest, n.back_s, n.gap_ms, n.down, n.late_changes); }
        }
        CHECK(sensitive >= 40 && overreacts == 4 && slow == 12);
    }
    CHECK(midibn::AutoVoiceCap::floor_for(1) == 1 && midibn::AutoVoiceCap::floor_for(3) == 3 && midibn::AutoVoiceCap::floor_for(500) == 4);
    std::printf("%d checks, %d failed (auto voice limit rule; table %s)\n", g_checks, g_fail, path);
    return g_fail ? 1 : 0;
}
