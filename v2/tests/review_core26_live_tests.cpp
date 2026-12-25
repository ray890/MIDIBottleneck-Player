// MIDI In. 1. A limit, a model option or an overflow policy changed while MIDI In plays works from then on as if MIDI
// In had been started with it (made-up clock). 2. A choice Play refuses does not silence MIDI In. 3. MIDI In sharing the song's
// queue at a Pause that keeps it, also after the song's last event. 4. An output whose reset takes 5 or 13 seconds (real time).
#define main live_input_tests_main
#include "live_input_tests.cpp"
#undef main
#include <algorithm>

namespace {

using engine::ProcessingMode;
using models::OverflowPolicy;
using models::ServiceDurationMode;

struct Settings {
    bool slowdown = true, apply = false, age = false, interval_limit = false, traffic = false;
    int length = 100000, polyphony = 128;
    int64_t age_us = 1000000, service_us = 1000;
    OverflowPolicy policy = OverflowPolicy::DropNewest;
    void give(engine::PlaybackEngine& e) const
    {
        e.set_simulate_slowdown(slowdown);
        e.set_apply_queue_limit_without_slowdown(apply);
        e.set_queue_age_limit_enabled(age);
        e.set_queue_age_limit_microseconds(age_us);
        e.set_interval_polyphony_limit_enabled(interval_limit);
        e.set_interval_polyphony_limit(polyphony);
        e.set_scale_note_interval_by_traffic(traffic);
        e.set_queue_length_limit(length);
        e.set_overflow_policy(policy);
        e.set_service_configuration(ServiceDurationMode::ProcessingTime, service_us, 31250, 0);
    }
};

struct Played { std::vector<std::pair<int64_t, uint32_t>> sent; std::string problem; int64_t received = 0, played = 0, dropped = 0; };

// MIDI In starts with `first`, gets `then` after 1 second (looked at every 50 ms, as the window's timer does), and the same keys at 3 seconds.
Played run_case(ProcessingMode mode, const Settings& first, const Settings& then)
{
    Played out;
    LiveRig r;
    first.give(r.song_engine);
    check(r.start(mode), "MIDI In starts");
    const auto look = [&](int64_t from, int64_t to) {
        for (int64_t t = from; t < to; t += 50000) {
            r.services->run_until(t);
            r.services->command([&] { r.session->maintain(r.song_engine, mode); });
            const std::string p = r.session->take_problem();
            if (out.problem.empty()) out.problem = p;
        }
    };
    look(50000, 1000000);
    then.give(r.song_engine);
    look(1000000, 3000000);
    const app::LiveInputStats before = r.session->stats();
    r.services->run_until(3000000);
    r.services->command([&] {
        for (int round = 0; round < 4; ++round)
            for (int i = 0; i < 40; ++i) {
                r.session->on_short_message(0, pk(0x90, 30 + i, 100));
                r.session->on_short_message(0, pk(0x80, 30 + i, 0));
            }
    });
    look(3000000, 8000000);
    const app::LiveInputStats s = r.session->stats();
    out.received = s.received - before.received; out.played = s.played - before.played; out.dropped = s.dropped - before.dropped;
    r.services->command([&] { r.session->stop(); });
    std::lock_guard<std::mutex> lock(r.out->m);
    for (const Sent& m : r.out->sent) if (m.time >= 3000000 && !m.is_long) out.sent.push_back({ m.time, m.packed });
    return out;
}

void limit_case(const std::string& what, ProcessingMode mode, const Settings& first, const Settings& then)
{
    const Played old = run_case(mode, first, first), wanted = run_case(mode, then, then), got = run_case(mode, first, then);
    const auto text = [](const Played& p) { return std::to_string(p.played) + " played, " + std::to_string(p.dropped) + " dropped"; };
    check(old.sent != wanted.sent, what + ": the keys show the setting (" + text(old) + " before; " + text(wanted) + " with it)");
    check(got.sent == wanted.sent, what + ": changed while MIDI In plays works as from the start (" + text(got) + "; from the start " + text(wanted) + ")");
    check(got.problem.empty(), what + ": no error: " + got.problem.substr(0, 120));
    check(got.received == 320, what + ": all keys received");
}

void test_changed_limits()
{
    Settings forward; forward.slowdown = false; forward.apply = true;
    Settings a = forward, b = forward;
    b.length = 5;
    limit_case("Forward-only queue, length 100000 to 5", ProcessingMode::Drop, a, b);
    limit_case("Forward-only queue, length 5 to 100000", ProcessingMode::Drop, b, a);
    a = b = forward; a.slowdown = true; a.length = b.length = 20;
    limit_case("Slowdown off, forward-only from then on", ProcessingMode::Drop, a, b);
    limit_case("Slowdown on, forward-only until then", ProcessingMode::Drop, b, a);
    a.policy = OverflowPolicy::DropOldest;
    limit_case("Slowdown on with Drop oldest events, forward-only until then", ProcessingMode::Drop, b, a);
    a = Settings(); a.policy = OverflowPolicy::DropOldest; b = a; b.age = true; b.age_us = 20000;
    limit_case("Waiting-time limit turned on", ProcessingMode::Drop, a, b);
    limit_case("Waiting-time limit turned off", ProcessingMode::Drop, b, a);
    a = b; b.age_us = 60000;
    limit_case("Waiting-time limit 20 to 60 ms", ProcessingMode::Drop, a, b);
    a = Settings(); a.length = 100; b = a; b.length = 10;
    limit_case("Ordinary queue, length 100 to 10", ProcessingMode::Drop, a, b);
    for (int gate = 0; gate < 2; ++gate) {
        const ProcessingMode mode = gate ? ProcessingMode::DelayedNoteOff : ProcessingMode::PerNoteIntervalGate;
        const std::string name = gate ? "Delayed note-off, " : "Per-note gate, ";
        a = Settings(); a.service_us = 50000; b = a; b.interval_limit = true; b.polyphony = 5;
        limit_case(name + "interval limit turned on", mode, a, b);
        limit_case(name + "interval limit turned off", mode, b, a);
        a = b; a.polyphony = 20;
        limit_case(name + "interval limit 20 to 5", mode, a, b);
        a = b = Settings(); a.service_us = b.service_us = 50000; b.traffic = true;
        limit_case(name + "interval by traffic turned on", mode, a, b);
    }
}

void test_changed_rate()
{
    const ProcessingMode modes[] = { ProcessingMode::PerNoteIntervalGate, ProcessingMode::DelayedNoteOff, ProcessingMode::Drop };
    for (int m = 0; m < 3; ++m) {
        Settings a, b; a.service_us = 50000; b.service_us = 100000;
        limit_case("Mode " + std::to_string(m) + ", time per note 50 to 100 ms", modes[m], a, b);
    }
}

// A drag of the value while nothing plays: the box gives a value at every step. The held key must not be cut at each.
void test_drag_restarts_once()
{
    LiveRig r;
    Settings s; s.slowdown = false; s.apply = true;
    s.give(r.song_engine);
    r.start(ProcessingMode::Drop);
    int cuts = 0;
    for (int i = 0; i < 40; ++i) {   // 2 seconds of dragging, a key struck anew at every look
        r.services->run_until(1000000 + i * 50000);
        r.services->command([&] { r.session->on_short_message(0, pk(0x90, 60, 100)); });
        r.services->run_until(1000000 + i * 50000 + 10000);
        const size_t before = r.out->count();
        r.song_engine.set_queue_length_limit(1000 - i);
        r.services->command([&] { r.session->maintain(r.song_engine, ProcessingMode::Drop); });
        if (r.out->count() != before) ++cuts;
    }
    check(cuts == 0, "a value being dragged does not cut the keys at each step (" + std::to_string(cuts) + " times)");
    r.services->command([&] { r.session->stop(); });
}

// Stopped, the window lets the user choose what Play refuses with a message (a forward-only queue with a policy that takes back sent MIDI).
void test_refused_choice_does_not_silence()
{
    const OverflowPolicy policies[] = { OverflowPolicy::DropOldest, OverflowPolicy::ClearBufferAndCatchUp, OverflowPolicy::DropOldestCompleteNote, OverflowPolicy::DropBackgroundNotes };
    for (OverflowPolicy policy : policies)
        for (int started = 0; started < 2; ++started) {
            const std::string what = "Policy " + std::to_string(static_cast<int>(policy)) + (started ? " chosen before MIDI In: " : " chosen while MIDI In plays: ");
            Settings a; a.slowdown = false; a.apply = true; a.length = 1000;
            Settings b = a; b.policy = policy;
            const Played got = run_case(ProcessingMode::Drop, started ? b : a, b);
            check(got.problem.empty(), what + "no error: " + got.problem.substr(0, 160));
            check(got.sent.size() == 320 && got.played == 320, what + "the keys sound (" + std::to_string(got.sent.size()) + " of 320)");
        }
}

// ------------------------------------------------ 3. MIDI In in the song's queue at a Pause that keeps it

const uint32_t kSilenced = 0xFFFFFFFFu;   // what the output's own silencing leaves in the record
class MarkingRecorder : public Recorder {
public:
    using Recorder::Recorder;
    platform::OutputStatus panic() override { return send_short(kSilenced); }
    platform::OutputStatus reset() override { return send_short(kSilenced); }
};

int presses(Recorder& out, int key)
{
    std::lock_guard<std::mutex> lock(out.m);
    int n = 0;
    for (const Sent& s : out.sent) if (!s.is_long && s.packed == pk(0x9F, key, 90)) ++n;
    return n;
}
// Both views lead to the same synth, so a key pressed in the song's queue may end through MIDI In's own engine.
bool sounds_on_either(Recorder& a, Recorder& b, int key)
{
    std::vector<Sent> all;
    { std::lock_guard<std::mutex> lock(a.m); all = a.sent; }
    { std::lock_guard<std::mutex> lock(b.m); all.insert(all.end(), b.sent.begin(), b.sent.end()); }
    std::stable_sort(all.begin(), all.end(), [](const Sent& x, const Sent& y) { return x.time < y.time; });
    bool on = false;
    for (const Sent& s : all)
        if (!s.is_long && s.packed == pk(0x9F, key, 90)) on = true;
        else if (!s.is_long && (s.packed == pk(0x8F, key, 0) || s.packed == kSilenced)) on = false;   // (the song's end silences the synth)
    return on;
}
bool sounds_on(Recorder& out, int key)
{
    std::lock_guard<std::mutex> lock(out.m);
    bool on = false;
    for (const Sent& s : out.sent) {
        if (s.is_long) continue;
        if (s.packed == pk(0x9F, key, 90)) on = true;
        else if (s.packed == kSilenced || s.packed == pk(0x8F, key, 0)) on = false;
    }
    return on;
}

// Keys: 100 pressed before the Pause and released in it, 101 pressed and released in it, 102 pressed in it and released after Play,
// 103 pressed before it and released after Play. The Pause is tried at 24 places round the song's end, in every mode.
void test_kept_pause_round_the_end(int onlyMode, int onlyStep)
{
    app::set_live_skips_queue(false);
    const ProcessingMode modes[] = { ProcessingMode::Queue, ProcessingMode::Drop, ProcessingMode::PerNoteIntervalGate, ProcessingMode::DelayedNoteOff,
        ProcessingMode::NoteAttackLimit, ProcessingMode::OutputRateLimit };
    int pausedRuns = 0;
    for (int m = 0; m < 6; ++m)
        for (int step = 0; step < 24; ++step) {
            if (onlyMode >= 0 && (m != onlyMode || step != onlyStep)) continue;
            const std::string tag = "Kept Pause, mode " + std::to_string(m) + ", at " + std::to_string(600 + step * 50) + " ms: ";
            auto services = std::make_shared<lockstep::LockStepEngineServices>();
            auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
            engine::PlaybackEngine song_engine{ song_services };
            auto live_out = std::make_shared<MarkingRecorder>(services.get());
            auto song_out = std::make_shared<MarkingRecorder>(song_services.get());
            app::LiveInputSession::Environment env;
            env.services = services;
            std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
            const auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
            const auto key = [&](uint32_t packed) { services->command([&] { session->on_short_message(0, packed); }); };
            song_engine.set_preserve_playback_queue_on_pause_seek(true);
            if (m == 4 || m == 5) song_engine.set_service_configuration(ServiceDurationMode::EventsPerSecond, 1, 31250, 12);
            else song_engine.set_service_configuration(ServiceDurationMode::ProcessingTime, m < 2 ? 60000 : 150000, 31250, 0);
            bool ok = false;
            std::string error;
            services->command([&] { ok = session->start(live_out, modes[m], song_engine, {}, error); });
            engine::EngineError e;
            song_services->command([&] { e = song_engine.start(shared_test_song(8), song_out, modes[m], 0, false, false); });
            check(ok && e.ok(), tag + "MIDI In and the song start");
            const int64_t at = 600000 + step * 50000;
            until(at - 20000);
            key(pk(0x9F, 100, 90)); key(pk(0x9F, 103, 90));
            until(at);
            song_services->command([&] { e = song_engine.pause(); });
            const bool paused = song_engine.state() == engine::PlaybackState::Paused;
            if (paused) ++pausedRuns;
            until(at + 100000);
            const size_t inPause = song_out->count();
            key(pk(0x8F, 100, 0)); key(pk(0x9F, 101, 90)); key(pk(0x9F, 102, 90));
            until(at + 200000);
            key(pk(0x8F, 101, 0));
            until(at + 500000);
            if (paused) check(song_out->count() == inPause, tag + "nothing goes out of the song's queue during the Pause");
            check(presses(*live_out, 101) == 1 || !paused, tag + "a key pressed during the Pause sounds in it");
            song_services->command([&] { if (paused) song_engine.resume(); });
            until(at + 700000);
            key(pk(0x8F, 102, 0)); key(pk(0x8F, 103, 0));
            until(at + 9000000);
            for (int k = 100; k < 104; ++k) {
                const int n = presses(*live_out, k) + presses(*song_out, k);
                const bool mayDrop = m == 1 || m >= 4 || m == 2 || m == 3;   // these modes leave notes out
                check(n == 1 || (mayDrop && n == 0), tag + "key " + std::to_string(k) + " sounds once (" + std::to_string(n) + ")");
                check(!sounds_on_either(*live_out, *song_out, k), tag + "key " + std::to_string(k) + " ends");
            }
            if (onlyMode >= 0)
                for (Recorder* o : { static_cast<Recorder*>(song_out.get()), static_cast<Recorder*>(live_out.get()) })
                    for (const Sent& s : o->sent)
                        if ((s.packed & 0x0Fu) == 0x0Fu) std::printf("  %s %8lld  %06x\n", o == song_out.get() ? "song" : "own ", static_cast<long long>(s.time), s.packed);
            services->command([&] { session->stop(); });
            song_services->command([&] { song_engine.stop(); });
            session.reset();
        }
    if (onlyMode < 0) check(pausedRuns >= 40, "the Pause came while the song's queue was still there in " + std::to_string(pausedRuns) + " of 144 runs");
    app::set_live_skips_queue(true);
}

// ------------------------------------------------ 4. an output whose reset takes long (real time)

class SlowResetOutput : public Recorder {
public:
    SlowResetOutput() : Recorder(nullptr) { opened = false; }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (gone.load()) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "No MIDI output is open.");
        if (inside.load()) ++sent_inside;
        std::lock_guard<std::mutex> lock(m);
        sent.push_back({ ms(), packed, {}, false });
        return {};
    }
    platform::OutputStatus reset() override
    {
        const int seconds = slow.exchange(0);
        inside = seconds != 0;
        for (int i = 0; i < seconds * 100; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        inside = false;
        if (seconds != 0) { ended = ms(); if (gives_up) { gone = true; return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "made up: gave up"); } }
        return seconds != 0 ? send_short(kSilenced) : platform::OutputStatus();
    }
    static int64_t ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    std::atomic<int> slow{ 0 }, sent_inside{ 0 };
    std::atomic<bool> inside{ false }, gone{ false };
    std::atomic<int64_t> ended{ 0 };
    bool gives_up = false;
};

bool write_song(const std::string& path)   // ten minutes, a note every half second
{
    std::string t;
    for (int i = 0; i < 1200; ++i) t += std::string("\0\x90\x3C\x64\x60\x80\x3C\0", 8);
    t += std::string("\0\xFF\x2F\0", 4);
    std::string f("MThd\0\0\0\6\0\0\0\1\0\x60MTrk\0\0", 20);
    f += static_cast<char>(t.size() >> 8); f += static_cast<char>(t.size() & 0xFF); f += t;
    FILE* out = std::fopen(path.c_str(), "wb");
    if (!out) return false;
    const bool ok = std::fwrite(f.data(), 1, f.size(), out) == f.size();
    return std::fclose(out) == 0 && ok;
}

// play = keys only; off = MIDI In turned off in the middle of the reset; load = another song opened in it;
// loadplain = the same with MIDI In off from the start (what the window does without it)
int test_slow_reset(int seconds, bool gives_up, bool off, const std::string& folder);

int test_load_in_reset(int seconds, bool midiIn, const std::string& folder)
{
    const std::string base = folder + "/revcore29_" + std::to_string(seconds) + (midiIn ? "i" : "p"), first = base + "a.mid", second = base + "b.mid";
    if (!write_song(first) || !write_song(second)) { std::printf("ERROR cannot write %s\n", first.c_str()); return 2; }
    win32::Win32FileSystem files;
    auto out = std::make_shared<SlowResetOutput>();
    std::vector<FakeInputDevice*> inputs;
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Made up"; return d; };
    env.create_winmm = [out] { return std::shared_ptr<platform::MidiOutput>(out); };
    env.list_inputs = [] { std::vector<platform::InputDeviceInfo> d(1); d[0].device_id = 7; d[0].name = "Fake keyboard"; return d; };
    env.create_input = [&inputs] { inputs.push_back(new FakeInputDevice()); return std::unique_ptr<platform::MidiInput>(inputs.back()); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.wake_ui = [] {};
    app::PlayerController c(env);
    const std::string tag = std::string("another song in a ") + std::to_string(seconds) + " s reset, MIDI In " + (midiIn ? "on: " : "off: ");
    int64_t longest = 0;
    const auto timed = [&](const std::function<void()>& f) { const int64_t a = SlowResetOutput::ms(); f(); longest = std::max(longest, SlowResetOutput::ms() - a); };
    const auto pump = [&](int ms, const std::function<bool()>& until) {
        const int64_t end = SlowResetOutput::ms() + ms;
        while (SlowResetOutput::ms() < end) { timed([&] { c.pump(); c.refresh(); }); if (until()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        return false;
    };
    const auto never = [] { return false; };
    c.open_file(first);
    pump(10000, [&] { return c.has_song(); });
    c.select_output(1);
    if (midiIn) { c.refresh_live_inputs(); c.toggle_live_input_device(0); c.set_live_input_on(true); }
    c.play_clicked();
    if (!pump(10000, [&] { return count_packed(*out, pk(0x90, 60, 100)) > 0; }) || (midiIn && (inputs.empty() || inputs[0]->sink == nullptr))) {
        std::printf("ERROR %sthe song or MIDI In did not start\n", tag.c_str()); return 2; }
    out->slow = seconds;
    c.stop_clicked();
    pump(1000, never);
    check(out->inside.load(), tag + "the reset is running");
    if (midiIn) inputs[0]->sink->on_short_message(0, pk(0x9F, 100, 90));
    longest = 0;
    const int64_t asked = SlowResetOutput::ms();
    timed([&] { c.open_file(second); });
    const int64_t opening = longest;
    const auto loaded = [&] { return !c.loading() && c.has_song() && c.song_path().find("b.mid") != std::string::npos; };
    const bool there = pump(seconds * 1000 + 8000, loaded);
    const int64_t ready = SlowResetOutput::ms() - asked;
    const int64_t reset_left = out->ended.load() == 0 ? -1 : out->ended.load() - asked;
    std::printf("  %sopening took %lld ms, the longest wait of the window %lld ms; the song was there after %lld ms, the reset ended after %lld ms\n", tag.c_str(),
        static_cast<long long>(opening), static_cast<long long>(longest), static_cast<long long>(ready), static_cast<long long>(reset_left));
    check(there, tag + "the other song is loaded");
    pump(seconds * 1000 + 5000, [&] { return out->ended.load() != 0; });
    check(longest < 1500, tag + "the window answers all the time (longest " + std::to_string(longest) + " ms)");
    check(out->sent_inside.load() == 0, tag + "nothing reaches the synth in the middle of its reset");
    size_t before; { std::lock_guard<std::mutex> lock(out->m); before = out->sent.size(); }
    const auto say = [&](const char* when) { for (const app::UiMessage& m : c.take_messages()) std::printf("  %s%s: message: %s\n", tag.c_str(), when, m.text.c_str()); };
    const auto sounds = [&] { std::lock_guard<std::mutex> lock(out->m); for (size_t i = before; i < out->sent.size(); ++i) if (out->sent[i].packed == pk(0x90, 60, 100)) return true; return false; };
    say("before Play");
    pump(1000, never);   // pressed at the reset's very end, Play answers "Press Play again in a moment"
    c.play_clicked();
    const bool plays = pump(5000, sounds);
    say("after Play");
    if (!plays) {
        std::printf("  %sstate %d, output status: %s\n", tag.c_str(), static_cast<int>(c.engine().snapshot().state), c.live_input_status_text().c_str());
        c.play_clicked();
        std::printf("  %sa second Play %s\n", tag.c_str(), pump(5000, sounds) ? "plays" : "does not play either");
        say("after the second Play");
    }
    check(plays, tag + "the other song plays afterwards");
    c.shutdown();
    std::remove(first.c_str()); std::remove(second.c_str());
    return 0;
}

int test_slow_reset(int seconds, bool gives_up, bool off, const std::string& folder)
{
    const std::string song = folder + "/revcore26_" + std::to_string(seconds) + (gives_up ? "g" : "") + (off ? "o" : "") + ".mid";
    if (!write_song(song)) { std::printf("ERROR cannot write %s\n", song.c_str()); return 2; }
    win32::Win32FileSystem files;
    auto out = std::make_shared<SlowResetOutput>();
    out->gives_up = gives_up;
    std::vector<FakeInputDevice*> inputs;
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Made up"; return d; };
    env.create_winmm = [out] { return std::shared_ptr<platform::MidiOutput>(out); };
    env.list_inputs = [] { std::vector<platform::InputDeviceInfo> d(1); d[0].device_id = 7; d[0].name = "Fake keyboard"; return d; };
    env.create_input = [&inputs] { inputs.push_back(new FakeInputDevice()); return std::unique_ptr<platform::MidiInput>(inputs.back()); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.wake_ui = [] {};
    app::PlayerController c(env);
    const std::string tag = std::to_string(seconds) + " s reset" + (gives_up ? ", then given up" : "") + (off ? ", MIDI In off in it" : "") + ": ";
    int64_t longest = 0;
    const auto timed = [&](const std::function<void()>& f) { const int64_t a = SlowResetOutput::ms(); f(); longest = std::max(longest, SlowResetOutput::ms() - a); };
    const auto pump = [&](int ms, const std::function<bool()>& until) {
        const int64_t end = SlowResetOutput::ms() + ms;
        while (SlowResetOutput::ms() < end) { timed([&] { c.pump(); c.refresh(); }); if (until()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        return false;
    };
    const auto never = [] { return false; };
    c.open_file(song);
    pump(10000, [&] { return c.has_song(); });
    c.select_output(1);
    c.refresh_live_inputs(); c.toggle_live_input_device(0); c.set_live_input_on(true);
    c.play_clicked();
    if (!pump(10000, [&] { return count_packed(*out, pk(0x90, 60, 100)) > 0; }) || inputs.empty() || inputs[0]->sink == nullptr) {
        std::printf("ERROR %sthe song or MIDI In did not start\n", tag.c_str()); return 2; }
    platform::MidiInputSink* keys = inputs[0]->sink;
    keys->on_short_message(0, pk(0x9F, 99, 90));   // held when Stop comes
    pump(200, never);
    longest = 0;
    out->slow = seconds;
    timed([&] { c.stop_clicked(); });
    pump(1000, never);
    check(out->inside.load(), tag + "the reset is running");
    keys->on_short_message(0, pk(0x9F, 100, 90));
    pump(500, never);
    keys->on_short_message(0, pk(0x8F, 100, 0));
    keys->on_short_message(0, pk(0x9F, 101, 90));
    if (off) {
        pump(500, never);
        int64_t before = longest; longest = 0;
        timed([&] { c.set_live_input_on(false); });
        std::printf("  %sturning MIDI In off took %lld ms\n", tag.c_str(), static_cast<long long>(longest));
        check(longest < 1500, tag + "the window answers while MIDI In is turned off (" + std::to_string(longest) + " ms)");
        longest = before;
    }
    pump(seconds * 1000 + 5000, [&] { return out->ended.load() != 0; });
    pump(700, never);
    if (!off) { keys->on_short_message(0, pk(0x8F, 101, 0)); keys->on_short_message(0, pk(0x8F, 99, 0)); keys->on_short_message(0, pk(0x9F, 102, 90)); keys->on_short_message(0, pk(0x8F, 102, 0)); }
    pump(1500, never);
    check(out->sent_inside.load() == 0, tag + "nothing reaches the synth in the middle of its reset");
    for (int k = 99; k <= 102; ++k) {
        std::string at;
        { std::lock_guard<std::mutex> lock(out->m); for (const Sent& s : out->sent) if ((s.packed & 0xFF00u) == static_cast<uint32_t>(k) << 8) at += (s.packed & 0x10u ? " on " : " off ") + std::to_string(s.time - out->ended.load()); }
        std::printf("  %skey %d (ms from the reset's end):%s\n", tag.c_str(), k, at.c_str());
        if (!gives_up) check(!sounds_on(*out, k), tag + "key " + std::to_string(k) + " does not go on sounding");
        if (!off && !gives_up) check(presses(*out, k) == 1, tag + "key " + std::to_string(k) + " is played once");
    }
    std::printf("  %slongest wait of the window %lld ms; %s; status: %s\n", tag.c_str(), static_cast<long long>(longest), c.view().live_input_text.c_str(), c.live_input_status_text().substr(0, 160).c_str());
    check(longest < 1500, tag + "the window answers all the time (longest " + std::to_string(longest) + " ms)");
    c.shutdown();
    std::remove(song.c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv)   // limits | pause [mode step] | reset <seconds> <play|off|giveup|load|loadplain> <folder for the song>
{
    app::set_live_skips_queue(true);
    const std::string part = argc > 1 ? argv[1] : "";
    int bad = 0;
    if (part == "limits") { test_changed_limits(); test_changed_rate(); test_drag_restarts_once(); test_refused_choice_does_not_silence(); }
    else if (part == "pause") test_kept_pause_round_the_end(argc == 4 ? std::atoi(argv[2]) : -1, argc == 4 ? std::atoi(argv[3]) : -1);
    else if (part == "reset" && argc == 5 && std::atoi(argv[2]) > 0 && (!std::strcmp(argv[3], "play") || !std::strcmp(argv[3], "off") || !std::strcmp(argv[3], "giveup") || !std::strcmp(argv[3], "load") || !std::strcmp(argv[3], "loadplain")))
        bad = !std::strncmp(argv[3], "load", 4) ? test_load_in_reset(std::atoi(argv[2]), !std::strcmp(argv[3], "load"), argv[4]) : test_slow_reset(std::atoi(argv[2]), !std::strcmp(argv[3], "giveup"), !std::strcmp(argv[3], "off"), argv[4]);
    else { std::printf("ERROR usage: limits | pause | reset <seconds> <play|off|giveup|load|loadplain> <folder>\n"); return 2; }
    if (bad) return bad;
    std::printf("%d checks, %d failures\n%s\n", g_checks, g_failures, g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
