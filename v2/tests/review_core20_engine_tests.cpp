// the engine, two places where it was left "Playing" or "Paused" with nobody to play:
// 1. "Preserve playback queue" switched on during a song, then Pause while the output still holds the song's last message:
//    the ordinary loops ended although paused, and Play then never came to the end.
// 2. A Seek or a Pause whose new playback thread cannot be started (Play in the same case ends Stopped, DD-045).
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <algorithm>
#include <chrono>
#include <cstring>

namespace {

const uint32_t kLastMessage = 0x5C07B0u;

// Holds the last message until a Pause, Stop or Seek releases it; it has taken the message then (a slow synth).
class SlowLastOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (packed == kLastMessage && hold.load()) {
            entered = true;
            for (int i = 0; i < 10000 && !released_.load(); ++i) sleep_ms(1);
            ++last_sent;
        }
        else if (packed == kLastMessage) ++last_sent;
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { return platform::OutputStatus::success(); }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    std::atomic<bool> hold{ true }, entered{ false };
    std::atomic<int> last_sent{ 0 };
private:
    std::atomic<bool> released_{ false };
};

class ThreadlessServices : public win32::Win32EngineServices {   // refuses the playback thread while `refuse` is set
public:
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority, const char* name,
        platform::PlatformError& error) override
    {
        if (refuse.load() && std::strcmp(name, "MIDI bottleneck scheduler") == 0) {
            error.type = "OutOfMemoryException";
            error.message = "no thread";
            return nullptr;
        }
        return win32::Win32EngineServices::start_thread(std::move(body), priority, name, error);
    }
    std::atomic<bool> refuse{ false };
};

struct Mode { ProcessingMode mode; const char* text; bool slow; };

std::vector<TrackEvent> short_song()
{
    std::vector<TrackEvent> events;
    events.push_back({ 10, { 0x90, 60, 100 } });
    events.push_back({ 30, { 0x80, 60, 0 } });
    events.push_back({ 60, { 0xB0, 7, 92 } });
    return events;
}

void configure(PlaybackEngine& engine, const Mode& m)
{
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, m.slow ? 5000 : 1000, 31250, 1000);
    engine.set_simulate_slowdown(m.slow);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    engine.set_queue_length_limit(1000);
}

void pause_at_the_last_message(const Mode& m, int then)   // then: 0 Play, 1 Stop, 2 Seek and Play
{
    static const char* const kThen[] = { "Play", "Stop", "Seek, then Play" };
    const std::string name = std::string("Pause at the last message, ") + m.text + ", " + kThen[then];
    auto out = std::make_shared<SlowLastOutput>();
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    std::atomic<int> ended{ 0 };
    engine.set_playback_ended_handler([&] { ++ended; });
    configure(engine, m);
    const Loaded song = load(short_song());
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": reaches the last message");
    check(engine.pause().ok(), name + ": Pause succeeds");
    sleep_ms(150);
    check(engine.state() == PlaybackState::Paused && ended.load() == 0, name + ": is paused, not ended");
    out->hold = false;
    if (then == 1) check(engine.stop().ok() && engine.state() == PlaybackState::Stopped, name + ": is stopped");
    else {
        if (then == 2) check(engine.seek(0).ok() && engine.state() == PlaybackState::Paused, name + ": Seek stays paused");
        engine.resume();
        check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 5000), name + ": the song ends after Play");
        check(wait_for([&] { return ended.load() == 1; }, 2000), name + ": its end is told once");
        check(out->last_sent.load() == (then == 2 ? 2 : 1), name + ": the last message went out " + std::to_string(out->last_sent.load()) + " times");
    }
    engine.stop();
    engine.unload();
}

void no_thread(const Mode& m, int action)   // 0 Seek while playing, 1 Seek while paused, 2 Pause
{
    static const char* const kAction[] = { "Seek while playing", "Seek while paused", "Pause" };
    const std::string name = std::string("No playback thread, ") + kAction[action] + ", " + m.text;
    auto services = std::make_shared<ThreadlessServices>();
    auto out = std::make_shared<SlowLastOutput>();
    out->hold = false;
    PlaybackEngine engine{ services };
    configure(engine, m);
    std::vector<TrackEvent> events = short_song();
    events.push_back({ 4000, { 0x90, 60, 100 } });
    const Loaded song = load(events);
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    if (action == 1) check(engine.pause().ok(), name + ": pauses");
    services->refuse = true;
    const EngineError error = action == 2 ? engine.pause() : engine.seek(1000);
    check(error.type == "OutOfMemoryException" && error.message == "no thread", name + ": says why (" + error.type + ")");
    check(!engine.has_live_worker() && engine.state() == PlaybackState::Stopped, name + ": the engine is Stopped");
    services->refuse = false;
    check(engine.stop().ok(), name + ": Stop is clean");
    check(engine.start(song.playback, out, m.mode, song.playback->duration_us).ok(), name + ": Play works again");
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 5000), name + ": and comes to the end");
    engine.stop();
    engine.unload();
}

} // namespace

int main()
{
    const Mode modes[] = {
        { ProcessingMode::Queue, "Wait", false }, { ProcessingMode::Queue, "Wait with a slow output", true },
        { ProcessingMode::Drop, "Drop", false }, { ProcessingMode::Drop, "Drop with a slow output", true },
        { ProcessingMode::PerNoteIntervalGate, "Per-note gate", false }, { ProcessingMode::DelayedNoteOff, "Delayed note-off", false },
        { ProcessingMode::NoteAttackLimit, "Note start gate", false }, { ProcessingMode::OutputRateLimit, "Output rate gate", false },
    };
    for (const Mode& m : modes) for (int then = 0; then < 3; ++then) pause_at_the_last_message(m, then);
    for (const Mode& m : modes) for (int action = 0; action < 3; ++action) no_thread(m, action);
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
