// Win32 timing and thread implementations (Milestone 5). XP-compatible:
// anything newer is resolved at run time.
#pragma once

#include "midibn/platform.h"

#include <functional>
#include <memory>
#include <string>

namespace midibn {
namespace win32 {

// "Few processors" policy (default OFF, a test option and a proposal, see DEVICE_MEASUREMENTS draft):
//   normal_threads  on a PC where this process may use at most 2 logical processors, v2's own threads (playback worker,
//                   display pacer) run at Normal priority instead of Above Normal;
//   yield_ms        on such a PC, a playback worker that has sent MIDI for yield_ms milliseconds without waiting (it is
//                   behind) gives the other threads a turn (SwitchToThread). 0 = never.
// Both only take effect when fewer than 3 logical processors are usable (the process affinity counts, so a test can
// restrict the player from outside). Set before the engine / threads are created; not meant to change while playing.
void set_few_cpu_policy(bool normalThreads, int yieldMilliseconds);
void set_few_cpu_nap(bool nap);   // yield by sleeping 1 ms instead of SwitchToThread (test option nap=MS)
// "Let other programs run while playback is behind" (project decision of 12-04 to the 16 ms version; while the
// option is on and playback is behind, playback keeps Above Normal priority, naps 1 ms after every 16 ms behind and checks every
// 4 sends. Outputs that render inside this process on Normal-priority threads (the built-in synths, KDMAPI/OmniMIDI) keep the form
// used before 12-04 (playback at Normal, SwitchToThread after 2 ms behind, a check per 64 sends): at Above Normal with a 1 ms nap
// per 16 ms they would get under a tenth of a single processor while playback is behind (win98/slice-1204.md).
// Test switch --few-cpu-slice MS overrides both: MS > 0 = that slice for every output, 0 = the pre-12-04 form for every output.
constexpr int kFewCpuSliceDefaultMilliseconds = 16;
int few_cpu_option_slice_for(int overrideMilliseconds, bool inProcessSynth);   // the slice in ms (0 = the pre-12-04 form); override < 0 = none
void set_few_cpu_slice(int milliseconds);   // the test override; negative = none (the default)
int few_cpu_slice_override();               // -1 = none
void set_few_cpu_option_in_process_synth(bool inProcessSynth);   // the output renders inside this process (call before set_few_cpu_option_normal_priority)
int few_cpu_slice_milliseconds();          // the option's slice for the current output (0 = the pre-12-04 form)
int few_cpu_option_yield_microseconds();   // the option's interval: slice * 1000, or kFewCpuYieldOptionMicroseconds with the pre-12-04 form
int few_cpu_option_check_every();          // sends between two checks: 4 with a slice, else 64
void nap_one_millisecond();                // about 1 ms: a high-resolution waitable timer where Windows has one, else Sleep(1)
long behind_yield_count();                 // how many times playback yielded while behind (Sleep(1) or SwitchToThread)
// True when the policy asks for Normal priority and this PC (process) has at most 2 usable logical processors.
bool few_cpu_normal_threads_active();   // also true while the menu option below is on
// Windows playback priority (project decision of 2026-10-28): Above Normal, except Normal while the option "Let other programs run
// while playback is behind" is on (the option is offered only with one physical core). The decision as a pure function:
// returns THREAD_PRIORITY_NORMAL or THREAD_PRIORITY_ABOVE_NORMAL. The test switch "--few-cpu normal" counts only with at
// most 2 usable logical processors.
int playback_thread_priority(bool optionOn, bool testSwitchNormal, uint32_t usableProcessors);
// The menu option was switched. Lowers (or restores) every live playback thread at once, also while playing; threads and the
// display pacer started later follow the same state.
void set_few_cpu_option_normal_priority(bool on);
// For v2's other own threads (the display pacer): applies the same priority to the calling thread.
void apply_current_thread_priority_for_policy();
int few_cpu_yield_milliseconds_active();   // 0 when off or not a few-processor PC
int few_cpu_yield_milliseconds_reported();   // policy or menu option (ms), 0 = off; for the MIDI Out log header

// Few-processor yield option in the main window's system menu (DD-112 decision: off by default, offered only on a PC
// with exactly one PHYSICAL processor core, so a Hyper-Threaded single-core Pentium 4 counts).
// Physical cores: GetLogicalProcessorInformation (RelationProcessorCore), loaded at run time (XP SP3 has it; older
// systems fall back to the logical processor count). 0 physical cores means "unknown".
uint32_t count_physical_cores(const void* processorInformation, size_t bytes);   // RelationProcessorCore entries in a SYSTEM_LOGICAL_PROCESSOR_INFORMATION array
bool few_cpu_yield_option_offered(uint32_t physicalCores, uint32_t logicalProcessors);   // exactly one physical core; unknown: exactly one logical processor
uint32_t physical_core_count();                  // 0 = unknown; 1 when the test switch forces it
uint32_t system_logical_processor_count();
void set_force_one_physical_core(bool force);    // test switch --force-one-core
bool few_cpu_yield_option_available();           // whether the menu item is shown
constexpr int kFewCpuYieldOptionMicroseconds = 2000;   // the interval measured in DD-112

// QueryPerformanceCounter without the time the PC was asleep. The counter goes on during sleep, so a song that was
// playing when the PC fell asleep used to send everything it had "missed" at once and go on later by the length of the sleep.
// Windows 7 and later also give the time since the start without sleep (QueryUnbiasedInterruptTime). Twice a second at most, and
// always at the first reading after a sleep, the two are compared; where the counter ran a second or more ahead, the PC slept, and
// that much is left out from then on. A busy PC or a slow output moves both alike, so nothing is left out and playback catches up
// as before. Windows without that call (XP, Vista, 95, 98): the plain counter, as before. Any thread.
// Where a reading meets a plain QueryPerformanceCounter reading of someone else, slept_ticks() is the difference.
int64_t awake_counter_now();
int64_t slept_ticks();   // left out so far, in counter ticks; 0 as long as the PC has not slept

// The player's clock: awake_counter_now() / QueryPerformanceFrequency (v1 Stopwatch).
class QpcClock : public platform::Clock {
public:
    QpcClock();
    int64_t now_ticks() const override;
    int64_t frequency() const override { return frequency_; }

private:
    int64_t frequency_;
};

// Kernel event (v1 EventWaitHandle).
class Win32WakeEvent : public platform::WakeEvent {
public:
    explicit Win32WakeEvent(bool initiallySet = false, bool autoReset = false);
    ~Win32WakeEvent() override;
    Win32WakeEvent(const Win32WakeEvent&) = delete;
    Win32WakeEvent& operator=(const Win32WakeEvent&) = delete;
    void set() override;
    void reset() override;
    bool poll() override { return wait(0); }
    bool wait(int32_t timeoutMilliseconds) override;
    void* native_handle() const { return handle_; }

private:
    void* handle_;
};

// (option 2; project decision of 12-13, for "spin only on dense stretches, with a cap
// on spin time per second"): how early Win32Waiter sets its timer before a step. A high-resolution timer wakes 0.1 to 1 ms
// late on some PCs (up to 3 ms; hz-timing.md, Xeon W-11855M), so with today's fixed 200 us lead a step that follows the
// last one closely goes out when the timer fires, not at its time; files that repeat notes at audio rates lose their pitch
// on a synth that sounds each note when it arrives. The lead adapts to the lateness the timer shows (02d79091: lateness +
// 100 us, at most 2 ms, shrinking 1 us per wait), but it is used only
//   - in a dense stretch: the last 16 step times lie within 80 ms (steps 5 ms apart or closer on average), and
//   - while this second's spin time in such stretches is under the budget (a tenth of one thread: 100 ms per second);
//     once the budget is spent, the rest of that second uses today's 200 us.
// Everywhere else the lead is today's 200 us, so ordinary files wait exactly as before. Pure arithmetic on QPC ticks, so
// the tests can drive it with made-up times.
class WaitLeadPolicy {
public:
    static const int64_t kBaseLeadUs = 200;
    static const int64_t kMaxLeadUs = 2000;
    static const int64_t kSlackUs = 100;
    static const int kDenseSteps = 16;
    static const int64_t kDenseSpanUs = 80000;
    static const int64_t kBudgetPerMille = 100;   // of one thread, per second
    // (project decision of 12-14; the lead's suggestion of 7:25 PM 12-13: "A milder version of this fix. A lower cap on how early it starts
    // spinning, so it uses less processor time but is less exact"). The player uses CappedAdaptive (Light on processor, the
    // default since 3:19 PM 12-14) unless the user picks another in Playback > Timer mode; midibn-device-measure's --lead-mode picks one for measurements.
    //   Base            today's 200 us everywhere (the old player's waiter; a control).
    //   DenseBudget     option B's waiter part: the adaptive lead in dense stretches within a tenth of a thread per second.
    //   CappedAdaptive  option A with a cap: the adaptive lead everywhere, but never more than cap_percent of the time since
    //                   the step before (at least 200 us), so the spin is at most about that share of the thread wherever
    //                   the steps are close, and sparse steps keep the full lead at almost no cost.
    //   Adaptive        option A as built in 02d79091 (branch p21-lexhz): the adaptive lead everywhere, no cap.
    enum class Mode { Base, DenseBudget, CappedAdaptive, Adaptive };
    static const int kDefaultCapPercent = 25;
    explicit WaitLeadPolicy(int64_t qpcFrequency = 0) { set_frequency(qpcFrequency); }
    void set_frequency(int64_t qpcFrequency) { frequency_ = qpcFrequency > 0 ? qpcFrequency : 1; }
    void set_mode(Mode mode, int capPercent = kDefaultCapPercent)
    {
        mode_ = mode;
        cap_percent_ = capPercent < 1 ? 1 : (capPercent > 100 ? 100 : capPercent);
    }
    Mode mode() const { return mode_; }
    int cap_percent() const { return cap_percent_; }
    // The lead the last lead_for_wait returned (the spin after it gives its slice away 1 ms beyond this).
    int64_t chosen_lead_us() const { return chosen_lead_us_; }
    // Off: every wait uses the base lead (one processor; an output that places notes by their own time stamps).
    void set_enabled(bool enabled) { enabled_ = enabled; }
    bool enabled() const { return enabled_; }
    // Called at the start of each wait with the clock now and the step's target; returns the lead for this wait.
    int64_t lead_for_wait(int64_t nowQpc, int64_t targetQpc);
    // True when the last lead_for_wait chose the adaptive lead (its spin then counts against the budget).
    bool extended() const { return extended_; }
    void forget_extended() { extended_ = false; }
    // The timer fired `lateUs` after its due time (negative: early). Learned in every stretch, used only in dense ones.
    void timer_woke(int64_t lateUs);
    // The spin that followed an extended wait lasted `qpcTicks`.
    void add_spin(int64_t qpcTicks) { if (qpcTicks > 0) spent_ += qpcTicks; }
    int64_t adaptive_lead_us() const { return adaptive_lead_us_; }
    int64_t spent_this_second_ticks() const { return spent_; }
    bool dense() const;

private:
    int64_t decide();   // sets extended_ and chosen_lead_us_ for the current step; returns the lead
    int64_t frequency_ = 1;
    bool enabled_ = true;
    bool extended_ = false;
    Mode mode_ = Mode::DenseBudget;
    int cap_percent_ = kDefaultCapPercent;
    int64_t chosen_lead_us_ = kBaseLeadUs;
    int64_t gap_ticks_ = -1;   // time from the step before to this step (-1: no step before)
    int64_t adaptive_lead_us_ = kBaseLeadUs;
    int64_t targets_[kDenseSteps] = {};
    int count_ = 0;
    int next_ = 0;
    int64_t window_start_ = 0;
    bool window_started_ = false;
    int64_t spent_ = 0;
};

// Port of v1 HighResolutionWaiter: a high-resolution waitable timer when
// available (CREATE_WAITABLE_TIMER_HIGH_RESOLUTION), otherwise an ordinary
// waitable timer; the timer covers all but the last 200 us (more in dense stretches: WaitLeadPolicy). On the XP build,
// and in every build when no high-resolution timer exists (Windows 7), the waiter also holds timeBeginPeriod(1) (ARCHITECTURE.md
// §4; recorded in XP_COST_LOG.md): (project decision of 12-17), only while it times playback: taken at its first
// wait, given back by idle() (the engine is paused) and at its end (Stop), taken again at the next wait.
// Tests: the number of waiters holding the period now, and a switch that makes every waiter want it (as on the XP build) on a PC
// with a high-resolution timer, so the pause rule can be tested there.
int timer_period_holders();
void set_waiter_wants_period_for_tests(bool always);
// (option 1): while an output that places messages by their own time stamps is open (SVMS's timed session behind
// KDMAPI), every Win32Waiter keeps today's 200 us lead (WaitLeadPolicy unused): the synth corrects a late wake itself, so the
// extra spin would cost processor time for nothing. Counted (open adds one, close takes one); any thread.
void note_stamped_output_open(bool open);
bool stamped_output_open();

// the lead mode every Win32Waiter uses (default DenseBudget, option B). Set by the measuring tool
// (midibn-device-measure --lead-mode) before it starts an engine, and by the player's Playback > Timer mode setting
// project decision of 12-14) at start and whenever it changes: each waiter takes a new mode at its next wait.
void set_wait_lead_mode(WaitLeadPolicy::Mode mode, int capPercent);
WaitLeadPolicy::Mode wait_lead_mode();
int wait_lead_cap_percent();
// the player's Timer mode setting, by app::TimerMode's values (0 Steady = DenseBudget, 1 Light = CappedAdaptive
// at the default 25 %, 2 Precise = Adaptive, 3 Original = Base; anything else = DenseBudget).
WaitLeadPolicy::Mode lead_mode_for_timer_setting(int timerMode);
void apply_timer_mode_setting(int timerMode);
// False when this process may run on one processor only: every waiter then keeps the fixed 200 us (the Original mode).
bool timer_modes_apply_here();

class Win32Waiter : public platform::Waiter {
public:
    // Returns null and sets `error` to v1's text when no timer can be created.
    static std::unique_ptr<Win32Waiter> create(Win32WakeEvent& wake, std::string& error);
    ~Win32Waiter() override;
    // Reports v1's Win32Exception texts (arming or waiting failed) and the
    // OverflowException of v1's checked(coarse * 10) as WaitResult::Failed.
    platform::WaitResult wait(int64_t microseconds, platform::PlatformError& error) override;
    void begin_spin() override;
    void spin_once() override;
    // gives back the 1 ms timer period while the engine is paused; the next wait() takes it again.
    void idle() override;
    bool high_resolution() const { return high_resolution_; }
    bool period_held() const { return period_held_; }
    WaitLeadPolicy& lead_policy() { return lead_; }

private:
    Win32Waiter(Win32WakeEvent& wake, void* timer, bool highResolution);
    void close_spin();
    void take_period();
    bool wants_period_ = false;   // this build or this PC needs the 1 ms period for its waits (see the constructor)
    WaitLeadPolicy lead_;
    bool spin_open_ = false;          // a spin after an extended wait whose time is not yet counted
    int64_t last_spin_ = 0;           // QPC at the spin's last clock reading
    int64_t yield_after_ticks_ = 0;   // spinning longer than this gives the time slice away
    Win32WakeEvent& wake_;
    void* timer_;
    bool high_resolution_;
    bool period_held_ = false;
    int spins_ = 0;
    bool yielding_ = false;
    int64_t spin_started_ = 0;
    bool single_processor_;
    int64_t qpc_frequency_ = 0;
};

// A started thread (v1 worker: new Thread, IsBackground, AboveNormal).
class Win32Thread : public platform::Thread {
public:
    // Returns null and sets `error` when the thread cannot be started.
    static std::unique_ptr<Win32Thread> start(std::function<void()> body, platform::ThreadPriority priority,
        const wchar_t* name, std::string& error);
    ~Win32Thread() override;
    void join() override;
    bool join(int32_t timeoutMilliseconds) override;
    bool is_alive() const override;
    bool is_current() const override;
    void detach() override;

private:
    Win32Thread() {}
    static unsigned __stdcall entry(void* body);
    void unregister_priority_handle();
    void* handle_ = nullptr;
    unsigned thread_id_ = 0;
    bool registered_ = false;   // in the list of live threads that follow the priority option
};

// platform::EngineServices over QpcClock, Win32WakeEvent, Win32Waiter and
// Win32Thread (the production implementation).
class Win32EngineServices : public platform::EngineServices {
public:
    platform::Clock& clock() override { return clock_; }
    std::unique_ptr<platform::WakeEvent> create_wake_event(platform::WakeEventRole role, bool initiallySet,
        bool autoReset) override;
    // `wake` must be an event this object created.
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override;
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority,
        const char* name, platform::PlatformError& error) override;
    int64_t behind_yield_interval_microseconds() const override { return few_cpu_yield_milliseconds_active() * 1000; }
    void yield_to_others() override;
    uint32_t usable_processors() const override;   // the process's affinity, as the few-processor options count

private:
    QpcClock clock_;
};

} // namespace win32
} // namespace midibn
