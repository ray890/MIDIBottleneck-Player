// "some additional performance benchmarks/comparisons"): the Sonivox render benchmark of the Windows 98
// programs. `--bench-sonivox FILE.MID OUT.TXT` (main.cpp) renders the song offline, as fast as the processor can, at several voice
// limits, with the player's own Sonivox settings (output limiter on, reverb off, volume 100 %), and writes for each limit the
// processor time per second of audio. No sound device, no window; the song file is only read. The same code runs in all three
// programs (standard, lean 1, lean 2), so their figures compare directly; the program's own Sonivox is named in the file.
// The profile build (Windows 10 only; w98_sonivox_prof.h) adds where the time goes inside Sonivox.
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "eas.h"
#include "eas_reverb.h"
EAS_RESULT MIDIBN_SetStreamPolyphony(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);
void MIDIBN_SetLimiter(EAS_DATA_HANDLE pEASData, EAS_I32 on);
void MIDIBN_VoiceCounters(EAS_DATA_HANDLE pEASData, EAS_U32* out);
extern const int midibn_sonivox_lean_build;   // sonivox_midi_stream.c: 0 standard, 1 lean 1, 2 lean 2
unsigned long long midibn_prof_cycles[16] = {0};   // filled only by the profile build of Sonivox (w98_sonivox_prof.h)
}

namespace {

struct Ev { unsigned long long tick; unsigned order; unsigned char len, b[3]; double sec; };
struct Tempo { unsigned long long tick; unsigned usq; };

unsigned vlq(const unsigned char*& p, const unsigned char* e)
{
    unsigned v = 0;
    while (p < e) { unsigned char c = *p++; v = (v << 7) | (c & 0x7F); if (!(c & 0x80)) break; }
    return v;
}

bool load_song(const std::wstring& path, std::vector<Ev>& evs, std::string& error)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { error = "cannot open the song file"; return false; }
    const DWORD size = GetFileSize(f, nullptr);
    std::vector<unsigned char> data(size == INVALID_FILE_SIZE ? 0 : size);
    DWORD got = 0;
    const BOOL ok = data.empty() ? FALSE : ReadFile(f, data.data(), static_cast<DWORD>(data.size()), &got, nullptr);
    CloseHandle(f);
    if (!ok || got != data.size() || data.size() < 14 || std::memcmp(data.data(), "MThd", 4) != 0) { error = "not a MIDI file"; return false; }
    const unsigned division = (data[12] << 8) | data[13];
    if (division == 0 || (division & 0x8000)) { error = "unsupported time division"; return false; }
    std::vector<Tempo> tempos;
    // a length in a damaged file can be larger than the file; added to a place, it went past the 32-bit range.
    const size_t header = (static_cast<size_t>(data[4]) << 24) | (data[5] << 16) | (data[6] << 8) | data[7];
    if (header > data.size() - 8) { error = "the song file is cut short"; return false; }
    size_t pos = 8 + header;
    unsigned order = 0;
    while (data.size() - pos >= 8) {
        const size_t told = (static_cast<size_t>(data[pos + 4]) << 24) | (data[pos + 5] << 16) | (data[pos + 6] << 8) | data[pos + 7];
        const bool trk = std::memcmp(&data[pos], "MTrk", 4) == 0;
        const size_t len = std::min(told, data.size() - pos - 8);
        const unsigned char* p = data.data() + pos + 8;
        const unsigned char* e = p + len;
        pos += 8 + len;
        if (!trk) continue;
        unsigned long long tick = 0; unsigned char status = 0;
        while (p < e) {
            tick += vlq(p, e);
            if (p >= e) break;
            const unsigned char c = *p;
            if (c == 0xFF) {
                p++; if (p >= e) break;
                const unsigned char type = *p++; const unsigned l = vlq(p, e);
                if (type == 0x51 && l == 3 && e - p >= 3) tempos.push_back({tick, static_cast<unsigned>((p[0] << 16) | (p[1] << 8) | p[2])});
                if (type == 0x2F || l > static_cast<size_t>(e - p)) break;
                p += l; continue;
            }
            if (c == 0xF0 || c == 0xF7) { p++; const unsigned l = vlq(p, e); if (l > static_cast<size_t>(e - p)) break; p += l; continue; }
            if (c & 0x80) { status = c; p++; }
            if (!status) break;
            const unsigned char hi = status & 0xF0; const int n = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
            if (e - p < n) break;
            Ev ev{}; ev.tick = tick; ev.order = order++; ev.len = static_cast<unsigned char>(n + 1);
            ev.b[0] = status; ev.b[1] = p[0]; ev.b[2] = n > 1 ? p[1] : 0;
            p += n; evs.push_back(ev);
        }
    }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.tick < b.tick; });
    std::stable_sort(tempos.begin(), tempos.end(), [](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
    size_t ti = 0; unsigned long long t0 = 0; double s0 = 0; unsigned usq = 500000;
    for (Ev& ev : evs) {
        while (ti < tempos.size() && tempos[ti].tick <= ev.tick) {
            s0 += static_cast<double>(tempos[ti].tick - t0) * usq / 1e6 / division; t0 = tempos[ti].tick; usq = tempos[ti].usq; ti++;
        }
        ev.sec = s0 + static_cast<double>(ev.tick - t0) * usq / 1e6 / division;
    }
    if (evs.empty()) { error = "the song has no notes"; return false; }
    return true;
}

double qpc_ms()
{
    static LARGE_INTEGER freq = {};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return freq.QuadPart ? static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart) : GetTickCount();
}

#ifdef MIDIBN_SONIVOX_PROFILE
unsigned long long rdtsc_now() { unsigned long long t; __asm__ __volatile__("rdtsc" : "=A"(t)); return t; }
#endif

struct Pass {
    double render_ms = 0, write_ms = 0, audio_s = 0, worst_second_pct = 0;
    unsigned long cut = 0;
    unsigned long long checksum = 1469598103934665603ULL;
    unsigned long long cycles = 0;   // profile build: EAS_Render in processor cycles
    bool ok = false;
};

// Renders `song` (or silence when null) for up to max_s seconds of audio at `voices` (0 = the build's own maximum).
Pass run_pass(const std::vector<Ev>* song, int voices, double max_s, bool reverb)
{
    Pass r;
    EAS_DATA_HANDLE eas = nullptr; EAS_HANDLE stream = nullptr;
    if (EAS_Init(&eas) != EAS_SUCCESS) return r;
    if (EAS_OpenMIDIStream(eas, &stream, nullptr) != EAS_SUCCESS) { EAS_Shutdown(eas); return r; }
    if (voices > 0) MIDIBN_SetStreamPolyphony(eas, stream, voices);
    MIDIBN_SetLimiter(eas, 1);   // the player's default
    EAS_SetParameter(eas, EAS_MODULE_REVERB, EAS_PARAM_REVERB_PRESET, 1);
    EAS_SetParameter(eas, EAS_MODULE_REVERB, EAS_PARAM_REVERB_BYPASS, reverb ? 0 : 1);
    const S_EAS_LIB_CONFIG* cfg = EAS_Config();
    const int frames = cfg ? cfg->mixBufferSize : 128;
    const int channels = cfg ? cfg->numChannels : 2;
    const double rate = cfg ? cfg->sampleRate : 22050;
    const double block_s = frames / rate;
    std::vector<EAS_PCM> out(static_cast<size_t>(frames) * 2);
    const double end_s = song ? std::min(max_s, song->back().sec + 2.0) : max_s;
    size_t next = 0; unsigned long long block = 0;
    double second_ms = 0; int second = 0;
    for (;;) {
        const double t_end = (block + 1) * block_s;
        if (t_end > end_s) break;
        const double t0 = qpc_ms();
        if (song) {
            while (next < song->size() && (*song)[next].sec < t_end) {
                const Ev& ev = (*song)[next++];
                EAS_WriteMIDIStream(eas, stream, const_cast<EAS_U8*>(ev.b), ev.len);
            }
        }
        const double t1 = qpc_ms();
#ifdef MIDIBN_SONIVOX_PROFILE
        const unsigned long long c0 = rdtsc_now();
#endif
        EAS_I32 gen = 0;
        EAS_Render(eas, out.data(), frames, &gen);
#ifdef MIDIBN_SONIVOX_PROFILE
        r.cycles += rdtsc_now() - c0;
#endif
        const double t2 = qpc_ms();
        r.write_ms += t1 - t0; r.render_ms += t2 - t1; second_ms += t2 - t0;
        const unsigned char* pb = reinterpret_cast<const unsigned char*>(out.data());
        for (size_t i = 0, n = static_cast<size_t>(frames) * channels * sizeof(EAS_PCM); i < n; i++) { r.checksum ^= pb[i]; r.checksum *= 1099511628211ULL; }
        block++;
        if (static_cast<int>(block * block_s) > second) {
            r.worst_second_pct = std::max(r.worst_second_pct, second_ms / 10.0);   // ms in one second of audio -> percent
            second_ms = 0; second++;
        }
    }
    r.audio_s = block * block_s;
    EAS_U32 vc[5] = {0, 0, 0, 0, 0};
    MIDIBN_VoiceCounters(eas, vc);
    r.cut = vc[0];
    EAS_CloseMIDIStream(eas, stream);
    EAS_Shutdown(eas);
    r.ok = r.audio_s > 0;
    return r;
}

bool write_text(const std::wstring& path, const std::string& text)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(f);
    return ok && written == text.size();
}

std::string fmt(const char* f, double a = 0, double b = 0, double c = 0, double d = 0, double e = 0)
{
    char buf[400];
    std::snprintf(buf, sizeof buf, f, a, b, c, d, e);
    return buf;
}

std::string pass_line(const char* label, const Pass& p)
{
    if (!p.ok) return std::string(label) + ": failed (Sonivox did not start)\r\n";
    char buf[400];
    std::snprintf(buf, sizeof buf, "%s: %.1f ms of processor time per second of audio (%.1f %% of real time; busiest second %.1f %%),"
                  " hand-over %.2f ms per second, %.0f s of audio, voices cut %lu, audio checksum %08lx%08lx\r\n",
                  label, p.render_ms / p.audio_s, p.render_ms / p.audio_s / 10.0, p.worst_second_pct, p.write_ms / p.audio_s, p.audio_s, p.cut,
                  static_cast<unsigned long>(p.checksum >> 32), static_cast<unsigned long>(p.checksum & 0xFFFFFFFFu));
    return buf;
}

#ifdef MIDIBN_SONIVOX_PROFILE
std::string profile_lines(const Pass& p, const unsigned long long* c)
{
    const double total = p.cycles ? static_cast<double>(p.cycles) : 1.0;
    const unsigned long long interp = c[4], filter = c[5], gain = c[6], voices = c[3], post = c[7];
    const unsigned long long control = voices > interp + filter + gain ? voices - interp - filter - gain : 0;
    const unsigned long long post_rest = post > c[8] + c[9] + c[10] + c[11] ? post - c[8] - c[9] - c[10] - c[11] : 0;
    const unsigned long long known = c[1] + voices + post;
    const unsigned long long other = p.cycles > known ? p.cycles - known : 0;
    std::string s = "    where the time goes (share of Sonivox's mixing time, processor cycles):\r\n";
    s += fmt("      wavetable read + interpolation %.1f %%, per-voice filter %.1f %%, voice gain + stereo placement into the mix %.1f %%\r\n",
             100.0 * interp / total, 100.0 * filter / total, 100.0 * gain / total);
    s += fmt("      voice control (envelopes, LFO, filter and gain settings, voice loop) %.1f %%, clearing the mix %.1f %%, parse + other %.1f %%\r\n",
             100.0 * control / total, 100.0 * c[1] / total, 100.0 * other / total);
    s += fmt("      after the voices: reverb %.1f %%, fine volume %.1f %%, peak meter %.1f %%, limiter + 16-bit output %.1f %%, master volume %.1f %%\r\n",
             100.0 * c[8] / total, 100.0 * c[10] / total, 100.0 * c[11] / total, 100.0 * c[9] / total, 100.0 * post_rest / total);
    s += fmt("      cycles per audio block (128 frames): %.0f\r\n", total / (p.audio_s * 22050.0 / 128.0));
    return s;
}
#endif

// figures for planning a software FM synth core. A tiny standalone 2-operator integer FM voice (1,024-entry 16-bit sine
// table, 32-bit phase accumulators, modulator at twice the carrier frequency, linear decaying envelope scaling the modulation depth
// and the level, voices summed in a 32-bit mix and clipped to 16 bits). Integer only, no floating point in the loop. 8 voices for
// 2 s of audio at the given rate; returns microseconds of processor time per voice-sample.
double fm_loop_us_per_voice_sample(int rate)
{
    static short sine[1024]; static bool ready = false;
    if (!ready) { for (int i = 0; i < 1024; i++) sine[i] = static_cast<short>(32767.0 * std::sin(i * 6.283185307179586 / 1024.0)); ready = true; }
    const int voices = 8; const int total = rate;   // 1 s of audio (keeps a 486 under about 8 s for both rates)
    unsigned pc[8], pm[8], ic[8], im[8]; int env[8];
    for (int v = 0; v < voices; v++) { pc[v] = 0; pm[v] = 0; ic[v] = static_cast<unsigned>((220.0 + 55.0 * v) * 4294967296.0 / rate); im[v] = ic[v] * 2; env[v] = 32767 - v * 1000; }
    volatile unsigned long long sink = 0;
    unsigned long long sum = 0;
    const double t0 = qpc_ms();
    int reps = 0; double ms = 0;   // repeat the second until at least 300 ms were timed (a fast PC would otherwise time less than a clock tick)
    do {
    for (int n = 0; n < total; n++) {
        int mix = 0;
        for (int v = 0; v < voices; v++) {
            const int m = sine[pm[v] >> 22];
            const int mod = (m * env[v]) >> 20;                  // phase offset, +-1,023 table steps at full envelope
            const int c = sine[((pc[v] >> 22) + static_cast<unsigned>(mod)) & 1023];
            mix += (c * env[v]) >> 18;                           // 8 voices fit in 16 bits
            pc[v] += ic[v]; pm[v] += im[v];
            if (--env[v] < 0) env[v] = 32767;                   // linear decay, restarts
        }
        if (mix > 32767) mix = 32767; else if (mix < -32768) mix = -32768;
        sum += static_cast<unsigned>(mix) & 0xFFFFu; sum *= 1099511628211ULL;
    }
    reps++; ms = qpc_ms() - t0;
    } while (ms < 300.0 && reps < 2000);
    sink = sum;
    return ms * 1000.0 / (static_cast<double>(total) * voices * reps);
}

// Sonivox's cost per voice-sample: 16 sustained notes (strings) rendered for 4 s (60 s on a fast PC), minus the silence run, over the voice-samples.
std::string sonivox_voice_cost(const Pass& idle)
{
    std::vector<Ev> song;
    { Ev e{}; e.sec = 0; e.len = 2; e.b[0] = 0xC0; e.b[1] = 48; song.push_back(e); }   // program 48, strings
    for (int k = 0; k < 16; k++) { Ev e{}; e.sec = 0; e.len = 3; e.b[0] = 0x90; e.b[1] = static_cast<unsigned char>(40 + k * 3); e.b[2] = 100; song.push_back(e); }
    { Ev e{}; e.sec = 60.0; e.len = 3; e.b[0] = 0xB0; e.b[1] = 7; e.b[2] = 100; song.push_back(e); }
    Pass p = run_pass(&song, 16, 4.0, false);
    if (p.ok && p.render_ms < 300.0) p = run_pass(&song, 16, 60.0, false);   // a fast PC: more audio, so the time is well above the clock resolution
    if (!p.ok || !idle.ok) return "Sonivox cost per voice: not measured\r\n";
    const double extra_ms_per_s = p.render_ms / p.audio_s - idle.render_ms / idle.audio_s;
    const double rate = EAS_Config() ? EAS_Config()->sampleRate : 22050;
    return fmt("Sonivox cost per voice: %.1f ms per second of audio for 16 sustained voices over silence (strings) = %.3f microseconds per voice per output sample "
               "(%.0f Hz, stereo, limiter on; voices cut %.0f)\r\n", extra_ms_per_s, extra_ms_per_s * 1000.0 / (16.0 * rate), rate, static_cast<double>(p.cut));
}

std::string fm_figures()
{
    std::string s = "\r\nFigures for FM core planning (integer 2-operator FM voice, 1,024-entry sine table, linear envelope, 8 voices for 1 s of audio):\r\n";
    const int rates[2] = {22050, 44100};
    for (int i = 0; i < 2; i++) {
        const double us = fm_loop_us_per_voice_sample(rates[i]);
        const double ms_per_voice_second = us * rates[i] / 1000.0;
        s += fmt("  %.0f Hz: %.4f microseconds per voice per output sample = %.1f ms of processor time per voice per second of audio"
                 " (%.0f voices would fill 100 %% of real time; one voice uses %.2f %%)\r\n",
                 static_cast<double>(rates[i]), us, ms_per_voice_second, ms_per_voice_second > 0 ? 1000.0 / ms_per_voice_second : 0.0, ms_per_voice_second / 10.0);
    }
    return s;
}

}  // namespace

// voices_list: comma-separated limits (empty: 4,8,16,32,64); budget_s: stop starting new passes after this many seconds;
// max_song_s: render at most this much of the song (0 = all). Returns 0 when the file was written.
int w98_bench_sonivox(const std::wstring& midi, const std::wstring& out_path, const std::string& machine, const std::wstring& voices_list,
                      int budget_s, double max_song_s)
{
    std::string text = "MIDIBottleneck Player 9x Sonivox render benchmark (offline, as fast as possible)\r\n";
    const int lean = midibn_sonivox_lean_build;
    text += std::string("Program: ") + (lean == 2 ? "lean 2 Sonivox (per-voice filter off; silent blocks and the steady volume skipped in the final mix)"
                                       : lean == 1 ? "lean Sonivox (lean 1: per-voice filter off)" : "standard Sonivox") + "\r\n";
    text += "Processor: " + machine + "\r\n";
    const S_EAS_LIB_CONFIG* cfg = EAS_Config();
    if (cfg) text += fmt("Sonivox: %.0f Hz, %.0f channel(s), %.0f frames per block; settings as the player's defaults (limiter on, reverb off, volume 100 %%)\r\n",
                         cfg->sampleRate, cfg->numChannels, cfg->mixBufferSize);
    std::vector<Ev> song; std::string error;
    if (!load_song(midi, song, error)) { text += "Song: " + error + "\r\n"; write_text(out_path, text); return 2; }
    const double song_s = max_song_s > 0 ? std::min(max_song_s, song.back().sec + 2.0) : song.back().sec + 2.0;
    text += fmt("Song: %.0f messages, %.1f s long; rendered: %.1f s per pass\r\n", static_cast<double>(song.size()), song.back().sec, song_s);
    text += "Figures: processor time Sonivox needs per second of audio; 1000 ms = exactly real time (the program could not keep up)\r\n\r\n";
    write_text(out_path, text);
    const double start = qpc_ms();
    std::vector<int> voices;
    {
        std::wstring v = voices_list.empty() ? L"4,8,16,32,64" : voices_list;
        int cur = 0; bool any = false;
        for (wchar_t ch : v + L",") {
            if (ch >= L'0' && ch <= L'9') { cur = cur * 10 + (ch - L'0'); any = true; }
            else if (any) { voices.push_back(cur); cur = 0; any = false; }
        }
    }
    std::memset(midibn_prof_cycles, 0, sizeof midibn_prof_cycles);
    Pass idle = run_pass(nullptr, 0, 10.0, false);
    text += pass_line("silence (no notes, 10 s): fixed cost", idle);
#ifdef MIDIBN_SONIVOX_PROFILE
    text += profile_lines(idle, midibn_prof_cycles);
#endif
    text += sonivox_voice_cost(idle);
    write_text(out_path, text);
    for (size_t i = 0; i < voices.size(); ++i) {
        const std::string label = "song, " + std::to_string(voices[i]) + " voices";
        if (i > 0 && (qpc_ms() - start) / 1000.0 > budget_s) { text += label + ": not run (time budget of " + std::to_string(budget_s) + " s used up)\r\n"; continue; }
        std::memset(midibn_prof_cycles, 0, sizeof midibn_prof_cycles);
        const Pass p = run_pass(&song, voices[i], song_s, false);
        text += pass_line(label.c_str(), p);
#ifdef MIDIBN_SONIVOX_PROFILE
        text += profile_lines(p, midibn_prof_cycles);
#endif
        write_text(out_path, text);
    }
    if (!voices.empty()) {
        const std::string label = "song, " + std::to_string(voices[0]) + " voices, reverb on (the player's Reverb tick box)";
        if ((qpc_ms() - start) / 1000.0 > budget_s) text += label + ": not run (time budget used up)\r\n";
        else {
            std::memset(midibn_prof_cycles, 0, sizeof midibn_prof_cycles);
            const Pass p = run_pass(&song, voices[0], song_s, true);
            text += pass_line(label.c_str(), p);
#ifdef MIDIBN_SONIVOX_PROFILE
            text += profile_lines(p, midibn_prof_cycles);
#endif
        }
    }
    text += fm_figures();
    text += fmt("\r\nBenchmark time: %.1f s\r\n", (qpc_ms() - start) / 1000.0);
    return write_text(out_path, text) ? 0 : 3;
}
