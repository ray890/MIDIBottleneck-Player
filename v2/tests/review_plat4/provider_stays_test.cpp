// a provider whose stream has started keeps threads of its own (seen with SnappySynth), so closing the output must not
// unload it. Checked with a made-up provider in a short folder and in one whose path has more than 260 characters.
// Run: provider_stays_test.exe      exit 0 = pass, 1 = fail, 2 = could not run (made_up_provider.dll must be beside it)
#include "kdmapi_midi_output.h"

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

using namespace midibn;

// The provider stays loaded in the program that used it, so each case runs in a program of its own.
static int one_case(const wchar_t* provider)
{
    SetEnvironmentVariableW(L"MIDIBN_PROVIDER_UNLOADED", nullptr);
    platform::OutputStatus status;
    {
        std::unique_ptr<win32::KdmApiMidiOutput> out = win32::KdmApiMidiOutput::create_with_provider(provider, status);
        if (!out) { std::printf("     %s\n", status.message.c_str()); return 2; }
        status = out->open(0);
        if (!status.ok()) { std::printf("     %s\n", status.message.c_str()); return 2; }
        if (!out->send_short(0x403C90).ok() || !out->close().ok()) return 2;
    }
    wchar_t text[4];
    return GetEnvironmentVariableW(L"MIDIBN_PROVIDER_UNLOADED", text, 4) != 0 ? 1 : 0;
}

static int run_case(const wchar_t* exe, const std::wstring& provider)
{
    std::wstring line = L"\"" + std::wstring(exe) + L"\" --case \"" + provider + L"\"";
    std::vector<wchar_t> buffer(line.c_str(), line.c_str() + line.size() + 1);
    STARTUPINFOW start = { sizeof start };
    PROCESS_INFORMATION process;
    if (!CreateProcessW(exe, buffer.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &process)) return 2;
    DWORD code = 2;
    if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
    else TerminateProcess(process.hProcess, 2);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring(argv[1]) == L"--case") return one_case(argv[2]);
    wchar_t exe[1024];
    GetModuleFileNameW(nullptr, exe, 1024);
    std::wstring folder(exe);
    folder.erase(folder.find_last_of(L'\\'));
    const std::wstring shortPath = folder + L"\\made_up_provider.dll";
    const std::wstring first = folder + L"\\" + std::wstring(120, L'a'), second = first + L"\\" + std::wstring(140, L'b');
    const std::wstring longPath = second + L"\\made_up_provider.dll", raw = L"\\\\?\\";
    CreateDirectoryW((raw + first).c_str(), nullptr);
    CreateDirectoryW((raw + second).c_str(), nullptr);
    if (!CopyFileW((raw + shortPath).c_str(), (raw + longPath).c_str(), FALSE)) {
        std::printf("COULD NOT RUN: no made_up_provider.dll beside this program\n");
        RemoveDirectoryW((raw + second).c_str());
        RemoveDirectoryW((raw + first).c_str());
        return 2;
    }
    const int a = run_case(exe, shortPath), b = run_case(exe, longPath);
    DeleteFileW((raw + longPath).c_str());
    RemoveDirectoryW((raw + second).c_str());
    RemoveDirectoryW((raw + first).c_str());
    const char* const words[3] = { "ok   stays loaded", "FAIL was unloaded", "COULD NOT RUN" };
    std::printf("%s: a provider in a short folder\n", words[a >= 0 && a < 2 ? a : 2]);
    std::printf("%s: a provider whose path has %u characters\n", words[b >= 0 && b < 2 ? b : 2], static_cast<unsigned>(longPath.size()));
    if (a < 0 || a > 1 || b < 0 || b > 1) return 2;
    std::printf("%s\n", a == 0 && b == 0 ? "PASS" : "FAILED");
    return a == 0 && b == 0 ? 0 : 1;
}
