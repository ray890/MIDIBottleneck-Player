// Text helpers, size limits and the precise timer of the synth event buffer (see midibn/synth_event_buffer.h). The buffer
// itself is header-only so the audio-thread code inlines; this file holds what the statistics, the size panel and the
// steady intake need.
#include "midibn/synth_event_buffer.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#include <time.h>
#endif

namespace midibn {
namespace output {

const char* when_full_name(WhenFull w)
{
    switch (w) {
    case WhenFull::Wait: return "Wait so nothing is missed";
    case WhenFull::DropOldest: return "Drop oldest events";
    case WhenFull::DropOldestNotes: return "Drop oldest notes";
    case WhenFull::KeepNoteOffs: return "Drop newest notes";
    default: return "Drop newest events";
    }
}

const char* thread_mode_name(EventThreadMode m)
{
    return m == EventThreadMode::SameAsAudio ? "Same thread as the audio" : "Separate event thread";
}

const char* push_result_name(PushResult r)
{
    switch (r) {
    case PushResult::Queued: return "queued";
    case PushResult::QueuedAfterWait: return "queued after waiting";
    case PushResult::Dropped: return "dropped (buffer full)";
    case PushResult::TimedOut: return "refused (waited too long)";
    case PushResult::Aborted: return "refused (stopped while waiting)";
    case PushResult::Invalid: return "refused (empty or too long)";
    }
    return "?";
}

std::string group_digits(uint64_t n)
{
    const std::string digits = std::to_string(n);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

namespace {

std::string ms_text(uint64_t us)
{
    char buf[32];
    if (us < 10000) std::snprintf(buf, sizeof buf, "%.1f ms", static_cast<double>(us) / 1000.0);
    else std::snprintf(buf, sizeof buf, "%.0f ms", static_cast<double>(us) / 1000.0);
    return buf;
}

const char* system_name()
{
#if defined(_WIN32)
    return "Windows";
#else
    return "the system";
#endif
}

} // namespace

std::string describe(const SynthEventBufferStats& s, WhenFull mode)
{
    std::string line = "Event buffer: " + group_digits(s.fill) + " of " + group_digits(s.size) + " waiting (peak " + group_digits(s.peak_fill) + ")";
    if (mode == WhenFull::Wait || s.waited) {
        line += "; waited " + group_digits(s.waited) + (s.waited == 1 ? " time" : " times");
        if (s.waited) line += " (longest " + ms_text(s.wait_max_us) + ", total " + ms_text(s.wait_total_us) + ")";
    }
    line += "; refused " + group_digits(s.refused());
    if (s.refused()) {
        std::string parts;
        auto add = [&parts](uint64_t n, const char* what) {
            if (!n) return;
            if (!parts.empty()) parts += ", ";
            parts += group_digits(n) + " " + what;
        };
        add(s.dropped, "full");
        add(s.dropped_oldest, "oldest dropped");
        add(s.timed_out, "waited too long");
        add(s.aborted, "stopped while waiting");
        add(s.invalid, "empty or too long");
        line += " (" + parts + ")";
    }
    if (s.kept_releases) line += "; note-offs kept in the reserve " + group_digits(s.kept_releases);
    if (s.discarded) line += "; skipped at reset " + group_digits(s.discarded);
    return line;
}

// ---- memory and limits -----------------------------------------------------------------------------------------------

uint64_t event_buffer_memory_bytes(uint32_t size)
{
    const uint64_t slots = static_cast<uint64_t>(size) + SynthEventBuffer::reserve_for(size) + SynthEventBuffer::kMarkerSlots;
    return slots * SynthEventBuffer::kSlotBytes + 131072;
}

uint64_t installed_ram_bytes()
{
#if defined(_WIN32)
    typedef BOOL(WINAPI * ExFn)(MEMORYSTATUSEX*);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    ExFn ex = k ? reinterpret_cast<ExFn>(GetProcAddress(k, "GlobalMemoryStatusEx")) : nullptr;   // missing before Windows 2000
    if (ex) {
        MEMORYSTATUSEX m;
        std::memset(&m, 0, sizeof m);
        m.dwLength = sizeof m;
        if (ex(&m)) return static_cast<uint64_t>(m.ullTotalPhys);
    }
    MEMORYSTATUS old;
    std::memset(&old, 0, sizeof old);
    old.dwLength = sizeof old;
    GlobalMemoryStatus(&old);
    return static_cast<uint64_t>(old.dwTotalPhys);
#else
    const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && page > 0 ? static_cast<uint64_t>(pages) * static_cast<uint64_t>(page) : 0;
#endif
}

int64_t free_memory_for_loading()
{
#if defined(_WIN32)
    typedef BOOL(WINAPI * ExFn)(MEMORYSTATUSEX*);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    ExFn ex = k ? reinterpret_cast<ExFn>(GetProcAddress(k, "GlobalMemoryStatusEx")) : nullptr;   // missing before Windows 2000
    if (ex) {
        MEMORYSTATUSEX m;
        std::memset(&m, 0, sizeof m);
        m.dwLength = sizeof m;
        if (ex(&m)) {
            const uint64_t room = std::min<uint64_t>(m.ullAvailVirtual, m.ullAvailPhys + m.ullAvailPageFile);
            return static_cast<int64_t>(std::min<uint64_t>(room, uint64_t(INT64_MAX)));
        }
    }
    MEMORYSTATUS old;
    std::memset(&old, 0, sizeof old);
    old.dwLength = sizeof old;
    GlobalMemoryStatus(&old);
    return static_cast<int64_t>(std::min<uint64_t>(old.dwAvailVirtual, uint64_t(old.dwAvailPhys) + old.dwAvailPageFile));
#else
    return 0;
#endif
}

uint32_t max_event_buffer_size(uint64_t ram)
{
    if (ram == 0) ram = 4ull << 30;
    uint64_t budget = ram / 4;                       // refused above a quarter of the memory
    if constexpr (sizeof(void*) <= 4) budget = std::min<uint64_t>(budget, 64ull << 20);   // 32-bit builds: 64 MB at most
    // The largest size whose memory figure fits the budget (memory grows with the size, so search).
    uint64_t lo = 1, hi = 0x7FFFFFF0ull;
    if (event_buffer_memory_bytes(1) > budget) return 1;
    while (lo < hi) {
        const uint64_t mid = lo + (hi - lo + 1) / 2;
        if (event_buffer_memory_bytes(static_cast<uint32_t>(mid)) <= budget) lo = mid; else hi = mid - 1;
    }
    return static_cast<uint32_t>(lo);
}

uint32_t max_event_buffer_size()
{
    static uint32_t cached = 0;   // plain static: no dynamic initialisation (the XP build has none of that)
    if (cached == 0) cached = max_event_buffer_size(installed_ram_bytes());
    return cached;
}

std::string format_bytes(uint64_t b)
{
    char buf[48];
    if (b < 1000) std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(b));
    else if (b < 1000000ull) std::snprintf(buf, sizeof buf, "%.0f kB", static_cast<double>(b) / 1000.0);
    else if (b < 1000000000ull) std::snprintf(buf, sizeof buf, b < 10000000ull ? "%.1f MB" : "%.0f MB", static_cast<double>(b) / 1e6);
    else std::snprintf(buf, sizeof buf, "%.1f GB", static_cast<double>(b) / 1e9);
    return buf;
}

SizeVerdict judge_event_buffer_size(const std::string& typed, uint64_t ram)
{
    SizeVerdict v;
    const uint32_t most = max_event_buffer_size(ram);
    const std::string mostText = group_digits(most);
    std::string digits;
    bool bad = false;
    for (char c : typed) {
        if (c >= '0' && c <= '9') digits += c;
        else if (c == ',' || c == ' ' || c == '_' || c == '.') continue;   // thousands separators
        else bad = true;
    }
    if (bad || digits.empty()) {
        v.level = SizeVerdict::Refuse;
        v.text = "Type a whole number of events, 1 or more (at most " + mostText + ").";
        return v;
    }
    unsigned long long n = 0;
    bool overflow = digits.size() > 12;
    if (!overflow) n = std::strtoull(digits.c_str(), nullptr, 10);
    if (!overflow && n == 0) {
        v.level = SizeVerdict::Refuse;
        v.text = "The size cannot be zero. Type a whole number from 1 to " + mostText + ".";
        return v;
    }
    if (overflow || n > most) {
        v.level = SizeVerdict::Refuse;
        v.size = 0;
        v.text = std::string("That is too large for this computer. The most allowed is ") + mostText + " events" +
            (sizeof(void*) <= 4 ? " (this 32-bit version keeps the buffer under 64 MB)." : " (about a quarter of the memory).");
        return v;
    }
    v.size = static_cast<uint32_t>(n);
    v.memory_bytes = event_buffer_memory_bytes(v.size);
    v.memory_text = "about " + format_bytes(v.memory_bytes);
    const uint64_t known = ram ? ram : (4ull << 30);
    if (v.memory_bytes >= known / 8) {
        v.level = SizeVerdict::Warn;
        const uint64_t left = known > v.memory_bytes ? known - v.memory_bytes : 0;
        v.text = "This uses " + v.memory_text + " of the " + format_bytes(known) + " installed and leaves " + format_bytes(left) + " for " +
            system_name() + " and your other programs.";
    }
    return v;
}

SizeVerdict judge_event_buffer_size(const std::string& typed) { return judge_event_buffer_size(typed, installed_ram_bytes()); }

// ---- the precise timer ------------------------------------------------------------------------------------------------

uint64_t precise_clock_us()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

namespace {

#if defined(_WIN32)
// A high-resolution waitable timer (Windows 10 1803 and later) when there is one; the rest of the waiting is a spin.
HANDLE high_resolution_timer()
{
    static thread_local HANDLE timer = nullptr;
    static thread_local bool tried = false;
    if (!tried) {
        tried = true;
        typedef HANDLE(WINAPI * CreateFn)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
        HMODULE k = GetModuleHandleW(L"kernel32.dll");
        CreateFn create = k ? reinterpret_cast<CreateFn>(GetProcAddress(k, "CreateWaitableTimerExW")) : nullptr;
        if (create) timer = create(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, 0x1F0003 /* TIMER_ALL_ACCESS */);
    }
    return timer;
}
#endif

} // namespace

void precise_wait_until_us(uint64_t target_us)
{
    // Leave the last ~150 us to a spin; the sleeping part uses the best timer there is.
    const uint64_t spin_us = 150;
    for (;;) {
        const uint64_t now = precise_clock_us();
        if (now + 1 >= target_us) return;
        const uint64_t left = target_us - now;
        if (left <= spin_us) {
            std::this_thread::yield();
            continue;
        }
#if defined(_WIN32)
        if (left > 1200) if (HANDLE t = high_resolution_timer()) {
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>((left - spin_us) * 10);   // 100 ns units, relative
            if (SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(t, 100);
                continue;
            }
        }
        if (left > 3000) Sleep(static_cast<DWORD>((left - 2500) / 1000));   // ordinary timer: coarse, the rest is spun
        else std::this_thread::yield();
#else
        const uint64_t nap = left - spin_us;
        struct timespec ts;
        ts.tv_sec = static_cast<time_t>(nap / 1000000ull);
        ts.tv_nsec = static_cast<long>((nap % 1000000ull) * 1000ull);
        nanosleep(&ts, nullptr);
#endif
    }
}

} // namespace output
} // namespace midibn
