// damaged soundfonts in the Synth app's BASSMIDI engine (built with DAMAGED_FONT_PLAYER: in the Player's own BASSMIDI output), offline and silent (no sound device, no window):
//   damaged_font_test.exe <folder with bass.dll and bassmidi.dll>        exit 0 = pass, 1 = fail, 2 = not run
// A small soundfont made here is cut off at many places (a download that broke off), has bytes changed, or is no soundfont at all. Each one is
// loaded and played in a process of its own; it must end by itself with 0 (no crash, no hang), and one that gives no sound must not be
// reported as simply "loaded". Build: in_v2.cmake beside this file.
#ifdef DAMAGED_FONT_PLAYER
#include "bassmidi_win_output.h"
#else
#include "bass_synth.h"
#endif
#include "damaged_fonts.h"
#include "test_soundfont.h"
#include "../../synths/desktop-common/src/sf2_for_bassmidi.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#ifndef DAMAGED_FONT_PLAYER
using namespace mbsynth;
#endif

namespace {

#ifdef DAMAGED_FONT_PLAYER
int64_t g_now = 1000000;   // a made-up clock, microseconds

int one(const std::wstring& folder, const std::wstring& font)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    struct Out : midibn::synths::BassMidiWinOutput {
        bool is_open() const override { return true; }
        bool push(const uint8_t* b, size_t n) { return deliver(b, n); }
    } s;
    s.set_bass_folder(folder);
    s.set_time_source([] { return g_now; });
    std::vector<midibn::synths::BassMidiWinOutput::FontEntry> fonts(1);
    fonts[0].path = font;
    s.set_fonts(fonts);
    std::string error, detail;
    if (!s.start_engine(error, detail)) { std::printf("NOT RUN: %s", error.c_str()); return 2; }
    if (!s.wait_settings_applied(15000)) { std::printf("hung while loading"); std::fflush(stdout); _exit(4); }
    float peak = 0;
    std::vector<float> b(960);
    for (int key = 36; key <= 84; key += 24) {
        const uint8_t on[3] = { 0x90, static_cast<uint8_t>(key), 110 };
        s.push(on, 3);
        Sleep(15);   // BASSMIDI reads a sound the first time it is played, beside the rendering
        for (int i = 0; i < 30; ++i, g_now += 10000) {
            s.render_block(b.data(), 480, g_now);
            for (const float x : b) peak = std::fmax(peak, std::fabs(x));
        }
    }
    std::string report = s.font_report();
    while (!report.empty() && (report.back() == '\n' || report.back() == '\r')) report.pop_back();
    const unsigned long loaded = static_cast<unsigned long>(s.loaded_font_count());
    s.set_fonts({});
    s.wait_settings_applied(15000);
    s.stop_engine();
    std::printf("loaded %lu, peak %.4f, %s", loaded, peak, report.c_str());
    return loaded && peak < 0.0005f && report.find(": loaded") + 8 == report.size() ? 5 : 0;
}
#else
int one(const std::wstring& folder, const std::wstring& font)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    BassSynth s;
    std::string error, detail;
    s.set_fonts({ font });
    if (!s.start(folder, error, detail, false)) { std::printf("NOT RUN: %s", error.c_str()); return 2; }
    if (!s.wait_settings_applied(15000)) { std::printf("hung while loading"); std::fflush(stdout); _exit(4); }
    float peak = 0;
    std::vector<float> b(960);
    int64_t t = BassSynth::clock_us() + 100000;
    for (int key = 36; key <= 84; key += 24) {
        const uint8_t on[3] = { 0x90, static_cast<uint8_t>(key), 110 };
        s.push(on, 3, static_cast<uint64_t>(BassSynth::clock_us()));
        Sleep(15);
        for (int i = 0; i < 20; ++i, t += 10000) {
            s.render_block(b.data(), 480, t);
            for (const float x : b) peak = std::fmax(peak, std::fabs(x));
        }
    }
    std::string report = s.stats().fontReport;
    while (!report.empty() && (report.back() == '\n' || report.back() == '\r')) report.pop_back();
    const unsigned long loaded = static_cast<unsigned long>(s.stats().fontsLoaded);
    s.set_fonts({});
    s.wait_settings_applied(15000);
    s.stop();
    std::printf("loaded %lu, peak %.4f, %s", loaded, peak, report.c_str());
    return loaded && peak < 0.0005f && report.find(": loaded") + 8 == report.size() ? 5 : 0;
}

#endif

struct Result { DWORD code; std::string said; };
Result run(const std::wstring& folder, const std::wstring& font, const std::wstring& log)
{
    Result r = { 98, "" };
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    const HANDLE out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    wchar_t me[MAX_PATH]; GetModuleFileNameW(nullptr, me, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(me) + L"\" --one \"" + folder + L"\" \"" + font + L"\"";
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = out; si.hStdError = out;
    PROCESS_INFORMATION p = {};
    if (!CreateProcessW(me, &line[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &p)) { CloseHandle(out); return r; }
    if (WaitForSingleObject(p.hProcess, 30000) != WAIT_OBJECT_0) { TerminateProcess(p.hProcess, 99); WaitForSingleObject(p.hProcess, 5000); }
    GetExitCodeProcess(p.hProcess, &r.code);
    CloseHandle(p.hThread); CloseHandle(p.hProcess); CloseHandle(out);
    std::ifstream f(log.c_str(), std::ios::binary);
    r.said.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return r;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc == 4 && !wcscmp(argv[1], L"--one")) return one(argv[2], argv[3]);
    if (argc < 2 || GetFileAttributesW((std::wstring(argv[1]) + L"\\bassmidi.dll").c_str()) == INVALID_FILE_ATTRIBUTES) { std::printf("NOT RUN: name the folder with bass.dll and bassmidi.dll\n"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"winsyn-fonts-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring font = dir + L"\\font.sf2", log = dir + L"\\log.txt";
    const std::vector<uint8_t> good = bsynth::make_test_soundfont();
    std::printf("soundfont of %zu bytes\n", good.size());

    const std::vector<Case> cases = damaged_fonts(good);
    int refusedGood = 0;
    int bad = 0, crashed = 0, silent = 0, notRun = 0;
    for (const Case& c : cases) {
        { std::ofstream f(font.c_str(), std::ios::binary | std::ios::trunc); f.write(reinterpret_cast<const char*>(c.bytes.data()), static_cast<std::streamsize>(c.bytes.size())); }
        const Result r = run(argv[1], font, log);
        const dsynth::Sf2ForBassmidi seen = dsynth::look_at_sf2(c.bytes.size(), [&](uint64_t a, void* to, size_t n) {
            if (a + n > c.bytes.size()) return false;
            memcpy(to, &c.bytes[static_cast<size_t>(a)], n);
            return true;
        });
        const bool sounds = r.code == 0 && r.said.find("peak 0.0000") == std::string::npos;
        if (seen.refuse && sounds) ++refusedGood;
        const bool wholeWrong = c.name == "whole" && (r.code != 0 || r.said.find("loaded 1") != 0);
        if (r.code == 2 || r.code == 98) ++notRun;
        else if (r.code == 5) ++silent;
        else if (r.code != 0) ++crashed;
        if ((r.code != 0 && r.code != 5) || (r.code == 5 && c.name.compare(0, 3, "cut") == 0) || wholeWrong) ++bad;   // changed preset numbers: silent is right
        if (r.code != 0 || wholeWrong || c.name[0] != 'b' || seen.refuse) std::printf("%s %s: check [%s], exit 0x%lX, %s\n", r.code || wholeWrong ? "FAIL" : "pass", c.name.c_str(), seen.refuse ? seen.what : seen.text.empty() ? "" : "short", r.code, r.said.c_str());
    }
    {   // a folder of that name
        const std::wstring folder = dir + L"\\folder.sf2";
        CreateDirectoryW(folder.c_str(), nullptr);
        const Result r = run(argv[1], folder, log);
        std::printf("%s a folder: exit 0x%lX, %s\n", r.code ? "FAIL" : "pass", r.code, r.said.c_str());
        if (r.code) ++bad;
        RemoveDirectoryW(folder.c_str());
    }
    DeleteFileW(font.c_str()); DeleteFileW(log.c_str()); RemoveDirectoryW(dir.c_str());
    std::printf("%zu files: %d ended badly, %d silent but called loaded, %d not run\n", cases.size() + 1, crashed, silent, notRun);
    std::printf("%d files are refused by the check though BASSMIDI plays them\n", refusedGood);
    if (notRun) return 2;
    return bad ? 1 : 0;
}
