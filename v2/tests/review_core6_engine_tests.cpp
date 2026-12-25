// "Preserve playback queue on Pause and Seek" switched on or off while a song plays, then Pause or Seek, also while a
// full synth holds a message. The judge is the same song in the same mode played without a Pause: the same messages in the same order.
// It fails until REVCORE6-1 (patches-1222) is in the engine.
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <algorithm>
#include <chrono>
#include <map>

namespace {

// Holds the first `holdOn` until a Pause, Stop or Seek releases it. A full synth then gives the message back unsent (`refuses`);
// a merely slow one has taken it. While released, a full synth goes on refusing.
class HoldingOutput : public platform::NullMidiOutput {
public:
    HoldingOutput(uint32_t holdOn, bool refuses) : hold_on_(holdOn), refuses_(refuses) {}
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (hold_on_ != 0 && packed == hold_on_ && !once_.exchange(true)) {
            entered = true;
            for (int i = 0; i < 10000 && !released_.load(); ++i) sleep_ms(1);
        }
        if (refuses_ && released_.load()) { refused_ = true; return platform::OutputStatus::success(); }
        std::lock_guard<std::mutex> lock(m_);
        sent_.push_back(packed);
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { return platform::OutputStatus::success(); }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    std::vector<uint32_t> song_messages()   // notes and the volume values of the song; not what a boundary adds
    {
        std::lock_guard<std::mutex> lock(m_);
        std::vector<uint32_t> r;
        for (uint32_t w : sent_) if ((w & 0xF0u) == 0x90u || (w & 0xF0u) == 0x80u || (w & 0xFFF0u) == 0x07B0u) r.push_back(w);
        return r;
    }
    int count(uint32_t packed) { int n = 0; for (uint32_t w : song_messages()) if (w == packed) ++n; return n; }
    std::atomic<bool> entered{ false };
private:
    uint32_t hold_on_;
    bool refuses_;
    std::atomic<bool> once_{ false }, released_{ false };
    bool refused_ = false;   // sending thread only
    std::mutex m_;
    std::vector<uint32_t> sent_;
};

struct ModeCase { ProcessingMode mode; const char* text; bool slow; };   // slow: a simulated slow output, 5 ms a message

const uint32_t kSecondOn = 0x643E90u, kSecondOff = 0x003E80u, kLast = 0x5C07B0u;

// Two chords of four notes and their ends, then a volume value: about 2 seconds.
std::vector<TrackEvent> song_events()
{
    std::vector<TrackEvent> events;
    for (uint32_t at : { 40u, 240u }) {
        for (uint8_t key : { uint8_t(60), uint8_t(62), uint8_t(64), uint8_t(65) }) events.push_back({ at, { 0x90, key, 100 } });
        for (uint8_t key : { uint8_t(60), uint8_t(62), uint8_t(64), uint8_t(65) }) events.push_back({ at + 30, { 0x80, key, 0 } });
    }
    events.push_back({ 330, { 0xB0, 7, 92 } });
    return events;
}

void configure(PlaybackEngine& engine, const ModeCase& m)
{
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, m.slow ? 5000 : 1000, 31250, 1000);
    engine.set_simulate_slowdown(m.slow);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    engine.set_queue_length_limit(1000);
}

std::string words(const std::vector<uint32_t>& v)
{
    std::string s;
    char b[16];
    for (uint32_t w : v) { std::snprintf(b, sizeof b, "%06X ", w); s += b; }
    return s;
}

std::vector<uint32_t> play_the_judge(const ModeCase& m, bool preserve)
{
    auto out = std::make_shared<HoldingOutput>(0, false);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(preserve);
    configure(engine, m);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, m.mode).ok(), std::string("the judge starts, ") + m.text);
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), std::string("the judge ends, ") + m.text);
    engine.stop();
    engine.unload();
    return out->song_messages();
}

const std::vector<uint32_t>& played_through(const ModeCase& m, bool preserve)   // played once for each mode
{
    static std::map<std::pair<std::string, bool>, std::vector<uint32_t>> known;
    const std::pair<std::string, bool> key(m.text, preserve);
    if (known.count(key) == 0) known[key] = play_the_judge(m, preserve);
    return known[key];
}

// Preserve switched on during the song; a Pause while the output holds `holdOn` (0: a Pause between two chords).
void switched_on_then_pause(const ModeCase& m, uint32_t holdOn, bool refuses, const char* what, bool mute = false)
{
    const std::string name = std::string("Preserve switched on, then Pause ") + what + ", " + m.text;
    const std::vector<uint32_t> expected = played_through(m, false);
    auto out = std::make_shared<HoldingOutput>(holdOn, refuses);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    check(wait_for([&] { return holdOn != 0 ? out->entered.load() : out->count(0x004180u) == 1; }, 5000), name + ": reaches the place");
    const size_t before = out->song_messages().size();
    check(engine.pause().ok(), name + ": Pause succeeds");
    check(engine.state() == PlaybackState::Paused, name + ": is paused");
    sleep_ms(150);
    const size_t during = out->song_messages().size() - before;
    check(during <= (holdOn != 0 && !refuses ? 1u : 0u), name + ": " + std::to_string(during) + " messages went out during the Pause");
    if (mute) {
        check(engine.set_channel_enabled(0, false).ok(), name + ": the channel is muted during the Pause");
        sleep_ms(100);   // a person presses Play later than the mute
    }
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    const std::vector<uint32_t> got = out->song_messages();
    if (mute) check(got.size() - before - during == 0, name + ": the muted channel stays silent after Play (" + words(got) + ")");
    else check(got == expected, name + ": the same messages\n   expected " + words(expected) + "\n   got      " + words(got));
    engine.stop();
    engine.unload();
}

// The other direction: Preserve on at the start, switched off during the song.
// The gates hold a note's end back, up to the next chord; an ordinary Pause silences the note itself, so only starts are compared there.
void switched_off_then_pause(const ModeCase& m, uint32_t holdOn, const char* what)
{
    const bool gate = m.mode != ProcessingMode::Queue && m.mode != ProcessingMode::Drop;
    auto compared = [gate](std::vector<uint32_t> v) {
        if (gate) v.erase(std::remove_if(v.begin(), v.end(), [](uint32_t w) { return (w & 0xF0u) == 0x80u; }), v.end());
        return v;
    };
    const std::string name = std::string("Preserve switched off, then Pause ") + what + ", " + m.text;
    const std::vector<uint32_t> expected = compared(played_through(m, true));
    auto out = std::make_shared<HoldingOutput>(holdOn, true);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine, m);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return holdOn != 0 ? out->entered.load() : out->count(0x644190u) == 1; }, 5000), name + ": reaches the place");
    if (holdOn == 0) sleep_ms(350);   // the chord ends after 156 ms, the next begins after 1,040
    engine.set_preserve_playback_queue_on_pause_seek(false);
    check(engine.pause().ok() && engine.state() == PlaybackState::Paused, name + ": is paused");
    sleep_ms(100);
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    const std::vector<uint32_t> got = compared(out->song_messages());
    check(got == expected, name + ": the same messages\n   expected " + words(expected) + "\n   got      " + words(got));
    engine.stop();
    engine.unload();
}

void switched_off_then_seek(const ModeCase& m)
{
    const std::string name = std::string("Preserve switched off, then Seek, ") + m.text;
    auto out = std::make_shared<HoldingOutput>(0, false);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine, m);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return out->count(0x644190u) == 1; }, 5000), name + ": the first chord");
    sleep_ms(350);
    engine.set_preserve_playback_queue_on_pause_seek(false);
    check(engine.seek(0).ok(), name + ": the Seek succeeds");
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    check(out->count(kSecondOn) == 3 && out->count(kLast) == 1, name + ": the first chord again, then the rest (" + words(out->song_messages()) + ")");
    engine.stop();
    engine.unload();
}

// A Seek waits behind the message a full synth holds; Preserve is switched off, then Pause and Play: the song goes on at the Seek's place.
void seek_waiting_then_switched_off(const ModeCase& m)
{
    const std::string name = std::string("A waiting Seek, Preserve switched off, then Pause, ") + m.text;
    auto out = std::make_shared<HoldingOutput>(kSecondOn, true);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine, m);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": the synth is full");
    int64_t target = song.playback->duration_us - 1;   // just before the end, after both chords
    check(engine.seek(target).ok(), name + ": the Seek is accepted");
    engine.set_preserve_playback_queue_on_pause_seek(false);
    check(engine.pause().ok() && engine.state() == PlaybackState::Paused, name + ": is paused");
    const int before = out->count(kSecondOn);
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    check(out->count(kSecondOn) == before, name + ": nothing before the Seek's place is played (" + words(out->song_messages()) + ")");
    engine.stop();
    engine.unload();
}


// the earlier change's patch runs the channel controls that waited for Stop's reset when that reset is over. A second Stop that has read
// its state just before then used to start its own reset in the middle of those controls. The wake event's set() is where that Stop
// stands between the two; the hook keeps it there until the second control message is being sent.
class HookedWakeServices : public win32::Win32EngineServices {
    struct Wrap : platform::WakeEvent {
        std::unique_ptr<platform::WakeEvent> inner;
        HookedWakeServices* owner = nullptr;
        void set() override { if (owner->hook && std::this_thread::get_id() == owner->hooked.load()) owner->hook(); inner->set(); }
        void reset() override { inner->reset(); }
        bool poll() override { return inner->poll(); }
        bool wait(int32_t ms) override { return inner->wait(ms); }
    };
public:
    std::unique_ptr<platform::WakeEvent> create_wake_event(platform::WakeEventRole role, bool set, bool autoReset) override
    {
        std::unique_ptr<platform::WakeEvent> inner = win32::Win32EngineServices::create_wake_event(role, set, autoReset);
        if (role != platform::WakeEventRole::Wake) return inner;
        std::unique_ptr<Wrap> w(new Wrap);
        w->inner = std::move(inner);
        w->owner = this;
        return std::unique_ptr<platform::WakeEvent>(w.release());
    }
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override
    {   // the Windows timer needs the real event
        Wrap* w = dynamic_cast<Wrap*>(&wake);
        return win32::Win32EngineServices::create_waiter(w != nullptr ? *w->inner : wake, error);
    }
    std::function<void()> hook;
    std::atomic<std::thread::id> hooked{};
};

class OverlapOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t) override
    {
        in_send = true;
        if (resetting) ++overlaps;
        ++sends;
        if (slow) sleep_ms(60);   // the reset has time to begin
        if (resetting) ++overlaps;
        in_send = false;
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t p, platform::OutputStatus& s) override { s = send_short(p); return s.ok(); }
    platform::OutputStatus reset() override
    {
        resetting = true;
        if (in_send) ++overlaps;
        ++resets;
        for (int i = 0; i < 10000 && hold.load(); ++i) sleep_ms(1);
        sleep_ms(30);
        resetting = false;
        return platform::OutputStatus::success();
    }
    std::atomic<bool> resetting{ false }, in_send{ false }, hold{ false }, slow{ false };
    std::atomic<int> sends{ 0 }, resets{ 0 }, overlaps{ 0 };
};

void second_stop_while_the_waiting_controls_run()
{
    const std::string name = "A second Stop while the controls that waited for the first reset are sent";
    auto services = std::make_shared<HookedWakeServices>();
    auto out = std::make_shared<OverlapOutput>();
    PlaybackEngine engine{ services };
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 10, { 0x80, 60, 0 } } });
    check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": starts");
    check(wait_for([&] { return engine.state() == PlaybackState::Completed && !engine.has_live_worker(); }, 8000), name + ": the song ends");
    out->hold = true;
    check(engine.stop().ok(), name + ": the first Stop");
    check(wait_for([&] { return out->resetting.load(); }, 5000), name + ": its reset goes on");
    out->slow = true;
    const int before = out->sends.load();
    check(engine.set_channel_enabled(3, false).ok(), name + ": a mute is accepted");
    std::atomic<bool> standing{ false };
    services->hook = [&] { standing = true; wait_for([&] { return out->sends.load() >= before + 2; }, 5000); };
    std::thread second([&] { services->hooked = std::this_thread::get_id(); check(engine.stop().ok(), name + ": the second Stop"); });
    check(wait_for([&] { return standing.load(); }, 5000), name + ": the second Stop is on its way");
    out->hold = false;
    second.join();
    services->hooked = std::thread::id();
    check(wait_for([&] { return out->sends.load() >= before + 3 && !out->resetting.load(); }, 5000), name + ": the mute is sent");
    sleep_ms(300);
    check(out->overlaps.load() == 0, name + ": no message goes out in the middle of a reset (" + std::to_string(out->overlaps.load()) + " did, " +
        std::to_string(out->resets.load()) + " resets, " + std::to_string(out->sends.load() - before) + " messages)");
    std::printf("second Stop: %d resets, %d messages sent, %d in a reset\n", out->resets.load(), out->sends.load() - before, out->overlaps.load());
    engine.unload();
}
// "Adjust channels" plays the notes an octave higher; a full synth gives the end of one back at the Pause, and Transpose is set back to 0
// before Play. The end belongs to the key its start was sent to (72 + 2), not to the song's own key, or that note sounds on.
// The second chord plays after Transpose is back at 0, so the song's own key ends once, for that chord.
void transposed_end_given_back(const ModeCase& m)
{
    const std::string name = std::string("A transposed note's end given back at a Pause, ") + m.text;
    const uint32_t movedOff = kSecondOff + (12u << 8);
    auto out = std::make_shared<HoldingOutput>(movedOff, true);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m);
    engine::ChannelNoteRule octave;
    octave.key_shift = 12;
    check(engine.set_channel_note_rule(0, octave).ok(), name + ": the rule is set");
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": reaches the place");
    check(engine.pause().ok(), name + ": Pause succeeds");
    sleep_ms(100);
    check(engine.set_channel_note_rule(0, engine::ChannelNoteRule()).ok(), name + ": Transpose back to 0 during the Pause");
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    check(out->count(movedOff) == 1 && out->count(kSecondOff) == 1, name + ": the end goes to the key that sounds (" + words(out->song_messages()) + ")");
    engine.stop();
    engine.unload();
}

// Counts what silences every note, so the case below can tell a note that sounds on from one a Pause ended.
class SilenceCounter : public HoldingOutput {
public:
    using HoldingOutput::HoldingOutput;
    platform::OutputStatus panic() override { ++silences; return HoldingOutput::panic(); }
    platform::OutputStatus reset() override { ++silences; return HoldingOutput::reset(); }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if ((packed & 0xFFF0u) == 0x7BB0u || (packed & 0xFFF0u) == 0x78B0u) ++silences;
        return HoldingOutput::send_short(packed);
    }
    std::atomic<int> silences{ 0 };
};

// a note is played 2 keys higher, then a full synth gives back the message AFTER it (a controller, or a note of a channel without
// a rule) at a Pause, and Transpose is changed to +5 before Play. The note was sent, so its end still belongs to the key it was started on.
void note_before_a_refused_message(const ModeCase& m, bool preserve, uint32_t refused, const char* what)
{
    const std::string name = std::string("A transposed note before ") + what + " that is given back, " + m.text + (preserve ? ", Preserve on" : "");
    const uint32_t movedOn = 0x644090u, movedOff = 0x004080u, wrongOff = 0x004380u;   // key 62, +2 and +5
    const uint8_t st = static_cast<uint8_t>(refused), d1 = static_cast<uint8_t>(refused >> 8), d2 = static_cast<uint8_t>(refused >> 16);
    const Loaded song = load(std::vector<TrackEvent>{ { 40, { 0x90, 62, 100 } }, { 60, { st, d1, d2 } }, { 160, { 0x80, 62, 0 } },
        { 180, { 0x81, 50, 0 } }, { 240, { 0xB0, 7, 90 } } });
    auto out = std::make_shared<SilenceCounter>(refused, true);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    configure(engine, m);
    engine::ChannelNoteRule rule;
    rule.key_shift = 2;
    check(engine.set_channel_note_rule(0, rule).ok(), name + ": the rule is set");
    engine.set_preserve_playback_queue_on_pause_seek(preserve);
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": reaches the place");
    const int before = out->silences.load();
    check(engine.pause().ok(), name + ": Pause succeeds");
    sleep_ms(100);
    rule.key_shift = 5;
    check(engine.set_channel_note_rule(0, rule).ok(), name + ": Transpose to 5 during the Pause");
    const int atPause = out->silences.load() - before;
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    const int silences = out->silences.load() - before;
    check(out->count(movedOn) == 1, name + ": the start went out once");
    check(out->count(movedOff) == 1 && out->count(wrongOff) == 0, name + ": the end goes to the key that sounds; everything silenced " +
        std::to_string(atPause) + " times at the Pause, " + std::to_string(silences) + " by the end of the song (" + words(out->song_messages()) + ")");
    engine.stop();
    engine.unload();
}

} // namespace

#ifndef REVIEW_CORE6_MAIN   // review_core11_engine_tests.cpp uses the parts above
#define REVIEW_CORE6_MAIN main
#endif
int REVIEW_CORE6_MAIN(int argc, char** argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    if (!only.empty() && only != "on" && only != "off" && only != "reset") { std::printf("ERROR: unknown part '%s'\n", only.c_str()); return 2; }
    const std::vector<ModeCase> modes = {
        { ProcessingMode::Queue, "Wait", false }, { ProcessingMode::Queue, "Wait with a slow output", true },
        { ProcessingMode::Drop, "Drop", false }, { ProcessingMode::Drop, "Drop with a slow output", true },
        { ProcessingMode::PerNoteIntervalGate, "note interval", false }, { ProcessingMode::DelayedNoteOff, "delayed note end", false },
        { ProcessingMode::NoteAttackLimit, "note start rate", false }, { ProcessingMode::OutputRateLimit, "output rate", false } };
    if (only.empty() || only == "reset") second_stop_while_the_waiting_controls_run();
    if (only != "reset") for (const ModeCase& m : modes) {
        if (only != "off") {
            switched_on_then_pause(m, 0, true, "between two chords");
            switched_on_then_pause(m, kSecondOn, true, "while a full synth holds a note's start");
            switched_on_then_pause(m, kSecondOff, true, "while a full synth holds a note's end");
            switched_on_then_pause(m, kSecondOn, false, "inside a slow send");
            switched_on_then_pause(m, kSecondOn, true, "in a full synth, with a mute,", true);
            transposed_end_given_back(m);
            for (bool preserve : { false, true }) {
                if (!preserve && m.mode != ProcessingMode::Queue) continue;   // the others lose the message at such a Pause
                note_before_a_refused_message(m, preserve, kLast, "a controller");
                note_before_a_refused_message(m, preserve, 0x643291u, "another channel's note");
            }
        }
        if (only != "on") {
            switched_off_then_pause(m, 0, "between two chords");
            if (m.mode == ProcessingMode::Queue) switched_off_then_pause(m, kSecondOn, "while a full synth holds a note's start");
            switched_off_then_seek(m);
            seek_waiting_then_switched_off(m);
        }
    }
    std::printf("review core 6 engine: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
