// Pause, mute, Stop and restart at four rare moments (real threads, real clock). Long simulated times keep a busy PC
// out of the result: a check whose moment has passed is reported as ERROR, never as a pass.
#define REVIEW_CORE6_MAIN review_core6_tests_main
#include "review_core6_engine_tests.cpp"
#include "midibn/engine/shared_live_view.h"

namespace {

bool g_late = false;
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void too_late(const std::string& name) { g_late = true; std::printf("ERROR %s: this PC was too slow for the moment of the test\n", name.c_str()); }

// 1. Output-paced, a message inside its 4 s of simulated time, Preserve switched on during the song: a Pause does not use that time up,
// and the song goes on waiting for the output after Play.
void pause_inside_a_simulated_send(ProcessingMode mode, bool preserveFromTheStart, const char* text)
{
    const std::string name = std::string("A Pause inside a message's simulated time, ") + text + (preserveFromTheStart ? ", Preserve on" : ", Preserve switched on");
    auto out = std::make_shared<HoldingOutput>(0, false);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    if (preserveFromTheStart) engine.set_preserve_playback_queue_on_pause_seek(true);
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 4000000, 31250, 1000);
    engine.set_simulate_slowdown(true);
    engine.set_output_paced_timeline(true);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    const int64_t started = now_ms();
    sleep_ms(1000);   // the first message is due after 208 ms
    check(engine.pause().ok(), name + ": Pause");
    const int64_t used = now_ms() - started;
    if (used > 2500 || !out->song_messages().empty()) { too_late(name); return; }
    const int64_t place = engine.snapshot().intended_timeline_microseconds;
    sleep_ms(4500);   // longer than the simulated time
    engine.resume();
    const int64_t resumed = now_ms();
    sleep_ms(500);
    const size_t sent = out->song_messages().size();
    const int64_t moved = engine.snapshot().intended_timeline_microseconds - place;
    if (now_ms() - resumed > 1200) { too_late(name); return; }
    check(sent == 0, name + ": the message still takes the rest of its time after Play");
    check(moved < 100000, name + ": the song waits for it (it moved on by " + std::to_string(moved / 1000) + " ms)");
    check(wait_for([&] { return !out->song_messages().empty(); }, 15000), name + ": it is sent");
    engine.stop();
    engine.unload();
}

// 2. Preserve on from the start, a full synth holds the chord's second note, Pause, a mute or a forced volume, Play.
void change_during_a_preserved_pause(const ModeCase& m, bool mute)
{
    const std::string name = std::string("Preserve on, ") + (mute ? "a mute" : "a forced volume") + " during a Pause, " + m.text;
    std::vector<TrackEvent> events;
    for (uint8_t key : { uint8_t(60), uint8_t(62), uint8_t(64), uint8_t(65) }) events.push_back({ 40, { 0x90, key, 100 } });
    events.push_back({ 40, { 0xB0, 7, 92 } });
    for (uint8_t key : { uint8_t(60), uint8_t(62), uint8_t(64), uint8_t(65) }) events.push_back({ 140, { 0x80, key, 0 } });
    auto out = std::make_shared<HoldingOutput>(kSecondOn, true);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine, m);
    const Loaded song = load(events);
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": the synth is full");
    const size_t before = out->song_messages().size();
    check(engine.pause().ok() && engine.state() == PlaybackState::Paused, name + ": is paused");
    if (mute) check(engine.set_channel_enabled(0, false).ok(), name + ": muted");
    else check(engine.set_channel_override(0, ChannelAttribute::Volume, 50).ok(), name + ": forced");
    sleep_ms(100);
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    std::vector<uint32_t> got = out->song_messages();
    got.erase(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(before));
    if (mute) check(got.empty(), name + ": the muted channel stays silent after Play (" + words(got) + ")");
    else {
        check(std::count(got.begin(), got.end(), kLast) == 0, name + ": the song's own volume does not undo it (" + words(got) + ")");
        check(out->count(kSecondOn) == 1, name + ": the notes are played (" + words(got) + ")");
    }
    engine.stop();
    engine.unload();
}

// 3. A mute made during Stop's slow reset, Play, then Stop or Pause before that reset is over: the mute is kept, and sent after the reset.
void mute_waits_through_a_second_stop(int then)
{
    const char* names[] = { "Stop again", "Pause", "Stop, Play, Stop" };
    const std::string name = std::string("A mute during Stop's reset, Play, ") + names[then];
    auto out = std::make_shared<OverlapOutput>();
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": starts");
    check(wait_for([&] { return out->sends.load() > 0; }, 5000), name + ": sends");
    out->hold = true;
    check(engine.stop().ok(), name + ": the first Stop");
    check(wait_for([&] { return out->resetting.load(); }, 5000), name + ": its reset goes on");
    check(engine.set_channel_enabled(0, false).ok(), name + ": the mute is accepted");
    check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": Play");
    const int before = out->sends.load();
    if (then == 1) check(engine.pause().ok(), name + ": Pause");
    else check(engine.stop().ok(), name + ": the second Stop");
    if (then == 2) {
        check(engine.start(song.playback, out, ProcessingMode::Queue).ok(), name + ": Play again");
        check(engine.stop().ok(), name + ": the third Stop");
    }
    check(out->resetting.load() && out->sends.load() == before, name + ": nothing is sent during the reset");
    out->hold = false;
    check(wait_for([&] { return !engine.is_channel_enabled(0); }, 2000), name + ": the channel is muted");
    check(wait_for([&] { return out->sends.load() > before; }, 2000), name + ": its safety releases are sent");
    sleep_ms(50);
    check(out->overlaps.load() == 0, name + ": no message in the middle of a reset");
    engine.stop();
    engine.unload();
}

// 4. The song waits for the output with an allowance of 1 s: a synth full for 0.8 s and a Pause of 1.5 s there are within it.
void pause_within_the_allowance(const ModeCase& m)
{
    const std::string name = std::string("A Pause in a full synth within the allowance, ") + m.text;
    auto out = std::make_shared<HoldingOutput>(kSecondOn, true);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(engine, m);
    engine.set_output_paced_timeline(true);
    engine.set_output_paced_allowance_microseconds(1000000);
    std::vector<TrackEvent> events = song_events();
    events.push_back({ 700, { 0xB0, 7, 93 } });   // 3,646 ms; the held note is due at 208 ms
    const Loaded song = load(events);
    check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
    check(wait_for([&] { return out->entered.load(); }, 5000), name + ": the synth is full");
    const int64_t held = now_ms();
    sleep_ms(800);
    check(engine.pause().ok(), name + ": Pause");
    const int64_t heldFor = now_ms() - held;
    if (heldFor > 950) { too_late(name); return; }
    sleep_ms(1500);
    engine.resume();
    const int64_t resumed = now_ms();
    check(wait_for([&] { return out->count(0x5D07B0u) == 1; }, 15000), name + ": the last message");
    const int64_t took = now_ms() - resumed, expected = 3438 - heldFor;
    check(took < expected + 400, name + ": the song did not slip (last message " + std::to_string(took) + " ms after Play, expected " + std::to_string(expected) + ")");
    engine.stop();
    engine.unload();
}

// Preserve on, a Seek the engine has taken from its list and that waits behind older messages; playback restarted then: the chord at
// the Seek's place is played.
void restart_with_a_taken_seek(ProcessingMode mode, bool preserveOffThenPause, const char* text)
{
    const std::string name = std::string("A Seek taken but not yet played, then ") + (preserveOffThenPause ? "Pause without Preserve and Play, " : "a restart, ") + text;
    auto out = std::make_shared<HoldingOutput>(0, false);
    PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 3000000, 31250, 1000);
    engine.set_simulate_slowdown(true);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    engine.set_queue_length_limit(1000);
    const Loaded song = load(song_events());
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    sleep_ms(500);   // the first chord is due after 208 ms; its first note takes 3 s
    const int64_t target = 1250000;   // tick 240: the second chord
    check(engine.seek(target).ok(), name + ": the Seek is accepted");
    check(wait_for([&] { return engine.snapshot().intended_timeline_microseconds > target + 300000; }, 3000), name + ": the Seek is taken");
    if (!out->song_messages().empty()) { too_late(name); return; }
    if (preserveOffThenPause) {
        engine.set_preserve_playback_queue_on_pause_seek(false);
        check(engine.pause().ok(), name + ": Pause");
        engine.set_simulate_slowdown(false);
        engine.resume();
    }
    else {
        const int64_t place = engine.snapshot().intended_timeline_microseconds;
        check(engine.stop_for_restart().ok(), name + ": the stop");
        engine.set_simulate_slowdown(false);
        check(engine.start(song.playback, out, mode, place, false, true).ok(), name + ": the restart");
    }
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
    const std::vector<uint32_t> got = out->song_messages();
    check(got.size() == 9 && got[0] == 0x643C90u && got[8] == kLast, name + ": the second chord is played whole, once (" + words(got) + ")");
    engine.stop();
    engine.unload();
}

// 6. "Live notes skip the song's queue" unticked: keys played on MIDI In wait in the song's queue. An output that holds the song's first
// note until every key message is there, and then the first key's Note On until the Pause.
class TwoHoldsOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (packed == kSongOn && !first_.exchange(true)) { at_song = true; wait([&] { return go_on.load(); }); }
        if (packed == kKeyOn && !second_.exchange(true)) { at_key = true; wait([&] { return paused_.load(); }); }
        std::lock_guard<std::mutex> lock(m_);
        sent_.push_back(packed);
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { return platform::OutputStatus::success(); }
    void release_blocked_sender() override { paused_ = true; }
    std::vector<uint32_t> sent() { std::lock_guard<std::mutex> lock(m_); return sent_; }
    std::atomic<bool> at_song{ false }, at_key{ false }, go_on{ false };
    static const uint32_t kSongOn = 0x643C91u, kKeyOn = 0x645A9Fu, kKeyOff = 0x005A8Fu, kOtherOn = 0x645C9Fu, kOtherOff = 0x005C8Fu, kKeyVolume = 0x6307BFu;
private:
    template <class F> static void wait(F done) { for (int i = 0; i < 10000 && !done(); ++i) sleep_ms(1); }
    std::atomic<bool> first_{ false }, second_{ false }, paused_{ false };
    std::mutex m_;
    std::vector<uint32_t> sent_;
};

enum class KeyCase { Mute, MuteAndUnmute, ForcedVolume, MuteThenRelease };
void keys_waiting_in_a_preserved_pause(const ModeCase& m, KeyCase what)
{
    using Out = TwoHoldsOutput;
    using Feed = engine::SharedLiveFeed;
    const char* names[] = { "a mute", "a mute and its end", "a forced volume", "a mute, then the key is released" };
    const std::string name = std::string("Played keys waiting in the song's queue, ") + names[static_cast<int>(what)] + " during a Pause, " + m.text;
    auto feed = std::make_shared<Feed>();
    std::atomic<int> handedBack{ 0 };
    feed->set_closer([&](Feed::Owner owner) { std::vector<Feed::Item> left; feed->close_for(owner, left); handedBack += static_cast<int>(left.size()); });
    auto push = [&](uint32_t packed, bool release) {
        Feed::Item i;
        i.status = static_cast<uint8_t>(packed); i.data1 = static_cast<uint8_t>(packed >> 8); i.data2 = static_cast<uint8_t>(packed >> 16);
        return feed->push(i, release) == Feed::Push::Accepted;
    };
    std::vector<uint32_t> sent;
    const std::vector<TrackEvent> events = { { 40, { 0x91, 60, 100 } }, { 60, { 0x81, 60, 0 } }, { 300, { 0xB1, 7, 92 } } };
    {
        auto out = std::make_shared<Out>();
        PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
        engine.set_preserve_playback_queue_on_pause_seek(true);
        configure(engine, m);
        engine.attach_shared_live(feed);
        const Loaded song = load(events);
        check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
        check(wait_for([&] { return out->at_song.load(); }, 5000), name + ": the song's note is being sent");
        const bool releaseLater = what == KeyCase::MuteThenRelease;
        bool taken = push(Out::kKeyOn, false);
        if (!releaseLater) taken = push(Out::kKeyOff, true) && taken;
        taken = push(Out::kKeyVolume, false) && push(Out::kOtherOn, false) && push(Out::kOtherOff, true) && taken;
        check(taken, name + ": the song's queue takes the keys");
        out->go_on = true;
        check(wait_for([&] { return out->at_key.load(); }, 5000), name + ": the first key's note is being sent");
        check(engine.pause().ok() && engine.state() == PlaybackState::Paused, name + ": is paused");
        check(wait_for([&] { const auto s = out->sent(); return std::count(s.begin(), s.end(), Out::kKeyOn) == 1; }, 2000), name + ": the first key sounds");
        if (what == KeyCase::ForcedVolume) check(engine.set_channel_override(15, ChannelAttribute::Volume, 50).ok(), name + ": forced");
        else check(engine.set_channel_enabled(15, false).ok(), name + ": muted");
        sleep_ms(50);
        if (what == KeyCase::MuteAndUnmute) check(engine.set_channel_enabled(15, true).ok(), name + ": heard again");
        if (releaseLater) push(Out::kKeyOff, true);
        sleep_ms(50);
        engine.resume();
        check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 15000), name + ": ends");
        sent = out->sent();
        engine.stop();
        engine.unload();
    }
    feed->set_closer(nullptr);
    bool sounding[128] = {};
    for (uint32_t w : sent) {
        const uint32_t kind = w & 0xFFu, key = (w >> 8) & 0x7Fu;
        if (kind == 0x9Fu) sounding[key] = true;
        else if (kind == 0x8Fu) sounding[key] = false;
        else if (kind == 0xBFu && (key == 120 || key == 123)) std::fill(std::begin(sounding), std::end(sounding), false);
    }
    auto count = [&](uint32_t w) { return std::count(sent.begin(), sent.end(), w); };
    check(std::count(std::begin(sounding), std::end(sounding), true) == 0, name + ": no key stays sounding (" + words(sent) + ")");
    check(count(Out::kKeyOn) == 1, name + ": the first key is played once");
    const bool heard = what == KeyCase::MuteAndUnmute || what == KeyCase::ForcedVolume;
    check(count(Out::kOtherOn) == (heard ? 1 : 0) && count(Out::kOtherOff) == (heard ? 1 : 0), name + ": the waiting key " + (heard ? "is played" : "is left out") + " (" + words(sent) + ")");
    // "Note interval" sends the volume ahead of the held note, so before the Pause: only what follows that note is judged.
    const auto pausedAt = std::find(sent.begin(), sent.end(), Out::kKeyOn);
    check(what == KeyCase::MuteAndUnmute ? count(Out::kKeyVolume) == 1 : std::count(pausedAt, sent.end(), Out::kKeyVolume) == 0, name + ": the played volume (" + words(sent) + ")");
    if (heard) check(count(Out::kKeyOff) == 1, name + ": the first key's release");
    check(count(Out::kSongOn) == 1 && count(0x003C81u) == 1 && count(0x5C07B1u) == 1, name + ": the song's other channel is whole (" + words(sent) + ")");
    check(handedBack.load() == 0, name + ": no key message is given back");
}

// 8. (REVCORE13) Far more played keys than the song has messages wait while one send is held: none may end the playback or be lost.
void many_keys_wait_in_a_short_song(const ModeCase& m)
{
    using Out = TwoHoldsOutput;
    using Feed = engine::SharedLiveFeed;
    const std::string name = std::string("600 played messages in a song of 3, ") + m.text;
    auto feed = std::make_shared<Feed>();
    std::atomic<int> handedBack{ 0 };
    feed->set_closer([&](Feed::Owner owner) { std::vector<Feed::Item> left; feed->close_for(owner, left); handedBack += static_cast<int>(left.size()); });
    {
        auto out = std::make_shared<Out>();
        PlaybackEngine engine{ std::make_shared<win32::Win32EngineServices>() };
        engine.set_preserve_playback_queue_on_pause_seek(true);
        configure(engine, m);
        engine.set_events_per_second(9999999);   // the Output rate limit itself must leave none out
        engine.attach_shared_live(feed);
        const Loaded song = load({ { 40, { 0x91, 60, 100 } }, { 60, { 0x81, 60, 0 } }, { 300, { 0xB1, 7, 92 } } });
        check(engine.start(song.playback, out, m.mode).ok(), name + ": starts");
        check(wait_for([&] { return out->at_song.load(); }, 5000), name + ": the song's note is being sent");
        int taken = 0;
        for (int i = 0; i < 600; ++i) {
            Feed::Item item;
            item.status = static_cast<uint8_t>(0xB0 | (8 + i / 120)); item.data1 = 11; item.data2 = static_cast<uint8_t>(i % 120);
            if (feed->push(item, false) == Feed::Push::Accepted) ++taken;
        }
        check(taken == 600, name + ": the song's queue takes them (" + std::to_string(taken) + ")");
        out->go_on = true;
        check(wait_for([&] { return engine.state() != PlaybackState::Playing; }, 15000) && engine.state() == PlaybackState::Completed,
            name + ": the song is played to its end (state " + std::to_string(static_cast<int>(engine.state())) + ")");
        std::vector<uint32_t> played;
        for (uint32_t w : out->sent()) if ((w & 0xFFF0u) == 0x0BB0u && (w & 0x0Fu) >= 8) played.push_back(w);
        bool inOrder = played.size() == 600;
        for (size_t i = 0; inOrder && i < 600; ++i) inOrder = played[i] == ((static_cast<uint32_t>(i % 120) << 16) | 0x0BB8u) + static_cast<uint32_t>(i / 120);
        check(inOrder, name + ": every one is played, once and in order (" + std::to_string(played.size()) + ")");
        engine.stop();
        engine.unload();
    }
    feed->set_closer(nullptr);
    check(handedBack.load() == 0, name + ": none is given back (" + std::to_string(handedBack.load()) + ")");
}

// 7. Output-paced, Preserve switched on during the song: a Pause that comes after the Wait loop has looked at the state and before the
// message's simulated time begins. In between, that loop reads the clock under the engine's lock: the k-th reading after the note is due
// holds the lock for a moment while the Pause is already trying for it, so the Pause often comes next, just there. Often, not always:
// hence several tries. Before the repair the message had no completion time then and was never sent.
class PausingClock : public platform::Clock {
public:
    int64_t now_ticks() const override
    {
        const int64_t from = due.load();
        if (from != 0 && std::this_thread::get_id() != test && qpc_.now_ticks() >= from && ++readings == at) {
            pause_now = true;
            for (const int64_t until = qpc_.now_ticks() + qpc_.frequency() * 30 / 1000000; qpc_.now_ticks() < until;) {}   // 30 microseconds
        }
        return qpc_.now_ticks();
    }
    int64_t frequency() const override { return qpc_.frequency(); }
    std::atomic<int64_t> due{ 0 };   // the readings count from this clock value on
    mutable std::atomic<bool> pause_now{ false };
    mutable std::atomic<int> readings{ 0 };
    int at = 0;
    std::thread::id test = std::this_thread::get_id();
private:
    win32::QpcClock qpc_;
};
class PausingServices : public win32::Win32EngineServices {
public:
    platform::Clock& clock() override { return pausing; }
    PausingClock pausing;
};

void pause_before_the_simulated_send(ProcessingMode mode, int reading, int attempt, const char* text)
{
    const std::string name = std::string("A Pause at the clock reading ") + std::to_string(reading) + " after the note is due, try " + std::to_string(attempt) + ", " + text;
    auto out = std::make_shared<HoldingOutput>(0, false);
    auto services = std::make_shared<PausingServices>();
    PlaybackEngine engine{ services };
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 300000, 31250, 1000);
    engine.set_simulate_slowdown(true);
    engine.set_output_paced_timeline(true);
    services->pausing.at = reading;
    const Loaded song = load(std::vector<TrackEvent>{ { 100, { 0x90, 60, 100 } }, { 101, { 0x80, 60, 0 } }, { 320, { 0xB0, 7, 92 } } });   // 521 ms, 1,667 ms
    const int64_t started = now_ms();
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    engine.set_preserve_playback_queue_on_pause_seek(true);
    sleep_ms(100);
    if (now_ms() - started > 480) { too_late(name); return; }   // the loop now sleeps until the note is due (521 ms)
    services->pausing.due = engine.run_start_stamp() + services->pausing.frequency() * 520833 / 1000000;
    while (now_ms() - started < 500) sleep_ms(1);
    while (!services->pausing.pause_now.load() && now_ms() - started < 3000) {}   // about 20 ms, without sleeping: the Pause must be quick
    check(services->pausing.pause_now.load(), name + ": the moment comes");
    check(engine.pause().ok() && engine.state() == PlaybackState::Paused, name + ": is paused");
    services->pausing.due = 0;
    sleep_ms(60);
    engine.resume();
    check(wait_for([&] { return engine.state() == PlaybackState::Completed; }, 4000), name + ": plays to the end");
    check(out->song_messages().size() == 3, name + ": every message is sent once (" + words(out->song_messages()) + ")");
    engine.stop();
    engine.unload();
}
} // namespace

int main(int argc, char** argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    if (!only.empty() && (only.size() != 1 || only[0] < '1' || only[0] > '8')) { std::printf("ERROR: unknown part '%s'\n", only.c_str()); return 2; }
    auto part = [&](const char* p) { return only.empty() || only == p; };
    const std::vector<ModeCase> modes = {
        { ProcessingMode::Queue, "Wait", false }, { ProcessingMode::Drop, "Drop", false },
        { ProcessingMode::PerNoteIntervalGate, "note interval", false }, { ProcessingMode::DelayedNoteOff, "delayed note end", false },
        { ProcessingMode::NoteAttackLimit, "note start rate", false }, { ProcessingMode::OutputRateLimit, "output rate", false } };
    if (part("1")) for (bool from : { false, true }) {
        pause_inside_a_simulated_send(ProcessingMode::Queue, from, "Wait");
        pause_inside_a_simulated_send(ProcessingMode::Drop, from, "Drop");
    }
    if (part("2")) for (const ModeCase& m : modes) { change_during_a_preserved_pause(m, true); change_during_a_preserved_pause(m, false); }
    if (part("3")) for (int then = 0; then < 3; ++then) mute_waits_through_a_second_stop(then);
    if (part("4")) for (const ModeCase& m : modes) pause_within_the_allowance(m);
    if (part("5")) for (bool pause : { false, true }) {
        restart_with_a_taken_seek(ProcessingMode::Queue, pause, "Wait");
        restart_with_a_taken_seek(ProcessingMode::Drop, pause, "Drop");
    }
    if (part("6")) for (const ModeCase& m : modes)
        for (KeyCase what : { KeyCase::Mute, KeyCase::MuteAndUnmute, KeyCase::ForcedVolume, KeyCase::MuteThenRelease }) keys_waiting_in_a_preserved_pause(m, what);
    if (part("7")) for (int attempt = 1; attempt <= 8; ++attempt) for (int reading = 1; reading <= 3; ++reading) {
        pause_before_the_simulated_send(ProcessingMode::Queue, reading, attempt, "Wait");
        pause_before_the_simulated_send(ProcessingMode::Drop, reading, attempt, "Drop");
    }
    if (part("8")) for (const ModeCase& m : modes) many_keys_wait_in_a_short_song(m);
    std::printf("review core 11 engine: %d checks, %d failures%s\n", g_checks, g_failures, g_late ? ", ERROR: a moment was missed" : "");
    return g_failures != 0 ? 1 : g_late ? 2 : 0;
}
