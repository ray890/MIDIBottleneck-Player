// 1. "Preserve playback queue on Pause and Seek" with Per-note gate or Delayed note-off: a held note goes out at the
// gate's own time, not when the song's next event is due. 2. Pause (or Stop) when the run has played everything but has not told its
// end yet, forced with the engine's two test delays: the end is told once, and nothing is sent a second time.
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <algorithm>

namespace {

const uint32_t kNoteOn = 0x643C90u, kNext = 0x0901B0u;
using Clock = std::chrono::steady_clock;

class LogOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (packed == hold_on.load() && !entered.exchange(true))
            for (int i = 0; i < 5000 && !released_.load(); ++i) sleep_ms(1);
        std::lock_guard<std::mutex> lock(m_);
        sent_.push_back({ packed, Clock::now() });
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { return platform::OutputStatus::success(); }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    static bool same(uint32_t sent, uint32_t wanted)   // a note's end: any velocity, 80 or 90 with velocity 0
    {
        if (wanted != 0) return sent == wanted;
        return ((sent & 0xF0) == 0x80 || ((sent & 0xF0) == 0x90 && (sent >> 16) == 0)) && ((sent >> 8) & 0x7F) == 0x3C;
    }
    int count(uint32_t wanted)
    {
        std::lock_guard<std::mutex> lock(m_);
        return static_cast<int>(std::count_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return same(s.packed, wanted); }));
    }
    double ms(uint32_t wanted, Clock::time_point from)   // -1: never sent
    {
        std::lock_guard<std::mutex> lock(m_);
        for (const Sent& s : sent_) if (same(s.packed, wanted)) return std::chrono::duration<double, std::milli>(s.at - from).count();
        return -1;
    }
    std::atomic<uint32_t> hold_on{ 0 };
    std::atomic<bool> entered{ false };
private:
    struct Sent { uint32_t packed; Clock::time_point at; };
    std::atomic<bool> released_{ false };
    std::mutex m_;
    std::vector<Sent> sent_;
};

struct Mode { ProcessingMode mode; const char* text; bool slow; };
const Mode kModes[] = {
    { ProcessingMode::Queue, "Wait", false }, { ProcessingMode::Queue, "Wait with a slow output", true },
    { ProcessingMode::Drop, "Drop", false }, { ProcessingMode::Drop, "Drop with a slow output", true },
    { ProcessingMode::PerNoteIntervalGate, "Per-note gate", false }, { ProcessingMode::DelayedNoteOff, "Delayed note-off", false },
    { ProcessingMode::NoteAttackLimit, "Note start gate", false }, { ProcessingMode::OutputRateLimit, "Output rate gate", false },
};

void configure(PlaybackEngine& engine, const Mode& m, int64_t microseconds)
{
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, microseconds, 31250, 1000);
    engine.set_simulate_slowdown(m.slow);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    engine.set_queue_length_limit(1000);
    engine.set_chase_midi_state_on_play_seek(false);
}

// A short note at tick 30 (about 160 ms) and the next event at `next` (tick 330: about 1.7 s).
std::vector<TrackEvent> song_events(uint32_t next)
{
    std::vector<TrackEvent> events;
    events.push_back({ 0, { 0xB0, 7, 92 } });
    events.push_back({ 30, { 0x90, 60, 100 } });
    events.push_back({ 32, { 0x80, 60, 0 } });
    events.push_back({ next, { 0xB0, 1, 9 } });
    return events;
}

// 1: how 0 plain, 1 with Pause and Play while the note sounds, 2 spacing follows traffic and at most 4 notes per interval
void held_note(const Mode& m, bool preserve, int how)
{
    const std::string name = std::string(m.text) + (preserve ? ", Preserve on" : ", Preserve off") +
        (how == 1 ? ", Pause and Play" : how == 2 ? ", spacing follows traffic" : "");
    auto out = std::make_shared<LogOutput>();
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m, 100000);
    engine.set_preserve_playback_queue_on_pause_seek(preserve);
    if (how == 2) { engine.set_scale_note_interval_by_traffic(true); engine.set_interval_polyphony_limit_enabled(true); engine.set_interval_polyphony_limit(4); }
    const Loaded song = load(song_events(330));
    const auto start = Clock::now();
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    if (how == 1) {
        check(wait_for([&] { return out->count(kNoteOn) == 1; }, 3000), name + ": the note starts");
        check(engine.pause().ok(), name + ": Pause succeeds");
        sleep_ms(50);
        engine.resume();
    }
    check(wait_for([&] { return out->count(kNext) == 1; }, 8000), name + ": reaches the next event");
    const double on = out->ms(kNoteOn, start), off = out->ms(0, start), next = out->ms(kNext, start);
    std::printf("%s: note on %.0f ms, note off %.0f ms, next event %.0f ms\n", name.c_str(), on, off, next);
    check(on >= 0 && next - on > 700, name + ": the note starts at its own time");
    if (how == 1 && !preserve) check(off < 0, name + ": the Pause's reset ended the note, nothing more is sent for it");
    else check(off > on && next - off > 500, name + ": the note ends at its own time");
    check(out->count(kNoteOn) == 1 && (how == 1 || out->count(0) == 1), name + ": each once");
    engine.unload();
}

// 2: held: the Player's real order (Pause during the last message, Play, Pause, Play)
void at_the_end(const Mode& m, bool preserve, bool held, bool stop)
{
    const std::string name = std::string("At the end, ") + m.text + (preserve ? ", Preserve on" : ", Preserve off") +
        (held ? ", paused in the last message" : "") + (stop ? ", Stop" : ", Pause, Play");
    auto out = std::make_shared<LogOutput>();
    if (held) out->hold_on = kNext;
    std::atomic<int> ended{ 0 }, failed{ 0 };
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_playback_ended_handler([&] { ++ended; });
    engine.set_playback_failed_handler([&](const EngineError&) { ++failed; });
    configure(engine, m, 1000);
    engine.set_preserve_playback_queue_on_pause_seek(preserve);
    const Loaded song = load(song_events(60));
    engine::EngineCore::set_test_exit_release_delay_ms(400);
    engine::EngineCore::set_test_pause_restart_delay_ms(900);
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    if (held) {
        check(wait_for([&] { return out->entered.load(); }, 5000), name + ": reaches the last message");
        engine.set_preserve_playback_queue_on_pause_seek(true);
        check(engine.pause().ok(), name + ": the first Pause succeeds");
        engine.resume();
    }
    check(wait_for([&] { return out->count(kNext) == 1; }, 5000), name + ": the last message goes out");
    sleep_ms(120);   // the run has nothing left and stands in the test delay before it tells its end
    if (ended.load() != 0) std::printf("NOTE %s: the end was told before the request (a slow PC)\n", name.c_str());
    if (stop) {
        const bool before = ended.load() != 0;
        check(engine.stop().ok(), name + ": Stop succeeds");
        sleep_ms(900);
        check(ended.load() == (before ? 1 : 0), name + ": the end is not told after Stop (" + std::to_string(ended.load()) + ")");
    }
    else {
        check(engine.pause().ok(), name + ": Pause succeeds");
        engine.resume();
        check(wait_for([&] { return ended.load() >= 1 && !engine.has_live_worker(); }, 5000), name + ": Play comes to the end");
        sleep_ms(600);
        check(ended.load() == 1, name + ": the end is told once (" + std::to_string(ended.load()) + ")");
        check(engine.state() == PlaybackState::Completed, name + ": is at its end");
    }
    check(failed.load() == 0, name + ": no fault told");
    check(out->count(kNext) == 1, name + ": the last message goes out once (" + std::to_string(out->count(kNext)) + ")");
    engine::EngineCore::set_test_exit_release_delay_ms(0);
    engine::EngineCore::set_test_pause_restart_delay_ms(0);
    engine.unload();
}

} // namespace

int main()
{
    for (const Mode& m : kModes)
        if (m.mode == ProcessingMode::PerNoteIntervalGate || m.mode == ProcessingMode::DelayedNoteOff)
            for (int preserve = 0; preserve < 2; ++preserve)
                for (int how = 0; how < 3; ++how) held_note(m, preserve != 0, how);
    for (const Mode& m : kModes)
        for (int preserve = 0; preserve < 2; ++preserve) {
            at_the_end(m, preserve != 0, false, false);
            at_the_end(m, preserve != 0, false, true);
            if (preserve == 0) at_the_end(m, false, true, false);
        }
    std::printf("%s: %d checks, %d failures\n", g_failures != 0 ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}
