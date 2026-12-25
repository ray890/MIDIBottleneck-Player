// (from ../readfuzz/guard.h): the test process's own safety net: memory accounting and a ceiling, a time limit per case and for the whole run, crash
// reports that name the case, and (64-bit build, RF_GUARD) blocks that end at an unreadable page. Test only; Windows only.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <vector>
#if defined(__SANITIZE_ADDRESS__)
extern "C" void __asan_poison_memory_region(void const volatile*, size_t);
extern "C" void __asan_unpoison_memory_region(void const volatile*, size_t);
extern "C" void __sanitizer_set_death_callback(void (*)(void));
#define RF_ASAN 1
#else
#define RF_ASAN 0
#endif

static std::atomic<int64_t> g_held(0), g_most(0);          // bytes held through operator new now, and the most since the last reset
static std::atomic<int64_t> g_limit(700ll << 20);          // operator new refuses (bad_alloc) past this many bytes held
static std::atomic<int64_t> g_case(-1);
static std::atomic<int64_t> g_case_start(0);               // milliseconds; 0: no case running
static const char* volatile g_step = "";
static int g_seconds = 20;                                 // for one case
static int g_run_seconds = 420;                            // for the whole process, whatever it is doing
static volatile bool g_exiting = false;

static bool account(size_t n)
{
    const int64_t now = g_held.fetch_add((int64_t)n) + (int64_t)n;
    if (now > g_limit.load()) { g_held.fetch_sub((int64_t)n); return false; }
    int64_t most = g_most.load();
    while (now > most && !g_most.compare_exchange_weak(most, now)) {}
    return true;
}
#ifdef RF_GUARD
// One leading page holds the size; the block ends at a page that cannot be read or written. Freed blocks are given back to Windows, so
// a later use of them faults too (unless the addresses were handed out again).
static const size_t kPage = 4096;
static void* take_block(size_t n)
{
    if (!account(n)) return nullptr;
    const size_t body = (n + 15) & ~(size_t)15, pages = (body + kPage - 1) / kPage;
    uint8_t* base = (uint8_t*)VirtualAlloc(nullptr, (pages + 2) * kPage, MEM_RESERVE, PAGE_NOACCESS);
    if (!base || !VirtualAlloc(base, (pages + 1) * kPage, MEM_COMMIT, PAGE_READWRITE)) {
        if (base) VirtualFree(base, 0, MEM_RELEASE);
        g_held -= (int64_t)n;
        return nullptr;
    }
    uint8_t* p = base + (pages + 1) * kPage - body;
    *(size_t*)base = n;
    std::memset(p, 0xCD, n);                               // so that memory read before it is written differs from zero
    for (size_t i = n; i < body; ++i) p[i] = 0xA5;
    return p;
}
static void give_block(void* v)
{
    uint8_t* p = (uint8_t*)v;
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(p, &info, sizeof info)) return;
    uint8_t* base = (uint8_t*)info.AllocationBase;
    const size_t n = *(size_t*)base, body = (n + 15) & ~(size_t)15;
    for (size_t i = n; i < body; ++i) if (p[i] != 0xA5) { g_step = "wrote-just-past-a-memory-block"; __debugbreak(); }
    g_held -= (int64_t)n;
    VirtualFree(base, 0, MEM_RELEASE);
}
#else
static void* take_block(size_t n)
{
    if (n > SIZE_MAX - 16 || !account(n)) return nullptr;
    size_t* p = (size_t*)std::malloc(n + 16);
    if (!p) { g_held -= (int64_t)n; return nullptr; }
    *p = n;
#if RF_ASAN
    __asan_poison_memory_region(p, 16);                    // so that a read before the block is caught as well
#endif
    return (char*)p + 16;
}
static void give_block(void* v)
{
    size_t* p = (size_t*)((char*)v - 16);
#if RF_ASAN
    __asan_unpoison_memory_region(p, 16);
#endif
    g_held -= (int64_t)*p;
    std::free(p);
}
#endif
void* operator new(size_t n) { void* p = take_block(n); if (!p) throw std::bad_alloc(); return p; }
void operator delete(void* v) noexcept { if (v) give_block(v); }
void operator delete(void* v, size_t) noexcept { if (v) give_block(v); }

static int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double cpu_seconds()
{
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    return ((((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e7;
}

// ---- where in the source (64-bit build; the address sanitizer prints its own)
static std::string place(void* address)
{
    static bool ready = false;
    if (!ready) { SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME); SymInitialize(GetCurrentProcess(), nullptr, TRUE); ready = true; }
    char text[1200];
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    SYMBOL_INFO* s = (SYMBOL_INFO*)buffer;
    std::memset(buffer, 0, sizeof buffer);
    s->SizeOfStruct = sizeof(SYMBOL_INFO); s->MaxNameLen = 500;
    DWORD64 off = 0; DWORD col = 0;
    IMAGEHLP_LINE64 line; std::memset(&line, 0, sizeof line); line.SizeOfStruct = sizeof line;
    const bool named = SymFromAddr(GetCurrentProcess(), (DWORD64)address, &off, s) != 0;
    const bool lined = SymGetLineFromAddr64(GetCurrentProcess(), (DWORD64)address, &col, &line) != 0;
    const char* file = lined ? line.FileName : "?";
    for (const char* p = file; *p; ++p) if ((*p == '\\' || *p == '/') && p[1]) file = p + 1;
    std::snprintf(text, sizeof text, "%s:%lu %.160s", file, lined ? line.LineNumber : 0ul, named ? s->Name : "?");
    return text;
}
static void say_end(const char* what)
{
    if (g_exiting) return;
    g_exiting = true;
    std::printf("CRASH case=%lld step=%s %s\n", (long long)g_case.load(), g_step, what);
    std::fflush(stdout);
}
static LONG WINAPI on_exception(EXCEPTION_POINTERS* e)
{
    char what[80];
    std::snprintf(what, sizeof what, "sig=exception-%08lX", e->ExceptionRecord->ExceptionCode);
    g_limit = INT64_MAX;
    say_end(what);
    std::printf("  at %s\n", place(e->ExceptionRecord->ExceptionAddress).c_str());
#if defined(_M_X64) || defined(__x86_64__)
    CONTEXT c = *e->ContextRecord;
    STACKFRAME64 f; std::memset(&f, 0, sizeof f);
    f.AddrPC.Offset = c.Rip; f.AddrStack.Offset = c.Rsp; f.AddrFrame.Offset = c.Rbp;
    f.AddrPC.Mode = f.AddrStack.Mode = f.AddrFrame.Mode = AddrModeFlat;
    for (int i = 0; i < 14 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), GetCurrentThread(), &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && f.AddrPC.Offset; ++i)
        std::printf("  #%d %s\n", i, place((void*)(f.AddrPC.Offset - (i ? 1 : 0))).c_str());
#endif
    std::fflush(stdout);
    _exit(1);
    return EXCEPTION_EXECUTE_HANDLER;
}
static void on_terminate() { say_end("sig=ended-by-an-error-nobody-caught"); _exit(1); }
static void on_abort(int) { say_end("sig=ended-by-an-error-nobody-caught"); _exit(1); }   // the handler above is for one thread only; this one for all
static void on_death() { say_end("sig=asan"); }

// Ends the process when one case takes longer than g_seconds, or the whole run longer than g_run_seconds.
static DWORD WINAPI watch(void*)
{
    const int64_t end = now_ms() + g_run_seconds * 1000ll;
    while (now_ms() < end) {
        Sleep(200);
        const int64_t s = g_case_start.load();
        if (s && now_ms() - s > g_seconds * 1000ll && !g_exiting) {
            g_exiting = true;
            std::printf("HANG case=%lld step=%s sig=over-%d-seconds\n", (long long)g_case.load(), g_step, g_seconds);
            std::fflush(stdout);
            _exit(1);
        }
    }
    if (g_exiting) return 0;
    g_exiting = true;
    std::printf("RESULT: ERROR the run's own limit of %d seconds was reached at case=%lld\n", g_run_seconds, (long long)g_case.load());
    std::fflush(stdout);
    _exit(2);
}
// Below-normal priority, at most 1 GB for the process (a Windows job object), the watchdog and the crash reports. False: not possible.
static bool set_limits()
{
    if (!SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS)) return false;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION l;
    std::memset(&l, 0, sizeof l);
    l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    l.ProcessMemoryLimit = (SIZE_T)1 << 30;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &l, sizeof l) || !AssignProcessToJobObject(job, GetCurrentProcess())) return false;
    std::set_terminate(on_terminate);
    std::signal(SIGABRT, on_abort);
#if RF_ASAN
    __sanitizer_set_death_callback(on_death);
    (void)on_exception;
#else
    SetUnhandledExceptionFilter(on_exception);
    (void)on_death;
#endif
    return CreateThread(nullptr, 0, watch, nullptr, 0, nullptr) != nullptr;
}
