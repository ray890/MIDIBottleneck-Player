// the engine. 1. A forced value set while Stop's final reset still runs goes out after that reset, not in its middle
// and not only at the next Play. 2. A Pause that keeps the queue, while a full output holds a start value, a forced value, a sent
// value or a channel's silencing: nothing goes out during the Pause and nothing is lost after Play. 3. The run that waits at a
// Pause after the song's last message: forced value, new song, closing, a lost output.
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <algorithm>

namespace {

const uint32_t kVolume = 0x5C07B0u, kProgram = 0x05C0u, kPan = 0x1E0AB0u;        // the song's start values
const uint32_t kForced = 0x3707B0u, kSentPan = 0x500AB0u;                          // set by the test
const uint32_t kSustainOff = 0x0040B0u, kSoundOff = 0x0078B0u, kNotesOff = 0x007BB0u;

class TestOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (fail.load()) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "lost");
        if (packed == hold_on.load() && hold_on.exchange(0) != 0) {
            entered = true;
            for (int i = 0; i < 60000 && !released_.load(); ++i) sleep_ms(1);
            if (!released_.load()) held_too_long = true;
            if (refuses.load()) { refused_ = true; return platform::OutputStatus::success(); }
        }
        else if (refuses.load() && !room_again.load() && released_.load()) { refused_ = true; return platform::OutputStatus::success(); }
        {
            std::lock_guard<std::mutex> lock(m_);
            if (resetting.load()) ++in_reset_;
            sent_.push_back(packed);
        }
        if (packed == 0x643C90u && at_note) { auto f = at_note; at_note = nullptr; f(); }
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override
    {
        if (slow_reset.load()) {
            resetting = true;
            for (int i = 0; i < 10000 && slow_reset.load(); ++i) sleep_ms(1);
            resetting = false;
        }
        std::lock_guard<std::mutex> lock(m_);
        sent_.clear();   // the synth has forgotten what it got
        return platform::OutputStatus::success();
    }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    int count(uint32_t packed) { std::lock_guard<std::mutex> lock(m_); return static_cast<int>(std::count(sent_.begin(), sent_.end(), packed)); }
    bool after(uint32_t first, uint32_t second)
    {
        std::lock_guard<std::mutex> lock(m_);
        const auto a = std::find(sent_.begin(), sent_.end(), first);
        return a != sent_.end() && std::find(a, sent_.end(), second) != sent_.end();
    }
    int total() { std::lock_guard<std::mutex> lock(m_); return static_cast<int>(sent_.size()); }
    int in_reset() { std::lock_guard<std::mutex> lock(m_); return in_reset_; }
    std::atomic<uint32_t> hold_on{ 0 };
    std::atomic<bool> held_too_long{ false };   // no real output gives a message back without a Pause or Stop: NOT RUN
    std::function<void()> at_note;              // set before Play, called by the sending thread after the note's start
    std::atomic<bool> entered{ false }, refuses{ false }, room_again{ false }, slow_reset{ false }, resetting{ false }, fail{ false };
private:
    std::atomic<bool> released_{ false };
    bool refused_ = false;   // sending thread only
    std::mutex m_;
    std::vector<uint32_t> sent_;
    int in_reset_ = 0;
};

int g_not_run = 0;

// MIDIBN_TEST_STALL_MS makes the test's own thread stand still at each place where a busy PC could stop it.
void may_stand_still()
{
    static const int ms = [] { const char* t = std::getenv("MIDIBN_TEST_STALL_MS"); return t ? std::atoi(t) : 0; }();
    if (ms > 0) sleep_ms(ms);
}

struct Mode { ProcessingMode mode; const char* text; bool slow; };
const Mode kModes[] = {
    { ProcessingMode::Queue, "Wait", false }, { ProcessingMode::Queue, "Wait with a slow output", true },
    { ProcessingMode::Drop, "Drop", false }, { ProcessingMode::Drop, "Drop with a slow output", true },
    { ProcessingMode::PerNoteIntervalGate, "Per-note gate", false }, { ProcessingMode::DelayedNoteOff, "Delayed note-off", false },
    { ProcessingMode::NoteAttackLimit, "Note start gate", false }, { ProcessingMode::OutputRateLimit, "Output rate gate", false },
};

void configure(PlaybackEngine& engine, const Mode& m)
{
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, m.slow ? 5000 : 1000, 31250, 1000);
    engine.set_simulate_slowdown(m.slow);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    engine.set_queue_length_limit(1000);
    engine.set_chase_midi_state_on_play_seek(true);
}

// Start values, a long note, a short one and the song's last message.
std::vector<TrackEvent> song_events(uint32_t end)
{
    std::vector<TrackEvent> events;
    events.push_back({ 0, { 0xB0, 7, 92 } });
    events.push_back({ 0, { 0xC0, 5 } });
    events.push_back({ 0, { 0xB0, 10, 30 } });
    events.push_back({ 30, { 0x90, 60, 100 } });
    events.push_back({ end - 20, { 0x80, 60, 0 } });
    events.push_back({ end, { 0xB0, 1, 9 } });
    return events;
}
const uint32_t kNoteOn = 0x643C90u, kNoteOff = 0x003C80u, kLast = 0x0901B0u;

// ended: the song is over before Stop, so the reset runs without a playback thread; then: 0 wait, 1 Play during the reset
void force_during_reset(const Mode& m, bool ended, bool muted, int then)
{
    const std::string name = std::string("Forced value during a slow reset, ") + m.text + (ended ? ", song over" : ", while playing") +
        (muted ? ", channel off" : "") + (then ? ", Play at once" : "");
    auto out = std::make_shared<TestOutput>();
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m);
    const Loaded song = load(song_events(ended ? 60 : 2000));
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return out->count(ended ? kLast : kNoteOn) > 0; }, 5000), name + ": plays");
    if (ended) check(wait_for([&] { return engine.state() == PlaybackState::Completed && !engine.has_live_worker(); }, 5000), name + ": ends");
    if (muted) engine.set_channel_enabled(0, false);
    out->slow_reset = true;
    check(engine.stop().ok(), name + ": Stop returns");
    check(wait_for([&] { return out->resetting.load(); }, 2000), name + ": the reset runs");
    const int before = out->count(kForced);
    check(engine.set_channel_override(0, ChannelAttribute::Volume, 55).ok(), name + ": the value is taken");
    if (then) check(engine.start(song.playback, out, m.mode).ok(), name + ": Play is taken");
    sleep_ms(40);
    check(out->count(kForced) == before && out->in_reset() == 0, name + ": nothing goes out in the middle of the reset");
    out->slow_reset = false;
    if (muted) { sleep_ms(80); check(out->count(kForced) == 0, name + ": nothing for a channel that is off"); }
    else check(wait_for([&] { return out->count(kForced) >= 1; }, 2000), name + ": the value is on the synth after the reset");
    sleep_ms(30);
    check(out->count(kForced) <= 1, name + ": once");
    engine.stop();
    engine.unload();
}

enum What { StartValue, ForcedValue, SentValue, Mute, MuteInPause, MuteAndBackInPause };

void pause_in_full_output(const Mode& m, bool preserving, What what, bool room)
{
    static const char* const kWhat[] = { "a start value", "a forced value", "a sent value", "a channel switched off",
        "a channel switched off during the Pause", "a channel switched off and on during the Pause" };
    const std::string name = std::string("Pause in a full output, ") + kWhat[what] + ", " + m.text + (preserving ? ", preserving loop" : "") +
        (room ? ", room during the Pause" : "");
    auto out = std::make_shared<TestOutput>();
    out->refuses = true;
    out->room_again = room;
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m);
    engine.set_preserve_playback_queue_on_pause_seek(preserving);
    const Loaded song = load(song_events(230));
    std::atomic<int> told{ 0 };
    if (what == StartValue) out->hold_on = kProgram;
    if (what == MuteInPause || what == MuteAndBackInPause) out->hold_on = kNoteOn;
    // asked for from inside the note's own send, so the run cannot come to its end first. Measured: the
    // preserving loop of Per-note gate and Delayed note-off sends a gated note only when the song's next event is due, here the note's
    // end at tick 210, about 100 ms before the song's end. The test's thread asked 20 ms later; standing still longer than that, it asked
    // after the end, so it did the sending itself, inside the call, and waited there for a release that only its own Pause would give.
    // With another song event just after the note the same delay did no harm in any mode.
    if (what == ForcedValue || what == SentValue || what == Mute) {
        out->hold_on = what == ForcedValue ? kForced : what == SentValue ? kSentPan : kSustainOff;
        out->at_note = [&] {
            if (what == ForcedValue) engine.set_channel_override(0, ChannelAttribute::Volume, 55);
            else if (what == SentValue) engine.send_explicit_channel_attribute(0, ChannelAttribute::Pan, 80, [&](const EngineError&) { ++told; });
            else engine.set_channel_enabled(0, false);
        };
    }
    check(engine.start(song.playback, out, m.mode, what == StartValue ? 50000 : 0).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    may_stand_still();
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": the output holds it");
    may_stand_still();
    if (!out->held_too_long.load()) check(engine.state() == PlaybackState::Playing, name + ": still playing at the Pause");
    check(engine.pause().ok(), name + ": Pause succeeds");
    if (out->held_too_long.load()) {
        ++g_not_run;
        std::printf("NOT RUN %s: the test's thread stood still for a minute\n", name.c_str());
        engine.stop();
        engine.unload();
        return;
    }
    const int before = out->total();
    if (what == MuteInPause || what == MuteAndBackInPause) {
        engine.set_channel_enabled(0, false);
        sleep_ms(40);
        if (what == MuteAndBackInPause) engine.set_channel_enabled(0, true);
    }
    sleep_ms(60);
    const bool gate = !preserving && (m.mode == ProcessingMode::PerNoteIntervalGate || m.mode == ProcessingMode::DelayedNoteOff);
    if (what == StartValue || what == ForcedValue || (what == SentValue && !room)) {   // a sent value may go out as soon as there is room
        check(out->total() == before, name + ": nothing goes out during the Pause (" + std::to_string(out->total() - before) + ")");
        check(told.load() == 0, name + ": not told as sent during the Pause");
    }
    may_stand_still();
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 5000), name + ": the song comes to its end");
    if (what == StartValue) check(out->count(kVolume) >= 1 && out->count(kProgram) >= 1 && out->count(kPan) >= 1, name + ": all start values arrive");
    if (what == ForcedValue) check(out->count(kForced) == 1, name + ": it arrives once (" + std::to_string(out->count(kForced)) + ")");
    if (what == SentValue) wait_for([&] { return told.load() >= 1; }, 5000);   // told just after the sending, outside the engine's lock
    if (what == SentValue) check(out->count(kSentPan) == 1 && told.load() == 1, name + ": it arrives once and is told once");
    if (what == Mute || (what == MuteInPause && !room)) check(out->count(kSoundOff) >= 1 && out->count(kNotesOff) >= 1 && out->count(kSustainOff) >= 1, name + ": the channel is silenced");
    if (what == MuteAndBackInPause && !room && !gate) check(out->count(kNotesOff) == 0 && out->count(kNoteOn) == 1, name + ": the note plays");
    // The gate has forgotten the note: its end is a silencing that comes after it.
    if (what == MuteAndBackInPause && gate) check(out->after(kNoteOn, kNotesOff) || out->after(kNoteOn, kNoteOff), name + ": the note ends");
    else if (what != Mute && what != MuteInPause) check(out->count(kNoteOff) == 1, name + ": the note's end arrives once");
    if (what != Mute && what != MuteInPause) check(out->count(kLast) == 1, name + ": the last message arrives once");
    engine.stop();
    engine.unload();
}

// The run waits, paused, after the last message; the output has taken it (slow, not full).
void waiting_at_the_end(const Mode& m, int then)   // 0 forced value, 1 new song, 2 closing, 3 Preserve off, 4 lost output, 5 Pause twice
{
    static const char* const kThen[] = { "forced value, then Play", "new song", "closing", "Preserve off, then Play", "output lost, then Play", "Play, Pause, Play" };
    const std::string name = std::string("Waiting at the end, ") + kThen[then] + ", " + m.text;
    auto out = std::make_shared<TestOutput>();
    out->hold_on = kLast;
    std::atomic<int> ended{ 0 }, failed{ 0 };
    {
        PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
        engine.set_playback_ended_handler([&] { ++ended; });
        engine.set_playback_failed_handler([&](const EngineError&) { ++failed; });
        configure(engine, m);
        const Loaded song = load(song_events(60));
        check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
        engine.set_preserve_playback_queue_on_pause_seek(true);
        check(wait_for([&] { return out->entered.load(); }, 5000), name + ": reaches the last message");
        check(engine.pause().ok(), name + ": Pause succeeds");
        sleep_ms(30);
        check(engine.state() == PlaybackState::Paused && ended.load() == 0, name + ": is paused, not ended");
        if (then == 0) engine.set_channel_override(0, ChannelAttribute::Volume, 55);
        if (then == 3) engine.set_preserve_playback_queue_on_pause_seek(false);
        if (then == 4) { out->fail = true; engine.set_channel_override(0, ChannelAttribute::Volume, 55); }
        if (then == 1) {
            const Loaded other = load(song_events(80));
            engine.unload();
            check(engine.start(other.playback, out, m.mode).ok(), name + ": the new song starts");
            check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 5000), name + ": and comes to its end");
            check(wait_for([&] { return ended.load() == 1; }, 2000) && out->count(kLast) == 1, name + ": told once, its messages once");
        }
        else if (then != 2) {
            engine.resume();
            if (then == 5) { engine.pause(); engine.resume(); }
            check(wait_for([&] { return !engine.has_live_worker() && engine.state() == (then == 4 ? PlaybackState::Stopped : PlaybackState::Completed); }, 5000),
                name + ": Play comes to the end");
            check(wait_for([&] { return ended.load() == (then == 4 ? 0 : 1) && failed.load() == (then == 4 ? 1 : 0); }, 2000), name + ": told once");
            if (then == 0) check(out->count(kForced) == 1, name + ": the forced value went out once (" + std::to_string(out->count(kForced)) + ")");
        }
        if (then != 2) engine.unload();
    }
    if (then == 2) check(ended.load() == 0 && failed.load() == 0, name + ": closes without an end or a fault told");
}

// ADJCH: "Adjust channels" holds Expression at 50. The value sent again after the song's reset all controllers comes back unsent
// at a Pause, and once more at a second one: it must still go out when playing goes on.
void adjusted_value_paused_twice(const Mode& m, bool preserving)
{
    const std::string name = std::string("Adjusted value paused twice, ") + (preserving ? "Preserve, " : "") + m.text;
    const uint32_t kReset = 0x0079B0u, kAdjusted = 0x320BB0u;
    auto out = std::make_shared<TestOutput>();
    TestOutput* raw = out.get();
    out->at_note = [raw, kAdjusted] { raw->refuses = true; raw->hold_on = kAdjusted; };   // from the note on: the start value is out by then
    std::vector<TrackEvent> events;
    events.push_back({ 0, { 0xB0, 11, 100 } });
    events.push_back({ 30, { 0x90, 60, 100 } });
    events.push_back({ 40, { 0xB0, 121, 0 } });
    events.push_back({ 80, { 0x80, 60, 0 } });
    events.push_back({ 100, { 0xB0, 1, 9 } });
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m);
    const Loaded song = load(events);
    engine::ChannelRule rule;
    rule.percent = 0;
    rule.shift = 50;
    check(engine.set_channel_rule(0, ChannelAttribute::Expression, rule).ok(), name + ": the rule is taken");
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(preserving);
    int before = 0;   // without Preserve a Pause resets the output, and what it got before is forgotten
    for (int pause = 0; pause < 2; ++pause) {
        if (!wait_for([&] { return out->entered.load(); }, 5000)) {
            ++g_not_run;
            std::printf("%s: the value is not held at Pause %d\n", name.c_str(), pause + 1);
            engine.unload();
            return;
        }
        out->entered = false;
        if (pause == 0) check(out->count(kReset) == 1, name + ": the song's reset is out");
        check(engine.pause().ok(), name + ": Pause succeeds");
        sleep_ms(30);
        check(!out->after(kReset, kAdjusted), name + ": the value came back unsent");
        before = out->count(kAdjusted);
        if (pause == 0) out->hold_on = kAdjusted;
        engine.resume();
    }
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 5000), name + ": comes to its end");
    check(out->count(kAdjusted) > before, name + ": the adjusted value goes out after the second Pause");
    engine.unload();
}

} // namespace

int main(int argc, char** argv)   // no argument: every mode; 0 to 7: that one
{
    const int only = argc > 1 ? std::atoi(argv[1]) : -1;
    if (argc > 1 && (argv[1][0] < '0' || argv[1][0] > '7' || argv[1][1] != 0)) { std::printf("ERROR: mode 0 to 7\n"); return 2; }
    for (const Mode& m : kModes) {
        if (only >= 0 && &m != &kModes[only]) continue;
        for (int ended = 0; ended < 2; ++ended) {
            force_during_reset(m, ended != 0, false, 0);
            force_during_reset(m, ended != 0, false, 1);
        }
        force_during_reset(m, true, true, 0);
        for (int preserving = 0; preserving < 2; ++preserving)
            for (int what = StartValue; what <= MuteAndBackInPause; ++what)
                for (int room = 0; room < (what == Mute || what == MuteInPause ? 1 : 2); ++room) pause_in_full_output(m, preserving != 0, static_cast<What>(what), room != 0);
        for (int then = 0; then < 6; ++then) waiting_at_the_end(m, then);
        for (int preserving = 0; preserving < 2; ++preserving) adjusted_value_paused_twice(m, preserving != 0);
    }
    if (g_not_run != 0) std::printf("NOT RUN: %d cases\n", g_not_run);
    std::printf("%s: %d checks, %d failures\n", g_failures != 0 ? "FAIL" : g_not_run != 0 ? "NOT RUN" : "PASS", g_checks, g_failures);
    return g_failures != 0 ? 1 : g_not_run != 0 ? 2 : 0;
}
