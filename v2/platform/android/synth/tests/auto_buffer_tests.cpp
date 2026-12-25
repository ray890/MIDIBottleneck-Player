// midibn-android-auto-buffer-tests: the "Automatic" box beside Sound buffer, with made-up sound gaps on a made-up sound
// output: Sonivox and FM of the Android player, no phone needed. Real time: about 80 seconds.
#include "fm_route_target.h"
#include "sonivox_route_target.h"

#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

using namespace midibn::android;

static int g_checks = 0, g_failed = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failed; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static void wait_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static std::atomic<long long> g_gaps{0};       // since the output was started, as a real one counts
static std::atomic<unsigned> g_streams{1};
static std::atomic<int> g_starts{0}, g_extra_queue_ms{0};

class MadeUpSink : public AudioSink {
public:
    ~MadeUpSink() override { stop(); }
    const char* name() const override { return "Made-up output"; }
    bool start(const AudioConfig& c, RenderFn render, std::string&) override
    {
        stop();
        c_ = c; g_gaps = 0; g_starts.fetch_add(1); run_ = true;
        thread_ = std::thread([this, render] {
            std::vector<int16_t> out(c_.frames_per_buffer * 2);
            auto next = std::chrono::steady_clock::now();
            while (run_) {
                render(out.data(), c_.frames_per_buffer);
                next += std::chrono::microseconds(c_.frames_per_buffer * 1000000 / c_.sample_rate);
                std::this_thread::sleep_until(next);
            }
        });
        return true;
    }
    void stop() override { run_ = false; if (thread_.joinable()) thread_.join(); }
    int callback_frames() const override { return static_cast<int>(c_.frames_per_buffer); }
    int queue_frames() const override
    {
        const int own = static_cast<int>(c_.frames_per_buffer) * c_.buffer_count, least = g_extra_queue_ms.load() * c_.sample_rate / 1000;
        return own > least ? own : least;
    }
    int stream_rate() const override { return c_.sample_rate; }
    long long underruns() const override { return g_gaps.load(); }
    unsigned stream_changes() const override { return g_streams.load(); }
private:
    AudioConfig c_;
    std::atomic<bool> run_{false};
    std::thread thread_;
};
static std::unique_ptr<AudioSink> make(int, int* kind) { if (kind) *kind = kSoundOpenSles; return std::unique_ptr<AudioSink>(new MadeUpSink()); }

// n separate gaps, each past the trial of the one before (1.5 s); `count` is how much the device's counter moves for one of them.
static void gaps(int n, int count = 1) { for (int i = 0; i < n; ++i) { g_gaps.fetch_add(count); wait_ms(2100); } }

template <class Target, class Get> static void common(const char* who, Target& t, Get value, int first, int second)
{
    std::string e;
    const uint8_t note[] = {0xC0, 19, 0x90, 60, 100, 0x90, 64, 100};   // an organ: a piano has died away by the later gaps, and a gap in silence does not count
    auto play = [&] { CHECK(t.write(note, sizeof note, e)); wait_ms(2600); };   // past the 2 quiet seconds after a start or a jump
    CHECK(!t.auto_buffer().on());                                   // off by default
    CHECK(t.open(0, e));
    play();
    gaps(3);
    CHECK(value() == first);                                        // off: nothing happens
    t.auto_buffer().set_on(true); wait_ms(2800);
    gaps(2, 40);
    CHECK(value() == first);                                        // two events of 40 counts are two gaps, not 80
    g_streams.fetch_add(1); wait_ms(2600);                          // the phone changed its sound output: the two are forgotten
    gaps(2);
    CHECK(value() == first);
    t.release_sender(); g_gaps.fetch_add(1); wait_ms(2600);         // Pause
    CHECK(value() == first);
    t.resume_sender();
    { AutoBufferLoad load; wait_ms(400); g_gaps.fetch_add(1); wait_ms(2200); g_gaps.fetch_add(1); wait_ms(400); }   // a soundfont is read
    wait_ms(2600);
    CHECK(value() == first && t.auto_buffer().raises() == 0);
    const int starts = g_starts.load();
    play();
    gaps(1);                                                        // the third gap that counts within a minute
    wait_ms(400);
    CHECK(value() == second);
    CHECK(t.auto_buffer().raises() == 1 && g_starts.load() == starts + 1);   // one step, one restart of the output
    CHECK(t.is_open());
    t.close();
    std::printf("%s: %d ms or scale %d -> %d\n", who, first, first, value());
}

int main()
{
    CHECK(AutoBufferWatch::next_scale(1, 34, 34) == 2);
    CHECK(AutoBufferWatch::next_scale(1, 34, 81) == 4);             // "Larger" is shorter than what the phone keeps ready anyway
    CHECK(AutoBufferWatch::next_scale(2, 34, 69) == 4);
    CHECK(AutoBufferWatch::next_scale(4, 34, 139) == 0);
    CHECK(AutoBufferWatch::next_scale(1, 34, 200) == 0);
    {
        SonivoxRouteTarget t{SonivoxRouteTarget::SinkFactory(make)};
        common("Sonivox", t, [&t] { return t.synth().settings().buffer_scale.load(); }, 1, 2);
    }
    {
        FmRouteTarget t{FmRouteTarget::SinkFactory(make)};
        const int own = t.setting(midibn::synths::kFmBufferMs);
        common("FM", t, [&t] { return t.setting(midibn::synths::kFmBufferMs); }, own, midibn::AutoSoundBuffer::next_step(own, 0));
        t.auto_buffer().set_on(false);
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
