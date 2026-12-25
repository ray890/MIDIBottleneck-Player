// midibn-fm-route-tests: the FM route ("Built-in synth (FM)") with a fake sound output that pulls blocks on its own thread at
// the real rate, as a sound card does: no sound card, no JNI, no Android needed. Covers: device and open/close, the sound output's
// configuration (rate, channels, no effects), a note sounds and dies, panic, the message splitter (running status, SysEx, split writes,
// real-time bytes), a flood with Wait loses nothing, a live rate change, the voice limit 1..65,535 with the refused case, exact note
// timing on and off, late skipping in a Drop mode, a stalled sound output restarted by the watchdog, a failing sound output, statistics.
#include "audio_sink.h"
#include "fm_route_target.h"
#include "route_output.h"
#include "fmsynth.h"
#include "sonivox_synth.h"   // global_synth_settings() (the player's "When full" choice)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::android;
using midibn::platform::OutputStatus;

static int g_failures = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

namespace midibn { namespace android {
struct FmRouteTestAccess {
    static void refuse_voices_above(FmRouteTarget& t, int n) { t.test_refuse_voices_above_ = n; }
    static double queued(FmRouteTarget& t) { return t.sink_queued_frames(); }
    static void look_at_gaps(FmRouteTarget& t, uint64_t slow_blocks) { t.slow_ = slow_blocks; t.poll_gaps(); }
    // the engine without a sound output; the writes of a burst go through the group path or one message at a time
    struct GroupTrace { std::string lists, counts; uint64_t in = 0, dropped = 0, given = 0; bool ok = false; };
    static GroupTrace group_run(bool group, int wf, int timing)
    {
        GroupTrace tr;
        FmRouteTarget t([](int, int* resolved) { if (resolved) *resolved = 0; return std::unique_ptr<AudioSink>(); });
        if (!t.test_open()) return tr;
        t.test_no_group_ = !group;
        t.wf_override_ = true;
        t.when_full_.store(wf);
        t.exact_timing_.store(timing == 2 ? 1 : 0);
        t.delay_ms_.store(timing == 1 ? 30 : 0);
        t.test_queued_ = 0;
        const uint32_t blk = fmsynth_block_frames(nullptr);
        std::vector<int16_t> pcm(2u * 8u * blk);
        double wall = 0;
        auto sound = [&](uint32_t frames) { if (timing != 0) t.test_wall_ = wall; t.render(pcm.data(), frames); wall += frames; };
        sound(8u * blk);
        std::string e;
        uint32_t k = 0;
        for (int b = 0; b < 60; ++b) {
            if (timing != 0) t.test_now_ = wall + blk / 2.0 + b % 3;
            std::vector<uint8_t> w;
            const int n = 5 + (b * 37) % 150;
            for (int i = 0; i < n; ++i, ++k) {
                const uint8_t ch = static_cast<uint8_t>(k % 16);
                switch (k % 11) {
                case 3: w.push_back(0xB0 | ch); w.push_back(static_cast<uint8_t>(7 + k % 4)); w.push_back(static_cast<uint8_t>((k * 13) % 128)); break;
                case 5: w.push_back(0xC0 | ch); w.push_back(static_cast<uint8_t>((k * 5) % 128)); break;
                case 7: w.push_back(0xE0 | ch); w.push_back(static_cast<uint8_t>(k % 128)); w.push_back(static_cast<uint8_t>((k * 3) % 128)); break;
                case 9: w.push_back(0xF8); break;   // a real-time byte
                case 10: w.push_back(0x90 | ch); w.push_back(60); w.push_back(100); w.push_back(62); w.push_back(100); break;   // running status
                default: w.push_back(0x90 | ch); w.push_back(static_cast<uint8_t>(36 + ((k / 2) * 7) % 48)); w.push_back((k & 1) ? 0 : 100); break;
                }
            }
            if (b % 5 == 2) { const uint8_t sx[8] = {0xF0, 0x7F, 0x7F, 0x04, 0x01, 0x00, 0x60, 0xF7}; w.insert(w.end(), sx, sx + 8); }
            if (b % 7 == 3) { w.push_back(0x90); w.push_back(0x90); }   // a status with no data, then another (a broken message)
            t.write(w.data(), w.size(), e);
            {
                std::lock_guard<std::mutex> g(t.lock_);
                for (size_t i = 0; i < t.full_.size(); ++i) tr.lists.append(reinterpret_cast<const char*>(t.full_[i].first.data()), t.full_[i].first.size());
                tr.lists.append(reinterpret_cast<const char*>(t.pending_.data()), t.pending_.size());
            }
            sound(blk * (1u + static_cast<uint32_t>(b % 4)));
            tr.counts += std::to_string(t.messages_in()) + "," + std::to_string(t.messages_dropped()) + "," + std::to_string(t.test_given_) + "," + std::to_string(t.late_skipped_.load()) + ";";
        }
        tr.in = t.messages_in(); tr.dropped = t.messages_dropped(); tr.given = t.test_given_;
        t.test_close();
        tr.ok = true;
        return tr;
    }
};
} }

// What the fake sound output shares with the test (the target owns and replaces the sinks).
struct Ctl {
    std::atomic<int> peak{0};                 // largest |sample| since the last clear
    std::atomic<uint64_t> blocks{0};
    std::atomic<int> starts{0}, stops{0};
    std::atomic<bool> paused{false};          // the sound output stops pulling (a stalled device)
    std::atomic<bool> fail_start{false};
    std::atomic<int> last_rate{0}, last_channels{0}, last_effects{-1}, last_buffers{0};
    std::atomic<int> sleep_scale{1};
    std::atomic<int> moved_rate{0}, moved_queue{0}, moved_callback{0};   // not 0: AAudio opened another stream by itself, with these figures
    std::atomic<int> underruns{0}, underrun_delay{0};   // the gaps the output reports, and how late it may report them
    std::atomic<int> first_block_delay_ms{0};   // a started sound output asks for its first block only after this time, as a phone's does
    std::atomic<int> has_played{-1};          // 0: the device has not played yet, 1: it has, -1: this output cannot tell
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
    int callback_frames() const override { return ctl_->moved_callback ? ctl_->moved_callback.load() : static_cast<int>(frames_); }
    int queue_frames() const override { return ctl_->moved_queue ? ctl_->moved_queue.load() : static_cast<int>(frames_) * ctl_->last_buffers.load(); }
    long long underruns() const override { return ctl_->underruns.load(); }
    int has_played() const override { return ctl_->has_played.load(); }
    int underrun_delay_ms() const override { return ctl_->underrun_delay.load(); }
    int stream_rate() const override { return ctl_->moved_rate ? ctl_->moved_rate.load() : rate_; }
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

static void test_device_and_open()
{
    Rig r;
    std::vector<platform::OutputDeviceInfo> list = r.target->devices();
    CHECK(list.size() == 1 && list[0].name == "Built-in synth (FM)");
    CHECK(std::string(r.target->name()) == "Built-in synthesizer (FM)");
    CHECK(!r.target->is_open());
    std::string e;
    CHECK(!r.target->open(1, e));
    CHECK(r.open());
    CHECK(r.target->is_open() && r.ctl.starts == 1);
    CHECK(r.ctl.last_rate == 48000 && r.ctl.last_channels == 2 && r.ctl.last_effects == 0 && r.ctl.last_buffers == 12);   // 60 ms in 5 ms pieces
    CHECK(r.target->sample_rate() == 48000);
    CHECK(fm_route_open_target() == r.target);
    CHECK(r.target->describe().find("Built-in synth (FM)") != std::string::npos);
    r.target->close();
    CHECK(!r.target->is_open() && r.ctl.stops == 1 && fm_route_open_target() == nullptr);
    CHECK(r.open() && r.ctl.starts == 2);   // reopen
    CHECK(wait_for(500, [&] { return r.ctl.blocks.load() > 3; }));
}

static void test_note_and_panic()
{
    Rig r;
    CHECK(r.open());
    r.send({0xC0, 0x00});
    r.send({0x90, 0x3C, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
    r.send({0x80, 0x3C, 0x40});
    sleep_ms(1500);   // the release dies away
    r.ctl.clear_peak();
    sleep_ms(200);
    const int after_release = r.ctl.peak.load();
    CHECK(after_release < 40);
    // a held note, then Stop's discard: all notes off, silence
    r.send({0x90, 0x40, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
    r.target->discard_pending();
    sleep_ms(1500);
    r.ctl.clear_peak();
    sleep_ms(200);
    CHECK(r.ctl.peak.load() < 40);
}

static void test_splitter()
{
    Rig r;
    CHECK(r.open());
    FmRouteTarget& t = *r.target;
    const uint64_t d0 = t.messages_dropped();
    r.send({0x90, 0x3C, 0x40, 0x3E, 0x40});                  // running status: 2 messages
    CHECK(t.messages_in() == 2);
    r.send({0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7});            // GM reset: 1
    CHECK(t.messages_in() == 3);
    r.send({0xF0, 0x7E});                                    // SysEx in two writes
    CHECK(t.messages_in() == 3);
    r.send({0x7F, 0x09, 0x01, 0xF7});
    CHECK(t.messages_in() == 4);
    r.send({0x90, 0x3C});                                    // a message split between writes
    r.send({0x40});
    CHECK(t.messages_in() == 5);
    r.send({0xB0, 0x07, 0xFE, 0x64});                        // a real-time byte inside a message: 2 messages
    CHECK(t.messages_in() == 7);
    r.send({0x12, 0x34});                                    // data after a controller: running status 0xB0 -> 1 message
    CHECK(t.messages_in() == 8);
    r.send({0xFF});                                          // reset byte: 1
    CHECK(t.messages_in() == 9);
    CHECK(t.messages_dropped() == d0);
    // a System Exclusive message longer than the engine holds is dropped to its end, the next message is whole
    {
        std::vector<uint8_t> big;
        big.push_back(0xF0);
        for (int i = 0; i < 70000; ++i) big.push_back(0x10);
        big.push_back(0xF7);
        std::string e;
        const uint64_t in0 = t.messages_in();
        t.write(big.data(), big.size(), e);
        CHECK(t.messages_in() == in0);
        CHECK(t.messages_dropped() == d0 + 1);
        r.send({0x90, 0x3C, 0x40});
        CHECK(t.messages_in() == in0 + 1);
        for (size_t extra : {0, 1}) {   // the longest the message list takes (65,535 bytes), and one more
            // (the engine itself refuses the first one when its turn comes, on the sound thread: more than 24,576 bytes, fmsynth_sysex. So it is
            // counted as dropped a moment later: looked at at once, this failed now and then, the G6 of 12-24)
            big.assign(65535 + extra, 0x10);
            big.front() = 0xF0; big.back() = 0xF7;
            t.write(big.data(), big.size(), e);
            CHECK(t.messages_in() == in0 + 2);
            CHECK(wait_for(3000, [&] { return t.messages_dropped() == d0 + 2 + extra; }));
        }
    }
    r.target->reset_counters();
}

// (found on the G6 by ANDPLAY8): "Reset statistics" on the FM page left Received, Dropped, Given to engine, Played, Most and the
// output's own Sound gaps as they were. The text of the page is what is looked at.
static std::string stat_text(const FmRouteTarget& t)
{
    std::string all;
    for (const std::string& l : t.statistics()) all += l + "\n";
    return all;
}
static void test_reset_clears_the_figures()
{
    Rig r;
    CHECK(r.open());
    for (int i = 0; i < 8; ++i) r.send({0x90, static_cast<uint8_t>(40 + 3 * i), 100});
    CHECK(wait_for(3000, [&] { return stat_text(*r.target).find("Given to engine: 8    Refused: 0    Played: 8 ") != std::string::npos; }));
    for (int i = 0; i < 8; ++i) r.send({0x80, static_cast<uint8_t>(40 + 3 * i), 0});
    r.ctl.underruns = 5;
    CHECK(stat_text(*r.target).find("frames    Sound gaps: 5\n") != std::string::npos);
    CHECK(wait_for(8000, [&] { return stat_text(*r.target).find("Voices playing: 0 ") != std::string::npos; }));
    r.target->reset_counters();
    sleep_ms(50);
    const std::string s = stat_text(*r.target);
    CHECK(s.find("Received: 0    Dropped: 0\n") != std::string::npos);
    CHECK(s.find("Given to engine: 0    Refused: 0    Played: 0    Late: 0\n") != std::string::npos);
    CHECK(s.find("Voices playing: 0    Most: 0\n") != std::string::npos);
    CHECK(s.find("frames    Sound gaps: 0\n") != std::string::npos);
    r.send({0x90, 60, 100});
    CHECK(wait_for(3000, [&] { return stat_text(*r.target).find("Given to engine: 1    Refused: 0    Played: 1 ") != std::string::npos; }));
    r.ctl.underruns = 7;
    CHECK(stat_text(*r.target).find("Received: 1 ") != std::string::npos && stat_text(*r.target).find("frames    Sound gaps: 2\n") != std::string::npos);
}

static void test_flood_wait_loses_nothing()
{
    Rig r;
    CHECK(r.open());
    r.target->set_when_full(static_cast<int>(output::WhenFull::Wait));
    const int pairs = 15000;
    std::string e;
    for (int i = 0; i < pairs; ++i) {
        const uint8_t on[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100};
        const uint8_t off[3] = {0x80, static_cast<uint8_t>(30 + i % 60), 0};
        r.target->write(on, 3, e);
        r.target->write(off, 3, e);
    }
    CHECK(r.target->messages_in() == static_cast<uint64_t>(pairs) * 2);
    CHECK(r.target->messages_dropped() == 0);
    CHECK(wait_for(8000, [&] { return r.target->behind_now() == 0; }));
    CHECK(r.target->late_skipped() == 0);
}

static void test_rate_change_live()
{
    Rig r;
    CHECK(r.open());
    r.send({0x90, 0x3C, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
    r.target->put_setting(synths::kFmRateHz, 44100);
    CHECK(wait_for(2000, [&] { return r.ctl.last_rate.load() == 44100 && r.ctl.starts.load() >= 2; }));
    CHECK(r.target->sample_rate() == 44100 && r.target->is_open());
    r.ctl.clear_peak();
    r.send({0x90, 0x40, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
    CHECK(r.target->statistics().front().find("44,100") != std::string::npos);   // describe() no longer carries the rate (as Windows); the line is "Sample rate: 44,100 Hz" with a thousands separator since an earlier change, so "44100" never matched
    CHECK(r.target->describe().find("firmware") == std::string::npos && r.target->describe().find("Android") != std::string::npos);
    r.target->put_setting(synths::kFmRateHz, 48000);
    CHECK(wait_for(2000, [&] { return r.ctl.last_rate.load() == 48000; }));
    CHECK(r.target->sample_rate() == 48000);
    CHECK(r.target->settings_revision() > 0);
}

// a row given its own value (the Sound tab opening) sends no GM reset; a mode change keeps the song's programs (FmCore)
static void test_mode_keep()
{
    // (project decision of 12-06): reverb off by default; chorus off by default (unchanged)
    for (const synths::FmRow& row : synths::fm_rows()) {
        if (row.id == 0x0550) CHECK(row.def == 0);
        if (row.id == 0x0530) CHECK(row.def == 0);
    }
    Rig r;
    const std::string why = r.target->test_mode_keep();
    if (!why.empty()) std::printf("  %s\n", why.c_str());
    CHECK(why.empty());
}

static void test_auto_voices()
{
    // the automatic voice limit is the player's shared rule; the engine's governor stays off
    Rig r;
    const std::string why = r.target->test_auto_voices();
    if (!why.empty()) std::printf("  %s\n", why.c_str());
    CHECK(why.empty());
}

static void test_op_limit()
{
    // the Operator limit row is off by default, stored, given to the engine and given again after an engine restart
    Rig r;
    const std::string why = r.target->test_op_limit();
    if (!why.empty()) std::printf("  %s\n", why.c_str());
    CHECK(why.empty());
}

static void test_voice_limit()
{
    Rig r;
    FmRouteTarget& t = *r.target;
    CHECK(t.voice_limit() == 64);   // 64 voices by default
    for (int n : {1, 2, 64, 254, 1000, 65535}) {
        t.set_voice_limit(n);
        CHECK(t.voice_limit() == (n < 1 ? 1 : n));   // (the build's pool may lower it once open)
    }
    t.set_voice_limit(64);
    CHECK(r.open());
    for (int n : {1, 32, 254, 4000, 65535, 64}) {
        t.set_voice_limit(n);
        CHECK(wait_for(1500, [&] { return t.voice_info().in_force == n || n > static_cast<int>(t.voice_info().pool); }));
    }
    // refusal: the engine has no memory above 100 voices: the old limit stays in force and the refusal is counted
    FmRouteTestAccess::refuse_voices_above(t, 100);
    t.set_voice_limit(50);
    CHECK(wait_for(1500, [&] { return t.voice_info().in_force == 50; }));
    const uint64_t before = t.voice_info().refused;
    t.set_voice_limit(200);
    CHECK(wait_for(1500, [&] { return t.voice_info().refused > before; }));
    CHECK(t.voice_info().refused_at == 200 && t.voice_info().in_force == 50);
    // the engine still plays
    r.ctl.clear_peak();
    r.send({0x90, 0x3C, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
    t.set_voice_limit(60);
    CHECK(wait_for(1500, [&] { return t.voice_info().in_force == 60 && t.voice_info().refused_at == 0; }));
}

static void test_exact_timing_settings()
{
    Rig r;
    CHECK(r.target->setting(synths::kFmExactTiming) == 1);   // on by default
    CHECK(r.open());
    for (int on : {0, 1}) {
        r.target->put_setting(synths::kFmExactTiming, on);
        CHECK(r.target->setting(synths::kFmExactTiming) == on);
        r.ctl.clear_peak();
        r.send({0x90, 0x3C, 0x7F});
        CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
        r.send({0x80, 0x3C, 0x40});
        sleep_ms(300);
    }
    r.target->reset_settings();
    CHECK(r.target->setting(synths::kFmExactTiming) == 1);
}

static void test_late_skip_drop()
{
    Rig r;
    CHECK(r.open());
    r.target->set_when_full(static_cast<int>(output::WhenFull::DropOldest));
    r.target->set_late_ms(30);
    r.ctl.paused = true;   // the sound output stops: messages wait
    sleep_ms(100);
    const uint64_t sk0 = r.target->late_skipped();
    for (int i = 0; i < 20; ++i) r.send({0x90, static_cast<uint8_t>(40 + i), 100});
    sleep_ms(300);        // longer than the allowance
    r.ctl.paused = false;
    CHECK(wait_for(2000, [&] { return r.target->late_skipped() > sk0; }));
    CHECK(r.target->messages_dropped() >= r.target->late_skipped());
    // later messages play again
    r.ctl.clear_peak();
    r.send({0x90, 0x3C, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 100; }));
}

// the process's FM target follows the player's "When full" choice (the one Sonivox follows), all five values.
static void test_follows_player_when_full()
{
    SynthSettings& s = global_synth_settings();
    const int before = s.evbuf_when_full.load();
    FmRouteTarget& fm = fm_route_instance();
    bool all = true;
    for (int v = 0; v <= 4; ++v) { s.set_evbuf_when_full(v); all = all && fm.when_full() == v; }
    CHECK(all);
    s.set_evbuf_when_full(static_cast<int>(output::WhenFull::Wait));
    CHECK(fm.when_full() == static_cast<int>(output::WhenFull::Wait));
    s.set_evbuf_when_full(static_cast<int>(output::WhenFull::DropOldest));
    CHECK(fm.when_full() == static_cast<int>(output::WhenFull::DropOldest));
    CHECK(!fm.when_full_overridden());
    s.set_evbuf_when_full(before);
}

static void test_watchdog_restart()
{
    Rig r;
    r.target->set_stall_ms(150);
    r.target->set_watchdog_period_ms(10);
    CHECK(r.open());
    CHECK(wait_for(500, [&] { return r.ctl.blocks.load() > 3; }));
    CHECK(r.target->watchdog_restarts() == 0);
    // a stalled output (no block for longer than the stall time) is stopped and started again
    r.ctl.paused = true;
    CHECK(wait_for(2000, [&] { return r.target->watchdog_restarts() >= 1 && r.ctl.starts.load() >= 2; }));
    r.ctl.paused = false;
    const uint64_t b = r.ctl.blocks.load();
    CHECK(wait_for(1000, [&] { return r.ctl.blocks.load() > b + 3; }));
    r.ctl.clear_peak();
    r.send({0x90, 0x3C, 0x7F});
    CHECK(wait_for(1000, [&] { return r.ctl.peak.load() > 200; }));
}

// a sound output that was down for longer than the stall time (a failed rate change) and is back must not be stopped and started
// again while its first block is still on its way
static void test_reopened_output_is_left_alone()
{
    Rig r;
    CHECK(r.open());
    r.target->set_stall_ms(1000);
    r.ctl.fail_start = true;
    r.target->put_setting(synths::kFmRateHz, 44100);
    CHECK(wait_for(3000, [&] { return r.target->sound_output_lost(); }));
    sleep_ms(1500);
    CHECK(r.target->watchdog_restarts() == 0);
    r.ctl.first_block_delay_ms = 300;
    const uint64_t b = r.ctl.blocks.load();
    r.ctl.fail_start = false;
    CHECK(wait_for(6000, [&] { return r.ctl.blocks.load() > b + 3; }));
    CHECK(r.target->watchdog_restarts() == 0);
    CHECK(wait_for(1000, [&] { return !r.target->output_lost(); }));
}

// "Reset statistics" sets the count of slow blocks to 0; a gap reported late after a slow block that came since then is still
// that block's (it was counted as "ran dry" until there had been more slow blocks than before the reset)
static void test_gap_reason_after_a_reset()
{
    Rig r;
    r.target->set_watchdog_period_ms(600000);   // the looks are made here, not by the watchdog
    r.ctl.underrun_delay = 2000;
    CHECK(r.open());
    r.ctl.paused = true;   // no block of its own is counted
    sleep_ms(50);
    FmRouteTestAccess::look_at_gaps(*r.target, 5);
    sleep_ms(2100);   // the slow blocks before the reset are too long ago to be the cause
    r.target->reset_counters();
    FmRouteTestAccess::look_at_gaps(*r.target, 1);   // one slow block since the reset
    r.ctl.underruns = 1;
    FmRouteTestAccess::look_at_gaps(*r.target, 1);   // its gap is reported later
    CHECK(r.target->gaps_slow() == 1 && r.target->gaps_dry() == 0);
}

static void test_failing_sound_output()
{
    Rig r;
    r.ctl.fail_start = true;
    std::string e;
    CHECK(!r.target->open(0, e) && !e.empty());
    CHECK(!r.target->is_open() && fm_route_open_target() == nullptr);
    r.ctl.fail_start = false;
    CHECK(r.open());
    r.target->close();   // one engine per process: only one target open at a time
    // no factory at all
    FmRouteTarget none{FmRouteTarget::SinkFactory()};
    e.clear();
    const bool none_open = none.open(0, e);
    if (none_open || e.find("no audio output") == std::string::npos) std::printf("none: open=%d error=\"%s\"\n", none_open ? 1 : 0, e.c_str());
    CHECK(!none_open && e.find("no audio output") != std::string::npos);
}

// open() waits for the output's start; a sound setting changed meanwhile does not wait with it, and is not lost.
static void test_setting_during_start_wait()
{
    Rig r;
    r.ctl.has_played = 0;   // the device has not started
    std::atomic<bool> opened{false};
    std::thread opener([&] { r.open(); opened = true; });
    CHECK(wait_for(1000, [&] { return r.target->is_open() && r.ctl.blocks.load() > 0; }));
    const int starts = r.ctl.starts.load();
    r.target->put_setting(synths::kFmBufferMs, 100);
    CHECK(!opened.load());                                       // the setting came back while open() still waits
    CHECK(r.ctl.starts.load() == starts + 1 && r.ctl.last_buffers.load() == 20);   // and the output has the new length (100 ms in 5 ms pieces)
    CHECK(fm_route_open_target() == r.target);
    r.ctl.has_played = 1;
    CHECK(wait_for(1000, [&] { return opened.load(); }));
    opener.join();
    r.target->put_setting(synths::kFmBufferMs, 60);
    r.target->close();
}

static void test_statistics_and_counters()
{
    Rig r;
    CHECK(r.open());
    r.send({0x90, 0x3C, 0x7F});
    sleep_ms(300);
    const std::vector<std::string> lines = r.target->statistics();
    CHECK(!lines.empty());
    CHECK(r.target->blocks() > 3);
    const FmRouteTarget::OutputInfo o = r.target->output_info();
    CHECK(std::string(o.name) == "Fake audio" && o.stream_rate == 48000 && o.callback_frames > 0 && o.callback_frames == 240 && o.queue_frames == o.callback_frames * 12);
    r.target->reset_counters();
    CHECK(r.target->late_skipped() == 0 && r.target->gaps_slow() == 0);
    const FmRouteTarget::LoadReading l = r.target->load_reading();
    CHECK(l.running);
}

// (project decision of 12-10): the group hand-over lists the same messages in the same order with the
// same due marks and counts as one message at a time, in every "When full" choice and with no delay, Fixed delay and Exact note timing.
static void test_group_same_as_one_by_one()
{
    static const char* const wfName[5] = {"Drop", "Wait", "Drop oldest", "Keep note-offs", "Drop oldest notes"};
    static const char* const tName[3] = {"no delay", "Fixed delay", "Exact timing"};
    for (int wf = 0; wf < 5; ++wf) {
        for (int timing = 0; timing < 3; ++timing) {
            const FmRouteTestAccess::GroupTrace a = FmRouteTestAccess::group_run(true, wf, timing);
            const FmRouteTestAccess::GroupTrace b = FmRouteTestAccess::group_run(false, wf, timing);
            CHECK(a.ok && b.ok);
            CHECK(a.lists == b.lists);
            CHECK(a.counts == b.counts);
            CHECK(a.in == b.in && a.dropped == b.dropped && a.given == b.given);
            CHECK(a.in > 1000 && a.given > 0 && !a.lists.empty());   // something really went through
            if (timing == 0 && wf != 1) CHECK(a.dropped > 0);   // the broken messages are dropped (emulator 12-11: 4 or 5; with a delay, with Exact timing or in Wait none is counted as dropped)
            if (!(a.lists == b.lists && a.counts == b.counts)) std::printf("  differs: %s, %s\n", wfName[wf], tName[timing]);
        }
    }
}

// AAudio opens a new stream by itself when the device changes; the figures shown and the time a block may take follow it
static void test_figures_after_reopen()
{
    Rig r;
    CHECK(r.open());
    const FmRouteTarget::OutputInfo before = r.target->output_info();
    CHECK(before.stream_rate > 0 && before.queue_frames > before.callback_frames);
    CHECK(FmRouteTestAccess::queued(*r.target) == before.queue_frames - before.callback_frames);
    r.ctl.moved_callback = 1024; r.ctl.moved_queue = 9216; r.ctl.moved_rate = before.stream_rate + 1;
    const FmRouteTarget::OutputInfo after = r.target->output_info();
    CHECK(after.stream_rate == before.stream_rate + 1 && after.queue_frames == 9216 && after.callback_frames == 1024);
    CHECK(FmRouteTestAccess::queued(*r.target) == 8192);
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        {"device_and_open", test_device_and_open}, {"note_and_panic", test_note_and_panic}, {"splitter", test_splitter},
        {"reset_clears_the_figures", test_reset_clears_the_figures}, {"flood_wait_loses_nothing", test_flood_wait_loses_nothing}, {"rate_change_live", test_rate_change_live},
        {"mode_keep", test_mode_keep},
        {"auto_voices", test_auto_voices},
        {"op_limit", test_op_limit},
        {"voice_limit", test_voice_limit}, {"exact_timing_settings", test_exact_timing_settings}, {"late_skip_drop", test_late_skip_drop},
        {"follows_player_when_full", test_follows_player_when_full},
        {"watchdog_restart", test_watchdog_restart}, {"gap_reason_after_a_reset", test_gap_reason_after_a_reset}, {"reopened_output_is_left_alone", test_reopened_output_is_left_alone}, {"failing_sound_output", test_failing_sound_output}, {"figures_after_reopen", test_figures_after_reopen},
        {"setting_during_start_wait", test_setting_during_start_wait}, {"statistics_and_counters", test_statistics_and_counters}, {"group_same_as_one_by_one", test_group_same_as_one_by_one}};
    for (auto& t : tests) {
        const int before = g_failures;
        t.fn();
        std::printf("%s %s\n", t.name, g_failures == before ? "ok" : "FAILED");
        std::fflush(stdout);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf(g_failures == 0 ? "PASS\n" : "FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
