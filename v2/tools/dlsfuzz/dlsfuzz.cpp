// damaged DLS sound banks through the program's own loader (v2/platform/android/synth/dls_bank.cpp) and Sonivox's reader
// (v2/android/third_party/sonivox/lib_src/eas_mdls.c), then a few notes on every instrument. See README.md.
#include "guard.h"
#include "makedls.h"
#include <algorithm>
#include <filesystem>
#include "dls_bank.h"
#include "sf2_to_dls.h"
#include "sv_lib_table.h"
extern "C" {
#include "eas_data.h"
#include "eas_sndlib.h"
}
using midibn::android::DlsBank;

static std::atomic<int64_t> g_asked(0);                    // the largest single request of the C code since the last reset
extern "C" void* df_malloc(size_t n) { if ((int64_t)n > g_asked) g_asked = (int64_t)n; return take_block(n); }
extern "C" void df_free(void* p) { if (p) give_block(p); }
void rf_undefined(const char* kind, void* where)
{
    std::printf("UNDEFINED case=%lld step=%s kind=%s at %s\n", (long long)g_case.load(), g_step, kind, place((char*)where - 1).c_str());
    std::fflush(stdout);
}

static bool read_file(const std::string& path, Bytes& d)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
    d.resize(n > 0 ? (size_t)n : 0);
    const bool ok = d.empty() || std::fread(d.data(), 1, d.size(), f) == d.size();
    std::fclose(f);
    return ok && !d.empty();
}
static bool write_file(const std::string& path, const Bytes& d)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(d.data(), 1, d.size(), f) == d.size();
    return std::fclose(f) == 0 && ok;
}

struct Mem { const uint8_t* p; int n; };
static int mem_size(void* h) { return ((Mem*)h)->n; }
static int mem_read(void* h, void* out, int at, int n)
{
    Mem* m = (Mem*)h;
    if (at < 0 || n < 0 || at >= m->n) return 0;
    if (n > m->n - at) n = m->n - at;
    std::memcpy(out, m->p + at, (size_t)n);
    return n;
}
static const MIDIBN_SvLib* const kLibs[4] = { &midibn_sv_lib_std, &midibn_sv_lib_mono, &midibn_sv_lib_r16k, &midibn_sv_lib_mono_r16k };

// What the playing code takes for granted about a loaded bank. Empty: all right.
static std::string bank_fault(const S_DLS* d)
{
    char t[160]; t[0] = 0;
    for (uint32_t i = 0; i < d->numDLSSamples; ++i) if (d->pDLSSampleOffsets[i] & 1) { std::snprintf(t, sizeof t, "a sound of 16-bit numbers starts at an odd place"); return t; }
    std::vector<uint32_t> owner(d->numDLSRegions + 1);      // the first region of each instrument: its number + 1
    for (uint32_t i = 0; i < d->numDLSPrograms; ++i) {
        const uint32_t r = d->pDLSPrograms[i].regionIndex & REGION_INDEX_MASK;
        if (r >= d->numDLSRegions) continue;               // the reader's own region without notes, or looked at below
        if (owner[r]) { std::snprintf(t, sizeof t, "instrument %u plays another one's sounds", owner[r] - 1); return t; }
        owner[r] = i + 1;
    }
    for (uint32_t i = 0; i < d->numDLSPrograms; ++i) {
        uint64_t r = d->pDLSPrograms[i].regionIndex & REGION_INDEX_MASK, steps = 0;
        const uint64_t room = (uint64_t)((const S_DLS_REGION*)(const void*)d->pDLSArticulations - d->pDLSRegions);   // the articulations follow the regions
        for (;; ++r, ++steps) {
            if (steps && r < d->numDLSRegions && owner[r]) { std::snprintf(t, sizeof t, "instrument %u plays another one's sounds", i); return t; }
            if (r >= room || (steps && r >= d->numDLSRegions)) { std::snprintf(t, sizeof t, "instrument %u's list of regions has no end", i); return t; }
            const S_WT_REGION& w = d->pDLSRegions[r].wtRegion;
            if (w.waveIndex >= d->numDLSSamples || w.artIndex >= d->numDLSArticulations) { std::snprintf(t, sizeof t, "region %llu names a sample or articulation that does not exist", (unsigned long long)r); return t; }
            if ((w.region.keyGroupAndFlags & REGION_FLAG_IS_LOOPED) && ((uint64_t)w.loopEnd * 2 + 2 > d->pDLSSampleLen[w.waveIndex] || w.loopStart >= w.loopEnd)) { std::snprintf(t, sizeof t, "region %llu loops outside its sample", (unsigned long long)r); return t; }
            if (w.region.keyGroupAndFlags & REGION_FLAG_LAST_REGION) break;
        }
    }
    return t;
}

struct Outcome { bool loaded; std::string error, fault; uint64_t sound; int64_t most, asked; double seconds; };
static uint64_t g_mix;
static bool send(const MIDIBN_SvLib* lib, EAS_DATA_HANDLE eas, EAS_HANDLE s, int a, int b, int c)
{
    EAS_U8 m[3] = { (EAS_U8)a, (EAS_U8)b, (EAS_U8)c };
    return lib->WriteMIDIStream(eas, s, m, (a & 0xF0) == 0xC0 || (a & 0xF0) == 0xD0 ? 2 : 3) == EAS_SUCCESS;
}
static bool blocks(const MIDIBN_SvLib* lib, EAS_DATA_HANDLE eas, int n)
{
    std::vector<EAS_PCM> out((size_t)lib->block_frames * lib->channels);
    for (int i = 0; i < n; ++i) {
        EAS_I32 made = 0;
        if (lib->Render(eas, out.data(), lib->block_frames, &made) != EAS_SUCCESS) return false;
        for (size_t k = 0; k < out.size(); ++k) g_mix = (g_mix ^ (uint16_t)out[k]) * 1099511628211ull;
    }
    return true;
}
// Loads the file as the programs do and plays it. `many`: more notes, for comparing the sound of healthy files.
static Outcome try_bank(const Bytes& d, int variant, bool many)
{
    Outcome o = Outcome();
    const MIDIBN_SvLib* lib = kLibs[variant & 3];
    const double from = cpu_seconds();
    g_most = g_held.load(); g_asked = 0;
    const int64_t held = g_held;
    {
        DlsBank bank;
        bank.set_library(lib);
        g_step = "load";
        o.loaded = bank.load_memory(d.data(), d.size(), "test", o.error);
        o.most = g_most - held; o.asked = g_asked;
        if (!o.loaded && o.error.empty()) o.fault = "refused without a message";
        if (o.loaded && !o.error.empty()) o.fault = "loaded, but with an error message";
        if (!o.loaded && (o.asked > (40ll << 20) + 20 * (int64_t)d.size())) o.fault = "asked for memory out of proportion";
        if (o.most > (40ll << 20) + 20 * (int64_t)d.size()) o.fault = "took memory out of proportion";
        if (o.loaded) {
            g_step = "inspect";
            Mem m = { d.data(), (int)d.size() };
            EAS_RESULT result = EAS_SUCCESS;
            S_DLS* s = (S_DLS*)lib->ParseDLS(mem_read, mem_size, &m, &result);
            if (!s) { o.fault = "the same file loaded once and was refused the second time"; return o; }
            o.fault = bank_fault(s);
            std::vector<uint32_t> programs;
            const uint32_t step = s->numDLSPrograms > (many ? 400u : 24u) ? s->numDLSPrograms / (many ? 400 : 24) : 1;
            for (uint32_t i = 0; i < s->numDLSPrograms; i += step) programs.push_back((uint32_t)s->pDLSPrograms[i].locale);
            lib->ReleaseDLS(s);
            g_step = "play";
            EAS_DATA_HANDLE eas = nullptr; EAS_HANDLE stream = nullptr;
            if (lib->Init(&eas) != EAS_SUCCESS || lib->OpenMIDIStream(eas, &stream, nullptr) != EAS_SUCCESS) { std::printf("RESULT: ERROR the synth did not start\n"); std::fflush(stdout); _exit(2); }
            lib->SetStreamPolyphony(eas, stream, 64);
            bank.install(eas, stream, lib);
            g_mix = 1469598103934665603ull;
            static const int few_keys[] = { 0, 60, 127 }, few_loud[] = { 100, 1, 127 };
            for (size_t i = 0; i < programs.size(); ++i) {
                const int ch = (int)(i & 7);
                const uint32_t bank_number = programs[i] >> 8;
                send(lib, eas, stream, 0xB0 | ch, 0, (int)(bank_number >> 8) & 127); send(lib, eas, stream, 0xB0 | ch, 32, (int)bank_number & 127);
                send(lib, eas, stream, 0xC0 | ch, (int)programs[i] & 127, 0);
                send(lib, eas, stream, 0xB0 | ch, 1, i & 1 ? 127 : 0); send(lib, eas, stream, 0xD0 | ch, i & 2 ? 127 : 0, 0);
                send(lib, eas, stream, 0xE0 | ch, i & 1 ? 127 : 0, i & 1 ? 127 : i & 2 ? 0 : 64);
                for (int k = 0; k < (many ? 11 : 3); ++k) {
                    const int key = many ? 24 + k * 8 : few_keys[k], loud = many ? 30 + k * 9 : few_loud[k];
                    send(lib, eas, stream, 0x90 | ch, key, loud);
                    if (!blocks(lib, eas, many ? 12 : k == 2 ? 10 : 2)) { o.fault = "the synth gave an error while playing"; break; }
                    send(lib, eas, stream, 0x80 | ch, key, 0);
                }
                blocks(lib, eas, many ? 6 : 2);
            }
            blocks(lib, eas, 10);
            o.sound = g_mix;
            bank.uninstall(eas, stream, lib);
            lib->CloseMIDIStream(eas, stream);
            lib->Shutdown(eas);
        }
    }
    g_step = "after";
    const int64_t text = o.error.capacity() > 15 ? (int64_t)o.error.capacity() + 1 : 0;   // the message itself is still held here
    const int64_t left = g_held - held - text;
    if (left != 0 && o.fault.empty()) { char t[80]; std::snprintf(t, sizeof t, "%lld bytes not given back", (long long)left); o.fault = t; }
    o.seconds = cpu_seconds() - from;
    if (o.seconds > 5 && o.fault.empty()) o.fault = "took more than 5 seconds of processor time";
    return o;
}

static std::vector<Bytes> g_healthy;
static bool load_healthy(const std::string& folder)
{
    std::vector<std::string> names;
    std::error_code e;
    for (std::filesystem::directory_iterator it(folder, e), end; !e && it != end; it.increment(e)) if (it->path().extension() == ".dls") names.push_back(it->path().string());
    std::sort(names.begin(), names.end());
    for (size_t i = 0; i < names.size(); ++i) { Bytes b; if (read_file(names[i], b)) g_healthy.push_back(b); }
    return !g_healthy.empty();
}
static Bytes make_case(uint64_t seed, uint64_t number)
{
    seed_case(seed, number);
    if (number % 3 == 0) { Bytes b = make_bank(true); if (!rnd(6)) damage(b, 0, false); return b; }
    Bytes b = g_healthy[rnd((uint32_t)g_healthy.size())];
    if (number % 3 == 1) damage(b, rnd(3) ? 12 : 0, false);
    else { damage_chunks(b); if (!rnd(5)) damage(b, 12, false); }
    return b;
}
static void report(long long number, const Outcome& o, const char* name)
{
    if (!o.fault.empty()) std::printf("WRONG case=%lld %s sig=%s (loaded %d, largest request %lld, %.1f s)\n", number, name, o.fault.c_str(), o.loaded, (long long)o.asked, o.seconds);
}
static int done(bool bad) { std::printf("RESULT: %s\n", bad ? "FAIL" : "PASS"); std::fflush(stdout); g_exiting = true; return bad ? 1 : 0; }
static int error(const char* what, const std::string& name) { std::printf("RESULT: ERROR %s %s\n", what, name.c_str()); std::fflush(stdout); g_exiting = true; return 2; }

int main(int argc, char** argv)
{
    std::vector<std::string> a(argv + 1, argv + argc);
    if (!set_limits()) return error("the limits could not be set", "");
    const std::string mode = a.empty() ? "" : a[0];
    bool bad = false;
    if (mode == "run" && a.size() == 5) {                  // run <healthy folder> <seed> <count> <first case>
        if (!load_healthy(a[1])) return error("no healthy files in", a[1]);
        const uint64_t seed = std::strtoull(a[2].c_str(), nullptr, 10), count = std::strtoull(a[3].c_str(), nullptr, 10), first = std::strtoull(a[4].c_str(), nullptr, 10);
        // a reader that refuses everything would pass every damaged file, so the healthy ones must load first
        for (size_t i = 0; i < g_healthy.size(); ++i) {
            g_case_start = now_ms();
            const Outcome o = try_bank(g_healthy[i], (int)(i & 3), false);
            g_case_start = 0;
            if (!o.loaded || !o.fault.empty()) { std::printf("WRONG healthy file %d sig=%s %s\n", (int)i, o.error.c_str(), o.fault.c_str()); return done(true); }
        }
        uint64_t loaded = 0; double slowest = 0;
        for (uint64_t n = first; n < first + count; ++n) {
            const Bytes b = make_case(seed, n);
            g_case = (int64_t)n; g_case_start = now_ms();
            const Outcome o = try_bank(b, (int)(n / 3 % 4), false);
            g_case_start = 0;
            loaded += o.loaded; slowest = (std::max)(slowest, o.seconds);
            report((long long)n, o, "");
            if (!o.fault.empty()) bad = true;
        }
        std::printf("DONE cases=%llu loaded=%llu slowest=%.2f\n", (unsigned long long)count, (unsigned long long)loaded, slowest);
        return done(bad);
    }
    if (mode == "save" && a.size() == 5) {                 // save <healthy folder> <seed> <case> <out>
        if (!load_healthy(a[1])) return error("no healthy files in", a[1]);
        return write_file(a[4], make_case(std::strtoull(a[2].c_str(), nullptr, 10), std::strtoull(a[3].c_str(), nullptr, 10))) ? done(false) : error("cannot write", a[4]);
    }
    if ((mode == "file" || mode == "sound") && a.size() == 2) {   // file <dls>: as one case. sound <dls>: checksums of its sound in the four builds
        Bytes b;
        if (!read_file(a[1], b)) return error("cannot read", a[1]);
        g_case = 0; if (mode == "sound") g_seconds = 400;
        for (int v = 0; v < 4; ++v) {
            g_case_start = now_ms();
            Outcome o = try_bank(b, v, mode == "sound");
            if (mode == "sound" && o.fault == "took more than 5 seconds of processor time") o.fault.clear();
            report(v, o, a[1].c_str());
            std::printf("%s build %d sound=%016llx %s\n", o.loaded ? "loaded" : "refused", v, (unsigned long long)o.sound, o.error.c_str());
            if (!o.fault.empty()) bad = true;
        }
        return done(bad);
    }
    if (mode == "healthy" && a.size() == 3) {              // healthy <folder> <count>: writes valid banks
        for (int i = 0; i < std::atoi(a[2].c_str()); ++i) {
            char name[40]; std::snprintf(name, sizeof name, "/made-%02d.dls", i);
            seed_case(12345, (uint64_t)i);
            if (!write_file(a[1] + name, make_bank(false))) return error("cannot write into", a[1]);
        }
        return done(false);
    }
    if (mode == "convert" && a.size() == 3) {              // convert <sf2> <dls>: with the programs' own converter
        Bytes b, out; std::string e;
        if (!read_file(a[1], b)) return error("cannot read", a[1]);
        if (!midibn::sf2::convert_to_dls(b.data(), b.size(), out, e)) return error("not converted:", e);
        return write_file(a[2], out) ? done(false) : error("cannot write", a[2]);
    }
    if (mode == "names") { for (const char* k : kKnown) std::printf("%s\n", k); return 0; }
    if ((mode == "known" && a.size() == 2) || (mode == "save-known" && a.size() == 3)) {   // known <name>: one file per known fault
        Bytes b; char expect;
        if (!known_bank(a[1], b, expect)) return error("no such file:", a[1]);
        if (mode == "save-known") return write_file(a[2], b) ? done(false) : error("cannot write", a[2]);
        for (int v = 0; v < 4; ++v) {
            g_case = v; g_case_start = now_ms();
            Outcome o = try_bank(b, v, false);
            if (a[1].compare(0, 6, "valid-") == 0 && o.fault == "took more than 5 seconds of processor time") o.fault.clear();   // large on purpose; 20 s still ends it
            report(v, o, a[1].c_str());
            if (!o.fault.empty()) bad = true;
            if (a[1] == "cut-off" && o.error.find("is incomplete") == std::string::npos) { std::printf("WRONG case=%d cut-off sig=the message does not name the reason: %s\n", v, o.error.c_str()); bad = true; }   //
            if ((expect == 'l' && !o.loaded) || (expect == 'r' && o.loaded)) { std::printf("WRONG case=%d %s sig=%s\n", v, a[1].c_str(), o.loaded ? "loaded, should be refused" : "refused, should load"); bad = true; }
        }
        return done(bad);
    }
    if (mode == "plant" && a.size() == 2) {                // plant <kind>: a fault put in on purpose; run.js checks that each is reported
        g_case = 0; g_step = "plant"; g_seconds = 3; g_case_start = now_ms();
        if (a[1] == "read") { uint8_t* p = (uint8_t*)df_malloc(64); volatile uint8_t v = p[64]; (void)v; }
        if (a[1] == "write") { uint8_t* p = (uint8_t*)df_malloc(60); ((volatile uint8_t*)p)[60] = 1; df_free(p); }
        if (a[1] == "hang") for (;;) Sleep(50);
        if (a[1] == "undefined") { volatile int x = 0x7FFFFFFF; volatile int y = x + 1; (void)y; }
        if (a[1] == "list") {                              // a bank whose last region is not marked as the last
            Bytes b; char expect; known_bank("good", b, expect); Mem m = { b.data(), (int)b.size() }; EAS_RESULT r;
            S_DLS* s = (S_DLS*)midibn_sv_lib_std.ParseDLS(mem_read, mem_size, &m, &r);
            if (!s) return error("the good bank did not load", "");
            for (uint32_t i = 0; i < s->numDLSRegions; ++i) s->pDLSRegions[i].wtRegion.region.keyGroupAndFlags &= ~REGION_FLAG_LAST_REGION;
            Outcome o = Outcome(); o.fault = bank_fault(s); report(0, o, "plant"); return done(!o.fault.empty());
        }
        return done(false);
    }
    return error("usage: run | file | sound | save | healthy | convert | names | known | save-known | plant, see README.md", "");
}
