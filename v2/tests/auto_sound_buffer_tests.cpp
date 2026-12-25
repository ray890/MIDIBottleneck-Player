// the rule of the "Automatic" sound buffer (midibn/auto_sound_buffer.h) on made-up readings.
#include "midibn/auto_sound_buffer.h"

#include <cstdio>

using midibn::AutoSoundBuffer;
static int g_bad = 0, g_good = 0;
#define CHECK(c, what) do { if (c) ++g_good; else { ++g_bad; std::printf("FAIL line %d: %s\n", __LINE__, what); } } while (0)

// A synth and its device, read every 250 ms. run() plays `ms`; a gap comes every `gap_every` ms (0: none).
struct Player {
    AutoSoundBuffer rule;
    AutoSoundBuffer::Reading r;
    int raises = 0, floor_ms = 0, most_ms = 1000;
    int64_t raised_at = 0;
    explicit Player(int setting) { r.now_ms = 1000; r.setting_ms = setting; r.sounding = true; }
    void tick(int load_percent, int new_gaps)
    {
        r.now_ms += 250;
        r.audio_us += 250000;
        r.busy_us += 2500 * static_cast<uint64_t>(load_percent);
        r.gaps += new_gaps;
        r.ahead_ms = r.setting_ms < floor_ms ? floor_ms : r.setting_ms > most_ms ? most_ms : r.setting_ms;
        const int ms = rule.step(r);
        if (ms) { CHECK(ms > r.setting_ms, "a step is always upwards"); r.setting_ms = ms; r.gaps = 0; ++raises; raised_at = r.now_ms; }
    }
    void run(int ms, int gap_every, int load_percent = 30)
    {
        for (int t = 250; t <= ms; t += 250) tick(load_percent, gap_every && t % gap_every == 0 ? 1 : 0);
    }
};

int main()
{
    { Player p(40); p.run(30000, 0); p.run(4000, 2000); p.run(100000, 0); CHECK(p.raises == 0, "two gaps change nothing"); }
    { Player p(40); p.run(10000, 0); p.tick(30, 1); p.run(100000, 0); CHECK(p.raises == 0, "one gap changes nothing"); }
    { Player p(40); p.run(10000, 0); p.run(1250, 250); p.run(100000, 0); CHECK(p.raises == 0, "one hiccup of a second is one gap"); }
    { Player p(40); p.run(10000, 0); p.run(12000, 3000); CHECK(p.raises == 1 && p.r.setting_ms == 60, "gaps that repeat raise 40 to 60"); }
    { Player p(40); p.run(300000, 25000); CHECK(p.raises >= 1, "three gaps within a minute count"); }
    { Player p(40); p.run(600000, 40000); CHECK(p.raises == 0, "a gap every 40 seconds does not"); }
    {   // always gaps: 40, 60, 90, 140, 210, 300 and no more, with the pause between two steps
        Player p(40);
        const int want[] = { 60, 90, 140, 210, 300 };
        int64_t before = 0;
        for (int w : want) {
            const int n = p.raises;
            for (int i = 0; i < 400 && p.raises == n; ++i) p.tick(30, 1);
            CHECK(p.r.setting_ms == w, "the steps");
            CHECK(!before || p.raised_at - before >= AutoSoundBuffer::kPauseMs + 4000, "the pause between two steps");
            before = p.raised_at;
        }
        p.run(300000, 250);
        CHECK(p.r.setting_ms == 300 && p.raises == 5, "the upper limit");
        p.run(600000, 0);
        CHECK(p.r.setting_ms == 300, "never lowered");
    }
    { Player p(40); p.run(5000, 0); p.run(300000, 250, 130); CHECK(p.raises == 0, "a synth too slow for long"); }
    { Player p(40); p.run(5000, 0); p.run(300000, 250, 100); CHECK(p.raises == 0, "100 % is too slow"); }
    { Player p(40); p.run(5000, 0); p.run(12000, 250, 95); CHECK(p.raises == 1, "95 % is not"); }
    {   // a heavy passage of 3 seconds every 10 seconds: each begins with calm sound just before it
        Player p(40);
        for (int i = 0; i < 20; ++i) { p.run(7000, 0); p.run(3000, 250, 150); }
        CHECK(p.raises == 0, "heavy passages that come back");
    }
    {   // short peaks of a quarter of a second that a larger buffer does cure
        Player p(40);
        for (int i = 0; i < 5; ++i) { p.run(5000, 0); p.tick(250, 1); }
        CHECK(p.raises == 1, "short peaks count");
    }
    { Player p(40); p.run(1750, 250); p.run(60000, 0); CHECK(p.raises == 0, "gaps at the start"); }
    {   // a jump every 10 seconds with gaps in the second after it
        Player p(40); p.run(10000, 0);
        for (int i = 0; i < 20; ++i) { ++p.r.jumps; p.run(1000, 250); p.run(9000, 0); }
        CHECK(p.raises == 0, "gaps after a jump");
    }
    {   // real gaps between jumps are still counted
        Player p(40); p.run(10000, 0);
        for (int i = 0; i < 4; ++i) { ++p.r.jumps; p.run(8000, 5000); }
        CHECK(p.raises == 1, "gaps between jumps");
    }
    {
        Player p(40); p.run(10000, 0); p.run(5000, 2500); ++p.r.devices; p.run(1500, 250); p.run(5000, 0); p.run(5000, 2500); p.run(60000, 0);
        CHECK(p.raises == 0, "another device: its opening does not count and the count starts again");
    }
    {   // the PC sleeps between gaps
        Player p(40); p.run(10000, 0);
        for (int i = 0; i < 6; ++i) { p.r.now_ms += 3600000; p.run(1500, 250); p.run(3000, 0); }
        CHECK(p.raises == 0, "sleep");
        for (int i = 0; i < 6; ++i) { p.r.now_ms += 8000; p.run(1000, 250); p.run(3000, 0); }
        CHECK(p.raises == 0, "a short sleep");
    }
    { Player p(40); p.run(10000, 0); p.r.sounding = false; p.run(60000, 250); CHECK(p.raises == 0, "gaps in silence"); }
    { Player p(40); p.run(10000, 0); p.run(5000, 2500); p.r.gaps = 0; p.run(1500, 250); p.run(60000, 0); CHECK(p.raises == 0, "the output opened again"); }
    { Player p(200); p.run(10000, 0); p.run(12000, 3000); CHECK(p.r.setting_ms == 300, "Windows 95/98 starts at 200"); }
    { Player p(20); p.run(10000, 0); p.run(12000, 3000); CHECK(p.r.setting_ms == 30, "the smallest setting"); }
    { Player p(400); p.run(100000, 250); CHECK(p.raises == 0 && p.r.setting_ms == 400, "a setting above the limit stays"); }
    { Player p(40); p.floor_ms = 200; p.run(10000, 0); p.run(12000, 3000); CHECK(p.r.setting_ms == 300, "a device that keeps 200 ms anyway"); }
    { Player p(100); p.most_ms = 60; p.run(100000, 250); CHECK(p.raises == 0, "a device that gives less than the setting"); }
    std::printf("%d good, %d bad\n", g_good, g_bad);
    return g_bad ? 1 : 0;
}
