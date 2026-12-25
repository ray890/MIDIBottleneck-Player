// measurement only (never a pass/fail test, never part of the unit tests). Plays a MIDI file through the built-in
// Sonivox synth offline, as fast as it can, with every message handed over at its song time (nothing dropped, nothing late, as
// Wait does when it keeps up), and records per second of song time:
//   events   MIDI messages handed to Sonivox in that second
//   voices   sounding voices (mean and peak over the second's audio blocks), split into "held" (start/play) and "releasing"
//   write    time to hand that second's messages to Sonivox (EAS_WriteMIDIStream), as a percentage of one second
//   mix      time to mix that second's audio (EAS_Render), as a percentage of one second
// "render time %" in the app is (hand-over + mixing) / audio length, so write + mix here is the same figure measured offline.
//   synthperf-measure <file.mid> [voice limit (default the build maximum)] [voices per key (0 = no limit, default 0)] [seconds]
//        [0 (default) = the product's behaviour: while all voices are busy and the synth is behind (see below) the
//         voice to cut is chosen by the cheaper rule; 1 = never tell the synth it is behind (the older, full comparison)]
//        [WAV file to write] [WAV from second] [WAV to second]  [limiter 0/1] [volume percent, limiter on only] [DLS file path, read in place]
// "Behind" = hand-over + mixing time of the last 17 audio blocks (about 0.1 s of sound) was more than that sound's length (render
// time over 100 %, the figure the app shows) AND at least one voice was cut in those blocks (all voices busy). The final lines give an audio checksum (FNV-1a of every sample) and the burst summary.
// The file is only opened for reading. Build: synthperf_measure_build.sh (after build-host.sh).
extern "C" {
#include "eas.h"
#include "eas_data.h"
#include "eas_synth.h"
EAS_RESULT MIDIBN_SetStreamPolyphony(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);
void MIDIBN_SetLimiter(EAS_DATA_HANDLE pEASData, EAS_I32 on);
void MIDIBN_SetBehind(EAS_DATA_HANDLE pEASData, EAS_I32 behind);
void MIDIBN_SetSameKeyLimit(EAS_DATA_HANDLE pEASData, EAS_I32 limit);
EAS_I32 MIDIBN_MaxVoices(void);
EAS_RESULT MIDIBN_SetMasterVolume(EAS_DATA_HANDLE pEASData, EAS_I32 volume);
void MIDIBN_SetFineGain(EAS_DATA_HANDLE pEASData, EAS_I32 target, EAS_I32 current);
EAS_U32 MIDIBN_TakePrePeak(EAS_DATA_HANDLE pEASData);
}
#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include "dls_bank.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

typedef std::chrono::steady_clock Clock;
static double now_us() { return std::chrono::duration<double, std::micro>(Clock::now().time_since_epoch()).count(); }

struct Ev { uint64_t tick; uint32_t order; uint8_t len; uint8_t b[3]; double sec; };
struct Tempo { uint64_t tick; uint32_t usq; };

static uint32_t vlq(const uint8_t*& p, const uint8_t* e) { uint32_t v = 0; while (p < e) { uint8_t c = *p++; v = (v << 7) | (c & 0x7F); if (!(c & 0x80)) break; } return v; }

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: synthperf-measure <file.mid> [voices] [per key] [seconds]\n"); return 2; }
    const int voices = argc > 2 ? std::atoi(argv[2]) : MIDIBN_MaxVoices();
    const int per_key = argc > 3 ? std::atoi(argv[3]) : 0;
    const double max_sec = argc > 4 ? std::atof(argv[4]) : 1e9;
    const int burst_flags = argc > 5 ? std::atoi(argv[5]) : 0;
    const char* wav_path = argc > 6 && argv[6][0] ? argv[6] : nullptr;
    const double wav_from = argc > 7 ? std::atof(argv[7]) : 0, wav_to = argc > 8 ? std::atof(argv[8]) : 0;
    const double volume = argc > 10 ? std::atof(argv[10]) : 100;   // 10th: volume percent as the player's volume box (limiter on: master 1 dB steps + fine gain, as sonivox_synth.cpp)
    const char* dls_path = argc > 11 && argv[11][0] ? argv[11] : nullptr;   // 11th: DLS or SF2 file read in place (never copied)
    const int limiter = argc > 8 + 1 ? std::atoi(argv[9]) : 0;   // 9th argument: 1 = the product's output limiter on (as the player's default), for listening clips
    std::vector<EAS_PCM> wav;
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) { std::fprintf(stderr, "cannot open\n"); return 1; }
    std::vector<uint8_t> data; { uint8_t buf[1 << 16]; size_t n; while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n); }
    std::fclose(f);
    if (data.size() < 14 || std::memcmp(data.data(), "MThd", 4) != 0) { std::fprintf(stderr, "not a MIDI file\n"); return 1; }
    const unsigned division = (data[12] << 8) | data[13];
    std::vector<Ev> evs; std::vector<Tempo> tempos; evs.reserve(12000000);
    size_t pos = 8 + ((data[4] << 24) | (data[5] << 16) | (data[6] << 8) | data[7]);
    uint32_t order = 0;
    while (pos + 8 <= data.size()) {
        const uint32_t len = (data[pos + 4] << 24) | (data[pos + 5] << 16) | (data[pos + 6] << 8) | data[pos + 7];
        const bool trk = std::memcmp(&data[pos], "MTrk", 4) == 0;
        const uint8_t* p = &data[pos + 8]; const uint8_t* e = std::min<const uint8_t*>(p + len, data.data() + data.size());
        pos += 8 + len;
        if (!trk) continue;
        uint64_t tick = 0; uint8_t status = 0;
        while (p < e) {
            tick += vlq(p, e);
            if (p >= e) break;
            uint8_t c = *p;
            if (c == 0xFF) { p++; if (p >= e) break; uint8_t type = *p++; uint32_t l = vlq(p, e);
                if (type == 0x51 && l == 3 && p + 3 <= e) tempos.push_back({tick, (uint32_t)((p[0] << 16) | (p[1] << 8) | p[2])});
                if (type == 0x2F) break; p += l; continue; }
            if (c == 0xF0 || c == 0xF7) { p++; uint32_t l = vlq(p, e); p += l; continue; }
            if (c & 0x80) { status = c; p++; }
            if (!status) break;
            const uint8_t hi = status & 0xF0; const int n = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
            if (p + n > e) break;
            Ev ev{}; ev.tick = tick; ev.order = order++; ev.len = (uint8_t)(n + 1); ev.b[0] = status; ev.b[1] = p[0]; ev.b[2] = n > 1 ? p[1] : 0;
            p += n; evs.push_back(ev);
        }
    }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.tick < b.tick; });
    std::stable_sort(tempos.begin(), tempos.end(), [](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
    { size_t ti = 0; uint64_t t0 = 0; double s0 = 0; uint32_t usq = 500000;
      for (Ev& ev : evs) { while (ti < tempos.size() && tempos[ti].tick <= ev.tick) { s0 += (double)(tempos[ti].tick - t0) * usq / 1e6 / division; t0 = tempos[ti].tick; usq = tempos[ti].usq; ti++; }
                           ev.sec = s0 + (double)(ev.tick - t0) * usq / 1e6 / division; } }
    std::printf("file: %zu messages, %zu tempo changes, division %u, length %.1f s; voice limit %d, voices per key %d\n",
                evs.size(), tempos.size(), division, evs.empty() ? 0.0 : evs.back().sec, voices, per_key);

    EAS_DATA_HANDLE eas = nullptr; EAS_HANDLE stream = nullptr;
    if (EAS_Init(&eas) != EAS_SUCCESS || EAS_OpenMIDIStream(eas, &stream, nullptr) != EAS_SUCCESS) { std::fprintf(stderr, "EAS init failed\n"); return 1; }
    MIDIBN_SetStreamPolyphony(eas, stream, voices);
    MIDIBN_SetSameKeyLimit(eas, per_key);
    if (limiter) MIDIBN_SetLimiter(eas, 1);
    if (volume != 100 && limiter) {   // same arithmetic as sonivox_synth.cpp (master = 90 + ceil(dB), fine gain = the rest)
        int master = 90 + (int)std::ceil(20.0 * std::log10(volume / 100.0) - 1e-9); master = master < 50 ? 50 : (master > 100 ? 100 : master);   // below master 50 (1 percent) Sonivox's 16-bit master gain rounds to silence; the fine gain takes the rest (it accepts any value), so fractional percents below 1 work here
        MIDIBN_SetMasterVolume(eas, master);
        const long target = std::lround(volume / 100.0 / std::pow(10.0, (master - 90) / 20.0) * 65536.0);
        MIDIBN_SetFineGain(eas, (EAS_I32)target, (EAS_I32)target);
    }
    midibn::android::DlsBank dls_bank;
    if (dls_path) {
        int fd = open(dls_path, O_RDONLY); std::string err;
        const size_t len = std::strlen(dls_path);
        const off_t size = fd < 0 ? 0 : lseek(fd, 0, SEEK_END);
        const midibn::sf2::ReadAtFn read_at = [fd](uint64_t o, void* p, size_t n) -> bool { return pread(fd, p, n, static_cast<off_t>(o)) == static_cast<ssize_t>(n); };
        const bool is_sf2 = len > 4 && std::strcmp(dls_path + len - 4, ".sf2") == 0;   // an SF2 file goes through the player's converter
        if (fd < 0) err = "The file could not be opened.";
        if (fd < 0 || !(is_sf2 ? dls_bank.load_sf2(read_at, static_cast<uint64_t>(size), dls_path, err) : dls_bank.load_fd(fd, dls_path, err) == midibn::android::DlsBank::kLoaded)) {
            std::fprintf(stderr, "DLS load failed: %s\n", err.c_str()); return 1; }
        close(fd); dls_bank.install(eas, stream, &midibn_sv_lib_std); std::printf("DLS loaded in place: %s\n", dls_path);
    }
    EAS_U32 wav_prepeak = 0;
    S_VOICE_MGR* vm = eas->pVoiceMgr;

    const int kFrames = 128; const double kBlockSec = kFrames / 22050.0;
    std::vector<EAS_PCM> out(kFrames * 2);
    std::printf("second,events,mean_voices,peak_voices,mean_held,mean_releasing,noteon_vel_mean,write_pct,mix_pct,total_pct,mix_us_per_voice_block\n");
    size_t next = 0; uint64_t block = 0;
    int sec = 0; double w_us = 0, m_us = 0, vsum = 0, hsum = 0, rsum = 0; long events = 0, vpeak = 0, blocks = 0, ons = 0, velsum = 0;
    double total_w = 0, total_m = 0;
    uint64_t fnv = 1469598103934665603ULL;
    const int kWin = 17; double win[kWin] = {0}; double win_sum = 0; long behind_blocks = 0;
    unsigned long stolen_win[kWin] = {0}; unsigned long stolen_prev = vm->midibnStolen;
    double burst_peak = 0, burst_sum = 0, burst_wpeak = 0, burst_wsum = 0, song_peak = 0; int burst_n = 0;
    while (true) {
        const double t_end = (block + 1) * kBlockSec;
        if (next >= evs.size() && t_end > evs.back().sec + 5) break;
        if (t_end > max_sec) break;
        double t0 = now_us();
        while (next < evs.size() && evs[next].sec < t_end) {
            Ev& ev = evs[next++];
            EAS_WriteMIDIStream(eas, stream, ev.b, ev.len);
            events++;
            if ((ev.b[0] & 0xF0) == 0x90 && ev.b[2]) { ons++; velsum += ev.b[2]; }
        }
        double t1 = now_us();
        EAS_I32 gen = 0; EAS_Render(eas, out.data(), kFrames, &gen);
        double t2 = now_us();
        w_us += t1 - t0; m_us += t2 - t1;
        { const uint8_t* pb = reinterpret_cast<const uint8_t*>(out.data());
          for (size_t i = 0; i < out.size() * sizeof(EAS_PCM); i++) { fnv ^= pb[i]; fnv *= 1099511628211ULL; } }
        { const EAS_U32 pp = MIDIBN_TakePrePeak(eas); if (block * kBlockSec >= wav_from && block * kBlockSec < wav_to) wav_prepeak = std::max(wav_prepeak, pp); }
        if (wav_path && block * kBlockSec >= wav_from && block * kBlockSec < wav_to) wav.insert(wav.end(), out.begin(), out.end());
        { const double b_us = t2 - t0; win_sum += b_us - win[block % kWin]; win[block % kWin] = b_us;
          /* "all voices busy" = a voice had to be cut during the same window (Sonivox's own count of cut voices went up) */
          stolen_win[block % kWin] = vm->midibnStolen - stolen_prev; stolen_prev = vm->midibnStolen;
          unsigned long sw = 0; for (int k = 0; k < kWin; k++) sw += stolen_win[k];
          const int behind = win_sum > kWin * kBlockSec * 1e6 && sw > 0;
          MIDIBN_SetBehind(eas, burst_flags ? 0 : behind);
          behind_blocks += behind; }
        long v = 0, held = 0, rel = 0;
        const int end = vm->voiceEnd < MAX_SYNTH_VOICES ? vm->voiceEnd : MAX_SYNTH_VOICES;
        for (int i = 0; i < end; i++) { uint8_t s = vm->voices[i].voiceState; if (s == eVoiceStateFree) continue; v++;
            if (s == eVoiceStateStart || s == eVoiceStatePlay) held++; else if (s == eVoiceStateRelease) rel++; }
        vsum += v; hsum += held; rsum += rel; vpeak = std::max(vpeak, v); blocks++;
        block++;
        if ((int)(block * kBlockSec) > sec) {
            const double mean_v = vsum / blocks;
            std::printf("%d,%ld,%.0f,%ld,%.0f,%.0f,%.1f,%.1f,%.1f,%.1f,%.3f\n", sec, events, mean_v, vpeak, hsum / blocks, rsum / blocks,
                        ons ? (double)velsum / ons : 0.0, w_us / 1e4, m_us / 1e4, (w_us + m_us) / 1e4, mean_v > 0 ? m_us / blocks / mean_v : 0.0);
            std::fflush(stdout);
            total_w += w_us; total_m += m_us;
            { const double tp = (w_us + m_us) / 1e4, wp = w_us / 1e4; song_peak = std::max(song_peak, tp);
              if (sec >= 118 && sec <= 130) { burst_peak = std::max(burst_peak, tp); burst_sum += tp; burst_wpeak = std::max(burst_wpeak, wp); burst_wsum += wp; burst_n++; } }
            sec++; w_us = m_us = vsum = hsum = rsum = 0; events = vpeak = blocks = ons = velsum = 0;
        }
    }
    std::printf("total: write %.1f s, mix %.1f s for %.1f s of song\n", total_w / 1e6, total_m / 1e6, block * kBlockSec);
    std::printf("summary: flags %d, audio checksum %016llx, whole song render %.1f %% average / %.1f %% peak second, behind %.1f s;"
                " seconds 118-130 render %.1f %% average / %.1f %% peak, hand-over %.1f %% average / %.1f %% peak\n",
                burst_flags, (unsigned long long)fnv, block ? (total_w + total_m) / 1e4 / (block * kBlockSec) : 0.0, song_peak,
                behind_blocks * kBlockSec, burst_n ? burst_sum / burst_n : 0.0, burst_peak, burst_n ? burst_wsum / burst_n : 0.0, burst_wpeak);
    std::printf("prepeak: %u (32768 = full scale, before the limiter, after the volume, in the WAV window; volume %.3f %%)\n", (unsigned)wav_prepeak, volume);
    if (wav_path && !wav.empty()) {
        FILE* w = std::fopen(wav_path, "wb");
        if (w) { const uint32_t data_bytes = (uint32_t)(wav.size() * 2), rate = 22050, byte_rate = rate * 4; const uint16_t ch = 2, bits = 16, align = 4, fmt = 1;
                 const uint32_t riff = 36 + data_bytes, fmt_len = 16;
                 std::fwrite("RIFF", 1, 4, w); std::fwrite(&riff, 4, 1, w); std::fwrite("WAVEfmt ", 1, 8, w); std::fwrite(&fmt_len, 4, 1, w);
                 std::fwrite(&fmt, 2, 1, w); std::fwrite(&ch, 2, 1, w); std::fwrite(&rate, 4, 1, w); std::fwrite(&byte_rate, 4, 1, w);
                 std::fwrite(&align, 2, 1, w); std::fwrite(&bits, 2, 1, w); std::fwrite("data", 1, 4, w); std::fwrite(&data_bytes, 4, 1, w);
                 std::fwrite(wav.data(), 2, wav.size(), w); std::fclose(w); std::printf("wrote %s\n", wav_path); }
    }
    EAS_CloseMIDIStream(eas, stream); EAS_Shutdown(eas);
    return 0;
}
