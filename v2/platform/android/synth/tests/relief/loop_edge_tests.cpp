// Sonivox and recordings at the edges of a soundfont: loops that end on the file's last frame, loops that start on a recording's first frame, the largest
// recording, a DLS file whose loops stand only in its regions, recordings without sound, sample headers out of order. Every sound is compared sample by sample with
// the same tone kept away from the edge.      midibn-loop-edge-tests      (a made-up clock; nothing is played, no file is needed)
// Exit code 0 = passed, 1 = a check failed, 2 = could not run (RESULT: ERROR).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include "sonivox_synth.h"
#include "sf2_to_dls.h"

typedef std::vector<uint8_t> Bytes;
typedef std::vector<int16_t> Pcm;
static int g_checks = 0, g_failures = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_failures; std::printf("  FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static void p16(Bytes& b, unsigned v) { b.push_back(v & 255); b.push_back((v >> 8) & 255); }
static void p32(Bytes& b, uint32_t v) { p16(b, v & 65535); p16(b, v >> 16); }
static void add(Bytes& b, const Bytes& a) { b.insert(b.end(), a.begin(), a.end()); }
static Bytes chunk(const char* id, const Bytes& body) { Bytes b(id, id + 4); p32(b, static_cast<uint32_t>(body.size())); add(b, body); if (body.size() & 1) b.push_back(0); return b; }
static Bytes list(const char* type, const Bytes& body, const char* id = "LIST") { Bytes t(type, type + 4); add(t, body); return chunk(id, t); }

static const int P = 96;   // frames of one period: 500 Hz at 48,000 Hz
static int16_t tone(int i) { return static_cast<int16_t>(std::lround(12000 * std::sin(2 * 3.14159265358979 * i / P))); }
static Pcm tones(int n) { Pcm x; for (int i = 0; i < n; ++i) x.push_back(tone(i)); return x; }

struct Sample { uint32_t start, end, ls, le; };
struct Zone { int sample, mode, pan; int le_offset; };
// One preset (program 0, 1, ...) for each list of zones.
static Bytes sf2(const Pcm& x, const std::vector<Sample>& samples, const std::vector<std::vector<Zone>>& presets)
{
    Bytes smpl, phdr, pbag, pgen, inst, ibag, igen, shdr, info, z10(10, 0);
    smpl.resize(x.size() * 2); for (size_t i = 0; i < x.size(); ++i) { smpl[2 * i] = x[i] & 255; smpl[2 * i + 1] = (x[i] >> 8) & 255; }
    unsigned gens = 0, bags = 0;
    for (size_t p = 0; p <= presets.size(); ++p) {
        Bytes name(20, 0); name[0] = 'a';
        add(phdr, name); p16(phdr, static_cast<unsigned>(p)); p16(phdr, 0); p16(phdr, static_cast<unsigned>(p)); p32(phdr, 0); p32(phdr, 0); p32(phdr, 0);
        p16(pbag, static_cast<unsigned>(p)); p16(pbag, 0);
        add(inst, name); p16(inst, bags);
        if (p == presets.size()) break;
        p16(pgen, 41); p16(pgen, static_cast<unsigned>(p));
        for (const Zone& z : presets[p]) {
            p16(ibag, gens); p16(ibag, 0); ++bags;
            p16(igen, 17); p16(igen, static_cast<uint16_t>(z.pan)); p16(igen, 3); p16(igen, static_cast<uint16_t>(z.le_offset));
            p16(igen, 54); p16(igen, z.mode); p16(igen, 53); p16(igen, z.sample); gens += 4;
        }
    }
    p16(ibag, gens); p16(ibag, 0); p32(igen, 0); p32(pgen, 0);
    for (size_t s = 0; s <= samples.size(); ++s) {
        const Sample v = s < samples.size() ? samples[s] : Sample{0, 0, 0, 0};
        add(shdr, Bytes(20, 'b')); p32(shdr, v.start); p32(shdr, v.end); p32(shdr, v.ls); p32(shdr, v.le); p32(shdr, 48000); shdr.push_back(60); shdr.push_back(0); p16(shdr, 0); p16(shdr, 1);
    }
    Bytes pdta;
    add(pdta, chunk("phdr", phdr)); add(pdta, chunk("pbag", pbag)); add(pdta, chunk("pmod", z10)); add(pdta, chunk("pgen", pgen)); add(pdta, chunk("inst", inst));
    add(pdta, chunk("ibag", ibag)); add(pdta, chunk("imod", z10)); add(pdta, chunk("igen", igen)); add(pdta, chunk("shdr", shdr));
    Bytes body = list("sdta", chunk("smpl", smpl)); add(body, list("pdta", pdta));
    return list("sfbk", body, "RIFF");
}

static Bytes wsmp(int ls, int len) { Bytes t; p32(t, 20); p16(t, 60); p16(t, 0); p32(t, 0); p32(t, 0); p32(t, len ? 1 : 0); if (len) { p32(t, 16); p32(t, 0); p32(t, ls); p32(t, len); } return chunk("wsmp", t); }
struct DlsWave { Pcm x; int ls, len; int rls, rlen; int release = 0; };   // release: timecents, 0 = the file says nothing
//   // the wave's own loop, and its region's (length 0 = none; region length -1 = the region says nothing)
static Bytes dls(const std::vector<DlsWave>& waves)      // program n plays wave n
{
    Bytes t, body, ins, pool, cues; const unsigned n = static_cast<unsigned>(waves.size());
    p32(t, n); add(body, chunk("colh", t));
    p32(cues, 8); p32(cues, n);
    for (unsigned i = 0; i < n; ++i) {
        const DlsWave& w = waves[i]; Bytes one, rgn;
        t.clear(); p32(t, 1); p32(t, 0); p32(t, i); add(one, chunk("insh", t));
        t.clear(); p16(t, 0); p16(t, 127); p16(t, 0); p16(t, 127); p16(t, 0); p16(t, 0); add(rgn, chunk("rgnh", t));
        if (w.rlen >= 0) add(rgn, wsmp(w.rls, w.rlen));
        t.clear(); p16(t, 0); p16(t, 0); p32(t, 1); p32(t, i); add(rgn, chunk("wlnk", t));
        add(one, list("lrgn", list("rgn ", rgn)));
        if (w.release) {   // the instrument's articulation: volume release (0x209) and modulation release (0x30D)
            t.clear(); p32(t, 8); p32(t, 2);
            for (const unsigned what : {0x209u, 0x30Du}) { p16(t, 0); p16(t, 0); p16(t, what); p16(t, 0); p32(t, static_cast<uint32_t>(w.release) * 65536u); }
            add(one, list("lar2", chunk("art2", t)));
        } add(ins, list("ins ", one));
        p32(cues, static_cast<uint32_t>(pool.size()));
        Bytes wave; t.clear(); p16(t, 1); p16(t, 1); p32(t, 48000); p32(t, 96000); p16(t, 2); p16(t, 16); add(wave, chunk("fmt ", t)); add(wave, wsmp(w.ls, w.len));
        t.clear(); for (int16_t v : w.x) p16(t, static_cast<uint16_t>(v)); add(wave, chunk("data", t)); add(pool, list("wave", wave));
    }
    add(body, list("lins", ins)); add(body, chunk("ptbl", cues)); add(body, list("wvpl", pool));
    return list("DLS ", body, "RIFF");
}

// What a held key sounds like for `blocks` blocks of 128 frames; empty = the soundfont did not load.
static Pcm play(const Bytes& font, bool is_sf2, int program, int blocks = 200)
{
    std::unique_ptr<midibn::android::SonivoxSynth> s(new midibn::android::SonivoxSynth); uint64_t clock = 1000000; std::string error;
    s->set_time_source([&clock] { return clock; });
    s->settings().set_evbuf_intake(1); s->settings().set_mono(0); s->settings().set_rate16k(0);
    if (!s->init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    const bool ok = is_sf2 ? s->settings().dls.load_sf2(midibn::sf2::memory_source(font.data(), font.size()), font.size(), "t.sf2", error, 0)
                           : s->settings().dls.load_memory(font.data(), font.size(), "t.dls", error);
    if (!ok) { std::printf("  not loaded: %s\n", error.c_str()); return Pcm(); }
    Pcm out; int16_t buf[256];
    auto block = [&](bool keep) { s->render(buf, 128); clock += 5805; if (keep) out.insert(out.end(), buf, buf + 256); };
    for (int i = 0; i < 4; ++i) block(false);
    const uint8_t dry[] = {0xB0, 91, 0}, pc[] = {0xC0, static_cast<uint8_t>(program)}, on[] = {0x90, 60, 110};
    s->push(dry, 3); s->push(pc, 2); block(false); s->push(on, 3);
    for (int i = 0; i < blocks; ++i) block(true);
    return out;
}
// seconds from the key's release until its voice has ended; -1: it had not ended after `most` seconds, -2: not loaded.
static double seconds_to_end(const Bytes& font, double most, int rate16k)
{
    std::unique_ptr<midibn::android::SonivoxSynth> s(new midibn::android::SonivoxSynth); uint64_t clock = 1000000; std::string error;
    s->set_time_source([&clock] { return clock; });
    s->settings().set_evbuf_intake(1); s->settings().set_mono(0); s->settings().set_rate16k(rate16k);
    if (!s->init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    if (!s->settings().dls.load_memory(font.data(), font.size(), "t.dls", error)) { std::printf("  not loaded: %s\n", error.c_str()); return -2; }
    int16_t buf[256]; const double block = 128.0 / s->sample_rate();
    const auto run = [&](int n) { for (int i = 0; i < n; ++i) { s->render(buf, 128); clock += static_cast<uint64_t>(block * 1e6); } };
    const uint8_t on[] = {0x90, 60, 110}, off[] = {0x80, 60, 0};
    run(4); s->push(on, 3); run(40);
    if (s->stats().voices != 1) { std::printf("  the note did not sound\n"); return -2; }
    s->push(off, 3); run(4);
    for (double t = 0; t < most; t += 16 * block) { if (s->stats().voices == 0) return t; run(16); }
    return -1;
}
static bool sounds(const Pcm& p, size_t last_blocks) { for (size_t i = p.size() - std::min(p.size(), last_blocks * 256); i < p.size(); ++i) if (std::abs(p[i]) > 200) return true; return false; }
static bool same(const char* what, const Pcm& a, const Pcm& b)
{
    size_t bad = 0; int most = 0;
    if (a.size() == b.size()) for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) { ++bad; most = std::max(most, std::abs(a[i] - b[i])); }
    std::printf("  %s: %s, %zu of %zu samples differ, most %d\n", what, a.empty() ? "no sound to compare" : "compared", a.size() == b.size() ? bad : a.size(), a.size(), most);
    return !a.empty() && a.size() == b.size() && bad == 0;
}

int main(int argc, char**)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 1) { std::printf("RESULT: ERROR usage: midibn-loop-edge-tests\n"); return 2; }
    const uint32_t N = 10 * P; const Pcm x = tones(N); Pcm zeros = x; zeros.resize(N + 46, 0);
    std::printf("SF2: a loop that ends on the file's last frame\n");
    const std::vector<Sample> one = {{0, N, P, N}};
    const Pcm control = play(sf2(zeros, one, {{{0, 1, 0, 0}}}), true, 0);
    CHECK(sounds(control, 20));
    for (int mode : {1, 3}) { const Pcm got = play(sf2(x, one, {{{0, mode, 0, 0}}}), true, 0); CHECK(sounds(got, 20)); CHECK(same(mode == 1 ? "loop mode 1" : "loop mode 3", control, got)); }
    CHECK(!sounds(play(sf2(x, one, {{{0, 0, 0, 0}}}), true, 0), 20));   // without a loop it ends
    {   // a stereo pair, the right side last in the file; and two sounds that share one recording with loops of different length
        Pcm y = x; y.insert(y.end(), 46, 0); y.insert(y.end(), x.begin(), x.end()); Pcm yz = y; yz.resize(y.size() + 46, 0);
        const std::vector<Sample> pair = {{0, N, P, N}, {N + 46, 2 * N + 46, N + 46 + P, 2 * N + 46}};
        const std::vector<std::vector<Zone>> z = {{{0, 1, -500, 0}, {1, 1, 500, 0}}};
        CHECK(same("a stereo pair", play(sf2(yz, pair, z), true, 0), play(sf2(y, pair, z), true, 0)));
        Pcm fade = x; for (uint32_t i = N / 2; i < N; ++i) fade[i] = static_cast<int16_t>(fade[i] / 3);
        const std::vector<Zone> whole = {{0, 1, 0, 0}}, half = {{0, 1, 0, -static_cast<int>(N) / 2}}; const Bytes both = sf2(fade, one, {whole, half});
        CHECK(same("a shared recording, long loop", play(sf2(fade, one, {whole}), true, 0), play(both, true, 0)));
        CHECK(same("a shared recording, short loop", play(sf2(fade, one, {half}), true, 0), play(both, true, 1)));
    }
    std::printf("SF2: the largest recording (16 MB) with a loop at its end\n");
    {
        const Pcm want = play(sf2(zeros, one, {{{0, 1, 0, 0}}}), true, 0, 40);
        const uint32_t M = midibn::sf2::kMaxWaveBytes / 2; Pcm big = x; big.resize(N + M); for (uint32_t i = 0; i < M; ++i) big[N + i] = x[i % N];
        const std::vector<Sample> s = {{0, N - 1, P, N - P}, {N, N + M, N + M - N, N + M}};
        for (int after : {0, 46}) {
            big.resize(N + M + after, 0); const Bytes f = sf2(big, s, {{{0, 1, 0, 0}}, {{1, 1, 0, 0}}});
            std::printf("  %d frames after it\n", after); for (int p = 0; p < 2; ++p) CHECK(same(p ? "the largest" : "the one beside it", want, play(f, true, p, 40)));
        }
    }
    std::printf("A loop that starts on the recording's first frame, after a recording that ends loud\n");
    {
        Pcm y(200, 30000); const uint32_t a = 200; const Pcm t = tones(N + P); y.insert(y.end(), t.begin(), t.end()); y.resize(y.size() + 46, 0);
        auto font = [&](uint32_t ls) { return sf2(y, {{0, a, 0, 0}, {a, a + N + P, a + ls, a + ls + N}}, {{{0, 0, 0, 0}}, {{1, 1, 0, 0}}}); };
        CHECK(same("SF2", play(font(P), true, 1), play(font(0), true, 1)));
        const Pcm loud(200, 30000); auto bank = [&](int ls, int rls, int rlen) { return dls({{loud, 0, 0, 0, -1}, {t, ls, static_cast<int>(N), rls, rlen}}); };
        CHECK(same("DLS, the wave's loop", play(bank(P, 0, -1), false, 1), play(bank(0, 0, -1), false, 1)));
        CHECK(same("DLS, the region's loop", play(bank(P, 0, -1), false, 1), play(bank(P, 0, N), false, 1)));
    }
    std::printf("DLS: the loop stands only in the region and ends with the data\n");
    {
        const Pcm want = play(dls({{x, P, static_cast<int>(N) - P, 0, -1}}), false, 0); CHECK(sounds(want, 20));
        for (int ls : {P, 0}) CHECK(same(ls ? "from the second period" : "the whole recording", want, play(dls({{x, 0, 0, ls, static_cast<int>(N) - ls}}), false, 0)));
        CHECK(play(dls({{x, 0, 0, P, static_cast<int>(N) - P + 1}}), false, 0).empty());   // one frame past the data: refused, as before
    }
    std::printf("Recordings without sound, sample headers out of order\n");
    {
        Pcm y = zeros; y.insert(y.end(), zeros.begin(), zeros.end()); const uint32_t b = N + 46;
        const std::vector<Sample> s = {{b, b + N, b + P, b + N}, {5, 5, 5, 5}, {300, 100, 300, 100}, {0, N, P, N}, {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}};
        const std::vector<std::vector<Zone>> z = {{{0, 1, 0, 0}}, {{1, 1, 0, 0}, {3, 1, 0, 0}}, {{2, 1, 0, 0}, {4, 1, 0, 0}, {0, 1, 0, 0}}};
        for (int p = 0; p < 3; ++p) CHECK(same("SF2", control, play(sf2(y, s, z), true, p)));
        const Bytes d = dls({{Pcm(), 0, 0, 0, -1}, {x, P, static_cast<int>(N) - P, 0, -1}, {Pcm(1, 30000), 0, 0, 0, -1}});
        const Pcm none = play(d, false, 0); CHECK(!none.empty() && !sounds(none, 200)); const Pcm last = play(d, false, 2); CHECK(!last.empty() && !sounds(last, 100));
        CHECK(same("DLS", play(dls({{x, P, static_cast<int>(N) - P, 0, -1}}), false, 0), play(d, false, 1)));
    }
    std::printf("DLS: a very long release still ends the note\n");
    for (const int r16 : {0, 1}) for (const int cents : {1200, 7200, 9400, 12000}) {   // 2, 64, 228 and 1024 s
        const double asked = std::pow(2.0, cents / 1200.0), t = seconds_to_end(dls({{x, P, static_cast<int>(N) - P, 0, -1, cents}}), 1500, r16);
        std::printf("  %s, release %.0f s: ended after %.1f s\n", r16 ? "16,000 Hz" : "22,050 Hz", asked, t);
        CHECK(t > (cents > 9000 ? 60 : 0.3 * asked) && t < 2 * asked);   // the longest ones end at the smallest step
    }
    std::printf("RESULT: %s (%d checks, %d failed)\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
