// a forced value cleared while its message is on the way must not stay waiting. No arguments.
//   the state     requeue puts back only what still has a forced value
//   full output   the output holds the forced message, the user sets the value back to Auto, then Pause and Play: the song goes on
//   lost output   the same, but the output fails; the next Play goes on to the song's end
// A waiting mark without a value can never be sent; the ordered loops waited for it for ever (DD-006).
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <algorithm>

using engine::ChannelOverrideState;

namespace {

const uint32_t kForcedVolume = 0x3707B0u, kLastMessage = 0x0901B0u;

class HoldingOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (packed == hold_on.load() && hold_on.exchange(0) != 0) {
            entered = true;
            for (int i = 0; i < 10000 && !released_.load() && !fail.load(); ++i) sleep_ms(1);
            if (fail.load()) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "lost");
            refused_ = true;
            return platform::OutputStatus::success();
        }
        if (packed == kLastMessage) ++last_messages;
        if (packed == kForcedVolume) ++forced;
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    std::atomic<uint32_t> hold_on{ 0 };
    std::atomic<bool> entered{ false }, fail{ false };
    std::atomic<int> last_messages{ 0 }, forced{ 0 };
private:
    std::atomic<bool> released_{ false };
    bool refused_ = false;   // sending thread only
};

void state_alone()
{
    ChannelOverrideState state;
    const int volume = 1 << static_cast<int>(ChannelAttribute::Volume), pan = 1 << static_cast<int>(ChannelAttribute::Pan);
    state.set_value(3, ChannelAttribute::Volume, 55);
    state.set_value(3, ChannelAttribute::Pan, 20);
    int32_t taken = state.take_pending_mask(3);
    check(taken == (volume | pan), "state: both values wait");
    state.requeue(3, taken);
    check(state.take_pending_mask(3) == (volume | pan), "state: both are put back while both are forced");
    state.set_value(3, ChannelAttribute::Volume, ChannelOverrideState::kAutoValue);
    state.requeue(3, taken);
    check(state.take_pending_mask(3) == pan, "state: only the value that is still forced is put back");
    state.set_value(3, ChannelAttribute::Pan, ChannelOverrideState::kAutoValue);
    state.requeue(3, taken);
    check(!state.has_pending_output(), "state: nothing waits when nothing is forced");
    state.set_value(3, ChannelAttribute::Pan, 0);   // 0 is a value like any other
    state.take_pending_mask(3);
    state.requeue(3, taken);
    check(state.take_pending_mask(3) == pan, "state: a forced 0 is put back");
    state.set_value(4, ChannelAttribute::Volume, 55);
    taken = state.take_pending_mask(4);
    state.clear();
    state.requeue(4, taken);
    check(!state.has_pending_output(), "state: nothing waits after everything was cleared");
}

void cleared_on_the_way(bool preserving, bool slow, bool lost, bool cleared)
{
    const std::string name = std::string(lost ? "Lost output" : "Full output, then Pause and Play") + (preserving ? ", queue kept" : "") +
        (slow ? ", slow output" : "") + (cleared ? ", value back to Auto" : ", value kept");
    auto out = std::make_shared<HoldingOutput>();
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, slow ? 5000 : 1000, 31250, 1000);
    engine.set_simulate_slowdown(slow);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    engine.set_queue_length_limit(1000);
    engine.set_preserve_playback_queue_on_pause_seek(preserving);
    std::vector<TrackEvent> events;
    events.push_back({ 0, { 0xB0, 7, 92 } });
    events.push_back({ 30, { 0x90, 60, 100 } });
    events.push_back({ 210, { 0x80, 60, 0 } });
    events.push_back({ 230, { 0xB0, 1, 9 } });
    const Loaded song = load(events);
    out->hold_on = kForcedVolume;
    check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": starts");
    sleep_ms(20);
    engine.set_channel_override(0, ChannelAttribute::Volume, 55);
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": the output holds the forced value");
    if (cleared) check(engine.set_channel_override(0, ChannelAttribute::Volume, ChannelOverrideState::kAutoValue).ok(), name + ": cleared");
    if (lost) {
        out->fail = true;
        check(wait_for([&] { return !engine.has_live_worker(); }, 5000), name + ": the run ends");
        out->fail = false;
        check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": starts again");
    }
    else {
        check(engine.pause().ok(), name + ": Pause succeeds");
        sleep_ms(40);
        engine.resume();
    }
    const bool ended = wait_for([&] { return engine.state() == PlaybackState::Completed; }, 5000);
    check(ended, name + ": the song comes to its end");
    check(!ended || out->last_messages.load() == 1, name + ": the last message arrives once");
    check(cleared ? out->forced.load() == 0 : out->forced.load() >= 1, name + ": the forced value arrives only when it is still forced (" + std::to_string(out->forced.load()) + ")");
    engine.stop();
    engine.unload();
}

} // namespace

int main()
{
    state_alone();
    for (int i = 0; i < 16; ++i) cleared_on_the_way((i & 1) != 0, (i & 2) != 0, (i & 4) != 0, (i & 8) != 0);
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
