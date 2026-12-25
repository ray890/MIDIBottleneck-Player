// (Trial 20): the Windows 98 player's MIDI Out timing log (see w98_midiout_timing.h). Logging only.
#include "w98_midiout_timing.h"
#include "midibn/engine/send_timing_probe.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace w98midiout {

namespace {
int (*g_slice_ms)() = nullptr;
long (*g_yields)() = nullptr;
long yields_now() { return g_yields ? g_yields() : 0; }
int (*g_yield_ms)() = nullptr;           // header readers (set_header_readers)
int (*g_cu_pct)() = nullptr;
int (*g_cu_max)() = nullptr;

struct Rec { uint32_t handed_us; int32_t lag_us; uint32_t spent_us; uint8_t status; };
const uint32_t kKeep = 20000;            // messages kept per session for the per-second, BATCHING and WOBBLE figures
const int32_t kNoDue = -2147483647 - 1;  // the engine gave no due time (panic, forced or held messages)
const int64_t kLateUs = 10000;           // "late" = handed more than 10 ms after it was due
Rec g_rec[kKeep];
CRITICAL_SECTION g_cs;
bool g_cs_ready = false;
int64_t g_freq = 0;
double g_us_per_tick = 1.0;
bool g_first_write = true;

// The current session (from the first message after the last write).
int64_t g_first = 0, g_last_end = 0, g_last_t0 = 0;
bool g_last_open = false;
uint32_t g_last_idx = kKeep, g_kept = 0;
uint64_t g_all = 0, g_note_ons = 0, g_with_due = 0, g_late = 0, g_spent_sum_us = 0, g_prio_samples = 0;
uint32_t g_spent_max_us = 0;
double g_lag_sum_us = 0;
int64_t g_lag_max_us = 0;
int g_prio_first = 0, g_prio_min = 99, g_prio_max = -99;
long g_yields_start = 0;

int64_t to_us(int64_t ticks) { return static_cast<int64_t>(static_cast<double>(ticks) * g_us_per_tick); }

void sample_priority()
{
    const int p = GetThreadPriority(GetCurrentThread());
    if (g_prio_samples++ == 0) g_prio_first = p;
    if (p < g_prio_min) g_prio_min = p;
    if (p > g_prio_max) g_prio_max = p;
}

const char* prio_name(int p)
{
    switch (p) {
    case THREAD_PRIORITY_TIME_CRITICAL: return "Time critical";
    case THREAD_PRIORITY_HIGHEST: return "Highest";
    case THREAD_PRIORITY_ABOVE_NORMAL: return "Above Normal";
    case THREAD_PRIORITY_NORMAL: return "Normal";
    case THREAD_PRIORITY_BELOW_NORMAL: return "Below Normal";
    case THREAD_PRIORITY_LOWEST: return "Lowest";
    case THREAD_PRIORITY_IDLE: return "Idle";
    default: return "other";
    }
}

FILE* open_file(bool truncate)
{
    const char* name = "midiout-timing.txt";
    char path[MAX_PATH + 32] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        char* slash = std::strrchr(path, '\\');
        if (slash) {
            std::strcpy(slash + 1, name);
            if (FILE* f = std::fopen(path, truncate ? "wb" : "ab")) return f;
        }
    }
    char temp[MAX_PATH + 32] = {};
    const DWORD t = GetTempPathA(MAX_PATH, temp);
    if (t > 0 && t < MAX_PATH) {
        std::strcat(temp, name);
        return std::fopen(temp, truncate ? "wb" : "ab");
    }
    return nullptr;
}

void reset_session()
{
    g_first = g_last_end = g_last_t0 = 0;
    g_last_open = false;
    g_last_idx = kKeep;
    g_kept = 0;
    g_all = g_note_ons = g_with_due = g_late = g_spent_sum_us = g_prio_samples = 0;
    g_spent_max_us = 0;
    g_lag_sum_us = 0;
    g_lag_max_us = 0;
    g_prio_first = 0; g_prio_min = 99; g_prio_max = -99;
}

void write_session(FILE* f, const char* device, const char* why)
{
    const double seconds = to_us(g_last_end - g_first) / 1e6;
    // Per second (kept messages): count, busiest and quietest second with messages.
    const uint32_t lastSecond = g_kept ? g_rec[g_kept - 1].handed_us / 1000000u : 0;
    uint32_t busiest = 0, quietest = 0xFFFFFFFFu;
    {
        uint32_t i = 0;
        while (i < g_kept) {
            const uint32_t s = g_rec[i].handed_us / 1000000u;
            uint32_t j = i;
            while (j < g_kept && g_rec[j].handed_us / 1000000u == s) ++j;
            // whole seconds only (the last, partial second is left out of the quietest figure)
            if (j - i > busiest) busiest = j - i;
            if (s < lastSecond && j - i < quietest) quietest = j - i;
            i = j;
        }
    }
    if (quietest == 0xFFFFFFFFu) quietest = busiest;
    std::fprintf(f, "=== MIDI Out timing (P20-MOLOG) === device: %s; clock QueryPerformanceCounter, %lld ticks per second; "
                    "few-cpu-slice %d ms (0 = off); sending thread priority first %s, lowest %s, highest %s (%llu samples); "
                    "yields while behind %ld; let-other-programs-run yield %d ms (0 = off); engine catch-up %d %% max %d ms (0 = off)\r\n",
                 device && device[0] ? device : "(unknown)", static_cast<long long>(g_freq),
                 g_slice_ms ? g_slice_ms() : 0, prio_name(g_prio_first), prio_name(g_prio_min), prio_name(g_prio_max),
                 static_cast<unsigned long long>(g_prio_samples), yields_now() - g_yields_start,
                 g_yield_ms ? g_yield_ms() : 0, g_cu_pct ? g_cu_pct() : 0, g_cu_max ? g_cu_max() : 0);
    std::fprintf(f, "SUMMARY: %.1f seconds, messages %llu (%.0f per second; busiest second %u, quietest whole second %u), "
                    "note-ons %llu, with a due time %llu, late (handed over 10 ms after due) %llu (%.1f %%), average lag %.1f ms, "
                    "largest lag %.1f ms; inside midiOutShortMsg %.1f ms in all (%.1f %% of the run), average %.1f us, max %.2f ms%s\r\n",
                 seconds, static_cast<unsigned long long>(g_all), seconds > 0 ? g_all / seconds : 0.0, busiest, quietest,
                 static_cast<unsigned long long>(g_note_ons), static_cast<unsigned long long>(g_with_due),
                 static_cast<unsigned long long>(g_late), g_with_due ? 100.0 * g_late / g_with_due : 0.0,
                 g_with_due ? g_lag_sum_us / g_with_due / 1000.0 : 0.0, g_lag_max_us / 1000.0, g_spent_sum_us / 1000.0,
                 seconds > 0 ? g_spent_sum_us / 1e4 / seconds : 0.0, g_all ? static_cast<double>(g_spent_sum_us) / g_all : 0.0,
                 g_spent_max_us / 1000.0, g_all > kKeep ? " (per-second, BATCHING and WOBBLE figures: the first 20000 messages)" : "");
    // BATCHING: runs of messages handed back to back (under 0.2 ms between one call's return and the next call).
    uint32_t runs = 0, runMax = 0, runsOver16 = 0, mixedRuns = 0, mixedMsgs = 0;
    int64_t widest = 0;
    {
        uint32_t i = 0;
        while (i < g_kept) {
            uint32_t j = i + 1;
            while (j < g_kept && static_cast<int64_t>(g_rec[j].handed_us) - g_rec[j - 1].handed_us - g_rec[j - 1].spent_us < 200) ++j;
            const uint32_t k = j - i;
            ++runs;
            if (k > runMax) runMax = k;
            if (k > 16) ++runsOver16;
            bool any = false;
            int64_t lo = 0, hi = 0;
            for (uint32_t m = i; m < j; ++m) {
                if (g_rec[m].lag_us == kNoDue) continue;
                const int64_t d = static_cast<int64_t>(g_rec[m].handed_us) - g_rec[m].lag_us;
                if (!any || d < lo) lo = d;
                if (!any || d > hi) hi = d;
                any = true;
            }
            if (any && hi - lo > widest) widest = hi - lo;
            if (any && hi - lo > 1000) {
                ++mixedRuns;
                for (uint32_t m = i; m < j; ++m)
                    if (g_rec[m].lag_us != kNoDue && static_cast<int64_t>(g_rec[m].handed_us) - g_rec[m].lag_us - lo > 1000) ++mixedMsgs;
            }
            i = j;
        }
    }
    // Neighbouring messages that both have a due time: stacked pairs, extra pauses, lag changes.
    uint32_t pairs = 0, stacked = 0, pauses50 = 0, n = 0, neighbours = 0, jumps5 = 0;
    int64_t pauseMax = 0, jitMax = 0;
    double mean = 0, var = 0, jit = 0;
    for (uint32_t i = 0; i < g_kept; ++i) if (g_rec[i].lag_us != kNoDue) { mean += g_rec[i].lag_us; ++n; }
    if (n) mean /= n;
    for (uint32_t i = 0; i < g_kept; ++i) {
        if (g_rec[i].lag_us == kNoDue) continue;
        const double d = g_rec[i].lag_us - mean;
        var += d * d;
        if (i == 0 || g_rec[i - 1].lag_us == kNoDue) continue;
        const int64_t dueGap = (static_cast<int64_t>(g_rec[i].handed_us) - g_rec[i].lag_us) -
                               (static_cast<int64_t>(g_rec[i - 1].handed_us) - g_rec[i - 1].lag_us);
        const int64_t handedGap = static_cast<int64_t>(g_rec[i].handed_us) - g_rec[i - 1].handed_us;
        if (dueGap >= 10000) { ++pairs; if (handedGap < 1000) ++stacked; }
        if (handedGap - dueGap > pauseMax) pauseMax = handedGap - dueGap;
        if (handedGap - dueGap > 50000) ++pauses50;
        const int64_t dl = std::llabs(static_cast<long long>(g_rec[i].lag_us) - g_rec[i - 1].lag_us);
        jit += static_cast<double>(dl);
        if (dl > jitMax) jitMax = dl;
        if (dl > 5000) ++jumps5;
        ++neighbours;
    }
    std::fprintf(f, "BATCHING: runs of messages handed back to back (under 0.2 ms apart) %u, messages per run average %.1f max %u, "
                    "runs over 16 messages %u; runs holding messages meant more than 1 ms apart %u, holding %u messages that "
                    "belonged later; widest written spread in one run %.1f ms; message pairs meant 10 ms or more apart but handed "
                    "under 1 ms apart %u of %u (%.1f %%)\r\n",
                 runs, runs ? static_cast<double>(g_kept) / runs : 0.0, runMax, runsOver16, mixedRuns, mixedMsgs, widest / 1000.0,
                 stacked, pairs, pairs ? 100.0 * stacked / pairs : 0.0);
    std::fprintf(f, "WOBBLE: lag (handed minus due) average %.1f ms, spread (standard deviation) %.1f ms; jitter (average lag change "
                    "between neighbouring messages) %.2f ms, largest %.1f ms, changes over 5 ms %u of %u; longest extra pause %.1f ms, "
                    "extra pauses over 50 ms %u\r\n",
                 mean / 1000.0, n ? std::sqrt(var / n) / 1000.0 : 0.0, neighbours ? jit / neighbours / 1000.0 : 0.0, jitMax / 1000.0,
                 jumps5, neighbours, pauseMax / 1000.0, pauses50);
    // Per second: S second messages time-inside-ms lag-average-ms lag-max-ms (at most 600 lines).
    std::fprintf(f, "Per second (S second messages inside-midiOutShortMsg-ms lag-average-ms lag-max-ms):\r\n");
    uint32_t i = 0, lines = 0;
    while (i < g_kept && lines < 600) {
        const uint32_t s = g_rec[i].handed_us / 1000000u;
        uint32_t j = i, withDue = 0;
        uint64_t spent = 0;
        double lagSum = 0;
        int64_t lagMax = 0;
        for (; j < g_kept && g_rec[j].handed_us / 1000000u == s; ++j) {
            spent += g_rec[j].spent_us;
            if (g_rec[j].lag_us == kNoDue) continue;
            lagSum += g_rec[j].lag_us;
            if (withDue++ == 0 || g_rec[j].lag_us > lagMax) lagMax = g_rec[j].lag_us;
        }
        std::fprintf(f, "S %u %u %.1f %.1f %.1f\r\n", s, j - i, spent / 1000.0, withDue ? lagSum / withDue / 1000.0 : 0.0, lagMax / 1000.0);
        ++lines;
        i = j;
    }
    std::fprintf(f, "=== stopped (%s) ===\r\n", why ? why : "");
}

} // namespace

void enable(int (*slice_ms)(), long (*yields)())
{
    g_slice_ms = slice_ms;
    g_yields = yields;
    if (!g_cs_ready) { InitializeCriticalSection(&g_cs); g_cs_ready = true; }
    LARGE_INTEGER fr;
    g_freq = QueryPerformanceFrequency(&fr) && fr.QuadPart > 0 ? fr.QuadPart : 1000000;
    g_us_per_tick = 1e6 / static_cast<double>(g_freq);
    g_hooks.flush = &flush;
    g_hooks.sent = &sent;
    midibn::engine::g_send_due_probe.store(&due);
}

void sent(int64_t t0, int64_t t1, uint32_t packed)
{
    EnterCriticalSection(&g_cs);
    if (g_all == 0) {
        g_first = t0;
        g_yields_start = yields_now();
    }
    if ((g_all & 255) == 0) sample_priority();
    ++g_all;
    const int64_t spent = to_us(t1 - t0);
    const uint32_t spent32 = spent < 0 ? 0u : (spent > 0x7FFFFFFF ? 0x7FFFFFFFu : static_cast<uint32_t>(spent));
    g_spent_sum_us += spent32;
    if (spent32 > g_spent_max_us) g_spent_max_us = spent32;
    const uint8_t status = static_cast<uint8_t>(packed & 0xFF);
    if ((status & 0xF0) == 0x90 && ((packed >> 16) & 0x7F) != 0) ++g_note_ons;
    g_last_idx = kKeep;
    if (g_kept < kKeep) {
        const int64_t handed = to_us(t0 - g_first);
        g_rec[g_kept].handed_us = handed < 0 ? 0u : static_cast<uint32_t>(handed);
        g_rec[g_kept].lag_us = kNoDue;
        g_rec[g_kept].spent_us = spent32;
        g_rec[g_kept].status = status;
        g_last_idx = g_kept++;
    }
    g_last_t0 = t0;
    g_last_end = t1;
    g_last_open = true;
    LeaveCriticalSection(&g_cs);
}

void due(int64_t due_ticks)
{
    EnterCriticalSection(&g_cs);
    if (g_last_open) {
        g_last_open = false;
        int64_t lag = to_us(g_last_t0 - due_ticks);
        if (lag < -2000000000ll) lag = -2000000000ll;
        if (lag > 2000000000ll) lag = 2000000000ll;
        ++g_with_due;
        g_lag_sum_us += static_cast<double>(lag);
        if (g_with_due == 1 || lag > g_lag_max_us) g_lag_max_us = lag;
        if (lag > kLateUs) ++g_late;
        if (g_last_idx < kKeep) g_rec[g_last_idx].lag_us = static_cast<int32_t>(lag);
    }
    LeaveCriticalSection(&g_cs);
}

void flush(const char* device, const char* why)
{
    EnterCriticalSection(&g_cs);
    if (g_all > 0) {
        if (FILE* f = open_file(g_first_write)) {
            g_first_write = false;
            write_session(f, device, why);
            std::fclose(f);
        }
        reset_session();
    }
    LeaveCriticalSection(&g_cs);
}

void set_header_readers(int (*yield_ms)(), int (*catchup_pct)(), int (*catchup_max_ms)())
{
    g_yield_ms = yield_ms;
    g_cu_pct = catchup_pct;
    g_cu_max = catchup_max_ms;
}

void note(const char* line)
{
    if (g_cs_ready) EnterCriticalSection(&g_cs);   // before enable() only the window thread runs
    if (FILE* f = open_file(g_first_write)) {
        g_first_write = false;
        std::fprintf(f, "%s\r\n", line ? line : "");
        std::fclose(f);
    }
    if (g_cs_ready) LeaveCriticalSection(&g_cs);
}

} // namespace w98midiout
