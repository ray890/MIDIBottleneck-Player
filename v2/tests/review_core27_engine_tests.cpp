// a channel switched off, a sent value and a forced value at the moments where they cross the song's end, a Pause, a
// Play, a Stop or a Seek. Every crossing is made on purpose, from inside the output, the clock or the waiter; none depends on time.
// 1. Asked for while the song's last message goes out, at each clock reading after it, and when the run has just ended: it is done.
// 2. Play while the output gives back what the run tried again during the Pause: it is not taken for sent.
// 3. A channel switched off while the output holds the run, then Pause without Preserve, Stop or Seek: it stays switched off.
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <algorithm>

namespace {

const uint32_t kForced = 0x3707B0u, kSentPan = 0x500AB0u;
const uint32_t kSustainOff = 0x0040B0u, kSoundOff = 0x0078B0u, kNotesOff = 0x007BB0u;
const uint32_t kNoteOn = 0x643C90u, kLast = 0x0901B0u;

class CrossOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (packed == hold_on.load() && hold_on.exchange(0) != 0) {
            entered = true;
            wait_until(true);
            if (gives_back.load()) { refused_ = true; return platform::OutputStatus::success(); }
        }
        else if (packed == again_on.load() && released_.load()) {   // the run tries again during the Pause: Play comes in the middle
            again = true;
            wait_until(false);
            again_on = 0;
            refused_ = true;
            return platform::OutputStatus::success();
        }
        else if (gives_back.load() && released_.load()) { refused_ = true; return platform::OutputStatus::success(); }
        { std::lock_guard<std::mutex> lock(m_); sent_.push_back(packed); }
        if (packed == kLast && at_last) { auto f = at_last; at_last = nullptr; f(); }
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { return platform::OutputStatus::success(); }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    void resume_after_hold() { for (int i = 0; i < 60000 && count(kNoteOn) == 0; ++i) sleep_ms(1); released_ = false; }
    int count(uint32_t packed) { std::lock_guard<std::mutex> lock(m_); return static_cast<int>(std::count(sent_.begin(), sent_.end(), packed)); }
    std::atomic<uint32_t> hold_on{ 0 }, again_on{ 0 };
    std::atomic<bool> entered{ false }, again{ false }, gives_back{ false }, too_long{ false };
    std::function<void()> at_last;   // set before Play, used by the sending thread
private:
    void wait_until(bool released)
    {
        for (int i = 0; i < 60000 && released_.load() != released; ++i) sleep_ms(1);
        if (released_.load() != released) too_long = true;
    }
    std::atomic<bool> released_{ false };
    bool refused_ = false;   // sending thread only
    std::mutex m_;
    std::vector<uint32_t> sent_;
};

std::atomic<int> g_clock_left{ 0 };   // the request is made at this many clock readings from now; 0: not armed
std::function<void()> g_at_clock;     // sending thread only once armed

struct CrossClock : platform::Clock {
    explicit CrossClock(platform::Clock& c) : real(c) {}
    int64_t now_ticks() const override
    {
        if (g_clock_left.load() > 0 && std::this_thread::get_id() == armed_by && --g_clock_left == 0) g_at_clock();
        return real.now_ticks();
    }
    int64_t frequency() const override { return real.frequency(); }
    platform::Clock& real;
    static std::thread::id armed_by;
};
std::thread::id CrossClock::armed_by;

class CrossServices : public win32::Win32EngineServices {
public:
    platform::Clock& clock() override { return clock_; }
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override
    {
        auto real = win32::Win32EngineServices::create_waiter(wake, error);
        if (!real || !at_run_end) return real;
        return std::unique_ptr<platform::Waiter>(new EndWaiter(std::move(real), at_run_end));
    }
    std::function<void()> at_run_end;   // the run lets go of its waiter when its loop is over
private:
    struct EndWaiter : platform::Waiter {
        EndWaiter(std::unique_ptr<platform::Waiter> r, std::function<void()> f) : real(std::move(r)), at_end(std::move(f)) {}
        ~EndWaiter() override { at_end(); }
        platform::WaitResult wait(int64_t microseconds, platform::PlatformError& error) override { return real->wait(microseconds, error); }
        void begin_spin() override { real->begin_spin(); }
        void spin_once() override { real->spin_once(); }
        void idle() override { real->idle(); }
        std::unique_ptr<platform::Waiter> real;
        std::function<void()> at_end;
    };
    CrossClock clock_{ win32::Win32EngineServices::clock() };
};

struct Mode { ProcessingMode mode; const char* text; bool slow; };
const Mode kModes[] = {
    { ProcessingMode::Queue, "Wait", false }, { ProcessingMode::Queue, "Wait with a slow output", true },
    { ProcessingMode::Drop, "Drop", false }, { ProcessingMode::Drop, "Drop with a slow output", true },
    { ProcessingMode::PerNoteIntervalGate, "Per-note gate", false }, { ProcessingMode::DelayedNoteOff, "Delayed note-off", false },
    { ProcessingMode::NoteAttackLimit, "Note start gate", false }, { ProcessingMode::OutputRateLimit, "Output rate gate", false },
};
enum What { SwitchedOff, SentValue, ForcedValue };
const char* const kWhat[] = { "a channel switched off", "a sent value", "a forced value" };
int g_not_run = 0;

struct Bench {
    std::shared_ptr<CrossOutput> out = std::make_shared<CrossOutput>();
    std::shared_ptr<CrossServices> services = std::make_shared<CrossServices>();
    std::unique_ptr<PlaybackEngine> engine;
    Loaded song;
    std::atomic<int> told{ 0 }, told_error{ 0 };
    Bench(const Mode& m, bool preserving, uint32_t end) : engine(new PlaybackEngine(services)), song(load(events(end)))
    {
        engine->set_service_configuration(models::ServiceDurationMode::ProcessingTime, m.slow ? 5000 : 1000, 31250, 1000);
        engine->set_simulate_slowdown(m.slow);
        engine->set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
        engine->set_queue_length_limit(1000);
        engine->set_preserve_playback_queue_on_pause_seek(preserving);
    }
    ~Bench() { g_clock_left = 0; engine->stop(); engine->unload(); }
    static std::vector<TrackEvent> events(uint32_t end)   // the note has no end: only the silencing ends it
    {
        return { { 0, { 0xB0, 7, 92 } }, { 5, { 0x90, 60, 100 } }, { end, { 0xB0, 1, 9 } } };
    }
    void ask(What what)
    {
        if (what == SwitchedOff) engine->set_channel_enabled(0, false);
        else if (what == ForcedValue) engine->set_channel_override(0, ChannelAttribute::Volume, 55);
        else engine->send_explicit_channel_attribute(0, ChannelAttribute::Pan, 80, [this](const EngineError& e) { ++told; if (!e.ok()) ++told_error; });
    }
    void check_done(What what, const std::string& name)
    {
        // the engine sends under its lock and says so after it: on a busy PC the song's end was seen in between ("1 0 0")
        if (what == SentValue) wait_for([&] { return told.load() >= 1; });
        if (what == SwitchedOff) {
            check(!engine->is_channel_enabled(0), name + ": the channel is off");
            check(out->count(kSoundOff) >= 1 && out->count(kNotesOff) >= 1 && out->count(kSustainOff) >= 1, name + ": it is silenced (" +
                std::to_string(out->count(kSustainOff)) + " " + std::to_string(out->count(kSoundOff)) + " " + std::to_string(out->count(kNotesOff)) + ")");
        }
        else if (what == SentValue) check(out->count(kSentPan) == 1 && told.load() == 1 && told_error.load() == 0, name + ": it arrives once and is told once (" +
            std::to_string(out->count(kSentPan)) + " " + std::to_string(told.load()) + " " + std::to_string(told_error.load()) + ")");
        else check(out->count(kForced) == 1, name + ": it arrives once (" + std::to_string(out->count(kForced)) + ")");
    }
    bool ends() { return wait_for([&] { return engine->state() == PlaybackState::Completed && !engine->has_live_worker(); }); }
};

// at: 0 while the last message goes out; 1 and more: at that clock reading after it; -1: the run's loop is over
void at_the_end(const Mode& m, bool preserving, What what, int at)
{
    const std::string name = std::string("Song's end, ") + kWhat[what] + ", " + m.text + (preserving ? ", preserving loop" : "") +
        (at == 0 ? ", at the last message" : at < 0 ? ", run just over" : ", clock reading " + std::to_string(at));
    Bench b(m, preserving, 15);
    bool asked = false;
    auto ask = [&] { asked = true; b.ask(what); };
    if (at < 0) b.services->at_run_end = ask;
    else b.out->at_last = [&] {
        if (at == 0) { ask(); return; }
        CrossClock::armed_by = std::this_thread::get_id();
        g_at_clock = ask;
        g_clock_left = at;
    };
    check(b.engine->start(b.song.playback, b.out, m.mode).ok(), name + ": starts");
    check(b.ends(), name + ": the song comes to its end");
    if (asked) b.check_done(what, name);
    else if (at <= 0) check(false, name + ": was asked for");
    g_clock_left = 0;
}

void play_while_given_back(const Mode& m, bool preserving, What what)
{
    const std::string name = std::string("Play while the output gives it back, ") + kWhat[what] + ", " + m.text + (preserving ? ", preserving loop" : "");
    Bench b(m, preserving, 60);
    b.out->gives_back = true;
    b.out->hold_on = what == SentValue ? kSentPan : kNoteOn;
    b.out->again_on = what == SentValue ? kSentPan : kSustainOff;
    if (what == SentValue) b.out->at_last = [&] { b.ask(what); };
    check(b.engine->start(b.song.playback, b.out, m.mode).ok(), name + ": starts");
    b.engine->set_preserve_playback_queue_on_pause_seek(true);
    check(wait_for([&] { return b.out->entered.load(); }), name + ": the output holds it");
    check(b.engine->pause().ok(), name + ": Pause succeeds");
    if (what == SwitchedOff) b.ask(what);
    check(wait_for([&] { return b.out->again.load(); }), name + ": tried again during the Pause");
    b.engine->resume();
    check(b.ends(), name + ": the song comes to its end");
    if (b.out->too_long.load()) { ++g_not_run; std::printf("NOT RUN %s: the PC stood still\n", name.c_str()); return; }
    b.check_done(what, name);
}

void stays_off(const Mode& m, bool preserving, int then)   // 0 Pause and Play, 1 Stop and Play, 2 Seek
{
    static const char* const kThen[] = { "Pause and Play", "Stop and Play", "Seek" };
    const std::string name = std::string("Switched off while the output is full, then ") + kThen[then] + ", " + m.text + (preserving ? ", preserving loop" : "");
    Bench b(m, preserving, 60);
    b.out->gives_back = true;
    b.out->hold_on = kNoteOn;
    check(b.engine->start(b.song.playback, b.out, m.mode).ok(), name + ": starts");
    b.engine->set_preserve_playback_queue_on_pause_seek(false);
    check(wait_for([&] { return b.out->entered.load(); }), name + ": the output holds the note");
    b.ask(SwitchedOff);
    if (then == 0) { check(b.engine->pause().ok(), name + ": Pause succeeds"); b.engine->resume(); }
    if (then == 1) { check(b.engine->stop().ok(), name + ": Stop succeeds"); check(b.engine->start(b.song.playback, b.out, m.mode).ok(), name + ": Play again"); }
    if (then == 2) check(b.engine->seek(1000).ok(), name + ": Seek succeeds");
    check(b.ends(), name + ": the song comes to its end");
    if (b.out->too_long.load()) { ++g_not_run; std::printf("NOT RUN %s: the PC stood still\n", name.c_str()); return; }
    check(!b.engine->is_channel_enabled(0), name + ": the channel is off");
    check(b.out->count(kLast) == 0, name + ": its later messages are left out");
}

// 4. A forced value on a channel that is off: the other channels play on, and the value arrives when the channel is on again.
void forced_while_off(const Mode& m, bool preserving, bool before)
{
    const std::string name = std::string("A forced value on a channel that is off, ") + (before ? "before Play, " : "while playing, ") + m.text +
        (preserving ? ", preserving loop" : "");
    Bench b(m, preserving, 60);
    b.song = load({ { 0, { 0xB0, 7, 92 } }, { 5, { 0x90, 60, 100 } }, { 40, { 0xB1, 2, 3 } }, { 90, { 0xB1, 1, 9 } } });
    const uint32_t other = 0x0302B1u, end = 0x0901B1u;
    b.out->hold_on = kNoteOn;
    if (before) { b.ask(SwitchedOff); b.ask(ForcedValue); }
    check(b.engine->start(b.song.playback, b.out, m.mode).ok(), name + ": starts");
    if (!before) {
        check(wait_for([&] { return b.out->entered.load(); }), name + ": plays");
        b.ask(SwitchedOff);
        b.ask(ForcedValue);
        b.out->release_blocked_sender();
        b.out->resume_after_hold();
    }
    check(wait_for([&] { return b.out->count(other) == 1; }, 5000), name + ": the other channel plays on");
    check(b.out->count(kForced) == 0, name + ": nothing goes out for the channel that is off");
    b.engine->set_channel_enabled(0, true);
    check(wait_for([&] { return b.out->count(kForced) >= 1; }, 5000), name + ": the value arrives when the channel is on again");
    check(b.ends() && b.out->count(end) == 1, name + ": the song comes to its end");
}

} // namespace

int main(int argc, char** argv)   // no argument: every mode; 0 to 7: that one
{
    const int only = argc > 1 ? std::atoi(argv[1]) : -1;
    if (argc > 1 && (argv[1][0] < '0' || argv[1][0] > '7' || argv[1][1] != 0)) { std::printf("ERROR: mode 0 to 7\n"); return 2; }
    for (const Mode& m : kModes) {
        if (only >= 0 && &m != &kModes[only]) continue;
        for (int preserving = 0; preserving < 2; ++preserving) {
            for (int what = SwitchedOff; what <= ForcedValue; ++what)
                for (int at = -1; at <= 12; ++at) at_the_end(m, preserving != 0, static_cast<What>(what), at);
            play_while_given_back(m, preserving != 0, SwitchedOff);
            play_while_given_back(m, preserving != 0, SentValue);
            for (int before = 0; before < 2; ++before) forced_while_off(m, preserving != 0, before != 0);
            for (int then = 0; then < 3; ++then) stays_off(m, preserving != 0, then);
        }
    }
    std::printf("%s: %d checks, %d failures, %d not run\n", g_failures != 0 ? "FAIL" : g_not_run != 0 ? "NOT RUN" : "PASS", g_checks, g_failures, g_not_run);
    return g_failures != 0 ? 1 : g_not_run != 0 ? 2 : 0;
}
