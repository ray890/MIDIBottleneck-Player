// midibn-fm-gap-tests: the FM route ("Built-in synth (FM)") when the sound output is gone for a moment (headphones pulled out),
// with a fake sound output on its own thread: no sound card, no Android needed. A program of its own beside fm_route_tests.cpp.
#include "audio_sink.h"
#include "fm_route_target.h"
#include "sonivox_synth.h"   // global_synth_settings() (the player's "When full" choice)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::android;

static int g_failures = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

// What the fake sound output shares with the test (the target owns and replaces the sinks).
struct Ctl {
    std::atomic<int> peak{0};                 // largest |sample| since the last clear
    std::atomic<uint64_t> blocks{0};
    std::atomic<int> starts{0}, stops{0};
    std::atomic<bool> paused{false};          // the sound output stops pulling (a stalled device)
    std::atomic<bool> fail_start{false};
    std::atomic<int> last_rate{0}, last_channels{0}, last_effects{-1}, last_buffers{0};
    std::atomic<int> sleep_scale{1};
    std::atomic<int> underruns{0}, underrun_delay{0};   // the gaps the output reports, and how late it may report them
    std::atomic<int> first_block_delay_ms{0};   // a started sound output asks for its first block only after this time, as a phone's does
    void clear_peak() { peak = 0; }
};

class ThreadSink : public AudioSink {
public:
    explicit ThreadSink(Ctl* c) : ctl_(c) {}
    ~ThreadSink() override { stop(); }
    const char* name() const override { return "Fake audio"; }
    bool start(const AudioConfig& c, RenderFn r, std::string& error) override
    {
        ctl_->starts++;
        if (ctl_->fail_start.load()) { error = "Fake audio failure."; return false; }
        ctl_->last_rate = c.sample_rate; ctl_->last_channels = c.channels; ctl_->last_effects = c.effects ? 1 : 0; ctl_->last_buffers = c.buffer_count;
        frames_ = c.frames_per_buffer; rate_ = c.sample_rate; render_ = r;
        running_ = true;
        thread_ = std::thread([this] {
            for (int t = ctl_->first_block_delay_ms.load(); t > 0 && running_; t -= 5) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            std::vector<int16_t> buf(frames_ * 2);
            auto next = std::chrono::steady_clock::now();
            while (running_) {
                next += std::chrono::microseconds(static_cast<long long>(frames_) * 1000000LL / rate_);
                if (!ctl_->paused.load()) {
                    render_(buf.data(), frames_);
                    int p = 0;
                    for (int16_t s : buf) p = std::max(p, std::abs(static_cast<int>(s)));
                    int old = ctl_->peak.load();
                    while (p > old && !ctl_->peak.compare_exchange_weak(old, p)) {}
                    ctl_->blocks++;
                }
                std::this_thread::sleep_until(next);
            }
        });
        return true;
    }
    void stop() override
    {
        if (running_.exchange(false)) { if (thread_.joinable()) thread_.join(); ctl_->stops++; }
    }
    int callback_frames() const override { return static_cast<int>(frames_); }
    int queue_frames() const override { return static_cast<int>(frames_) * ctl_->last_buffers.load(); }
    long long underruns() const override { return ctl_->underruns.load(); }
    int underrun_delay_ms() const override { return ctl_->underrun_delay.load(); }
    int stream_rate() const override { return rate_; }
private:
    Ctl* ctl_;
    size_t frames_ = 0;
    int rate_ = 48000;
    RenderFn render_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

struct Rig {
    Ctl ctl;
    FmRouteTarget* target;
    std::unique_ptr<FmRouteTarget> owner;
    Rig()
    {
        Ctl* c = &ctl;
        owner.reset(new FmRouteTarget([c](int, int* resolved) { if (resolved) *resolved = 0; return std::unique_ptr<AudioSink>(new ThreadSink(c)); }));
        target = owner.get();
    }
    ~Rig() { target->close(); }
    bool open() { std::string e; const bool ok = target->open(0, e); if (!ok) std::printf("open: %s\n", e.c_str()); return ok; }
    void send(std::initializer_list<uint8_t> bytes) { std::vector<uint8_t> v(bytes); std::string e; target->write(v.data(), v.size(), e); }
};

static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool wait_for(int ms, const std::function<bool()>& f)
{
    for (int t = 0; t < ms; t += 5) { if (f()) return true; sleep_ms(5); }
    return f();
}

// a key let go while the sound output was gone (headphones pulled out): in the choices that skip whole late messages ("Drop",
// "Drop oldest", the player's default) the release was skipped and an organ note rang on for good. restart: the watchdog had to start the
// output again; else the output came back by itself (AAudio's own reopening) before the watchdog looked.
static void release_while_output_gone(int mode, bool restart)
{
    SynthSettings& s = global_synth_settings();
    const int before = s.evbuf_when_full.load();
    s.set_evbuf_when_full(mode);
    {
        Rig r;
        r.target->set_stall_ms(restart ? 150 : 5000);
        r.target->set_watchdog_period_ms(10);
        CHECK(r.open());
        r.target->follow_when_full(&s.evbuf_when_full);   // a target of its own does not follow the player's choice by itself
        CHECK(r.target->when_full() == mode);
        CHECK(wait_for(1000, [&] { return r.ctl.blocks.load() > 3; }));
        r.send({0xC0, 19});   // church organ
        r.send({0x90, 0x3C, 0x7F});
        sleep_ms(1000);
        r.ctl.clear_peak();
        sleep_ms(300);
        const int held = r.ctl.peak.load();   // what this held note gives; the checks below go by it
        std::printf("  when full %d, %s: held note %d\n", mode, restart ? "started again" : "came back by itself", held);
        CHECK(held > 60);
        r.ctl.paused = true;
        sleep_ms(50);
        r.send({0x80, 0x3C, 0x00});
        if (restart) CHECK(wait_for(2000, [&] { return r.target->watchdog_restarts() >= 1; }));
        sleep_ms(400);
        r.ctl.paused = false;
        sleep_ms(1500);
        r.ctl.clear_peak();
        sleep_ms(300);
        if (r.ctl.peak.load() >= held / 4) std::printf("  rings on: when full %d, %s: level %d\n", mode, restart ? "started again" : "came back by itself", r.ctl.peak.load());
        CHECK(r.ctl.peak.load() < held / 4);
        r.ctl.clear_peak();
        r.send({0x90, 0x40, 0x7F});   // new notes play
        CHECK(wait_for(1500, [&] { return r.ctl.peak.load() > held / 2; }));
        r.ctl.paused = true;           // a held key with nothing let go or waiting stays held over the gap
        sleep_ms(400);
        r.ctl.paused = false;
        sleep_ms(300);
        r.ctl.clear_peak();
        sleep_ms(200);
        CHECK(r.ctl.peak.load() > held / 2);
    }
    s.set_evbuf_when_full(before);
}
static void test_release_while_output_gone()
{
    for (int mode = 0; mode < 5; ++mode) { release_while_output_gone(mode, true); release_while_output_gone(mode, false); }
}

// while the device is gone the Statistics page says so, and no longer once the sound is back.
static bool says_stopped(FmRouteTarget& t)
{
    for (const std::string& l : t.statistics()) if (l.rfind("Sound output: Stopped by Android \xE2\x80\x94 retrying", 0) == 0) return true;   // under-runs may follow
    return false;
}
static void test_statistics_say_output_gone()
{
    Rig r;
    CHECK(!says_stopped(*r.target));   // closed
    r.target->set_stall_ms(150);
    r.target->set_watchdog_period_ms(10);
    CHECK(r.open());
    CHECK(wait_for(1000, [&] { return r.ctl.blocks.load() > 3 && !says_stopped(*r.target); }));
    r.ctl.paused = true;
    CHECK(wait_for(2000, [&] { return says_stopped(*r.target); }));
    sleep_ms(500);
    CHECK(says_stopped(*r.target));    // still gone after the watchdog started it again
    r.ctl.paused = false;
    CHECK(wait_for(2000, [&] { return !says_stopped(*r.target); }));
}

int main()
{
    test_statistics_say_output_gone();
    test_release_while_output_gone();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf(g_failures == 0 ? "PASS\n" : "FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
