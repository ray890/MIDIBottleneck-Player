// Tests of the main window's behaviour layer (app::PlayerController): the Rate model
// state machine, queue/overflow settings, play preconditions, load orchestration and
// transport on the None output. No device is opened and no provider is loaded: the
// WinMM and KDMAPI slots are filled with recording outputs.
//
// Usage: midibn-app-tests [fixtureDirectory]   (default: v2\harness\fixtures)
#include "midibn/app/analysis_cache.h"
#include "midibn/app/common_values.h"
#include "midibn/app/player_controller.h"
#include "midibn/app/synth_brief.h"
#include "midibn/late_now.h"
#include "midibn/app/ui_mappings.h"
#include "midibn/null_output.h"
#include "midibn/zip_archive.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <iterator>
#include <vector>

using namespace midibn;
using namespace midibn::app;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

// (project decision of 12-13 item 1): the text of the Statistics group's synth rows.
void test_synth_brief()
{
    using namespace midibn::app;
    SynthBriefInput in;
    in.open = true; in.render_now_percent = 12.4; in.render_worst_percent = 40;
    in.voices = 1234; in.voice_limit = 65535; in.event_fill = 5; in.event_size = 20; in.queue_fill_percent = 3.2;
    in.timed_events = true;
    SynthBrief b = make_synth_brief(in);
    check(b.shown && b.caption[0] == "Render time" && b.caption[1] == "Voices" && b.caption[2] == "Queue fill" && b.caption[3] == "Lateness", "synth brief captions");
    check(b.value[0] == "12 %" && b.value[1] == "1,234 / 65,535", "synth brief render and voices: " + b.value[0] + " | " + b.value[1]);
    check(b.value[2] == "Events 25 %, Synth 3 %" && b.value[3] == "0 ms", "synth brief queue and late: " + b.value[2] + " | " + b.value[3]);
    check(!b.problem[0] && !b.problem[1] && !b.problem[2] && !b.problem[3], "synth brief: no problem when all is well");
    in.render_worst_percent = 100; in.late_now_ms = 3.2; in.late_max_ms = 12.34;
    b = make_synth_brief(in);
    check(b.problem[0] && b.problem[3] && b.value[3] == "3.2 ms (worst 12.3 ms)", "synth brief problems: " + b.value[3]);
    in.timed_events = false;
    check(make_synth_brief(in).value[3] == "not timed", "synth brief untimed");
    in.open = false;
    b = make_synth_brief(in);
    check(b.shown && b.value[0] == "-" && b.value[3] == "-" && !b.problem[0], "synth brief closed");
    check(!SynthBrief().shown && SynthBrief() == SynthBrief() && !(b == SynthBrief()), "synth brief default is hidden and compares");
    check(synth_brief_count(0) == "0" && synth_brief_count(999) == "999" && synth_brief_count(1000) == "1,000" && synth_brief_count(100000) == "100,000", "synth brief thousands");
    SynthBrief c = make_companion_brief(true, 7.6, 42, 0);
    check(c.shown && c.caption[2] == "Lost in the sending programs" && c.caption[3].empty() && c.value[0] == "8 %" && c.value[1] == "42" && c.value[2] == "0" && !c.problem[2], "companion brief");
    c = make_companion_brief(true, 120, 1, 5000);
    check(c.problem[0] && c.problem[2] && c.value[2] == "5,000", "companion brief losses are a problem");
    c = make_companion_brief(false, 0, 0, 0);
    check(c.shown && c.value[0] == "-" && c.value[2] == "-", "companion brief while the app is not running");
    SynthBrief f = make_fm_brief(true, 37, 12, 64, 1500, 0);   // the built-in FM synth
    check(f.shown && f.caption[2] == "Queued" && f.value[0] == "37 %" && f.value[1] == "12 / 64" && f.value[2] == "1,500" && f.value[3] == "0" && !f.problem[0] && !f.problem[3], "fm brief");
    f = make_fm_brief(true, 104, 1, 16, 0, 3);
    check(f.problem[0] && f.problem[3] && f.value[3] == "3", "fm brief overload and late messages are problems");
    set_brief_lateness(f, 0, 0);
    check(f.caption[3] == "Lateness" && f.value[3] == "0 ms" && !f.problem[3], "lateness on time");
    set_brief_lateness(f, 3.12, 45);
    check(f.value[3] == "3.1 ms (worst 45.0 ms)" && f.problem[3], "lateness now and worst: " + f.value[3]);
    set_brief_lateness(f, 45, 0);
    check(f.value[3] == "45.0 ms (worst 45.0 ms)", "lateness: the worst is never below the present one: " + f.value[3]);
    set_brief_lateness(f, 0, 45);
    check(f.value[3] == "0 ms (worst 45.0 ms)" && !f.problem[3], "lateness: on time again: " + f.value[3]);
    {   // the worst of about the last half second
        midibn::LateNow w;
        for (int i = 0; i < 100; ++i) w.block(5000, 0);
        const bool onTime = w.us() == 0;
        w.block(5000, 30000); w.block(5000, 0);
        const bool seen = w.us() == 30000;
        for (int i = 0; i < 40; ++i) w.block(5000, 0);   // 0.2 s later
        const bool kept = w.us() == 30000;
        for (int i = 0; i < 62; ++i) w.block(5000, 0);   // over 0.5 s after it
        const bool gone = w.us() == 0;
        for (int i = 0; i < 200; ++i) w.block(5000, 1000 * i);   // a backlog that stays grows with its age
        check(onTime && seen && kept && gone && w.us() == 199000, "lateness now: 0 on time, shown, kept 0.2 s, gone after 0.5 s, a stuck backlog grows");
        w.clear();   // the statistics start again
        const bool atOnce = w.us() == 0;
        w.block(5000, 0);
        const bool stays = w.us() == 0;
        w.block(5000, 7000);
        check(atOnce && stays && w.us() == 7000, "lateness now: a restart of the statistics forgets what was late before, and new lateness shows");
    }
    f = make_fm_brief(false, 0, 0, 0, 0, 0);
    check(f.shown && f.value[0] == "-" && f.value[3] == "-", "fm brief while the synth is closed");
}

// waits (at most 30 s) until done() is true. Used to wait for the very thing the next check asserts.
static bool wait_until(const std::function<bool()>& done)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (!done()) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(30)) return done();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

// a recording output whose record can be read while the playback thread writes to it (RecordingMidiOutput's
// own messages are read only after Stop). seen() is a copy kept under a mutex.
class WatchedOutput : public platform::RecordingMidiOutput {
public:
    std::vector<platform::RecordedMessage> seen() const { std::lock_guard<std::mutex> lock(seen_mutex_); return seen_; }
    size_t count() const { std::lock_guard<std::mutex> lock(seen_mutex_); return seen_.size(); }
    void clear_all() { std::lock_guard<std::mutex> lock(seen_mutex_); messages.clear(); seen_.clear(); }
    platform::OutputStatus send_short(uint32_t p) override { return record([&] { return platform::RecordingMidiOutput::send_short(p); }); }
    platform::OutputStatus send_long(const midibn::output::SystemExclusiveEvent& e) override { return record([&] { return platform::RecordingMidiOutput::send_long(e); }); }
    platform::OutputStatus reset() override { return record([&] { return platform::RecordingMidiOutput::reset(); }); }
    platform::OutputStatus panic() override { return record([&] { return platform::RecordingMidiOutput::panic(); }); }
    // How many short messages from index `from` have this status and first data byte (and second, unless d2 < 0).
    int shorts(int status, int d1, int d2 = -1, size_t from = 0) const
    {
        const std::vector<platform::RecordedMessage> m = seen();
        int n = 0;
        for (size_t i = from; i < m.size(); ++i) {
            const uint32_t p = m[i].packed;
            if (m[i].kind != platform::RecordedMessage::Short || (p & 0xFF) != static_cast<uint32_t>(status) || ((p >> 8) & 0xFF) != static_cast<uint32_t>(d1)) continue;
            if (d2 >= 0 && ((p >> 16) & 0xFF) != static_cast<uint32_t>(d2)) continue;
            ++n;
        }
        return n;
    }
    // The highest velocity of a note-on from index `from`; 0 = none.
    int top_note_on(size_t from = 0) const
    {
        const std::vector<platform::RecordedMessage> m = seen();
        int top = 0;
        for (size_t i = from; i < m.size(); ++i) {
            const uint32_t p = m[i].packed;
            if (m[i].kind == platform::RecordedMessage::Short && (p & 0xF0) == 0x90 && static_cast<int>((p >> 16) & 0x7F) > top) top = static_cast<int>((p >> 16) & 0x7F);
        }
        return top;
    }
private:
    template <class F> platform::OutputStatus record(F&& call)
    {
        std::lock_guard<std::mutex> lock(seen_mutex_);
        const size_t before = messages.size();
        platform::OutputStatus status = call();
        for (size_t i = before; i < messages.size(); ++i) seen_.push_back(messages[i]);
        return status;
    }
    mutable std::mutex seen_mutex_;
    std::vector<platform::RecordedMessage> seen_;
};
static bool wait_note_on(const std::shared_ptr<WatchedOutput>& o, size_t from = 0, int velocity = 1)
{
    return wait_until([&] { return o->top_note_on(from) >= velocity; });
}

// A recording output that stands in for the direct WinMM output (DD-085): it can refuse to open, like an unsupported device.
class FakeDirectOutput : public WatchedOutput {
public:
    bool refuse = false;
    int opens = 0;
    int closes = 0;
    // DD-094: a send that stays inside the "driver" while block_sends is set (a synthesizer whose queue stays full)
    std::atomic<bool> block_sends{ false };
    std::atomic<int> blocked{ 0 };
    std::atomic<bool> stopped_answering{ false };   // DD-094: a reset or close of the "driver" did not return in time
    bool driver_stopped_answering() const override { return stopped_answering.load(); }
    platform::OutputStatus open(uint32_t id) override
    {
        ++opens;
        if (refuse) return platform::OutputStatus::failure(platform::OutputErrorKind::NotSupported, "no installed MIDI driver reports this device");
        return WatchedOutput::open(id);
    }
    platform::OutputStatus close() override
    {
        ++closes;
        return WatchedOutput::close();
    }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (block_sends.load()) {
            blocked.store(1);
            while (block_sends.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return WatchedOutput::send_short(packed);
    }
    std::string path_description() const override { return "Direct WinMM driver access: Fake.dll (tested driver)"; }
};

// an output whose open() takes long (a KDMAPI provider loading its SoundFont).
class SlowOpenOutput : public WatchedOutput {
public:
    std::atomic<int> open_delay_ms{ 0 };
    std::atomic<bool> fail_open{ false };
    std::atomic<int> opens{ 0 };
    std::thread::id window_thread = std::this_thread::get_id();
    std::atomic<bool> opened_off_window{ false };
    std::atomic<bool> hold{ false };   // a held open lasts until the test lets it go (at most 20 s)
    bool open_may_block() const override { return true; }
    platform::OutputStatus open(uint32_t id) override
    {
        ++opens;
        opened_off_window.store(std::this_thread::get_id() != window_thread);
        std::this_thread::sleep_for(std::chrono::milliseconds(open_delay_ms.load()));
        for (int i = 0; i < 4000 && hold.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (fail_open.load()) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The fake synth refused to open.");
        return WatchedOutput::open(id);
    }
};
std::shared_ptr<WatchedOutput> g_fixture_winmm;   // test: the WinMM output of the next Fixture

// a KDMAPI provider whose reset takes long (SnappySynth reloads its SoundFont in each reset) and that counts any
// call made into it while that reset runs (m2-after-ss: KDMAPI off while playing closed it during the engine's background
// reset, and the player crashed).
class SlowResetProvider : public WatchedOutput {
public:
    std::atomic<int> reset_ms{ 0 };
    std::atomic<bool> in_reset{ false };
    std::atomic<int> calls_during_reset{ 0 }, closes{ 0 }, opens{ 0 }, resets{ 0 }, sends{ 0 };
    std::atomic<bool> hold{ false };   // a held reset lasts until the test lets it go (at most 20 s)
    std::atomic<int> close_ms{ 0 };   // a close that takes this long (SnappySynth's own close)
    bool open_may_block() const override { return true; }
    platform::OutputStatus open(uint32_t id) override { note(); ++opens; return WatchedOutput::open(id); }
    platform::OutputStatus close() override {
        note();
        const int ms = close_ms.load();
        if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        ++closes;
        return WatchedOutput::close();
    }
    platform::OutputStatus panic() override { note(); return WatchedOutput::panic(); }
    platform::OutputStatus send_short(uint32_t p) override { note(); ++sends; return WatchedOutput::send_short(p); }
    platform::OutputStatus reset() override
    {
        note(); ++resets;
        const int ms = reset_ms.exchange(0);
        if (ms > 0 || hold.load()) {
            in_reset.store(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            const auto h0 = std::chrono::steady_clock::now();
            while (hold.load() && std::chrono::steady_clock::now() - h0 < std::chrono::seconds(20)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            in_reset.store(false);
        }
        return WatchedOutput::reset();
    }
private:
    void note() { if (in_reset.load()) ++calls_during_reset; }
};
std::shared_ptr<WatchedOutput> g_fixture_kdmapi;   // test: the KDMAPI output of the next Fixture

// (revcore2's first suspicion): the playing thread cannot be started. The output that Play opened is still the
// player's: choosing another output closes it, as after a Play that worked.
class NoPlayingThreadServices : public win32::Win32EngineServices {
public:
    std::atomic<bool> refuse{ false };
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority, const char* name,
        platform::PlatformError& error) override
    {
        if (refuse.load() && std::string(name) == "MIDI bottleneck scheduler") { error.message = "The test refuses this thread."; return nullptr; }
        return win32::Win32EngineServices::start_thread(std::move(body), priority, name, error);
    }
};
std::shared_ptr<platform::EngineServices> g_fixture_services;   // the services of the next Fixture

struct Fixture {
    win32::Win32FileSystem files;
    std::shared_ptr<FakeDirectOutput> direct = std::make_shared<FakeDirectOutput>();
    std::shared_ptr<WatchedOutput> winmm = g_fixture_winmm ? g_fixture_winmm : std::make_shared<WatchedOutput>();
    std::shared_ptr<WatchedOutput> kdmapi = g_fixture_kdmapi ? g_fixture_kdmapi : std::make_shared<WatchedOutput>();
    std::unique_ptr<PlayerController> controller;
    std::atomic<int> wakes{ 0 };

    explicit Fixture(std::function<DirectProbeResult(uint32_t)> probe = nullptr, bool withMapper = false, const RememberedSettings* initial = nullptr)
    {
        PlayerEnvironment env;
        env.services = g_fixture_services ? g_fixture_services : std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.probe_direct = probe;
        env.list_devices = [withMapper] {
            std::vector<platform::OutputDeviceInfo> devices(2);
            devices[0].device_id = 0; devices[0].name = "Fake device A";
            devices[1].device_id = 1; devices[1].name = "Fake device B";
            if (withMapper) { devices.resize(3); devices[2].device_id = 0xFFFFFFFFu; devices[2].name = "Fake MIDI Mapper"; }
            return devices;
        };
        env.create_winmm = [this] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        env.create_kdmapi = [this] { return std::shared_ptr<platform::MidiOutput>(kdmapi); };
        env.create_winmm_direct = [this] { return std::shared_ptr<platform::MidiOutput>(direct); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [this] { ++wakes; };
        if (initial) { env.has_initial_settings = true; env.initial_settings = *initial; }
        controller.reset(new PlayerController(env));
        // with the 2 s of the program, a restart on a busy PC gave up because the playing thread had not been run at all
        controller->engine().set_worker_stop_timeout_milliseconds(30000);
    }
    const PlayerView& v() { return controller->view(); }
    bool wait_loaded(int ms)
    {
        for (int i = 0; i < ms / 5; ++i) {
            controller->pump();
            if (controller->has_song() || !controller->loading()) return controller->has_song();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }
};

void test_initial_state()
{
    Fixture f;
    const PlayerView& v = f.v();
    check(v.output_items.size() == 3 && v.output_items[0] == "None" && v.output_items[1] == "Fake device A", "output list: None then the devices");
    check(v.output_selected == 1, "default output is the first real device");
    check(v.rate_choice == RateModelChoice::None, "Rate model starts at None");
    check(!v.processing_value.visible && v.service_value_label.empty(), "no rate value shown while Rate model is None");
    check(!v.play_enabled, "Play disabled before a file is loaded");
    check(v.queue_value.value == 2000 && v.queue_value.minimum == 1 && v.queue_value.maximum == 1000000, "queue limit 2000 in 1..1,000,000");
    check(!v.queue_check_checked && !v.queue_value.enabled && !v.overflow_enabled, "queue value and overflow disabled while the limit is off");
    // DD-025: complete-note choices first, then the single-event choices; the default policy is still Drop newest events.
    check(v.overflow_items.size() == 6 && v.overflow_items[0] == "Drop incoming complete notes" &&
        v.overflow_items[1] == "Drop oldest complete note" && v.overflow_items[2] == "Drop newest events" &&
        v.overflow_items[3] == "Drop oldest events" && v.overflow_items[4] == "Clear buffer and jump to realtime" &&
        v.overflow_items[5] == "Drop background notes", "six overflow choices in the DD-025 order");
    check(v.overflow_selected == 2 && f.controller->engine().overflow_policy() == engine::OverflowPolicy::DropNewest,
        "default overflow choice is Drop newest events");
    check(v.menu.chase_checked && !v.menu.preserve_checked && !v.menu.output_paced_checked, "menu defaults: chase on, others off");
    check(v.state_text == "Stopped", "state Stopped");
    check(v.statistics.values[0] == "00:00.000 / 00:00.000", "timeline statistic at zero");
}

void test_rate_models()
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.select_rate_choice(RateModelChoice::ProcessingTime);
    {
        const PlayerView& v = f.v();
        check(v.processing_value.visible && v.service_value_label == "Processing time per event:" && v.service_unit == "ms" && v.processing_value.decimals == 3 && v.processing_value.common_box == static_cast<int>(CommonBox::ProcessingMilliseconds), "Processing time labels (milliseconds box)");
        int64_t us = 0;
        check(common_value_us_as_ms3_text(100) == "0.100" && common_value_us_as_ms3_text(4163) == "4.163" && common_value_us_as_ms3_text(2000) == "2.000", "ms text has three decimals");
        check(common_value_ms_text_to_us("4.163", us) && us == 4163 && common_value_ms_text_to_us("2", us) && us == 2000 && common_value_ms_text_to_us("0.1 ms", us) && us == 100 &&
              common_value_ms_text_to_us("0.0005", us) && us == 1 && !common_value_ms_text_to_us("abc", us) && !common_value_ms_text_to_us("", us), "ms text parses decimals, rounded to whole us");
        check(v.processing_value.value == 100 && v.slider_value == microseconds_to_slider(100), "Processing time value 100 and matching slider");
        check(v.processing_value.enabled && v.slider_enabled, "Processing time controls enabled");
        check(c.engine().simulate_slowdown(), "Processing time simulates slowdown");
    }
    c.select_rate_choice(RateModelChoice::MidiBitrate);
    {
        const PlayerView& v = f.v();
        check(v.service_value_label == "MIDI bitrate:" && v.service_unit == "bit/s" && v.din_visible, "Bitrate labels and DIN button");
        check(v.processing_value.value == c.engine().midi_bitrate(), "bitrate value follows the engine");
        c.din_preset();
        check(f.v().processing_value.value == 31250, "5-pin DIN sets 31,250");
        c.set_processing_value(500000);
        check(c.engine().midi_bitrate() == 500000 && f.v().slider_value == bitrate_to_slider(500000), "typing a bitrate updates engine and slider");
    }
    c.select_rate_choice(RateModelChoice::EventsPerSecond);
    {
        const PlayerView& v = f.v();
        check(v.service_value_label == "Events/sec:" && v.processing_value.value == 10000 && !v.din_visible, "Events/sec labels and remembered 10,000");
        check(v.processing_value.common_default == 10000, "Events/sec marks 10,000 as its default in the list");
        c.set_slider(5000);
        check(f.v().processing_value.value == slider_to_event_rate(5000), "slider moves the events/sec value");
    }
    c.select_rate_choice(RateModelChoice::PerNoteIntervalGate);
    {
        const PlayerView& v = f.v();
        check(v.queue_check_text == "Interval polyphony limit:" && v.events_label == "note messages/interval", "interval gate relabels the queue limit");
        check(v.queue_value.maximum == 128 && !v.overflow_enabled, "interval limit 1..128, overflow not applicable");
        check(v.service_value_label == "Processing time per event:" && v.processing_value.value == 100, "gate interval remembered 100 us");
        check(!c.engine().simulate_slowdown(), "gates do not simulate slowdown");
    }
    c.select_rate_choice(RateModelChoice::DelayedNoteOff);
    check(f.v().service_value_label == "Minimum NoteOn duration:", "Delayed NoteOff label");
    c.select_rate_choice(RateModelChoice::NoteAttackLimit);
    check(f.v().service_value_label == "Note starts/sec:" && f.v().processing_value.value == 100, "Note start rate gate label and remembered 100");
    {   // the list for Note starts/sec has its own default, 100, listed and marked (the base list starts at 1,000)
        const NumericFieldView& p = f.v().processing_value;
        check(p.common_default == 100, "Note starts/sec marks 100 as its default");
        const std::vector<CommonEntry> list = common_values(static_cast<CommonBox>(p.common_box), p.minimum, p.maximum, p.common_default, p.value);
        check(!list.empty() && list.front().value == 100 && list.front().is_default && list.front().label == "100 (default)", "Note starts/sec list starts with 100 (default)");
    }
    c.select_rate_choice(RateModelChoice::OutputRateLimit);
    check(f.v().service_value_label == "Maximum output rate:" && f.v().processing_value.value == 10000, "Output rate gate label and remembered 10,000");
    check(f.v().processing_value.common_default == 10000, "Maximum output rate marks 10,000 as its default");
    c.select_rate_choice(RateModelChoice::None);
    {
        const PlayerView& v = f.v();
        check(!v.processing_value.visible && !c.engine().simulate_slowdown(), "back to None hides the value and stops slowdown");
        check(v.queue_check_text == "Queue length limit:", "queue limit label restored");
    }
}

void test_queue_settings()
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.set_queue_limit_checked(true);
    check(f.v().queue_value.enabled && f.v().overflow_enabled, "enabling the queue limit enables value and overflow");
    c.set_queue_value(500);
    check(c.engine().queue_length_limit() == 500, "queue limit reaches the engine");
    c.toggle_queue_age_limit();
    {
        const PlayerView& v = f.v();
        check(v.queue_check_text == "Queue waiting-time limit:" && v.events_label == "\xC2\xB5s", "age limit relabels the queue limit");
        check(v.overflow_items.size() == 3 && v.overflow_items[0] == "Clear buffer and jump to realtime" &&
            v.overflow_items[1] == "Drop oldest complete note (soft limit)" && v.overflow_items[2] == "Drop oldest events",
            "age mode overflow choices (Clear buffer first)");
        check(v.overflow_selected == 0 && c.engine().overflow_policy() == engine::OverflowPolicy::ClearBufferAndCatchUp,
            "age mode defaults to Clear buffer and jump to realtime");
    }
    // The choice is remembered by policy, not by position: pick Drop oldest events, leave and re-enter age mode.
    c.set_overflow_selection(2);
    check(c.engine().overflow_policy() == engine::OverflowPolicy::DropOldest, "age mode index 2 is Drop oldest events");
    c.toggle_queue_age_limit();
    check(c.engine().overflow_policy() == engine::OverflowPolicy::DropNewest, "event mode keeps its own remembered policy");
    c.toggle_queue_age_limit();
    {
        const PlayerView& v = f.v();
        check(v.overflow_selected == 2 && c.engine().overflow_policy() == engine::OverflowPolicy::DropOldest,
            "age mode restores Drop oldest events by policy");
        check(v.queue_value.value == 1000000 && v.queue_value.maximum == 1800000000, "age limit 1,000,000 us up to 30 minutes");
    }
    c.toggle_queue_age_limit();
    check(f.v().overflow_items.size() == 6 && f.v().queue_value.value == 500, "leaving age mode restores the event count 500");
}

void test_forward_queue_precondition(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    check(f.wait_loaded(10000), "fixture loads (forward-queue test)");
    c.toggle_apply_queue_limit_without_slowdown();
    c.set_queue_limit_checked(true);    // with Rate model None this switches to the last ordinary model
    check(c.engine().apply_queue_limit_without_slowdown() && f.v().rate_choice == RateModelChoice::ProcessingTime,
        "forward-only queue selects an ordinary Rate model");
    check(f.v().rate_forward_heading, "Rate model popup shows the forward-only heading");
    check(f.v().play_enabled, "Drop newest events is allowed without slowdown");
    c.set_overflow_selection(3);        // Drop oldest events cannot retract sent MIDI
    check(f.v().overflow_tooltip.find("cannot work, because it would take back MIDI already sent") != std::string::npos &&
        f.v().overflow_tooltip.find("needs a slowdown rate model") == std::string::npos,
        "the Overflow tooltip gives the engine's reason when the forward-only queue refuses the choice");
    check(f.v().overflow_tooltip.find("cannot work") != std::string::npos, "tooltip reason shown for Drop oldest events");
    c.set_overflow_selection(0);
    check(f.v().overflow_tooltip.find("cannot work") == std::string::npos, "no refusal reason on an allowed choice");
    c.set_overflow_selection(3);
    check(c.engine().overflow_policy() == engine::OverflowPolicy::DropOldest, "index 3 is Drop oldest events");
    check(!f.v().play_enabled && f.v().play_tooltip.find("This Overflow choice does not work with") != std::string::npos,
        "Drop oldest events without slowdown disables Play with an explanation");
    c.set_overflow_selection(0);        // Drop incoming complete notes is allowed without slowdown
    check(c.engine().overflow_policy() == engine::OverflowPolicy::DropIncomingCompleteNotes && f.v().play_enabled,
        "Drop incoming complete notes is allowed without slowdown");
    c.set_overflow_selection(2);
    check(c.engine().overflow_policy() == engine::OverflowPolicy::DropNewest && f.v().play_enabled, "Drop newest events enables Play again");
    // Without the forward-only option, a refused-in-forward-queue choice carries no refusal line (Rate model None or not).
    c.toggle_apply_queue_limit_without_slowdown();
    c.set_overflow_selection(3);
    check(f.v().overflow_tooltip.find("cannot work") == std::string::npos && f.v().overflow_tooltip.find("needs a slowdown") == std::string::npos,
        "no refusal line without Apply queue limit without slowdown");
    // The queue tick says why it is greyed while Note attack limit is chosen.
    c.select_rate_choice(RateModelChoice::NoteAttackLimit);
    check(!f.v().queue_check_enabled && f.v().queue_check_tooltip.find("Note attack limit or Output rate limit") != std::string::npos,
        "the queue tick names the attack/output rate limit as the reason it is greyed");
}

// a repaired file left with no events opens for its details; Play is greyed and says why.
void test_nothing_to_play(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "\\err-missing-track-chunk.mid");
    check(f.wait_loaded(10000), "nothing to play: the repaired file with no events opens");
    check(f.v().file_text == "err-missing-track-chunk.mid", "nothing to play: file name shown");
    check(f.v().file_info.find("Nothing to play: no notes or other events") != std::string::npos &&
        f.v().file_info.find("Loaded with repairs") != std::string::npos, "nothing to play: the information line says why");
    check(f.v().file_info.find("0 events") == std::string::npos && f.v().file_info.find("0:00") == std::string::npos &&
        f.v().file_info.rfind("Nothing to play: no notes or other events") == f.v().file_info.size() - 41,
        "nothing to play: zero figures dropped, reason last");
    check(!f.v().play_enabled && f.v().play_tooltip == "Nothing to play: this file has no notes or other events.",
        "nothing to play: Play greyed with its reason");
    c.take_messages();
    c.play_clicked();
    std::vector<UiMessage> messages = c.take_messages();
    check(messages.size() == 1 && messages[0].title == "Nothing to play", "nothing to play: Play (shortcut) explains");
    check(f.v().state_text != "Playing", "nothing to play: nothing starts");
}

// a small MIDI file stored inside a .zip opens through PlayerController like the plain file.
void test_open_zipped_midi(const std::string& fixtureDir)
{
    std::vector<unsigned char> mid;
    {
        std::ifstream in(fixtureDir + "/tempo-changes.mid", std::ios::binary);
        mid.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    check(!mid.empty(), "zip test: the fixture MIDI file is readable");
    const std::string name = "song-in-zip.mid";
    std::vector<unsigned char> z;
    auto put = [&z](uint64_t v, int n) { for (int i = 0; i < n; ++i) z.push_back((unsigned char)((v >> (8 * i)) & 0xFF)); };
    const uint32_t crc = midibn::zip::crc32_update(0, mid.data(), mid.size());
    put(0x04034b50, 4); put(10, 2); put(0, 2); put(0, 2); put(0, 2); put(0x21, 2);
    put(crc, 4); put(mid.size(), 4); put(mid.size(), 4); put(name.size(), 2); put(0, 2);
    z.insert(z.end(), name.begin(), name.end());
    z.insert(z.end(), mid.begin(), mid.end());
    const size_t cdStart = z.size();
    put(0x02014b50, 4); put(20, 2); put(10, 2); put(0, 2); put(0, 2); put(0, 2); put(0x21, 2);
    put(crc, 4); put(mid.size(), 4); put(mid.size(), 4); put(name.size(), 2); put(0, 2); put(0, 2); put(0, 2); put(0, 2); put(0, 4); put(0, 4);
    z.insert(z.end(), name.begin(), name.end());
    const size_t cdSize = z.size() - cdStart;
    put(0x06054b50, 4); put(0, 2); put(0, 2); put(1, 2); put(1, 2); put(cdSize, 4); put(cdStart, 4); put(0, 2);
    const char* tmp = std::getenv("TEMP");
    if (!tmp) tmp = std::getenv("TMPDIR");
    const std::string zipPath = std::string(tmp ? tmp : ".") + "/midibn-app-test-zipped.zip";
    {
        std::ofstream out(zipPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(z.data()), (std::streamsize)z.size());
    }
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(zipPath);
    check(f.wait_loaded(10000), "zip test: the zipped MIDI loads");
    check(c.has_song() && f.v().play_enabled && f.v().duration_us > 0 && !f.v().file_info.empty(),
        "zip test: after load Play is enabled and the information and duration are shown");
    c.open_file(fixtureDir + "/tempo-changes.mid");
    check(f.wait_loaded(10000), "zip test: the plain fixture loads");
    const int64_t plainDuration = (int64_t)f.v().duration_us;
    c.open_file(zipPath);
    check(f.wait_loaded(10000) && (int64_t)f.v().duration_us == plainDuration, "zip test: the zipped file has the same duration as the plain file");
    check(f.v().file_text == "song-in-zip.mid (in midibn-app-test-zipped.zip)" && c.zip_songs().empty() && c.zip_song_index() == -1,
        "zip test: one MIDI file: the file field names it and the zip; no song list");
    std::remove(zipPath.c_str());
}

// a ZIP file with two MIDI files: the largest opens, the list names both, choosing the other loads it.
void test_zip_song_list(const std::string& fixtureDir)
{
    auto readAll = [](const std::string& p) { std::ifstream in(p, std::ios::binary); return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); };
    const std::vector<unsigned char> small = readAll(fixtureDir + "/routing-exact-merge.mid"), large = readAll(fixtureDir + "/tempo-changes.mid");
    check(!small.empty() && !large.empty() && small.size() < large.size(), "zip list test: the fixtures are readable");
    std::vector<std::pair<std::string, const std::vector<unsigned char>*>> members = { { "first/small & co.mid", &small }, { "large.MID", &large }, { "notes.txt", &small } };
    std::vector<unsigned char> z, cd;
    auto put = [](std::vector<unsigned char>& b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back((unsigned char)((v >> (8 * i)) & 0xFF)); };
    for (const auto& m : members) {   // stored entries
        const std::vector<unsigned char>& d = *m.second;
        const uint32_t crc = midibn::zip::crc32_update(0, d.data(), d.size());
        const size_t offset = z.size();
        put(z, 0x04034b50, 4); put(z, 10, 2); put(z, 0, 2); put(z, 0, 2); put(z, 0, 2); put(z, 0x21, 2);
        put(z, crc, 4); put(z, d.size(), 4); put(z, d.size(), 4); put(z, m.first.size(), 2); put(z, 0, 2);
        z.insert(z.end(), m.first.begin(), m.first.end());
        z.insert(z.end(), d.begin(), d.end());
        put(cd, 0x02014b50, 4); put(cd, 20, 2); put(cd, 10, 2); put(cd, 0, 2); put(cd, 0, 2); put(cd, 0, 2); put(cd, 0x21, 2);
        put(cd, crc, 4); put(cd, d.size(), 4); put(cd, d.size(), 4); put(cd, m.first.size(), 2); put(cd, 0, 2); put(cd, 0, 2); put(cd, 0, 2); put(cd, 0, 2); put(cd, 0, 4); put(cd, offset, 4);
        cd.insert(cd.end(), m.first.begin(), m.first.end());
    }
    const size_t cdStart = z.size();
    z.insert(z.end(), cd.begin(), cd.end());
    put(z, 0x06054b50, 4); put(z, 0, 2); put(z, 0, 2); put(z, members.size(), 2); put(z, members.size(), 2); put(z, cd.size(), 4); put(z, cdStart, 4); put(z, 0, 2);
    const char* tmp = std::getenv("TEMP");
    if (!tmp) tmp = std::getenv("TMPDIR");
    const std::string zipPath = std::string(tmp ? tmp : ".") + "/midibn-app-test-two-songs.zip";
    {
        std::ofstream out(zipPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(z.data()), (std::streamsize)z.size());
    }
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "/tempo-changes.mid");
    check(f.wait_loaded(10000), "zip list test: the plain large fixture loads");
    const int64_t largeDuration = (int64_t)f.v().duration_us;
    check(c.zip_songs().empty() && c.zip_song_index() == -1 && f.v().file_text == "tempo-changes.mid", "zip list test: a plain file has no song list");
    c.open_file(fixtureDir + "/routing-exact-merge.mid");
    check(f.wait_loaded(10000), "zip list test: the plain small fixture loads");
    const int64_t smallDuration = (int64_t)f.v().duration_us;
    c.open_file(zipPath);
    check(f.wait_loaded(10000) && c.has_song() && (int64_t)f.v().duration_us == largeDuration, "zip list test: the largest MIDI file opens by default");
    check(c.zip_songs().size() == 2 && c.zip_songs()[0].name == "first/small & co.mid" && c.zip_songs()[1].name == "large.MID" && c.zip_song_index() == 1,
        "zip list test: the list holds both MIDI files in archive order (not the text file), the loaded one marked");
    check(c.zip_song_label(0) == "first/small & co.mid  (1 KB)" && c.zip_song_label(1) == "large.MID  (2 KB)" && c.zip_song_label(2).empty(),
        "zip list test: the list labels give the name and size");
    check(f.v().file_text == "large.MID (in midibn-app-test-two-songs.zip)" && f.v().file_tooltip.find("song 2 of 2 in this zip") != std::string::npos,
        "zip list test: the file field names the song and the zip");
    c.open_zip_song(0);
    check(f.wait_loaded(10000) && c.has_song() && (int64_t)f.v().duration_us == smallDuration && c.zip_song_index() == 0 && c.zip_songs().size() == 2,
        "zip list test: choosing the first song loads it and keeps the list");
    check(f.v().file_text == "small & co.mid (in midibn-app-test-two-songs.zip)" && c.song_path() == zipPath, "zip list test: the file field follows the choice");
    c.open_zip_song(5);   // out of range: nothing happens
    check(c.has_song() && c.zip_song_index() == 0, "zip list test: an index outside the list is ignored");
    c.open_zip_song(1);
    check(f.wait_loaded(10000) && (int64_t)f.v().duration_us == largeDuration && c.zip_song_index() == 1, "zip list test: choosing the large song again loads it");
    c.open_file(fixtureDir + "/tempo-changes.mid");
    check(f.wait_loaded(10000) && c.zip_songs().empty() && c.zip_song_index() == -1 && f.v().file_text == "tempo-changes.mid", "zip list test: opening a plain file clears the list");
    std::remove(zipPath.c_str());
}

void test_load_and_transport(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    std::string path = fixtureDir + "\\tempo-changes.mid";
    c.play_clicked();
    std::vector<UiMessage> messages = c.take_messages();
    check(messages.size() == 1 && messages[0].title == "No MIDI file" && messages[0].text == "Open a MIDI file first.", "Play without a file says so");
    c.open_file(path);
    check(f.wait_loaded(10000), "fixture loads");
    check(f.v().play_enabled && !f.v().file_info.empty() && f.v().duration_us > 0, "after load: Play enabled, information and duration shown");
    check(f.v().file_text == "tempo-changes.mid", "file name shown");
    c.select_output(0);
    c.play_clicked();
    std::string state = f.v().state_text;
    check(state == "Playing" || state == "Completed", "Play starts on None (" + state + ")");
    if (state == "Playing") {
        c.play_clicked();
        check(f.v().state_text == "Paused" && f.v().play_text == "Resume", "Play pauses; button reads Resume");
        c.play_clicked();
        check(f.v().state_text == "Playing" || f.v().state_text == "Completed", "Resume resumes");
    }
    c.seek_to(f.v().duration_us / 2);
    c.stop_clicked();
    check(f.v().state_text == "Stopped" && c.selected_position() == 0, "Stop stops and rewinds");
    // a second load replaces the first
    c.open_file(fixtureDir + "\\f0-all-message-types.mid");
    check(f.wait_loaded(10000), "second fixture loads");
    check(f.v().file_text == "f0-all-message-types.mid", "second file name shown");
    // a missing file reports an error and leaves nothing loaded
    c.open_file(fixtureDir + "\\no-such-file.mid");
    f.wait_loaded(30000);
    messages = c.take_messages();
    check(!c.has_song() && messages.size() >= 1 && messages[0].title == "Unable to load MIDI file", "missing file: error message, nothing loaded");
}

void test_kdmapi_uses_recording_output(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    check(f.wait_loaded(10000), "fixture loads (KDMAPI test)");
    c.set_kdmapi(true);
    check(f.v().kdmapi_checked && !f.v().output_enabled, "KDMAPI checked disables the output list");
    c.play_clicked();
    wait_note_on(f.kdmapi);
    c.stop_clicked();
    check(!f.kdmapi->messages.empty(), "playback sent to the (recording) KDMAPI slot");
    check(f.kdmapi->top_note_on() > 0, "a note of the song reached the KDMAPI slot (not only Stop's reset)");
    check(f.winmm->messages.empty(), "nothing sent to the WinMM slot");
}

// DD-085 / the "Direct WinMM" checkbox: off by default, session-only, never a silent fallback.
void test_direct_winmm(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    check(!c.direct_winmm() && f.v().output_path_text.empty() && !f.v().direct_checked && f.v().direct_enabled &&
            f.v().direct_tooltip.find("Direct mode is off") != std::string::npos && f.v().direct_tooltip.find("Experimental") == std::string::npos &&
            f.v().direct_tooltip.find("ModMessage") == std::string::npos, "direct WinMM starts off, enabled, with its tooltip");
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    check(f.wait_loaded(10000), "fixture loads (direct WinMM test)");
    // off: playback uses the standard WinMM slot
    c.play_clicked();
    wait_note_on(f.winmm);
    c.stop_clicked();
    check(!f.winmm->messages.empty() && f.direct->messages.empty() && f.direct->opens == 0, "option off: standard WinMM plays, the direct output is not touched");
    check(f.winmm->top_note_on() > 0, "option off: a note reached standard WinMM");
    f.winmm->clear_all();

    c.toggle_direct_winmm();
    check(c.direct_winmm() && f.v().direct_checked && f.v().direct_enabled, "toggle on");
    check(f.v().direct_tooltip.find("checks the selected device when you press Play") != std::string::npos, "on, not yet played: the tooltip says the device is checked at Play");
    c.play_clicked();
    wait_note_on(f.direct);
    check(f.v().direct_tooltip.find("Direct mode is in use") != std::string::npos && f.v().direct_tooltip.find("Fake.dll") != std::string::npos &&
        f.v().direct_tooltip.find("has been tested") != std::string::npos && f.v().direct_enabled, "in use: the tooltip names the driver and says it is tested");
    c.stop_clicked();
    check(!f.direct->messages.empty() && f.winmm->messages.empty(), "option on and device supported: the direct output plays, standard WinMM does not");
    check(f.direct->top_note_on() > 0, "option on: a note reached the direct output");
    f.direct->clear_all();

    // DD-111: Stop leaves the direct output open; the next Play and Stop do not close it either
    const int closesAfterStop = f.direct->closes;
    c.play_clicked();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    c.stop_clicked();
    check(f.direct->closes == closesAfterStop, "direct output: Stop and the next Play do not close it (kept open)");
    f.direct->clear_all();

    // a device the driver path cannot serve: standard WinMM plays and the status line says why
    f.direct->refuse = true;
    c.play_clicked();
    wait_note_on(f.winmm);
    const std::string text = f.v().direct_tooltip;
    check(text.find("not in use for Fake device A") != std::string::npos && text.find("No installed MIDI driver reports this device") != std::string::npos &&
        text.find("play through Windows as usual") != std::string::npos, "unsupported device: the tooltip gives the device, the reason and the path in use (" + text + ")");
    check(f.v().direct_checked && !f.v().direct_enabled, "unsupported device: the box is greyed out and keeps its tick");
    c.stop_clicked();
    check(!f.winmm->messages.empty() && f.direct->messages.empty(), "unsupported device: playback went through standard WinMM");
    check(c.take_messages().empty(), "unsupported device: no blocking message box");
    f.winmm->clear_all();

    // another device resets the outcome; None and KDMAPI do not use the option
    const int closesBeforeDeviceChange = f.direct->closes;
    c.select_output(2);
    check(f.direct->closes == closesBeforeDeviceChange + 1, "direct output: a device change while stopped closes the kept-open output (DD-111)");
    check(f.v().direct_enabled && f.v().direct_tooltip.find("checks the selected device when you press Play") != std::string::npos, "another device: enabled again, the tooltip asks again at Play");
    c.select_output(0);
    check(!f.v().direct_enabled && f.v().direct_checked && f.v().direct_tooltip.find("output is None") != std::string::npos, "output None: greyed out, tick kept, the tooltip says why");
    c.select_output(1);
    c.set_kdmapi(true);
    check(!f.v().direct_enabled && f.v().direct_checked && f.v().direct_tooltip.find("KDMAPI is ticked") != std::string::npos, "KDMAPI: greyed out, tick kept, the tooltip says why");
    c.set_kdmapi(false);

    // off again: no status, standard path
    c.toggle_direct_winmm();
    check(!c.direct_winmm() && !f.v().direct_checked && f.v().direct_enabled && f.v().direct_tooltip.find("Direct mode is off") != std::string::npos, "toggle off: the tooltip says it is off");
    f.direct->refuse = false;
    f.direct->opens = 0;
    c.play_clicked();
    wait_note_on(f.winmm);
    c.stop_clicked();
    check(f.winmm->top_note_on() > 0, "toggle off: a note reached standard WinMM");
    check(f.direct->opens == 0 && !f.winmm->messages.empty(), "toggle off: back to standard WinMM");
}

// DD-094: Stop gives up after its bounded wait while a send is stuck inside the driver; Play then waits for that call
// instead of closing and reopening the output underneath it, and works again once the call has returned.
void test_play_waits_for_stuck_output(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    check(f.wait_loaded(10000), "fixture loads (stuck output test)");
    c.engine().set_worker_stop_timeout_milliseconds(100);
    c.toggle_direct_winmm();
    f.direct->block_sends = true;
    c.play_clicked();
    for (int i = 0; i < 6000 && f.direct->blocked.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(f.direct->blocked.load() != 0, "stuck output: a send is held inside the fake driver");
    c.stop_clicked();
    std::vector<UiMessage> messages = c.take_messages();
    check(messages.size() == 1 && messages[0].title == "Unable to stop MIDI output safely", "stuck output: Stop returns after its bounded wait and says so");
    const int opens = f.direct->opens, closes = f.direct->closes;
    c.play_clicked();
    messages = c.take_messages();
    check(messages.size() == 1 && messages[0].title == "MIDI output is still stopping" && f.v().state_text == "Stopped",
        "stuck output: Play warns that the output is still stopping and does not start");
    check(f.direct->opens == opens && f.direct->closes == closes, "stuck output: the output is neither closed nor reopened underneath the stuck call");
    f.direct->block_sends = false;   // the driver call returns
    for (int i = 0; i < 6000 && c.engine().has_live_worker(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(!c.engine().has_live_worker(), "stuck output: the old worker ends once its call has returned");
    c.play_clicked();
    std::string state = f.v().state_text;
    check((state == "Playing" || state == "Completed") && c.take_messages().empty(), "stuck output: Play works again afterwards (" + state + ")");
    c.stop_clicked();
}

// DD-094: when the direct path's driver stopped answering, the status line says so and the next Play uses standard WinMM
// (the real output then refuses to open that driver; here the fake refuses as an unsupported device would).
void test_status_when_driver_stopped_answering(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    check(f.wait_loaded(10000), "fixture loads (stopped answering test)");
    c.toggle_direct_winmm();
    c.play_clicked();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    c.stop_clicked();
    check(f.v().direct_tooltip.find("Fake.dll") != std::string::npos, "stopped answering: before, the tooltip names the driver in use");
    f.direct->stopped_answering = true;
    check(f.v().direct_tooltip.find("Direct mode has stopped") != std::string::npos && f.v().direct_tooltip.find("did not answer") != std::string::npos,
        "stopped answering: the tooltip says so (" + f.v().direct_tooltip + ")");
    f.direct->refuse = true;
    f.winmm->clear_all();
    c.play_clicked();
    wait_note_on(f.winmm);
    c.stop_clicked();
    check(!f.winmm->messages.empty() && f.v().direct_tooltip.find("play through Windows as usual") != std::string::npos,
        "stopped answering: the next playback goes through standard WinMM and the tooltip says why");
    check(f.winmm->top_note_on() > 0, "stopped answering: a note reached standard WinMM");
    c.take_messages();
}

// The effective-speed window changes within the session; remembering it is tested in test_remembered_settings.
void test_speed_window_session_only()
{
    {
        Fixture f;
        check(f.controller->effective_speed_window() == 250000, "the effective-speed window starts at 250 ms");
        f.controller->set_effective_speed_window(500000);
        check(f.controller->effective_speed_window() == 500000, "the effective-speed window changes within the session");
        f.controller->set_effective_speed_window(1234);   // invalid: ignored
        check(f.controller->effective_speed_window() == 500000, "an invalid speed window is rejected");
    }
    Fixture g;
    check(g.controller->effective_speed_window() == 250000, "a new controller without remembered settings starts at the default again");
}

// Remembered settings (prompt 013, Step 4): the controller applies them at construction and reports what to save.
void test_remembered_settings()
{
    {   // defaults: nothing remembered means the program's own start state, and nothing to say
        Fixture f;
        RememberedSettings d = f.controller->remembered_settings();
        RememberedSettings expected;
        expected.output_name.clear();
        check(d == expected, "defaults: the controller reports the default settings (no output chosen yet)");
        check(f.v().file_info.empty(), "defaults: no note in the file-information area");
    }
    {   // a full set is applied
        RememberedSettings s;
        s.output_name = "Fake device B";
        s.kdmapi = true;
        s.direct_winmm = true;
        s.chase_midi_state = false;
        s.preserve_queue = true;
        s.output_paced = true;
        s.scale_note_interval = true;
        s.queue_age_limit = true;
        s.speed_window_us = 1000000;
        Fixture f(nullptr, false, &s);
        const PlayerView& v = f.v();
        check(v.output_selected == 2, "remembered output: the device with that name is selected");
        check(v.kdmapi_checked && v.direct_checked, "remembered KDMAPI and Direct WinMM ticks are restored");
        check(!v.menu.chase_checked && v.menu.preserve_checked && v.menu.output_paced_checked && v.menu.scale_interval_checked &&
            v.menu.queue_age_checked && !v.menu.apply_queue_limit_checked, "remembered system-menu options are restored");
        check(f.controller->effective_speed_window() == 1000000, "remembered effective-speed window is restored");
        RememberedSettings back = f.controller->remembered_settings();
        check(back == s, "what the controller reports to save equals what was restored");
        f.controller->select_output(1);
        check(f.controller->remembered_settings().output_name == "Fake device A", "choosing an output updates the remembered name");
    }
    {   // (owner, 12-10: "Add 125ms to the allowance choices, and make it the default"): the Output-paced timeline allowance starts at 125 ms; a stored 0 (None) stays
        Fixture fresh;
        check(fresh.controller->output_paced_allowance_us() == 125000 && fresh.controller->engine().output_paced_allowance_microseconds() == 125000,
            "a new player: the allowance is 125,000 us, in the engine too");
        check(fresh.controller->remembered_settings().output_paced_allowance_us == 125000, "a new player saves 125,000 us");
        RememberedSettings defaults;
        Fixture started(nullptr, false, &defaults);
        check(started.controller->output_paced_allowance_us() == 125000 && started.controller->engine().output_paced_allowance_microseconds() == 125000,
            "a first start with default settings: 125,000 us, in the engine too");
        RememberedSettings none;
        none.output_paced_allowance_us = 0;
        Fixture kept(nullptr, false, &none);
        check(kept.controller->output_paced_allowance_us() == 0 && kept.controller->engine().output_paced_allowance_microseconds() == 0,
            "a stored 0 (None) stays None, in the engine too");
        check(kept.controller->remembered_settings().output_paced_allowance_us == 0, "None is saved again as 0");
        RememberedSettings five;
        five.output_paced_allowance_us = 5000;
        Fixture keptFive(nullptr, false, &five);
        check(keptFive.controller->output_paced_allowance_us() == 5000 && keptFive.controller->engine().output_paced_allowance_microseconds() == 5000
            && keptFive.controller->remembered_settings().output_paced_allowance_us == 5000, "a stored 5,000 us (5 ms) stays 5 ms, in the engine too, and is saved again");
    }
    {   // the Analysis is told of "Preserve playback queue" where that changes its result, and only there
        Fixture f;
        f.controller->set_queue_limit_checked(true);
        f.controller->engine().set_simulate_slowdown(false);
        const std::string idle = analysis_cache_key(f.controller->analysis_configuration(), 100000);
        f.controller->toggle_preserve_pause_seek();
        check(!f.controller->analysis_configuration().preserve_playback_queue && analysis_cache_key(f.controller->analysis_configuration(), 100000) == idle,
            "without the simulated slowdown Preserve leaves the analysis as it is");
        f.controller->engine().set_simulate_slowdown(true);
        const analysis::AnalysisConfiguration on = f.controller->analysis_configuration();
        f.controller->toggle_preserve_pause_seek();
        const analysis::AnalysisConfiguration off = f.controller->analysis_configuration();
        check(on.queue_length_limit_enabled && on.preserve_playback_queue && !off.preserve_playback_queue, "with it and a queue limit the analysis gets the setting");
        check(analysis_cache_key(on, 100000) != analysis_cache_key(off, 100000), "and keeps the two results apart");
    }
    {   // apply-without-slowdown (excludes the age limit)
        RememberedSettings s;
        s.apply_queue_limit = true;
        Fixture f(nullptr, false, &s);
        check(f.v().menu.apply_queue_limit_checked && !f.v().menu.queue_age_checked, "remembered 'apply queue limit' is restored");
    }
    {   // a device that is gone: the normal default, but the remembered name stays until the user chooses
        RememberedSettings s;
        s.output_name = "Unplugged synth";
        Fixture f(nullptr, false, &s);
        check(f.v().output_selected == 1, "missing remembered device: the normal default output");
        check(f.controller->remembered_settings().output_name == "Unplugged synth", "missing remembered device: its name is kept for later");
    }
    {   // "None" is a valid remembered choice
        RememberedSettings s;
        s.output_name = "None";
        Fixture f(nullptr, false, &s);
        check(f.v().output_selected == 0, "remembered 'None' is restored");
    }
    {   // the note: a plain sentence in the file-information area while no file is loaded; details in the tooltip
        Fixture f;
        f.controller->set_settings_note("Your saved settings could not be read.", "1 entry");
        f.controller->refresh();
        check(f.v().file_info == "Your saved settings could not be read." && f.v().file_info_tooltip.find("Details: 1 entry") != std::string::npos,
            "settings note: sentence in the information area, 'Details:' below it in the tooltip");
    }
}

// DD-057: with PlayerEnvironment::defer_device_listing the controller lists the output devices at the first moment it needs
// them (not in its constructor), shows only "None" until then, and ends up with the same list, selection and playback
// behaviour as an eager controller; the first refresh() after construction lists them.
void test_deferred_device_listing(const std::string& fixtureDir)
{
    for (int mode = 0; mode < 2; ++mode) {   // 0: eager, 1: deferred
        std::atomic<int> listed{ 0 };
        win32::Win32FileSystem files;
        auto winmm = std::make_shared<platform::RecordingMidiOutput>();
        PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [&listed] {
            ++listed;
            std::vector<platform::OutputDeviceInfo> devices(2);
            devices[0].device_id = 0; devices[0].name = "Fake device A";
            devices[1].device_id = 1; devices[1].name = "Fake device B";
            return devices;
        };
        env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.defer_device_listing = mode == 1;
        PlayerController c(env);
        const std::string label = mode == 0 ? "eager: " : "deferred: ";
        if (mode == 0) check(listed.load() == 1 && c.view().output_items.size() == 3, label + "devices are listed by the constructor");
        else check(listed.load() == 0 && c.view().output_items.size() == 1 && c.view().output_items[0] == "None",
            label + "the constructor lists nothing and the view shows only None");
        c.refresh();
        check(listed.load() == 1, label + "the first refresh lists the devices once");
        check(c.view().output_items.size() == 3 && c.view().output_items[1] == "Fake device A" && c.view().output_selected == 1 &&
            c.output_selection() == 1, label + "the list and the default selection (first real device) are the same");
        c.refresh();
        c.select_output(2);
        check(listed.load() == 1 && c.output_selection() == 2, label + "the devices are listed only once");
    }
    {   // Selecting and playing before anything has refreshed the view must still use the full list (fail closed to None).
        std::atomic<int> listed{ 0 };
        win32::Win32FileSystem files;
        PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [&listed] {
            ++listed;
            std::vector<platform::OutputDeviceInfo> devices(1);
            devices[0].device_id = 0; devices[0].name = "Fake device A";
            return devices;
        };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.defer_device_listing = true;
        PlayerController c(env);
        check(listed.load() == 0, "deferred: nothing listed yet");
        c.select_output(0);
        check(listed.load() == 1 && c.output_selection() == 0, "deferred: choosing None first lists the devices, then selects None");
        c.open_file(fixtureDir + "\\tempo-changes.mid");
        for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        check(c.has_song(), "deferred: fixture loads");
        c.play_clicked();
        const std::string state = c.view().state_text;
        check(state == "Playing" || state == "Completed", "deferred: Play on None starts (" + state + ")");
        c.stop_clicked();
    }
}

// U17: refresh_devices() lists the outputs again without rebuilding the controller: the loaded file and the options stay, the
// selection stays on the same device by name, a vanished device falls back to None with a warning, None stays None.
void test_refresh_devices(const std::string& fixtureDir)
{
    std::vector<std::string> present = { "Fake device A", "Fake device B" };
    std::atomic<int> listed{ 0 };
    win32::Win32FileSystem files;
    auto winmm = std::make_shared<platform::RecordingMidiOutput>();
    PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [&] {
        ++listed;
        std::vector<platform::OutputDeviceInfo> devices(present.size());
        for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
        return devices;
    };
    env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    PlayerController c(env);
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    check(c.has_song(), "refresh_devices: fixture loads");
    c.select_rate_choice(RateModelChoice::MidiBitrate);
    c.set_queue_limit_checked(true);
    c.set_queue_value(777);
    c.select_output(2);
    check(listed.load() == 1 && c.output_selection() == 2, "refresh_devices: starts on device B");
    c.take_messages();

    // A device is added in front: the selection follows device B to its new place; the file and options stay.
    present = { "New device", "Fake device A", "Fake device B" };
    c.refresh_devices();
    check(listed.load() == 2 && c.view().output_items.size() == 4 && c.view().output_items[1] == "New device", "refresh_devices: the new list is shown");
    check(c.output_selection() == 3 && c.view().output_selected == 3, "refresh_devices: the selection follows device B by name");
    check(c.has_song() && c.view().rate_choice == RateModelChoice::MidiBitrate && c.view().queue_value.value == 777 && c.view().queue_check_checked,
        "refresh_devices: the file and the options stay");
    check(c.take_messages().empty(), "refresh_devices: no message when the device is still there");

    // The selected device vanishes: None, with a warning.
    present = { "New device", "Fake device A" };
    c.refresh_devices();
    check(c.view().output_items.size() == 3 && c.output_selection() == 0 && c.view().output_selected == 0, "refresh_devices: a vanished device falls back to None");
    std::vector<UiMessage> messages = c.take_messages();
    check(messages.size() == 1 && messages[0].kind == UiMessage::Warning && messages[0].text.find("Fake device B") != std::string::npos && messages[0].text.find("None") != std::string::npos,
        "refresh_devices: the warning names the device and says the output is now None");
    check(c.has_song() && c.view().rate_choice == RateModelChoice::MidiBitrate && c.view().queue_value.value == 777, "refresh_devices: the options stay after the fallback");

    // None stays None when the list changes; a device that comes back is not selected on its own.
    present = { "Fake device A", "Fake device B" };
    c.refresh_devices();
    check(c.output_selection() == 0 && c.take_messages().empty(), "refresh_devices: None stays None without a message");
    c.select_output(1);

    // Playing: the list is left alone and the user is told to stop first.
    c.select_output(0);
    c.play_clicked();
    const std::string state = c.view().state_text;
    if (state == "Playing" || state == "Paused") {
        const int before = listed.load();
        present = { "Another" };
        c.refresh_devices();
        check(listed.load() == before && c.view().output_items.size() == 3, "refresh_devices: no change while playing");
        messages = c.take_messages();
        check(messages.size() == 1 && messages[0].kind == UiMessage::Information, "refresh_devices: while playing, an information message");
        c.stop_clicked();
    }
    present = { "Another" };
    c.stop_clicked();
    c.refresh_devices();
    check(c.view().output_items.size() == 2 && c.view().output_items[1] == "Another" && c.output_selection() == 0, "refresh_devices: works again after Stop");
    c.take_messages();

    // A deferred controller lists on the first refresh_devices() and does not list twice.
    {
        std::atomic<int> n{ 0 };
        PlayerEnvironment env2;
        env2.services = std::make_shared<win32::Win32EngineServices>();
        env2.files = &files;
        env2.list_devices = [&n] { ++n; std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Only"; return d; };
        env2.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        env2.pointer_size = static_cast<int>(sizeof(void*));
        env2.defer_device_listing = true;
        PlayerController d(env2);
        d.refresh_devices();
        check(n.load() == 1 && d.view().output_items.size() == 2 && d.output_selection() == 1, "refresh_devices: a deferred controller lists once, with the default selection");
    }
}

} // namespace

// opening maps the selected name + ordinal to today's device number; a missing name refuses.
namespace {
class IdRecordingOutput : public WatchedOutput {
public:
    platform::OutputStatus open(uint32_t id) override { opened.push_back(id); return WatchedOutput::open(id); }
    std::vector<uint32_t> opened;
};

void run_unplug_u2_case(const std::string& fixtureDir, std::vector<std::string> before, std::vector<std::string> after,
    int selectIndex, const char* label, std::vector<uint32_t>& openedOut, std::string& messageOut)
{
    std::vector<std::string> present = before;
    win32::Win32FileSystem files;
    auto winmm = std::make_shared<IdRecordingOutput>();
    PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [&] {
        std::vector<platform::OutputDeviceInfo> devices(present.size());
        for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
        return devices;
    };
    env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    PlayerController c(env);
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    check(c.has_song(), std::string(label) + ": fixture loads");
    c.select_output(selectIndex);
    c.take_messages();
    present = after;   // a device was unplugged; the controller's own list is still the old one
    c.play_clicked();
    for (int i = 0; i < 40; ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    openedOut = winmm->opened;
    messageOut.clear();
    for (const UiMessage& m : c.take_messages()) messageOut += m.title + " " + m.text + " ";
    c.stop_clicked();
}
}

void test_open_by_name_and_ordinal(const std::string& fixtureDir)
{
    std::vector<uint32_t> opened;
    std::string message;
    run_unplug_u2_case(fixtureDir, { "A", "B", "C" }, { "A", "C" }, 3, "u2 C", opened, message);
    check(opened.size() == 1 && opened[0] == 1, "u2: list A,B,C then A,C: choosing C opens C's new number 1");
    run_unplug_u2_case(fixtureDir, { "A", "B", "C" }, { "A", "C" }, 2, "u2 B", opened, message);
    check(opened.empty() && message.find("\"B\"") != std::string::npos, "u2: choosing B (gone) opens nothing, not C, and the refusal names B");
    run_unplug_u2_case(fixtureDir, { "X", "USB2.0-MIDI", "USB2.0-MIDI" }, { "USB2.0-MIDI", "USB2.0-MIDI" }, 3, "u2 twin", opened, message);
    check(opened.size() == 1 && opened[0] == 1, "u2: two devices of one name: the second opens the second after the numbers moved");
    run_unplug_u2_case(fixtureDir, { "USB2.0-MIDI", "X", "USB2.0-MIDI" }, { "X", "USB2.0-MIDI" }, 3, "u2 twin2", opened, message);
    check(opened.empty() && message.find("USB2.0-MIDI") != std::string::npos, "u2: the second of two same-named devices is gone: nothing opens, not the first");
}

// R1: whether the Direct WinMM box is greyed out is decided when the output selection changes (no Play needed): the MIDI
// Mapper at once without any driver call, a real device by the environment's check on a worker thread (cached per
// device for the session; the box stays enabled until the answer arrives), None and KDMAPI as before.
void test_direct_greying_on_selection()
{
    std::atomic<int> probes{ 0 };
    std::atomic<int> mapperProbes{ 0 };
    std::atomic<bool> hold{ false };
    auto probe = [&](uint32_t id) {
        ++probes;
        if (id == 0xFFFFFFFFu) ++mapperProbes;
        while (hold.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        DirectProbeResult r;
        if (id == 0) { r.usable = false; r.reason = "it is probably served by Windows' own MIDI driver"; }   // stand-in: Windows' own driver
        else r.usable = true;                                                                                // stand-in: a usable driver
        return r;
    };
    Fixture f(probe, true);
    PlayerController& c = *f.controller;
    auto settle = [&](int expectedProbes, bool enabled, const char* tooltip) {
        wait_until([&] { return probes.load() >= expectedProbes; });
        wait_until([&] { c.pump(); return f.v().direct_enabled == enabled && f.v().direct_tooltip.find(tooltip) != std::string::npos; });
        for (int i = 0; i < 20; ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    };
    // the initial selection (device 0, "Windows' own driver") is checked at start
    f.v();
    settle(1, false, "cannot be used with Fake device A");
    check(f.v().output_selected == 1 && probes.load() == 1, "greying: the initial selection is checked at start");
    check(!f.v().direct_enabled && !f.v().direct_checked && f.v().direct_tooltip.find("cannot be used with Fake device A") != std::string::npos &&
        f.v().direct_tooltip.find("Windows' own MIDI driver") != std::string::npos, "greying: Windows' own driver: greyed out before any Play, with the reason (" + f.v().direct_tooltip + ")");
    c.toggle_direct_winmm();
    check(f.v().direct_checked && !f.v().direct_enabled && f.v().direct_tooltip.find("The notes play through Windows as usual") != std::string::npos, "greying: ticked and greyed keeps its tick and says what plays");
    c.toggle_direct_winmm();
    // a usable driver: enabled; the check is asked once per device
    hold = true;
    c.select_output(2);
    check(f.v().direct_enabled, "greying: while the check is running the box stays enabled");
    hold = false;
    settle(2, true, "Direct mode is off");
    check(f.v().direct_enabled && f.v().direct_tooltip.find("Direct mode is off") != std::string::npos, "greying: a usable driver: enabled");
    c.select_output(1);
    c.select_output(2);
    settle(2, true, "");
    check(probes.load() == 2 && f.v().direct_enabled, "greying: the answer is cached per device for the session (no second check)");
    c.select_output(1);
    check(!f.v().direct_enabled, "greying: back to Windows' own driver: greyed out again from the cache");
    // the MIDI Mapper: at once, no driver call
    c.select_output(3);
    check(!f.v().direct_enabled && f.v().direct_tooltip.find("MIDI Mapper") != std::string::npos && mapperProbes.load() == 0, "greying: MIDI Mapper: greyed out with no driver call");
    // None and KDMAPI
    c.select_output(0);
    check(!f.v().direct_enabled && f.v().direct_tooltip.find("output is None") != std::string::npos, "greying: None: greyed out");
    c.select_output(2);
    c.set_kdmapi(true);
    c.toggle_direct_winmm();
    check(!f.v().direct_enabled && f.v().direct_checked && f.v().direct_tooltip.find("KDMAPI is ticked") != std::string::npos, "greying: KDMAPI ticked: greyed out, tick kept");
    c.set_kdmapi(false);
    check(f.v().direct_enabled && f.v().direct_checked, "greying: KDMAPI unticked: enabled again with the tick");
}

// U5: every failure message starts with one plain sentence; technical detail comes below it, under "Details:".
void test_error_text_layout()
{
    // the layout and the way back
    check(join_error_text("Plain.", "") == "Plain.", "layout: no details, only the plain sentence");
    check(join_error_text("Plain.", "Code 5") == "Plain.\n\nDetails:\nCode 5", "layout: plain sentence, blank line, Details:, the detail");
    std::string plain, details;
    split_error_text("Plain.\n\nDetails:\nCode 5\nmore", plain, details);
    check(plain == "Plain." && details == "Code 5\nmore", "layout: a frontend can split the two parts again");
    split_error_text("Only plain.", plain, details);
    check(plain == "Only plain." && details.empty(), "layout: a text without details splits into the plain part only");

    // texts of the MIDI outputs (word for word in the details)
    ErrorText e = explain_error("MIDI error while opening MIDI output Fake (device 0, WinMM) (native code 4): The specified device is already in use.", "Playback could not be started.");
    check(e.plain == "The MIDI output could not be opened." && e.details.find("native code 4") != std::string::npos && e.details.find("already in use") != std::string::npos,
        "output error: the opening failure is a plain sentence, code and driver text below");
    e = explain_error("MIDI error while sending a short MIDI message through Fake (native code 67): Text from the driver.", "x");
    check(e.plain == "A message could not be sent to the MIDI output." && e.details.find("Text from the driver.") != std::string::npos, "output error: sending");
    e = explain_error("MIDI System Exclusive failure during midiOutLongMsg (native code 65)\r\nSource: a.mid; event #3", "x");
    check(e.plain.find("System Exclusive") != std::string::npos && e.details.find("event #3") != std::string::npos, "output error: SysEx failure keeps its whole report as details");
    e = explain_error("The KDMAPI provider is not a valid Windows PE image: C:\\Tools\\OmniMIDI.dll", "x");
    check(e.plain == "The KDMAPI provider is not a valid Windows PE image." && e.details == "File: C:\\Tools\\OmniMIDI.dll", "output error: a path moves below the sentence");
    e = explain_error("No KDMAPI provider was found. Place a matching OmniMIDI.dll beside the application, install OmniMIDI, or turn off KDMAPI.", "x");
    check(e.plain.find("Place a matching OmniMIDI.dll") != std::string::npos && e.details.empty(), "output error: an already plain text stays as it is, no details");
    e = explain_error("A MIDI message could not be sent through the ALSA sequencer. (Broken pipe)", "x");
    check(e.plain == "A MIDI message could not be sent through the ALSA sequencer." && e.details == "Broken pipe", "output error (Linux): the system's own text goes below");
    e = explain_error("The ALSA sequencer could not be opened (Invalid argument).", "x");
    check(e.plain.empty() == false && e.plain == "The ALSA sequencer could not be opened." && e.details == "Invalid argument", "output error (Linux): sequencer open failure");
    e = explain_error("something with native code 5 in it", "Fallback sentence.");
    check(e.plain == "Fallback sentence." && e.details == "something with native code 5 in it", "output error: other technical text gets the fallback sentence, nothing is lost");

    // engine error with a cause
    engine::EngineError engineError = engine::EngineError::make("InvalidOperationException", "The scheduler stopped, but MIDI reset/all-notes-off failed while stopping playback.");
    engineError.inner_message = "MIDI error while sending a short MIDI message through Fake (native code 5): Access denied.";
    e = explain_engine_error(engineError, "Playback could not be stopped.");
    check(e.plain.find("The scheduler stopped") == 0 && e.details.find("Cause: MIDI error while sending") != std::string::npos, "engine error: its own sentence first, the cause below");

    // loader errors
    e = explain_load_error("IOException", "Could not open C:\\Songs\\a.mid (Windows error 2).");
    check(e.plain.find("This file was not found.") == 0 && e.details == "Could not open C:\\Songs\\a.mid (Windows error 2).", "load error: the file cannot be opened");
    e = explain_load_error("InvalidDataException", "Invalid running status in track 3.");
    check(e.plain.find("could not be read as a MIDI file") != std::string::npos && e.details == "Invalid running status in track 3.", "load error: damaged data, the position goes below");
    e = explain_load_error("InvalidDataException", "SMPTE time division is not supported; this version requires PPQN timing.");
    check(e.plain.find("SMPTE time division is not supported") == 0 && e.details.empty(), "load error: an unsupported feature is its own plain explanation");
    e = explain_load_error("InvalidDataException", "Unsupported system status 0xF5.");
    check(e.plain.find("could not be read as a MIDI file") != std::string::npos && e.details == "Unsupported system status 0xF5.", "load error: an unknown status byte means a damaged file, the byte goes below");
    e = explain_load_error("InvalidDataException", "Unsupported Standard MIDI File format 3.");
    check(e.plain == "Unsupported Standard MIDI File format 3." && e.details.empty(), "load error: an unsupported file format is its own plain explanation");
    e = explain_load_error("OutOfMemoryException", "There is not enough memory to complete this operation. Close other programs and try again.");
    check(e.plain.find("not enough memory") != std::string::npos && e.details.empty(), "load error: out of memory stays plain");

    // end to end: a file that is not there
    Fixture f;
    f.controller->open_file("Z:\\no such folder\\missing.mid");
    f.wait_loaded(10000);
    std::vector<UiMessage> messages = f.controller->take_messages();
    check(!messages.empty() && messages[0].title == "Unable to load MIDI file" && messages[0].text.find("This file was not found.") == 0 && messages[0].text.find("\n\nDetails:\nCould not open Z:") != std::string::npos,
        "controller: a missing file gives the plain sentence, then Details: with the Windows error");
    // the plain messages of the controller are unchanged
    f.controller->play_clicked();
    messages = f.controller->take_messages();
    check(messages.size() == 1 && messages[0].text == "Open a MIDI file first.", "controller: a plain message has no details part");
}

// Tempo scale (DD-180): 100 % at every start, 10..400 %, never remembered, the readout, the Analysis song.
void test_tempo_scale(const std::string& fixtureDir)
{
    {
        Fixture f;
        PlayerController& c = *f.controller;
        const PlayerView& v = f.v();
        check(c.tempo_percent() == 100 && v.tempo_value.value == 100, "the tempo scale starts at 100 %");
        check(v.tempo_value.minimum == 10 && v.tempo_value.maximum == 400 && v.tempo_value.increment == 1,
            "the tempo scale runs from 10 to 400 in steps of 1");
        check(v.tempo_value.scrub == ScrubKind::None && v.tempo_value.enabled && v.tempo_value.visible, "plain linear drag, enabled");
        check(v.tempo_readout == "120 BPM (100 %)", "no file: the readout shows the default tempo at 100 %");
        c.set_tempo_percent(5);
        check(c.tempo_percent() == 10, "below the range is held at 10 %");
        c.set_tempo_percent(9999);
        check(c.tempo_percent() == 400 && f.v().tempo_value.value == 400, "above the range is held at 400 %");
        c.set_tempo_percent(150);
        check(f.v().tempo_readout == "120 BPM -> 180 BPM (150 %)", "readout: file tempo, then the scaled one");
        check(c.engine().tempo_scale() == 150, "the engine has the scale");
        // never remembered
        RememberedSettings saved = c.remembered_settings();
        (void)saved;   // the settings record has no tempo member; a new controller starts at 100 again
    }
    {
        Fixture g;
        check(g.controller->tempo_percent() == 100, "a new controller starts at 100 % again");
    }
    {
        Fixture f;
        PlayerController& c = *f.controller;
        c.open_file(fixtureDir + "\\tempo-changes.mid");
        check(f.wait_loaded(10000), "tempo fixture loads");
        std::shared_ptr<engine::PlaybackSong> plain = c.effective_song();
        check(plain && c.analysis_time_from_song(123456) == 123456 && c.song_time_from_analysis(123456) == 123456,
            "at 100 % the Analysis song is the playback song and times are unchanged");
        std::string at100 = f.v().tempo_readout;
        check(at100.find("BPM (100 %)") != std::string::npos && at100.find("->") == std::string::npos, "readout at 100 % shows the file tempo");
        c.set_tempo_percent(200);
        std::shared_ptr<engine::PlaybackSong> scaled = c.effective_song();
        check(scaled && scaled != plain, "a scale gives the Analysis a scaled copy of the song");
        check(scaled->duration_us == (plain->duration_us + 1) / 2, "the scaled song is half as long at 200 %");
        check(scaled->events.micros_at(scaled->events.count() - 1) == (plain->events.micros_at(plain->events.count() - 1) + 1) / 2,
            "the last event of the scaled copy is at half the time");
        check(plain->events.micros_at(plain->events.count() - 1) > 0 && plain->events.song_micros_at(0) == plain->events.micros_at(0),
            "the playback song itself is not changed");
        check(c.effective_song() == scaled, "the same scale gives the same copy (no new projection)");
        check(c.analysis_time_from_song(1000000) == 500000 && c.song_time_from_analysis(500000) == 1000000, "Analysis times convert both ways");
        uint64_t revision = c.analysis_revision();
        c.set_tempo_percent(300);
        check(c.analysis_revision() != revision && c.effective_song() != scaled, "a change restarts the Analysis (new revision, new song)");
        c.set_tempo_percent(100);
        check(c.effective_song() == plain, "back at 100 % the Analysis gets the playback song again");
    }
}

void spin_microseconds(int64_t microseconds)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(microseconds);
    while (std::chrono::steady_clock::now() < end) {}
}

// The tempo box while a song plays: at most one change goes to the engine every 50 ms, the last number is
// always the one playing, a number typed after a quiet moment applies at once, and a full map shows the real scale.
void test_tempo_scale_throttle(const std::string& fixtureDir)
{
    Fixture f;
    PlayerController& c = *f.controller;
    c.open_file(fixtureDir + "\\tempo-changes.mid");
    check(f.wait_loaded(10000), "tempo throttle: fixture loads");
    c.set_tempo_percent(10);   // a slow song, so that it is still playing for the whole test
    check(c.engine().tempo_scale() == 10, "not playing: a change goes to the engine at once");
    c.play_clicked();
    check(c.engine().state() == engine::PlaybackState::Playing, "tempo throttle: playing");

    // A burst of 1,000 changes in about a second, with the periodic update (refresh) running every 16 ms.
    int64_t before = c.tempo_changes_applied();
    auto start = std::chrono::steady_clock::now();
    int lastValue = 0;
    for (int i = 0; i < 1000; ++i) {
        lastValue = 20 + (i % 150);
        c.set_tempo_percent(lastValue);
        if (i % 16 == 15) c.refresh();
        spin_microseconds(1000);
    }
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    int64_t applied = c.tempo_changes_applied() - before;
    // the burst is 1,000 busy-waits of 1 ms on the test's own thread, so on a PC busy with other work (builds,
    // other test runs) it takes as long as that thread is kept waiting for a processor: a 3 s limit failed once on such a PC.
    // Only a hang (a call that blocks) must fail here; the count check below is scaled by the measured time.
    check(seconds < 30.0, "tempo throttle: the burst took about a second (no call blocked)");
    // 50 ms apart: no more than seconds * 20 + 1, plus one for the update that hands over the last number.
    check(applied >= 5 && applied <= static_cast<int64_t>(seconds * 20.0) + 3,
        "tempo throttle: 1,000 changes in a second give about twenty changes, not a thousand (" + std::to_string(applied) + " in " + std::to_string(seconds) + " s)");
    check(c.tempo_percent() == lastValue && f.v().tempo_value.value == lastValue, "tempo throttle: the box shows the last number");
    spin_microseconds(80000);
    c.refresh();
    check(c.engine().tempo_scale() == lastValue, "tempo throttle: once the value stops changing, the last number is the one playing");

    // The trailing update: a second change within 50 ms waits for the periodic update.
    spin_microseconds(80000);
    c.set_tempo_percent(130);
    check(c.engine().tempo_scale() == 130, "tempo throttle: a number set after a quiet moment applies at once");
    c.set_tempo_percent(170);
    check(c.tempo_percent() == 170 && c.engine().tempo_scale() == 130, "tempo throttle: a change within 50 ms waits (the box shows it)");
    check(f.v().tempo_readout.find("170 %") != std::string::npos, "tempo throttle: the readout follows the box");
    c.refresh();   // too early: still waiting
    check(c.engine().tempo_scale() == 130, "tempo throttle: an update before the 50 ms have passed does not apply it");
    spin_microseconds(70000);
    c.refresh();
    check(c.engine().tempo_scale() == 170, "tempo throttle: the periodic update applies the waiting number");

    // Pause (and the other transport actions) hand over a waiting number first.
    spin_microseconds(70000);
    c.set_tempo_percent(140);
    c.set_tempo_percent(210);
    check(c.engine().tempo_scale() == 140, "tempo throttle: a number is waiting before the pause");
    c.play_clicked();   // pause
    check(c.engine().state() == engine::PlaybackState::Paused && c.engine().tempo_scale() == 210, "tempo throttle: Pause applies the waiting number");
    // Paused: every change applies at once (nothing is added to the map until playback resumes).
    c.set_tempo_percent(220);
    check(c.engine().tempo_scale() == 220, "tempo throttle: a change while paused applies at once");
    c.play_clicked();   // resume
    check(c.engine().state() == engine::PlaybackState::Playing, "tempo throttle: resumed");

    // The engine's map is full (a very long play-through): the box shows the scale that really plays.
    spin_microseconds(70000);
    for (int i = 0; i < 17000; ++i) c.engine().set_tempo_scale(i % 2 == 0 ? 150 : 250);
    int really = c.engine().tempo_scale();
    check(really == 150 || really == 250, "tempo throttle: the full map keeps the last accepted scale");
    int wanted = really == 150 ? 250 : 150;
    c.set_tempo_percent(wanted);
    check(c.engine().tempo_scale() == really && c.tempo_percent() == really && f.v().tempo_value.value == really,
        "tempo throttle: when the engine refuses a change the box shows the scale that really plays");
    c.stop_clicked();
}

// A device that can be "unplugged": every send fails once `gone` is set.
class UnpluggableOutput : public WatchedOutput {
public:
    std::atomic<bool> gone{ false };
    std::atomic<int> sent{ 0 };
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (gone.load()) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device was unplugged.");
        ++sent;
        return WatchedOutput::send_short(packed);
    }
    // a vanished device refuses the reset and the all-notes-off too (the WinMM panic stops at the first refusal).
    platform::OutputStatus reset() override
    {
        if (gone.load()) { ++refused; return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device was unplugged."); }
        return WatchedOutput::reset();
    }
    platform::OutputStatus panic() override
    {
        if (gone.load()) { ++refused; return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device was unplugged."); }
        return WatchedOutput::panic();
    }
    std::atomic<int> refused{ 0 };
};

// (Android): a device unplugged while playing. With the front end's hook saying "unplugged", playback goes on from
// the frozen position on None without a "Playback error"; without it (a failing cable) the error is shown as before. While
// playing on None the list can be read again so the front end finds the device when it returns.
void test_unplug_while_playing(const std::string& fixtureDir)
{
    for (int pass = 0; pass < 2; ++pass) {
        const bool realUnplug = pass == 0;
        std::vector<std::string> present = { "Fake device A" };
        win32::Win32FileSystem files;
        auto winmm = std::make_shared<UnpluggableOutput>();
        std::atomic<int> asked{ 0 };
        PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.quiet_output_removal = true;
        env.list_devices = [&] {
            std::vector<platform::OutputDeviceInfo> devices(present.size());
            for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
            return devices;
        };
        env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        env.output_unplugged = [&] { ++asked; return realUnplug; };
        env.pointer_size = static_cast<int>(sizeof(void*));
        PlayerController c(env);
        const std::string tag = realUnplug ? "unplug while playing: " : "failing cable while playing: ";
        c.open_file(fixtureDir + "\\tempo-changes.mid");
        for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        check(c.has_song(), tag + "fixture loads");
        c.set_tempo_percent(10);   // ten times slower: long enough to unplug in the middle
        c.select_output(1);
        c.take_messages();
        c.play_clicked();
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing on the device");
        for (int i = 0; i < 6000 && winmm->sent.load() < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(winmm->sent.load() >= 3, tag + "the device received notes");
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        c.take_messages();
        winmm->gone.store(true);
        std::vector<UiMessage> messages;
        for (int i = 0; i < 6000 && asked.load() == 0 && messages.empty(); ++i) {
            c.pump();
            std::vector<UiMessage> m = c.take_messages();
            messages.insert(messages.end(), m.begin(), m.end());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(asked.load() >= 1, tag + "the front end is asked whether the device was unplugged");
        if (realUnplug) {
            check(messages.empty(), tag + "no message at all");
            check(c.output_selection() == 0 && c.view().output_selected == 0, tag + "the output is now None");
            check(c.engine().state() == engine::PlaybackState::Playing, tag + "playback goes on");
            const int64_t position = c.engine().snapshot().intended_timeline_microseconds;
            check(position > 0, tag + "from the frozen position, not from the start (" + std::to_string(position) + ")");
            // The list can be read now (selection None) and the device is found again when it returns.
            present = { "Fake device A", "Fake device C" };
            c.refresh_devices();
            check(c.view().output_items.size() == 3 && c.view().output_items[2] == "Fake device C", tag + "the list is read while playing on None");
            check(c.take_messages().empty() && c.engine().state() == engine::PlaybackState::Playing, tag + "reading the list changes nothing");
            winmm->gone.store(false);
            c.select_output(1);   // the front end switches back to the returning device
            check(c.output_selection() == 1 && c.engine().state() == engine::PlaybackState::Playing && c.take_messages().empty(),
                tag + "back on the device, still playing");
            const int before = winmm->sent.load();
            for (int i = 0; i < 6000 && winmm->sent.load() <= before; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            check(winmm->sent.load() > before, tag + "the returning device receives notes again");
        }
        else {
            check(!messages.empty() && messages[0].title == "Playback error", tag + "the error is shown");
            check(c.output_selection() == 1, tag + "the selection stays");
            // the dead device also refuses reset and panic. Stop and the window's close must still work.
            check(!c.engine().has_live_worker(), tag + "the worker has ended");
            c.take_messages();
            c.stop_clicked();
            check(c.take_messages().empty(), tag + "Stop after the failure shows nothing new");
            c.stop_clicked();
            check(c.take_messages().empty(), tag + "a second Stop shows nothing new either");
            check(c.engine().state() == engine::PlaybackState::Stopped, tag + "stopped");
            check(winmm->refused.load() >= 1, tag + "the dead device was really asked to reset or silence");
            check(c.shutdown(), tag + "shutdown() returns true (the window can close)");
            check(c.take_messages().empty(), tag + "no 'still stopping' box at exit");
            check(!winmm->is_open(), tag + "the dead output is closed");
        }
        if (realUnplug) c.stop_clicked();
        // Windows rule unchanged: with no hook the list is not read while playing.
    }
}

// the Windows-style environment (list-based "gone" check, placeholder switched on).
// An unplug during playback: no message, playback goes on on None from a position above 0, and the view ends with the red
// placeholder "<device> (unplugged)", selected. The saved setting keeps the device's name. A failing cable that is still listed
// still shows the error.
// the output list is dropped down while a device is unplugged; the rows on the screen stay as they were until it closes.
void test_output_chosen_from_an_older_list()
{
    std::vector<std::string> present;
    PlayerEnvironment env;
    win32::Win32FileSystem files;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.show_unplugged_placeholder = true;
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<UnpluggableOutput>()); };
    env.list_devices = [&] {
        std::vector<platform::OutputDeviceInfo> devices(present.size());
        for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
        return devices;
    };
    // before, after: the devices when the list was opened and when the row is chosen; start: the row selected before
    struct Case { const char* what; std::vector<std::string> before, after; int start, row; const char* wanted; bool said; };
    const std::vector<Case> cases = {
        { "nothing changed", { "A", "B", "C" }, { "A", "B", "C" }, 1, 3, "C", false },
        { "a device above went", { "A", "B", "C" }, { "B", "C" }, 0, 2, "B", false },
        { "the last row after one above went", { "A", "B", "C" }, { "B", "C" }, 0, 3, "C", false },
        { "a device came in above", { "A", "B" }, { "New", "A", "B" }, 0, 2, "B", false },
        { "None", { "A", "B" }, { "B" }, 2, 0, "None", false },
        { "the second of one name", { "X", "A", "X" }, { "New", "X", "A", "X" }, 0, 3, "X", false },
        { "the chosen one went", { "A", "B", "C" }, { "A", "C" }, 1, 2, "A", true },
        { "the selected one went and is picked", { "A", "B" }, { "B" }, 1, 1, "A (unplugged)", false },
    };
    for (const Case& t : cases) {
        present = t.before;
        PlayerController c(env);
        c.select_output(t.start);
        const std::vector<std::string> shown = c.view().output_items;
        present = t.after;
        c.devices_changed();
        c.take_messages();
        c.select_output_shown(t.row, shown);
        const PlayerView& v = c.view();
        const std::string got = v.output_items[static_cast<size_t>(v.output_selected)];
        const bool none = std::string(t.wanted) == "None" && v.output_selected == 0;
        check(none || got == t.wanted, std::string("older output list, ") + t.what + ": " + got + " (wanted " + t.wanted + ")");
        if (std::string(t.what) == "the second of one name") check(v.output_selected == 4, "older output list: the second X, not the first");
        check(c.take_messages().empty() != t.said, std::string("older output list, ") + t.what + (t.said ? ": said" : ": no message"));
    }
    present = { "A", "B" };   // the waited-for device came back while the list still showed "(unplugged)"
    PlayerController c(env);
    c.select_output(1);
    present = { "B" };
    c.devices_changed();
    const std::vector<std::string> shown = c.view().output_items;
    present = { "A", "B" };
    c.devices_changed();
    c.select_output_shown(static_cast<int>(shown.size()) - 1, shown);
    check(shown.back() == "A (unplugged)" && c.output_selection() == 1, "older output list, the unplugged row after its device came back: that device");
    c.select_output_shown(99, shown);
    c.select_output_shown(-1, shown);
    check(c.output_selection() == 1, "older output list: a row that does not exist changes nothing");
}

void test_unplug_placeholder(const std::string& fixtureDir)
{
    for (int pass = 0; pass < 2; ++pass) {
        const bool realUnplug = pass == 0;
        std::vector<std::string> present = { "Fake device A" };
        win32::Win32FileSystem files;
        auto winmm = std::make_shared<UnpluggableOutput>();
        PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.quiet_output_removal = true;
        env.show_unplugged_placeholder = true;
        env.list_devices = [&] {
            std::vector<platform::OutputDeviceInfo> devices(present.size());
            for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
            return devices;
        };
        env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        PlayerController* cp = nullptr;
        env.output_unplugged = [&] { return cp && cp->selected_output_is_gone(); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        PlayerController c(env);
        cp = &c;
        const std::string tag = realUnplug ? "unplug placeholder: " : "failing cable (still listed): ";
        c.open_file(fixtureDir + "\\tempo-changes.mid");
        for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        c.set_tempo_percent(10);
        c.select_output(1);
        c.take_messages();
        c.play_clicked();
        for (int i = 0; i < 6000 && winmm->sent.load() < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        c.take_messages();
        check(c.engine().state() == engine::PlaybackState::Playing && winmm->sent.load() >= 3, tag + "playing before the unplug (sent " + std::to_string(winmm->sent.load()) + ")");
        winmm->gone.store(true);
        if (realUnplug) present.clear();
        std::vector<UiMessage> messages;
        for (int i = 0; i < 6000 && messages.empty() && !(realUnplug && c.view().output_items.back().find("(unplugged)") != std::string::npos); ++i) {
            c.pump();
            std::vector<UiMessage> m = c.take_messages();
            messages.insert(messages.end(), m.begin(), m.end());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (realUnplug) {
            check(messages.empty(), tag + "no message at all (" + (messages.empty() ? std::string("none") : messages[0].title + ": " + messages[0].text) + ")");
            const PlayerView& v = c.view();
            check(c.engine().state() == engine::PlaybackState::Playing, tag + "playback goes on (" + std::string(engine::playback_state_name(c.engine().state())) + " items=" + std::to_string(v.output_items.size()) + ")");
            check(c.engine().snapshot().intended_timeline_microseconds > 0, tag + "from a position above 0");
            check(v.output_items.size() == 2 && v.output_items.back() == "Fake device A (unplugged)", tag + "the last entry is the placeholder");
            check(v.output_selected == 1 && c.output_selection() == 0, tag + "the placeholder is selected and the output is None");
            check(v.state_text.find("Fake device A unplugged; no sound until it is plugged in again") != std::string::npos, tag + "status text (" + v.state_text + ")");
            c.select_output(1);   // the placeholder itself
            check(c.view().output_selected == 1 && c.output_selection() == 0 && c.take_messages().empty() && c.engine().state() == engine::PlaybackState::Playing,
                tag + "selecting the placeholder changes nothing");
            c.stop_clicked();
            check(c.view().output_items.size() == 2 && c.view().output_selected == 1, tag + "after Stop the placeholder is still there");
            check(c.remembered_settings().output_name == "Fake device A", tag + "the saved setting still names the device");
            c.select_output(0);
            check(c.view().output_items.size() == 1 && c.view().output_selected == 0, tag + "picking another output removes the placeholder");
        }
        else {
            check(!messages.empty() && messages[0].title == "Playback error", tag + "the error is shown");
            check(c.view().output_items.size() == 2 && c.output_selection() == 1, tag + "no placeholder, the selection stays");
            c.stop_clicked();
        }
    }
}
std::string write_song_stream();   // defined below (section)

// the unplugged device is listed again: it is selected by itself (playing: live output change with the baseline
// first; stopped: just selected); picking another output ends the waiting; a twin with a different place among same-named
// devices is not taken. Scenarios: 0 playing, 1 stopped, 2 another output picked, 3 twin.
void test_unplug_replug(const std::string& fixtureDir)
{
    const char* names[] = { "replug while playing: ", "replug while stopped: ", "replug after picking None: ", "replug of a twin: " };
    for (int scenario = 0; scenario < 4; ++scenario) {
        const std::string tag = names[scenario];
        std::vector<std::string> present = { "Fake device A" };
        if (scenario == 3) present.push_back("Fake device A");
        win32::Win32FileSystem files;
        auto winmm = std::make_shared<UnpluggableOutput>();
        PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.quiet_output_removal = true;
        env.show_unplugged_placeholder = true;
        env.list_devices = [&] {
            std::vector<platform::OutputDeviceInfo> devices(present.size());
            for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
            return devices;
        };
        env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        PlayerController* cp = nullptr;
        env.output_unplugged = [&] { return cp && cp->selected_output_is_gone(); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        PlayerController c(env);
        cp = &c;
        c.open_file(write_song_stream());   // sets bank, program and volume before its notes, and keeps sending
        for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        c.select_output(scenario == 3 ? 2 : 1);
        c.take_messages();
        c.play_clicked();
        for (int i = 0; i < 6000 && winmm->sent.load() < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        winmm->gone.store(true);
        present.pop_back();   // the selected device (the last one in the list) is unplugged
        std::string lastMsg;
        for (int i = 0; i < 6000 && c.view().output_items.back().find("(unplugged)") == std::string::npos; ++i) {
            c.pump();
            for (const UiMessage& um : c.take_messages()) lastMsg = um.title + ": " + um.text;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(c.view().output_items.back().find("(unplugged)") != std::string::npos && c.output_selection() == 0, tag + "unplugged: placeholder, output None (state " + std::string(engine::playback_state_name(c.engine().state())) + ", last item " + c.view().output_items.back() + ", msg " + lastMsg + ")");
        if (scenario == 1) { c.stop_clicked(); check(c.view().output_items.back().find("(unplugged)") != std::string::npos, tag + "placeholder after Stop"); }
        if (scenario == 2) c.select_output(0);
        if (scenario == 3) {   // only the first device of that name is listed: the twin that went is not taken
            c.devices_changed();
            check(c.output_selection() == 0 && c.view().output_items.back().find("(unplugged)") != std::string::npos && c.engine().state() == engine::PlaybackState::Playing,
                tag + "the other device of the same name is not taken");
        }
        present.push_back("Fake device A");   // the device is plugged in again
        winmm->clear_all();   // nothing sends to it now: the song plays on None
        winmm->gone.store(false);
        c.devices_changed();   // the device is listed again
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        c.pump();
        const std::vector<UiMessage> msgs = c.take_messages();
        const PlayerView& v = c.view();
        if (scenario == 2) {
            check(c.output_selection() == 0 && v.output_items.size() == 2 && winmm->messages.empty() && msgs.empty(), tag + "another output was picked: nothing changes");
            c.stop_clicked();
            continue;
        }
        const int want = scenario == 3 ? 2 : 1;
        check(msgs.empty(), tag + "no message");
        check(c.output_selection() == want && v.output_selected == want && v.output_items.size() == present.size() + 1, tag + "the device is selected, the placeholder is gone");
        if (scenario == 1) {
            check(c.engine().state() == engine::PlaybackState::Stopped && winmm->messages.empty(), tag + "stays stopped, nothing sent");
            c.play_clicked();
        }
        else {
            check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing");
        }
        wait_note_on(winmm);   // the messages from here on are the returning device's (cleared above)
        const std::vector<platform::RecordedMessage> got = winmm->seen();
        check(!got.empty(), tag + "the device receives events");
        check(winmm->top_note_on() > 0, tag + "the device receives notes");
        int firstNote = -1, firstAllOff = -1;   // firstAllOff: the first program or controller message (the baseline)
        for (size_t i = 0; i < got.size(); ++i) {
            const platform::RecordedMessage& m = got[i];
            if (m.kind != platform::RecordedMessage::Short) continue;
            const uint32_t status = m.packed & 0xF0, d2 = (m.packed >> 16) & 0x7F;
            if (status == 0x90 && d2 > 0 && firstNote < 0) firstNote = static_cast<int>(i);
            if ((status == 0xB0 || status == 0xC0) && firstAllOff < 0) firstAllOff = static_cast<int>(i);
        }
        std::string dump = std::to_string(got.size()) + " msgs:";
        for (size_t i = 0; i < got.size() && i < 8; ++i) { char b[16]; std::snprintf(b, sizeof b, " %d:%X", static_cast<int>(got[i].kind), got[i].packed); dump += b; }
        check(firstAllOff >= 0 && (firstNote < 0 || firstAllOff < firstNote), tag + "the baseline (bank, program, volume, pan) comes before any note (" + dump + ")");
        c.stop_clicked();
    }
}

// ---------------------------------------------------------------- (DD-280)
// A device that has never seen the song's earlier events gets the song's state at once: on an output switch while
// playing, on Play after a switch while stopped, for a new song on a device kept open from the last one, and when the
// output reports "ready". Every case runs with the "Chase MIDI state" option OFF as well, which it must not depend on.

typedef std::vector<std::pair<uint32_t, std::vector<uint8_t>>> TestEvents;   // absolute tick, bytes

std::string write_test_midi(const std::string& name, const TestEvents& events)
{
    std::vector<uint8_t> track;
    auto vlq = [&track](uint32_t v) {
        uint8_t buf[5]; int n = 0;
        buf[n++] = static_cast<uint8_t>(v & 0x7F);
        while ((v >>= 7) != 0) buf[n++] = static_cast<uint8_t>((v & 0x7F) | 0x80);
        while (n > 0) track.push_back(buf[--n]);
    };
    uint32_t last = 0;
    vlq(0);
    for (int b : { 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20 }) track.push_back(static_cast<uint8_t>(b));   // 500000 us per quarter: 120 bpm
    for (const auto& e : events) {
        vlq(e.first - last);
        last = e.first;
        track.insert(track.end(), e.second.begin(), e.second.end());
    }
    vlq(0);
    for (int b : { 0xFF, 0x2F, 0x00 }) track.push_back(static_cast<uint8_t>(b));
    const uint8_t header[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0, 'M', 'T', 'r', 'k' };
    std::vector<uint8_t> file(header, header + sizeof(header));
    const uint32_t n = static_cast<uint32_t>(track.size());
    for (int shift = 24; shift >= 0; shift -= 8) file.push_back(static_cast<uint8_t>(n >> shift));
    file.insert(file.end(), track.begin(), track.end());
    // The temporary folder: TEMP on Windows, TMPDIR or /tmp elsewhere. Before 12-19 this fell back to "." with a backslash, so on
    // Linux the songs landed in the folder the tests ran from, named ".\midibn-chase-..." (clean-up found four in the project root).
    const char* temp = std::getenv("TEMP");   // NOLINT
    if (!temp) temp = std::getenv("TMPDIR");  // NOLINT
#if defined(_WIN32) || defined(__ANDROID__)
    // Android has no /tmp; run-native-tests.ps1 runs these from their own folder, /data/local/tmp/midibn.
    const std::string dir = temp ? temp : ".";
#else
    const std::string dir = temp ? temp : "/tmp";
#endif
    const std::string path = dir + "/midibn-chase-" + name + ".mid";
    std::ofstream out(path.c_str(), std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    return path;
}

// Song A (10 s): channel 0 bank 8, program 40, volume 90, a note, and at 2 s program 73; channel 1 program 24, pan 20, a note.
std::string write_song_a()
{
    TestEvents e = {
        { 0, { 0xB0, 0x00, 0x08 } }, { 0, { 0xC0, 0x28 } }, { 0, { 0xB0, 0x07, 0x5A } }, { 0, { 0xC1, 0x18 } },
        { 0, { 0xB1, 0x0A, 0x14 } }, { 0, { 0x90, 0x3C, 0x64 } }, { 0, { 0x91, 0x3E, 0x64 } },
        { 1920, { 0xC0, 0x49 } },
        { 9600, { 0x80, 0x3C, 0x40 } }, { 9600, { 0x81, 0x3E, 0x40 } } };
    return write_test_midi("song-a", e);
}

// bank, program and volume at the start, then a note every 0.1 s for 10 s (events keep coming, so an unplug shows).
std::string write_song_stream()
{
    TestEvents e = { { 0, { 0xB0, 0x00, 0x08 } }, { 0, { 0xC0, 0x28 } }, { 0, { 0xB0, 0x07, 0x5A } } };
    for (uint32_t t = 96; t <= 9600; t += 96) {
        e.push_back({ t, { 0x90, 0x3C, 0x64 } });
        e.push_back({ t + 48, { 0x80, 0x3C, 0x40 } });
    }
    return write_test_midi("song-stream", e);
}

// Song B (10 s): channel 0 only a note (sets nothing); channel 2 program 5 before its note.
std::string write_song_b()
{
    TestEvents e = {
        { 0, { 0x90, 0x3C, 0x64 } }, { 0, { 0xC2, 0x05 } }, { 0, { 0x92, 0x40, 0x64 } },
        { 9600, { 0x80, 0x3C, 0x40 } }, { 9600, { 0x82, 0x40, 0x40 } } };
    return write_test_midi("song-b", e);
}

std::vector<uint32_t> short_messages(const WatchedOutput& o, size_t from = 0)
{
    const std::vector<platform::RecordedMessage> m = o.seen();
    std::vector<uint32_t> result;
    for (size_t i = from; i < m.size(); ++i)
        if (m[i].kind == platform::RecordedMessage::Short) result.push_back(m[i].packed);
    return result;
}

uint32_t packed3(int status, int d1, int d2 = 0) { return static_cast<uint32_t>(status | (d1 << 8) | (d2 << 16)); }

// Index of the first message with this status byte and first data byte (second data byte too when d2 >= 0); -1 if none.
int index_of(const std::vector<uint32_t>& m, int status, int d1, int d2 = -1, size_t from = 0)
{
    for (size_t i = from; i < m.size(); ++i) {
        if ((m[i] & 0xFFu) != static_cast<uint32_t>(status) || ((m[i] >> 8) & 0xFFu) != static_cast<uint32_t>(d1)) continue;
        if (d2 >= 0 && ((m[i] >> 16) & 0xFFu) != static_cast<uint32_t>(d2)) continue;
        return static_cast<int>(i);
    }
    return -1;
}
int count_of(const std::vector<uint32_t>& m, int status, int d1, int d2 = -1)
{
    int n = 0;
    for (size_t i = 0; i < m.size(); ++i) {
        if ((m[i] & 0xFFu) != static_cast<uint32_t>(status) || ((m[i] >> 8) & 0xFFu) != static_cast<uint32_t>(d1)) continue;
        if (d2 >= 0 && ((m[i] >> 16) & 0xFFu) != static_cast<uint32_t>(d2)) continue;
        ++n;
    }
    return n;
}

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

bool load_song(Fixture& f, const std::string& path)
{
    f.controller->open_file(path);
    return f.wait_loaded(10000);
}

// one output that stands for two devices, only the second of which may take long to open.
class TwoDeviceOutput : public SlowOpenOutput {
public:
    bool open_may_block() const override { return true; }   // "one of them may"
    bool open_may_block_for(uint32_t id) const override { return id != 0; }
};

void test_open_beside_window_asks_the_chosen_device()
{
    std::shared_ptr<TwoDeviceOutput> two = std::make_shared<TwoDeviceOutput>();
    g_fixture_winmm = two;
    Fixture f;
    g_fixture_winmm.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "open asks the chosen device: song loads");
    for (int item = 1; item <= 2; ++item) {
        c.select_output(item);
        c.play_clicked();
        for (int i = 0; i < 6000 && c.output_opening(); ++i) { sleep_ms(5); c.pump(); }
        check(two->opens.load() == item, "open asks the chosen device: device " + std::to_string(item) + " opened once");
        check(two->opened_off_window.load() == (item == 2), item == 1 ? "open asks the chosen device: a quick device opens on the window's thread though another may be slow"
                                                                       : "open asks the chosen device: a slow device opens beside the window");
        c.stop_clicked();
        for (int i = 0; i < 6000 && f.v().state_text.find("Stopp") == 0 && !f.v().play_enabled; ++i) { sleep_ms(5); c.pump(); }
    }
}

// a slow output opens off the window thread; Play, Stop meanwhile, a failed open and a change while playing.
void test_slow_output_open()
{
    std::shared_ptr<SlowOpenOutput> slow = std::make_shared<SlowOpenOutput>();
    g_fixture_winmm = slow;
    Fixture f;
    g_fixture_winmm.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "slow open: song loads");
    c.select_output(1);
    c.take_messages();
    auto pumpUntilOpen = [&](int ms) {
        for (int i = 0; i < ms / 5 && c.output_opening(); ++i) { sleep_ms(5); c.pump(); }
        return !c.output_opening();
    };
    auto timed = [](const std::function<void()>& action) {
        const auto t0 = std::chrono::steady_clock::now();
        action();
        return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    };

    // 1. Play: returns at once, shows Opening, starts when open
    slow->hold = true;
    long ms = timed([&] { c.play_clicked(); });
    check(ms < 10000, "slow open: Play returns while the output opens (held 20 s at most; " + std::to_string(ms) + " ms)");
    check(c.output_opening() && f.v().state_text.find("Opening Fake device A") == 0, "slow open: shown as opening (" + f.v().state_text + ")");
    check(!f.v().play_enabled && f.v().stop_enabled, "slow open: Play greyed, Stop available while opening");
    c.play_clicked();   // a second press meanwhile changes nothing
    slow->hold = false;
    check(pumpUntilOpen(30000), "slow open: open finishes");
    check(slow->opened_off_window.load(), "slow open: open() ran off the window thread");
    check(f.v().state_text == "Playing", "slow open: playback starts when open (" + f.v().state_text + ")");
    check(c.take_messages().empty(), "slow open: no message");

    // 2. a change of output while playing reopens off the window thread and carries on
    slow->hold = true;
    ms = timed([&] { c.select_output(2); });
    check(ms < 10000 && c.output_opening(), "slow open: output change returns while the new output opens (" + std::to_string(ms) + " ms)");
    slow->hold = false;
    check(pumpUntilOpen(30000) && f.v().state_text == "Playing", "slow open: playback goes on on the new output (" + f.v().state_text + ")");
    c.stop_clicked();
    check(f.v().state_text == "Stopped", "slow open: stopped");

    // 3. Stop while opening: nothing starts, the output stays open for the next Play
    slow->close();
    c.select_output(1);
    slow->hold = true;
    c.play_clicked();
    check(c.output_opening(), "slow open: opening again");
    c.stop_clicked();
    check(!f.v().stop_enabled, "slow open: Stop pressed once is enough");
    slow->hold = false;
    check(pumpUntilOpen(30000) && f.v().state_text == "Stopped", "slow open: Stop during the open: nothing plays (" + f.v().state_text + ")");
    check(c.take_messages().empty(), "slow open: no message after Stop during the open");

    // 4. a failed open gives the usual message
    slow->close();
    slow->fail_open = true;
    c.select_output(2);
    c.play_clicked();
    check(pumpUntilOpen(30000), "slow open: failing open finishes");
    std::vector<UiMessage> msgs = c.take_messages();
    check(msgs.size() == 1 && msgs[0].title == "Unable to start playback", "slow open: a failed open gives the usual message");
    check(f.v().state_text == "Stopped" && f.v().play_enabled, "slow open: Play available again after the failure");
    slow->fail_open = false;
    slow->open_delay_ms = 0;
}

// (REVIEW14 3): closing after Stop reset the output a second time (dispose -> unload -> a stop with no worker
// started another background reset: SnappySynth 3-4 s more), and so did every file opened after a Stop. Once the final reset
// has run and nothing was sent since, the output is not reset again.
void test_no_second_reset_after_stop()
{
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "one reset: song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.take_messages();
    c.play_clicked();
    bool playing = false;
    for (int i = 0; i < 6000 && !playing; ++i) { sleep_ms(5); c.pump(); playing = f.v().state_text == "Playing" && slow->sends.load() > 0; }
    check(playing, "one reset: playing and sending on KDMAPI (" + f.v().state_text + ")");
    c.stop_clicked();
    for (int i = 0; i < 6000 && (c.engine().has_live_worker() || c.engine().final_reset_running_milliseconds() != 0); ++i) { sleep_ms(5); c.pump(); }
    const int resetsAfterStop = slow->resets.load();
    check(resetsAfterStop >= 1, "one reset: Stop reset the output");
    check(load_song(f, write_song_a()), "one reset: a file opened after Stop loads");
    for (int i = 0; i < 6000 && c.engine().final_reset_running_milliseconds() != 0; ++i) sleep_ms(5);
    check(slow->resets.load() == resetsAfterStop, "one reset: opening a file after Stop does not reset again (" +
        std::to_string(slow->resets.load() - resetsAfterStop) + " more)");
    check(c.shutdown(), "one reset: the window closes");
    check(slow->resets.load() == resetsAfterStop, "one reset: closing after Stop does not reset again (" +
        std::to_string(slow->resets.load() - resetsAfterStop) + " more)");
}

// (REVIEW7 2): an automated --open run fails only on the load's own error, read from last_load_failed().
void test_last_load_failed_flag()
{
    Fixture f;
    PlayerController& c = *f.controller;
    check(!c.last_load_failed(), "load flag: clear at start");
    c.open_file("no-such-dir/missing-file.mid");
    for (int i = 0; i < 2000 && c.loading(); ++i) { sleep_ms(5); c.pump(); }
    check(c.last_load_failed() && !c.has_song(), "load flag: set when the file cannot be loaded");
    check(load_song(f, write_song_a()), "load flag: a good file loads");
    check(!c.last_load_failed(), "load flag: cleared by the next load");
}

// the races found in m2-after-ss with SnappySynth, whose reset takes seconds and runs in the background after a
// stop. The front end here pumps only when woken, as the Win32 window does (pump() runs on WM_MIDIBN_WAKE only).
// the window closed 0.5 s after Stop while SnappySynth's final reset (3-4 s) still ran on the worker thread:
// dispose() called that a worker that did not stop, shutdown() returned false and the window stayed open for good (final.ps1
// 4:14 PM 12-11, 6 of 6 SnappySynth runs). shutdown() now waits for that reset (with a limit) and then closes.
void test_close_during_final_reset()
{
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "close during reset: song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.take_messages();
    c.play_clicked();
    bool playing = false;
    for (int i = 0; i < 6000 && !playing; ++i) { sleep_ms(5); c.pump(); playing = f.v().state_text == "Playing" && slow->sends.load() > 0; }
    check(playing, "close during reset: playing and sending on KDMAPI (" + f.v().state_text + ")");
    slow->hold = true;
    c.stop_clicked();
    wait_until([&] { return slow->in_reset.load(); });
    check(slow->in_reset.load(), "close during reset: Stop's final reset is running");
    const int closesBefore = slow->closes.load();
    std::thread release([&] { sleep_ms(1500); slow->hold = false; });   // shutdown() blocks this thread
    const bool closed = c.shutdown();
    release.join();
    check(closed, "close during reset: shutdown() closes while Stop's final reset runs (was refused: 'did not stop in time')");
    check(!slow->in_reset.load(), "close during reset: the reset ended before the output was closed");
    check(slow->closes.load() > closesBefore, "close during reset: the KDMAPI output was closed");
    check(slow->calls_during_reset.load() == 0, "close during reset: no call into the provider during its reset");
}

// (project decision of 12-11): the window closes through begin_shutdown(), which runs shutdown()
// on a thread of its own, so the window thread is free while Stop's final reset (1.5 s here) and a slow close (1 s) finish.
void test_close_off_window_thread()
{
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "slow close: song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.take_messages();
    c.play_clicked();
    bool playing = false;
    for (int i = 0; i < 6000 && !playing; ++i) { sleep_ms(5); c.pump(); playing = f.v().state_text == "Playing" && slow->sends.load() > 0; }
    check(playing, "slow close: playing and sending on KDMAPI (" + f.v().state_text + ")");
    check(c.closing_output_name() == "KDMAPI", "slow close: the closing text names the output (" + c.closing_output_name() + ")");
    slow->hold = true;
    slow->close_ms.store(1000);
    c.stop_clicked();
    wait_until([&] { return slow->in_reset.load(); });
    check(slow->in_reset.load(), "slow close: Stop's final reset is running");
    const int closesBefore = slow->closes.load();
    std::atomic<int> done{ 0 };
    const auto t0 = std::chrono::steady_clock::now();
    const bool started = c.begin_shutdown([&done] { ++done; });
    const long beginMs = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    check(started, "slow close: begin_shutdown starts its thread");
    check(slow->in_reset.load() && done.load() == 0, "slow close: begin_shutdown returns at once, the reset still held (" + std::to_string(beginMs) + " ms)");
    check(c.shutdown_running(), "slow close: the shutdown thread runs");
    check(c.begin_shutdown([&done] { done += 100; }), "slow close: a second close while waiting is accepted and does nothing");
    // the window thread stays free: it waits here in small steps, as a message loop would
    // the wait is timed by the clock from the start of the close, not by counting 10 ms steps: on a busy PC each
    // sleep takes longer than 10 ms, the count fell short (770 and 940 ms) of the time really waited, and the 1,000 ms
    // check failed although the close had waited for the 1.5 s reset and the 1 s close.
    sleep_ms(1500);
    check(done.load() == 0 && slow->closes.load() == closesBefore, "slow close: nothing is closed while the reset runs");
    slow->hold = false;
    long waitedMs = 0;
    while (done.load() == 0 && waitedMs < 15000) {
        sleep_ms(10);
        waitedMs = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    check(done.load() == 1, "slow close: the done callback ran once (" + std::to_string(done.load()) + ")");
    check(waitedMs >= 1000, "slow close: the close waited for the reset and the slow close (" + std::to_string(waitedMs) + " ms)");
    const bool closed = c.finish_shutdown();
    check(closed, "slow close: finish_shutdown reports the close done");
    check(!c.shutdown_running(), "slow close: no shutdown thread afterwards");
    check(slow->closes.load() > closesBefore, "slow close: the KDMAPI output was closed");
    check(slow->calls_during_reset.load() == 0, "slow close: no call into the provider during its reset");
}

// the window closed WHILE playing (no Stop first). shutdown()'s own stop left the worker's final reset only
// the 300 ms grace, then dispose() reported "MIDI output is still stopping" and the close failed (SnappySynth, 12-12).
void test_close_while_playing_slow_reset()
{
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "close while playing: song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.take_messages();
    c.play_clicked();
    bool playing = false;
    for (int i = 0; i < 6000 && !playing; ++i) { sleep_ms(5); c.pump(); playing = f.v().state_text == "Playing" && slow->sends.load() > 0; }
    check(playing, "close while playing: playing and sending on KDMAPI (" + f.v().state_text + ")");
    slow->hold = true;
    const int closesBefore = slow->closes.load();
    std::atomic<int> done{ 0 };
    const auto t0 = std::chrono::steady_clock::now();
    check(c.begin_shutdown([&done] { ++done; }), "close while playing: begin_shutdown starts its thread");
    wait_until([&] { return slow->in_reset.load(); });
    sleep_ms(1500);
    check(done.load() == 0 && slow->closes.load() == closesBefore, "close while playing: nothing is closed while the reset runs");
    slow->hold = false;
    long waitedMs = 0;   // real time (a sleep_ms(10) step can take longer than 10 ms)
    while (done.load() == 0 && waitedMs < 15000) {
        sleep_ms(10);
        waitedMs = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    check(done.load() == 1, "close while playing: the done callback ran (" + std::to_string(waitedMs) + " ms)");
    check(waitedMs >= 1400, "close while playing: the close waited for the 1.5 s final reset (" + std::to_string(waitedMs) + " ms)");
    const bool closed = c.finish_shutdown();
    check(closed, "close while playing: finish_shutdown reports the close done");
    const auto messages = c.take_messages();
    check(messages.empty(), "close while playing: no 'still stopping' box (" +
        (messages.empty() ? std::string() : messages[0].title) + ")");
    check(slow->closes.load() > closesBefore, "close while playing: the KDMAPI output was closed");
    check(slow->calls_during_reset.load() == 0, "close while playing: no call into the provider during its reset");
}

void test_background_reset_races()
{
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "reset races: song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.take_messages();
    auto pumpUntil = [&](const std::function<bool()>& done, int ms) {
        for (int i = 0; i < ms / 5; ++i) { if (done()) return true; sleep_ms(5); c.pump(); }
        return done();
    };
    // The last wake count seen is kept across calls: a wake that comes between an action and the next call (a busy PC can
    // hold this thread for a while there) is then pumped at once instead of being waited for again.
    int seen = f.wakes.load();
    auto pumpOnWake = [&](const std::function<bool()>& done, int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            if (done()) return true;
            sleep_ms(5);
            const int w = f.wakes.load();
            if (w != seen) { seen = w; c.pump(); }
        }
        return done();
    };
    auto timed = [](const std::function<void()>& action) {
        const auto t0 = std::chrono::steady_clock::now();
        action();
        return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    };
    auto playing = [&] { return f.v().state_text == "Playing"; };
    // The run has sent (a run stopped before its first send leaves the reset to the earlier one: none here).
    auto sending = [&](const char* what) {
        const int mark = slow->sends.load();
        check(pumpUntil([&] { return slow->sends.load() > mark; }, 30000), (std::string("reset races: sending ") + what).c_str());
    };
    c.play_clicked();
    check(pumpUntil(playing, 30000), "reset races: playing on KDMAPI (" + f.v().state_text + ")");
    sending("on KDMAPI");

    // 1. Play pressed while the Stop's reset runs starts when that reset ends: the engine wakes the front end.
    slow->hold = true;
    long ms = timed([&] { c.stop_clicked(); });
    check(wait_until([&] { return slow->in_reset.load(); }), "reset races: Stop returns while the reset runs (" + std::to_string(ms) + " ms)");
    c.play_clicked();
    slow->hold = false;
    check(pumpOnWake(playing, 30000), "reset races: Play pressed during the reset starts after it (" + f.v().state_text + ")");

    // 2. KDMAPI off while playing during the reset: nothing calls into the provider until its reset is over (the close waits).
    sending("after the reset");
    const int closes0 = slow->closes.load();
    slow->hold = true;
    ms = timed([&] { c.set_kdmapi(false); });
    check(wait_until([&] { return slow->in_reset.load(); }), "reset races: KDMAPI off returns while the reset runs (" + std::to_string(ms) + " ms)");
    slow->hold = false;
    check(pumpOnWake([&] { return !slow->in_reset.load() && slow->closes.load() > closes0 && !c.output_opening() && playing(); }, 30000),
        "reset races: KDMAPI closed after its reset, playback goes on (" + f.v().state_text + ")");
    check(slow->calls_during_reset.load() == 0,
        "reset races: no call into the provider during its reset (" + std::to_string(slow->calls_during_reset.load()) + ")");

    // 3. While stopped: KDMAPI on, play, Stop with a slow reset, then KDMAPI off and on during it; Play then works.
    c.set_kdmapi(true);
    check(pumpOnWake([&] { return !c.output_opening() && playing(); }, 30000), "reset races: back on KDMAPI (" + f.v().state_text + ")");
    c.stop_clicked();   // a fast reset; Play starts the song again from its start, which sends at once
    c.play_clicked();
    check(pumpOnWake(playing, 30000), "reset races: playing again on KDMAPI (" + f.v().state_text + ")");
    sending("back on KDMAPI");
    slow->hold = true;
    c.stop_clicked();
    check(wait_until([&] { return slow->in_reset.load(); }), "reset races: the Stop's reset runs");
    ms = timed([&] { c.set_kdmapi(false); c.set_kdmapi(true); });
    check(slow->in_reset.load(), "reset races: KDMAPI off and on while the reset runs return at once (" + std::to_string(ms) + " ms)");
    slow->hold = false;
    check(pumpOnWake([&] { return !slow->in_reset.load() && !c.output_opening(); }, 30000), "reset races: the reopen finishes");
    check(slow->calls_during_reset.load() == 0,
        "reset races: still no call during a reset (" + std::to_string(slow->calls_during_reset.load()) + ")");
    check(slow->is_open(), "reset races: KDMAPI open again");
    c.play_clicked();
    check(pumpOnWake(playing, 30000), "reset races: Play after KDMAPI off and on (" + f.v().state_text + ")");
    c.stop_clicked();
    pumpUntil([&] { return !slow->in_reset.load(); }, 30000);
    sleep_ms(50);
    c.pump();
    check(c.take_messages().empty(), "reset races: no message");
}

// Play pressed after the Stop's final reset has ended but before the worker has released itself (a busy PC
// can hold it there; the test hook holds it 600 ms) waits for that release and starts, with no "still stopping" box.
void test_play_in_worker_exit_gap()
{
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "exit gap: song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.take_messages();
    auto pumpUntil = [&](const std::function<bool()>& done, int ms) {
        for (int i = 0; i < ms / 5; ++i) { if (done()) return true; sleep_ms(5); c.pump(); }
        return done();
    };
    auto playing = [&] { return f.v().state_text == "Playing"; };
    c.play_clicked();
    check(pumpUntil(playing, 30000), "exit gap: playing (" + f.v().state_text + ")");
    const int mark = slow->sends.load();
    check(pumpUntil([&] { return slow->sends.load() > mark; }, 30000), "exit gap: sending");
    engine::EngineCore::set_test_exit_release_delay_ms(3000);
    slow->reset_ms = 100;
    const int resetsBefore = slow->resets.load();
    c.stop_clicked();
    // No pumping here: only the engine's own wake may start the Play below.
    for (int i = 0; i < 6000 && !(slow->resets.load() > resetsBefore && !slow->in_reset.load()); ++i) sleep_ms(5);
    const bool inGap = slow->resets.load() > resetsBefore && !slow->in_reset.load() &&
        c.engine().final_reset_running_milliseconds() == 0 && c.engine().has_live_worker();
    check(inGap, "exit gap: the reset is over and the worker has not released itself yet");
    c.play_clicked();
    const auto messages = c.take_messages();
    check(messages.empty(), "exit gap: no box on Play (" + (messages.empty() ? std::string() : messages[0].title) + ")");
    int seen = f.wakes.load();
    bool started = false;
    for (int i = 0; i < 6000 && !started; ++i) {
        sleep_ms(5);
        const int w = f.wakes.load();
        if (w != seen) { seen = w; c.pump(); }
        started = playing();
    }
    check(started, "exit gap: Play starts once the worker has released itself (" + f.v().state_text + ")");
    engine::EngineCore::set_test_exit_release_delay_ms(0);
    c.stop_clicked();
    pumpUntil([&] { return !c.engine().has_live_worker(); }, 30000);
    c.take_messages();
}

void test_chase_on_output_switch(bool chaseOption)
{
    const std::string tag = std::string("chase on switch (option ") + (chaseOption ? "on" : "off") + "): ";
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), tag + "song A loads");
    if (c.chase_enabled() != chaseOption) c.toggle_state_chase();
    c.set_tempo_percent(10);   // the song's program change at 2 s comes ten times later
    c.select_output(1);
    c.play_clicked();
    wait_note_on(f.winmm);   // the first device has the song's start: only the chase can give the new one its state
    check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing on the first device");
    c.set_kdmapi(true);   // the switch: a new device that has not seen anything of the song
    check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing after the switch");
    wait_until([&] { return f.kdmapi->shorts(0xC0, 40) > 0 && f.kdmapi->shorts(0xB0, 0, 8) > 0 && f.kdmapi->shorts(0xB0, 7, 90) > 0 &&
        f.kdmapi->shorts(0xC1, 24) > 0 && f.kdmapi->shorts(0xB1, 10, 20) > 0; });
    c.stop_clicked();
    const std::vector<uint32_t> m = short_messages(*f.kdmapi);
    check(index_of(m, 0xC0, 40) >= 0, tag + "the new device got program 40 on channel 1");
    check(index_of(m, 0xB0, 0, 8) >= 0, tag + "... and bank 8");
    check(index_of(m, 0xB0, 7, 90) >= 0, tag + "... and volume 90");
    check(index_of(m, 0xC1, 24) >= 0 && index_of(m, 0xB1, 10, 20) >= 0, tag + "... and channel 2's program 24 and pan 20");
    const int reset = index_of(m, 0xB0, 121);
    check(reset >= 0 && reset < index_of(m, 0xC0, 40), tag + "reset all controllers comes first");
    const int firstNote = index_of(m, 0x90, 0x3C);
    check(firstNote < 0 || index_of(m, 0xC0, 40) < firstNote, tag + "the state comes before any note");
}

void test_chase_play_after_switch_while_stopped()
{
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "chase stopped switch: song A loads");
    c.toggle_state_chase();   // option off
    check(!c.chase_enabled(), "chase stopped switch: option off");
    c.select_output(1);
    c.play_clicked();
    wait_note_on(f.winmm);
    c.stop_clicked();
    // Control: same device, option off, Play at a later position: no chase (the option's own meaning is kept).
    c.seek_to(5000000);
    c.play_clicked();
    sleep_ms(150);
    c.stop_clicked();
    check(index_of(short_messages(*f.winmm), 0xC0, 73) < 0, "chase stopped switch: same device, option off: no chase at Play");
    // The switch while stopped, then Play at 5 s.
    c.set_kdmapi(true);
    c.seek_to(5000000);
    c.play_clicked();
    wait_until([&] { return f.kdmapi->shorts(0xC0, 73) > 0 && f.kdmapi->shorts(0xB0, 0, 8) > 0 && f.kdmapi->shorts(0xC1, 24) > 0; });
    c.stop_clicked();
    const std::vector<uint32_t> m = short_messages(*f.kdmapi);
    check(index_of(m, 0xC0, 73) >= 0, "chase stopped switch: the new device got the program in force at 5 s (73)");
    check(index_of(m, 0xC0, 40) < 0, "chase stopped switch: not the earlier program 40");
    check(index_of(m, 0xB0, 0, 8) >= 0 && index_of(m, 0xC1, 24) >= 0, "chase stopped switch: bank 8 and channel 2's program 24 too");
    // Play again on the same device: nothing more than before.
    const size_t before = f.kdmapi->count();
    c.seek_to(5000000);
    c.play_clicked();
    sleep_ms(150);
    c.stop_clicked();
    check(index_of(short_messages(*f.kdmapi, before), 0xC0, 73) < 0, "chase stopped switch: the next Play on that device does not repeat it");
}

// "late messages isn't resetting on seek as the rest of statistics do"): a seek and "Reset statistics" tell the
// output to start its own counts (late messages, sound gaps) again, and so does Play from stop (the output stays open after Stop); Stop does not.
void test_seek_restarts_output_statistics()
{
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "song A loads");
    c.select_output(1);
    c.play_clicked();
    wait_note_on(f.winmm);
    check(f.winmm->statistics_restarts.load() == 1, "Play starts the output's statistics once");
    c.seek_to(5000000);
    check(f.winmm->statistics_restarts.load() == 2, "a seek restarts the output's own statistics (late messages)");
    c.seek_by(-1000000);
    check(f.winmm->statistics_restarts.load() == 3, "so does every further seek");
    c.reset_statistics_clicked();
    check(f.winmm->statistics_restarts.load() == 4, "and Reset statistics");
    c.stop_clicked();
    check(f.winmm->statistics_restarts.load() == 4, "Stop does not");
    // A new song on the same output is told to it (the FM synth's level meter starts again), also with an ordinary Play; the same song again is not.
    check(f.winmm->new_songs.load() == 1, "new song: the first song's Play tells the output");
    c.play_clicked();
    sleep_ms(50);
    check(f.winmm->statistics_restarts.load() == 5, "Play after Stop starts the output's statistics again, although the output stayed open");
    c.stop_clicked();
    check(f.winmm->new_songs.load() == 1, "new song: Play of the same song again does not");
    check(load_song(f, write_song_a()), "new song: another load");
    c.play_clicked();
    sleep_ms(50);
    c.stop_clicked();
    check(f.winmm->new_songs.load() == 2, "new song: the next loaded song's Play tells it");
}

void test_old_song_released_after_next_load(bool tempoChanged)
{
    // after opening another file the first song must not stay in memory.
    const std::string tag = std::string("old song released (tempo ") + (tempoChanged ? "150 %" : "100 %") + "): ";
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), tag + "song A loads");
    c.select_output(1);
    if (tempoChanged) c.set_tempo_percent(150);
    c.play_clicked();
    check(wait_note_on(f.winmm), tag + "song A played");
    c.stop_clicked();
    std::weak_ptr<const Song> weakA = c.song();
    check(!weakA.expired(), tag + "song A is alive while loaded");
    check(load_song(f, write_song_b()), tag + "song B loads");
    check(c.song() != nullptr && weakA.lock() != c.song(), tag + "song B is a different song");
    check(weakA.expired(), tag + "song A has been freed once song B is loaded");
}

void test_clean_start_new_song_on_kept_open_device(bool chaseOption)
{
    const std::string tag = std::string("clean start (option ") + (chaseOption ? "on" : "off") + "): ";
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), tag + "song A loads");
    if (c.chase_enabled() != chaseOption) c.toggle_state_chase();
    c.select_output(1);
    c.play_clicked();
    wait_note_on(f.winmm);
    c.stop_clicked();
    // Same song again on the same device: no baseline.
    size_t mark = f.winmm->count();
    c.play_clicked();
    wait_note_on(f.winmm, mark);
    c.stop_clicked();
    check(count_of(short_messages(*f.winmm, mark), 0xB0, 121) == 0, tag + "the same song again: no reset sent");
    // Song B on the device kept open from song A.
    check(load_song(f, write_song_b()), tag + "song B loads");
    mark = f.winmm->count();
    c.play_clicked();
    wait_until([&] { return f.winmm->shorts(0x92, 0x40, -1, mark) > 0; });   // the last event of song B's start
    c.stop_clicked();
    const std::vector<uint32_t> m = short_messages(*f.winmm, mark);
    const int note = index_of(m, 0x90, 0x3C);
    check(note >= 0, tag + "song B played");
    check(index_of(m, 0xB0, 121) >= 0 && index_of(m, 0xB1, 121) >= 0, tag + "reset all controllers on the channels song A set");
    const int program0 = index_of(m, 0xC0, 0);
    check(program0 >= 0 && program0 < note, tag + "channel 1 back to program 0 before song B's first note");
    check(index_of(m, 0xC1, 0) >= 0 && index_of(m, 0xB0, 0, 0) >= 0 && index_of(m, 0xB0, 7, 100) >= 0,
        tag + "channel 2 too, and bank 0 and volume 100 on channel 1");
    check(index_of(m, 0xC2, 0) < 0 && index_of(m, 0xC2, 5) >= 0, tag + "channel 3: only song B's own program 5 (it sets it before its note)");
    check(f.winmm->is_open(), tag + "the device stayed open");
}

void test_rechase_when_output_ready()
{
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_a()), "ready re-chase: song A loads");
    c.toggle_state_chase();   // option off
    c.set_tempo_percent(10);   // the song's program change at 2 s comes ten times later
    c.select_output(1);
    c.play_clicked();
    wait_note_on(f.winmm);
    c.output_became_ready();   // the companion finished loading its soundfont while the song plays
    wait_until([&] { return f.winmm->shorts(0xB0, 121) >= 2 && f.winmm->shorts(0xC0, 40) >= 2 && f.winmm->shorts(0xB0, 7, 90) >= 2; });
    c.stop_clicked();
    std::vector<uint32_t> m = short_messages(*f.winmm);
    check(count_of(m, 0xB0, 121) == 2, "ready re-chase: playing: a second reset after the ready event (" + std::to_string(count_of(m, 0xB0, 121)) + ")");
    check(count_of(m, 0xC0, 40) == 2 && count_of(m, 0xB0, 7, 90) == 2, "ready re-chase: playing: the state is sent again (program 40, volume 90)");
    // Paused: it is sent when playback resumes.
    const size_t mark1 = f.winmm->count();
    c.play_clicked();
    wait_note_on(f.winmm, mark1);
    c.play_clicked();   // pause
    check(c.engine().state() == engine::PlaybackState::Paused, "ready re-chase: paused");
    const size_t mark = f.winmm->count();
    c.output_became_ready();
    sleep_ms(100);
    c.play_clicked();   // resume
    wait_until([&] { return f.winmm->shorts(0xB0, 121, -1, mark) > 0 && f.winmm->shorts(0xC0, 40, -1, mark) > 0; });
    c.stop_clicked();
    m = short_messages(*f.winmm, mark);
    check(index_of(m, 0xB0, 121) >= 0 && index_of(m, 0xC0, 40) >= 0, "ready re-chase: paused: sent when playback resumes");
    // Stopped: the next Play sends it, also at a later position with the option off.
    c.output_became_ready();
    c.set_tempo_percent(100);
    c.seek_to(5000000);
    const size_t mark2 = f.winmm->count();
    c.play_clicked();
    wait_until([&] { return f.winmm->shorts(0xC0, 73, -1, mark2) > 0 && f.winmm->shorts(0xB0, 121, -1, mark2) > 0; });
    c.stop_clicked();
    m = short_messages(*f.winmm, mark2);
    check(index_of(m, 0xC0, 73) >= 0 && index_of(m, 0xB0, 121) >= 0, "ready re-chase: stopped: the next Play at 5 s gets the state in force there");
}

// ---------------------------------------------------------------- (step 1.6): every kind of output switch
// The new synth gets the controller and instrument state at once: Direct WinMM on and off, playing and paused; the KDMAPI provider
// switch (a clean reopen and the chase), playing and stopped. Everything with the "Chase MIDI state" option OFF.
void test_chase_every_switch_kind()
{
    {
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, write_song_a()), "switch kinds: song A loads");
        c.toggle_state_chase();
        c.set_tempo_percent(10);
        c.select_output(1);
        c.play_clicked();
        wait_note_on(f.winmm);
        c.toggle_direct_winmm();   // standard WinMM -> Direct WinMM while playing
        wait_until([&] { return f.direct->shorts(0xC0, 40) > 0 && f.direct->shorts(0xB0, 7, 90) > 0 && f.direct->shorts(0xC1, 24) > 0; });
        std::vector<uint32_t> d = short_messages(*f.direct);
        check(index_of(d, 0xC0, 40) >= 0 && index_of(d, 0xB0, 7, 90) >= 0 && index_of(d, 0xC1, 24) >= 0, "switch kinds: standard WinMM -> Direct WinMM (playing): the new path got the state");
        c.toggle_direct_winmm();   // and back
        wait_until([&] { return f.winmm->shorts(0xC0, 40) >= 2; });
        c.stop_clicked();
        check(count_of(short_messages(*f.winmm), 0xC0, 40) == 2, "switch kinds: Direct WinMM -> standard WinMM (playing): the standard path got the state again");
    }
    {
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, write_song_a()), "switch kinds (paused): song A loads");
        c.toggle_state_chase();
        c.select_output(1);
        c.play_clicked();
        wait_note_on(f.winmm);
        c.play_clicked();   // pause
        check(c.engine().state() == engine::PlaybackState::Paused, "switch kinds (paused): paused");
        c.set_kdmapi(true);
        check(c.engine().state() == engine::PlaybackState::Paused, "switch kinds (paused): still paused after the switch");
        c.play_clicked();   // resume: the state is sent now
        wait_until([&] { return f.kdmapi->shorts(0xC0, 40) > 0 && f.kdmapi->shorts(0xB0, 7, 90) > 0; });
        c.stop_clicked();
        const std::vector<uint32_t> k = short_messages(*f.kdmapi);
        check(index_of(k, 0xC0, 40) >= 0 && index_of(k, 0xB0, 7, 90) >= 0, "switch kinds (paused): the new device got the state when playback resumed");
    }
    {   // the KDMAPI provider switch while playing: closed and opened again, the state chase follows
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, write_song_a()), "provider switch: song A loads");
        c.toggle_state_chase();
        c.set_kdmapi(true);
        c.set_tempo_percent(10);
        c.play_clicked();
        wait_note_on(f.kdmapi);
        check(count_of(short_messages(*f.kdmapi), 0xC0, 40) == 1, "provider switch: KDMAPI got the state at the start");
        c.kdmapi_provider_changed();
        wait_until([&] { return f.kdmapi->shorts(0xC0, 40) >= 2; });
        check(c.engine().state() == engine::PlaybackState::Playing, "provider switch: still playing after the switch");
        check(count_of(short_messages(*f.kdmapi), 0xC0, 40) == 2, "provider switch (playing): the reopened output got the state again");
        c.stop_clicked();
    }
    {   // stopped: the stream that Stop left open is closed, and the next Play starts clean with the state
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, write_song_a()), "provider switch (stopped): song A loads");
        c.toggle_state_chase();
        c.set_kdmapi(true);
        c.play_clicked();
        wait_note_on(f.kdmapi);
        c.stop_clicked();
        const size_t markAgain = f.kdmapi->count();
        c.play_clicked();
        wait_note_on(f.kdmapi, markAgain);
        c.stop_clicked();
        const int control = count_of(short_messages(*f.kdmapi), 0xB0, 121);
        c.kdmapi_provider_changed();
        const size_t markNew = f.kdmapi->count();
        c.play_clicked();
        wait_note_on(f.kdmapi, markNew);
        c.stop_clicked();
        check(count_of(short_messages(*f.kdmapi), 0xB0, 121) == control + 1, "provider switch (stopped): the next Play starts clean again (" +
            std::to_string(control) + " -> " + std::to_string(count_of(short_messages(*f.kdmapi), 0xB0, 121)) + ")");
    }
}

// devices_changed() reads the list again in every state, keeps the selection on the same device
// (name + ordinal), never closes the open output, and drops a late Direct answer for an old device number.
static PlayerEnvironment devices_changed_env(win32::Win32FileSystem& files, std::vector<std::string>& present)
{
    PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [&present] {
        std::vector<platform::OutputDeviceInfo> devices(present.size());
        for (size_t i = 0; i < present.size(); ++i) { devices[i].device_id = static_cast<uint32_t>(i); devices[i].name = present[i]; }
        return devices;
    };
    env.pointer_size = static_cast<int>(sizeof(void*));
    return env;
}

void test_devices_changed(const std::string& fixtureDir)
{
    for (int pass = 0; pass < 2; ++pass) {
        const bool playing = pass == 0;
        const std::string tag = playing ? "devices_changed while playing: " : "devices_changed while stopped: ";
        std::vector<std::string> present = { "Fake device A", "Fake device B", "Fake device C" };
        win32::Win32FileSystem files;
        auto winmm = std::make_shared<FakeDirectOutput>();
        PlayerEnvironment env = devices_changed_env(files, present);
        env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        PlayerController c(env);
        c.open_file(fixtureDir + "\\tempo-changes.mid");
        for (int i = 0; i < 2000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        check(c.has_song(), tag + "fixture loads");
        c.set_tempo_percent(10);
        c.select_output(1);   // device A
        c.take_messages();
        c.play_clicked();
        if (playing) check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing on A");
        else c.stop_clicked();
        const int opens = winmm->opens, closes = winmm->closes;
        present = { "Fake device D", "Fake device A", "Fake device C" };   // D plugged in, B unplugged
        c.devices_changed();
        check(c.view().output_items.size() == 4 && c.view().output_items[1] == "Fake device D", tag + "the new list is shown");
        check(c.output_selection() == 2 && c.view().output_selected == 2, tag + "the selection follows A");
        check(winmm->opens == opens && winmm->closes == closes, tag + "the open output is not closed or opened again");
        check(c.take_messages().empty(), tag + "no message");
        if (playing) {
            check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing");
            c.stop_clicked();
        }
    }
    {   // two devices with the same name: the selection keeps its place among them
        std::vector<std::string> present = { "Twin", "Twin" };
        win32::Win32FileSystem files;
        PlayerEnvironment env = devices_changed_env(files, present);
        env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<platform::RecordingMidiOutput>()); };
        PlayerController c(env);
        c.select_output(2);   // the second Twin
        present = { "Other", "Twin", "Twin" };
        c.devices_changed();
        check(c.output_selection() == 3, "devices_changed: the second of two same-named devices stays the second");
    }
    {   // a late Direct answer for an old device number is dropped
        std::vector<std::string> present = { "Fake device A", "Fake device B" };
        win32::Win32FileSystem files;
        std::atomic<bool> release{ false };
        std::atomic<int> probes{ 0 };
        std::atomic<bool> answered{ false };
        PlayerEnvironment env = devices_changed_env(files, present);
        env.probe_direct = [&](uint32_t) {
            const int n = ++probes;
            DirectProbeResult r;
            if (n == 1) {
                while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                r.usable = false;
                r.reason = "stale answer";
                answered.store(true);
            }
            return r;
        };
        env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<platform::RecordingMidiOutput>()); };
        env.create_winmm_direct = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<FakeDirectOutput>()); };
        PlayerController c(env);
        c.select_output(1);   // A, number 0: the first check starts and stays blocked
        for (int i = 0; i < 6000 && probes.load() < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(probes.load() == 1, "devices_changed: the first Direct check is running");
        present = { "Fake device B", "Fake device A" };   // A moves to number 1, B takes number 0
        c.devices_changed();
        release.store(true);
        wait_until([&] { return answered.load(); });   // the answer is stored (or dropped) just after this; the pause below covers it
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        c.select_output(1);   // device B, which now holds number 0: it must be checked itself
        for (int i = 0; i < 6000 && probes.load() < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(probes.load() == 3, "devices_changed: a late Direct answer for an old number is dropped (B was checked itself)");
    }
}

// a note every 0.1 s for 10 s; note i's on and off carry velocity i + 1, so a lost or repeated
// message shows.
std::string write_song_numbered_notes()
{
    TestEvents e = { { 0, { 0xC0, 0x28 } } };
    for (uint32_t i = 0; i < 100; ++i) {
        const uint8_t vel = static_cast<uint8_t>(i + 1);
        e.push_back({ 96 * (i + 1), { 0x90, 0x3C, vel } });
        e.push_back({ 96 * (i + 1) + 48, { 0x80, 0x3C, vel } });
    }
    // on another channel, 10 minutes away: the song is not over however late a busy PC makes the test
    e.push_back({ 576000, { 0xB1, 0x07, 100 } });
    return write_test_midi("numbered-notes", e);
}

// every window-menu playback option and the Queue limit checkbox can be switched while playing
// (and while paused): two live, the others restart playback at the same place. With Drop and with Wait: playing goes on,
// no note is left sounding (a note-on is never followed by another before its note-off or a silencing), and in Wait
// (when the switch keeps Wait) no song message is lost or repeated: the note-ons arrive numbered 1, 2, 3, ... and each
// song note-off once, after its note-on.
void test_menu_toggles_while_playing();

// (DD-417): Wait mode, a simulated output that takes 100 ms a message while one is due every 50 ms, and another device
// chosen while messages wait: the new device goes on with the first message not yet sent; after a seek with the seek's place.
// `slowOpen`: the new device takes a while to open.
void test_output_switch_with_messages_waiting(bool paused, bool seek, bool slowOpen)
{
    const std::string tag = std::string("output changed with messages waiting") + (paused ? ", paused" : "") + (seek ? ", after a seek" : "") + (slowOpen ? ", slow to open" : "") + ": ";
    std::shared_ptr<SlowOpenOutput> slow = std::make_shared<SlowOpenOutput>();
    if (slowOpen) g_fixture_winmm = slow;
    Fixture f;
    g_fixture_winmm.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_numbered_notes()), tag + "song loads");
    c.select_output(1);
    c.set_queue_limit_checked(false);
    c.engine().set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 1000);
    c.engine().set_simulate_slowdown(true);
    c.play_clicked();
    sleep_ms(1500);
    check(c.engine().snapshot().outstanding_events > 3, tag + "messages wait before the switch");
    if (paused) c.play_clicked();
    if (seek && !slowOpen) c.seek_to(5000000);
    slow->hold = slowOpen;
    c.select_output(2);
    if (slowOpen) {
        check(c.output_opening(), tag + "it is opening");
        if (seek) c.seek_to(5000000);
        sleep_ms(300);
        slow->hold = false;
        wait_until([&] { c.pump(); return !c.output_opening(); });
    }
    for (int i = 0; i < 400 && c.engine().state() == engine::PlaybackState::Stopped; ++i) { sleep_ms(5); c.pump(); }
    check(c.engine().state() == (paused ? engine::PlaybackState::Paused : engine::PlaybackState::Playing), tag + "goes on as before the switch");
    if (paused) c.play_clicked();
    sleep_ms(1200);
    c.stop_clicked();
    std::string order;
    int ons = 0, wrong = 0, last = 0, lastOff = 0, jumps = 0;
    for (const platform::RecordedMessage& r : f.winmm->messages) {
        if (r.kind != platform::RecordedMessage::Short || (r.packed & 0x0Fu) != 0 || ((r.packed >> 8) & 0x7Fu) != 0x3Cu) continue;
        const uint32_t s = r.packed & 0xF0u;
        const int vel = static_cast<int>((r.packed >> 16) & 0x7Fu);
        if (s == 0x90u && vel != 0) {
            ons++;
            order += " " + std::to_string(vel);
            if (seek && vel == 50 && last < 48) { jumps++; lastOff = vel - 1; }   // the notes at the seek's place
            else if (vel != last + 1) wrong++;
            last = vel;
        }
        else if (s == 0x80u && vel != 0 && vel != 64) {   // the song's own note ends carry the note's number
            if (vel != lastOff + 1 || vel != last) wrong++;
            lastOff = vel;
        }
    }
    check(ons >= 8 && wrong == 0 && jumps == (seek ? 1 : 0), tag + "every message once and in order (" + std::to_string(wrong) + " wrong; note-ons" + order + ")");
}

// a place chosen by a Seek while paused (or while the new output is still opening) has not been played: whatever
// restarts playback there next (another device, KDMAPI, Direct WinMM, an option that restarts) plays the note exactly at it,
// once. `change`: 0 another device, 1 KDMAPI, 2 Direct WinMM, 3 an option, 4 two options one after the other.
void test_restart_plays_the_seeks_place(int change, bool wait, bool preserve, int percent)
{
    const char* names[] = { "another device", "KDMAPI", "Direct WinMM", "an option", "two options" };
    const std::string tag = std::string("seek while paused, then ") + names[change] + (wait ? ", Wait" : ", Drop") +
        (preserve ? ", Preserve" : "") + ", " + std::to_string(percent) + " %: ";
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_numbered_notes()), tag + "song loads");
    c.select_output(1);
    c.set_queue_limit_checked(!wait);
    if (preserve) c.toggle_preserve_pause_seek();
    if (percent != 100) c.set_tempo_percent(percent);
    c.play_clicked();
    wait_note_on(f.winmm);
    c.play_clicked();
    c.seek_to(5000000);   // note 50 starts exactly here
    const std::shared_ptr<WatchedOutput> after = change == 1 ? f.kdmapi : change == 2 ? std::shared_ptr<WatchedOutput>(f.direct) : f.winmm;
    const size_t from = after->count();
    if (change == 0) c.select_output(2);
    else if (change == 1) c.set_kdmapi(true);
    else if (change == 2) c.toggle_direct_winmm();
    else c.toggle_output_paced_timeline();
    if (change == 4) c.toggle_scale_note_interval_by_traffic();
    wait_until([&] { c.pump(); return c.engine().state() == engine::PlaybackState::Paused; });
    check(c.engine().state() == engine::PlaybackState::Paused && c.take_messages().empty(), tag + "still paused, no message");
    c.play_clicked();
    wait_note_on(after, from, 51);
    c.stop_clicked();
    const std::vector<platform::RecordedMessage> m = after->seen();
    std::string order;
    for (size_t i = from; i < m.size(); ++i)
        if (m[i].kind == platform::RecordedMessage::Short && (m[i].packed & 0xFF) == 0x90 && ((m[i].packed >> 16) & 0x7F) != 0)
            order += " " + std::to_string((m[i].packed >> 16) & 0x7F);
    check(order.compare(0, 6, " 50 51") == 0, tag + "the note at the place plays once, first (note-ons" + order.substr(0, 40) + ")");
}

// the same place chosen while the new output is still opening.
void test_seek_while_output_opens(bool wait, bool paused)
{
    const std::string tag = std::string("seek while the new output opens") + (wait ? ", Wait" : ", Drop") + (paused ? ", paused: " : ": ");
    std::shared_ptr<SlowOpenOutput> slow = std::make_shared<SlowOpenOutput>();
    g_fixture_winmm = slow;
    Fixture f;
    g_fixture_winmm.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_numbered_notes()), tag + "song loads");
    c.select_output(1);
    c.set_queue_limit_checked(!wait);
    c.play_clicked();
    wait_until([&] { c.pump(); return slow->top_note_on() >= 1; });
    if (paused) c.play_clicked();
    slow->hold = true;
    c.select_output(2);
    check(c.output_opening(), tag + "it is opening");
    const size_t from = slow->count();
    c.seek_to(5000000);
    slow->hold = false;
    wait_until([&] { c.pump(); return !c.output_opening(); });
    check(c.engine().state() == (paused ? engine::PlaybackState::Paused : engine::PlaybackState::Playing), tag + "goes on as before");
    if (paused) c.play_clicked();
    wait_note_on(slow, from, 51);
    c.stop_clicked();
    const std::vector<platform::RecordedMessage> m = slow->seen();
    std::string order;
    for (size_t i = from; i < m.size(); ++i)
        if (m[i].kind == platform::RecordedMessage::Short && (m[i].packed & 0xFF) == 0x90 && ((m[i].packed >> 16) & 0x7F) != 0)
            order += " " + std::to_string((m[i].packed >> 16) & 0x7F);
    check(order.compare(0, 6, " 50 51") == 0, tag + "the note at the place plays once, first (note-ons" + order.substr(0, 40) + ")");
}

void test_output_after_a_play_that_failed()
{
    for (int failed = 0; failed < 2; ++failed) {
        const std::string tag = failed ? "after a Play that failed: " : "after a Play that worked: ";
        std::shared_ptr<NoPlayingThreadServices> services = std::make_shared<NoPlayingThreadServices>();
        g_fixture_services = services;
        Fixture f;
        g_fixture_services.reset();
        PlayerController& c = *f.controller;
        check(load_song(f, write_song_numbered_notes()), tag + "song loads");
        c.select_output(1);
        services->refuse = failed != 0;
        c.play_clicked();
        const size_t messages = c.take_messages().size();
        check(messages == (failed ? 1u : 0u), tag + "messages " + std::to_string(messages));
        c.stop_clicked();
        wait_until([&] { c.pump(); return !c.engine().has_live_worker(); });
        services->refuse = false;
        check(f.winmm->is_open(), tag + "the device stays open for the next Play");
        c.set_kdmapi(true);
        c.play_clicked();
        wait_note_on(f.kdmapi);
        c.pump();
        check(!f.winmm->is_open(), tag + "KDMAPI plays: the device before it is closed");
        c.stop_clicked();
    }
}

// (revcore2's second suspicion): the last output's reset hangs longer than an opening waits for it (15 s). The close
// that waited for that reset is still done when the reset does end.
void test_close_kept_when_an_opening_gave_up()
{
    const std::string tag = "opening gave up on a hung reset: ";
    std::shared_ptr<SlowResetProvider> hung = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = hung;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_numbered_notes()), tag + "song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.play_clicked();
    wait_until([&] { c.pump(); return hung->top_note_on() >= 1; });
    hung->hold = true;   // at most 20 s
    c.set_kdmapi(false);   // stops, its reset hangs; the device is to open
    wait_until([&] { c.pump(); return !c.output_opening(); });
    const std::vector<UiMessage> told = c.take_messages();
    std::string other;
    for (const UiMessage& u : told) if (u.text.find("did not finish its reset") == std::string::npos) other += " [" + u.title + ": " + u.text + "]";
    check(!told.empty() && other.empty(), tag + "the messages name the reset (" + std::to_string(told.size()) + ")" + other);   // the Stop's and the opening's
    check(hung->in_reset.load(), tag + "the reset still hangs");
    check(hung->closes.load() == 0, tag + "not closed during its reset");
    hung->hold = false;
    wait_until([&] { c.pump(); return hung->closes.load() > 0; });
    check(hung->closes.load() == 1 && !hung->is_open(), tag + "closed once when the reset ended (" + std::to_string(hung->closes.load()) + ")");
    check(hung->calls_during_reset.load() == 0, tag + "nothing called into it during its reset");
}

void test_menu_toggles_while_playing()
{
    const std::string path = write_song_numbered_notes();
    const char* names[] = { "Queue limit checkbox", "Apply queue limit without slowdown", "Queue age limit", "Chase MIDI state",
        "Preserve playback queue on Pause and Seek", "Output-paced timeline", "Scale note interval" };
    for (int pass = 0; pass < 3; ++pass) {
        const bool drop = pass == 0;
        const bool paused = pass == 2;   // Wait, switched while paused
        for (int item = 0; item < 7; ++item) {
            const std::string tag = std::string("menu toggle while ") + (paused ? "paused" : "playing") + " (" +
                (drop ? "Drop" : "Wait") + ", " + names[item] + "): ";
            Fixture f;
            PlayerController& c = *f.controller;
            check(load_song(f, path), tag + "song loads");
            c.select_output(1);
            c.set_queue_limit_checked(drop);
            c.play_clicked();
            wait_note_on(f.winmm);
            auto toggle = [&] {
                switch (item) {
                case 0: c.set_queue_limit_checked(!f.v().queue_check_checked); break;
                case 1: c.toggle_apply_queue_limit_without_slowdown(); break;
                case 2: c.toggle_queue_age_limit(); break;
                case 3: c.toggle_state_chase(); break;
                case 4: c.toggle_preserve_pause_seek(); break;
                case 5: c.toggle_output_paced_timeline(); break;
                default: c.toggle_scale_note_interval_by_traffic(); break;
                }
            };
            for (int round = 0; round < 2; ++round) {   // switch on, then back
                if (paused) { c.play_clicked(); sleep_ms(50); }
                toggle();
                if (paused) {
                    check(c.engine().state() == engine::PlaybackState::Paused, tag + "still paused after the switch");
                    c.play_clicked();
                }
                check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing after the switch");
                sleep_ms(250);
            }
            wait_note_on(f.winmm, 0, 5);
            c.stop_clicked();   // the recorded messages are read only after Stop (the worker has ended)
            bool stuck = false, lostOrRepeated = false;
            std::string firstWrong;   // which message was wrong first, for a failure seen only once
            bool sounding = false;
            int nextOn = 1, lastOn = 0, nextOff = 1;
            std::vector<platform::RecordedMessage> m = f.winmm->messages;
            for (const platform::RecordedMessage& r : m) {
                if (r.kind == platform::RecordedMessage::Reset) { sounding = false; continue; }
                if (r.kind != platform::RecordedMessage::Short) continue;
                const uint32_t s = r.packed & 0xF0, ch = r.packed & 0x0F, d1 = (r.packed >> 8) & 0x7F, d2 = (r.packed >> 16) & 0x7F;
                if (ch != 0) continue;
                if (s == 0xB0 && (d1 == 120 || d1 == 123)) { sounding = false; continue; }
                if (s == 0x90 && d1 == 0x3C && d2 != 0) {
                    if (sounding) stuck = true;
                    sounding = true;
                    lastOn = static_cast<int>(d2);
                    if (static_cast<int>(d2) != nextOn) {
                        lostOrRepeated = true;
                        if (firstWrong.empty()) firstWrong = " (note-on " + std::to_string(d2) + " where " + std::to_string(nextOn) + " was due)";
                    }
                    nextOn = static_cast<int>(d2) + 1;
                } else if ((s == 0x80 || s == 0x90) && d1 == 0x3C) {
                    sounding = false;
                    if (d2 >= 1 && d2 <= 63) {   // a song note-off (silencing note-offs carry 0 or 64)
                        if (static_cast<int>(d2) != nextOff || static_cast<int>(d2) != lastOn) {
                            lostOrRepeated = true;
                            if (firstWrong.empty()) firstWrong = " (note-off " + std::to_string(d2) + " where " + std::to_string(nextOff) + " was due, last note-on " + std::to_string(lastOn) + ")";
                        }
                        nextOff = static_cast<int>(d2) + 1;
                    }
                }
            }
            check(!stuck, tag + "no note is left sounding");
            check(lastOn >= 5, tag + "the song played on (" + std::to_string(lastOn) + " notes)");
            const bool waitThroughout = !drop && item != 0;   // the checkbox switches Wait to Drop and back
            if (waitThroughout) check(!lostOrRepeated, tag + "Wait loses and repeats no song message" + firstWrong);
        }
    }
}

// the last processing controls that were greyed while playing. The interval polyphony number and the
// forward-only queue's length restart playback at the same place; the forward-only Overflow choice swaps live between the
// two policies it supports and refuses the others (the choice stays). Playing (or paused) goes on and no note is left
// sounding (a note-on never follows another before its note-off or a silencing).
void test_queue_value_and_overflow_while_playing()
{
    const std::string path = write_song_numbered_notes();
    for (int pass = 0; pass < 4; ++pass) {
        const bool forward = pass >= 2;
        const bool paused = (pass % 2) == 1;
        const std::string tag = std::string("") + (forward ? "forward-only queue" : "interval polyphony") +
            (paused ? " while paused: " : " while playing: ");
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, path), tag + "song loads");
        c.select_output(1);
        if (forward) {
            c.toggle_apply_queue_limit_without_slowdown();
            c.set_queue_limit_checked(true);   // switches Rate model None to an ordinary model
            c.set_queue_value(1000);
        } else {
            c.select_rate_choice(RateModelChoice::PerNoteIntervalGate);
            c.set_queue_limit_checked(true);   // the interval polyphony limit on
            c.set_queue_value(64);
        }
        c.play_clicked();
        wait_note_on(f.winmm);
        const engine::PlaybackState want = paused ? engine::PlaybackState::Paused : engine::PlaybackState::Playing;
        if (paused) { c.play_clicked(); sleep_ms(50); }
        check(c.engine().state() == want, tag + "playback started");
        check(f.v().queue_value.enabled, tag + "the number is usable");
        check(f.v().overflow_enabled == forward, tag + "Overflow usable only for the forward-only queue");
        const int64_t values[2] = { forward ? 5 : 1, forward ? 2000 : 128 };
        for (int64_t value : values) {
            c.set_queue_value(value);
            check(c.engine().state() == want, tag + "still " + (paused ? "paused" : "playing") + " after the number " + std::to_string(value));
            check(f.v().queue_value.value == value, tag + "the box shows " + std::to_string(value));
            const int64_t inEngine = forward ? c.engine().queue_length_limit() : c.engine().interval_polyphony_limit();
            check(inEngine == value, tag + "the engine has " + std::to_string(value) + " (has " + std::to_string(inEngine) + ")");
            if (paused) { c.play_clicked(); sleep_ms(150); c.play_clicked(); } else sleep_ms(250);
        }
        if (forward) {
            const engine::OverflowPolicy before = c.engine().overflow_policy();
            const int other = before == engine::OverflowPolicy::DropNewest ? 0 : 2;   // 0 Drop incoming complete notes, 2 Drop newest
            c.set_overflow_selection(other);
            check(f.v().overflow_selected == other && c.engine().overflow_policy() != before && c.engine().state() == want,
                tag + "the other supported Overflow choice applies at once, playback goes on");
            const engine::OverflowPolicy kept = c.engine().overflow_policy();
            c.set_overflow_selection(3);   // Drop oldest events would take back MIDI already sent
            check(f.v().overflow_selected == other && c.engine().overflow_policy() == kept && c.engine().state() == want,
                tag + "Drop oldest events is refused, the choice stays and playback goes on");
        }
        if (paused) { c.play_clicked(); sleep_ms(250); }
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing at the end");
        wait_note_on(f.winmm, 0, 5);
        c.stop_clicked();
        bool stuck = false, sounding = false;
        int lastOn = 0;
        for (const platform::RecordedMessage& r : f.winmm->messages) {
            if (r.kind == platform::RecordedMessage::Reset) { sounding = false; continue; }
            if (r.kind != platform::RecordedMessage::Short) continue;
            const uint32_t s = r.packed & 0xF0, ch = r.packed & 0x0F, d1 = (r.packed >> 8) & 0x7F, d2 = (r.packed >> 16) & 0x7F;
            if (ch != 0) continue;
            if (s == 0xB0 && (d1 == 120 || d1 == 123)) { sounding = false; continue; }
            if (s == 0x90 && d1 == 0x3C && d2 != 0) { if (sounding) stuck = true; sounding = true; lastOn = static_cast<int>(d2); }
            else if ((s == 0x80 || s == 0x90) && d1 == 0x3C) sounding = false;
        }
        check(!stuck, tag + "no note is left sounding");
        check(lastOn >= 5, tag + "the song played on (" + std::to_string(lastOn) + " notes)");
    }
}


// a change while playing that would make the queue forward-only (Apply queue limit without slowdown on, the
// queue limit ticked, or a Rate model back from the interval gate) while Overflow is Drop oldest events. A forward-only
// queue cannot take back MIDI already sent, so Play refuses this when stopped; while playing it is refused the same way
// (Play's message), the change does not happen and playback goes on, instead of stopping with "Unable to change
// processing mode".
void test_forward_only_with_drop_oldest_while_playing()
{
    const std::string path = write_song_numbered_notes();
    for (int pass = 0; pass < 3; ++pass) {
        const char* names[3] = { "Apply queue limit without slowdown", "the queue limit tick", "Rate model back from the interval gate" };
        const std::string tag = std::string("") + names[pass] + ": ";
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, path), tag + "song loads");
        c.select_output(1);
        if (pass == 0) {
            c.set_queue_limit_checked(true);
            c.select_rate_choice(RateModelChoice::EventsPerSecond);
            c.set_overflow_selection(3);   // Drop oldest events
        } else if (pass == 1) {
            c.toggle_apply_queue_limit_without_slowdown();
            c.set_overflow_selection(3);
        } else {
            c.toggle_apply_queue_limit_without_slowdown();
            c.set_queue_limit_checked(true);   // an ordinary Rate model
            c.set_overflow_selection(3);       // allowed while stopped; Play would refuse it
            c.select_rate_choice(RateModelChoice::PerNoteIntervalGate);
        }
        c.take_messages();
        c.play_clicked();
        wait_note_on(f.winmm);
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "playback started");
        const bool applyBefore = f.v().menu.apply_queue_limit_checked;
        if (pass == 0) c.toggle_apply_queue_limit_without_slowdown();
        else if (pass == 1) c.set_queue_limit_checked(true);
        else c.select_rate_choice(RateModelChoice::EventsPerSecond);
        sleep_ms(250);
        std::vector<UiMessage> messages = c.take_messages();
        std::string all;
        for (const UiMessage& m : messages) all += m.title + " | ";
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing (messages: " + all + ")");
        check(messages.size() == 1 && messages[0].title == "This Overflow choice needs a slowdown",
            tag + "Play's message is shown (messages: " + all + ")");
        check(f.v().menu.apply_queue_limit_checked == applyBefore, tag + "Apply queue limit without slowdown unchanged");
        if (pass == 1) check(!f.v().queue_check_checked, tag + "the queue limit stays unticked");
        if (pass == 2) check(f.v().rate_choice == RateModelChoice::PerNoteIntervalGate, tag + "rate model kept");
        c.stop_clicked();
    }
}
// (review of 8afebac1): dragging the queue number gives a value every 4 pixels. Where a change restarts playback
// (forward-only queue length, interval polyphony limit) each step restarted it; now the box shows the step, the engine keeps
// the value in force, and playback restarts once with the last value when the drag ends, or by itself after half a second
// without a step. Where the value is live (an ordinary queue with slowdown) a step still applies at once.
void test_queue_drag_restarts_once()
{
    const std::string path = write_song_numbered_notes();
    // A step is given over by itself once kQueueDragSettleMicroseconds pass without another. If a busy PC lets that long
    // pass between a step and the look after it, the look means nothing: the pass is run again (at most 3 times each).
    int stalls = 0;
    for (int pass = 0; pass < 3; ++pass) {
        bool stalled = false;
        auto step = [&](PlayerController& player, int64_t value) {
            const auto before = std::chrono::steady_clock::now();
            player.drag_queue_value(value);
            player.refresh();
            const auto took = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - before).count();
            stalled = took >= PlayerController::kQueueDragSettleMicroseconds;
            return !stalled;
        };
        const char* names[3] = { "forward-only queue", "interval polyphony", "ordinary queue (live)" };
        const std::string tag = std::string("drag ") + names[pass] + ": ";
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, path), tag + "song loads");
        c.select_output(1);
        if (pass == 0) {
            c.toggle_apply_queue_limit_without_slowdown();
            c.set_queue_limit_checked(true);
            c.set_queue_value(1000);
        } else if (pass == 1) {
            c.select_rate_choice(RateModelChoice::PerNoteIntervalGate);
            c.set_queue_limit_checked(true);
            c.set_queue_value(64);
        } else {
            c.set_queue_limit_checked(true);
            c.select_rate_choice(RateModelChoice::EventsPerSecond);
            c.set_queue_value(1000);
        }
        auto inEngine = [&] { return pass == 1 ? static_cast<int64_t>(c.engine().interval_polyphony_limit()) : static_cast<int64_t>(c.engine().queue_length_limit()); };
        const int64_t start = inEngine();
        c.play_clicked();
        wait_note_on(f.winmm);
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "playback started");
        const int64_t steps[3] = { pass == 1 ? 60 : 900, pass == 1 ? 50 : 800, pass == 1 ? 40 : 700 };
        for (int64_t value : steps) {
            if (!step(c, value)) break;
            check(f.v().queue_value.value == value, tag + "the box shows the step " + std::to_string(value));
            if (pass == 2) check(inEngine() == value, tag + "a live step applies at once (" + std::to_string(inEngine()) + ")");
            else check(inEngine() == start, tag + "no restart during the drag: the engine keeps " + std::to_string(start) +
                " (has " + std::to_string(inEngine()) + ")");
            check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing during the drag");
            sleep_ms(40);
        }
        if (stalled && ++stalls <= 3) { --pass; continue; }
        check(!stalled, tag + "a drag step and the look after it took less than the settle time");
        c.end_queue_value_drag();
        check(inEngine() == steps[2], tag + "the drag's end gives the last value (" + std::to_string(inEngine()) + ")");
        check(f.v().queue_value.value == steps[2], tag + "the box shows the last value after the end");
        // an end the window never reported: given over after half a second without a step
        const int64_t late = pass == 1 ? 30 : 600;
        if (!step(c, late) && ++stalls <= 3) { --pass; continue; }
        check(!stalled, tag + "the second drag's step and the look after it took less than the settle time");
        if (pass != 2) check(inEngine() == steps[2], tag + "a second drag waits too");
        sleep_ms(static_cast<int>(PlayerController::kQueueDragSettleMicroseconds / 1000) + 150);
        c.refresh();
        check(inEngine() == late, tag + "a drag without its end is given over after half a second (" + std::to_string(inEngine()) + ")");
        sleep_ms(200);
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing at the end");
        std::vector<UiMessage> messages = c.take_messages();
        bool failed = false;
        for (const UiMessage& m : messages) if (m.title == "Unable to change processing mode") failed = true;
        check(!failed, tag + "no restart failed");
        c.stop_clicked();
    }
}

// a drag of the rate slider, or of the rate's number, under the four rate models that restart playback for each change:
// one restart, with the last value, when the drag ends. The engine's value changes only with a restart, so it is looked at.
void test_rate_drag_restarts_once()
{
    const std::string path = write_song_numbered_notes();
    const RateModelChoice models[5] = { RateModelChoice::PerNoteIntervalGate, RateModelChoice::DelayedNoteOff, RateModelChoice::NoteAttackLimit,
        RateModelChoice::OutputRateLimit, RateModelChoice::EventsPerSecond };
    const char* names[5] = { "note gate", "minimum note length", "note start rate gate", "output rate gate", "events per second (live)" };
    int stalls = 0;
    for (int pass = 0; pass < 10; ++pass) {
        const int m = pass / 2;
        const bool slider = pass % 2 == 0, rate = m >= 2, live = m == 4;
        const std::string tag = std::string("drag ") + names[m] + (slider ? ", slider: " : ", number: ");
        Fixture f;
        PlayerController& c = *f.controller;
        check(load_song(f, path), tag + "song loads");
        c.select_output(1);
        c.select_rate_choice(models[m]);
        c.set_processing_value(rate ? 5000 : 2000);
        auto inEngine = [&] { return static_cast<int64_t>(rate ? c.engine().events_per_second() : c.engine().processing_microseconds()); };
        const int64_t start = inEngine();
        c.play_clicked();
        wait_note_on(f.winmm);
        bool stalled = false;
        int64_t shown = 0;
        for (int step = 1; step <= 3 && !stalled; ++step) {
            const auto before = std::chrono::steady_clock::now();
            const int at = f.v().slider_value - 40;
            if (slider) c.drag_slider(at);
            else c.drag_processing_value(start - 100 * step);
            c.refresh();
            stalled = std::chrono::steady_clock::now() - before >= std::chrono::microseconds(PlayerController::kQueueDragSettleMicroseconds);
            if (stalled) break;
            shown = f.v().processing_value.value;
            check(slider ? f.v().slider_value == at && shown != start : shown == start - 100 * step, tag + "the step shows (" + std::to_string(shown) + ")");
            check((inEngine() == start) == !live, tag + (live ? "a live step applies at once" : "no restart during the drag"));
            sleep_ms(40);
        }
        if (stalled && ++stalls <= 3) { --pass; continue; }   // a busy PC: the look means nothing, run again
        check(!stalled, tag + "a step and the look after it took less than the settle time");
        c.end_rate_drag();
        check(inEngine() == shown && f.v().processing_value.value == shown, tag + "the end gives the last value (" + std::to_string(inEngine()) + ")");
        check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing");
        if (!live) {
            c.drag_processing_value(start - 1000);   // an end that is never reported
            sleep_ms(static_cast<int>(PlayerController::kQueueDragSettleMicroseconds / 1000) + 150);
            c.refresh();
            check(inEngine() == start - 1000, tag + "a drag without its end is given over after half a second");
            c.drag_processing_value(start - 1200);
            c.select_rate_choice(RateModelChoice::ProcessingTime);
            sleep_ms(static_cast<int>(PlayerController::kQueueDragSettleMicroseconds / 1000) + 150);
            c.refresh();
            check(c.engine().processing_microseconds() != start - 1200, tag + "another Rate model: the waiting step is dropped");
        }
        bool failed = false;
        for (const UiMessage& message : c.take_messages()) if (message.title == "Unable to change processing mode") failed = true;
        check(!failed, tag + "no restart failed");
        c.stop_clicked();
    }
}

// (review): Apply queue limit without slowdown turned on while an interval gate is the Rate model and the queue
// waiting-time limit was on left both on (set_queue_age_limit_enabled leaves an interval gate alone); the next ordinary
// Rate model then stopped playback with "Unable to change processing mode" (the engine refuses the pair at its start).
void test_apply_turns_age_limit_off_in_interval_gate()
{
    const std::string path = write_song_numbered_notes();
    const std::string tag = "Apply vs waiting-time limit in an interval gate: ";
    Fixture f;
    PlayerController& c = *f.controller;
    check(load_song(f, path), tag + "song loads");
    c.select_output(1);
    c.set_queue_limit_checked(true);
    c.select_rate_choice(RateModelChoice::EventsPerSecond);
    c.set_overflow_selection(0);   // Drop incoming complete notes: a policy the forward-only queue supports
    c.toggle_queue_age_limit();
    check(f.v().menu.queue_age_checked && !f.v().menu.apply_queue_limit_checked, tag + "age limit on, Apply off");
    c.select_rate_choice(RateModelChoice::PerNoteIntervalGate);
    c.toggle_apply_queue_limit_without_slowdown();
    check(f.v().menu.apply_queue_limit_checked, tag + "Apply on");
    check(!f.v().menu.queue_age_checked, tag + "the waiting-time limit is off with it");
    c.take_messages();
    c.play_clicked();
    sleep_ms(300);
    check(c.engine().state() == engine::PlaybackState::Playing, tag + "playing with the interval gate");
    c.select_rate_choice(RateModelChoice::EventsPerSecond);
    sleep_ms(250);
    std::vector<UiMessage> messages = c.take_messages();
    std::string all;
    for (const UiMessage& m : messages) all += m.title + ": " + m.text + " | ";
    check(c.engine().state() == engine::PlaybackState::Playing, tag + "still playing after the ordinary model (messages: " + all + ")");
    check(messages.empty(), tag + "no message (messages: " + all + ")");
    check(f.v().rate_choice == RateModelChoice::EventsPerSecond, tag + "the ordinary model is chosen");
    c.stop_clicked();
    c.play_clicked();
    sleep_ms(200);
    messages = c.take_messages();
    check(c.engine().state() == engine::PlaybackState::Playing && messages.empty(), tag + "Play starts again");
    c.stop_clicked();
}

// a run on a busy PC ended with exit code 0xc0000409 (the CRT's fast fail after std::terminate) and a log that
// stopped without a word. The handler says what was thrown, so the next such run names its cause.
static void report_terminate()
{
    std::fprintf(stderr, "TERMINATE: ");
    try {
        std::exception_ptr current = std::current_exception();
        if (current) std::rethrow_exception(current);
        std::fprintf(stderr, "called with no exception (a joinable thread destroyed, or abort)\n");
    }
    catch (const std::exception& e) { std::fprintf(stderr, "exception: %s\n", e.what()); }
    catch (...) { std::fprintf(stderr, "unknown exception\n"); }
    std::fflush(stderr);
    std::abort();
}

// row 2: the statistics texts are remembered per figure; switching the compact form on and off must give the same texts as a
// controller that never switched (the same song, stopped, so the figures are the same). In a MIDIBN_VERIFY_STAT_MEMO build every refresh
// also compares the remembered text with the one made again and aborts on a difference.
void test_statistics_compact_toggle()
{
    const std::string path = write_song_numbered_notes();
    Fixture a, b, plain;
    check(load_song(a, path) && load_song(b, path) && load_song(plain, path), "statistics memo: the song loads in three controllers");
    a.controller->refresh();
    b.controller->refresh();
    plain.controller->refresh();
    const StatisticsText plainFull = plain.controller->view().statistics;
    b.controller->set_compact(true);
    b.controller->refresh();
    const StatisticsText plainCompact = b.controller->view().statistics;   // b has switched once and never back
    for (int i = 0; i < 4; ++i) {
        a.controller->set_compact((i % 2) == 0);
        a.controller->refresh();
        a.controller->refresh();   // the second refresh reads the remembered texts
        const StatisticsText got = a.controller->view().statistics;
        const StatisticsText& want = (i % 2) == 0 ? plainCompact : plainFull;
        std::string diff;
        for (size_t k = 0; k < 8; ++k) if (got.values[k] != want.values[k]) diff += " [" + std::to_string(k) + "] '" + got.values[k] + "' vs '" + want.values[k] + "'";
        check(diff.empty(),"statistics memo: after switching compact " + std::string((i % 2) == 0 ? "on" : "off") + " the texts are the ones made fresh" + diff);
    }
}

void test_revcore9()
{
    for (int change = 0; change < 5; ++change)
        for (int kind = 0; kind < 4; ++kind) test_restart_plays_the_seeks_place(change, kind == 1 || kind == 3, kind >= 2, 100);
    test_restart_plays_the_seeks_place(0, false, false, 90);
    test_restart_plays_the_seeks_place(3, false, true, 133);
    for (int kind = 0; kind < 4; ++kind) test_seek_while_output_opens((kind & 1) != 0, (kind & 2) != 0);
    test_output_after_a_play_that_failed();
    test_close_kept_when_an_opening_gave_up();
}

// the first output, which the player chooses by itself, is never one that only passes messages on (Linux: "Midi
// Through", first in the list there: silence and no error). A remembered or chosen one stays.
void test_first_output_passes_on_only()
{
    std::vector<platform::OutputDeviceInfo> present;
    const auto add = [&present](const char* name, bool passesOn) {
        platform::OutputDeviceInfo d;
        d.device_id = static_cast<uint32_t>(present.size() + 100); d.name = name; d.passes_on_only = passesOn;
        present.push_back(d);
    };
    win32::Win32FileSystem files;
    auto winmm = std::make_shared<platform::RecordingMidiOutput>();
    PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [&present] { return present; };
    env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    const std::string tag = "first output: ";
    add("Midi Through", true); add("Midi Through 2", true); add("A synth", false); add("Built-in", false);
    {
        PlayerController c(env);
        check(c.output_selection() == 3, tag + "the entries that only pass messages on are left out (" + std::to_string(c.output_selection()) + ")");
        check(c.view().output_items.size() == 5 && c.view().output_items[1] == "Midi Through", tag + "they stay in the list at their place");
        check(c.remembered_settings().output_name.empty(), tag + "nothing is remembered by it");
        present.insert(present.begin(), present[0]);
        c.refresh_devices();
        check(c.output_selection() == 4, tag + "the list read again: the same device stays");
        present.erase(present.begin());
        c.refresh_devices();
        c.select_output(1);
        c.refresh_devices();
        check(c.output_selection() == 1 && c.remembered_settings().output_name == "Midi Through", tag + "chosen by hand it stays, also when the list is read again");
    }
    {
        PlayerEnvironment env2 = env;
        env2.has_initial_settings = true;
        env2.initial_settings.output_name = "Midi Through";
        PlayerController c(env2);
        check(c.output_selection() == 1, tag + "remembered it stays");
        env2.initial_settings.output_name = "Gone";
        PlayerController c2(env2);
        check(c2.output_selection() == 3, tag + "a remembered output that is gone: the first that can sound");
    }
    present.clear(); add("Midi Through", true);
    {
        PlayerController c(env);
        check(c.output_selection() == 0, tag + "nothing else there: None, which says that it is silent");
        add("A synth", false);
        c.refresh_devices();
        check(c.output_selection() == 0, tag + "None stays None when a device comes");
    }
    present.clear(); add("A synth", false); add("Midi Through", true);
    { PlayerController c(env); check(c.output_selection() == 1, tag + "the first entry when that can sound"); }
}

// the song has ended (no playing thread) and Stop's reset still runs in the background. The output's close waits
// for it and is done, not forgotten. `kind`: 0 another output and Play, 1 another KDMAPI provider, 2 the same and Play at once.
void test_close_during_a_reset_with_no_worker(int kind)
{
    const char* names[] = { "another output and Play", "another provider", "another provider and Play" };
    const std::string tag = std::string("reset after the song's end, ") + names[kind] + ": ";
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_kdmapi = slow;
    Fixture f;
    g_fixture_kdmapi.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_numbered_notes()), tag + "song loads");
    c.select_output(1);
    c.set_kdmapi(true);
    c.play_clicked();
    wait_until([&] { c.pump(); return slow->top_note_on() >= 1; });
    c.seek_to(600000000);
    wait_until([&] { c.pump(); return c.engine().state() == engine::PlaybackState::Completed && !c.engine().has_live_worker() &&
        c.engine().final_reset_running_milliseconds() == 0; });
    slow->hold = true;
    c.stop_clicked();
    check(slow->in_reset.load() && !c.engine().has_live_worker(), tag + "the reset runs with no playing thread");
    if (kind == 0) c.set_kdmapi(false);
    else c.kdmapi_provider_changed();
    if (kind != 1) c.play_clicked();
    c.pump();
    check(slow->closes.load() == 0, tag + "not closed during the reset");
    slow->hold = false;
    wait_until([&] { c.pump(); return slow->closes.load() > 0 && (kind == 1 || c.engine().state() == engine::PlaybackState::Playing); });
    check(slow->closes.load() == 1, tag + "closed once after it (" + std::to_string(slow->closes.load()) + ")");
    check(slow->is_open() == (kind == 2) && slow->opens.load() == (kind == 2 ? 2 : 1), tag + "opened again only when it is the one that plays");
    check(slow->calls_during_reset.load() == 0, tag + "nothing called into it during its reset");
    check(c.take_messages().empty(), tag + "no message");
    c.stop_clicked();
}

// a Seek while playing, and playback restarted before the new playing thread has sent anything (here it waits for
// the synth's reset): the note at the place plays, once. `change`: 0 an option, 1 two options, 2 another device, 3 Pause and Play,
// 4 the Seek made while paused, Play, then an option, 5 the note at the place has played: it does not come again, 6 Pause, an
// option, Play.
void test_restart_before_anything_was_sent(int change, bool wait, int percent)
{
    const char* names[] = { "an option", "two options", "another device", "Pause and Play", "Play, then an option", "an option after its note", "Pause, an option, Play" };
    const std::string tag = std::string("seek while playing, at once ") + names[change] + (wait ? ", Wait" : ", Drop") + ", " + std::to_string(percent) + " %: ";
    std::shared_ptr<SlowResetProvider> slow = std::make_shared<SlowResetProvider>();
    g_fixture_winmm = slow;
    Fixture f;
    g_fixture_winmm.reset();
    PlayerController& c = *f.controller;
    check(load_song(f, write_song_numbered_notes()), tag + "song loads");
    c.select_output(1);
    c.set_queue_limit_checked(!wait);
    if (percent != 100) c.set_tempo_percent(percent);
    c.play_clicked();
    wait_until([&] { c.pump(); return slow->top_note_on() >= 1; });
    slow->hold = change != 5;
    if (change == 4) c.play_clicked();
    const size_t from = slow->count();
    c.seek_to(5000000);   // note 50 starts exactly here
    if (change == 4) c.play_clicked();
    if (change == 5) wait_note_on(slow, from, 50);
    if (change == 3 || change == 6) c.play_clicked();
    if (change == 2) c.select_output(2);
    else if (change != 3) c.toggle_output_paced_timeline();
    if (change == 1) c.toggle_scale_note_interval_by_traffic();
    if (change != 5) sleep_ms(50);
    slow->hold = false;
    wait_until([&] { c.pump(); return !c.output_opening() && !slow->in_reset.load(); });
    if (change == 3 || change == 6) c.play_clicked();
    wait_note_on(slow, from, 51);
    c.stop_clicked();
    check(c.take_messages().empty(), tag + "no message");
    const std::vector<platform::RecordedMessage> m = slow->seen();
    std::string order;
    for (size_t i = from; i < m.size(); ++i)
        if (m[i].kind == platform::RecordedMessage::Short && (m[i].packed & 0xFF) == 0x90 && ((m[i].packed >> 16) & 0x7F) >= 50)
            order += " " + std::to_string((m[i].packed >> 16) & 0x7F);
    check(order.compare(0, 6, " 50 51") == 0, tag + "the note at the place plays once, first (note-ons" + order.substr(0, 40) + ")");
}

void test_revcore10()
{
    test_first_output_passes_on_only();
    for (int kind = 0; kind < 3; ++kind) test_close_during_a_reset_with_no_worker(kind);
    for (int change = 0; change < 7; ++change)
        for (int wait = 0; wait < 2; ++wait) test_restart_before_anything_was_sent(change, wait != 0, 100);
    test_restart_before_anything_was_sent(0, false, 90);
    test_restart_before_anything_was_sent(2, false, 133);
}

int main(int argc, char** argv)
{
    std::set_terminate(report_terminate);
    if (argc > 1 && std::string(argv[1]) == "revcore10") {   // these tests alone
        test_revcore10();
        std::printf("%s: %d checks, %d failures\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
        return g_failures ? 1 : 0;
    }
    std::string fixtures = argc > 1 ? argv[1] : "v2\\harness\\fixtures";
    // the tests below load these files and use the result without checking it (the first real-Linux self-test
    // ran this program with no v2/harness/fixtures folder: ten-second load waits, then a null pointer and a segmentation
    // fault with an empty log). A missing fixture is a clean FAIL here, before anything runs.
    {
        const char* needed[] = { "tempo-changes.mid", "f0-all-message-types.mid", "err-missing-track-chunk.mid" };
        std::string missing;
        for (const char* name : needed) {
            std::ifstream probe(fixtures + "/" + name, std::ios::binary);
            if (!probe) missing += std::string(missing.empty() ? "" : ", ") + name;
        }
        if (!missing.empty()) {
            std::printf("FAIL the test files are missing: cannot open %s in the fixtures folder \"%s\". "
                        "Unpack the whole test archive (the folder v2/harness must be next to the programs) and run again.\n",
                missing.c_str(), fixtures.c_str());
            std::printf("FAIL: 1 checks, 1 failures\n");
            return 1;
        }
    }
    test_synth_brief();
    test_output_switch_with_messages_waiting(false, false, false);
    test_output_switch_with_messages_waiting(true, false, false);
    test_output_switch_with_messages_waiting(true, true, false);
    test_output_switch_with_messages_waiting(false, false, true);
    test_output_switch_with_messages_waiting(true, false, true);
    test_output_switch_with_messages_waiting(false, true, true);
    test_output_switch_with_messages_waiting(true, true, true);
    test_revcore9();
    test_revcore10();
    test_menu_toggles_while_playing();
    test_queue_value_and_overflow_while_playing();
    test_forward_only_with_drop_oldest_while_playing();
    test_queue_drag_restarts_once();
    test_rate_drag_restarts_once();
    test_statistics_compact_toggle();
    test_apply_turns_age_limit_off_in_interval_gate();
    test_chase_every_switch_kind();
    test_chase_on_output_switch(true);
    test_chase_on_output_switch(false);
    test_chase_play_after_switch_while_stopped();
    test_seek_restarts_output_statistics();   //
    test_clean_start_new_song_on_kept_open_device(true);
    test_clean_start_new_song_on_kept_open_device(false);
    test_old_song_released_after_next_load(false);
    test_old_song_released_after_next_load(true);
    test_rechase_when_output_ready();
    test_tempo_scale(fixtures);
    test_tempo_scale_throttle(fixtures);
    test_initial_state();
    test_slow_output_open();
    test_open_beside_window_asks_the_chosen_device();
    test_background_reset_races();
    test_play_in_worker_exit_gap();
    test_close_during_final_reset();
    test_no_second_reset_after_stop();
    test_last_load_failed_flag();
    test_close_off_window_thread();
    test_close_while_playing_slow_reset();
    test_rate_models();
    test_queue_settings();
    test_forward_queue_precondition(fixtures);
    test_load_and_transport(fixtures);
    test_open_zipped_midi(fixtures);
    test_zip_song_list(fixtures);
    test_nothing_to_play(fixtures);
    test_kdmapi_uses_recording_output(fixtures);
    test_direct_winmm(fixtures);
    test_direct_greying_on_selection();
    test_error_text_layout();
    test_play_waits_for_stuck_output(fixtures);
    test_status_when_driver_stopped_answering(fixtures);
    test_speed_window_session_only();
    test_remembered_settings();
    test_deferred_device_listing(fixtures);
    test_refresh_devices(fixtures);
    test_open_by_name_and_ordinal(fixtures);
    test_unplug_while_playing(fixtures);
    test_unplug_placeholder(fixtures);
    test_output_chosen_from_an_older_list();
    test_unplug_replug(fixtures);
    test_devices_changed(fixtures);
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
