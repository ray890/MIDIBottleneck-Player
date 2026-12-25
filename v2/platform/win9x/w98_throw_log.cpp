// Windows 98 SE fork only (trial 9): records every C++ exception the program throws.
//
// Why: on 86Box the trial 8 player crashed inside libgcc's unwinder (unwind-dw2.o, reading address 0x7A) after a C++ exception
// left one of our window procedures through Windows' own code, which has no unwind information. The crash record cannot say what
// was thrown. Linked with -Wl,--wrap=__cxa_throw, every throw passes through here first: the type, its message, the thread and
// the return addresses found on the stack (look them up in "MIDIBottleneck Player 9x.exe.map") are appended to
// midibn9x-exceptions.txt (midibn9x-tests-exceptions.txt for the test programs), at most 40 per run. Then the throw goes on as usual.
#include <windows.h>

#include <exception>
#include <system_error>
#include <typeinfo>

extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);   // w98_crash_log.cpp
extern "C" void __real___cxa_throw(void* object, std::type_info* type, void (*destroy)(void*)) __attribute__((noreturn));

namespace {

volatile LONG g_count = 0;

// the program's code only (a caller is nowhere else). Before, any number that pointed into the program file was read, also
// into .reloc, which Windows may throw away after loading (IMAGE_SCN_MEM_DISCARDABLE): the record could then itself crash.
void image_range(DWORD& low, DWORD& high)
{
    const BYTE* base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    low = reinterpret_cast<DWORD>(base) + nt->OptionalHeader.BaseOfCode;
    high = low + nt->OptionalHeader.SizeOfCode;
}

// Values on the stack that point into the program just after a call instruction: the callers, innermost first.
void append_callers(char*& c, char* end, DWORD esp)
{
    DWORD low = 0, high = 0;
    image_range(low, high);
    DWORD stackBase = 0;
    __asm__ volatile("movl %%fs:4, %0" : "=r"(stackBase));
    DWORD limit = esp + 8192;
    if (stackBase > esp && stackBase < limit) limit = stackBase;
    int found = 0;
    for (DWORD p = esp; p + 4 <= limit && found < 24 && c + 12 < end; p += 4) {
        const DWORD v = *reinterpret_cast<const DWORD*>(p);
        if (v < low + 7 || v >= high) continue;   // (up to 7 bytes before it are read)
        const BYTE* code = reinterpret_cast<const BYTE*>(v);
        const bool afterCall = code[-5] == 0xE8 || (code[-2] == 0xFF && (code[-1] & 0x38) == 0x10) ||
                               (code[-3] == 0xFF && (code[-2] & 0x38) == 0x10) || (code[-6] == 0xFF && (code[-5] & 0x38) == 0x10) ||
                               (code[-7] == 0xFF && (code[-6] & 0x38) == 0x10);
        if (!afterCall) continue;
        c += wsprintfA(c, " %08lX", v);
        ++found;
    }
}

} // namespace

extern "C" void __wrap___cxa_throw(void* object, std::type_info* type, void (*destroy)(void*))
{
    const LONG n = InterlockedIncrement(&g_count);
    if (n <= 40) {
        char text[1400];
        char* c = text;
        char* end = text + sizeof text - 40;
        const char* what = "";
        int code = 0;
        bool hasCode = false;
        void* p = object;
        if (type && type->__do_catch(&typeid(std::exception), &p, 1)) what = static_cast<std::exception*>(p)->what();
        p = object;
        if (type && type->__do_catch(&typeid(std::system_error), &p, 1)) { code = static_cast<std::system_error*>(p)->code().value(); hasCode = true; }
        c += wsprintfA(c, "%ld. %lu ms, thread %lX: C++ exception %s", n, GetTickCount(), GetCurrentThreadId(), type ? type->name() : "?");
        if (hasCode) c += wsprintfA(c, " (error code %d)", code);
        c += wsprintfA(c, ": \"");
        lstrcpynA(c, what ? what : "", 200);
        c += lstrlenA(c);
        c += wsprintfA(c, "\"\r\n    thrown at %08lX; callers on the stack:", reinterpret_cast<DWORD>(__builtin_return_address(0)));
        DWORD esp = 0;
        __asm__ volatile("movl %%esp, %0" : "=r"(esp));
        append_callers(c, end, esp);
        lstrcpyA(c, "\r\n");
        w98_log_file("exceptions.txt", text, n == 1);
    }
    __real___cxa_throw(object, type, destroy);
}

// Called by the window-procedure guards in w98_wapi_ui.cpp when they stop an exception that would have crashed the program.
extern "C" void w98_note_escaped_exception(const char* where, unsigned message)
{
    char text[200];
    wsprintfA(text, "    -> stopped at the edge of a %s (message 0x%04X); the program carried on.\r\n", where, message);
    w98_log_file("exceptions.txt", text, false);
}
