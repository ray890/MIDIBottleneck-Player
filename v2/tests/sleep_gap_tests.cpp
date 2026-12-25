// a message was still waiting when the PC slept (or the playback device went away) for a long time. A message's 32-bit time comes
// round every 71.6 minutes, so after 36 to 71 minutes it seems to lie in the future; everything behind it, a Stop included, then waited for up to
// 35 minutes. The tests move the synth's clock; the PC never sleeps and no sound device is opened.
//   midibn-sleep-gap-tests --bass-folder DIR     DIR holds bass.dll and bassmidi.dll (read in place)
//   midibn-sleep-gap-tests --sonivox-only        without the two BASSMIDI outputs (said in the last line)
//   ... --song-sum                             no checks: the checksum of 10 s of ordinary playing per output, to compare two builds
// Last line: RESULT PASS, FAIL or ERROR (exit 0, 1, 2).
#include "bass_synth.h"
#include "sonivox_synth.h"
#include "test_soundfont.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

using namespace midibn;

namespace {

const int64_t kMinute = 60000000;
int g_failed = 0, g_checks = 0;
bool g_sums = false;
std::wstring g_bass;
std::string g_font;

// One synth, driven block by block on a clock the test sets.
struct Rig {
    virtual ~Rig() {}
    virtual bool start(std::string& why) = 0;
    virtual bool push(const uint8_t* m, int64_t at) = 0;
    virtual float block(int64_t now) = 0;   // 10 ms of sound; the loudest sample
    uint64_t sum = 1469598103934665603ull;    // of every sample made so far
    void add(const void* p, size_t n) { for (size_t i = 0; i < n; ++i) { sum ^= static_cast<const uint8_t*>(p)[i]; sum *= 1099511628211ull; } }
};

struct SonivoxRig : Rig {
    android::SonivoxSynth s;
    int64_t clock = 0;
    std::vector<int16_t> pcm;
    bool start(std::string& why) override
    {
        s.set_time_source([this] { return static_cast<uint64_t>(clock); });
        return s.init(why) && s.is_ready();
    }
    bool push(const uint8_t* m, int64_t at) override
    {
        clock = at;
        const bool ok = s.push(m, 3);
        Sleep(20);   // the event thread hands it to the synth's queue (it reads the clock too, so the clock stands still meanwhile)
        return ok;
    }
    float block(int64_t now) override
    {
        const int frames = android::SonivoxSynth::kSampleRate / 100;
        pcm.assign(static_cast<size_t>(frames) * 2, 0);
        clock = now;
        s.render(pcm.data(), frames);
        add(pcm.data(), pcm.size() * sizeof(pcm[0]));
        int peak = 0;
        for (int16_t v : pcm) peak = std::max(peak, std::abs(static_cast<int>(v)));
        return peak / 32768.0f;
    }
};

struct SynthAppRig : Rig {
    mbsynth::BassSynth s;
    std::vector<float> out;
    bool start(std::string& why) override
    {
        std::string detail;
        if (!s.start(g_bass, why, detail, false)) { why += " (" + detail + ")"; return false; }
        s.set_effects(false);
        s.set_fonts(std::vector<std::wstring>(1, std::wstring(g_font.begin(), g_font.end())));
        return s.wait_settings_applied(5000) && s.stats().fontsLoaded == 1;
    }
    bool push(const uint8_t* m, int64_t at) override
    {
        const bool ok = s.push(m, 3, static_cast<uint64_t>(at));
        Sleep(20);   // the event thread hands it to the synth's queue; the blocks below are made far faster than real time
        return ok;
    }
    float block(int64_t now) override
    {
        out.assign(960, 0.0f);
        s.render_block(out.data(), 480, now);
        add(out.data(), out.size() * sizeof(out[0]));
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        return peak;
    }
};


// A controller change waits in the synth's queue, the clock jumps, a note comes: how long until the note is heard, and is it silent after a Stop?
template <class R>
bool run_case(const char* name, int64_t start, int64_t jump)
{
    std::unique_ptr<Rig> r(new R);
    std::string why;
    if (!r->start(why)) { std::printf("ERROR %s did not start: %s\n", name, why.c_str()); return false; }
    int64_t t = start;
    float before = 0;
    for (int i = 0; i < 20; ++i, t += 10000) before = std::max(before, r->block(t));
    // two messages wait when the clock jumps: one that a block took into the synth's own queue but is due after it (where the delay is longer than
    // a block), and one that came after the last block
    const uint8_t volume[3] = { 0xB0, 7, 120 }, on[3] = { 0x90, 60, 110 }, off[3] = { 0xB0, 120, 0 };
    bool taken = r->push(volume, t - 1);
    before = std::max(before, r->block(t));
    taken = r->push(volume, t + 1000) && taken;
    t += 10000 + jump;
    taken = r->push(on, t - 1) && taken;
    int heard = -1;
    for (int i = 0; i < 200; ++i, t += 10000) if (r->block(t) > 0.003f && heard < 0) heard = i * 10;   // 2 s
    taken = r->push(off, t - 1) && taken;
    float end = 0;
    for (int i = 0; i < 100; ++i, t += 10000) { const float p = r->block(t); if (i >= 60) end = std::max(end, p); }
    const bool ok = taken && before < 0.001f && heard >= 0 && heard <= 200 && end < 0.003f;
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s, clock jumps %.2f minutes: note heard after %d ms%s, level after Stop %.4f\n", ok ? "ok  " : "FAIL", name,
        static_cast<double>(jump) / kMinute, heard, heard < 0 ? " (never, in 2 s)" : "", end);
    return true;
}

// 10 s of ordinary playing on an awake PC: the checksum of the sound, to compare two builds (--song-sum).
template <class R>
bool song_sum(const char* name)
{
    std::unique_ptr<Rig> r(new R);
    std::string why;
    if (!r->start(why)) { std::printf("ERROR %s did not start: %s\n", name, why.c_str()); return false; }
    int64_t t = 4000000000ll;   // the 32 bits come round after 295 s; the song crosses nothing
    uint32_t x = 7;
    float loudest = 0;
    for (int i = 0; i < 1000; ++i, t += 10000) {
        loudest = std::max(loudest, r->block(t));
        if (i % 5 != 0) continue;
        x = x * 1664525u + 1013904223u;
        const uint8_t key = static_cast<uint8_t>(48 + (x >> 8) % 24), ch = static_cast<uint8_t>((x >> 16) % 4);
        const uint8_t on[3] = { static_cast<uint8_t>(((x >> 20) % 3 ? 0x90 : 0x80) | ch), key, 90 };
        if (!r->push(on, t + 100 + static_cast<int64_t>((x >> 4) % 9000))) { std::printf("ERROR %s refused a message\n", name); return false; }
    }
    std::printf("SUM %s %016llx loudest %.3f\n", name, static_cast<unsigned long long>(r->sum), loudest);
    return true;
}

template <class R>
bool run_all(const char* name)
{
    if (g_sums) return song_sum<R>(name);
    // none; under the fault's reach; in it; just below and above one full turn; two turns; the start is off a round number so that the
    // 32 bits also come round between the message and the jump
    const int64_t jumps[] = { 0, 30 * kMinute, 36 * kMinute, 50 * kMinute, 71 * kMinute, 80 * kMinute, 121 * kMinute, 600 * kMinute, 6000 * kMinute + 40 * kMinute };
    for (int64_t j : jumps) if (!run_case<R>(name, 4000000000ll, j)) return false;
    return run_case<R>(name, (int64_t(1) << 32) - 205000, 0);   // no sleep: only the 32 bits come round while the message waits
}

} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    bool bass = false, only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--bass-folder" && i + 1 < argc) { const std::string f = argv[++i]; g_bass.assign(f.begin(), f.end()); bass = true; }
        else if (a == "--sonivox-only") only = true;
        else if (a == "--song-sum") g_sums = true;
        else { std::printf("RESULT ERROR unknown option %s\n", a.c_str()); return 2; }
    }
    if (bass == only) { std::printf("RESULT ERROR give --bass-folder DIR or --sonivox-only\n"); return 2; }
    bool ran = run_all<SonivoxRig>("Sonivox");
    std::string left = " (BASSMIDI not run)";
    if (ran && bass) {
        char tmp[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, tmp);
        g_font = std::string(tmp) + "midibn-sleep-gap-" + std::to_string(GetCurrentProcessId()) + ".sf2";
        std::string err;
        ran = bsynth::write_test_soundfont(g_font, err);
        if (!ran) std::printf("ERROR test soundfont: %s\n", err.c_str());
        ran = ran && run_all<SynthAppRig>("Synth app, BASSMIDI");
        left = " (the Player's BASSMIDI output is not in this build)";
        DeleteFileA(g_font.c_str());
    }
    if (ran && g_sums) { std::printf("RESULT SUMS ONLY\n"); return 0; }
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    if (!ran) { std::printf("RESULT ERROR a synth could not be started%s\n", left.c_str()); return 2; }
    std::printf("RESULT %s%s\n", g_failed ? "FAIL" : "PASS", left.c_str());
    return g_failed ? 1 : 0;
}
