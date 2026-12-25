// (added by the lead at 12:03 AM 12-11 for the bench): the process-memory reading of fm_group_test.cpp's "bench",
// for the Linux build of that test only (see fm_win_output.h in this folder). Reads VmRSS / VmHWM from /proc/self/status.
#pragma once
#include <cstddef>
#include <cstdio>
#include <cstring>

struct PROCESS_MEMORY_COUNTERS {
    unsigned long cb;
    size_t WorkingSetSize;
    size_t PeakWorkingSetSize;
};

inline int GetCurrentProcess() { return 0; }
inline int GetProcessMemoryInfo(int, PROCESS_MEMORY_COUNTERS* p, unsigned long)
{
    std::FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    unsigned long long kb;
    while (std::fgets(line, sizeof line, f)) {
        if (std::sscanf(line, "VmRSS: %llu kB", &kb) == 1) p->WorkingSetSize = static_cast<size_t>(kb) * 1024;
        else if (std::sscanf(line, "VmHWM: %llu kB", &kb) == 1) p->PeakWorkingSetSize = static_cast<size_t>(kb) * 1024;
    }
    std::fclose(f);
    return 1;
}
