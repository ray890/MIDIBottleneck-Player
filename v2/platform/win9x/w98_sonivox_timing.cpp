// Windows 98 build only (trial 8): the built-in synth's timing log. See w98_sonivox_timing.h.
//
// One line per second of sound while the built-in synth (Sonivox) plays:
//   notes      note-ons the synth played in that second
//   placed     where each note was played against where it should be (rendered minus intended, ms): min / average / max and the
//              spread (max - min). About -2.9 to +2.9 ms is normal (each note goes to the nearest 5.8 ms block of sound).
//   late       notes more than one block (5.8 ms) after their place
//   wakes      how often the sound thread woke up to make sound, and the gaps between wake-ups (ms): min / average / max
//   per wake   sound buffers made per wake-up (average / max) and the buffer length
//   mapping    how far the synth's clock-to-sound mapping moved within the second (ms; small is good)
//   busy       the share of the second the synth spent making sound (%)
//   held back  blocks in that second whose message hand-over stopped to keep the block on time ("Keep each audio block on time";
//              the messages left went first into the next block). The header says whether the setting was on; the stop line
//              gives the session's total.
#include "w98_sonivox_timing.h"

#include "midibn/overload_smooth.h"   // GapModel, batch_stats
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <windows.h>

namespace w98timing {
namespace {

CRITICAL_SECTION g_lock;
bool g_lock_ready = false;
bool g_first_open = true;
FILE* g_file = nullptr;
long g_written = 0;
const long kMaxBytes = 2L * 1024 * 1024;   // about 25,000 lines; then the log stops growing until the next program start

// per-second figures (render thread only, under g_lock)
struct Second {
    uint64_t start_us = 0;
    uint32_t notes = 0, late = 0;
    int64_t err_min = 0, err_max = 0, err_sum = 0;
    uint32_t wakes = 0;
    uint64_t gap_min = 0, gap_max = 0, gap_sum = 0;
    uint32_t buffers = 0, per_wake_max = 0;
    int64_t off_min = 0, off_max = 0;
    bool off_seen = false;
    uint64_t busy_us = 0;
    uint32_t frames = 0;
};
Second g_s;
uint64_t g_session_start_us = 0;
uint64_t g_last_wake_us = 0;
uint64_t g_last_end_us = 0;
uint32_t g_this_wake = 0;
uint64_t g_held_session = 0, g_held_second = 0, g_held_last = 0;   // held-back blocks (session start, second start, latest)
bool g_held_seen = false;
// the synth's sample rate, the log's file name, and the session's totals (the summary line at the stop)
int g_rate = 22050;
char g_file_name[64] = "sonivox-timing.txt";
struct Totals {
    uint32_t seconds = 0, notes = 0, late = 0;
    int64_t err_sum = 0;
    double busy_sum = 0, busy_max = 0;
};
Totals g_t;
// the session's note-ons (see note_on in the header)
struct NoteRec { int64_t sounded, place; uint8_t key; };
const uint32_t kMaxNoteRecords = 20000;   // the 28 s and 60 s timing songs have 778 and 1,302; a longer song keeps its first 20,000
NoteRec g_notes[kMaxNoteRecords];
uint32_t g_lag_change[kMaxNoteRecords];   // scratch for the percentiles at the stop
uint32_t g_note_kept = 0, g_note_all = 0;
// dropouts, batching and the catch-up option's figures (see close_session's DROPOUTS, BATCHING, WOBBLE lines)
midibn::smooth::GapModel g_gap;
uint64_t g_dev_gaps_base = 0, g_dev_gaps_last = 0;
bool g_dev_gaps_seen = false;
uint64_t g_gap_drift = 0;      // gaps the model saw that the device did not report (the two clocks drift; not counted)
uint64_t g_gap_unmeasured = 0; // gaps the device reported that the model saw no length for
uint64_t g_blk = 0, g_blk_with = 0, g_blk_msgs = 0;
uint32_t g_blk_max = 0, g_blk_over16 = 0;
int g_sl_pct = 0, g_sl_max_ms = 0;
uint64_t g_sl_raised = 0;
int64_t g_sl_peak_us = 0;
int64_t g_sounded_scratch[kMaxNoteRecords], g_place_scratch[kMaxNoteRecords];

uint64_t steady_us()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void lock()
{
    if (!g_lock_ready) { InitializeCriticalSection(&g_lock); g_lock_ready = true; }
    EnterCriticalSection(&g_lock);
}
void unlock() { LeaveCriticalSection(&g_lock); }

// flush false: many lines in a row; the caller flushes after the last one
void put(const char* text, bool flush = true)
{
    if (!g_file || g_written > kMaxBytes) return;
    const size_t n = std::strlen(text);
    std::fwrite(text, 1, n, g_file);
    g_written += static_cast<long>(n);
    if (g_written > kMaxBytes) std::fputs("(the log reached 2 MB and stops here until the next start)\r\n", g_file);
    if (flush) std::fflush(g_file);
}

FILE* open_file(bool truncate)
{
    char path[MAX_PATH + 32] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        char* slash = std::strrchr(path, '\\');
        if (slash) {
            std::strcpy(slash + 1, g_file_name);
            if (FILE* f = std::fopen(path, truncate ? "wb" : "ab")) return f;
        }
    }
    char temp[MAX_PATH + 32] = {};
    const DWORD t = GetTempPathA(MAX_PATH, temp);
    if (t > 0 && t < MAX_PATH) {
        std::strcat(temp, g_file_name);
        return std::fopen(temp, truncate ? "wb" : "ab");
    }
    return nullptr;
}

// The smallest step the clock takes, in microseconds (spins until it moves; at most about 0.3 s in all).
template <class Read> double clock_step_us(Read read)
{
    double best = 0;
    const DWORD give_up = GetTickCount() + 300;
    for (int k = 0; k < 3; ++k) {
        const double a = read();
        double b = a;
        while (b == a && static_cast<LONG>(GetTickCount() - give_up) < 0) b = read();
        if (b != a && (best == 0 || b - a < best)) best = b - a;
    }
    return best;
}

void flush_second(uint64_t now_us)
{
    char line[512];
    const Second& s = g_s;
    const double secs = static_cast<double>(s.start_us - g_session_start_us) / 1e6;
    if (s.notes) {
        std::snprintf(line, sizeof(line),
            "%7.1f s  notes %4u  placed min %6.1f avg %6.1f max %6.1f ms (spread %6.1f ms)  late %3u  ",
            secs, s.notes, s.err_min / 1000.0, static_cast<double>(s.err_sum) / s.notes / 1000.0, s.err_max / 1000.0,
            (s.err_max - s.err_min) / 1000.0, s.late);
    } else {
        std::snprintf(line, sizeof(line), "%7.1f s  notes    0  placed -                                                   late   0  ", secs);
    }
    put(line);
    const double span_s = static_cast<double>(now_us - s.start_us) / 1e6;
    {   // session totals for the summary line
        const double busy = span_s > 0 ? 100.0 * s.busy_us / 1e6 / span_s : 0.0;
        ++g_t.seconds;
        g_t.notes += s.notes;
        g_t.late += s.late;
        g_t.err_sum += s.err_sum;
        g_t.busy_sum += busy;
        if (busy > g_t.busy_max) g_t.busy_max = busy;
    }
    std::snprintf(line, sizeof(line),
        "wakes %3u gap min %6.1f avg %6.1f max %6.1f ms  per wake %4.1f max %2u (buffer %u frames = %.1f ms)  mapping %5.1f ms  busy %3.0f %%  held back %3u\r\n",
        s.wakes, s.gap_min / 1000.0, s.wakes ? s.gap_sum / 1000.0 / s.wakes : 0.0, s.gap_max / 1000.0,
        s.wakes ? static_cast<double>(s.buffers) / s.wakes : 0.0, s.per_wake_max, s.frames, s.frames * 1000.0 / g_rate,
        s.off_seen ? (s.off_max - s.off_min) / 1000.0 : 0.0, span_s > 0 ? 100.0 * s.busy_us / 1e6 / span_s : 0.0,
        static_cast<unsigned>(g_held_last - g_held_second));
    put(line);
    g_s = Second();
    g_s.start_us = now_us;
    g_held_second = g_held_last;
}

} // namespace

uint64_t clock_us() { return steady_us(); }

namespace {
// under g_lock, with the file open. Smooth slowing shows as a lag (sounded minus place) that changes little from one note
// to the next; batching shows as notes meant to be apart sounding together ("stacked") and then pauses the song does not have.
uint32_t pct(uint32_t n, double p)
{
    const uint32_t k = static_cast<uint32_t>(p * (n - 1) + 0.5);
    std::nth_element(g_lag_change, g_lag_change + k, g_lag_change + n);
    return g_lag_change[k];
}
void write_smoothness()
{
    const uint32_t n = g_note_kept;
    uint32_t pairs = 0, stacked = 0, stack = 1, stack_max = n ? 1 : 0, pauses50 = 0, start = 0, mx = 0;
    int64_t pause_max = 0;
    for (uint32_t i = 1; i < n; ++i) {
        const int64_t lag0 = g_notes[i - 1].sounded - g_notes[i - 1].place, lag1 = g_notes[i].sounded - g_notes[i].place;
        const int64_t dl = lag1 > lag0 ? lag1 - lag0 : lag0 - lag1;
        g_lag_change[i - 1] = static_cast<uint32_t>(std::min<int64_t>(dl, 0xFFFFFFFFll));
        if (g_lag_change[i - 1] > mx) mx = g_lag_change[i - 1];
        const int64_t meant = g_notes[i].place - g_notes[i - 1].place, heard = g_notes[i].sounded - g_notes[i - 1].sounded;
        if (meant >= 10000) { ++pairs; if (heard < 1000) ++stacked; }
        const int64_t extra = heard - meant;
        if (extra > pause_max) pause_max = extra;
        if (extra > 50000) ++pauses50;
        if (g_notes[i].sounded - g_notes[start].sounded < 1000) {
            ++stack;
            if (g_notes[i].place - g_notes[start].place > 10000 && stack > stack_max) stack_max = stack;
        } else { start = i; stack = 1; }
    }
    char line[640];
    if (n < 2) {
        std::snprintf(line, sizeof(line), "SMOOTHNESS: notes %u (too few to measure)\r\n", g_note_all);
        put(line);
        return;
    }
    const uint32_t m = n - 1;
    const double p50 = pct(m, 0.5) / 1000.0, p90 = pct(m, 0.9) / 1000.0, p99 = pct(m, 0.99) / 1000.0;
    std::snprintf(line, sizeof(line),
        "SMOOTHNESS: notes %u (first %u kept); lag change between neighbouring notes p50 %.1f p90 %.1f p99 %.1f max %.1f ms; "
        "stacked %u of %u note pairs (%.1f %%: meant 10 ms or more apart, sounded under 1 ms apart); largest stack %u notes; "
        "longest extra pause %.1f ms, extra pauses over 50 ms %u; last note's lag %.1f ms\r\n",
        g_note_all, n, p50, p90, p99, mx / 1000.0, stacked, pairs, pairs ? 100.0 * stacked / pairs : 0.0, stack_max,
        pause_max / 1000.0, pauses50, (g_notes[n - 1].sounded - g_notes[n - 1].place) / 1000.0);
    put(line);
    const int64_t t0 = g_notes[0].sounded;
    for (uint32_t i = 0; i < n; ++i) {
        std::snprintf(line, sizeof(line), "N %lld %lld %u\r\n", static_cast<long long>(g_notes[i].sounded - t0),
                      static_cast<long long>(g_notes[i].place - t0), static_cast<unsigned>(g_notes[i].key));
        put(line, false);   // up to 20,000 lines while the user waits for Stop: not one disk write each
    }
    if (g_file) std::fflush(g_file);
}
// "audio dropouts, time-varied ticks, and batching of events"): three lines before SMOOTHNESS, under g_lock.
void write_overload_lines()
{
    char line[640];
    std::snprintf(line, sizeof(line),
        "DROPOUTS: sound gaps %llu (the sound device ran dry), estimated length total %.1f ms, longest %.1f ms; "
        "device-reported gaps without a measured length %llu; model gaps the device did not report (clock drift, not counted) %llu%s\r\n",
        static_cast<unsigned long long>(g_dev_gaps_seen ? g_dev_gaps_last - g_dev_gaps_base : g_gap.gaps), g_gap.gap_us / 1000.0,
        g_gap.gap_max_us / 1000.0, static_cast<unsigned long long>(g_gap_unmeasured), static_cast<unsigned long long>(g_gap_drift),
        g_dev_gaps_seen ? "" : " (the device's own count was not available: model only)");
    put(line);
    const uint32_t n = g_note_kept;
    int64_t block_us = 0;   // one sound block: the smallest step between two different sounding times
    for (uint32_t i = 0; i < n; ++i) {
        g_sounded_scratch[i] = g_notes[i].sounded;
        g_place_scratch[i] = g_notes[i].place;
        if (i && g_notes[i].sounded > g_notes[i - 1].sounded) {
            const int64_t d = g_notes[i].sounded - g_notes[i - 1].sounded;
            if (block_us == 0 || d < block_us) block_us = d;
        }
    }
    if (block_us <= 0) block_us = 5805;
    const midibn::smooth::BatchStats b = midibn::smooth::batch_stats(g_sounded_scratch, g_place_scratch, n, block_us);
    std::snprintf(line, sizeof(line),
        "BATCHING: messages per block with messages average %.1f max %u (%llu of %llu blocks; over 16 messages %u); note-ons per block "
        "with note-ons average %.2f max %u; blocks holding note-ons meant more than one block (%.1f ms) apart %u, holding %u notes "
        "that belonged to a later block; widest written spread in one block %.1f ms\r\n",
        g_blk_with ? static_cast<double>(g_blk_msgs) / g_blk_with : 0.0, g_blk_max, static_cast<unsigned long long>(g_blk_with),
        static_cast<unsigned long long>(g_blk), g_blk_over16, b.blocks ? static_cast<double>(n) / b.blocks : 0.0, b.max_notes,
        block_us / 1000.0, b.mixed_blocks, b.mixed_notes, b.widest_us / 1000.0);
    put(line);
    double mean = 0, var = 0, jit = 0;
    for (uint32_t i = 0; i < n; ++i) mean += static_cast<double>(g_notes[i].sounded - g_notes[i].place);
    if (n) mean /= n;
    for (uint32_t i = 0; i < n; ++i) {
        const double d = static_cast<double>(g_notes[i].sounded - g_notes[i].place) - mean;
        var += d * d;
        if (i) jit += std::fabs(static_cast<double>((g_notes[i].sounded - g_notes[i].place) - (g_notes[i - 1].sounded - g_notes[i - 1].place)));
    }
    std::snprintf(line, sizeof(line),
        "WOBBLE: lag (sounded minus place) average %.1f ms, spread (standard deviation) %.1f ms; jitter (average lag change between "
        "neighbouring notes) %.2f ms; evenly-later catch-up %s",
        mean / 1000.0, n ? std::sqrt(var / n) / 1000.0 : 0.0, n > 1 ? jit / (n - 1) / 1000.0 : 0.0, g_sl_pct > 0 ? "on" : "off");
    put(line);
    if (g_sl_pct > 0) {
        std::snprintf(line, sizeof(line), " (%d %%, at most %d ms): raised %llu times, largest lag %.1f ms",
                      g_sl_pct, g_sl_max_ms, static_cast<unsigned long long>(g_sl_raised), g_sl_peak_us / 1000.0);
        put(line);
    }
    put("\r\n");
}
} // namespace

void open_session(int delay_ms, int ahead_ms, int burst_mapping, int keep_block, const char* synth, const char* file, int sample_rate,
                  const char* extra)
{
    lock();
    if (!g_file) {   // a different file name only before the file is open
        std::strncpy(g_file_name, file ? file : "sonivox-timing.txt", sizeof(g_file_name) - 1);
        g_file_name[sizeof(g_file_name) - 1] = 0;
    }
    g_rate = sample_rate > 0 ? sample_rate : 22050;
    g_t = Totals();
    if (!g_file) {
        g_file = open_file(g_first_open);
        if (g_first_open) g_written = 0;
        g_first_open = false;
    }
    if (g_file) {
        LARGE_INTEGER f;
        const bool qpc = QueryPerformanceFrequency(&f) && f.QuadPart > 0;
        const double steady_step = clock_step_us([] { return static_cast<double>(steady_us()); });
        const double tick_step = clock_step_us([] { return static_cast<double>(GetTickCount()) * 1000.0; });
        SYSTEMTIME st;
        GetLocalTime(&st);
        char line[640];
        char rate_text[24];   // "22,050" as before
        std::snprintf(rate_text, sizeof(rate_text), g_rate >= 1000 ? "%d,%03d" : "%d", g_rate >= 1000 ? g_rate / 1000 : g_rate, g_rate % 1000);
        std::snprintf(line, sizeof(line),
            "\r\n=== Built-in synth (%s) started %04u-%02u-%02u %02u:%02u:%02u (trial 8 timing log) ===\r\n"
            "Clock for note times: QueryPerformanceCounter%s, %lld ticks per second; its smallest step measured now: %.1f microseconds\r\n"
            "(trial 7 used a clock that moved only every ~55,000 microseconds on Windows 98; Windows' tick counter here moves every %.1f ms)\r\n"
            "Fixed delay %d ms, Sound buffer %d ms, %s samples per second, clock mapping %d (%s), Keep each audio block on time %s\r\n",
            synth ? synth : "Sonivox", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            qpc ? "" : " (NOT AVAILABLE: the coarse system clock is used)", qpc ? static_cast<long long>(f.QuadPart) : 0LL,
            steady_step, tick_step / 1000.0, delay_ms, ahead_ms, rate_text, burst_mapping,
            burst_mapping == 1 ? "steady over a wake-up" : burst_mapping == 2 ? "first buffer of a wake-up only" : "as before",
            keep_block == 1 ? "on" : keep_block == 0 ? "off" : "unknown");
        put(line);
        if (extra && *extra) {
            std::snprintf(line, sizeof(line), "%s\r\n", extra);
            put(line);
        }
    }
    g_s = Second();
    g_session_start_us = g_s.start_us = steady_us();
    g_last_wake_us = g_last_end_us = 0;
    g_this_wake = 0;
    g_held_seen = false;
    g_held_session = g_held_second = g_held_last = 0;
    g_note_kept = g_note_all = 0;   //
    g_gap = midibn::smooth::GapModel();   //
    g_dev_gaps_seen = false;
    g_dev_gaps_base = g_dev_gaps_last = 0;
    g_gap_drift = g_gap_unmeasured = 0;
    g_blk = g_blk_with = g_blk_msgs = 0;
    g_blk_max = g_blk_over16 = 0;
    g_sl_pct = g_sl_max_ms = 0;
    g_sl_raised = 0;
    g_sl_peak_us = 0;
    unlock();
}

void note_on(int64_t sounded_us, int64_t place_us, uint8_t key)
{
    lock();
    ++g_note_all;
    if (g_note_kept < kMaxNoteRecords) { NoteRec& r = g_notes[g_note_kept++]; r.sounded = sounded_us; r.place = place_us; r.key = key; }
    unlock();
}

void on_callback(uint64_t t0_us, uint64_t spent_us, uint32_t frames, uint32_t notes, uint32_t late,
                 int64_t err_min_us, int64_t err_max_us, int64_t err_sum_us, int64_t offset_us, int64_t delay_us,
                 uint64_t held_back_total, uint64_t device_gaps_total)
{
    (void)delay_us;
    lock();
    if (!g_file) { unlock(); return; }
    {   // dropouts. The device's own count says whether it ran dry; the model (queued sound against the clock) says how long.
        const bool known = device_gaps_total != UINT64_MAX;
        bool reported = false;
        if (known) {
            if (!g_dev_gaps_seen) { g_dev_gaps_base = g_dev_gaps_last = device_gaps_total; g_dev_gaps_seen = true; }
            reported = device_gaps_total > g_dev_gaps_last;
            g_dev_gaps_last = device_gaps_total;
        }
        const midibn::smooth::GapModel before = g_gap;
        const int64_t sound_us = static_cast<int64_t>(frames) * 1000000 / g_rate;
        g_gap.callback(static_cast<int64_t>(t0_us + spent_us), sound_us, 1000);
        const bool model_gap = g_gap.gaps > before.gaps;
        if (known && model_gap && !reported) {   // the clocks drifted apart: keep the new start, not the gap
            const int64_t end = g_gap.end_us;
            g_gap = before;
            g_gap.end_us = end;
            ++g_gap_drift;
        } else if (reported && !model_gap) {
            ++g_gap_unmeasured;
            g_gap.resync(static_cast<int64_t>(t0_us + spent_us), sound_us);
        }
    }
    if (!g_held_seen) { g_held_session = g_held_second = held_back_total; g_held_seen = true; }
    g_held_last = held_back_total;
    Second& s = g_s;
    // A new wake-up: this callback did not follow the previous one at once (the sound thread slept in between).
    if (g_last_end_us == 0 || t0_us > g_last_end_us + 2000) {
        if (g_last_wake_us) {
            const uint64_t gap = t0_us - g_last_wake_us;
            if (s.wakes == 0 || gap < s.gap_min) s.gap_min = gap;
            if (gap > s.gap_max) s.gap_max = gap;
            s.gap_sum += gap;
            ++s.wakes;
        }
        g_last_wake_us = t0_us;
        g_this_wake = 0;
    }
    ++g_this_wake;
    if (g_this_wake > s.per_wake_max) s.per_wake_max = g_this_wake;
    ++s.buffers;
    s.frames = frames;
    g_last_end_us = t0_us + spent_us;
    s.busy_us += spent_us;
    if (notes) {
        if (s.notes == 0 || err_min_us < s.err_min) s.err_min = err_min_us;
        if (s.notes == 0 || err_max_us > s.err_max) s.err_max = err_max_us;
        s.err_sum += err_sum_us;
        s.notes += notes;
        s.late += late;
    }
    if (!s.off_seen || offset_us < s.off_min) s.off_min = offset_us;
    if (!s.off_seen || offset_us > s.off_max) s.off_max = offset_us;
    s.off_seen = true;
    const uint64_t now = t0_us + spent_us;
    if (now >= s.start_us + 1000000) flush_second(now);
    unlock();
}

void block_messages(uint32_t messages)
{
    lock();
    ++g_blk;
    if (messages) {
        ++g_blk_with;
        g_blk_msgs += messages;
        if (messages > g_blk_max) g_blk_max = messages;
        if (messages > 16) ++g_blk_over16;
    }
    unlock();
}
void smooth_lag_report(int pct, int max_ms, uint64_t raised, int64_t peak_us)
{
    lock();
    g_sl_pct = pct;
    g_sl_max_ms = max_ms;
    g_sl_raised = raised;
    g_sl_peak_us = peak_us;
    unlock();
}
char g_end_reason[80];   //
void set_end_reason(const char* reason)
{
    lock();
    std::snprintf(g_end_reason, sizeof(g_end_reason), "%s", reason ? reason : "");
    unlock();
}

void close_session()
{
    lock();
    if (g_file) {
        char line[400];
        // one summary line, the same for every synth, so the files compare directly.
        std::snprintf(line, sizeof(line),
            "SUMMARY: %u seconds, notes %u, late %u (%.1f %%), average placement %.1f ms, synth busy average %.0f %% max %.0f %% (per second)\r\n",
            g_t.seconds, g_t.notes, g_t.late, g_t.notes ? 100.0 * g_t.late / g_t.notes : 0.0,
            g_t.notes ? static_cast<double>(g_t.err_sum) / g_t.notes / 1000.0 : 0.0,
            g_t.seconds ? g_t.busy_sum / g_t.seconds : 0.0, g_t.busy_max);
        put(line);
        write_overload_lines();   // DROPOUTS, BATCHING, WOBBLE (before SMOOTHNESS, whose N lines end the figures)
        write_smoothness();   //
        std::snprintf(line, sizeof(line), "=== stopped === (blocks that held messages back in this session: %llu)\r\n",
                      static_cast<unsigned long long>(g_held_last - g_held_session));
        put(line);
        std::snprintf(line, sizeof(line), "END: %s\r\n", g_end_reason[0] ? g_end_reason : "closed by hand or by the program itself (no automatic close was set)");   //
        put(line);
        g_end_reason[0] = 0;
        std::fclose(g_file);
        g_file = nullptr;
    }
    unlock();
}

} // namespace w98timing
