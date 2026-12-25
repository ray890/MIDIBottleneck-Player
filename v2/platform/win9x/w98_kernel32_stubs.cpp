// Windows 98 SE fork only: replacements for kernel32 imports that Windows 98 does not provide (or provides only as a
// non-working stub) and that come from the toolchain's own static libraries (winpthreads, the C runtime extras), not from our
// code. A program that imports a function its Windows lacks is refused at start with "could not find entry point"; so each of
// these is looked up at run time here, with a harmless fallback when it is missing.
//
// How it replaces the import: the library code calls through the import-address-table symbol "__imp__<Name>@<bytes>". The
// linker takes the definition below (an object file given on the command line wins over the import library, which is only
// searched for symbols still undefined), so no import entry for that function is generated in the .exe at all.
#include <windows.h>

#include <string>

#include "w98_wtoi.h"

namespace {

void* kernel_proc(const char* name)
{
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    return kernel ? reinterpret_cast<void*>(GetProcAddress(kernel, name)) : nullptr;
}

PVOID WINAPI s_AddVectoredExceptionHandler(ULONG first, void* handler)
{
    typedef PVOID(WINAPI * Fn)(ULONG, void*);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("AddVectoredExceptionHandler"));
    // Trial 6 (11-23): fallback null, no longer a non-null token: winpthreads raises its "thread name" exception 0x406D1388 only
    // when this handle is not null, expecting the handler to swallow it; on 98 nothing would, and the raise would end the program.
    return fn ? fn(first, handler) : nullptr;
}

ULONG WINAPI s_RemoveVectoredExceptionHandler(PVOID handle)
{
    typedef ULONG(WINAPI * Fn)(PVOID);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("RemoveVectoredExceptionHandler"));
    return fn ? fn(handle) : 1;
}

BOOL WINAPI s_TryEnterCriticalSection(LPCRITICAL_SECTION section)
{
    typedef BOOL(WINAPI * Fn)(LPCRITICAL_SECTION);
    // Windows 95/98/Me export TryEnterCriticalSection only as a placeholder that always answers "no" (port A, step A3):
    // there the system function is never called. The toolchain's condition variable, its only user, is replaced by
    // w98_pthread_cond.cpp, so on the port this stand-in is normally not even linked.
    static Fn fn = (GetVersion() & 0x80000000u) != 0 ? nullptr : reinterpret_cast<Fn>(kernel_proc("TryEnterCriticalSection"));
    if (fn) return fn(section);
    // Windows 9x has no try-enter. Nothing in the player calls std::mutex::try_lock. Blocking enter is the nearest safe
    // behaviour (it can wait, never corrupt).
    EnterCriticalSection(const_cast<LPCRITICAL_SECTION>(section));
    return TRUE;
}

BOOL WINAPI s_GetHandleInformation(HANDLE handle, LPDWORD flags)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, LPDWORD);
    // Trial 6 (11-23, crash1 and crash2): Windows 98 SE's kernel32 exports GetHandleInformation only as the "not implemented"
    // stub (first bytes 33 C0 B1 02 E9: xor eax,eax; mov cl,2; jmp to the common SetLastError(120) return), so it always
    // answers FALSE. winpthreads' pthread_join / pthread_detach (thread.c) then return ESRCH for every thread and
    // std::thread::join throws std::system_error: the first join (the built-in synth's sound thread, at window close, an output
    // change or a Sonivox Sound buffer / Fixed delay / Take events change) ended the program with "abnormal program
    // termination", or with a page fault in libgcc's unwinder (00662542) when it walked into 98's own code. On Windows 9x the
    // system function is never called: the handle is taken as valid (winpthreads only asks whether it is), flags 0.
    static Fn fn = (GetVersion() & 0x80000000u) != 0 ? nullptr : reinterpret_cast<Fn>(kernel_proc("GetHandleInformation"));
    if (fn) return fn(handle, flags);
    if (flags) *flags = 0;
    return TRUE;
}

BOOL WINAPI s_GetThreadTimes(HANDLE h, LPFILETIME a, LPFILETIME b, LPFILETIME c, LPFILETIME d)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, LPFILETIME, LPFILETIME, LPFILETIME, LPFILETIME);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("GetThreadTimes"));
    return fn ? fn(h, a, b, c, d) : FALSE;
}

BOOL WINAPI s_GetProcessTimes(HANDLE h, LPFILETIME a, LPFILETIME b, LPFILETIME c, LPFILETIME d)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, LPFILETIME, LPFILETIME, LPFILETIME, LPFILETIME);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("GetProcessTimes"));
    return fn ? fn(h, a, b, c, d) : FALSE;
}

BOOL WINAPI s_GetProcessAffinityMask(HANDLE process, PDWORD_PTR processMask, PDWORD_PTR systemMask)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, PDWORD_PTR, PDWORD_PTR);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("GetProcessAffinityMask"));
    return fn ? fn(process, processMask, systemMask) : FALSE;   // callers then fall back to GetSystemInfo
}

BOOL WINAPI s_SetProcessAffinityMask(HANDLE process, DWORD_PTR mask)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, DWORD_PTR);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("SetProcessAffinityMask"));
    return fn ? fn(process, mask) : FALSE;
}

BOOL WINAPI s_GetSystemTimeAdjustment(PDWORD adjustment, PDWORD increment, PBOOL disabled)
{
    typedef BOOL(WINAPI * Fn)(PDWORD, PDWORD, PBOOL);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("GetSystemTimeAdjustment"));
    return fn ? fn(adjustment, increment, disabled) : FALSE;
}

// by the name's own length, never -1 with a large buffer (Windows 98 SE then reads past the name's end, w98_wtoi.h).
bool narrow_name(LPCWSTR name, char* out, int size)
{
    const int n = WideCharToMultiByte(CP_ACP, 0, name, lstrlenW(name), out, size - 1, nullptr, nullptr);
    if (n <= 0) return false;
    out[n] = 0;
    return true;
}

// The two "W" imports that std::random_device (rand_s) drags in through libstdc++: converted to the A versions.
HMODULE WINAPI s_GetModuleHandleW(LPCWSTR name)
{
    if (name == nullptr) return GetModuleHandleA(nullptr);
    char narrow[MAX_PATH];
    if (!narrow_name(name, narrow, sizeof narrow)) return nullptr;
    return GetModuleHandleA(narrow);
}

HMODULE WINAPI s_LoadLibraryW(LPCWSTR name)
{
    char narrow[MAX_PATH];
    if (name == nullptr || !narrow_name(name, narrow, sizeof narrow)) return nullptr;
    return LoadLibraryA(narrow);
}

BOOL WINAPI s_SetSystemTime(const SYSTEMTIME* time)
{
    typedef BOOL(WINAPI * Fn)(const SYSTEMTIME*);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("SetSystemTime"));
    return fn ? fn(time) : FALSE;   // only reachable from clock_settime in the thread library; the player never sets the clock
}

// strtoll / strtoull (the msvcrt.dll exports _strtoi64 / _strtoui64) are not in the Visual C++ 6 msvcrt.dll of Windows 98 (they came with the VC 7 runtime): own versions.
unsigned long long parse_u64(const char* text, char** end, int base, bool allow_sign, bool& negative, bool& overflow)
{
    const char* p = text;
    negative = false;
    overflow = false;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) ++p;
    if (allow_sign && (*p == '-' || *p == '+')) { negative = *p == '-'; ++p; }
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; base = 16; }
    else if (base == 0 && p[0] == '0') base = 8;
    else if (base == 0) base = 10;
    unsigned long long value = 0;
    bool any = false;
    for (;; ++p) {
        int digit = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 10 : *p >= 'A' && *p <= 'Z' ? *p - 'A' + 10 : 99;
        if (digit >= base) break;
        any = true;
        if (value > (0xFFFFFFFFFFFFFFFFull - static_cast<unsigned>(digit)) / static_cast<unsigned>(base)) overflow = true;
        else value = value * static_cast<unsigned>(base) + static_cast<unsigned>(digit);
    }
    if (end) *end = const_cast<char*>(any ? p : text);
    return value;
}

}
extern "C" long long __cdecl strtoll(const char* text, char** end, int base)
{
    bool negative, overflow;
    unsigned long long value = parse_u64(text, end, base, true, negative, overflow);
    if (negative) return (overflow || value > 0x8000000000000000ull) ? static_cast<long long>(0x8000000000000000ull) : static_cast<long long>(0 - value);
    return (overflow || value > 0x7FFFFFFFFFFFFFFFull) ? 0x7FFFFFFFFFFFFFFFll : static_cast<long long>(value);
}

extern "C" unsigned long long __cdecl strtoull(const char* text, char** end, int base)
{
    bool negative, overflow;
    unsigned long long value = parse_u64(text, end, base, true, negative, overflow);
    if (overflow) return 0xFFFFFFFFFFFFFFFFull;
    return negative ? 0 - value : value;
}

// Trial 10 (11-26): starting a thread without a place for its thread number.
// Windows 95/98/Me's CreateThread refuses a null lpThreadId ("may not be NULL" in Microsoft's documentation); some msvcrt.dll
// versions' _beginthreadex pass the caller's null straight through. winpthreads (behind every std::thread) calls
// _beginthreadex(..., NULL) and turns the failure into std::system_error code 11, and the screen pacer did the same with a
// silent failure. On the user's 86Box machine (trial 9) every such start failed: no screen updates, Sonivox could not start,
// the unit tests stopped. These replacements always pass a real variable, so the thread starts on every Windows.
// A failure that still happens is written (first 8) to midibn9x-threads.txt with Windows' error number.
extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);   // w98_crash_log.cpp

// Trial 11: one line per Windows function this Windows lacks (Windows 95 mainly); the program carries on with a fallback.
// The file is started afresh at the first note of each run. Not thread-safe for the very first two notes at once (harmless:
// at worst a line is lost).
extern "C" void w98_note_missing(const char* dll, const char* name, const char* fallback)
{
    static bool started = false;
    char text[300];
    wsprintfA(text, "%s!%s is missing on this Windows; the program carries on without it (%s), %lu ms after Windows started\r\n",
              dll, name, fallback, GetTickCount());
    w98_log_file("missing.txt", text, !started);
    started = true;
}

namespace {

LONG g_thread_failures = 0;

void note_thread_failure(const char* how, DWORD error, unsigned long stack)
{
    if (InterlockedIncrement(&g_thread_failures) > 8) return;
    char text[200];
    wsprintfA(text, "Thread start refused by Windows (%s, stack size %lu): Windows error %lu, %lu ms after Windows started\r\n", how,
              stack, error, GetTickCount());
    w98_log_file("threads.txt", text, false);
}

typedef uintptr_t(__cdecl* BeginThreadExFn)(void*, unsigned, unsigned(__stdcall*)(void*), void*, unsigned, unsigned*);

HANDLE WINAPI s_CreateThread(LPSECURITY_ATTRIBUTES security, SIZE_T stack, LPTHREAD_START_ROUTINE start, LPVOID arg, DWORD flags, LPDWORD id);

// the shipped Windows 95/98 programs are linked against CRTDLL.DLL, which every Windows 95 has
// (MSVCRT.DLL comes only with Internet Explorer 4 or other software, so Windows 95 refused to start them; W95RTM.md). CRTDLL has
// no _beginthreadex. In those builds (MIDIBN_W9X_CRTDLL, set by build-port-b-i586.sh and build-tests-port-b-i586.sh next to
// crtdll.specs) every such thread starts with CreateThread (s_CreateThread, which passes the spare thread number Windows 95
// needs), and msvcrt.dll is never looked up or loaded, so our test machines, which have MSVCRT.DLL, run the same way as a
// Windows 95 without it. Other builds look up msvcrt.dll as before and fall back to CreateThread when it is missing (before,
// every thread start then failed).
uintptr_t __cdecl s_beginthreadex(void* security, unsigned stack, unsigned(__stdcall* start)(void*), void* arg, unsigned flags, unsigned* id)
{
#if defined(MIDIBN_W9X_CRTDLL) && MIDIBN_W9X_CRTDLL
    static const BeginThreadExFn fn = nullptr;
#else
    static BeginThreadExFn fn = [] {
        HMODULE crt = GetModuleHandleA("msvcrt.dll");
        if (!crt) crt = LoadLibraryA("msvcrt.dll");
        return crt ? reinterpret_cast<BeginThreadExFn>(GetProcAddress(crt, "_beginthreadex")) : nullptr;
    }();
#endif
    if (!fn) {
        DWORD tid = 0;
        HANDLE h = s_CreateThread(static_cast<LPSECURITY_ATTRIBUTES>(security), stack, reinterpret_cast<LPTHREAD_START_ROUTINE>(start), arg,
                                  flags, &tid);
        if (id) *id = tid;
        return reinterpret_cast<uintptr_t>(h);
    }
    unsigned spare = 0;
    const uintptr_t h = fn(security, stack, start, arg, flags, id ? id : &spare);
    if (!h) note_thread_failure("_beginthreadex", GetLastError(), stack);
    return h;
}

HANDLE WINAPI s_CreateThread(LPSECURITY_ATTRIBUTES security, SIZE_T stack, LPTHREAD_START_ROUTINE start, LPVOID arg, DWORD flags, LPDWORD id)
{
    typedef HANDLE(WINAPI * Fn)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("CreateThread"));
    if (!fn) { SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return nullptr; }
    DWORD spare = 0;
    HANDLE h = fn(security, stack, start, arg, flags, id ? id : &spare);
    if (!h) note_thread_failure("CreateThread", GetLastError(), static_cast<unsigned long>(stack));
    return h;
}


// Trial 11 (Windows 95: "linked to missing export KERNEL32.DLL:IsDebuggerPresent"; project decision of 11-26). Windows 95 lacks IsDebuggerPresent (98 and NT 4 have it; winpthreads calls it). Looked up at run time; when
// it is missing the answer is "no debugger", and midibn9x-missing.txt gets one line. On Windows 98 the real function is used.
BOOL WINAPI s_IsDebuggerPresent()
{
    typedef BOOL(WINAPI * Fn)();
    static Fn fn = reinterpret_cast<Fn>(kernel_proc("IsDebuggerPresent"));
    static bool noted = false;
    if (fn) return fn();
    if (!noted) { noted = true; w98_note_missing("KERNEL32.DLL", "IsDebuggerPresent", "answered 'no debugger'"); }
    return FALSE;
}

// the C runtime's _wtoi and _wtol hand the text to Windows 98's WideCharToMultiByte, which read past its end and
// crashed the player at start-up (w98_wtoi.h has the evidence). These read the text themselves; both C runtimes (CRTDLL and MSVCRT).
int __cdecl s_wtoi(const wchar_t* text) { return static_cast<int>(w98::wide_to_long(text)); }
long __cdecl s_wtol(const wchar_t* text) { return w98::wide_to_long(text); }
} // namespace

#define W98_IMPORT(symbol, fn) extern "C" void* const w98_import_##fn __asm__(symbol) = reinterpret_cast<void*>(&fn)

W98_IMPORT("__imp___beginthreadex", s_beginthreadex);
W98_IMPORT("__imp__CreateThread@24", s_CreateThread);
W98_IMPORT("__imp___wtoi", s_wtoi);   //
W98_IMPORT("__imp___wtol", s_wtol);   //

#if defined(MIDIBN_W9X_CRTDLL) && MIDIBN_W9X_CRTDLL
// the two other functions the CRTDLL.DLL builds need and CRTDLL lacks; both are used only by winpthreads (thread.o:
// its thread start saves a jump point with setjmp, and pthread_exit ends the thread with _endthreadex).
// _endthreadex: the thread was started with CreateThread (s_beginthreadex above), so ending it is ExitThread with its code.
namespace {
void __cdecl s_endthreadex(unsigned code) { ExitThread(code); }
} // namespace
W98_IMPORT("__imp___endthreadex", s_endthreadex);
// _setjmp3 (mingw-w64's 32-bit setjmp, called directly as _setjmp3(buffer, 0)): a plain jump to CRTDLL's _setjmp, so _setjmp
// sees the caller's own stack and return address (it returns twice, so it must not be wrapped in a call). The jump point it saves
// is the one CRTDLL's longjmp, which winpthreads also imports from CRTDLL, expects; the extra 0 argument is the caller's to
// remove (cdecl), so it does no harm.
__asm__(".text\n.globl __setjmp3\n__setjmp3:\n\tjmp *__imp___setjmp\n");
// __ms_fwprintf: mingw-w64's name for the C runtime's own fwprintf (Microsoft's "%s" = wide text), which libmsvcrt.a supplies and
// libcrtdll.a does not (the player's link failed on it, 12-18); a plain jump to CRTDLL's fwprintf, which has those rules.
__asm__(".text\n.globl ___ms_fwprintf\n___ms_fwprintf:\n\tjmp *__imp__fwprintf\n");
#endif

W98_IMPORT("__imp__AddVectoredExceptionHandler@8", s_AddVectoredExceptionHandler);
W98_IMPORT("__imp__RemoveVectoredExceptionHandler@4", s_RemoveVectoredExceptionHandler);
W98_IMPORT("__imp__TryEnterCriticalSection@4", s_TryEnterCriticalSection);
W98_IMPORT("__imp__GetHandleInformation@8", s_GetHandleInformation);
W98_IMPORT("__imp__GetThreadTimes@20", s_GetThreadTimes);
W98_IMPORT("__imp__GetProcessTimes@20", s_GetProcessTimes);
W98_IMPORT("__imp__GetProcessAffinityMask@12", s_GetProcessAffinityMask);
W98_IMPORT("__imp__SetProcessAffinityMask@8", s_SetProcessAffinityMask);
W98_IMPORT("__imp__GetSystemTimeAdjustment@12", s_GetSystemTimeAdjustment);
W98_IMPORT("__imp__GetModuleHandleW@4", s_GetModuleHandleW);
W98_IMPORT("__imp__LoadLibraryW@4", s_LoadLibraryW);
W98_IMPORT("__imp__SetSystemTime@4", s_SetSystemTime);
W98_IMPORT("__imp__IsDebuggerPresent@0", s_IsDebuggerPresent);
