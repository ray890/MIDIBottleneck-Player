// a Seek or a Pause in the song's last instant, "Preserve playback queue" switched on while a song plays, and a
// Pause that lands inside the send of a simulated slow output. It fails until REVCORE5-1 and REVCORE5-2 (patches-1222) are in the engine.
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <chrono>
#include <cstring>

namespace {

using Clock = std::chrono::steady_clock;

class TimedOutput : public platform::NullMidiOutput {
public:
    explicit TimedOutput(uint32_t blockOn = 0) : block_on_(blockOn) {}
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (block_on_ != 0 && packed == block_on_ && !once_.exchange(true)) {   // a full synth: the message waits until a Pause releases it
            entered = true;
            for (int i = 0; i < 10000 && !released_.load(); ++i) sleep_ms(1);
        }
        if (released_.load()) { refused_ = true; return platform::OutputStatus::success(); }
        std::lock_guard<std::mutex> lock(m_);
        sent_.push_back({ packed, Clock::now() });
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { return platform::OutputStatus::success(); }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    int count(uint32_t packed)
    {
        std::lock_guard<std::mutex> lock(m_);
        int n = 0;
        for (const auto& s : sent_) if (s.first == packed) ++n;
        return n;
    }
    double ms_since(uint32_t packed, Clock::time_point from)   // when `packed` was first sent; -1: never
    {
        std::lock_guard<std::mutex> lock(m_);
        for (const auto& s : sent_) if (s.first == packed) return std::chrono::duration<double, std::milli>(s.second - from).count();
        return -1;
    }
    std::atomic<bool> entered{ false };
private:
    uint32_t block_on_;
    std::atomic<bool> once_{ false }, released_{ false };
    bool refused_ = false;   // sending thread only
    std::mutex m_;
    std::vector<std::pair<uint32_t, Clock::time_point>> sent_;
};

// The playing thread's waiter is destroyed after the loop's last look and before the thread marks itself finished: `hook` runs there.
class LastMomentServices : public win32::Win32EngineServices {
    struct Wrap : platform::Waiter {
        std::unique_ptr<platform::Waiter> inner;
        LastMomentServices* owner = nullptr;
        ~Wrap() override { if (!owner->done.exchange(true) && owner->hook) owner->hook(); }
        platform::WaitResult wait(int64_t us, platform::PlatformError& e) override { return inner->wait(us, e); }
        void begin_spin() override { inner->begin_spin(); }
        void spin_once() override { inner->spin_once(); }
        void idle() override { inner->idle(); }
    };
public:
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override
    {
        std::unique_ptr<Wrap> w(new Wrap);
        w->inner = win32::Win32EngineServices::create_waiter(wake, error);
        w->owner = this;
        return std::unique_ptr<platform::Waiter>(w.release());
    }
    std::function<void()> hook;
    std::atomic<bool> done{ false };
};

const uint32_t kNoteOn = 0x643C90u;

void configure(PlaybackEngine& engine)
{
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 1000, 31250, 1000);
    engine.set_simulate_slowdown(false);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
}

void in_the_last_moment(ProcessingMode mode, const char* text, bool seek)
{
    const std::string name = std::string(seek ? "Seek" : "Pause") + " in the last moment, Preserve on, " + text;
    auto services = std::make_shared<LastMomentServices>();
    auto out = std::make_shared<TimedOutput>();
    PlaybackEngine engine{ services };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine);
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 48, { 0x80, 60, 0 } } });
    std::atomic<int> answered{ 0 };   // 1 accepted, 2 refused
    std::thread person;
    services->hook = [&] {
        person = std::thread([&] { answered = (seek ? engine.seek(0) : engine.pause()).ok() ? 1 : 2; });
        wait_for([&] { return answered.load() != 0 || engine.state() != PlaybackState::Playing; }, 2000);
    };
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    check(wait_for([&] { return answered.load() == 1; }, 8000), name + ": the engine accepts it");
    if (seek) check(wait_for([&] { return out->count(kNoteOn) == 2; }, 3000), name + ": the song plays again from the start (" +
        std::to_string(out->count(kNoteOn)) + " of 2)");
    else {
        check(engine.state() == PlaybackState::Paused, name + ": is paused");
        engine.resume();
    }
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 3000), name + ": the song then ends");
    if (person.joinable()) person.join();
    engine.stop();
    engine.unload();
}

// "Preserve playback queue on Pause and Seek" is read at Pause and Seek, so it may be switched on while the song plays.
void preserve_switched_on_while_playing(ProcessingMode mode, const char* text)
{
    const std::string name = std::string("Preserve switched on while playing, then Seek, ") + text;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    auto out = std::make_shared<TimedOutput>();
    PlaybackEngine engine{ services };
    configure(engine);
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 48, { 0x80, 60, 0 } }, { 9600, { 0xB0, 7, 92 } } });
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    check(wait_for([&] { return out->count(kNoteOn) == 1; }, 3000), name + ": plays");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    check(engine.seek(0).ok(), name + ": the engine accepts the Seek");
    check(wait_for([&] { return out->count(kNoteOn) == 2; }, 3000), name + ": plays on from there (" + std::to_string(out->count(kNoteOn)) + " of 2)");
    check(engine.state() == PlaybackState::Playing, name + ": the song goes on");
    engine.stop();
    engine.unload();
}

// 48 messages at once to an output simulated at 20 ms a message, so the queue lags more and more. The 31st waits in a full synth, and
// a Pause of 600 ms releases it: after Play the last 17 go out 20 ms apart as before, not in one burst.
void pause_inside_a_slow_send(ProcessingMode mode, const char* text)
{
    const std::string name = std::string("Pause inside the send of a slow output, ") + text;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    auto out = std::make_shared<TimedOutput>(0x1E07B0u);
    PlaybackEngine engine{ services };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine);
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 20000, 31250, 1000);
    engine.set_simulate_slowdown(true);
    engine.set_queue_length_limit(1000);
    std::vector<TrackEvent> events;
    for (uint8_t value = 0; value < 48; ++value) events.push_back({ 0, { 0xB0, 7, value } });
    const Loaded song = load(events);
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    check(wait_for([&] { return out->entered.load(); }, 3000), name + ": the 31st message waits in the synth");
    check(engine.pause().ok(), name + ": pauses");
    sleep_ms(600);
    const auto resumed = Clock::now();
    engine.resume();
    check(wait_for([&] { return out->count(0x2F07B0u) == 1; }, 8000), name + ": plays to the end");
    const double last = out->ms_since(0x2F07B0u, resumed);
    // 17 messages of 20 ms are 340 ms; what passed between the 31st one's time and the Pause may be caught up.
    check(last >= 200, name + ": the 17 waiting messages took " + std::to_string(static_cast<int>(last)) + " ms after Play (340 expected)");
    engine.stop();
    engine.unload();
}

} // namespace

int main(int argc, char** argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    if (!only.empty() && only != "seek" && only != "pause") { std::printf("ERROR: unknown part '%s'\n", only.c_str()); return 2; }
    const std::vector<std::pair<ProcessingMode, const char*>> modes = {
        { ProcessingMode::Queue, "Wait" }, { ProcessingMode::Drop, "Drop" }, { ProcessingMode::PerNoteIntervalGate, "note interval" },
        { ProcessingMode::DelayedNoteOff, "delayed note end" }, { ProcessingMode::NoteAttackLimit, "note start rate" },
        { ProcessingMode::OutputRateLimit, "output rate" } };
    if (only != "pause") for (const auto& m : modes) {
        in_the_last_moment(m.first, m.second, true);
        in_the_last_moment(m.first, m.second, false);
        preserve_switched_on_while_playing(m.first, m.second);
    }
    if (only != "seek") {
        pause_inside_a_slow_send(ProcessingMode::Queue, "Wait");
        pause_inside_a_slow_send(ProcessingMode::Drop, "Drop");
    }
    std::printf("review core 5 engine: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
