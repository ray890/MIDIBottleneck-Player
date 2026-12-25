// stage_bench: the cost per message of the player's in-process send path into the integrated synths' event buffer
// (SynthEventStage::push, exactly what SonivoxWinOutput::deliver and BassMidiWinOutput::deliver call for each message), with the
// stage's own event thread as the consumer and a sink standing in for the synth. No sound, no synth, no registry, no driver.
// Run: stage_bench.exe [seconds per run, default 1] [runs, default 5] [only rows whose name contains this text, e.g. FULLQ]
#include "midibn/synth_event_stage.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace midibn::output;

namespace {

double qpc_seconds()
{
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}

int cpu_load()
{
    static FILETIME pi{}, pk{}, pu{};
    FILETIME i, k, u;
    GetSystemTimes(&i, &k, &u);
    auto v = [](FILETIME t) { return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    const unsigned long long di = v(i) - v(pi), dt = (v(k) - v(pk)) + (v(u) - v(pu));
    pi = i; pk = k; pu = u;
    return dt ? static_cast<int>(100 - (100 * di) / dt) : -1;
}

// Sink kinds: takes everything (a synth with room, as Sonivox/BASSMIDI with Drop oldest while their own queue has room),
// takes everything after about `work_ns` of work (a synth's own queue push), refuses everything (the synth's own queue is full:
// the event thread sleeps 500 us between looks and the ring stays full, so every push throws the oldest away).
enum class SinkKind { TakeAll, Work200, Refuse };

struct Result { double ns; double mps; double dropped_pct; };

static const size_t kGroupFeed = static_cast<size_t>(-1);   // collect per message, hand over at 64
Result run_once(WhenFull mode, SinkKind sink, size_t batch, double seconds, bool cheap_clock = false)
{
    SynthEventStage stage;
    // cheap_clock: the stage's own clock hook (set_clock) with a counter instead of QueryPerformanceCounter, to show the clock's share.
    std::atomic<uint64_t> fake{0};
    if (cheap_clock) stage.set_clock([&fake] { return fake.load(std::memory_order_relaxed) + 1; });
    EventBufferSettings s;
    s.size = EventBufferSettings::kDefaultSize;   // 4096, the default
    s.when_full = mode;
    s.intake = IntakeMode::Immediately;
    stage.apply(s);
    std::atomic<uint64_t> sunk{0};
    stage.start([&](const BufferedEvent& ev) {
                    if (sink == SinkKind::Refuse) return false;
                    if (sink == SinkKind::Work200) {
                        const double until = qpc_seconds() + 200e-9;
                        while (qpc_seconds() < until) {}
                    }
                    sunk.store(sunk.load(std::memory_order_relaxed) + ev.length, std::memory_order_relaxed);
                    return true;
                },
                [] {}, [] {});
    // Note-on, then the note-off of the note struck 8 messages earlier, all 16 channels (as bridge_bench).
    std::vector<uint8_t> msgs(3 * 4096);
    for (int i = 0; i < 4096; ++i) {
        const int ch = i & 15, note = 36 + ((i >> 4) % 48);
        const bool on = (i & 1) == 0;
        msgs[3 * i] = static_cast<uint8_t>((on ? 0x90 : 0x80) | ch);
        msgs[3 * i + 1] = static_cast<uint8_t>(on ? note : 36 + (((i - 8) >> 4) % 48 + 48) % 48);
        msgs[3 * i + 2] = static_cast<uint8_t>(on ? 100 : 0);
    }
    std::vector<SynthEventBuffer::BatchMessage> bm((batch && batch != kGroupFeed) ? batch : 1);
    ShortMessageGroup group;   // the integrated synth output's own group (batch == kGroupFeed)
    uint64_t calls = 0;
    const double start = qpc_seconds();
    double now = start;
    size_t k = 0;
    while (now - start < seconds) {
        for (int g = 0; g < 1024; ++g) {
            if (batch == kGroupFeed) {   // what SynthMidiOutput::try_send_short does in a send group
                if (group.add(&msgs[3 * k], 3)) { stage.push_batch(group.msgs, group.count, nullptr, nullptr, false); group.count = 0; }
                k = (k + 1) & 4095;
                ++calls;
            } else if (batch == 0) {
                stage.push(&msgs[3 * k], 3);
                k = (k + 1) & 4095;
                ++calls;
            } else {
                for (size_t j = 0; j < batch; ++j) { bm[j] = { &msgs[3 * k], 3 }; k = (k + 1) & 4095; }
                stage.push_batch(bm.data(), batch);
                calls += batch;
            }
        }
        now = qpc_seconds();
    }
    const double elapsed = now - start;
    const SynthEventBufferStats st = stage.stats();
    stage.stop();
    const double lost = static_cast<double>(st.dropped + st.dropped_oldest);
    return { elapsed * 1e9 / static_cast<double>(calls), static_cast<double>(calls) / elapsed / 1e6,
             100.0 * lost / static_cast<double>(calls) };
}

const char* g_only = nullptr;   // run only the rows whose name contains this text (third argument)
void row(const char* name, WhenFull mode, SinkKind sink, size_t batch, double seconds, int runs, bool cheap_clock = false)
{
    if (g_only && !std::strstr(name, g_only)) return;
    std::vector<Result> r;
    const int before = cpu_load();
    for (int i = 0; i < runs; ++i) r.push_back(run_once(mode, sink, batch, seconds, cheap_clock));
    const int after = cpu_load();
    std::vector<double> ns;
    for (auto& x : r) ns.push_back(x.ns);
    std::sort(ns.begin(), ns.end());
    std::vector<Result> byNs = r;
    std::sort(byNs.begin(), byNs.end(), [](const Result& a, const Result& b) { return a.ns < b.ns; });
    const Result& med = byNs[byNs.size() / 2];
    std::printf("| %s | %.1f (%.1f-%.1f) | %.1f M | %.1f %% | %d / %d %% |\n", name, med.ns, ns.front(), ns.back(), med.mps,
                med.dropped_pct, before, after);
    std::fflush(stdout);
}

double fixed_qpc_ns()
{
    const int n = 2000000;
    LARGE_INTEGER c;
    const double t0 = qpc_seconds();
    for (int i = 0; i < n; ++i) QueryPerformanceCounter(&c);
    return (qpc_seconds() - t0) * 1e9 / n;
}

} // namespace

int main(int argc, char** argv)
{
    const double seconds = argc > 1 ? std::atof(argv[1]) : 1.0;
    const int runs = argc > 2 ? std::atoi(argv[2]) : 5;
    if (argc > 3) g_only = argv[3];
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    cpu_load();
    std::printf("stage_bench: %.1f s per run, %d runs, median (lowest-highest); QueryPerformanceCounter %.1f ns\n", seconds, runs,
                fixed_qpc_ns());
    std::printf("| path | ns/message | messages/s | dropped | CPU load before/after |\n|---|---|---|---|---|\n");
    row("Drop oldest events, synth takes all (today's default)", WhenFull::DropOldest, SinkKind::TakeAll, 0, seconds, runs);
    row("Drop oldest events, synth takes after ~200 ns", WhenFull::DropOldest, SinkKind::Work200, 0, seconds, runs);
    row("Drop oldest events, synth full (every push evicts)", WhenFull::DropOldest, SinkKind::Refuse, 0, seconds, runs);
    row("Drop newest events, synth takes all (no ring lock)", WhenFull::Drop, SinkKind::TakeAll, 0, seconds, runs);
    row("Drop oldest events, push_batch of 64, synth takes all", WhenFull::DropOldest, SinkKind::TakeAll, 64, seconds, runs);
    row("Drop newest events, push_batch of 64, synth takes all", WhenFull::Drop, SinkKind::TakeAll, 64, seconds, runs);
    row("Drop oldest events, grouped as the synth output now does (P19-GROUPFEED), synth takes all", WhenFull::DropOldest, SinkKind::TakeAll, kGroupFeed, seconds, runs);
    row("Drop oldest events, grouped as the synth output now does, synth full", WhenFull::DropOldest, SinkKind::Refuse, kGroupFeed, seconds, runs);
    row("Drop newest events, grouped as the synth output now does, synth takes all", WhenFull::Drop, SinkKind::TakeAll, kGroupFeed, seconds, runs);
    // the full buffer while the synth keeps taking slowly (the Red Zone case: the synth's thread claims messages under
    // the same lock the sender uses to throw the oldest away), grouped as the synth output does; both "when full" choices.
    row("FULLQ Drop oldest events, grouped, full, synth takes after ~200 ns", WhenFull::DropOldest, SinkKind::Work200, kGroupFeed, seconds, runs);
    row("FULLQ Drop oldest notes, grouped, full, synth takes after ~200 ns", WhenFull::DropOldestNotes, SinkKind::Work200, kGroupFeed, seconds, runs);
    row("FULLQ Drop newest events, grouped, full, synth takes after ~200 ns", WhenFull::Drop, SinkKind::Work200, kGroupFeed, seconds, runs);
    row("FULLQ Drop oldest events, grouped, full, synth refuses", WhenFull::DropOldest, SinkKind::Refuse, kGroupFeed, seconds, runs);
    row("FULLQ Drop newest events, grouped, full, synth refuses", WhenFull::Drop, SinkKind::Refuse, kGroupFeed, seconds, runs);
    row("Drop oldest events, synth takes all, no precise clock (set_clock counter)", WhenFull::DropOldest, SinkKind::TakeAll, 0, seconds, runs, true);
    row("Drop oldest events, synth full, no precise clock (set_clock counter)", WhenFull::DropOldest, SinkKind::Refuse, 0, seconds, runs, true);
    return 0;
}
