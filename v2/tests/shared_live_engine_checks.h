// MIDI In sharing the song's engine ("Live notes skip the song's queue" off).
// Included by engine_tests.cpp after its rig (check, load, dense_events, Rig, msg).
#include "midibn/engine/shared_live_view.h"
#include <array>
static void check(bool condition, const std::string& what) { check(condition, what.c_str()); }

struct SharedFeedRig {   // declared before the Rig, so it outlives the engine that holds the feed
    std::shared_ptr<engine::SharedLiveFeed> feed = std::make_shared<engine::SharedLiveFeed>();
    std::mutex m;
    std::vector<uint32_t> handed;   // what a closed run gave back (MIDI In's own engine would play it), in order
    SharedFeedRig()
    {
        feed->set_closer([this](engine::SharedLiveFeed::Owner owner) {
            std::lock_guard<std::mutex> lock(m);
            std::vector<engine::SharedLiveFeed::Item> left;
            feed->close_for(owner, left);
            for (const engine::SharedLiveFeed::Item& i : left) handed.push_back(msg(i.status, i.data1, i.data2));
        });
    }
    ~SharedFeedRig() { feed->set_closer(nullptr); }
    static engine::SharedLiveFeed::Item item(uint32_t packed)
    {
        engine::SharedLiveFeed::Item i;
        i.status = static_cast<uint8_t>(packed); i.data1 = static_cast<uint8_t>(packed >> 8); i.data2 = static_cast<uint8_t>(packed >> 16);
        return i;
    }
    engine::SharedLiveFeed::Push push(Rig& rig, uint32_t packed, bool release = false)
    {
        engine::SharedLiveFeed::Push p = engine::SharedLiveFeed::Push::Refused;
        rig.run([&] { p = feed->push(item(packed), release); return EngineError(); });
        return p;
    }
    int handed_count(uint32_t packed) { std::lock_guard<std::mutex> lock(m); return static_cast<int>(std::count(handed.begin(), handed.end(), packed)); }
};

static int sent_position(const TestOutput& o, uint32_t packed)
{
    for (size_t i = 0; i < o.sent.size(); ++i)
        if (o.sent[i].kind == platform::RecordedMessage::Short && o.sent[i].packed == packed) return static_cast<int>(i);
    return -1;
}

// (second review test gap, F1): the messages of `expected` in the order they reached the synth: what the song's
// engine sent, then what its run handed back (MIDI In's own engine plays that right after the transition). Wait keeps
// order: this must equal `expected` exactly (each once, in the order pushed).
static bool shared_order_kept(const TestOutput& o, const std::vector<uint32_t>& handed, const std::vector<uint32_t>& expected)
{
    auto wanted = [&](uint32_t p) { for (uint32_t e : expected) if (e == p) return true; return false; };
    std::vector<uint32_t> seen;
    for (const auto& s : o.sent) if (s.kind == platform::RecordedMessage::Short && wanted(s.packed)) seen.push_back(s.packed);
    for (uint32_t h : handed) if (wanted(h)) seen.push_back(h);
    return seen == expected;
}

// No note the engine sent on `channel` is left sounding: every note-on is followed by its note-off, an All Notes
// Off / All Sound Off on the channel, or a reset.
static bool nothing_left_sounding(const TestOutput& o, int channel)
{
    std::array<bool, 128> on{};
    for (const Sent& s : o.sent) {
        if (s.kind != platform::RecordedMessage::Short) { on.fill(false); continue; }
        const uint32_t st = s.packed & 0xFF, d1 = (s.packed >> 8) & 0x7F, d2 = (s.packed >> 16) & 0x7F;
        if ((st & 0x0F) != static_cast<uint32_t>(channel)) continue;
        if ((st & 0xF0) == 0x90) on[d1] = d2 != 0;
        else if ((st & 0xF0) == 0x80) on[d1] = false;
        else if ((st & 0xF0) == 0xB0 && (d1 == 120 || d1 == 123)) on.fill(false);
    }
    for (int n = 0; n < 128; ++n) if (on[n]) { std::printf("  sounding ch%d note %d ", channel + 1, n); std::puts(""); return false; }
    return true;
}

static int64_t processed_without_live(const LoadedSong& song, ProcessingMode mode, bool slow, bool preserve = false)
{
    Rig rig;
    rig.engine.set_preserve_playback_queue_on_pause_seek(preserve);
    if (slow) rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    else rig.engine.set_simulate_slowdown(false);
    rig.start(song, mode);
    rig.play_to_end();
    return rig.engine.snapshot().processed_events;
}

// Unticked: keys wait behind the song's backlog (the Processing-time rate model), in arrival order, are sent once
// and are counted by the song's Statistics; after the song ends the feed refuses (keys play on their own again).
void test_shared_live_queue_backlog()
{
    g_scenario = "shared live: queue backlog";
    LoadedSong song = load(dense_events(60));
    const int64_t baseline = processed_without_live(song, ProcessingMode::Queue, true);
    SharedFeedRig f;
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig.engine.attach_shared_live(f.feed);
    check(f.push(rig, msg(0x9F, 90, 100)) == engine::SharedLiveFeed::Push::Refused, "no run: the feed refuses (keys play on their own)");
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    check(f.push(rig, msg(0x9F, 90, 100)) == engine::SharedLiveFeed::Push::Accepted, "playing: the song's run takes the key");
    rig.services.run_until(150000);
    check(f.push(rig, msg(0x8F, 90, 0)) == engine::SharedLiveFeed::Push::Accepted, "playing: the release too");
    rig.play_to_end();
    const int on = sent_position(rig.output, msg(0x9F, 90, 100)), off = sent_position(rig.output, msg(0x8F, 90, 0));
    check(rig.output.count_short(msg(0x9F, 90, 100)) == 1 && rig.output.count_short(msg(0x8F, 90, 0)) == 1, "each key message sent once");
    check(on >= 0 && off > on, "arrival order kept");
    check(on >= 30, "the key waited behind the song's backlog (" + std::to_string(on) + " messages before it)");
    check(on >= 0 && rig.output.sent[static_cast<size_t>(on)].time > 600000, "the key follows the slowdown (sent at " +
        (on >= 0 ? std::to_string(rig.output.sent[static_cast<size_t>(on)].time) : std::string("-")) + ")");
    check(rig.engine.snapshot().processed_events == baseline + 2, "Statistics count the two keys (" +
        std::to_string(rig.engine.snapshot().processed_events) + " vs " + std::to_string(baseline) + " + 2)");
    check(f.handed.empty() && !f.feed->is_open(), "song end: nothing handed back, the feed is closed");
    check(f.push(rig, msg(0x9F, 91, 100)) == engine::SharedLiveFeed::Push::Refused, "after the end the feed refuses");
}

// Every classic loop takes a key mid-song and its release, once each, in order.
void test_shared_live_every_mode()
{
    const ProcessingMode modes[] = { ProcessingMode::Queue, ProcessingMode::Drop, ProcessingMode::PerNoteIntervalGate,
        ProcessingMode::DelayedNoteOff, ProcessingMode::NoteAttackLimit, ProcessingMode::OutputRateLimit };
    LoadedSong song = load(dense_events(60));
    for (ProcessingMode mode : modes) {
        g_scenario = "shared live: mode " + std::to_string(static_cast<int>(mode));
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_simulate_slowdown(false);
        rig.engine.attach_shared_live(f.feed);
        rig.start(song, mode);
        rig.services.run_until(50000);
        const bool a = f.push(rig, msg(0x9F, 90, 100)) == engine::SharedLiveFeed::Push::Accepted;
        rig.services.run_until(150000);
        const bool b = f.push(rig, msg(0x8F, 90, 0)) == engine::SharedLiveFeed::Push::Accepted;
        rig.play_to_end();
        const int on = sent_position(rig.output, msg(0x9F, 90, 100)), off = sent_position(rig.output, msg(0x8F, 90, 0));
        check(a && b, g_scenario + ": both taken by the song's run");
        check(rig.output.count_short(msg(0x9F, 90, 100)) == 1 && rig.output.count_short(msg(0x8F, 90, 0)) == 1 && on >= 0 && off > on,
            g_scenario + ": sent once each, in order");
        check(rig.output.sent[static_cast<size_t>(on >= 0 ? on : 0)].time < 80000, g_scenario + ": no backlog, so the key is not delayed");
        check(f.handed.empty() && !f.feed->is_open(), g_scenario + ": closed at the end, nothing handed back");
        // after the song's last event (a gate may still be releasing), keys are no longer taken
        check(f.push(rig, msg(0x9F, 92, 100)) == engine::SharedLiveFeed::Push::Refused, g_scenario + ": refused after the end");
        check(nothing_left_sounding(rig.output, 15), g_scenario + ": nothing left sounding");
    }
}

// Pause, Seek and Stop with keys waiting behind a backlog: every key message is sent at most once or handed back
// (never both), nothing is left sounding, and the next run takes keys again.
void test_shared_live_transitions()
{
    LoadedSong song = load(dense_events(60));
    for (int op = 0; op < 3; ++op) {
        g_scenario = std::string("shared live: ") + (op == 0 ? "stop" : op == 1 ? "seek" : "pause");
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
        rig.engine.attach_shared_live(f.feed);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(100000);
        std::vector<uint32_t> pushed;
        for (int k = 0; k < 4; ++k) {
            pushed.push_back(msg(0x9F, static_cast<uint8_t>(100 + k), 90));
            pushed.push_back(msg(0x8F, static_cast<uint8_t>(100 + k), 0));
        }
        for (uint32_t p : pushed) f.push(rig, p);
        const std::vector<uint32_t> beforeTransition = pushed;
        rig.services.run_until(120000);
        if (op == 0) rig.run([&] { return rig.engine.stop(); });
        else if (op == 1) rig.run([&] { return rig.engine.seek(50000); });
        else rig.run([&] { return rig.engine.pause(); });
        check(f.push(rig, msg(0xAF, 110, 90)) == engine::SharedLiveFeed::Push::Refused || op == 1, g_scenario + ": a stopped or paused run refuses");
        if (op == 2) {
            rig.services.run_until(300000);
            rig.run([&] { rig.engine.resume(); return EngineError(); });
        }
        if (op != 0) {
            rig.services.run_until(rig.services.now() + 20000);
            check(f.push(rig, msg(0x9F, 111, 90)) == engine::SharedLiveFeed::Push::Accepted, g_scenario + ": the next run takes keys");
            rig.services.run_until(rig.services.now() + 20000);
            f.push(rig, msg(0x8F, 111, 0));
            pushed.push_back(msg(0x9F, 111, 90));
            pushed.push_back(msg(0x8F, 111, 0));
        }
        rig.play_to_end();
        bool once = true;
        for (uint32_t p : pushed) once = once && rig.output.count_short(p) + f.handed_count(p) == 1;   // (F1): Wait loses none
        check(once, g_scenario + ": each key message sent or handed back exactly once (Wait)");
        check(shared_order_kept(rig.output, f.handed, beforeTransition), g_scenario + ": the waiting keys keep their order (sent, then handed back)");
        if (op != 0) check(sent_position(rig.output, msg(0x9F, 111, 90)) < sent_position(rig.output, msg(0x8F, 111, 0)),
            g_scenario + ": a later key's Note On before its Note Off");
        if (op != 0) check(rig.output.count_short(msg(0x9F, 111, 90)) == 1 && rig.output.count_short(msg(0x8F, 111, 0)) == 1,
            g_scenario + ": keys after the transition are sent");
        check(nothing_left_sounding(rig.output, 15), g_scenario + ": nothing left sounding");
        check(nothing_left_sounding(rig.output, 0), g_scenario + ": song: nothing left sounding");
        check(!f.feed->is_open(), g_scenario + ": the feed is closed at the end");
    }
}

// "we'd be inserting midi-in events into the playback queue"): with "Preserve
// playback queue on Pause and Seek" on, the preserving loops take keys at the tail of the kept queue: behind the
// backlog, sent once each and in order, counted by the song's Statistics. Fails without the fix (the feed refused).
static int sent_position_from(const TestOutput& o, uint32_t packed, int from)
{
    for (size_t i = static_cast<size_t>(from < 0 ? 0 : from); i < o.sent.size(); ++i)
        if (o.sent[i].kind == platform::RecordedMessage::Short && o.sent[i].packed == packed) return static_cast<int>(i);
    return -1;
}

void test_shared_live_preserve_joins_queue_tail()
{
    g_scenario = "shared live: preserve on, queue tail";
    LoadedSong song = load(dense_events(60));
    const int64_t baseline = processed_without_live(song, ProcessingMode::Queue, true, true);
    {
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
        rig.engine.set_preserve_playback_queue_on_pause_seek(true);
        rig.engine.attach_shared_live(f.feed);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(100000);
        check(f.push(rig, msg(0x9F, 90, 100)) == engine::SharedLiveFeed::Push::Accepted, "preserve on, playing: the kept queue takes the key");
        rig.services.run_until(150000);
        check(f.push(rig, msg(0x8F, 90, 0)) == engine::SharedLiveFeed::Push::Accepted, "preserve on: the release too");
        rig.play_to_end();
        const int on = sent_position(rig.output, msg(0x9F, 90, 100)), off = sent_position(rig.output, msg(0x8F, 90, 0));
        check(rig.output.count_short(msg(0x9F, 90, 100)) == 1 && rig.output.count_short(msg(0x8F, 90, 0)) == 1 && on >= 0 && off > on,
            "preserve on: each key message sent once, in order");
        check(on >= 30, "preserve on: the key waited behind the kept queue (" + std::to_string(on) + " messages before it)");
        check(on >= 0 && rig.output.sent[static_cast<size_t>(on)].time > 600000, "preserve on: the key follows the slowdown (sent at " +
            (on >= 0 ? std::to_string(rig.output.sent[static_cast<size_t>(on)].time) : std::string("-")) + ")");
        check(rig.engine.snapshot().processed_events == baseline + 2, "preserve on: Statistics count the two keys (" +
            std::to_string(rig.engine.snapshot().processed_events) + " vs " + std::to_string(baseline) + " + 2)");
        check(f.handed.empty() && !f.feed->is_open(), "preserve on: song end: nothing handed back, the feed is closed");
        check(nothing_left_sounding(rig.output, 15), "preserve on: nothing left sounding");
    }
    // each preserving loop (the settings of the ordered scenarios)
    struct Case { const char* name; ProcessingMode mode; bool keepsAll; std::function<void(PlaybackEngine&)> setup; };
    const std::vector<Case> cases = {
        { "drop", ProcessingMode::Drop, false, [](PlaybackEngine& e) { e.set_processing_microseconds(1500); e.set_queue_length_limit(32); } },
        { "per-note", ProcessingMode::PerNoteIntervalGate, true, [](PlaybackEngine& e) { e.set_processing_microseconds(20000); } },
        { "delayed", ProcessingMode::DelayedNoteOff, true, [](PlaybackEngine& e) { e.set_processing_microseconds(20000); } },
        { "note start", ProcessingMode::NoteAttackLimit, false,   // 50 note starts a second: drops note starts (keys too, with their release)
        [](PlaybackEngine& e) { e.set_events_per_second(50); } },
        { "output rate", ProcessingMode::OutputRateLimit, true, [](PlaybackEngine& e) { e.set_events_per_second(500); } },
        { "virtual forward", ProcessingMode::Drop, false, [](PlaybackEngine& e) {
            e.set_simulate_slowdown(false); e.set_apply_queue_limit_without_slowdown(true); e.set_overflow_policy(OverflowPolicy::DropNewest); } },
    };
    for (const Case& c : cases) {
        g_scenario = std::string("shared live: preserve on, ") + c.name;
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(true);
        c.setup(rig.engine);
        rig.engine.attach_shared_live(f.feed);
        rig.start(song, c.mode);
        rig.services.run_until(50000);
        const bool a = f.push(rig, msg(0x9F, 90, 100)) == engine::SharedLiveFeed::Push::Accepted;
        rig.services.run_until(150000);
        const bool b = f.push(rig, msg(0x8F, 90, 0)) == engine::SharedLiveFeed::Push::Accepted;
        rig.play_to_end();
        const int on = sent_position(rig.output, msg(0x9F, 90, 100)), off = sent_position(rig.output, msg(0x8F, 90, 0));
        check(a && b, g_scenario + ": both taken by the song's run (" + std::to_string(a) + std::to_string(b) + ", ended " + std::to_string(rig.ended.load()) + ", failed " + std::to_string(rig.failed.load()) + " " + rig.failure.message + ")");
        check(rig.output.count_short(msg(0x9F, 90, 100)) <= 1 && rig.output.count_short(msg(0x8F, 90, 0)) <= 1 && (on < 0 || off > on),
            g_scenario + ": at most once each, in order");
        if (c.keepsAll) check(on >= 0 && off > on, g_scenario + ": sent (" + std::to_string(on) + ", " + std::to_string(off) + ")");
        check(f.handed.empty() && !f.feed->is_open(), g_scenario + ": closed at the end, nothing handed back");
        check(nothing_left_sounding(rig.output, 15), g_scenario + ": nothing left sounding");
    }
}

// a preserved Seek waits in the kept queue; a key pressed before the Seek is sent before it takes
// effect, a key pressed after it is sent after, and a backward Seek never replays a key (each sent once).
void test_shared_live_preserve_seek()
{
    LoadedSong song = load(dense_events(40));   // keys 36..75: each song note once per pass
    int64_t target = 0;
    {   // the time of the song's note 66 (event 30) when nothing is slowed
        Rig base;
        base.engine.set_simulate_slowdown(false);
        base.start(song, ProcessingMode::Queue);
        base.play_to_end();
        const int at = sent_position(base.output, msg(0x90, 66, 100));
        target = at >= 0 ? base.output.sent[static_cast<size_t>(at)].time : 0;
    }
    for (int forward = 0; forward < 2; ++forward) {
        g_scenario = std::string("shared live: preserve on, ") + (forward ? "forward" : "backward") + " seek";
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
        rig.engine.set_preserve_playback_queue_on_pause_seek(true);
        rig.engine.attach_shared_live(f.feed);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(100000);
        const uint32_t k1on = msg(0x9F, 90, 100), k1off = msg(0x8F, 90, 0), k2on = msg(0x9F, 91, 100), k2off = msg(0x8F, 91, 0);
        check(f.push(rig, k1on) == engine::SharedLiveFeed::Push::Accepted && f.push(rig, k1off) == engine::SharedLiveFeed::Push::Accepted,
            g_scenario + ": a key before the Seek is taken");
        rig.services.run_until(120000);
        check(rig.run([&] { return rig.engine.seek(forward ? target : 0); }).ok(), g_scenario + ": the Seek is accepted");
        rig.services.run_until(130000);
        check(f.push(rig, k2on) == engine::SharedLiveFeed::Push::Accepted && f.push(rig, k2off) == engine::SharedLiveFeed::Push::Accepted,
            g_scenario + ": a key after the Seek request is taken");
        rig.play_to_end();
        for (uint32_t k : { k1on, k1off, k2on, k2off })
            check(rig.output.count_short(k) == 1 && f.handed_count(k) == 0, g_scenario + ": each key message sent once (none replayed)");
        // where the Seek took effect: the second pass's first note (backward), or the target note (forward)
        int jump = -1;
        if (forward) {   // the first song note at or after the target
            for (int k = 66; k < 76; ++k) {
                const int p = sent_position(rig.output, msg(0x90, static_cast<uint8_t>(k), 100));
                if (p >= 0 && (jump < 0 || p < jump)) jump = p;
            }
        }
        else jump = sent_position_from(rig.output, msg(0x90, 36, 100), sent_position(rig.output, msg(0x90, 36, 100)) + 1);
        const int p1 = sent_position(rig.output, k1on), p1off = sent_position(rig.output, k1off), p2 = sent_position(rig.output, k2on);
        check(jump > 0, g_scenario + ": the Seek took effect (" + std::to_string(jump) + ")");
        check(p1 >= 0 && p1 < jump && p1off < jump, g_scenario + ": the earlier key is sent before the Seek (" + std::to_string(p1) + " < " +
            std::to_string(jump) + ")");
        check(p2 > jump, g_scenario + ": the later key is sent after the Seek (" + std::to_string(p2) + " > " + std::to_string(jump) + ")");
        check(p1 >= 2, g_scenario + ": the earlier key waited behind the kept queue (" + std::to_string(p1) + ")");
        check(nothing_left_sounding(rig.output, 15), g_scenario + ": nothing left sounding");
        check(!f.feed->is_open(), g_scenario + ": the feed is closed at the end");
    }
}

// a preserved Pause keeps the queue. A key's Note On waits in it; its release, pressed during the
// Pause, is still taken by the run (so it follows its Note On at Resume, never overtakes it); a key pressed during the
// Pause is refused (MIDI In's own engine plays it at once). Stop during the Pause: each key message sent or handed
// back once, in order, nothing left sounding.
void test_shared_live_preserve_pause()
{
    LoadedSong song = load(dense_events(60));
    for (int stop = 0; stop < 2; ++stop) {
        g_scenario = std::string("shared live: preserve on, pause") + (stop ? " then stop" : " and resume");
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
        rig.engine.set_preserve_playback_queue_on_pause_seek(true);
        rig.engine.attach_shared_live(f.feed);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(100000);
        const uint32_t on = msg(0x9F, 90, 100), off = msg(0x8F, 90, 0);
        check(f.push(rig, on) == engine::SharedLiveFeed::Push::Accepted, g_scenario + ": the key joins the queue");
        rig.services.run_until(120000);
        check(rig.run([&] { return rig.engine.pause(); }).ok(), g_scenario + ": paused");
        rig.services.run_until(150000);
        check(rig.output.count_short(on) == 0, g_scenario + ": the key's Note On still waits in the kept queue");
        check(f.push(rig, off, true) == engine::SharedLiveFeed::Push::Accepted, g_scenario + ": its release is taken while paused");
        check(f.push(rig, msg(0x9F, 92, 100)) == engine::SharedLiveFeed::Push::Refused, g_scenario + ": a new key is refused (own engine)");
        rig.services.run_until(300000);
        if (stop) rig.run([&] { return rig.engine.stop(); });
        else rig.run([&] { rig.engine.resume(); return EngineError(); });
        rig.play_to_end();
        check(rig.output.count_short(on) + f.handed_count(on) == 1 && rig.output.count_short(off) + f.handed_count(off) == 1,
            g_scenario + ": each key message sent or handed back once");
        check(shared_order_kept(rig.output, f.handed, { on, off }), g_scenario + ": Note On before its Note Off");
        if (!stop) check(rig.output.count_short(on) == 1 && rig.output.count_short(off) == 1, g_scenario + ": both sent by the song's engine");
        check(rig.output.count_short(msg(0x9F, 92, 100)) == 0, g_scenario + ": the refused key is not sent by the song's engine");
        check(nothing_left_sounding(rig.output, 15), g_scenario + ": nothing left sounding");
        check(nothing_left_sounding(rig.output, 0), g_scenario + ": song: nothing left sounding");
        check(!f.feed->is_open(), g_scenario + ": the feed is closed at the end");
    }
}

// Detaching while a run plays hands back what waited.
void test_shared_live_preserve_keeps_own_engine()
{
    g_scenario = "shared live: detach mid-run";
    LoadedSong song = load(dense_events(60));
    // detaching while a run plays hands back what waited
    SharedFeedRig g;
    Rig rig2;
    rig2.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig2.engine.attach_shared_live(g.feed);
    rig2.start(song, ProcessingMode::Queue);
    rig2.services.run_until(50000);
    check(g.push(rig2, msg(0x9F, 90, 100)) == engine::SharedLiveFeed::Push::Accepted, "attached and playing: taken");
    rig2.run([&] { rig2.engine.attach_shared_live(nullptr); return EngineError(); });
    // (review F2): detaching (the box ticked) while a run plays keeps that run's feed until it ends, so
    // a key held across the change is sent Note On then Note Off, by one engine, exactly once each.
    check(g.push(rig2, msg(0x8F, 90, 0)) == engine::SharedLiveFeed::Push::Accepted, "detached mid-run: the run still takes the release");
    rig2.play_to_end();
    check(rig2.output.count_short(msg(0x9F, 90, 100)) == 1 && g.handed_count(msg(0x9F, 90, 100)) == 0, "the held key's Note On sent once, by the song's engine");
    check(rig2.output.count_short(msg(0x8F, 90, 0)) == 1 && g.handed_count(msg(0x8F, 90, 0)) == 0, "its Note Off sent once, by the same engine");
    check(g.push(rig2, msg(0x9F, 91, 100)) == engine::SharedLiveFeed::Push::Refused, "after the run: refused at once");
}

#ifdef _WIN32
// Real time: two driver threads push 12,000 messages each while the control thread seeks, pauses, resumes, stops and
// restarts. No message is sent twice or both sent and handed back, each thread's messages keep their order, no crash.
class CountingOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if ((packed & 0xF0) == 0xA0) { std::lock_guard<std::mutex> lock(m); sent.push_back(packed); }
        return platform::OutputStatus::success();
    }
    std::mutex m;
    std::vector<uint32_t> sent;
};

void test_shared_live_stress()
{
    g_scenario = "shared live: stress";
    LoadedSong song = load(dense_events(400));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<CountingOutput> output = std::make_shared<CountingOutput>();
    SharedFeedRig f;
    std::atomic<int> accepted{ 0 }, refused{ 0 }, full{ 0 };
    {
        PlaybackEngine engine(services);
        engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 300, 31250, 0);
        engine.attach_shared_live(f.feed);
        check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "stress start");
        auto pusher = [&](uint8_t status) {
            for (int s = 0; s < 12000; ++s) {
                engine::SharedLiveFeed::Push p = f.feed->push(SharedFeedRig::item(msg(status, static_cast<uint8_t>(s & 0x7F), static_cast<uint8_t>(s >> 7))));
                (p == engine::SharedLiveFeed::Push::Accepted ? accepted : p == engine::SharedLiveFeed::Push::Full ? full : refused)++;
                if ((s & 63) == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        };
        std::thread a(pusher, static_cast<uint8_t>(0xAE)), b(pusher, static_cast<uint8_t>(0xAF));
        for (int step = 0; step < 60; ++step) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            switch (step % 5) {
            case 0: engine.seek((step * 37 % 20) * 50000); break;
            case 1: engine.pause(); break;
            case 2: engine.resume(); break;
            case 3: engine.stop(); break;
            default: engine.start(song.playback, output, ProcessingMode::Queue, (step % 7) * 40000); break;
            }
        }
        a.join();
        b.join();
        engine.stop();
        engine.attach_shared_live(nullptr);
    }
    check(accepted + refused + full == 24000, "stress: every push answered");
    check(accepted > 0 && refused > 0, "stress: some keys shared, some on their own (" + std::to_string(accepted) + " shared)");
    std::vector<int> seen(2 * 16384, 0);
    bool ordered = true;
    int last[2] = { -1, -1 };
    for (uint32_t p : output->sent) {
        const int t = (p & 0x0F) == 0x0F ? 1 : 0, s = static_cast<int>(((p >> 8) & 0x7F) | (((p >> 16) & 0x7F) << 7));
        seen[static_cast<size_t>(t * 16384 + s)]++;
        if (s <= last[t]) ordered = false;
        last[t] = s;
    }
    for (uint32_t p : f.handed) {
        const int t = (p & 0x0F) == 0x0F ? 1 : 0, s = static_cast<int>(((p >> 8) & 0x7F) | (((p >> 16) & 0x7F) << 7));
        seen[static_cast<size_t>(t * 16384 + s)]++;
    }
    check(std::all_of(seen.begin(), seen.end(), [](int n) { return n <= 1; }), "stress: nothing sent twice or both sent and handed back");
    check(ordered, "stress: each thread's sent messages keep their order");
    check(!f.feed->is_open(), "stress: closed at the end");
}
#endif

// (project decision of 12-01): channel 1 (the song's) and 16 are muted and channel 1's volume is forced, so
// played keys there are filtered like the song's, a played volume change on channel 1 is suppressed, and a played key
// on channel 2 (not muted) still sounds.
void test_shared_live_channels_window_applies_to_keys()
{
    const ProcessingMode modes[] = { ProcessingMode::Queue, ProcessingMode::Drop, ProcessingMode::PerNoteIntervalGate,
        ProcessingMode::DelayedNoteOff, ProcessingMode::NoteAttackLimit, ProcessingMode::OutputRateLimit };
    LoadedSong song = load(dense_events(60));
    for (ProcessingMode mode : modes) {
        g_scenario = "shared live: Channels window applies to keys, mode " + std::to_string(static_cast<int>(mode));
        SharedFeedRig f;
        Rig rig;
        rig.engine.set_simulate_slowdown(false);
        rig.engine.attach_shared_live(f.feed);
        check(rig.engine.set_channel_enabled(0, false).ok() && rig.engine.set_channel_enabled(15, false).ok(), g_scenario + ": channels 1 and 16 muted");
        check(rig.engine.set_channel_override(0, ChannelAttribute::Volume, 20).ok(), g_scenario + ": channel 1 volume forced");
        rig.start(song, mode);
        rig.services.run_until(50000);
        const bool a = f.push(rig, msg(0x90, 100, 100)) == engine::SharedLiveFeed::Push::Accepted;
        const bool b = f.push(rig, msg(0x9F, 101, 100)) == engine::SharedLiveFeed::Push::Accepted;
        const bool c = f.push(rig, msg(0xB0, 7, 99)) == engine::SharedLiveFeed::Push::Accepted;
        const bool g = f.push(rig, msg(0x91, 102, 100)) == engine::SharedLiveFeed::Push::Accepted;
        rig.services.run_until(150000);
        const bool d = f.push(rig, msg(0x80, 100, 0)) == engine::SharedLiveFeed::Push::Accepted;
        const bool e = f.push(rig, msg(0x8F, 101, 0)) == engine::SharedLiveFeed::Push::Accepted;
        const bool h = f.push(rig, msg(0x81, 102, 0)) == engine::SharedLiveFeed::Push::Accepted;
        rig.play_to_end();
        check(a && b && c && d && e && g && h, g_scenario + ": all taken by the song's run");
        check(rig.output.count_short(msg(0x90, 36, 100)) == 0, g_scenario + ": the song's notes on muted channel 1 are filtered");
        check(rig.output.count_short(msg(0x90, 100, 100)) == 0 && rig.output.count_short(msg(0x80, 100, 0)) == 0,
            g_scenario + ": a played key on muted channel 1 is silent");
        check(rig.output.count_short(msg(0x9F, 101, 100)) == 0 && rig.output.count_short(msg(0x8F, 101, 0)) == 0,
            g_scenario + ": a played key on muted channel 16 is silent");
        check(rig.output.count_short(msg(0xB0, 7, 99)) == 0, g_scenario + ": a played volume change yields to the forced volume");
        check(rig.output.count_short(msg(0x91, 102, 100)) == 1 && rig.output.count_short(msg(0x81, 102, 0)) == 1,
            g_scenario + ": a played key on channel 2 (not muted) sounds and ends");
        check(nothing_left_sounding(rig.output, 0) && nothing_left_sounding(rig.output, 1) && nothing_left_sounding(rig.output, 15),
            g_scenario + ": nothing left sounding");
    }
}

// (review F1, restart case): a Wait-mode restart (a processing setting changed while playing:
// stop_for_restart, then a continuation start) with played keys waiting behind the song's backlog. Each key message is
// sent or handed back to MIDI In's own engine exactly once, and the continuation's run takes later keys.
void test_shared_live_wait_restart()
{
    g_scenario = "shared live: Wait-mode restart";
    LoadedSong song = load(dense_events(60));
    SharedFeedRig f;
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig.engine.attach_shared_live(f.feed);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    std::vector<uint32_t> pushed;
    for (int k = 0; k < 4; ++k) {
        pushed.push_back(msg(0x9F, static_cast<uint8_t>(100 + k), 90));
        pushed.push_back(msg(0x8F, static_cast<uint8_t>(100 + k), 0));
    }
    bool taken = true;
    for (uint32_t p : pushed) taken = f.push(rig, p) == engine::SharedLiveFeed::Push::Accepted && taken;
    rig.services.run_until(120000);
    int sentBefore = 0;
    for (uint32_t p : pushed) sentBefore += rig.output.count_short(p);
    check(taken && sentBefore == 0, g_scenario + ": the keys wait in the song's queue at the restart");
    PlaybackSnapshot before = rig.engine.snapshot();
    rig.run([&] { return rig.engine.stop_for_restart(); });
    const int32_t resume = rig.engine.resume_event_index();
    check(resume >= 0, g_scenario + ": the engine reports where to continue");
    if (resume >= 0) rig.engine.request_next_start_event_index(resume);
    rig.start(song, ProcessingMode::Queue, before.intended_timeline_microseconds, false, true);
    rig.services.run_until(rig.services.now() + 20000);
    check(f.push(rig, msg(0x9F, 111, 90)) == engine::SharedLiveFeed::Push::Accepted, g_scenario + ": the continuation takes keys");
    rig.services.run_until(rig.services.now() + 20000);
    f.push(rig, msg(0x8F, 111, 0));
    rig.play_to_end();
    bool once = true;
    for (uint32_t p : pushed) once = once && rig.output.count_short(p) + f.handed_count(p) == 1;
    check(once, g_scenario + ": each waiting key message sent or handed back exactly once");
    check(shared_order_kept(rig.output, f.handed, pushed), g_scenario + ": the waiting keys keep their order (sent, then handed back)");
    check(sent_position(rig.output, msg(0x9F, 111, 90)) < sent_position(rig.output, msg(0x8F, 111, 0)),
        g_scenario + ": a later key's Note On before its Note Off");
    check(rig.output.count_short(msg(0x9F, 111, 90)) == 1 && rig.output.count_short(msg(0x8F, 111, 0)) == 1,
        g_scenario + ": keys after the restart are sent");
    check(nothing_left_sounding(rig.output, 15) && nothing_left_sounding(rig.output, 0), g_scenario + ": nothing left sounding");
    check(!f.feed->is_open(), g_scenario + ": the feed is closed at the end");
}

// (review F4): the per-note gate holds a played key's Note On past the song's last event (one pitch
// change per gate interval). A release pressed then must not overtake it on MIDI In's own engine: the run's feed is
// held (not closed) until the gate's tail ends, so the release is taken or handed back after the Note On.
void test_shared_live_gate_tail_order()
{
    g_scenario = "shared live: gate tail";
    LoadedSong song = load(dense_events(20));
    SharedFeedRig f;
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 300000, 31250, 0);   // a 300 ms gate interval
    rig.engine.attach_shared_live(f.feed);
    rig.start(song, ProcessingMode::PerNoteIntervalGate);
    const uint32_t on = msg(0x9F, 90, 100), off = msg(0x8F, 90, 0);
    rig.services.run_until(5000);
    f.push(rig, on);
    rig.services.run_until(15000);
    f.push(rig, off);
    rig.services.run_until(25000);
    const bool lastOnTaken = f.push(rig, on) == engine::SharedLiveFeed::Push::Accepted;
    rig.services.run_until(song.song->duration_us + 30000);
    const int onsBefore = rig.output.count_short(on);
    check(lastOnTaken && onsBefore < 2, g_scenario + ": after the song's last event the gate still holds the key's second Note On (" +
        std::to_string(onsBefore) + " sent)");
    const engine::SharedLiveFeed::Push release = f.push(rig, off);
    check(release != engine::SharedLiveFeed::Push::Refused,
        g_scenario + ": the release is not refused (refused = played at once on MIDI In's own engine, before its Note On)");
    rig.play_to_end();
    // what the song's engine sent, then what it handed back at its end (MIDI In's own engine plays that afterwards; a
    // refused release would have played at once, before the Note On the gate still held; the gate's own end then releases it)
    bool sounding = false;
    for (const Sent& s : rig.output.sent)
        if (s.kind == platform::RecordedMessage::Short && (s.packed == on || s.packed == off)) sounding = s.packed == on;
    for (uint32_t h : f.handed) if (h == on || h == off) sounding = h == on;
    check(!sounding, g_scenario + ": the key is not left sounding");
    check(!f.feed->is_open(), g_scenario + ": the feed is closed at the end");
}
