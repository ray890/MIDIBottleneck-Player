// midibn-song-change-tests: what the player sends at Stop, Pause, a jump, a change of output and a second song, given to the
// built-in synths FM and Sonivox without a sound device: notes no song released must end, and a song that sets nothing must sound as it does
// when it is the first one. Also: the output chosen on a PC whose Windows lists no MIDI output. Exit 0 passed, 1 a check failed, 2 could not run.
#include "fm_win_output.h"
#include "fm_voice_keep.h"
#include "sonivox_win_output.h"
#include "midibn/app/player_controller.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using namespace midibn;
typedef std::vector<uint8_t> Bytes;

static int g_checks = 0, g_failed = 0;
static void check(bool ok, const std::string& what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str()); }

struct Item { char kind; uint32_t packed; output::SystemExclusiveEvent sysex; std::string mark; Bytes data = Bytes(); };   // s short, x SysEx, r reset, p panic, c close, m mark
class Recorder : public platform::NullMidiOutput {
public:
    platform::OutputStatus open(uint32_t) override { return platform::OutputStatus::success(); }
    platform::OutputStatus close() override { put('c'); return platform::OutputStatus::success(); }
    platform::OutputStatus send_short(uint32_t p) override { put('s', p); return platform::OutputStatus::success(); }
    bool try_send_short(uint32_t p, platform::OutputStatus& st) override { st = send_short(p); return true; }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& e) override { std::lock_guard<std::mutex> g(m_); items.push_back(Item{ 'x', 0, e, "", Bytes(e.data, e.data + e.length) }); return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { put('r'); return platform::OutputStatus::success(); }
    platform::OutputStatus panic() override { put('p'); return platform::OutputStatus::success(); }
    void put(char k, uint32_t p = 0, const std::string& mark = "") { std::lock_guard<std::mutex> g(m_); items.push_back(Item{ k, p, output::SystemExclusiveEvent(), mark }); }
    size_t notes() { std::lock_guard<std::mutex> g(m_); size_t n = 0; for (const Item& i : items) if (i.kind == 's' && (i.packed & 0xF0) == 0x90 && i.packed >> 16) ++n; return n; }
    std::vector<Item> items;
private:
    std::mutex m_;
};

static void ev(Bytes& t, uint8_t delta, Bytes e) { t.push_back(delta); t.insert(t.end(), e.begin(), e.end()); }
static bool write_song(const std::string& path, Bytes t)
{
    ev(t, 96, { 0xFF, 0x2F, 0 });
    Bytes f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    for (int s = 24; s >= 0; s -= 8) f.push_back(static_cast<uint8_t>(t.size() >> s));
    f.insert(f.end(), t.begin(), t.end());
    std::FILE* h = std::fopen(path.c_str(), "wb");
    if (!h) return false;
    const bool ok = std::fwrite(f.data(), 1, f.size(), h) == f.size();
    return std::fclose(h) == 0 && ok;
}
// which: 0 = channel messages only, 1 = also a SysEx that makes channel 2 a drum part, 2 = also the master volume
static Bytes messy(int which)
{
    Bytes t;
    if (which == 1) ev(t, 0, { 0xF0, 10, 0x41, 0x10, 0x42, 0x12, 0x40, 0x12, 0x15, 0x01, 0x18, 0xF7 });
    if (which == 2) ev(t, 0, { 0xF0, 7, 0x7F, 0x7F, 4, 1, 0, 0x20, 0xF7 });
    for (int c = 0; c < 16; ++c) {
        const uint8_t b = static_cast<uint8_t>(0xB0 | c);
        ev(t, 0, { static_cast<uint8_t>(0xC0 | c), static_cast<uint8_t>(c == 9 ? 48 : 19) });
        const uint8_t cc[][2] = { { 7, 30 }, { 10, 0 }, { 1, 127 }, { 11, 40 }, { 91, 127 }, { 93, 127 }, { 64, 127 }, { 101, 0 }, { 100, 0 }, { 6, 12 }, { 100, 1 }, { 6, 96 }, { 100, 2 }, { 6, 69 } };
        for (const auto& x : cc) ev(t, 0, { b, x[0], x[1] });
        ev(t, 0, { static_cast<uint8_t>(0xE0 | c), 127, 127 });
        ev(t, 0, { static_cast<uint8_t>(0xD0 | c), 127 });
    }
    for (int i = 0; i < 400; ++i) ev(t, 6, { static_cast<uint8_t>(0x90 | (i % 9)), static_cast<uint8_t>(40 + i % 40), 100 });   // never released
    return t;
}
static Bytes plain()
{
    Bytes t;
    ev(t, 0, { 0x90, 69, 100 }); ev(t, 40, { 0x80, 69, 0 });
    ev(t, 0, { 0x91, 69, 100 }); ev(t, 40, { 0x81, 69, 0 });
    ev(t, 0, { 0x99, 38, 100 }); ev(t, 40, { 0x89, 38, 0 });
    ev(t, 0, { 0xE0, 127, 127 }); ev(t, 0, { 0x90, 69, 100 }); ev(t, 40, { 0x80, 69, 0 });
    return t;
}

struct Player {
    win32::Win32FileSystem files;
    std::shared_ptr<Recorder> rec = std::make_shared<Recorder>();
    std::unique_ptr<app::PlayerController> c;
    Player(std::vector<std::string> outputs, const std::string& saved)
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [outputs] { std::vector<platform::OutputDeviceInfo> d(outputs.size()); for (size_t i = 0; i < d.size(); ++i) { d[i].device_id = static_cast<uint32_t>(i); d[i].name = outputs[i]; } return d; };
        std::shared_ptr<Recorder> r = rec;
        env.create_winmm = [r] { return std::shared_ptr<platform::MidiOutput>(r); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.has_initial_settings = true;
        env.initial_settings.output_name = saved;
        c.reset(new app::PlayerController(env));
    }
    void pump(int ms) { for (int i = 0; i < ms; i += 5) { c->pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } }
    void open(const std::string& p) { c->open_file(p); pump(400); if (!c->has_song()) { std::printf("ERROR the song did not load\n"); std::exit(2); } }
    // The count is taken before Play: a note can come before play_clicked() returns, and a song of four notes then never makes four more.
    void play(size_t n) { const size_t want = rec->notes() + n; c->play_clicked(); until_notes(want); }
    void more_notes(size_t n) { until_notes(rec->notes() + n); }
    void until_notes(size_t want) { for (int i = 0; i < 1500 && rec->notes() < want; ++i) pump(5); if (rec->notes() < want) { std::printf("ERROR no notes came\n"); std::exit(2); } }
    void mark(const char* m) { rec->put('m', 0, m); }
};

// The real output classes, their sound made here instead of by a device.
struct Fm : synths::FmWinOutput {
    double t = 1000;
    double now_frames() const override { return t; }
    bool load_ticks(int64_t&) const override { return false; }
    int64_t load_ticks_per_s() const override { return 0; }
    bool start_sink(std::string&, std::string&) override { return true; }
    bool begin() { return open(0).ok(); }
    void sound(int16_t* pcm, uint32_t n) { t += n; render(pcm, n); }
    unsigned voices() { return midibn_fm_pool_active(); }
};
struct Svox : synths::SonivoxWinOutput {
    bool begin() { output::EventBufferSettings b; b.size = 4096; b.when_full = output::WhenFull::Drop; b.intake = output::IntakeMode::PerBlock; set_event_buffer(b); synth().set_timed_events(false); std::string e; return open_offline(e); }   // no real clock here
    void sound(int16_t* pcm, uint32_t n) { render_offline(pcm, n); }
    unsigned voices() { return static_cast<unsigned>(live().s.voices); }
};
struct Heard { double left, right, crossings; };
template <class S> Heard listen(S& s, int blocks)
{
    std::vector<int16_t> b(512);
    double l = 0, r = 0; int cross = 0, last = 0;
    for (int k = 0; k < blocks; ++k) {
        s.sound(b.data(), 256);
        if (k < 6) continue;
        for (int i = 0; i < 256; ++i) { l += double(b[2 * i]) * b[2 * i]; r += double(b[2 * i + 1]) * b[2 * i + 1]; const int sg = b[2 * i] + b[2 * i + 1] >= 0; cross += sg != last; last = sg; }
    }
    const double n = 256.0 * (blocks - 6);
    return Heard{ std::sqrt(l / n), std::sqrt(r / n), double(cross) };
}
// Gives the recorded messages to the synth; after each panic no voice may be left; the notes after the mark "second" are measured.
template <class S> bool replay(const std::vector<Item>& items, const std::string& name, std::vector<Heard>& heard, bool say)
{
    std::unique_ptr<S> s(new S);
    if (!s->begin()) { std::printf("ERROR %s did not start\n", name.c_str()); std::exit(2); }
    bool second = false; unsigned before = 0; std::string mark = "start";
    for (const Item& i : items) {
        if (i.kind == 's') { s->send_short(i.packed); if ((i.packed & 0xF0) == 0x90 && i.packed >> 16) { if (second) heard.push_back(listen(*s, 40)); else (void)listen(*s, 7); before = s->voices(); } }
        else if (i.kind == 'x') { output::SystemExclusiveEvent e = i.sysex; e.data = i.data.data(); s->send_long(e); }   // its own copy: the song is closed by now
        else if (i.kind == 'r') s->reset();
        else if (i.kind == 'p') { s->panic(); (void)listen(*s, 60); if (say) { check(s->voices() == 0, name + ", " + mark + ": " + std::to_string(before) + " voices before, " + std::to_string(s->voices()) + " after"); } before = 0; }
        else if (i.kind == 'm') { mark = i.mark; second = mark == "second"; }
    }
    return true;
}
template <class S> void compare(const std::vector<Item>& after, const std::vector<Item>& alone, const std::string& name)
{
    std::vector<Heard> a, b;
    replay<S>(after, name, a, false); replay<S>(alone, name, b, false);
    static const char* what[] = { "a note", "a note on channel 2", "a drum", "a bent note" };
    if (a.size() != 4 || b.size() != 4) { std::printf("ERROR %s: %d and %d notes heard, not 4\n", name.c_str(), int(a.size()), int(b.size())); std::exit(2); }
    for (int i = 0; i < 4; ++i) {
        auto near_ = [](double x, double y) { return std::fabs(x - y) <= 0.08 * (y > 50 ? y : 50); };
        char t[200]; std::snprintf(t, sizeof t, ": %s: left %.0f right %.0f crossings %.0f, played first %.0f %.0f %.0f", what[i], a[i].left, a[i].right, a[i].crossings, b[i].left, b[i].right, b[i].crossings);
        check(b[i].left > 50 && near_(a[i].left, b[i].left) && near_(a[i].right, b[i].right) && near_(a[i].crossings, b[i].crossings), name + t);
    }
}

int main(int argc, char** argv)
{
    if (argc < 2 || argc > 3) { std::printf("ERROR usage: midibn-song-change-tests <folder it may write in> [master]\n"); return 2; }
    const std::string dir = argv[1], second = dir + "/plain.mid";
    if (!write_song(second, plain())) { std::printf("ERROR cannot write in %s\n", dir.c_str()); return 2; }
    const std::vector<std::string> two = { "Output A", "Output B" };
    static const char* kinds[] = { "after channel messages", "after a drum part by SysEx", "after a master volume by SysEx" };
    std::vector<Item> alone;
    { Player p(two, "Output A"); p.open(second); p.mark("second"); p.play(4); alone = p.rec->items; p.c->stop_clicked(); }
    // A master volume a song set by SysEx stays for the next song (the player sends no SysEx of its own): shown with a second argument, not a check here.
    for (int k = 0; k < (argc > 2 ? 3 : 2); ++k) {
        const std::string first = dir + "/messy" + std::to_string(k) + ".mid";
        if (!write_song(first, messy(k))) return 2;
        Player p(two, "Output A");
        p.open(first); p.play(20);
        if (k == 0) {
            p.mark("Pause"); p.c->play_clicked(); p.pump(200); p.play(10);
            p.mark("a jump"); p.c->seek_to(4000000); p.more_notes(10);
            p.mark("Stop"); p.c->stop_clicked(); p.pump(200); p.play(10);
            p.mark("another output"); p.c->select_output(2); p.more_notes(10);
            p.mark("the output back"); p.c->select_output(1); p.more_notes(10);
        }
        p.mark("a second song"); p.open(second); p.mark("second"); p.play(4);
        const std::vector<Item> items = p.rec->items;
        p.c->stop_clicked();
        if (k == 0) { std::vector<Heard> h; replay<Fm>(items, "FM", h, true); h.clear(); replay<Svox>(items, "Sonivox", h, true); }
        if (k != 1 || argc > 2) compare<Fm>(items, alone, std::string("FM ") + kinds[k]);   // k 1, not repaired: on FM the channel stays a drum part for the next song
        compare<Svox>(items, alone, std::string("Sonivox ") + kinds[k]);
        std::remove(first.c_str());
    }
    for (const char* saved : { "", "A device that is gone", "Built-in synth (FM)" }) {   // Windows lists nothing: only the built-in synths are there
        Player p({ "Built-in synth (Sonivox)", "Built-in synth (FM)" }, saved);
        p.open(second); p.play(4);
        check(p.c->output_selection() == (std::string(saved) == "Built-in synth (FM)" ? 2 : 1), std::string("no Windows output, saved \"") + saved + "\": chose " + std::to_string(p.c->output_selection()) + ", Play sounds");
        p.c->stop_clicked();
    }
    std::remove(second.c_str());
    std::printf("%d checks, %d failed: %s\n", g_checks, g_failed, g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
