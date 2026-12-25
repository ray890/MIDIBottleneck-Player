// Tests of the built-in synthesizer route (Sonivox) with a fake audio sink: no sound card, no JNI, no Android needed.
// Covers: note-on renders sound; note-off and panic decay to silence; reset throws away queued bytes; a full ring drops and
// counts instead of blocking; the send side never waits for the render side; a stress run with a sender thread and a render
// thread; buffer sizes that are not a multiple of the block; SysEx; open/close/reopen; sink failure.
// Built by v2/android/run-native-tests.ps1 (target midibn-synth-tests) and runnable on any host with g++ (see README-dev.md).
#include "playhead_gap_counter.h"
#include "route_output.h"
#include "sonivox_route_target.h"
#include "sonivox_synth.h"
#include "stream_resampler.h"
#include "eas.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include <unistd.h>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::android;
using midibn::platform::OutputStatus;

static int g_failures = 0;
static int g_checks = 0;
static int g_not_run = 0;              // tests the PC's pauses never let run undisturbed
static long long g_pause_limit_us = 25000;   // --pause-limit (a trial of that case); see RenderWaitRig::disturbed
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

typedef std::chrono::steady_clock Clock;
static double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// ---- a busy PC must neither fail a test nor let it pass without testing ----------------------------------------------
// Waits (at most 30 s) for the very thing the next check needs, instead of a fixed time.
template <typename Condition>
static bool wait_until(Condition there)
{
    const Clock::time_point t0 = Clock::now();
    while (!there()) {
        if (ms_since(t0) > 30000.0) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}
// The clock for "at once" limits: a thread looks every millisecond, and a gap between two looks counts as at most 20 ms, so the time in
// which the PC gave this program nothing to run on is left out. On a PC that is not stopped it is the ordinary clock.
class AwakeClock {
public:
    AwakeClock() : last_(Clock::now()), looker_([this] { while (!stop_.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); look(); } }) {}
    ~AwakeClock() { stop_.store(true); looker_.join(); }
    double now_ms()
    {
        std::lock_guard<std::mutex> guard(lock_);
        return counted_ + std::min(20.0, ms_since(last_));
    }
private:
    void look()
    {
        std::lock_guard<std::mutex> guard(lock_);
        const Clock::time_point t = Clock::now();
        counted_ += std::min(20.0, std::chrono::duration<double, std::milli>(t - last_).count());
        last_ = t;
    }
    std::mutex lock_;
    Clock::time_point last_;
    double counted_ = 0;
    std::atomic<bool> stop_{false};
    std::thread looker_;   // last: it uses the others
};
static double awake_ms() { static AwakeClock clock; return clock.now_ms(); }
static double awake_since(double start) { return awake_ms() - start; }
// Whether a sender waits for room in the event buffer now. The buffer's own flag for it is private and its "waited" count moves only when
// the wait is over; naming a private member in an explicit instantiation is allowed, so the tests can read it and the program is unchanged.
template <typename Tag, typename Tag::type Member> struct Reach { friend typename Tag::type reach(Tag) { return Member; } };
struct StageTag { typedef output::SynthEventStage SonivoxSynth::*type; friend type reach(StageTag); };
struct WaitingTag { typedef std::atomic<bool> output::SynthEventBuffer::*type; friend type reach(WaitingTag); };
template struct Reach<StageTag, &SonivoxSynth::stage_>;
template struct Reach<WaitingTag, &output::SynthEventBuffer::producer_waiting_>;
static bool sender_waits(SonivoxSynth& synth) { return ((synth.*reach(StageTag())).buffer().*reach(WaitingTag())).load(); }

// Pulls audio by hand instead of a sound card.
class FakeSink : public AudioSink {
public:
    RenderFn render;
    bool started = false;
    bool fail_start = false;
    int start_calls = 0, stop_calls = 0;
    AudioConfig config;
    int session = 0;                       // what session_id() reports
    int session_id() const override { return session; }
    // As with a real output, stop() returns after the last render call, and start() cannot change the function under one. Without this the
    // watchdog's restart, on its own thread, took the function away while the test was inside it, and the program ended without a word
    // (4 of 50 runs on a loaded PC, 12-22).
    std::mutex call_lock;
    bool call(int16_t* out, size_t frames)   // false: stopped, nothing rendered
    {
        std::lock_guard<std::mutex> guard(call_lock);
        if (!render) return false;
        render(out, frames);
        return true;
    }
    void render_block(int16_t* out, size_t frames)   // waits (up to about 1 s) while the watchdog has the output stopped for a restart
    {
        for (int i = 0; i < 1000; ++i) {
            if (call(out, frames)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(!"the output was not started again");
    }

    std::atomic<int> played{-1};           // what has_played() reports: -1 = cannot tell
    int has_played() const override { return played.load(); }

    const char* name() const override { return "Fake audio"; }
    bool start(const AudioConfig& c, RenderFn r, std::string& error) override
    {
        ++start_calls;
        if (fail_start) { error = "Fake audio failure."; return false; }
        std::lock_guard<std::mutex> guard(call_lock);
        config = c;
        render = r;
        started = true;
        return true;
    }
    void stop() override
    {
        std::lock_guard<std::mutex> guard(call_lock);
        if (started) { started = false; ++stop_calls; }
        render = nullptr;
    }
    std::vector<int16_t> pump(size_t frames)
    {
        std::vector<int16_t> out(frames * 2, 1234);   // 1234 = "not written yet"
        call(out.data(), frames);
        return out;
    }
};

static int peak(const std::vector<int16_t>& samples, size_t from = 0)
{
    int p = 0;
    for (size_t i = from; i < samples.size(); ++i) p = std::max(p, std::abs(static_cast<int>(samples[i])));
    return p;
}

struct Rig {
    FakeSink* sink;
    SonivoxRouteTarget* target;
    std::unique_ptr<BatchingOutput> out;
    // The older tests push and then pull audio faster than real time and check what a note does, not when it starts, so they run
    // with timed events off (a chunk takes effect at the start of the next buffer, the behaviour before DD-239). The product
    // runs with timed events on; those are tested by the tests whose names say "timed" and by synth_timing_test.cpp.
    explicit Rig(size_t ring_bytes = 65536, bool timed = false)
    {
        std::unique_ptr<FakeSink> s(new FakeSink());
        sink = s.get();
        std::unique_ptr<SonivoxRouteTarget> t(new SonivoxRouteTarget(std::move(s), ring_bytes));
        target = t.get();
        t->synth().set_timed_events(timed);
        t->synth().settings().set_limiter_on(false);   // the limiter is on by default now; these tests measure the plain clip
        out.reset(new BatchingOutput(std::move(t)));
    }
};

static uint32_t pack(unsigned status, unsigned d1, unsigned d2) { return status | (d1 << 8) | (d2 << 16); }

static const size_t kHalfSecond = SonivoxSynth::kSampleRate / 2;

static void test_device_and_open()
{
    Rig r;
    std::vector<platform::OutputDeviceInfo> list = r.out->enumerate();
    CHECK(list.size() == 1 && list[0].name == "Built-in synth (Sonivox)");
    CHECK(std::string(r.out->backend_name()) == "Built-in synthesizer (Sonivox)");
    CHECK(!r.out->is_open());
    OutputStatus st = r.out->open(0);
    CHECK(st.ok());
    CHECK(r.out->is_open() && r.sink->started && r.sink->start_calls == 1);
    CHECK(r.sink->config.sample_rate == 22050 && r.sink->config.channels == 2);
    const double latency = r.target->queue_latency_ms();
    CHECK(latency > 20.0 && latency < 60.0);
    CHECK(r.out->path_description().find("Built-in synthesizer") != std::string::npos);
    CHECK(r.target->status_text().find("Built-in synth (Sonivox)") != std::string::npos);
    CHECK(sonivox_route_status_text().find("buffers of") != std::string::npos);
    r.out->close();
    CHECK(!r.out->is_open() && !r.sink->started && r.sink->stop_calls == 1);
    CHECK(sonivox_route_status_text().empty());
    CHECK(!r.out->open(3).ok());   // no such device
    CHECK(!r.out->is_open());
    std::printf("  latency reported: %.1f ms queued (%d buffers of %zu frames at %d Hz)\n", latency,
        r.sink->config.buffer_count, r.target->audio_config().frames_per_buffer, r.target->audio_config().sample_rate);
}

static void test_note_on_is_audible()
{
    Rig r;
    CHECK(r.out->open(0).ok());
    std::vector<int16_t> quiet = r.sink->pump(2205);
    CHECK(peak(quiet) == 0);   // nothing playing yet
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    std::vector<int16_t> sound = r.sink->pump(kHalfSecond);
    int p = peak(sound);
    std::printf("  note-on peak: %d\n", p);
    CHECK(p > 500);
    CHECK(r.target->synth().stats().bytes_rendered == 3);
    // batched burst of a chord arrives in one write
    {
        platform::SendBatch batch(r.out.get());
        platform::OutputStatus f;
        r.out->try_send_short(pack(0x90, 64, 100), f);
        r.out->try_send_short(pack(0x90, 67, 100), f);
        r.out->try_send_short(pack(0x99, 38, 110), f);   // drum channel
    }
    CHECK(r.out->write_count() == 2);
    CHECK(peak(r.sink->pump(kHalfSecond)) > 500);
    r.out->close();
}

static void test_note_off_decays_to_silence()
{
    Rig r;
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 0));       // piano
    r.out->send_short(pack(0x90, 60, 100));
    CHECK(peak(r.sink->pump(kHalfSecond)) > 500);
    r.out->send_short(pack(0x80, 60, 0));
    int seconds_to_silence = -1;
    for (int s = 1; s <= 12; ++s) {
        std::vector<int16_t> chunk = r.sink->pump(SonivoxSynth::kSampleRate / 4);
        std::vector<int16_t> chunk2 = r.sink->pump(SonivoxSynth::kSampleRate / 4);
        if (peak(chunk) == 0 && peak(chunk2) == 0) { seconds_to_silence = s; break; }
    }
    std::printf("  after note-off: silent after %d s\n", seconds_to_silence);
    CHECK(seconds_to_silence > 0);
    r.out->close();
}

static void test_panic_silences()
{
    Rig r;
    CHECK(r.out->open(0).ok());
    // Sustained notes on several channels, pedal down.
    r.out->send_short(pack(0xB0, 64, 127));
    for (unsigned ch = 0; ch < 4; ++ch) {
        r.out->send_short(pack(0xC0 | ch, 48 + ch * 8, 0));   // strings, organ-like: sustained
        r.out->send_short(pack(0x90 | ch, 60 + ch, 110));
    }
    CHECK(peak(r.sink->pump(kHalfSecond)) > 500);
    CHECK(r.out->panic().ok());
    // The audio already queued by the sound card cannot be taken back; what the synthesizer renders after the panic
    // fades out within a few milliseconds and is then silent. Measure where the last non-zero frame is.
    std::vector<int16_t> after = r.sink->pump(SonivoxSynth::kSampleRate / 4);
    size_t last_sound = 0;
    for (size_t i = 0; i < after.size(); ++i) if (after[i] != 0) last_sound = i / 2 + 1;
    const double fade_ms = 1000.0 * static_cast<double>(last_sound) / SonivoxSynth::kSampleRate;
    std::printf("  panic: sound stops %.1f ms after the panic bytes are read (last non-zero frame %zu)\n", fade_ms, last_sound);
    CHECK(fade_ms < 60.0);
    std::vector<int16_t> later = r.sink->pump(SonivoxSynth::kSampleRate / 4);
    CHECK(peak(later) == 0);
    std::vector<int16_t> much_later = r.sink->pump(SonivoxSynth::kSampleRate);
    CHECK(peak(much_later) == 0);
    r.out->close();
}

static void test_reset_clears_pending_bytes()
{
    Rig r;
    CHECK(r.out->open(0).ok());
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());   // queued for the audio thread, not rendered yet
    CHECK(r.target->synth().stats().evbuf.fill == 1);      // waiting in the event buffer, not yet in the timed queue
    CHECK(r.out->reset().ok());
    CHECK(r.target->synth().pending_bytes() == 0);
    CHECK(peak(r.sink->pump(kHalfSecond)) == 0);          // the note never sounds
    CHECK(r.target->synth().stats().evbuf.discarded == 1); // the reset skipped it in the event buffer
    CHECK(r.target->synth().stats().bytes_rendered == 0);
    // After a reset the output works again, and the panic of reset_and_silence is not discarded.
    CHECK(r.out->send_short(pack(0x90, 62, 100)).ok());
    CHECK(peak(r.sink->pump(kHalfSecond)) > 500);
    CHECK(platform::reset_and_silence(r.out.get()).ok());
    r.sink->pump(256);   // the first buffer after a panic may still carry the end of the note
    CHECK(peak(r.sink->pump(SonivoxSynth::kSampleRate / 4)) == 0);
    r.out->close();
}

static void test_ring_overflow_is_counted_not_blocking()
{
    Rig r(1024);   // 1 KiB ring
    CHECK(r.target->synth().ring_capacity() == 1024);
    // in the Drop modes a full internal queue now drops by the rule (test_queue_rules_*); Wait holds and loses nothing,
    // which is what this test checks.
    r.target->synth().settings().set_evbuf_when_full(1);
    CHECK(r.out->open(0).ok());
    const double t0 = awake_ms();
    int failures = 0;
    for (int i = 0; i < 1000; ++i)    // 3000 bytes into a 1024-byte ring while nothing renders
        if (!r.out->send_short(pack(0x90, i & 127, 1 + (i % 100))).ok()) ++failures;
    const double elapsed = awake_since(t0);
    // the messages wait in the event buffer (4096 fit); the audio thread then hands them to the 1 KiB timed queue,
    // which counts what it cannot take (overflow_writes now means "refused behind the event buffer").
    CHECK(r.target->synth().stats().evbuf.fill == 1000);
    // Phase 2: a message the timed queue cannot take now stays in the event buffer (in every mode), so nothing is
    // lost behind it. The audio thread hands the rest over block by block as the 1 KiB queue empties.
    for (int i = 0; i < 400 && r.target->synth().stats().evbuf.fill > 0; ++i) r.sink->pump(256);
    SynthStats s = r.target->synth().stats();
    std::printf("  overflow: %llu writes / %llu bytes dropped, %llu bytes queued, 1000 sends took %.2f ms\n",
        static_cast<unsigned long long>(s.overflow_writes), static_cast<unsigned long long>(s.overflow_bytes),
        static_cast<unsigned long long>(s.bytes_in), elapsed);
    CHECK(failures == 0);                                  // dropping is not an error: playback goes on
    CHECK(s.ev_synth_holds > 0);                           // the small queue was full more than once: the messages waited in the event buffer
    CHECK(s.overflow_writes == 0);                         // and none was lost
    CHECK(s.bytes_in == 3000);                             // all accepted by the event buffer
    CHECK(s.evbuf.fill == 0);
    r.sink->pump(256);
    CHECK(r.target->synth().stats().bytes_rendered == 3000);   // everything was rendered, in the end
    CHECK(elapsed < 500.0);
    CHECK(r.target->status_text().find("dropped because the send ring was full") != std::string::npos);
    CHECK(r.target->synth().pending_bytes() == 0);
    const uint64_t before = r.target->synth().stats().overflow_writes;
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    CHECK(r.target->synth().stats().overflow_writes == before);
    CHECK(r.target->synth().stats().evbuf.fill <= 1);
    r.out->close();
}

static void test_write_while_stopped_is_dropped()
{
    std::unique_ptr<FakeSink> s(new FakeSink());
    SonivoxRouteTarget target(std::move(s));
    std::string error;
    const uint8_t note[3] = {0x90, 60, 100};
    CHECK(target.write(note, 3, error));   // not open: dropped, counted, no failure
    CHECK(target.synth().stats().not_running_writes == 1);
    CHECK(target.synth().stats().bytes_in == 0);
}

static void test_send_side_never_waits_for_the_render_side()
{
    // The speed of the pushes is judged against the same pushes (same timing code) into a fresh synth with nobody rendering: at most
    // 200 ms as before, or at most 3 times that run plus 20 ms. Why a comparison run: the loop below reads the clock twice a push, and
    // on the Android emulator one clock reading costs about 13 us (a push alone about 3 us), so 20000 timed pushes take about 700 ms
    // there with or without a render in progress (measured 707 ms unlocked with the clock readings, 60 ms without them).
    // The comparison run is on a fresh synth, run first, for the same reason as the locked run: the event buffer fills during the
    // 20000 pushes, and pushes into a full one are refused at once.
    double unlocked_ms = 0, base_worst = 0;
    {
        SonivoxSynth base(65536);
        std::string base_error;
        CHECK(base.init(base_error));
        const uint8_t bnote[3] = {0x90, 60, 100};
        const Clock::time_point b0 = Clock::now();
        for (int i = 0; i < 20000; ++i) {
            const Clock::time_point c0 = Clock::now();
            base.push(bnote, 3);
            base_worst = std::max(base_worst, ms_since(c0));
            if (i % 1000 == 0) base.discard_pending();
        }
        unlocked_ms = ms_since(b0);
        base.shutdown();
    }
    SonivoxSynth synth(65536);
    std::string error;
    CHECK(synth.init(error));
    std::atomic<bool> in_render(false), render_done(false), pushes_done(false);
    synth.set_render_hook([&] {
        in_render.store(true);
        // the render side holds its lock until the pushes are done (at most 5 s): the pushes cannot finish while render() is inside its locked region unless they never wait for it
        for (int i = 0; i < 5000 && !pushes_done.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    std::thread render_thread([&] {
        std::vector<int16_t> out(256 * 2);
        synth.render(out.data(), 256);
        render_done.store(true);
    });
    while (!in_render.load()) std::this_thread::yield();
    double worst = 0, total_ms = 0;
    const Clock::time_point t0 = Clock::now();
    const uint8_t note[3] = {0x90, 60, 100};
    int accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        const double a0 = awake_ms();
        if (synth.push(note, 3)) ++accepted;
        if (i % 1000 == 0) synth.discard_pending();
        worst = std::max(worst, awake_since(a0));
    }
    total_ms = ms_since(t0);
    const bool still_rendering = !render_done.load();
    pushes_done.store(true);
    std::printf("  while the render side held its lock: 20000 pushes took %.2f ms, slowest %.3f ms\n", total_ms, worst);
    CHECK(still_rendering);          // the pushes finished while render() was still inside its locked region
    // A push that waited for the render side would take until the pushes end or the hold ends (up to 5 s); a scheduling stall on the
    // emulator (measured 18 to 61 ms in 4 runs, also without a render) must not fail it (it was 20 ms before).
    CHECK(worst < 250.0);
    CHECK(accepted > 0);
    render_thread.join();
    std::printf("  the same pushes into a fresh synth with nobody rendering: %.2f ms, slowest %.3f ms\n", unlocked_ms, base_worst);
    CHECK(total_ms < 200.0 || total_ms < 3 * unlocked_ms + 20.0);
    synth.set_render_hook(nullptr);
    synth.shutdown();
}

// ---- the event buffer in front of the synth -------------------------------------------------------------------

static void test_evbuf_drop_counts_and_keeps_the_oldest()
{
    SonivoxSynth synth;
    synth.set_timed_events(false);                  // a message takes effect in the next buffer (not at a place in the audio)
    synth.settings().set_evbuf_size(3)   /* OmniMIDI numbering: size 3 holds 2 */;
    synth.settings().set_evbuf_wait(false);
    synth.settings().set_evbuf_same_thread(true);   // nobody empties it until render()
    std::string error;
    CHECK(synth.init(error));
    const uint8_t msg[3] = {0x90, 60, 100};
    int refused = 0;
    for (int i = 0; i < 10; ++i) if (!synth.push(msg, 3)) ++refused;
    SynthStats s = synth.stats();
    CHECK(refused == 8);
    CHECK(s.evbuf.dropped == 8);                 // counted, never silent
    CHECK(s.evbuf.fill == 2 && s.evbuf.size == 3);
    CHECK(!s.evbuf_wait && s.evbuf_same_thread);
    CHECK(s.bytes_in == 6);
    std::vector<int16_t> out(256 * 2);
    synth.render(out.data(), 256);               // the audio thread takes what waits
    s = synth.stats();
    CHECK(s.evbuf.fill == 0 && s.evbuf.delivered == 2);
    CHECK(s.bytes_rendered == 6);
    synth.shutdown();
}

static void test_evbuf_wait_slows_the_sender_and_loses_nothing()
{
    for (int separate = 0; separate < 2; ++separate) {
        SonivoxSynth synth;
        synth.settings().set_evbuf_size(2);
        synth.settings().set_evbuf_wait(true);
        synth.settings().set_evbuf_same_thread(separate == 0);
        std::string error;
        CHECK(synth.init(error));
        std::atomic<bool> stop(false);
        std::thread renderer([&] {
            std::vector<int16_t> out(256 * 2);
            while (!stop.load()) { synth.render(out.data(), 256); std::this_thread::sleep_for(std::chrono::milliseconds(8)); }
        });
        const Clock::time_point t0 = Clock::now();
        const int count = 60;
        int refused = 0;
        for (int i = 0; i < count; ++i) {
            const uint8_t msg[3] = {static_cast<uint8_t>(0x90 | (i & 15)), static_cast<uint8_t>(40 + (i % 40)), static_cast<uint8_t>(i % 2 ? 0 : 90)};
            if (!synth.push(msg, 3)) ++refused;
        }
        const double took_ms = ms_since(t0);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        stop.store(true);
        renderer.join();
        SynthStats s = synth.stats();
        std::printf("  event buffer, size 2, wait, %s: %d messages took %.1f ms, waited %llu times (%.1f ms total)\n",
            separate ? "separate thread" : "audio thread", count, took_ms, static_cast<unsigned long long>(s.evbuf.waited), s.evbuf.wait_total_us / 1000.0);
        CHECK(refused == 0);
        CHECK(s.evbuf.refused() == 0);
        CHECK(s.bytes_in == static_cast<uint64_t>(count) * 3);
        CHECK(s.overflow_writes == 0);
        if (!separate) {   // the audio thread takes 2 per callback (every ~8 ms): the sender has to wait
            CHECK(s.evbuf.waited > 20);
            CHECK(took_ms > 100.0);
        }
        synth.shutdown();
    }
}

// Stop releases a sender that waits for room in the event buffer at once (not after the 2 s limit), and waiting
// works again afterwards (the next Play).
static void test_evbuf_stop_releases_a_waiting_sender()
{
    SonivoxSynth synth;
    synth.settings().set_evbuf_size(3)   /* holds 2 */;
    synth.settings().set_evbuf_wait(true);
    synth.settings().set_evbuf_same_thread(true);   // nobody empties the buffer: the third message must wait
    std::string error;
    CHECK(synth.init(error));
    const uint8_t on[3] = {0x90, 60, 90};
    CHECK(synth.push(on, 3));
    CHECK(synth.push(on, 3));
    std::atomic<bool> refused(false), done(false);
    std::thread sender([&] { refused.store(!synth.push(on, 3)); done.store(true); });
    CHECK(wait_until([&] { return sender_waits(synth); }));   // it waits
    CHECK(!done.load());
    const double t0 = awake_ms();
    synth.release_waiting_senders();
    sender.join();
    const double took = awake_since(t0);
    CHECK(refused.load());                          // refused, counted as aborted
    CHECK(took < 500.0);                            // at once, far under the 2 s limit
    CHECK(synth.stats().evbuf.aborted >= 1);
    // Right after the release a push that would wait is refused at once; after kReleaseHoldMs waiting works again.
    const double t1 = awake_ms();
    CHECK(!synth.push(on, 3));
    CHECK(awake_since(t1) < 100.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(SonivoxSynth::kReleaseHoldMs + 50));
    std::vector<int16_t> out(256 * 2);
    synth.render(out.data(), 256);                  // the audio thread empties the buffer
    CHECK(synth.push(on, 3));                       // room again, and the abort is over
    std::thread sender2([&] { const uint8_t m[3] = {0x80, 60, 0}; synth.push(m, 3); synth.push(m, 3); });
    CHECK(wait_until([&] { return sender_waits(synth); }));   // sender2 waits
    synth.render(out.data(), 256);                  // frees room: the waiting sender continues (waiting works again)
    sender2.join();
    CHECK(synth.stats().evbuf.waited >= 1);
    synth.shutdown();
}

// project decision of 11-20 Size 1 holds one
// waiting message like size 2. With Drop the next one is refused at once; with Wait a dense stream loses nothing.
static void test_evbuf_size_one_waits_like_size_two()
{
    {   // Drop newest events: one waits, the next is dropped at once and counted
        SonivoxSynth synth;
        synth.settings().set_evbuf_size(1);
        synth.settings().set_evbuf_when_full(0);
        synth.settings().set_evbuf_same_thread(true);
        std::string error;
        CHECK(synth.init(error));
        const uint8_t on[3] = {0x90, 60, 90};
        CHECK(synth.push(on, 3));
        const double t0 = awake_ms();
        CHECK(!synth.push(on, 3));
        CHECK(awake_since(t0) < 100.0);
        SynthStats s = synth.stats();
        CHECK(!s.evbuf_wait && s.evbuf.size == 1 && s.evbuf.dropped == 1);
        synth.shutdown();
    }
    {   // Wait, emptied by the audio thread: 2,000 messages as fast as possible, none dropped or timed out, all reach Sonivox
        SonivoxSynth synth;
        synth.settings().set_evbuf_size(1);
        synth.settings().set_evbuf_wait(true);
        synth.settings().set_evbuf_same_thread(true);
        std::string error;
        CHECK(synth.init(error));
        CHECK(synth.stats().evbuf_wait);
        const int n = 2000;
        std::atomic<int> refused(0);
        std::atomic<bool> done(false);
        std::thread sender([&] {
            for (int i = 0; i < n; ++i) {
                const uint8_t m[3] = {static_cast<uint8_t>(i % 2 ? 0x80 : 0x90), static_cast<uint8_t>(40 + (i / 2) % 40), 90};
                if (!synth.push(m, 3)) refused.fetch_add(1);
            }
            done.store(true);
        });
        std::vector<int16_t> out(256 * 2);
        const Clock::time_point t0 = Clock::now();
        while (!done.load() && ms_since(t0) < 20000.0) synth.render(out.data(), 256);
        sender.join();
        synth.render(out.data(), 256);
        synth.render(out.data(), 256);
        SynthStats s = synth.stats();
        CHECK(refused.load() == 0);
        CHECK(s.evbuf_wait && s.evbuf.size == 1);
        CHECK(s.evbuf.dropped == 0 && s.evbuf.timed_out == 0 && s.evbuf.delivered == static_cast<uint64_t>(n));
        CHECK(s.evbuf.waited > 0 && s.evbuf.peak_fill == 1);
        CHECK(s.bytes_in == static_cast<uint64_t>(3 * n));
        std::printf("  size 1, Wait: %d messages, %llu waits, none dropped\n", n, static_cast<unsigned long long>(s.evbuf.waited));
        synth.shutdown();
    }
}

static void test_evbuf_thread_switch_while_playing()
{
    SonivoxSynth synth;
    synth.settings().set_evbuf_size(64);
    synth.settings().set_evbuf_when_full(0);   // the identity below counts refusals (Drop newest events); the default is now Drop oldest events
    synth.settings().set_evbuf_same_thread(false);
    std::string error;
    CHECK(synth.init(error));
    std::atomic<bool> stop(false);
    std::thread renderer([&] {
        std::vector<int16_t> out(256 * 2);
        while (!stop.load()) { synth.render(out.data(), 256); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    });
    uint64_t pushed = 0;
    for (int i = 0; i < 4000; ++i) {
        if (i % 500 == 0) synth.settings().set_evbuf_same_thread((i / 500) % 2 == 1);
        const uint8_t msg[3] = {static_cast<uint8_t>(0x90 | (i & 15)), static_cast<uint8_t>(30 + (i % 60)), static_cast<uint8_t>(i % 2 ? 0 : 90)};
        if (synth.push(msg, 3)) pushed += 3;
        if (i % 50 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    wait_until([&] { const SynthStats w = synth.stats(); return w.evbuf.fill == 0 && w.bytes_rendered + w.discarded_bytes + w.overflow_bytes == w.bytes_in; });   // the renderer still runs
    stop.store(true);
    renderer.join();
    std::vector<int16_t> out(256 * 2);
    synth.render(out.data(), 256);
    SynthStats s = synth.stats();
    CHECK(s.bytes_in == pushed);
    CHECK(s.bytes_in + 3 * s.evbuf.refused() == 4000 * 3);
    CHECK(s.evbuf.fill == 0);
    CHECK(s.bytes_rendered + s.discarded_bytes + s.overflow_bytes == s.bytes_in);   // nothing lost on the way between the two modes
    synth.shutdown();
}

static void test_evbuf_close_releases_a_waiting_sender()
{
    SonivoxSynth synth;
    synth.settings().set_evbuf_size(2)   /* holds 1 */;
    synth.settings().set_evbuf_wait(true);
    synth.settings().set_evbuf_same_thread(true);   // nobody renders: the second message waits
    std::string error;
    CHECK(synth.init(error));
    const uint8_t msg[3] = {0x90, 60, 100};
    CHECK(synth.push(msg, 3));
    std::atomic<int> result(-1);
    std::thread sender([&] { result.store(synth.push(msg, 3) ? 1 : 0); });
    CHECK(wait_until([&] { return sender_waits(synth); }));
    CHECK(result.load() == -1);                      // still waiting
    const double t0 = awake_ms();
    synth.shutdown();                                // releases it at once
    sender.join();
    CHECK(awake_since(t0) < 500.0);
    CHECK(result.load() == 0);
    CHECK(synth.stats().evbuf.aborted == 1);         // counted
}

// ---- the four "when full" modes, the wait limit, the intake, Even and Bursts, honest size ------------------------------
static void evbuf_open(SonivoxSynth& synth, int size, int when_full, int intake)
{
    synth.settings().set_evbuf_size(size);
    synth.settings().set_evbuf_when_full(when_full);
    synth.settings().set_evbuf_intake(intake);
    std::string error;
    CHECK(synth.init(error));
}
static void test_evbuf_drop_oldest_keeps_the_newest()
{
    SonivoxSynth synth;
    evbuf_open(synth, 4, 2, 1);                       // size 4 holds 3, drop the oldest, once per audio block
    for (int i = 0; i < 10; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(40 + i), 90}; CHECK(synth.push(m, 3)); }
    SynthStats s = synth.stats();
    CHECK(s.evbuf.fill == 3);
    CHECK(s.evbuf.dropped_oldest == 7);                // counted, none silent
    CHECK(s.ev_when_full == 2);
    std::vector<int16_t> out(256 * 2);
    synth.render(out.data(), 256);
    s = synth.stats();
    CHECK(s.evbuf.fill == 0 && s.evbuf.delivered == 3);   // the three newest were played
    CHECK(s.bytes_in == 30);                           // all ten were accepted; seven oldest were then replaced
    synth.shutdown();
}
static void test_evbuf_keep_note_offs()
{
    SonivoxSynth synth;
    evbuf_open(synth, 3, 3, 1);                       // size 3 holds 2, drop but keep note-offs
    const uint8_t on[3] = {0x90, 60, 90}, off[3] = {0x80, 60, 0};
    CHECK(synth.push(on, 3)); CHECK(synth.push(on, 3));
    CHECK(!synth.push(on, 3));                         // full: a note-on is dropped (counted)
    CHECK(synth.push(off, 3));                         // a note-off still gets in (the reserve)
    SynthStats s = synth.stats();
    CHECK(s.evbuf.dropped == 1 && s.evbuf.kept_releases == 1);
    synth.shutdown();
}
static void test_evbuf_no_wait_limit_until_stop()
{
    SonivoxSynth synth;
    synth.settings().set_evbuf_wait_limit_ms(0);       // no limit
    evbuf_open(synth, 2, 1, 1);                       // size 2 holds 1, wait, nobody empties it
    const uint8_t on[3] = {0x90, 60, 90};
    CHECK(synth.push(on, 3));
    std::atomic<bool> done(false), ok(true);
    std::thread sender([&] { ok.store(synth.push(on, 3)); done.store(true); });
    CHECK(wait_until([&] { return sender_waits(synth); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(2600));   // longer than the 2 s default limit
    CHECK(!done.load());                               // still waiting: no limit
    const double t0 = awake_ms();
    synth.release_waiting_senders();                    // Stop releases it at once
    sender.join();
    CHECK(awake_since(t0) < 500.0);
    CHECK(!ok.load());
    CHECK(synth.stats().evbuf.aborted >= 1 && synth.stats().evbuf.timed_out == 0);
    synth.shutdown();
}
// the engine calls MidiOutput::release_blocked_sender() before it joins the worker on Stop/Pause/seek/close. Through the
// route output (BatchingOutput -> SonivoxRouteTarget -> the event stage) a sender in Wait with no limit is back within 100 ms.
static void test_release_blocked_sender_through_the_output()
{
    Rig r;
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_size(2);
    synth.settings().set_evbuf_when_full(1);
    synth.settings().set_evbuf_wait_limit_ms(0);
    synth.settings().set_evbuf_intake(1);
    CHECK(r.out->open(0).ok());
    const uint8_t on[3] = {0x90, 60, 90};
    CHECK(synth.push(on, 3));
    std::atomic<bool> done(false), ok(true);
    std::thread sender([&] { ok.store(synth.push(on, 3)); done.store(true); });
    CHECK(wait_until([&] { return sender_waits(synth); }));
    CHECK(!done.load());                                // waiting, no limit
    platform::MidiOutput& mo = *r.out;
    const double t0 = awake_ms();
    mo.release_blocked_sender();
    sender.join();
    CHECK(awake_since(t0) < 100.0);
    CHECK(!ok.load());
    CHECK(!synth.push(on, 3));                          // refused at once until playing resumes
    mo.resume_blocked_sender();
    r.out->close();
}
// (backlog P2-4, review item P3-4(b)): "Wait means nothing is lost." The player hands a whole batch to the route output
// (all of it counts as sent); the write waits in the full event buffer; Stop of a Wait restart (the backlog is kept: no reset)
// releases the wait. Before the fix the waiting message and the rest of that write were refused and lost. Now they are kept and go
// first at the next worker's first write: every message reaches Sonivox exactly once, in order, and no note is left on.
static void test_wait_release_mid_batch_loses_nothing()
{
    Rig r;
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_size(4);
    synth.settings().set_evbuf_when_full(1);            // Wait
    synth.settings().set_evbuf_wait_limit_ms(0);        // no limit
    synth.settings().set_evbuf_intake(1);               // emptied only when the sink renders: the write must wait
    std::vector<uint8_t> tap;
    synth.set_render_tap_for_test(&tap);
    CHECK(r.out->open(0).ok());
    r.sink->pump(256);
    std::vector<uint32_t> sent;
    for (int k = 0; k < 20; ++k) { sent.push_back(pack(0x90, 40 + k, 100)); sent.push_back(pack(0x80, 40 + k, 0)); }
    std::atomic<bool> done(false);
    std::thread sender([&] {
        r.out->begin_send_batch();
        for (uint32_t m : sent) r.out->send_short(m);   // the player counts all of them as sent
        r.out->end_send_batch();                        // the write: waits once the event buffer is full
        done.store(true);
    });
    CHECK(wait_until([&] { return sender_waits(synth); }));
    CHECK(!done.load());                                // waiting in the middle of the batch
    platform::MidiOutput& mo = *r.out;
    mo.release_blocked_sender();                        // Stop (a Wait restart keeps the backlog: no reset follows)
    sender.join();
    mo.resume_blocked_sender();                         // the next worker starts and sends its first messages
    const uint32_t next[2] = {pack(0x90, 70, 100), pack(0x80, 70, 0)};
    sent.push_back(next[0]);
    sent.push_back(next[1]);
    done.store(false);
    std::thread sender2([&] { r.out->send_short(next[0]); r.out->send_short(next[1]); done.store(true); });
    CHECK(wait_until([&] { r.sink->pump(256); return done.load(); }));
    sender2.join();
    for (int i = 0; i < 20; ++i) r.sink->pump(256);
    std::vector<uint32_t> got;   // the note messages Sonivox was handed, in order
    for (size_t i = 0; i + 2 < tap.size(); ) {
        const uint8_t s = tap[i];
        if ((s == 0x90 || s == 0x80) && tap[i + 1] >= 40 && tap[i + 1] <= 70) { got.push_back(pack(s, tap[i + 1], tap[i + 2])); i += 3; }
        else ++i;
    }
    size_t same = 0;
    while (same < got.size() && same < sent.size() && got[same] == sent[same]) ++same;
    std::printf("  release mid-batch: %zu sent, %zu reached Sonivox, first %zu in order; released by Stop %llu\n", sent.size(), got.size(), same,
        static_cast<unsigned long long>(synth.stats().evbuf.aborted));
    CHECK(got.size() == sent.size());                   // nothing lost, nothing twice
    CHECK(same == sent.size());                         // in order
    r.sink->pump(SonivoxSynth::kSampleRate / 2);
    CHECK(synth.stats().voices == 0);                   // no note left on
    // "Refused, other" (part of Not played) counts only messages really not played. Every message above was played in
    // the end, so it shows 0, although the event buffer counted the let-go refusal(s).
    std::printf("  release mid-batch: refused at Stop %llu, kept %llu, Refused, other %llu\n",
        static_cast<unsigned long long>(synth.stats().evbuf.aborted), static_cast<unsigned long long>(synth.stats().aborted_kept),
        static_cast<unsigned long long>(synth.stats().refused_other()));
    CHECK(synth.stats().evbuf.aborted >= 1);            // the let-go happened (counted by the event buffer)
    CHECK(synth.stats().refused_other() == 0);          // ... and none is shown as not played
    r.out->close();
}
// (post-merge review P3-3 (c)): the same for a System Exclusive message sent on its own (not in a batch: the
// single-message path) that waits in the full event buffer when Stop releases it: it is kept and reaches Sonivox once, before the
// next worker's messages, and no note is left on.
static void test_wait_release_single_sysex_kept()
{
    Rig r;
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_size(4);
    synth.settings().set_evbuf_when_full(1);            // Wait
    synth.settings().set_evbuf_wait_limit_ms(0);        // no limit
    synth.settings().set_evbuf_intake(1);               // emptied only when the sink renders
    std::vector<uint8_t> tap;
    synth.set_render_tap_for_test(&tap);
    CHECK(r.out->open(0).ok());
    r.sink->pump(256);
    const std::vector<uint8_t> gm_reset = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
    output::SystemExclusiveEvent e;
    e.status = 0xF0;
    e.data = gm_reset.data();
    e.length = gm_reset.size();
    std::atomic<bool> done(false);
    std::thread sender([&] {
        for (int k = 0; k < 3; ++k) r.out->send_short(pack(0x90, 40 + k, 100));   // the event buffer (size 4 holds 3) is full
        r.out->send_long(e);                                                      // waits, on its own
        done.store(true);
    });
    CHECK(wait_until([&] { return sender_waits(synth); }));
    CHECK(!done.load());                                // the System Exclusive message waits
    platform::MidiOutput& mo = *r.out;
    mo.release_blocked_sender();                        // Stop of a Wait restart (no reset)
    sender.join();
    mo.resume_blocked_sender();
    done.store(false);
    std::thread sender2([&] {
        for (int k = 0; k < 3; ++k) r.out->send_short(pack(0x80, 40 + k, 0));
        r.out->send_short(pack(0x90, 70, 100));
        r.out->send_short(pack(0x80, 70, 0));
        done.store(true);
    });
    CHECK(wait_until([&] { r.sink->pump(256); return done.load(); }));
    sender2.join();
    for (int i = 0; i < 20; ++i) r.sink->pump(256);
    // What Sonivox was handed, in order: 'S' for the System Exclusive message, the notes as packed messages.
    std::vector<uint32_t> got;
    size_t sysex = 0;
    for (size_t i = 0; i < tap.size(); ) {
        const uint8_t s = tap[i];
        if (s == 0xF0 && i + gm_reset.size() <= tap.size() && std::equal(gm_reset.begin(), gm_reset.end(), tap.begin() + static_cast<std::ptrdiff_t>(i))) {
            got.push_back(0xF0u); ++sysex; i += gm_reset.size();
        } else if (i + 2 < tap.size() && (s == 0x90 || s == 0x80) && tap[i + 1] >= 40 && tap[i + 1] <= 70) {
            got.push_back(pack(s, tap[i + 1], tap[i + 2])); i += 3;
        } else ++i;
    }
    std::vector<uint32_t> want = {pack(0x90, 40, 100), pack(0x90, 41, 100), pack(0x90, 42, 100), 0xF0u,
                                  pack(0x80, 40, 0), pack(0x80, 41, 0), pack(0x80, 42, 0), pack(0x90, 70, 100), pack(0x80, 70, 0)};
    std::printf("  release single SysEx: %zu wanted, %zu reached Sonivox (SysEx %zu times), in order: %s\n", want.size(), got.size(), sysex,
                got == want ? "yes" : "NO");
    CHECK(synth.stats().evbuf.aborted >= 1);            // Stop really released the waiting System Exclusive message
    CHECK(sysex == 1);                                  // kept, sent once
    CHECK(got == want);                                 // nothing lost, in order
    r.sink->pump(SonivoxSynth::kSampleRate / 2);
    CHECK(synth.stats().voices == 0);                   // no note left on
    r.out->close();
}
// the other half: kept messages that a reset then throws away (here the player's reset, as a jump or a new song makes)
// were really not played: each counts once under "Refused, other", the refused one included, never twice.
static void test_wait_release_then_reset_counts_once()
{
    Rig r;
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_size(4);
    synth.settings().set_evbuf_when_full(1);            // Wait
    synth.settings().set_evbuf_wait_limit_ms(0);        // no limit
    synth.settings().set_evbuf_intake(1);               // emptied only when the sink renders: the write must wait
    CHECK(r.out->open(0).ok());
    r.sink->pump(256);
    std::atomic<bool> done(false);
    std::thread sender([&] {
        r.out->begin_send_batch();
        for (int k = 0; k < 20; ++k) { r.out->send_short(pack(0x90, 40 + k, 100)); r.out->send_short(pack(0x80, 40 + k, 0)); }
        r.out->end_send_batch();
        done.store(true);
    });
    CHECK(wait_until([&] { return sender_waits(synth); }));
    CHECK(!done.load());
    platform::MidiOutput& mo = *r.out;
    mo.release_blocked_sender();                        // Stop or Pause lets the waiting write go: the rest is kept
    sender.join();
    const uint64_t taken = synth.stats().evbuf.queued;
    const uint64_t kept = 40 - taken;                   // the refused message and the rest of the write
    CHECK(taken < 40 && synth.stats().refused_other() == 0);   // kept, not lost (yet)
    mo.reset();                                         // a jump or a new song: everything not yet played is thrown away
    mo.resume_blocked_sender();
    const SynthStats s = synth.stats();
    std::printf("  release then reset: %llu taken, %llu kept then thrown away; Refused, other %llu\n", static_cast<unsigned long long>(taken),
        static_cast<unsigned long long>(kept), static_cast<unsigned long long>(s.refused_other()));
    CHECK(s.refused_other() == kept);                   // each thrown-away message once, the let-go one not twice
    for (int i = 0; i < 20; ++i) r.sink->pump(256);
    CHECK(synth.stats().refused_other() == kept);       // and nothing more later
    r.out->close();
}
static void test_evbuf_wait_limit_half_second()
{
    SonivoxSynth synth;
    synth.settings().set_evbuf_wait_limit_ms(500);
    evbuf_open(synth, 2, 1, 1);
    const uint8_t on[3] = {0x90, 60, 90};
    CHECK(synth.push(on, 3));
    const Clock::time_point t0 = Clock::now();
    const double a0 = awake_ms();
    CHECK(!synth.push(on, 3));                         // gives up after 0.5 s
    CHECK(ms_since(t0) > 400.0 && awake_since(a0) < 1500.0);
    CHECK(synth.stats().evbuf.timed_out == 1);
    synth.shutdown();
}
static void test_evbuf_steady_intake_rate()
{
    SonivoxSynth synth;
    synth.settings().set_evbuf_step_us(5000);          // 5 ms
    evbuf_open(synth, 17, 0, 2);                      // size 17 holds 16: at most 16 per 5 ms
    for (int i = 0; i < 160; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 90}; synth.push(m, 3); }
    SynthStats s = synth.stats();
    CHECK(s.ev_intake == 2 && s.ev_step_us == 5000);
    CHECK(s.evbuf_omni_timing);
    // 16 accepted, the rest dropped (full): the steady consumer empties it in one step
    wait_until([&] { return synth.stats().evbuf.fill == 0; });
    CHECK(synth.stats().evbuf.fill == 0);
    CHECK(synth.stats().evbuf.delivered == synth.stats().evbuf.queued);
    synth.shutdown();
}
static void test_evbuf_bursts_use_the_take_moment()
{
    for (int bursts = 0, attempt = 1; bursts < 2; ++bursts, ++attempt) {
        SonivoxSynth synth;
        synth.settings().set_evbuf_timing(bursts);
        evbuf_open(synth, 64, 0, 1);                  // once per audio block
        const uint8_t on[3] = {0x90, 60, 90};
        CHECK(synth.push(on, 3));
        SynthStats s0 = synth.stats();
        CHECK(s0.ev_timing == bursts);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        std::vector<int16_t> out(256 * 2);
        synth.render(out.data(), 256);
        // Even: stamped at acceptance (60 ms before the take) so it is late by the wait; Bursts: stamped at the take.
        const SynthStats s = synth.stats();
        if (bursts && s.late_max_us >= 30000 && attempt < 20) { synth.shutdown(); --bursts; continue; }   // the PC stopped inside the render: again
        attempt = 0;
        CHECK(s.evbuf.delivered == 1);
        if (bursts) CHECK(s.late_max_us < 30000); else CHECK(s.late_max_us >= 0);
        synth.shutdown();
    }
}
static void test_evbuf_honest_size()
{
    SonivoxSynth synth;
    evbuf_open(synth, 50000, 0, 1);                   // once per audio block, nothing empties it until render()
    for (int i = 0; i < 40000; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 90}; CHECK(synth.push(m, 3)); }
    SynthStats s = synth.stats();
    CHECK(s.evbuf.fill == 40000 && s.evbuf.dropped == 0);   // the old 65,536-byte queue held about 5,900
    std::vector<int16_t> out(256 * 2);
    for (int i = 0; i < 50 && synth.stats().evbuf.fill > 0; ++i) synth.render(out.data(), 256);
    CHECK(synth.stats().evbuf.fill == 0 && synth.stats().overflow_writes == 0);
    synth.shutdown();
}

static void test_stress_sender_and_renderer()
{
    SonivoxSynth synth(4096);   // small ring: some overflow is expected
    synth.settings().set_evbuf_when_full(0);   // the identity below counts refusals (Drop newest events); the default is now Drop oldest events
    std::string error;
    CHECK(synth.init(error));
    std::atomic<bool> stop(false);
    std::thread renderer([&] {
        std::vector<int16_t> out(256 * 2);
        while (!stop.load()) {
            synth.render(out.data(), 256);
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
        }
    });
    uint64_t produced = 0;
    for (int i = 0; i < 100000; ++i) {
        const uint8_t msg[3] = {static_cast<uint8_t>(0x90 | (i & 15)), static_cast<uint8_t>(30 + (i % 60)), static_cast<uint8_t>(i % 2 ? 0 : 90)};
        synth.push(msg, 3);
        produced += 3;
        if (i % 20000 == 19999) synth.discard_pending();
        if (i % 40 == 0) std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    stop.store(true);
    renderer.join();
    std::vector<int16_t> out(256 * 2);
    synth.render(out.data(), 256);   // final drain
    SynthStats s = synth.stats();
    std::printf("  stress: produced %llu bytes, accepted %llu, dropped %llu, discarded %llu, rendered %llu, blocks %llu\n",
        static_cast<unsigned long long>(produced), static_cast<unsigned long long>(s.bytes_in),
        static_cast<unsigned long long>(s.overflow_bytes), static_cast<unsigned long long>(s.discarded_bytes),
        static_cast<unsigned long long>(s.bytes_rendered), static_cast<unsigned long long>(s.blocks_rendered));
    // Every message is accepted by the event buffer or refused (counted), then rendered, skipped by a reset, or refused behind the buffer.
    CHECK(s.bytes_in + 3 * s.evbuf.refused() == produced);
    CHECK(s.evbuf.fill == 0);
    // (the Drop modes also drop by their rule when the synth's own queue is full: counted per message, 3 bytes each here)
    CHECK(s.bytes_rendered + s.discarded_bytes + s.overflow_bytes + 3 * s.evbuf.discarded + 3 * s.queue_dropped() == s.bytes_in);
    CHECK(s.render_errors == 0);
    synth.shutdown();
}

static void test_odd_buffer_sizes_match_one_big_render()
{
    std::string error;
    SonivoxSynth a, b;
    a.set_timed_events(false); b.set_timed_events(false);   // this test compares block handling, not event timing
    CHECK(a.init(error) && b.init(error));
    const uint8_t chord[] = {0x90, 60, 100, 0x90, 64, 100, 0x90, 67, 100};
    a.push(chord, sizeof(chord));
    b.push(chord, sizeof(chord));
    const size_t total = 3000;
    std::vector<int16_t> whole(total * 2);
    b.render(whole.data(), total);   // 3000 = 23 blocks and 56 frames: the carry buffer
    std::vector<int16_t> pieces;
    const size_t sizes[] = {1, 99, 300, 128, 7, 1000, 250, 1215};   // sums to 3000
    size_t sum = 0;
    for (size_t n : sizes) {
        std::vector<int16_t> part(n * 2);
        a.render(part.data(), n);
        pieces.insert(pieces.end(), part.begin(), part.end());
        sum += n;
    }
    CHECK(sum == total);
    CHECK(pieces == whole);
    CHECK(peak(whole) > 500);
    a.shutdown();
    b.shutdown();
}

static void test_sysex_and_reopen()
{
    Rig r;
    CHECK(r.out->open(0).ok());
    const std::vector<uint8_t> gm_reset = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};   // General MIDI System On (the data includes F0, as the JNI layer passes it)
    output::SystemExclusiveEvent e;
    e.status = 0xF0;
    e.data = gm_reset.data();
    e.length = gm_reset.size();
    CHECK(r.out->send_long(e).ok());
    r.out->send_short(pack(0x90, 60, 100));
    CHECK(peak(r.sink->pump(kHalfSecond)) > 500);
    CHECK(r.target->synth().stats().render_errors == 0);
    CHECK(r.target->synth().stats().bytes_rendered == gm_reset.size() + 3);
    // Close and open again: a fresh synthesizer, a clean ring, the sink restarted.
    CHECK(r.out->open(0).ok());
    CHECK(r.sink->start_calls == 2);
    CHECK(peak(r.sink->pump(2205)) == 0);
    CHECK(r.target->synth().stats().bytes_in == 0);
    r.out->send_short(pack(0x90, 60, 100));
    CHECK(peak(r.sink->pump(kHalfSecond)) > 500);
    r.out->close();
    r.out->close();   // twice is fine
}

static void test_sink_failure()
{
    Rig r;
    r.sink->fail_start = true;
    OutputStatus st = r.out->open(0);
    CHECK(!st.ok());
    CHECK(st.message.find("Fake audio failure") != std::string::npos);
    CHECK(!r.out->is_open());
    CHECK(!r.target->synth().is_ready());   // the synthesizer was shut down again
    r.sink->fail_start = false;
    CHECK(r.out->open(0).ok());
    r.out->close();
}

// ---- sound output and sound buffer (choice of sink, restart without losing a note, fall back to OpenSL ES) ------------------

namespace {
struct SinkLog {
    std::vector<int> choices;                 // the choice each factory call was asked for
    std::vector<size_t> started_frames;       // frames per buffer of every successful start
    FakeSink* current = nullptr;
    bool aaudio_fails = false, opensl_fails = false;
    int aaudio_session = 77;
};

class LoggedSink : public FakeSink {
public:
    LoggedSink(SinkLog* l, int kind) : log_(l), kind_(kind) {}
    ~LoggedSink() override { if (log_->current == this) log_->current = nullptr; }
    const char* name() const override { return kind_ == kSoundAAudio ? "AAudio" : "OpenSL ES"; }
    bool start(const AudioConfig& c, RenderFn r, std::string& error) override
    {
        if ((kind_ == kSoundAAudio && log_->aaudio_fails) || (kind_ == kSoundOpenSles && log_->opensl_fails)) {
            ++start_calls;
            error = std::string(name()) + " refused.";
            return false;
        }
        session = kind_ == kSoundAAudio ? log_->aaudio_session : 0;
        if (!FakeSink::start(c, r, error)) return false;
        log_->current = this;
        log_->started_frames.push_back(c.frames_per_buffer);
        return true;
    }
    int callback_frames() const override { return static_cast<int>(config.frames_per_buffer); }
    int queue_frames() const override { return static_cast<int>(config.frames_per_buffer) * config.buffer_count; }
private:
    SinkLog* log_;
    int kind_;
};
}

// AAudio opened a new stream by itself (another device): the figures shown are the new stream's
class MovedSink : public FakeSink {
public:
    std::atomic<int> rate{48000}, queue{768};
    std::atomic<bool> fast{true}, lost{false};
    int stream_rate() const override { return rate; }
    int queue_frames() const override { return queue; }
    int callback_frames() const override { return queue / 4; }
    bool low_latency() const override { return fast; }
    int effects_granted() const override { return fast ? kEffectsNo : kEffectsYes; }
    bool stream_lost() const override { return lost; }
};
static void test_output_figures_after_reopen()
{
    MovedSink* sink = nullptr;
    SonivoxRouteTarget target([&sink](int, int* resolved) { if (resolved) *resolved = kSoundAAudio; sink = new MovedSink(); return std::unique_ptr<AudioSink>(sink); });
    std::string error;
    CHECK(target.open(0, error));
    SonivoxRouteTarget::OutputInfo i = target.output_info();
    CHECK(i.stream_rate == 48000 && i.queue_frames == 768 && i.low_latency && i.effects_granted == kEffectsNo);
    const double before = target.queue_latency_ms();
    sink->lost = true; sink->rate = 44100; sink->queue = 0; sink->fast = false;
    i = target.output_info();
    CHECK(i.stream_rate == 48000 && i.queue_frames == 768 && i.low_latency);   // no stream now: the last figures stay
    sink->queue = 4096; sink->lost = false;
    i = target.output_info();
    CHECK(i.stream_rate == 44100 && i.queue_frames == 4096 && i.callback_frames == 1024 && !i.low_latency && i.effects_granted == kEffectsYes);
    CHECK(before > 0 && std::abs(target.queue_latency_ms() / before - 4096.0 / 768) < 0.001);   // the delay shown follows too
    target.close();
}

static void test_sound_output_and_buffer()
{
    SynthSettings s;
    s.set_buffer_scale(0); CHECK(s.buffer_scale == 1);
    s.set_buffer_scale(2); CHECK(s.buffer_scale == 2);
    s.set_buffer_scale(3); CHECK(s.buffer_scale == 4);
    s.set_buffer_scale(99); CHECK(s.buffer_scale == 4);
    s.set_sound_output(9); CHECK(s.sound_output == 2);
    s.set_sound_output(-3); CHECK(s.sound_output == 0);
    s.set_sound_output(1);
    s.reset();
    CHECK(s.buffer_scale == 1 && s.sound_output == 0);

    SinkLog log;
    SonivoxRouteTarget::SinkFactory factory = [&log](int choice, int* resolved) {
        log.choices.push_back(choice);
        const int kind = choice == kSoundAAudio ? kSoundAAudio : kSoundOpenSles;   // Automatic = OpenSL ES in this test
        if (resolved) *resolved = kind;
        return std::unique_ptr<AudioSink>(new LoggedSink(&log, kind));
    };
    SonivoxRouteTarget target(factory);
    target.synth().set_timed_events(false);   // (these tests pull audio faster than real time; see Rig)
    std::string error;
    auto send = [&target](std::initializer_list<uint8_t> bytes) {
        std::vector<uint8_t> v(bytes);
        std::string e;
        target.write(v.data(), v.size(), e);
    };
    auto pump = [&log](size_t frames) { return log.current ? log.current->pump(frames) : std::vector<int16_t>(frames * 2, 0); };

    // Defaults: Automatic, Normal buffer.
    CHECK(sonivox_route_session_id() == 0);
    CHECK(target.open(0, error));
    CHECK(log.choices.size() == 1 && log.choices[0] == kSoundAutomatic);
    CHECK(log.started_frames.size() == 1 && log.started_frames[0] == 256);
    SonivoxRouteTarget::OutputInfo info = target.output_info();
    CHECK(info.kind == kSoundOpenSles && info.buffer_scale == 1 && info.requested == kSoundAutomatic && info.note.empty());
    CHECK(info.callback_frames == 256 && info.queue_frames == 768 && info.session_id == 0);
    CHECK(target.queue_latency_ms() > 34.0 && target.queue_latency_ms() < 36.0);
    CHECK(sonivox_route_session_id() == 0);

    // A note sounds; nothing to do when the settings are unchanged (no restart).
    send({0xC0, 0});
    send({0x90, 60, 100});
    CHECK(peak(pump(2205)) > 500);
    CHECK(target.apply_output_settings(error));
    CHECK(log.started_frames.size() == 1);

    // Larger buffer while the note sounds: the output restarts with 512 frames, the note goes on (not reset), no stuck note afterwards.
    FakeSink* old_sink = log.current;
    target.synth().settings().set_buffer_scale(2);
    CHECK(target.apply_output_settings(error));
    CHECK(log.started_frames.size() == 2 && log.started_frames[1] == 512);
    CHECK(log.current != nullptr && log.current != old_sink);
    CHECK(target.audio_config().frames_per_buffer == 512);
    CHECK(target.queue_latency_ms() > 69.0 && target.queue_latency_ms() < 70.5);
    CHECK(target.output_info().buffer_scale == 2);
    CHECK(target.synth().stats().voices >= 1);
    CHECK(peak(pump(2205)) > 100);                  // the same note is still sounding after the restart
    send({0x80, 60, 0});
    pump(44100);                                     // 2 seconds
    CHECK(peak(pump(2205)) == 0);                    // and it ends: nothing stuck
    std::printf("  restart for Larger buffer: 256 -> 512 frames, note kept and ended (%llu render calls so far)\n",
        static_cast<unsigned long long>(target.synth().stats().render_calls));

    // AAudio chosen: it has a session id for equalizer apps.
    target.synth().settings().set_sound_output(kSoundAAudio);
    CHECK(target.apply_output_settings(error));
    info = target.output_info();
    CHECK(info.kind == kSoundAAudio && info.requested == kSoundAAudio && info.note.empty() && info.session_id == 77);
    CHECK(sonivox_route_session_id() == 77);
    CHECK(strcmp(info.name, "AAudio") == 0);

    // AAudio refuses to start at a restart: OpenSL ES takes over, with a plain note, and sound keeps coming out.
    log.aaudio_fails = true;
    target.synth().settings().set_buffer_scale(4);
    CHECK(target.apply_output_settings(error));
    info = target.output_info();
    CHECK(info.kind == kSoundOpenSles && info.requested == kSoundAAudio && info.session_id == 0);
    CHECK(info.note.find("AAudio could not be started") != std::string::npos && info.note.find("OpenSL ES is used") != std::string::npos);
    CHECK(log.started_frames.back() == 1024);
    send({0x90, 64, 100});
    CHECK(peak(pump(4410)) > 500);
    send({0x80, 64, 0});

    // Both refuse: apply says so in a plain sentence; the next open works again.
    log.opensl_fails = true;
    target.synth().settings().set_buffer_scale(1);
    CHECK(!target.apply_output_settings(error));
    CHECK(error.find("It is tried again by itself") != std::string::npos && error.find("OpenSL ES refused") != std::string::npos);
    log.aaudio_fails = log.opensl_fails = false;
    CHECK(target.apply_output_settings(error));
    CHECK(log.started_frames.back() == 256);
    target.close();
    CHECK(sonivox_route_session_id() == 0);
    CHECK(target.open(0, error));
    CHECK(target.output_info().buffer_scale == 1);   // opened with the settings now in force
    target.close();

    // A fixed (test) sink: the settings change nothing there, and apply does not fail.
    Rig r;
    CHECK(r.out->open(0).ok());
    r.target->synth().settings().set_buffer_scale(2);
    CHECK(r.target->apply_output_settings(error));
    r.out->close();
}

// ---- the "Mode" setting (with effects / no effects), its restart and the measurement variant words ---------------

// ---- the OpenSL ES gap count from the play position (playhead_gap_counter.h) ---------------------------------
// A simulated output: its mixer takes step_us of sound every step_us of its own clock (which may run fast or slow against the
// player's by `ppm`), except in the gaps given, where it takes nothing (the track ran dry). The player looks at the position
// every look_us plus a jitter of up to jitter_us (a fixed pseudo-random sequence). Returns the gaps counted.
struct GapSim {
    int64_t step_us = 20000;
    int64_t ppm = 0;
    int64_t look_us = 25000, jitter_us = 2000, look_min_us = 0;   // look_min_us > 0: looks at random spacing look_min_us..look_us
    int64_t start_us = 30000;                     // the first mixer step
    int64_t mixer_jitter_us = 0;                  // each mixer step comes up to this much late (a pseudo-random sequence)
    uint32_t seed = 12345;
    std::vector<std::pair<int64_t, int64_t>> gaps;   // [from, to) in microseconds: no sound taken
    long long run(int64_t length_us, long long* counted_at_looks = nullptr) const
    {
        PlayheadGapCounter c;
        uint32_t seed_now = seed, mix_seed = seed ^ 0x5a5a5a5au;
        int64_t pos_us = 0, next_step = start_us, t = 0;
        long long looks_true = 0;
        while (t < length_us) {
            seed_now = seed_now * 1664525u + 1013904223u;
            const int64_t r = static_cast<int64_t>(seed_now >> 8);
            t += look_min_us > 0 ? look_min_us + r % (look_us - look_min_us + 1) : look_us + (jitter_us > 0 ? r % (jitter_us + 1) : 0);
            for (;;) {
                mix_seed = mix_seed * 1103515245u + 12345u;
                const int64_t late = mixer_jitter_us > 0 ? static_cast<int64_t>(mix_seed >> 8) % (mixer_jitter_us + 1) : 0;
                if (next_step + late > t) break;   // (the next step is drawn again at the next look: jitter, not a drift)
                bool in_gap = false;
                for (size_t i = 0; i < gaps.size(); ++i) if (next_step >= gaps[i].first && next_step < gaps[i].second) in_gap = true;
                if (!in_gap) pos_us += step_us;
                next_step += step_us + step_us * ppm / 1000000;
            }
            if (c.observe(t, pos_us / 1000)) ++looks_true;
        }
        if (counted_at_looks) *counted_at_looks = looks_true;
        return c.gaps();
    }
};

static void test_playhead_gap_counter()
{
    const int64_t s = 1000000, min = 60 * s;
    {   // steady sound: no gap, whatever the mixer step, the look rhythm or a drift between the clocks
        GapSim g;
        CHECK(g.run(10 * min) == 0);
        g.step_us = 40000; CHECK(g.run(10 * min) == 0);
        g.step_us = 10000; CHECK(g.run(10 * min) == 0);
        g.step_us = 5000; CHECK(g.run(10 * min) == 0);
        g.step_us = 20000; g.ppm = 300; CHECK(g.run(10 * min) == 0);
        g.ppm = -300; CHECK(g.run(10 * min) == 0);
        g.ppm = 0; g.look_min_us = 3000; g.look_us = 60000; CHECK(g.run(10 * min) == 0);   // irregular looks (the screen looks too)
        g.step_us = 40000; CHECK(g.run(10 * min) == 0);
        g.look_min_us = 0; g.look_us = 20000; g.jitter_us = 0; g.step_us = 20000; CHECK(g.run(10 * min) == 0);   // looks in step with the mixer
        g.look_us = 21000; CHECK(g.run(10 * min) == 0);   // slowly sliding against it
        g.look_us = 23000; CHECK(g.run(10 * min) == 0);
        // an hour each with mixer steps up to 3 ms late, at the watchdog's rhythm (25 ms and a little) and with the screen's
        int false_gaps = 0;
        const int64_t looks[] = {25000, 25300, 26000, 27000};
        const int64_t steps[] = {10000, 20000, 40000};
        for (size_t a = 0; a < sizeof(looks) / sizeof(looks[0]); ++a)
            for (size_t b = 0; b < sizeof(steps) / sizeof(steps[0]); ++b) {
                GapSim h;
                h.look_us = looks[a]; h.jitter_us = 1500; h.step_us = steps[b]; h.mixer_jitter_us = 3000; h.seed = static_cast<uint32_t>(77 + a * 7 + b);
                false_gaps += static_cast<int>(h.run(60 * min));
            }
        GapSim h;
        h.look_min_us = 5000; h.look_us = 45000; h.mixer_jitter_us = 3000;
        false_gaps += static_cast<int>(h.run(60 * min));
        std::printf("  13 hours of steady sound: %d gaps counted\n", false_gaps);
        CHECK(false_gaps == 0);
    }
    {   // one missed mixer step (20 ms of silence) every 2 s: each counts once at most, and most are found
        GapSim g;
        for (int k = 0; k < 30; ++k) g.gaps.push_back(std::make_pair((2 + 2 * k) * s + 5000, (2 + 2 * k) * s + 25000));
        long long looks = 0;
        long long n = g.run(62 * s, &looks);
        std::printf("  30 single 20 ms gaps: %lld counted\n", n);
        CHECK(n >= 24 && n <= 30 && looks == n);
        g.step_us = 40000;   // a 40 ms mixer: one missed step is 40 ms
        g.gaps.clear();
        for (int k = 0; k < 30; ++k) g.gaps.push_back(std::make_pair((2 + 2 * k) * s + 5000, (2 + 2 * k) * s + 45000));
        n = g.run(62 * s);
        std::printf("  30 single 40 ms gaps of a 40 ms mixer: %lld counted\n", n);
        CHECK(n >= 24 && n <= 30);
        g.step_us = 20000;   // two missed steps (40 ms) of a 20 ms mixer: all found
        g.gaps.clear();
        for (int k = 0; k < 30; ++k) g.gaps.push_back(std::make_pair((2 + 2 * k) * s + 5000, (2 + 2 * k) * s + 45000));
        CHECK(g.run(62 * s) == 30);
    }
    {   // a long stand-still (1 s) counts once, also when the sound comes back; so does one of 0.16 s
        GapSim g;
        g.gaps.push_back(std::make_pair(3 * s, 4 * s));
        CHECK(g.run(10 * s) == 1);
        g.gaps.clear();
        g.gaps.push_back(std::make_pair(3 * s, 3 * s + 160000));
        CHECK(g.run(10 * s) == 1);
        g.gaps.push_back(std::make_pair(6 * s, 6 * s + 60000));   // and a 60 ms one later: 2
        CHECK(g.run(10 * s) == 2);
    }
    {   // stutter (every other mixer step missed for 2 s, as under a heavy overload): counted, at most one per window
        GapSim g;
        for (int64_t t = 3 * s; t < 5 * s; t += 40000) g.gaps.push_back(std::make_pair(t, t + 20000));
        const long long n = g.run(10 * s);
        std::printf("  stutter of 50 gaps in 2 s: %lld counted\n", n);
        CHECK(n >= 5 && n <= 2 * s / PlayheadGapCounter::kWindowUs + 1);
    }
    {   // nothing while the output starts (the first 0.5 s after the position first moves)
        GapSim g;
        g.gaps.push_back(std::make_pair(200000, 260000));
        CHECK(g.run(5 * s) == 0);
    }
    {   // a position that goes back to 0 (the output started again) starts afresh and keeps the count
        PlayheadGapCounter c;
        int64_t t = 0, p = 0;
        for (int i = 0; i < 200; ++i) { t += 25000; p += 25; c.observe(t, p); }
        t += 25000; c.observe(t, p);   // a look without a move
        for (int i = 0; i < 8; ++i) { t += 25000; c.observe(t, p); }   // 225 ms standing still: one gap
        CHECK(c.gaps() == 1);
        CHECK(!c.observe(t + 25000, 0));
        p = 0;
        for (int i = 0; i < 200; ++i) { t += 25000; p += 25; CHECK(!c.observe(t, p)); }
        CHECK(c.gaps() == 1);
        c.reset();
        CHECK(c.gaps() == 0);
    }
    {   // the rise limit: 13 ms at least, three fifths of a longer mixer step
        PlayheadGapCounter c;
        CHECK(c.rise_limit_us() == PlayheadGapCounter::kRiseUs);
        int64_t t = 0, p = 0;
        for (int i = 0; i < 40; ++i) { t += 40000; p += 40; c.observe(t, p); }
        CHECK(c.rise_limit_us() == 24000);
    }
    // "Why the sound gapped": a slow block since the last look; for a sink that reports late, one within its delay before now
    CHECK(gap_from_slow_block(5, 4, 0, 1000, -1));
    CHECK(!gap_from_slow_block(5, 5, 0, 1000, 900));          // AAudio (delay 0): only since the last look
    CHECK(gap_from_slow_block(5, 5, 500, 1000, 600));         // OpenSL ES: a slow block 400 ms before the gap was seen
    CHECK(!gap_from_slow_block(5, 5, 500, 1000, 400));        // 600 ms before: the output ran dry
    CHECK(!gap_from_slow_block(5, 5, 500, 1000, -1));         // no slow block since the start
}

// ---- what AAudio asks for (pure functions in audio_sink.h)
static void test_aaudio_plan()
{
    AudioConfig c;   // 22,050 Hz, 256 x 3 frames
    c.native_rate = true; c.effects = true;
    AAudioOpenPlan p = aaudio_open_plan(c);   // with effects: the synth's own rate (so never a fast track), a session, capacity = the queue
    CHECK(!p.native_rate && p.want_session && p.want_low_latency && p.capacity_frames == 768);
    CHECK(aaudio_keep_whole_capacity(c, false));      // normal track on the with-effects path: Android's whole queue
    CHECK(!aaudio_keep_whole_capacity(c, true));
    c.effects = false;
    p = aaudio_open_plan(c);                           // no effects: the phone's rate, no session, room for 96 kHz
    CHECK(p.native_rate && !p.want_session && p.want_low_latency && p.capacity_frames == 3343);
    CHECK(!aaudio_keep_whole_capacity(c, true));
    CHECK(!aaudio_keep_whole_capacity(c, false));      // P2-4: Android refused the fast path: still the chosen queue, not 2.2 times it
    CHECK(aaudio_queue_frames(c, 48000) == 1671);      // 35 ms at 48,000 Hz
    c.queue_ms = 16;
    CHECK(aaudio_queue_frames(c, 48000) == 768);
    c.queue_override = 500;
    CHECK(aaudio_queue_frames(c, 48000) == 500 && !aaudio_keep_whole_capacity(c, false));
    c.queue_override = 0; c.effects = true; c.native_rate = false;
    CHECK(aaudio_keep_whole_capacity(c, false));
    c.variant = kVariantNoPerformanceMode; c.native_rate = true;
    p = aaudio_open_plan(c);
    CHECK(p.native_rate && p.want_session && !p.want_low_latency);
    c.variant = kVariantNoSession; p = aaudio_open_plan(c);
    CHECK(!p.want_session && p.want_low_latency);
    CHECK(aaudio_effects_granted(true, 0, true) == kEffectsNo && aaudio_effects_granted(false, 1, true) == kEffectsNo);
    CHECK(aaudio_effects_granted(false, 0, true) == kEffectsYes && aaudio_effects_granted(false, -1, false) == kEffectsUnknown);
}

static void test_output_mode()
{
    SynthSettings s;
    CHECK(s.output_mode == 0);
    s.set_output_mode(1); CHECK(s.output_mode == 1);
    s.set_output_mode(2); CHECK(s.output_mode == 2);
    s.set_output_mode(7); CHECK(s.output_mode == 2);
    s.set_output_mode(-4); CHECK(s.output_mode == 0);
    s.set_output_mode(1);
    s.reset();
    CHECK(s.output_mode == 0);

    CHECK(parse_sink_variant(nullptr) == kVariantFromSetting);
    CHECK(parse_sink_variant("") == kVariantFromSetting);
    CHECK(parse_sink_variant("latency") == kVariantLatency);
    CHECK(parse_sink_variant("latency-effects\n") == kVariantLatencyEffects);
    CHECK(parse_sink_variant("session") == kVariantSession);
    CHECK(parse_sink_variant("no-session") == kVariantNoSession);
    CHECK(parse_sink_variant("no-session-exclusive") == kVariantNoSessionExclusive);
    CHECK(parse_sink_variant("none\r\n") == kVariantNoPerformanceMode);
    CHECK(parse_sink_variant("rate=native queue=300 no-session") == kVariantNoSession);   // other words of the file do not hide it
    CHECK(parse_sink_variant("rate=native sessions") == kVariantFromSetting);              // whole words only
    CHECK(strcmp(sink_variant_name(kVariantNoSessionExclusive), "no-session-exclusive") == 0 && strcmp(sink_variant_name(0), "setting") == 0);

    SinkLog log;
    SonivoxRouteTarget::SinkFactory factory = [&log](int choice, int* resolved) {
        const int kind = choice == kSoundOpenSles ? kSoundOpenSles : kSoundAAudio;
        if (resolved) *resolved = kind;
        return std::unique_ptr<AudioSink>(new LoggedSink(&log, kind));
    };
    SonivoxRouteTarget target(factory);
    target.synth().set_timed_events(false);
    std::string error;
    // The default (0) is with effects on both outputs (decided 2026-11-17).
    target.synth().settings().set_sound_output(kSoundAAudio);
    CHECK(target.open(0, error));
    CHECK(log.current && log.current->config.effects && target.output_info().effects && target.output_info().output_mode == 0);
    CHECK(target.apply_output_settings(error) && log.started_frames.size() == 1);   // nothing changed: no restart
    // Changing only the mode restarts the output, with the new request, on the same sink kind.
    target.synth().settings().set_output_mode(2);
    CHECK(target.apply_output_settings(error));
    CHECK(log.started_frames.size() == 2 && log.current && !log.current->config.effects);
    CHECK(target.output_info().kind == kSoundAAudio && !target.output_info().effects && target.output_info().output_mode == 2);
    CHECK(target.apply_output_settings(error) && log.started_frames.size() == 2);   // the same again: no restart
    target.synth().settings().set_output_mode(1);
    CHECK(target.apply_output_settings(error) && log.started_frames.size() == 3 && log.current->config.effects);
    // OpenSL ES: the default is with effects too (decided 2026-11-17); mode 2 turns them off.
    target.synth().settings().set_output_mode(0);
    target.synth().settings().set_sound_output(kSoundOpenSles);
    CHECK(target.apply_output_settings(error) && log.current && log.current->config.effects && target.output_info().kind == kSoundOpenSles);
    target.synth().settings().set_output_mode(2);
    CHECK(target.apply_output_settings(error) && log.current && !log.current->config.effects && !target.output_info().effects);
    target.synth().settings().set_output_mode(1);
    CHECK(target.apply_output_settings(error) && log.current && log.current->config.effects && target.output_info().effects);
    CHECK(log.current->config.variant == kVariantFromSetting);
    // AAudio refuses: OpenSL ES takes over and the request is resolved for OpenSL ES (mode 0: with effects; mode 2: without).
    target.synth().settings().set_output_mode(0);
    target.synth().settings().set_sound_output(kSoundAAudio);
    log.aaudio_fails = true;
    CHECK(target.apply_output_settings(error));
    CHECK(target.output_info().kind == kSoundOpenSles && log.current->config.effects);
    target.synth().settings().set_output_mode(2);
    CHECK(target.apply_output_settings(error));
    CHECK(target.output_info().kind == kSoundOpenSles && !log.current->config.effects);
    log.aaudio_fails = false;
    target.close();
}

// ---- synth settings (volume, voice limit, reverb) ---------------------------------------------------------------------

static double energy(const std::vector<int16_t>& samples, size_t from = 0)
{
    double e = 0;
    for (size_t i = from; i < samples.size(); ++i) e += static_cast<double>(samples[i]) * samples[i];
    return e;
}

// One sustained note (piano), half a second of sound; returns its peak. `configure` runs before the synth opens.
template <class F>
static int peak_of_note(F configure)
{
    Rig r;
    configure(r.target->synth().settings());
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 0));
    r.out->send_short(pack(0x90, 60, 100));
    r.sink->pump(2205);
    const int p = peak(r.sink->pump(kHalfSecond));
    r.out->close();
    return p;
}

static void test_settings_clamp_and_reset()
{
    SynthSettings s;
    s.set_volume_percent(-5);
    CHECK(s.volume_percent == 0);
    s.set_volume_percent(900);
    CHECK(s.volume_percent == SynthSettings::kVolumeMax);
    s.set_voice_limit(0);
    CHECK(s.voice_limit == 1);
    s.set_reverb_preset(9);
    CHECK(s.reverb_preset == SynthSettings::kPresetCount - 1);
    s.set_reverb_amount(400);
    CHECK(s.reverb_amount == 100);
    const uint32_t before = s.version;
    s.set_reverb_on(true);
    CHECK(s.version != before && s.reverb_on);
    CHECK(s.keep_block_on_time == output::kKeepBlockOnTimeDefault);   // "Keep each audio block on time" starts at the default, and Reset puts it back
    s.set_keep_block_on_time(!output::kKeepBlockOnTimeDefault);
    CHECK(s.keep_block_on_time != output::kKeepBlockOnTimeDefault);
    CHECK(SonivoxSynth::wait_floor_choice(0) == 1 && SonivoxSynth::wait_floor_choice(3) == 4 && SonivoxSynth::wait_floor_choice(99) == 8);
    s.reset();
    CHECK(s.keep_block_on_time == output::kKeepBlockOnTimeDefault);
    CHECK(s.voice_limit == SynthSettings::kDefaultVoices && SynthSettings::kDefaultVoices == 512);
    CHECK(s.volume_percent == 100 && !s.reverb_on && s.reverb_preset == 1 && s.reverb_amount == 85);
    CHECK(SonivoxSynth::max_voices() >= 64);   // the build maximum (65535 in the Android build since an earlier change); the synth still opens at 64
    std::printf("  build maximum of voices: %d (default at open: %d)\n", SonivoxSynth::max_voices(), SynthSettings::kDefaultVoices);
    CHECK(&global_synth_settings() == &global_synth_settings());
}

static void test_volume()
{
    const int p100 = peak_of_note([](SynthSettings&) {});
    const int p50 = peak_of_note([](SynthSettings& s) { s.set_volume_percent(50); });
    const int p10 = peak_of_note([](SynthSettings& s) { s.set_volume_percent(10); });
    const int p0 = peak_of_note([](SynthSettings& s) { s.set_volume_percent(0); });
    const int p200 = peak_of_note([](SynthSettings& s) { s.set_volume_percent(200); });
    std::printf("  note peak by volume: 0%%=%d 10%%=%d 50%%=%d 100%%=%d 200%%=%d\n", p0, p10, p50, p100, p200);
    CHECK(p100 > 500);
    CHECK(p0 == 0);                 // set before the synth opened: applies on open
    CHECK(p10 > 0 && p10 < p50);
    CHECK(p50 < p100);
    CHECK(p50 > p100 * 4 / 10 && p50 < p100 * 6 / 10);   // about half
    CHECK(p200 > p100);
    // Live: a sustained note, then the slider goes to 0 and back while the audio runs.
    Rig r;
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 48));   // strings: sustained
    r.out->send_short(pack(0x90, 60, 100));
    r.sink->pump(2205);
    CHECK(peak(r.sink->pump(2205)) > 500);
    r.target->synth().settings().set_volume_percent(0);
    r.sink->pump(512);                       // the render thread picks it up and ramps down within one buffer
    CHECK(peak(r.sink->pump(2205)) == 0);
    r.target->synth().settings().set_volume_percent(100);
    r.sink->pump(512);
    CHECK(peak(r.sink->pump(2205)) > 500);
    CHECK(r.target->synth().stats().render_errors == 0);
    // The ramp: right after a drop to 0 the first buffer fades, it does not cut at once.
    r.target->synth().settings().set_volume_percent(0);
    std::vector<int16_t> fade = r.sink->pump(256);
    CHECK(fade[0] != 0 || fade[1] != 0 || fade[2] != 0 || fade[3] != 0);
    CHECK(fade[2 * 255] == 0 && fade[2 * 255 + 1] == 0);
    // The setting survives close and open (it belongs to the settings object, not to the Sonivox instance).
    r.out->close();
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0x90, 60, 100));
    CHECK(peak(r.sink->pump(kHalfSecond)) == 0);
    r.out->close();
}

static void test_voice_limit()
{
    // A six-note chord on a sustained sound.
    struct Result { uint32_t voices; int peak; };
    auto chord = [](int limit) {
        Rig r;
        if (limit > 0) r.target->synth().settings().set_voice_limit(limit);
        CHECK(r.out->open(0).ok());
        r.out->send_short(pack(0xC0, 0, 48));
        const int notes[6] = {48, 52, 55, 60, 64, 67};
        for (int n : notes) r.out->send_short(pack(0x90, n, 100));
        r.sink->pump(2205);
        Result res;
        res.peak = peak(r.sink->pump(kHalfSecond));
        res.voices = r.target->synth().stats().voices;
        CHECK(r.target->synth().stats().render_errors == 0);
        r.out->close();
        return res;
    };
    const Result all = chord(0);
    const Result one = chord(1);
    const Result two = chord(2);
    const Result huge = chord(100000);   // above the build maximum: clamped, no error
    std::printf("  chord: all=%u voices (peak %d), limit 1=%u (peak %d), limit 2=%u (peak %d), limit 100000=%u\n",
        all.voices, all.peak, one.voices, one.peak, two.voices, two.peak, huge.voices);
    CHECK(all.voices >= 6);
    CHECK(one.voices == 1);
    CHECK(two.voices == 2);
    CHECK(huge.voices >= 6);
    CHECK(one.peak > 0 && one.peak < all.peak);
    // Live: lowering the limit while the chord sounds cuts the voices at once; raising it again allows new notes.
    Rig r;
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 48));
    const int notes[6] = {48, 52, 55, 60, 64, 67};
    for (int n : notes) r.out->send_short(pack(0x90, n, 100));
    r.sink->pump(2205);
    CHECK(r.target->synth().stats().voices >= 6);
    r.target->synth().settings().set_voice_limit(2);
    r.sink->pump(2205);                      // the extra voices fade out (a few milliseconds) and are freed
    CHECK(r.target->synth().stats().voices <= 2);
    r.target->synth().settings().set_voice_limit(64);
    r.out->send_short(pack(0x90, 72, 100));
    r.out->send_short(pack(0x90, 76, 100));
    r.out->send_short(pack(0x90, 79, 100));
    r.sink->pump(2205);
    CHECK(r.target->synth().stats().voices >= 4);
    r.out->close();
}

// (review P2-4): lowering the voice limit while thousands of voices sound mutes the extra voices in a few passes instead of
// one full scan per muted voice. The same voices are muted as before: the audio after lowering the limit to 1,000 and then to 64 is
// bit for bit the audio of the library before the change (kExpectedHash was printed by the earlier one-voice-at-a-time loop, on the
// unchanged tip of 11-19). The time of the call that lowers the limit is printed (it was about 14 to 50 ms on the PC at 2,700 voices).
// the user chose (11-20, "B") that lowering the limit cuts the OLDEST voices; the earlier loop cut the newest. The
// hash below is now the output of the oldest-first choice (0x1e7ad283 was the newest-first one); it pins that choice from here on,
// and test_lowering_voice_limit_cuts_the_oldest checks which voices remain.
static void test_lowering_voice_limit_mutes_the_same_voices()
{
    const uint32_t kExpectedHash = 0x7dc87f95u;   // the oldest-first output (see above)
    SonivoxSynth synth;
    synth.settings().set_limiter_on(false);   // the hash is of the plain (limiter off) sound
    synth.settings().set_same_key_limit(2);   // DD-648: the hash was recorded with 2 voices per key, the starting value then
    synth.set_timed_events(false);
    synth.set_handover_time_limit(false);
    synth.settings().set_voice_limit(SonivoxSynth::max_voices());
    synth.settings().set_evbuf_size(100000);
    synth.settings().set_evbuf_when_full(1);
    synth.settings().set_queue_messages(100000);
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(128 * 2);
    for (int ch = 0; ch < 16; ++ch) if (ch != 9) { const uint8_t pc[2] = {static_cast<uint8_t>(0xC0 | ch), 19}; synth.push(pc, 2); }   // church organ: notes sustain
    synth.render(out.data(), 128);
    int sent = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int ch = 0; ch < 16; ++ch) {
            if (ch == 9) continue;
            for (int key = 0; key < 128; ++key) { const uint8_t m[3] = {static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(key), static_cast<uint8_t>(60 + (key + pass * 7) % 60)}; synth.push(m, 3); ++sent; }
            synth.render(out.data(), 128);
        }
    for (int k = 0; k < 4; ++k) synth.render(out.data(), 128);
    const uint32_t before = synth.stats().voices;
    uint32_t hash = 2166136261u;
    auto take = [&]() { for (int16_t v : out) { hash ^= static_cast<uint16_t>(v); hash *= 16777619u; } };
    const int limits[2] = {1000, 64};
    double call_ms[2] = {0, 0};
    uint32_t after[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
        synth.settings().set_voice_limit(limits[i]);
        const auto t0 = std::chrono::steady_clock::now();
        synth.render(out.data(), 128);
        call_ms[i] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        take();
        for (int k = 0; k < 4; ++k) { synth.render(out.data(), 128); take(); }
        after[i] = synth.stats().voices;
    }
    std::printf("  lowering the voice limit: %u voices sounding (%d note-ons); to 1,000: the call took %.2f ms, %u voices after; to 64: %.2f ms, %u after; audio hash %08x\n",
                before, sent, call_ms[0], after[0], call_ms[1], after[1], hash);
    CHECK(before > 2000);
    CHECK(after[0] <= 1000 && after[1] <= 64);
    CHECK(synth.stats().render_errors == 0);
    CHECK(hash == kExpectedHash);   // the same voices muted as by the earlier loop
    synth.shutdown();
}

// raising the voice limit while playing grows the voice tables on the worker thread, not the render thread,
// and the sound is the same as when the room was there from the start. A opens at limit 16 (room 64) and B at 4096 (room 8192), then B
// is set to 16 before its first block, so both play at 16 with different room. Mid-song both go to 4096 and 1,200 more organ notes
// start at once: A's notes past its room grow it on the render thread (as before) until the worker's room for 8192 is adopted; B
// needs nothing. Every block of A must equal B's, sample for sample, before and after; A's room must reach 8192 through the worker.
static void test_raising_voice_limit_grows_room_off_the_render_thread()
{
    auto setup = [](SonivoxSynth& s, int open_limit) {
        s.settings().set_limiter_on(false);
        s.set_timed_events(false);
        s.set_handover_time_limit(false);
        s.settings().set_voice_limit(open_limit);
        s.settings().set_evbuf_size(100000);
        s.settings().set_evbuf_when_full(1);
        s.settings().set_queue_messages(100000);
        std::string error;
        CHECK(s.init(error));
    };
    SonivoxSynth a, b;
    setup(a, 16);
    setup(b, 4096);
    const int room_a0 = a.voice_room_for_test(), room_b0 = b.voice_room_for_test();
    b.settings().set_voice_limit(16);
    std::vector<int16_t> oa(128 * 2), ob(128 * 2);
    int blocks = 0, differ = 0;
    auto both = [&](const uint8_t* m, int n) { a.push(m, n); b.push(m, n); };
    auto block = [&]() {
        a.render(oa.data(), 128); b.render(ob.data(), 128); ++blocks;
        if (oa != ob) ++differ;
    };
    for (int ch = 0; ch < 16; ++ch) if (ch != 9) { const uint8_t pc[2] = {static_cast<uint8_t>(0xC0 | ch), 19}; both(pc, 2); }
    block();
    for (int ch = 0; ch < 16; ++ch) {
        if (ch == 9) continue;
        for (int key = 30; key < 50; ++key) { const uint8_t m[3] = {static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(key), 90}; both(m, 3); }
        block();
    }
    a.settings().set_voice_limit(4096);
    b.settings().set_voice_limit(4096);
    for (int ch = 0; ch < 16; ++ch) {
        if (ch == 9) continue;
        for (int key = 20; key < 100; ++key) { const uint8_t m[3] = {static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(key), static_cast<uint8_t>(40 + key % 80)}; both(m, 3); }
    }
    int room_a_early = 0;
    for (int k = 0; k < 400; ++k) {
        block();
        if (k == 0) room_a_early = a.voice_room_for_test();
        if (a.voice_rooms_adopted_for_test() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));   // time for the worker (output does not depend on it)
    }
    for (int ch = 0; ch < 16; ++ch) if (ch != 9) { const uint8_t off[3] = {static_cast<uint8_t>(0xB0 | ch), 123, 0}; both(off, 3); }
    for (int k = 0; k < 50; ++k) block();
    const int room_a = a.voice_room_for_test(), room_b = b.voice_room_for_test();
    std::printf("  raising the voice limit mid-song: room at open %d and %d; after the raise A %d (first block) -> %d, B %d; rooms adopted A %u, B %u; voices %u; %d blocks, %d differ\n",
                room_a0, room_b0, room_a_early, room_a, room_b, a.voice_rooms_adopted_for_test(), b.voice_rooms_adopted_for_test(), a.stats().voices, blocks, differ);
    CHECK(room_a0 == 64 && room_b0 == 8192);
    CHECK(room_a >= 8192 && room_b == 8192);
    CHECK(a.voice_rooms_adopted_for_test() >= 1 && b.voice_rooms_adopted_for_test() == 0);
    CHECK(differ == 0);
    CHECK(a.stats().render_errors == 0 && b.stats().render_errors == 0);
    a.shutdown();
    b.shutdown();
}

// (project decision of 11-20): lowering the voice limit while notes sound cuts the OLDEST voices. 120 organ notes
// (they sustain) start one after another on keys 0 to 119 after 70,000 earlier notes (more than the 65,536 after which Sonivox's own
// 16-bit note age repeats); 88 of them sound (keys 21 to 108); the limit goes down to 40. If the 40 newest remain, the note-offs of
// keys 69 to 108 leave silence; if the
// oldest had remained they would keep sounding. Then every note-off and a raised limit: nothing stuck, new notes play.
static void test_lowering_voice_limit_cuts_the_oldest()
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    synth.set_handover_time_limit(false);
    synth.settings().set_voice_limit(SonivoxSynth::max_voices());
    synth.settings().set_evbuf_size(100000);
    synth.settings().set_evbuf_when_full(1);
    synth.settings().set_queue_messages(100000);
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(128 * 2);
    auto send = [&](uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] = {a, b, c}; synth.push(m, 3); };
    auto settle = [&](int blocks) { for (int k = 0; k < blocks; ++k) synth.render(out.data(), 128); };
    for (int pre = 0; pre < 70; ++pre) {   // 70,000 short notes on channel 2 (piano), 1,000 per block
        for (int n = 0; n < 1000; ++n) { send(0x92, static_cast<uint8_t>(n % 128), 80); send(0x82, static_cast<uint8_t>(n % 128), 0); }
        settle(1);
    }
    settle(400);   // about 2.3 s: every release ends
    CHECK(synth.stats().voices == 0);
    const uint8_t pc[2] = {0xC0, 19};   // church organ on channel 1: held notes do not fade
    synth.push(pc, 2);
    settle(1);
    // The built-in organ sounds on keys 21 to 108 (the piano's range), one voice per note; keys 0 to 20 and 109 to 119 start none.
    for (int key = 0; key < 120; ++key) { send(0x90, static_cast<uint8_t>(key), 90); if (key % 10 == 9) settle(1); }
    settle(4);
    const uint32_t started = synth.stats().voices;
    CHECK(started == 88);
    synth.settings().set_voice_limit(40);
    settle(20);
    CHECK(synth.stats().voices == 40);
    send(0x80, 68, 0);   // the newest note that was cut: its note-off changes nothing
    settle(300);
    CHECK(synth.stats().voices == 40);
    for (int key = 69; key <= 108; ++key) send(0x80, static_cast<uint8_t>(key), 0);   // the 40 newest
    settle(1500);   // about 8.7 s: the organ's longest release ends
    const uint32_t left_after_newest_off = synth.stats().voices;
    std::printf("  lowering the voice limit to 40 with %u organ notes sounding: voices left after the note-offs of the 40 newest: %u (0 = the oldest were cut)\n",
                started, left_after_newest_off);
    CHECK(left_after_newest_off == 0);
    for (int key = 0; key < 120; ++key) send(0x80, static_cast<uint8_t>(key), 0);
    synth.settings().set_voice_limit(64);
    settle(400);
    CHECK(synth.stats().voices == 0);   // no stuck note
    send(0x90, 60, 100); send(0x90, 64, 100);
    settle(4);
    CHECK(synth.stats().voices == 2);
    CHECK(synth.stats().render_errors == 0);
    synth.shutdown();
}

// (project decision): while every voice is busy and the synth is behind (forced here), the voice to cut is the
// one that started longest ago among the released ones, else the longest-held one, taken from a queue. Checks with the rule forced
// on: the count stays at the limit, every cut is counted, nothing sticks, and a released voice is the one that goes first.
static void test_cheaper_voice_to_cut_while_behind()
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    synth.set_handover_time_limit(false);
    synth.set_behind_for_test(1);
    synth.settings().set_voice_limit(16);
    synth.settings().set_evbuf_size(100000);
    synth.settings().set_evbuf_when_full(1);
    synth.settings().set_queue_messages(100000);
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(128 * 2);
    auto send = [&](uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] = {a, b, c}; synth.push(m, 3); };
    auto settle = [&](int blocks) { for (int k = 0; k < blocks; ++k) synth.render(out.data(), 128); };
    const uint8_t pc[2] = {0xC0, 19};   // church organ: held notes do not fade
    synth.push(pc, 2);
    settle(1);
    for (int key = 30; key < 46; ++key) { send(0x90, static_cast<uint8_t>(key), 90); settle(1); }   // 16 held voices, key 30 the oldest
    settle(4);
    CHECK(synth.stats().voices == 16);
    const uint64_t stolen0 = synth.stats().notes_stolen;
    send(0x80, 40, 0);   // a released voice that is NOT the oldest
    settle(1);
    send(0x90, 70, 90);   // all busy: the released voice (key 40) must be the one cut, so keys 30 to 39 and 41 to 45 stay held
    settle(4);
    CHECK(synth.stats().voices == 16);
    CHECK(synth.stats().notes_stolen == stolen0 + 1);
    for (int key = 30; key < 46; ++key) if (key != 40) send(0x80, static_cast<uint8_t>(key), 0);
    settle(2);
    // 15 voices were released (key 40's voice had been cut for key 70): only the note 70 still holds a voice that has not been released
    send(0x80, 70, 0);
    settle(1500);   // the organ's longest release ends
    CHECK(synth.stats().voices == 0);
    // many cuts in a row: still the limit, no errors, no stuck note
    for (int n = 0; n < 3000; ++n) { send(0x90, static_cast<uint8_t>(30 + n % 70), 80); if (n % 3 == 0) send(0x80, static_cast<uint8_t>(30 + (n * 7) % 70), 0); if (n % 50 == 49) settle(1); }
    settle(4);
    CHECK(synth.stats().voices <= 16);
    for (int key = 0; key < 128; ++key) { send(0x80, static_cast<uint8_t>(key), 0); send(0x81, static_cast<uint8_t>(key), 0); }
    settle(1500);
    CHECK(synth.stats().voices == 0);
    CHECK(synth.stats().render_errors == 0);
    synth.shutdown();
}

// project decision): "Cheaper voice cutting when behind" is on by default (and after
// reset()); off, the synth is never told it is behind, so the voices cut are Sonivox's own choice. The same burst is rendered three
// times with every voice busy: behind forced and the setting on (the cheaper rule), behind forced but the setting off, and never behind
// (the old rule). Off must give exactly the old rule's audio, and the cheaper rule must sound different (so the check means something).
static void test_cheap_steal_setting_off_is_the_old_rule()
{
    {
        android::SynthSettings s;
        CHECK(s.cheap_steal_when_behind.load());
        s.set_cheap_steal_when_behind(false);
        CHECK(!s.cheap_steal_when_behind.load());
        s.reset();
        CHECK(s.cheap_steal_when_behind.load());
    }
    // rule 0 "Least audible" (the default) keeps its own choice while behind and only cuts fewer voices a block, so the
    // cheaper choice is looked at with rule 1; that the setting off is the old rule holds for both.
    for (int rule = 0; rule < 2; ++rule) {
    auto run = [rule](int forced, bool setting) -> uint64_t {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        synth.set_handover_time_limit(false);
        synth.set_behind_for_test(forced);
        synth.settings().set_steal_rule(rule);
        synth.settings().set_cheap_steal_when_behind(setting);
        synth.settings().set_voice_limit(16);
        synth.settings().set_evbuf_size(100000);
        synth.settings().set_evbuf_when_full(1);
        synth.settings().set_queue_messages(100000);
        std::string error;
        CHECK(synth.init(error));
        std::vector<int16_t> out(128 * 2);
        uint64_t h = 1469598103934665603ULL;
        auto send = [&](uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] = {a, b, c}; synth.push(m, 3); };
        auto settle = [&](int blocks) {
            for (int k = 0; k < blocks; ++k) {
                synth.render(out.data(), 128);
                for (int16_t v : out) { h ^= static_cast<uint16_t>(v); h *= 1099511628211ULL; }
            }
        };
        const uint8_t pc[2] = {0xC0, 19};   // church organ: held notes do not fade
        synth.push(pc, 2);
        settle(1);
        for (int key = 30; key < 46; ++key) { send(0x90, static_cast<uint8_t>(key), 90); settle(1); }   // 16 held voices
        send(0x80, 40, 0);   // a released voice that is not the oldest
        settle(1);
        for (int n = 0; n < 600; ++n) { send(0x90, static_cast<uint8_t>(50 + n % 50), 80); if (n % 3 == 0) send(0x80, static_cast<uint8_t>(50 + (n * 7) % 50), 0); if (n % 20 == 19) settle(1); }
        settle(40);
        CHECK(synth.stats().render_errors == 0);
        synth.shutdown();
        return h;
    };
    const uint64_t cheap = run(1, true), off = run(1, false), old_rule = run(0, true);
    std::printf("  P19-FLAGS2, voice-cutting rule %d: audio hash behind %016llx, setting off %016llx, old rule %016llx\n", rule,
                static_cast<unsigned long long>(cheap), static_cast<unsigned long long>(off), static_cast<unsigned long long>(old_rule));
    CHECK(off == old_rule);
    if (rule == 1) CHECK(cheap != old_rule);
    }
}

// Sonivox's count of the voices in use was an 8-bit number, so with exactly 256 (or 512, 768 ...) voices sounding it read
// 0 and the checks that run only when other voices are in use were skipped for the next note: the rule "at most two voices of one
// key" (the key's oldest voice is cut) and the key groups. The count is now 16 bits wide. A note that arrives when exactly N voices
// sound, with two voices of its own key among them, must cut the oldest of those two, so the total stays N.
// Key number i of a run of distinct keys that the strings sound on: notes 24..103 on channels 0 to 8, 10, 11 (not the drum channel 9)
static uint32_t distinct_key_on(int i)
{
    int ch = i / 80;
    if (ch >= 9) ++ch;
    return pack(0x90 | ch, 24 + i % 80, 90);
}

static void test_voice_count_wraps_at_256()
{
    const int totals[] = {255, 256, 257, 512, 768};
    for (int total : totals) {
        Rig r(1 << 17);
        r.target->synth().settings().set_voice_limit(2000);
        r.target->synth().settings().set_same_key_limit(2);   // the rule under test (no limit is the starting value since DD-648)
        CHECK(r.out->open(0).ok());
        for (int ch = 0; ch < 16; ++ch) r.out->send_short(pack(0xC0 | ch, 48, 0));
        // total - 2 voices on distinct keys (never the drum channel 9), then two voices of one more key
        for (int i = 0; i < total - 2; ++i) r.out->send_short(distinct_key_on(i));
        r.out->send_short(pack(0x90 | 15, 60, 90));
        r.out->send_short(pack(0x90 | 15, 60, 91));
        r.sink->pump(4410);
        const uint32_t before = r.target->synth().stats().voices;
        r.out->send_short(pack(0x90 | 15, 60, 92));   // the third voice of that key: the oldest of the two must be cut
        r.sink->pump(4410);
        const uint32_t after = r.target->synth().stats().voices;
        std::printf("  %3d voices sounding, then a third voice of one key: %u before, %u after\n", total, before, after);
        CHECK(before == static_cast<uint32_t>(total));
        CHECK(after == static_cast<uint32_t>(total));
        CHECK(r.target->synth().stats().render_errors == 0);
        r.out->close();
    }
    // The shown voice limit holds at the values around the 8-bit boundary: many more notes than the limit never sound more voices.
    const int limits[] = {255, 256, 257, 511, 512, 513};
    for (int limit : limits) {
        Rig r(1 << 17);
        r.target->synth().settings().set_voice_limit(limit);
        CHECK(r.out->open(0).ok());
        for (int ch = 0; ch < 16; ++ch) r.out->send_short(pack(0xC0 | ch, 48, 0));
        for (int i = 0; i < limit + 300; ++i) r.out->send_short(distinct_key_on(i));
        r.sink->pump(4410);
        const uint32_t voices = r.target->synth().stats().voices;
        std::printf("  limit %3d, %d notes: %u voices\n", limit, limit + 300, voices);
        CHECK(voices <= static_cast<uint32_t>(limit) && voices + 8 >= static_cast<uint32_t>(limit));
        r.out->close();
    }
}

// The sound after a short chord was released: where reverb shows.
static std::vector<int16_t> release_tail(bool reverb, int preset, int amount)
{
    Rig r;
    SynthSettings& s = r.target->synth().settings();
    s.set_reverb_on(reverb);
    s.set_reverb_preset(preset);
    s.set_reverb_amount(amount);
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 0));
    r.out->send_short(pack(0x90, 60, 110));
    r.out->send_short(pack(0x90, 64, 110));
    r.out->send_short(pack(0x90, 67, 110));
    r.sink->pump(kHalfSecond);
    r.out->send_short(pack(0x80, 60, 0));
    r.out->send_short(pack(0x80, 64, 0));
    r.out->send_short(pack(0x80, 67, 0));
    r.sink->pump(SonivoxSynth::kSampleRate / 2);   // the note itself dies away
    std::vector<int16_t> tail = r.sink->pump(SonivoxSynth::kSampleRate);
    CHECK(r.target->synth().stats().render_errors == 0);
    r.out->close();
    return tail;
}

static void test_reverb()
{
    const std::vector<int16_t> dry = release_tail(false, 1, 100);
    const std::vector<int16_t> wet = release_tail(true, 1, 100);
    const std::vector<int16_t> wet_low = release_tail(true, 1, 20);
    const std::vector<int16_t> wet_zero = release_tail(true, 1, 0);
    const std::vector<int16_t> large = release_tail(true, 0, 100);
    const std::vector<int16_t> room = release_tail(true, 3, 100);
    const double e_dry = energy(dry), e_wet = energy(wet), e_low = energy(wet_low), e_large = energy(large), e_room = energy(room);
    std::printf("  tail energy (1 s after the chord died away): off=%.3g hall100=%.3g hall20=%.3g hall0=%.3g largehall100=%.3g room100=%.3g\n",
        e_dry, e_wet, e_low, energy(wet_zero), e_large, e_room);
    CHECK(e_wet > e_dry * 2 + 1000.0);          // reverb on: a clearly longer tail
    CHECK(wet != dry);
    CHECK(e_low > e_dry && e_low < e_wet);      // a smaller amount: in between
    CHECK(wet_zero == dry);                     // amount 0 = nothing added
    CHECK(large != wet && room != wet && large != room);   // the presets differ
    CHECK(e_large > e_room);                    // a large hall rings longer than a room
    // Live: switch the reverb on while a chord is released, and off again.
    Rig r;
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0x90, 60, 110));
    r.sink->pump(kHalfSecond);
    r.out->send_short(pack(0x80, 60, 0));
    r.sink->pump(SonivoxSynth::kSampleRate / 2);
    r.target->synth().settings().set_reverb_on(true);
    r.target->synth().settings().set_reverb_amount(100);
    r.sink->pump(1024);
    CHECK(r.target->synth().stats().render_errors == 0);
    r.target->synth().settings().set_reverb_on(false);
    r.sink->pump(1024);
    CHECK(r.target->synth().stats().render_errors == 0);
    r.out->close();
}

// ---- clipping and the volume headroom ---------------------------------------------------------------------------------------

struct ClipRun {
    uint64_t clipped_samples;
    uint32_t meter_peak;
    int audio_peak;
    int longest_flat;       // most consecutive samples (one channel) at the same level within 0.1 percent of the peak
};

// A loud six-note chord (velocity 127) on sustained strings, as in a dense passage; half a second after the attack.
static ClipRun clip_run(int percent)
{
    Rig r;
    r.target->synth().settings().set_volume_percent(percent);
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 48));
    const int notes[6] = {48, 52, 55, 60, 64, 67};
    for (int n : notes) r.out->send_short(pack(0x90, n, 127));
    r.sink->pump(2205);
    const SynthStats before = r.target->synth().stats();
    std::vector<int16_t> audio = r.sink->pump(kHalfSecond);
    const SynthStats after = r.target->synth().stats();
    ClipRun run;
    run.clipped_samples = after.clipped_samples - before.clipped_samples;
    run.meter_peak = after.peak;
    run.audio_peak = peak(audio);
    run.longest_flat = 0;
    int streak = 0;
    for (size_t i = 0; i < audio.size(); i += 2) {
        if (run.audio_peak > 0 && std::abs(static_cast<int>(audio[i])) * 1000 >= run.audio_peak * 999) ++streak; else streak = 0;
        run.longest_flat = std::max(run.longest_flat, streak);
    }
    CHECK(after.render_errors == 0);
    r.out->close();
    return run;
}

// The tap on CLIP: the clip level estimate, the volume it gives, clearing, and the statistics for the Synth statistics section.
// Plays a Standard MIDI File (ticks per quarter) through a Rig in 256-frame buffers like the phone's audio callback.
// Channel messages only (SysEx and meta other than tempo are skipped).
struct SmfEvent { uint64_t tick; uint32_t msg; };
static bool load_smf(const char* path, std::vector<SmfEvent>& ev, std::vector<std::pair<uint64_t, uint32_t>>& tempos, int& ppqn)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::vector<uint8_t> d;
    uint8_t buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    if (d.size() < 14 || std::memcmp(d.data(), "MThd", 4) != 0) return false;
    ppqn = (d[12] << 8) | d[13];
    size_t pos = 8 + ((d[4] << 24) | (d[5] << 16) | (d[6] << 8) | d[7]);
    while (pos + 8 <= d.size()) {
        const size_t len = (static_cast<size_t>(d[pos + 4]) << 24) | (d[pos + 5] << 16) | (d[pos + 6] << 8) | d[pos + 7];
        const size_t end = std::min(d.size(), pos + 8 + len);
        const bool track = std::memcmp(&d[pos], "MTrk", 4) == 0;
        size_t i = pos + 8;
        uint64_t tick = 0;
        unsigned status = 0;
        while (track && i < end) {
            uint32_t delta = 0;
            while (i < end) { const uint8_t b = d[i++]; delta = (delta << 7) | (b & 0x7F); if (!(b & 0x80)) break; }
            tick += delta;
            if (i >= end) break;
            if (d[i] & 0x80) status = d[i++];
            if (status == 0xFF) {
                const unsigned type = d[i++];
                uint32_t l = 0;
                while (i < end) { const uint8_t b = d[i++]; l = (l << 7) | (b & 0x7F); if (!(b & 0x80)) break; }
                if (type == 0x51 && l == 3 && i + 3 <= end) tempos.push_back({tick, static_cast<uint32_t>((d[i] << 16) | (d[i + 1] << 8) | d[i + 2])});
                i += l;
            } else if (status == 0xF0 || status == 0xF7) {
                uint32_t l = 0;
                while (i < end) { const uint8_t b = d[i++]; l = (l << 7) | (b & 0x7F); if (!(b & 0x80)) break; }
                i += l;
            } else {
                const unsigned hi = status & 0xF0;
                const int count = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
                if (i + count > end) break;
                ev.push_back({tick, pack(status, d[i], count == 2 ? d[i + 1] : 0)});
                i += count;
            }
        }
        pos = end;
    }
    std::stable_sort(ev.begin(), ev.end(), [](const SmfEvent& a, const SmfEvent& b) { return a.tick < b.tick; });
    std::stable_sort(tempos.begin(), tempos.end());
    return true;
}

struct SmfRun { bool loaded = false; double seconds = 0; SynthStats stats; int audio_peak = 0;
                   uint64_t limit_buffers = 0, limit_samples = 0; };   // buffers / samples at the 16-bit limits, counted from the audio

// velocity_div: every note-on velocity is divided by this (a quieter version of the same song).
static SmfRun play_smf(const char* path, double max_seconds, int velocity_div = 1, int volume = 100)
{
    SmfRun run;
    std::vector<SmfEvent> ev;
    std::vector<std::pair<uint64_t, uint32_t>> tempos;
    int ppqn = 480;
    if (!load_smf(path, ev, tempos, ppqn)) return run;
    run.loaded = true;
    Rig r;
    r.target->synth().settings().set_volume_percent(volume);
    if (!r.out->open(0).ok()) return run;
    double us = 0;
    uint64_t last_tick = 0;
    uint32_t tempo = 500000;
    size_t ti = 0, frames_done = 0;
    for (const SmfEvent& e : ev) {
        while (ti < tempos.size() && tempos[ti].first <= e.tick) {
            us += static_cast<double>(tempos[ti].first - last_tick) * tempo / ppqn;
            last_tick = tempos[ti].first;
            tempo = tempos[ti].second;
            ++ti;
        }
        const double t_us = us + static_cast<double>(e.tick - last_tick) * tempo / ppqn;
        if (t_us / 1e6 > max_seconds) break;
        const size_t target = static_cast<size_t>(t_us * SonivoxSynth::kSampleRate / 1e6);
        while (frames_done + 256 <= target) {
            std::vector<int16_t> a = r.sink->pump(256);
            run.audio_peak = std::max(run.audio_peak, peak(a));
            // What the counters should say, worked out from the audio itself (volume 100 percent: the fine gain is exactly 1).
            size_t at_limit = 0;
            for (int16_t v : a) if (v >= 32767 || v <= -32768) ++at_limit;
            if (at_limit) { ++run.limit_buffers; run.limit_samples += at_limit; }
            frames_done += 256;
        }
        uint32_t msg = e.msg;
        if (velocity_div > 1 && (msg & 0xF0) == 0x90 && ((msg >> 16) & 0x7F) != 0)
            msg = (msg & 0xFFFF) | (std::max(1u, ((msg >> 16) & 0x7Fu) / static_cast<unsigned>(velocity_div)) << 16);
        r.out->send_short(msg);
    }
    for (int k = 0; k < 40; ++k) {
        std::vector<int16_t> a = r.sink->pump(256);
        run.audio_peak = std::max(run.audio_peak, peak(a));
        size_t at_limit = 0;
        for (int16_t v : a) if (v >= 32767 || v <= -32768) ++at_limit;
        if (at_limit) { ++run.limit_buffers; run.limit_samples += at_limit; }
    }
    run.seconds = static_cast<double>(frames_done) / SonivoxSynth::kSampleRate;
    run.stats = r.target->synth().stats();
    r.out->close();
    return run;
}

// On the phone, models-notes.mid at default settings showed "Peak 1 %   Clipped buffers: 257" at 5.6 s. The counter was
// right: the file is not quiet. It is a dense stress file (a new note about every 5 ticks, each held up to 40 ticks, velocities
// 100 and 127, 64 voices), so the mix really saturates; the peak read 1 % because the song has a gap of about 2 s at 4 to 6 s and the
// peak meter had fallen away (10 percent per buffer) by then, while the count only goes up. This test pins both halves down: the
// counters equal what the audio itself shows, buffer for buffer, and a genuinely quiet version of the same song counts nothing.
static void test_clip_counter_is_exact_on_a_real_song()
{
    const char* candidates[] = {"v2/harness/fixtures/models-notes.mid", "harness/fixtures/models-notes.mid", "../harness/fixtures/models-notes.mid", "../../harness/fixtures/models-notes.mid"};
    const char* env = std::getenv("MIDIBN_FIXTURE_DIR");
    std::string path;
    SmfRun loud;
    if (env) { path = std::string(env) + "/models-notes.mid"; loud = play_smf(path.c_str(), 30); }
    for (size_t i = 0; i < sizeof candidates / sizeof *candidates && !loud.loaded; ++i) { path = candidates[i]; loud = play_smf(path.c_str(), 30); }
    if (!loud.loaded) { std::printf("  models-notes.mid not found (set MIDIBN_FIXTURE_DIR): skipped\n"); return; }
    std::printf("  models-notes.mid, %.1f s, defaults: audio peak %d, clipped buffers %llu (audio shows %llu), clipped samples %llu (audio shows %llu)\n",
        loud.seconds, loud.audio_peak, (unsigned long long)loud.stats.clipped_buffers, (unsigned long long)loud.limit_buffers,
        (unsigned long long)loud.stats.clipped_samples, (unsigned long long)loud.limit_samples);
    CHECK(loud.seconds > 5);
    CHECK(loud.audio_peak >= 32767);                                        // it really saturates
    CHECK(loud.stats.clipped_buffers == loud.limit_buffers);                // nothing counted that is not in the audio, nothing missed
    CHECK(loud.stats.clipped_samples == loud.limit_samples);
    CHECK(loud.stats.clipped_buffers > 0 && loud.stats.clip_level_milli > 1000);

    // The same song with every velocity divided by 8 (at most 15): quiet, so no clipped buffer, no clipped sample.
    const SmfRun quiet = play_smf(path.c_str(), 30, 8);
    std::printf("  same song, velocities / 8: audio peak %d (%.0f %%), clipped buffers %llu\n", quiet.audio_peak, quiet.audio_peak * 100.0 / 32768,
        (unsigned long long)quiet.stats.clipped_buffers);
    CHECK(quiet.audio_peak > 0 && quiet.audio_peak < 32767);
    CHECK(quiet.stats.clipped_buffers == 0 && quiet.stats.clipped_samples == 0 && quiet.stats.clip_level_milli == 0);
}

// ---- DD-239 to DD-241: timed event queue, timed events, limiter, live counters -------------------------------------------------------

static void test_timed_event_queue()
{
    TimedEventQueue q(1024);
    CHECK(q.capacity() == 1024 && q.max_record_bytes() == 1024 - TimedEventQueue::kHeaderBytes);
    uint32_t ts = 0;
    size_t len = 0;
    CHECK(!q.front(ts, len));
    const uint8_t a[3] = {0x90, 60, 100}, b[5] = {1, 2, 3, 4, 5};
    CHECK(q.push(111, a, 3) && q.push(222, b, 5));
    CHECK(q.pending_bytes() == 3 + 5 + 2 * TimedEventQueue::kHeaderBytes);
    CHECK(q.front(ts, len) && ts == 111 && len == 3);
    uint8_t got[8] = {0};
    CHECK(q.copy(0, got, 8) == 3 && got[0] == 0x90 && got[2] == 100);
    CHECK(q.copy(1, got, 8) == 2 && got[0] == 60);
    q.pop();
    CHECK(q.front(ts, len) && ts == 222 && len == 5);
    CHECK(q.copy(2, got, 2) == 2 && got[0] == 3 && got[1] == 4);
    q.pop();
    CHECK(!q.front(ts, len) && q.pending_bytes() == 0);
    // Full: nothing is written, the caller decides (the policy is not in the queue); a record can wrap around the end of the ring.
    std::vector<uint8_t> big(500, 7);
    CHECK(q.push(1, big.data(), 500) && q.push(2, big.data(), 500));
    CHECK(!q.push(3, big.data(), 500) && !q.push(3, big.data(), 1000) && !q.push(3, big.data(), 0));
    CHECK(q.free_bytes() < 508);
    CHECK(q.front(ts, len) && ts == 1);
    q.pop();
    big.assign(300, 9);
    CHECK(q.push(4, big.data(), 300));     // starts near the end of the ring and wraps
    CHECK(q.front(ts, len) && ts == 2);
    q.pop();
    uint8_t chunk[300];
    CHECK(q.front(ts, len) && ts == 4 && len == 300 && q.copy(0, chunk, 300) == 300 && chunk[0] == 9 && chunk[299] == 9);
    q.pop();
    // discard: skipped records are counted by their bytes (headers not included)
    CHECK(q.push(5, a, 3) && q.push(6, b, 5));
    q.discard_pending();
    CHECK(q.push(7, a, 3));
    CHECK(q.front(ts, len) && ts == 7);
    CHECK(q.discarded_bytes() == 8);
}

static void test_timed_events_default_and_delay()
{
    SonivoxSynth synth;
    CHECK(synth.timed_events());                      // the product behaviour
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(512 * 2);
    synth.render(out.data(), 512);
    SynthStats s = synth.stats();
    CHECK(s.timed_events && s.event_delay_us == 512u * 1000000u / 22050u);   // one callback
    synth.set_event_delay_frames(300);
    synth.render(out.data(), 512);
    CHECK(synth.stats().event_delay_us == 300u * 1000000u / 22050u);
    // A note pushed with the delay set to one buffer is not in this buffer's first half and sounds one buffer later.
    SonivoxSynth t;
    uint64_t now = 5000000;
    t.set_time_source([&now]() { return now; });
    CHECK(t.init(error));
    t.set_event_delay_frames(1024);
    std::vector<int16_t> buf(256 * 2);
    const uint8_t setup[] = {0xC0, 115}, note[] = {0x90, 72, 110};
    t.push(setup, 2);
    t.render(buf.data(), 256);                         // callback 1 at 5.000 s
    now += 11610;
    t.push(note, 3);                                   // arrives 11.6 ms in (the start of buffer 2)
    int first = -1;
    for (int k = 2; k < 12 && first < 0; ++k) {
        now = 5000000 + static_cast<uint64_t>(k - 1) * 11610;
        t.render(buf.data(), 256);
        for (size_t f = 0; f < 256 && first < 0; ++f)
            if (std::abs(buf[f * 2]) > 300) first = static_cast<int>((k - 1) * 256 + f);   // frame in the audio after buffer 1
    }
    // arrival at audio frame 256, delay 1024 frames: it starts at about frame 256 + 1024 = 1280 (within a block of it)
    std::printf("  timed note: arrives at audio frame 256, delay 1024, first sound at frame %d (+5 attack)\n", first);
    CHECK(first >= 1280 - 128 && first <= 1280 + 128 + 16);
    CHECK(t.stats().late_events == 0);
}

static void test_limiter_off_is_unchanged_and_on_limits()
{
    auto play = [](int limiter) {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        std::string error;
        synth.init(error);
        if (limiter >= 0) synth.settings().set_limiter_on(limiter != 0);
        synth.settings().set_volume_percent(200);
        const uint8_t setup[] = {0xC0, 48};
        synth.push(setup, 2);
        for (int n : {36, 40, 43, 48, 52, 55, 60, 64, 67, 72}) { const uint8_t on[] = {0x90, static_cast<uint8_t>(n), 127}; synth.push(on, 3); }
        std::vector<int16_t> audio(22050 * 2);
        for (size_t i = 0; i < 22050; i += 256) synth.render(audio.data() + i * 2, std::min<size_t>(256, 22050 - i));
        return std::make_pair(audio, synth.stats());
    };
    const auto untouched = play(-1);      // the limiter setting never touched: on by default
    const auto off = play(0);             // set to off explicitly
    const auto on = play(1);
    CHECK(untouched.first == on.first && untouched.second.limiter_on);   // the default is the limiter on
    const auto& never = off;              // limiter off = the library's own saturation
    CHECK(never.second.clipped_samples > 100 && never.second.limited_blocks == 0 && !never.second.limiter_on);
    int peak = 0;
    for (int16_t v : on.first) peak = std::max(peak, std::abs(static_cast<int>(v)));
    std::printf("  loud chord at 200 %%: clipped samples %llu without the limiter, %llu with it (%llu limited blocks)\n",
        (unsigned long long)never.second.clipped_samples, (unsigned long long)on.second.clipped_samples, (unsigned long long)on.second.limited_blocks);
    CHECK(on.second.limiter_on && on.second.limited_blocks > 0);
    CHECK(on.second.clipped_samples * 20 < never.second.clipped_samples);     // at least 20 times fewer samples at the limit
    // with the limiter on the output barely clips, so the tap on LIMIT needs the pre-limiter height of the limited buffers.
    CHECK(never.second.limit_level_milli == 0);                              // limiter off: no limit level
    CHECK(on.second.limit_level_milli > 1000);                               // limiter on and limiting: a measured height above full scale
    CHECK(SonivoxSynth::volume_after_clip(200, on.second.limit_level_milli) < 200);   // the tap lowers the volume below the limited level
    {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        std::string error;
        synth.init(error);
        synth.settings().set_limiter_on(true);
        synth.settings().set_volume_percent(200);
        const uint8_t setup[] = {0xC0, 48};
        synth.push(setup, 2);
        for (int n : {36, 40, 43, 48, 52, 55, 60, 64, 67, 72}) { const uint8_t note[] = {0x90, static_cast<uint8_t>(n), 127}; synth.push(note, 3); }
        std::vector<int16_t> audio(256 * 2);
        for (int i = 0; i < 40; ++i) synth.render(audio.data(), 256);
        CHECK(synth.stats().limit_level_milli > 1000 && synth.stats().limited_blocks > 0);
        synth.restart_worst_render();   // Play after Stop, a jump, Reset statistics: the meter's counts too
        CHECK(synth.stats().limited_blocks == 0 && synth.stats().limit_level_milli == 0);
        synth.reset_meter();                                                 // a volume change resets every meter statistic
        CHECK(synth.stats().limit_level_milli == 0);
    }
    CHECK(peak > 8000);                                                        // still loud: it limits, it does not mute
    // A quiet passage is not touched by the limiter: same audio as without it.
    auto quiet = [](bool limiter) {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        std::string error;
        synth.init(error);
        synth.settings().set_limiter_on(limiter);
        const uint8_t on[] = {0xC0, 0, 0x90, 60, 30};
        synth.push(on, 2); synth.push(on + 2, 3);
        std::vector<int16_t> audio(8192 * 2);
        for (size_t i = 0; i < 8192; i += 256) synth.render(audio.data() + i * 2, 256);
        return audio;
    };
    CHECK(quiet(false) == quiet(true));
}

static void test_live_counters()
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    std::string error;
    CHECK(synth.init(error));
    synth.settings().set_voice_limit(2);
    const uint8_t program[] = {0xC0, 0};
    synth.push(program, 2);
    for (int n = 60; n < 66; ++n) { const uint8_t on[] = {0x90, static_cast<uint8_t>(n), 100}; synth.push(on, 3); }
    // a bank that does not exist: the basic sound of the program is used (counted as a bank fallback)
    const uint8_t bank[] = {0xB1, 0, 5, 0xB1, 32, 9, 0xC1, 3};
    synth.push(bank, sizeof(bank));
    std::vector<int16_t> buf(256 * 2);
    for (int i = 0; i < 8; ++i) synth.render(buf.data(), 256);
    const SynthStats s = synth.stats();
    std::printf("  counters: stolen %llu, not started %llu, bank fallbacks %llu, no instrument %llu, DLS missing %llu, peak voices %u\n",
        (unsigned long long)s.notes_stolen, (unsigned long long)s.notes_dropped, (unsigned long long)s.bank_fallbacks,
        (unsigned long long)s.no_instrument, (unsigned long long)s.dls_missing, s.peak_voices);
    // 6 equally loud notes into 2 voices. Since an earlier change "Least audible" does not start a note that would be no louder than the voice it
    // would cut, so the last 4 are counted as not started (before that they were counted as stolen).
    CHECK(s.notes_dropped >= 4 && s.notes_stolen == 0);
    // two louder notes do cut the two sounding ones, and are counted as stolen
    for (int n = 70; n < 72; ++n) { const uint8_t on[] = {0x90, static_cast<uint8_t>(n), 127}; synth.push(on, 3); }
    for (int i = 0; i < 8; ++i) synth.render(buf.data(), 256);
    const SynthStats louder = synth.stats();
    CHECK(louder.notes_stolen >= 1 && louder.notes_stolen <= 2);
    CHECK(s.peak_voices >= 2 && s.peak_voices <= 2);
    CHECK(s.bank_fallbacks >= 1);
    CHECK(s.dls_missing == 0);                   // no sound bank loaded
}

// The voice bookkeeping (per-key lists, contiguous ages, shorter steal loop; DD-259) must give the same audio as the
// original Sonivox scans. The expected hashes were produced by the library as it was before the change (the --stress generator is
// fully deterministic and runs without the wall clock): limit 64 (voice stealing, same-key limit), limit 1024 and limit 4096.
// the three hashes for limits 1024 and 4096 changed on purpose. The original library lost its same-key rule whenever
// exactly 256, 512, ... voices sounded (its 8-bit voice count read 0); the stress run passes those counts, so its audio differs
// once the count is 16 bits wide. Compiled with -DMIDIBN_FULL_VOICE_SCAN (the original scans) and the 16-bit count, the library gives
// the same new hashes, so the faster bookkeeping is still equal to the original scans; limit 64 never reaches 256 and is unchanged.
// the hashes of the cases that steal voices are no longer the original library's: the choice of the voice to
// cut changed on purpose (see the values below); what is still checked is that the audio stays the same from build to build.
// stress() is defined further down; this test is called from main() after its definition.
static std::vector<uint32_t> stress(int limit, const char* dls_path, int hold_ms, const std::vector<int>& rates, double seconds);

static int g_stress_steal_rule = 0;   // the "Voice cutting" rule stress() sets (0 Least audible, 1 Sonivox original, 2 Oldest note, 3 Quietest)
static bool g_stress_keep_time_limit = false;   // keep the per-block time limit on in the hash runs (for the check that a stall then changes the audio, and --keep-time-limit)
enum { kRealClock = -1, kStallNone, kStallHandOver, kStallMixing };
static int g_stress_test_clock = kRealClock;    // the hand-over's clock is the test's own: it stands still but for 30 ms stalls at the place named
static int g_stress_watchdog_ms = 0;            // > 0: the output's watchdog calls the output lost after this many ms without a block (0 = never)
static uint64_t g_stress_no_output = 0;         // messages dropped because the output counted as lost, in the last run
static uint64_t g_stress_cut_blocks = 0;        // blocks whose hand-over the time limit cut in the last run
static int g_stress_stall_ms = 0;               // every 64th block's mixing takes this much longer, as on a stalled PC
static int g_stress_behind = -1;                // 1 = the synth is told it is behind in every block ("Cheaper voice cutting when behind" then cuts); -1 = not forced
static int g_stress_key_limit = 2;              // "Voices per key" in the hash runs (2 = the default, 0 = no limit)
static bool g_stress_no_cheap_steal = false;   // "Cheaper voice cutting when behind" off, so the hash does not depend on how fast the machine is (the rule is then always obeyed)

static void test_voice_bookkeeping_matches_original()
{
    // the same five cases under each steal rule. Rule 1 (Sonivox original) must give the original
    // library's hashes (the four that steal were 0x1a21d3c3, 0x984aacc1, 0x34ba1bf3, 0x1d9a157f); rules 2 and 3 have their own.
    // Limit 4096 never steals, so all four rules give one value there. Same values with MIDIBN_SCALAR=1, 2 and auto (on Windows auto is
    // the AVX2 scan: v2/tools/svxvoice/win_synth_tests.sh).
    // rule 0's four stealing values changed twice on purpose since an earlier change (0x61206d4d, 0x83944af3, 0x74e79755,
    // 0xf9a61fd5): the earlier change's refusal of a new note no louder than the voice it would cut gave 0xd1db3141, 0x17c80365, 0x28833b33,
    // 0x0d406c99 (measured at an earlier commit), and the earlier change's ranking of just-begun notes by their expected level gave the ones below.
    // Rules 1 to 3 did not change with either.
    // rule 0's four stealing values changed on purpose once more, from 0xb255a3c7, 0x967780b3, 0x51d0e0ad and 0x0abf56ef:
    // it now cuts by loudness alone and the new note starts at once in a spare voice instead of one block later (eas_voicemgt.c,
    // MIDIBNLevel). Rules 1 to 3 and limit 4096 (nothing cut) are the same. Scalar, SSE2 and AVX2 gave the same values.
    // each case now runs with "Voices per key" off (no_key_limit) and at its default 2 (expected). The off values come from the
    // library before the change and must stay; the values at 2 changed on purpose under rules 0, 2 and 3 (until then 0xd235790b, 0x5267cf3f and
    // 0x61206d4d for the first case): the note that replaces an older one of its key starts at once in a spare voice, not one block later in the
    // replaced one (eas_voicemgt.c, VMCheckPolyphonyLimiting). rule 1 "Sonivox original" keeps the original library's values everywhere,
    // also while the synth is behind and cuts by the cheaper rule (original_behind: forced, voices per key off, then 2; made with the library before).
    struct Case { int limit; int hold_ms; int rate; double seconds; uint32_t expected[4]; uint32_t no_key_limit[4]; uint32_t original_behind[2]; };
    static const Case cases[] = {
        {64, 100, 20000, 3.0, {0x63fa1d0du, 0x1a21d3c3u, 0x5267cf3fu, 0x7012a199u}, {0x63fa1d0du, 0xdbd2821du, 0x5267cf3fu, 0x547d06b9u}, {0x30a80e97u, 0xe455cb7bu}},
        {64, 300, 60000, 3.0, {0xed3f44c1u, 0x984aacc1u, 0xc28c4e23u, 0x6685bac7u}, {0xa4859ab5u, 0xd2f40389u, 0xc28c4e23u, 0x330cdf9fu}, {0x7c836197u, 0x4e9fde07u}},
        {1024, 100, 60000, 3.0, {0x970d9433u, 0x34ba1bf3u, 0xa8afb913u, 0x4ab1657bu}, {0x3824839fu, 0x52b5ce0du, 0x4b7acc77u, 0x5204ed61u}, {0xe598e14du, 0x5e5a13e3u}},   // 0x40a85191 before that, see the note above)
        {1024, 400, 150000, 3.0, {0xe25f8cebu, 0x1d9a157fu, 0xe8e9c16bu, 0x67db11c3u}, {0xab03a4dbu, 0x8155cc51u, 0x2b0d5377u, 0x89010a65u}, {0x81d283ddu, 0xfc714a9du}},   // (0x305d4311 before an earlier change)
        {4096, 100, 40000, 3.0, {0x4f901b59u, 0x18d63061u, 0x4f901b59u, 0x4f901b59u}, {0xe4501e2bu, 0x2f96c3ffu, 0x886528bfu, 0xb282b9f1u}, {0xbe1efcc3u, 0x18d63061u}},   // 0xca1aa733 before an earlier change
    };
    g_stress_no_cheap_steal = true;   // the cheaper rule when behind (wall clock) would make a loaded machine give another hash
    for (int per_key = 0; per_key <= 2; per_key += 2) {   // "Voices per key" off, then 2
        g_stress_key_limit = per_key;
        for (int rule = 0; rule < 4; ++rule) {
            g_stress_steal_rule = rule;
            for (const Case& c : cases) {
                const uint32_t want = per_key == 0 ? c.no_key_limit[rule] : c.expected[rule];
                const std::vector<uint32_t> h = stress(c.limit, nullptr, c.hold_ms, std::vector<int>(1, c.rate), c.seconds);
                CHECK(h.size() == 1 && h[0] == want);
                if (h.size() == 1 && h[0] != want)
                    std::printf("  rule %d, limit %d, hold %d ms, %d events/s, voices per key %d: audio hash %08x, expected %08x\n", rule, c.limit, c.hold_ms, c.rate, per_key, h[0], want);
            }
        }
    }
    g_stress_no_cheap_steal = false;   // rule 1 while behind is forced
    g_stress_behind = 1;
    g_stress_steal_rule = 1;
    for (int per_key = 0; per_key <= 2; per_key += 2) {
        g_stress_key_limit = per_key;
        for (const Case& c : cases) {
            const uint32_t want = c.original_behind[per_key / 2];
            const std::vector<uint32_t> h = stress(c.limit, nullptr, c.hold_ms, std::vector<int>(1, c.rate), c.seconds);
            CHECK(h.size() == 1 && h[0] == want);
            if (h.size() == 1 && h[0] != want)
                std::printf("  BEHIND rule 1, limit %d, hold %d ms, %d events/s, voices per key %d: audio hash %08x, expected %08x\n", c.limit, c.hold_ms, c.rate, per_key, h[0], want);
        }
    }
    g_stress_behind = -1;
    g_stress_no_cheap_steal = true;
    // a PC that stalls gives the same audio here, wherever it stalls: while mixing, with messages waiting, or
    // between two calls. The hand-over's time limit is off, but it could not cut these runs anyway: each push is one record, and with "Keep
    // each audio block on time" (the default) a block always takes its first 8 records before it looks at the time.
    // The three runs with the limit on show what a stall does when the messages come one by one, as from the player. They go by a clock of
    // the test's own that stands still but for the stalls, so the machine's speed plays no part: no stall = the expected audio, no block cut;
    // stalled for 30 ms while handing over, or while mixing (the next block's time then counts as used) = blocks cut and other audio.
    g_stress_steal_rule = 2;
    g_stress_stall_ms = 30;
    const Case& c = cases[3];
    const std::vector<uint32_t> stalled = stress(c.limit, nullptr, c.hold_ms, std::vector<int>(1, c.rate), c.seconds);
    CHECK(stalled.size() == 1 && stalled[0] == c.expected[2] && g_stress_no_output == 0);
    // The same stalls with a watchdog that waits only 20 ms: the output counts as lost, messages are dropped and the audio is another one.
    // With the product's 2 s the hash runs failed now and then on a loaded Windows PC, which is why stress() takes the watchdog out.
    g_stress_watchdog_ms = 20;
    const std::vector<uint32_t> lost = stress(c.limit, nullptr, c.hold_ms, std::vector<int>(1, c.rate), c.seconds);
    CHECK(lost.size() == 1 && lost[0] != c.expected[2] && g_stress_no_output > 0);
    g_stress_watchdog_ms = 0;
    g_stress_stall_ms = 0;
    const bool keep_before = g_stress_keep_time_limit;
    g_stress_keep_time_limit = true;
    for (int where = kStallNone; where <= kStallMixing; ++where) {
        g_stress_test_clock = where;
        const std::vector<uint32_t> limited = stress(c.limit, nullptr, c.hold_ms, std::vector<int>(1, c.rate), c.seconds);
        std::printf("  time limit on, %s: audio hash %08x, blocks cut %llu\n", where == kStallNone ? "no stall" : where == kStallHandOver ? "stalls while handing over" : "stalls while mixing",
            limited.empty() ? 0u : limited[0], static_cast<unsigned long long>(g_stress_cut_blocks));
        if (where != kStallNone) CHECK(limited.size() == 1 && limited[0] != c.expected[2] && g_stress_cut_blocks > 0);
        else CHECK(limited.size() == 1 && limited[0] == c.expected[2] && g_stress_cut_blocks == 0);
    }
    g_stress_test_clock = kRealClock;
    g_stress_keep_time_limit = keep_before;
    g_stress_steal_rule = 0;
    g_stress_no_cheap_steal = false;
}

// each engine has its own steal rule. Two synths with different rules, fed the same notes and rendered in turn,
// each give exactly the audio they give alone; the four rules are not all the same sound (the stream steals); the setting clamps.
static uint32_t steal_run(const int* rules, int engines, int which)
{
    std::vector<std::unique_ptr<SonivoxSynth> > e;
    std::string error;
    for (int i = 0; i < engines; ++i) {
        e.emplace_back(new SonivoxSynth());
        e[i]->set_timed_events(false);
        CHECK(e[i]->init(error));
        e[i]->settings().set_voice_limit(6);
        e[i]->settings().set_steal_rule(rules[i]);
        e[i]->settings().set_cheap_steal_when_behind(false);   // the cheaper rule goes by the wall clock, so a stalled PC would change the hash (as in stress())
    }
    static const uint8_t programs[4] = {0, 19, 48, 73};
    uint32_t rng = 777;
    auto next = [&rng]() { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    std::vector<std::vector<uint8_t> > offs(200);
    uint32_t hash = 2166136261u;
    std::vector<int16_t> out(256 * 2);
    for (int b = 0; b < 160; ++b) {
        std::vector<uint8_t> bytes;
        for (int ch = 0; ch < 4 && b == 0; ++ch) { bytes.push_back(static_cast<uint8_t>(0xC0 | ch)); bytes.push_back(programs[ch]); }
        bytes.insert(bytes.end(), offs[b].begin(), offs[b].end());
        if (b < 100)
            for (int k = 0; k < 2; ++k) {
                const uint8_t ch = static_cast<uint8_t>(next() % 4), note = static_cast<uint8_t>(36 + next() % 48), vel = static_cast<uint8_t>(20 + next() % 100);
                bytes.push_back(static_cast<uint8_t>(0x90 | ch)); bytes.push_back(note); bytes.push_back(vel);
                if (next() % 3 != 0) { std::vector<uint8_t>& o = offs[b + 8 + next() % 12]; o.push_back(static_cast<uint8_t>(0x80 | ch)); o.push_back(note); o.push_back(0); }
            }
        for (int i = 0; i < engines; ++i) {
            e[i]->push(bytes.data(), bytes.size());
            e[i]->render(out.data(), 256);
            if (i == which) for (size_t k = 0; k < out.size(); ++k) { hash ^= static_cast<uint16_t>(out[k]); hash *= 16777619u; }
        }
    }
    return hash;
}

// (the earlier change's ranking of just-begun notes does not change rule 0's audio in this short stream at limit 6: 0x308a4b6f before and after; the
// bookkeeping test above is the one that sees it. changed it to 0x9effed0b, with the prompt start and loudness alone.)
static void test_steal_rule_per_engine()
{
    uint32_t solo[4];
    for (int r = 0; r < 4; ++r) { const int rr[1] = {r}; solo[r] = steal_run(rr, 1, 0); }
    std::printf("  steal rule solo hashes: %08x %08x %08x %08x\n", solo[0], solo[1], solo[2], solo[3]);
    int different = 0;
    for (int a = 0; a < 4; ++a) for (int b = a + 1; b < 4; ++b) if (solo[a] != solo[b]) ++different;
    CHECK(different >= 5);   // the stream steals, so the rules do not all sound the same (rules 0 and 3 may agree)
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b) {
            if (a == b) continue;
            const int rr[2] = {a, b};
            CHECK(steal_run(rr, 2, 0) == solo[a]);
            CHECK(steal_run(rr, 2, 1) == solo[b]);
        }
    SonivoxSynth s;
    s.settings().set_steal_rule(9); CHECK(s.settings().steal_rule.load() == 3);
    s.settings().set_steal_rule(-2); CHECK(s.settings().steal_rule.load() == 0);
    s.settings().reset(); CHECK(s.settings().steal_rule.load() == 0);
}

// The overload governor: it does nothing when the synth keeps up (the audio is identical to a synth without it), and when it is
// forced on (load override) it mutes only voices that are already in their release, counts every one, and stops when the load is
// low again. Held notes keep sounding.
static void test_overload_governor()
{
    std::string error;
    // 1. not overloaded: identical audio, nothing counted
    {
        SonivoxSynth a, b;
        a.set_timed_events(false); b.set_timed_events(false);
        b.set_overload_governor(true);
        b.set_load_override(0.1);
        CHECK(a.init(error) && b.init(error));
        std::vector<uint8_t> bytes;
        for (int n = 40; n < 90; ++n) { bytes.push_back(0x90); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
        for (int n = 40; n < 90; n += 2) { bytes.push_back(0x80); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(0); }
        a.push(bytes.data(), bytes.size());
        b.push(bytes.data(), bytes.size());
        std::vector<int16_t> x(256 * 2), y(256 * 2);
        bool same = true;
        for (int i = 0; i < 60; ++i) {
            a.render(x.data(), 256);
            b.render(y.data(), 256);
            if (x != y) same = false;
        }
        CHECK(same);
        const SynthStats sb = b.stats();
        CHECK(sb.governor_on && !sb.governor_active && sb.voices_shed == 0 && sb.governor_buffers == 0);
        CHECK(!a.stats().governor_on);
    }
    // 2. overloaded (forced): 20 held notes on channel 1, 100 notes on channel 2 that are let go, then the load is raised
    {
        SonivoxSynth s;
        s.set_timed_events(false);
        s.set_overload_governor(true);
        s.set_load_override(0.1);
        CHECK(s.init(error));
        s.settings().set_voice_limit(512);   // (the default at open is 64)
        std::vector<uint8_t> bytes;
        const uint8_t program[] = {0xC1, 48, 0xC2, 48};   // strings: a slow release
        bytes.insert(bytes.end(), program, program + sizeof(program));
        for (int n = 40; n < 60; ++n) { bytes.push_back(0x91); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
        for (int n = 20; n < 120; ++n) { bytes.push_back(0x92); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
        s.push(bytes.data(), bytes.size());
        std::vector<int16_t> buf(256 * 2);
        for (int i = 0; i < 20; ++i) s.render(buf.data(), 256);
        bytes.clear();
        for (int n = 20; n < 120; ++n) { bytes.push_back(0x82); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(0); }
        s.push(bytes.data(), bytes.size());
        s.render(buf.data(), 256);   // the note-offs take effect; the voices are now in their release
        const SynthStats before = s.stats();
        CHECK(before.voices >= 100 && before.voices_shed == 0);
        s.set_load_override(1.5);     // overloaded: shed in steps of an eighth of the voices per buffer
        for (int i = 0; i < 40; ++i) s.render(buf.data(), 256);
        const SynthStats during = s.stats();
        std::printf("  governor forced on: voices %u -> %u, shed %llu in %llu buffers\n", before.voices, during.voices,
            (unsigned long long)during.voices_shed, (unsigned long long)during.governor_buffers);
        // it starts once the last 50 ms of sound (5 buffers of 11.6 ms) are over 80 %: at the 3rd buffer of 40
        CHECK(during.governor_active && during.governor_buffers == 38);
        CHECK(during.voices_shed > 0 && during.voices_shed <= 100);   // only the 100 released voices can be shed, never a held note
        CHECK(during.voices >= 20);                                  // the 20 held notes still sound
        s.set_load_override(0.2);
        for (int i = 0; i < 5; ++i) s.render(buf.data(), 256);       // calls at 20 % shed nothing; off once the window is under 60 %
        const SynthStats after = s.stats();
        CHECK(!after.governor_active && after.voices_shed == during.voices_shed && after.governor_buffers == 38);
        s.shutdown();
        CHECK(s.init(error));          // a new session starts the counters again
        CHECK(s.stats().voices_shed == 0 && s.stats().governor_buffers == 0);
    }
}

// the limiter is the LAST stage. With the limiter on nothing reaches the output above the ceiling (32766), with the
// reverb on or off and at every volume; the volume does not lower the level after the limiter (a loud passage stays at the
// ceiling at 200 down to 50 percent); 0 percent is exact silence; a quiet passage with the reverb on is not changed by it.
static void test_limiter_is_the_last_stage()
{
    // a loud, dense stretch: 4 channels of 8-note chords at full velocity, 3 s
    auto play = [](bool limiter, bool reverb, int volume, std::vector<int16_t>* tail_out, SynthStats* st) {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        std::string error;
        synth.init(error);
        synth.settings().set_limiter_on(limiter);
        synth.settings().set_reverb_on(reverb);
        synth.settings().set_reverb_preset(0);
        synth.settings().set_reverb_amount(100);
        synth.settings().set_volume_percent(volume);
        synth.settings().set_voice_limit(128);
        const int programs[4] = {0, 48, 61, 19};
        for (int c = 0; c < 4; ++c) { const uint8_t pc[] = {static_cast<uint8_t>(0xC0 | c), static_cast<uint8_t>(programs[c])}; synth.push(pc, 2); }
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 8; ++i) { const uint8_t on[] = {static_cast<uint8_t>(0x90 | c), static_cast<uint8_t>(36 + c * 7 + i * 5), 127}; synth.push(on, 3); }
        const size_t total = 3 * 22050;
        std::vector<int16_t> audio(total * 2);
        for (size_t i = 0; i < total; i += 256) synth.render(audio.data() + i * 2, std::min<size_t>(256, total - i));
        if (st) *st = synth.stats();
        if (tail_out) tail_out->assign(audio.begin() + 22050 * 2, audio.end());   // after the first second
        return audio;
    };
    auto over = [](const std::vector<int16_t>& a) { size_t n = 0; for (int16_t v : a) if (v > 32766 || v < -32767) ++n; return n; };
    auto peak = [](const std::vector<int16_t>& a) { int p = 0; for (int16_t v : a) p = std::max(p, std::abs(static_cast<int>(v))); return p; };
    for (int reverb = 0; reverb < 2; ++reverb) {
        const auto off = play(false, reverb != 0, 100, nullptr, nullptr);
        SynthStats st;
        const auto on = play(true, reverb != 0, 100, nullptr, &st);
        std::printf("  loud dense chords, reverb %s: samples at the limit %zu without the limiter, %zu with it; peak %d\n",
            reverb ? "on" : "off", over(off) + (size_t)std::count(off.begin(), off.end(), 32767), over(on), peak(on));
        CHECK(over(off) > 1000);               // without the limiter this is clipped
        CHECK(over(on) == 0 && peak(on) <= 32766);   // with it, not one sample above the ceiling, with or without the reverb
        CHECK(st.clipped_samples == 0 && st.limited_blocks > 0);
        CHECK(peak(on) > 32000);               // and it is still loud
    }
    // The volume comes before the limiter: the loud passage stays at the ceiling over a wide volume range.
    for (int volume : {200, 150, 100, 95, 90, 80, 70, 60, 50}) {
        std::vector<int16_t> tail;
        play(true, true, volume, &tail, nullptr);
        CHECK(peak(tail) > 32600 && peak(tail) <= 32766);
        CHECK(over(tail) == 0);
    }
    // 0 percent is exact silence (the ramp to it has finished long before the tail)
    {
        std::vector<int16_t> tail;
        play(true, true, 0, &tail, nullptr);
        CHECK(peak(tail) == 0);
    }
    // A quiet passage is transparent with the reverb on too: limiter on and off give the same audio.
    auto quiet = [](bool limiter) {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        std::string error;
        synth.init(error);
        synth.settings().set_limiter_on(limiter);
        synth.settings().set_reverb_on(true);
        const uint8_t on[] = {0xC0, 0, 0x90, 60, 30};
        synth.push(on, 2); synth.push(on + 2, 3);
        std::vector<int16_t> audio(16384 * 2);
        for (size_t i = 0; i < 16384; i += 256) synth.render(audio.data() + i * 2, 256);
        return audio;
    };
    CHECK(quiet(false) == quiet(true));
}

// The overload relief switch ("Keep up under heavy load", default on): off = the governor does nothing even when overloaded.
static void test_overload_relief_switch()
{
    CHECK(SynthSettings().overload_relief_on.load());   // the user's decision: on by default
    for (int on = 0; on < 2; ++on) {
        SonivoxSynth s;
        s.set_timed_events(false);
        s.set_overload_governor(true);
        s.set_load_override(0.1);
        std::string error;
        CHECK(s.init(error));
        s.settings().set_voice_limit(512);
        s.settings().set_overload_relief_on(on != 0);
        std::vector<uint8_t> bytes;
        const uint8_t program[] = {0xC2, 48};
        bytes.insert(bytes.end(), program, program + sizeof(program));
        for (int n = 20; n < 120; ++n) { bytes.push_back(0x92); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
        s.push(bytes.data(), bytes.size());
        std::vector<int16_t> buf(256 * 2);
        for (int i = 0; i < 20; ++i) s.render(buf.data(), 256);
        bytes.clear();
        for (int n = 20; n < 120; ++n) { bytes.push_back(0x82); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(0); }
        s.push(bytes.data(), bytes.size());
        s.render(buf.data(), 256);
        s.set_load_override(1.5);
        for (int i = 0; i < 20; ++i) s.render(buf.data(), 256);
        const SynthStats st = s.stats();
        std::printf("  overload relief %s: governor_on %d, active %d, shed %llu\n", on ? "on" : "off", st.governor_on, st.governor_active,
            (unsigned long long)st.voices_shed);
        if (on) CHECK(st.governor_on && st.governor_active && st.voices_shed > 0);
        else CHECK(!st.governor_on && !st.governor_active && st.voices_shed == 0 && st.governor_buffers == 0);
        // switching it off while it acts stops it at once
        if (on) {
            s.settings().set_overload_relief_on(false);
            s.render(buf.data(), 256);
            const uint64_t shed = s.stats().voices_shed;
            for (int i = 0; i < 5; ++i) s.render(buf.data(), 256);
            CHECK(!s.stats().governor_active && s.stats().voices_shed == shed);
            s.settings().reset();
            CHECK(s.settings().overload_relief_on.load());
        }
    }
}

static void test_clip_fix_and_statistics()
{
    // The arithmetic: unchanged when nothing clipped, otherwise percent * 1000 / level * 0.97 rounded down, at least 1, always lower.
    CHECK(SonivoxSynth::volume_after_clip(100, 0) == 100);
    CHECK(SonivoxSynth::volume_after_clip(100, 1000) == 100);
    CHECK(SonivoxSynth::volume_after_clip(100, 2000) == 48);     // 100 * 0.5 * 0.97 = 48.5 -> 48
    CHECK(SonivoxSynth::volume_after_clip(100, 1001) == 96);     // always lowers by at least one step
    CHECK(SonivoxSynth::volume_after_clip(200, 4000) == 48);
    CHECK(SonivoxSynth::volume_after_clip(3, 4000) == 1);
    CHECK(SonivoxSynth::volume_after_clip(1, 4000) == 1);

    Rig r;
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 48));
    for (int n : {48, 52, 55, 60, 64, 67}) r.out->send_short(pack(0x90, n, 127));
    r.sink->pump(2205);
    const SynthStats s100 = r.target->synth().stats();
    std::printf("  loud chord at 100 %%: clip level estimate %u/1000, clipped buffers %llu\n", s100.clip_level_milli, (unsigned long long)s100.clipped_buffers);
    CHECK(s100.clip_level_milli > 1000 && s100.clip_level_milli <= 4000);
    CHECK(s100.render_calls > 0 && s100.render_us > 0 && s100.render_us >= s100.max_render_us);
    // the worst call as thousandths of its own length: kept next to the longest time (a call is never shorter than 100 us here)
    CHECK(s100.max_render_permille <= s100.max_render_us * 10u && (s100.max_render_us < 100u || s100.max_render_permille > 0));
    CHECK(s100.voice_limit == SynthSettings::kDefaultVoices || s100.voice_limit == static_cast<uint32_t>(SonivoxSynth::max_voices()));

    // The statistics the app shows are the same numbers.
    SynthRouteInfo info;
    CHECK(sonivox_route_info(info));
    CHECK(info.stats.clipped_buffers >= s100.clipped_buffers && info.sample_rate == SonivoxSynth::kSampleRate);
    CHECK(info.ring_capacity == r.target->synth().ring_capacity() && info.frames_per_buffer == 256 && info.buffer_count == 3);
    CHECK(info.max_voices == SonivoxSynth::max_voices() && info.library_version != 0);

    // Tap: returns what the counters are; the volume change that follows restarts every meter statistic.
    SynthStats before;
    CHECK(sonivox_route_take_clip(before));
    CHECK(before.clip_level_milli == info.stats.clip_level_milli || before.clip_level_milli >= info.stats.clip_level_milli);
    const SynthStats kept = r.target->synth().stats();
    CHECK(kept.clipped_buffers >= before.clipped_buffers && kept.clip_level_milli > 0 && kept.bytes_in == before.bytes_in);
    CHECK(sonivox_route_volume_changed());
    const SynthStats cleared = r.target->synth().stats();
    CHECK(cleared.clipped_buffers == 0 && cleared.clipped_samples == 0 && cleared.clip_level_milli == 0);
    CHECK(cleared.bytes_in == before.bytes_in);   // only the meter statistics were touched
    r.out->close();
    SynthRouteInfo none;
    CHECK(!sonivox_route_info(none));

    // Taps on CLIP in a row, on the same loud chord (about 2.4 times full scale at 100 percent): each tap sets the volume from the
    // estimated level and clears the counters; the estimate is not exact, so a tap or two may be needed, but it must converge to a
    // volume that does not clip and is not far lower than needed. Measured with this chord (at 15 percent its attack peaks at 13,291,
    // so about 2.7 times full scale at 100): it fits at about 37 percent; the estimate says 3.46 times, so the tap lands near 28.
    int volume = 100, taps = 0;
    for (; taps < 4; ++taps) {
        Rig t;
        t.target->synth().settings().set_volume_percent(volume);
        CHECK(t.out->open(0).ok());
        t.out->send_short(pack(0xC0, 0, 48));
        for (int n : {48, 52, 55, 60, 64, 67}) t.out->send_short(pack(0x90, n, 127));
        t.sink->pump(2205);
        std::vector<int16_t> audio = t.sink->pump(kHalfSecond);
        const SynthStats now = t.target->synth().stats();
        std::printf("  volume %d %%: clipped samples %llu, estimated level %u, audio peak %d\n", volume,
                    (unsigned long long)now.clipped_samples, now.clip_level_milli, peak(audio));
        t.out->close();
        if (now.clipped_samples == 0) break;
        const int next = SonivoxSynth::volume_after_clip(volume, now.clip_level_milli);
        CHECK(next < volume);
        volume = next;
    }
    std::printf("  taps needed: %d, volume reached: %d %%\n", taps, volume);
    CHECK(taps <= 3);                   // converges
    CHECK(volume >= 25 && volume <= 37);   // below clipping, at most 2.4 dB lower than strictly needed
}

static void test_clipping_and_headroom()
{
    const ClipRun c200 = clip_run(200);
    const ClipRun c100 = clip_run(100);
    const ClipRun c70 = clip_run(70);
    const ClipRun c50 = clip_run(50);
    const ClipRun c25 = clip_run(25);
    std::printf("  loud chord, clipped samples / audio peak / longest flat top: 200%%=%llu/%d/%d 100%%=%llu/%d/%d 70%%=%llu/%d/%d 50%%=%llu/%d/%d 25%%=%llu/%d/%d\n",
        (unsigned long long)c200.clipped_samples, c200.audio_peak, c200.longest_flat, (unsigned long long)c100.clipped_samples, c100.audio_peak, c100.longest_flat,
        (unsigned long long)c70.clipped_samples, c70.audio_peak, c70.longest_flat, (unsigned long long)c50.clipped_samples, c50.audio_peak, c50.longest_flat,
        (unsigned long long)c25.clipped_samples, c25.audio_peak, c25.longest_flat);
    CHECK(c100.clipped_samples > 0);            // the chord is too loud for the normal level: Sonivox saturates
    CHECK(c100.longest_flat >= 3);              // and the waveform is flat-topped
    CHECK(c200.clipped_samples > c100.clipped_samples);   // clipping returns (and grows) above 100 percent
    // This chord is about 2.4 times full scale at the normal level, so 50 percent is only just short of enough room; 35 is clear.
    CHECK(c50.clipped_samples * 20 < c100.clipped_samples);   // 50 percent: far fewer clipped samples ...
    CHECK(c50.longest_flat < c100.longest_flat);
    const ClipRun c35 = clip_run(35);
    std::printf("  35%%=%llu/%d/%d\n", (unsigned long long)c35.clipped_samples, c35.audio_peak, c35.longest_flat);
    CHECK(c35.clipped_samples == 0);            // ... and with more headroom none at all
    CHECK(c35.audio_peak > 1000 && c35.audio_peak < 32767);
    CHECK(c35.longest_flat < 3);                // the waveform is not flat-topped
    CHECK(c25.clipped_samples == 0 && c25.audio_peak < c35.audio_peak);
    CHECK(c70.clipped_samples < c100.clipped_samples);
    // the meter follows the audio; (R6): it shows the real height of the mix, above full scale when the chord clips
    CHECK(c100.meter_peak > 32768 && c50.meter_peak > 1000 && c50.meter_peak < c100.meter_peak);
    CHECK(c35.meter_peak <= 32768);             // with room to spare the real height is at or under full scale
    // Counters are per synth session and count buffers.
    Rig r;
    CHECK(r.out->open(0).ok());
    r.sink->pump(2205);
    CHECK(r.target->synth().stats().clipped_buffers == 0 && r.target->synth().stats().clipped_samples == 0);
    CHECK(r.target->synth().stats().peak == 0);
    r.out->send_short(pack(0xC0, 0, 48));
    for (int n : {48, 52, 55, 60, 64, 67}) r.out->send_short(pack(0x90, n, 127));
    r.sink->pump(kHalfSecond);
    CHECK(r.target->synth().stats().clipped_buffers > 0);
    CHECK(r.out->panic().ok());
    for (int i = 0; i < 172; ++i) r.sink->pump(256);   // two seconds in buffers of the real size (the meter is per buffer)
    std::printf("  peak hold two seconds after a panic: %u\n", r.target->synth().stats().peak);
    CHECK(r.target->synth().stats().peak < 100);   // the peak hold falls back
    r.out->close();
    // The volume steps the player uses (Sonivox master volume + fine gain) are continuous: no jump while the slider moves.
    auto largest_step = [](bool sweep) {
        Rig live;
        CHECK(live.out->open(0).ok());
        live.out->send_short(pack(0xC0, 0, 48));
        live.out->send_short(pack(0x90, 60, 60));
        live.sink->pump(4410);
        int worst = 0;
        for (int percent = 100; percent >= 40; --percent) {   // 61 settings, one per buffer: crosses several whole-dB steps
            if (sweep) live.target->synth().settings().set_volume_percent(percent);
            std::vector<int16_t> a = live.sink->pump(256);
            for (size_t i = 2; i + 2 < a.size(); i += 2) worst = std::max(worst, std::abs(static_cast<int>(a[i]) - a[i - 2]));
        }
        CHECK(live.target->synth().stats().render_errors == 0);
        live.out->close();
        return worst;
    };
    const int natural = largest_step(false), swept = largest_step(true);
    std::printf("  volume sweep 100 to 40 percent: largest sample-to-sample step %d (same note, no sweep: %d)\n", swept, natural);
    CHECK(swept <= natural + natural / 4);   // the steps of Sonivox's master volume cause no jump
}

// ---- DLS sound banks ----------------------------------------------------------------------------------------------------------

static void put16(std::vector<uint8_t>& v, unsigned x) { v.push_back(x & 255); v.push_back((x >> 8) & 255); }
static void put32(std::vector<uint8_t>& v, uint32_t x) { put16(v, x & 0xffff); put16(v, x >> 16); }
static void putid(std::vector<uint8_t>& v, const char* id) { v.insert(v.end(), id, id + 4); }
static std::vector<uint8_t> chunk(const char* id, const std::vector<uint8_t>& body)
{
    std::vector<uint8_t> v;
    putid(v, id);
    put32(v, static_cast<uint32_t>(body.size()));
    v.insert(v.end(), body.begin(), body.end());
    if (body.size() & 1) v.push_back(0);
    return v;
}
static std::vector<uint8_t> list(const char* form, const std::vector<uint8_t>& body)
{
    std::vector<uint8_t> inner;
    putid(inner, form);
    inner.insert(inner.end(), body.begin(), body.end());
    return chunk("LIST", inner);
}
static void append(std::vector<uint8_t>& v, const std::vector<uint8_t>& more) { v.insert(v.end(), more.begin(), more.end()); }

// A minimal valid DLS bank written by the test (no third-party file): one instrument (bank 0, program 0, all keys), one
// sample (441 Hz sine at 22,050 Hz, a second long, unity note 60), one articulation. `rate_hz` is the pitch of the sine.
static std::vector<uint8_t> make_test_dls(int program = 0, int bank = 0)
{
    std::vector<uint8_t> body;
    std::vector<uint8_t> t;
    put32(t, 1);
    append(body, chunk("colh", t));
    // instrument
    std::vector<uint8_t> ins;
    t.clear(); put32(t, 1); put32(t, static_cast<uint32_t>(bank)); put32(t, static_cast<uint32_t>(program));
    append(ins, chunk("insh", t));
    std::vector<uint8_t> rgn;
    t.clear(); put16(t, 0); put16(t, 127); put16(t, 0); put16(t, 127); put16(t, 0); put16(t, 0);   // rgnh: keys 0-127, velocities 0-127
    append(rgn, chunk("rgnh", t));
    t.clear(); put16(t, 0); put16(t, 0); put32(t, 1); put32(t, 0);   // wlnk: wave number 0
    append(rgn, chunk("wlnk", t));
    append(ins, list("lrgn", list("rgn ", rgn)));
    std::vector<uint8_t> art;
    t.clear(); put32(t, 8); put32(t, 1);                      // art1: one connection: EG1 release time
    put16(t, 0); put16(t, 0); put16(t, 0x0209); put16(t, 0); put32(t, static_cast<uint32_t>(-2000) << 16);
    append(art, chunk("art1", t));
    append(ins, list("lart", art));
    append(body, list("lins", list("ins ", ins)));
    // pool table and wave pool
    t.clear(); put32(t, 8); put32(t, 1); put32(t, 0);
    append(body, chunk("ptbl", t));
    std::vector<uint8_t> wave;
    t.clear(); put16(t, 1); put16(t, 1); put32(t, 22050); put32(t, 44100); put16(t, 2); put16(t, 16);   // fmt: 16-bit mono PCM
    append(wave, chunk("fmt ", t));
    t.clear(); put32(t, 20); put16(t, 60); put16(t, 0); put32(t, 0); put32(t, 0); put32(t, 0);          // wsmp: unity note 60, no loop
    append(wave, chunk("wsmp", t));
    t.clear();
    for (int i = 0; i < 22050; ++i) put16(t, static_cast<unsigned>(static_cast<int16_t>(std::lround(12000.0 * std::sin(2.0 * 3.14159265358979 * 441.0 * i / 22050.0)))) & 0xffff);
    append(wave, chunk("data", t));
    append(body, list("wvpl", list("wave", wave)));
    // a trailing info list (Sonivox's parser reads a chunk header past the end of some lists)
    t.clear(); putid(t, "INAM"); put32(t, 4); putid(t, "test");
    append(body, list("INFO", std::vector<uint8_t>(t.begin() + 0, t.end())));
    std::vector<uint8_t> file;
    putid(file, "RIFF");
    put32(file, static_cast<uint32_t>(body.size() + 4));
    putid(file, "DLS ");
    append(file, body);
    return file;
}

// Zero crossings of the left channel between 0.05 s and 0.30 s after the key went down: a measure of pitch.
static int crossings(const std::vector<int16_t>& stereo)
{
    int count = 0;
    const size_t from = 1103, to = 6615;   // frames
    for (size_t f = from + 1; f < to && f * 2 < stereo.size(); ++f)
        if ((stereo[(f - 1) * 2] < 0) != (stereo[f * 2] < 0)) ++count;
    return count;
}

static int note_crossings(Rig& r, int note)
{
    r.out->send_short(pack(0x90, note, 100));
    r.sink->pump(256);                   // the render thread installs a changed bank first, then reads the note
    std::vector<int16_t> a;
    {
        std::vector<int16_t> b = r.sink->pump(6615);
        a = b;
    }
    r.out->send_short(pack(0x80, note, 0));
    r.sink->pump(8820);
    return crossings(a);
}

static void test_dls()
{
    const std::vector<uint8_t> bank = make_test_dls();
    Rig r;
    SynthSettings& s = r.target->synth().settings();
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 0));
    std::string error;
    // 1. Without a bank: the built-in piano. (261 Hz: about 130 crossings in the window; plus overtones.)
    CHECK(!s.dls.loaded() && s.dls.name().empty());
    const int builtin60 = note_crossings(r, 60);
    // 2. Load the bank while the synth plays: the render thread installs it.
    CHECK(s.dls.load_memory(bank.data(), bank.size(), "test-bank.dls", error));
    CHECK(error.empty() && s.dls.loaded() && s.dls.name() == "test-bank.dls");
    const int dls60 = note_crossings(r, 60);
    const int dls72 = note_crossings(r, 72);
    std::printf("  zero crossings per 0.25 s: built-in piano note 60 = %d; test bank (441 Hz sine) note 60 = %d, note 72 = %d (expected about 220 and 441)\n",
        builtin60, dls60, dls72);
    CHECK(dls60 > 200 && dls60 < 240);
    CHECK(dls72 > 400 && dls72 < 480);        // an octave up
    CHECK(std::abs(builtin60 - dls60) > 20 || std::abs(builtin60 - 220) > 20);
    // The channel kept its settings through the swap (program 0 was set before the bank came).
    CHECK(r.target->synth().stats().render_errors == 0);
    // 3. Not a DLS file, empty, truncated, too large: plain error, the loaded bank stays.
    std::vector<uint8_t> junk(5000);
    for (size_t i = 0; i < junk.size(); ++i) junk[i] = static_cast<uint8_t>(i * 37 + 11);
    CHECK(!s.dls.load_memory(junk.data(), junk.size(), "junk", error));
    CHECK(error == "This file is not a DLS sound bank.");
    CHECK(!s.dls.load_memory(junk.data(), 0, "empty", error) && !error.empty());
    std::vector<uint8_t> wave(bank.begin(), bank.begin() + 12);
    wave[8] = 'W'; wave[9] = 'A'; wave[10] = 'V'; wave[11] = 'E';
    CHECK(!s.dls.load_memory(wave.data(), wave.size(), "wave", error) && error == "This file is not a DLS sound bank.");
    std::vector<uint8_t> cut(bank.begin(), bank.begin() + bank.size() / 2);
    CHECK(!s.dls.load_memory(cut.data(), cut.size(), "cut", error));
    std::printf("  truncated bank: \"%s\"\n", error.c_str());
    CHECK(!error.empty());
    CHECK(!s.dls.load_memory(junk.data(), static_cast<size_t>(DlsBank::kMaxFileBytes) + 1, "huge", error));
    CHECK(error.find("too large") != std::string::npos);
    std::vector<uint8_t> wrong = bank;       // a DLS header with the sample format changed to something Sonivox cannot play
    for (size_t i = 0; i + 8 < wrong.size(); ++i)
        if (std::memcmp(&wrong[i], "fmt ", 4) == 0) { wrong[i + 8] = 3; break; }   // float format
    CHECK(!s.dls.load_memory(wrong.data(), wrong.size(), "float", error));
    CHECK(error.find("cannot use") != std::string::npos);
    CHECK(s.dls.loaded() && s.dls.name() == "test-bank.dls");
    CHECK(std::abs(note_crossings(r, 72) - dls72) < 30);   // still the bank
    // 4. Back to the built-in sounds.
    s.dls.clear();
    CHECK(!s.dls.loaded() && s.dls.name().empty());
    const int back60 = note_crossings(r, 60);
    CHECK(std::abs(back60 - builtin60) < 12);
    CHECK(r.target->synth().stats().render_errors == 0);
    // 5. A bank loaded before the synth opens is used from the first note; closing releases it from the stream.
    CHECK(s.dls.load_memory(bank.data(), bank.size(), "again.dls", error));
    r.out->close();
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 0));
    CHECK(note_crossings(r, 60) > 200);
    r.out->close();
    CHECK(s.dls.loaded());                   // the holder keeps the bank for the next open
    // 6. Through a file descriptor (a temporary file), the way the phone reads the file.
    FILE* f = std::tmpfile();
    if (f) {
        CHECK(std::fwrite(bank.data(), 1, bank.size(), f) == bank.size());
        std::fflush(f);
        s.dls.clear();
        DlsBank::LoadResult res = s.dls.load_fd(fileno(f), "from-fd.dls", error);
        CHECK(res == DlsBank::kLoaded && s.dls.name() == "from-fd.dls");
        // a descriptor that cannot be read at an offset (a pipe) is reported so the caller can copy it first
        int p[2];
        if (pipe(p) == 0) {
            CHECK(s.dls.load_fd(p[0], "pipe", error) == DlsBank::kNotSeekable);
            close(p[0]); close(p[1]);
        }
        std::fclose(f);
    } else {
        std::printf("  (no temporary file here; the file-descriptor load was not tested)\n");
    }
    s.dls.clear();
    // 7. Drum and bank mapping: a bank whose instrument says bank 0x7900 (as Sonivox itself names it) works as well.
    const std::vector<uint8_t> prog5 = make_test_dls(5, 0);
    CHECK(s.dls.load_memory(prog5.data(), prog5.size(), "p5.dls", error));
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 5, 0));
    CHECK(note_crossings(r, 60) > 200);      // program 5 is in the bank
    r.out->send_short(pack(0xC0, 6, 0));
    CHECK(note_crossings(r, 60) < 200 || note_crossings(r, 60) > 240);   // program 6 is not: the built-in sound
    r.out->close();
    s.dls.clear();
}

// ---- Bank Select and the DLS (prompt 013, step 3.4) ------------------------------------------------------------------------
// A file that sends Bank Select MSB 0 (CC 0 = 0) before Program Change used to get the built-in sound although a DLS bank with
// that instrument was loaded: Sonivox looks a DLS instrument up by the channel's exact bank, and the player keeps a DLS's
// General MIDI bank 0 in Sonivox's default bank 0x79 (drum kits in 0x78). Zero crossings tell the bank's 441 Hz sine (about
// 220 in the measured window) from the built-in sound.
static int channel_crossings(Rig& r, int channel, int note)
{
    r.out->send_short(pack(0x90 | channel, note, 100));
    r.sink->pump(256);
    std::vector<int16_t> a = r.sink->pump(6615);
    r.out->send_short(pack(0x80 | channel, note, 0));
    r.sink->pump(8820);
    return crossings(a);
}

static bool is_bank_sound(int crossings_count) { return crossings_count > 200 && crossings_count < 240; }

static void test_dls_bank_select()
{
    const std::vector<uint8_t> bank = make_test_dls();                                  // melodic bank 0, program 0
    const std::vector<uint8_t> kit = make_test_dls(0, static_cast<int>(0x80000000u));   // a drum kit (bank bit 31), program 0
    std::string error;
    {
        Rig r;
        SynthSettings& s = r.target->synth().settings();
        CHECK(r.out->open(0).ok());
        r.out->send_short(pack(0xC6, 6, 0));
        const int builtin6 = channel_crossings(r, 6, 60);                // the built-in program 6, for comparison
        CHECK(s.dls.load_memory(bank.data(), bank.size(), "bank.dls", error));
        // 1. no Bank Select (the channel starts in the default bank), program 0
        r.out->send_short(pack(0xC0, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 0, 60)));
        // 2. CC0 = 0 (bank 0), then Program Change: the reported case
        r.out->send_short(pack(0xB1, 0, 0));
        r.out->send_short(pack(0xC1, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 1, 60)));
        // 3. CC0 = 0 and CC32 = 0
        r.out->send_short(pack(0xB2, 0, 0));
        r.out->send_short(pack(0xB2, 32, 0));
        r.out->send_short(pack(0xC2, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 2, 60)));
        // 4. CC0 = 121 (0x79, the default bank by its own number)
        r.out->send_short(pack(0xB3, 0, 121));
        r.out->send_short(pack(0xC3, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 3, 60)));
        // 5. a bank the DLS lacks (GS/XG style: MSB 0 with LSB 5, or MSB 8): the General MIDI instrument of the same program
        r.out->send_short(pack(0xB4, 0, 0));
        r.out->send_short(pack(0xB4, 32, 5));
        r.out->send_short(pack(0xC4, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 4, 60)));
        r.out->send_short(pack(0xB5, 0, 8));
        r.out->send_short(pack(0xC5, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 5, 60)));
        // 6. a program the DLS does not have still plays the built-in sound, with or without Bank Select
        r.out->send_short(pack(0xC6, 6, 0));
        const int after6 = channel_crossings(r, 6, 60);
        std::printf("  program 6 crossings: built-in %d, with bank loaded %d\n", builtin6, after6);
        CHECK(std::abs(after6 - builtin6) < 20);
        r.out->send_short(pack(0xB7, 0, 0));
        r.out->send_short(pack(0xC7, 6, 0));
        CHECK(std::abs(channel_crossings(r, 7, 60) - builtin6) < 20);
        // 7. Bank Select after the Program Change changes nothing until the next Program Change (MIDI rule)
        r.out->send_short(pack(0xC8, 0, 0));
        r.out->send_short(pack(0xB8, 0, 0));
        CHECK(is_bank_sound(channel_crossings(r, 8, 60)));
        CHECK(r.target->synth().stats().render_errors == 0);
        r.out->close();
        s.dls.clear();
    }
    {
        // 8. The bank is loaded after the Bank Select and Program Change: every channel looks its instrument up again
        Rig r;
        SynthSettings& s = r.target->synth().settings();
        CHECK(r.out->open(0).ok());
        r.out->send_short(pack(0xB0, 0, 0));
        r.out->send_short(pack(0xC0, 0, 0));
        r.out->send_short(pack(0xC1, 0, 0));
        CHECK(!is_bank_sound(channel_crossings(r, 0, 60)));              // built-in piano
        CHECK(s.dls.load_memory(bank.data(), bank.size(), "late.dls", error));
        r.sink->pump(256);
        CHECK(is_bank_sound(channel_crossings(r, 0, 60)));              // the loaded bank, after CC0 = 0 and Program Change
        CHECK(is_bank_sound(channel_crossings(r, 1, 60)));              // channel without Bank Select
        s.dls.clear();
        r.sink->pump(256);
        CHECK(!is_bank_sound(channel_crossings(r, 0, 60)));             // removed: built-in again
        r.out->close();
    }
    {
        // 9. Drums on channel 10: the drum kit of the DLS, with and without Bank Select MSB 0
        Rig r;
        SynthSettings& s = r.target->synth().settings();
        CHECK(r.out->open(0).ok());
        const int builtin_drum = channel_crossings(r, 9, 60);
        CHECK(s.dls.load_memory(kit.data(), kit.size(), "kit.dls", error));
        r.sink->pump(256);
        const int kit_plain = channel_crossings(r, 9, 60);
        r.out->send_short(pack(0xB9, 0, 0));
        r.out->send_short(pack(0xC9, 0, 0));
        const int kit_cc0 = channel_crossings(r, 9, 60);
        r.out->send_short(pack(0xB9, 0, 0));
        r.out->send_short(pack(0xB9, 32, 0));
        r.out->send_short(pack(0xC9, 0, 0));
        const int kit_cc0_lsb = channel_crossings(r, 9, 60);
        std::printf("  drum crossings: built-in %d, kit %d, kit after CC0=0 %d, after CC0=0 CC32=0 %d\n", builtin_drum, kit_plain, kit_cc0, kit_cc0_lsb);
        CHECK(is_bank_sound(kit_plain));                                 // the kit is heard
        CHECK(is_bank_sound(kit_cc0) && is_bank_sound(kit_cc0_lsb));
        // the drum kit is not given to a melodic channel
        r.out->send_short(pack(0xC0, 0, 0));
        CHECK(!is_bank_sound(channel_crossings(r, 0, 60)));
        CHECK(r.target->synth().stats().render_errors == 0);
        r.out->close();
        s.dls.clear();
    }
}

// The loader thread publishes and removes banks while the render thread plays notes: no race (run under ThreadSanitizer),
// no render error, and everything is released in the end.
static void test_dls_load_while_playing()
{
    const std::vector<uint8_t> bank = make_test_dls();
    Rig r;
    SynthSettings& s = r.target->synth().settings();
    CHECK(r.out->open(0).ok());
    std::atomic<bool> stop(false);
    std::atomic<int> loads(0);
    std::thread loader([&]() {
        std::string error;
        for (int i = 0; i < 40 && !stop.load(); ++i) {
            if (s.dls.load_memory(bank.data(), bank.size(), "loop.dls", error)) ++loads;
            if (i % 3 == 2) s.dls.clear();
        }
    });
    int rendered = 0;
    while (loads.load() < 40 && rendered < 20000) {
        r.out->send_short(pack(0x90, 48 + rendered % 24, 100));
        r.sink->pump(256);
        r.out->send_short(pack(0x80, 48 + rendered % 24, 0));
        ++rendered;
    }
    stop = true;
    loader.join();
    r.sink->pump(2048);
    std::printf("  loaded %d banks while %d buffers were played\n", loads.load(), rendered);
    CHECK(loads.load() > 0);
    CHECK(r.target->synth().stats().render_errors == 0);
    r.out->close();
    s.dls.clear();
}

// ---- information: how long one buffer takes with many voices sounding ------------------------------------------------------

static void benchmark()
{
    const int frames = 2 * SonivoxSynth::kBlockFrames;   // the buffer the OpenSL ES sink uses: 256 frames
    const double buffer_ms = 1000.0 * frames / SonivoxSynth::kSampleRate;
    std::printf("INFORMATION (never a failure): time to render one %d-frame buffer (%.2f ms of audio at %d Hz), single thread, "
                "sustained notes on 15 channels with different instruments, drums excluded\n", frames, buffer_ms, SonivoxSynth::kSampleRate);
    const int counts[] = {64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65535};   // the build allows 65535 (16384 since an earlier change)
    static const int programs[15] = {19, 48, 49, 52, 53, 54, 56, 57, 61, 68, 71, 73, 80, 81, 89};
    for (int n : counts) {
        if (n > SonivoxSynth::max_voices()) {
            std::printf("  N=%4d: skipped (this build allows at most %d voices)\n", n, SonivoxSynth::max_voices());
            continue;
        }
        Rig r(1 << 17);
        r.target->synth().settings().set_voice_limit(n);
        if (!r.out->open(0).ok()) { std::printf("  N=%4d: could not open the synth\n", n); continue; }
        int channels[15], c = 0;
        for (int ch = 0; ch < 16; ++ch) if (ch != 9) channels[c++] = ch;
        std::vector<uint8_t> bytes;
        for (int i = 0; i < 15; ++i) { bytes.push_back(static_cast<uint8_t>(0xC0 | channels[i])); bytes.push_back(static_cast<uint8_t>(programs[i])); }
        const int wanted = n + n / 3 + 16;
        int sent = 0;
        for (int pass = 0; pass < 3 && sent < wanted; ++pass)
            for (int note = 12; note < 128 && sent < wanted; ++note)
                for (int i = 0; i < 15 && sent < wanted; ++i, ++sent) {
                    bytes.push_back(static_cast<uint8_t>(0x90 | channels[i]));
                    bytes.push_back(static_cast<uint8_t>(note));
                    bytes.push_back(static_cast<uint8_t>(40 + (note + i) % 40));
                }
        for (size_t at = 0; at < bytes.size(); at += 30000)
            r.target->synth().push(bytes.data() + at, std::min<size_t>(30000, bytes.size() - at));
        std::vector<int16_t> out(static_cast<size_t>(frames) * 2);
        for (int i = 0; i < 12; ++i) r.sink->render_block(out.data(), frames);   // the notes start; warm-up
        const int measured = 100;
        double total = 0, worst = 0;
        for (int i = 0; i < measured; ++i) {
            const Clock::time_point t = Clock::now();
            r.sink->render_block(out.data(), frames);
            const double ms = ms_since(t);
            total += ms;
            worst = std::max(worst, ms);
        }
        const SynthStats st = r.target->synth().stats();
        const double avg = total / measured;
        std::printf("  N=%4d: %5u voices sounding, average %8.3f ms, worst %8.3f ms per buffer = %7.1f %% (average) and %7.1f %% (worst) of real time%s\n",
            n, st.voices, avg, worst, 100.0 * avg / buffer_ms, 100.0 * worst / buffer_ms, st.render_errors ? "  (render errors!)" : "");
        if (n >= 2048) {   // lowering the limit to 64 while these voices sound (the glue mutes the oldest above it)
            r.target->synth().settings().set_voice_limit(64);
            const Clock::time_point t = Clock::now();
            r.sink->render_block(out.data(), frames);
            std::printf("         then the limit lowered to 64 while %u voices sounded: that buffer took %.3f ms\n", st.voices, ms_since(t));
        }
        r.out->close();
    }
    std::printf("  (over 100 %% means this many voices cannot be played in real time on this machine)\n");
}

// ---- stress: how many MIDI events per second one synth keeps up with (information, never a failure) ------------------------
// Offline (no sound card, as fast as the CPU allows): a generated dense stream of note-on/note-off pairs (random keys and
// channels, each note held `hold_ms`) is fed buffer by buffer; every render call of one 256-frame buffer is timed. A buffer
// is "late" when it took longer than the 11.61 ms of audio it made. Prints one line per event rate:
//   rate events/s, voices (average sounding), buffers, late buffers, average and worst render ms, and the split of the
//   time into handing MIDI to Sonivox (parse, note start, voice stealing) and mixing (EAS_Render).
static bool g_stress_governor = false;   // --governor before --stress: the overload governor is on during the run

static std::vector<uint32_t> stress(int limit, const char* dls_path, int hold_ms, const std::vector<int>& rates, double seconds)
{
    std::vector<uint32_t> hashes;   // the audio hash of each rate, in order (the voice-bookkeeping test compares them with the original library's)
    const int frames = 2 * SonivoxSynth::kBlockFrames;
    const double buffer_ms = 1000.0 * frames / SonivoxSynth::kSampleRate;
    std::printf("STRESS voice limit %d, %s, notes held %d ms, %.0f s of audio per rate, buffer %.2f ms\n", limit,
        dls_path ? dls_path : "built-in sounds", hold_ms, seconds, buffer_ms);
    std::printf("  %9s %7s %6s %6s %8s %8s %7s %7s %8s\n", "events/s", "voices", "bufs", "late", "avg ms", "worst ms", "parse%", "mix%", "load%");
    static const int programs[15] = {0, 19, 48, 49, 52, 53, 54, 56, 57, 61, 68, 71, 73, 80, 89};
    for (int rate : rates) {
        Rig r(1 << 18);
        if (g_stress_governor) r.target->synth().set_overload_governor(true);   // --governor: the real route's setting, on the wall clock
        SynthSettings& s = r.target->synth().settings();
        s.set_voice_limit(limit);
        s.set_steal_rule(g_stress_steal_rule);   //
        if (g_stress_no_cheap_steal) s.set_cheap_steal_when_behind(false);
        s.set_same_key_limit(g_stress_key_limit);   
        // the default queue rule stops a block's hand-over when the block's real time is used up and gives the rest to the next
        // block. Off here, so the hashes never depend on the time (with one push a buffer it could not cut them in any case).
        r.target->synth().set_behind_for_test(g_stress_behind);
        if ((g_stress_no_cheap_steal || g_stress_behind > 0) && !g_stress_keep_time_limit) r.target->synth().set_handover_time_limit(false);
        // the output's watchdog calls the output lost when no block came for 2 s, and what is sent until it sees a new block is
        // dropped. Under load one block here took 2.3 s of real time, so most of a run's notes were gone and the hash was another one: that
        // was the unsteadiness. There is no real output here, so its time is a day.
        r.target->set_stall_ms(g_stress_watchdog_ms > 0 ? g_stress_watchdog_ms : 86400000);
        if (g_stress_watchdog_ms > 0) r.target->set_watchdog_period_ms(3);
        int stall_block = 0;
        if (g_stress_stall_ms > 0) r.target->synth().set_mix_cost_for_test([&stall_block]() { if (++stall_block % 64 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(g_stress_stall_ms)); });
        int64_t test_ns = 1000000000;   // (g_stress_test_clock)
        uint32_t readings = 0;
        const int test_clock = g_stress_test_clock;
        if (test_clock != kRealClock) {
            // The synth reads this clock before every 8th message it hands over and a few times more in each block; a prime step spreads the stalls.
            r.target->synth().set_handover_clock_for_test([&test_ns, &readings, test_clock]() { if (test_clock == kStallHandOver && ++readings % 997 == 0) test_ns += 30000000; return test_ns; });
            if (test_clock == kStallMixing) r.target->synth().set_mix_cost_for_test([&stall_block, &test_ns]() { if (++stall_block % 64 == 0) test_ns += 30000000; });   // 64 is even: the callback's second and last block
        }
        std::string error;
        if (dls_path) {
            FILE* f = std::fopen(dls_path, "rb");
            if (!f) { std::printf("  cannot open %s\n", dls_path); return hashes; }
            DlsBank::LoadResult res = s.dls.load_fd(fileno(f), "stress.dls", error);
            std::fclose(f);
            if (res != DlsBank::kLoaded) { std::printf("  DLS not loaded: %s\n", error.c_str()); return hashes; }
        }
        if (!r.out->open(0).ok()) { std::printf("  could not open the synth\n"); return hashes; }
        int channels[15], c = 0;
        for (int ch = 0; ch < 16; ++ch) if (ch != 9) channels[c++] = ch;
        std::vector<uint8_t> setup;
        for (int i = 0; i < 15; ++i) { setup.push_back(static_cast<uint8_t>(0xC0 | channels[i])); setup.push_back(static_cast<uint8_t>(programs[i])); }
        r.target->synth().push(setup.data(), setup.size());
        const int total_buffers = static_cast<int>(seconds * SonivoxSynth::kSampleRate / frames);
        const int warm = 40;
        const int hold_buffers = std::max(1, static_cast<int>(hold_ms / buffer_ms));
        struct Off { uint8_t status, note; };
        std::vector<std::vector<Off> > offs(static_cast<size_t>(total_buffers + warm + hold_buffers + 2));
        uint32_t rng = 12345;
        auto next = [&rng]() { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
        double carry = 0;
        std::vector<int16_t> out(static_cast<size_t>(frames) * 2);
        std::vector<uint8_t> bytes;
        int late = 0, measured = 0;
        double total_ms = 0, worst = 0, voices_sum = 0;
        uint32_t hash = 2166136261u;   // FNV-1a of every sample: the same stream must give the same audio after any change to the synth
        uint32_t handed = 2166136261u;   // FNV-1a of the bytes handed to Sonivox by the end of each buffer: tells a late hand-over from a change inside the library
        SynthStats before;
        for (int b = 0; b < total_buffers + warm; ++b) {
            bytes.clear();
            for (const Off& o : offs[static_cast<size_t>(b)]) { bytes.push_back(o.status); bytes.push_back(o.note); bytes.push_back(0); }
            carry += rate / 2.0 * buffer_ms / 1000.0;
            const int pairs = static_cast<int>(carry);
            carry -= pairs;
            for (int i = 0; i < pairs; ++i) {
                const uint8_t ch = static_cast<uint8_t>(channels[next() % 15]);
                const uint8_t note = static_cast<uint8_t>(21 + next() % 88);
                bytes.push_back(static_cast<uint8_t>(0x90 | ch)); bytes.push_back(note); bytes.push_back(static_cast<uint8_t>(30 + next() % 90));
                offs[static_cast<size_t>(b + hold_buffers)].push_back(Off{static_cast<uint8_t>(0x80 | ch), note});
            }
            const size_t piece = test_clock != kRealClock ? 3 : 30000;   // one message a push (all are 3 bytes long), or all in one
            for (size_t at = 0; at < bytes.size(); at += piece)
                r.target->synth().push(bytes.data() + at, std::min<size_t>(piece, bytes.size() - at));
            if (g_stress_stall_ms > 0 && b % 32 == 5) std::this_thread::sleep_for(std::chrono::milliseconds(g_stress_stall_ms));   // the messages wait
            const Clock::time_point t = Clock::now();
            r.sink->render_block(out.data(), frames);
            const double ms = ms_since(t);
            if (g_stress_stall_ms > 0 && b % 32 == 21) std::this_thread::sleep_for(std::chrono::milliseconds(g_stress_stall_ms));   // the next messages come late
            for (size_t k = 0; k < out.size(); ++k) { hash ^= static_cast<uint16_t>(out[k]); hash *= 16777619u; }
            handed ^= static_cast<uint32_t>(r.target->synth().stats().bytes_rendered); handed *= 16777619u;
            if (b == warm - 1) before = r.target->synth().stats();
            if (b >= warm) {
                ++measured;
                total_ms += ms;
                worst = std::max(worst, ms);
                if (ms > buffer_ms) ++late;
                voices_sum += r.target->synth().stats().voices;
            }
        }
        const SynthStats st = r.target->synth().stats();
        const double parse = static_cast<double>(st.drain_us - before.drain_us), mix = static_cast<double>(st.eas_us - before.eas_us);
        const double sum = std::max(1.0, parse + mix);
        std::printf("  %9d %7.0f %6d %6d %8.3f %8.3f %6.0f%% %6.0f%% %7.0f%%%s\n", rate, voices_sum / measured, measured, late, total_ms / measured, worst,
            100.0 * parse / sum, 100.0 * mix / sum, 100.0 * total_ms / measured / buffer_ms, st.overflow_writes ? "  (ring overflow!)" : "");
        std::printf("            audio hash %08x, hand-over %08x (in %llu, no output %llu, dropped %llu, refused %llu, cut %llu, queue rule %d, tables adopted %u)", hash, handed,
            static_cast<unsigned long long>(st.bytes_in), static_cast<unsigned long long>(st.no_output_drops), static_cast<unsigned long long>(st.queue_dropped()), static_cast<unsigned long long>(st.evbuf.refused()),
            static_cast<unsigned long long>(st.handover_cut_blocks), s.queue_rule.load() >= 0 ? s.queue_rule.load() : s.evbuf_when_full.load(), r.target->synth().voice_rooms_adopted_for_test());
        g_stress_cut_blocks = st.handover_cut_blocks;
        g_stress_no_output = st.no_output_drops;
        if (g_stress_governor) std::printf("   governor: voices shed %llu, buffers with the governor active %llu, notes stolen %llu",
            static_cast<unsigned long long>(st.voices_shed), static_cast<unsigned long long>(st.governor_buffers), static_cast<unsigned long long>(st.notes_stolen));
        std::printf("\n");
        std::fflush(stdout);
        r.out->close();
        s.dls.clear();
        hashes.push_back(hash);
    }
    return hashes;
}

// ---- scan a MIDI file for the Bank Select / Program Change messages it sends (information only) ------------------------------
// Prints, per channel: the Bank Select values (CC 0 and CC 32) and the Program Changes with the bank in force, and the number
// of notes; also the SysEx kinds (GM / GS / XG reset). Nothing of the file's content other than these counts is printed.
// Used on the phone to read a user file in place (it is never copied).
static int scan_midi_banks(const char* path)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::printf("cannot open %s\n", path); return 1; }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    if (d.size() < 14 || std::memcmp(d.data(), "MThd", 4) != 0) { std::printf("not a standard MIDI file (%zu bytes)\n", d.size()); return 1; }
    const int tracks = (d[10] << 8) | d[11];
    std::printf("MIDI file: %zu bytes, format %d, %d tracks\n", d.size(), (d[8] << 8) | d[9], tracks);
    struct Ch { std::map<int, long> cc0, cc32; std::map<std::string, long> programs; long notes = 0; int msb = -1, lsb = -1; };
    Ch ch[16];
    long sysex_gm = 0, sysex_gs = 0, sysex_xg = 0, sysex_other = 0;
    size_t pos = 8 + ((d[4] << 24) | (d[5] << 16) | (d[6] << 8) | d[7]);
    for (int t = 0; t < tracks && pos + 8 <= d.size(); ++t) {
        if (std::memcmp(&d[pos], "MTrk", 4) != 0) break;
        size_t len = (static_cast<size_t>(d[pos + 4]) << 24) | (d[pos + 5] << 16) | (d[pos + 6] << 8) | d[pos + 7];
        size_t p = pos + 8, end = std::min(d.size(), p + len);
        pos = end;
        int running = 0;
        auto vlq = [&](uint32_t& v) { v = 0; for (int i = 0; i < 4 && p < end; ++i) { uint8_t b = d[p++]; v = (v << 7) | (b & 0x7f); if (!(b & 0x80)) break; } };
        while (p < end) {
            uint32_t delta; vlq(delta);
            if (p >= end) break;
            int status = d[p];
            if (status & 0x80) { ++p; if (status < 0xF0) running = status; } else status = running;
            if (status == 0xFF) { if (p >= end) break; ++p; uint32_t l; vlq(l); p += l; running = 0; continue; }
            if (status == 0xF0 || status == 0xF7) {
                uint32_t l; vlq(l);
                const uint8_t* s = p + l <= d.size() ? &d[p] : nullptr;
                if (s && l >= 4 && s[0] == 0x7E && s[2] == 0x09) ++sysex_gm;
                else if (s && l >= 3 && s[0] == 0x41) ++sysex_gs;
                else if (s && l >= 3 && s[0] == 0x43) ++sysex_xg;
                else ++sysex_other;
                p += l; running = 0; continue;
            }
            const int kind = status & 0xF0, c = status & 0x0F;
            const int need = (kind == 0xC0 || kind == 0xD0) ? 1 : 2;
            if (p + need > end) break;
            const int d1 = d[p], d2 = need == 2 ? d[p + 1] : 0;
            p += need;
            if (kind == 0xB0 && d1 == 0) { ch[c].msb = d2; ++ch[c].cc0[d2]; }
            else if (kind == 0xB0 && d1 == 32) { ch[c].lsb = d2; ++ch[c].cc32[d2]; }
            else if (kind == 0xC0) {
                char key[64];
                std::snprintf(key, sizeof(key), "bank %d/%d program %d", ch[c].msb, ch[c].lsb, d1);
                ++ch[c].programs[key];
            } else if (kind == 0x90 && d2 > 0) ++ch[c].notes;
        }
    }
    for (int c = 0; c < 16; ++c) {
        if (ch[c].notes == 0 && ch[c].programs.empty() && ch[c].cc0.empty()) continue;
        std::printf("channel %2d: %ld notes; CC0 values:", c + 1, ch[c].notes);
        for (auto& kv : ch[c].cc0) std::printf(" %d(x%ld)", kv.first, kv.second);
        std::printf("; CC32 values:");
        for (auto& kv : ch[c].cc32) std::printf(" %d(x%ld)", kv.first, kv.second);
        std::printf("; program changes:");
        for (auto& kv : ch[c].programs) std::printf(" [%s x%ld]", kv.first.c_str(), kv.second);
        std::printf("\n");
    }
    std::printf("SysEx: GM reset-type %ld, Roland/GS-type %ld, Yamaha/XG-type %ld, other %ld\n", sysex_gm, sysex_gs, sysex_xg, sysex_other);
    return 0;
}

#ifdef __ANDROID__
// ---- stress with the REAL audio output (Android only; makes sound) ----------------------------------------------------------
// --stress-live <limit> <hold_ms> <seconds> <dls|-> <rate> [rate ...]: like --stress, but the audio thread is the real OpenSL ES
// callback and a producer thread (this one) feeds the events at the real pace in 5 ms slices. Reports, per rate, the buffers the
// callback made, how many took longer than the audio they made (slow_buffers: the deadline missed), the longest buffer, and
// the time split. Volume is set to 20 percent.
static void stress_live(int limit, const char* dls_path, int hold_ms, double seconds, const std::vector<int>& rates)
{
    std::printf("LIVE STRESS (real OpenSL ES), voice limit %d, %s, notes held %d ms, %.0f s per rate\n", limit, dls_path ? dls_path : "built-in sounds", hold_ms, seconds);
    std::printf("  %9s %7s %6s %6s %9s %9s %7s %7s %s\n", "events/s", "voices", "bufs", "slow", "avg ms", "max ms", "parse%", "mix%", "dropped");
    static const int programs[15] = {0, 19, 48, 49, 52, 53, 54, 56, 57, 61, 68, 71, 73, 80, 89};
    // Experiment: MIDIBN_SPIN=n starts n busy threads (a diagnostic of CPU frequency scaling, never used by the player).
    std::atomic<bool> spin_stop(false);
    std::vector<std::thread> spinners;
    if (const char* spin = std::getenv("MIDIBN_SPIN"))
        for (int i = 0, n = std::atoi(spin); i < n; ++i)
            spinners.emplace_back([&spin_stop]() { volatile uint64_t x = 0; while (!spin_stop.load(std::memory_order_relaxed)) x = x + 1; });
    struct SpinGuard { std::atomic<bool>& stop; std::vector<std::thread>& t; ~SpinGuard() { stop = true; for (auto& th : t) th.join(); } } spin_guard{spin_stop, spinners};
    for (int rate : rates) {
        SonivoxRouteTarget target(SonivoxRouteTarget::SinkFactory([](int choice, int* resolved) { return make_audio_sink(choice, resolved); }));
        SynthSettings& s = target.synth().settings();
        s.set_voice_limit(limit);
        s.set_volume_percent(20);
        // MIDIBN_SINK = aaudio | opensl | auto (default opensl, the earlier measurements), MIDIBN_SCALE = 1 | 2 | 4 (the "Sound buffer").
        const char* sink_env = std::getenv("MIDIBN_SINK");
        s.set_sound_output(sink_env && std::strcmp(sink_env, "aaudio") == 0 ? kSoundAAudio : (sink_env && std::strcmp(sink_env, "auto") == 0 ? kSoundAutomatic : kSoundOpenSles));
        if (const char* scale_env = std::getenv("MIDIBN_SCALE")) s.set_buffer_scale(std::atoi(scale_env));
        std::string error;
        if (dls_path) {
            FILE* f = std::fopen(dls_path, "rb");
            if (!f) { std::printf("  cannot open %s\n", dls_path); return; }
            DlsBank::LoadResult res = s.dls.load_fd(fileno(f), "stress.dls", error);
            std::fclose(f);
            if (res != DlsBank::kLoaded) { std::printf("  DLS not loaded: %s\n", error.c_str()); return; }
        }
        if (!target.open(0, error)) { std::printf("  could not open the audio: %s\n", error.c_str()); return; }
        if (rate == rates.front()) {
            const SonivoxRouteTarget::OutputInfo o = target.output_info();
            std::printf("  output: %s, buffer scale %d, callback %d frames, queue %d frames (%.1f ms)%s%s, session id %d\n", o.name, o.buffer_scale, o.callback_frames,
                o.queue_frames, target.queue_latency_ms(), o.note.empty() ? "" : ", NOTE: ", o.note.c_str(), o.session_id);
        }
        int channels[15], c = 0;
        for (int ch = 0; ch < 16; ++ch) if (ch != 9) channels[c++] = ch;
        std::vector<uint8_t> bytes;
        for (int i = 0; i < 15; ++i) { bytes.push_back(static_cast<uint8_t>(0xC0 | channels[i])); bytes.push_back(static_cast<uint8_t>(programs[i])); }
        target.synth().push(bytes.data(), bytes.size());
        struct Off { double at; uint8_t status, note; };
        std::vector<Off> pending;
        uint32_t rng = 4242;
        auto next = [&rng]() { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
        const Clock::time_point start = Clock::now();
        double carry = 0, last = 0;
        SynthStats before;
        bool marked = false;
        for (;;) {
            const double now = ms_since(start) / 1000.0;
            if (now > seconds + 1.0) break;
            if (!marked && now >= 1.0) { before = target.synth().stats(); marked = true; }   // one second of warm-up
            bytes.clear();
            carry += rate / 2.0 * (now - last);
            last = now;
            const int pairs = static_cast<int>(carry);
            carry -= pairs;
            for (size_t i = 0; i < pending.size();) {
                if (pending[i].at <= now) { bytes.push_back(pending[i].status); bytes.push_back(pending[i].note); bytes.push_back(0); pending[i] = pending.back(); pending.pop_back(); }
                else ++i;
            }
            for (int i = 0; i < pairs; ++i) {
                const uint8_t ch = static_cast<uint8_t>(channels[next() % 15]);
                const uint8_t note = static_cast<uint8_t>(21 + next() % 88);
                bytes.push_back(static_cast<uint8_t>(0x90 | ch)); bytes.push_back(note); bytes.push_back(static_cast<uint8_t>(30 + next() % 90));
                pending.push_back(Off{now + hold_ms / 1000.0, static_cast<uint8_t>(0x80 | ch), note});
            }
            for (size_t at = 0; at < bytes.size(); at += 30000)
                target.synth().push(bytes.data() + at, std::min<size_t>(30000, bytes.size() - at));
            usleep(5000);
        }
        const SynthStats st = target.synth().stats();
        const long long xruns = target.output_info().underruns;
        const double parse = static_cast<double>(st.drain_us - before.drain_us), mix = static_cast<double>(st.eas_us - before.eas_us);
        std::printf("  %9d %7u %6llu %6llu %9.3f %9.3f %6.0f%% %6.0f%% %llu writes, system under-runs %lld\n", rate, st.voices, static_cast<unsigned long long>(st.render_calls - before.render_calls),
            static_cast<unsigned long long>(st.slow_buffers - before.slow_buffers), (parse + mix) / std::max<uint64_t>(1, st.render_calls - before.render_calls) / 1000.0,
            st.max_render_us / 1000.0, 100.0 * parse / std::max(1.0, parse + mix), 100.0 * mix / std::max(1.0, parse + mix),
            static_cast<unsigned long long>(st.overflow_writes), xruns);
        std::fflush(stdout);
        target.close();
        s.dls.clear();
    }
}
#endif

// ---- make a dense generated MIDI file (a benchmark input; not a user file) -------------------------------------------------------
// --make-midi <out.mid> <hold_ms> <seconds per section> <rate> [rate ...]: one track, 480 ticks per quarter note at 120 per
// minute (960 ticks per second), one section of `seconds` per rate; note-on/note-off pairs (random keys and channels, drums
// excluded) at `rate` events per second, every note held `hold_ms`.
static int make_midi(const char* path, int hold_ms, int seconds, const std::vector<int>& rates)
{
    std::vector<uint8_t> trk;
    auto vlq = [&trk](uint32_t v) {
        uint8_t b[5]; int n = 0;
        b[n++] = v & 0x7f;
        while ((v >>= 7) > 0) b[n++] = static_cast<uint8_t>((v & 0x7f) | 0x80);
        while (n > 0) trk.push_back(b[--n]);
    };
    static const int programs[15] = {0, 19, 48, 49, 52, 53, 54, 56, 57, 61, 68, 71, 73, 80, 89};
    int channels[15], c = 0;
    for (int ch = 0; ch < 16; ++ch) if (ch != 9) channels[c++] = ch;
    trk.insert(trk.end(), {0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20});   // tempo 500000
    for (int i = 0; i < 15; ++i) { vlq(0); trk.push_back(static_cast<uint8_t>(0xC0 | channels[i])); trk.push_back(static_cast<uint8_t>(programs[i])); }
    struct Off { uint8_t status, note; };
    const int total_ticks = seconds * 960 * static_cast<int>(rates.size());
    const int hold_ticks = std::max(1, hold_ms * 960 / 1000);
    std::vector<std::vector<Off> > offs(static_cast<size_t>(total_ticks + hold_ticks + 2));
    uint32_t rng = 777;
    auto next = [&rng]() { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    double carry = 0;
    uint32_t pending_delta = 0;
    for (int tick = 0; tick < total_ticks + hold_ticks + 1; ++tick) {
        std::vector<uint8_t> chunkbytes;
        bool any = false;
        auto emit = [&](uint8_t a, uint8_t b, uint8_t cc) { vlq(pending_delta); pending_delta = 0; trk.push_back(a); trk.push_back(b); trk.push_back(cc); any = true; };
        for (const Off& o : offs[static_cast<size_t>(tick)]) emit(o.status, o.note, 0);
        if (tick < total_ticks) {
            const int rate = rates[static_cast<size_t>(tick / (seconds * 960))];
            carry += rate / 2.0 / 960.0;
            const int pairs = static_cast<int>(carry);
            carry -= pairs;
            for (int i = 0; i < pairs; ++i) {
                const uint8_t ch = static_cast<uint8_t>(channels[next() % 15]);
                const uint8_t note = static_cast<uint8_t>(21 + next() % 88);
                emit(static_cast<uint8_t>(0x90 | ch), note, static_cast<uint8_t>(30 + next() % 90));
                offs[static_cast<size_t>(tick + hold_ticks)].push_back(Off{static_cast<uint8_t>(0x80 | ch), note});
            }
        }
        (void) any;
        ++pending_delta;
    }
    vlq(pending_delta); trk.insert(trk.end(), {0xFF, 0x2F, 0x00});
    std::vector<uint8_t> file = {'M','T','h','d',0,0,0,6,0,0,0,1,0x01,0xE0,'M','T','r','k',
        static_cast<uint8_t>(trk.size() >> 24), static_cast<uint8_t>(trk.size() >> 16), static_cast<uint8_t>(trk.size() >> 8), static_cast<uint8_t>(trk.size())};
    file.insert(file.end(), trk.begin(), trk.end());
    FILE* f = std::fopen(path, "wb");
    if (!f) { std::printf("cannot write %s\n", path); return 1; }
    std::fwrite(file.data(), 1, file.size(), f);
    std::fclose(f);
    std::printf("wrote %s: %zu bytes, %d section(s) of %d s\n", path, file.size(), static_cast<int>(rates.size()), seconds);
    return 0;
}

// ---- ---------------------------------------------------------------------------------------------------

static void test_due_records_in_queue()
{
    TimedEventQueue q(1024);
    const uint8_t a[3] = {0x90, 60, 100}, b[3] = {0x80, 60, 0};
    CHECK(q.push(1000, a, 3));
    CHECK(q.push(2000, b, 3, true));
    uint32_t ts = 0; size_t len = 0; bool due = true;
    CHECK(q.front(ts, len, &due) && ts == 1000 && len == 3 && !due);
    uint8_t got[3] = {0, 0, 0};
    CHECK(q.copy(0, got, 3) == 3 && got[0] == 0x90);
    q.pop();
    CHECK(q.front(ts, len, &due) && ts == 2000 && len == 3 && due);   // the flag never shows in the length
    CHECK(q.copy(0, got, 3) == 3 && got[0] == 0x80);
    CHECK(q.pending_bytes() == 3 + TimedEventQueue::kHeaderBytes);
    q.discard_pending();
    CHECK(!q.front(ts, len));
    CHECK(q.discarded_bytes() == 3);                                   // counted without the flag bit
}

static bool g_live_now = false;
static bool live_query() { return g_live_now; }

static void test_live_input_skips_fixed_delay()
{
    // Timed events with a long fixed delay (half a second): a file note waits for it, a live MIDI In note does not.
    Rig r(65536, true);
    r.target->synth().set_event_delay_frames(static_cast<int>(kHalfSecond));
    set_sonivox_live_send_query(&live_query);
    CHECK(r.out->open(0).ok());
    r.sink->pump(256);                                                 // the audio clock is anchored
    g_live_now = false;
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    CHECK(peak(r.sink->pump(1024)) == 0);                              // file playback: still waiting for its place
    CHECK(r.out->panic().ok());
    r.sink->pump(SonivoxSynth::kSampleRate);
    Rig live(65536, true);
    live.target->synth().set_event_delay_frames(static_cast<int>(kHalfSecond));
    CHECK(live.out->open(0).ok());
    live.sink->pump(256);
    g_live_now = true;                                                 // as inside SharedOutputHub's live view
    CHECK(live.out->send_short(pack(0x90, 60, 100)).ok());
    g_live_now = false;
    const std::vector<int16_t> first = live.sink->pump(256);
    CHECK(peak(first) > 300);                                          // sounds in the very next buffer
    CHECK(live.target->synth().stats().late_events == 0);              // and is never counted as late
    set_sonivox_live_send_query(nullptr);
}

static void test_fixed_delay_follows_buffer_and_setting()
{
    // The bug of prompt 015: after "Largest" the fixed delay stayed at the largest buffer (46.4 ms) on "Normal" (11.6 ms).
    Rig r(65536, true);
    r.target->set_manage_event_delay(true);
    SynthSettings& s = r.target->synth().settings();
    set_sonivox_event_delay_buffers(1);
    s.set_buffer_scale(4);
    CHECK(r.out->open(0).ok());
    r.sink->pump(r.sink->config.frames_per_buffer);
    const uint32_t largest = r.target->synth().stats().event_delay_us;
    CHECK(largest > 46000 && largest < 46600);
    s.set_buffer_scale(1);
    std::string error;
    CHECK(r.target->apply_output_settings(error));
    r.sink->pump(r.sink->config.frames_per_buffer);
    const uint32_t normal = r.target->synth().stats().event_delay_us;
    CHECK(normal > 11500 && normal < 11700);                          // follows the buffer now
    set_sonivox_event_delay_buffers(2);
    CHECK(r.target->apply_output_settings(error));                    // a changed delay restarts the output
    r.sink->pump(r.sink->config.frames_per_buffer);
    CHECK(r.target->synth().stats().event_delay_us > 23100 && r.target->synth().stats().event_delay_us < 23300);
    CHECK(r.target->output_info().delay_buffers == 2);
    set_sonivox_event_delay_buffers(0);                               // none: untimed
    CHECK(r.target->apply_output_settings(error));
    CHECK(!r.target->synth().timed_events());
    set_sonivox_event_delay_buffers(9);
    CHECK(sonivox_event_delay_buffers() == kEventDelayBuffersMax);    // clamped
    set_sonivox_event_delay_buffers(1);
}

static void test_stream_resampler()
{
    StreamResampler rs;
    CHECK(rs.setup(22050, 48000, 2));
    CHECK(rs.setup(22050, 44100, 2));
    CHECK(!rs.setup(22050, 47999, 2));                                 // would need 47,999 phases: refused (the caller keeps 22,050 Hz)
    CHECK(rs.setup(22050, 48000, 2));
    // A 1 kHz sine, 22,050 Hz in, converted in odd piece sizes: level kept, frequency kept, no gaps.
    const double kTwoPi = 6.283185307179586;
    std::vector<int16_t> out;
    size_t in_pos = 0;
    const size_t pieces[] = {97, 333, 1, 512, 96, 1000, 7};
    for (int round = 0; round < 40; ++round)
        for (size_t n : pieces) {
            const size_t need = rs.input_needed(n);
            std::vector<int16_t> in(need * 2);
            for (size_t i = 0; i < need; ++i, ++in_pos) {
                const int16_t v = static_cast<int16_t>(10000.0 * std::sin(kTwoPi * 1000.0 * in_pos / 22050.0));
                in[2 * i] = v; in[2 * i + 1] = static_cast<int16_t>(-v);
            }
            std::vector<int16_t> o(n * 2);
            rs.process(in.data(), need, o.data(), n);
            out.insert(out.end(), o.begin(), o.end());
        }
    const size_t frames = out.size() / 2;
    CHECK(std::fabs(static_cast<double>(in_pos) * 48000.0 / 22050.0 - frames) < 40);   // input used matches output made
    int hi = 0, crossings = 0;
    for (size_t f = 4800; f < frames; ++f) {
        hi = std::max(hi, std::abs(static_cast<int>(out[2 * f])));
        if ((out[2 * f - 2] < 0) != (out[2 * f] < 0)) ++crossings;
        CHECK(out[2 * f] == -out[2 * f + 1] || out[2 * f] == -out[2 * f + 1] - 1 || out[2 * f] == -out[2 * f + 1] + 1);
    }
    CHECK(hi > 9700 && hi < 10300);
    const double hz = crossings / 2.0 / ((frames - 4800) / 48000.0);
    CHECK(std::fabs(hz - 1000.0) < 5.0);
    // Speed (for the notes): output frames per millisecond of this machine.
    StreamResampler bench;
    bench.setup(22050, 48000, 2);
    bench.reserve(4096);
    std::vector<int16_t> src(4096 * 2, 1000), dst(4096 * 2);
    const Clock::time_point t0 = Clock::now();
    size_t made = 0;
    for (int i = 0; i < 2000; ++i) { const size_t need = bench.input_needed(192); bench.process(src.data(), need, dst.data(), 192); made += 192; }
    const double ms = ms_since(t0);
    std::printf("  resampler 22050 -> 48000 Hz stereo: %.1f ms for %.1f s of audio (%.3f %% of one core)\n", ms, made / 48000.0, ms / (made / 48.0) * 100.0);
}

// the final limiter after the 22,050 -> 48,000 Hz conversion. A dense signal held at the limiter's ceiling (32766, as
// Sonivox's limiter leaves it) has peaks between its samples: converted alone it is hard-clipped; with the final limiter no sample
// is over 32766. A quiet signal (and the loud one's quiet tail, once the gain has recovered) comes out bit-identical.
static void test_stream_resampler_final_limiter()
{
    const double kTwoPi = 6.283185307179586;
    // 22,050 Hz input: 1.5 s of a dense, ceiling-held signal (five loud partials up to 9 kHz plus noise, clipped at +-32766),
    // then 2 s of a quiet chord (peaks about 9,000).
    const size_t loud = 33075, total = loud + 44100;
    std::vector<int16_t> src(total * 2);
    uint32_t seed = 12345;
    for (size_t i = 0; i < total; ++i) {
        const double t = static_cast<double>(i) / 22050.0;
        double l, r;
        if (i < loud) {
            seed = seed * 1664525u + 1013904223u;
            const double noise = (static_cast<double>(seed >> 8) / 16777216.0 - 0.5) * 30000.0;
            l = 40000.0 * (std::sin(kTwoPi * 220 * t) + 0.8 * std::sin(kTwoPi * 3100 * t) + 0.7 * std::sin(kTwoPi * 6700 * t) + 0.6 * std::sin(kTwoPi * 9000 * t)) + noise;
            r = 40000.0 * (std::sin(kTwoPi * 330 * t) + 0.9 * std::sin(kTwoPi * 5300 * t) + 0.7 * std::sin(kTwoPi * 8100 * t)) - noise;
        } else {
            l = 3000.0 * (std::sin(kTwoPi * 440 * t) + std::sin(kTwoPi * 554 * t) + std::sin(kTwoPi * 659 * t));
            r = 3000.0 * (std::sin(kTwoPi * 330 * t) + std::sin(kTwoPi * 2637 * t) + std::sin(kTwoPi * 4400 * t));
        }
        src[2 * i] = static_cast<int16_t>(std::max(-32766.0, std::min(32766.0, l)));
        src[2 * i + 1] = static_cast<int16_t>(std::max(-32766.0, std::min(32766.0, r)));
    }
    // Both conversions in the same odd piece sizes; `plain` without, `lim` with the final limiter.
    StreamResampler plain, lim;
    CHECK(plain.setup(22050, 48000, 2));
    CHECK(lim.setup(22050, 48000, 2));
    lim.reserve(4096);
    std::vector<int16_t> a, b;
    size_t pos = 0, loud_out = 0;
    const size_t pieces[] = {192, 97, 960, 1, 4096, 333, 480};
    for (size_t p = 0; pos < total; ++p) {
        const size_t n = pieces[p % 7];
        const size_t need = plain.input_needed(n);
        CHECK(lim.input_needed(n) == need);
        if (pos + need > total) break;
        std::vector<int16_t> oa(n * 2), ob(n * 2);
        plain.process(&src[pos * 2], need, oa.data(), n);
        lim.process(&src[pos * 2], need, ob.data(), n, true);
        pos += need;
        if (pos <= loud) loud_out = a.size() / 2 + n;
        a.insert(a.end(), oa.begin(), oa.end());
        b.insert(b.end(), ob.begin(), ob.end());
    }
    int max_plain = 0, max_lim = 0;
    size_t clip_plain = 0, clip_lim = 0;
    for (size_t k = 0; k < loud_out * 2; ++k) {
        const int va = std::abs(static_cast<int>(a[k])), vb = std::abs(static_cast<int>(b[k]));
        max_plain = std::max(max_plain, va); max_lim = std::max(max_lim, vb);
        if (va >= 32767) ++clip_plain;
        if (vb >= 32767) ++clip_lim;
    }
    for (size_t k = loud_out * 2; k < b.size(); ++k) max_lim = std::max(max_lim, std::abs(static_cast<int>(b[k])));
    std::printf("  final limiter: loud part %zu samples at 48 kHz; resampler alone max %d, %.2f %% clipped; with the final limiter max %d, %zu clipped\n",
                loud_out * 2, max_plain, 100.0 * clip_plain / (loud_out * 2), max_lim, clip_lim);
    CHECK(clip_plain > 0);   // the test signal does make inter-sample peaks over full scale
    CHECK(max_lim <= 32766);
    CHECK(clip_lim == 0);
    // The quiet tail: identical once the gain is back at unity (it recovers within about 0.3 s; compared from 0.5 s on).
    CHECK(lim.limiter_gain() == StreamResampler::kUnity);
    size_t same_from = loud_out + 24000, differ = 0;
    for (size_t k = same_from * 2; k < a.size(); ++k) if (a[k] != b[k]) ++differ;
    CHECK(b.size() > same_from * 2 + 48000);
    CHECK(differ == 0);
    // A quiet signal from the start: bit-identical to the conversion alone, in every piece.
    StreamResampler q1, q2;
    q1.setup(22050, 48000, 2); q2.setup(22050, 48000, 2);
    size_t qpos = loud, qdiff = 0, qn = 0;
    for (size_t p = 0;; ++p) {
        const size_t n = pieces[p % 7], need = q1.input_needed(n);
        if (qpos + need > total) break;
        std::vector<int16_t> o1(n * 2), o2(n * 2);
        q1.process(&src[qpos * 2], need, o1.data(), n);
        q2.process(&src[qpos * 2], need, o2.data(), n, true);
        qpos += need; qn += n * 2;
        for (size_t k = 0; k < n * 2; ++k) if (o1[k] != o2[k]) ++qdiff;
    }
    CHECK(qn > 80000);
    CHECK(qdiff == 0);
    // Mono and the limiter's own figures: a single over-ceiling value is brought to the ceiling, the gain then recovers to unity.
    int32_t buf[3] = {40000, -50000, 100}, need3[3], g = StreamResampler::kUnity, hold = 0;
    const StreamResampler::LimParams lp = StreamResampler::lim_params(48000);
    int16_t out3[3];
    CHECK(StreamResampler::limit_frames(buf, out3, 3, 1, need3, g, hold, lp));
    CHECK(std::abs(static_cast<int>(out3[0])) <= 32766 && std::abs(static_cast<int>(out3[1])) <= 32766 && out3[1] <= -32700);
    int32_t quiet[1] = {0}; int16_t qo[1];
    for (int i = 0; i < 48000; ++i) StreamResampler::limit_frames(quiet, qo, 1, 1, need3, g, hold, lp);
    CHECK(g == StreamResampler::kUnity);
    // a loud steady tone (3, 10 and 28 dB over the ceiling; 60, 110 and 440 Hz) is limited without harmonic distortion
    // (harmonics 2 to 9 of the second second under 0.5 %: the gain must not move between crests; the old linear release gave up to
    // 20 % at +28 dB, see sv_limiter_distortion_test.c for the threshold), in AAudio-sized pieces at 48 kHz.
    for (double over : {3.0, 10.0, 28.0})
        for (double f : {60.0, 110.0, 440.0}) {
            const size_t R = 48000, pieces2[] = {192, 97, 960, 1, 480, 333};
            std::vector<int32_t> lb(960 * 2), nb(960);
            std::vector<int16_t> o(2 * R * 2);
            int32_t gg = StreamResampler::kUnity, hh = 0;
            StreamResampler::LimStats st;
            const double amp = 32766.0 * std::pow(10.0, over / 20.0);
            for (size_t pos = 0, p = 0; pos < 2 * R; ++p) {
                const size_t n = std::min(pieces2[p % 6], 2 * R - pos);
                for (size_t k = 0; k < n; ++k)
                    lb[2 * k] = lb[2 * k + 1] = static_cast<int32_t>(std::lround(amp * std::sin(2 * M_PI * f * (pos + k) / R)));
                StreamResampler::limit_frames(lb.data(), &o[2 * pos], n, 2, nb.data(), gg, hh, lp, pos >= R ? &st : nullptr);
                pos += n;
            }
            auto harm = [&](double hf) {
                double re = 0, im = 0;
                for (size_t i = R; i < 2 * R; ++i) { const double ph = 2 * M_PI * hf * i / R; re += o[2 * i] * std::cos(ph); im += o[2 * i] * std::sin(ph); }
                return std::hypot(re, im);
            };
            double hs = 0;
            for (int h = 2; h <= 9; ++h) hs += harm(h * f) * harm(h * f);
            const double thd = 100.0 * std::sqrt(hs) / harm(f);
            int peak = 0;
            for (int16_t v : o) peak = std::max(peak, std::abs(static_cast<int>(v)));
            std::printf("  final limiter at 48 kHz, +%.0f dB %.0f Hz: THD %.3f %%, peak %d, ceiling hits %llu, gain swing %.2f dB\n", over, f, thd, peak,
                        static_cast<unsigned long long>(st.ceiling_hits), -20.0 * std::log10(st.swing_ratio / 65536.0));
            CHECK(thd < 0.5);
            CHECK(peak <= 32766);
            CHECK(st.ceiling_hits > 0);
        }
    // Sonivox itself, limiter on, volume 200 %, a loud chord in several programs (3 s), converted in AAudio-sized pieces.
    for (int program : {0, 48, 80}) {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        std::string error;
        CHECK(synth.init(error));
        synth.settings().set_limiter_on(true);
        synth.settings().set_volume_percent(200);
        const uint8_t setup[] = {0xC0, static_cast<uint8_t>(program)};
        synth.push(setup, 2);
        for (int n : {36, 40, 43, 48, 52, 55, 60, 64, 67, 72, 76, 79}) { const uint8_t note[] = {0x90, static_cast<uint8_t>(n), 127}; synth.push(note, 3); }
        StreamResampler r1, r2;
        r1.setup(22050, 48000, 2); r2.setup(22050, 48000, 2);
        size_t samples = 0, c1 = 0, c2 = 0;
        int m1 = 0, m2 = 0;
        for (int i = 0; i < 750; ++i) {   // 750 x 192 frames at 48 kHz = 3 s
            const size_t n = 192, need = r1.input_needed(n);
            std::vector<int16_t> in(need * 2), o1(n * 2), o2(n * 2);
            if (need > 0) synth.render(in.data(), need);
            const bool on = synth.limiter_in_force()->load();
            CHECK(on);
            r1.process(in.data(), need, o1.data(), n);
            r2.process(in.data(), need, o2.data(), n, on);
            for (size_t k = 0; k < n * 2; ++k) {
                const int v1 = std::abs(static_cast<int>(o1[k])), v2 = std::abs(static_cast<int>(o2[k]));
                m1 = std::max(m1, v1); m2 = std::max(m2, v2);
                if (v1 >= 32767) ++c1;
                if (v2 >= 32767) ++c2;
            }
            samples += n * 2;
        }
        std::printf("  final limiter, Sonivox program %d at 200 %%: resampler alone max %d, %.2f %% clipped; with the final limiter max %d, %zu clipped\n",
                    program, m1, 100.0 * c1 / samples, m2, c2);
        CHECK(m2 <= 32766 && c2 == 0);
    }
}

// ---- one MIDI message at a time (O18-1), the internal queue's size and its full-queue rules ---------------------------------
// the queue_rig synths run on this hand-moved clock; the first render_peak() buffer of a call is a callback 60 ms late (the
// synth fell behind while the test pushed), so what was pushed before it is overdue.
static uint64_t g_rig_us = 5000000;
static bool g_rig_active = false;
static int render_peak(SonivoxSynth& synth, int buffers)
{
    int p = 0;
    std::vector<int16_t> out(256 * 2);
    for (int i = 0; i < buffers; ++i) { if (g_rig_active) g_rig_us += (i == 0 ? 60000 : 11610); synth.render(out.data(), 256); p = std::max(p, peak(out)); }
    return p;
}
// A burst of note-on/note-off pairs written in one send batch, in every "when full" mode. Nothing is lost silently: every message is
// counted once as accepted or refused, and the music ends in silence (no note-on is left without its note-off where it matters).
static void test_o18_1_burst_in_every_mode()
{
    const int modes[5] = {0, 1, 2, 3, 4};   // Drop newest events, Wait, Drop oldest events, Drop newest notes, Drop oldest notes
    for (int m = 0; m < 5; ++m) {
        Rig r;
        SonivoxSynth& synth = r.target->synth();
        synth.settings().set_evbuf_size(3);
        synth.settings().set_evbuf_when_full(modes[m]);
        synth.settings().set_evbuf_intake(modes[m] == 1 ? 0 : 1);   // Wait needs somebody to take (the event thread); the others take at the render
        CHECK(r.out->open(0).ok());
        CHECK(r.out->send_short(pack(0xC0, 19, 0)).ok());   // Church Organ: a note that is never released does not die away (a lost note-off is heard)
        r.out->begin_send_batch();
        for (int i = 0; i < 1000; ++i) {
            CHECK(r.out->send_short(pack(0x90, 30 + (i % 60), 100)).ok());
            CHECK(r.out->send_short(pack(0x80, 30 + (i % 60), 0)).ok());
        }
        r.out->end_send_batch();
        wait_until([&] { if (synth.stats().evbuf.fill == 0) return true; r.sink->pump(256); return false; });
        SynthStats s = synth.stats();
        std::printf("  burst, when full %d: queued %llu, dropped %llu, dropped oldest %llu, kept releases %llu, delivered %llu\n", modes[m],
            static_cast<unsigned long long>(s.evbuf.queued), static_cast<unsigned long long>(s.evbuf.dropped),
            static_cast<unsigned long long>(s.evbuf.dropped_oldest), static_cast<unsigned long long>(s.evbuf.kept_releases),
            static_cast<unsigned long long>(s.evbuf.delivered));
        CHECK(s.evbuf.queued + s.evbuf.dropped + s.evbuf.timed_out + s.evbuf.aborted + s.evbuf.invalid == 2001);   // every message counted once (2000 notes and the program change)
        CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOffs] == 0);   // the big internal queue never refused a release
        if (modes[m] == 1) {
            CHECK(s.evbuf.dropped == 0 && s.evbuf.queued == 2001);   // Wait: nothing is lost
            CHECK(s.evbuf.delivered == 2001);
        }
        if (modes[m] == 3) CHECK(s.evbuf.kept_releases > 0);
        r.sink->pump(SonivoxSynth::kSampleRate / 2);
        r.sink->pump(SonivoxSynth::kSampleRate);
        // Wait and "Drop but keep note-offs" keep every release, so nothing stays on. In the plain Drop modes the event buffer drops releases
        // like any message (its rule; a note whose release was dropped keeps sounding: a finding for the main session, see the notes).
        // Drop oldest notes (4) plays every release it throws away, so it must end in silence too.
        const bool every_note_ends = modes[m] == 1 || modes[m] == 3 || modes[m] == 4;
        if (every_note_ends) CHECK(peak(r.sink->pump(SonivoxSynth::kSampleRate / 2)) == 0);   // silence at the end
        if (every_note_ends) CHECK(synth.stats().voices == 0);   // and no note is left on
        r.out->close();
    }
}
static void test_o18_1_running_status_and_split_writes()
{
    Rig r;
    r.target->synth().settings().set_evbuf_size(100);
    r.target->synth().settings().set_evbuf_intake(1);
    CHECK(r.out->open(0).ok());
    std::string error;
    const uint8_t running[5] = {0x90, 0x3C, 0x64, 0x3E, 0x64};   // running status: two notes
    CHECK(r.target->write(running, 5, error));
    CHECK(r.target->synth().stats().evbuf.queued == 2);
    const uint8_t first[2] = {0x90, 0x40}, second[1] = {0x64};   // one message split over two writes
    CHECK(r.target->write(first, 2, error));
    CHECK(r.target->synth().stats().evbuf.queued == 2);          // incomplete: waits for its last byte
    CHECK(r.target->write(second, 1, error));
    CHECK(r.target->synth().stats().evbuf.queued == 3);
    r.sink->pump(256);
    CHECK(r.target->synth().stats().evbuf.delivered == 3);
    CHECK(r.target->synth().stats().bytes_rendered == 9);        // three whole 3-byte messages, the running status written out
    r.out->close();
}
static void test_o18_1_sysex_in_pieces_is_one_message()
{
    Rig r;
    r.target->synth().settings().set_evbuf_size(100);
    r.target->synth().settings().set_evbuf_intake(1);
    CHECK(r.out->open(0).ok());
    std::string error;
    std::vector<uint8_t> sx(3000, 0x40);
    sx.front() = 0xF0; sx.back() = 0xF7;
    for (size_t at = 0; at < sx.size(); at += 1000) CHECK(r.target->write(sx.data() + at, 1000, error));
    CHECK(r.target->synth().stats().evbuf.queued == 1);         // one SysEx message
    r.sink->pump(256);
    CHECK(r.target->synth().stats().evbuf.delivered == 1);
    r.out->close();
}
// The internal queue, on the synth itself: nothing renders until the test says so, so the whole flood reaches the queue in one take.
static void queue_rig(SonivoxSynth& synth, int when_full)
{
    synth.set_timed_events(false);
    synth.settings().set_queue_messages(64);
    synth.settings().set_evbuf_size(1000);
    synth.settings().set_evbuf_when_full(when_full);
    synth.settings().set_evbuf_intake(1);
    g_rig_us = 5000000;
    synth.set_time_source([]() { return g_rig_us; });
    std::string error;
    CHECK(synth.init(error));
    g_rig_active = false;
    render_peak(synth, 1);   // the first callback anchors the audio clock (messages from before it are not overdue)
    g_rig_active = true;
}
static void flood_note_ons(SonivoxSynth& synth, int n)
{
    for (int i = 0; i < n; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(i % 100), 100}; CHECK(synth.push(m, 3)); }
}
static void test_queue_rule_drop()
{
    SonivoxSynth synth;
    queue_rig(synth, 0);
    CHECK(synth.queue_limit() == 64);
    flood_note_ons(synth, 200);
    render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 136);
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOns] == 136);
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kAll] == 0);
    CHECK(s.bytes_rendered == 64 * 3);
    synth.shutdown();
}
static void test_queue_rule_keep_note_offs()
{
    SonivoxSynth synth;
    queue_rig(synth, 3);
    const uint8_t organ[2] = {0xC0, 19};                         // Church Organ: a note never released does not die away
    CHECK(synth.push(organ, 2));
    flood_note_ons(synth, 100);
    for (int i = 0; i < 100; ++i) { const uint8_t m[3] = {0x80, static_cast<uint8_t>(i % 100), 0}; CHECK(synth.push(m, 3)); }
    CHECK(render_peak(synth, 1) > 0);                            // the first notes started
    SynthStats s = synth.stats();
    CHECK(s.ev_synth_holds == 0);                                // releases go into the spare memory, none is held
    for (int i = 0; i < 6; ++i) render_peak(synth, 1);
    s = synth.stats();
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOffs] == 0);   // never counted as dropped
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOns] > 0);
    render_peak(synth, 300);                                     // let the release tails die away
    CHECK(synth.stats().voices == 0);                            // no note is left on
    CHECK(render_peak(synth, 150) == 0);
    synth.shutdown();
}
// (review P2-1): releases arriving at a full queue go into its spare memory, in order, and are never held in front or lost.
// A Church Organ does not die away, so a lost release leaves a voice on. Without the releases the same notes keep sounding (control run).
static void release_past_the_limit_run(int when_full, bool with_releases, bool all_notes_off)
{
    SonivoxSynth synth;
    queue_rig(synth, when_full);                                 // size 64
    const uint8_t organ[2] = {0xC0, 19};
    CHECK(synth.push(organ, 2));
    for (int i = 0; i < 63; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(40 + i % 40), 100}; CHECK(synth.push(m, 3)); }   // the queue is full now
    const uint8_t extra[3] = {0x90, 90, 100};                    // one more note-on: dropped (the rule), counted
    CHECK(synth.push(extra, 3));
    uint64_t release_bytes = 0;
    if (with_releases && all_notes_off) { const uint8_t m[3] = {0xB0, 123, 0}; CHECK(synth.push(m, 3)); release_bytes = 3; }
    else if (with_releases)
        for (int i = 0; i < 63; ++i) { const uint8_t m[3] = {0x80, static_cast<uint8_t>(40 + i % 40), 0}; CHECK(synth.push(m, 3)); release_bytes += 3; }
    render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.ev_synth_holds == 0);                                // nothing waited in front
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 1);   // only the extra note-on
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOffs] == 0);
    for (int i = 0; i < 5; ++i) render_peak(synth, 1);
    CHECK(synth.stats().bytes_rendered == 2 + 63 * 3 + release_bytes);   // everything but the extra note-on reached Sonivox
    render_peak(synth, 300);
    if (with_releases) CHECK(synth.stats().voices == 0);        // every note was released
    else CHECK(synth.stats().voices > 0);                       // control: without them the organ keeps sounding
    synth.shutdown();
}
static void test_release_past_the_limit()
{
    release_past_the_limit_run(3, true, false);                  // Drop but keep note-offs: note-offs
    release_past_the_limit_run(3, true, true);                   //   and "all notes off"
    release_past_the_limit_run(3, false, false);                 //   control
    release_past_the_limit_run(0, true, true);                   // Drop: "all notes off"
    release_past_the_limit_run(0, false, false);                 //   control
}
static void test_queue_rule_drop_oldest()
{
    SonivoxSynth synth;
    queue_rig(synth, 2);
    flood_note_ons(synth, 200);   // the event buffer (size 1000) holds them all; the take moves them to the queue
    render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.queue_pending <= 64);
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kAll] > 0);
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 0);
    synth.shutdown();
}
static void test_queue_rule_wait_loses_nothing()
{
    SonivoxSynth synth;
    queue_rig(synth, 1);
    flood_note_ons(synth, 200);
    for (int i = 0; i < 10; ++i) render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.queue_dropped() == 0);
    CHECK(s.evbuf.dropped == 0 && s.evbuf.delivered == 200);
    // this check encoded the flaw (messages merely waiting for their turn counted as a full queue and were held in
    // front): now nothing is held, because the synth takes everything that is due (a hold needs overdue messages above the size).
    CHECK(s.ev_synth_holds == 0);
    CHECK(s.bytes_rendered == 200 * 3);
    synth.shutdown();
}

// ---- the size counts only the overdue backlog, never messages scheduled ahead -------------------------------------------
// A clock the test moves by hand; one callback is 256 frames = 11.61 ms; the fixed delay is one callback.
struct HandClock {
    SonivoxSynth synth;
    std::atomic<uint64_t> now{5000000};   // read by the event thread too
    std::vector<int16_t> out = std::vector<int16_t>(256 * 2);
    bool timed = true;   // false: "Fixed delay" at 0 buffers
    int intake = 1;      // 1 = the event buffer is emptied by the audio thread; 0 = by its own thread
    void start(int when_full)
    {
        synth.set_time_source([this]() { return now.load(); });
        synth.set_timed_events(timed);
        synth.settings().set_queue_messages(64);
        synth.settings().set_evbuf_size(5000);
        synth.settings().set_evbuf_when_full(when_full);
        synth.settings().set_evbuf_intake(intake);
        std::string error;
        CHECK(synth.init(error));
        synth.set_event_delay_frames(256);
        synth.render(out.data(), 256);   // callback 0: anchors the audio clock
    }
    void callback(uint64_t advance_us) { now += advance_us; synth.render(out.data(), 256); }
};
// More messages than the size are scheduled within one buffer, every buffer, and the synth keeps up: nothing is dropped in any mode,
// nothing is held in front, and "most waiting" (the overdue backlog) stays 0.
static void test_dense_scheduled_flow_loses_nothing()
{
    for (int mode = 0; mode < 5; ++mode) {   // 4 = Drop oldest notes
        HandClock c;
        // this test renders on its hand clock as fast as it can, but the Drop modes' hand-over time limit reads the real
        // clock: 300 note-ons in one block may take longer than a quarter block on a busy machine and leave the rest for the next one.
        // What is tested here is the size rule, so the limit is off (test_handover_time_limit tests it).
        c.synth.set_handover_time_limit(false);
        c.start(mode);
        for (int k = 1; k <= 20; ++k) {
            c.now += 11610;
            for (int i = 0; i < 300; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100}; CHECK(c.synth.push(m, 3)); }
            c.synth.render(c.out.data(), 256);
        }
        for (int k = 0; k < 4; ++k) c.callback(11610);
        SynthStats s = c.synth.stats();
        std::printf("  dense flow, when full %d: rendered %llu bytes, dropped %llu, holds %llu, most waiting %u\n", mode,
            static_cast<unsigned long long>(s.bytes_rendered), static_cast<unsigned long long>(s.queue_dropped()),
            static_cast<unsigned long long>(s.ev_synth_holds), s.queue_peak);
        CHECK(s.queue_dropped() == 0 && s.evbuf.dropped == 0);
        CHECK(s.ev_synth_holds == 0);
        CHECK(s.queue_peak == 0 && s.queue_pending == 0);
        CHECK(s.bytes_rendered == 20u * 300u * 3u);
        c.synth.shutdown();
    }
}
// The synth falls behind (one callback comes 60 ms late, so 300 messages are overdue): only the excess over the size (64) is dropped,
// by each rule; Wait drops nothing. 150 note-on and note-off pairs, in order.
static void stall_run(int mode, uint64_t& rendered, SynthStats& stats)
{
    HandClock c;
    c.start(mode);
    c.now += 11610;
    for (int i = 0; i < 150; ++i) {
        const uint8_t on[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100}, off[3] = {0x80, static_cast<uint8_t>(30 + i % 60), 0};
        CHECK(c.synth.push(on, 3));
        CHECK(c.synth.push(off, 3));
    }
    c.callback(60000);
    for (int k = 0; k < 3; ++k) c.callback(11610);
    stats = c.synth.stats();
    rendered = stats.bytes_rendered;
    c.synth.shutdown();
}
static void test_overdue_excess_by_each_rule()
{
    uint64_t rendered;
    SynthStats s;
    stall_run(0, rendered, s);   // Drop: the newest 236 of the 300 overdue
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 236 && s.queue_dropped() == 236 && rendered == 64 * 3);
    // (review P2-1): the 300 arrive while the audio thread last found itself on time (and before the stall is long
    // enough for the sender to see it), so the sender pushes them all and the audio thread's next block finds 300 overdue and drops
    // the newest 236 itself (had 65 here: its wall-clock "behind" guess dropped on the sender's side).
    CHECK(s.queue_peak == 300);
    stall_run(1, rendered, s);   // Wait: nothing is lost, nothing held (the synth takes it all)
    CHECK(s.queue_dropped() == 0 && rendered == 300 * 3 && s.evbuf.dropped == 0 && s.queue_peak == 300);
    // Drop the oldest: the oldest 236 of the 300 overdue (118 pairs), but a song's release is kept and played in its place,
    // one per note: the 60 first note-offs (notes 30-89) stay, the 118 note-ons and the 58 repeated note-offs go.
    stall_run(2, rendered, s);   // Drop oldest events (pure): the oldest 236 go whatever they are (118 note-ons, 118 note-offs), nothing is kept (PREDICTED)
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kAll] == 236 && s.queue_dropped() == 236 && rendered == 64 * 3);
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kNoteOns] == 118 && s.queue_drops[SynthStats::kDropOldest][SynthStats::kNoteOffs] == 118);
    stall_run(4, rendered, s);   // Drop oldest notes: the former Drop oldest behaviour
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kAll] == 176 && s.queue_dropped() == 176 && rendered == (64 + 60) * 3);
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kNoteOns] == 118 && s.queue_drops[SynthStats::kDropOldest][SynthStats::kNoteOffs] == 58);
    stall_run(3, rendered, s);   // Drop but keep note-offs: of the newest 236, the 118 note-ons go, the 118 releases stay
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 118 && s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOffs] == 0);
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOns] == 118 && rendered == (64 + 118) * 3);
}
// (project decision of 12-13): a dense song (20 note-on/off pairs a callback), a 300 ms stall of
// the sound thread while the song keeps coming, size 64, catch-up 25 %. What the catch-up moves later on purpose is not overdue: no
// rule drops it and every callback while it catches up plays notes. (The same test is in the Windows synths tests.)
static void svcatch_run(int mode, int pct, int late_ms, uint64_t& dropped, uint64_t& rendered, uint64_t& pushed, int& silent, int64_t& peak, int64_t& end)
{
    HandClock c;
    c.synth.set_handover_time_limit(false);
    c.synth.settings().set_late_drop_ms(late_ms);
    c.synth.settings().set_smooth_catchup(pct, SynthSettings::kSmoothMaxMsDefault);
    std::vector<uint8_t> tap;
    c.synth.set_render_tap_for_test(&tap);
    c.start(mode);
    int key = 0;
    pushed = 0; silent = 0;
    auto song = [&]() {
        for (int i = 0; i < 20; ++i) {
            c.now += 11610 / 20;
            const uint8_t k = static_cast<uint8_t>(36 + key++ % 48);
            const uint8_t on[3] = {0x90, k, 100}, off[3] = {0x80, k, 0};
            CHECK(c.synth.push(on, 3)); CHECK(c.synth.push(off, 3));
            pushed += 6;
        }
    };
    for (int k = 0; k < 20; ++k) { song(); c.synth.render(c.out.data(), 256); }
    for (int k = 0; k < 26; ++k) song();   // the stall
    for (int k = 0; k < 200; ++k) {
        song();
        const size_t before = tap.size();
        c.synth.render(c.out.data(), 256);
        int ons = 0;
        for (size_t i = before; i + 2 < tap.size(); i += 3) if ((tap[i] & 0xF0) == 0x90 && tap[i + 2] != 0) ++ons;
        if (k < 120 && ons == 0) ++silent;
    }
    for (int k = 0; k < 10; ++k) c.callback(11610);
    const SynthStats s = c.synth.stats();
    dropped = s.queue_dropped() + s.evbuf.dropped;
    rendered = s.bytes_rendered;
    peak = c.synth.smooth_lag().lag_peak_us;
    end = c.synth.smooth_lag().lag_us;
    c.synth.shutdown();
}
static void test_catchup_keeps_playing_when_behind()
{
    uint64_t dropped, rendered, pushed; int silent; int64_t peak, end;
    for (int mode = 0; mode < 5; ++mode) {
        svcatch_run(mode, 25, 0, dropped, rendered, pushed, silent, peak, end);
        std::printf("  catch-up 25 %%, 300 ms stall, when full %d: dropped %llu, rendered %llu of %llu, silent callbacks %d, lag peak %lld us\n", mode,
            static_cast<unsigned long long>(dropped), static_cast<unsigned long long>(rendered), static_cast<unsigned long long>(pushed), silent, static_cast<long long>(peak));
        CHECK(peak >= 250000 && end == 0);
        CHECK(dropped == 0 && rendered == pushed && silent == 0);
    }
    svcatch_run(0, 25, 100, dropped, rendered, pushed, silent, peak, end);   // the lateness limit measures against the moved place too
    CHECK(dropped == 0 && silent == 0);
    svcatch_run(0, 0, 0, dropped, rendered, pushed, silent, peak, end);      // off: the rule drops the excess as before
    CHECK(dropped > 0 && peak == 0);
}
// Drop the oldest never loses the release of a note that was already played. A note-on is played in one block; its
// note-off is then the oldest overdue message of a stall (300 more messages on another channel): the note-off is still played, in
// its place (before everything newer), and no release of the song is counted as dropped. The 300 others are controller changes.
static void test_drop_oldest_keeps_played_notes_release()
{
    HandClock c;
    std::vector<uint8_t> tap;
    c.synth.set_render_tap_for_test(&tap);
    c.start(4);   // Drop oldest notes (Drop oldest events, 2, keeps nothing)
    c.now += 11610;
    const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
    CHECK(c.synth.push(on, 3));
    c.callback(11610);
    c.callback(11610);
    CHECK(tap.size() == 3 && tap[0] == 0x90);   // the note-on was played
    c.now += 11610;
    CHECK(c.synth.push(off, 3));
    for (int i = 0; i < 300; ++i) { const uint8_t cc[3] = {0xB1, 1, static_cast<uint8_t>(i % 128)}; CHECK(c.synth.push(cc, 3)); }
    c.callback(60000);
    for (int k = 0; k < 3; ++k) c.callback(11610);
    SynthStats s = c.synth.stats();
    std::printf("  drop the oldest, played note's release: dropped %llu (releases %llu), rendered %llu bytes\n",
        static_cast<unsigned long long>(s.queue_dropped()),
        static_cast<unsigned long long>(s.queue_drops[SynthStats::kDropOldest][SynthStats::kNoteOffs]),
        static_cast<unsigned long long>(s.bytes_rendered));
    CHECK(s.queue_drops[SynthStats::kDropOldest][SynthStats::kNoteOffs] == 0);
    CHECK(tap.size() >= 6 && tap[3] == 0x80 && tap[4] == 60);   // played next, before anything newer
    c.synth.shutdown();
}
// The push side compares the same figure: while the audio thread reports an overdue backlog above the size, Wait holds in front
// (nothing lost) and the Drop modes drop at once; when the backlog is gone everything flows again.
// a real stall. The audio thread stops (no callback for 70 ms) while 300 messages arrive, one every 0.2 ms. The push side
// sees from the audio thread's last callback time that it is stalled, and judges the overdue backlog itself: once it is above the size
// (64), Wait holds in front (nothing lost: everything is played once the synth catches up) and Drop drops at once. "Waiting now" shows
// the real backlog meanwhile (not 0).
static void test_push_side_judges_a_real_stall()
{
    for (int mode = 0; mode < 2; ++mode) {
        HandClock c;
        c.intake = 0;   // the event buffer is emptied by its own thread, which is where the push side check happens
        c.start(mode);
        c.now += 11610;
        for (int i = 0; i < 300; ++i) {
            c.now += 200;
            const uint8_t m[3] = {0x90, static_cast<uint8_t>(i % 100), 1};
            CHECK(c.synth.push(m, 3));
            // the event thread takes it (and decides) at this clock time; in Wait it stops taking once it holds
            CHECK(wait_until([&] { const SynthStats w = c.synth.stats(); return w.evbuf.fill == 0 || (mode == 1 && w.ev_synth_holds > 0); }));
        }
        SynthStats s = c.synth.stats();   // still no callback
        CHECK(s.queue_pending > 64);      // the real overdue backlog, not 0
        if (mode == 0) CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] > 0 && s.ev_synth_holds == 0);
        else CHECK(s.queue_dropped() == 0 && s.evbuf.dropped == 0);
        c.callback(10000);   // the audio thread runs again: the push side sees no stall, the held messages flow
        for (int k = 0; k < 10; ++k) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); c.callback(11610); }
        wait_until([&] { const SynthStats w = c.synth.stats(); if (w.bytes_rendered + 3 * w.queue_dropped() >= 300 * 3) return true; c.callback(11610); return false; });
        s = c.synth.stats();
        CHECK(c.synth.overdue_records() == 0);
        if (mode == 1) CHECK(s.bytes_rendered == 300 * 3 && s.queue_dropped() == 0 && s.evbuf.dropped == 0);
        else CHECK(s.bytes_rendered + 3 * s.queue_dropped() == 300 * 3 && s.queue_dropped() > 0);
        std::printf("  real stall, when full %d: rendered %llu bytes, dropped %llu, most waiting %u\n", mode,
            static_cast<unsigned long long>(s.bytes_rendered), static_cast<unsigned long long>(s.queue_dropped()), s.queue_peak);
        c.synth.shutdown();
    }
}
// (review P1-1): with "Fixed delay" at 0 buffers (untimed) a message waiting for the next callback is not overdue: more than the
// size arriving within one callback, the synth keeping up, drops nothing in any mode.
static void test_untimed_dense_flow_loses_nothing()
{
    for (int mode = 0; mode < 5; ++mode) {   // 4 = Drop oldest notes
        HandClock c;
        c.timed = false;
        c.start(mode);
        for (int k = 1; k <= 20; ++k) {
            c.now += 11610;
            for (int i = 0; i < 300; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100}; CHECK(c.synth.push(m, 3)); }
            c.synth.render(c.out.data(), 256);
        }
        SynthStats s = c.synth.stats();
        std::printf("  untimed dense flow, when full %d: rendered %llu bytes, dropped %llu, holds %llu, most waiting %u\n", mode,
            static_cast<unsigned long long>(s.bytes_rendered), static_cast<unsigned long long>(s.queue_dropped()),
            static_cast<unsigned long long>(s.ev_synth_holds), s.queue_peak);
        CHECK(s.queue_dropped() == 0 && s.evbuf.dropped == 0 && s.ev_synth_holds == 0);
        CHECK(s.queue_peak == 0 && s.queue_pending == 0);
        CHECK(s.bytes_rendered == 20u * 300u * 3u);
        c.synth.shutdown();
    }
}
// Which messages survive, in which order, for each rule, timed and untimed. 300 messages arrive, the callback comes 60 ms late. Message
// i is a note-on (note i % 128, velocity 1 + i / 128), except 100 = "all notes off" and 150, 200 = note-offs. Size 64.
static std::vector<uint8_t> stall_tap(int mode, bool timed)
{
    HandClock c;
    c.timed = timed;
    std::vector<uint8_t> tap;
    c.synth.set_render_tap_for_test(&tap);
    c.start(mode);
    c.now += 11610;
    for (int i = 0; i < 300; ++i) {
        uint8_t m[3] = {0x90, static_cast<uint8_t>(i % 128), static_cast<uint8_t>(1 + i / 128)};
        if (i == 100) { m[0] = 0xB0; m[1] = 123; m[2] = 0; }
        if (i == 150 || i == 200) { m[0] = 0x80; m[2] = 0; }
        CHECK(c.synth.push(m, 3));
    }
    c.callback(60000);
    for (int k = 0; k < 3; ++k) c.callback(11610);
    c.synth.shutdown();
    return tap;
}
static std::vector<uint8_t> stall_expected(std::initializer_list<int> indexes)
{
    std::vector<uint8_t> v;
    for (int i : indexes) {
        uint8_t m[3] = {0x90, static_cast<uint8_t>(i % 128), static_cast<uint8_t>(1 + i / 128)};
        if (i == 100) { m[0] = 0xB0; m[1] = 123; m[2] = 0; }
        if (i == 150 || i == 200) { m[0] = 0x80; m[2] = 0; }
        v.insert(v.end(), m, m + 3);
    }
    return v;
}
static std::vector<int> index_range(int from, int to) { std::vector<int> r; for (int i = from; i < to; ++i) r.push_back(i); return r; }
static std::vector<uint8_t> stall_expected_vec(const std::vector<int>& idx)
{
    std::vector<uint8_t> v;
    for (int i : idx) { const auto one = stall_expected({i}); v.insert(v.end(), one.begin(), one.end()); }
    return v;
}
static void test_overdue_survivors_and_order()
{
    for (int timed = 0; timed < 2; ++timed) {
        // Drop: the oldest 64 stay, in order; "all notes off" (100) stays too, in its place.
        std::vector<int> drop = index_range(0, 64); drop.push_back(100);
        CHECK(stall_tap(0, timed != 0) == stall_expected_vec(drop));
        // Wait: everything, in order.
        CHECK(stall_tap(1, timed != 0) == stall_expected_vec(index_range(0, 300)));
        // Drop oldest events (purely event-based): the newest 64 stay, in order; "all notes off" stays in its place
        // (before them); the two note-offs are thrown away like any other old message.
        std::vector<int> oldest_events = {100}; for (int i = 236; i < 300; ++i) oldest_events.push_back(i);
        CHECK(stall_tap(2, timed != 0) == stall_expected_vec(oldest_events));
        // Drop oldest notes: the same, but the two note-offs stay too (a song's release is never lost).
        std::vector<int> oldest = {100, 150, 200}; for (int i = 236; i < 300; ++i) oldest.push_back(i);
        CHECK(stall_tap(4, timed != 0) == stall_expected_vec(oldest));
        // Drop but keep note-offs: the oldest 64, "all notes off", and the two note-offs, in order.
        std::vector<int> keep = index_range(0, 64); keep.push_back(100); keep.push_back(150); keep.push_back(200);
        CHECK(stall_tap(3, timed != 0) == stall_expected_vec(keep));
    }
}
// Untimed stall: the rule drops only the real excess (the same as with timing).
static void test_untimed_stall_drops_only_the_excess()
{
    // Mode 2 (Drop oldest events) drops the whole excess like mode 0; mode 4 (Drop oldest notes): the first release of each
    // of the 60 keys among the dropped oldest stays: 236 - 60.
    const int expect_dropped[5] = {236, 0, 236, 118, 176};
    for (int mode = 0; mode < 5; ++mode) {
        HandClock c;
        c.timed = false;
        c.start(mode);
        c.now += 11610;
        for (int i = 0; i < 150; ++i) {
            const uint8_t on[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100}, off[3] = {0x80, static_cast<uint8_t>(30 + i % 60), 0};
            CHECK(c.synth.push(on, 3));
            CHECK(c.synth.push(off, 3));
        }
        c.callback(60000);
        for (int k = 0; k < 3; ++k) c.callback(11610);
        const SynthStats s = c.synth.stats();
        CHECK(s.queue_dropped() == static_cast<uint64_t>(expect_dropped[mode]));
        CHECK(s.bytes_rendered + 3 * s.queue_dropped() == 300 * 3);
        c.synth.shutdown();
    }
}
// The byte ring is the hard memory bound: when it is really full, Wait holds in front (nothing lost) and Drop drops by its rule.
static void test_full_ring_is_the_memory_bound()
{
    SonivoxSynth::min_ring_bytes_for_test_ = 1024;   // ring of about 132 KB, which the ring rounds up (about 23,000 short messages); 40,000 are sent so it really fills
    for (int mode = 0; mode < 2; ++mode) {
        // A hand-moved clock (as queue_rig uses): one block takes one block's time of it, however long the real hand-over takes. On the
        // real clock the hand-over of 40,000 messages in the audio thread's own take looked like a stalled audio thread (the last
        // callback older than 3 buffers, 30 ms: overdue_records) when each message cost 20 us (the Android emulator reads its clock
        // in 13 us), and Wait then held the rest of the buffer for the next block (1,400 messages a block, not 40,000).
        uint64_t fake_us = 5000000;
        SonivoxSynth synth;
        synth.set_time_source([&fake_us]() { return fake_us; });
        synth.set_timed_events(false);
        synth.settings().set_queue_messages(64);
        synth.settings().set_evbuf_size(60000);
        synth.settings().set_evbuf_when_full(mode);
        synth.settings().set_evbuf_intake(1);
        synth.set_handover_time_limit(false);   // 6 blocks must take all 40,000 (bulk rendering; the real-clock limit would cut)
        std::string error;
        CHECK(synth.init(error));
        for (int i = 0; i < 40000; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(i % 100), 0}; CHECK(synth.push(m, 3)); }   // silent note-ons
        for (int k = 0; k < 6; ++k) { render_peak(synth, 1); fake_us += 11610; }
        SynthStats s = synth.stats();
        if (mode == 1) CHECK(s.ev_synth_holds > 0 && s.queue_dropped() == 0 && s.bytes_rendered == 40000 * 3);
        else CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] > 0 && s.bytes_rendered + 3 * s.queue_dropped() == 40000 * 3);
        synth.shutdown();
    }
    SonivoxSynth::min_ring_bytes_for_test_ = 0;
}
// the Drop modes' hand-over time limit per block. 30,000 note-ons arrive at once, far more than one block can hand to
// Sonivox in its time; the size (100,000) is large, so no rule drops anything. Drop: the first block's hand-over stops at the limit
// and the rest goes first in the following blocks, all of it, in order. Wait: never cut, everything goes in the first block.
// (review P2-2): the limit reads the test's clock, which moves 10 microseconds at every read (the limit reads it once
// every 8 messages), so a 256-frame call (11.6 ms, two blocks: 90 % of it, then a quarter block) takes about 9,500 messages on any machine.
// Mode 2: Wait with the measurement switch (set_wait_time_limit_for_test): cut the same way, nothing lost, in order.
static void test_handover_time_limit()
{
    for (int mode = 0; mode < 3; ++mode) {
        SonivoxSynth synth;
        std::vector<uint8_t> tap;
        synth.set_render_tap_for_test(&tap);
        std::shared_ptr<std::atomic<int64_t>> fake = std::make_shared<std::atomic<int64_t>>(1000000000);
        synth.set_handover_clock_for_test([fake]() { return fake->fetch_add(10000) + 10000; });
        if (mode == 2) synth.set_wait_time_limit_for_test(true);
        synth.set_timed_events(false);
        synth.settings().set_queue_messages(100000);
        synth.settings().set_evbuf_size(60000);
        synth.settings().set_evbuf_when_full(mode == 2 ? 1 : mode);
        synth.settings().set_evbuf_intake(1);
        if (mode == 1) synth.settings().set_keep_block_on_time(false);   // "Wait: never cut" is the box off (on by default since an earlier change)
        std::string error;
        CHECK(synth.init(error));
        std::vector<int16_t> out(256 * 2);
        synth.render(out.data(), 256);   // anchors the audio clock
        std::vector<uint8_t> sent;
        for (int i = 0; i < 30000; ++i) {
            const uint8_t m[3] = {0x90, static_cast<uint8_t>(20 + i % 80), static_cast<uint8_t>(1 + i % 120)};
            CHECK(synth.push(m, 3));
            sent.insert(sent.end(), m, m + 3);
        }
        synth.render(out.data(), 256);
        SynthStats s = synth.stats();
        std::printf("  hand-over time limit, mode %d: first call handed %llu messages, blocks cut %llu\n", mode,
            static_cast<unsigned long long>(s.bytes_rendered / 3), static_cast<unsigned long long>(s.handover_cut_blocks));
        if (mode != 1) CHECK(s.handover_cut_blocks == 2 && s.bytes_rendered > 8000u * 3u && s.bytes_rendered < 11000u * 3u);
        else CHECK(s.handover_cut_blocks == 0 && s.bytes_rendered == 30000u * 3u);
        for (int k = 0; k < 5000 && synth.stats().bytes_rendered < 30000u * 3u; ++k) synth.render(out.data(), 256);
        s = synth.stats();
        CHECK(s.queue_dropped() == 0 && s.evbuf.dropped == 0 && s.bytes_rendered == 30000u * 3u);
        CHECK(tap == sent);   // complete and in order
        synth.shutdown();
    }
}
// (project decision, option A "Count the mixing too"): Wait with heavy mixing. The test's clock moves
// 2 microseconds at every read (the limit reads it every 8 messages) and mixing a block costs 5 ms of the block's 5.805 ms (86 %, as
// with user file 1 on the Sony); 30,000 note-ons wait. Each call is one block (128 frames), so a call's time on the clock is that
// block's hand-over plus its mixing. The Wait time limit as before (1) keeps its quarter-block minimum of hand-over, so a block takes
// about 6.46 ms (111 % of its time, the Sony's 102 to 115 %); counting the mixing time (2) keeps every block within its 5.805 ms (up
// to 8 microseconds, 0.14 %, over: the simulated 2-microsecond cost of the clock reads outside the hand-over, at the call's start and
// between hand-over and mixing, plus the 8-message step of the check; measured 5,812 us). Both: nothing lost, all in order.
// Then mixing alone costs more than a block (7 ms): counting the mixing time still hands over 8 messages a block, so the song never stops.
// "counting the mixing time" is now the user's setting "Keep each audio block on time", so mode 2 turns on
// the real setting (SynthSettings::set_keep_block_on_time), as the Synth tab and the desktop pages do; this proves it reaches the
// per-block hand-over. With mixing beyond a block, the debug test switch "Messages always let through per block" is
// tried at 8 (the default), 4, 2 and 1: exactly that many messages go in every block, nothing is lost, all in order.
static void test_wait_limit_counts_mixing()
{
    const int64_t block_ns = 128LL * 1000000000LL / 22050;   // 5,804,988 ns
    for (int mode = 1; mode <= 2; ++mode) {
        for (int heavy = 0; heavy < 2; ++heavy)
        for (int floor_n = 8; floor_n >= 1; floor_n /= 2) {
            if (heavy && mode == 1) continue;
            if (floor_n != 8 && !heavy) continue;
            const int64_t mix_cost = heavy ? 7000000 : 5000000;
            const int count = heavy ? 2000 : 30000;
            SonivoxSynth synth;
            std::vector<uint8_t> tap;
            synth.set_render_tap_for_test(&tap);
            std::shared_ptr<std::atomic<int64_t>> fake = std::make_shared<std::atomic<int64_t>>(1000000000);
            synth.set_handover_clock_for_test([fake]() { return fake->fetch_add(2000) + 2000; });
            synth.set_mix_cost_for_test([fake, mix_cost]() { fake->fetch_add(mix_cost); });
            // The setting "Keep each audio block on time" is on by default now, so the old limit needs it off, explicitly.
            if (mode == 1) { synth.settings().set_keep_block_on_time(false); synth.set_wait_time_limit_mode_for_test(1); }
            else synth.settings().set_keep_block_on_time(true);   // the user's setting
            CHECK(synth.wait_floor() == 8);                       // the default
            synth.set_wait_floor_for_test(floor_n);
            CHECK(synth.wait_floor() == floor_n);
            synth.set_timed_events(false);
            synth.settings().set_queue_messages(100000);
            synth.settings().set_evbuf_size(60000);
            synth.settings().set_evbuf_when_full(1);   // Wait
            synth.settings().set_evbuf_intake(1);
            std::string error;
            CHECK(synth.init(error));
            std::vector<int16_t> out(128 * 2);
            synth.render(out.data(), 128);   // anchors the audio clock; the first mixing time is measured
            std::vector<uint8_t> sent;
            for (int i = 0; i < count; ++i) {
                const uint8_t m[3] = {0x90, static_cast<uint8_t>(20 + i % 80), static_cast<uint8_t>(1 + i % 120)};
                CHECK(synth.push(m, 3));
                sent.insert(sent.end(), m, m + 3);
            }
            int64_t max_used = 0, min_used = std::numeric_limits<int64_t>::max();
            uint64_t max_per_block = 0, min_per_block = std::numeric_limits<uint64_t>::max();
            int calls = 0;
            const uint64_t total = static_cast<uint64_t>(count) * 3u;
            while (synth.stats().bytes_rendered < total && calls < 20000) {
                const uint64_t before_bytes = synth.stats().bytes_rendered;
                const int64_t before = fake->load();
                synth.render(out.data(), 128);
                const int64_t used = fake->load() - before;
                const uint64_t handed = (synth.stats().bytes_rendered - before_bytes) / 3u;
                ++calls;
                if (synth.stats().bytes_rendered < total) {   // a full block (the last one may be short of messages)
                    max_used = std::max(max_used, used); min_used = std::min(min_used, used);
                    max_per_block = std::max(max_per_block, handed); min_per_block = std::min(min_per_block, handed);
                }
            }
            SynthStats s = synth.stats();
            std::printf("  %s, floor %d, mixing %lld us: %d blocks for %d messages, %llu to %llu a block, a block took %lld to %lld us of %lld us (%.1f %% at most)\n",
                mode == 2 ? "Keep each audio block on time" : "Wait time limit as before", floor_n, static_cast<long long>(mix_cost / 1000), calls, count,
                static_cast<unsigned long long>(min_per_block), static_cast<unsigned long long>(max_per_block),
                static_cast<long long>(min_used / 1000), static_cast<long long>(max_used / 1000), static_cast<long long>(block_ns / 1000),
                100.0 * static_cast<double>(max_used) / static_cast<double>(block_ns));
            CHECK(s.bytes_rendered == total && s.queue_dropped() == 0 && s.evbuf.dropped == 0);   // nothing lost
            CHECK(tap == sent);                                                                    // complete and in order
            CHECK(s.handover_cut_blocks > 0);
            if (mode == 1) CHECK(max_used > block_ns + 500000);           // the old limit (a block of 6.46 ms, 11 % over; the margin is half a millisecond, 9 % of a block, far above clock noise): hand-over + mixing beyond the block
            else if (!heavy) CHECK(max_used <= block_ns + 8000 && min_per_block > 100);   // within the block, and the song moves on
            else CHECK(min_per_block == static_cast<uint64_t>(floor_n) && max_per_block == static_cast<uint64_t>(floor_n));   // mixing alone overfills: the floor a block, never stuck
            synth.shutdown();
        }
    }
}
// "Keep each audio block on time" takes effect at the next block, also while playing, and off is Wait as before.
// Wait with mixing at 86 % of a block and 30,000 note-ons waiting: with the setting on, blocks are cut (a few hundred messages
// each); turned off while playing, the next blocks hand over all that is left with no further cut. Nothing lost, all in order.
static void test_keep_block_on_time_switches_live()
{
    SonivoxSynth synth;
    std::vector<uint8_t> tap;
    synth.set_render_tap_for_test(&tap);
    std::shared_ptr<std::atomic<int64_t>> fake = std::make_shared<std::atomic<int64_t>>(1000000000);
    synth.set_handover_clock_for_test([fake]() { return fake->fetch_add(2000) + 2000; });
    synth.set_mix_cost_for_test([fake]() { fake->fetch_add(5000000); });
    synth.set_timed_events(false);
    synth.settings().set_queue_messages(100000);
    synth.settings().set_evbuf_size(60000);
    synth.settings().set_evbuf_when_full(1);   // Wait
    synth.settings().set_evbuf_intake(1);
    synth.settings().set_keep_block_on_time(true);
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(128 * 2);
    synth.render(out.data(), 128);
    std::vector<uint8_t> sent;
    const int count = 30000;
    for (int i = 0; i < count; ++i) {
        const uint8_t m[3] = {0x90, static_cast<uint8_t>(20 + i % 80), static_cast<uint8_t>(1 + i % 120)};
        CHECK(synth.push(m, 3));
        sent.insert(sent.end(), m, m + 3);
    }
    const uint64_t total = static_cast<uint64_t>(count) * 3u;
    for (int i = 0; i < 3; ++i) synth.render(out.data(), 128);
    const uint64_t cut_on = synth.stats().handover_cut_blocks;
    const uint64_t done_on = synth.stats().bytes_rendered;
    CHECK(cut_on >= 3 && done_on < total / 2);            // on: each block is cut, most messages still wait
    synth.settings().set_keep_block_on_time(false);        // off while playing
    int calls = 0;
    while (synth.stats().bytes_rendered < total && calls < 20) { synth.render(out.data(), 128); ++calls; }
    SynthStats s = synth.stats();
    std::printf("  Keep each audio block on time: on, 3 blocks took %llu messages (%llu cut); off, the rest in %d blocks\n",
                static_cast<unsigned long long>(done_on / 3u), static_cast<unsigned long long>(cut_on), calls);
    CHECK(s.handover_cut_blocks == cut_on && calls <= 3);   // off: Wait hands over everything due, no cut
    CHECK(s.bytes_rendered == total && s.queue_dropped() == 0 && s.evbuf.dropped == 0);
    CHECK(tap == sent);
    synth.shutdown();
}
// A note-on / note-off pair per two messages (the note is then in its release), on 16 channels.
static void svfix_message(int i, uint8_t m[3])
{
    const int j = i / 2;
    m[0] = static_cast<uint8_t>(((i & 1) ? 0x80 : 0x90) | (j % 16));
    m[1] = static_cast<uint8_t>(36 + (j * 7) % 60);
    m[2] = static_cast<uint8_t>((i & 1) ? 0 : 64 + j % 60);
}
// (review P1-1, measured by an earlier change): Wait with "Keep each audio block on time" and a full waiting line, on the real
// clock (the steady clock stamps the messages, places the blocks and measures the hand-over time). 700,000 messages wait in the
// synth's timed queue (size 400,000: its ring holds about 762,000) and mixing takes 4.9 ms of each 5.805 ms block (a busy wait after
// the real mixing). Before, every block counted the whole waiting line record by record (about 5 ms on the PC) inside its hand-over
// time and handed over only the 8 messages that always go; the count now walks only what became overdue since the last block, so a
// block hands over hundreds or thousands (on any machine that is not far slower than the PC, at least 200). The count stays the exact
// number of overdue records (compared with the walk from the front). Then the setting goes off and Wait hands over the rest: nothing
// lost, all in order.
static void test_wait_full_line_real_clock()
{
    const bool verify = SonivoxSynth::verify_overdue_count_for_test_;
    SonivoxSynth::verify_overdue_count_for_test_ = false;   // the walk from the front is what this test must not pay for
    SonivoxSynth synth;
    std::vector<uint8_t> tap;
    synth.set_render_tap_for_test(&tap);
    synth.set_mix_cost_for_test([]() {
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(4900);
        while (std::chrono::steady_clock::now() < until) {}
    });
    synth.settings().set_queue_messages(400000);
    synth.settings().set_evbuf_size(800000);
    synth.settings().set_evbuf_when_full(1);   // Wait
    synth.settings().set_evbuf_intake(1);
    synth.settings().set_keep_block_on_time(true);
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(128 * 2);
    synth.render(out.data(), 128);   // anchors the audio clock
    const int count = 700000;
    std::vector<uint8_t> sent;
    sent.reserve(static_cast<size_t>(count) * 3);
    bool all_taken = true;
    for (int i = 0; i < count; ++i) {
        uint8_t m[3];
        svfix_message(i, m);
        all_taken = synth.push(m, 3) && all_taken;
        sent.insert(sent.end(), m, m + 3);
    }
    CHECK(all_taken);
    std::vector<uint64_t> per_call;
    // up to 40 blocks, and no more once the line nears 380,000: a quick hand-over (12,656 a block on 12-24) had used it up before the checks below
    for (int k = 0; k < 40 && (k < 10 || synth.pending_records() > 380000); ++k) {
        const uint64_t before = synth.stats().bytes_rendered;
        synth.render(out.data(), 128);
        per_call.push_back((synth.stats().bytes_rendered - before) / 3u);
    }
    const size_t waiting = synth.pending_records();
    std::vector<uint64_t> steady(per_call.begin() + 5, per_call.end());   // the first calls take the line in and count it once
    std::sort(steady.begin(), steady.end());
    const uint64_t median = steady[steady.size() / 2], lowest = steady.front();
    std::printf("  full waiting line (700,000), Keep each audio block on time, mixing 4.9 ms a block, real clock: calls 6 to %zu handed %llu to %llu a call (median %llu); %llu handed in all, %zu still in the synth's line\n",
                per_call.size(), static_cast<unsigned long long>(lowest), static_cast<unsigned long long>(steady.back()), static_cast<unsigned long long>(median),
                static_cast<unsigned long long>(synth.stats().bytes_rendered / 3u), waiting);
    CHECK(waiting > 300000);   // the line stayed long all through (the case that crawled)
    CHECK(median >= 200);      // was 8 (the floor) before the running count
    // The running count is exact: a few blocks with the walk from the front beside it.
    const uint64_t mismatches = SonivoxSynth::overdue_count_mismatches_for_test_.load();
    SonivoxSynth::verify_overdue_count_for_test_ = true;
    for (int k = 0; k < 3; ++k) synth.render(out.data(), 128);
    CHECK(SonivoxSynth::overdue_count_mismatches_for_test_.load() == mismatches);
    CHECK(synth.overdue_shown() > 300000);   // "waiting now" is the real line, not a ceiling
    SonivoxSynth::verify_overdue_count_for_test_ = verify;
    synth.settings().set_keep_block_on_time(false);   // off: Wait hands over everything due
    int calls = 0;
    while (synth.stats().bytes_rendered < static_cast<uint64_t>(count) * 3u && calls < 400) { synth.render(out.data(), 128); ++calls; }
    const SynthStats s = synth.stats();
    CHECK(s.bytes_rendered == static_cast<uint64_t>(count) * 3u && s.queue_dropped() == 0 && s.evbuf.dropped == 0);
    CHECK(tap == sent);   // complete and in order
    synth.shutdown();
}
// (review P2-1): in Wait with "Keep each audio block on time", the synth's waiting line is held at about the size, as in the
// Drop modes (there the excess is dropped; in Wait the sender is held and the messages wait in the event buffer, nothing lost). A hand
// clock (5.805 ms a callback of one block), mixing at 5 ms of the block on the test's hand-over clock (about 3,200 messages a block
// fit), and 5,000 messages sent every block for 40 blocks: more than a block can take. Size 1,000. Before, the line grew until the
// ring was full (about 23,800 messages); now it stays at the size plus what a block that was not behind let in. Then everything is
// played: nothing lost, all in order, and "waiting now" never shows more than the line really holds.
static void test_wait_line_held_at_the_size()
{
    SonivoxSynth synth;
    std::vector<uint8_t> tap;
    synth.set_render_tap_for_test(&tap);
    std::shared_ptr<std::atomic<uint64_t>> now_us = std::make_shared<std::atomic<uint64_t>>(5000000);
    synth.set_time_source([now_us]() { return now_us->load(); });
    std::shared_ptr<std::atomic<int64_t>> fake = std::make_shared<std::atomic<int64_t>>(1000000000);
    synth.set_handover_clock_for_test([fake]() { return fake->fetch_add(2000) + 2000; });
    synth.set_mix_cost_for_test([fake]() { fake->fetch_add(5000000); });
    synth.set_timed_events(true);
    synth.settings().set_queue_messages(1000);
    synth.settings().set_evbuf_size(200000);
    synth.settings().set_evbuf_when_full(1);   // Wait
    synth.settings().set_evbuf_intake(1);
    synth.settings().set_keep_block_on_time(true);
    std::string error;
    CHECK(synth.init(error));
    synth.set_event_delay_frames(128);
    std::vector<int16_t> out(128 * 2);
    synth.render(out.data(), 128);   // anchors the audio clock
    std::vector<uint8_t> sent;
    int n = 0;
    size_t most_shown = 0;
    bool all_taken = true;
    for (int k = 0; k < 40; ++k) {
        for (int i = 0; i < 5000; ++i, ++n) {
            uint8_t m[3];
            svfix_message(n, m);
            all_taken = synth.push(m, 3) && all_taken;
            sent.insert(sent.end(), m, m + 3);
        }
        *now_us += 5805;
        synth.render(out.data(), 128);
        if (k >= 5) most_shown = std::max(most_shown, synth.overdue_shown());   // "waiting now": the overdue line at the block's start
    }
    CHECK(all_taken);
    const uint32_t most_waiting = synth.stats().queue_peak;   // "most waiting"
    const uint64_t total = static_cast<uint64_t>(n) * 3u;
    int calls = 0;
    while (synth.stats().bytes_rendered < total && calls < 2000) { *now_us += 5805; synth.render(out.data(), 128); ++calls; }
    const SynthStats s = synth.stats();
    std::printf("  Wait line held at the size (1,000): waiting now at most %zu from the 6th block on, most waiting %u, sender held %llu times; the rest played in %d more blocks\n",
                most_shown, most_waiting, static_cast<unsigned long long>(s.ev_synth_holds), calls);
    CHECK(s.ev_synth_holds > 0);       // the sender was held by the size (the ring never filled)
    CHECK(most_shown <= 1000 + 8);     // the size (plus the message that found it full)
    CHECK(most_waiting <= 1000 + 5000);   // also in the first blocks: the size plus one block's sending let in before the first cut
    CHECK(s.bytes_rendered == total && s.queue_dropped() == 0 && s.evbuf.dropped == 0);
    CHECK(tap == sent);   // complete and in order
    synth.shutdown();
}
// (project decision of 11-18; it is
// the setting "Keep each audio block on time" in the Drop choices now): the Drop
// modes with heavy mixing, the time limit as before (quarter-block minimum) against counting the mixing time. A steady stream: 1,000
// note-ons arrive in every block (5.805 ms), stamped on the test's clock, for 200 blocks; size 2,000. The hand-over clock moves 8
// microseconds at every read (read every 8 messages: about 1 microsecond a message); mixing a block costs 5 ms (86 %, as on the Sony
// with user file 1) or 7 ms (more than a block). Printed: how long a block took (hand-over + mixing) and how many messages were
// dropped. As before: a block may take up to a quarter block of hand-over on top of the mixing (measured: 6,032 us, 103.9 %, with
// 5 ms mixing; 8,032 us, 138.4 %, with 7 ms), nothing dropped. Counting the mixing time: each block within its length (5,832 us,
// 100.5 %: the few clock reads outside the hand-over), about 19 % dropped; with 7 ms mixing 8 messages a block, about 98 % dropped.
// Both: every message is either played or counted as dropped, and what is played is in order.
static void test_drop_limit_counts_mixing()
{
    const int64_t block_ns = 128LL * 1000000000LL / 22050;   // 5,804,988 ns
    const int blocks = 200;
    for (int rule : {0, 2}) {   // Drop newest events, Drop oldest events
        for (int scene = 0; scene < 3; ++scene) {   // 0: 5 ms mixing, 1: 7 ms mixing, 2: 5 ms mixing and 2,000 messages a block
            for (int counts = 0; counts < 2; ++counts) {
                const bool heavy = scene == 1;
                const int per_block = scene == 2 ? 2000 : 1000;
                const int64_t mix_cost = heavy ? 7000000 : 5000000;
                SonivoxSynth synth;
                std::vector<uint8_t> tap;
                synth.set_render_tap_for_test(&tap);
                std::shared_ptr<std::atomic<uint64_t>> us = std::make_shared<std::atomic<uint64_t>>(1000000000ull);
                synth.set_time_source([us]() { return us->load(); });
                std::shared_ptr<std::atomic<int64_t>> fake = std::make_shared<std::atomic<int64_t>>(1000000000);
                synth.set_handover_clock_for_test([fake]() { return fake->fetch_add(8000) + 8000; });
                synth.set_mix_cost_for_test([fake, mix_cost]() { fake->fetch_add(mix_cost); });
                synth.settings().set_keep_block_on_time(counts == 1);   // the setting (was the Drop modes' test switch)
                synth.set_timed_events(false);
                synth.settings().set_queue_messages(2000);
                synth.settings().set_evbuf_size(60000);
                synth.settings().set_evbuf_when_full(rule);
                synth.settings().set_evbuf_intake(1);
                std::string error;
                CHECK(synth.init(error));
                std::vector<int16_t> out(128 * 2);
                synth.render(out.data(), 128);   // anchors the audio clock; the first mixing time is measured
                std::vector<uint8_t> sent;
                int64_t max_used = 0, sum_used = 0;
                int measured = 0;
                for (int b = 0; b < blocks; ++b) {
                    for (int i = 0; i < per_block; ++i) {
                        const int n = b * per_block + i;
                        const uint8_t m[3] = {0x90, static_cast<uint8_t>(20 + n % 80), static_cast<uint8_t>(1 + n % 120)};
                        synth.push(m, 3);
                        sent.insert(sent.end(), m, m + 3);
                    }
                    us->fetch_add(5805);
                    const int64_t before = fake->load();
                    synth.render(out.data(), 128);
                    const int64_t used = fake->load() - before;
                    if (b >= 10) { max_used = std::max(max_used, used); sum_used += used; ++measured; }
                }
                // the stream ends: the rest is played or dropped
                const uint64_t total = static_cast<uint64_t>(per_block) * blocks;
                auto accounted = [&synth]() { const SynthStats s = synth.stats(); return s.bytes_rendered / 3u + s.queue_dropped() + s.evbuf.dropped; };
                for (int k = 0; k < 20000 && accounted() < total; ++k) { us->fetch_add(5805); synth.render(out.data(), 128); }
                const SynthStats s = synth.stats();
                const uint64_t dropped = s.queue_dropped() + s.evbuf.dropped;
                std::printf("  Drop %s, %d messages a block, mixing %lld us, time limit %s: a block took %lld us on average, %lld us at most, of %lld us (%.1f %% at most); "
                            "dropped %llu of %llu messages (%.1f %%)\n",
                    rule == 0 ? "newest events" : "oldest events", per_block, static_cast<long long>(mix_cost / 1000), counts ? "counting mixing time" : "as before",
                    static_cast<long long>(sum_used / std::max(measured, 1) / 1000), static_cast<long long>(max_used / 1000), static_cast<long long>(block_ns / 1000),
                    100.0 * static_cast<double>(max_used) / static_cast<double>(block_ns), static_cast<unsigned long long>(dropped),
                    static_cast<unsigned long long>(total), 100.0 * static_cast<double>(dropped) / static_cast<double>(total));
                CHECK(s.bytes_rendered / 3u + dropped == total);   // every message played or counted as dropped
                {   // what is played is in order (a subsequence of what was sent, whole messages)
                    size_t j = 0;
                    bool in_order = tap.size() % 3 == 0;
                    for (size_t i = 0; in_order && i < tap.size(); i += 3) {
                        while (j + 3 <= sent.size() && std::memcmp(&sent[j], &tap[i], 3) != 0) j += 3;
                        if (j + 3 > sent.size()) in_order = false; else j += 3;
                    }
                    CHECK(in_order);
                }
                // counting the mixing time: within the block (plus up to 5 clock reads outside the hand-over); when mixing alone is
                // longer than the block, only the 8 messages a block always gets go on top of it
                if (counts) CHECK(max_used <= std::max(block_ns, mix_cost) + 40000);
                else CHECK(max_used > block_ns + 200000);           // as before: the hand-over (up to a quarter block) on top of the mixing
                if (counts) CHECK(dropped > 0);                      // what did not fit was dropped by the rule
                else if (per_block == 1000) CHECK(dropped == 0);     // as before, 1,000 messages a block fit in the quarter-block minimum
                else CHECK(dropped > 0);                             // 2,000 do not: the rule drops there too
                synth.shutdown();
            }
        }
    }
}
// (review P2-1): one audio call 6 ms late while Sonivox is on time loses nothing. Size 64, 300 (or 60) messages a call,
// every one scheduled; call 10 comes 6 ms late and call 11 on time again. The audio timeline absorbs the late call (nothing is
// overdue there) and no block is cut (the time limit's clock stands still), so the synth is never behind: no rule may drop anything.
// the earlier change's wall-clock guess dropped 300 (55 at 60 a call) in Drop newest events and Drop but keep note-offs here.
static void test_one_late_call_drops_nothing()
{
    struct Case { int mode; int per_call; };
    for (const Case k : {Case{0, 300}, Case{3, 300}, Case{2, 300}, Case{4, 300}, Case{0, 60}}) {
        HandClock c;
        c.synth.set_handover_clock_for_test([]() { return int64_t(1000000000); });   // never cut: this test is about "behind"
        c.start(k.mode);
        for (int call = 1; call <= 20; ++call) {
            uint64_t advance = 11610;
            if (call == 10) advance += 6000;   // one late call
            if (call == 11) advance -= 6000;   // the next one on time again
            c.now += advance;
            for (int i = 0; i < k.per_call; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100}; CHECK(c.synth.push(m, 3)); }
            c.synth.render(c.out.data(), 256);
        }
        for (int j = 0; j < 4; ++j) c.callback(11610);
        SynthStats s = c.synth.stats();
        std::printf("  one late call, when full %d, %d a call: rendered %llu of %d messages, dropped %llu, most waiting %u\n", k.mode, k.per_call,
            static_cast<unsigned long long>(s.bytes_rendered / 3), 20 * k.per_call, static_cast<unsigned long long>(s.queue_dropped()), s.queue_peak);
        CHECK(s.queue_dropped() == 0 && s.evbuf.dropped == 0 && s.evbuf.dropped_oldest == 0);
        CHECK(s.bytes_rendered == static_cast<uint64_t>(20 * k.per_call) * 3);
        c.synth.shutdown();
    }
}
// (review P2-2): a System Exclusive message too long to hand over whole comes in pieces; only the first starts with F0. A dropped
// piece must take the rest of its message with it: Sonivox would read bare data bytes with the last channel status and play notes never
// released. The last status handed over is a note-on, so a bare piece of 0x40 bytes would start notes.
static void silent_note_ons(SonivoxSynth& synth, int n)   // note-ons with velocity 0 (releases): they fill the queue and make no sound
{
    for (int i = 0; i < n; ++i) { const uint8_t m[3] = {0x90, static_cast<uint8_t>(i % 100), 0}; CHECK(synth.push(m, 3)); }
}
static void test_sysex_pieces_dropped_with_first_piece(int when_full)   // 0 = Drop (the full-queue drop of a first piece)
{
    SonivoxSynth synth;
    queue_rig(synth, when_full);
    silent_note_ons(synth, 100);                                       // 64 wait in the queue; the rest is dropped (36)
    std::vector<uint8_t> first(2000, 0x40), middle(2000, 0x40), last(2000, 0x40);
    first.front() = 0xF0;                                               // F0 start, no end
    last.back() = 0xF7;
    CHECK(synth.push(first.data(), first.size()));
    CHECK(synth.push(middle.data(), middle.size()));
    CHECK(synth.push(last.data(), last.size()));
    const uint8_t after[3] = {0x90, 1, 0};                              // a normal message after the broken one is judged on its own
    CHECK(synth.push(after, 3));
    render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 36 + 3 + 1);   // 36 flood, 3 pieces, the final message (queue still full)
    CHECK(s.bytes_rendered == 64 * 3);                                  // no piece reached Sonivox
    for (int i = 0; i < 4; ++i) render_peak(synth, 1);
    CHECK(synth.stats().voices == 0);                                   // no note was started by bare data bytes
    CHECK(render_peak(synth, 20) == 0);
    synth.shutdown();
}
static void test_sysex_pieces_dropped_with_first_piece_drop() { test_sysex_pieces_dropped_with_first_piece(0); }
// the same in "Drop but keep note-offs": the releases that fill the queue are all kept (spare memory), the first piece of a
// long System Exclusive message is dropped (it is no release), and the rest of that message goes with it. The final release is kept too.
static void test_sysex_pieces_dropped_with_first_piece_keep_note_offs()
{
    SonivoxSynth synth;
    queue_rig(synth, 3);
    const uint8_t on[3] = {0x90, 60, 100};
    CHECK(synth.push(on, 3));                                           // the last status handed over: a note-on that bare data would repeat
    silent_note_ons(synth, 100);                                        // releases: all kept, the queue is over its size
    std::vector<uint8_t> first(2000, 0x40), middle(2000, 0x40), last(2000, 0x40);
    first.front() = 0xF0;
    last.back() = 0xF7;
    CHECK(synth.push(first.data(), first.size()));
    CHECK(synth.push(middle.data(), middle.size()));
    CHECK(synth.push(last.data(), last.size()));
    const uint8_t after[3] = {0x90, 1, 0};
    CHECK(synth.push(after, 3));
    render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 3);   // the three pieces only
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOffs] == 0);
    CHECK(s.ev_synth_holds == 0);
    for (int i = 0; i < 4; ++i) render_peak(synth, 1);
    CHECK(synth.stats().bytes_rendered == 3 + 100 * 3 + 3);             // no piece reached Sonivox
    render_peak(synth, 300);
    CHECK(synth.stats().voices == 0);                                   // note 60 was released by the silent note-on; nothing bare started a note
    synth.shutdown();
}
// The filter itself (used by the sender, the take and the audio thread): a dropped piece that does not end its message drops the rest.
static void test_sysex_pieces_filter_rules()
{
    SysExPieces f;
    const uint8_t first[3] = {0xF0, 0x40, 0x40}, mid[2] = {0x40, 0x40}, end[2] = {0x40, 0xF7}, note[3] = {0x90, 60, 100}, rt[1] = {0xF8};
    CHECK(!f.skip(first, 3));
    f.dropped(first, 3);
    CHECK(f.skip(mid, 2));                      // a later piece of the broken message
    CHECK(!f.skip(rt, 1));                      // a real-time byte is no part of any message
    CHECK(f.skip(mid, 2));
    CHECK(f.skip(end, 2));                      // the last piece: dropped, then the message is over
    CHECK(!f.skip(mid, 2));                     // data bytes with nothing dropped before pass (they belong to an accepted message)
    f.dropped(first, 3);
    CHECK(!f.skip(note, 3));                    // a new message with a status byte starts clean
    CHECK(!f.skip(mid, 2));
    const uint8_t whole[4] = {0xF0, 0x40, 0x40, 0xF7};
    f.dropped(whole, 4);                        // a whole message dropped: nothing follows it
    CHECK(!f.skip(mid, 2));
}
// The audio thread's own check: data bytes with no System Exclusive start handed over are never given to Sonivox.
static void test_sysex_piece_without_start_not_rendered()
{
    SonivoxSynth synth;
    queue_rig(synth, 0);
    const uint8_t on[3] = {0x90, 60, 0};
    CHECK(synth.push(on, 3));
    const uint8_t bare[4] = {0x40, 0x40, 0x40, 0xF7};
    CHECK(synth.push(bare, 4));
    render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.bytes_rendered == 3);
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 1);
    CHECK(s.voices == 0);
    // A whole SysEx in two pieces still goes through.
    const uint8_t p1[3] = {0xF0, 0x7E, 0x7F}, p2[3] = {0x09, 0x01, 0xF7};
    CHECK(synth.push(p1, 3));
    CHECK(synth.push(p2, 3));
    render_peak(synth, 1);
    CHECK(synth.stats().bytes_rendered == 9);
    CHECK(synth.stats().queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 1);
    synth.shutdown();
}
// Wait mode is unchanged: the pieces wait in order behind a full queue and all reach Sonivox; nothing is dropped.
static void test_sysex_pieces_wait_unchanged()
{
    SonivoxSynth synth;
    queue_rig(synth, 1);
    silent_note_ons(synth, 100);
    std::vector<uint8_t> first(2000, 0x40), middle(2000, 0x40), last(2000, 0x40);
    first.front() = 0xF0; last.back() = 0xF7;
    CHECK(synth.push(first.data(), first.size()));
    CHECK(synth.push(middle.data(), middle.size()));
    CHECK(synth.push(last.data(), last.size()));
    for (int i = 0; i < 12; ++i) render_peak(synth, 1);
    SynthStats s = synth.stats();
    CHECK(s.queue_dropped() == 0);
    CHECK(s.evbuf.dropped == 0);
    CHECK(s.bytes_rendered == 100 * 3 + 6000);
    CHECK(s.voices == 0);
    synth.shutdown();
}
// a new queue size is applied at once, also while messages wait. 1,000 numbered note messages wait; the
// size goes 10,000 -> 100,000 (a bigger ring) -> 1 (a smaller ring): every waiting message is kept and reaches Sonivox once, in order
// (Wait). Then size 1 with a Drop rule: messages are dropped and counted, and no note is left sounding.
static std::vector<uint32_t> tap_notes(const std::vector<uint8_t>& tap)
{
    std::vector<uint32_t> got;
    for (size_t i = 0; i + 2 < tap.size(); ) {
        const uint8_t s = tap[i];
        if ((s == 0x90 || s == 0x80) && tap[i + 1] >= 30 && tap[i + 1] < 90) { got.push_back(pack(s, tap[i + 1], tap[i + 2])); i += 3; }
        else ++i;
    }
    return got;
}
static void test_apply_queue_size_live()
{
    {
        SonivoxSynth synth;
        synth.set_timed_events(false);
        synth.settings().set_queue_messages(10000);
        synth.settings().set_evbuf_size(4000);
        synth.settings().set_evbuf_when_full(1);   // Wait
        synth.settings().set_evbuf_intake(0);      // an event thread hands messages over at once, without a render
        std::string error;
        CHECK(synth.init(error));
        CHECK(synth.queue_limit() == 10000);
        std::vector<uint8_t> tap;
        synth.set_render_tap_for_test(&tap);
        std::vector<uint32_t> sent;
        for (int i = 0; i < 500; ++i) {
            const uint8_t note = static_cast<uint8_t>(30 + i % 60), vel = static_cast<uint8_t>(1 + i % 126);
            const uint8_t on[3] = {0x90, note, vel}, off[3] = {0x80, note, 0};
            CHECK(synth.push(on, 3)); CHECK(synth.push(off, 3));
            sent.push_back(pack(0x90, note, vel)); sent.push_back(pack(0x80, note, 0));
        }
        wait_until([&] { return synth.pending_records() >= 1000; });
        CHECK(synth.pending_records() == 1000);
        const size_t ring0 = synth.ring_capacity();
        synth.settings().set_queue_messages(100000);
        CHECK(synth.apply_queue_size());                         // at once, with 1,000 messages waiting
        const size_t ringBig = synth.ring_capacity();
        CHECK(synth.queue_limit() == 100000 && ringBig > ring0 && synth.pending_records() == 1000);
        CHECK(synth.stats().queue_wanted == synth.stats().queue_limit);
        synth.settings().set_queue_messages(1);
        CHECK(synth.apply_queue_size());                         // smaller ring: the 1,000 waiting messages still fit
        CHECK(synth.queue_limit() == 1 && synth.ring_capacity() < ringBig && synth.pending_records() == 1000);
        for (int i = 0; i < 4000 && synth.pending_records() > 0; ++i) render_peak(synth, 1);
        for (int i = 0; i < 200; ++i) render_peak(synth, 1);
        const std::vector<uint32_t> got = tap_notes(tap);
        size_t same = 0;
        while (same < got.size() && same < sent.size() && got[same] == sent[same]) ++same;
        std::printf("  queue size live: 10,000 -> 100,000 -> 1 with 1,000 waiting: %zu reached Sonivox, first %zu in order\n", got.size(), same);
        CHECK(got.size() == sent.size() && same == sent.size());
        SynthStats s = synth.stats();
        CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kAll] == 0 && s.voices == 0);
        synth.set_render_tap_for_test(nullptr);
        synth.shutdown();
    }
    {   // size 1 with "Drop newest notes": drops are counted and no note is left sounding
        SonivoxSynth synth;
        queue_rig(synth, 3);
        synth.settings().set_queue_messages(1);
        CHECK(synth.apply_queue_size() && synth.queue_limit() == 1);
        for (int i = 0; i < 200; ++i) {
            const uint8_t on[3] = {0x90, static_cast<uint8_t>(30 + i % 60), 100}, off[3] = {0x80, static_cast<uint8_t>(30 + i % 60), 0};
            CHECK(synth.push(on, 3)); CHECK(synth.push(off, 3));
        }
        for (int i = 0; i < 400; ++i) render_peak(synth, 1);
        SynthStats s = synth.stats();
        const uint64_t drops = s.queue_dropped();
        std::printf("  queue size 1, Drop newest notes: %llu dropped, %u voices left\n", static_cast<unsigned long long>(drops), static_cast<unsigned>(s.voices));
        CHECK(drops > 0 && s.voices == 0);
        synth.shutdown();
    }
}
// The lateness limit (a prototype, default off) acts only in the Drop modes. Timed events are on here: a message that reaches the audio
// thread long after its place in the audio is dropped by the rule, or, in Wait, played late.
static void late_drop_run(int when_full, uint64_t& late_dropped, uint64_t& rendered)
{
    SonivoxSynth synth;
    synth.set_timed_events(true);
    synth.settings().set_late_drop_ms(20);
    synth.settings().set_evbuf_size(100);
    synth.settings().set_evbuf_when_full(when_full);
    synth.settings().set_evbuf_intake(0);
    std::string error;
    CHECK(synth.init(error));
    render_peak(synth, 2);                                       // the first callbacks fix the audio clock
    const uint8_t on[3] = {0x90, 60, 100};
    CHECK(synth.push(on, 3));
    const uint8_t off[3] = {0x80, 60, 0};                        // a release is never dropped for being late
    CHECK(synth.push(off, 3));
    CHECK(wait_until([&] { return synth.pending_records() >= 2; }));   // both messages
    std::this_thread::sleep_for(std::chrono::milliseconds(400)); // well beyond 20 ms late
    render_peak(synth, 3);
    SynthStats s = synth.stats();
    late_dropped = s.queue_drops[SynthStats::kDropLate][SynthStats::kAll];
    rendered = s.bytes_rendered;
    synth.shutdown();
}
// a message 400 ms late shows as the present lateness and the worst; restarting the worst values (the Android
// player's Reset statistics) puts the worst at 0 and keeps the count; about half a second of sound on time later the lateness is 0 again.
static void test_lateness_now_and_the_restart_of_the_worst()
{
    SonivoxSynth synth;
    synth.set_timed_events(true);
    synth.settings().set_evbuf_size(100);
    synth.settings().set_evbuf_when_full(static_cast<int>(output::WhenFull::Wait));
    synth.settings().set_evbuf_intake(0);
    std::string error;
    CHECK(synth.init(error));
    render_peak(synth, 2);                                       // the first callbacks fix the audio clock
    CHECK(synth.stats().late_now_us == 0);
    const uint8_t on[3] = {0x90, 60, 100};
    CHECK(synth.push(on, 3));
    CHECK(wait_until([&] { return synth.pending_records() >= 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    render_peak(synth, 3);
    SynthStats s = synth.stats();
    std::printf("  late now %llu us, worst %llu us, late messages %llu, most waiting %u\n", static_cast<unsigned long long>(s.late_now_us),
        static_cast<unsigned long long>(s.late_max_us), static_cast<unsigned long long>(s.late_events), static_cast<unsigned>(s.queue_peak));
    CHECK(s.late_events == 1 && s.late_now_us >= 200000 && s.late_now_us == s.late_max_us && s.queue_peak >= 1 && s.max_drain_us > 0);
    synth.restart_worst_render();
    s = synth.stats();
    CHECK(s.late_max_us == 0 && s.max_drain_us == 0 && s.queue_peak == 0 && s.max_render_us == 0 && s.late_events == 1 && s.late_now_us == 0);   // the present lateness too
    render_peak(synth, 1);
    CHECK(synth.stats().late_now_us == 0);
    for (int i = 0; i < 2000 && synth.stats().late_now_us > 0; ++i) render_peak(synth, 1);
    s = synth.stats();
    CHECK(s.late_now_us == 0 && s.late_max_us == 0 && s.late_events == 1);
    synth.shutdown();
}
// a message the hand-over leaves behind at its time limit: its age shows as the present lateness while it waits, it counts as
// one late message when it is played (never while it waits), and a note the Lateness limit will drop never shows as lateness.
static void test_lateness_of_a_message_left_behind()
{
    for (int c = 0; c < 3; ++c) {   // 0 no Lateness limit; 1 a limit of 20 ms, a note start; 2 the same limit, a release (never dropped)
        uint64_t fake_us = 5000000;
        std::shared_ptr<std::atomic<int64_t>> clock = std::make_shared<std::atomic<int64_t>>(1000000000), step = std::make_shared<std::atomic<int64_t>>(0);
        SonivoxSynth synth;
        synth.set_time_source([&fake_us]() { return fake_us; });
        synth.set_handover_clock_for_test([clock, step]() { return clock->fetch_add(step->load()) + step->load(); });
        synth.set_timed_events(true);
        if (c) synth.settings().set_late_drop_ms(20);
        synth.settings().set_evbuf_size(100);
        synth.settings().set_evbuf_when_full(0);   // Drop: the hand-over stops at its time limit
        synth.settings().set_keep_block_on_time(false);   // no least number of messages that every block takes
        synth.settings().set_evbuf_intake(0);
        std::string error;
        CHECK(synth.init(error));
        std::vector<int16_t> out(SonivoxSynth::kBlockFrames * 2);
        const uint64_t block_us = static_cast<uint64_t>(SonivoxSynth::kBlockFrames) * 1000000 / synth.sample_rate();
        auto block = [&] { synth.render(out.data(), SonivoxSynth::kBlockFrames); fake_us += block_us; return synth.stats(); };
        block(); block();                          // the first callbacks fix the audio clock
        const uint8_t m[3] = {static_cast<uint8_t>(c == 2 ? 0x80 : 0x90), 60, 100};
        CHECK(synth.push(m, 3));
        CHECK(wait_until([&] { return synth.pending_records() >= 1; }));
        for (int i = 0; i < 40; ++i) fake_us += 10000;
        step->store(20000000);                     // every look at the clock takes 20 ms: no message fits into a block's time
        SynthStats a = block(), b = block();
        const uint64_t bytes_left = b.bytes_rendered;
        step->store(0);                            // the time is back: the message is played or dropped
        SynthStats p = block(), q = block();
        std::printf("  left behind, case %d: waiting: lateness %llu then %llu us (worst %llu), late messages %llu, cuts %llu; after: lateness %llu, worst %llu, late messages %llu, dropped %llu\n", c,
            static_cast<unsigned long long>(a.late_now_us), static_cast<unsigned long long>(b.late_now_us), static_cast<unsigned long long>(b.late_max_us),
            static_cast<unsigned long long>(b.late_events), static_cast<unsigned long long>(b.handover_cut_blocks), static_cast<unsigned long long>(p.late_now_us),
            static_cast<unsigned long long>(p.late_max_us), static_cast<unsigned long long>(q.late_events), static_cast<unsigned long long>(q.queue_drops[SynthStats::kDropLate][SynthStats::kAll]));
        CHECK(b.handover_cut_blocks == 2 && bytes_left == 0 && b.late_events == 0);
        if (c == 1) {
            CHECK(a.late_now_us == 0 && b.late_now_us == 0 && q.late_now_us == 0 && q.late_max_us == 0 && q.late_events == 0);
            CHECK(q.queue_drops[SynthStats::kDropLate][SynthStats::kAll] == 1 && q.bytes_rendered == 0);
        } else {
            CHECK(a.late_now_us >= 380000 && a.late_now_us <= 420000 && a.late_max_us == a.late_now_us);
            CHECK(b.late_now_us >= a.late_now_us + block_us - 1 && b.late_now_us <= a.late_now_us + block_us + 1 && b.late_max_us == b.late_now_us);
            CHECK(p.late_events == 1 && q.late_events == 1 && q.bytes_rendered == 3 && q.queue_dropped() == 0);   // once, and nothing lost
            CHECK(p.late_now_us >= b.late_now_us + block_us - 1 && p.late_now_us <= b.late_now_us + block_us + 1 && p.late_max_us == p.late_now_us && q.late_max_us == p.late_max_us);
        }
        synth.shutdown();
    }
}
// ---- two MIDI streams that share one Sonivox synthesizer (the song's and the live MIDI In one) -------------------------
extern "C" EAS_I32 MIDIBN_StreamActiveVoices(EAS_HANDLE streamHandle);
static void eas_render_blocks(EAS_DATA_HANDLE data, int blocks)
{
    EAS_PCM buf[SonivoxSynth::kBlockFrames * 2];
    for (int i = 0; i < blocks; ++i) { EAS_I32 got = 0; EAS_Render(data, buf, SonivoxSynth::kBlockFrames, &got); }
}
static void test_two_streams_share_one_synth()
{
    EAS_DATA_HANDLE data = nullptr;
    CHECK(EAS_Init(&data) == EAS_SUCCESS && data);
    EAS_HANDLE song = nullptr, live = nullptr;
    CHECK(EAS_OpenMIDIStream(data, &song, nullptr) == EAS_SUCCESS && song);
    CHECK(EAS_OpenMIDIStream(data, &live, song) == EAS_SUCCESS && live);
    EAS_U8 prog[2] = {0xC0, 19};                                // Church Organ: a sustained sound, so a stuck note is visible
    CHECK(EAS_WriteMIDIStream(data, song, prog, 2) == EAS_SUCCESS);
    // A live note-on, silenced by a song note-off on the same channel and key.
    EAS_U8 on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
    CHECK(EAS_WriteMIDIStream(data, live, on, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(MIDIBN_StreamActiveVoices(song) >= 1);
    CHECK(MIDIBN_StreamActiveVoices(live) == MIDIBN_StreamActiveVoices(song));   // one synthesizer
    CHECK(EAS_WriteMIDIStream(data, song, off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);                              // about 8.7 s: the release tail ends
    CHECK(MIDIBN_StreamActiveVoices(song) == 0);
    // And the other way round: a song note-on, silenced by a live note-off.
    CHECK(EAS_WriteMIDIStream(data, song, on, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(MIDIBN_StreamActiveVoices(live) >= 1);
    CHECK(EAS_WriteMIDIStream(data, live, off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);
    CHECK(MIDIBN_StreamActiveVoices(live) == 0);
    // Separate parsers: a live note in the middle of a song System Exclusive message does not cut it, and the message ends cleanly.
    EAS_U8 sx1[4] = {0xF0, 0x7D, 0x01, 0x02}, sx2[3] = {0x03, 0x04, 0xF7};
    CHECK(EAS_WriteMIDIStream(data, song, sx1, 4) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, live, on, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, sx2, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(MIDIBN_StreamActiveVoices(song) >= 1);               // the live note sounds
    CHECK(EAS_WriteMIDIStream(data, live, off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);
    CHECK(MIDIBN_StreamActiveVoices(song) == 0);
    // Closing the first stream first leaves the shared synthesizer for the second; both close without a fault.
    CHECK(EAS_CloseMIDIStream(data, song) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, live, on, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(MIDIBN_StreamActiveVoices(live) >= 1);
    CHECK(EAS_CloseMIDIStream(data, live) == EAS_SUCCESS);
    EAS_Shutdown(data);
}

// a note-off that reaches Sonivox in the same block as its note start has to wait until the note has started. If the
// sustain pedal is down by then, the note must still end when the pedal goes up. Sonivox's original code lost such a note-off (the
// note was still in its attack, below the level its pedal "catch" needs), so a sustained sound kept sounding for good. This happens
// when a song that fell behind catches up (render wait, a slow phone) and hands a whole stretch of the song over at once.
extern "C" EAS_U32 MIDIBN_PedalDeferredNoteOffs(EAS_DATA_HANDLE pEASData);
extern "C" void MIDIBN_SetStealRule(EAS_DATA_HANDLE pEASData, EAS_I32 rule);
// under both ways a note can replace an older one of its key. "Sonivox original" (rule 1): it waits in the old note's voice, so all
// three cases take the path under test. The other rules: it starts at once in a spare voice, so only case 2 does, where the
// note-off comes before its note has started. What sounds must be the same.
static void pedal_with_same_block_note_off(EAS_I32 rule, EAS_U32 want_waited)
{
    EAS_DATA_HANDLE data = nullptr;
    CHECK(EAS_Init(&data) == EAS_SUCCESS && data);
    MIDIBN_SetStealRule(data, rule);
    EAS_HANDLE song = nullptr;
    CHECK(EAS_OpenMIDIStream(data, &song, nullptr) == EAS_SUCCESS && song);
    EAS_U8 prog[2] = {0xC0, 19};                                // Church Organ: a sustained sound, so a stuck note is visible
    CHECK(EAS_WriteMIDIStream(data, song, prog, 2) == EAS_SUCCESS);
    EAS_U8 pedal_on[3] = {0xB0, 64, 127}, pedal_off[3] = {0xB0, 64, 0};
    EAS_U8 on60[3] = {0x90, 60, 90}, off60[3] = {0x80, 60, 0}, on64[3] = {0x90, 64, 90}, off64[3] = {0x80, 64, 0};
    // Case 1 (the organ song of the measurements): pedal down, the same key already sounding twice (Sonivox's limit per key), so a
    // third start takes over the oldest voice and waits for it to fade; its note-off comes in the same block.
    CHECK(EAS_WriteMIDIStream(data, song, pedal_on, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, off60, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);                              // about 8.7 s: every release tail ends
    const EAS_I32 left1 = MIDIBN_StreamActiveVoices(song);
    CHECK(left1 == 0);
    // Case 2: pedal up, a note-on and its note-off in one block, then the pedal goes down in that same block. The note-off came
    // BEFORE the pedal went down, so by the message order the note ends; it is not held until the pedal goes up (the
    // first fix held it until then).
    CHECK(EAS_WriteMIDIStream(data, song, on64, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, off64, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_on, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);                              // the pedal stays down
    const EAS_I32 left2 = MIDIBN_StreamActiveVoices(song);
    CHECK(left2 == 0);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    // Case 3: the note-off of a note waiting in a stolen voice comes while the pedal is down, then the pedal goes up
    // and down again, all in one block. The pedal went up after the note-off, so the late note ends without another pedal-up; the
    // earlier note on that key (its note-off also came during the pedal) is released by the pedal-up and caught again by the
    // pedal going down, as Sonivox always does for a releasing note: exactly one voice keeps sounding until the pedal goes up.
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_on, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, off60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_off, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_on, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);                              // the pedal stays down
    const EAS_I32 left3 = MIDIBN_StreamActiveVoices(song);
    CHECK(left3 == 1);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);
    const EAS_I32 left3_up = MIDIBN_StreamActiveVoices(song);
    CHECK(left3_up == 0);                                       // never a stuck note
    const EAS_U32 waited = MIDIBN_PedalDeferredNoteOffs(data);
    CHECK(waited >= want_waited);                               // the cases named above really took the path under test
    std::printf("  rule %d: pedal with a same-block note-off: voices left %d, %d and %d (expected 0, 0 and 1 with the pedal still down), %d after "
                "the pedal went up; note-offs that waited and met the pedal %lu\n", static_cast<int>(rule), static_cast<int>(left1), static_cast<int>(left2),
                static_cast<int>(left3), static_cast<int>(left3_up), static_cast<unsigned long>(waited));
    CHECK(EAS_CloseMIDIStream(data, song) == EAS_SUCCESS);
    EAS_Shutdown(data);
}
static void test_pedal_with_same_block_note_off_no_stuck_note()
{
    pedal_with_same_block_note_off(1, 3);
    for (EAS_I32 rule : {0, 2, 3}) pedal_with_same_block_note_off(rule, 1);
}

// Reset All Controllers (controller 121) turns the sustain pedal off. Notes whose note-off came while the pedal was down
// must end then, as when the pedal itself goes up; Sonivox's original code turned the pedal off without releasing them, so they kept
// sounding. Also for a note whose note-off waited for its note to start (stolen voice).
static void test_reset_all_controllers_releases_pedal_held_notes()
{
    EAS_DATA_HANDLE data = nullptr;
    CHECK(EAS_Init(&data) == EAS_SUCCESS && data);
    EAS_HANDLE song = nullptr;
    CHECK(EAS_OpenMIDIStream(data, &song, nullptr) == EAS_SUCCESS && song);
    EAS_U8 prog[2] = {0xC0, 19};                                // Church Organ: a sustained sound, so a stuck note is visible
    CHECK(EAS_WriteMIDIStream(data, song, prog, 2) == EAS_SUCCESS);
    EAS_U8 pedal_on[3] = {0xB0, 64, 127}, reset[3] = {0xB0, 121, 0};
    EAS_U8 on60[3] = {0x90, 60, 90}, off60[3] = {0x80, 60, 0}, on67[3] = {0x90, 67, 90}, off67[3] = {0x80, 67, 0};
    // Pedal down; two notes; their note-offs come while the pedal is down, so they keep sounding.
    CHECK(EAS_WriteMIDIStream(data, song, pedal_on, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on67, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(EAS_WriteMIDIStream(data, song, off60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, off67, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    const EAS_I32 held = MIDIBN_StreamActiveVoices(song);
    CHECK(held == 2);                                           // held by the pedal
    CHECK(EAS_WriteMIDIStream(data, song, reset, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);                              // about 8.7 s: every release tail ends
    const EAS_I32 left1 = MIDIBN_StreamActiveVoices(song);
    CHECK(left1 == 0);
    EAS_U8 all_notes_off[3] = {0xB0, 123, 0};                   // so that the part below starts clean even if the part above failed
    CHECK(EAS_WriteMIDIStream(data, song, all_notes_off, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);
    CHECK(MIDIBN_StreamActiveVoices(song) == 0);
    // A note waiting in a stolen voice whose note-off comes during the pedal, then Reset All Controllers, all in one block.
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 20);
    CHECK(EAS_WriteMIDIStream(data, song, pedal_on, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, on60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, off60, 3) == EAS_SUCCESS);
    CHECK(EAS_WriteMIDIStream(data, song, reset, 3) == EAS_SUCCESS);
    eas_render_blocks(data, 1500);
    const EAS_I32 left2 = MIDIBN_StreamActiveVoices(song);
    CHECK(left2 == 0);
    std::printf("  reset all controllers with the pedal down: %d notes held, voices left %d and %d (0 = none stuck)\n",
                static_cast<int>(held), static_cast<int>(left1), static_cast<int>(left2));
    CHECK(EAS_CloseMIDIStream(data, song) == EAS_SUCCESS);
    EAS_Shutdown(data);
}

static void test_late_drop_only_in_the_drop_modes()
{
    uint64_t dropped = 0, rendered = 0;
    late_drop_run(0, dropped, rendered);
    CHECK(dropped == 1 && rendered == 3);                        // Drop: the note-on is dropped, too late; the note-off is kept
    late_drop_run(2, dropped, rendered);
    CHECK(dropped == 1 && rendered == 3);                        // Drop the oldest: same
    late_drop_run(1, dropped, rendered);
    CHECK(dropped == 0 && rendered == 6);                        // Wait: ignores it, plays both messages late
}

// ---- live MIDI In has its own queue (skip) or joins the song queue (join) ----------------------------------------------
// A synth with a clock the test moves one buffer (256 frames, 11,610 us) at a time, a render tap that lists every byte in the order it
// reached Sonivox, and a fixed delay of 4096 frames (186 ms). Program 19 (Church Organ) on channel 0: it sustains until released.
struct LiveRig {
    SonivoxSynth synth;
    uint64_t now = 5000000;
    std::vector<uint8_t> tap;
    std::vector<int16_t> buf;
    LiveRig(int when_full, bool skip, int delay_frames = 4096) : buf(256 * 2)
    {
        synth.set_time_source([this]() { return now; });
        synth.set_render_tap_for_test(&tap);
        synth.set_event_delay_frames(delay_frames);
        synth.settings().set_evbuf_when_full(when_full);
        synth.settings().set_evbuf_intake(1);
        synth.settings().set_live_skips_queue(skip);
        std::string error;
        CHECK(synth.init(error));
        step();                                   // the first callback anchors the audio clock
        const uint8_t program[2] = {0xC0, 19};
        CHECK(synth.push(program, 2));
        for (int i = 0; i < 24; ++i) step();      // the program change is out
        tap.clear();
    }
    void step() { now += 11610; synth.render(buf.data(), 256); }
    void steps(int n) { for (int i = 0; i < n; ++i) step(); }
    // Where the three bytes (status, key) first appear in the tap, or -1.
    static long find(const std::vector<uint8_t>& t, uint8_t status, uint8_t key, size_t from = 0)
    {
        for (size_t i = from; i + 1 < t.size(); ++i) if (t[i] == status && t[i + 1] == key) return static_cast<long>(i);
        return -1;
    }
    void song_on(uint8_t key) { const uint8_t m[3] = {0x90, key, 100}; CHECK(synth.push(m, 3)); }
    void song_off(uint8_t key) { const uint8_t m[3] = {0x80, key, 0}; CHECK(synth.push(m, 3)); }
    bool live_on(uint8_t key) { const uint8_t m[3] = {0x90, key, 100}; return synth.push_live(m, 3); }
    bool live_off(uint8_t key) { const uint8_t m[3] = {0x80, key, 0}; return synth.push_live(m, 3); }
    void stop()   // what Stop does: everything waiting is thrown away, then all notes off on all 16 channels
    {
        synth.discard_pending();
        for (uint8_t ch = 0; ch < 16; ++ch) { const uint8_t m[3] = {static_cast<uint8_t>(0xB0 | ch), 123, 0}; synth.push(m, 3); }
    }
    uint32_t voices() { return synth.stats().voices; }
};

static void test_live_skip_sounds_within_one_block()
{
    LiveRig r(1, true);
    r.song_on(60);                                // waits out the 186 ms fixed delay
    r.step();
    CHECK(r.voices() == 0 && LiveRig::find(r.tap, 0x90, 60) < 0);
    CHECK(r.live_on(72));
    r.step();                                     // one buffer later: the live note is in
    CHECK(LiveRig::find(r.tap, 0x90, 72) >= 0 && r.voices() >= 1);
    CHECK(LiveRig::find(r.tap, 0x90, 60) < 0);    // and the song's note is still waiting
    r.steps(20);
    CHECK(LiveRig::find(r.tap, 0x90, 60) > LiveRig::find(r.tap, 0x90, 72));   // it came out after its delay
    CHECK(r.synth.stats().late_events == 0);
    r.live_off(72); r.song_off(60);
    r.steps(40);
    CHECK(r.synth.stats().live_dropped == 0);
    r.stop(); r.steps(300);
    CHECK(r.voices() == 0);
}

static void test_live_skip_memory_untouched_by_song_releases()
{
    // "Drop but keep note-offs": song releases fill the spare memory of the song queue (they are always pushed). Live input has its own
    // memory, so a live key is still taken, at once, and nothing of the live memory is used up.
    LiveRig r(3, true);
    r.synth.set_event_delay_frames(22050 * 40);   // a 40 s delay from now on: nothing of the song becomes due
    r.synth.settings().set_queue_messages(64);
    CHECK(r.synth.apply_queue_size());            // the song queue shrinks to 64 messages (the live queue is separate)
    for (int i = 0; i < 2000; ++i) { r.song_off(static_cast<uint8_t>(i % 100)); if (i % 50 == 49) r.step(); }
    CHECK(r.synth.pending_records() > 64);        // the releases went on past the song queue's message limit: its spare memory is in use
    CHECK(r.live_on(72));
    r.step();
    CHECK(LiveRig::find(r.tap, 0x90, 72) >= 0 && r.voices() >= 1);
    SynthStats s = r.synth.stats();
    CHECK(s.live_dropped == 0 && s.live_waits == 0);
    CHECK(r.live_off(72));
    r.step();
    CHECK(LiveRig::find(r.tap, 0x80, 72) > LiveRig::find(r.tap, 0x90, 72));
    r.stop(); r.steps(300);
    CHECK(r.voices() == 0);
}

// (review P3-2): Stop (the reset) and at once a played key that joins the song's queue (switch off) behind the reset; then
// the switch goes on and the key is released. The reset must not wipe the joined key's count: the release joins too and is written
// after its press (it used to skip ahead of it: a stuck note).
static void test_live_join_after_stop_keeps_its_count()
{
    LiveRig r(1, false);
    r.synth.discard_pending();                    // Stop: the reset marker waits in the event buffer for the next block
    CHECK(r.live_on(72));                         // joins behind it
    r.step();                                     // the marker is applied; the press waits out the fixed delay in the song queue
    r.synth.settings().set_live_skips_queue(true);
    CHECK(r.live_off(72));
    r.steps(30);
    const long on = LiveRig::find(r.tap, 0x90, 72), off = LiveRig::find(r.tap, 0x80, 72);
    CHECK(on >= 0 && off > on);
    // A reset that really throws a joined key away gives the switch back within two blocks: its count is taken off when it is
    // skipped (before, the reset set it to 0; the two-block heal alone would need one block more).
    r.synth.settings().set_live_skips_queue(false);
    CHECK(r.live_on(74));
    r.step();                                     // in the song queue
    r.synth.discard_pending();
    r.steps(2);
    CHECK(r.synth.joined_live_idle());
    CHECK(LiveRig::find(r.tap, 0x90, 74) < 0);
    r.stop(); r.steps(300);
    CHECK(r.voices() == 0);
}

static void test_live_join_keeps_its_timed_place()
{
    LiveRig r(1, false);
    CHECK(r.live_on(72));
    int blocks = 0;
    while (LiveRig::find(r.tap, 0x90, 72) < 0 && blocks < 60) { r.step(); ++blocks; }
    // 4096 frames of delay = 16 buffers of 256 frames; the note lands within about a buffer of that.
    CHECK(blocks >= 15 && blocks <= 18);
    CHECK(r.voices() >= 1);
    CHECK(r.synth.stats().late_events == 0);
    CHECK(r.live_off(72));
    r.steps(30);
    CHECK(LiveRig::find(r.tap, 0x80, 72) > LiveRig::find(r.tap, 0x90, 72));
    r.stop(); r.steps(300);
    CHECK(r.voices() == 0);
}

static void test_live_and_song_random_interleave_stop()
{
    // Song and live notes on the same keys in a random order, Stop in the middle: the order of each source is kept in the tap, and in the
    // end no note sounds. Both settings, Wait and Drop modes.
    for (int skip = 0; skip < 2; ++skip) {
        for (int when_full : {1, 0, 3}) {
            LiveRig r(when_full, skip != 0);
            uint32_t seed = 12345u + static_cast<uint32_t>(skip * 7 + when_full);
            auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
            bool song_held[8] = {}, live_held[8] = {};
            std::vector<int> accepted[8];   // live events of each key that the synth accepted: 1 press, 0 release, in the sender's order
            auto lon = [&](uint8_t key) { const uint8_t m[3] = {0x91, key, 90}; if (r.synth.push_live(m, 3)) accepted[key - 60].push_back(1); };
            auto loff = [&](uint8_t key) { const uint8_t m[3] = {0x81, key, 0}; if (r.synth.push_live(m, 3)) accepted[key - 60].push_back(0); };
            for (int step = 0; step < 1500; ++step) {
                const uint32_t v = rnd();
                const uint8_t key = static_cast<uint8_t>(60 + v % 8);
                const bool live = (v >> 4) & 1, on = (v >> 5) & 1;
                bool* held = live ? live_held : song_held;
                if (on && !held[key - 60]) { if (live) lon(key); else { const uint8_t m[3] = {0x90, key, 90}; r.synth.push(m, 3); } held[key - 60] = true; }
                else if (!on && held[key - 60]) { if (live) loff(key); else r.song_off(key); held[key - 60] = false; }
                if (step % 7 == 0) r.step();
                if (step == 700) { r.stop(); for (bool& h : song_held) h = false; for (bool& h : live_held) h = false; }
            }
            for (int k = 0; k < 8; ++k) { if (live_held[k]) loff(static_cast<uint8_t>(60 + k)); if (song_held[k]) r.song_off(static_cast<uint8_t>(60 + k)); }
            r.steps(400);
            std::printf("  interleave skip=%d when_full=%d: voices %u, live dropped %llu\n", skip, when_full, r.voices(),
                static_cast<unsigned long long>(r.synth.stats().live_dropped));
            CHECK(r.voices() == 0);
            // Order: what reached Sonivox for each live key (status 91 / 81 on channel 2) is, in order, part of what was accepted
            // (Stop and the Drop modes may remove some, never reorder: a release never comes before its own press).
            std::vector<int> seen[8];
            for (size_t i = 0; i + 2 < r.tap.size(); ++i)
                if ((r.tap[i] == 0x91 || r.tap[i] == 0x81) && r.tap[i + 1] >= 60 && r.tap[i + 1] < 68)
                    seen[r.tap[i + 1] - 60].push_back(r.tap[i] == 0x91 ? 1 : 0);
            for (int k = 0; k < 8; ++k) {
                bool in_order = true;
                size_t q = 0;
                for (int e : seen[k]) { while (q < accepted[k].size() && accepted[k][q] != e) ++q; if (q == accepted[k].size()) { in_order = false; break; } ++q; }
                CHECK(in_order);                   // every event seen is found in the accepted list, in the same order
            }
        }
    }
}

static void test_live_wait_sender_waits_nothing_lost()
{
    LiveRig r(1, true);
    const int kPairs = 3000;                      // 18,000 bytes: more than the 16 KiB live queue holds
    std::atomic<bool> done(false);
    std::atomic<int> refused(0);
    std::thread sender([&]() {
        for (int i = 0; i < kPairs; ++i) {
            const uint8_t key = static_cast<uint8_t>(40 + i % 60);
            if (!r.live_on(key)) refused++;
            if (!r.live_off(key)) refused++;
        }
        done = true;
    });
    // The renderer is held back until the sender is really waiting for room (the 18,000 bytes cannot fit the 16 KiB queue), so the
    // wait is forced and does not depend on how fast the machine is: a fast phone used to drain the queue before it ever filled.
    CHECK(wait_until([&] { return r.synth.stats().live_waits > 0; }));
    int guard = 0;
    while (!done.load() && guard++ < 200000) { r.step(); std::this_thread::sleep_for(std::chrono::microseconds(50)); }
    sender.join();
    r.steps(8);
    CHECK(refused.load() == 0);
    CHECK(r.synth.stats().live_dropped == 0);
    CHECK(r.synth.stats().live_waits > 0);        // it really did have to wait for room
    // every message arrived, in the sender's order
    size_t pos = 0; int in_order = 0;
    for (int i = 0; i < kPairs; ++i) {
        const uint8_t key = static_cast<uint8_t>(40 + i % 60);
        const long on = LiveRig::find(r.tap, 0x90, key, pos);
        if (on < 0) break;
        const long off = LiveRig::find(r.tap, 0x80, key, static_cast<size_t>(on));
        if (off < 0) break;
        pos = static_cast<size_t>(off); ++in_order;
    }
    CHECK(in_order == kPairs);
    r.stop(); r.steps(300);
    CHECK(r.voices() == 0);
}

static void test_live_drop_mode_presses_dropped_releases_kept()
{
    LiveRig r(0, true);
    int accepted = 0;
    for (int i = 0; i < 3000; ++i) if (r.live_on(static_cast<uint8_t>(30 + i % 90))) ++accepted;   // no block renders: the queue fills
    SynthStats s = r.synth.stats();
    CHECK(accepted > 1000 && accepted < 3000);
    CHECK(s.live_dropped == static_cast<uint64_t>(3000 - accepted));
    CHECK(s.queue_drops[SynthStats::kDropFull][SynthStats::kNoteOns] >= s.live_dropped);   // shown as dropped presses
    int off_ok = 0;
    for (int i = 0; i < 200; ++i) if (r.live_off(static_cast<uint8_t>(30 + i % 90))) ++off_ok;   // the last quarter is kept for these
    CHECK(off_ok == 200);   // every live release is accepted (the last quarter is kept for them)
    r.steps(5);
    r.stop(); r.steps(300);
    CHECK(r.voices() == 0);
}

static void test_live_switch_join_to_skip_no_stuck_note()
{
    LiveRig r(1, false);                          // join
    CHECK(r.live_on(72));                         // waits in the song queue for its place, 186 ms
    r.step();
    r.synth.settings().set_live_skips_queue(true);
    CHECK(r.live_off(72));                        // must not overtake its press: it goes the joined way, behind it
    r.steps(2);
    CHECK(LiveRig::find(r.tap, 0x90, 72) < 0 && LiveRig::find(r.tap, 0x80, 72) < 0);   // neither is out yet
    r.steps(25);
    const long on = LiveRig::find(r.tap, 0x90, 72), off = LiveRig::find(r.tap, 0x80, 72);
    CHECK(on >= 0 && off > on);
    r.steps(300);
    CHECK(r.voices() == 0);
    // Afterwards live input is in skip again: a note sounds within one buffer.
    CHECK(r.live_on(74));
    r.step();
    CHECK(LiveRig::find(r.tap, 0x90, 74) >= 0);
    CHECK(r.live_off(74));
    r.steps(300);
    CHECK(r.voices() == 0);
}



static void test_live_notes_between_pieces_of_a_big_song_sysex()
{
    // A 40 KiB System Exclusive message of the song arrives in 20 pieces of 2,000 bytes; live keys are pressed and released between the pieces.
    // In Wait nothing is dropped, and the song's message reaches Sonivox whole and in order (live notes are taken out of the tap before the
    // comparison: they go to their own stream or are tagged as live; they never cut the song's message apart).
    for (int skip = 0; skip < 2; ++skip) {
        LiveRig r(1, skip != 0);
        const int kPieces = 20, kPiece = 2000;
        std::vector<uint8_t> expected;
        for (int p = 0; p < kPieces; ++p) {
            std::vector<uint8_t> piece(kPiece);
            for (int i = 0; i < kPiece; ++i) piece[static_cast<size_t>(i)] = static_cast<uint8_t>((p * 7 + i) % 100 + 1);   // data bytes 1..100
            if (p == 0) piece.front() = 0xF0;
            if (p == kPieces - 1) piece.back() = 0xF7;
            expected.insert(expected.end(), piece.begin(), piece.end());
            CHECK(r.synth.push(piece.data(), piece.size()));
            const uint8_t key = static_cast<uint8_t>(50 + p);
            CHECK(r.live_on(key));
            r.step();
            CHECK(r.live_off(key));
            r.step();
        }
        r.steps(60);
        std::vector<uint8_t> song;
        for (size_t i = 0; i < r.tap.size();) {
            if ((r.tap[i] == 0x90 || r.tap[i] == 0x80) && i + 2 < r.tap.size() + 0 && r.tap[i + 1] >= 50 && r.tap[i + 1] < 70
                && (r.tap[i + 2] == 100 || r.tap[i + 2] == 0)) { i += 3; continue; }
            song.push_back(r.tap[i++]);
        }
        const SynthStats s = r.synth.stats();
        std::printf("  big sysex skip=%d: tap %zu bytes, song part %zu (expected %zu), dropped %llu live dropped %llu\n", skip, r.tap.size(),
            song.size(), expected.size(), static_cast<unsigned long long>(s.queue_dropped()), static_cast<unsigned long long>(s.live_dropped));
        CHECK(s.queue_dropped() == 0 && s.live_dropped == 0);
        CHECK(song == expected);
        r.stop(); r.steps(300);
        CHECK(r.voices() == 0);
    }
}

// (review P2-1): a long live System Exclusive message through the route output (the live view's send): Wait, skip and
// join: it arrives whole and in order; nothing is lost and no data byte becomes a note.
static void test_live_long_sysex_wait_whole_in_order()
{
    for (int skip = 0; skip < 2; ++skip) {
        for (size_t size : {size_t(20000), size_t(40000)}) {
            Rig r(65536, false);
            r.target->synth().settings().set_evbuf_when_full(1);
            r.target->synth().settings().set_evbuf_intake(1);
            r.target->synth().settings().set_live_skips_queue(skip != 0);
            std::vector<uint8_t> tap;
            r.target->synth().set_render_tap_for_test(&tap);
            CHECK(r.out->open(0).ok());
            r.sink->pump(256);
            std::vector<uint8_t> msg(size);
            for (size_t i = 0; i < size; ++i) msg[i] = static_cast<uint8_t>(i % 100 + 1);
            msg.front() = 0xF0;
            msg.back() = 0xF7;
            std::atomic<bool> done(false);
            std::atomic<bool> ok(false);
            g_live_now = true;
            std::thread sender([&]() {
                output::SystemExclusiveEvent e;
                e.status = 0xF0;
                e.data = msg.data();
                e.length = msg.size();
                ok = r.out->send_long(e).ok();
                done = true;
            });
            int guard = 0;
            while (!done.load() && guard++ < 100000) { r.sink->pump(256); std::this_thread::sleep_for(std::chrono::microseconds(100)); }
            sender.join();
            g_live_now = false;
            r.sink->pump(256 * 8);
            const SynthStats s = r.target->synth().stats();
            std::printf("  live long sysex skip=%d size=%zu: ok %d, tap %zu, live dropped %llu, queue dropped %llu, voices %u\n", skip, size,
                ok.load() ? 1 : 0, tap.size(), static_cast<unsigned long long>(s.live_dropped), static_cast<unsigned long long>(s.queue_dropped()), s.voices);
            CHECK(ok.load());
            CHECK(s.live_dropped == 0 && s.queue_dropped() == 0);
            CHECK(tap == msg);
            CHECK(s.voices == 0);
        }
    }
}

// The first piece of a live System Exclusive message is dropped (the live queue is full in a Drop mode): the rest of that message is
// dropped too, so Sonivox never reads the data bytes as notes with the running status of the last key (voices stay at the one key held).
static void test_live_sysex_first_piece_dropped_rest_dropped()
{
    LiveRig r(0, true);
    for (int i = 0; i < 3000; ++i) { const uint8_t cc[3] = {0xB1, 7, 100}; r.synth.push_live(cc, 3); }   // fill the queue (no block renders)
    const size_t piece = r.synth.live_piece_limit();
    std::vector<uint8_t> p1(piece), p2(piece), p3(100);
    for (auto* v : {&p1, &p2, &p3}) for (size_t i = 0; i < v->size(); ++i) (*v)[i] = static_cast<uint8_t>(i % 100 + 1);
    p1.front() = 0xF0;
    p3.back() = 0xF7;
    const uint64_t dropped0 = r.synth.stats().live_dropped;
    CHECK(!r.synth.push_live(p1.data(), p1.size()));   // no room: dropped
    r.steps(3);                                        // the queue drains; there is room now
    r.tap.clear();
    CHECK(!r.synth.push_live(p2.data(), p2.size()));   // dropped with its message
    CHECK(!r.synth.push_live(p3.data(), p3.size()));
    r.steps(5);
    CHECK(r.tap.empty());                              // nothing of the broken message reached Sonivox
    CHECK(r.voices() == 0);                            // and no data byte played as a note
    CHECK(r.synth.stats().live_dropped >= dropped0 + 3);
    const uint8_t whole[4] = {0xF0, 0x7F, 0x7F, 0xF7};  // a later message is taken again
    CHECK(r.synth.push_live(whole, 4));
    r.steps(300);
    CHECK(r.voices() == 0);
}

// (review P2-2): join mode in every Drop mode, the event buffer full: a live release is never silently lost (it is kept, or
// the live notes are silenced once nothing joined is in flight), so no live note hangs.
static void test_live_join_drop_modes_no_stuck_note()
{
    for (int when_full : {0, 2, 3, 4}) {   // 4 = Drop oldest notes
        LiveRig r(when_full, false, 0);            // join, no fixed delay: every pushed message is due at the next block
        r.synth.settings().set_queue_messages(64);   // the old minimum (kQueueMin is 1 now)
        r.steps(2);
        CHECK(r.live_on(61));
        CHECK(r.live_on(62));
        r.steps(2);
        CHECK(r.voices() == 2);
        CHECK(r.live_off(61));                      // among the oldest of the backlog (Drop the oldest drops there)
        for (int i = 0; i < 5000; ++i) { const uint8_t cc[3] = {0xB1, 7, 100}; r.synth.push_live(cc, 3); }
        r.live_off(62);                    // among the newest (the Drop modes drop there once the backlog is published)
        r.steps(1);                                 // the backlog is counted and published
        for (int i = 0; i < 50; ++i) { const uint8_t cc[3] = {0xB1, 7, 100}; r.synth.push_live(cc, 3); }
        r.live_on(63); r.live_off(63);
        r.steps(600);
        const SynthStats s = r.synth.stats();
        std::printf("  join drop mode %d: voices %u, queue dropped %llu, live dropped %llu\n", when_full, r.voices(),
            static_cast<unsigned long long>(s.queue_dropped()), static_cast<unsigned long long>(s.live_dropped));
        CHECK(s.queue_dropped() + s.evbuf.dropped + s.evbuf.dropped_oldest > 0);   // a rule really dropped something
        CHECK(r.voices() == 0);
    }
}

// (review P3): the lost-release fallback also lets go of the pedals. Pedal down, a note pressed, then a live release is lost
// (the live queue is full in a Drop mode): sustain off and sostenuto off come before all notes off, and no note keeps ringing.
static void test_live_lost_release_fallback_pedals()
{
    LiveRig r(0, true);
    const uint8_t pedal_down[3] = {0xB0, 64, 127};
    CHECK(r.synth.push_live(pedal_down, 3));
    CHECK(r.live_on(60));
    r.steps(3);
    CHECK(r.voices() == 1);
    for (int i = 0; i < 3000; ++i) r.live_on(static_cast<uint8_t>(30 + i % 90));   // no block renders: the live queue fills
    bool refused = false;
    for (int i = 0; i < 20000 && !refused; ++i) refused = !r.live_off(static_cast<uint8_t>(30 + i % 90));
    CHECK(refused);                                // a release really was lost
    r.tap.clear();
    r.steps(3);
    // the silencing: sustain off, sostenuto off, all notes off, on every channel, in this order
    for (uint8_t ch = 0; ch < 16; ++ch) {
        const long a = LiveRig::find(r.tap, static_cast<uint8_t>(0xB0 | ch), 64), b = LiveRig::find(r.tap, static_cast<uint8_t>(0xB0 | ch), 66),
                   c = LiveRig::find(r.tap, static_cast<uint8_t>(0xB0 | ch), 123);
        CHECK(a >= 0 && b > a && c > b);
    }
    r.steps(400);
    CHECK(r.voices() == 0);                        // the pedal was down, yet nothing rings on
}

// Wait gives up after two seconds without a rendered block (the audio is not running): the sender is not stuck for good,
// the loss is counted, and the lost release is made good by the silencing once blocks run again. No block is rendered while it waits.
static void test_live_wait_gives_up_after_two_seconds()
{
    LiveRig r(1, true);
    CHECK(r.live_on(61));
    r.steps(3);
    CHECK(r.voices() == 1);
    int guard = 0;
    while (r.live_on(static_cast<uint8_t>(30 + guard % 90)) && guard < 20000) ++guard;   // no block renders: until one cannot wait any longer
    CHECK(guard < 20000);
    const uint64_t drops0 = r.synth.stats().live_dropped;
    const auto t0 = std::chrono::steady_clock::now();
    const double a0 = awake_ms();
    CHECK(!r.live_off(61));                        // a release that finds no room: waits, then gives up
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(sec > 1.8 && awake_since(a0) < 6000.0);
    CHECK(r.synth.stats().live_dropped > drops0);
    r.steps(5);                                    // blocks run again: the live queue empties and the lost release is made good
    r.steps(400);
    CHECK(r.voices() == 0);
}

// the join-mode twin of the "first piece dropped" test: the event buffer is full in a Drop mode, the first piece of a live
// System Exclusive message is refused, so the rest of that message is dropped with it and no data byte plays as a note.
static void test_live_sysex_first_piece_dropped_rest_dropped_join()
{
    LiveRig r(0, false, 0);
    r.synth.settings().set_queue_messages(64);   // the old minimum (kQueueMin is 1 now)
    r.steps(2);
    for (int i = 0; i < 5000; ++i) { const uint8_t cc[3] = {0xB1, 7, 100}; r.synth.push_live(cc, 3); }   // fill (no block renders)
    const size_t piece = r.synth.live_piece_limit();
    std::vector<uint8_t> p1(piece), p2(piece), p3(100);
    for (auto* v : {&p1, &p2, &p3}) for (size_t i = 0; i < v->size(); ++i) (*v)[i] = static_cast<uint8_t>(i % 100 + 1);
    p1.front() = 0xF0;
    p3.back() = 0xF7;
    CHECK(!r.synth.push_live(p1.data(), p1.size()));   // no room: dropped
    r.steps(800);                                      // everything waiting plays out; there is room now
    r.tap.clear();
    CHECK(!r.synth.push_live(p2.data(), p2.size()));   // dropped with its message
    CHECK(!r.synth.push_live(p3.data(), p3.size()));
    r.steps(50);
    CHECK(r.tap.empty());                              // nothing of the broken message reached Sonivox
    CHECK(r.voices() == 0);                            // and no data byte played as a note
    const uint8_t whole[4] = {0xF0, 0x7F, 0x7F, 0xF7};  // a later message is taken again
    CHECK(r.synth.push_live(whole, 4));
    r.steps(300);
    CHECK(!r.tap.empty());
    CHECK(r.voices() == 0);
}

// (review P3-1, P3-2): the count of joined live records in flight stays right when the event buffer throws joined live
// records away (Drop the oldest): afterwards skip mode is used again at once (the live key sounds within one block), never "joined" for good.
static void test_live_joined_count_recovers_after_eviction()
{
    LiveRig r(2, true);                                // Drop the oldest, skip mode
    r.synth.settings().set_queue_messages(64);   // the old minimum (kQueueMin is 1 now)
    r.synth.settings().set_live_skips_queue(false);    // join for a moment
    for (int i = 0; i < 5000; ++i) { const uint8_t cc[3] = {0xB1, 7, 100}; r.synth.push_live(cc, 3); }   // far more than the buffer holds
    r.synth.settings().set_live_skips_queue(true);
    r.steps(800);                                      // what is left plays out; the evicted records must not count as still in flight
    r.tap.clear();
    CHECK(r.live_on(72));
    r.step();                                          // skip: one block later it sounds
    CHECK(LiveRig::find(r.tap, 0x90, 72) >= 0);
    r.live_off(72);
    r.steps(400);
    CHECK(r.voices() == 0);
}

// ---- (audit): the sound output stopped by Android -------------------------------------------------------------
// A sink that can say "my stream is gone", and that records which thread stopped and started it.
class LossSink : public FakeSink {
public:
    std::atomic<bool> lost{false};
    std::atomic<int> stop_sleep_ms{0};
    std::mutex id_lock;
    std::thread::id stop_thread, start_thread;
    // the watchdog asks this at every look. time_since_lost: while set, the longest real time from the last look that saw
    // the stream lost to a later one that saw it back (what the watchdog may count as "no block since it is back"), and how many of those.
    std::atomic<bool> time_since_lost{true};
    mutable std::atomic<int64_t> last_lost_us{0}, longest_back_us{0};
    mutable std::atomic<int> back_looks{0};
    bool stream_lost() const override
    {
        const bool is_lost = lost.load();
        const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
        if (is_lost) last_lost_us.store(now);
        else if (time_since_lost.load() && last_lost_us.load() != 0) {
            longest_back_us.store(std::max(longest_back_us.load(), now - last_lost_us.load()));
            back_looks.fetch_add(1);
        }
        return is_lost;
    }
    bool start(const AudioConfig& c, RenderFn r, std::string& error) override
    {
        { std::lock_guard<std::mutex> g(id_lock); start_thread = std::this_thread::get_id(); }
        return FakeSink::start(c, r, error);
    }
    void stop() override
    {
        { std::lock_guard<std::mutex> g(id_lock); stop_thread = std::this_thread::get_id(); }
        if (stop_sleep_ms.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(stop_sleep_ms.load()));
        FakeSink::stop();
    }
};

struct LossRig {
    LossSink* sink;
    SonivoxRouteTarget* target;
    // the synth asks here whether the output is lost (the route's own answer, passed on). A sender held by the lost output
    // asks again every 2 ms, so with hold_me() called first by its thread, eight questions mean that it is held.
    std::atomic<std::thread::id> held_thread{std::thread::id()};
    std::atomic<int> held_looks{0};
    static bool ask(void* rig)
    {
        LossRig* r = static_cast<LossRig*>(rig);
        const bool is_lost = r->target->output_lost();
        if (is_lost && std::this_thread::get_id() == r->held_thread.load()) r->held_looks.fetch_add(1);
        return is_lost;
    }
    void hold_me() { held_looks.store(0); held_thread.store(std::this_thread::get_id()); }
    bool held() const { return held_looks.load() >= 8; }
    std::unique_ptr<BatchingOutput> out;
    // evbuf_size > 0: that event buffer size, emptied only by the audio blocks (so nothing empties it while lost).
    explicit LossRig(int when_full, int evbuf_size = 0)
    {
        std::unique_ptr<LossSink> s(new LossSink());
        sink = s.get();
        std::unique_ptr<SonivoxRouteTarget> t(new SonivoxRouteTarget(std::move(s), 65536));
        target = t.get();
        t->synth().set_timed_events(false);
        t->synth().settings().set_evbuf_when_full(when_full);
        if (evbuf_size > 0) {
            t->synth().settings().set_evbuf_size(evbuf_size);
            t->synth().settings().set_evbuf_same_thread(true);
        }
        t->set_watchdog_period_ms(3);
        out.reset(new BatchingOutput(std::move(t)));
        CHECK(out->open(0).ok());
        target->synth().set_output_probe(&LossRig::ask, this);
    }
    // The output works again: blocks flow, so "lost" ends at the first one (the route shows it until then).
    // the limit counts looks about 1 ms apart, not the PC's clock: while a loaded PC stops the program for 1 to 2.3 s nobody
    // looks, and the clock alone used the limit up before the watchdog could act (12-22). A watchdog that never says it still fails.
    bool restore(int limit_looks = 1500)
    {
        sink->lost = false;
        for (int look = 0; look < limit_looks; ++look) {
            sink->pump(256);
            if (!target->output_lost()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    bool wait_lost(bool want, int limit_looks = 1500)   // looks, as restore()
    {
        for (int look = 0; look < limit_looks; ++look) {
            if (target->output_lost() == want) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
};

static void test_output_lost_drop_counts_and_silences()
{
    LossRig r(0);   // Drop
    SonivoxSynth& synth = r.target->synth();
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    r.sink->pump(SonivoxSynth::kSampleRate / 20);
    CHECK(peak(r.sink->pump(2048)) > 0);   // the note sounds
    const uint64_t rendered_before = synth.stats().bytes_rendered;
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    for (int i = 0; i < 5; ++i) r.out->send_short(pack(0x90, 61, 100));   // presses go nowhere
    SynthStats s = synth.stats();
    CHECK(s.no_output_drops == 5);
    CHECK(s.evbuf.dropped == 0 && s.queue_dropped() == 0);   // not counted as a full queue
    CHECK(r.target->output_lost());
    r.sink->pump(2048);
    // nothing of it reached Sonivox; only the release of every note, placed at the first drop (16 channels x 2 messages x 3 bytes)
    CHECK(synth.stats().bytes_rendered <= rendered_before + 16 * 2 * 3);
    CHECK(r.restore());
    CHECK(r.out->send_short(pack(0x90, 72, 100)).ok());      // the first message after the gap (a release sent during the gap went in)
    r.sink->pump(2048);
    s = synth.stats();
    CHECK(s.no_output_drops == 5 && !s.output_lost);
    CHECK(s.bytes_rendered == rendered_before + 16 * 2 * 3 + 3);   // pedal up and all notes off on all 16 channels (once for the 5 drops), then the message
    for (int i = 0; i < 100; ++i) r.sink->pump(2048);
    CHECK(peak(r.sink->pump(2048)) < 400);   // the held note was silenced, only the new one (if any) sounds
    r.out->close();
}

static void test_output_lost_wait_holds_and_loses_nothing()
{
    LossRig r(1);   // Wait
    SonivoxSynth& synth = r.target->synth();
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const uint64_t in_before = synth.stats().bytes_in;
    std::atomic<bool> done(false), sent_ok(false);
    std::thread sender([&]() { r.hold_me(); sent_ok = r.out->send_short(pack(0x90, 64, 100)).ok(); done = true; });
    CHECK(wait_until([&] { return r.held(); }));
    CHECK(!done.load());                                      // held, not dropped
    CHECK(synth.stats().bytes_in == in_before);
    r.restore();
    sender.join();
    CHECK(sent_ok.load());
    CHECK(synth.stats().bytes_in == in_before + 3);           // it went in once the output was back
    CHECK(synth.stats().no_output_drops == 0);
    r.sink->pump(2048);
    CHECK(synth.stats().bytes_rendered >= in_before + 3);
    // a hold is ended at once by Stop (the waiting senders are released); the message goes on to the event buffer
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    std::atomic<bool> done2(false);
    r.held_looks.store(0);
    std::thread sender2([&]() { r.hold_me(); r.out->send_short(pack(0x90, 65, 100)); done2 = true; });
    CHECK(wait_until([&] { return r.held(); }));
    CHECK(!done2.load());
    r.target->release_sender();
    sender2.join();
    CHECK(done2.load());
    r.sink->lost = false;
    r.out->close();
}

// (review P2-1): Stop during the loss in Wait: the held message and the player's all-notes-off both go to the event
// buffer (not thrown away), so after the output is back no voice is left sounding.
static void test_output_lost_wait_stop_keeps_the_all_notes_off()
{
    LossRig r(1);   // Wait
    SonivoxSynth& synth = r.target->synth();
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    r.sink->pump(SonivoxSynth::kSampleRate / 20);
    CHECK(peak(r.sink->pump(2048)) > 0);
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    std::atomic<bool> done(false);
    std::thread sender([&]() { r.hold_me(); r.out->send_short(pack(0x90, 65, 100)); done = true; });
    CHECK(wait_until([&] { return r.held(); }));
    CHECK(!done.load());
    const uint64_t in_before = synth.stats().bytes_in;
    r.target->release_sender();                             // Stop
    sender.join();
    r.out->send_short(pack(0xB0, 123, 0));                  // the player's all-notes-off, right after the release
    r.out->send_short(pack(0xB0, 64, 0));
    CHECK(synth.stats().bytes_in == in_before + 3 + 3 + 3);  // all three reached the event buffer
    CHECK(synth.stats().no_output_drops == 0);
    CHECK(r.restore());
    for (int i = 0; i < 200; ++i) r.sink->pump(2048);
    CHECK(peak(r.sink->pump(2048)) < 400);
    CHECK(synth.stats().voices == 0);
    r.out->close();
}

// (review P2-2): Drop mode, notes sounding, the output lost, Stop and nothing else sent: the releases got through,
// so after the return no voice is left sounding. Everything else was dropped and counted as "no sound output".
static void test_output_lost_drop_lets_releases_through()
{
    LossRig r(0);   // Drop
    SonivoxSynth& synth = r.target->synth();
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    r.sink->pump(SonivoxSynth::kSampleRate / 20);
    CHECK(peak(r.sink->pump(2048)) > 0);
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    r.out->send_short(pack(0x90, 62, 100));                 // dropped
    r.out->send_short(pack(0xB0, 7, 90));                   // dropped
    r.target->release_sender();                             // Stop
    r.out->send_short(pack(0xB0, 123, 0));                  // passes
    r.out->send_short(pack(0xB0, 64, 0));                   // passes
    r.out->send_short(pack(0x80, 60, 0));                   // passes
    SynthStats s = synth.stats();
    CHECK(s.no_output_drops == 2);
    CHECK(s.evbuf.dropped == 0 && s.queue_dropped() == 0);
    CHECK(r.restore());
    for (int i = 0; i < 200; ++i) r.sink->pump(2048);
    CHECK(peak(r.sink->pump(2048)) < 400);
    CHECK(synth.stats().voices == 0);
    r.out->close();
}

// (review A-1): live MIDI In in Wait counts its 2 s from the first sight of the loss, not anew for each message. The
// first message waits the 2 s and is dropped; a second one sent 1.5 s after the first (from another thread, as a keyboard and a
// controller would) is decided at the same moment, not 2 s later; a third one after that is dropped at once. When the sound
// returns the remembered start is cleared, so the next loss gets its 2 s again. The old code waited 2 s for each message.
// the sound returns and no message comes before it is lost again: the second loss has its own 2 s for a live note.
static void test_output_lost_live_wait_starts_afresh_without_a_message_between()
{
    LossRig r(1);   // Wait
    SonivoxSynth& synth = r.target->synth();
    const uint8_t note[3] = {0x90, 62, 100};
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    CHECK(!synth.push_live(note, 3));   // held for the 2 s, then dropped
    CHECK(r.restore());                 // blocks flow; no message is sent
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const Clock::time_point t = Clock::now();
    CHECK(!synth.push_live(note, 3));
    CHECK(ms_since(t) >= 1800);         // old code: dropped at once
    r.sink->lost = false;
    r.out->close();
}

// a restart of the sound output that fails says why, for as long as there is no sound: tried again by itself (the output only),
// or until the next open (another library build was chosen, so the synth itself had to start again).
static void test_failed_restart_tells_why()
{
    LossRig r(0);
    std::string why, error;
    CHECK(sonivox_route_output_problem(why) == 0);
    r.sink->fail_start = true;
    r.target->synth().settings().set_buffer_scale(2);
    CHECK(!r.target->apply_output_settings(error));
    CHECK(error.find("Fake audio failure") != std::string::npos && error.find("tried again") != std::string::npos);
    CHECK(r.target->output_lost());     // at once, not after the watchdog's 2 s
    CHECK(sonivox_route_output_problem(why) == 1 && why.find("Fake audio failure") != std::string::npos);
    r.target->set_stall_ms(50);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(sonivox_route_output_problem(why) == 1);   // still tried, still failing
    r.sink->fail_start = false;
    const int before = r.target->watchdog_restarts();
    for (int i = 0; i < 5000 && r.target->watchdog_restarts() < before + 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    r.target->set_stall_ms(60000);
    CHECK(r.restore());
    why.clear();
    CHECK(sonivox_route_output_problem(why) == 0 && why.empty());
    // the synth itself had to start again
    error.clear();
    r.sink->fail_start = true;
    r.target->synth().settings().set_mono(r.target->synth().settings().mono_on() ? 0 : 1);
    CHECK(!r.target->apply_output_settings(error));
    CHECK(sonivox_route_output_problem(why) == 2 && why.find("Fake audio failure") != std::string::npos);
    CHECK(r.target->apply_output_settings(error));   // another setting changed meanwhile: still no sound, so still said
    CHECK(sonivox_route_output_problem(why) == 2);
    r.sink->fail_start = false;
    CHECK(r.out->open(0).ok());
    CHECK(sonivox_route_output_problem(why) == 0);
    r.sink->fail_start = true;
    r.target->synth().settings().set_mono(r.target->synth().settings().mono_on() ? 0 : 1);
    CHECK(!r.target->apply_output_settings(error) && sonivox_route_output_problem(why) == 2);
    r.out->close();
    CHECK(sonivox_route_output_problem(why) == 0);   // closed: nothing to say
}

static void test_output_lost_live_wait_counts_two_seconds_from_the_first_sight()
{
    LossRig r(1);   // Wait
    SonivoxSynth& synth = r.target->synth();
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const Clock::time_point t0 = Clock::now();
    const double a0 = awake_ms();
    std::atomic<int> first_awake(-1), second_awake(-1);
    std::atomic<int> first_ms(-1), second_ms(-1);
    std::thread a([&]() { const uint8_t m[3] = {0x90, 60, 100}; synth.push_live(m, 3); first_awake = static_cast<int>(awake_since(a0)); first_ms = ms_since(t0); });
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    std::thread b([&]() { const uint8_t m[3] = {0x90, 61, 100}; synth.push_live(m, 3); second_awake = static_cast<int>(awake_since(a0)); second_ms = ms_since(t0); });
    a.join();
    b.join();
    CHECK(first_ms.load() >= 1900 && first_awake.load() < 2600);
    CHECK(second_ms.load() >= 1400 && second_awake.load() < 2600);   // old code: about 3500
    const double t1 = awake_ms();
    const uint8_t third[3] = {0x90, 62, 100};
    CHECK(!synth.push_live(third, 3));
    CHECK(awake_since(t1) < 300);                                    // dropped at once (old code: 2 s)
    CHECK(synth.stats().no_output_drops == 3);
    CHECK(r.restore());
    CHECK(synth.push_live(third, 3));                             // the sound is back: nothing is dropped
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const Clock::time_point t2 = Clock::now();
    CHECK(!synth.push_live(third, 3));
    CHECK(ms_since(t2) >= 1800);                                  // a new loss: a new 2 s
    r.sink->lost = false;
    r.out->close();
}

// (review A-2): in Wait the releases pass at once while the output is lost, also after a message has used up its Wait
// limit; the all-notes-off that Stop sends never waits, with or without a limit. The old code held each release for the limit and
// dropped it (and with "no limit" the panic waited for the sound).
static void test_output_lost_wait_releases_pass_at_once()
{
    LossRig r(1);   // Wait
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_wait_limit_ms(100);
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    r.sink->pump(SonivoxSynth::kSampleRate / 20);
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const Clock::time_point t0 = Clock::now();
    r.out->send_short(pack(0x90, 62, 100));                       // held for the limit, then dropped
    CHECK(ms_since(t0) >= 80);
    CHECK(synth.stats().no_output_drops == 1);
    const uint64_t in_before = synth.stats().bytes_in;
    const double a0 = awake_ms();
    r.out->send_short(pack(0x80, 60, 0));                         // a release passes at once
    r.out->send_short(pack(0xB0, 64, 0));
    CHECK(awake_since(a0) < 60);
    CHECK(synth.stats().bytes_in == in_before + 6);
    CHECK(synth.stats().no_output_drops == 1);
    // no limit: Stop's all-notes-off (a burst of releases) returns at once
    synth.settings().set_evbuf_wait_limit_ms(0);
    std::atomic<bool> done(false);
    std::thread stopper([&]() { r.out->panic(); done = true; });
    const double t1 = awake_ms();
    while (!done.load() && awake_since(t1) < 500) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(done.load());
    r.sink->lost = false;
    r.restore();
    stopper.join();
    for (int i = 0; i < 200; ++i) r.sink->pump(2048);
    CHECK(synth.stats().voices == 0);                             // nothing rings on after the return
    r.out->close();
}

// (review finding 1): while the output is lost nothing empties the event buffer. A release that the full
// buffer refuses then (after the Wait limit, or at once in a Drop mode) must still leave no note hanging: every channel
// is silenced when the sound is back. path 0: one message at a time (SonivoxSynth::push), path 1: the route's batches (push_batch).
static void lost_release_refused_by_full_buffer(int when_full, int evbuf_size, int path)
{
    LossRig r(when_full, evbuf_size);
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_wait_limit_ms(100);
    auto send = [&](uint32_t m) {
        if (path == 1) { r.out->send_short(m); return; }
        const uint8_t b[3] = {static_cast<uint8_t>(m), static_cast<uint8_t>(m >> 8), static_cast<uint8_t>(m >> 16)};
        synth.push(b, 3);
    };
    send(pack(0xC0, 19, 0));                                       // church organ: sounds as long as the key is held
    r.sink->pump(256);
    send(pack(0x90, 60, 100));
    r.sink->pump(256);
    send(pack(0x90, 61, 100));
    for (int i = 0; i < 4; ++i) r.sink->pump(SonivoxSynth::kSampleRate / 20);
    CHECK(synth.stats().voices >= 2);                              // both notes sound
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const uint64_t in_before = synth.stats().bytes_in;
    const uint64_t refused_before = synth.stats().evbuf.refused();
    const double t0 = awake_ms();
    send(pack(0x80, 60, 0));
    send(pack(0x80, 61, 0));                                       // the buffer is full: refused (Wait: after its 100 ms limit)
    CHECK(awake_since(t0) < 1000);
    const SynthStats lost_stats = synth.stats();                   // each of the 2 releases is accepted or counted, once
    const uint64_t accepted = (lost_stats.bytes_in - in_before) / 3;
    CHECK(accepted + lost_stats.no_output_drops + (lost_stats.evbuf.refused() - refused_before) == 2);
    CHECK(accepted < 2);
    // (review P1-1): nothing more is sent after the gap (Stop, Pause or the song's end during the loss). Before, the
    // release of every note waited for a later message, so the organ rang on.
    CHECK(r.restore());
    for (int i = 0; i < 30; ++i) r.sink->pump(2048);              // about 2.8 s: an organ note that was released has ended
    const int voices = static_cast<int>(synth.stats().voices);
    if (voices != 0) std::printf("  lost release refused: rule %d, size %d, path %d: %d voices ring on\n", when_full, evbuf_size, path, voices);
    CHECK(voices == 0);                                            // nothing rings on after the return
    r.out->close();
}

// "Reset statistics" (and, on Windows, every seek) put the counts of cut-off notes and missing instruments to 0, and the next
// sound block filled them again with everything since the synth opened. They count from the reset; what comes after it is counted.
static void test_reset_statistics_keeps_the_note_counts_at_zero()
{
    SonivoxSynth synth(65536);
    std::string error;
    synth.settings().set_voice_limit(2);
    CHECK(synth.init(error));
    std::vector<int16_t> out(1024 * 2);
    auto play = [&](int first, int count) {
        for (int k = 0; k < count; ++k) {
            const uint8_t on[3] = {0x90, static_cast<uint8_t>(first + k), 100};
            synth.push(on, 3);
        }
        for (int i = 0; i < 12; ++i) { synth.render(out.data(), 1024); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    };
    play(40, 12);
    const SynthStats a = synth.stats();
    CHECK(a.notes_stolen + a.notes_dropped > 0);
    synth.reset_statistics();
    for (int i = 0; i < 4; ++i) synth.render(out.data(), 1024);
    const SynthStats b = synth.stats();
    if (b.notes_stolen + b.notes_dropped != 0) std::printf("  after the reset: %llu cut off, %llu not started\n", (unsigned long long)b.notes_stolen, (unsigned long long)b.notes_dropped);
    CHECK(b.notes_stolen == 0 && b.notes_dropped == 0 && b.dls_missing == 0 && b.bank_fallbacks == 0 && b.no_instrument == 0);
    play(60, 12);
    const SynthStats c = synth.stats();
    CHECK(c.notes_stolen + c.notes_dropped > 0);
    CHECK(c.notes_stolen + c.notes_dropped <= 12);   // only the new ones
    synth.shutdown();
}

static void test_output_lost_refused_release_leaves_no_hanging_note()
{
    for (int path = 0; path < 2; ++path) {
        lost_release_refused_by_full_buffer(1, 1, path);   // Wait, size 1 (holds 1, like size 2): waits the 100 ms limit, then dropped
        lost_release_refused_by_full_buffer(1, 2, path);   // Wait, size 2 (holds 1): waits the 100 ms limit, then dropped
        lost_release_refused_by_full_buffer(0, 2, path);   // Drop, size 2: dropped at once
        lost_release_refused_by_full_buffer(2, 2, path);   // Drop the oldest, size 2: dropped at once
    }
}

// (review P1-1): Stop during the loss; its all-notes-off finds the event buffer full and is dropped; nothing more is
// sent. Before, the release of every note waited for a later message, so the organ notes rang on after the sound returned.
static void lost_stop_with_full_buffer(int when_full)
{
    LossRig r(when_full, 2);
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_wait_limit_ms(0);                   // Wait: no limit (Stop must not wait anyway)
    CHECK(r.out->send_short(pack(0xC0, 19, 0)).ok());              // church organ
    r.sink->pump(256);
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());
    r.sink->pump(256);
    CHECK(r.out->send_short(pack(0x90, 64, 100)).ok());
    for (int i = 0; i < 4; ++i) r.sink->pump(SonivoxSynth::kSampleRate / 20);
    CHECK(synth.stats().voices >= 2);
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const double t0 = awake_ms();
    r.out->release_blocked_sender();                               // what the player does on Stop, then its all-notes-off
    r.out->panic();
    CHECK(awake_since(t0) < 500);                                  // Stop's all-notes-off never waits
    CHECK(synth.stats().no_output_drops >= 1);
    CHECK(r.restore());
    for (int i = 0; i < 30; ++i) r.sink->pump(2048);              // about 2.8 s; nothing is sent after the gap
    const int voices = static_cast<int>(synth.stats().voices);
    if (voices != 0) std::printf("  Stop during the loss: rule %d: %d voices ring on\n", when_full, voices);
    CHECK(voices == 0);
    r.out->close();
}

// (review P2-1): in Wait, a note-off that finds the event buffer full while the sound is lost is held like any other
// message, not dropped: the sound returns within the Wait limit, nothing is counted as "no sound output", the note-off takes effect
// and a note that is still held keeps sounding. Before, the note-off was dropped at once (and every channel silenced later).
static void lost_wait_holds_release(int path)
{
    LossRig r(1, 2);   // Wait, size 2 (holds 1)
    SonivoxSynth& synth = r.target->synth();
    synth.settings().set_evbuf_wait_limit_ms(2000);
    auto send = [&](uint32_t m) {
        if (path == 1) { r.out->send_short(m); return; }
        const uint8_t b[3] = {static_cast<uint8_t>(m), static_cast<uint8_t>(m >> 8), static_cast<uint8_t>(m >> 16)};
        synth.push(b, 3);
    };
    send(pack(0xC0, 19, 0));                                       // church organ
    r.sink->pump(256);
    const int notes[3] = {60, 64, 67};
    for (int n : notes) { send(pack(0x90, n, 100)); r.sink->pump(256); }
    for (int i = 0; i < 4; ++i) r.sink->pump(SonivoxSynth::kSampleRate / 20);
    const int three = static_cast<int>(synth.stats().voices);
    CHECK(three >= 3);
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    send(pack(0x80, 60, 0));                                       // fills the buffer
    std::atomic<bool> done(false);
    std::thread sender([&]() { r.hold_me(); send(pack(0x80, 64, 0)); done = true; });   // finds it full: held
    CHECK(wait_until([&] { return r.held(); }));
    CHECK(!done.load());                                           // before: dropped at once
    CHECK(r.restore());
    wait_until([&] { if (done.load()) return true; r.sink->pump(256); return false; });
    CHECK(done.load());
    sender.join();
    CHECK(synth.stats().no_output_drops == 0);                     // nothing lost
    for (int i = 0; i < 30; ++i) r.sink->pump(2048);              // about 2.8 s: the two released organ notes have ended
    const int voices = static_cast<int>(synth.stats().voices);
    if (voices * 3 != three) std::printf("  Wait holds a release: path %d: %d voices of %d for 3 notes\n", path, voices, three);
    CHECK(voices * 3 == three);                                    // only the held note sounds, as before the loss
    send(pack(0x80, 67, 0));
    r.out->close();
}

static void test_output_lost_drop_releases_every_note_at_once()
{
    lost_stop_with_full_buffer(0);   // Drop
    lost_stop_with_full_buffer(1);   // Wait
    lost_stop_with_full_buffer(2);   // Drop the oldest
    for (int path = 0; path < 2; ++path) lost_wait_holds_release(path);
}

// the release of every note (the panic marker) is read while the timed queue's memory is nearly full: room for
// about 10 short messages, less than the 16 channels' releases. Before, the releases that did not fit were lost; an organ note on
// channel 16 (the last one released) rang on. Now the rest wait and go in first, in order, as soon as the audio thread made room.
static void test_panic_marker_with_full_timed_queue_leaves_no_hanging_note()
{
    SonivoxSynth::min_ring_bytes_for_test_ = 1024;   // the smallest ring (about 23,000 short messages), so the test can fill it
    struct RingFloorReset { ~RingFloorReset() { SonivoxSynth::min_ring_bytes_for_test_ = 0; } } ring_floor_reset;   // (review P3-2): also on an early return
    // A hand-moved clock, one block's time per render() (as in test_full_ring_is_the_memory_bound): on the real clock the take of 40,000
    // messages in render() looks like a stalled audio thread on the Android emulator (20 us a message), and Wait holds the rest.
    uint64_t fake_us = 5000000;
    SonivoxSynth synth;
    synth.set_time_source([&fake_us]() { return fake_us; });
    synth.set_timed_events(false);
    synth.settings().set_queue_messages(64);
    synth.settings().set_evbuf_size(60000);
    synth.settings().set_evbuf_when_full(1);              // Wait: nothing is dropped, only the ring's memory limits
    synth.settings().set_keep_block_on_time(false);       // the hand-over is not time-cut (the box is on by default since an earlier change)
    synth.settings().set_evbuf_same_thread(true);         // the buffer is emptied only at the start of each render() call
    std::string error;
    CHECK(synth.init(error));
    std::vector<int16_t> out(2048 * 2);
    auto tick_render = [&](size_t frames) { synth.render(out.data(), frames); fake_us += frames * 1000000 / 22050; };
    // How many short messages the ring takes: one render() call moves that many into it (the next is held) and plays them all.
    silent_note_ons(synth, 40000);
    tick_render(256);
    const uint64_t cap = synth.stats().bytes_rendered / 3;
    CHECK(cap > 1000 && cap < 40000);
    for (int i = 0; i < 4 && synth.stats().evbuf.fill > 0; ++i) tick_render(256);
    CHECK(synth.stats().evbuf.fill == 0 && synth.stats().bytes_rendered == 40000 * 3);
    const uint8_t organ[2] = {0xCF, 19};                  // channel 16: church organ, sounds as long as the key is held
    const uint8_t note_on[3] = {0x9F, 60, 100};
    CHECK(synth.push(organ, 2));
    CHECK(synth.push(note_on, 3));
    for (int i = 0; i < 4; ++i) tick_render(2048);
    CHECK(synth.stats().voices >= 1);
    // The first call fills the ring; the second moves all but 10 messages' room, then reads the marker.
    silent_note_ons(synth, static_cast<int>(2 * cap - 10));
    synth.silence_all_channels_for_test();
    tick_render(256);
    tick_render(256);
    CHECK(synth.stats().evbuf.fill == 0);                 // the marker was read
    for (int i = 0; i < 30; ++i) tick_render(2048);   // about 2.8 s: a released organ note has ended
    const int voices = static_cast<int>(synth.stats().voices);
    if (voices != 0) std::printf("  panic marker with a full timed queue: %d voices ring on\n", voices);
    CHECK(voices == 0);
    synth.shutdown();
}

// (review H-A2): live MIDI In in a Drop mode lets the same releases through as the song does while the output is lost,
// the system reset and the General MIDI reset included; an ordinary message is dropped and counted.
static void test_output_lost_live_drop_lets_resets_through()
{
    LossRig r(0);   // Drop
    SonivoxSynth& synth = r.target->synth();
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    const uint8_t on[3] = {0x90, 60, 100};
    CHECK(!synth.push_live(on, 3));
    CHECK(synth.stats().no_output_drops == 1);
    const uint8_t ff[1] = {0xFF};
    synth.push_live(ff, 1);
    const uint8_t gm[6] = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
    synth.push_live(gm, 6);
    CHECK(synth.stats().no_output_drops == 1);                    // old code: 3
    r.sink->lost = false;
    r.out->close();
}

// (review P3-1, P3-2): a long System Exclusive message cut by the lost output: its later pieces never arrive without
// their start, and count as "no sound output" while the output is lost.
static void test_output_lost_cut_sysex_pieces()
{
    LossRig r(0);   // Drop
    SonivoxSynth& synth = r.target->synth();
    r.sink->lost = true;
    CHECK(r.wait_lost(true));
    uint8_t start[5] = {0xF0, 0x7D, 1, 2, 3};
    uint8_t mid[2] = {4, 5};
    uint8_t tail[2] = {6, 0xF7};
    CHECK(!synth.push(start, 5));                           // the first piece: dropped for the lost output
    CHECK(!synth.push(mid, 2));                             // skipped, counted as "no sound output" (not "queue full")
    CHECK(synth.stats().no_output_drops == 2 && synth.stats().evbuf.dropped == 0);
    CHECK(r.restore());
    const uint64_t in_before = synth.stats().bytes_in;
    CHECK(!synth.push(tail, 2));                            // never delivered without its start
    CHECK(synth.stats().bytes_in == in_before);
    r.out->close();
}

// (review P3-3): the sink itself was lost (AAudio reopening) for longer than the stall time and is back: the
// watchdog does not stop and start a stream that just came back by itself.
// a song's first notes wait until the sound output has started. open() returns only after the output has played sound and
// has then asked for another block; on an output that cannot tell it returns at once.
static bool within(int ms, const std::function<bool()>& ready)   // looks every ms until ready() or the time is over
{
    for (int i = 0; i < ms && !ready(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return ready();
}
static void test_open_waits_for_the_output_to_start()
{
    Rig rig;
    rig.sink->played = 0;
    std::atomic<bool> opened{false}, ok{false};
    std::thread opener([&] { std::string e; ok = rig.target->open(0, e); opened = true; });
    CHECK(within(1000, [&] { return rig.target->is_open(); }));
    rig.sink->pump(128);                                   // the queue filled ahead: taken, not played
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(!opened);
    rig.sink->played = 1;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(!opened);                                        // it plays, but has not asked for the next block
    const auto asked = std::chrono::steady_clock::now();
    rig.sink->pump(128);
    CHECK(within(1000, [&] { return opened.load(); }));
    CHECK(ms_since(asked) < 1000);
    opener.join();
    CHECK(ok);
    rig.target->close();
}
static void test_open_does_not_wait_on_an_output_that_cannot_tell()
{
    Rig rig;                                               // has_played() stays -1
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    CHECK(rig.target->open(0, error));
    CHECK(ms_since(start) < 1000);
}
static void test_open_gives_up_on_an_output_that_never_plays()
{
    Rig rig;
    rig.sink->played = 0;
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    CHECK(rig.target->open(0, error));
    const double took = ms_since(start);
    CHECK(took >= 1400);
    CHECK(took < 5000);
    CHECK(rig.target->is_open());
}
// a sound setting changed while open() waits still reaches the output
static void test_setting_changed_while_open_waits()
{
    Rig rig;
    rig.sink->played = 0;
    std::atomic<bool> opened{false};
    std::thread opener([&] { std::string e; rig.target->open(0, e); opened = true; });
    CHECK(within(1000, [&] { SynthStats s; return sonivox_route_stats(s); }));
    CHECK(!opened);
    rig.target->synth().settings().buffer_scale = 2;
    std::string error;
    CHECK(sonivox_route_apply_output_settings(error));
    CHECK(rig.sink->start_calls == 2);
    rig.sink->played = 1;
    CHECK(within(3000, [&] { rig.sink->pump(128); return opened.load(); }));
    opener.join();
    CHECK(rig.target->is_open());
}
// a live output change: open() returns at once (the screen waits for it), the first message sent waits instead, once
static void test_deferred_start_wait_is_made_by_the_first_message()
{
    Rig rig;
    rig.sink->played = 0;
    rig.target->set_defer_start_wait(true);
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    CHECK(rig.target->open(0, error));
    CHECK(ms_since(start) < 1000);
    const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
    std::atomic<bool> sent{false};
    std::thread sender([&] { std::string e; rig.target->write(on, 3, e); sent = true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(!sent);
    rig.sink->played = 1;
    CHECK(within(1000, [&] { rig.sink->pump(128); return sent.load(); }));
    sender.join();
    rig.sink->played = 0;                                  // the next message does not wait again
    const auto next = std::chrono::steady_clock::now();
    CHECK(rig.target->write(off, 3, error));
    CHECK(ms_since(next) < 1000);
}
static void test_close_ends_the_deferred_start_wait()
{
    Rig rig;
    rig.sink->played = 0;
    rig.target->set_defer_start_wait(true);
    std::string error;
    CHECK(rig.target->open(0, error));
    const uint8_t on[3] = {0x90, 60, 100};
    std::atomic<bool> sent{false};
    const auto start = std::chrono::steady_clock::now();
    std::thread sender([&] { std::string e; rig.target->write(on, 3, e); sent = true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(!sent);
    rig.target->close();
    sender.join();
    CHECK(ms_since(start) < 1300);                         // not the whole 1.5 s
    CHECK(!rig.target->is_open());
}

// a close that comes while a change of engine (mono, half rate) has the synth shut down waits for the change and then closes;
// it used to return at once, and the change opened the output again behind it
static void test_close_during_an_engine_change()
{
    SonivoxRouteTarget target([](int, int* resolved) { if (resolved) *resolved = kSoundOpenSles; return std::unique_ptr<AudioSink>(new FakeSink()); });
    std::string error;
    CHECK(target.open(0, error));
    std::atomic<bool> hold{true}, inside{false};
    target.synth().set_render_hook([&] { inside = true; while (hold) std::this_thread::sleep_for(std::chrono::milliseconds(1)); });
    std::thread block([&] { int16_t out[256] = {0}; target.synth().render(out, 128); });   // a block that lasts: the shutdown inside the change waits for it
    while (!inside) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    target.synth().settings().set_rate16k(1);
    std::thread change([&] { std::string e; sonivox_route_apply_output_settings(e); });
    for (int i = 0; i < 5000 && target.synth().is_ready(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(!target.synth().is_ready());
    std::thread closer([&] { target.close(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    hold = false;
    block.join(); change.join(); closer.join();
    CHECK(!target.is_open());
    CHECK(!target.synth().is_ready());
    SynthStats s;
    CHECK(!sonivox_route_stats(s));
    target.close();
}

static void test_output_watchdog_leaves_a_reopened_stream()
{
    // if the PC stops for the stall time between "back" and the first block, a restart is right (no block for that long since it is
    // back). The sink measures that time as the watchdog can see it; a run in which it reached the stall time says nothing and is repeated.
    // 400 ms, not 60: Windows sleeps in steps of up to 15.6 ms, so the looks below alone take about 60 ms.
    const int stall_ms = 400, tries = 20;
    for (int attempt = 1; attempt <= tries; ++attempt) {
        LossRig r(0);
        r.target->set_stall_ms(stall_ms);
        r.sink->lost = true;
        CHECK(r.wait_lost(true));
        std::this_thread::sleep_for(std::chrono::milliseconds(600));   // longer than the stall time
        r.sink->lost = false;
        for (int i = 0; i < 1500 && r.sink->back_looks.load() < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));   // the watchdog looks at it before the first block
        const int restarts_before = r.target->watchdog_restarts();
        const bool lost_before = r.target->output_lost();
        const bool restored = r.restore();
        const int restarts_after = r.target->watchdog_restarts();
        r.sink->time_since_lost = false;
        const int64_t back_us = r.sink->longest_back_us.load();
        r.out->close();
        if (restored && back_us >= stall_ms * 1000 && attempt < tries) {   // never "back" at all is a fault, not a pause
            std::printf("  reopened stream: the PC paused, %lld ms without a block after it was back: run %d repeated\n", (long long)(back_us / 1000), attempt);
            continue;
        }
        CHECK(r.sink->back_looks.load() >= 3);
        CHECK(restarts_before == 0);
        CHECK(lost_before);                                            // still shown as lost until the first block
        CHECK(restored);
        CHECK(restarts_after == 0);
        break;
    }
}

static void test_output_stall_is_repaired_off_the_sending_thread()
{
    LossRig r(0);
    r.target->set_stall_ms(60);
    r.sink->stop_sleep_ms = 150;   // a slow stop of the sink: nobody but the watchdog may wait for it
    const std::thread::id me = std::this_thread::get_id();
    const int starts_before = r.sink->start_calls;
    // nobody pulls audio: after 60 ms the output counts as lost and the watchdog restarts the sink by itself
    CHECK(r.wait_lost(true));
    double worst = 0;
    const Clock::time_point t0 = Clock::now();
    while (ms_since(t0) < 30000 && (r.target->watchdog_restarts() < 1 || ms_since(t0) < 100)) {
        const double c = awake_ms();
        r.target->output_lost();
        r.out->send_short(pack(0x90, 60, 100));            // dropped (Drop mode); it must not wait for the sink
        worst = std::max(worst, awake_since(c));
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(r.target->watchdog_restarts() >= 1);
    CHECK(worst < 60.0);                                  // the stop took 150 ms: not on this thread
    r.sink->stop_sleep_ms = 0;
    CHECK(r.wait_lost(true));
    {
        std::lock_guard<std::mutex> g(r.sink->id_lock);
        CHECK(r.sink->stop_thread != me && r.sink->start_thread != me);
    }
    CHECK(r.sink->start_calls > starts_before);
    // the restarted output makes a block: it is back
    bool back = false;
    back = wait_until([&] { r.sink->pump(256); return !r.target->output_lost(); });
    CHECK(back);
    CHECK(r.target->synth().stats().no_output_drops > 0);
    r.out->close();
}

// ---- render wait (the user's requests test only, off by default) ----------------------
// A synth in Wait with timed events, an audio thread that asks for 128 frames at real-time pace, and the mixing time of a block set
// by the test (the hand-over clock moves by `mix` nanoseconds at every read, so a block "mixes" in exactly `mix`). The cost of a
// voice is fixed at 100 microseconds: with the 70 % target (4,063 us of a 5,805 us block) a 1 ms load leaves room for 15 note
// starts, a 5 ms load for none (the notes sounding cost too much on their own).
struct RenderWaitRig {
    SonivoxSynth synth;
    std::vector<uint8_t> tap;   // read only after finish()
    std::shared_ptr<std::atomic<int64_t>> clockv = std::make_shared<std::atomic<int64_t>>(1000000000);
    std::shared_ptr<std::atomic<int64_t>> mix = std::make_shared<std::atomic<int64_t>>(1000000);
    std::atomic<bool> stop{false}, paused{false};
    std::atomic<int64_t> ramp_from_us{0};   // > 0: from this time on the mixing time falls by 3 us per ms, from 5.6 to 4.5 ms
    std::thread audio, meter;
    // the longest time between two blocks of the audio thread (unless the test pauses it) or two looks of a thread that
    // only sleeps 1 ms at a time. The synth calls the output stalled after 30 ms without a block and lets a held message go, and a limit
    // in ms means nothing across a stop of the PC, so a run with a longer pause says nothing about the synth: the tests repeat it.
    std::atomic<int64_t> longest_pause_us{0};
    static int64_t clock_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    void note_pause(int64_t us) { int64_t old = longest_pause_us.load(); while (us > old && !longest_pause_us.compare_exchange_weak(old, us)) {} }
    bool disturbed(int attempt, const char* what)   // after finish(); true: run it again, or after kTries runs give up: the test did not run
    {
        if (longest_pause_us.load() <= g_pause_limit_us) return false;
        if (attempt >= kTries) {   // was judged all the same, so a busy PC gave a FAIL or a PASS that meant nothing
            ++g_not_run;
            std::printf("  %s: NOT RUN: the PC paused in each of %d runs (the last for %lld ms)\n", what, attempt, (long long)(longest_pause_us.load() / 1000));
            return true;
        }
        std::printf("  %s: the PC paused for %lld ms: run %d repeated\n", what, (long long)(longest_pause_us.load() / 1000), attempt);
        return true;
    }
    static const int kTries = 20;
    bool start(int when_full, bool offs, int stuck, int wait_limit_ms, int64_t mix_ns)
    {
        mix->store(mix_ns);
        synth.set_render_tap_for_test(&tap);
        auto c = clockv; auto m = mix;
        synth.set_handover_clock_for_test([c, m]() { const int64_t step = m->load(); return c->fetch_add(step) + step; });
        synth.set_render_wait_cost_for_test(100000);
        synth.set_render_wait_for_test(true, offs, stuck, 70);
        synth.settings().set_evbuf_when_full(when_full);
        synth.settings().set_evbuf_wait_limit_ms(wait_limit_ms);
        std::string error;
        if (!synth.init(error)) return false;
        audio = std::thread([this] {
            std::vector<int16_t> out(128 * 2);
            auto due = std::chrono::steady_clock::now();
            int64_t last = clock_us();
            while (!stop.load()) {
                due += std::chrono::microseconds(5805);
                std::this_thread::sleep_until(due);
                if (paused.load()) { due = std::chrono::steady_clock::now(); last = clock_us(); continue; }
                const int64_t now = clock_us(), ramp = ramp_from_us.load();
                note_pause(now - last);
                last = now;
                if (ramp > 0) mix->store(std::max<int64_t>(4500000, 5600000 - 3 * (now - ramp)));
                synth.render(out.data(), 128);
            }
        });
        meter = std::thread([this] {
            int64_t last = clock_us();
            for (bool more = true; more;) {
                more = !stop.load();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                const int64_t now = clock_us();
                note_pause(now - last);
                last = now;
            }
        });
        CHECK(wait_until([&] { return synth.blocks_rendered_count() >= 10; }));   // the first figures are out
        return true;
    }
    void finish() { stop.store(true); if (audio.joinable()) audio.join(); if (meter.joinable()) meter.join(); synth.shutdown(); }
    static int64_t ms_since(std::chrono::steady_clock::time_point t)
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
    }
    bool wait_rendered(uint64_t bytes) { return wait_until([&] { return synth.stats().bytes_rendered >= bytes; }); }   // reached Sonivox
    uint32_t wait_silent() { wait_until([&] { return synth.stats().voices == 0; }); return synth.stats().voices; }
};
static const uint8_t kRwOrgan[2] = {0xC0, 19};   // a sustained sound: the note sounds until its note-off

// Switch on, load above the target, sub-toggle A on: the second note start waits (the first sounds, the load leaves no room);
// the controller before it passes, the note-offs after it wait behind it (order). When the load falls, it goes; everything
// arrives in order, nothing lost, and the held note is not a late message (it is stamped when it is let through).
static void test_render_wait_holds_note_starts_in_order()
{
  for (int attempt = 1;; ++attempt) {
    RenderWaitRig r;
    CHECK(r.start(1, true, 1, 2000, 5000000));
    const std::vector<std::vector<uint8_t>> msgs = {{0xC0, 19}, {0x90, 60, 100}, {0xB0, 7, 100}, {0x90, 64, 100}, {0x80, 60, 0}, {0x80, 64, 0}};
    std::vector<uint8_t> sent;
    for (const auto& m : msgs) sent.insert(sent.end(), m.begin(), m.end());
    std::atomic<bool> done{false};
    std::thread sender([&] { for (const auto& m : msgs) CHECK(r.synth.push(m.data(), m.size())); done.store(true); });
    CHECK(r.wait_rendered(8));
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const bool held = !done.load() && r.synth.stats().bytes_rendered == 8;   // program, first note, controller: the second note start waits
    r.mix->store(1000000);                          // the load falls: room again
    sender.join();
    CHECK(r.wait_rendered(sent.size()));
    const SynthStats s = r.synth.stats();
    r.finish();
    if (r.disturbed(attempt, "render wait, held in order")) { if (attempt >= RenderWaitRig::kTries) break; continue; }
    std::printf("  render wait, held in order: holds %llu, longest %llu ms\n", (unsigned long long)s.rw_holds, (unsigned long long)(s.rw_longest_us / 1000));
    CHECK(held);
    CHECK(s.render_wait_on && s.rw_holds >= 1 && s.rw_longest_us >= 200000 && s.rw_gave_up == 0 && s.rw_released == 0);
    CHECK(s.evbuf.refused() == 0 && s.queue_dropped() == 0);
    CHECK(r.tap == sent);
    CHECK(s.late_events == 0);
    break;
  }
}

// Sub-toggle A off: a note-off may start a wait too (here behind a note start that is still in flight, then the load).
static void test_render_wait_a_off_note_off_waits()
{
  for (int attempt = 1;; ++attempt) {
    RenderWaitRig r;
    CHECK(r.start(1, false, 1, 2000, 5000000));
    const std::vector<std::vector<uint8_t>> msgs = {{0xC0, 19}, {0x90, 60, 100}, {0x80, 60, 0}};
    std::atomic<bool> done{false};
    std::thread sender([&] { for (const auto& m : msgs) CHECK(r.synth.push(m.data(), m.size())); done.store(true); });
    CHECK(r.wait_rendered(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const bool held = !done.load() && r.synth.stats().bytes_rendered == 5;
    r.mix->store(1000000);
    sender.join();
    CHECK(r.wait_rendered(8));
    const SynthStats s = r.synth.stats();
    r.finish();
    if (r.disturbed(attempt, "render wait, note-off")) { if (attempt >= RenderWaitRig::kTries) break; continue; }
    CHECK(held);
    CHECK(s.rw_holds >= 1 && s.rw_longest_us >= 150000 && s.evbuf.refused() == 0);
    CHECK(r.tap == std::vector<uint8_t>({0xC0, 19, 0x90, 60, 100, 0x80, 60, 0}));
    break;
  }
}

// Sub-toggle B with the notes sounding too costly on their own (a flat load above the target): 0 lets the song continue at once,
// 1 waits until the Wait limit (300 ms here) and then lets the note through (never dropped), 2 waits about 100 ms (the load does
// not fall) and continues; 2 with a load that keeps falling waits as long as it falls.
static void test_render_wait_sub_toggle_b()
{
    for (int k = 0, attempt = 1; k < 4; ++k, ++attempt) {
        const int stuck = k == 3 ? 2 : k;
        RenderWaitRig r;
        CHECK(r.start(1, true, stuck, k == 1 ? 300 : 2000, k == 3 ? 5600000 : 5000000));
        const std::vector<std::vector<uint8_t>> msgs = {{0xC0, 19}, {0x90, 60, 100}, {0x90, 64, 100}, {0x80, 60, 0}, {0x80, 64, 0}};
        std::vector<uint8_t> sent;
        for (const auto& m : msgs) sent.insert(sent.end(), m.begin(), m.end());
        if (k == 3) r.ramp_from_us.store(RenderWaitRig::clock_us());   // falls 300 us per 100 ms (more than 2 % of a block) down to 4.5 ms (still above the target), then flat
        const auto t0 = std::chrono::steady_clock::now();
        std::thread sender([&] { for (const auto& m : msgs) CHECK(r.synth.push(m.data(), m.size())); });
        sender.join();
        const int64_t took = RenderWaitRig::ms_since(t0);
        CHECK(r.wait_rendered(sent.size()));
        const SynthStats s = r.synth.stats();
        r.finish();
        if (r.disturbed(attempt, "render wait, sub-toggle B")) { if (attempt >= RenderWaitRig::kTries) attempt = 0; else --k; continue; }
        attempt = 0;
        std::printf("  render wait, sub-toggle B %d%s: sending took %lld ms, longest hold %llu ms, gave up %llu, continued %llu\n", stuck,
                    k == 3 ? " (falling load)" : "", (long long)took, (unsigned long long)(s.rw_longest_us / 1000), (unsigned long long)s.rw_gave_up,
                    (unsigned long long)s.rw_continued);
        CHECK(r.tap == sent && s.evbuf.refused() == 0);
        if (k == 0) CHECK(s.rw_longest_us < 60000 && s.rw_continued >= 1 && s.rw_gave_up == 0);
        if (k == 1) CHECK(s.rw_longest_us >= 280000 && s.rw_longest_us < 1000000 && s.rw_gave_up == 1 && s.rw_continued == 0);
        if (k == 2) CHECK(s.rw_longest_us >= 90000 && s.rw_longest_us < 280000 && s.rw_continued == 1 && s.rw_gave_up == 0);
        if (k == 3) CHECK(s.rw_longest_us >= 350000 && s.rw_continued == 1);
    }
}

// (review B-P2-1): sub-toggle B = 1 ("keep waiting") with the notes sounding too costly on their own: a held chord costs
// one Wait-limit pause (300 ms here), not one per note start. Before the fix each of the three later chord notes waited 300 ms
// again (about 0.9 s, gave up 3). Everything still arrives, in order, nothing refused.
static void test_render_wait_keep_waiting_once_per_passage()
{
  for (int attempt = 1;; ++attempt) {
    RenderWaitRig r;
    CHECK(r.start(1, true, 1, 300, 5000000));
    const std::vector<std::vector<uint8_t>> msgs = {{0xC0, 19}, {0x90, 60, 100}, {0x90, 64, 100}, {0x90, 67, 100}, {0x90, 72, 100},
                                                    {0x80, 60, 0}, {0x80, 64, 0}, {0x80, 67, 0}, {0x80, 72, 0}};
    std::vector<uint8_t> sent;
    for (const auto& m : msgs) sent.insert(sent.end(), m.begin(), m.end());
    const auto t0 = std::chrono::steady_clock::now();
    std::thread sender([&] { for (const auto& m : msgs) CHECK(r.synth.push(m.data(), m.size())); });
    sender.join();
    const int64_t took = RenderWaitRig::ms_since(t0);
    CHECK(r.wait_rendered(sent.size()));
    const SynthStats s = r.synth.stats();
    r.finish();
    if (r.disturbed(attempt, "render wait, keep waiting")) { if (attempt >= RenderWaitRig::kTries) break; continue; }
    std::printf("  render wait, keep waiting, held chord: sending took %lld ms, gave up %llu\n", (long long)took, (unsigned long long)s.rw_gave_up);
    CHECK(s.rw_gave_up == 1 && took >= 280 && took < 600);
    CHECK(r.tap == sent && s.evbuf.refused() == 0 && s.queue_dropped() == 0);
    break;
  }
}

// Stop, Pause or a seek (release_waiting_senders) frees a held sender at once: the held note start is refused (as the event
// buffer's own wait refuses it then), Stop's all-notes-off passes, no note stays sounding.
static void test_render_wait_released_by_stop()
{
  for (int attempt = 1;; ++attempt) {
    RenderWaitRig r;
    CHECK(r.start(1, true, 1, 2000, 5000000));
    const uint8_t on_a[3] = {0x90, 60, 100}, on_b[3] = {0x90, 64, 100}, all_off[3] = {0xB0, 123, 0}, pedal_up[3] = {0xB0, 64, 0};
    CHECK(r.synth.push(kRwOrgan, 2) && r.synth.push(on_a, 3));
    std::atomic<int> result{-1};
    std::thread sender([&] { result.store(r.synth.push(on_b, 3) ? 1 : 0); });
    CHECK(r.wait_rendered(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const bool held = result.load() == -1;
    const double released_at = awake_ms();
    r.synth.release_waiting_senders();
    sender.join();
    const double freed_after = awake_since(released_at);
    CHECK(r.synth.push(pedal_up, 3) && r.synth.push(all_off, 3));
    CHECK(r.wait_rendered(2 + 3 + 6));
    const uint32_t voices = r.wait_silent();
    const SynthStats s = r.synth.stats();
    r.finish();
    if (r.disturbed(attempt, "render wait, released by Stop")) { if (attempt >= RenderWaitRig::kTries) break; continue; }
    CHECK(held && freed_after < 60 && result.load() == 0);
    CHECK(voices == 0 && s.rw_released == 1 && s.rw_gave_up == 0);
    CHECK(r.tap == std::vector<uint8_t>({0xC0, 19, 0x90, 60, 100, 0xB0, 64, 0, 0xB0, 123, 0}));
    break;
  }
}

// The Drop modes: the switch has no effect (nothing is held). Live MIDI In is never held (Wait, load far above the target).
static void test_render_wait_not_in_drop_modes_nor_live()
{
    for (int mode = 0; mode < 2; ++mode) {
        RenderWaitRig r;
        r.synth.set_handover_time_limit(false);   // the test's fake mixing time would also cut the Drop modes' hand-over
        CHECK(r.start(mode == 0 ? 0 : 1, true, 1, 2000, 5000000));
        CHECK(r.synth.push(kRwOrgan, 2));
        const uint8_t on_a[3] = {0x90, 60, 100};
        CHECK(r.synth.push(on_a, 3));
        CHECK(r.wait_rendered(5));
        const double t0 = awake_ms();
        for (int i = 0; i < 20; ++i) {
            const uint8_t on[3] = {0x90, static_cast<uint8_t>(62 + i), 90}, off[3] = {0x80, static_cast<uint8_t>(62 + i), 0};
            if (mode == 0) { CHECK(r.synth.push(on, 3)); CHECK(r.synth.push(off, 3)); }
            else { CHECK(r.synth.push_live(on, 3)); CHECK(r.synth.push_live(off, 3)); }
        }
        CHECK(awake_since(t0) < 50);
        const SynthStats s = r.synth.stats();
        r.finish();
        CHECK(s.rw_holds == 0);
    }
}

// The audio thread stalls while a note start is held: the gate steps aside after the stall limit (the existing Wait rules decide).
static void test_render_wait_steps_aside_on_stall()
{
  for (int attempt = 1;; ++attempt) {
    RenderWaitRig r;
    CHECK(r.start(1, true, 1, 2000, 5000000));
    const uint8_t on_a[3] = {0x90, 60, 100}, on_b[3] = {0x90, 64, 100};
    CHECK(r.synth.push(kRwOrgan, 2) && r.synth.push(on_a, 3));
    std::atomic<int> result{-1};
    std::thread sender([&] { result.store(r.synth.push(on_b, 3) ? 1 : 0); });
    CHECK(r.wait_rendered(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const bool held = result.load() == -1;
    const auto t0 = std::chrono::steady_clock::now();
    r.paused.store(true);
    sender.join();
    const int64_t took = RenderWaitRig::ms_since(t0);
    r.paused.store(false);
    CHECK(r.wait_rendered(8));
    const SynthStats s = r.synth.stats();
    r.finish();
    if (r.disturbed(attempt, "render wait, stall")) { if (attempt >= RenderWaitRig::kTries) break; continue; }
    CHECK(held);
    CHECK(took < 200 && result.load() == 1);
    CHECK(s.rw_gave_up == 0 && s.rw_released == 0 && s.evbuf.refused() == 0);
    break;
  }
}

// A random song through push_batch (runs of up to 16, as the player's batches) while the load swings above and below the target:
// every message arrives, in order, the runs are split where a note start waits, and no note stays sounding.
static void test_render_wait_random_batches_in_order()
{
    RenderWaitRig r;
    CHECK(r.start(1, true, 2, 2000, 1000000));
    struct { uint32_t s = 77; uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; } } rng;
    std::vector<std::vector<uint8_t>> song;
    std::vector<int> open;
    for (int i = 0; i < 600; ++i) {
        if (!open.empty() && (rng.next() % 2 == 0 || open.size() > 40)) {
            const size_t k = rng.next() % open.size();
            song.push_back({0x80, static_cast<uint8_t>(open[k]), 0});
            open.erase(open.begin() + static_cast<long>(k));
        } else if (rng.next() % 8 == 0) {
            song.push_back({0xB0, 1, static_cast<uint8_t>(rng.next() % 128)});
        } else {
            int key = 30 + static_cast<int>(rng.next() % 70);
            while (std::find(open.begin(), open.end(), key) != open.end()) key = 30 + (key - 29) % 70;
            song.push_back({0x90, static_cast<uint8_t>(key), static_cast<uint8_t>(40 + rng.next() % 80)});
            open.push_back(key);
        }
    }
    for (int key : open) song.push_back({0x80, static_cast<uint8_t>(key), 0});
    std::vector<uint8_t> sent;
    for (const auto& m : song) sent.insert(sent.end(), m.begin(), m.end());
    std::atomic<bool> done{false};
    std::thread swing([&] { bool high = false; while (!done.load()) { r.mix->store(high ? 5000000 : 1000000); high = !high; std::this_thread::sleep_for(std::chrono::milliseconds(40)); } });
    std::thread sender([&] {
        size_t i = 0;
        while (i < song.size()) {
            const size_t n = std::min<size_t>(1 + rng.next() % 16, song.size() - i);
            std::vector<output::SynthEventBuffer::BatchMessage> b(n);
            for (size_t k = 0; k < n; ++k) { b[k].data = song[i + k].data(); b[k].length = song[i + k].size(); }
            CHECK(r.synth.push_batch(b.data(), n) == n);
            i += n;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        done.store(true);
    });
    sender.join();
    swing.join();
    r.mix->store(1000000);
    CHECK(r.wait_rendered(sent.size()));
    const uint32_t voices = r.wait_silent();
    const SynthStats s = r.synth.stats();
    r.finish();
    std::printf("  render wait, random batches: holds %llu, held %llu ms, continued %llu, admitted %llu, applied %llu\n", (unsigned long long)s.rw_holds,
                (unsigned long long)(s.rw_held_us / 1000), (unsigned long long)s.rw_continued, (unsigned long long)s.rw_admitted, (unsigned long long)s.rw_applied);
    CHECK(r.tap == sent && s.evbuf.refused() == 0 && s.queue_dropped() == 0 && voices == 0);
    CHECK(s.rw_holds > 0 && s.rw_admitted + 2 >= s.rw_applied && s.rw_applied + 2 >= s.rw_admitted);   // the in-flight count stays exact (a repair may be one off)
}

// (the Sony XQ-DQ72 report: switched on from the Test switches screen after a song had played, the gate never held a
// single note start, "render time around 900 %" at 30 % and at 95 %). The song is played first with the switch off (as the player
// sends it: push_batch), then the switch is turned on with the load far above the target: the second sustained note start must
// wait. Before the fix the sender counted its note starts only while the switch was on, but the synth counted the handed-over ones
// always, so the sender's count stayed below the handed-over count by every note start played before and the gate saw room for
// them all (here 60 note starts: no hold at all).
static void test_render_wait_switched_on_after_playing()
{
  for (int attempt = 1;; ++attempt) {
    RenderWaitRig r;
    CHECK(r.start(1, true, 1, 2000, 1000000));
    r.synth.set_render_wait_for_test(false, true, 1, 70);   // as the app starts: off
    std::vector<std::vector<uint8_t>> song = {{0xC0, 19}};
    for (int i = 0; i < 60; ++i) { song.push_back({0x90, static_cast<uint8_t>(40 + i % 40), 90}); song.push_back({0x80, static_cast<uint8_t>(40 + i % 40), 0}); }
    std::vector<uint8_t> sent;
    for (const auto& m : song) sent.insert(sent.end(), m.begin(), m.end());
    for (size_t i = 0; i < song.size(); i += 8) {
        const size_t n = std::min<size_t>(8, song.size() - i);
        std::vector<output::SynthEventBuffer::BatchMessage> b(n);
        for (size_t k = 0; k < n; ++k) { b[k].data = song[i + k].data(); b[k].length = song[i + k].size(); }
        CHECK(r.synth.push_batch(b.data(), n) == n);
    }
    CHECK(r.wait_rendered(sent.size()));
    const uint32_t voices = r.wait_silent();
    CHECK(voices == 0 && r.synth.stats().rw_applied >= 60);
    // The user turns it on (Test switches screen) and plays on: the load is now far above the target.
    r.mix->store(5000000);
    r.synth.set_render_wait_for_test(true, true, 1, 70);
    const uint64_t blocks = r.synth.blocks_rendered_count();
    CHECK(wait_until([&] { return r.synth.blocks_rendered_count() >= blocks + 10; }));   // the first figures are out
    const uint8_t on_a[3] = {0x90, 60, 100}, on_b[3] = {0x90, 64, 100}, off_a[3] = {0x80, 60, 0}, off_b[3] = {0x80, 64, 0};
    std::atomic<bool> done{false};
    std::thread sender([&] {
        output::SynthEventBuffer::BatchMessage b[4] = {{on_a, 3}, {on_b, 3}, {off_a, 3}, {off_b, 3}};
        CHECK(r.synth.push_batch(b, 4) == 4);
        done.store(true);
    });
    CHECK(r.wait_rendered(sent.size() + 3));   // the first of the two sounds
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const bool held = !done.load();
    r.mix->store(1000000);   // the load falls: room again
    sender.join();
    CHECK(r.wait_rendered(sent.size() + 12));
    const SynthStats s = r.synth.stats();
    r.finish();
    if (r.disturbed(attempt, "render wait, switched on after playing")) { if (attempt >= RenderWaitRig::kTries) break; continue; }
    std::printf("  render wait, switched on after playing: held %s, holds %llu, admitted %llu, applied %llu\n", held ? "yes" : "NO",
                (unsigned long long)s.rw_holds, (unsigned long long)s.rw_admitted, (unsigned long long)s.rw_applied);
    CHECK(held && s.rw_holds >= 1 && s.rw_longest_us >= 200000 && s.evbuf.refused() == 0);
    CHECK(s.rw_admitted + 2 >= s.rw_applied && s.rw_applied + 2 >= s.rw_admitted);
    break;
  }
}

// "Stop and jump": Cut at once (default) / Let notes fade out. A strings chord (slow release) and an organ chord sound
// (not loud enough to clip, so the sum is linear); then the player's stop arrives, either as the phone's 48 messages (per channel
// all sound off, all notes off, pedal up) or as the computer's marker (release_every_note: all notes off and pedal up per channel).
// The same render without the stop is the reference ("natural"). Measured on the left channel:
//   jump       the change at the first sample after the stop: |stopped - natural| (a hard cut would jump by the whole sample)
//   over       how far the removed sound (natural - stopped) ever goes beyond a linear fade over one 128-frame block (5.8 ms,
//              the short anti-click fade of "Keep up under heavy load"): |d[k]| <= |natural[k]| * (k + 1) / 128 for the k-th sample
//              after the stop, plus 64 (0.2 % of full scale) for the voices' own filter and envelope steps; 0 = never sharper
//   6-50 ms    the loudest sample from 6 ms to 50 ms after the stop (reverb off, so a cut is silent there)
//   at 100 ms  the loudest sample at 100 ms after the stop
struct StopRun { int peak_before, jump, hard_jump, over, after_cut, at_100ms; };
static std::vector<int16_t> stop_render(bool cut, bool marker, bool toggle_mid_run, bool stop, size_t* applied)
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    synth.settings().set_stop_cut(toggle_mid_run ? !cut : cut);
    std::string error;
    CHECK(synth.init(error));
    const uint8_t pcs[2][2] = {{0xC0, 48}, {0xC1, 19}};   // strings on channel 1, organ on channel 2
    for (const auto& pc : pcs) synth.push(pc, 2);
    for (int i = 0; i < 3; ++i) {
        const uint8_t a[3] = {0x90, static_cast<uint8_t>(55 + i * 4), 80}, b[3] = {0x91, static_cast<uint8_t>(48 + i * 3), 70};
        synth.push(a, 3); synth.push(b, 3);
    }
    const size_t rate = SonivoxSynth::kSampleRate, total = rate;   // 1 s
    std::vector<int16_t> out(total * 2, 0);
    *applied = 0;
    for (size_t pos = 0; pos < total; pos += 256) {
        if (*applied == 0 && pos >= rate / 2) {   // messages pushed now are applied at the start of the next render call
            if (toggle_mid_run) synth.settings().set_stop_cut(cut);   // changed while playing: in force from the next block
            if (stop && marker) synth.release_every_note();
            else if (stop) {
                for (uint8_t ch = 0; ch < 16; ++ch) {
                    const uint8_t m[3][3] = {{static_cast<uint8_t>(0xB0 | ch), 120, 0}, {static_cast<uint8_t>(0xB0 | ch), 123, 0}, {static_cast<uint8_t>(0xB0 | ch), 64, 0}};
                    for (const auto& x : m) synth.push(x, 3);
                }
            }
            *applied = pos;
        }
        synth.render(out.data() + pos * 2, std::min<size_t>(256, total - pos));
    }
    synth.shutdown();
    return out;
}

static StopRun stop_run(bool cut, bool marker, bool toggle_mid_run)
{
    size_t at = 0, at2 = 0;
    const std::vector<int16_t> nat = stop_render(cut, marker, toggle_mid_run, false, &at2);
    const std::vector<int16_t> out = stop_render(cut, marker, toggle_mid_run, true, &at);
    CHECK(at == at2 && at > 0);
    const size_t rate = SonivoxSynth::kSampleRate;
    auto L = [](const std::vector<int16_t>& v, size_t f) { return static_cast<int>(v[f * 2]); };
    StopRun r{0, 0, 0, 0, 0, 0};
    for (size_t f = at - rate / 10; f < at; ++f) r.peak_before = std::max(r.peak_before, std::abs(L(nat, f)));
    r.jump = std::abs(L(out, at) - L(nat, at));
    r.hard_jump = std::abs(L(nat, at));
    for (size_t k = 0; k < 128; ++k) {
        const int d = std::abs(L(out, at + k) - L(nat, at + k));
        const int allowed = static_cast<int>(std::abs(L(nat, at + k)) * static_cast<long>(k + 1) / 128) + 64;   // + 0.2 % of full scale: the voices' own filter and envelope steps
        r.over = std::max(r.over, d - allowed);
    }
    for (size_t f = at + rate * 6 / 1000; f < at + rate / 20; ++f) r.after_cut = std::max(r.after_cut, std::abs(L(out, f)));
    for (size_t f = at + rate / 10; f < at + rate / 10 + 256; ++f) r.at_100ms = std::max(r.at_100ms, std::abs(L(out, f)));
    return r;
}

// "Voices per key": how many voices one key may use at once (Sonivox's fixed limit was 2). Four repeats of one key on a
// sustained sound: never set gives exactly the audio of 0 (DD-648), limit 2 gives two voices, 1 gives one voice (the repeat cuts the previous
// one), 0 (no limit) gives four voices and one note-off releases all of them, 4 gives four, 3 gives three; the limit set while a key
// sounds only applies to the notes after it; reset() and the clamp.
struct KeyRun { uint32_t voices; uint32_t shown; std::vector<int16_t> audio; uint32_t voices_after_off; };
static KeyRun same_key_run(int limit /* -1 = never set (the default) */, int repeats)
{
    Rig r;
    if (limit >= 0) r.target->synth().settings().set_same_key_limit(limit);
    CHECK(r.out->open(0).ok());
    r.out->send_short(pack(0xC0, 0, 48));
    KeyRun k;
    // one repeat per block (a few ms apart): Sonivox cuts the older voice at the next block, so a repeat in the same block as the cut cannot cut it again
    for (int i = 0; i < repeats; ++i) { r.out->send_short(pack(0x90, 60, 100 - i)); const std::vector<int16_t> part = r.sink->pump(kHalfSecond / 25); k.audio.insert(k.audio.end(), part.begin(), part.end()); }
    { const std::vector<int16_t> part = r.sink->pump(kHalfSecond); k.audio.insert(k.audio.end(), part.begin(), part.end()); }
    k.voices = r.target->synth().stats().voices;
    k.shown = r.target->synth().stats().same_key_limit;
    r.out->send_short(pack(0x80, 60, 0));   // one note-off: every voice of the key is released
    std::vector<int16_t> tail = r.sink->pump(kHalfSecond * 8);
    (void) tail;
    k.voices_after_off = r.target->synth().stats().voices;
    CHECK(r.target->synth().stats().render_errors == 0);
    r.out->close();
    return k;
}

static void test_same_key_limit()
{
    const KeyRun dflt = same_key_run(-1, 4), two = same_key_run(2, 4), one = same_key_run(1, 4), none = same_key_run(0, 4);
    const KeyRun three = same_key_run(3, 4), four = same_key_run(4, 4), many = same_key_run(65535, 4), one_note = same_key_run(0, 1);
    std::printf("  voices of one key after 4 repeats: default=%u, 2=%u, 1=%u, 0 (no limit)=%u, 3=%u, 4=%u, 65535=%u; after the note-off: 0 -> %u, 2 -> %u\n",
        dflt.voices, two.voices, one.voices, none.voices, three.voices, four.voices, many.voices, none.voices_after_off, two.voices_after_off);
    CHECK(dflt.voices == 4 && dflt.shown == 0);   // DD-648: no limit at first
    CHECK(two.voices == 2 && two.shown == 2);
    CHECK(dflt.audio == none.audio);           // never set is exactly "no limit", sample for sample
    CHECK(one.voices == 1 && one.shown == 1);
    CHECK(none.voices == 4 && none.shown == 0);
    CHECK(three.voices == 3 && four.voices == 4 && many.voices == 4);
    CHECK(one_note.voices == 1);
    CHECK(none.voices_after_off == 0);          // no stuck notes: the note-off released all four
    CHECK(two.voices_after_off == 0 && one.voices_after_off == 0);
    CHECK(none.audio != two.audio && one.audio != two.audio);   // the limit is audible: different voices, different sum
    // Raised while the key sounds: the notes already playing are not touched; the next note follows the new limit.
    {
        Rig r;
        r.target->synth().settings().set_same_key_limit(1);
        CHECK(r.out->open(0).ok());
        r.out->send_short(pack(0xC0, 0, 48));
        r.out->send_short(pack(0x90, 60, 100));
        r.out->send_short(pack(0x90, 60, 99));
        r.sink->pump(2205);
        CHECK(r.target->synth().stats().voices == 1);
        r.target->synth().settings().set_same_key_limit(0);
        r.sink->pump(2205);
        r.out->send_short(pack(0x90, 60, 98));
        r.out->send_short(pack(0x90, 60, 97));
        r.sink->pump(2205);
        CHECK(r.target->synth().stats().voices == 3);
        r.out->close();
    }
    // The setter clamps to 0..65535, and reset() puts Sonivox's own limit back.
    SynthSettings st;
    CHECK(st.same_key_limit.load() == 0);   // DD-648: no limit at first
    st.set_same_key_limit(-5);
    CHECK(st.same_key_limit.load() == 0);
    st.set_same_key_limit(1 << 20);
    CHECK(st.same_key_limit.load() == 65535);
    st.set_same_key_limit(1);
    st.reset();
    CHECK(st.same_key_limit.load() == 0);
}

static void test_stop_cut_or_fade()
{
    for (int marker = 0; marker < 2; ++marker) {
        for (int toggle = 0; toggle < 2; ++toggle) {
            const StopRun c = stop_run(true, marker != 0, toggle != 0);
            const StopRun f = stop_run(false, marker != 0, toggle != 0);
            std::printf("  stop %s%s: peak before %d | cut: first-sample jump %d (a hard cut: %d), beyond the 5.8 ms linear fade %d, 6-50 ms %d,"
                        " at 100 ms %d | fade: jump %d, beyond %d, 6-50 ms %d, at 100 ms %d\n", marker ? "marker" : "48 messages",
                        toggle ? " (switched while playing)" : "", c.peak_before, c.jump, c.hard_jump, c.over, c.after_cut, c.at_100ms,
                        f.jump, f.over, f.after_cut, f.at_100ms);
            CHECK(c.peak_before > 3000 && c.peak_before < 32000);   // clearly audible, not clipping (the sum stays linear)
            CHECK(c.over <= 0);                                      // the cut is never sharper than the short anti-click fade
            CHECK(c.after_cut <= 2);                                 // silent from 6 ms on (reverb off)
            CHECK(f.over <= 0);                                      // letting go is never sharper either
            CHECK(f.after_cut > c.peak_before / 10);                 // the fade choice: the notes still sound after the stop
            CHECK(f.at_100ms > 0);
        }
    }
    // reset() restores the default (cut)
    SynthSettings s;
    s.set_stop_cut(false);
    s.reset();
    CHECK(s.stop_cut.load());
}

// (project decision of 12-13: the Sonivox automatic voice limit "clearly overreacting by a nonsensical amount while render
// time is only around 20%"): calls of one Sonivox block (128 frames, as the AAudio sink asks) at 20 % load with one 300 % call in
// 16 must shed nothing with the limit on, and sound the same, sample for sample, as with it off. Before the fix the limit fell to 4.
static std::vector<int16_t> auto_low_load_run(bool auto_on, SynthStats& st)
{
    SonivoxSynth s;
    s.set_timed_events(false);
    s.settings().set_overload_relief_on(false);   // "Keep up under heavy load" is another feature
    std::string err;
    CHECK(s.init(err));
    s.settings().set_voice_limit(64);
    s.settings().set_auto_voices(auto_on);
    std::vector<uint8_t> bytes = {0xC0, 19};   // an organ: the notes sound as long as they are held
    for (int n = 30; n < 70; ++n) { bytes.push_back(0x90); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
    s.push(bytes.data(), bytes.size());
    const int calls = 800, frames = 128;
    std::vector<int16_t> all(static_cast<size_t>(calls) * frames * 2);
    for (int i = 0; i < calls; ++i) {
        s.set_load_override(i % 16 == 15 ? 3.0 : 0.2);
        s.render(all.data() + static_cast<size_t>(i) * frames * 2, frames);
    }
    st = s.stats();
    s.shutdown();
    return all;
}

static void test_auto_voice_limit_low_load()
{
    SynthStats off, on;
    const std::vector<int16_t> a = auto_low_load_run(false, off);
    const std::vector<int16_t> b = auto_low_load_run(true, on);
    size_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) ++diff;
    std::printf("  automatic voice limit at low load: lowered %llu times, limit in force %u of 64, voices %u (off: %u), samples different %zu\n",
        (unsigned long long)on.auto_voice_lowered, on.voice_limit, on.voices, off.voices, diff);
    CHECK(on.auto_voices_on && on.auto_voice_lowered == 0 && on.voice_limit == 64);
    CHECK(off.voices >= 40 && on.voices == off.voices);
    CHECK(diff == 0);
}

// ("Keep up under heavy load", same user report as above; on the Sony overload relief shed 13,962 voices around one
// 111.7 % block at about 20 % average load): calls of one Sonivox block (128 frames) at 20 % with one 300 % call in 16, while notes
// are in their release, must shed nothing and sound the same, sample for sample, as with the relief off. A steady 150 % must still
// shed within 50 ms of sound (9 calls). Before the fix the one 300 % call started the shedding at once.
static std::vector<int16_t> governor_window_run(bool relief, int sustained_from, int calls, SynthStats& st, int& first_shed)
{
    SonivoxSynth s;
    s.set_timed_events(false);
    s.set_overload_governor(true);
    s.set_load_override(0.2);
    std::string err;
    CHECK(s.init(err));
    s.settings().set_voice_limit(512);
    s.settings().set_overload_relief_on(relief);
    const int frames = 128;
    std::vector<int16_t> all(static_cast<size_t>(calls) * frames * 2);
    first_shed = -1;
    for (int i = 0; i < calls; ++i) {
        std::vector<uint8_t> bytes;
        if (i == 0) { bytes.push_back(0xC0); bytes.push_back(48); }   // strings: a slow release
        if (i % 16 == 0 || i % 16 == 8)
            for (int n = 40; n < 80; ++n) { bytes.push_back(i % 16 == 0 ? 0x90 : 0x80); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(i % 16 == 0 ? 100 : 0); }
        if (!bytes.empty()) s.push(bytes.data(), bytes.size());
        s.set_load_override(sustained_from >= 0 && i >= sustained_from ? 1.5 : (i % 16 == 15 ? 3.0 : 0.2));
        s.render(all.data() + static_cast<size_t>(i) * frames * 2, frames);
        if (first_shed < 0 && s.stats().voices_shed > 0) first_shed = i;
    }
    st = s.stats();
    s.shutdown();
    return all;
}

static void test_governor_window()
{
    SynthStats off, on, heavy;
    int f_off = 0, f_on = 0, f_heavy = 0;
    const std::vector<int16_t> a = governor_window_run(false, -1, 800, off, f_off);
    const std::vector<int16_t> b = governor_window_run(true, -1, 800, on, f_on);
    size_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) ++diff;
    std::printf("  overload relief, one 300 %% call in 16 at 20 %%: shed %llu in %llu buffers, samples different %zu\n",
        (unsigned long long)on.voices_shed, (unsigned long long)on.governor_buffers, diff);
    CHECK(on.governor_on && !on.governor_active && on.voices_shed == 0 && on.governor_buffers == 0);
    CHECK(diff == 0);
    const int onset = 409;   // just after a note-off (call 408): 40 notes in their release
    governor_window_run(true, onset, onset + 40, heavy, f_heavy);
    std::printf("  overload relief, steady 150 %% from call %d: first shed at call %d (%d calls, %.1f ms of sound), shed %llu\n",
        onset, f_heavy, f_heavy - onset + 1, (f_heavy - onset + 1) * 128 * 1000.0 / 22050.0, (unsigned long long)heavy.voices_shed);
    CHECK(f_heavy >= onset && f_heavy - onset + 1 <= 9);   // within 50 ms of sound
    CHECK(heavy.governor_active && heavy.voices_shed > 0);
}

// the tests run with the overdue-count check, as one list (the check's run in main and --overdue-loop use it).
struct OverdueCheckedTest { const char* name; void (*fn)(); };
static const OverdueCheckedTest kOverdueCheckedTests[] = {
    {"test_due_records_in_queue", test_due_records_in_queue},
    {"test_live_input_skips_fixed_delay", test_live_input_skips_fixed_delay},
    {"test_fixed_delay_follows_buffer_and_setting", test_fixed_delay_follows_buffer_and_setting},
    {"test_stream_resampler", test_stream_resampler},
    {"test_stream_resampler_final_limiter", test_stream_resampler_final_limiter},
    {"test_timed_event_queue", test_timed_event_queue},
    {"test_timed_events_default_and_delay", test_timed_events_default_and_delay},
    {"test_limiter_off_is_unchanged_and_on_limits", test_limiter_off_is_unchanged_and_on_limits},
    {"test_live_counters", test_live_counters},
    {"test_voice_bookkeeping_matches_original", test_voice_bookkeeping_matches_original},
    {"test_steal_rule_per_engine", test_steal_rule_per_engine},
    {"test_overload_governor", test_overload_governor},
    {"test_governor_window", test_governor_window},
    {"test_limiter_is_the_last_stage", test_limiter_is_the_last_stage},
    {"test_overload_relief_switch", test_overload_relief_switch},
    {"test_clipping_and_headroom", test_clipping_and_headroom},
    {"test_clip_fix_and_statistics", test_clip_fix_and_statistics},
    {"test_clip_counter_is_exact_on_a_real_song", test_clip_counter_is_exact_on_a_real_song},
    {"test_dls", test_dls},
    {"test_dls_bank_select", test_dls_bank_select},
    {"test_dls_load_while_playing", test_dls_load_while_playing},
    {"test_settings_clamp_and_reset", test_settings_clamp_and_reset},
    {"test_volume", test_volume},
    {"test_voice_limit", test_voice_limit},
    {"test_lowering_voice_limit_mutes_the_same_voices", test_lowering_voice_limit_mutes_the_same_voices},   //
    {"test_raising_voice_limit_grows_room_off_the_render_thread", test_raising_voice_limit_grows_room_off_the_render_thread},   //
    {"test_lowering_voice_limit_cuts_the_oldest", test_lowering_voice_limit_cuts_the_oldest},   //
    {"test_cheaper_voice_to_cut_while_behind", test_cheaper_voice_to_cut_while_behind},   //
    {"test_cheap_steal_setting_off_is_the_old_rule", test_cheap_steal_setting_off_is_the_old_rule},   //
    {"test_same_key_limit", test_same_key_limit},   //
    {"test_voice_count_wraps_at_256", test_voice_count_wraps_at_256},
    {"test_reverb", test_reverb},
    {"test_device_and_open", test_device_and_open},
    {"test_note_on_is_audible", test_note_on_is_audible},
    {"test_note_off_decays_to_silence", test_note_off_decays_to_silence},
    {"test_panic_silences", test_panic_silences},
    {"test_reset_clears_pending_bytes", test_reset_clears_pending_bytes},
    {"test_ring_overflow_is_counted_not_blocking", test_ring_overflow_is_counted_not_blocking},
    {"test_write_while_stopped_is_dropped", test_write_while_stopped_is_dropped},
    {"test_send_side_never_waits_for_the_render_side", test_send_side_never_waits_for_the_render_side},
    {"test_evbuf_drop_counts_and_keeps_the_oldest", test_evbuf_drop_counts_and_keeps_the_oldest},
    {"test_evbuf_wait_slows_the_sender_and_loses_nothing", test_evbuf_wait_slows_the_sender_and_loses_nothing},
    {"test_evbuf_stop_releases_a_waiting_sender", test_evbuf_stop_releases_a_waiting_sender},
    {"test_evbuf_size_one_waits_like_size_two", test_evbuf_size_one_waits_like_size_two},
    {"test_evbuf_thread_switch_while_playing", test_evbuf_thread_switch_while_playing},
    {"test_evbuf_close_releases_a_waiting_sender", test_evbuf_close_releases_a_waiting_sender},
    {"test_evbuf_drop_oldest_keeps_the_newest", test_evbuf_drop_oldest_keeps_the_newest},
    {"test_evbuf_keep_note_offs", test_evbuf_keep_note_offs},
    {"test_o18_1_burst_in_every_mode", test_o18_1_burst_in_every_mode},
    {"test_o18_1_running_status_and_split_writes", test_o18_1_running_status_and_split_writes},
    {"test_o18_1_sysex_in_pieces_is_one_message", test_o18_1_sysex_in_pieces_is_one_message},
    {"test_queue_rule_drop", test_queue_rule_drop},
    {"test_queue_rule_keep_note_offs", test_queue_rule_keep_note_offs},
    {"test_release_past_the_limit", test_release_past_the_limit},
    {"test_queue_rule_drop_oldest", test_queue_rule_drop_oldest},
    {"test_queue_rule_wait_loses_nothing", test_queue_rule_wait_loses_nothing},
    {"test_dense_scheduled_flow_loses_nothing", test_dense_scheduled_flow_loses_nothing},
    {"test_overdue_excess_by_each_rule", test_overdue_excess_by_each_rule},
    {"test_catchup_keeps_playing_when_behind", test_catchup_keeps_playing_when_behind},   //
    {"test_drop_oldest_keeps_played_notes_release", test_drop_oldest_keeps_played_notes_release},
    {"test_push_side_judges_a_real_stall", test_push_side_judges_a_real_stall},
    {"test_untimed_dense_flow_loses_nothing", test_untimed_dense_flow_loses_nothing},
    {"test_overdue_survivors_and_order", test_overdue_survivors_and_order},
    {"test_untimed_stall_drops_only_the_excess", test_untimed_stall_drops_only_the_excess},
    {"test_full_ring_is_the_memory_bound", test_full_ring_is_the_memory_bound},
    {"test_handover_time_limit", test_handover_time_limit},
    {"test_wait_limit_counts_mixing", test_wait_limit_counts_mixing},
    {"test_keep_block_on_time_switches_live", test_keep_block_on_time_switches_live},   //
    {"test_wait_full_line_real_clock", test_wait_full_line_real_clock},   //
    {"test_wait_line_held_at_the_size", test_wait_line_held_at_the_size},   //
    {"test_drop_limit_counts_mixing", test_drop_limit_counts_mixing},
    {"test_one_late_call_drops_nothing", test_one_late_call_drops_nothing},
    {"test_sysex_pieces_dropped_with_first_piece_drop", test_sysex_pieces_dropped_with_first_piece_drop},
    {"test_sysex_pieces_dropped_with_first_piece_keep_note_offs", test_sysex_pieces_dropped_with_first_piece_keep_note_offs},
    {"test_sysex_pieces_filter_rules", test_sysex_pieces_filter_rules},
    {"test_sysex_piece_without_start_not_rendered", test_sysex_piece_without_start_not_rendered},
    {"test_sysex_pieces_wait_unchanged", test_sysex_pieces_wait_unchanged},
    {"test_apply_queue_size_live", test_apply_queue_size_live},
    {"test_late_drop_only_in_the_drop_modes", test_late_drop_only_in_the_drop_modes},
    {"test_two_streams_share_one_synth", test_two_streams_share_one_synth},
    {"test_pedal_with_same_block_note_off_no_stuck_note", test_pedal_with_same_block_note_off_no_stuck_note},
    {"test_reset_all_controllers_releases_pedal_held_notes", test_reset_all_controllers_releases_pedal_held_notes},
    {"test_live_skip_sounds_within_one_block", test_live_skip_sounds_within_one_block},
    {"test_live_skip_memory_untouched_by_song_releases", test_live_skip_memory_untouched_by_song_releases},
    {"test_live_join_keeps_its_timed_place", test_live_join_keeps_its_timed_place},
    {"test_live_join_after_stop_keeps_its_count", test_live_join_after_stop_keeps_its_count},
    {"test_live_and_song_random_interleave_stop", test_live_and_song_random_interleave_stop},
    {"test_live_wait_sender_waits_nothing_lost", test_live_wait_sender_waits_nothing_lost},
    {"test_live_drop_mode_presses_dropped_releases_kept", test_live_drop_mode_presses_dropped_releases_kept},
    {"test_live_switch_join_to_skip_no_stuck_note", test_live_switch_join_to_skip_no_stuck_note},
    {"test_live_notes_between_pieces_of_a_big_song_sysex", test_live_notes_between_pieces_of_a_big_song_sysex},
    {"test_live_long_sysex_wait_whole_in_order", test_live_long_sysex_wait_whole_in_order},
    {"test_live_sysex_first_piece_dropped_rest_dropped", test_live_sysex_first_piece_dropped_rest_dropped},
    {"test_live_join_drop_modes_no_stuck_note", test_live_join_drop_modes_no_stuck_note},
    {"test_live_lost_release_fallback_pedals", test_live_lost_release_fallback_pedals},
    {"test_live_wait_gives_up_after_two_seconds", test_live_wait_gives_up_after_two_seconds},
    {"test_live_sysex_first_piece_dropped_rest_dropped_join", test_live_sysex_first_piece_dropped_rest_dropped_join},
    {"test_live_joined_count_recovers_after_eviction", test_live_joined_count_recovers_after_eviction},
    {"test_evbuf_no_wait_limit_until_stop", test_evbuf_no_wait_limit_until_stop},
    {"test_release_blocked_sender_through_the_output", test_release_blocked_sender_through_the_output},
    {"test_wait_release_mid_batch_loses_nothing", test_wait_release_mid_batch_loses_nothing},
    {"test_wait_release_then_reset_counts_once", test_wait_release_then_reset_counts_once},   //
    {"test_wait_release_single_sysex_kept", test_wait_release_single_sysex_kept},   //
    {"test_evbuf_wait_limit_half_second", test_evbuf_wait_limit_half_second},
    {"test_evbuf_steady_intake_rate", test_evbuf_steady_intake_rate},
    {"test_evbuf_bursts_use_the_take_moment", test_evbuf_bursts_use_the_take_moment},
    {"test_evbuf_honest_size", test_evbuf_honest_size},
    {"test_output_lost_drop_counts_and_silences", test_output_lost_drop_counts_and_silences},
    {"test_output_lost_wait_holds_and_loses_nothing", test_output_lost_wait_holds_and_loses_nothing},
    {"test_output_lost_wait_stop_keeps_the_all_notes_off", test_output_lost_wait_stop_keeps_the_all_notes_off},
    {"test_output_lost_drop_lets_releases_through", test_output_lost_drop_lets_releases_through},
    {"test_output_lost_cut_sysex_pieces", test_output_lost_cut_sysex_pieces},
    {"test_output_lost_live_wait_counts_two_seconds_from_the_first_sight", test_output_lost_live_wait_counts_two_seconds_from_the_first_sight},
    {"test_output_lost_live_wait_starts_afresh_without_a_message_between", test_output_lost_live_wait_starts_afresh_without_a_message_between},
    {"test_failed_restart_tells_why", test_failed_restart_tells_why},
    {"test_output_lost_wait_releases_pass_at_once", test_output_lost_wait_releases_pass_at_once},
    {"test_lateness_now_and_the_restart_of_the_worst", test_lateness_now_and_the_restart_of_the_worst},
    {"test_lateness_of_a_message_left_behind", test_lateness_of_a_message_left_behind},
    {"test_reset_statistics_keeps_the_note_counts_at_zero", test_reset_statistics_keeps_the_note_counts_at_zero},
    {"test_output_lost_refused_release_leaves_no_hanging_note", test_output_lost_refused_release_leaves_no_hanging_note},
    {"test_output_lost_drop_releases_every_note_at_once", test_output_lost_drop_releases_every_note_at_once},
    {"test_panic_marker_with_full_timed_queue_leaves_no_hanging_note", test_panic_marker_with_full_timed_queue_leaves_no_hanging_note},
    {"test_auto_voice_limit_low_load", test_auto_voice_limit_low_load},
    {"test_stop_cut_or_fade", test_stop_cut_or_fade},
    {"test_output_lost_live_drop_lets_resets_through", test_output_lost_live_drop_lets_resets_through},
    {"test_close_during_an_engine_change", test_close_during_an_engine_change},
    {"test_open_waits_for_the_output_to_start", test_open_waits_for_the_output_to_start},
    {"test_open_does_not_wait_on_an_output_that_cannot_tell", test_open_does_not_wait_on_an_output_that_cannot_tell},
    {"test_open_gives_up_on_an_output_that_never_plays", test_open_gives_up_on_an_output_that_never_plays},
    {"test_setting_changed_while_open_waits", test_setting_changed_while_open_waits},
    {"test_deferred_start_wait_is_made_by_the_first_message", test_deferred_start_wait_is_made_by_the_first_message},
    {"test_close_ends_the_deferred_start_wait", test_close_ends_the_deferred_start_wait},
    {"test_output_watchdog_leaves_a_reopened_stream", test_output_watchdog_leaves_a_reopened_stream},
    {"test_output_stall_is_repaired_off_the_sending_thread", test_output_stall_is_repaired_off_the_sending_thread},
    {"test_render_wait_holds_note_starts_in_order", test_render_wait_holds_note_starts_in_order},
    {"test_render_wait_a_off_note_off_waits", test_render_wait_a_off_note_off_waits},
    {"test_render_wait_sub_toggle_b", test_render_wait_sub_toggle_b},
    {"test_render_wait_keep_waiting_once_per_passage", test_render_wait_keep_waiting_once_per_passage},
    {"test_render_wait_released_by_stop", test_render_wait_released_by_stop},
    {"test_render_wait_not_in_drop_modes_nor_live", test_render_wait_not_in_drop_modes_nor_live},
    {"test_render_wait_steps_aside_on_stall", test_render_wait_steps_aside_on_stall},
    {"test_render_wait_random_batches_in_order", test_render_wait_random_batches_in_order},
    {"test_render_wait_switched_on_after_playing", test_render_wait_switched_on_after_playing},
};

// --overdue-loop <rounds> [test name]: runs the tests above (or the one named) that many times with the overdue-count
// check on and prints each mismatch with its test, to reproduce a mismatch that shows once in many full runs.
static int overdue_loop(int rounds, const char* only)
{
    SonivoxSynth::verify_overdue_count_for_test_ = true;
    const size_t n = sizeof(kOverdueCheckedTests) / sizeof(kOverdueCheckedTests[0]);
    std::vector<unsigned long long> per(n, 0);
    size_t matched = 0;
    for (size_t i = 0; i < n; ++i) if (!only || std::strcmp(only, kOverdueCheckedTests[i].name) == 0) ++matched;
    if (matched == 0) { std::printf("OVERDUE-LOOP: ERROR no test named %s\n", only ? only : "(none)"); return 2; }
    const auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < rounds; ++r) {
        for (size_t i = 0; i < n; ++i) {
            if (only && std::strcmp(only, kOverdueCheckedTests[i].name) != 0) continue;
            const unsigned long long before = SonivoxSynth::overdue_count_mismatches_for_test_.load();
            kOverdueCheckedTests[i].fn();
            const unsigned long long d = SonivoxSynth::overdue_count_mismatches_for_test_.load() - before;
            if (d) { per[i] += d; std::printf("round %d: %s: %llu mismatches\n", r + 1, kOverdueCheckedTests[i].name, d); std::fflush(stdout); }
        }
    }
    SonivoxSynth::verify_overdue_count_for_test_ = false;
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    unsigned long long total = 0;
    for (size_t i = 0; i < n; ++i) if (per[i]) { total += per[i]; std::printf("  %s: %llu\n", kOverdueCheckedTests[i].name, per[i]); }
    std::printf("OVERDUE-LOOP: %llu mismatches in %d rounds of %zu tests, %.1f s; other check failures %d of %d\n",
                total, rounds, matched, secs, g_failures, g_checks);
    return total == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    midibn::android::SynthSettings::same_thread_default() = true;   // deterministic: no event thread between a push and the next render
    bool bench = true, only_bench = false;
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--pause-limit") == 0 && i + 1 < argc) g_pause_limit_us = std::atoll(argv[++i]);   // before the others: 0 = every run counts as disturbed
        else if (std::strcmp(argv[i], "--keep-time-limit") == 0) g_stress_keep_time_limit = true;   // before --steal-only: the time limit stays on in every run, as before an earlier change
        else if (std::strcmp(argv[i], "--steal-only") == 0) {   // the two voice-cutting hash tests alone (repeated by steal_only_repeat.sh)
            test_voice_bookkeeping_matches_original();
            test_steal_rule_per_engine();
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--auto-voice-only") == 0) {   // that test alone (a short phone run)
            test_auto_voice_limit_low_load();
            test_governor_window();   // the same for "Keep up under heavy load"
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--realtime-only") == 0) {   // the checks a paused PC used to fail (run them under stall_run.ps1)
            test_output_lost_drop_counts_and_silences();
            test_output_watchdog_leaves_a_reopened_stream();
            test_render_wait_sub_toggle_b();
            test_render_wait_keep_waiting_once_per_passage();
            test_render_wait_steps_aside_on_stall();
            if (g_failures == 0 && g_not_run > 0) { std::printf("RESULT: NOT RUN (%d tests never got an undisturbed run; %d checks passed)\n", g_not_run, g_checks); return 2; }
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--stop-cut-only") == 0) {   // the "Stop and jump" measurement alone
            test_stop_cut_or_fade();
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--close-change-only") == 0) {   // that test alone
            test_close_during_an_engine_change();
            std::printf("close during an engine change: %d checks, %d failures\n", g_checks, g_failures);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--gapcount-only") == 0) {   // the OpenSL ES gap count alone
            test_playhead_gap_counter();
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--send-side-only") == 0) {   // that test alone (emulator probing)
            test_send_side_never_waits_for_the_render_side();
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--release-mid-batch-only") == 0) {   // that test alone (before/after runs)
            test_wait_release_mid_batch_loses_nothing();
            test_wait_release_then_reset_counts_once();   //
            test_wait_release_single_sysex_kept();        //
            std::printf("RESULT: %s (%d checks)\n", g_failures == 0 ? "PASS" : "FAIL", g_checks);
            return g_failures == 0 ? 0 : 1;
        } else if (std::strcmp(argv[i], "--overdue-loop") == 0 && i + 1 < argc) {   //
            return overdue_loop(std::atoi(argv[i + 1]), i + 2 < argc ? argv[i + 2] : nullptr);
        }
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "--scan-midi-banks") == 0) return scan_midi_banks(argv[i + 1]);
#ifdef __ANDROID__
    for (int i = 1; i + 5 < argc; ++i)
        if (std::strcmp(argv[i], "--stress-live") == 0) {
            std::vector<int> rates;
            for (int k = i + 5; k < argc; ++k) rates.push_back(std::atoi(argv[k]));
            stress_live(std::atoi(argv[i + 1]), std::strcmp(argv[i + 4], "-") == 0 ? nullptr : argv[i + 4], std::atoi(argv[i + 2]), std::atof(argv[i + 3]), rates);
            return 0;
        }
#endif
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--make-midi") == 0 && argc >= i + 5) {
            std::vector<int> rates;
            for (int k = i + 4; k < argc; ++k) rates.push_back(std::atoi(argv[k]));
            return make_midi(argv[i + 1], std::atoi(argv[i + 2]), std::atoi(argv[i + 3]), rates);
        }
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--only") == 0 && argc > i + 1) {   // one test of the list above main, by its name
            for (const OverdueCheckedTest& t : kOverdueCheckedTests) if (std::strcmp(t.name, argv[i + 1]) == 0) t.fn();
            std::printf("RESULT: %s (%d checks, %d failed)\n", g_checks == 0 ? "NOT RUN" : (g_failures ? "FAIL" : "PASS"), g_checks, g_failures);
            return g_checks == 0 ? 2 : (g_failures ? 1 : 0);
        }
        if (std::strcmp(argv[i], "--governor") == 0) g_stress_governor = true;
        else if (std::strcmp(argv[i], "--no-bench") == 0) bench = false;
        else if (std::strcmp(argv[i], "--bench") == 0) only_bench = true;
        else if (std::strcmp(argv[i], "--stress") == 0) {
            // --stress <limit> <hold_ms> <seconds> <dls path or -> <rate> [rate ...]
            if (argc < i + 6) { std::printf("usage: --stress limit hold_ms seconds dls|- rate...\n"); return 2; }
            const int limit = std::atoi(argv[i + 1]), hold = std::atoi(argv[i + 2]);
            const double seconds = std::atof(argv[i + 3]);
            const char* dls = std::strcmp(argv[i + 4], "-") == 0 ? nullptr : argv[i + 4];
            std::vector<int> rates;
            for (int k = i + 5; k < argc; ++k) rates.push_back(std::atoi(argv[k]));
            stress(limit, dls, hold, rates, seconds);
            return 0;
        }
    }
    if (only_bench) {
        std::printf("synth benchmark (Sonivox, fake audio)\n");
        benchmark();
        return 0;
    }
    std::printf("synth tests (Sonivox, fake audio)\n");
    // every count of the overdue records below is compared with the walk from the front (switched off before the stress test).
    SonivoxSynth::verify_overdue_count_for_test_ = true;
    for (const OverdueCheckedTest& t : kOverdueCheckedTests) t.fn();   // the list above main (in this order)
    SonivoxSynth::verify_overdue_count_for_test_ = false;
    std::printf("  the running count of overdue records differed from the walk from the front %llu times\n",
                static_cast<unsigned long long>(SonivoxSynth::overdue_count_mismatches_for_test_.load()));
    CHECK(SonivoxSynth::overdue_count_mismatches_for_test_.load() == 0);
    test_stress_sender_and_renderer();
    test_odd_buffer_sizes_match_one_big_render();
    test_sysex_and_reopen();
    test_sink_failure();
    test_sound_output_and_buffer();
    test_output_figures_after_reopen();
    test_aaudio_plan();
    test_playhead_gap_counter();   //
    test_output_mode();
    if (bench) benchmark();
    if (g_failures == 0 && g_not_run > 0) {   //
        std::printf("RESULT: NOT RUN (%d tests never got an undisturbed run; %d checks passed)\n", g_not_run, g_checks);
        return 2;
    }
    if (g_failures == 0) {
        std::printf("RESULT: PASS (%d checks)\n", g_checks);
        return 0;
    }
    std::printf("RESULT: FAIL (%d of %d checks)\n", g_failures, g_checks);
    return 1;
}
