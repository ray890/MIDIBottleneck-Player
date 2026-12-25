// Offline measurements for the built-in synthesizer's limiter and anti-click work (prompt 015).
//
//   p15-measure limiter [out-folder]    clipped samples with the limiter off/on and the reverb off/on, on a generated loud dense
//                                       piece (never a user file); the loudest level against the volume setting
//   p15-measure click   [out-folder]    the click size of voices shed by the overload relief, before/after; writes two WAV files
//                                       (click-before.wav / click-after.wav when --label is used, see below)
//   p15-measure click --label before|after   names the WAV files click-<label>.wav
//
// Everything is deterministic (a fixed pseudo-random generator, no clock, timed events off).
#include "eas.h"
#include "sonivox_synth.h"
#include "sonivox_route_target.h"
#include "audio_sink.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" EAS_U32 MIDIBN_PedalDeferredNoteOffs(EAS_DATA_HANDLE pEASData);   // sonivox_midi_stream.c

using namespace midibn::android;

struct Lcg {
    uint32_t s;
    explicit Lcg(uint32_t seed) : s(seed) {}
    uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
    int range(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
};

struct Event { uint64_t frame; std::vector<uint8_t> bytes; };

// A loud, dense piece: 8 channels of different instruments, a chord of 5 to 8 notes on every channel every 0.18 s at velocity
// 100 to 127, notes held 0.4 to 1.2 s, the sustain pedal down on three channels. About 100 voices sound at once.
static std::vector<Event> loud_dense_piece(double seconds)
{
    const int kRate = SonivoxSynth::kSampleRate;
    const int programs[8] = {0, 48, 61, 19, 52, 89, 29, 71};
    Lcg rng(12345);
    std::vector<Event> ev;
    for (int c = 0; c < 8; ++c) {
        ev.push_back({0, {static_cast<uint8_t>(0xC0 | c), static_cast<uint8_t>(programs[c])}});
        if (c == 1 || c == 4 || c == 5) ev.push_back({0, {static_cast<uint8_t>(0xB0 | c), 64, 127}});
    }
    const uint64_t step = static_cast<uint64_t>(0.18 * kRate);
    for (uint64_t t = 0; t < static_cast<uint64_t>(seconds * kRate); t += step) {
        for (int c = 0; c < 8; ++c) {
            const int n = rng.range(5, 8);
            int base = rng.range(36, 72);
            for (int i = 0; i < n; ++i) {
                const int key = std::min(108, base + i * rng.range(3, 6));
                const int vel = rng.range(100, 127);
                const uint64_t hold = static_cast<uint64_t>(rng.range(400, 1200)) * kRate / 1000;
                ev.push_back({t + static_cast<uint64_t>(i) * 40, {static_cast<uint8_t>(0x90 | c), static_cast<uint8_t>(key), static_cast<uint8_t>(vel)}});
                ev.push_back({t + hold, {static_cast<uint8_t>(0x80 | c), static_cast<uint8_t>(key), 0}});
            }
        }
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Event& a, const Event& b) { return a.frame < b.frame; });
    return ev;
}

struct Result {
    std::vector<int16_t> audio;
    SynthStats stats;
};

struct Config {
    bool limiter = false;
    bool reverb = false;
    int preset = 0;       // 0 large hall
    int amount = 85;
    int volume = 100;
};

static Result render_piece(const std::vector<Event>& ev, double seconds, const Config& cfg)
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    std::string error;
    if (!synth.init(error)) { std::printf("init failed: %s\n", error.c_str()); std::exit(2); }
    synth.settings().set_limiter_on(cfg.limiter);
    synth.settings().set_reverb_on(cfg.reverb);
    synth.settings().set_reverb_preset(cfg.preset);
    synth.settings().set_reverb_amount(cfg.amount);
    synth.settings().set_volume_percent(cfg.volume);
    synth.settings().set_voice_limit(128);
    const size_t total = static_cast<size_t>(seconds * SonivoxSynth::kSampleRate);
    Result r;
    r.audio.assign(total * 2, 0);
    size_t next = 0;
    for (size_t pos = 0; pos < total; pos += 256) {
        const size_t n = std::min<size_t>(256, total - pos);
        while (next < ev.size() && ev[next].frame < pos + n) { synth.push(ev[next].bytes.data(), ev[next].bytes.size()); ++next; }
        synth.render(r.audio.data() + pos * 2, n);
    }
    r.stats = synth.stats();
    return r;
}

static size_t count_clipped(const std::vector<int16_t>& a)
{
    size_t c = 0;
    for (int16_t v : a) if (v >= 32767 || v <= -32768) ++c;
    return c;
}
static int peak_of(const std::vector<int16_t>& a, size_t from = 0)
{
    int p = 0;
    for (size_t i = from; i < a.size(); ++i) p = std::max(p, std::abs(static_cast<int>(a[i])));
    return p;
}

static void write_wav(const std::string& path, const std::vector<int16_t>& a)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::printf("cannot write %s\n", path.c_str()); return; }
    const uint32_t rate = SonivoxSynth::kSampleRate, bytes = static_cast<uint32_t>(a.size() * 2), br = rate * 4;
    const uint16_t fmt = 1, ch = 2, align = 4, bits = 16;
    const uint32_t riff = 36 + bytes, sixteen = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f); std::fwrite(&sixteen, 4, 1, f);
    std::fwrite(&fmt, 2, 1, f); std::fwrite(&ch, 2, 1, f); std::fwrite(&rate, 4, 1, f); std::fwrite(&br, 4, 1, f);
    std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f);
    std::fwrite(a.data(), 2, a.size(), f);
    std::fclose(f);
}

static int run_limiter(const std::string& out)
{
    const double seconds = 12.0;
    const auto piece = loud_dense_piece(seconds);
    std::printf("loud dense piece: %zu events, %.0f s\n", piece.size(), seconds);
    std::printf("%-8s %-7s %6s | %9s %10s %7s %8s\n", "limiter", "reverb", "volume", "clipped", "of samples", "peak %", "limited");
    for (int reverb = 0; reverb < 2; ++reverb) {
        for (int limiter = 0; limiter < 2; ++limiter) {
            Config c; c.limiter = limiter; c.reverb = reverb; c.volume = 100;
            const Result r = render_piece(piece, seconds, c);
            std::printf("%-8s %-7s %5d%% | %9zu %10zu %6.1f%% %8llu\n", limiter ? "on" : "off", reverb ? "on" : "off", c.volume,
                count_clipped(r.audio), r.audio.size(), 100.0 * peak_of(r.audio) / 32768.0, (unsigned long long)r.stats.limited_blocks);
            if (reverb && !out.empty()) write_wav(out + (limiter ? "/loud-piece-limiter-on-reverb-on.wav" : "/loud-piece-limiter-off-reverb-on.wav"), r.audio);
        }
    }
    // The loudest level against the volume, limiter on. Peak over the last 10 s (the meter's own number is a held value).
    std::printf("\nloudest level (peak, percent of full scale) and the meter's value at the end, limiter on, reverb on and off:\n");
    std::printf("%6s | %-10s %-10s | %-10s %-10s\n", "volume", "rev off", "(meter)", "rev on", "(meter)");
    for (int vol : {200, 150, 120, 100, 95, 90, 80, 70, 60, 50, 40, 30, 20, 10}) {
        double pk[2]; unsigned meter[2];
        for (int reverb = 0; reverb < 2; ++reverb) {
            Config c; c.limiter = true; c.reverb = reverb; c.volume = vol;
            const Result r = render_piece(piece, seconds, c);
            pk[reverb] = 100.0 * peak_of(r.audio, 2 * SonivoxSynth::kSampleRate * 2) / 32768.0;
            meter[reverb] = r.stats.peak * 100u / 32768u;
        }
        std::printf("%5d%% | %8.1f%%  %8u%% | %8.1f%%  %8u%%\n", vol, pk[0], meter[0], pk[1], meter[1]);
    }
    return 0;
}

// ---- the click ----------------------------------------------------------------------------------------------------------------

// A pad chord is let go at 1.0 s; the overload relief is forced on from `shed_at` seconds (while the release is still audible).
// The click is measured in the shed render, compared with the same render without shedding.
struct ClickCase { const char* name; int program; int velocity; double shed_after_release; };

static std::vector<int16_t> render_shed(int program, int velocity, double shed_at, bool shed, int notes, uint64_t* shed_count)
{
    SonivoxSynth synth;
    synth.set_timed_events(false);
    std::string error;
    if (!synth.init(error)) { std::printf("init failed: %s\n", error.c_str()); std::exit(2); }
    synth.set_overload_governor(shed);
    synth.set_load_override(0.1);
    synth.settings().set_voice_limit(128);
    const size_t total = static_cast<size_t>(3.0 * SonivoxSynth::kSampleRate);
    std::vector<int16_t> a(total * 2, 0);
    const size_t off_at = static_cast<size_t>(1.0 * SonivoxSynth::kSampleRate);
    const size_t shed_frame = off_at + static_cast<size_t>(shed_at * SonivoxSynth::kSampleRate);
    const uint8_t pc[] = {0xC0, static_cast<uint8_t>(program)};
    synth.push(pc, 2);
    for (int i = 0; i < notes; ++i) { const uint8_t on[] = {0x90, static_cast<uint8_t>(48 + i * 3), static_cast<uint8_t>(velocity)}; synth.push(on, 3); }
    bool offs = false, loaded = false;
    for (size_t pos = 0; pos < total; pos += 256) {
        if (!offs && pos >= off_at) {
            offs = true;
            for (int i = 0; i < notes; ++i) { const uint8_t o[] = {0x80, static_cast<uint8_t>(48 + i * 3), 0}; synth.push(o, 3); }
        }
        if (shed && !loaded && pos >= shed_frame) { loaded = true; synth.set_load_override(1.5); }
        synth.render(a.data() + pos * 2, std::min<size_t>(256, total - pos));
        if (shed && loaded && pos >= shed_frame + 256) synth.set_load_override(0.1);   // one buffer of relief, then calm
    }
    if (shed_count) *shed_count = synth.stats().voices_shed;
    return a;
}

// Click size. The music itself is sharp, so the click is measured on what the shedding changed: d = shed - natural (what was
// removed). Over the 40 ms after the shed point, left channel:
//   kink    = the largest second difference of d (the sharpness of the removal) as a percent of the natural audio's own largest
//             second difference (the sharpness of the music there): under 10 % it is hidden in the music
//   splash  = the sound above about 5 kHz that the shedding added: RMS of the second difference of the shed audio divided by that
//             of the natural audio (1.00 = nothing added)
//   removed = the largest value of d, as percent of full scale (how much sound was cut)
//   sharp   = the spike factor of d: the largest second difference of d divided by the RMS of the second difference of d over the
//             40 ms. A smooth fade gives the music's own value (about 3 to 6); a click is one spike far above the rest (10 and more)
struct Click { double kink, splash, removed, sharp; };
static Click click_metrics(const std::vector<int16_t>& nat, const std::vector<int16_t>& shed, size_t from_frame, size_t span)
{
    double dd = 0, nn = 0, rn = 0, rs = 0, rem = 0, rd = 0;
    size_t cnt = 0;
    for (size_t f = from_frame; f < from_frame + span && (f + 1) * 2 < nat.size(); ++f) {
        const double n0 = nat[(f - 2) * 2], n1 = nat[(f - 1) * 2], n2 = nat[f * 2];
        const double s0 = shed[(f - 2) * 2], s1 = shed[(f - 1) * 2], s2 = shed[f * 2];
        const double d0 = s0 - n0, d1 = s1 - n1, d2 = s2 - n2;
        dd = std::max(dd, std::fabs(d2 - 2 * d1 + d0));
        rd += (d2 - 2 * d1 + d0) * (d2 - 2 * d1 + d0); ++cnt;
        const double ns = n2 - 2 * n1 + n0, ss = s2 - 2 * s1 + s0;
        nn = std::max(nn, std::fabs(ns));
        rn += ns * ns; rs += ss * ss;
        rem = std::max(rem, std::fabs(d2));
    }
    Click c;
    c.sharp = (rd > 0 && cnt) ? dd / std::sqrt(rd / static_cast<double>(cnt)) : 0;
    c.kink = nn > 0 ? 100.0 * dd / nn : 0;
    c.splash = rn > 0 ? std::sqrt(rs / rn) : 0;
    c.removed = 100.0 * rem / 32768.0;
    return c;
}

static int run_click(const std::string& out, const std::string& label)
{
    struct Case { const char* name; int program; int velocity; int notes; double shed_at; };
    const Case cases[] = {
        {"strings (slow release)", 48, 110, 10, 0.02},
        {"strings, shed late", 48, 110, 10, 0.3},
        {"organ", 19, 120, 10, 0.01},
        {"piano", 0, 120, 10, 0.02},
        {"brass", 61, 127, 10, 0.02},
        {"synth pad", 89, 127, 10, 0.05},
        {"one organ note", 19, 127, 1, 0.01},
        {"one flute note", 73, 127, 1, 0.01},
        {"one strings note", 48, 127, 1, 0.01},
    };
    std::printf("%-24s %5s | %8s %8s %9s %7s %9s\n", "sound", "shed", "kink %", "splash", "removed %", "sharp", "hard cut");
    for (const Case& c : cases) {
        uint64_t shed = 0;
        const auto natural = render_shed(c.program, c.velocity, c.shed_at, false, c.notes, nullptr);
        const auto shedded = render_shed(c.program, c.velocity, c.shed_at, true, c.notes, &shed);
        const size_t from = static_cast<size_t>((1.0 + c.shed_at) * SonivoxSynth::kSampleRate);
        const size_t span = static_cast<size_t>(0.04 * SonivoxSynth::kSampleRate);
        const Click k = click_metrics(natural, shedded, from, span);
        // Reference: the same sound cut off hard (everything muted at once from the shed point on, no fade at all).
        std::vector<int16_t> hard = natural;
        for (size_t i = from * 2; i < hard.size(); ++i) hard[i] = 0;
        const Click h = click_metrics(natural, hard, from, span);
        std::printf("%-24s %5llu | %7.1f%% %8.2f %8.2f%% %7.4f %9.4f\n", c.name, (unsigned long long)shed, k.kink, k.splash, k.removed, k.sharp, h.sharp);
        if (!out.empty() && c.program == 48 && c.shed_at < 0.1) {
            // the demonstration file: the natural release, a pause, then the shed one (the case the listener should compare)
            const size_t from_f = static_cast<size_t>(0.8 * SonivoxSynth::kSampleRate), to_f = static_cast<size_t>(2.0 * SonivoxSynth::kSampleRate);
            auto cut = [&](const std::vector<int16_t>& v) { return std::vector<int16_t>(v.begin() + from_f * 2, v.begin() + to_f * 2); };
            // 0.8 s to 2.0 s of the case: the chord is let go at 1.0 s. File 1: the natural release; file 2: the same with the
            // overload relief shedding the fading voices; file 3: a hard cut with no fade (what a click would sound like).
            write_wav(out + "/" + label + "-2-shed-by-the-relief.wav", cut(shedded));
            write_wav(out + "/" + label + "-1-natural-release.wav", cut(natural));
            write_wav(out + "/" + label + "-3-hard-cut-for-comparison.wav", cut(hard));
        }
    }
    return 0;
}


// how fast the player's thread can push dense batches through the route target into the event buffer.
//   p15-measure pushrate [messages] [batch] [when-full 0=Drop 1=Wait 2=Drop oldest 3=Keep note-offs]
// 3-byte note messages (on and off), `batch` messages per write (like the player's batches); a pump thread renders audio as fast
// as it can. Prints messages per second on the pushing thread, and what was dropped.
namespace {
class BenchSink : public midibn::android::AudioSink {
public:
    RenderFn render;
    const char* name() const override { return "Bench audio"; }
    bool start(const midibn::android::AudioConfig&, RenderFn r, std::string&) override { render = r; return true; }
    void stop() override { render = nullptr; }
};
int run_pushrate(size_t total, size_t batch, int when_full)
{
    std::unique_ptr<BenchSink> s(new BenchSink());
    BenchSink* sink = s.get();
    midibn::android::SonivoxRouteTarget target(std::move(s), 65536);
    target.synth().settings().set_evbuf_size(4096);
    target.synth().settings().set_evbuf_when_full(when_full);
    std::string error;
    if (!target.open(0, error)) { std::printf("open failed: %s\n", error.c_str()); return 1; }
    std::atomic<bool> stop{false};
    std::thread pump([&] {
        std::vector<int16_t> buf(512 * 2);
        while (!stop.load()) { if (sink->render) sink->render(buf.data(), 512); std::this_thread::sleep_for(std::chrono::microseconds(200)); }
    });
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < batch; ++i) {
        bytes.push_back(0x90); bytes.push_back(static_cast<uint8_t>(36 + i % 48)); bytes.push_back((i & 1) ? 0 : 80);
    }
    const auto t0 = std::chrono::steady_clock::now();
    size_t sent = 0;
    while (sent < total) { target.write(bytes.data(), bytes.size(), error); sent += batch; }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    stop.store(true);
    pump.join();
    const midibn::android::SynthStats st = target.synth().stats();
    std::printf("pushrate when_full=%d batch=%zu messages=%zu: %.3f s, %.0f messages/s on the pushing thread; evbuf dropped=%llu dropped_oldest=%llu\n",
                when_full, batch, sent, sec, sent / sec, (unsigned long long)st.evbuf.dropped, (unsigned long long)st.evbuf.dropped_oldest);
    target.close();
    return 0;
}
// a dense burst in real time (wall clock), as the phone plays the dense part of a song (never a user file: a generated
// stream). A sender thread writes the song's messages through the route target at their due times (up to 256 messages per write, as
// the player's batches); an audio thread asks for 128 frames per call (AAudio on the phones) paced by the wall clock: one call per
// 5.8 ms of audio, a late call followed at once by the next one (as a starved device does). The song: note-on and note-off pairs on
// 16 channels with random keys, every note held while `held` later notes start (2,000 by default: far beyond 1,000 voices, so
// Sonivox steals voices as in a dense song).
//   p15-measure burst <messages/s> <seconds> <when-full 0..4> [queue size] [intake 0|1] [voices] [held] [Wait time limit 0|1]
//                     [render wait 0|1 (A on, B "wait while it helps", 70 %)]
// Prints: the slowest audio call as a share of its time, late calls, MIDI hand-over time, drops by stage, how late a message
// reached Sonivox at worst (sound lag), how far the sender fell behind the song (Wait), and when the last message was played.
int run_burst(double rate, double seconds, int when_full, int queue_size, int intake, int voices, int held, int wait_limit, int render_wait)
{
    std::unique_ptr<BenchSink> s(new BenchSink());
    BenchSink* sink = s.get();
    midibn::android::SonivoxRouteTarget target(std::move(s), 65536);
    SynthSettings& st = target.synth().settings();
    st.set_evbuf_size(4096);
    st.set_evbuf_when_full(when_full);
    st.set_evbuf_intake(intake);
    st.set_voice_limit(voices);
    st.set_queue_messages(queue_size);
    st.set_overload_relief_on(false);
    std::string error;
    if (!target.open(0, error)) { std::printf("open failed: %s\n", error.c_str()); return 1; }
    target.synth().apply_queue_size();
    if (wait_limit) target.synth().set_wait_time_limit_for_test(true);   // measurement switch (task)
    if (render_wait) target.synth().set_render_wait_for_test(true);      // the design's flood check
    using clk = std::chrono::steady_clock;
    const int frames = SonivoxSynth::kBlockFrames;
    const double period_s = static_cast<double>(frames) / SonivoxSynth::kSampleRate;
    std::atomic<bool> stop{false};
    std::vector<double> call_ms;
    call_ms.reserve(static_cast<size_t>((seconds + 30) / period_s) + 16);
    size_t gap_calls = 0;
    double gap_max_ms = 0;
    const clk::time_point t0 = clk::now() + std::chrono::milliseconds(50);
    std::thread pump([&] {
        std::vector<int16_t> buf(frames * 2);
        uint64_t k = 0;
        while (!stop.load()) {
            const clk::time_point due = t0 + std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(k * period_s));
            if (clk::now() < due) std::this_thread::sleep_until(due);
            const clk::time_point a = clk::now();
            if (sink->render) sink->render(buf.data(), frames);
            const clk::time_point b = clk::now();
            call_ms.push_back(std::chrono::duration<double, std::milli>(b - a).count());
            // how far this call ended after the moment its audio had to be ready (the start of the next slot): with a
            // device buffer of one call, that much silence is heard (a sound gap); 0 when on time.
            const double behind_ms = std::chrono::duration<double, std::milli>(b - due).count() - period_s * 1000;
            if (behind_ms > 0) { ++gap_calls; gap_max_ms = std::max(gap_max_ms, behind_ms); }
            ++k;
        }
    });
    const size_t total = static_cast<size_t>(rate * seconds) & ~size_t(1);
    std::vector<uint8_t> open_notes;   // pairs (status, key) of the notes started and not yet ended, oldest first
    size_t open_head = 0;
    Lcg rng(1234);
    std::vector<uint8_t> bytes;
    bytes.reserve(256 * 3);
    double sender_lag_max = 0;
    size_t idx = 0;
    std::this_thread::sleep_until(t0);
    while (idx < total) {
        const double now_s = std::chrono::duration<double>(clk::now() - t0).count();
        size_t due_idx = std::min(total, static_cast<size_t>(now_s * rate));
        if (due_idx <= idx) { std::this_thread::sleep_for(std::chrono::microseconds(200)); continue; }
        sender_lag_max = std::max(sender_lag_max, now_s - idx / rate);
        const size_t end = std::min(due_idx, idx + 256);
        bytes.clear();
        for (; idx < end; ++idx) {
            const bool off = (open_notes.size() - open_head) / 2 >= static_cast<size_t>(held) || (idx & 1);
            if (off && open_head < open_notes.size()) {
                bytes.push_back(static_cast<uint8_t>(0x80 | (open_notes[open_head] & 0x0F))); bytes.push_back(open_notes[open_head + 1]); bytes.push_back(0);
                open_head += 2;
                if (open_head > 1 << 16) { open_notes.erase(open_notes.begin(), open_notes.begin() + open_head); open_head = 0; }
            } else {
                const uint8_t ch = static_cast<uint8_t>(rng.range(0, 15)), key = static_cast<uint8_t>(rng.range(28, 100));
                bytes.push_back(static_cast<uint8_t>(0x90 | ch)); bytes.push_back(key); bytes.push_back(static_cast<uint8_t>(rng.range(60, 127)));
                open_notes.push_back(ch); open_notes.push_back(key);
            }
        }
        target.write(bytes.data(), bytes.size(), error);
    }
    const double sent_s = std::chrono::duration<double>(clk::now() - t0).count();
    // Let the backlog play out (Wait: everything; the Drop modes: what was kept), at most 60 s more.
    double drained_s = -1;
    for (int i = 0; i < 6000; ++i) {
        const SynthStats x = target.synth().stats();
        if (x.queue_pending == 0 && x.evbuf.fill == 0) { drained_s = std::chrono::duration<double>(clk::now() - t0).count(); break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    stop.store(true);
    pump.join();
    const SynthStats x = target.synth().stats();
    size_t late = 0, late_burst = 0;
    double worst = 0;
    for (size_t i = 0; i < call_ms.size(); ++i) {
        worst = std::max(worst, call_ms[i]);
        if (call_ms[i] > period_s * 1000) { ++late; if (i * period_s < seconds) ++late_burst; }
    }
    std::printf("burst %.0f msg/s x %.0f s (%zu messages), when_full=%d queue=%d intake=%s voices=%d held=%d\n", rate, seconds, total, when_full,
                queue_size, intake ? "once per block" : "immediately", voices, held);
    std::printf("  audio calls %zu (%.2f ms each): slowest %.1f ms = %.0f %%, late %zu (during the burst %zu); synth: slowest %.1f ms, slow %llu\n",
                call_ms.size(), period_s * 1000, worst, 100.0 * worst / (period_s * 1000), late, late_burst, x.max_render_us / 1000.0,
                (unsigned long long)x.slow_buffers);
    std::printf("  MIDI hand-over: longest %.1f ms, total %.0f ms; mixing total %.0f ms; most overdue waiting %u; blocks cut at the time limit %llu\n", x.max_drain_us / 1000.0,
                x.drain_us / 1000.0, x.eas_us / 1000.0, x.queue_peak, (unsigned long long)x.handover_cut_blocks);
    std::printf("  drops: event buffer newest %llu, oldest %llu; synth queue full %llu, oldest %llu, too late %llu; rendered %llu bytes (%llu messages)\n",
                (unsigned long long)x.evbuf.dropped, (unsigned long long)x.evbuf.dropped_oldest,
                (unsigned long long)x.queue_drops[SynthStats::kDropFull][SynthStats::kAll], (unsigned long long)x.queue_drops[SynthStats::kDropOldest][SynthStats::kAll],
                (unsigned long long)x.queue_drops[SynthStats::kDropLate][SynthStats::kAll], (unsigned long long)x.bytes_rendered,
                (unsigned long long)(x.bytes_rendered / 3));
    std::printf("  lag: worst message late at Sonivox %.0f ms, late messages %llu; sender behind the song at most %.0f ms; sending ended %.2f s, "
                "everything played %.2f s (song %.0f s); holds %llu, peak voices %u\n",
                x.late_max_us / 1000.0, (unsigned long long)x.late_events, sender_lag_max * 1000, sent_s, drained_s, seconds,
                (unsigned long long)x.ev_synth_holds, x.peak_voices);
    std::printf("  sound: calls ready after their slot (gaps with a one-call device buffer) %zu, at most %.1f ms behind; Wait time limit %s; render wait %s (holds %llu, held %.0f ms)\n",
                gap_calls, gap_max_ms, wait_limit ? "ON (test switch)" : "off", render_wait ? "ON" : "off", (unsigned long long)x.rw_holds, x.rw_held_us / 1000.0);
    target.close();
    return 0;
}

// render wait (the user's requests) measured in real time on a phone, on generated songs (never a user
// file). Song 1: a decaying sound (piano), a chord of `chord` notes every 100 ms, each note held 400 ms. Song 2: a sustained sound
// (church organ, 8 channels), a chord of `chord` notes every 250 ms, each note let go after 200 ms but the sustain pedal is held
// for 2 s at a time (so the notes sounding can cost too much on their own: sub-toggle B's case). A sender plays the song like the
// player in Wait: a song clock on the wall clock, every message sent when due, one message per write, catching up as fast as it
// may when behind. The audio thread as in `burst` (128 frames per 5.8 ms). Every 10 ms the song position is sampled (the wall
// clock while on time, the place of the message being sent while behind).
//   p15-measure voices <song 1|2> <seconds> <render wait 0|1> [A 0|1] [B 0|1|2] [target %] [Wait time limit 0|1] [voices] [chord]
int run_voices(int song, double seconds, int rw, int offs, int stuck, int target_pc, int wait_limit, int voices, int chord)
{
    struct Ev { int64_t us; uint8_t b[3]; uint8_t n; bool chord_start; };
    std::vector<Ev> ev;
    if (song == 1) {
        for (int64_t t = 0; t < static_cast<int64_t>(seconds * 1e6); t += 100000) {
            const int base = 30 + static_cast<int>((t / 100000) % 12);
            for (int k = 0; k < chord; ++k) ev.push_back({t, {static_cast<uint8_t>(0x90 | (k % 8)), static_cast<uint8_t>(base + k % 64), 90}, 3, k == 0});
            for (int k = 0; k < chord; ++k) ev.push_back({t + 400000, {static_cast<uint8_t>(0x80 | (k % 8)), static_cast<uint8_t>(base + k % 64), 0}, 3, false});
        }
    } else {
        for (int64_t seg = 0; seg < static_cast<int64_t>(seconds * 1e6); seg += 2000000) {
            for (int c = 0; c < 8; ++c) ev.push_back({seg, {static_cast<uint8_t>(0xB0 | c), 64, 127}, 3, false});
            for (int64_t t = seg; t < seg + 2000000 && t < static_cast<int64_t>(seconds * 1e6); t += 250000) {
                const int base = 36 + static_cast<int>((t / 250000) % 7) * 3;
                for (int k = 0; k < chord; ++k) ev.push_back({t, {static_cast<uint8_t>(0x90 | (k % 8)), static_cast<uint8_t>(base + k % 56), 80}, 3, k == 0});
                for (int k = 0; k < chord; ++k) ev.push_back({t + 200000, {static_cast<uint8_t>(0x80 | (k % 8)), static_cast<uint8_t>(base + k % 56), 0}, 3, false});
            }
            for (int c = 0; c < 8; ++c) ev.push_back({seg + 1990000, {static_cast<uint8_t>(0xB0 | c), 64, 0}, 3, false});
        }
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) { return a.us < b.us; });
    std::unique_ptr<BenchSink> s(new BenchSink());
    BenchSink* sink = s.get();
    midibn::android::SonivoxRouteTarget target(std::move(s), 65536);
    SynthSettings& st = target.synth().settings();
    st.set_evbuf_size(4096);
    st.set_evbuf_when_full(1);   // Wait
    st.set_voice_limit(voices);
    target.synth().set_overload_governor(true);   // as the player: "Keep up under heavy load" on (the default); its sheds are counted
    std::string error;
    if (!target.open(0, error)) { std::printf("open failed: %s\n", error.c_str()); return 1; }
    if (wait_limit) target.synth().set_wait_time_limit_for_test(true);
    if (rw) target.synth().set_render_wait_for_test(true, offs != 0, stuck, target_pc);
    // The program change goes first (before the clock starts).
    for (int c = 0; c < 8; ++c) { const uint8_t pc[2] = {static_cast<uint8_t>(0xC0 | c), static_cast<uint8_t>(song == 1 ? 0 : 19)}; target.write(pc, 2, error); }
    using clk = std::chrono::steady_clock;
    const int frames = SonivoxSynth::kBlockFrames;
    const double period_s = static_cast<double>(frames) / SonivoxSynth::kSampleRate;
    std::atomic<bool> stop{false};
    std::vector<double> call_ms;
    call_ms.reserve(static_cast<size_t>((seconds + 90) / period_s) + 16);
    size_t gap_calls = 0;
    double gap_max_ms = 0;
    const clk::time_point t0 = clk::now() + std::chrono::milliseconds(100);
    std::thread pump([&] {
        std::vector<int16_t> buf(frames * 2);
        uint64_t k = 0;
        while (!stop.load()) {
            const clk::time_point due = t0 + std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(k * period_s));
            if (clk::now() < due) std::this_thread::sleep_until(due);
            const clk::time_point a = clk::now();
            if (sink->render) sink->render(buf.data(), frames);
            const clk::time_point b = clk::now();
            call_ms.push_back(std::chrono::duration<double, std::milli>(b - a).count());
            const double behind_ms = std::chrono::duration<double, std::milli>(b - due).count() - period_s * 1000;
            if (behind_ms > 0) { ++gap_calls; gap_max_ms = std::max(gap_max_ms, behind_ms); }
            ++k;
        }
    });
    // The song position, sampled every 10 ms: next_us = the place of the message the sender is on (INT64_MAX when done).
    std::atomic<int64_t> next_us{0};
    std::atomic<bool> sending{true};
    std::vector<double> pos_ms;   // one sample per 10 ms of wall clock
    uint32_t peak_voices_seen = 0;
    std::thread monitor([&] {
        std::this_thread::sleep_until(t0);
        for (int i = 0; sending.load(); ++i) {
            std::this_thread::sleep_until(t0 + std::chrono::milliseconds(10 * i));
            const double now_ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
            pos_ms.push_back(std::min(now_ms, next_us.load() / 1000.0));
        }
    });
    std::vector<double> chord_spread_ms;
    double chord_first = 0;
    size_t chord_left = 0;
    uint64_t sent_bytes = 0;
    std::this_thread::sleep_until(t0);
    for (size_t i = 0; i < ev.size(); ++i) {
        next_us.store(ev[i].us);
        const clk::time_point due = t0 + std::chrono::microseconds(ev[i].us);
        if (clk::now() < due) std::this_thread::sleep_until(due);
        target.write(ev[i].b, ev[i].n, error);
        sent_bytes += ev[i].n;
        const double done_ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
        if (ev[i].chord_start) { chord_first = done_ms; chord_left = static_cast<size_t>(chord) - 1; }
        else if (chord_left > 0 && (ev[i].b[0] & 0xF0) == 0x90 && --chord_left == 0) chord_spread_ms.push_back(done_ms - chord_first);
        if ((i & 63) == 0) peak_voices_seen = std::max(peak_voices_seen, target.synth().stats().voices);
    }
    const double sent_s = std::chrono::duration<double>(clk::now() - t0).count();
    next_us.store(INT64_MAX);
    sending.store(false);
    monitor.join();
    double drained_s = -1;
    for (int i = 0; i < 6000; ++i) {
        const SynthStats x = target.synth().stats();
        if (x.queue_pending == 0 && x.evbuf.fill == 0 && x.bytes_rendered >= sent_bytes + 16) { drained_s = std::chrono::duration<double>(clk::now() - t0).count(); break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    // Stuck notes: once the song is over and everything is played, no voice may be left after the release tails (3 s at most).
    // counted from the moment the last message reached Sonivox (drained above; "played" in the report), not from the
    // song's planned end, so a song that fell behind is not mistaken for stuck notes. Sampled 3 s and 10 s after that moment.
    const clk::time_point drained_at = clk::now();
    uint32_t left_voices = 0, left_voices_10 = 0;
    for (int i = 0; i < 300; ++i) { left_voices = target.synth().stats().voices; if (left_voices == 0) break; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    if (left_voices > 0) {
        std::this_thread::sleep_until(drained_at + std::chrono::seconds(10));
        left_voices_10 = target.synth().stats().voices;
    }
    stop.store(true);
    pump.join();
    const SynthStats x = target.synth().stats();
    size_t late = 0;
    double worst = 0;
    for (double c : call_ms) { worst = std::max(worst, c); if (c > period_s * 1000) ++late; }
    // Lag and smoothness from the position samples (song speed per 100 ms window = song time advanced / 100 ms).
    double lag_max = 0, lag_end = 0;
    for (size_t i = 0; i < pos_ms.size(); ++i) { const double lag = 10.0 * static_cast<double>(i) - pos_ms[i]; lag_max = std::max(lag_max, lag); lag_end = lag; }
    std::vector<double> speed;
    for (size_t i = 10; i < pos_ms.size(); i += 10) speed.push_back((pos_ms[i] - pos_ms[i - 10]) / 100.0);
    double mean = 0, var = 0;
    size_t near_stops = 0;
    for (double v : speed) { mean += v; if (v < 0.2) ++near_stops; }
    if (!speed.empty()) mean /= static_cast<double>(speed.size());
    for (double v : speed) var += (v - mean) * (v - mean);
    const double sd = speed.empty() ? 0 : std::sqrt(var / static_cast<double>(speed.size()));
    std::sort(chord_spread_ms.begin(), chord_spread_ms.end());
    const double spread_med = chord_spread_ms.empty() ? 0 : chord_spread_ms[chord_spread_ms.size() / 2];
    const double spread_max = chord_spread_ms.empty() ? 0 : chord_spread_ms.back();
    static const char* const kB[3] = {"continue", "keep waiting", "wait while it helps"};
    std::printf("voices song %d (%s, chord %d) %.0f s, voice limit %d, render wait %s", song, song == 1 ? "piano" : "organ + pedal", chord, seconds, voices,
                rw ? "ON" : "off");
    if (rw) std::printf(" (A %s, B %s, target %d %%)", offs ? "on" : "off", kB[stuck < 0 || stuck > 2 ? 2 : stuck], target_pc);
    std::printf(", Wait time limit %s\n", wait_limit ? "ON" : "off");
    std::printf("  audio calls %zu: late %zu, slowest %.0f %%; ready after their slot %zu, longest gap %.1f ms; peak voices %u (sampled %u), voices shed %llu "
                "(relief active in %llu calls); time per call: all %.0f %%, mixing %.0f %%, hand-over %.0f %% (longest hand-over %.1f ms)\n",
                call_ms.size(), late, 100.0 * worst / (period_s * 1000), gap_calls, gap_max_ms, x.peak_voices, peak_voices_seen,
                (unsigned long long)x.voices_shed, (unsigned long long)x.governor_buffers,
                x.render_calls ? 100.0 * x.render_us / (x.render_calls * period_s * 1e6) : 0.0,
                x.render_calls ? 100.0 * x.eas_us / (x.render_calls * period_s * 1e6) : 0.0,
                x.render_calls ? 100.0 * x.drain_us / (x.render_calls * period_s * 1e6) : 0.0, x.max_drain_us / 1000.0);
    std::printf("  song: sending ended %.2f s, played %.2f s (song %.0f s); lag max %.0f ms, at the end %.0f ms; speed per 100 ms: mean %.2f, spread (sd) %.2f, "
                "near stops %zu of %zu; chord spread median %.1f ms, max %.1f ms\n",
                sent_s, drained_s, seconds, lag_max, lag_end, mean, sd, near_stops, speed.size(), spread_med, spread_max);
    const uint64_t lost = x.evbuf.refused() + x.queue_dropped() + x.no_output_drops;
    std::printf("  messages: sent %llu bytes, rendered %llu (incl. 16 program bytes), lost %llu, late %llu; voices left after the end %u; "
                "render wait holds %llu, held %.0f ms, longest %.0f ms, gave up %llu, continued %llu\n",
                (unsigned long long)sent_bytes, (unsigned long long)x.bytes_rendered, (unsigned long long)lost, (unsigned long long)x.late_events, left_voices,
                (unsigned long long)x.rw_holds, x.rw_held_us / 1000.0, x.rw_longest_us / 1000.0, (unsigned long long)x.rw_gave_up,
                (unsigned long long)x.rw_continued);
    std::printf("  stuck check (from the last message handed to Sonivox): voices after 3 s %u, after 10 s %u; note-offs that waited for "
                "their note to start and found the pedal down %lu\n", left_voices, left_voices_10,
                static_cast<unsigned long>(MIDIBN_PedalDeferredNoteOffs(static_cast<EAS_DATA_HANDLE>(target.synth().eas_for_test()))));
    target.close();
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && std::strcmp(argv[1], "voices") == 0) {
        auto arg = [&](int i, int d) { return argc > i ? std::atoi(argv[i]) : d; };
        return run_voices(arg(2, 1), argc > 3 ? std::atof(argv[3]) : 20, arg(4, 1), arg(5, 1), arg(6, 2), arg(7, 70), arg(8, 0), arg(9, 1000), arg(10, 64));
    }
    if (argc > 1 && std::strcmp(argv[1], "burst") == 0) {
        auto arg = [&](int i, double d) { return argc > i ? std::atof(argv[i]) : d; };
        return run_burst(arg(2, 250000), arg(3, 10), static_cast<int>(arg(4, 2)), static_cast<int>(arg(5, 6000)), static_cast<int>(arg(6, 0)),
                         static_cast<int>(arg(7, 1000)), static_cast<int>(arg(8, 2000)), static_cast<int>(arg(9, 0)), static_cast<int>(arg(10, 0)));
    }
    if (argc > 1 && std::strcmp(argv[1], "pushrate") == 0)
        return run_pushrate(argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1000000, argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 256, argc > 4 ? std::atoi(argv[4]) : 2);
    midibn::android::SynthSettings::same_thread_default() = true;   // deterministic: no event thread between a push and the next render
    std::string mode = argc > 1 ? argv[1] : "limiter", out, label = "strings-chord";
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--label") == 0 && i + 1 < argc) label = argv[++i];
        else out = argv[i];
    }
    if (mode == "limiter") return run_limiter(out);
    if (mode == "click") return run_click(out, label);
    std::printf("usage: p15-measure limiter|click [out-folder] [--label before|after]\n");
    return 1;
}
