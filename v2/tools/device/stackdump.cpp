// stackdump: prints the call stack of every thread of a running process (a hang diagnosis aid).
//   cl /nologo /EHsc /O1 stackdump.cpp /Fe:stackdump.exe   (x64 build for an x64 target; x86 build for an x86 target)
//   stackdump.exe <pid> [out.txt]
// Uses only Windows' own DbgHelp (dbghelp.dll). Symbols: the program's .pdb when it lies beside the exe, otherwise the
// nearest exported name. The process is suspended thread by thread only for the moment its stack is read.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#pragma warning(disable : 4091)
#include <dbghelp.h>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "dbghelp.lib")

typedef HRESULT(WINAPI* GetThreadDescriptionFn)(HANDLE, PWSTR*);

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: stackdump <pid> [out.txt]\n"); return 2; }
    DWORD pid = static_cast<DWORD>(std::strtoul(argv[1], nullptr, 10));
    FILE* out = stdout;
    if (argc >= 3 && fopen_s(&out, argv[2], "w") != 0) { std::fprintf(stderr, "cannot write %s\n", argv[2]); return 2; }
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) { std::fprintf(stderr, "OpenProcess failed: %lu\n", GetLastError()); return 1; }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitialize(process, nullptr, TRUE)) { std::fprintf(stderr, "SymInitialize failed: %lu\n", GetLastError()); return 1; }
    GetThreadDescriptionFn describe = reinterpret_cast<GetThreadDescriptionFn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { sizeof te };
    int threads = 0;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!thread) continue;
        ++threads;
        char name[256] = "";
        if (describe) {
            PWSTR text = nullptr;
            if (SUCCEEDED(describe(thread, &text)) && text) { WideCharToMultiByte(CP_UTF8, 0, text, -1, name, sizeof name, nullptr, nullptr); LocalFree(text); }
        }
        std::fprintf(out, "=== thread %lu priority %ld %s\n", te.th32ThreadID, static_cast<long>(GetThreadPriority(thread)), name);
        SuspendThread(thread);
        CONTEXT ctx = {};
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(thread, &ctx)) {
            STACKFRAME64 frame = {};
            DWORD machine;
#ifdef _M_X64
            machine = IMAGE_FILE_MACHINE_AMD64;
            frame.AddrPC.Offset = ctx.Rip; frame.AddrFrame.Offset = ctx.Rbp; frame.AddrStack.Offset = ctx.Rsp;
#else
            machine = IMAGE_FILE_MACHINE_I386;
            frame.AddrPC.Offset = ctx.Eip; frame.AddrFrame.Offset = ctx.Ebp; frame.AddrStack.Offset = ctx.Esp;
#endif
            frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
            for (int depth = 0; depth < 64; ++depth) {
                if (!StackWalk64(machine, process, thread, &frame, &ctx, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
                DWORD64 pc = frame.AddrPC.Offset;
                if (pc == 0) break;
                char module[MAX_PATH] = "?";
                IMAGEHLP_MODULE64 mi = { sizeof mi };
                if (SymGetModuleInfo64(process, pc, &mi)) strcpy_s(module, mi.ModuleName);
                char buffer[sizeof(SYMBOL_INFO) + 512] = {};
                SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(buffer);
                sym->SizeOfStruct = sizeof(SYMBOL_INFO);
                sym->MaxNameLen = 511;
                DWORD64 disp = 0;
                IMAGEHLP_LINE64 line = { sizeof line };
                DWORD lineDisp = 0;
                if (SymFromAddr(process, pc, &disp, sym)) {
                    if (SymGetLineFromAddr64(process, pc, &lineDisp, &line))
                        std::fprintf(out, "  %2d %s!%s+0x%llx  (%s:%lu)\n", depth, module, sym->Name, disp, line.FileName, line.LineNumber);
                    else
                        std::fprintf(out, "  %2d %s!%s+0x%llx\n", depth, module, sym->Name, disp);
                } else {
                    std::fprintf(out, "  %2d %s+0x%llx\n", depth, module, pc - mi.BaseOfImage);
                }
            }
        } else std::fprintf(out, "  (GetThreadContext failed %lu)\n", GetLastError());
        ResumeThread(thread);
        CloseHandle(thread);
    }
    CloseHandle(snap);
    std::fprintf(out, "threads: %d\n", threads);
    SymCleanup(process);
    if (out != stdout) fclose(out);
    return 0;
}
