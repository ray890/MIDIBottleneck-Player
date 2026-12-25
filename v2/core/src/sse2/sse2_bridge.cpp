// the run-time choice of the SSE2 copies (sse2_bridge.h). Compiled for plain x86 (/arch:IA32), like the rest.
#include "sse2_bridge.h"
#include "midibn/models/model_base.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN   // the XP SDK's objbase.h does not compile with two-phase lookup
#endif
#include <windows.h>

#if defined(MIDIBN_WIN98_BUILD)
#include <excpt.h>
#include <cstdio>
#endif

namespace midibn_ia32_bridge {
namespace {

volatile long g_choice = -1;   // -1 not read yet, 0 plain x86, 1 SSE2 copies (a race only reads the processor twice)

#if defined(MIDIBN_WIN98_BUILD)
// P21-9XSSE2 (project decision of 12-13; 3:23 PM: "running the 9x Player on Windows 95 even on a SSE2 CPU would count as a non-SSE2 CPU and fallback"). The
// 9x build (GCC, plain i386/i486/i586 code) cannot ask Windows: IsProcessorFeaturePresent is not in Windows 95 or 98. So the
// copies are chosen only when ALL of these hold, and anything uncertain means the plain code:
//   1. the processor has CPUID (EFLAGS bit 21 can be changed; never on a 386 or an early 486) and leaf 1 reports FXSR, SSE and
//      SSE2 (EDX bits 24, 25, 26);
//   2. Windows saves the SSE registers: Windows 98 or ME (platform 1, version 4.10 or later; Windows 95 is 4.0 and falls back),
//      or Windows 2000 or later (platform 2, version 5 or later; NT 4.0 falls back);
//   3. one SSE2 instruction (pxor) runs under a structured-exception frame of our own; an exception (the processor raises
//      "invalid instruction" for every SSE instruction while Windows has not switched SSE on) means plain code;
//   4. MIDIBN_NO_SSE2=1 is not in the environment (tests).
// Only kernel32 functions that Windows 95 has (GetVersionExA, GetEnvironmentVariableA) are used.
char g_report[160] = "not read yet";
volatile DWORD g_trial_resume = 0;

bool has_cpuid_9x()
{
    DWORD before = 0, after = 0;
    __asm__ volatile("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %1\n\tpushl %1\n\tpopfl\n\tpushfl\n\tpopl %1\n\tpushl %0\n\tpopfl"
                     : "=&r"(before), "=&r"(after) : : "cc");
    return ((before ^ after) & 0x200000) != 0;
}

void cpuid_9x(DWORD leaf, DWORD r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

// Any exception inside the trial: continue at the trial's own resume label (the frame is removed there).
extern "C" EXCEPTION_DISPOSITION __cdecl midibn_sse2_trial_handler(EXCEPTION_RECORD* record, void*, CONTEXT* context, void*)
{
    if (record->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) return ExceptionContinueSearch;
    context->Eip = g_trial_resume;
    return ExceptionContinueExecution;
}

// 1 when pxor ran, 0 when it raised an exception. All xmm registers are volatile in 32-bit Windows code and this file is
// compiled without SSE, so xmm0 holds nothing of ours. The SSE2 instruction here is the only one outside the copies
// (allowed by name in tools/win9x/check-9x-no-sse.sh).
__attribute__((noinline)) int midibn_sse2_trial_instruction()
{
    int ok;
    __asm__ volatile(
        "movl $1f, %%eax\n\t"
        "movl %%eax, %[resume]\n\t"
        "pushl %[handler]\n\t"
        "pushl %%fs:0\n\t"
        "movl %%esp, %%fs:0\n\t"
        "xorl %%eax, %%eax\n\t"
#if defined(MIDIBN_SSE2_TRIAL_TEST_UD2)
        "ud2\n\t"                 // scratch test only: proves the exception path
#endif
        "pxor %%xmm0, %%xmm0\n\t"
        "movl $1, %%eax\n"
        "1:\n\t"
        "movl (%%esp), %%ecx\n\t"
        "movl %%ecx, %%fs:0\n\t"
        "addl $8, %%esp"
        : "=&a"(ok), [resume] "=m"(g_trial_resume)
        : [handler] "r"(&midibn_sse2_trial_handler)
        : "ecx", "memory", "cc");
    return ok;
}

volatile long g_usable = -1;   // -1 not read yet; 1 = steps 1 to 3 hold (the processor and Windows can run the copies)

long processor_choice()
{
    DWORD r[4] = {}, id[4] = {};
    const bool cpuidOk = has_cpuid_9x();
    if (cpuidOk) {
        cpuid_9x(0, r);
        if (r[0] >= 1) cpuid_9x(1, id);
    }
    const bool sse2 = (id[3] & 0x07000000u) == 0x07000000u;   // FXSR, SSE, SSE2
    OSVERSIONINFOA v = {};
    v.dwOSVersionInfoSize = sizeof v;
    const bool versionOk = GetVersionExA(&v) != FALSE;
    const bool windowsOk = versionOk && (
        (v.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS && (v.dwMajorVersion > 4 || (v.dwMajorVersion == 4 && v.dwMinorVersion >= 10))) ||
        (v.dwPlatformId == VER_PLATFORM_WIN32_NT && v.dwMajorVersion >= 5));
    int trial = -1;   // -1 not tried
    if (sse2 && windowsOk) trial = midibn_sse2_trial_instruction();
    char e[8] = {};
    const bool off = GetEnvironmentVariableA("MIDIBN_NO_SSE2", e, sizeof e) > 0 && e[0] == '1';
    g_usable = (sse2 && windowsOk && trial == 1) ? 1 : 0;
    const long choice = (g_usable == 1 && !off) ? 1 : 0;
    std::snprintf(g_report, sizeof g_report, "cpuid=%s sse2=%s windows=%lu.%lu.%lu(%s) trial=%s no-sse2-env=%s -> %s",
        cpuidOk ? "yes" : "no", sse2 ? "yes" : "no", static_cast<unsigned long>(v.dwPlatformId),
        static_cast<unsigned long>(v.dwMajorVersion), static_cast<unsigned long>(v.dwMinorVersion), windowsOk ? "ok" : "no",
        trial < 0 ? "skipped" : (trial == 1 ? "ok" : "exception"), off ? "1" : "unset", choice ? "sse2" : "plain-x86");
    return choice;
}

bool processor_has_sse2()
{
    if (g_usable < 0) processor_choice();
    return g_usable == 1;
}
#else
long processor_choice()
{
    if (!IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE)) return 0;
    wchar_t v[8] = {};
    if (GetEnvironmentVariableW(L"MIDIBN_NO_SSE2", v, 8) > 0 && v[0] == L'1') return 0;
    return 1;
}

bool processor_has_sse2() { return IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE) != FALSE; }
#endif

} // namespace

bool sse2_copies_enabled()
{
    long c = g_choice;
    if (c < 0) g_choice = c = processor_choice();
    return c == 1;
}

void force_sse2_copies(int mode)
{
    if (mode < 0) g_choice = -1;
    else g_choice = (mode == 1 && processor_has_sse2()) ? 1 : 0;
}

const char* sse2_choice_report()
{
    sse2_copies_enabled();
#if defined(MIDIBN_WIN98_BUILD)
    return g_report;
#else
    return g_choice == 1 ? "IsProcessorFeaturePresent -> sse2" : "IsProcessorFeaturePresent or MIDIBN_NO_SSE2 -> plain-x86";
#endif
}

void rethrow_model_exception(const void* exception)
{
    throw *static_cast<const midibn::models::ModelException*>(exception);
}

} // namespace midibn_ia32_bridge
