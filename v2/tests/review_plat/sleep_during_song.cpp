// (first version: a song plays while the PC falls asleep for an hour. After waking the song goes on from
// where it was: no burst of missed messages, no jump. A PC that is only busy, or an output that is only slow, for 3 seconds is caught
// up as always. No device is opened and nothing sleeps: the player's own Windows clock and waiter run on made-up Windows calls
// (fake_sleep.h).
// Run: sleep_during_song.exe                  exit 0 = pass, 1 = fail, 2 = could not run
//      sleep_during_song.exe --no-awake-call  as Windows XP and Vista, which cannot tell: the song jumps, as before
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "win32_timing.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::engine;

// ---- the made-up PC
enum class Next { Nothing, Sleep, SleepTimerRunsOn, Busy };
static std::atomic<int64_t> g_counter_ahead{ 0 };   // ticks the counter has gone on beyond the real one
static std::atomic<int64_t> g_awake_ahead{ 0 };     // the same for the awake time, 100 ns
static std::atomic<Next> g_next{ Next::Nothing };   // what the next wait on the timer meets
static bool g_no_awake_call = false;

static int64_t frequency() { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }
static void pc_sleeps(double seconds) { g_counter_ahead.fetch_add(static_cast<int64_t>(seconds * static_cast<double>(frequency()))); }
static void pc_is_busy(int seconds) { g_awake_ahead.fetch_add(seconds * 10000000LL); g_counter_ahead.fetch_add(seconds * frequency()); }

BOOL WINAPI fake_QueryPerformanceCounter(LARGE_INTEGER* value)
{
    const int64_t ahead = g_counter_ahead.load();
    if (!QueryPerformanceCounter(value)) return FALSE;
    value->QuadPart += ahead;
    return TRUE;
}
static BOOL WINAPI fake_awake_time(PULONGLONG value)
{
    const int64_t ahead = g_awake_ahead.load();
    if (!QueryUnbiasedInterruptTime(value)) return FALSE;
    *value += static_cast<ULONGLONG>(ahead);
    return TRUE;
}
FARPROC WINAPI fake_GetProcAddress(HMODULE module, LPCSTR name)
{
    if (std::strcmp(name, "QueryUnbiasedInterruptTime") != 0) return GetProcAddress(module, name);
    return g_no_awake_call ? nullptr : reinterpret_cast<FARPROC>(reinterpret_cast<void*>(&fake_awake_time));
}
DWORD WINAPI fake_WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL all, DWORD milliseconds)
{
    const Next next = g_next.exchange(Next::Nothing);
    if (next == Next::Sleep || next == Next::SleepTimerRunsOn) pc_sleeps(3600);
    if (next == Next::Busy) pc_is_busy(3);
    if (next == Next::SleepTimerRunsOn) return WAIT_OBJECT_0;   // the timer went on during the sleep: over at once
    return WaitForMultipleObjects(count, handles, all, milliseconds);
}

class CountingOutput : public platform::NullMidiOutput {
public:
    std::atomic<int> sent{ 0 };
    std::atomic<Next> next{ Next::Nothing };   // what the next message meets inside the output
    void inside()
    {
        const Next n = next.exchange(Next::Nothing);
        if (n == Next::Sleep) pc_sleeps(3600);
        if (n == Next::Busy) pc_is_busy(3);
    }
    platform::OutputStatus send_short(uint32_t) override { inside(); sent.fetch_add(1); return platform::OutputStatus::success(); }
    bool try_send_short(uint32_t, platform::OutputStatus&) override { inside(); sent.fetch_add(1); return true; }
};

static void put_vlq(std::vector<uint8_t>& out, uint32_t v)
{
    uint8_t b[5]; int n = 0;
    b[n++] = v & 0x7F;
    while ((v >>= 7) != 0) b[n++] = static_cast<uint8_t>(0x80 | (v & 0x7F));
    while (n > 0) out.push_back(b[--n]);
}

class MemoryFile : public platform::ByteSource {
public:
    explicit MemoryFile(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size()) return 0;
        if (static_cast<int64_t>(count) > size() - offset) count = static_cast<size_t>(size() - offset);
        std::memcpy(buffer, bytes_.data() + offset, count);
        return count;
    }
private:
    std::vector<uint8_t> bytes_;
};

// One note a second (half a second long) for `minutes`; 96 ticks a quarter, 120 quarters a minute.
static std::shared_ptr<PlaybackSong> make_song(int minutes)
{
    std::vector<uint8_t> t;
    uint32_t last = 0;
    for (int i = 0; i < minutes * 60; ++i)
        for (int off = 0; off < 2; ++off) {
            const uint32_t tick = static_cast<uint32_t>(i) * 192 + off * 96;
            put_vlq(t, tick - last);
            last = tick;
            t.push_back(off ? 0x80 : 0x90); t.push_back(static_cast<uint8_t>(40 + i % 48)); t.push_back(off ? 0 : 100);
        }
    const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
    t.insert(t.end(), end, end + 4);
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    for (int s = 24; s >= 0; s -= 8) f.push_back(static_cast<uint8_t>(t.size() >> s));
    f.insert(f.end(), t.begin(), t.end());
    std::shared_ptr<Song> song = std::make_shared<Song>();
    MemoryFile source(f);
    LoadError error;
    if (!load_song(source, LoadOptions(), *song, error)) { std::printf("COULD NOT RUN: the made-up song did not load\n"); std::exit(2); }
    return make_playback_song(*song, "memory.mid", song);
}

static void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static int g_failed = 0, g_passed = 0;
static void judge(bool ok, const std::string& text)
{
    (ok ? g_passed : g_failed)++;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", text.c_str());
    std::fflush(stdout);
}

static double cpu_seconds()
{
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    return ((static_cast<uint64_t>(k.dwHighDateTime) + u.dwHighDateTime) * 4294967296.0 + k.dwLowDateTime + static_cast<double>(u.dwLowDateTime)) / 1e7;
}

struct Setup {
    ProcessingMode mode = ProcessingMode::Queue;
    bool paced = false;      // the song waits for a slow output
    bool slowdown = false;   // Simulate slowdown: 0.7 s a message, two messages a second, so its queue is full
    int policy = -1;         // the queue-full mode
    int limit = 1;
};
enum class Where { Wait, Send, Paused };

static void one_case(const std::string& name, const Setup& setup, Where where, Next what, bool jumpExpected = false)
{
    g_next = Next::Nothing;
    std::shared_ptr<CountingOutput> output = std::make_shared<CountingOutput>();
    PlaybackEngine engine(std::make_shared<win32::Win32EngineServices>());
    engine.set_simulate_slowdown(setup.slowdown);
    if (setup.slowdown) engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 700000, 31250, 1000);
    if (setup.policy >= 0) { engine.set_queue_length_limit(setup.limit); engine.set_overflow_policy(static_cast<OverflowPolicy>(setup.policy)); }
    engine.set_output_paced_timeline(setup.paced);
    engine.set_output_paced_allowance_microseconds(5000);
    EngineError e = engine.start(make_song(30), output, setup.mode);
    if (!e.ok()) { std::printf("COULD NOT RUN: %s: %s\n", name.c_str(), e.message.c_str()); std::exit(2); }
    pause_ms(1200);
    if (where == Where::Paused) { engine.pause(); pause_ms(100); }
    const int before = output->sent.load();
    const double at = engine.snapshot().intended_timeline_microseconds / 1e6;
    const int64_t ahead = g_counter_ahead.load();
    const auto began = std::chrono::steady_clock::now();
    if (where == Where::Paused) { if (what == Next::Busy) pc_is_busy(3); else pc_sleeps(3600); engine.resume(); }
    else if (where == Where::Send) output->next = what;
    else g_next = what;
    for (int i = 0; i < 200 && g_counter_ahead.load() == ahead; ++i) pause_ms(10);
    if (g_counter_ahead.load() == ahead) { std::printf("COULD NOT RUN: %s: nothing to meet the sleep\n", name.c_str()); std::exit(2); }
    const double cpu = cpu_seconds();
    pause_ms(1200);
    const double used = cpu_seconds() - cpu;
    const double passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    const double moved = engine.snapshot().intended_timeline_microseconds / 1e6 - at;
    const int sent = output->sent.load() - before;
    const PlaybackState state = engine.state();
    const long long dropped = engine.snapshot().dropped_events;
    engine.stop();
    if (setup.policy >= 0 && dropped == 0) { std::printf("COULD NOT RUN: %s: its queue was never full\n", name.c_str()); std::exit(2); }
    bool ok;
    if (jumpExpected) ok = state == PlaybackState::Completed;
    else if (what == Next::Busy && where != Where::Paused)   // caught up (3 s more), or with a paced song waited for (none)
        ok = setup.paced && where == Where::Send ? moved < passed + 0.3 && sent <= 2 * passed + 2
            : moved > passed + 2.4 && moved < passed + 3.3 && (setup.slowdown || sent >= 2 * passed + 4);
    else ok = state == PlaybackState::Playing && moved > passed - 0.7 && moved < passed + 0.3 && sent <= 2 * passed + 2 && used < 0.5 * passed;
    char text[300];
    std::snprintf(text, sizeof text, "%s: in %.1f s the song moved %.1f s, %d messages, %.2f s processor time%s", name.c_str(), passed, moved, sent, used,
        state == PlaybackState::Completed ? ", THE SONG HAS ENDED" : "");
    judge(ok, text);
}

#ifdef HAS_AWAKE_COUNTER
// The clock itself, read by four threads while the PC sleeps 300 times: never back, never a jump; short sleeps and busy times stay in.
static void clock_cases()
{
    const int64_t f = frequency();
    int64_t slept = win32::slept_ticks();
    win32::awake_counter_now();
    pc_is_busy(5);
    win32::awake_counter_now();
    judge(win32::slept_ticks() == slept, "the PC busy for 5 s: nothing left out");
    pc_sleeps(0.8);
    pause_ms(600);
    win32::awake_counter_now();
    judge(win32::slept_ticks() == slept, "a stop of 0.8 s: nothing left out");
    std::atomic<bool> stop{ false };
    std::atomic<int> back{ 0 }, jumps{ 0 };
    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i) readers.emplace_back([&] {
        int64_t last = win32::awake_counter_now();
        LARGE_INTEGER real; QueryPerformanceCounter(&real);
        while (!stop) {
            const int64_t now = win32::awake_counter_now();
            LARGE_INTEGER realNow; QueryPerformanceCounter(&realNow);
            if (now < last) ++back;
            if (now - last > realNow.QuadPart - real.QuadPart + f / 2) ++jumps;
            last = now; real = realNow;
        }
    });
    double total = 0;
    for (int i = 0; i < 300; ++i) { const double s = i % 3 == 0 ? 1.1 : i % 3 == 1 ? 30.0 : 7200.0; pc_sleeps(s); total += s; pause_ms(2); }
    stop = true;
    for (std::thread& t : readers) t.join();
    win32::awake_counter_now();
    const double kept = total - static_cast<double>(win32::slept_ticks() - slept) / static_cast<double>(f);
    char text[200];
    std::snprintf(text, sizeof text, "four threads, 300 sleeps: %d readings went back, %d jumped, %.1f ms of each sleep left in", back.load(), jumps.load(), kept * 1000 / 300);
    judge(back == 0 && jumps == 0 && kept > 0 && kept < 300 * 0.04, text);
}
#endif

int main(int argc, char** argv)
{
    if (argc > 1 && std::strcmp(argv[1], "--no-awake-call") != 0) { std::printf("COULD NOT RUN: unknown word %s\n", argv[1]); return 2; }
    g_no_awake_call = argc > 1;
    Setup plain;
    if (g_no_awake_call) {
        one_case("Windows without the awake time: the song jumps over the hour and ends", plain, Where::Wait, Next::Sleep, true);
        one_case("Windows without the awake time: busy 3 s", plain, Where::Wait, Next::Busy);
    }
    else {
        const char* modes[] = { "Queue", "Drop", "PerNoteIntervalGate", "DelayedNoteOff", "NoteAttackLimit", "OutputRateLimit" };
        const char* policies[] = { "DropNewest", "DropOldest", "ClearBufferAndCatchUp", "DropIncomingCompleteNotes", "DropOldestCompleteNote", "DropBackground" };
        for (int i = 0; i < 6; ++i) { Setup s; s.mode = static_cast<ProcessingMode>(i); one_case(std::string("asleep, ") + modes[i], s, Where::Wait, Next::Sleep); }
        one_case("asleep, a timer that goes on during sleep", plain, Where::Wait, Next::SleepTimerRunsOn);
        one_case("asleep inside a message to the output", plain, Where::Send, Next::Sleep);
        one_case("asleep while paused", plain, Where::Paused, Next::Sleep);
        Setup paced; paced.paced = true;
        one_case("asleep, the song waits for a slow output", paced, Where::Wait, Next::Sleep);
        one_case("asleep inside a message, the song waits for a slow output", paced, Where::Send, Next::Sleep);
        Setup slow; slow.slowdown = true;
        one_case("asleep, Simulate slowdown", slow, Where::Wait, Next::Sleep);
        for (int i = 0; i < 6; ++i) {
            Setup s = slow; s.mode = ProcessingMode::Drop; s.policy = i;
            one_case(std::string("asleep, Simulate slowdown, queue full: ") + policies[i], s, Where::Wait, Next::Sleep);
        }
        one_case("busy 3 s", plain, Where::Wait, Next::Busy);
        one_case("the output busy 3 s", plain, Where::Send, Next::Busy);
        one_case("the output busy 3 s, the song waits for it", paced, Where::Send, Next::Busy);
        one_case("busy 3 s, Simulate slowdown", slow, Where::Wait, Next::Busy);
        one_case("busy 3 s while paused", plain, Where::Paused, Next::Busy);
#ifdef HAS_AWAKE_COUNTER
        clock_cases();
#endif
    }
    std::printf("%s: %d ok, %d failed\n", g_failed ? "FAIL" : "PASS", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
