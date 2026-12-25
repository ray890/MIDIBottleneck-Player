// the Windows 95/98 players' own _wtoi/_wtol (platform/win9x/w98_wtoi.h) against what the C runtime's do: convert
// with WideCharToMultiByte(CP_ACP, 0, text, -1, buffer, 20) and atol (read in SysWOW64\crtdll.dll). Runs on x64/x86 Windows.
// Also checks that a text ending 10 bytes before an inaccessible page is read without touching that page (the Windows 98 crash).
// Run: midibn-w98-wtoi-tests              all checks, exit 0 = pass, 1 = a difference, 2 = could not run
//      midibn-w98-wtoi-tests --must-fail  the reference is deliberately off by one: must report differences (exit 1)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../platform/win9x/w98_wtoi.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

static bool g_broken = false;

static long reference(const wchar_t* text)
{
    char buffer[20];
    std::memset(buffer, 0, sizeof buffer);
    BOOL used = FALSE;
    WideCharToMultiByte(CP_ACP, 0, text, -1, buffer, 20, nullptr, &used);
    buffer[19] = 0;
    return std::atol(buffer) + (g_broken ? 1 : 0);
}

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i) if (std::strcmp(argv[i], "--must-fail") == 0) g_broken = true;
    static const wchar_t* const cases[] = {
        L"", L"0", L"2500", L"60000", L"120000", L" 42", L"\t-17", L"\r\n 9", L"+8", L"-0", L"12abc", L"abc", L"-", L"+",
        L"1 2", L"007", L"-2147483647", L"2147483647", L"16", L"2", L"-2", L"15", L"1000", L"0x10", L"3.5", L"  -  4",
    };
    int checked = 0, differ = 0;
    for (const wchar_t* c : cases) {
        const long want = reference(c);
        const long got = w98::wide_to_long(c);
        ++checked;
        if (got != want) { ++differ; std::printf("DIFF \"%ls\": own %ld, C runtime %ld\n", c, got, want); }
    }
    if (w98::wide_to_long(nullptr) != 0) { ++differ; std::printf("DIFF null text: not 0\n"); }
    ++checked;

    // The crash case: "2500" ending right before a page that cannot be read.
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const SIZE_T page = si.dwPageSize;
    unsigned char* block = static_cast<unsigned char*>(VirtualAlloc(nullptr, page * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    DWORD old = 0;
    if (!block || !VirtualProtect(block + page, page, PAGE_NOACCESS, &old)) {
        std::printf("ERROR: could not set up the page-end check (VirtualAlloc/VirtualProtect, error %lu)\n", GetLastError());
        return 2;
    }
    wchar_t* text = reinterpret_cast<wchar_t*>(block + page) - 5;   // L"2500" and its 0 = the last 10 bytes of the readable page
    std::wmemcpy(text, L"2500", 5);
    const long atEnd = w98::wide_to_long(text);
    ++checked;
    if (atEnd + (g_broken ? 1 : 0) != 2500) { ++differ; std::printf("DIFF page-end \"2500\": own %ld\n", atEnd); }
    VirtualFree(block, 0, MEM_RELEASE);

    std::printf("%s: %d checks, %d differ\n", differ ? "FAIL" : "PASS", checked, differ);
    return differ ? 1 : 0;
}
