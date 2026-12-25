#define WIN32_LEAN_AND_MEAN
#include "win32_timing.h"

#include "midibn/user_messages.h"

#include <windows.h>
#include <mmsystem.h>
#include <process.h>

#include <atomic>
#include <climits>
#include <new>
#include <stdexcept>
#include <vector>

namespace midibn {
namespace win32 {

namespace {

const DWORD kCreateWaitableTimerHighResolution = 0x00000002;
const DWORD kTimerAllAccess = 0x1F0003;

typedef HANDLE(WINAPI* CreateWaitableTimerExWFn)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
typedef HRESULT(WINAPI* SetThreadDescriptionFn)(HANDLE, PCWSTR);

volatile LONG g_policy_normal_threads = 0;
volatile LONG g_policy_yield_ms = 0;
volatile LONG g_policy_nap = 0;
volatile LONG g_period_holders = 0;             // waiters holding timeBeginPeriod(1) now
volatile LONG g_waiter_wants_period_test = 0;   // tests only (set_waiter_wants_period_for_tests)
volatile LONG g_policy_slice_ms = -1;   // test switch --few-cpu-slice; -1 = no override
volatile LONG g_option_in_process = 0;  // the selected output renders inside this process (built-in synth, KDMAPI)
volatile bool g_force_one_core = false;
volatile LONG g_option_normal = 0;   // the option is on with the pre-12-04 form: playback at Normal (DD-112; project decision of 2026-10-28)
volatile LONG g_option_on = 0;       // the menu option "Let other programs run while playback is behind" is on (any form)

// The live threads that were started at Above Normal, so the option can lower (or restore) them at once, also while playing.
struct LiveThreads {
    CRITICAL_SECTION lock;
    std::vector<HANDLE> handles;
    LiveThreads() { InitializeCriticalSection(&lock); }
    ~LiveThreads() { DeleteCriticalSection(&lock); }
};
LiveThreads& live_threads() { static LiveThreads threads; return threads; }

uint32_t usable_processors()
{
    DWORD_PTR processMask = 0, systemMask = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask) || processMask == 0) {
        SYSTEM_INFO info;
        GetSystemInfo(&info);
        return info.dwNumberOfProcessors ? info.dwNumberOfProcessors : 1;
    }
    uint32_t count = 0;
    for (DWORD_PTR m = processMask; m != 0; m &= m - 1) ++count;
    return count ? count : 1;
}

} // namespace

void set_few_cpu_policy(bool normalThreads, int yieldMilliseconds)
{
    InterlockedExchange(&g_policy_normal_threads, normalThreads ? 1 : 0);
    InterlockedExchange(&g_policy_yield_ms, yieldMilliseconds < 0 ? 0 : yieldMilliseconds);
}

uint32_t count_physical_cores(const void* processorInformation, size_t bytes)
{
    const SYSTEM_LOGICAL_PROCESSOR_INFORMATION* entries = static_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION*>(processorInformation);
    size_t count = bytes / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
    uint32_t cores = 0;
    for (size_t i = 0; entries && i < count; ++i)
        if (entries[i].Relationship == RelationProcessorCore) ++cores;
    return cores;
}

bool few_cpu_yield_option_offered(uint32_t physicalCores, uint32_t logicalProcessors)
{
    return physicalCores != 0 ? physicalCores == 1 : logicalProcessors == 1;
}

uint32_t system_logical_processor_count()
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors ? info.dwNumberOfProcessors : 1;
}

uint32_t physical_core_count()
{
    if (g_force_one_core) return 1;
    typedef BOOL(WINAPI* GetLogicalProcessorInformationFn)(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION, PDWORD);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    GetLogicalProcessorInformationFn fn = kernel ? reinterpret_cast<GetLogicalProcessorInformationFn>(
        reinterpret_cast<void*>(GetProcAddress(kernel, "GetLogicalProcessorInformation"))) : nullptr;
    if (!fn) return 0;
    DWORD bytes = 0;
    fn(nullptr, &bytes);
    if (bytes == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return 0;
    std::vector<unsigned char> buffer(bytes);
    if (!fn(reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION>(buffer.data()), &bytes)) return 0;
    return count_physical_cores(buffer.data(), bytes);
}

void set_force_one_physical_core(bool force) { g_force_one_core = force; }

bool few_cpu_yield_option_available() { return few_cpu_yield_option_offered(physical_core_count(), system_logical_processor_count()); }

bool few_cpu_normal_threads_active() { return g_option_normal != 0 || (g_policy_normal_threads != 0 && usable_processors() <= 2); }

int playback_thread_priority(bool optionOn, bool testSwitchNormal, uint32_t usableProcessors)
{
    return optionOn || (testSwitchNormal && usableProcessors <= 2) ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_ABOVE_NORMAL;
}

void set_few_cpu_option_normal_priority(bool on)
{
    InterlockedExchange(&g_option_on, on ? 1 : 0);
    InterlockedExchange(&g_option_normal, on && few_cpu_slice_milliseconds() == 0 ? 1 : 0);   // the 16 ms form keeps Above Normal
    LiveThreads& live = live_threads();
    EnterCriticalSection(&live.lock);
    const int priority = playback_thread_priority(g_option_normal != 0, g_policy_normal_threads != 0, usable_processors());
    for (size_t i = 0; i < live.handles.size(); ++i) SetThreadPriority(live.handles[i], priority);
    LeaveCriticalSection(&live.lock);
}

void apply_current_thread_priority_for_policy()
{
    SetThreadPriority(GetCurrentThread(), playback_thread_priority(g_option_normal != 0, g_policy_normal_threads != 0, usable_processors()));
}

int few_cpu_yield_milliseconds_active() { return g_policy_yield_ms > 0 && usable_processors() <= 2 ? static_cast<int>(g_policy_yield_ms) : 0; }
// what the MIDI Out log header reports as "let other programs run": the test-switch policy or the menu option (the option sets g_option_normal), in ms; 0 = off
int few_cpu_yield_milliseconds_reported() { const int p = few_cpu_yield_milliseconds_active(); return p > 0 ? p : (g_option_on != 0 && usable_processors() <= 2 ? (few_cpu_option_yield_microseconds() + 999) / 1000 : 0); }

// SwitchToThread only hands the processor to a thread of the same or higher priority (measured: it does not help a Normal
// thread); a 1 ms nap (Sleep(1)) lets every ready thread run. Nap mode is the option "nap=MS".
void set_few_cpu_nap(bool nap) { InterlockedExchange(&g_policy_nap, nap ? 1 : 0); }
volatile LONG g_behind_yields = 0;   // yields while behind (read by the 98 MIDI Out timing log)
long behind_yield_count() { return g_behind_yields; }
// the option's 16 ms form naps (every ready thread runs, also lower-priority ones); the pre-12-04 form and the test
// policy "yield=MS" keep SwitchToThread, "nap=MS" naps.
void Win32EngineServices::yield_to_others()
{
    g_behind_yields = g_behind_yields + 1;
    if (g_policy_nap || (g_option_on != 0 && few_cpu_slice_milliseconds() > 0)) nap_one_millisecond(); else SwitchToThread();
}
int few_cpu_option_slice_for(int overrideMilliseconds, bool inProcessSynth)
{
    if (overrideMilliseconds >= 0) return overrideMilliseconds;
    return inProcessSynth ? 0 : kFewCpuSliceDefaultMilliseconds;
}
void set_few_cpu_slice(int milliseconds) { InterlockedExchange(&g_policy_slice_ms, milliseconds >= 0 ? milliseconds : -1); }
int few_cpu_slice_override() { return static_cast<int>(g_policy_slice_ms); }
void set_few_cpu_option_in_process_synth(bool inProcessSynth) { InterlockedExchange(&g_option_in_process, inProcessSynth ? 1 : 0); }
int few_cpu_slice_milliseconds() { return few_cpu_option_slice_for(static_cast<int>(g_policy_slice_ms), g_option_in_process != 0); }
int few_cpu_option_yield_microseconds() { const int s = few_cpu_slice_milliseconds(); return s > 0 ? s * 1000 : kFewCpuYieldOptionMicroseconds; }
int few_cpu_option_check_every() { return few_cpu_slice_milliseconds() > 0 ? 4 : 64; }

// Sleep(1) lasts a whole timer period: 15.6 ms on Windows 10 2004 and later unless this process asked for 1 ms (the x64/x86
// waiter uses a high-resolution timer instead and does not ask). A high-resolution waitable timer (Windows 10 1803+) wakes after
// about 1 ms. XP and 98 have none: Sleep(1), with timeBeginPeriod(1) held by the XP waiter and the 98 display pacer.
void nap_one_millisecond()
{
#ifndef MIDIBN_WIN98_BUILD
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    CreateWaitableTimerExWFn createEx = kernel
        ? reinterpret_cast<CreateWaitableTimerExWFn>(reinterpret_cast<void*>(GetProcAddress(kernel, "CreateWaitableTimerExW"))) : nullptr;
    HANDLE timer = createEx != nullptr ? createEx(nullptr, nullptr, kCreateWaitableTimerHighResolution, kTimerAllAccess) : nullptr;
    if (timer != nullptr) {
        LARGE_INTEGER due;
        due.QuadPart = -10000;   // 1 ms from now (100 ns units)
        const bool set = SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != FALSE;
        if (set) WaitForSingleObject(timer, 100);
        CloseHandle(timer);
        if (set) return;
    }
#endif
    Sleep(1);
}

// ---- the counter without sleep (win32_timing.h)
#ifdef MIDIBN_WIN98_BUILD
int64_t awake_counter_now()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}
int64_t slept_ticks() { return 0; }
static bool sleep_is_measured() { return false; }
#else
namespace {

// A 64-bit value every clock reading looks at. In 32-bit programs std::atomic would lock the bus for each load with the XP tools;
// two plain halves do. g_next_check moves twice a second: caught half written (once in minutes at most) it is too small, and then this
// reading compares once more, or too large, and then this one reading does not compare. g_slept only changes after a sleep, and then
// the reader's counter is already past the old g_next_check, so it goes to compare_with_awake_time and uses neither half.
#ifdef _M_IX86
struct SharedTicks {
    volatile int64_t value;
    int64_t load() const { return value; }
    void store(int64_t v) { value = v; }
};
#else
struct SharedTicks {
    std::atomic<int64_t> value;
    int64_t load() const { return value.load(std::memory_order_acquire); }
    void store(int64_t v) { value.store(v, std::memory_order_release); }
};
#endif
SharedTicks g_next_check = { 0 };   // counter reading from which the next comparison is due; INT64_MAX: nothing to compare with
SharedTicks g_slept = { 0 };        // written before g_next_check, read after it

typedef BOOL(WINAPI* QueryUnbiasedInterruptTimeFn)(PULONGLONG);

struct SleepState {
    CRITICAL_SECTION lock;
    QueryUnbiasedInterruptTimeFn awake_time = nullptr;
    int64_t frequency = 1;
    bool compared = false;
    int64_t last_counter = 0;      // read just after last_awake
    ULONGLONG last_awake = 0;      // 100 ns units; moves on once per timer tick (at most 15.6 ms)
    SleepState()
    {
        InitializeCriticalSection(&lock);
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        if (kernel) awake_time = reinterpret_cast<QueryUnbiasedInterruptTimeFn>(
            reinterpret_cast<void*>(GetProcAddress(kernel, "QueryUnbiasedInterruptTime")));
        LARGE_INTEGER f;
        if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) frequency = f.QuadPart;
    }
    ~SleepState() { DeleteCriticalSection(&lock); }
};
SleepState& sleep_state() { static SleepState* state = new SleepState(); return *state; }   // kept to the end: other threads may still read

int64_t raw_counter()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}

int64_t compare_with_awake_time()
{
    SleepState& s = sleep_state();
    EnterCriticalSection(&s.lock);
    int64_t before = 0, after = 0;
    ULONGLONG awake = 0;
    bool known = false;
    for (int i = 0; i < 4; ++i) {   // again when this thread was held up between the readings
        before = raw_counter();
        known = s.awake_time != nullptr && s.awake_time(&awake);
        after = raw_counter();
        if (!known || after - before <= s.frequency / 100) break;
    }
    if (!known) {
        g_next_check.store(INT64_MAX);
        LeaveCriticalSection(&s.lock);
        return after - g_slept.load();
    }
    if (s.compared) {
        const double frequency = static_cast<double>(s.frequency);
        // At least this long between the two readings of the awake time, so being held up never looks like sleep.
        const double passed = static_cast<double>(before - s.last_counter);
        const double slept = passed - static_cast<double>(static_cast<LONGLONG>(awake - s.last_awake)) * frequency / 1e7;
        // A second and more, and more than two clocks can drift apart (a two-thousandth) if nobody read this one for hours.
        // 20 ms less than measured (a tick of the awake time and a little), so that this clock never goes back.
        if (slept >= frequency + passed / 2000) g_slept.store(g_slept.load() + static_cast<int64_t>(slept - frequency / 50));
    }
    s.compared = true;
    s.last_counter = after;
    s.last_awake = awake;
    const int64_t result = after - g_slept.load();
    g_next_check.store(after + s.frequency / 2);   // less than the shortest sleep that counts: the first reading after one compares
    LeaveCriticalSection(&s.lock);
    return result;
}

} // namespace

int64_t awake_counter_now()
{
    const int64_t next = g_next_check.load();   // before g_slept, and both before the counter (see SharedTicks)
    const int64_t slept = g_slept.load();
    const int64_t now = raw_counter();
    return now < next ? now - slept : compare_with_awake_time();
}
int64_t slept_ticks() { return g_slept.load(); }
static bool sleep_is_measured() { return g_next_check.load() != INT64_MAX; }
#endif

QpcClock::QpcClock()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    frequency_ = f.QuadPart;
}

int64_t QpcClock::now_ticks() const { return awake_counter_now(); }

Win32WakeEvent::Win32WakeEvent(bool initiallySet, bool autoReset)
    : handle_(CreateEventW(nullptr, autoReset ? FALSE : TRUE, initiallySet ? TRUE : FALSE, nullptr))
{
    if (handle_ == nullptr) throw std::runtime_error("Unable to create a wake event.");
}

Win32WakeEvent::~Win32WakeEvent() { CloseHandle(handle_); }
void Win32WakeEvent::set() { SetEvent(handle_); }
void Win32WakeEvent::reset() { ResetEvent(handle_); }

bool Win32WakeEvent::wait(int32_t timeoutMilliseconds)
{
    DWORD timeout = timeoutMilliseconds < 0 ? INFINITE : static_cast<DWORD>(timeoutMilliseconds);
    return WaitForSingleObject(handle_, timeout) == WAIT_OBJECT_0;
}

std::unique_ptr<Win32Waiter> Win32Waiter::create(Win32WakeEvent& wake, std::string& error)
{
    HANDLE timer = nullptr;
    bool highResolution = false;
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    CreateWaitableTimerExWFn createEx = kernel
        ? reinterpret_cast<CreateWaitableTimerExWFn>(GetProcAddress(kernel, "CreateWaitableTimerExW")) : nullptr;
    // test switch: MIDIBN_TEST_XP_PATHS (any value) acts as if Windows had no high-resolution timer, as on XP.
    if (createEx != nullptr && GetEnvironmentVariableW(L"MIDIBN_TEST_XP_PATHS", nullptr, 0) == 0) {
        timer = createEx(nullptr, nullptr, kCreateWaitableTimerHighResolution, kTimerAllAccess);
        highResolution = timer != nullptr;
    }
    if (timer == nullptr) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
#ifndef MIDIBN_WIN98_BUILD
    if (timer == nullptr) {
        error = "Unable to create the playback timer.";
        return nullptr;
    }
#endif
    // Windows 98 fork (trial 12): Windows 95 has no waitable timers ("Unable to create the playback timer."); without one the
    // waiter sleeps on the wake event with a whole-millisecond time-out (1 ms timer period held); the spin covers the rest.
    return std::unique_ptr<Win32Waiter>(new Win32Waiter(wake, timer, highResolution));
}

namespace {

// .NET Framework Environment.ProcessorCount (as PlatformHelper.IsSingleProcessor
// reads it): the processors this process may run on.
bool single_processor()
{
    DWORD_PTR processMask = 0;
    DWORD_PTR systemMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask) && processMask != 0) {
        int count = 0;
        for (DWORD_PTR m = processMask; m != 0; m &= m - 1) ++count;
        return count == 1;
    }
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors == 1;
}

volatile LONG g_stamped_outputs = 0;   //
} // namespace

void note_stamped_output_open(bool open)
{
    if (open) InterlockedIncrement(&g_stamped_outputs);
    else InterlockedDecrement(&g_stamped_outputs);
}

bool stamped_output_open() { return g_stamped_outputs > 0; }

bool WaitLeadPolicy::dense() const
{
    if (count_ < kDenseSteps) return false;
    const int64_t oldest = targets_[next_];
    const int64_t newest = targets_[(next_ + kDenseSteps - 1) % kDenseSteps];
    return newest - oldest <= frequency_ * kDenseSpanUs / 1000000;
}

int64_t WaitLeadPolicy::lead_for_wait(int64_t nowQpc, int64_t targetQpc)
{
    if (!window_started_ || nowQpc < window_start_ || nowQpc - window_start_ >= frequency_) {
        window_start_ = nowQpc;   // a new second: its spin budget starts again
        window_started_ = true;
        spent_ = 0;
    }
    const int64_t nearTicks = frequency_ * 20 / 1000000;   // 20 us
    if (count_ > 0) {
        const int64_t last = targets_[(next_ + kDenseSteps - 1) % kDenseSteps];
        if (targetQpc < last - frequency_ / 1000) count_ = 0;   // clearly earlier than the last step: start over
        else if (targetQpc - last <= nearTicks) return decide();      // the same step waited for again (woken, then waiting on)
    }
    gap_ticks_ = count_ > 0 ? targetQpc - targets_[(next_ + kDenseSteps - 1) % kDenseSteps] : -1;
    if (count_ == 0) next_ = 0;
    targets_[next_] = targetQpc;
    next_ = (next_ + 1) % kDenseSteps;
    if (count_ < kDenseSteps) ++count_;
    return decide();
}

int64_t WaitLeadPolicy::decide()
{
    int64_t lead = kBaseLeadUs;
    switch (mode_) {
    case Mode::Base:
        break;
    case Mode::DenseBudget:   // option B, unchanged
        if (adaptive_lead_us_ > kBaseLeadUs && dense() && spent_ * 1000 < frequency_ * kBudgetPerMille) lead = adaptive_lead_us_;
        break;
    case Mode::Adaptive:      // option A (02d79091)
        lead = adaptive_lead_us_;
        break;
    case Mode::CappedAdaptive: {   // at most cap_percent_ of the time since the step before
        lead = adaptive_lead_us_;
        if (gap_ticks_ >= 0) {
            const int64_t gapUs = gap_ticks_ < INT64_MAX / 1000000 ? gap_ticks_ * 1000000 / frequency_ : INT64_MAX / 100;
            const int64_t capUs = gapUs * cap_percent_ / 100;
            if (lead > capUs) lead = capUs;
        }
        if (lead < kBaseLeadUs) lead = kBaseLeadUs;
        break;
    }
    }
    if (!enabled_) lead = kBaseLeadUs;
    extended_ = lead > kBaseLeadUs;
    chosen_lead_us_ = lead;
    return lead;
}

namespace {
volatile LONG g_lead_mode = static_cast<LONG>(WaitLeadPolicy::Mode::DenseBudget);   //
volatile LONG g_lead_cap_percent = WaitLeadPolicy::kDefaultCapPercent;
}

void set_wait_lead_mode(WaitLeadPolicy::Mode mode, int capPercent)
{
    InterlockedExchange(&g_lead_cap_percent, capPercent);
    InterlockedExchange(&g_lead_mode, static_cast<LONG>(mode));
}

WaitLeadPolicy::Mode wait_lead_mode() { return static_cast<WaitLeadPolicy::Mode>(g_lead_mode); }
int wait_lead_cap_percent() { return static_cast<int>(g_lead_cap_percent); }

WaitLeadPolicy::Mode lead_mode_for_timer_setting(int timerMode)
{
    switch (timerMode) {
    case 1: return WaitLeadPolicy::Mode::CappedAdaptive;
    case 2: return WaitLeadPolicy::Mode::Adaptive;
    case 3: return WaitLeadPolicy::Mode::Base;
    default: return WaitLeadPolicy::Mode::DenseBudget;
    }
}

void apply_timer_mode_setting(int timerMode)
{
    set_wait_lead_mode(lead_mode_for_timer_setting(timerMode), WaitLeadPolicy::kDefaultCapPercent);
}

bool timer_modes_apply_here() { return !single_processor(); }

int timer_period_holders() { return static_cast<int>(g_period_holders); }
void set_waiter_wants_period_for_tests(bool always) { InterlockedExchange(&g_waiter_wants_period_test, always ? 1 : 0); }

void WaitLeadPolicy::timer_woke(int64_t lateUs)
{
    if (lateUs + kSlackUs > adaptive_lead_us_) adaptive_lead_us_ = lateUs + kSlackUs < kMaxLeadUs ? lateUs + kSlackUs : kMaxLeadUs;
    else if (adaptive_lead_us_ > kBaseLeadUs) adaptive_lead_us_ -= 1;
}

Win32Waiter::Win32Waiter(Win32WakeEvent& wake, void* timer, bool highResolution)
    : wake_(wake), timer_(timer), high_resolution_(highResolution), single_processor_(single_processor())
{
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    qpc_frequency_ = frequency.QuadPart;
    lead_.set_frequency(qpc_frequency_);
    lead_.set_enabled(!single_processor_);   // one processor: 200 us exactly as before (its spin yields on every turn)
    lead_.set_mode(wait_lead_mode(), wait_lead_cap_percent());   // DenseBudget (option B) unless the setting or a measurement chose another
    // below, only whether this waiter wants the period; it is taken at the first wait (take_period), not here.
    // (project decision of 12-17): without a
    // high-resolution timer (Windows XP, Vista, 7, 8 and 10 before 1803) the plain waitable timer wakes on the system tick, 15.6 ms
    // unless some program asked for 1 ms; the lead above covers at most 2 ms, so notes went out 0-15.6 ms late, varying from note to
    // note. Only the display pacer's timer mode asked for 1 ms, and with desktop composition on it runs on DwmFlush instead.
    // (project decision): the XP and 9x
    // builds follow the same rule (they always asked before); on XP and 9x there is no high-resolution timer, so they still ask there.
    wants_period_ = !highResolution;
#ifdef MIDIBN_WIN98_BUILD
    // the 9x clock (w98_clock.cpp) runs on timeGetTime when the performance counter fails its check, reported as
    // exactly 1,000,000 ticks per second, and it no longer holds 1 ms for the program's life; then playback keeps it at 1 ms steps
    // through this waiter, also when the 9x build runs on a newer Windows with a high-resolution timer. Only while playing, as above.
    // (Read through the frequency so the programs that link this file without w98_clock.cpp still link; a real counter of exactly
    // 1 MHz only adds the 1 ms period while playing.)
    if (qpc_frequency_ == 1000000) wants_period_ = true;
#endif
    if (g_waiter_wants_period_test != 0) wants_period_ = true;
}

void Win32Waiter::take_period()
{
    if (period_held_ || !wants_period_) return;
    period_held_ = timeBeginPeriod(1) == TIMERR_NOERROR;
    if (period_held_) InterlockedIncrement(&g_period_holders);
}

void Win32Waiter::idle()
{
    if (!period_held_) return;
    timeEndPeriod(1);
    period_held_ = false;
    InterlockedDecrement(&g_period_holders);
}

Win32Waiter::~Win32Waiter()
{
    if (timer_) {
        CancelWaitableTimer(timer_);
        CloseHandle(timer_);
    }
    idle();   // Stop, the song's end, a seek's new run: the period goes with the waiter
}

platform::WaitResult Win32Waiter::wait(int64_t microseconds, platform::PlatformError& error)
{
    take_period();   // the first wait, and the first after a pause (idle)
    close_spin();
    lead_.forget_extended();
    if (microseconds <= 0) return platform::WaitResult::Elapsed;
    if (wake_.poll()) return platform::WaitResult::Woken;
    // Let the kernel timer handle the coarse portion, then yield/spin only
    // for the final 200 microseconds (v1 HighResolutionWaiter), or more in a
    // dense stretch while the spin budget lasts (WaitLeadPolicy).
    LARGE_INTEGER armed;
    armed.QuadPart = 0;
    int64_t lead = WaitLeadPolicy::kBaseLeadUs;
    if (timer_ != nullptr && qpc_frequency_ > 0 && !stamped_output_open()) {   // 200 us while one is open)
        const WaitLeadPolicy::Mode mode = wait_lead_mode();   // the player's setting may change during playback
        const int cap = wait_lead_cap_percent();
        if (mode != lead_.mode() || cap != lead_.cap_percent()) lead_.set_mode(mode, cap);
        armed.QuadPart = awake_counter_now();
        const int64_t ahead = microseconds < 60000000 ? microseconds : 60000000;   // (no overflow below)
        lead = lead_.lead_for_wait(armed.QuadPart, armed.QuadPart + ahead * qpc_frequency_ / 1000000);
    }
    int64_t coarse = microseconds - lead;
    if (coarse > 0) {
        if (coarse > INT64_MAX / 10) {
            error.type = "OverflowException";
            error.message = messages::wait_too_long();
            return platform::WaitResult::Failed;
        }
        if (timer_ == nullptr) {   // Windows 95 (see create): the wake event alone, whole milliseconds
            DWORD ms = static_cast<DWORD>(coarse / 1000);
            if (ms > 0 && WaitForSingleObject(wake_.native_handle(), ms) == WAIT_OBJECT_0) return platform::WaitResult::Woken;
            return wake_.poll() ? platform::WaitResult::Woken : platform::WaitResult::Elapsed;
        }
        // some timers go on during sleep and are then over when the PC wakes; the rest is waited for again below
        // (without it the caller would spin through it).
        const bool watchSleep = sleep_is_measured() && qpc_frequency_ > 0;
        const int64_t started = !watchSleep ? 0 : armed.QuadPart != 0 ? armed.QuadPart : awake_counter_now();
        const int64_t sleptBefore = slept_ticks();
        int64_t left = coarse;
    arm:;
        LARGE_INTEGER due;
        due.QuadPart = -(left * 10);
        if (!SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
            error.type = "Win32Exception";
            error.message = "Unable to arm the playback timer.";
            return platform::WaitResult::Failed;
        }
        HANDLE handles[2] = { timer_, wake_.native_handle() };
        DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (wait == WAIT_FAILED) {
            error.type = "Win32Exception";
            error.message = "The playback timer wait failed.";
            return platform::WaitResult::Failed;
        }
        if (wait == WAIT_OBJECT_0 + 1) return platform::WaitResult::Woken;
        if (wait == WAIT_OBJECT_0 && (armed.QuadPart != 0 || watchSleep)) {
            const int64_t woke = awake_counter_now();
            if (watchSleep && slept_ticks() != sleptBefore) {
                left = coarse - static_cast<int64_t>(static_cast<double>(woke - started) * 1e6 / static_cast<double>(qpc_frequency_));
                if (left > 0) goto arm;
            }
            else if (armed.QuadPart != 0) lead_.timer_woke((woke - armed.QuadPart) * 1000000 / qpc_frequency_ - coarse);
        }
    }
    return wake_.poll() ? platform::WaitResult::Woken : platform::WaitResult::Elapsed;
}

void Win32Waiter::begin_spin()
{
    close_spin();
    spins_ = 0;
    yielding_ = single_processor_;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    spin_started_ = now.QuadPart;
    last_spin_ = now.QuadPart;
    spin_open_ = lead_.extended();
    // Gives the time slice away after 1 ms beyond the lead (today: 1 ms after a 200 us lead).
    // the lead actually chosen; in option B that is the adaptive lead whenever extended, as before.)
    yield_after_ticks_ = qpc_frequency_ * ((spin_open_ ? lead_.chosen_lead_us() : 0) + 1000) / 1000000;
}

// the spin after an extended wait counts against this second's budget.
void Win32Waiter::close_spin()
{
    if (!spin_open_) return;
    lead_.add_spin(last_spin_ - spin_started_);
    spin_open_ = false;
}

// The final approach to a dispatch time: the last ~200 microseconds that the
// timer does not cover. v1 handed this to .NET's SpinWait, whose busy spins
// last only about 40 microseconds; after that it yields and, on every 20th
// yield, sleeps one timer period (up to 15.6 ms), so v1 sent notes late by as
// much as a timer tick (measured: median 6.5 ms and 99th percentile 14.9 ms on
// a dense song). v2 keeps the processor and the caller re-reads the clock
// after every spin, so the dispatch happens within a few microseconds of its
// time. The CPU cost stays bounded: the timer covers all but the last 200
// microseconds, and if the approach ever lasts longer than 1 ms (a late
// timer, an unusual target) or the machine has a single processor, the
// thread gives the rest of its time slice away on each spin instead.
void Win32Waiter::spin_once()
{
    if (!yielding_) {
        YieldProcessor();
        // Look at the clock only on every 64th spin.
        if ((++spins_ & 63) == 0) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            last_spin_ = now.QuadPart;
            if (now.QuadPart - spin_started_ > yield_after_ticks_) yielding_ = true;
        }
        return;
    }
    SwitchToThread();
    if (spin_open_) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        last_spin_ = now.QuadPart;
    }
}

std::unique_ptr<Win32Thread> Win32Thread::start(std::function<void()> body, platform::ThreadPriority priority,
    const wchar_t* name, std::string& error)
{
    std::unique_ptr<Win32Thread> thread(new Win32Thread());
    // The body is owned by the thread itself and destroyed on it, so a
    // detached (abandoned) thread never depends on this object.
    std::function<void()>* owned = new std::function<void()>(std::move(body));
    unsigned id = 0;
    uintptr_t handle = _beginthreadex(nullptr, 0, &Win32Thread::entry, owned, CREATE_SUSPENDED, &id);
    if (handle == 0) {
        delete owned;
        error = "Unable to start the playback thread.";
        return nullptr;
    }
    thread->handle_ = reinterpret_cast<void*>(handle);
    thread->thread_id_ = id;
    if (priority == platform::ThreadPriority::AboveNormal) {
        // Set and registered under the lock, so a change of the option between the decision and the registration cannot be missed.
        LiveThreads& live = live_threads();
        EnterCriticalSection(&live.lock);
        SetThreadPriority(thread->handle_, playback_thread_priority(g_option_normal != 0, g_policy_normal_threads != 0, usable_processors()));
        // without memory for the list the thread runs all the same and only does not follow a later change of the option.
        // Thrown from here, the list stayed locked and the end of `thread` waited for ever for a thread that never began.
        try {
            live.handles.push_back(thread->handle_);
            thread->registered_ = true;
        }
        catch (const std::bad_alloc&) {}
        LeaveCriticalSection(&live.lock);
    }
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    SetThreadDescriptionFn describe = kernel
        ? reinterpret_cast<SetThreadDescriptionFn>(GetProcAddress(kernel, "SetThreadDescription")) : nullptr;
    if (describe != nullptr && name != nullptr) describe(thread->handle_, name);
    ResumeThread(thread->handle_);
    return thread;
}

unsigned __stdcall Win32Thread::entry(void* body)
{
    std::unique_ptr<std::function<void()>> owned(static_cast<std::function<void()>*>(body));
    (*owned)();
    return 0;
}

void Win32Thread::unregister_priority_handle()
{
    if (!registered_) return;
    LiveThreads& live = live_threads();
    EnterCriticalSection(&live.lock);
    for (size_t i = 0; i < live.handles.size(); ++i)
        if (live.handles[i] == handle_) { live.handles.erase(live.handles.begin() + i); break; }
    LeaveCriticalSection(&live.lock);
    registered_ = false;
}

void Win32Thread::detach()
{
    if (handle_ == nullptr) return;
    unregister_priority_handle();
    CloseHandle(handle_);
    handle_ = nullptr;
}

void Win32Thread::join()
{
    if (handle_ == nullptr) return;
    WaitForSingleObject(handle_, INFINITE);
    unregister_priority_handle();
    CloseHandle(handle_);
    handle_ = nullptr;
}

bool Win32Thread::join(int32_t timeoutMilliseconds)
{
    if (handle_ == nullptr) return true;
    DWORD timeout = timeoutMilliseconds < 0 ? INFINITE : static_cast<DWORD>(timeoutMilliseconds);
    if (WaitForSingleObject(handle_, timeout) != WAIT_OBJECT_0) return false;
    unregister_priority_handle();
    CloseHandle(handle_);
    handle_ = nullptr;
    return true;
}

bool Win32Thread::is_alive() const
{
    return handle_ != nullptr && WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT;
}

bool Win32Thread::is_current() const
{
    return thread_id_ != 0 && GetCurrentThreadId() == thread_id_;
}

Win32Thread::~Win32Thread() { join(); }

// ---------------------------------------------------------------- engine services

std::unique_ptr<platform::WakeEvent> Win32EngineServices::create_wake_event(platform::WakeEventRole, bool initiallySet,
    bool autoReset)
{
    return std::unique_ptr<platform::WakeEvent>(new Win32WakeEvent(initiallySet, autoReset));
}

std::unique_ptr<platform::Waiter> Win32EngineServices::create_waiter(platform::WakeEvent& wake,
    platform::PlatformError& error)
{
    std::string text;
    std::unique_ptr<Win32Waiter> waiter = Win32Waiter::create(static_cast<Win32WakeEvent&>(wake), text);
    if (!waiter) {
        error.type = "Win32Exception";
        error.message = text;
        return nullptr;
    }
    return std::unique_ptr<platform::Waiter>(waiter.release());
}

std::unique_ptr<platform::Thread> Win32EngineServices::start_thread(std::function<void()> body,
    platform::ThreadPriority priority, const char* name, platform::PlatformError& error)
{
    std::wstring wide;
    for (const char* p = name; p != nullptr && *p != 0; ++p) wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    std::string text;
    std::unique_ptr<Win32Thread> thread = Win32Thread::start(std::move(body), priority, wide.c_str(), text);
    if (!thread) {
        // CreateThread failed (v1 showed .NET's OutOfMemoryException text here; register entry DD-003).
        error.type = "OutOfMemoryException";
        error.message = messages::playback_thread_not_started();
        return nullptr;
    }
    return std::unique_ptr<platform::Thread>(thread.release());
}

uint32_t Win32EngineServices::usable_processors() const { return midibn::win32::usable_processors(); }

} // namespace win32
} // namespace midibn
