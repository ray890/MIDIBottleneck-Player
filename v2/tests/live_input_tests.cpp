// MIDI In (DD-231) checks, no device and no sound: the live session on the lock-step clock with a recording
// output, the shared output's panic rules, the settings round trip, and (Windows) the WinMM input on a fake native table.
#include "midibn/app/live_input.h"
#include "midibn/app/settings_store.h"
#include "midibn/engine/playback_engine.h"
#include "midibn/forwarding_output.h"
#include "midibn/null_output.h"   //
#include "midibn/midi_loader.h"   //
#include "platform/virtual/lockstep_services.h"

#include "midibn/app/player_controller.h"
#include "platform/android/input/midi_byte_parser.h"

#ifdef _WIN32
#include "winmm_midi_input.h"
#include "win32_platform.h"
#include "win32_timing.h"
#else
#include "linux_platform.h"
#if defined(MIDIBN_HAVE_ALSA)
#include "alsa_midi_input.h"
#include "alsa_midi_output.h"
#endif
#endif

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <condition_variable>
#include <deque>
#include <cstring>
#include <functional>
#include <thread>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace midibn;

namespace {

int g_failures = 0, g_checks = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

struct Sent { int64_t time; uint32_t packed; std::vector<uint8_t> bytes; bool is_long; };

class Recorder : public platform::MidiOutput {
public:
    explicit Recorder(lockstep::LockStepEngineServices* s) : services_(s) {}
    const char* backend_name() const override { return "Recorder"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return {}; }
    platform::OutputStatus open(uint32_t) override { opened = true; return {}; }
    platform::OutputStatus close() override { opened = false; return {}; }
    bool is_open() const override { return opened; }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        std::lock_guard<std::mutex> lock(m);
        sent.push_back({ services_ ? services_->now() : 0, packed, {}, false });
        return {};
    }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& e) override
    {
        std::lock_guard<std::mutex> lock(m);
        std::vector<uint8_t> b(e.data, e.data + e.length);
        sent.push_back({ services_ ? services_->now() : 0, e.status, b, true });
        return {};
    }
    platform::OutputStatus reset() override { ++resets; return {}; }
    platform::OutputStatus panic() override { ++panics; return {}; }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string&) override {}
    size_t count() { std::lock_guard<std::mutex> lock(m); return sent.size(); }
    std::vector<Sent> sent;
    std::mutex m;
    bool opened = true;
    int resets = 0, panics = 0;
private:
    lockstep::LockStepEngineServices* services_;
};

uint32_t pk(uint8_t a, uint8_t b, uint8_t c = 0) { return a | (uint32_t(b) << 8) | (uint32_t(c) << 16); }

struct LiveRig {
    std::shared_ptr<lockstep::LockStepEngineServices> services = std::make_shared<lockstep::LockStepEngineServices>();
    std::shared_ptr<lockstep::LockStepEngineServices> song_services = std::make_shared<lockstep::LockStepEngineServices>();
    engine::PlaybackEngine song_engine{ song_services };   // only its settings are used
    std::shared_ptr<Recorder> out = std::make_shared<Recorder>(services.get());
    std::unique_ptr<app::LiveInputSession> session;
    LiveRig()
    {
        app::LiveInputSession::Environment env;
        env.services = services;
        session.reset(new app::LiveInputSession(env));
    }
    bool start(engine::ProcessingMode mode = engine::ProcessingMode::Queue)
    {
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(out, mode, song_engine, {}, error); });
        if (!ok) std::printf("start failed: %s\n", error.c_str());
        return ok;
    }
    void push_at(int64_t t, uint32_t packed)
    {
        services->run_until(t);
        services->command([&] { session->on_short_message(0, packed); });
    }
    void finish(int64_t t) { services->run_until(t); }
};

void test_events_while_stopped_arrive_plus_zero()
{
    LiveRig r;
    check(r.start(), "live session starts");
    r.push_at(1000, pk(0x90, 60, 64));
    r.push_at(5000, pk(0x80, 60, 0));
    r.finish(10000);
    check(r.out->count() == 2, "two live messages played");
    if (r.out->count() == 2) {
        check(r.out->sent[0].packed == pk(0x90, 60, 64) && r.out->sent[1].packed == pk(0x80, 60, 0), "messages in order and unchanged");
        check(r.out->sent[0].time == 1000 && r.out->sent[1].time == 5000, "played at arrival + 0 (" + std::to_string(r.out->sent[0].time) + ", " + std::to_string(r.out->sent[1].time) + ")");
    }
    app::LiveInputStats s = r.session->stats();
    check(s.received == 2 && s.played == 2 && s.dropped == 0, "live figures: 2 received, 2 played, 0 dropped");
    r.services->command([&] { r.session->stop(); });
    check(!r.session->running(), "stopped");
}

void test_timing_filter_and_system_messages()
{
    LiveRig r;
    r.start();
    r.push_at(100, 0xF8);
    r.push_at(200, 0xFE);
    r.push_at(300, 0xFA);   // Start is music-relevant and passes
    r.finish(1000);
    app::LiveInputStats s = r.session->stats();
    check(s.ignored_timing == 2 && s.received == 1 && s.played == 1, "clock and active sensing are ignored and counted apart");
    r.services->command([&] { r.session->stop(); });
}

void test_sysex_assembled_from_pieces()
{
    LiveRig r;
    r.start();
    r.services->run_until(500);
    const uint8_t a[] = { 0xF0, 0x41, 0x10, 0x42 };
    const uint8_t b[] = { 0x12, 0x40, 0x00, 0x7F, 0xF7 };
    r.services->command([&] { r.session->on_long_data(0, a, sizeof(a)); r.session->on_long_data(0, b, sizeof(b)); });
    r.finish(2000);
    check(r.out->count() == 1 && r.out->sent[0].is_long, "one System Exclusive message arrives complete");
    if (r.out->count() == 1) {
        std::vector<uint8_t> expected(a, a + sizeof(a));
        expected.insert(expected.end(), b, b + sizeof(b));
        const std::vector<uint8_t>& got = r.out->sent[0].bytes;
        check(got.size() >= 8, "SysEx payload size " + std::to_string(got.size()));
        // the output's own assembler receives the message after its status byte
        bool same = got.size() == expected.size() || got.size() + 1 == expected.size();
        check(same, "SysEx payload length matches");
    }
    r.services->command([&] { r.session->stop(); });
}

void test_flood_is_counted_never_silent()
{
    LiveRig r;
    r.services->command([&] {
        r.song_engine.set_queue_length_limit(10);
        r.song_engine.set_overflow_policy(models::OverflowPolicy::DropNewest);
        r.song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 2000, 31250, 0);
    });
    check(r.start(engine::ProcessingMode::Drop), "start in Drop mode");
    r.services->run_until(1000);
    r.services->command([&] { for (int i = 0; i < 400; ++i) r.session->on_short_message(0, pk(0x90, 30 + (i % 60), 100)); });
    r.finish(3000000);
    app::LiveInputStats s = r.session->stats();
    check(s.received == 400, "all 400 received (" + std::to_string(s.received) + ")");
    check(s.dropped > 0, "the queue limit dropped some (" + std::to_string(s.dropped) + ")");
    check(s.played + s.dropped == s.received, "played + dropped = received: " + std::to_string(s.played) + " + " + std::to_string(s.dropped));
    r.services->command([&] { r.session->stop(); });
}

void test_shared_output_panic_rules()
{
    LiveRig r;
    std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(r.out);
    std::shared_ptr<platform::MidiOutput> live = hub->live_view(), song = hub->song_view();
    live->send_short(pk(0x91, 64, 90));
    live->send_short(pk(0x93, 70, 90));
    live->send_short(pk(0x83, 70, 0));
    r.out->sent.clear();
    live->panic();
    check(r.out->panics == 0 && r.out->sent.size() == 1 && r.out->sent[0].packed == pk(0x81, 64, 0), "live panic ends only the live notes still held");
    live->reset();
    check(r.out->resets == 0, "live reset does not reset the real output");
    song->panic();
    song->reset();
    check(r.out->panics == 1 && r.out->resets == 1, "the song's panic and reset reach the real output");
}

void test_settings_round_trip()
{
    app::RememberedSettings s;
    check(app::serialize_settings(s).find("midi_in") == std::string::npos, "no midi_in line when no device is chosen (file unchanged)");
    s.midi_in_names = { "USB MIDI Interface", "Keystation 49" };
    app::SettingsLoad back = app::parse_settings(app::serialize_settings(s));
    check(back.settings.midi_in_names == s.midi_in_names && back.state == app::SettingsLoadState::Ok, "remembered input names round trip");
}

// ---- the controller's MIDI In block (all platforms): the choice, the output that stays open when stopped, the counters line,
// the same-device question, what is remembered. A fake input device and a recording output; real engine services.
struct FakeInputDevice : platform::MidiInput {
    platform::MidiInputSink* sink = nullptr;
    bool opened = false;
    const char* backend_name() const override { return "Fake"; }
    std::vector<platform::InputDeviceInfo> enumerate() const override { return {}; }
    // the session deletes the device right after close() (close_slot), so a test that asks afterwards reads this flag,
    // which the test owns, never the deleted device (reading `opened` there read freed memory: the "closes the input" check failed).
    bool* opened_out = nullptr;
    platform::OutputStatus open(uint32_t, platform::MidiInputSink* s, int) override { sink = s; opened = true; if (opened_out) *opened_out = true; return {}; }
    platform::OutputStatus close() override { opened = false; if (opened_out) *opened_out = false; return {}; }
    bool is_open() const override { return opened; }
};

void test_controller_midi_in()
{
    std::deque<bool> inputOpen;   // each fake device's open state, kept after the session deletes the device
#ifdef _WIN32
    win32::Win32FileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
#else
    posix::PosixFileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<posix::PosixEngineServices>();
#endif
    std::shared_ptr<Recorder> out = std::make_shared<Recorder>(nullptr);
    out->opened = false;
    std::vector<FakeInputDevice*> inputs;
    app::PlayerEnvironment env;
    env.services = services;
    env.files = &files;
    env.list_devices = [] {
        std::vector<platform::OutputDeviceInfo> d(1);
        d[0].device_id = 0; d[0].name = "Fake device A";
        return d;
    };
    env.create_winmm = [out] { return std::shared_ptr<platform::MidiOutput>(out); };
    env.list_inputs = [] {
        std::vector<platform::InputDeviceInfo> d(2);
        d[0].device_id = 7; d[0].name = "Fake keyboard";
        d[1].device_id = 8; d[1].name = "Fake device A";
        return d;
    };
    env.create_input = [&inputs, &inputOpen] {
        inputs.push_back(new FakeInputDevice());
        inputOpen.push_back(false);
        inputs.back()->opened_out = &inputOpen.back();
        return std::unique_ptr<platform::MidiInput>(inputs.back());
    };
    env.pointer_size = static_cast<int>(sizeof(void*));
    app::PlayerController c(env);
    check(c.live_input_available() && !c.live_input_on(), "MIDI In is offered and starts off");
    check(c.live_input_status_text().find("MIDI In is off") != std::string::npos, "the MIDI In window's status while off: " + c.live_input_status_text());
    c.refresh_live_inputs();
    c.toggle_live_input_device(0);
    check(c.live_input_device_ticked(0) && !c.live_input_device_ticked(1), "the ticked device is shown ticked");
    check(!out->is_open(), "the output is closed before MIDI In is on");
    c.set_live_input_on(true);
    check(c.live_input_on(), "MIDI In turns on");
    check(out->is_open(), "turning MIDI In on opens the output although nothing plays");
    check(c.view().live_input_text.rfind("Live in: 0 received, 0 played, 0 dropped", 0) == 0, "the counters line appears: " + c.view().live_input_text);
    check(inputs.size() == 1 && inputs[0]->sink != nullptr && inputs[0]->opened, "the input device is opened");
    inputs[0]->sink->on_short_message(0, pk(0x90, 60, 100));
    for (int i = 0; i < 400 && out->count() < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(out->count() == 1, "a live note reaches the output while stopped");
    c.refresh();
    check(c.view().live_input_text.rfind("Live in: 1 received, 1 played, 0 dropped", 0) == 0, "the line counts it: " + c.view().live_input_text);
    c.stop_clicked();
    check(c.live_input_on() && out->is_open(), "Stop keeps the output open while MIDI In is on");
    c.set_live_input_on(false);
    check(!c.live_input_on() && c.view().live_input_text.empty(), "MIDI In off clears the line");
    check(!inputOpen[0], "turning it off closes the input");
    check(c.remembered_settings().midi_in_names == std::vector<std::string>{ "Fake keyboard" }, "the ticked device name is remembered");
    std::string question;
    check(!c.live_input_feedback_risk(question), "a different input and output: no question");
    c.toggle_live_input_device(1);
    check(c.live_input_feedback_risk(question) && question.find("Fake device A") != std::string::npos &&
        question.find("Are you sure") != std::string::npos, "the same device as input and output: the question names it");
    c.shutdown();
}

// ---- MIDI In recovers by itself. A scripted input world: the list the system reports, devices that refuse to open,
// and every device object the session made.
struct ScriptedWorld;
struct ScriptedInput : platform::MidiInput {
    explicit ScriptedInput(ScriptedWorld* w) : world(w) {}
    ~ScriptedInput() override;
    ScriptedWorld* world;
    platform::MidiInputSink* sink = nullptr;
    int tag = 0;
    bool opened = false;
    const char* backend_name() const override { return "Scripted"; }
    std::vector<platform::InputDeviceInfo> enumerate() const override { return {}; }
    platform::OutputStatus open(uint32_t id, platform::MidiInputSink* s, int source) override;
    platform::OutputStatus close() override { opened = false; return {}; }
    bool is_open() const override { return opened; }
};
struct ScriptedWorld {
    std::vector<platform::InputDeviceInfo> present;
    int fail_opens = 0;
    std::string fail_text = "The MIDI input device could not be opened.\n\nDetails: fake refusal";
    int open_count = 0;
    std::vector<ScriptedInput*> made;
    ScriptedInput* live() const { for (size_t i = made.size(); i-- > 0;) if (made[i]->opened) return made[i]; return nullptr; }
    int open_now() const { int n = 0; for (ScriptedInput* d : made) if (d->opened) ++n; return n; }
};
ScriptedInput::~ScriptedInput()   // the session destroys a closed device: the world forgets it
{
    for (size_t i = 0; i < world->made.size(); ++i)
        if (world->made[i] == this) { world->made.erase(world->made.begin() + static_cast<std::ptrdiff_t>(i)); break; }
}
platform::OutputStatus ScriptedInput::open(uint32_t, platform::MidiInputSink* s, int source)
{
    if (world->fail_opens > 0) { --world->fail_opens; return platform::OutputStatus::failure(platform::OutputErrorKind::Win32, world->fail_text); }
    sink = s; tag = source; opened = true; ++world->open_count;
    return {};
}

bool wait_for(const std::function<bool()>& condition, int ms = 2000)
{
    for (int i = 0; i < ms / 5 && !condition(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return condition();
}

void test_midi_in_recovers_by_itself()
{
#ifdef _WIN32
    win32::Win32FileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
#else
    posix::PosixFileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<posix::PosixEngineServices>();
#endif
    std::shared_ptr<Recorder> out = std::make_shared<Recorder>(nullptr), out2 = std::make_shared<Recorder>(nullptr);
    out->opened = false;
    out2->opened = false;
    ScriptedWorld world;
    platform::InputDeviceInfo kbd;
    kbd.device_id = 5; kbd.name = "Fake keyboard";
    world.present.push_back(kbd);
    app::PlayerEnvironment env;
    env.services = services;
    env.files = &files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Fake synth"; return d; };
    env.create_winmm = [out] { return std::shared_ptr<platform::MidiOutput>(out); };
    env.create_kdmapi = [out2] { return std::shared_ptr<platform::MidiOutput>(out2); };
    env.list_inputs = [&world] { return world.present; };
    env.create_input = [&world] { world.made.push_back(new ScriptedInput(&world)); return std::unique_ptr<platform::MidiInput>(world.made.back()); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    app::PlayerController c(env);

    // 1. on with nothing chosen: it waits and says so; choosing a device starts listening at once
    c.set_live_input_on(true);
    check(c.live_input_on() && world.open_now() == 0, "recovery: on with no device chosen opens nothing");
    check(c.view().live_input_text.find("waiting for an input device") != std::string::npos, "recovery: the main window line says it waits: " + c.view().live_input_text);
    check(c.live_input_status_text() == "MIDI In is on and waiting for an input device to be chosen.", "no device: one plain status line: " + c.live_input_status_text());
    c.set_live_input_device("Fake keyboard", true);
    check(world.open_now() == 1, "recovery: choosing a device while MIDI In is on opens it at once (no off and on)");
    check(c.live_input_status_text().find("listening") != std::string::npos, "recovery: status: listening: " + c.live_input_status_text());
    platform::MidiInputSink* sink = world.live()->sink;
    sink->on_short_message(0, pk(0x90, 60, 100));
    check(wait_for([&] { return out->count() >= 1; }), "recovery: a note reaches the output");

    // 2. the driver closes the device (MIM_CLOSE): it is opened again by itself, and music flows again
    sink->on_input_lost(0, "the driver closed it");
    c.refresh();
    check(world.open_now() == 1 && world.open_count == 2, "recovery: after the driver closed the device it was opened again (opens: " + std::to_string(world.open_count) + ")");
    size_t before = out->count();
    world.live()->sink->on_short_message(0, pk(0x90, 62, 100));
    check(wait_for([&] { return out->count() > before; }), "recovery: a note after the reopen reaches the output");

    // 3. the device disappears from the system list: closed, status says not connected; back: opened again
    world.present.clear();
    c.live_input_devices_changed();
    c.refresh();
    check(world.open_now() == 0, "recovery: a device that left the list is closed");
    check(c.live_input_status_text().find("not connected") != std::string::npos, "recovery: status: not connected: " + c.live_input_status_text());
    check(c.view().live_input_text.find("waiting for Fake keyboard") != std::string::npos, "recovery: the main window line names the device it waits for: " + c.view().live_input_text);
    std::vector<app::PlayerController::LiveInputListItem> list = c.live_input_list();
    check(list.size() == 1 && list[0].ticked && !list[0].connected, "recovery: the remembered device stays in the window's list, marked absent");
    world.present.push_back(kbd);
    c.live_input_devices_changed();
    c.refresh();
    check(world.open_now() == 1, "recovery: the device that came back is opened again: " + c.live_input_status_text());
    before = out->count();
    world.live()->sink->on_short_message(0, pk(0x90, 64, 100));
    check(wait_for([&] { return out->count() > before; }), "recovery: a note after the device came back reaches the output");

    c.set_live_input_device("Fake keyboard", false);   // unticking the last device leaves MIDI In on, waiting
    check(c.live_input_on() && world.open_now() == 0 && c.live_input_status_text().find("waiting for an input device") != std::string::npos, "unticking the last device leaves MIDI In on and waiting");
    c.set_live_input_device("Fake keyboard", true);
    check(world.open_now() == 1, "choosing a device again listens at once");

    // 4. a refused open is retried with growing pauses (1 s first), the status says why
    world.fail_opens = 1;
    world.live()->sink->on_input_lost(0, "gone");
    c.refresh();
    check(world.open_now() == 0 && c.live_input_status_text().find("could not be opened") != std::string::npos, "recovery: a refused open shows in the status: " + c.live_input_status_text());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    c.refresh();
    check(world.open_now() == 0, "recovery: it waits before the next try");
    check(wait_for([&] { c.refresh(); return world.open_now() == 1; }, 2500), "recovery: the next try opens the device");

    // a refusal that names the device itself, as Linux's does: the status names it once
    world.fail_text = "The MIDI input \"Fake keyboard\" could not be opened. Close other programs and try again.\n\nDetails: fake refusal";
    world.fail_opens = 1;
    world.live()->sink->on_input_lost(0, "gone");
    wait_for([&] { c.refresh(); return world.fail_opens == 0; }, 2500);
    {
        const std::string said = c.live_input_status_text();
        const size_t first = said.find("Fake keyboard");
        check(first != std::string::npos && said.find("Fake keyboard", first + 1) == std::string::npos && said.find("Fake keyboard: It could not be opened. Close other programs and try again. Trying again in ") != std::string::npos,
              "recovery: a refusal that names the device is not given its name twice: " + said);
    }
    check(wait_for([&] { c.refresh(); return world.open_now() == 1; }, 2500), "recovery: the device opens after that refusal");

    // 5. three receive errors in a row (no good message between): reopened
    const int opensBefore = world.open_count;
    for (int i = 0; i < 3; ++i) world.live()->sink->on_input_error(0);
    c.refresh();
    check(world.open_count == opensBefore + 1 && world.open_now() == 1, "recovery: repeated driver errors reopen the device");
    world.live()->sink->on_input_error(0);
    world.live()->sink->on_short_message(0, pk(0x90, 65, 100));
    world.live()->sink->on_input_error(0);
    c.refresh();
    check(world.open_count == opensBefore + 1, "recovery: scattered errors between good messages do not reopen");

    // 6. a device that sends active sensing and then goes silent has stalled: reopened
    world.live()->sink->on_short_message(0, 0xFE);
    const int opensBeforeStall = world.open_count;
    std::this_thread::sleep_for(std::chrono::milliseconds(1400));
    c.refresh();
    check(world.open_count == opensBeforeStall + 1, "recovery: a device whose active sensing stopped is reopened");

    // 7. a newly chosen output gets the controllers and instruments the live playing has set (step 1.6)
    world.live()->sink->on_short_message(0, pk(0xC2, 40));
    world.live()->sink->on_short_message(0, pk(0xB2, 7, 90));
    world.live()->sink->on_short_message(0, pk(0xB2, 0, 8));
    world.live()->sink->on_short_message(0, pk(0xE2, 0x10, 0x50));
    check(wait_for([&] { return out->count() >= 4; }), "state: the first output got the live messages");
    c.set_kdmapi(true);   // another synth
    check(c.live_input_on(), "state: MIDI In stays on after the output change");
    check(wait_for([&] { return out2->count() >= 4; }), "state: the new output got a replay (" + std::to_string(out2->count()) + " messages)");
    {
        std::lock_guard<std::mutex> lock(out2->m);
        int bank = -1, prog = -1, vol = -1, bend = -1;
        for (size_t i = 0; i < out2->sent.size(); ++i) {
            const uint32_t p = out2->sent[i].packed;
            if (p == pk(0xB2, 0, 8)) bank = static_cast<int>(i);
            if (p == pk(0xC2, 40)) prog = static_cast<int>(i);
            if (p == pk(0xB2, 7, 90)) vol = static_cast<int>(i);
            if (p == pk(0xE2, 0x10, 0x50)) bend = static_cast<int>(i);
        }
        check(bank >= 0 && prog >= 0 && vol >= 0 && bend >= 0, "state: the new output got bank, program, volume and pitch bend");
        check(bank < prog, "state: bank select comes before the program change");
    }
    c.live_input_devices_changed();
    c.shutdown();
}

// an output that counts every send made while it is closed or while its close is running (with a real
// driver such a send crashed the player: Direct WinMM ticked while MIDI was arriving).
class StrictOutput : public platform::MidiOutput {
public:
    const char* backend_name() const override { return "Strict"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return {}; }
    platform::OutputStatus open(uint32_t) override { opened.store(true); ++opens; return {}; }
    platform::OutputStatus close() override
    {
        closing.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));   // a driver's close takes a moment
        opened.store(false);
        closing.store(false);
        return {};
    }
    bool is_open() const override { return opened.load(); }
    platform::OutputStatus send_short(uint32_t) override
    {
        if (closing.load() || !opened.load()) bad.fetch_add(1);
        sends.fetch_add(1);
        return {};
    }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent&) override { return send_short(0); }
    platform::OutputStatus reset() override { if (closing.load() || !opened.load()) bad.fetch_add(1); return {}; }
    platform::OutputStatus panic() override { return reset(); }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string&) override {}
    std::atomic<bool> opened{ false }, closing{ false };
    std::atomic<int> bad{ 0 }, sends{ 0 };
    int opens = 0;
};

void test_output_switch_while_midi_arrives()
{
#ifdef _WIN32
    win32::Win32FileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
#else
    posix::PosixFileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<posix::PosixEngineServices>();
#endif
    std::shared_ptr<StrictOutput> standard = std::make_shared<StrictOutput>(), direct = std::make_shared<StrictOutput>();
    std::vector<FakeInputDevice*> inputs;
    app::PlayerEnvironment env;
    env.services = services;
    env.files = &files;
    env.list_devices = [] {
        std::vector<platform::OutputDeviceInfo> d(1);
        d[0].device_id = 0; d[0].name = "Fake synth";
        return d;
    };
    env.create_winmm = [standard] { return std::shared_ptr<platform::MidiOutput>(standard); };
    env.create_winmm_direct = [direct] { return std::shared_ptr<platform::MidiOutput>(direct); };
    env.list_inputs = [] {
        std::vector<platform::InputDeviceInfo> d(1);
        d[0].device_id = 3; d[0].name = "Fake loopback";
        return d;
    };
    env.create_input = [&inputs] { inputs.push_back(new FakeInputDevice()); return std::unique_ptr<platform::MidiInput>(inputs.back()); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    app::PlayerController c(env);
    c.refresh_live_inputs();
    c.toggle_live_input_device(0);
    c.set_live_input_on(true);
    check(c.live_input_on() && inputs.size() == 1 && inputs[0]->sink != nullptr, "switch test: MIDI In is on");
    if (!c.live_input_on() || inputs.empty()) return;
    platform::MidiInputSink* sink = inputs[0]->sink;
    std::atomic<bool> stop{ false };
    std::atomic<int> fed{ 0 };
    std::thread feeder([&] {   // a lot of MIDI arriving on the driver's thread
        for (int i = 0; !stop.load(); ++i) {
            sink->on_short_message(0, pk(static_cast<uint8_t>((i & 1) ? 0x80 : 0x90), static_cast<uint8_t>(40 + (i / 2) % 40), (i & 1) ? 0 : 100));
            fed.fetch_add(1);
            if ((i & 63) == 0) std::this_thread::yield();
        }
    });
    for (int k = 0; k < 24; ++k) {   // Direct WinMM ticked and unticked again and again
        c.toggle_direct_winmm();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    stop.store(true);
    feeder.join();
    check(standard->bad.load() == 0 && direct->bad.load() == 0, "switch test: nothing is sent to an output while it is closed or closing (standard " +
        std::to_string(standard->bad.load()) + ", direct " + std::to_string(direct->bad.load()) + ")");
    check(c.live_input_on(), "switch test: MIDI In is still on after the switches");
    const int before = standard->sends.load() + direct->sends.load();
    sink->on_short_message(0, pk(0x90, 60, 100));
    for (int i = 0; i < 400 && standard->sends.load() + direct->sends.load() == before; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(standard->sends.load() + direct->sends.load() > before, "switch test: MIDI arriving after the switches is played");
    c.shutdown();
    check(standard->bad.load() == 0 && direct->bad.load() == 0, "switch test: closing the program sends nothing to a closed output");
}

// ---- (review fable-wait F1): the windows' "selected device" output (Windows and Linux) passes Stop's release of a waiting
// sender on to the selected output. The Linux one used to leave it out, so Stop waited 2 seconds for a player held by the built-in
// synth in Wait mode and then reported "did not return". An output that holds every send until it is released, like that synth.
class HoldingOutput : public platform::MidiOutput {
public:
    const char* backend_name() const override { return "Holding"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return {}; }
    platform::OutputStatus open(uint32_t) override { return {}; }
    platform::OutputStatus close() override { return {}; }
    bool is_open() const override { return true; }
    platform::OutputStatus send_short(uint32_t) override
    {
        std::unique_lock<std::mutex> lock(m);
        waiting = true;
        cv.notify_all();
        cv.wait(lock, [this] { return released; });
        waiting = false;
        refused = true;   // the release refused the waiting message
        return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "stopped while waiting");
    }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent&) override { return send_short(0); }
    platform::OutputStatus reset() override { return {}; }
    platform::OutputStatus panic() override { return {}; }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string&) override {}
    void release_blocked_sender() override { std::lock_guard<std::mutex> lock(m); released = true; ++releases; cv.notify_all(); }
    void resume_blocked_sender() override { std::lock_guard<std::mutex> lock(m); released = false; ++resumes; }
    bool take_refused_on_release() override { std::lock_guard<std::mutex> lock(m); const bool r = refused; refused = false; return r; }
    std::mutex m;
    std::condition_variable cv;
    bool waiting = false, released = false, refused = false;
    int releases = 0, resumes = 0;
};
class SelectingOutput : public platform::ForwardingOutput {   // the shape of both windows' DispatchOutput
public:
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return {}; }
    platform::OutputStatus open(uint32_t) override { return {}; }
    void set_source_file(const std::string&) override {}
    platform::MidiOutput* selected = nullptr;
protected:
    platform::MidiOutput* target() const override { return selected; }
};

void test_selected_output_passes_release_on()
{
    HoldingOutput synth;
    SelectingOutput out;
    out.selected = &synth;
    std::atomic<bool> returned{ false };
    std::thread sender([&] { out.send_short(pk(0x80, 60, 0)); returned.store(true); });
    {
        std::unique_lock<std::mutex> lock(synth.m);
        synth.cv.wait_for(lock, std::chrono::seconds(2), [&] { return synth.waiting; });
    }
    out.release_blocked_sender();   // what Stop, Pause and a seek call before they wait for the sender
    const bool freed = wait_for([&] { return returned.load(); }, 1000);
    if (!freed) synth.release_blocked_sender();   // (the old behaviour: let the thread go so the test can end)
    sender.join();
    check(freed, "F1: Stop's release reaches the selected output through the window's output: the waiting sender is freed at once");
    check(out.take_refused_on_release(), "F1: the engine learns that the waiting message was refused by the release (kept for the restart)");
    check(!out.take_refused_on_release(), "F1: reading it clears it");
    out.resume_blocked_sender();
    check(synth.releases == 1 && synth.resumes == 1, "F1: release and resume each reach the selected output once");
    out.selected = nullptr;   // nothing selected: every call is harmless
    out.release_blocked_sender();
    out.resume_blocked_sender();
    platform::OutputStatus f;
    check(!out.take_refused_on_release() && !out.is_open() && !out.try_send_short(pk(0x90, 60, 1), f) && !f.ok() && out.close().ok(),
        "F1: with nothing selected nothing crashes and a send is refused");
}

struct FakeSink : platform::MidiInputSink {
    std::mutex m;
    std::vector<uint32_t> shorts; std::vector<std::vector<uint8_t>> longs; int errors = 0; std::string lost;
    void on_short_message(int, uint32_t p) override { std::lock_guard<std::mutex> l(m); shorts.push_back(p); }
    void on_long_data(int, const uint8_t* d, size_t n) override { std::lock_guard<std::mutex> l(m); longs.emplace_back(d, d + n); }
    void on_input_error(int) override { std::lock_guard<std::mutex> l(m); ++errors; }
    void on_input_lost(int, const std::string& s) override { std::lock_guard<std::mutex> l(m); lost = s; }
    size_t shorts_count() { std::lock_guard<std::mutex> l(m); return shorts.size(); }
    std::string lost_text() { std::lock_guard<std::mutex> l(m); return lost; }
};

// ---- Android's byte parser (platform/android/input/midi_byte_parser.h, plain C++; tested here on every platform)
void test_android_byte_parser()
{
    FakeSink sink;
    android::MidiByteParser parser(&sink, 2);
    auto feed = [&](std::vector<uint8_t> bytes) { parser.feed(bytes.data(), bytes.size()); };
    feed({ 0x90, 60, 100, 0x80, 60, 0 });
    check(sink.shorts.size() == 2 && sink.shorts[0] == pk(0x90, 60, 100) && sink.shorts[1] == pk(0x80, 60, 0), "two messages in one delivery");
    sink.shorts.clear();
    feed({ 0x90, 60, 100, 62, 90, 64 });   // running status, and a message cut off at the end of the delivery
    feed({ 80 });
    check(sink.shorts.size() == 3 && sink.shorts[1] == pk(0x90, 62, 90) && sink.shorts[2] == pk(0x90, 64, 80), "running status, and a message split between deliveries");
    sink.shorts.clear();
    feed({ 0xC5, 7, 0xD2, 40 });
    check(sink.shorts.size() == 2 && sink.shorts[0] == pk(0xC5, 7) && sink.shorts[1] == pk(0xD2, 40), "one-data-byte messages");
    sink.shorts.clear();
    feed({ 0xE0, 0x10, 0xF8, 0x20, 0xFE });   // real-time bytes inside a message
    check(sink.shorts.size() == 3 && sink.shorts[0] == 0xF8u && sink.shorts[1] == pk(0xE0, 0x10, 0x20) && sink.shorts[2] == 0xFEu, "real-time bytes between data bytes do not break a message");
    sink.shorts.clear(); sink.longs.clear();
    feed({ 0xF0, 0x7E, 0x7F });
    feed({ 0x09, 0x01, 0xF7 });
    check(sink.longs.size() == 1 && sink.longs[0] == std::vector<uint8_t>({ 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 }) && sink.shorts.empty(), "SysEx across two deliveries is one piece");
    feed({ 0xF0, 1, 2, 0x90, 60, 100 });   // a status byte inside SysEx drops the SysEx and goes on
    check(sink.longs.size() == 1 && sink.shorts.size() == 1 && sink.shorts[0] == pk(0x90, 60, 100), "a status byte inside SysEx ends it without an F7");
    sink.shorts.clear();
    FakeSink fresh;
    android::MidiByteParser second(&fresh, 0);
    const uint8_t stray[] = { 5, 6, 0xF2, 1, 2, 7 };   // data bytes with no status are ignored; song position takes two
    second.feed(stray, sizeof stray);
    check(fresh.shorts.size() == 1 && fresh.shorts[0] == pk(0xF2, 1, 2), "stray data bytes are ignored, system common messages are read");
}

#if !defined(_WIN32) && defined(MIDIBN_HAVE_ALSA)
// A scripted sequencer: events are queued by the test, wait_event hands them out (timeouts when empty).
struct FakeSeqInput : posix::AlsaSeqInput {
    std::mutex m;
    std::vector<snd_seq_event_t> queue;
    std::vector<uint8_t> sysex_storage;
    std::vector<posix::AlsaPortInfo> ports;
    bool opened = false;
    int open_result = 0, connect_result = 0;
    std::vector<std::pair<int, int>> connections;
    int open(const char*) override { if (open_result < 0) return open_result; opened = true; return 0; }
    bool is_open() const override { return opened; }
    int client_id() const override { return 128; }
    int create_input_port(const char*) override { return 0; }
    int list_ports(std::vector<posix::AlsaPortInfo>& p) override { p = ports; return 0; }
    int connect_from(int, int c, int p) override { connections.emplace_back(c, p); return (c == 0 ? 0 : connect_result); }
    int wait_event(int timeout_ms, snd_seq_event_t& e) override
    {
        {
            std::lock_guard<std::mutex> l(m);
            if (!queue.empty()) { e = queue.front(); queue.erase(queue.begin()); return 1; }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms < 5 ? timeout_ms : 5));
        return 0;
    }
    void close() override { opened = false; }
    void push(const snd_seq_event_t& e) { std::lock_guard<std::mutex> l(m); queue.push_back(e); }
};

snd_seq_event_t seq_event(snd_seq_event_type_t type, int src_client = 20)
{
    snd_seq_event_t e;
    std::memset(&e, 0, sizeof e);
    e.type = type;
    e.source.client = static_cast<unsigned char>(src_client);
    return e;
}

void test_alsa_input()
{
    uint32_t packed = 0; const uint8_t* data = nullptr; size_t length = 0;
    snd_seq_event_t on = seq_event(SND_SEQ_EVENT_NOTEON);
    on.data.note.channel = 3; on.data.note.note = 60; on.data.note.velocity = 100;
    check(posix::AlsaMidiInput::convert_event(on, packed, data, length) == 1 && packed == pk(0x93, 60, 100), "note on converts");
    snd_seq_event_t bend = seq_event(SND_SEQ_EVENT_PITCHBEND);
    bend.data.control.channel = 1; bend.data.control.value = -8192;
    check(posix::AlsaMidiInput::convert_event(bend, packed, data, length) == 1 && packed == pk(0xE1, 0, 0), "lowest pitch bend is 0/0");
    bend.data.control.value = 8191;
    check(posix::AlsaMidiInput::convert_event(bend, packed, data, length) == 1 && packed == pk(0xE1, 0x7F, 0x7F), "highest pitch bend is 7F/7F");
    snd_seq_event_t cc = seq_event(SND_SEQ_EVENT_CONTROLLER);
    cc.data.control.channel = 0; cc.data.control.param = 64; cc.data.control.value = 127;
    check(posix::AlsaMidiInput::convert_event(cc, packed, data, length) == 1 && packed == pk(0xB0, 64, 127), "controller converts");
    snd_seq_event_t pc = seq_event(SND_SEQ_EVENT_PGMCHANGE);
    pc.data.control.channel = 9; pc.data.control.value = 5;
    check(posix::AlsaMidiInput::convert_event(pc, packed, data, length) == 1 && packed == pk(0xC9, 5, 0), "program change converts");
    check(posix::AlsaMidiInput::convert_event(seq_event(SND_SEQ_EVENT_CLOCK), packed, data, length) == 1 && packed == 0xF8u, "clock converts (the session filters it)");
    check(posix::AlsaMidiInput::convert_event(seq_event(SND_SEQ_EVENT_PORT_START), packed, data, length) == 0, "an announcement plays nothing");
    const uint8_t sx[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    snd_seq_event_t ex = seq_event(SND_SEQ_EVENT_SYSEX);
    ex.data.ext.ptr = const_cast<uint8_t*>(sx); ex.data.ext.len = sizeof sx;
    check(posix::AlsaMidiInput::convert_event(ex, packed, data, length) == 2 && length == sizeof sx && data[0] == 0xF0, "SysEx is a piece");

    // the list: readable ports of other clients, named as the output list names them; our own clients and client 0 left out
    std::vector<posix::AlsaPortInfo> ports(5);
    const unsigned rw = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
    ports[0].client = 0; ports[0].port = 1; ports[0].client_name = "System"; ports[0].port_name = "Announce"; ports[0].capability = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
    ports[1].client = 20; ports[1].port = 0; ports[1].client_name = "Keystation"; ports[1].port_name = "Keystation MIDI 1"; ports[1].capability = rw;
    ports[2].client = 21; ports[2].port = 0; ports[2].client_name = "Synth"; ports[2].port_name = "Synth"; ports[2].capability = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;   // output only
    ports[3].client = 130; ports[3].port = 0; ports[3].client_name = "MIDIBottleneck Player"; ports[3].port_name = "Output"; ports[3].capability = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
    ports[4].client = 22; ports[4].port = 2; ports[4].client_name = "Hidden"; ports[4].port_name = "x"; ports[4].capability = rw | SND_SEQ_PORT_CAP_NO_EXPORT;
    std::vector<platform::InputDeviceInfo> found = posix::AlsaMidiInput::sources_from(ports, 128);
    check(found.size() == 1 && found[0].name == "Keystation: Keystation MIDI 1 (20:0)" && found[0].device_id == 20u * 256u,
        "only the keyboard is an input; named as in the output list");
    std::vector<platform::OutputDeviceInfo> outs = posix::AlsaMidiOutput::destinations_from(ports, 128);
    bool sameName = false;
    for (size_t i = 0; i < outs.size(); ++i) if (outs[i].name == found[0].name) sameName = true;
    check(sameName, "a device that is both input and output has the same name in both lists");

    // open, deliver, lose, close with the scripted sequencer
    FakeSeqInput* raw = new FakeSeqInput();
    raw->ports = ports;
    FakeSink sink;
    posix::AlsaMidiInput input{ std::unique_ptr<posix::AlsaSeqInput>(raw) };
    check(input.open(20u * 256u, &sink, 4).ok() && input.is_open(), "the ALSA input opens");
    check(raw->connections.size() == 2 && raw->connections[1] == std::make_pair(20, 0), "it subscribes to the announcements and the source");
    raw->push(on);
    raw->push(ex);
    for (int i = 0; i < 400 && (sink.shorts_count() < 1 || sink.longs.size() < 1); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(sink.shorts_count() == 1 && sink.shorts[0] == pk(0x93, 60, 100), "a note arrives at the sink");
    check(sink.longs.size() == 1 && sink.longs[0].size() == sizeof sx, "a SysEx arrives at the sink");
    snd_seq_event_t gone = seq_event(SND_SEQ_EVENT_PORT_EXIT, 0);
    gone.data.addr.client = 20; gone.data.addr.port = 0;
    raw->push(gone);
    for (int i = 0; i < 400 && sink.lost_text().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(sink.lost_text().find("was disconnected") != std::string::npos, "the source going away is reported in a plain sentence");
    check(input.close().ok() && !input.is_open() && input.close().ok(), "close joins the thread and is safe twice");

    FakeSeqInput* bad = new FakeSeqInput();
    bad->ports = ports; bad->connect_result = -ENODEV;
    posix::AlsaMidiInput failing{ std::unique_ptr<posix::AlsaSeqInput>(bad) };
    platform::OutputStatus st = failing.open(20u * 256u, &sink, 0);
    check(!st.ok() && st.message.find("could not be opened") != std::string::npos && st.message.find("Details:") != std::string::npos && !failing.is_open(),
        "a failed connection gives the plain sentence first and the details below");
    FakeSeqInput* none = new FakeSeqInput();
    none->open_result = -ENOENT;
    posix::AlsaMidiInput absent{ std::unique_ptr<posix::AlsaSeqInput>(none) };
    check(!absent.open(0, &sink, 0).ok() && absent.enumerate().empty(), "no sequencer: the open fails, the list is empty");
}
#endif

#ifdef _WIN32

void test_winmm_input_fake_device()
{
    std::vector<std::string> calls;
    void* instance = nullptr;
    win32::WinMmMidiInput::Api api;
    api.open = [&](void** h, uint32_t, void*, void* inst) { calls.push_back("open"); instance = inst; *h = reinterpret_cast<void*>(0x1234); return 0u; };
    api.prepare_header = [&](void*, void*, uint32_t) { calls.push_back("prepare"); return 0u; };
    api.add_buffer = [&](void*, void*, uint32_t) { calls.push_back("add"); return 0u; };
    api.unprepare_header = [&](void*, void*, uint32_t) { calls.push_back("unprepare"); return 0u; };
    api.start = [&](void*) { calls.push_back("start"); return 0u; };
    api.stop = [&](void*) { calls.push_back("stop"); return 0u; };
    api.reset = [&](void*) { calls.push_back("reset"); return 0u; };
    api.close = [&](void*) { calls.push_back("close"); return 0u; };
    api.error_text = [](uint32_t) { return std::wstring(L"fake"); };
    FakeSink sink;
    {
        win32::WinMmMidiInput input(api);
        check(input.open(3, &sink, 0).ok() && input.is_open(), "fake input opens");
        win32::WinMmMidiInput::on_native_message(0x3C3 /*MIM_DATA*/, reinterpret_cast<uintptr_t>(instance), 0x403C90, 0);
        check(sink.shorts.size() == 1 && sink.shorts[0] == 0x403C90u, "a short message reaches the sink");
        win32::WinMmMidiInput::on_native_message(0x3C5 /*MIM_ERROR*/, reinterpret_cast<uintptr_t>(instance), 0, 0);
        check(sink.errors == 1, "a driver error is reported");
        calls.clear();
        input.close();
        std::string order;
        for (const std::string& c : calls) order += c + " ";
        check(order == "stop reset unprepare unprepare unprepare unprepare close ", "close order: stop, reset, unprepare, close (" + order + ")");
        check(!input.is_open(), "closed");
        check(input.close().ok(), "closing twice is harmless");
    }
    api.open = [&](void** h, uint32_t, void*, void*) { *h = nullptr; return 4u; };
    win32::WinMmMidiInput failing(api);
    platform::OutputStatus st = failing.open(0, &sink, 0);
    check(!st.ok() && st.message.find("Details:") != std::string::npos && st.message.find("could not be opened") != std::string::npos,
        "an open failure gives the plain sentence first and the details below");
}
#endif

} // namespace

// the real output can tell a live (MIDI In) send from a song send while it is inside the call.
class LiveFlagRecorder : public Recorder {
public:
    LiveFlagRecorder() : Recorder(nullptr) {}
    platform::OutputStatus send_short(uint32_t packed) override { flags.push_back(app::live_send_active()); return Recorder::send_short(packed); }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& e) override { flags.push_back(app::live_send_active()); return Recorder::send_long(e); }
    std::vector<bool> flags;
};

void test_live_send_flag()
{
    std::shared_ptr<LiveFlagRecorder> out = std::make_shared<LiveFlagRecorder>();
    std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(out);
    std::shared_ptr<platform::MidiOutput> live = hub->live_view(), song = hub->song_view();
    check(!app::live_send_active(), "no live send outside a call");
    live->send_short(pk(0x90, 60, 100));
    song->send_short(pk(0x91, 62, 100));
    const uint8_t sysex[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    output::SystemExclusiveEvent e{};
    e.status = 0xF0;
    e.data = sysex;
    e.length = sizeof(sysex);
    live->send_long(e);
    song->send_long(e);
    live->panic();   // ends the live note 60 still held: a live send too
    check(out->flags.size() == 5, "five sends reached the real output");
    if (out->flags.size() == 5) {
        check(out->flags[0], "live short message is marked live");
        check(!out->flags[1], "song short message is not marked live");
        check(out->flags[2], "live SysEx is marked live");
        check(!out->flags[3], "song SysEx is not marked live");
        check(out->flags[4], "the live panic's note-off is marked live");
    }
    check(!app::live_send_active(), "the mark ends with the call");
}


// the whole shared path, MIDI In -> session -> song engine. With "Live notes skip
// the song's queue" off and a song playing, keys reach the song engine's output (not MIDI In's own engine), are counted
// once in MIDI In's "received" (not in its "played"); a flood of 8,200 is either played by the song's engine or counted
// lost at the input, never both and never silently; stopped, keys play on MIDI In's own engine again; ticked, the song
// engine never sees them.
class SharedTestSource : public platform::ByteSource {   // an in-memory test song
public:
    explicit SharedTestSource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset >= size()) return 0;
        size_t available = bytes_.size() - static_cast<size_t>(offset);
        size_t n = count < available ? count : available;
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }
private:
    std::vector<uint8_t> bytes_;
};

static std::shared_ptr<engine::PlaybackSong> shared_test_song(int notes)
{
    std::vector<uint8_t> track;
    for (int i = 0; i < notes; ++i) {   // one note every 24 ticks (125 ms at 120 bpm, 96 ppq), on channel 1
        const uint8_t key = static_cast<uint8_t>(36 + i % 40);
        track.insert(track.end(), { static_cast<uint8_t>(i == 0 ? 0 : 12), 0x90, key, 100, 12, 0x80, key, 0 });
    }
    track.insert(track.end(), { 0, 0xFF, 0x2F, 0 });
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    const uint32_t n = static_cast<uint32_t>(track.size());
    file.insert(file.end(), { uint8_t(n >> 24), uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n) });
    file.insert(file.end(), track.begin(), track.end());
    auto song = std::make_shared<Song>();
    SharedTestSource source(file);
    LoadError error;
    check(load_song(source, LoadOptions(), *song, error), "shared: test song loads");
    return engine::make_playback_song(*song, "memory.mid", song);
}

static int count_packed(Recorder& r, uint32_t packed)
{
    std::lock_guard<std::mutex> lock(r.m);
    int n = 0;
    for (const Sent& s : r.sent) if (!s.is_long && s.packed == packed) ++n;
    return n;
}

void test_shared_path_through_session()
{
    struct Rig {   // the session and the song engine, each on its own lock-step clock, advanced together
        std::shared_ptr<lockstep::LockStepEngineServices> services = std::make_shared<lockstep::LockStepEngineServices>();
        std::shared_ptr<lockstep::LockStepEngineServices> song_services = std::make_shared<lockstep::LockStepEngineServices>();
        engine::PlaybackEngine song_engine{ song_services };
        std::shared_ptr<Recorder> live_out = std::make_shared<Recorder>(services.get());
        std::shared_ptr<Recorder> song_out = std::make_shared<Recorder>(song_services.get());
        std::unique_ptr<app::LiveInputSession> session;
        Rig()
        {
            app::LiveInputSession::Environment env;
            env.services = services;
            session.reset(new app::LiveInputSession(env));
        }
        ~Rig() { services->command([&] { session->stop(); }); song_services->command([&] { song_engine.stop(); }); session.reset(); }
        void until(int64_t t) { services->run_until(t); song_services->run_until(t); }
        void key(int64_t t, uint32_t packed) { until(t); services->command([&] { session->on_short_message(0, packed); }); }
    };
    std::shared_ptr<engine::PlaybackSong> song = shared_test_song(40);   // about 5 s
    for (int ticked = 0; ticked < 2; ++ticked) {
        const std::string tag = ticked ? "shared (ticked): " : "shared (unticked): ";
        app::set_live_skips_queue(ticked != 0);
        Rig r;
        r.song_engine.set_simulate_slowdown(false);
        bool ok = false;
        std::string error;
        r.services->command([&] { ok = r.session->start(r.live_out, engine::ProcessingMode::Queue, r.song_engine, {}, error); });
        check(ok, tag + "MIDI In starts");
        engine::EngineError e;
        r.song_services->command([&] { e = r.song_engine.start(song, r.song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(e.ok(), tag + "the song starts");
        r.key(1000000, pk(0x9F, 100, 90));
        r.until(1200000);
        r.key(1500000, pk(0x8F, 100, 0));
        r.until(2000000);
        const int inSong = count_packed(*r.song_out, pk(0x9F, 100, 90)) + count_packed(*r.song_out, pk(0x8F, 100, 0));
        const int onOwn = count_packed(*r.live_out, pk(0x9F, 100, 90)) + count_packed(*r.live_out, pk(0x8F, 100, 0));
        app::LiveInputStats s = r.session->stats();
        if (!ticked) {
            check(inSong == 2 && onOwn == 0, tag + "keys go through the song's engine only (" + std::to_string(inSong) + " / " + std::to_string(onOwn) + ")");
            check(s.received == 2 && s.played == 0 && s.dropped == 0, tag + "MIDI In counts them received once, not played (" +
                std::to_string(s.received) + ", " + std::to_string(s.played) + ")");
            // a flood in one go: the feed holds 8192 between the engine's takes (the woken worker may take some meanwhile);
            // every message is either sent by the song's engine or counted lost at the input
            r.services->command([&] { for (int i = 0; i < 8200; ++i) r.session->on_short_message(0, pk(0xAF, 100, i & 0x7F)); });
            r.until(2500000);
            s = r.session->stats();
            int flood = 0;
            {
                std::lock_guard<std::mutex> lock(r.song_out->m);
                for (const Sent& x : r.song_out->sent) if (!x.is_long && (x.packed & 0xFFFF) == pk(0xAF, 100)) ++flood;
            }
            check(s.received == 8202 && s.played == 0 && flood + s.lost_at_input == 8200 && flood >= 8192,
                tag + "a flood: sent by the song's engine or lost at the input, never silent (" + std::to_string(flood) + " sent, " +
                std::to_string(s.lost_at_input) + " lost)");
            r.song_services->command([&] { r.song_engine.stop(); });
            r.key(3000000, pk(0x9F, 101, 90));
            r.key(3100000, pk(0x8F, 101, 0));
            r.until(3500000);
            check(count_packed(*r.live_out, pk(0x9F, 101, 90)) == 1 && count_packed(*r.live_out, pk(0x8F, 101, 0)) == 1 &&
                count_packed(*r.song_out, pk(0x9F, 101, 90)) == 0, tag + "stopped: keys sound on MIDI In's own engine");
        }
        else {
            check(inSong == 0 && onOwn == 2, tag + "keys stay on MIDI In's own engine (" + std::to_string(inSong) + " / " + std::to_string(onOwn) + ")");
            check(s.received == 2 && s.played == 2, tag + "MIDI In counts them received and played");
        }
    }
    app::set_live_skips_queue(true);
}

// (review F3): unticked, a key is held while it still waits behind the song's backlog, and MIDI In is
// turned off. "Turning MIDI In off ends the notes it started": its Note Off is queued behind its Note On in the song's
// queue, so the key is not left sounding when the song's engine sends it later.
void test_shared_midi_in_off_ends_waiting_keys()
{
    const std::string tag = "shared (MIDI In off with a key waiting): ";
    app::set_live_skips_queue(false);
    auto services = std::make_shared<lockstep::LockStepEngineServices>();
    auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
    {
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // 100 ms per message: a backlog
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(shared_test_song(20), song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0x9F, 100, 90)); });
        until(1100000);
        check(count_packed(*song_out, pk(0x9F, 100, 90)) == 0 && count_packed(*live_out, pk(0x9F, 100, 90)) == 0,
            tag + "the held key still waits in the song's queue");
        services->command([&] { session->stop(); });
        until(20000000);
        int on = -1, off = -1;
        {
            std::lock_guard<std::mutex> lock(song_out->m);
            for (size_t i = 0; i < song_out->sent.size(); ++i) {
                if (song_out->sent[i].is_long) continue;
                if (song_out->sent[i].packed == pk(0x9F, 100, 90) && on < 0) on = static_cast<int>(i);
                if (song_out->sent[i].packed == pk(0x8F, 100, 0) || song_out->sent[i].packed == pk(0x9F, 100, 0)) off = static_cast<int>(i);
            }
        }
        check(on >= 0 && off > on, tag + "the song's engine sends the key's Note On, then its Note Off (" + std::to_string(on) + ", " +
            std::to_string(off) + ")");
        check(count_packed(*live_out, pk(0x9F, 100, 90)) == 0, tag + "nothing went to MIDI In's own engine");
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// The position of the first / last short message `packed` in what `r` recorded (-1: none).
static int first_packed_at(Recorder& r, uint32_t packed)
{
    std::lock_guard<std::mutex> lock(r.m);
    for (size_t i = 0; i < r.sent.size(); ++i) if (!r.sent[i].is_long && r.sent[i].packed == packed) return static_cast<int>(i);
    return -1;
}

// unticked, "Preserve playback queue on Pause and Seek" on, a backlog. During a
// preserved Pause a new key sounds at once on MIDI In's own engine, and its release (after Resume) goes there too,
// not behind the song's kept queue (fails without the fix: the release waited in the song's queue); a waiting key's
// release pressed during the Pause stays behind its Note On in the song's queue. Turning MIDI In off during a
// preserved Pause does not wait for a queue that cannot move, and the key's Note Off still follows its Note On.
void test_shared_preserved_pause_through_session()
{
    app::set_live_skips_queue(false);
    for (int off = 0; off < 2; ++off) {
        const std::string tag = off ? "shared (preserved pause, MIDI In off): " : "shared (preserved pause): ";
        auto services = std::make_shared<lockstep::LockStepEngineServices>();
        auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
        auto key = [&](uint32_t packed) { services->command([&] { session->on_short_message(0, packed); }); };
        song_engine.set_preserve_playback_queue_on_pause_seek(true);
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // 100 ms per message
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(shared_test_song(20), song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        key(pk(0x9F, 100, 90));   // waits behind the backlog
        until(1100000);
        song_services->command([&] { e = song_engine.pause(); });
        check(e.ok(), tag + "the song pauses (queue kept)");
        until(1200000);
        check(count_packed(*song_out, pk(0x9F, 100, 90)) == 0, tag + "the waiting key's Note On is still queued");
        if (!off) {
            key(pk(0x9F, 101, 90));
            until(1600000);
            check(song_engine.state() == engine::PlaybackState::Paused, tag + "still paused");
            int64_t bAt = -1;
            {
                std::lock_guard<std::mutex> lock(live_out->m);
                for (const Sent& x : live_out->sent) if (!x.is_long && x.packed == pk(0x9F, 101, 90)) { bAt = x.time; break; }
            }
            check(bAt >= 0 && count_packed(*song_out, pk(0x9F, 101, 90)) == 0,
                tag + "a key pressed during the Pause sounds at once on MIDI In's own engine (at " + std::to_string(bAt) + ")");
            key(pk(0x8F, 100, 0));   // the waiting key's release
            until(1650000);
            check(count_packed(*live_out, pk(0x8F, 100, 0)) == 0, tag + "the waiting key's release does not overtake its Note On");
            song_services->command([&] { song_engine.resume(); });
            until(1700000);
            key(pk(0x8F, 101, 0));
            until(2200000);
            check(count_packed(*live_out, pk(0x8F, 101, 0)) == 1 && count_packed(*song_out, pk(0x8F, 101, 0)) == 0,
                tag + "that key's release, after Resume, goes to the same engine at once (" + std::to_string(count_packed(*live_out, pk(0x8F, 101, 0))) +
                " / " + std::to_string(count_packed(*song_out, pk(0x8F, 101, 0))) + ")");
        }
        else {
            const auto t0 = std::chrono::steady_clock::now();
            services->command([&] { session->stop(); });
            const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            check(waited < 500, tag + "turning MIDI In off does not wait for the paused queue (" + std::to_string(waited) + " ms)");
            song_services->command([&] { song_engine.resume(); });
        }
        until(30000000);
        const int on = first_packed_at(*song_out, pk(0x9F, 100, 90)), rel = first_packed_at(*song_out, pk(0x8F, 100, 0));
        check(on >= 0 && rel > on, tag + "the song's engine sends the waiting key's Note On, then its Note Off (" + std::to_string(on) + ", " +
            std::to_string(rel) + ")");
        check(count_packed(*live_out, pk(0x9F, 100, 90)) == 0 && count_packed(*live_out, pk(0x8F, 100, 0)) == 0,
            tag + "the waiting key never went to MIDI In's own engine");
        if (!off) services->command([&] { session->stop(); });
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (third review F2, F4, F5): unticked, Preserve on, a backlog; the sustain pedal (CC 64) around a
// preserved Pause. Variant 0 (F2, a piano sending continuous pedal values): pedal down into the run before the Pause,
// 100 and then 0 during it, a key played during it: MIDI In's own engine gets the pedal-off, so nothing rings on there
// (failed before: the 0 went only into the paused queue). Variant 1 (F4): pedal down before the Pause, a key during it:
// MIDI In's own engine gets the pedal first (the key is sustained as played); the pedal-off after Resume reaches both
// engines. Variant 2 (F4): pedal pressed during the Pause: it sounds on MIDI In's own engine at once and reaches the
// song's engine after Resume, before a key played after Resume (that key is sustained); its release reaches both.
void test_shared_preserved_pause_pedals()
{
    app::set_live_skips_queue(false);
    for (int variant = 0; variant < 3; ++variant) {
        const std::string tag = "shared (preserved pause, pedal " + std::to_string(variant) + "): ";
        auto services = std::make_shared<lockstep::LockStepEngineServices>();
        auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
        auto key = [&](uint32_t packed) { services->command([&] { session->on_short_message(0, packed); }); };
        song_engine.set_preserve_playback_queue_on_pause_seek(true);
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // 100 ms per message
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(shared_test_song(20), song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        if (variant != 2) key(pk(0xBF, 64, 127));   // waits in the song's queue
        until(1100000);
        song_services->command([&] { e = song_engine.pause(); });
        until(1200000);
        check(e.ok() && count_packed(*song_out, pk(0xBF, 64, 127)) == 0, tag + "paused, the queue kept");
        if (variant == 0) {
            key(pk(0xBF, 64, 100));
            key(pk(0x9F, 101, 90));
            until(1300000);
            key(pk(0xBF, 64, 0));
            key(pk(0x8F, 101, 0));
            until(1500000);
            check(count_packed(*live_out, pk(0xBF, 64, 0)) == 1, tag + "the pedal-off reaches MIDI In's own engine, nothing rings on there (" +
                std::to_string(count_packed(*live_out, pk(0xBF, 64, 0))) + ")");
            song_services->command([&] { song_engine.resume(); });
        }
        else if (variant == 1) {
            key(pk(0x9F, 101, 90));
            until(1400000);
            const int pedal = first_packed_at(*live_out, pk(0xBF, 64, 127)), note = first_packed_at(*live_out, pk(0x9F, 101, 90));
            check(pedal >= 0 && note > pedal, tag + "MIDI In's own engine gets the held pedal before the key played during the Pause (" +
                std::to_string(pedal) + ", " + std::to_string(note) + ")");
            key(pk(0x8F, 101, 0));
            song_services->command([&] { song_engine.resume(); });
            until(1500000);
            key(pk(0xBF, 64, 0));
            until(1700000);
            check(count_packed(*live_out, pk(0xBF, 64, 0)) == 1, tag + "the pedal-off after Resume reaches MIDI In's own engine");
        }
        else {
            key(pk(0xBF, 64, 127));
            until(1300000);
            check(count_packed(*live_out, pk(0xBF, 64, 127)) == 1, tag + "a pedal pressed during the Pause applies at once on MIDI In's own engine");
            song_services->command([&] { song_engine.resume(); });
            until(1400000);
            key(pk(0x9F, 102, 90));
            key(pk(0x8F, 102, 0));
            key(pk(0xBF, 64, 0));
            until(1500000);
            check(count_packed(*live_out, pk(0xBF, 64, 0)) == 1, tag + "its release reaches MIDI In's own engine");
        }
        until(40000000);
        const int down = first_packed_at(*song_out, pk(0xBF, 64, 127)), up = first_packed_at(*song_out, pk(0xBF, 64, 0));
        check(down >= 0 && up > down, tag + "the song's engine gets the pedal, then its release (" + std::to_string(down) + ", " + std::to_string(up) + ")");
        if (variant == 2) {
            const int note = first_packed_at(*song_out, pk(0x9F, 102, 90));
            check(note > down && up > note, tag + "a key played after Resume is sustained on the song's engine (" + std::to_string(note) + ")");
        }
        services->command([&] { session->stop(); });
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (third review F1, F5): unticked, Wait mode, a backlog. A key's Note On still waits in the song's run when
// a processing-setting restart hands it back: it sounds on MIDI In's own engine. The continuation (a new run) then plays
// (variant 0) or is paused with Preserve on (variant 1) when the key is released: the release must reach MIDI In's own
// engine, not the new run's queue (failed before: the note sounded on until MIDI In was turned off).
void test_shared_handed_back_key_release()
{
    app::set_live_skips_queue(false);
    for (int variant = 0; variant < 2; ++variant) {
        const std::string tag = std::string("shared (handed back, then released") + (variant ? ", paused" : "") + "): ";
        auto services = std::make_shared<lockstep::LockStepEngineServices>();
        auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        int64_t now = 0;
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); now = t; };
        song_engine.set_preserve_playback_queue_on_pause_seek(true);
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // 100 ms per message
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        std::shared_ptr<engine::PlaybackSong> song = shared_test_song(40);
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(song, song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0x9F, 100, 90)); });
        until(1050000);
        engine::PlaybackSnapshot before = song_engine.snapshot();
        song_services->command([&] { e = song_engine.stop_for_restart(); });
        const int32_t resume = song_engine.resume_event_index();
        if (resume >= 0) song_engine.request_next_start_event_index(resume);
        song_services->command([&] { e = song_engine.start(song, song_out, engine::ProcessingMode::Queue, before.intended_timeline_microseconds, false, true); });
        check(e.ok(), tag + "the continuation starts");
        until(now + 100000);
        const bool handedBack = count_packed(*live_out, pk(0x9F, 100, 90)) == 1;
        check(handedBack && count_packed(*song_out, pk(0x9F, 100, 90)) == 0, tag + "the waiting key was handed back to MIDI In's own engine");
        if (variant) { song_services->command([&] { e = song_engine.pause(); }); until(now + 100000); }
        services->command([&] { session->on_short_message(0, pk(0x8F, 100, 0)); });
        until(now + 200000);
        check(count_packed(*live_out, pk(0x8F, 100, 0)) == 1, tag + "its release reaches MIDI In's own engine (" +
            std::to_string(count_packed(*live_out, pk(0x8F, 100, 0))) + ")");
        if (variant) song_services->command([&] { song_engine.resume(); });
        until(now + 20000000);
        check(count_packed(*song_out, pk(0x8F, 100, 0)) == 0, tag + "and not the song's engine");
        services->command([&] { session->stop(); });
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (third review F3, F5): unticked, sustain pedal and a key pressed into the song's run, then MIDI In is
// turned off: the queued Note Off is followed by a pedal-off, so the key does not ring on under the held pedal (failed
// before: no pedal-off was queued).
void test_shared_midi_in_off_releases_pedal()
{
    const std::string tag = "shared (MIDI In off, pedal held): ";
    app::set_live_skips_queue(false);
    auto services = std::make_shared<lockstep::LockStepEngineServices>();
    auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
    {
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(shared_test_song(40), song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0xBF, 64, 127)); session->on_short_message(0, pk(0x9F, 100, 90)); });
        until(1200000);
        services->command([&] { session->stop(); });
        until(20000000);
        const int note = first_packed_at(*song_out, pk(0x9F, 100, 90)), up = first_packed_at(*song_out, pk(0xBF, 64, 0));
        const int offAt = first_packed_at(*song_out, pk(0x8F, 100, 0));
        check(note >= 0 && offAt > note && up > offAt, tag + "the song's engine gets the Note Off, then the pedal-off (" + std::to_string(note) +
            ", " + std::to_string(offAt) + ", " + std::to_string(up) + ")");
        check(count_packed(*live_out, pk(0xBF, 64, 127)) == 0, tag + "nothing went to MIDI In's own engine");
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (review 4 N2): unticked, a backlog of 100 ms per message. The sustain pedal is pressed into the song's
// run and still waits behind the backlog when a restart hands it back to MIDI In's own engine; its release must follow
// it there, not go into the new run's queue (failed without the hand-back's pedal branch: the pedal stayed down on
// MIDI In's own engine).
void test_shared_handed_back_pedal_release()
{
    const std::string tag = "shared (pedal handed back, then released): ";
    app::set_live_skips_queue(false);
    auto services = std::make_shared<lockstep::LockStepEngineServices>();
    auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
    {
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        int64_t now = 0;
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); now = t; };
        song_engine.set_preserve_playback_queue_on_pause_seek(true);
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // 100 ms per message
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        std::shared_ptr<engine::PlaybackSong> song = shared_test_song(40);
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(song, song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0xBF, 64, 127)); });
        until(1050000);
        engine::PlaybackSnapshot before = song_engine.snapshot();
        song_services->command([&] { e = song_engine.stop_for_restart(); });
        const int32_t resume = song_engine.resume_event_index();
        if (resume >= 0) song_engine.request_next_start_event_index(resume);
        song_services->command([&] { e = song_engine.start(song, song_out, engine::ProcessingMode::Queue, before.intended_timeline_microseconds, false, true); });
        check(e.ok(), tag + "the continuation starts");
        until(now + 100000);
        check(count_packed(*live_out, pk(0xBF, 64, 127)) == 1 && count_packed(*song_out, pk(0xBF, 64, 127)) == 0,
            tag + "the waiting pedal press was handed back to MIDI In's own engine");
        services->command([&] { session->on_short_message(0, pk(0xBF, 64, 0)); });
        until(now + 20000000);
        check(count_packed(*live_out, pk(0xBF, 64, 0)) == 1, tag + "its release reaches MIDI In's own engine (" +
            std::to_string(count_packed(*live_out, pk(0xBF, 64, 0))) + ")");
        check(count_packed(*song_out, pk(0xBF, 64, 0)) == 0, tag + "and not the song's engine");
        services->command([&] { session->stop(); });
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (review 4 N2): unticked, no song playing, a key and the sustain pedal held on MIDI In's own engine,
// MIDI In turned off (its own engine ends them) and on again, then the song plays and both are released: MIDI In's new
// run of its own engine gets no release for what its previous run ended (failed without end_shared_notes clearing
// MIDI In's own tracking: both releases went to MIDI In's own engine).
void test_shared_restart_forgets_own_tracking()
{
    const std::string tag = "shared (MIDI In off and on, own engine's keys forgotten): ";
    app::set_live_skips_queue(false);
    auto services = std::make_shared<lockstep::LockStepEngineServices>();
    auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
    {
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto live_out2 = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        check(ok, tag + "MIDI In starts");
        until(100000);
        services->command([&] { session->on_short_message(0, pk(0xBF, 64, 127)); session->on_short_message(0, pk(0x9F, 100, 90)); });
        until(200000);
        check(count_packed(*live_out, pk(0x9F, 100, 90)) == 1 && count_packed(*live_out, pk(0xBF, 64, 127)) == 1,
            tag + "with no song playing, the key and pedal sound on MIDI In's own engine");
        services->command([&] { session->stop(); });
        until(300000);
        services->command([&] { ok = session->start(live_out2, engine::ProcessingMode::Queue, song_engine, {}, error); });
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(shared_test_song(40), song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start again");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0x8F, 100, 0)); session->on_short_message(0, pk(0xBF, 64, 0)); });
        until(20000000);
        check(count_packed(*live_out2, pk(0x8F, 100, 0)) == 0 && count_packed(*live_out2, pk(0xBF, 64, 0)) == 0,
            tag + "MIDI In's new own engine gets no release for what the last one ended (" +
            std::to_string(count_packed(*live_out2, pk(0x8F, 100, 0))) + ", " + std::to_string(count_packed(*live_out2, pk(0xBF, 64, 0))) + ")");
        services->command([&] { session->stop(); });
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}


// (second review N1): unticked, Wait mode, a backlog. A key's Note On has been sent by the song's engine, its
// Note Off still waits behind the backlog, MIDI In is turned off, then a processing-setting restart keeps the backlog
// (no silence). The run hands the Note Off back; MIDI In is off, so the song's engine must still send that real Note Off
// (after the Note On) instead of leaving the key sounding. Fails without the fix (the Note Off was discarded).
void test_shared_midi_in_off_then_wait_restart()
{
    const std::string tag = "shared (MIDI In off, then a Wait restart): ";
    app::set_live_skips_queue(false);
    auto services = std::make_shared<lockstep::LockStepEngineServices>();
    auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
    {
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        int64_t now = 0;
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); now = t; };
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // 100 ms per message: a backlog
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        std::shared_ptr<engine::PlaybackSong> song = shared_test_song(40);
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(song, song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0x9F, 100, 90)); });
        while (first_packed_at(*song_out, pk(0x9F, 100, 90)) < 0 && now < 6000000) until(now + 10000);
        check(first_packed_at(*song_out, pk(0x9F, 100, 90)) >= 0, tag + "the key's Note On is sent by the song's engine (it sounds)");
        services->command([&] { session->stop(); });   // its Note Off is queued behind the song's backlog
        check(first_packed_at(*song_out, pk(0x8F, 100, 0)) < 0, tag + "the key's Note Off still waits");
        engine::PlaybackSnapshot before = song_engine.snapshot();
        song_services->command([&] { e = song_engine.stop_for_restart(); });
        const int32_t resume = song_engine.resume_event_index();
        check(e.ok() && resume >= 0, tag + "the restart keeps the backlog and reports where to continue");
        if (resume >= 0) song_engine.request_next_start_event_index(resume);
        song_services->command([&] { e = song_engine.start(song, song_out, engine::ProcessingMode::Queue, before.intended_timeline_microseconds, false, true); });
        check(e.ok(), tag + "the continuation starts");
        until(now + 20000000);
        const int on = first_packed_at(*song_out, pk(0x9F, 100, 90));
        int off = -1;
        {
            std::lock_guard<std::mutex> lock(song_out->m);
            for (size_t i = 0; i < song_out->sent.size(); ++i)
                if (!song_out->sent[i].is_long && (song_out->sent[i].packed == pk(0x8F, 100, 0) || song_out->sent[i].packed == pk(0x9F, 100, 0)))
                    off = static_cast<int>(i);
        }
        check(on >= 0 && off > on, tag + "the key's real Note Off is sent after its Note On, nothing left sounding (" +
            std::to_string(on) + ", " + std::to_string(off) + ")");
        check(count_packed(*song_out, pk(0x8F, 100, 0)) + count_packed(*song_out, pk(0x9F, 100, 0)) == 1, tag + "sent once");
        check(count_packed(*live_out, pk(0x9F, 100, 90)) == 0, tag + "nothing went to MIDI In's own engine");
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (second review test gap, F2 at accept): unticked, a key's Note On waits in the song's queue; the box is then
// ticked while that run plays. The key's release must still go into the same run's queue (behind its Note On), not to MIDI
// In's own engine at once, where it would overtake its Note On and leave the key sounding. Fails if accept() goes back to
// "if (!live_skips_queue())".
void test_shared_tick_during_run_keeps_release_in_queue()
{
    const std::string tag = "shared (ticked during a run): ";
    app::set_live_skips_queue(false);
    auto services = std::make_shared<lockstep::LockStepEngineServices>();
    auto song_services = std::make_shared<lockstep::LockStepEngineServices>();
    {
        engine::PlaybackEngine song_engine{ song_services };
        auto live_out = std::make_shared<Recorder>(services.get());
        auto song_out = std::make_shared<Recorder>(song_services.get());
        app::LiveInputSession::Environment env;
        env.services = services;
        std::unique_ptr<app::LiveInputSession> session(new app::LiveInputSession(env));
        auto until = [&](int64_t t) { services->run_until(t); song_services->run_until(t); };
        song_engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 100000, 31250, 0);   // a backlog
        bool ok = false;
        std::string error;
        services->command([&] { ok = session->start(live_out, engine::ProcessingMode::Queue, song_engine, {}, error); });
        engine::EngineError e;
        song_services->command([&] { e = song_engine.start(shared_test_song(40), song_out, engine::ProcessingMode::Queue, 0, false, false); });
        check(ok && e.ok(), tag + "MIDI In and the song start");
        until(1000000);
        services->command([&] { session->on_short_message(0, pk(0x9F, 100, 90)); });
        until(1100000);
        check(first_packed_at(*song_out, pk(0x9F, 100, 90)) < 0, tag + "the key's Note On waits in the song's queue");
        app::set_live_skips_queue(true);
        services->command([&] { session->on_short_message(0, pk(0x8F, 100, 0)); });
        until(1200000);
        check(count_packed(*live_out, pk(0x8F, 100, 0)) == 0, tag + "the release does not go to MIDI In's own engine ahead of its Note On");
        until(20000000);
        const int on = first_packed_at(*song_out, pk(0x9F, 100, 90));
        const int off = first_packed_at(*song_out, pk(0x8F, 100, 0));
        check(on >= 0 && off > on, tag + "the song's engine sends the Note On, then its Note Off (" + std::to_string(on) + ", " +
            std::to_string(off) + ")");
        check(count_packed(*live_out, pk(0x9F, 100, 90)) + count_packed(*live_out, pk(0x8F, 100, 0)) == 0, tag + "nothing on MIDI In's own engine");
        services->command([&] { session->stop(); });
        song_services->command([&] { song_engine.stop(); });
        session.reset();
    }
    app::set_live_skips_queue(true);
}

// (review gap step 1; "The song's channel panel will also apply to the keys I play when Live
// notes skip the song's queue is unchecked", "MIDIBottleneck's statistics group would also represent the MIDI In
// notes"): unticked, with no song playing, the keys sound on MIDI In's own engine, follow the song's Channels window
// (mute, forced values) and are counted in the song's Statistics (from its last reset on). Ticked: as before.
void test_controller_shared_idle_keys()
{
#ifdef _WIN32
    win32::Win32FileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
#else
    posix::PosixFileSystem files;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<posix::PosixEngineServices>();
#endif
    std::shared_ptr<Recorder> out = std::make_shared<Recorder>(nullptr);
    out->opened = false;
    std::vector<FakeInputDevice*> inputs;
    app::PlayerEnvironment env;
    env.services = services;
    env.files = &files;
    env.list_devices = [] {
        std::vector<platform::OutputDeviceInfo> d(1);
        d[0].device_id = 0; d[0].name = "Fake device A";
        return d;
    };
    env.create_winmm = [out] { return std::shared_ptr<platform::MidiOutput>(out); };
    env.list_inputs = [] {
        std::vector<platform::InputDeviceInfo> d(1);
        d[0].device_id = 7; d[0].name = "Fake keyboard";
        return d;
    };
    env.create_input = [&inputs] { inputs.push_back(new FakeInputDevice()); return std::unique_ptr<platform::MidiInput>(inputs.back()); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    const std::string tag = "shared idle keys: ";
    app::set_live_skips_queue(false);
    {
        app::PlayerController c(env);
        c.refresh_live_inputs();
        c.toggle_live_input_device(0);
        c.engine().set_channel_enabled(15, false);                                   // the Channels window: channel 16 muted
        c.engine().set_channel_override(0, ChannelAttribute::Volume, 50);            // channel 1's volume forced to 50
        engine::ChannelRule half;
        half.percent = 50;
        c.engine().set_channel_rule(0, ChannelAttribute::Expression, half);          // channel 1's expression at half the value
        engine::ChannelNoteRule octave;
        octave.key_shift = 12;
        c.engine().set_channel_note_rule(2, octave);                                 // channel 3's notes an octave up
        c.set_live_input_on(true);
        check(c.live_input_on() && inputs.size() == 1 && inputs[0]->sink != nullptr, tag + "MIDI In on");
        auto wait_for = [&](uint32_t packed, int n) {
            for (int i = 0; i < 400 && count_packed(*out, packed) < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return count_packed(*out, packed);
        };
        auto events = [&] { c.refresh(); return c.view().statistics.values[4]; };
        const std::string before = events();
        check(before.rfind("0", 0) == 0, tag + "the song's Events start at 0: " + before);
        check(wait_for(pk(0xB0, 7, 50), 1) == 1, tag + "the forced volume of channel 1 is sent by MIDI In's own engine");
        { std::lock_guard<std::mutex> lock(out->m); out->sent.clear(); }
        c.reset_statistics_clicked();
        inputs[0]->sink->on_short_message(0, pk(0x9F, 70, 90));                    // muted channel 16
        inputs[0]->sink->on_short_message(0, pk(0x90, 60, 100));                   // channel 1
        inputs[0]->sink->on_short_message(0, pk(0xB0, 7, 120));                    // the forced volume replaces the key's own
        inputs[0]->sink->on_short_message(0, pk(0xB0, 11, 100));                   // the rule halves the key's expression
        check(wait_for(pk(0xB0, 11, 50), 1) == 1 && count_packed(*out, pk(0xB0, 11, 100)) == 0, tag + "a rule changes what the keyboard sends");
        inputs[0]->sink->on_short_message(0, pk(0x92, 60, 100));
        check(wait_for(pk(0x92, 72, 100), 1) == 1 && count_packed(*out, pk(0x92, 60, 100)) == 0, tag + "the note rule moves the keyboard's notes");
        check(wait_for(pk(0x90, 60, 100), 1) == 1, tag + "a key on channel 1 sounds at once");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        check(count_packed(*out, pk(0x9F, 70, 90)) == 0, tag + "a key on the muted channel 16 is not sent");
        check(count_packed(*out, pk(0xB0, 7, 120)) == 0, tag + "the forced volume is kept (the key's volume 120 is not sent)");
        const std::string counted = events();
        const std::string line = c.view().live_input_text;   // "Live in: 5 received, N played, M dropped"
        const size_t a = line.find("received, "), b = line.find(" played");
        const std::string played = a != std::string::npos && b != std::string::npos ? line.substr(a + 10, b - a - 10) : "?";
        check(played != "0" && played != "?" && counted.rfind(played, 0) == 0,
            tag + "the song's Events count what MIDI In's own engine played (" + played + "): " + counted);
        check(line.rfind("Live in: 5 received", 0) == 0, tag + "Live in still counts them: " + line);
        c.reset_statistics_clicked();
        check(events().rfind("0", 0) == 0, tag + "Reset statistics clears them from the song's Events: " + events());

        app::set_live_skips_queue(true);                                             // ticked: as before
        c.refresh();
        { std::lock_guard<std::mutex> lock(out->m); out->sent.clear(); }
        inputs[0]->sink->on_short_message(0, pk(0x9F, 71, 90));
        inputs[0]->sink->on_short_message(0, pk(0xB0, 7, 121));
        inputs[0]->sink->on_short_message(0, pk(0xB0, 11, 101));
        check(wait_for(pk(0xB0, 11, 101), 1) == 1, tag + "ticked: no rule either");
        inputs[0]->sink->on_short_message(0, pk(0x92, 61, 101));
        check(wait_for(pk(0x92, 61, 101), 1) == 1, tag + "ticked: no note rule either");
        check(wait_for(pk(0x9F, 71, 90), 1) == 1, tag + "ticked: channel 16 sounds (the Channels window does not apply)");
        check(wait_for(pk(0xB0, 7, 121), 1) == 1, tag + "ticked: the key's own volume is sent");
        check(events().rfind("0", 0) == 0, tag + "ticked: the song's Events do not count them: " + events());
        c.shutdown();
    }
    app::set_live_skips_queue(true);
}

// (U4): a real output that takes groups, records every message and its group calls, and can mark one message as
// refused at a release (stopping its group right after it, as the contract asks) or fail one.
class GroupTaker : public platform::MidiOutput {
public:
    const char* backend_name() const override { return "GroupTaker"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return {}; }
    platform::OutputStatus open(uint32_t) override { return {}; }
    platform::OutputStatus close() override { return {}; }
    bool is_open() const override { return true; }
    platform::OutputStatus send_short(uint32_t packed) override { platform::OutputStatus f; try_send_short(packed, f); return f; }
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override
    {
        if (static_cast<int>(got.size()) == failAt) { failure = platform::OutputStatus::failure(platform::OutputErrorKind::IoError, "Failed."); failAt = -1; return false; }
        got.push_back(packed);
        if (static_cast<int>(got.size()) - 1 == refuseAt) { refused = true; refuseAt = -1; }
        return true;
    }
    bool takes_short_groups() const override { return groups; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override
    {
        ++groupCalls;
        largest = count > largest ? count : largest;
        for (uint32_t i = 0; i < count; ++i) {
            if (!try_send_short(packed[i], failure)) return false;
            processed = i + 1;
            if (refused) return true;
        }
        return true;
    }
    bool take_refused_on_release() override { const bool r = refused; refused = false; return r; }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent&) override { return {}; }
    platform::OutputStatus reset() override { return {}; }
    platform::OutputStatus panic() override { return {}; }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return {}; }
    void set_source_file(const std::string&) override {}
    std::vector<uint32_t> got;
    bool groups = true, refused = false;
    int refuseAt = -1, failAt = -1, groupCalls = 0;
    uint32_t largest = 0;
};

void test_group_hand_over()
{
    std::vector<uint32_t> msgs;
    for (uint32_t i = 0; i < 40; ++i) msgs.push_back((i & 1 ? 0x80u : 0x90u) | (i % 16) | ((i % 128) << 8) | ((i & 1 ? 0u : 64u) << 16));
    {   // the song's view passes the group on in pieces of at most 16, every message once, in order
        std::shared_ptr<GroupTaker> real = std::make_shared<GroupTaker>();
        std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(real);
        std::shared_ptr<platform::MidiOutput> song = hub->song_view(), live = hub->live_view();
        check(song->takes_short_groups(), "U4REST: the song's view takes groups when the real output does");
        check(!live->takes_short_groups(), "U4REST: the live view never takes groups");
        uint32_t processed = 0;
        platform::OutputStatus f;
        check(song->try_send_short_group(msgs.data(), 40, processed, f) && processed == 40, "U4REST: a group of 40 is sent whole");
        check(real->got == msgs, "U4REST: the same messages in the same order");
        check(real->groupCalls == 3 && real->largest == 16, "U4REST: in pieces of at most 16 (16, 16, 8)");
        check(!song->take_refused_on_release(), "U4REST: no refused mark");
        real->groups = false;
        check(!song->takes_short_groups(), "U4REST: a real output that sends one by one is sent to one by one");
    }
    {   // a message refused at Stop: the group stops right after it, the view keeps the mark for the engine
        std::shared_ptr<GroupTaker> real = std::make_shared<GroupTaker>();
        std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(real);
        std::shared_ptr<platform::MidiOutput> song = hub->song_view();
        real->refuseAt = 19;   // in the second piece
        uint32_t processed = 0;
        platform::OutputStatus f;
        check(song->try_send_short_group(msgs.data(), 40, processed, f) && processed == 20, "U4REST: stops right after the refused message");
        check(song->take_refused_on_release() && !song->take_refused_on_release(), "U4REST: the refused mark is the view's, read once");
        check(real->got.size() == 20, "U4REST: nothing after the refused message went out");
        processed = 0;
        check(song->try_send_short_group(msgs.data() + 20, 20, processed, f) && processed == 20 && real->got == msgs, "U4REST: the rest follows in order");
    }
    {   // a failure: false, `processed` names the failed message, which did not go out
        std::shared_ptr<GroupTaker> real = std::make_shared<GroupTaker>();
        std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(real);
        std::shared_ptr<platform::MidiOutput> song = hub->song_view();
        real->failAt = 21;
        uint32_t processed = 0;
        platform::OutputStatus f;
        check(!song->try_send_short_group(msgs.data(), 40, processed, f) && processed == 21 && !f.ok() && real->got.size() == 21,
            "U4REST: a failure in the second piece names that message");
    }
    {   // the "None" output takes a whole group in one call
        platform::NoneMidiOutput none;
        uint32_t processed = 0;
        platform::OutputStatus f;
        check(none.takes_short_groups() && none.try_send_short_group(msgs.data(), 40, processed, f) && processed == 40 && f.ok(),
            "U4REST: None takes a whole group");
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test_group_hand_over();
    test_live_send_flag();
    test_events_while_stopped_arrive_plus_zero();
    test_timing_filter_and_system_messages();
    test_sysex_assembled_from_pieces();
    test_flood_is_counted_never_silent();
    test_shared_output_panic_rules();
    test_settings_round_trip();
    test_controller_midi_in();
    test_midi_in_recovers_by_itself();
    test_output_switch_while_midi_arrives();
    test_selected_output_passes_release_on();
    test_android_byte_parser();
    test_shared_path_through_session();
    test_shared_midi_in_off_ends_waiting_keys();
    test_shared_midi_in_off_then_wait_restart();   // (N1)
    test_shared_tick_during_run_keeps_release_in_queue();   // (F2 at accept)
    test_shared_preserved_pause_through_session();   //
    test_shared_preserved_pause_pedals();   // (F2, F4)
    test_shared_handed_back_key_release();   // (F1)
    test_shared_midi_in_off_releases_pedal();   // (F3)
    test_shared_handed_back_pedal_release();   // (review 4 N2)
    test_shared_restart_forgets_own_tracking();   // (review 4 N2)
    test_controller_shared_idle_keys();   //
#ifdef _WIN32
    test_winmm_input_fake_device();
#elif defined(MIDIBN_HAVE_ALSA)
    test_alsa_input();
#endif
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf(g_failures == 0 ? "PASS\n" : "FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
