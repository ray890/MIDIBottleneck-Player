// Windows 98 build only (trial 8): a precise std::chrono::steady_clock.
//
// The project's i586 toolchain (gcc 10.5 + mingw-w64 11.0.1, tools/win9x/build-i586-toolchain.sh) was configured without
// _GLIBCXX_USE_CLOCK_MONOTONIC, so libstdc++'s steady_clock::now() is system_clock::now() = gettimeofday(), and mingw-w64's
// gettimeofday() falls back to GetSystemTimeAsFileTime() when GetSystemTimePreciseAsFileTime is missing (as on 98). On Windows 98
// that clock only moves at the timer tick, about every 55 ms. Every time stamp of the built-in synth (when the player handed a
// message over, where the audio callback sits on the clock) comes from steady_clock, so on 98 the notes were placed on a 55 ms grid
// and the clock-to-audio mapping jumped by whole ticks: notes heard in uneven ~100 ms groups.
//
// This file defines steady_clock::now() from QueryPerformanceCounter (works on 98: 1,193,182 Hz). system_clock::now() is defined here
// too, exactly as libstdc++ does it (gettimeofday), so that libstdc++'s own chrono.o (which defines both) is never linked in.
#include <chrono>
#include <sys/time.h>
#include <windows.h>

namespace {
volatile LONGLONG g_qpc_frequency = 0;   // 0 = not read yet, -1 = no counter (never on a Pentium PC)
}

namespace std {
namespace chrono {

system_clock::time_point system_clock::now() noexcept
{
    timeval tv;
    gettimeofday(&tv, 0);
    return time_point(duration(chrono::seconds(tv.tv_sec) + chrono::microseconds(tv.tv_usec)));
}

steady_clock::time_point steady_clock::now() noexcept
{
    LONGLONG f = g_qpc_frequency;
    if (f == 0) {
        LARGE_INTEGER q;
        f = (QueryPerformanceFrequency(&q) && q.QuadPart > 0) ? q.QuadPart : -1;
        g_qpc_frequency = f;
    }
    if (f > 0) {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        const long long s = c.QuadPart / f;
        const long long r = c.QuadPart % f;
        return time_point(duration(s * 1000000000LL + r * 1000000000LL / f));
    }
    return time_point(system_clock::now().time_since_epoch());
}

} // namespace chrono
} // namespace std
