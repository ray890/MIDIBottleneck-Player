// midibn-parity-9x only: the tool's wmain is reached through a plain main, so the program is linked without
// -municode and does not import msvcrt's __wgetmainargs / __winitenv (not in Windows 95's msvcrt). The arguments come from the
// command line: GetCommandLineW on Windows NT and later (unchanged), the ANSI command line converted on Windows 9x. Quoting
// follows the usual rules (double quotes group; backslashes before a quote are halved).
#include <windows.h>

#include <string>
#include <vector>

int wmain(int argc, wchar_t** argv);

namespace {
std::vector<std::wstring> split(const wchar_t* c)
{
    std::vector<std::wstring> out;
    const wchar_t* p = c;
    while (*p) {
        while (*p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        std::wstring cur;
        bool inq = false;
        while (*p && (inq || (*p != L' ' && *p != L'\t'))) {
            size_t bs = 0;
            while (*p == L'\\') { ++bs; ++p; }
            if (*p == L'"') {
                cur.append(bs / 2, L'\\');
                if (bs % 2) cur += L'"'; else inq = !inq;
                ++p;
            } else {
                cur.append(bs, L'\\');
                if (*p) cur += *p++;
            }
        }
        out.push_back(cur);
    }
    return out;
}
}   // namespace

int main(int, char**)
{
    std::wstring line;
    if ((GetVersion() & 0x80000000u) == 0) {
        typedef LPWSTR(WINAPI * CmdFn)();
        CmdFn fn = reinterpret_cast<CmdFn>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetCommandLineW"));   // looked up, not imported: Windows 95 has no working one
        line = fn ? fn() : L"";
    } else {
        const char* a = GetCommandLineA();
        int n = MultiByteToWideChar(CP_ACP, 0, a, -1, nullptr, 0);
        line.assign(n > 0 ? n : 1, L'\0');
        if (n > 0) MultiByteToWideChar(CP_ACP, 0, a, -1, &line[0], n);
        line.resize(wcslen(line.c_str()));
    }
    std::vector<std::wstring> args = split(line.c_str());
    std::vector<wchar_t*> ptrs;
    for (std::wstring& s : args) ptrs.push_back(&s[0]);
    ptrs.push_back(nullptr);
    return wmain(static_cast<int>(args.size()), ptrs.data());
}
