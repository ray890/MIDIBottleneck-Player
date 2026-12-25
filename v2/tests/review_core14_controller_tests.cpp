// (12-23): the player controller when one thing happens during another.
//  1. The waiting-time limit turned on while "Apply queue limit without slowdown" is on turns that option off; the simulated
//     slowdown must come back with it, as when the option is turned off by itself.
//  2. Play pressed while the last Stop's reset still runs waits for it; another song opened meanwhile calls that Play off.
//  3. A route that does not fit into memory is refused with a text; the song stays as it was.
//  4. While a new output opens for a song that goes on afterwards, a setting that Play refuses is refused as during playback.
// Usage: review_core14_controller_tests <folder it may write its small song in>. Exit 0 = passed, 1 = failed, 2 = could not run.
#define main review_controller_tests_main
#include "review_controller_tests.cpp"
#undef main
#include "midibn/app/analysis_window_model.h"
#include "midibn/routing/track_routing.h"
#include <functional>
#include <new>
#include <stdexcept>

namespace {
thread_local size_t t_refuse_from = 0;   // not 0: this thread gets no block of this size or larger
}
void* operator new(size_t size)
{
    if (t_refuse_from != 0 && size >= t_refuse_from) throw std::bad_alloc();
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

class SlowOutput : public TwoDevices {   // a synthesizer that is slow to open and to reset
public:
    bool open_may_block() const override { return true; }
    platform::OutputStatus open(uint32_t id) override
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(open_ms.load()));
        return TwoDevices::open(id);
    }
    platform::OutputStatus reset() override
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(reset_ms.load()));
        return platform::OutputStatus::success();
    }
    std::atomic<int> open_ms{ 0 }, reset_ms{ 0 };
};

struct Player {
    win32::Win32FileSystem files;
    std::shared_ptr<SlowOutput> out = std::make_shared<SlowOutput>();
    std::unique_ptr<app::PlayerController> c;
    std::string messages;

    explicit Player(const std::string& path)
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [] {
            std::vector<platform::OutputDeviceInfo> d(2);
            d[0].device_id = 0; d[0].name = "Device A"; d[1].device_id = 1; d[1].name = "Device B";
            return d;
        };
        std::shared_ptr<SlowOutput> output = out;
        env.create_winmm = [output] { return std::shared_ptr<platform::MidiOutput>(output); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        c.reset(new app::PlayerController(env));
        c->open_file(path);
        if (!until([&] { return c->has_song(); }, 15000)) { std::printf("ERROR the song did not load\n"); std::exit(2); }
        c->select_output(1);
    }
    void step()
    {
        c->pump();
        c->refresh();
        for (const app::UiMessage& m : c->take_messages()) messages += m.title + ": " + m.text + " | ";
    }
    bool until(const std::function<bool()>& done, int ms)
    {
        for (int i = 0; i < ms / 5 && !done(); ++i) { step(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        return done();
    }
    bool playing() { return c->engine().state() == engine::PlaybackState::Playing; }
};

void need(bool ok, const std::string& text)   // the scene itself: without it the part has shown nothing
{
    if (!ok) { std::printf("ERROR NOT RUN: %s\n", text.c_str()); std::exit(2); }
}

void forward_only(Player& p)
{
    p.c->select_rate_choice(app::RateModelChoice::EventsPerSecond);
    p.c->set_overflow_selection(0);   // Drop incoming complete notes, which a forward-only queue can do
    p.c->set_queue_limit_checked(true);
    p.c->toggle_apply_queue_limit_without_slowdown();
    need(!p.c->engine().simulate_slowdown() && p.c->view().menu.apply_queue_limit_checked, "the queue is not forward-only");
}

void waiting_limit(const std::string& path, bool whilePlaying)
{
    const std::string name = std::string("1 waiting-time limit, ") + (whilePlaying ? "playing: " : "stopped: ");
    Player p(path);
    forward_only(p);
    if (whilePlaying) { p.c->play_clicked(); need(p.until([&] { return p.playing(); }, 5000), "not playing"); }
    p.c->toggle_queue_age_limit();
    p.step();
    check(p.c->view().menu.queue_age_checked && !p.c->view().menu.apply_queue_limit_checked, (name + "the limit is on, Apply is off").c_str());
    check(p.c->engine().simulate_slowdown(), (name + "the simulated slowdown is back").c_str());
    if (whilePlaying) check(p.playing(), (name + "still playing").c_str());
    check(p.messages.empty(), (name + "no message: " + p.messages).c_str());
    p.c->stop_clicked();
}

void play_then_another_song(const std::string& path, bool another)
{
    const std::string name = another ? "2 Stop, Play, another song: " : "2 Stop, Play: ";
    Player p(path);
    p.c->play_clicked();
    need(p.until([&] { return p.playing(); }, 5000), "not playing");
    need(p.until([&] { return p.out->notes > 0; }, 5000), "no note sent");
    p.out->reset_ms = 1500;
    p.c->stop_clicked();
    p.c->play_clicked();
    need(!p.playing() && p.c->engine().has_live_worker(), "the last reset is not running: state " + std::to_string(static_cast<int>(p.c->engine().state())) + ", worker " + std::to_string(p.c->engine().has_live_worker()) + ", reset " + std::to_string(p.c->engine().final_reset_running_milliseconds()) + " ms");
    if (another) {
        p.c->open_file(path);
        const bool started = p.until([&] { return p.playing(); }, 3500);
        check(!started, (name + "the new song does not start by itself").c_str());
        check(p.c->has_song(), (name + "the new song is loaded").c_str());
    }
    else check(p.until([&] { return p.playing(); }, 5000), (name + "Play starts when the reset is over").c_str());
    check(p.messages.empty(), (name + "no message: " + p.messages).c_str());
    p.out->reset_ms = 0;
    p.c->stop_clicked();
}

void route_without_memory(const std::string& path)
{
    const std::string name = "3 route without memory: ";
    Player p(path);
    std::shared_ptr<const routing::CompiledTrackRoute> route = routing::compile_route(p.c->routing_song(), routing::TrackRoutingSettings());
    need(route && route->is_valid(), "no usable route");
    std::string error;
    bool applied = false, thrown = false;
    t_refuse_from = 1600;
    try { applied = p.c->apply_track_route(route, true, nullptr, error); }
    catch (const std::bad_alloc&) { thrown = true; }
    t_refuse_from = 0;
    check(!thrown, (name + "nothing leaves the controller (the program would end)").c_str());
    check(!applied && !error.empty(), (name + "refused with a text").c_str());
    check(!p.c->view().menu.track_routing_checked, (name + "no route is on").c_str());
    check(p.c->apply_track_route(route, true, nullptr, error) && p.c->view().menu.track_routing_checked, (name + "applied once there is memory: " + error).c_str());
}

void setting_while_output_opens(const std::string& path, int way)
{
    const char* const ways[] = { "Apply", "queue limit", "overflow policy", "Rate model" };
    const std::string name = std::string("4 output opening, ") + ways[way] + ": ";
    Player p(path);
    forward_only(p);
    const int bad = 1;   // Drop oldest complete note: takes back MIDI already sent
    if (way == 0) { p.c->toggle_apply_queue_limit_without_slowdown(); p.c->set_overflow_selection(bad); }
    if (way == 1) { p.c->set_queue_limit_checked(false); p.c->set_overflow_selection(bad); }
    if (way == 3) { p.c->select_rate_choice(app::RateModelChoice::NoteAttackLimit); p.c->set_overflow_selection(bad); }
    p.c->play_clicked();
    need(p.until([&] { return p.playing(); }, 5000), "not playing: " + p.messages);
    p.out->open_ms = 700;
    p.c->select_output(2);
    need(p.c->output_opening(), "the output opened at once");
    if (way == 0) p.c->toggle_apply_queue_limit_without_slowdown();
    if (way == 1) p.c->set_queue_limit_checked(true);
    if (way == 2) p.c->set_overflow_selection(bad);
    if (way == 3) p.c->select_rate_choice(app::RateModelChoice::EventsPerSecond);
    check(p.until([&] { return p.playing(); }, 5000), (name + "the song goes on on the new output").c_str());
    p.step();
    check(p.messages.find("This Overflow choice needs a slowdown") == 0 && p.messages.find("Unable") == std::string::npos,
        (name + "refused with Play's message: " + p.messages).c_str());
    p.c->stop_clicked();
}

// 5. A track route applied while Play waits (for its output to open, or for the last Stop's reset): the song starts with it.
//    A Stop pressed before still counts.
void route_while_play_waits(const std::string& path, int way)
{
    const char* const ways[] = { "output opening", "output opening, Stop pressed", "last reset running" };
    const std::string name = std::string("5 route, ") + ways[way] + ": ";
    Player p(path);
    if (way == 2) {
        p.c->play_clicked();
        need(p.until([&] { return p.playing() && p.out->notes > 0; }, 5000), "not playing");
        p.out->reset_ms = 1000;
        p.c->stop_clicked();
        p.c->play_clicked();
        need(!p.playing() && p.c->engine().has_live_worker(), "the last reset is not running");
    } else {
        p.out->open_ms = 700;
        p.c->play_clicked();
        need(p.c->output_opening(), "the output opened at once");
        if (way == 1) p.c->stop_clicked();
    }
    std::shared_ptr<const routing::CompiledTrackRoute> route = routing::compile_route(p.c->routing_song(), routing::TrackRoutingSettings());
    std::string error;
    check(p.c->apply_track_route(route, true, nullptr, error), (name + "applied " + error).c_str());
    const bool started = p.until([&] { return p.playing(); }, 3500);
    check(started == (way != 1), (name + (way == 1 ? "stays stopped" : "the song starts")).c_str());
    check(p.c->view().menu.track_routing_checked, (name + "the route is on").c_str());
    check(p.messages.empty(), (name + "no message: " + p.messages).c_str());
    p.out->reset_ms = 0;
    p.c->stop_clicked();
}

// 6. While a new output opens for a playing song, a route is refused as during playback, and the song goes on.
void route_while_output_changes(const std::string& path)
{
    const std::string name = "6 route, new output opening for a playing song: ";
    Player p(path);
    std::shared_ptr<const routing::CompiledTrackRoute> route = routing::compile_route(p.c->routing_song(), routing::TrackRoutingSettings());
    p.c->play_clicked();
    need(p.until([&] { return p.playing(); }, 5000), "not playing");
    p.out->open_ms = 700;
    p.c->select_output(2);
    need(p.c->output_opening(), "the output opened at once");
    p.step();
    check(!p.c->track_routing_available() && !p.c->view().menu.track_routing_enabled, (name + "not offered").c_str());
    std::string error;
    check(!p.c->apply_track_route(route, true, nullptr, error) && !error.empty(), (name + "refused with a text").c_str());
    check(p.until([&] { return p.playing(); }, 5000), (name + "the song goes on").c_str());
    p.c->stop_clicked();
    p.step();
    check(p.c->track_routing_available(), (name + "offered again after Stop").c_str());
}

// 7. The song window's Analysis asks for more than one block can be (32-bit programs): the user reads that memory ran out.
void analysis_too_large(const std::string& path)
{
    const std::string name = "7 analysis, a block too large: ";
    Player p(path);
    std::atomic<int> wakes{ 0 };
    app::AnalysisWindowHost host;
    host.wake = [&wakes] { if (wakes++ == 0) throw std::length_error("vector too long"); };   // the first wake is inside the calculation
    app::AnalysisWindowModel model(*p.c, host);
    model.start();
    p.until([&] { model.poll(); return !model.analysis_busy(); }, 10000);
    need(!model.analysis_busy() && wakes > 0, "the analysis did not end");
    const std::string text = model.busy_view().status_text + " | " + model.summary_text();
    check(text.find("not enough memory") != std::string::npos && text.find("vector") == std::string::npos, (name + text.substr(0, 200)).c_str());
    model.close();
}

// 8. When the player forgets what the user changed on the channels, as the Help says it: a song opened (another one, the same one
//    again), a track route applied or removed, another start of the player. Play and Stop keep it all.
void channel_changes_forgotten(const std::string& path)
{
    const std::string name = "8 channel changes, ";
    typedef ChannelAttribute A;
    const std::string other = path + "-other.mid";
    if (!write_song(other)) { std::printf("ERROR cannot write %s\n", other.c_str()); std::exit(2); }
    Player p(path);
    engine::PlaybackEngine& e = p.c->engine();
    const auto change = [&] {
        engine::ChannelRule half;
        half.percent = 50;
        engine::ChannelNoteRule notes;
        notes.key_shift = 12;
        notes.velocity = half;
        need(e.set_channel_override(1, A::Volume, 50).ok() && e.set_channel_rule(2, A::Pan, half).ok() && e.set_channel_note_rule(3, notes).ok() &&
            e.set_channel_enabled(4, false).ok(), "the changes were not taken");
    };
    const auto kept = [](engine::PlaybackEngine& of) {   // which of the four are there
        return std::string(of.channel_override(1, A::Volume) == 50 ? "forced " : "") + (of.channel_rule(2, A::Pan).active() ? "adjusted " : "") +
            (of.channel_note_rule(3).active() ? "notes " : "") + (of.is_channel_enabled(4) ? "" : "off");
    };
    const std::string all = "forced adjusted notes off";
    const auto forgotten = [&](const char* what) {
        const std::string left = kept(e);
        check(left.empty(), (name + what + ": still there: " + left).c_str());
    };
    change();
    p.c->play_clicked();
    need(p.until([&] { return p.playing(); }, 5000), "not playing");
    p.c->stop_clicked();
    p.step();
    check(kept(e) == all, (name + "Play and Stop keep them: " + kept(e)).c_str());
    std::shared_ptr<const routing::CompiledTrackRoute> route = routing::compile_route(p.c->routing_song(), routing::TrackRoutingSettings());
    std::string error;
    need(p.until([&] { return p.c->track_routing_available(); }, 5000) && p.c->apply_track_route(route, true, nullptr, error), "no route: " + error);
    forgotten("track routing applied");
    change();
    need(p.c->apply_track_route(nullptr, true, nullptr, error), "the route stays: " + error);
    forgotten("track routing removed");
    const char* const songs[] = { other.c_str(), path.c_str(), path.c_str() };
    const char* const what[] = { "another song opened", "the first song again", "the same song opened again" };
    for (int i = 0; i < 3; ++i) {
        change();
        check(kept(e) == all, (name + "set before: " + what[i]).c_str());
        p.c->open_file(songs[i]);
        need(p.until([&] { return p.c->has_song(); }, 15000), "the song did not load");
        forgotten(what[i]);
    }
    change();
    Player next(path);
    check(kept(e) == all && kept(next.c->engine()).empty(), (name + "a new start of the player has none").c_str());
    std::remove(other.c_str());
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) { std::printf("ERROR usage: review_core14_controller_tests <folder it may write in>\n"); return 2; }
    const std::string path = std::string(argv[1]) + "\\revcore14-song.mid";
    if (!write_song(path)) { std::printf("ERROR cannot write %s\n", path.c_str()); return 2; }
    waiting_limit(path, false);
    waiting_limit(path, true);
    play_then_another_song(path, false);
    play_then_another_song(path, true);
    route_without_memory(path);
    for (int way = 0; way < 4; ++way) setting_while_output_opens(path, way);
    for (int way = 0; way < 3; ++way) route_while_play_waits(path, way);
    route_while_output_changes(path);
    analysis_too_large(path);
    channel_changes_forgotten(path);
    std::remove(path.c_str());
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
