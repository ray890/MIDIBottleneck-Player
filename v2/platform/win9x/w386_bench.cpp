// Windows 9x programs: "--bench-atomics <result file> [count in thousands]" (trial 15). Times the atomic
// operations and a short engine workload and writes key=value lines (milliseconds) to the result file, so the normal
// Windows 98 program and the 386-compatible one can be compared on the same machine. Built into both programs.
// Also checks that two threads hammering one counter lose no update (the 386 lock way must be as correct as the
// lock-free way); "check-ok=1" at the end means every check passed.
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "win32_timing.h"

#if defined(MIDIBN_W386_COMPAT)
extern "C" int w386_atomics_level();   // w386_atomic.cpp: 3 = 386 lock way, 4 = 486-or-later way
#endif

namespace {

using namespace midibn;

double ms_since(LARGE_INTEGER start)
{
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    return double(now.QuadPart - start.QuadPart) * 1000.0 / double(f.QuadPart);
}
LARGE_INTEGER now_qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t; }

std::atomic<int> g_counter(0);
std::atomic<long long> g_counter64(0);
std::atomic<unsigned char> g_byte(0);
volatile LONG g_sink = 0;

struct HammerArgs { int count; bool cas; };
HammerArgs g_hammer;              // not on the stack: a thread may outlive the wait below
volatile LONG g_hammer_stop = 0;  // read once in 1024 rounds, so the measured loop stays as it is
DWORD WINAPI hammer(void* p)
{
    HammerArgs* a = static_cast<HammerArgs*>(p);
    for (int i = 0; i < a->count; ++i) {
        if (a->cas) { int e = g_counter.load(); while (!g_counter.compare_exchange_weak(e, e + 1)) {} }
        else g_counter.fetch_add(1);
        if ((i & 1023) == 0) { if (g_hammer_stop) return 1; Sleep(0); }   // let the other thread interleave even on one processor
    }
    return 0;
}
bool two_threads(int count, bool cas, double& ms)
{
    g_counter.store(0);
    if (g_hammer_stop) { ms = 0; return false; }   // threads of an earlier check still run: this one could prove nothing
    g_hammer.count = count; g_hammer.cas = cas;
    LARGE_INTEGER t = now_qpc();
    HANDLE h[2];
    DWORD id;
    int started = 0;
    for (int i = 0; i < 2; ++i) if ((h[started] = CreateThread(nullptr, 0, hammer, &g_hammer, 0, &id)) != nullptr) ++started;
    bool ended = started == 0 || WaitForMultipleObjects(started, h, TRUE, 120000) == WAIT_OBJECT_0;
    ms = ms_since(t);
    if (!ended) {   // over the limit: told to stop, and given time to do so, before anything else counts with g_counter
        InterlockedExchange(&g_hammer_stop, 1);
        if (WaitForMultipleObjects(started, h, TRUE, 30000) == WAIT_OBJECT_0) InterlockedExchange(&g_hammer_stop, 0);
    }
    for (int i = 0; i < started; ++i) CloseHandle(h[i]);
    return ended && started == 2 && g_counter.load() == 2 * count;
}

// A memory byte source over a generated Standard MIDI File.
class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(std::vector<uint8_t> b) : bytes_(std::move(b)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size()) return 0;
        size_t n = std::min(count, bytes_.size() - static_cast<size_t>(offset));
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }
private:
    std::vector<uint8_t> bytes_;
};

// One track, `notes` notes on 16 channels, a note every 10 ticks at 480 ticks per quarter (120 BPM default): about
// 2 * notes events.
std::vector<uint8_t> make_song(int notes)
{
    std::vector<uint8_t> t;
    auto vlq = [&](uint32_t v) { uint8_t b[5]; int n = 0; b[n++] = v & 0x7F; while ((v >>= 7) != 0) b[n++] = 0x80 | (v & 0x7F); while (n) t.push_back(b[--n]); };
    for (int i = 0; i < notes; ++i) {
        int ch = i & 15, key = 36 + (i * 7) % 60;
        vlq(10); t.push_back(0x90 | ch); t.push_back(key); t.push_back(64);
        vlq(5); t.push_back(0x80 | ch); t.push_back(key); t.push_back(0);
    }
    vlq(0); t.push_back(0xFF); t.push_back(0x2F); t.push_back(0);
    std::vector<uint8_t> f = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0, 'M', 'T', 'r', 'k'};
    uint32_t n = static_cast<uint32_t>(t.size());
    f.push_back(n >> 24); f.push_back((n >> 16) & 0xFF); f.push_back((n >> 8) & 0xFF); f.push_back(n & 0xFF);
    f.insert(f.end(), t.begin(), t.end());
    return f;
}

class FastClock : public platform::Clock {   // the real clock 1,000,000 times faster: every event is due at once
public:
    FastClock() : origin_(base_.now_ticks()) {}
    int64_t now_ticks() const override { return origin_ + (base_.now_ticks() - origin_) * 1000000; }
    int64_t frequency() const override { return base_.frequency(); }
private:
    win32::QpcClock base_;
    int64_t origin_;
};
class FastServices : public platform::EngineServices {
public:
    platform::Clock& clock() override { return clock_; }
    std::unique_ptr<platform::WakeEvent> create_wake_event(platform::WakeEventRole role, bool initiallySet,
        bool autoReset) override { return inner_.create_wake_event(role, initiallySet, autoReset); }
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override
    { return inner_.create_waiter(wake, error); }
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority,
        const char* name, platform::PlatformError& error) override
    { return inner_.start_thread(std::move(body), priority, name, error); }
private:
    win32::Win32EngineServices inner_;
    FastClock clock_;
};

}  // namespace

// Returns the process exit code: 0 when every check passed.
extern "C" int w98_bench_atomics(const char* resultPath, int thousands)
{
    FILE* out = std::fopen(resultPath, "w");
    if (!out) return 2;
    const int n = (thousands > 0 ? thousands : 2000) * 1000;
    bool ok = true;
#if defined(MIDIBN_W386_COMPAT)
    int lv = w386_atomics_level();
    std::fprintf(out, "program=386-compatible\natomics-way=%s\n", lv == 4 ? "486-or-later (lock-free, chosen at start)" : "386 (lock)");
#else
    std::fprintf(out, "program=normal (486 or later)\natomics-way=inline\n");
#endif
    std::fprintf(out, "count=%d\n", n);
    std::fflush(out);
    LARGE_INTEGER t;
    double total = 0, ms;
    g_counter.store(0);
    t = now_qpc(); for (int i = 0; i < n; ++i) g_counter.fetch_add(1); ms = ms_since(t); total += ms;
    std::fprintf(out, "fetch_add-32-ms=%.1f\n", ms); ok = ok && g_counter.load() == n;
    t = now_qpc(); for (int i = 0; i < n; ++i) { int e = i; g_counter.compare_exchange_strong(e, i + 1); } ms = ms_since(t); total += ms;
    std::fprintf(out, "compare_exchange-32-ms=%.1f\n", ms);
    t = now_qpc(); { int s = 0; for (int i = 0; i < n; ++i) s += g_counter.load(); g_sink = s; } ms = ms_since(t); total += ms;
    std::fprintf(out, "load-32-ms=%.1f\n", ms);
    t = now_qpc(); for (int i = 0; i < n; ++i) g_counter.store(i); ms = ms_since(t); total += ms;
    std::fprintf(out, "store-32-ms=%.1f\n", ms);
    t = now_qpc(); for (int i = 0; i < n; ++i) g_counter.exchange(i); ms = ms_since(t); total += ms;
    std::fprintf(out, "exchange-32-ms=%.1f\n", ms);
    t = now_qpc(); for (int i = 0; i < n; ++i) g_byte.fetch_add(1); ms = ms_since(t); total += ms;
    std::fprintf(out, "fetch_add-8-ms=%.1f\n", ms);
    t = now_qpc(); for (int i = 0; i < n; ++i) InterlockedExchange(&g_sink, i); ms = ms_since(t); total += ms;
    std::fprintf(out, "InterlockedExchange-ms=%.1f\n", ms);
    t = now_qpc(); for (int i = 0; i < n / 4; ++i) g_counter64.fetch_add(1); ms = ms_since(t); total += ms;
    std::fprintf(out, "fetch_add-64-ms(count/4)=%.1f\n", ms);
    {
        std::shared_ptr<int> p = std::make_shared<int>(1);
        t = now_qpc(); for (int i = 0; i < n / 4; ++i) { std::shared_ptr<int> q = p; g_sink = *q; } ms = ms_since(t); total += ms;
        std::fprintf(out, "shared_ptr-copy-ms(count/4)=%.1f\n", ms);
    }
    std::fprintf(out, "atomics-total-ms=%.1f\n", total);
    std::fflush(out);
    bool c1 = two_threads(n / 8, false, ms);
    std::fprintf(out, "two-threads-fetch_add-ms(count/8 each)=%.1f\ncheck-two-threads-fetch_add=%d\n", ms, c1 ? 1 : 0);
    bool c2 = two_threads(n / 8, true, ms);
    std::fprintf(out, "two-threads-cas-loop-ms(count/8 each)=%.1f\ncheck-two-threads-cas=%d\n", ms, c2 ? 1 : 0);
    ok = ok && c1 && c2;
    std::fflush(out);

    // Engine workload: a generated song (20,000 notes, about 40,000 events) loaded from memory, then played in Queue
    // mode on the real engine with the clock 1,000,000 times faster (1000 was song-paced: 312 ms on any processor) into an output that does nothing: the engine's own cost.
    {
        const int notes = 20000;
        t = now_qpc();
        MemorySource source(make_song(notes));
        std::unique_ptr<Song> song(new Song());
        LoadError loadError;
        LoadOptions options;
        bool loaded = load_song(source, options, *song, loadError);
        ms = ms_since(t);
        std::fprintf(out, "engine-load-ms=%.1f\nengine-load-ok=%d\n", ms, loaded ? 1 : 0);
        ok = ok && loaded;
        if (loaded) {
            std::shared_ptr<FastServices> services = std::make_shared<FastServices>();
            std::shared_ptr<platform::MidiOutput> sink = std::make_shared<platform::NullMidiOutput>();
            std::atomic<int> ended(0), failed(0);
            engine::PlaybackSnapshot snapshot;
            engine::EngineError error;
            {
                engine::PlaybackEngine playback(services);
                playback.set_playback_ended_handler([&] { ended++; });
                playback.set_playback_failed_handler([&](const engine::EngineError&) { failed++; });
                std::shared_ptr<engine::PlaybackSong> playbackSong = engine::make_playback_song(*song, "bench.mid", nullptr);
                t = now_qpc();
                error = playback.start(playbackSong, sink, engine::ProcessingMode::Queue, 0, false);
                while (error.ok() && ended.load() == 0 && failed.load() == 0 && ms_since(t) < 120000) Sleep(1);
                ms = ms_since(t);
                snapshot = playback.snapshot();
            }
            bool fin = error.ok() && ended.load() == 1 && failed.load() == 0;
            std::fprintf(out, "engine-play-ms=%.1f\nengine-events=%lld\nengine-finished=%d\n", ms,
                         static_cast<long long>(snapshot.processed_events), fin ? 1 : 0);
            ok = ok && fin;
        }
    }
    std::fprintf(out, "check-ok=%d\n", ok ? 1 : 0);
    std::fclose(out);
    return ok ? 0 : 1;
}
