// Test of loading BASS: while bass.dll is loaded, Windows' own error boxes are off, in the Player's loader and the Synth
// app's.      exit 0 = pass, 1 = fail, 2 = could not run.      The stand-in bass.dll (bass_stand_in.cpp) notes the process's error mode
// while it is loaded and then refuses to load, so nothing of BASS runs and no box can come up.
#include "../../synths/win-integrated/bass_api.h"
#include "../../synths/win-synth/src/bass_loader.h"
#include <windows.h>
#include <cstdio>
#include <string>

int main()
{
    wchar_t p[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring dir(p);
    dir = dir.substr(0, dir.find_last_of(L'\\')) + L"\\bass-stand-in";
    // The first DLL load of a process may change the error mode by itself (seen on Windows 10 with the loader as it was): done once here.
    if (LoadLibraryExW((dir + L"\\bass.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) { std::printf("ERROR: the stand-in loaded\n"); return 2; }
    int failures = 0;
    for (int k = 0; k < 2; ++k) {
        SetErrorMode(0);
        SetEnvironmentVariableW(L"REVIEW_ERROR_MODE", nullptr);
        std::string error, detail;
        bool loaded;
        if (k == 0) { midibn::synths::BassApi a; loaded = a.load(dir, error, detail); }
        else { mbsynth::BassFns b; loaded = b.load(dir, error, detail); }
        wchar_t v[16] = {};
        if (loaded || GetEnvironmentVariableW(L"REVIEW_ERROR_MODE", v, 16) == 0) { std::printf("ERROR: the stand-in was not asked: %s\n", detail.c_str()); return 2; }
        const char* who = k == 0 ? "Player" : "Synth app";
        const bool off = ((v[0] - L'0') & SEM_FAILCRITICALERRORS) != 0, back = (SetErrorMode(0) & SEM_FAILCRITICALERRORS) == 0;
        if (!off) { ++failures; std::printf("FAIL: %s: Windows' error boxes are on while bass.dll loads\n", who); }
        if (!back) { ++failures; std::printf("FAIL: %s: the error mode was not put back\n", who); }
        if (detail.find("1114") == std::string::npos) { ++failures; std::printf("FAIL: %s: the reason is not the DLL's refusal: %s\n", who, detail.c_str()); }
    }
    std::printf("6 checks, %d failures\n", failures);
    return failures ? 1 : 0;
}
