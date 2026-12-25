// midibn-fm-meter-test: the FM level meter's measuring (FmCore::meter_*), without a sound card. Silence, a quiet note, a
// loud chord with the limiter's setting on and off, the Volume, the fall, the reset at a new start, nothing measured while nobody looks,
// and the same sound with the meter on and off. "--fail": one wrong expectation on purpose (must exit 1). Exit 0 / 1 / 2 (ERROR).
#include "fm_core.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace midibn::synths;

static int checks = 0, failed = 0;
static void check(bool ok, const char* what) { ++checks; if (!ok) ++failed; std::printf("%s: %s\n", ok ? "ok" : "FAIL", what); }

struct StandIn : FmCore {
    double t = 1000.0;
    uint32_t ms = 0;
    uint64_t dropped = 0;
    std::vector<int16_t> buf, all;
    double now_frames() const override { return t; }
    bool load_ticks(int64_t&) const override { return false; }
    int64_t load_ticks_per_s() const override { return 0; }
    uint32_t thread_tag() const override { return 1; }
    void sleep_ms(unsigned) override {}
    bool start_sink(std::string&, std::string&) override { return true; }
    void stop_sink() override {}
    double sink_queued_frames() override { return 2205; }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t n) override { dropped += n; }
    uint64_t dropped_count() const override { return dropped; }
    void reset_output_counters() override { dropped = 0; }
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override { fm_close(); }

    void begin()
    {
        test_cheap_off_ = true;
        std::string e, d;
        if (fm_open(e, d) != 0) { std::printf("ERROR: the engine did not start: %s\n", e.c_str()); std::exit(2); }
        play(20);
    }
    void play(int tens_of_ms)
    {
        for (int i = 0; i < tens_of_ms; ++i) {
            const uint32_t n = sample_rate() / 100;
            buf.assign(n * 2u, 0);
            render(buf.data(), n);
            all.insert(all.end(), buf.begin(), buf.end());
            t += 441; ms += 10;
        }
    }
    void msg(int a, int b, int c) { const uint8_t m[3] = { static_cast<uint8_t>(a), static_cast<uint8_t>(b), static_cast<uint8_t>(c) }; fm_deliver(m, 3); }
    void chord()
    {
        for (int c = 0; c < 8; ++c) { msg(0xB0 | c, 7, 127); for (int k = 0; k < 6; ++k) msg(0x90 | c, 48 + 4 * k + c, 127); }
    }
    double heard_db() const { int p = 0; for (int16_t v : all) p = std::max(p, std::abs(static_cast<int>(v))); return p ? 20 * std::log10(p / 32768.0) : -120.0; }
};

int main(int argc, char** argv)
{
    const bool wrong = argc > 1 && !std::strcmp(argv[1], "--fail");
    if (argc > 1 && !wrong) { std::printf("ERROR: unknown argument %s\n", argv[1]); return 2; }
    StandIn s;
    const auto db = [](uint32_t v) { return FmCore::meter_db(v); };

    s.begin(); s.meter_watch(true); s.play(20);
    FmCore::MeterReading r = s.meter_reading(s.ms);
    check(r.running && r.peak < FmCore::kMeterFull / 10000 && r.over == 0, "silence: below -80 dB, nothing cut");

    s.all.clear(); s.msg(0x90, 60, 40); s.play(30);
    r = s.meter_reading(s.ms);
    std::printf("   quiet note: meter %.2f dB, heard %.2f dB\n", db(r.peak), s.heard_db());
    check(std::fabs(db(r.peak) - s.heard_db()) < 0.1, "a quiet note: the highest level is the one heard");
    check(r.over == 0 && r.peak < FmCore::kMeterFull, "a quiet note: below 0 dB, nothing cut");
    s.put_setting(kFmVolume, 50); s.play(2); s.meter_reset(); s.all.clear(); s.msg(0x90, 60, 40); s.play(30);
    r = s.meter_reading(s.ms);
    check(std::fabs(db(r.peak) - s.heard_db()) < 0.1, "Volume 50 %: still the level heard");
    s.put_setting(kFmVolume, 100);

    double loud[2] = {};
    for (int lim = 1; lim >= 0; --lim) {
        s.close_output(); s.put_setting(0x0804, lim); s.begin();
        r = s.meter_reading(s.ms);
        check(r.peak < FmCore::kMeterFull / 10000 && r.over == 0, "a new start: the highest level and the count begin again");
        check(r.limiter == (FmCore::kLimiterInPath && lim != 0), "the light's word follows the one place that says whether the limiter acts");
        s.all.clear(); s.chord(); s.play(100);
        r = s.meter_reading(s.ms);
        const long cut = static_cast<long>(std::count_if(s.all.begin(), s.all.end(), [](int16_t v) { return v == 32767 || v == -32768; }));
        loud[lim] = db(r.peak);
        std::printf("   loud chord, limiter setting %d: meter %+.2f dB, blocks over 0 dB %llu, heard samples at the limit %ld\n", lim, loud[lim], static_cast<unsigned long long>(r.over), cut);
        check(r.over > 0 && r.peak > FmCore::kMeterFull, "a loud chord: above 0 dB and counted");
        check((cut > 0) == !r.limiter, "a loud chord: heard cut flat exactly when the word is CLIP");   // (fails if the limiter goes in without kLimiterInPath)
    }
    check(std::fabs(loud[0] - loud[1]) < 0.01, "the level is the one before the limiter: the same with its setting on and off");
    const uint32_t before = s.meter_reading(s.ms).level;
    for (int c = 0; c < 8; ++c) s.msg(0xB0 | c, 120, 0);
    s.play(50); (void)s.meter_reading(s.ms); s.play(100);
    r = s.meter_reading(s.ms);
    check(before > 0 && r.level < before / 8 && r.peak >= before, "after the sound the level falls and the highest stays");

    s.close_output(); s.meter_watch(false); s.all.clear(); s.begin(); s.chord(); s.play(100);
    const std::vector<int16_t> off = s.all;
    r = s.meter_reading(s.ms);
    check(!r.running && r.peak == 0 && r.over == 0, "nobody looks: nothing is measured");
    if (wrong) check(r.over > 0, "--fail: a wrong expectation on purpose");
    s.close_output(); s.meter_watch(true); s.all.clear(); s.begin(); s.chord(); s.play(100);
    check(!off.empty() && s.all == off, "the same sound with the meter on and off");
    check(s.meter_reading(s.ms).over > 0, "(and the meter was measuring then)");
    s.close_output();
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
