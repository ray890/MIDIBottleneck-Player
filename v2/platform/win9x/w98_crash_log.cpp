// Windows 98 SE fork only: a crash recorder for the second trial.
//
// Why: the first trial crashed on an emulated Pentium and left no clue. This file makes the next failure explain itself.
//  * A start-up constructor (runs before main, before the C++ static objects) writes a short "boot" breadcrumb file and
//    installs an unhandled-exception filter. If the program dies before the window opens, midibn9x-boot.txt shows how far it got.
//  * If any crash happens, midibn9x-crash.txt gets: the exception code, the address, the registers, the 16 bytes at that
//    address (so an unsupported processor instruction is recognisable), and the processor Windows reports.
// Uses only kernel32 and user32 functions that exist on Windows 95 and later; no run-time library call in the filter.
#include <windows.h>

extern "C" int w98_clock_summary(char* out, int size);   // w98_clock.cpp (trial 9): the clock checks so far
extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);

namespace {

char g_dir[MAX_PATH * 2];
LPTOP_LEVEL_EXCEPTION_FILTER g_previous = nullptr;

void ensure_dir()
{
    if (g_dir[0] != 0) return;
    DWORD n = GetModuleFileNameA(nullptr, g_dir, sizeof g_dir - 32);
    while (n > 0 && g_dir[n - 1] != '\\') --n;
    g_dir[n] = 0;
}

void append_file(const char* name, const char* text, bool truncate)
{
    ensure_dir();
    char path[MAX_PATH * 2 + 32];
    lstrcpyA(path, g_dir);
    lstrcatA(path, name);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, truncate ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, nullptr, FILE_END);
    DWORD written = 0;
    WriteFile(f, text, static_cast<DWORD>(lstrlenA(text)), &written, nullptr);
    CloseHandle(f);
}

void hex(char* out, unsigned long v)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int i = 0; i < 8; ++i) out[i] = digits[(v >> (28 - 4 * i)) & 15];
    out[8] = 0;
}

void put(char*& cursor, const char* text) { while (*text) *cursor++ = *text++; }

void put_hex(char*& cursor, const char* label, unsigned long v)
{
    put(cursor, label);
    hex(cursor, v);
    cursor += 8;
    put(cursor, "\r\n");
}

LONG WINAPI crash_filter(EXCEPTION_POINTERS* info)
{
    static volatile LONG entered = 0;
    if (InterlockedExchange(const_cast<LONG*>(&entered), 1) == 0) {
        static char text[2400];
        char* c = text;
        put(c, "MIDIBottleneck 9x trial: the program crashed.\r\n");
        const EXCEPTION_RECORD* er = info->ExceptionRecord;
        put_hex(c, "Exception code : ", er->ExceptionCode);
        put_hex(c, "Address        : ", reinterpret_cast<unsigned long>(er->ExceptionAddress));
        // item 2 (the 386 emulator fault, 12-15): for an access violation (C0000005) or an in-page error (C0000006)
        // Windows gives what was refused: [0] 0 = a read, 1 = a write, 8 = running code where none may run (DEP), and [1] the address.
        // A read of a wild pointer, a write to read-only memory and a jump into data look alike by the code alone.
        if ((er->ExceptionCode == 0xC0000005u || er->ExceptionCode == 0xC0000006u) && er->NumberParameters >= 2) {
            const unsigned long kind = static_cast<unsigned long>(er->ExceptionInformation[0]);
            put(c, "Access kind    : ");
            put(c, kind == 0 ? "read" : kind == 1 ? "write" : kind == 8 ? "execute (DEP)" : "other");
            put_hex(c, " (", kind);
            c -= 2;   // put_hex ended the line; close the bracket first
            put(c, ")\r\n");
            put_hex(c, "Refused address: ", static_cast<unsigned long>(er->ExceptionInformation[1]));
        }
        if (info->ContextRecord) {
            const CONTEXT* x = info->ContextRecord;
            put_hex(c, "EIP            : ", x->Eip);
            put_hex(c, "ESP            : ", x->Esp);
            put_hex(c, "EAX            : ", x->Eax);
            put_hex(c, "EBX            : ", x->Ebx);
            put_hex(c, "ECX            : ", x->Ecx);
            put_hex(c, "EDX            : ", x->Edx);
            put_hex(c, "ESI            : ", x->Esi);
            put_hex(c, "EDI            : ", x->Edi);
            put_hex(c, "EBP            : ", x->Ebp);
            put_hex(c, "EFLAGS         : ", x->EFlags);
            const unsigned char* ip = reinterpret_cast<const unsigned char*>(x->Eip);
            put(c, "Bytes at EIP   : ");
            if (!IsBadReadPtr(ip, 16)) {
                static const char digits[] = "0123456789ABCDEF";
                for (int i = 0; i < 16; ++i) { *c++ = digits[ip[i] >> 4]; *c++ = digits[ip[i] & 15]; *c++ = ' '; }
            } else put(c, "(unreadable)");
            put(c, "\r\n");
            // 12-11 (Windows 10 start crash): the program's own code addresses on the stack, as offsets from the program's
            // base, so a map file or addr2line can name the callers (no debugger needed).
            const unsigned long base = reinterpret_cast<unsigned long>(GetModuleHandleA(nullptr));
            const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
            const unsigned long size = nt->OptionalHeader.SizeOfImage;
            put_hex(c, "Program base   : ", base);
            put(c, "Program code on the stack (offset from base):");
            const unsigned long* sp = reinterpret_cast<const unsigned long*>(x->Esp);
            int shown = 0;
            for (int i = 0; i < 2048 && shown < 40; ++i) {
                if (IsBadReadPtr(sp + i, 4)) break;
                unsigned long v = sp[i];
                if (v > base + 0x1000 && v < base + size) {
                    *c++ = ' '; hex(c, v - base); c += 8; ++shown;
                }
            }
            put(c, "\r\n");
        }
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        put_hex(c, "Processor type : ", si.dwProcessorType);
        put_hex(c, "Processor level: ", si.wProcessorLevel);
        put_hex(c, "Revision       : ", si.wProcessorRevision);
        put(c, "(Exception code C000001D = illegal instruction: the processor cannot run an instruction in the program.)\r\n");
        c += w98_clock_summary(c, 400);
        put(c, "(Exception code C0000005 at an address inside libgcc's unwind-dw2.o = a C++ exception crossed Windows' own code; see midibn9x-exceptions.txt.)\r\n");
        *c = 0;
        w98_log_file("crash.txt", text, true);
    }
    return g_previous ? g_previous(info) : EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

extern "C" void w98_breadcrumb(const char* line, bool first)
{
    char buffer[200];
    lstrcpynA(buffer, line, 190);
    lstrcatA(buffer, "\r\n");
    w98_log_file("boot.txt", buffer, first);
}

// Runs before the C++ static objects are built (priority 101; the default is 65535).
__attribute__((constructor(101))) static void w98_early_start()
{
    g_previous = SetUnhandledExceptionFilter(crash_filter);
    w98_breadcrumb("1 the start-up code ran and reached the first constructor (C runtime started fine)", true);
}

// Trial 9: every record file is "midibn9x-<suffix>" next to the program; the console test programs use "midibn9x-tests-<suffix>",
// so the unit tests (RUN-6) no longer overwrite the player's start-up record (on 86Box, trial 8's midibn9x-boot.txt was the test
// program's, which has no WinMain, and looked like a player that stopped before WinMain).
extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate)
{
    static char prefix[24] = "";
    if (prefix[0] == 0) {
        char module[MAX_PATH * 2];
        DWORD n = GetModuleFileNameA(nullptr, module, sizeof module);
        module[n < sizeof module ? n : sizeof module - 1] = 0;
        CharLowerA(module);
        const char* base = module;
        for (const char* p = module; *p; ++p) if (*p == 92) base = p + 1;
        bool tests = false;
        for (const char* p = base; *p; ++p) if (p[0] == 't' && p[1] == 'e' && p[2] == 's' && p[3] == 't') tests = true;
        for (const char* p = base; *p; ++p) if (p[0] == 'p' && p[1] == 'a' && p[2] == 'r' && p[3] == 'i') tests = true;
        lstrcpyA(prefix, tests ? "midibn9x-tests-" : "midibn9x-");
    }
    char name[64];
    lstrcpyA(name, prefix);
    lstrcatA(name, suffix);
    append_file(name, text, truncate);
}
