// the sending program (stands for the player's playback thread). Prints one JSON line.
//   midiproc-send --path direct|ring|each [--rate N | --rate max] [--seconds S] [--slots N] [--work NS] [--spin 1] [--timing 0]
//                 [--fault crash|hang|skip --fault-at N] [--drop-ms MS] [--helper <exe>] [--hang-ms MS]
// direct: the made-up output is called in this process. ring: messages go through shared memory and the call returns at once while
// there is room for it (--slots). each: the same, but every call waits until the helper's driver has returned.
// Messages are sent in groups, one group each millisecond (the way chords arrive), both programs below normal priority.
// Exit: 0 every message accounted for in order; 1 a check failed; 2 ERROR (could not run); a crash or hang ordered with --path direct
// takes this program down, which is the point.
#include "midiproc_shared.h"
#include <string>
#include <vector>
using namespace midiproc;

namespace {
uint64_t g_hz = 0;
double us(uint64_t ticks) { return static_cast<double>(ticks) * 1e6 / static_cast<double>(g_hz); }

void calibrate()
{
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    const uint64_t t0 = __rdtsc();
    Sleep(200);
    QueryPerformanceCounter(&b);
    const uint64_t t1 = __rdtsc();
    g_hz = static_cast<uint64_t>(static_cast<double>(t1 - t0) * static_cast<double>(f.QuadPart) / static_cast<double>(b.QuadPart - a.QuadPart));
}

uint64_t cycles(HANDLE p) { ULONG64 c = 0; QueryProcessCycleTime(p, &c); return c; }

int error(const char* what) { printf("{\"error\":\"%s\",\"code\":%lu}\n", what, GetLastError()); return 2; }

struct Helper {
    HANDLE map = nullptr, wake = nullptr, process = nullptr;
    Shared* shared = nullptr;
    double startMs = 0;
    bool start(const std::wstring& exe, const Settings& settings, HANDLE job, int number)
    {
        const uint64_t t0 = __rdtsc();
        wchar_t mapName[80], wakeName[80];
        swprintf_s(mapName, L"midiproc-%lu-%d-map", GetCurrentProcessId(), number);
        swprintf_s(wakeName, L"midiproc-%lu-%d-wake", GetCurrentProcessId(), number);
        map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), mapName);
        wake = CreateEventW(nullptr, FALSE, FALSE, wakeName);
        shared = map ? static_cast<Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
        if (!shared || !wake) return false;
        shared->settings = settings;
        shared->magic = kMagic;
        for (uint32_t i = 0; i < kRingEntries; i += 64) shared->ring[i].stamp = 0;   // memory present before the run
        std::wstring line = L"\"" + exe + L"\" " + mapName + L" " + wakeName + L" " + std::to_wstring(GetCurrentProcessId());
        STARTUPINFOW si = { sizeof si };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS,
                nullptr, nullptr, &si, &pi)) return false;
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        while (!shared->ready.load()) {
            if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) return false;
            if (us(__rdtsc() - t0) > 10e6) return false;
            Sleep(0);
        }
        startMs = us(__rdtsc() - t0) / 1000;
        return true;
    }
    void wake_if_sleeping()
    {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (shared->sleeping.load(std::memory_order_relaxed)) SetEvent(wake);
    }
    void end(bool kill)
    {
        if (kill) TerminateProcess(process, 7);
        else { shared->stop.store(1); SetEvent(wake); }
        if (WaitForSingleObject(process, 5000) != WAIT_OBJECT_0) TerminateProcess(process, 8);
    }
};
} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    std::wstring path, exe, fault = L"none";
    double rate = 1000, seconds = 5, dropMs = 0, hangMs = 2000;
    uint32_t slots = kRingEntries;
    Settings set = {};
    set.timing = 1;
    if (argc % 2 == 0) return error("options come in pairs");
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring k = argv[i], v = argv[i + 1];
        if (k == L"--path") path = v;
        else if (k == L"--rate") rate = v == L"max" ? 0 : _wtof(v.c_str());
        else if (k == L"--seconds") seconds = _wtof(v.c_str());
        else if (k == L"--slots") slots = static_cast<uint32_t>(_wtoi(v.c_str()));
        else if (k == L"--work") set.workNanoseconds = static_cast<uint32_t>(_wtoi(v.c_str()));
        else if (k == L"--spin") set.spinOnly = v == L"1";
        else if (k == L"--timing") set.timing = v == L"1";
        else if (k == L"--fault") fault = v;
        else if (k == L"--fault-at") set.faultAt = static_cast<uint32_t>(_wtoi(v.c_str()));
        else if (k == L"--drop-ms") dropMs = _wtof(v.c_str());
        else if (k == L"--hang-ms") hangMs = _wtof(v.c_str());
        else if (k == L"--helper") exe = v;
        else return error("unknown option");
    }
    set.fault = fault == L"crash" ? kCrash : fault == L"hang" ? kHang : fault == L"skip" ? kSkip : kNone;
    if (set.fault == kNone && fault != L"none") return error("unknown fault");
    const bool direct = path == L"direct", each = path == L"each";
    if (!direct && !each && path != L"ring") return error("--path must be direct, ring or each");
    if (seconds <= 0 || seconds > 20 || slots < 1 || slots > kRingEntries || rate < 0 || (rate > 0 && rate < 1000)) return error("value out of range");
    calibrate();
    set.ticksPerSecond = g_hz;
    set.lifeSeconds = static_cast<uint32_t>(seconds) + 30;

    HANDLE job = CreateJobObjectW(nullptr, nullptr);   // the helper cannot outlive this program
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);

    Helper helper;
    std::vector<Results> own(1);
    MadeUpOutput output;
    output.init(&set, &own[0]);
    SendEntry volatile entry = made_up_send;
    if (!direct) {
        if (exe.empty()) {
            wchar_t self[MAX_PATH];
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            exe = self;
            exe = exe.substr(0, exe.find_last_of(L'\\') + 1) + L"midiproc-helper.exe";
        }
        if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return error("helper program not found");
        if (!helper.start(exe, set, job, 0)) return error("helper did not start");
    }
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!timer) return error("no high-resolution timer");

    const uint32_t group = rate > 0 ? static_cast<uint32_t>(rate / 1000) : 1000;
    const uint64_t period = g_hz / 1000;
    std::vector<uint64_t> dueOf(kRingEntries);
    uint32_t next = 0;                // number of the next message for the current helper
    uint64_t sent = 0, dropped = 0, lost = 0, received = 0, orderErrors = 0;
    uint32_t cachedTail = 0, lastTail = 0;
    uint64_t lastMove = __rdtsc();
    bool failed = false;
    const char* seenAs = "";
    double detectMs = 0, restartMs = 0;
    int restarts = 0;
    uint64_t sendTicks = 0, worstSeen = 0, worstCounted = 0;
    uint32_t mostWaiting = 0;
    const double firstStart = helper.startMs;

    // True: the helper is gone or has finished nothing for hangMs although messages wait.
    auto check_helper = [&]() {
        if (WaitForSingleObject(helper.process, 0) == WAIT_OBJECT_0) { seenAs = "ended"; return true; }
        const uint32_t tail = helper.shared->tail.load(std::memory_order_acquire);
        const uint64_t now = __rdtsc();
        if (tail != lastTail || tail == next) { lastTail = tail; lastMove = now; return false; }
        if (us(now - lastMove) > hangMs * 1000) { seenAs = "stopped answering"; return true; }
        return false;
    };
    auto send = [&](uint64_t due, uint32_t late, uint64_t stamp, bool wake) {
        if (direct) { entry(&output, next++, stamp, late); return; }
        Shared* s = helper.shared;
        if (next - cachedTail >= slots) {
            for (uint32_t looks = 1; next - (cachedTail = s->tail.load(std::memory_order_acquire)) >= slots; ++looks) {
                if (looks == 1) helper.wake_if_sleeping();
                if ((looks & 1023) == 0) { if (check_helper()) { failed = true; return; } SwitchToThread(); }
                _mm_pause();
            }
        }
        Entry& e = s->ring[next & (kRingEntries - 1)];
        e.stamp = stamp; e.message = next; e.lateTicks = late;
        dueOf[next & (kRingEntries - 1)] = due;
        s->head.store(++next, std::memory_order_release);
        if (wake || each) helper.wake_if_sleeping();
        if (each) {
            for (uint32_t looks = 1; s->tail.load(std::memory_order_acquire) != next; ++looks) {
                if ((looks & 1023) == 0) { if (check_helper()) { failed = true; return; } SwitchToThread(); }
                _mm_pause();
            }
        }
    };

    const uint64_t cpuSelf0 = cycles(GetCurrentProcess());
    const uint64_t cpuHelper0 = direct ? 0 : cycles(helper.process);
    uint64_t cpuHelper = 0;
    const uint64_t begin = __rdtsc() + g_hz / 100, stopAt = begin + static_cast<uint64_t>(seconds * static_cast<double>(g_hz));
    const uint64_t groups = static_cast<uint64_t>(seconds * 1000);
    uint64_t t = 0;
    for (uint64_t g = 0; rate > 0 ? g < groups : t < stopAt; ++g) {
        const uint64_t due = rate > 0 ? begin + g * period : __rdtsc();
        t = __rdtsc();
        while (t < due) {
            const double left = us(due - t);
            if (left > 300) {
                LARGE_INTEGER wait;
                wait.QuadPart = -static_cast<LONGLONG>((left - 200) * 10);
                SetWaitableTimer(timer, &wait, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(timer, 100);
            } else _mm_pause();
            t = __rdtsc();
        }
        const uint64_t groupStart = t;
        uint64_t now = t;
        for (uint32_t i = 0; i < group && !failed; ++i) {
            if (set.timing) {
                now = __rdtsc();
                const uint64_t late = now > due ? now - due : 0;
                if (dropMs > 0 && us(late) > dropMs * 1000) { ++dropped; continue; }   // the song's own rule: too late, left out
                const uint64_t lateSteps = late / 64;
                send(due, lateSteps > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(lateSteps), now, i == 0);
            } else send(due, 0, 0, i == 0);
            if (!failed) ++sent;
        }
        if (!direct && !failed) helper.wake_if_sleeping();
        now = __rdtsc();
        sendTicks += now - groupStart;
        if (rate > 0) {
            const uint64_t seen = now > due ? now - due : 0;       // what the player's lag figure would read
            if (seen > worstSeen) worstSeen = seen;
            uint64_t counted = seen;
            if (!direct) {                                        // the same figure from the helper's count of finished messages
                const uint32_t tail = helper.shared->tail.load(std::memory_order_acquire);
                const uint32_t waiting = next - tail;
                if (waiting > mostWaiting) mostWaiting = waiting;
                if (waiting != 0) counted = now - dueOf[tail & (kRingEntries - 1)];
            }
            if (counted > worstCounted) worstCounted = counted;
        }
        if (!direct && !failed && check_helper()) failed = true;
        if (failed) {   // the helper is lost: end it, start another, carry on with the song
            const uint64_t found = __rdtsc();
            Results& r = helper.shared->results;
            if (r.faultStamp != 0) detectMs = us(found - r.faultStamp) / 1000;
            helper.end(true);
            received += r.count; orderErrors += r.orderErrors;
            lost += next - r.count;
            sent += 0;
            if (++restarts > 3) { printf("{\"error\":\"helper lost more than three times\"}\n"); return 2; }
            Settings again = set;
            again.fault = kNone;
            Helper fresh;
            const uint64_t t0 = __rdtsc();
            if (!fresh.start(exe, again, job, restarts)) return error("helper did not start again");
            restartMs = us(__rdtsc() - t0) / 1000;
            helper = fresh;
            next = cachedTail = lastTail = 0;
            lastMove = __rdtsc();
            failed = false;
        }
    }
    const uint64_t endSend = __rdtsc();
    if (!direct) {   // everything still waiting is played before the count is taken
        while (helper.shared->tail.load(std::memory_order_acquire) != next) {
            if (check_helper()) { printf("{\"error\":\"helper lost while the rest was played\"}\n"); return 2; }
            Sleep(1);
        }
    }
    const uint64_t endAll = __rdtsc();
    const uint64_t cpuSelf = cycles(GetCurrentProcess()) - cpuSelf0;
    if (!direct) { cpuHelper = cycles(helper.process) - (restarts ? 0 : cpuHelper0); helper.end(false); }
    const Results& last = direct ? own[0] : helper.shared->results;
    received += last.count; orderErrors += last.orderErrors;
    // A message being written when the helper was lost is in `next` (so in `lost`) only if it was put in the ring.
    const uint64_t accounted = received + lost;
    const uint64_t tolerance = static_cast<uint64_t>(restarts);
    const bool pass = orderErrors == 0 && accounted >= sent && accounted <= sent + tolerance && sent > 0;
    const double wall = us((direct ? endSend : endAll) - begin) / 1e6;
    printf("{\"pass\":%s,\"path\":\"%ls\",\"helper_bits\":%u,\"asked_rate\":%.0f,\"seconds\":%.2f,\"slots\":%u,\"work_ns\":%u,\"spin\":%u,"
           "\"sent\":%llu,\"received\":%llu,\"lost\":%llu,\"dropped\":%llu,\"order_errors\":%llu,\"per_second\":%.0f,\"send_ns\":%.1f,"
           "\"transit_us\":[%.3f,%.3f,%.3f],\"real_lag_ms\":[%.3f,%.3f,%.3f],\"seen_lag_ms\":%.3f,\"counted_lag_ms\":%.3f,\"most_waiting\":%u,"
           "\"cpu_sender_percent\":%.1f,\"cpu_helper_percent\":%.1f,\"helper_start_ms\":%.1f,\"restarts\":%d,\"noticed_as\":\"%s\","
           "\"noticed_after_ms\":%.2f,\"restart_ms\":%.1f}\n",
        pass ? "true" : "false", path.c_str(), direct ? 0u : helper.shared->bits, rate, seconds, slots, set.workNanoseconds, set.spinOnly,
        sent, received, lost, dropped, orderErrors, static_cast<double>(received) / wall,
        static_cast<double>(sendTicks) * 1e9 / static_cast<double>(g_hz) / static_cast<double>(sent ? sent : 1),
        us(last.transit.at(0.5)), us(last.transit.at(0.99)), us(last.transit.largest),
        us(last.lag.at(0.5)) / 1000, us(last.lag.at(0.99)) / 1000, us(last.lag.largest) / 1000, us(worstSeen) / 1000, us(worstCounted) / 1000,
        mostWaiting, us(cpuSelf) / 1e4 / wall, us(cpuHelper) / 1e4 / wall, firstStart, restarts, seenAs, detectMs, restartMs);
    return pass ? 0 : 1;
}
