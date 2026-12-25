// measurement only (never a pass/fail test). Renders a window of a MIDI file through the built-in Sonivox synth offline,
// as fast as it can, every message handed over at its song time (nothing dropped, nothing late), with the player's Windows defaults
// (stereo 22,050 Hz, limiter on, 256 voices, two voices per key; "behind" never set so the result does not depend on timing).
// Prints the time spent handing messages over (EAS_WriteMIDIStream) and mixing (EAS_Render), the thread's CPU time, and an
// audio checksum (FNV-1a of every output byte): two builds that give the same checksum gave bit-identical audio.
//   midibn-sv-bench <file.mid> [--from-ms N] [--length-ms N] [--voices N] [--reps N] [--profile 1]
// TIMING LIMIT (12-17, the false "round robin bug": 0.5 s slots caught the next note): a message is handed over before the block it
// falls in, so a note starts up to one block early (up to 5.8 ms at 22,050 Hz with 128-frame blocks). Never read this tool's audio in
// fixed slots that start exactly on a note time; start slots 10 ms or more before it, or use the player's own test (synths_tests).
// Before --from-ms only messages other than note starts are handed over (program, controllers, bends), so the window starts in the
// right instrument state without rendering the song before it. The file is only opened for reading.
// also builds for Linux and Android (the phone timing of SVXRATE.md): outside Windows the clock is
// std::chrono, the thread's CPU time clock_gettime, memory /proc/self/status, no profiler and no 44,100 Hz copy. Windows unchanged.
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>   // GetProcessMemoryInfo
#pragma comment(lib, "psapi.lib")
#else
#include <chrono>
#include <ctime>
#endif
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include "sampling_profiler.h"
#include "../buffered_file_reader.h"
#include <io.h>
#else
#include "../../linux-integrated/buffered_fd_reader.h"
#endif
extern "C" {
#include "eas.h"
#include "sv_lib_table.h"
extern "C" int midibn_sv_float_filter;   // eas_wtsynth.c, standard build
#ifdef _WIN32
extern "C" const MIDIBN_SvLib midibn_sv_lib_r44k;   // bench-only 44,100 Hz build (sonivox.cmake)
#endif
}
#include "sf2_to_dls.h"
#include "sfz_to_sf2.h"   // --bank file.sfz

struct Ev { uint64_t tick; uint32_t order; uint8_t len; uint8_t b[3]; double sec; };
struct Tempo { uint64_t tick; uint32_t usq; };

static uint32_t vlq(const uint8_t*& p, const uint8_t* e) { uint32_t v = 0; while (p < e) { uint8_t c = *p++; v = (v << 7) | (c & 0x7F); if (!(c & 0x80)) break; } return v; }
#ifdef _WIN32
static double qpc_s() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
// memory of this process (private bytes = PagefileUsage), now and at its peak, for the bank-loading comparison.
static void print_mem(const char* when) {
    PROCESS_MEMORY_COUNTERS pmc{}; pmc.cb = sizeof pmc;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) return;
    std::printf("memory %s: private %.1f MB (peak %.1f MB), working set %.1f MB (peak %.1f MB)\n", when,
                pmc.PagefileUsage / 1048576.0, pmc.PeakPagefileUsage / 1048576.0, pmc.WorkingSetSize / 1048576.0, pmc.PeakWorkingSetSize / 1048576.0);
}
static double thread_cpu_s() { FILETIME a, b, k, u; GetThreadTimes(GetCurrentThread(), &a, &b, &k, &u);
    return ((double)(((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (double)(((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e7; }
#else
static double qpc_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// Linux and Android: the resident memory now and at its peak (VmRSS, VmHWM) and the data segment (VmData), from /proc/self/status.
static void print_mem(const char* when) {
    FILE* s = std::fopen("/proc/self/status", "r");
    if (!s) return;
    double rss = -1, hwm = -1, data = -1; char line[256];
    while (std::fgets(line, sizeof line, s)) {
        long kb = 0;
        if (std::sscanf(line, "VmRSS: %ld kB", &kb) == 1) rss = kb / 1024.0;
        else if (std::sscanf(line, "VmHWM: %ld kB", &kb) == 1) hwm = kb / 1024.0;
        else if (std::sscanf(line, "VmData: %ld kB", &kb) == 1) data = kb / 1024.0;
    }
    std::fclose(s);
    std::printf("memory %s: resident %.1f MB (peak %.1f MB), data %.1f MB\n", when, rss, hwm, data);
}
static double thread_cpu_s() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
#define _fseeki64 fseeko
#define _ftelli64 ftello
#endif

// a number, whole and within its range, or the program ends: a misspelt value used to be measured as 0.
static double num(const std::string& k, const std::string& v, double lo, double hi) {
    char* e = nullptr; const double d = std::strtod(v.c_str(), &e);
    if (v.empty() || *e || !(d >= lo && d <= hi)) { std::fprintf(stderr, "%s: \"%s\" is not a number from %.0f to %.0f\n", k.c_str(), v.c_str(), lo, hi); std::exit(2); }
    return d;
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: midibn-sv-bench <file.mid> [--from-ms N] [--length-ms N] [--voices N] [--reps N] [--bank file.dls|file.sf2] [--wav out.wav] [--dump-dls out.dls]\n"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // lines printed so far survive a crash
    double from_s = 0, len_s = 10; int voices = 256, reps = 1; int steal_rule = 0; bool profile = false, stream = false; long long budget_mb = 0;
    std::string bank_path, wav_path, dump_path, variant = "std";
    if (argc % 2) { std::fprintf(stderr, "option %s has no value\n", argv[argc - 1]); return 2; }   // it was passed over
    bool have_budget = false;
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string k = argv[i], v = argv[i + 1];
        if (k == "--float-filter") midibn_sv_float_filter = (int)num(k, v, 0, 1);   // 1 = pedrolcl's float filter (std build)
        else if (k == "--bank") bank_path = argv[i + 1];   // a DLS or SF2 bank instead of the built-in sounds
        else if (k == "--wav") wav_path = argv[i + 1];   // the last repetition's audio as a 16-bit stereo WAV
        else if (k == "--dump-dls") dump_path = argv[i + 1];   // the DLS image an SF2 bank converts to
        else if (k == "--budget-mb") { budget_mb = (long long)num(k, v, -1, 1e6); have_budget = true; }   // partial load budget in MB; -1 = the free memory now (available_sound_budget); 0 = none
        else if (k == "--stream") stream = num(k, v, 0, 1) != 0;   // 1 = load the bank as the players do (by position)
        else if (k == "--variant") variant = argv[i + 1];   // std (22,050 Hz stereo), mono, r16k, mono_r16k, r44k
        else if (k == "--from-ms") from_s = num(k, v, 0, 1e9) / 1000.0;
        else if (k == "--length-ms") len_s = num(k, v, 1, 1e8) / 1000.0;
        else if (k == "--steal-rule") steal_rule = (int)num(k, v, 0, 3);   // 0 Least audible (default), 1 Sonivox original, 2 Oldest note, 3 Quietest
        else if (k == "--voices") voices = (int)num(k, v, 1, 1e6);
        else if (k == "--reps") reps = (int)num(k, v, 1, 10000);
        else if (k == "--profile") profile = num(k, v, 0, 1) != 0;   // 1 = sample where the time goes (needs the .pdb)
        else { std::fprintf(stderr, "unknown option %s\n", k.c_str()); return 2; }   // these were passed over, and another variant or setting was measured than the one asked for
    }
    if (variant != "std" && variant != "mono" && variant != "r16k" && variant != "mono_r16k" && variant != "r44k") { std::fprintf(stderr, "unknown variant %s\n", variant.c_str()); return 2; }
    if (have_budget && budget_mb != 0 && !stream) { std::fprintf(stderr, "--budget-mb works only with --stream 1\n"); return 2; }
    const double to_s = from_s + len_s;
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) { std::fprintf(stderr, "cannot open\n"); return 1; }
    std::vector<uint8_t> data; { std::vector<uint8_t> buf(1 << 20); size_t n; while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) data.insert(data.end(), buf.begin(), buf.begin() + n); }
    std::fclose(f);
    if (data.size() < 14 || std::memcmp(data.data(), "MThd", 4) != 0) { std::fprintf(stderr, "not a MIDI file\n"); return 1; }
    const unsigned division = (data[12] << 8) | data[13];
    if (division == 0 || (division & 0x8000)) { std::fprintf(stderr, "this kind of time division is not supported\n"); return 1; }   // every time would have been wrong
    // pass 1: the tempo map (all tracks)
    std::vector<Tempo> tempos;
    auto walk = [&](bool collect_tempo, std::vector<Ev>* evs) {
        size_t pos = 8 + ((data[4] << 24) | (data[5] << 16) | (data[6] << 8) | data[7]);
        uint32_t order = 0;
        while (pos + 8 <= data.size()) {
            const uint32_t len = (data[pos + 4] << 24) | (data[pos + 5] << 16) | (data[pos + 6] << 8) | data[pos + 7];
            const bool trk = std::memcmp(&data[pos], "MTrk", 4) == 0;
            const uint8_t* p = &data[pos + 8]; const uint8_t* e = std::min<const uint8_t*>(p + len, data.data() + data.size());
            pos += 8 + (size_t)len;
            if (!trk) continue;
            uint64_t tick = 0; uint8_t status = 0;
            size_t ti = 0; uint64_t t0 = 0; double s0 = 0; uint32_t usq = 500000;
            while (p < e) {
                tick += vlq(p, e);
                if (p >= e) break;
                uint8_t c = *p;
                if (c == 0xFF) { p++; if (p >= e) break; uint8_t type = *p++; uint32_t l = vlq(p, e);
                    if (collect_tempo && type == 0x51 && l == 3 && p + 3 <= e) tempos.push_back({tick, (uint32_t)((p[0] << 16) | (p[1] << 8) | p[2])});
                    if (type == 0x2F) break; p += l; continue; }
                if (c == 0xF0 || c == 0xF7) { p++; uint32_t l = vlq(p, e); p += l; continue; }
                if (c & 0x80) { status = c; p++; }
                if (!status) break;
                const uint8_t hi = status & 0xF0; const int n = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
                if (p + n > e) break;
                if (evs) {
                    while (ti < tempos.size() && tempos[ti].tick <= tick) { s0 += (double)(tempos[ti].tick - t0) * usq / 1e6 / division; t0 = tempos[ti].tick; usq = tempos[ti].usq; ti++; }
                    const double sec = s0 + (double)(tick - t0) * usq / 1e6 / division;
                    const bool note = hi == 0x90 || hi == 0x80 || hi == 0xA0;
                    if (sec < to_s && (sec >= from_s || !note)) {
                        Ev ev{}; ev.tick = tick; ev.order = order; ev.len = (uint8_t)(n + 1); ev.b[0] = status; ev.b[1] = p[0]; ev.b[2] = n > 1 ? p[1] : 0; ev.sec = sec;
                        evs->push_back(ev);
                    }
                }
                order++;
                p += n;
            }
        }
    };
    walk(true, nullptr);
    std::stable_sort(tempos.begin(), tempos.end(), [](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
    std::vector<Ev> evs;
    walk(false, &evs);
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });
    data.clear(); data.shrink_to_fit();
    size_t first = 0; while (first < evs.size() && evs[first].sec < from_s) first++;
    std::printf("file: %zu messages in the window (+%zu set-up messages before it), division %u, window %.3f-%.3f s, voices %d\n",
                evs.size() - first, first, division, from_s, to_s, voices);

#ifdef _WIN32
    const MIDIBN_SvLib* lib = variant == "r44k" ? &midibn_sv_lib_r44k : variant == "mono" ? &midibn_sv_lib_mono : variant == "r16k" ? &midibn_sv_lib_r16k
                            : variant == "mono_r16k" ? &midibn_sv_lib_mono_r16k : &midibn_sv_lib_std;
#else
    if (variant == "r44k") { std::fprintf(stderr, "the 44,100 Hz copy is built for Windows only\n"); return 2; }
    const MIDIBN_SvLib* lib = variant == "mono" ? &midibn_sv_lib_mono : variant == "r16k" ? &midibn_sv_lib_r16k
                            : variant == "mono_r16k" ? &midibn_sv_lib_mono_r16k : &midibn_sv_lib_std;
#endif
    const double rate = (double)lib->sample_rate;
    std::printf("engine: %s, %d Hz, %d frames per block\n", variant.c_str(), lib->sample_rate, lib->block_frames);
    if (voices > (int)lib->MaxVoices()) std::printf("NOTE: %d voices asked for, %d is the most: measured with %d\n", voices, (int)lib->MaxVoices(), (int)lib->MaxVoices());
    if (std::none_of(evs.begin() + (std::ptrdiff_t)first, evs.end(), [](const Ev& e) { return (e.b[0] & 0xF0) == 0x90 && e.b[2] != 0; })) { std::fprintf(stderr, "no note starts in this window: no figure\n"); return 1; }   // silence was timed
    double best_total = 1e30;
    // MIDIBN_SV_GROWTIME=1 times each doubling of the per-voice tables (as the render thread does it when the
    // voice limit is raised or a note needs a voice past the end), and reports the grows during the song. Off: the output is unchanged.
    const char* gt_env = std::getenv("MIDIBN_SV_GROWTIME");
    const bool grow_time = gt_env && std::atoi(gt_env) == 1;
    if (grow_time) {
        const double block_ms = 1000.0 * lib->block_frames / rate;
        for (int cap = 64; cap < (int)lib->MaxVoices(); cap *= 2) {
            double fastest = 1e30, slowest = 0; EAS_I32 got = 0;
            for (int k = 0; k < 7; ++k) {
                EAS_DATA_HANDLE eas = nullptr; EAS_HANDLE st = nullptr;
                if (lib->Init(&eas) != EAS_SUCCESS || lib->OpenMIDIStream(eas, &st, nullptr) != EAS_SUCCESS) { std::fprintf(stderr, "EAS init failed\n"); return 1; }
                lib->SetStreamPolyphony(eas, st, cap / 2);   // room for cap voices (2 x the limit)
                EAS_I32 before = 0; lib->VoiceTables(eas, &before, nullptr);
                const double t0 = qpc_s();
                lib->SetStreamPolyphony(eas, st, cap);       // room for 2 x cap: one doubling
                const double t1 = qpc_s();
                lib->VoiceTables(eas, &got, nullptr);
                if (before != std::max(64, cap)) { std::fprintf(stderr, "grow timing: room %ld before, expected %d\n", (long)before, cap); return 1; }
                fastest = std::min(fastest, t1 - t0); slowest = std::max(slowest, t1 - t0);
                lib->CloseMIDIStream(eas, st); lib->Shutdown(eas);
            }
            std::printf("grow: %d -> %ld voices: fastest %.3f ms, slowest %.3f ms of 7 (one block is %.2f ms)\n", cap, (long)got, 1000 * fastest, 1000 * slowest, block_ms);
        }
        // the same raise as the player now makes it: the worker prepares the room (timed apart), the render thread applies
        // the limit without growing (SetStreamPolyphonyKeepRoom) and adopts the room (copies the tables in use, switches); both timed together.
        for (int cap = 64; cap < (int)lib->MaxVoices(); cap *= 2) {
            double fastest = 1e30, slowest = 0, prep_fast = 1e30, prep_slow = 0; EAS_I32 got = 0;
            for (int k = 0; k < 7; ++k) {
                EAS_DATA_HANDLE eas = nullptr; EAS_HANDLE st = nullptr;
                if (lib->Init(&eas) != EAS_SUCCESS || lib->OpenMIDIStream(eas, &st, nullptr) != EAS_SUCCESS) { std::fprintf(stderr, "EAS init failed\n"); return 1; }
                lib->SetStreamPolyphony(eas, st, cap / 2);
                EAS_I32 before = 0; lib->VoiceTables(eas, &before, nullptr);
                const double p0 = qpc_s();
                void* room = lib->PrepareVoiceRoom(2 * cap);
                const double p1 = qpc_s();
                if (!room) { std::fprintf(stderr, "adopt timing: no room for %d\n", 2 * cap); return 1; }
                const double t0 = qpc_s();
                lib->SetStreamPolyphonyKeepRoom(eas, st, cap);
                const EAS_I32 took = lib->AdoptVoiceRoom(eas, room);
                const double t1 = qpc_s();
                lib->FreeVoiceRoom(room);
                lib->VoiceTables(eas, &got, nullptr);
                if (before != std::max(64, cap) || took != 1 || got != std::min(2 * cap, (int)lib->MaxVoices())) { std::fprintf(stderr, "adopt timing: room %ld before, %ld after, adopted %ld (cap %d)\n", (long)before, (long)got, (long)took, cap); return 1; }
                fastest = std::min(fastest, t1 - t0); slowest = std::max(slowest, t1 - t0);
                prep_fast = std::min(prep_fast, p1 - p0); prep_slow = std::max(prep_slow, p1 - p0);
                lib->CloseMIDIStream(eas, st); lib->Shutdown(eas);
            }
            std::printf("adopt: %d -> %ld voices: render thread fastest %.3f ms, slowest %.3f ms of 7; worker's prepare %.3f to %.3f ms (one block is %.2f ms)\n",
                        cap, (long)got, 1000 * fastest, 1000 * slowest, 1000 * prep_fast, 1000 * prep_slow, block_ms);
        }
    }
    int status = 0;
    // the bank, read whole; an SF2 file is converted to a DLS image in memory first (as the player does).
    std::vector<uint8_t> bank_bytes;
    // --stream 1: an SF2 or DLS bank loaded as the players now load it: never read whole; the converter reads the
    // headers and presets by position, Sonivox reads the samples from the file while it copies them.
    midibn::sf2::DlsImage stream_img; midibn::sf2::ReadAtFn stream_src; FILE* stream_f = nullptr;
    if (stream && !bank_path.empty() && !midibn::sfz::is_sfz_name(bank_path)) {
        stream_f = std::fopen(bank_path.c_str(), "rb");
        if (!stream_f) { std::fprintf(stderr, "cannot open bank\n"); return 1; }
        _fseeki64(stream_f, 0, SEEK_END);
        const uint64_t n = static_cast<uint64_t>(_ftelli64(stream_f));
        // the player's own reader. A seek and fread for each of Sonivox's 32-byte requests made a load 4 to 8 times as long as the player's.
#ifdef _WIN32
        const auto file = std::make_shared<midibn::synths::BufferedFileReader>(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream_f))), n);
#else
        const auto file = std::make_shared<midibn::synths::BufferedFdReader>(fileno(stream_f), n);
#endif
        stream_src = [file](uint64_t off, void* b, size_t c) -> bool { return file->read(off, b, c); };
        uint8_t h[12] = {};
        const double t0 = qpc_s();
        if (n >= 12 && stream_src(0, h, 12) && midibn::sf2::is_sf2(h, 12)) {
            std::string err; midibn::sf2::ConvertStats st;
            if (!midibn::sf2::convert_file_to_image(stream_src, n, stream_img, err, &st,
                                                       budget_mb < 0 ? midibn::sf2::available_sound_budget() : static_cast<uint64_t>(budget_mb) << 20)) { std::fprintf(stderr, "SF2: %s\n", err.c_str()); return 1; }
            std::printf("SF2 converted in %.3f s (by position): %u presets, %u sounds, %u sample pieces, DLS image %llu bytes, of them %llu held\n",
                        qpc_s() - t0, st.presets, st.regions, st.waves, (unsigned long long)stream_img.size, (unsigned long long)stream_img.head.size());
            if (budget_mb != 0) {
                std::printf("partial load (budget %llu MB): %u of %u instruments loaded; %s\n",
                            budget_mb < 0 ? (unsigned long long)(midibn::sf2::available_sound_budget() >> 20) : (unsigned long long)budget_mb,
                            st.presets, st.presets_total, st.partial() ? midibn::sf2::partial_notice(st, "the soundfont").c_str() : "nothing left out");
            }
            std::printf("left out: %u sounds in all (%u never heard, %u sample over the 16 MB wave limit), %u presets\n",
                        st.regions_skipped, st.regions_never_heard, st.regions_too_big, st.presets_skipped);
        } else {
            stream_img = midibn::sf2::whole_file_image(n);
        }
        print_mem("after converting (by position: only the image's headers held)");
        if (!dump_path.empty()) {
            FILE* df = std::fopen(dump_path.c_str(), "wb");
            if (!df) { std::fprintf(stderr, "cannot write %s\n", dump_path.c_str()); return 1; }
            std::vector<uint8_t> chunk(1 << 20);
            for (uint64_t at = 0; df && at < stream_img.size; at += chunk.size()) {
                const size_t k = static_cast<size_t>(std::min<uint64_t>(chunk.size(), stream_img.size - at));
                if (!stream_img.read(stream_src, at, chunk.data(), k)) { std::fprintf(stderr, "image read failed at %llu\n", (unsigned long long)at); return 1; }
                std::fwrite(chunk.data(), 1, k, df);
            }
            const bool bad = std::ferror(df) != 0;
            if (std::fclose(df) != 0 || bad) { std::fprintf(stderr, "%s was not written whole\n", dump_path.c_str()); return 1; }
        }
    } else if (!bank_path.empty()) {
        FILE* bf = std::fopen(bank_path.c_str(), "rb");
        if (!bf) { std::fprintf(stderr, "cannot open bank\n"); return 1; }
        uint8_t buf[65536]; size_t got;
        while ((got = std::fread(buf, 1, sizeof buf, bf)) > 0) bank_bytes.insert(bank_bytes.end(), buf, buf + got);
        std::fclose(bf);
        print_mem("after reading the bank file");
        const double t0 = qpc_s();
        if (midibn::sfz::is_sfz_name(bank_path)) {   // an SFZ instrument becomes an SF2 image first (as the player does)
            const midibn::sfz::ReadFileFn read = [](const std::string& p, std::vector<uint8_t>& out, std::string& e) -> bool {
                FILE* sf = std::fopen(p.c_str(), "rb");
                if (!sf) { e = "it was not found or could not be opened"; return false; }
                out.clear(); uint8_t b[65536]; size_t n;
                while ((n = std::fread(b, 1, sizeof b, sf)) > 0) out.insert(out.end(), b, b + n);
                std::fclose(sf); return true;
            };
            std::vector<uint8_t> image; std::string err; midibn::sfz::ConvertStats st;
            if (!midibn::sfz::convert_to_sf2(std::string(bank_bytes.begin(), bank_bytes.end()), bank_path, read, image, err, &st)) {
                std::fprintf(stderr, "SFZ: %s\n", err.c_str()); return 1;
            }
            std::printf("SFZ converted in %.3f s: %u sounds, %u samples, %u skipped (%u release, %u round robin, %u key switch, %u compressed), %u opcode uses ignored, SF2 image %zu bytes\n",
                        qpc_s() - t0, st.regions, st.samples, st.regions_skipped, st.release_triggers, st.round_robin, st.key_switch,
                        st.compressed, st.opcodes_ignored, image.size());
            bank_bytes.swap(image);
        }
        if (midibn::sf2::is_sf2(bank_bytes.data(), bank_bytes.size())) {
            std::vector<uint8_t> dls; std::string err; midibn::sf2::ConvertStats st;
            if (!midibn::sf2::convert_to_dls(bank_bytes.data(), bank_bytes.size(), dls, err, &st)) { std::fprintf(stderr, "SF2: %s\n", err.c_str()); return 1; }
            std::printf("SF2 converted in %.3f s: %u presets, %u sounds, %u sample pieces, %u modulators ignored, %u presets and %u sounds skipped (%u of them never heard: key or velocity ranges that do not overlap), DLS image %zu bytes\n",
                        qpc_s() - t0, st.presets, st.regions, st.waves, st.modulators_ignored, st.presets_skipped, st.regions_skipped,
                        st.regions_never_heard, dls.size());
            print_mem("after converting (SF2 and DLS image both held)");
            if (!dump_path.empty()) {
                FILE* df = std::fopen(dump_path.c_str(), "wb");
                const bool ok = df && std::fwrite(dls.data(), 1, dls.size(), df) == dls.size();
                if ((df && std::fclose(df) != 0) || !ok) { std::fprintf(stderr, "%s was not written whole\n", dump_path.c_str()); return 1; }
            }
            dump_path.clear();
            bank_bytes.swap(dls);
        }
    }
    // with the built-in bank or a DLS nothing is converted, so nothing was written, and it ended with exit 0 all the same
    if (!dump_path.empty() && (!stream || bank_path.empty())) { std::fprintf(stderr, "--dump-dls needs an SF2 or SFZ bank: nothing written\n"); return 2; }
    struct Mem { const std::vector<uint8_t>* v; };
    Mem mem{&bank_bytes};
    auto read_at = [](void* h, void* dst, int off, int n) -> int {
        const std::vector<uint8_t>& v = *static_cast<Mem*>(h)->v;
        if (off < 0 || n < 0 || static_cast<size_t>(off) > v.size()) return 0;
        const size_t k = std::min(static_cast<size_t>(n), v.size() - off);
        std::memcpy(dst, v.data() + off, k); return static_cast<int>(k);
    };
    auto size_of = [](void* h) -> int { return static_cast<int>(static_cast<Mem*>(h)->v->size()); };
    midibn::sf2::ImageReader imgh(stream_img, stream_src);   // as DlsBank::load_image reads it
    auto img_read = [](void* h, void* dst, int off, int n) -> int {
        midibn::sf2::ImageReader& m = *static_cast<midibn::sf2::ImageReader*>(h);
        if (off < 0 || n < 0 || static_cast<uint64_t>(off) >= m.size()) return 0;
        const size_t k = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(n), m.size() - off));
        return m.read(static_cast<uint64_t>(off), dst, k) ? static_cast<int>(k) : 0;
    };
    auto img_size = [](void* h) -> int { return static_cast<int>(static_cast<midibn::sf2::ImageReader*>(h)->size()); };
    std::vector<EAS_PCM> wav;
    auto run = [&]() {
    for (int rep = 0; rep < reps; ++rep) {
        EAS_DATA_HANDLE eas = nullptr; EAS_HANDLE stream = nullptr;
        if (lib->Init(&eas) != EAS_SUCCESS || lib->OpenMIDIStream(eas, &stream, nullptr) != EAS_SUCCESS) { std::fprintf(stderr, "EAS init failed\n"); status = 1; return; }
        lib->SetStreamPolyphony(eas, stream, std::min(voices, (int)lib->MaxVoices()));
        lib->SetSameKeyLimit(eas, 2);
        lib->SetLimiter(eas, 1);
        lib->SetBehind(eas, 0);
        lib->SetStealRule(eas, steal_rule);   //
        void* dls = nullptr;
        if (!bank_bytes.empty() || stream_f) {
            EAS_RESULT r = 0;
            dls = stream_f ? lib->ParseDLS(img_read, img_size, &imgh, &r) : lib->ParseDLS(read_at, size_of, &mem, &r);
            if (rep == 0) std::printf("bank parsed: %s (%ld)\n", dls ? "yes" : "no", (long)r);
            // the stream keeps its own reference (as the player's dls_bank.cpp does). Without this AddRef,
            // SetStreamDLS(null) freed the bank and the ReleaseDLS below freed it again (the gm.dls segfault).
            if (dls) lib->AddRefDLS(dls);
            if (!dls || lib->SetStreamDLS(eas, stream, dls) != EAS_SUCCESS) { std::fprintf(stderr, "DLS bank refused (%ld)\n", (long)r); status = 1; return; }
            if (rep == 0) { std::printf("bank set on the stream\n"); print_mem("after Sonivox parsed the bank"); }
        }
        wav.clear();
        const int kFrames = (int)lib->block_frames; const double kBlockSec = kFrames / rate;
        std::vector<EAS_PCM> out((size_t)kFrames * 2);
        // set-up messages first (all at once), then the window block by block
        size_t next = 0;
        for (; next < first; ++next) lib->WriteMIDIStream(eas, stream, evs[next].b, evs[next].len);
        uint64_t fnv = 1469598103934665603ULL;
        double w = 0, m = 0; uint64_t block = 0, msgs = 0; long peak_voices = 0; double slowest_block = 0;
        const double c0 = thread_cpu_s(), q0 = qpc_s();
        while (true) {
            const double t_end = from_s + (block + 1) * kBlockSec;
            if (t_end > to_s + 1e-9) break;
            EAS_U32 g0 = 0; if (grow_time) lib->VoiceTables(eas, nullptr, &g0);
            const double a = qpc_s();
            while (next < evs.size() && evs[next].sec < t_end) { lib->WriteMIDIStream(eas, stream, evs[next].b, evs[next].len); next++; msgs++; }
            const double b = qpc_s();
            EAS_I32 gen = 0; const EAS_RESULT rr = lib->Render(eas, out.data(), kFrames, &gen);
            const double c = qpc_s();
            if (rr != EAS_SUCCESS || gen != kFrames) { std::fprintf(stderr, "Sonivox stopped at block %llu (result %ld, %ld frames)\n", (unsigned long long)block, (long)rr, (long)gen); status = 1; return; }   //
            w += b - a; m += c - b;
            if (grow_time) {   // a block in which a note start doubled the tables
                EAS_I32 cap = 0; EAS_U32 g1 = 0; lib->VoiceTables(eas, &cap, &g1);
                if (g1 != g0) std::printf("rep %d: block %llu: tables grew to %ld voices; hand-over + mixing of this block %.3f ms (one block is %.2f ms)\n",
                                          rep + 1, (unsigned long long)block, (long)cap, 1000 * (c - a), 1000 * kBlockSec);
                slowest_block = std::max(slowest_block, c - a);
            }
            peak_voices = std::max(peak_voices, (long)lib->StreamActiveVoices(stream));   // outside the timed part
            const uint8_t* pb = reinterpret_cast<const uint8_t*>(out.data());
            for (size_t i = 0; i < out.size() * sizeof(EAS_PCM); i++) { fnv ^= pb[i]; fnv *= 1099511628211ULL; }
            wav.insert(wav.end(), out.begin(), out.begin() + std::min<size_t>(out.size(), (size_t)gen * 2));
            block++;
        }
        const double cpu = thread_cpu_s() - c0, wall = qpc_s() - q0, song = block * kBlockSec;
        std::printf("rep %d: %llu messages, song %.2f s, hand-over %.3f s, mixing %.3f s, thread CPU %.3f s (%.1f %% of one core per song second), wall %.3f s, audio checksum %016llx\n",
                    rep + 1, (unsigned long long)msgs, song, w, m, cpu, song > 0 ? 100.0 * cpu / song : 0.0, wall, (unsigned long long)fnv);
        std::printf("rep %d: most voices sounding at a block end: %ld\n", rep + 1, peak_voices);
        if (grow_time) {
            EAS_I32 cap = 0; EAS_U32 grows = 0; lib->VoiceTables(eas, &cap, &grows);
            std::printf("rep %d: voice tables after the song: room %ld voices, %lu grows at note starts, slowest block %.3f ms (one block is %.2f ms)\n",
                        rep + 1, (long)cap, (unsigned long)grows, 1000 * slowest_block, 1000 * kBlockSec);
        }
        best_total = std::min(best_total, w + m);
        if (dls) lib->SetStreamDLS(eas, stream, nullptr);
        lib->CloseMIDIStream(eas, stream); lib->Shutdown(eas);
        if (dls) lib->ReleaseDLS(dls);
    }
    };
#ifdef _WIN32
    if (profile) {   // the work on its own thread; the sampler samples every thread but this one
        midibn::tools::SamplingProfiler prof;
        prof.start(GetCurrentThreadId(), 100);
        std::thread t(run); t.join();
        prof.stop();
        if (!prof.report(40)) std::printf("profile unavailable (dbghelp)\n");
    } else {
        run();
    }
#else
    if (profile) std::printf("profile unavailable (Windows only)\n");
    run();
#endif
    if (status) return status;
    std::printf("best hand-over + mixing: %.3f s\n", best_total);
    print_mem("at the end");
    int peak = 0; size_t nonzero = 0;
    for (EAS_PCM s : wav) { peak = std::max(peak, std::abs((int)s)); if (s) nonzero++; }
    std::printf("audio: %zu frames (%.3f s at %.0f), peak %d, non-zero samples %zu\n", wav.size() / 2, wav.size() / 2 / rate, rate, peak, nonzero);
    if (!wav_path.empty()) {
        FILE* wf = std::fopen(wav_path.c_str(), "wb");
        if (!wf) { std::fprintf(stderr, "cannot write wav\n"); return 1; }
        const uint32_t bytes = (uint32_t)(wav.size() * 2), wrate = (uint32_t)rate;
        auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, wf); };
        auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, wf); };
        std::fwrite("RIFF", 1, 4, wf); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, wf); w32(16); w16(1); w16(2); w32(wrate); w32(wrate * 4); w16(4); w16(16);
        std::fwrite("data", 1, 4, wf); w32(bytes); std::fwrite(wav.data(), 2, wav.size(), wf);
        const bool bad = std::ferror(wf) != 0;
        if (std::fclose(wf) != 0 || bad) { std::fprintf(stderr, "the wav was not written whole\n"); return 1; }   //
    }
    return 0;
}
