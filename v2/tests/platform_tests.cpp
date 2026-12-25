// Timing and thread platform tests (Milestone 5): the virtual implementations
// used by deterministic engine tests, and the Win32 ones. Exit code 0 when all pass.
#include "midibn/virtual_platform.h"
#include "win32_timing.h"
#include "midibn/app/settings_store.h"   // the Timer mode setting's path to the waiters
#include "midibn/engine/playback_engine.h"
#include "thread_report.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <vector>
#include <cstdio>
#include <string>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const char* what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s\n", what);
    }
}

} // namespace

int main()
{
    using namespace midibn;

    // Virtual clock and waiter.
    platform::VirtualClock clock(10000000, 5);
    clock.advance_microseconds(1500000);
    check(clock.now_ticks() == 15000005, "virtual clock converts microseconds to ticks");
    platform::VirtualWakeEvent wake;
    platform::VirtualWaiter waiter(clock, wake);
    check(waiter.wait_microseconds(0) && clock.now_ticks() == 15000005, "zero wait returns at once");
    check(waiter.wait_microseconds(250) && clock.now_ticks() == 15002505, "wait advances the clock");
    wake.set();
    check(!waiter.wait_microseconds(1000) && clock.now_ticks() == 15002505, "signalled wake returns false, no advance");
    check(wake.is_set(), "manual-reset wake stays set");
    platform::VirtualWakeEvent pulse(true, true);
    check(pulse.poll() && !pulse.poll(), "auto-reset wake is consumed by a poll");

    // Few-processor yield option: one PHYSICAL core decides (a Hyper-Threaded Pentium 4 has 2 logical, 1 physical).
    {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION info[4] = {};
        info[0].Relationship = RelationProcessorCore;
        info[1].Relationship = RelationCache;
        info[2].Relationship = RelationNumaNode;
        info[3].Relationship = RelationProcessorPackage;
        check(win32::count_physical_cores(info, sizeof(info)) == 1, "one processor-core entry among cache/node/package entries counts 1");
        info[3].Relationship = RelationProcessorCore;
        check(win32::count_physical_cores(info, sizeof(info)) == 2, "two core entries count 2");
        check(win32::count_physical_cores(info, 0) == 0 && win32::count_physical_cores(nullptr, 100) == 0, "empty input counts 0");
        check(win32::few_cpu_yield_option_offered(1, 2), "1 physical core / 2 logical (Hyper-Threading): offered");
        check(win32::few_cpu_yield_option_offered(1, 1), "1 physical core / 1 logical: offered");
        check(!win32::few_cpu_yield_option_offered(2, 2) && !win32::few_cpu_yield_option_offered(2, 4) && !win32::few_cpu_yield_option_offered(6, 12),
            "2 or more physical cores: not offered");
        check(win32::few_cpu_yield_option_offered(0, 1), "physical count unknown, 1 logical processor: offered");
        check(!win32::few_cpu_yield_option_offered(0, 2) && !win32::few_cpu_yield_option_offered(0, 12), "physical count unknown, 2 or more logical: not offered");
        // the option's form. Pure rule first: no override -> 16 ms, in-process synth -> 0 (the pre-12-04 form);
        // an override (--few-cpu-slice MS, 0 included) wins for every output.
        check(win32::kFewCpuSliceDefaultMilliseconds == 16 && win32::few_cpu_option_slice_for(-1, false) == 16 && win32::few_cpu_option_slice_for(-1, true) == 0 &&
            win32::few_cpu_option_slice_for(0, false) == 0 && win32::few_cpu_option_slice_for(8, true) == 8 && win32::few_cpu_option_slice_for(16, false) == 16,
            "option form: 16 ms by default, pre-12-04 form for in-process synths, --few-cpu-slice overrides both (0 = pre-12-04 form)");
        check(win32::few_cpu_slice_override() == -1 && win32::few_cpu_slice_milliseconds() == 16 && win32::few_cpu_option_yield_microseconds() == 16000 &&
            win32::few_cpu_option_check_every() == 4, "default (no override, other output): 16 ms, interval 16000 us, a check per 4 sends");
        win32::set_few_cpu_option_normal_priority(true);
        check(!win32::few_cpu_normal_threads_active(), "16 ms form: the option keeps playback at Above Normal");
        win32::set_few_cpu_option_in_process_synth(true);
        win32::set_few_cpu_option_normal_priority(true);
        check(win32::few_cpu_slice_milliseconds() == 0 && win32::few_cpu_option_yield_microseconds() == win32::kFewCpuYieldOptionMicroseconds &&
            win32::few_cpu_option_check_every() == 64 && win32::few_cpu_normal_threads_active(),
            "in-process synth output: the pre-12-04 form (2000 us, a check per 64 sends, playback at Normal)");
        win32::set_few_cpu_slice(8);
        win32::set_few_cpu_option_normal_priority(true);
        check(win32::few_cpu_option_yield_microseconds() == 8000 && win32::few_cpu_option_check_every() == 4 && !win32::few_cpu_normal_threads_active(),
            "override 8 with an in-process synth: interval 8000 us, a check per 4 sends, Above Normal");
        win32::set_few_cpu_slice(0);
        win32::set_few_cpu_option_in_process_synth(false);
        win32::set_few_cpu_option_normal_priority(true);
        check(win32::few_cpu_slice_milliseconds() == 0 && win32::few_cpu_normal_threads_active(), "override 0 with another output: the pre-12-04 form");
        win32::set_few_cpu_option_normal_priority(false);
        win32::set_few_cpu_slice(-3);
        check(win32::few_cpu_slice_override() == -1 && win32::few_cpu_slice_milliseconds() == 16 && !win32::few_cpu_normal_threads_active(),
            "override cleared (negative = none): back to 16 ms; option off: Above Normal");
        {
            // The 16 ms form's nap lasts about 1 ms where Windows has high-resolution timers (Sleep(1) is 15.6 ms on Windows 10 2004+
            // unless the process asks for 1 ms). Median of 9 naps.
            typedef HANDLE(WINAPI * CreateExFn)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
            CreateExFn createEx = reinterpret_cast<CreateExFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateWaitableTimerExW")));
            HANDLE probe = createEx ? createEx(nullptr, nullptr, 0x00000002, 0x1F0003) : nullptr;
            if (probe != nullptr) {
                CloseHandle(probe);
                LARGE_INTEGER f, a, b;
                QueryPerformanceFrequency(&f);
                std::vector<double> ms;
                for (int n = 0; n < 9; ++n) {
                    QueryPerformanceCounter(&a);
                    win32::nap_one_millisecond();
                    QueryPerformanceCounter(&b);
                    ms.push_back(static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart));
                }
                std::sort(ms.begin(), ms.end());
                check(ms[4] >= 0.5 && ms[4] < 6.0, "nap_one_millisecond: median about 1 ms (high-resolution timer), not a 15.6 ms timer period");
            }
        }
        check(midibn::engine::EngineCore::behind_yield_check_mask(64) == 63u && midibn::engine::EngineCore::behind_yield_check_mask(4) == 3u &&
            midibn::engine::EngineCore::behind_yield_check_mask(1) == 0u && midibn::engine::EngineCore::behind_yield_check_mask(0) == 0u &&
            midibn::engine::EngineCore::behind_yield_check_mask(5) == 7u && midibn::engine::EngineCore::behind_yield_check_mask(1000) == 63u,
            "behind check stride: rounded up to a power of two, 1..64");
        win32::set_force_one_physical_core(true);
        check(win32::physical_core_count() == 1 && win32::few_cpu_yield_option_available(), "test switch forces one physical core");
        win32::set_force_one_physical_core(false);
        check(win32::physical_core_count() != 1 || win32::few_cpu_yield_option_available() == win32::few_cpu_yield_option_offered(1, win32::system_logical_processor_count()),
            "without the switch the real core count decides");
    }

    // Win32 clock.
    win32::QpcClock qpc;
    int64_t a = qpc.now_ticks();
    int64_t b = qpc.now_ticks();
    check(qpc.frequency() > 0 && b >= a, "QPC clock is monotonic with a positive frequency");

    // Win32 waiter: a short wait completes; a signalled wake returns false at once.
    win32::Win32WakeEvent event;
    std::string error;
    std::unique_ptr<win32::Win32Waiter> timer = win32::Win32Waiter::create(event, error);
    check(timer != nullptr, "waitable timer created");
    if (timer) {
        int64_t start = qpc.now_ticks();
        bool completed = timer->wait_microseconds(3000);
        double waitedUs = static_cast<double>(qpc.now_ticks() - start) * 1e6 / static_cast<double>(qpc.frequency());
        check(completed && waitedUs >= 2700.0, "3 ms wait completes, waking at most ~200 us early");
        std::printf("waiter: %s timer, 3 ms wait took %.0f us\n", timer->high_resolution() ? "high-resolution" : "ordinary",
            waitedUs);
        event.set();
        start = qpc.now_ticks();
        check(!timer->wait_microseconds(1000000), "signalled wake interrupts a 1 s wait");
        check(static_cast<double>(qpc.now_ticks() - start) / static_cast<double>(qpc.frequency()) < 0.5,
            "interrupted wait returns promptly");
        event.reset();
    }

    // (option 2): the waiter's lead. Made-up QPC times at 10 MHz (10 ticks per us).
    {
        const int64_t f = 10000000, us = 10;
        typedef win32::WaitLeadPolicy P;
        // Sparse steps (20 ms apart) keep today's 200 us, however late the timer wakes.
        P sparse(f);
        int64_t t = 0, lead = 0;
        for (int i = 0; i < 40; ++i, t += 20000 * us) { lead = sparse.lead_for_wait(t, t + 20000 * us); sparse.timer_woke(800); }
        check(lead == P::kBaseLeadUs && !sparse.extended() && sparse.adaptive_lead_us() >= 899, "sparse steps keep the 200 us lead");
        // Dense steps (1 ms apart) with a timer 800 us late: the lead covers the lateness once 16 steps are seen.
        P dense(f);
        t = 0;
        int firstExtended = -1;
        for (int i = 0; i < 20; ++i, t += 1000 * us) {
            lead = dense.lead_for_wait(t, t + 1000 * us);
            if (dense.extended() && firstExtended < 0) firstExtended = i;
            dense.timer_woke(800);
        }
        check(firstExtended == 15 && lead == 900, "dense steps use the adaptive lead (late + 100 us)");
        // The same step waited for again (woken, then waiting on) is not a new step.
        P again(f);
        for (int i = 0; i < 40; ++i) again.lead_for_wait(i * 100 * us, 5000 * us);
        check(!again.dense(), "a repeated wait for one step is counted once");
        // The budget: 100 ms of spin in a second; then 200 us until the next second starts.
        P budget(f);
        t = 0;
        for (int i = 0; i < 20; ++i, t += 1000 * us) { budget.lead_for_wait(t, t + 1000 * us); budget.timer_woke(800); }
        int extendedWaits = 0;
        int64_t windowStart = t;
        for (; t < windowStart + 900000 * us; t += 1000 * us) {
            budget.lead_for_wait(t, t + 1000 * us);
            if (budget.extended()) { ++extendedWaits; budget.add_spin(1000 * us); }
        }
        check(extendedWaits >= 99 && extendedWaits <= 120 && !budget.extended(), "the spin budget (a tenth of a thread) ends the adaptive lead for the rest of the second");
        bool backNextSecond = false;
        for (int i = 0; i < 300 && !backNextSecond; ++i, t += 1000 * us) { budget.lead_for_wait(t, t + 1000 * us); backNextSecond = budget.extended(); }
        check(backNextSecond, "the next second has its budget again");
        // Off (one processor, or an output that places notes by their time stamps): always 200 us.
        P off(f);
        off.set_enabled(false);
        t = 0;
        for (int i = 0; i < 20; ++i, t += 1000 * us) { lead = off.lead_for_wait(t, t + 1000 * us); off.timer_woke(800); }
        check(lead == P::kBaseLeadUs && !off.extended(), "the policy switched off keeps 200 us");
        // The lead is capped at 2 ms and shrinks 1 us per timely wake.
        P cap(f);
        cap.timer_woke(5000);
        bool capped = cap.adaptive_lead_us() == P::kMaxLeadUs;
        cap.timer_woke(0);
        check(capped && cap.adaptive_lead_us() == P::kMaxLeadUs - 1, "lead capped at 2 ms, shrinking 1 us per timely wake");

        // the measurement modes. The default is option B.
        check(P(f).mode() == P::Mode::DenseBudget && win32::wait_lead_mode() == P::Mode::DenseBudget, "option B is the default lead mode");
        // Base: 200 us even in a dense stretch with a late timer.
        P base(f);
        base.set_mode(P::Mode::Base);
        t = 0;
        for (int i = 0; i < 20; ++i, t += 1000 * us) { lead = base.lead_for_wait(t, t + 1000 * us); base.timer_woke(800); }
        check(lead == P::kBaseLeadUs && !base.extended(), "base mode keeps 200 us");
        // Option A: the adaptive lead from the first late wake, in sparse steps too, with no budget.
        P a(f);
        a.set_mode(P::Mode::Adaptive);
        t = 0;
        for (int i = 0; i < 5; ++i, t += 20000 * us) { lead = a.lead_for_wait(t, t + 20000 * us); a.timer_woke(800); }
        check(lead >= 899 && lead <= 900 && a.extended() && a.chosen_lead_us() == lead, "option A uses the adaptive lead on sparse steps");   // (900 and 899 alternate: 1 us less per timely wake)
        int aExtended = 0;
        for (int i = 0; i < 1500; ++i, t += 1000 * us) { a.lead_for_wait(t, t + 1000 * us); a.timer_woke(800); if (a.extended()) { ++aExtended; a.add_spin(900 * us); } }
        check(aExtended == 1500, "option A has no spin budget");
        // Capped A (25 %): steps 1 ms apart allow 250 us; 20 ms apart the full adaptive lead; never under 200 us.
        P ca(f);
        ca.set_mode(P::Mode::CappedAdaptive, 25);
        t = 0;
        lead = ca.lead_for_wait(t, t + 1000 * us);
        check(lead == P::kBaseLeadUs && !ca.extended(), "capped A: the first step, before any late wake, waits with 200 us");
        ca.timer_woke(800);
        t += 1000 * us;
        lead = ca.lead_for_wait(t, t + 20000 * us);
        check(lead == 900 && ca.extended(), "capped A: a step 20 ms after the last gets the full adaptive lead (cap 5 ms)");
        ca.timer_woke(800);
        t += 20000 * us;
        lead = ca.lead_for_wait(t, t + 1000 * us);   // now = the last target (21 ms); the next step 1 ms after it
        check(lead == 250 && ca.extended() && ca.chosen_lead_us() == 250, "capped A: a step 1 ms after the last gets at most 25 % of it (250 us)");
        lead = ca.lead_for_wait(t + 100 * us, t + 1000 * us);   // the same step waited for again
        check(lead == 250, "capped A: the same step waited for again keeps its cap");
        P ca2(f);
        ca2.set_mode(P::Mode::CappedAdaptive, 25);
        t = 0;
        for (int i = 0; i < 10; ++i, t += 400 * us) { lead = ca2.lead_for_wait(t, t + 400 * us); ca2.timer_woke(800); }
        check(lead == P::kBaseLeadUs && !ca2.extended(), "capped A: steps 0.4 ms apart (cap 100 us) keep at least 200 us");
        P ca3(f);
        ca3.set_mode(P::Mode::CappedAdaptive, 0);
        check(ca3.cap_percent() == 1, "capped A: the cap is kept between 1 and 100 %");
        P caOff(f);
        caOff.set_mode(P::Mode::Adaptive);
        caOff.set_enabled(false);
        caOff.timer_woke(800);
        check(caOff.lead_for_wait(0, 1000 * us) == P::kBaseLeadUs, "any mode switched off (one processor) keeps 200 us");
        // The process-wide mode reaches waiters created afterwards, and back.
        win32::set_wait_lead_mode(P::Mode::CappedAdaptive, 40);
        {
            std::string e;
            std::unique_ptr<win32::Win32Waiter> wm = win32::Win32Waiter::create(event, e);
            check(wm && wm->lead_policy().mode() == P::Mode::CappedAdaptive && wm->lead_policy().cap_percent() == 40,
                "a waiter created after set_wait_lead_mode uses that mode and cap");
        }
        win32::set_wait_lead_mode(P::Mode::DenseBudget, P::kDefaultCapPercent);
        {
            std::string e;
            std::unique_ptr<win32::Win32Waiter> wm = win32::Win32Waiter::create(event, e);
            check(wm && wm->lead_policy().mode() == P::Mode::DenseBudget, "and option B again after it is set back");
        }
        // the player's Timer mode setting reaches the waiters: from the settings file's word to the mode in force,
        // to a waiter that already exists (at its next wait, so a change applies while playing).
        {
            using midibn::app::TimerMode;
            check(win32::lead_mode_for_timer_setting(static_cast<int>(TimerMode::Steady)) == P::Mode::DenseBudget &&
                  win32::lead_mode_for_timer_setting(static_cast<int>(TimerMode::Light)) == P::Mode::CappedAdaptive &&
                  win32::lead_mode_for_timer_setting(static_cast<int>(TimerMode::Precise)) == P::Mode::Adaptive &&
                  win32::lead_mode_for_timer_setting(static_cast<int>(TimerMode::Original)) == P::Mode::Base &&
                  win32::lead_mode_for_timer_setting(-1) == P::Mode::DenseBudget,
                "timer setting: Steady = option B, Light = capped A, Precise = A, Original = 200 us, unknown = option B");
            const midibn::app::SettingsLoad loaded = midibn::app::parse_settings("format=1\ntimer_mode=light\n");
            win32::apply_timer_mode_setting(static_cast<int>(midibn::app::timer_mode_effective(loaded.settings.timer_mode)));
            check(win32::wait_lead_mode() == P::Mode::CappedAdaptive && win32::wait_lead_cap_percent() == P::kDefaultCapPercent,
                "timer setting: a file with timer_mode=light sets capped A at 25 %");
            std::string e;
            std::unique_ptr<win32::Win32Waiter> wm = win32::Win32Waiter::create(event, e);
            check(wm && wm->lead_policy().mode() == P::Mode::CappedAdaptive, "timer setting: a new waiter starts in the chosen mode");
            win32::apply_timer_mode_setting(static_cast<int>(TimerMode::Precise));
            if (wm) wm->wait_microseconds(300);
            check(wm && wm->lead_policy().mode() == P::Mode::Adaptive, "timer setting: a waiter that exists takes a new mode at its next wait");
            win32::apply_timer_mode_setting(static_cast<int>(midibn::app::timer_mode_effective(-1)));
            if (wm) wm->wait_microseconds(300);
            check(win32::wait_lead_mode() == P::Mode::CappedAdaptive && wm && wm->lead_policy().mode() == P::Mode::CappedAdaptive,
                "timer setting: not chosen = the standard mode, Light on processor (capped A)");
        }
    }

    // (option 1): while an output with time stamps of its own is open, the waiter keeps today's 200 us and leaves its
    // lead policy alone; after it closes, dense steps are counted again. The count of open outputs is a counter.
    {
        check(!win32::stamped_output_open(), "no stamped output is open at the start");
        win32::note_stamped_output_open(true);
        win32::note_stamped_output_open(true);
        check(win32::stamped_output_open(), "a stamped output open is seen");
        win32::note_stamped_output_open(false);
        check(win32::stamped_output_open(), "two opened, one closed: still open");
        win32::note_stamped_output_open(false);
        check(!win32::stamped_output_open(), "two opened, two closed: none open");

        std::string waitError;
        std::unique_ptr<win32::Win32Waiter> w = win32::Win32Waiter::create(event, waitError);
        check(w != nullptr, "second waiter created");
        if (w) {
            win32::note_stamped_output_open(true);
            bool allElapsed = true;
            for (int i = 0; i < 40; ++i) allElapsed = w->wait_microseconds(1000) && allElapsed;
            check(allElapsed && !w->lead_policy().dense() && !w->lead_policy().extended(),
                "40 waits of 1 ms with a stamped output open: the policy sees no dense stretch and does not extend the lead");
            win32::note_stamped_output_open(false);
            // Control: the same waiter after the close. Dense = the last 16 targets within 80 ms; reached after 16 waits unless the
            // machine stalls, so it is waited for up to 400 waits rather than at exactly 40 (no timing flake).
            int waits = 0;
            while (!w->lead_policy().dense() && waits < 400) { w->wait_microseconds(1000); ++waits; }
            check(w->lead_policy().dense(), "control: the same waits after the output closed are counted as a dense stretch");
        }
    }

    // (project decision): a waiter that wants the 1 ms period (made to here, as on XP, Windows 7 and 9x) takes it at
    // its first wait, gives it back at idle() (the engine is paused), takes it again at the next wait and gives it back at its end.
    {
        win32::set_waiter_wants_period_for_tests(true);
        std::string waitError;
        const int before = win32::timer_period_holders();
        std::unique_ptr<win32::Win32Waiter> w = win32::Win32Waiter::create(event, waitError);
        check(w != nullptr, "period waiter created");
        if (w) {
            check(!w->period_held() && win32::timer_period_holders() == before, "a new waiter holds no timer period before its first wait");
            w->wait_microseconds(1000);
            check(w->period_held() && win32::timer_period_holders() == before + 1, "the first wait takes the 1 ms period");
            w->idle();
            check(!w->period_held() && win32::timer_period_holders() == before, "idle (paused) gives it back");
            w->idle();
            check(win32::timer_period_holders() == before, "a second idle gives back nothing more");
            w->wait_microseconds(1000);
            check(w->period_held() && win32::timer_period_holders() == before + 1, "the next wait takes it again");
            w.reset();
            check(win32::timer_period_holders() == before, "the waiter's end gives it back");
        }
        win32::set_waiter_wants_period_for_tests(false);
        std::unique_ptr<win32::Win32Waiter> plain = win32::Win32Waiter::create(event, waitError);
        if (plain) {
            plain->wait_microseconds(1000);
            check(plain->high_resolution() || plain->period_held(), "without a high-resolution timer the waiter takes the 1 ms period while it times");
        }
    }

    // (project decision): one rule in
    // every build, the XP build included. With the high-resolution timer (Windows 10 1803 and later) a waiter does not ask for the 1 ms
    // period; the test switch MIDIBN_TEST_XP_PATHS acts as if Windows had none (as on XP): then it takes it while it times and gives it
    // back at idle().
    {
        std::string waitError;
        std::unique_ptr<win32::Win32Waiter> here = win32::Win32Waiter::create(event, waitError);
        check(here != nullptr, "timer-rule waiter created");
        if (here) {
            here->wait_microseconds(1000);
            if (here->high_resolution()) {
                std::printf("timer rule: high-resolution timer here, 1 ms period %s while timing\n", here->period_held() ? "held" : "not held");
                check(!here->period_held(), "with a high-resolution timer no 1 ms period is held while timing");
            } else {
                std::printf("SKIPPED: the high-resolution half of the timer rule (Windows has no high-resolution timer here)\n");
            }
        }
        here.reset();
        SetEnvironmentVariableW(L"MIDIBN_TEST_XP_PATHS", L"1");
        std::unique_ptr<win32::Win32Waiter> xp = win32::Win32Waiter::create(event, waitError);
        SetEnvironmentVariableW(L"MIDIBN_TEST_XP_PATHS", nullptr);
        check(xp != nullptr, "XP-path waiter created");
        if (xp) {
            check(!xp->high_resolution(), "the test switch acts as if Windows had no high-resolution timer");
            xp->wait_microseconds(1000);
            check(xp->period_held(), "without it the waiter takes the 1 ms period while it times");
            xp->idle();
            check(!xp->period_held(), "and gives it back at idle()");
        }
    }

    // Win32 thread: runs, joins, and a waiting thread is woken by the event.
    std::atomic<int> ran(0);
    win32::Win32WakeEvent go;
    std::unique_ptr<win32::Win32Thread> worker = win32::Win32Thread::start(
        [&] {
            if (go.wait(5000)) ran.store(1);
        },
        platform::ThreadPriority::AboveNormal, L"midibn test worker", error);
    check(worker != nullptr, "worker thread started");
    go.set();
    if (worker) worker->join();
    check(ran.load() == 1, "worker woke on the event and finished");

    // Windows playback priority (decided 2026-10-28): Above Normal; Normal while the few-processor option is on.
    {
        check(win32::playback_thread_priority(false, false, 12) == THREAD_PRIORITY_ABOVE_NORMAL, "priority: no option, many cores: Above Normal");
        check(win32::playback_thread_priority(false, false, 1) == THREAD_PRIORITY_ABOVE_NORMAL, "priority: no option, one processor: Above Normal");
        check(win32::playback_thread_priority(true, false, 1) == THREAD_PRIORITY_NORMAL, "priority: option on, one processor: Normal");
        check(win32::playback_thread_priority(true, false, 12) == THREAD_PRIORITY_NORMAL, "priority: option on (any count): Normal");
        check(win32::playback_thread_priority(false, true, 2) == THREAD_PRIORITY_NORMAL, "priority: test switch with 2 processors: Normal");
        check(win32::playback_thread_priority(false, true, 12) == THREAD_PRIORITY_ABOVE_NORMAL, "priority: test switch with many processors: Above Normal");

        // A running playback-style thread follows the option at once, and a thread started while it is on starts at Normal.
        std::atomic<int> seen(-100);
        std::atomic<bool> stop(false);
        auto settles = [&](int expected) {
            for (int i = 0; i < 200; ++i) { if (seen.load() == expected) return true; Sleep(5); }
            return false;
        };
        std::unique_ptr<win32::Win32Thread> live = win32::Win32Thread::start(
            [&] { while (!stop.load()) { seen.store(GetThreadPriority(GetCurrentThread())); Sleep(2); } },
            platform::ThreadPriority::AboveNormal, L"midibn priority test", error);
        check(live != nullptr, "priority test thread started");
        check(settles(THREAD_PRIORITY_ABOVE_NORMAL), "thread starts at Above Normal");
        win32::set_few_cpu_option_in_process_synth(true);   // the pre-12-04 form (in-process synth outputs) is the one that lowers to Normal
        win32::set_few_cpu_option_normal_priority(true);
        check(settles(THREAD_PRIORITY_NORMAL), "option switched on while the thread runs: it drops to Normal at once");
        std::atomic<int> seenLater(-100);
        std::unique_ptr<win32::Win32Thread> later = win32::Win32Thread::start(
            [&] { while (!stop.load()) { seenLater.store(GetThreadPriority(GetCurrentThread())); Sleep(2); } },
            platform::ThreadPriority::AboveNormal, L"midibn priority test 2", error);
        for (int i = 0; i < 200 && seenLater.load() == -100; ++i) Sleep(5);
        check(seenLater.load() == THREAD_PRIORITY_NORMAL, "a thread started while the option is on runs at Normal");
        win32::set_few_cpu_option_normal_priority(false);
        win32::set_few_cpu_option_in_process_synth(false);
        seen.store(-100);
        check(settles(THREAD_PRIORITY_ABOVE_NORMAL), "option switched off while threads run: they return to Above Normal");
        stop.store(true);
        if (live) live->join();
        if (later) later->join();
    }

    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
