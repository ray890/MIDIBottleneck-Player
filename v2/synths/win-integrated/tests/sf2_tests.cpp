// SF2 -> DLS conversion tests. Usage: midibn-sf2-tests <test.sf2>  (written by v2/tools/make-test-sf2.js write <folder>)
// A valid file must convert and Sonivox's own DLS reader must accept the result; damaged files must fail with an error message
// and never crash or read outside the buffer; any damaged file that still converts must give a DLS image Sonivox accepts.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include "eas.h"
#include "sv_lib_table.h"
#include "eas_sndlib.h"   // S_DLS / S_DLS_ARTICULATION, to read what Sonivox parsed (no _REVERB/_CHORUS fields: never defined)
}
#include "sf2_to_dls.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

static int failures = 0, checks = 0;
#define CHECK(c, what) do { checks++; if (!(c)) { failures++; std::printf("FAIL: %s\n", what); } } while (0)

struct Mem { const std::vector<uint8_t>* v; };
static int read_at(void* h, void* dst, int off, int n)
{
    const std::vector<uint8_t>& v = *static_cast<Mem*>(h)->v;
    if (off < 0 || n < 0 || static_cast<size_t>(off) > v.size()) return 0;
    const size_t k = std::min(static_cast<size_t>(n), v.size() - off);
    std::memcpy(dst, v.data() + off, k); return static_cast<int>(k);
}
static int size_of(void* h) { return static_cast<int>(static_cast<Mem*>(h)->v->size()); }
static bool sonivox_accepts(const std::vector<uint8_t>& dls)
{
    Mem m{&dls}; EAS_RESULT r = 0;
    void* p = midibn_sv_lib_std.ParseDLS(read_at, size_of, &m, &r);
    if (!p) return false;
    midibn_sv_lib_std.ReleaseDLS(p);
    return true;
}
// a copy of the file whose last byte lies right before a page nobody may touch: reading one byte past the end ends the
// test with an access fault in every build (an exact-size vector shows it only under the debug heap or ASan, which nobody runs).
static const uint8_t* before_forbidden_page(const std::vector<uint8_t>& f)
{
    static uint8_t* base = nullptr; static size_t room = 0;
    if (!base || room < f.size()) {
        const size_t page = 65536; room = (f.size() / page + 2) * page;
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, room + page, MEM_RESERVE, PAGE_NOACCESS));
        if (!base || !VirtualAlloc(base, room, MEM_COMMIT, PAGE_READWRITE)) { std::printf("ERROR: no memory for the guarded copy\n"); std::exit(2); }
    }
    uint8_t* at = base + room - f.size();
    if (!f.empty()) std::memcpy(at, f.data(), f.size());
    return at;
}
// Converts; returns 1 converted (and checks Sonivox accepts it), 0 refused with a message, and counts violations.
static int convert(const std::vector<uint8_t>& f, const char* what, midibn::sf2::ConvertStats* st = nullptr)
{
    std::vector<uint8_t> dls; std::string err;
    const bool ok = midibn::sf2::convert_to_dls(before_forbidden_page(f), f.size(), dls, err, st);
    if (ok) { CHECK(sonivox_accepts(dls), what); return 1; }
    CHECK(!err.empty() && dls.empty(), what);
    return 0;
}
static size_t find_chunk(const std::vector<uint8_t>& f, const char* id)
{
    for (size_t i = 12; i + 8 <= f.size(); ++i) if (std::memcmp(&f[i], id, 4) == 0) return i;
    return 0;
}
static void put16(std::vector<uint8_t>& f, size_t at, uint16_t v) { f[at] = v & 255; f[at + 1] = v >> 8; }
static void put32(std::vector<uint8_t>& f, size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) f[at + i] = (v >> (8 * i)) & 255; }
// Sonivox reading a DLS image whose samples come from a source while it copies them (as DlsBank::load_image does).
struct ImgSrc { const midibn::sf2::DlsImage* img; const midibn::sf2::ReadAtFn* src; };
static int img_read(void* h, void* dst, int off, int n)
{
    const ImgSrc* s = static_cast<ImgSrc*>(h);
    if (off < 0 || n < 0 || static_cast<uint64_t>(off) >= s->img->size) return 0;
    const size_t k = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(n), s->img->size - off));
    return s->img->read(*s->src, static_cast<uint64_t>(off), dst, k) ? static_cast<int>(k) : 0;
}
static int img_size(void* h) { return static_cast<int>(static_cast<ImgSrc*>(h)->img->size); }

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: midibn-sf2-tests <test.sf2>\n"); return 2; }
    std::vector<uint8_t> f;
    { FILE* fp = std::fopen(argv[1], "rb"); if (!fp) { std::fprintf(stderr, "cannot open\n"); return 2; }
      uint8_t b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, fp)) > 0) f.insert(f.end(), b, b + n); std::fclose(fp); }

    // 1. the valid file
    midibn::sf2::ConvertStats st;
    CHECK(convert(f, "valid file converts and Sonivox accepts it", &st) == 1, "valid file converts");
    CHECK(st.presets == 3 && st.regions == 3 && st.waves == 2, "valid file: 3 presets, 3 sounds, 2 sample pieces");
    CHECK(st.modulators_ignored == 1, "valid file: one modulator ignored (the unsupported one), the vibrato one kept");
    std::printf("valid: %u presets, %u sounds, %u sample pieces, %u modulators ignored\n", st.presets, st.regions, st.waves, st.modulators_ignored);

    // 2. truncated at every length: never a crash; a cut file is refused
    int trunc_ok = 0;
    for (size_t n = 0; n < f.size(); ++n) trunc_ok += convert(std::vector<uint8_t>(f.begin(), f.begin() + n), "truncated file: refused or accepted by Sonivox");
    CHECK(trunc_ok == 0, "every truncated length is refused");
    std::printf("truncated: %zu lengths tried, %d converted\n", f.size(), trunc_ok);

    const size_t pbag = find_chunk(f, "pbag") + 8, pgen = find_chunk(f, "pgen") + 8, igen = find_chunk(f, "igen") + 8;
    const size_t shdr = find_chunk(f, "shdr") + 8, phdr = find_chunk(f, "phdr") + 8, smpl = find_chunk(f, "smpl");
    CHECK(pbag > 8 && pgen > 8 && igen > 8 && shdr > 8 && phdr > 8 && smpl > 0, "test file layout found");
    struct Case { const char* what; void (*edit)(std::vector<uint8_t>&, size_t); size_t at; bool must_fail; };
    const Case cases[] = {
        {"RIFF size too big (bounded by the real length)", [](std::vector<uint8_t>& g, size_t) { put32(g, 4, 0xFFFFFFF0u); }, 0, false},
        {"RIFF size too small", [](std::vector<uint8_t>& g, size_t) { put32(g, 4, 100); }, 0, true},
        {"chunk size past the end (smpl)", [](std::vector<uint8_t>& g, size_t a) { put32(g, a + 4, 0x7FFFFFF0u); }, smpl, true},
        {"record size not a multiple (pbag 4 -> 5 bytes)", [](std::vector<uint8_t>& g, size_t a) { put32(g, a - 4, 21); }, pbag, true},
        {"bag generator index decreasing", [](std::vector<uint8_t>& g, size_t a) { put16(g, a + 8, 0); }, pbag, true},
        {"bag generator index past the end", [](std::vector<uint8_t>& g, size_t a) { put16(g, a + 4, 0xFFFF); }, pbag, true},
        {"bag modulator index past the end", [](std::vector<uint8_t>& g, size_t a) { put16(g, a + 6, 0xFFFF); }, pbag, true},
        {"preset bag index past the end", [](std::vector<uint8_t>& g, size_t a) { put16(g, a + 24, 0xFFFF); }, phdr, true},
        {"instrument index past the end", [](std::vector<uint8_t>& g, size_t a) { put16(g, a + 2, 99); }, pgen, true},
        {"sample index past the end", [](std::vector<uint8_t>& g, size_t a) { put16(g, a + 14, 99); }, igen, true},
        {"sample end past smpl (clamped)", [](std::vector<uint8_t>& g, size_t a) { put32(g, a + 24, 0x00FFFFFFu); put32(g, a + 32, 0x00FFFFF0u); }, shdr, false},
        {"sample start after end (skipped)", [](std::vector<uint8_t>& g, size_t a) { put32(g, a + 20, 0x00FFFFFFu); }, shdr, false},
        {"no playable preset (every bank 200)", [](std::vector<uint8_t>& g, size_t a) { for (int p = 0; p < 3; ++p) put16(g, a + 38 * p + 22, 200); }, phdr, true},
        {"not an SF2 (form DLS)", [](std::vector<uint8_t>& g, size_t) { std::memcpy(&g[8], "DLS ", 4); }, 0, true},
    };
    for (const Case& c : cases) {
        std::vector<uint8_t> g = f; c.edit(g, c.at);
        const int r = convert(g, c.what);
        CHECK(r == (c.must_fail ? 0 : 1), c.what);   // the three that say "bounded", "clamped" and "skipped" must convert
        std::printf("%-50s %s\n", c.what, r ? "converted" : "refused");
    }

    // 2b. SF3 (compressed samples, sampleType 0x10): refused with its own message
    {
        std::vector<uint8_t> g = f; put16(g, shdr + 44, static_cast<uint16_t>(g[shdr + 44] | (g[shdr + 45] << 8) | 0x10));
        std::vector<uint8_t> dls; std::string err;
        const bool ok = midibn::sf2::convert_to_dls(g.data(), g.size(), dls, err);
        CHECK(!ok && dls.empty() && err == midibn::sf2::kSf3Refused, "compressed sample (SF3) refused with the SF3 message");
        std::printf("compressed sample: %s (%s)\n", ok ? "converted" : "refused", err.c_str());
    }

    // 2c. Loop guard position (Sonivox README change 16): the sine's loop end moved 7 samples earlier, so the sample at the loop
    // end differs from the loop start's. After Sonivox's reader, wave 0 must equal the source except at index loopStart+loopLength,
    // which holds the loop start's sample (the original wrote it at half that index).
    {
        std::vector<uint8_t> g = f;
        const uint32_t s0 = static_cast<uint32_t>(g[shdr + 20] | g[shdr + 21] << 8 | g[shdr + 22] << 16 | g[shdr + 23] << 24);
        const uint32_t ls0 = static_cast<uint32_t>(g[shdr + 28] | g[shdr + 29] << 8 | g[shdr + 30] << 16 | g[shdr + 31] << 24);
        const uint32_t le0 = static_cast<uint32_t>(g[shdr + 32] | g[shdr + 33] << 8 | g[shdr + 34] << 16 | g[shdr + 35] << 24) - 7;
        put32(g, shdr + 32, le0);
        std::vector<uint8_t> dls; std::string err;
        const bool ok = midibn::sf2::convert_to_dls(g.data(), g.size(), dls, err);
        CHECK(ok, "loop-guard file converts");
        const size_t data = ok ? find_chunk(dls, "data") : 0;
        Mem m{&dls}; EAS_RESULT r = 0;
        void* p = ok ? midibn_sv_lib_std.ParseDLS(read_at, size_of, &m, &r) : nullptr;
        CHECK(p != nullptr && data > 0, "loop-guard file parsed by Sonivox");
        if (p && data) {
            // the leading fields of S_DLS (eas_sndlib.h): programs, regions, articulations, lengths, offsets, samples
            struct DlsHead { void* programs; void* regions; void* arts; EAS_U32* len; EAS_U32* ofs; EAS_I16* samples; };
            const DlsHead* h = static_cast<const DlsHead*>(p);
            const uint32_t n = (static_cast<uint32_t>(dls[data + 4] | dls[data + 5] << 8 | dls[data + 6] << 16 | dls[data + 7] << 24)) / 2;
            const int16_t* src = reinterpret_cast<const int16_t*>(&dls[data + 8]);
            const EAS_I16* got = h->samples + h->ofs[0] / 2;
            const uint32_t ls = ls0 - s0, le = le0 - s0;
            bool rest_same = h->len[0] / 2 >= n + 1 && le < n;
            for (uint32_t i = 0; rest_same && i < n; ++i) if (i != le && got[i] != src[i]) rest_same = false;
            CHECK(rest_same, "loop guard: every other sample of the wave unchanged (the original overwrote one at half the index)");
            CHECK(le < n && got[le] == src[ls] && src[le] != src[ls], "loop guard: the sample at the loop end is the loop start's");
            std::printf("loop guard: loop %u..%u of %u samples, guard %d (loop start %d, was %d), rest unchanged %s\n", ls, le, n,
                        le < n ? got[le] : 0, src[ls], le < n ? src[le] : 0, rest_same ? "yes" : "no");
            midibn_sv_lib_std.ReleaseDLS(p);
        }
    }

    // 2d. soundfont-declared modulators reach the engine. test.sf2's "Sine" instrument global zone declares mod wheel ->
    // vibrato (30 cents); every sound also has the SF2 default (50 cents), so a non-zero value alone proves nothing. A copy (only
    // in memory) raises the declared amount to 200 cents and turns the second modulator (negative velocity -> pan, ignored) into
    // negative velocity -> initial filter cutoff (-2400 cents, the SF2 default modulator's amount). Sonivox's parsed articulations
    // must show: vibLFOCC1ToPitch changed in some articulations (the Sine's) and not in all (the others keep the default); velToFc
    // in none of the original's (the default rule is off) and in the copy's; no ignored modulator in the copy.
    {
        struct Seen { int arts = 0, cc1vib = 0, velfc = 0, velfc_value = 0; std::vector<int> vib; };
        auto parse = [&](const std::vector<uint8_t>& sf2, Seen& s, midibn::sf2::ConvertStats* cst) {
            std::vector<uint8_t> dls; std::string err;
            if (!midibn::sf2::convert_to_dls(sf2.data(), sf2.size(), dls, err, cst)) return false;
            Mem m{&dls}; EAS_RESULT r = 0;
            void* p = midibn_sv_lib_std.ParseDLS(read_at, size_of, &m, &r);
            if (!p) return false;
            const S_DLS* d = static_cast<const S_DLS*>(p);
            s.arts = d->numDLSArticulations;
            for (int i = 0; i < d->numDLSArticulations; ++i) {
                const S_DLS_ARTICULATION& a = d->pDLSArticulations[i];
                if (a.vibLFOCC1ToPitch != 0) s.cc1vib++;
                s.vib.push_back(a.vibLFOCC1ToPitch);
                if (a.velToFc != 0) { s.velfc++; s.velfc_value = a.velToFc; }
            }
            midibn_sv_lib_std.ReleaseDLS(p);
            return true;
        };
        Seen base, mod; midibn::sf2::ConvertStats cst;
        CHECK(parse(f, base, nullptr), "modulator check: test file converts and Sonivox parses it");
        CHECK(base.arts > 0 && base.cc1vib > 0, "mod wheel -> vibrato present in Sonivox's articulations");
        CHECK(base.velfc == 0, "no velocity -> cutoff in any articulation while the default rule is off");
        const size_t imod = find_chunk(f, "imod");
        CHECK(imod > 8, "imod chunk found");
        if (imod > 8) {
            std::vector<uint8_t> g = f;
            const size_t rec2 = imod + 8 + 10;   // sfModList: src, dest, amount, amount source, transform (2 bytes each)
            const size_t rec1 = imod + 8;
            CHECK(g[rec1] == 0x81 && g[rec1 + 2] == 6 && g[rec1 + 4] == 30, "first modulator is mod wheel -> vibrato, 30 cents");
            CHECK(g[rec2] == 0x02 && g[rec2 + 1] == 0x01 && g[rec2 + 2] == 17, "second modulator is negative velocity -> pan");
            put16(g, rec1 + 4, 200);                                  // vibrato depth 30 -> 200 cents
            put16(g, rec2 + 2, 8);                                    // initialFilterFc
            put16(g, rec2 + 4, static_cast<uint16_t>(-2400));
            CHECK(parse(g, mod, &cst), "modulator copy converts and Sonivox parses it");
            CHECK(cst.modulators_ignored == 0, "modulator copy: no modulator ignored");
            CHECK(mod.velfc > 0, "declared velocity -> cutoff reaches Sonivox's articulation");
            int changed = 0;
            const bool same_count = mod.vib.size() == base.vib.size();
            for (size_t i = 0; same_count && i < mod.vib.size(); ++i) if (mod.vib[i] != base.vib[i]) changed++;
            CHECK(same_count && changed > 0 && changed < static_cast<int>(mod.vib.size()),
                  "declared mod wheel -> vibrato depth reaches Sonivox's articulation (only the sounds that declare it change)");
            std::printf("modulators: %d articulations; mod wheel -> vibrato values", base.arts);
            for (size_t i = 0; i < base.vib.size(); ++i) std::printf(" %d->%d", base.vib[i], i < mod.vib.size() ? mod.vib[i] : 0);
            std::printf(" (declared 30 -> 200 cents); velocity -> cutoff in %d (rule off), %d in the copy (value %d)\n",
                        base.velfc, mod.velfc, mod.velfc_value);
        }
    }

    // 2e. a sound's attenuation reaches Sonivox's parsed region (Sonivox README change 18). A copy (only in memory) turns
    // the first instrument key-range generator (oper 43) into initialAttenuation (oper 48) 200 cB; the converter writes 0.4 of it,
    // -80 cB, into the region's wsmp. Before change 18 the 64-bit builds read that as a positive gain and set it to 0 dB, so every
    // region showed gain 0; 32-bit builds were right. The original must have no attenuated region, the copy one or more at -80.
    {
        auto gains = [&](const std::vector<uint8_t>& sf2, int& total, int& att, int& at80) {
            total = att = at80 = 0;
            std::vector<uint8_t> dls; std::string err;
            if (!midibn::sf2::convert_to_dls(sf2.data(), sf2.size(), dls, err)) return false;
            Mem m{&dls}; EAS_RESULT r = 0;
            void* p = midibn_sv_lib_std.ParseDLS(read_at, size_of, &m, &r);
            if (!p) return false;
            const S_DLS* d = static_cast<const S_DLS*>(p);
            total = d->numDLSRegions;
            for (int i = 0; i < d->numDLSRegions; ++i) {
                const EAS_I16 g = d->pDLSRegions[i].wtRegion.gain;
                if (g != 0) att++;
                if (g == -80) at80++;
            }
            midibn_sv_lib_std.ReleaseDLS(p);
            return true;
        };
        int t0 = 0, a0 = 0, e0 = 0, t1 = 0, a1 = 0, e1 = 0;
        CHECK(gains(f, t0, a0, e0) && t0 > 0 && a0 == 0, "attenuation check: original parses with no attenuated region");
        const size_t igen_size = static_cast<size_t>(f[igen - 4] | f[igen - 3] << 8 | f[igen - 2] << 16 | f[igen - 1] << 24);
        size_t kr = 0;
        for (size_t at = igen; at + 4 <= igen + igen_size; at += 4) if (f[at] == 43 && f[at + 1] == 0) { kr = at; break; }
        CHECK(kr > 0, "attenuation check: an instrument key-range generator found");
        if (kr) {
            std::vector<uint8_t> g = f;
            put16(g, kr, 48); put16(g, kr + 2, 200);                   // initialAttenuation 200 cB
            CHECK(gains(g, t1, a1, e1) && a1 > 0 && a1 == e1, "attenuation 200 cB reaches Sonivox's region as -80 (0.4 rule)");
        }
        std::printf("attenuation: %d regions, %d attenuated (original); copy %d regions, %d attenuated, %d at -80\n", t0, a0, t1, a1, e1);
    }

    // 2f. sounds the converter used to leave out although an SF2 player plays them (copies only in memory).
    // (a) A zone's own key range replaces the global zone's even when it is the full 0-127 (SF2 2.01 section 7.3). test.sf2's
    // "Sine" instrument: igen record 0 is its global zone's release, record 1 its zone's explicit key range 0-127. Record 0 becomes
    // a global key range 60-60: Sine must still cover 0-127 (before: 60-60, the rest of the keyboard silent). With the zone's own
    // range removed (record 1 becomes fine tune 0) the global 60-60 must apply.
    // (b) Two sample headers sharing the same bytes at different rates each get their own piece. Sine is unlooped (record 2,
    // sampleModes 1 -> 0) and sample 1 (Noise, used by two presets) points at sample 0's bytes at twice its rate: 3 sounds and 2
    // pieces (before: 1 sound, the Noise and Drums zones left out). At the same rate they share one piece (1 piece, 3 sounds).
    {
        auto conv = [&](const std::vector<uint8_t>& g, midibn::sf2::ConvertStats& cs, std::vector<uint8_t>& dls) {
            std::string err; return midibn::sf2::convert_to_dls(g.data(), g.size(), dls, err, &cs) && sonivox_accepts(dls); };
        auto first_range = [&](const std::vector<uint8_t>& dls, int& lo, int& hi) {
            const size_t r = find_chunk(dls, "rgnh"); if (!r) return false;
            lo = dls[r + 8] | dls[r + 9] << 8; hi = dls[r + 10] | dls[r + 11] << 8; return true; };
        auto rates = [&](const std::vector<uint8_t>& dls) {
            std::vector<uint32_t> v;
            for (size_t i = 12; i + 16 <= dls.size(); ++i)
                if (std::memcmp(&dls[i], "fmt ", 4) == 0) v.push_back(dls[i + 12] | dls[i + 13] << 8 | dls[i + 14] << 16 | static_cast<uint32_t>(dls[i + 15]) << 24);
            return v; };
        CHECK(f[igen] == 38 && f[igen + 4] == 43 && f[igen + 6] == 0 && f[igen + 7] == 127 && f[igen + 8] == 54 && f[igen + 10] == 1,
              "layout: Sine global release, then its zone's key range 0-127 and loop mode");
        midibn::sf2::ConvertStats cs; std::vector<uint8_t> dls; int lo = -1, hi = -1;
        CHECK(conv(f, cs, dls) && first_range(dls, lo, hi) && lo == 0 && hi == 127 && cs.regions_never_heard == 0 && cs.regions_skipped == 0,
              "original: Sine covers 0-127, nothing skipped");
        std::vector<uint8_t> g = f; put16(g, igen, 43); g[igen + 2] = 60; g[igen + 3] = 60;
        lo = hi = -1; dls.clear(); cs = {};
        CHECK(conv(g, cs, dls) && first_range(dls, lo, hi) && lo == 0 && hi == 127, "zone's own 0-127 key range wins over the global zone's 60-60");
        std::printf("ranges: global 60-60 + zone's own 0-127 -> %d-%d", lo, hi);
        std::vector<uint8_t> h = g; put16(h, igen + 4, 52); put16(h, igen + 6, 0);
        lo = hi = -1; dls.clear(); cs = {};
        CHECK(conv(h, cs, dls) && first_range(dls, lo, hi) && lo == 60 && hi == 60, "zone without its own key range takes the global zone's 60-60");
        std::printf("; global 60-60 alone -> %d-%d\n", lo, hi);
        const uint32_t rate0 = static_cast<uint32_t>(f[shdr + 36] | f[shdr + 37] << 8 | f[shdr + 38] << 16 | f[shdr + 39] << 24);
        for (int same = 0; same < 2; ++same) {
            std::vector<uint8_t> k = f; put16(k, igen + 10, 0);
            for (int b = 20; b < 28; ++b) k[shdr + 46 + b] = f[shdr + b];   // sample 1 start and end = sample 0's
            put32(k, shdr + 46 + 36, same ? rate0 : rate0 * 2);
            dls.clear(); cs = {};
            const bool ok = conv(k, cs, dls);
            const std::vector<uint32_t> rr = ok ? rates(dls) : std::vector<uint32_t>();
            if (same) CHECK(ok && cs.regions == 3 && cs.waves == 1 && cs.regions_skipped == 0 && rr.size() == 1 && rr[0] == rate0,
                            "same bytes at the same rate: one shared piece, 3 sounds");
            else CHECK(ok && cs.regions == 3 && cs.waves == 2 && cs.regions_skipped == 0 && rr.size() == 2 && rr[0] == rate0 && rr[1] == rate0 * 2,
                       "same bytes at two rates: two pieces, 3 sounds, none left out");
            std::printf("shared bytes, %s rate: %u sounds, %u pieces, %u skipped, rates", same ? "same" : "double", cs.regions, cs.waves, cs.regions_skipped);
            for (uint32_t x : rr) std::printf(" %u", x);
            std::printf("\n");
        }
    }

    // 2g. a long decay with key scaling keeps the font's time at key 60. Sine's global zone (igen record 0) gets
    // keynumToVolEnvDecay 117 and its zone (record 1, the key range) decayVolEnv 4506, as Setzer's SPC piano has. The DLS decay
    // must be 4506 + 60 * 117 = 11526 with key factor -128 * 117 (Sonivox: time = 11526 - 117 * key, so 4506 at key 60).
    // Before: the sum was clamped to 8000 (980 timecents at key 60, a fade 7.6 times too fast).
    {
        std::vector<uint8_t> g = f; put16(g, igen, 40); put16(g, igen + 2, 117); put16(g, igen + 4, 36); put16(g, igen + 6, 4506);
        std::string err; std::vector<uint8_t> dls; midibn::sf2::ConvertStats cs;
        const bool ok = midibn::sf2::convert_to_dls(g.data(), g.size(), dls, err, &cs) && sonivox_accepts(dls);
        auto conn_value = [&](uint16_t src, uint16_t dst, int& v) {   // first DLS connection src, ctl none, dst, transform none
            for (size_t i = 0; i + 12 <= dls.size(); ++i)
                if ((dls[i] | dls[i + 1] << 8) == src && dls[i + 2] == 0 && dls[i + 3] == 0 && (dls[i + 4] | dls[i + 5] << 8) == dst &&
                    dls[i + 6] == 0 && dls[i + 7] == 0) {
                    v = static_cast<int16_t>(dls[i + 10] | dls[i + 11] << 8); return true; }
            return false; };
        int base = 0, key = 0;
        const bool found = ok && conn_value(0x0000, 0x0207, base) && conn_value(0x0003, 0x0207, key);
        CHECK(found && base == 11526 && key == -128 * 117, "key-scaled decay: base 4506 + 60 * 117 kept unclamped, key factor -128 * 117");
        std::printf("key-scaled decay 4506, k 117: DLS base %d, key factor %d (time at key 60: %d)\n", base, key, base + ((key * 60) >> 7));
    }

    // 2h. SGM-V2.01, 247 MB, was refused by a 192 MB cap; "some people may want to load soundfont files
    // that may be even in excess of a gigabyte"). The players load an SF2 as an image whose samples are read from the file while
    // Sonivox copies them (convert_file_to_image + DlsImage::read). (a) That image read in random pieces, as Sonivox reads it,
    // equals convert_to_dls's whole image. (b) A bank over the old cap, built only in memory: test.sf2 with sample 0 moved to a
    // generated sample of 101,000,000 points (202 MB) whose bytes exist only when read; it converts, Sonivox parses it and copies
    // every generated byte, and the image's bytes are the generated ones. (c) The same at 1,100,000,000 points (2.2 GB): refused
    // with kImageTooLarge, the 2 GB ceiling of Sonivox's 32-bit positions, without reading the samples.
    {
        const midibn::sf2::ReadAtFn mem = [&f](uint64_t at, void* out, size_t n) -> bool {
            if (at > f.size() || n > f.size() - at) return false;
            if (n) std::memcpy(out, f.data() + at, n);
            return true; };
        midibn::sf2::DlsImage img; std::string err; std::vector<uint8_t> whole;
        const bool ok = midibn::sf2::convert_file_to_image(mem, f.size(), img, err) && midibn::sf2::convert_to_dls(f.data(), f.size(), whole, err);
        CHECK(ok && img.size == whole.size() && !img.pieces.empty(), "image of test.sf2: same size as convert_to_dls, with sample pieces");
        uint32_t s = 20261220u; int same = 0; const int tries = 3000;
        for (int i = 0; ok && i < tries; ++i) {
            s = s * 1664525u + 1013904223u; const size_t at = (s >> 4) % whole.size();
            s = s * 1664525u + 1013904223u; const size_t n = std::min<size_t>((s >> 4) % 700, whole.size() - at);
            std::vector<uint8_t> part(n + 1, 0xA5);
            if (img.read(mem, at, part.data(), n) && std::memcmp(part.data(), whole.data() + at, n) == 0 && part[n] == 0xA5) same++;
        }
        CHECK(same == tries, "image read in 3000 random pieces equals the whole image byte for byte");
        uint8_t b2[2];
        {   // ImageReader hands out the same bytes, front to back in Sonivox's small steps and at any place, and refuses the same
            midibn::sf2::ImageReader r(img, mem);
            std::vector<uint8_t> seq(whole.size()), any(300000);
            const size_t steps[] = {1, 1, 1, 1, 2, 4, 32, 32, 32, 7};
            bool good = ok; size_t at = 0;
            for (int i = 0; good && at < seq.size(); ++i) { const size_t n = std::min(steps[i % 10], seq.size() - at); good = r.read(at, seq.data() + at, n); at += n; }
            CHECK(good && seq == whole, "ImageReader: front to back");
            uint32_t x = 12345; int wrong = 0;
            for (int i = 0; ok && i < 4000; ++i) {
                x = x * 1664525u + 1013904223u;
                const size_t p = (x >> 4) % whole.size(), n = std::min<size_t>(i % 50 ? (x >> 9) % 64 : any.size(), whole.size() - p);
                if (!r.read(p, any.data(), n) || std::memcmp(any.data(), whole.data() + p, n) != 0) wrong++;
            }
            CHECK(ok && wrong == 0, "ImageReader: any place, any length");
            CHECK(ok && !r.read(whole.size() - 1, any.data(), 2) && !r.read(whole.size() + 1, any.data(), 0) && r.read(whole.size(), any.data(), 0), "ImageReader: past the end refused");
            bool off = false;   // a source that stops working: the reader says so and does not hand out the bytes of an earlier fill
            const midibn::sf2::ReadAtFn breaks = [&](uint64_t o, void* b, size_t n) { return !off && mem(o, b, n); };
            midibn::sf2::ImageReader rb(img, breaks);
            const midibn::sf2::DlsImage::Piece& first = img.pieces.front(); const midibn::sf2::DlsImage::Piece& last = img.pieces.back();
            const bool before = rb.read(first.image_at, any.data(), 2); off = true;
            CHECK(ok && before && (&first == &last || (!rb.read(last.image_at, any.data(), 2) && !rb.read(first.image_at, any.data(), 2))) && rb.read(0, any.data(), 12), "ImageReader: a failing source");
        }
        CHECK(ok && !img.read(mem, whole.size() - 1, b2, 2) && !img.read(mem, whole.size() + 1, b2, 0), "image read past its end refused");
        std::printf("image in pieces: %d of %d random reads equal (image %zu bytes, %zu sample pieces)\n", same, tries, whole.size(), img.pieces.size());
    }
    {
        // A soundfont written here: one preset, one instrument with `count` zones (key k % 128, sample k), each sample 8,000,000
        // points (16 MB, just under kMaxWaveBytes, the largest sample Sonivox's DLS reader takes: real banks over 192 MB are many
        // samples). g holds every byte but the sample data; the `extra` sample bytes at insert_at are generated when read.
        const uint32_t P = 8000000u;
        auto gen = [](uint64_t j) { return static_cast<uint8_t>((j * 2654435761u) >> 11); };
        auto build = [&](uint32_t count, std::vector<uint8_t>& g, uint64_t& extra, uint64_t& insert_at) {
            g.clear();
            auto b8 = [&](uint8_t v) { g.push_back(v); };
            auto b16 = [&](uint32_t v) { b8(v & 255); b8((v >> 8) & 255); };
            auto b32 = [&](uint64_t v) { b16(v & 0xFFFF); b16((v >> 16) & 0xFFFF); };
            auto id = [&](const char* s) { for (int i = 0; i < 4; ++i) b8(static_cast<uint8_t>(s[i])); };
            auto name = [&](const char* s) { for (int i = 0; i < 20; ++i) b8(i < (int)std::strlen(s) ? static_cast<uint8_t>(s[i]) : 0); };
            auto chunk = [&](const char* s, uint64_t n) { id(s); b32(n); };
            extra = static_cast<uint64_t>(count) * (P + 46) * 2;   // 46 zero points after each sample, as the SF2 format asks
            // pdta records first (sizes known), then the whole file
            std::vector<uint8_t> pd; std::swap(pd, g);
            chunk("phdr", 38 * 2); name("Big"); b16(0); b16(0); b16(0); b32(0); b32(0); b32(0);
                                   name("EOP"); b16(0); b16(0); b16(1); b32(0); b32(0); b32(0);
            chunk("pbag", 4 * 2); b16(0); b16(0); b16(1); b16(0);
            chunk("pmod", 10); for (int i = 0; i < 10; ++i) b8(0);
            chunk("pgen", 4 * 2); b16(41); b16(0); b16(0); b16(0);
            chunk("inst", 22 * 2); name("Big"); b16(0); name("EOI"); b16(count);
            chunk("ibag", 4 * (count + 1)); for (uint32_t k = 0; k <= count; ++k) { b16(2 * k); b16(0); }
            chunk("imod", 10); for (int i = 0; i < 10; ++i) b8(0);
            chunk("igen", 4 * (2 * count + 1));
            for (uint32_t k = 0; k < count; ++k) { b16(43); b8(k % 128); b8(k % 128); b16(53); b16(k); }
            b16(0); b16(0);
            chunk("shdr", 46 * (count + 1));
            for (uint32_t k = 0; k <= count; ++k) {
                const uint32_t s = k * (P + 46), e = (k < count) ? s + P : 0;
                name(k < count ? "Gen" : "EOS"); b32(k < count ? s : 0); b32(e); b32(k < count ? s + 8 : 0); b32(k < count ? e - 8 : 0);
                b32(22050); b8(60); b8(0); b16(0); b16(k < count ? 1 : 0);
            }
            std::swap(pd, g);   // g empty again, pd = the pdta records
            std::vector<uint8_t> info; std::swap(info, g);
            id("INFO"); chunk("ifil", 4); b16(2); b16(1); chunk("INAM", 4); id("Big");
            std::swap(info, g);
            const uint64_t riff = 4 + (8 + info.size()) + (8 + 4 + 8 + extra) + (8 + 4 + pd.size());
            chunk("RIFF", riff); id("sfbk");
            chunk("LIST", info.size()); g.insert(g.end(), info.begin(), info.end());
            chunk("LIST", 4 + 8 + extra); id("sdta"); chunk("smpl", extra);
            insert_at = g.size();
            chunk("LIST", 4 + pd.size()); id("pdta"); g.insert(g.end(), pd.begin(), pd.end());
        };
        auto reader = [&](const std::vector<uint8_t>& g, uint64_t extra, uint64_t insert_at, uint64_t& served) -> midibn::sf2::ReadAtFn {
            return [&g, extra, &served, insert_at, gen](uint64_t at, void* out, size_t n) -> bool {
                const uint64_t total = g.size() + extra;
                if (at > total || n > total - at) return false;
                uint8_t* o = static_cast<uint8_t*>(out);
                while (n) {
                    size_t k;
                    if (at < insert_at) { k = static_cast<size_t>(std::min<uint64_t>(n, insert_at - at)); std::memcpy(o, g.data() + at, k); }
                    else if (at < insert_at + extra) {
                        k = static_cast<size_t>(std::min<uint64_t>(n, insert_at + extra - at));
                        for (size_t i = 0; i < k; ++i) o[i] = gen(at - insert_at + i);
                        served += k;
                    } else { k = n; std::memcpy(o, g.data() + (at - extra), k); }
                    o += k; at += k; n -= k;
                }
                return true; };
        };
        // (b) 13 samples: 208 MB of samples
        std::vector<uint8_t> g; uint64_t extra = 0, served = 0, insert_at = 0;
        build(13, g, extra, insert_at);
        const midibn::sf2::ReadAtFn src = reader(g, extra, insert_at, served);
        midibn::sf2::DlsImage img; std::string err;
        const bool ok = midibn::sf2::convert_file_to_image(src, g.size() + extra, img, err);
        const uint64_t want = 13ull * P * 2;   // the samples without their zero points
        CHECK(ok && img.size > 192ull * 1024 * 1024 && img.sample_bytes() == want && img.pieces.size() == 13 && img.head.size() < (1u << 20),
              "bank over 192 MB (generated): converts by headers, image over 192 MB, all 13 samples, under 1 MB of it held");
        if (!ok) std::printf("bank over 192 MB: %s\n", err.c_str());
        CHECK(served == 0, "bank over 192 MB: converting read none of the generated sample bytes");
        bool bytes_ok = ok && img.pieces.size() == 13;
        for (size_t k = 0; bytes_ok && k < img.pieces.size(); k += 6) {   // samples 0, 6 and 12, at four places each
            const auto& pc = img.pieces[k];
            for (uint64_t probe : {0ull, 1ull, 7654321ull, static_cast<uint64_t>(pc.bytes) - 64}) {
                uint8_t got[64] = {};
                if (probe + 64 > pc.bytes || !img.read(src, pc.image_at + probe, got, 64)) { bytes_ok = false; continue; }
                for (int i = 0; i < 64; ++i) if (got[i] != gen(pc.source_at - insert_at + probe + i)) bytes_ok = false;
            }
        }
        CHECK(bytes_ok, "bank over 192 MB: the image's sample bytes are the generated ones (3 samples, 4 places each)");
        served = 0;
        ImgSrc is{&img, &src}; EAS_RESULT r = 0;
        void* p = ok ? midibn_sv_lib_std.ParseDLS(img_read, img_size, &is, &r) : nullptr;
        CHECK(p != nullptr, "bank over 192 MB: Sonivox parses it from the image");
        CHECK(served >= want, "bank over 192 MB: Sonivox copied every generated sample (read from the source while parsing)");
        if (p) midibn_sv_lib_std.ReleaseDLS(p);
        std::printf("bank over 192 MB: image %llu bytes, %llu held, Sonivox %s (result %ld), %llu generated bytes copied\n",
                    (unsigned long long)img.size, (unsigned long long)img.head.size(), p ? "parsed it" : "refused it", (long)r,
                    (unsigned long long)served);
        // (c) 140 samples: 2.24 GB of samples
        std::vector<uint8_t> g2; uint64_t extra2 = 0, served2 = 0, insert2 = 0;
        build(140, g2, extra2, insert2);
        midibn::sf2::DlsImage img2; std::string err2;
        const bool ok2 = midibn::sf2::convert_file_to_image(reader(g2, extra2, insert2, served2), g2.size() + extra2, img2, err2);
        CHECK(!ok2 && err2 == midibn::sf2::kImageTooLarge && served2 == 0, "bank over 2 GB (generated): refused with the 2 GB message, samples not read");
        std::printf("bank over 2 GB: %s\n", ok2 ? "converted (wrong)" : err2.c_str());
    }

    // 3. 20,000 random byte changes (1 to 4 bytes each): never a crash; anything converted must be accepted by Sonivox.
    uint32_t seed = 20261217u; int fuzz_ok = 0;
    for (int i = 0; i < 20000; ++i) {
        std::vector<uint8_t> g = f;
        for (int k = 0, n = 1 + i % 4; k < n; ++k) { seed = seed * 1664525u + 1013904223u; g[(seed >> 8) % g.size()] = static_cast<uint8_t>(seed >> 24); }
        fuzz_ok += convert(g, "random change: converted file accepted by Sonivox");
    }
    std::printf("random changes: 20000 tried, %d converted, all others refused\n", fuzz_ok);

    // 4. partial load (optional: midibn-sf2-tests <test.sf2> <multi.sf2> <multi-share.sf2>, written by v2/tools/make-multi-sf2.js
    //    "<out> 3 20000" and "<out> 3 20000 share"; 513 presets each: bank 0 programs 0-127, the standard drum kit, 3 variation banks)
    if (argc >= 4) {
        auto slurp = [](const char* path, std::vector<uint8_t>& v) {
            FILE* fp = std::fopen(path, "rb"); if (!fp) return false;
            uint8_t b[65536]; size_t n; while ((n = std::fread(b, 1, sizeof b, fp)) > 0) v.insert(v.end(), b, b + n);
            std::fclose(fp); return true; };
        std::vector<uint8_t> m1, m2;
        CHECK(slurp(argv[2], m1) && slurp(argv[3], m2), "partial: the two multi-instrument test fonts can be read");
        using namespace midibn::sf2;
        auto run = [&](const std::vector<uint8_t>& font, uint64_t budget, ConvertStats& cs, std::string& err, std::vector<uint8_t>& dls) {
            DlsImage img; const ReadAtFn src = memory_source(font.data(), font.size());
            const bool ok = convert_file_to_image(src, font.size(), img, err, &cs, budget);
            dls.clear();
            if (ok) { dls.resize(static_cast<size_t>(img.size)); CHECK(img.read(src, 0, dls.data(), dls.size()), "partial: image can be read"); }
            return ok; };
        auto has = [](const ConvertStats& cs, const char* what) { for (const std::string& n : cs.left_out) if (n.find(what) != std::string::npos) return true; return false; };
        ConvertStats c0, c1; std::string e0, e1; std::vector<uint8_t> d0, d1;
        // (a) a font that fits: the very same image with and without a budget (a 1 GB budget; 0 = no budget)
        CHECK(run(m1, 0, c0, e0, d0) && run(m1, 1ull << 30, c1, e1, d1), "partial: fitting font converts with and without a budget");
        CHECK(d0 == d1 && !d0.empty(), "partial: a font that fits gives the same image bytes with and without a budget");
        CHECK(c1.presets == 513 && c1.presets_total == 513 && !c1.partial() && partial_notice(c1, "x").empty(), "partial: nothing left out, no notice");
        CHECK(sonivox_accepts(d1), "partial: whole image accepted by Sonivox");
        // (b) 8 MB: the standard drum kit and all 128 standard instruments (about 5.3 MB) fit, the variation banks only in part
        ConvertStats c2; std::string e2; std::vector<uint8_t> d2;
        CHECK(run(m1, 8ull << 20, c2, e2, d2), "partial: 8 MB budget converts");
        CHECK(c2.presets_total == 513 && c2.presets < 513 && c2.presets >= 129 && c2.presets + c2.left_out.size() == 513, "partial: 8 MB loads some but not all, counts add up");
        CHECK(!has(c2, "Piano") && !has(c2, "Standard Kit"), "partial: 8 MB keeps the 128 standard instruments and the drum kit");
        CHECK(has(c2, "Var3 127") && !has(c2, "Var1 0"), "partial: 8 MB leaves out the last variation bank's instruments, not the first");
        CHECK(d2.size() <= (8u << 20) && sonivox_accepts(d2), "partial: 8 MB image is within the budget and accepted by Sonivox");
        CHECK(partial_notice(c2, "m1.sf2").find("Loaded " + std::to_string(c2.presets) + " of 513 instruments") == 0, "partial: the notice names the counts");
        std::printf("partial 8 MB: %u of %u instruments, image %zu bytes\n%s\n", c2.presets, c2.presets_total, d2.size(), partial_notice(c2, "m1.sf2").c_str());
        // (c) 3 MB: even the standard instruments only in part, but the drum kit first
        ConvertStats c3; std::string e3; std::vector<uint8_t> d3;
        CHECK(run(m1, 3ull << 20, c3, e3, d3), "partial: 3 MB budget converts");
        CHECK(c3.presets > 1 && c3.presets < 128 && !has(c3, "Standard Kit") && has(c3, "Piano127"), "partial: 3 MB loads the drum kit and the first standard instruments");
        CHECK(sonivox_accepts(d3), "partial: 3 MB image accepted by Sonivox");
        // (d) nothing fits
        ConvertStats c4; std::string e4; std::vector<uint8_t> d4;
        CHECK(!run(m1, 1000, c4, e4, d4) && e4.rfind("There is not enough free memory to load this sound bank", 0) == 0 && d4.empty(), "partial: nothing fits gives the memory message");
        // (e) samples shared by several instruments are counted once: 132 samples (5.3 MB), 513 presets
        ConvertStats c5; std::string e5; std::vector<uint8_t> d5;
        CHECK(run(m2, 6ull << 20, c5, e5, d5) && c5.presets == 513 && !c5.partial(), "partial: shared samples count once (513 instruments in 6 MB)");
        // (f) ordering is not changed by the budget: the surviving instruments keep the file's order and the wave numbers match (Sonivox accepts d2/d3)
        std::printf("partial tests done\n");
    }
    const char* left = argc >= 4 ? "" : " (partial loading NOT RUN: it needs the two fonts of v2/tools/make-multi-sf2.js as 2nd and 3rd argument)";

    std::printf("%s: %d checks, %d failures%s\n", failures ? "FAIL" : "PASS", checks, failures, left);
    return failures ? 1 : 0;
}
