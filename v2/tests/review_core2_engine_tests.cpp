// Two engine faults proven for an earlier change (12-23), with the helpers of review_core_tests.cpp. No arguments; exit 0 = passed.
// Case 1 needs patches-1222/REVCORE2-failed-reset-at-stop.patch; case 2 has no repair yet (run with "all").
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main

namespace {

class FailingReset : public GateOutput {
public:
    platform::OutputStatus reset() override
    {
        return fail ? platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "reset refused") : platform::OutputStatus::success();
    }
    std::atomic<bool> fail{ false };
};

int sounding(PlaybackEngine& e)
{
    int n = 0;
    const auto snapshot = e.channel_snapshot();
    if (snapshot) for (const auto& c : snapshot->channels) n += c.keys_down;
    return n;
}

// The song holds a note; Stop, and the output's reset fails (a synth that refuses it). Stop reports that, and the Channels
// window's state must be cleared all the same. `fail` false is the ordinary Stop.
void stop_with_failing_reset(bool fail, bool pauseFirst)
{
    const std::string name = std::string(fail ? "failed reset" : "ordinary reset") + (pauseFirst ? ", paused first" : "");
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    auto out = std::make_shared<FailingReset>();
    PlaybackEngine engine{ services };
    engine.set_channel_monitoring(true);
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 96000, { 0x80, 60, 0 } } });
    check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": starts");
    check(wait_for([&] { return sounding(engine) == 1; }), name + ": the Channels window shows the note");
    if (pauseFirst) check(engine.pause().ok(), name + ": pauses");
    out->fail = fail;
    const bool stopped = engine.stop().ok();
    if (!pauseFirst) check(stopped == !fail, name + ": Stop reports what happened");   // after a Pause the output is silent already
    const int left = sounding(engine);
    check(left == 0, name + ": " + std::to_string(left) + " notes still shown after Stop");
    out->fail = false;
    engine.stop();
    engine.unload();
}

// Preserve on: a Seek placed after the playing loop's last look and before the thread marks itself finished. The waiter is
// destroyed exactly there, so a waiter of our own opens the gap.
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

void seek_in_the_last_moment(bool preserve)
{
    const std::string name = std::string("Seek in the last moment, Preserve ") + (preserve ? "on" : "off");
    auto services = std::make_shared<LastMomentServices>();
    auto out = std::make_shared<GateOutput>();
    PlaybackEngine engine{ services };
    engine.set_preserve_playback_queue_on_pause_seek(preserve);
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 48, { 0x80, 60, 0 } } });
    std::atomic<bool> accepted{ false };
    services->hook = [&] { std::thread t([&] { accepted = engine.seek(0).ok(); }); t.detach();   // that Seek waits for this thread
        wait_for([&] { return accepted.load() || engine.state() != PlaybackState::Playing; }, 2000); };
    check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": starts");
    check(wait_for([&] { return accepted.load(); }), name + ": the engine accepts the Seek");
    check(wait_for([&] { return out->count(0x643C90) == 2; }, 3000), name + ": the song plays again from the start (" +
        std::to_string(out->count(0x643C90)) + " of 2)");
    engine.stop();
    engine.unload();
}

} // namespace

int main(int argc, char**)
{
    stop_with_failing_reset(false, false);
    stop_with_failing_reset(true, false);
    stop_with_failing_reset(false, true);
    stop_with_failing_reset(true, true);
    if (argc > 1) {
        seek_in_the_last_moment(false);
        seek_in_the_last_moment(true);
    }
    std::printf("review core 2 engine: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
