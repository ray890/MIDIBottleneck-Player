// a KDMAPI provider in a folder whose path is longer than 260 characters is found, listed and loaded; a missing one is still
// reported as missing. Uses copies of our own bridge DLL in a folder of its own under the temporary folder (removed at the end); the DLL is
// loaded and freed, no stream is opened.  <the bridge DLL of this program's size>
// Exit 0 = pass, 1 = fail, 2 = could not run.
#include <windows.h>
#include "kdmapi_midi_output.h"
#include "win32_platform.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace midibn;
static int fails = 0;
static void check(bool ok, const char* what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++fails; }
int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: say the bridge DLL\n"); return 2; }
    wchar_t temp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp)) return 2;
    const std::wstring top = std::wstring(temp) + L"mb-kdmapi-long-" + std::to_wstring(GetCurrentProcessId()), part(120, L'k');
    const std::wstring folder = top + L"\\" + part + L"\\" + part, file = folder + L"\\OmniMIDI.dll", other = folder + L"\\Another synth.dll";
    const std::wstring lf = L"\\\\?\\";
    CreateDirectoryW((lf + top).c_str(), nullptr);
    CreateDirectoryW((lf + top + L"\\" + part).c_str(), nullptr);
    CreateDirectoryW((lf + folder).c_str(), nullptr);
    const bool made = CopyFileW(argv[1], (lf + file).c_str(), FALSE) && CopyFileW(argv[1], (lf + other).c_str(), FALSE);
    int result = 2;
    if (!made) std::printf("ERROR: the test files could not be made (%lu)\n", GetLastError());
    else {
        std::printf("path of %zu characters\n", file.size());
        check(win32::kdmapi_file_is_bridge(file), "our bridge is recognised");
        check(win32::kdmapi_file_exports_kdmapi(other), "a DLL of another name is recognised as a provider");
        const std::vector<std::wstring> others = win32::kdmapi_other_dlls_in(folder);
        check(others.size() == 1 && others[0] == other, "the DLL of another name is found in its folder");
        std::vector<std::pair<std::wstring, std::string> > places(1, std::make_pair(file, std::string("here")));
        const std::vector<win32::KdmApiProvider> found = win32::kdmapi_providers_from(places);
        check(found.size() == 1 && found[0].path == win32::wide_to_utf8(file), "the provider is offered, under its usual path");
        {
            platform::OutputStatus status;
            std::unique_ptr<win32::DynamicKdmApiNative> native = win32::DynamicKdmApiNative::load(file, status);
            std::printf("      loading says: %s\n", status.ok() ? "loaded" : status.message.c_str());
            check(native && status.ok(), "the provider is loaded");
        }
        platform::OutputStatus status;
        std::unique_ptr<win32::DynamicKdmApiNative> none = win32::DynamicKdmApiNative::load(folder + L"\\missing.dll", status);
        check(!none && status.message.find("was not found") != std::string::npos, "a missing provider is still said to be missing");
        result = fails ? 1 : 0;
    }
    DeleteFileW((lf + file).c_str());
    DeleteFileW((lf + other).c_str());
    RemoveDirectoryW((lf + folder).c_str());
    RemoveDirectoryW((lf + top + L"\\" + part).c_str());
    RemoveDirectoryW((lf + top).c_str());
    std::printf("%d failed\n", fails);
    return result;
}
