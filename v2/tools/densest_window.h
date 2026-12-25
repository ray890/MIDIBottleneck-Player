// the densest window of a song, for playback measurements that cover only that part.
// `times` are event times in microseconds, ascending; the window is [start, start + span) and starts at an event.
// The first window with the most events wins (a later window of equal count does not replace it).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace midibn { namespace tools {

inline void densest_window(const std::vector<int64_t>& times, int64_t spanMicros, int64_t& bestStart, long long& bestCount)
{
    bestStart = 0;
    bestCount = 0;
    size_t hi = 0;
    for (size_t lo = 0; lo < times.size(); ++lo) {
        if (hi < lo) hi = lo;
        while (hi < times.size() && times[hi] < times[lo] + spanMicros) ++hi;
        if (static_cast<long long>(hi - lo) > bestCount) {
            bestCount = static_cast<long long>(hi - lo);
            bestStart = times[lo];
        }
    }
}

} }
