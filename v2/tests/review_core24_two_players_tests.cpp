// two Players open at the same time and their two settings files, with real second processes.
// Usage: review_core24_two_players_tests <folder for its own files>   (Windows; it starts itself as the second program)
#include "midibn/app/settings_store.h"
#include "midibn/synth_settings_merge.h"
#include "settings_file.h"
#include "settings_file_lock.h"
#include "synth_midi_output.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace midibn;
using synths::IniFile;

namespace {

const int kRounds = 150;

std::wstring wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

// One Player: changes only its own option, kRounds times, as fast as it can. Returns how many of its saves failed.
int player_settings(const std::wstring& path, bool first)
{
    app::SettingsStore store(win32::make_settings_io(path));
    app::RememberedSettings s = store.load().settings;
    int failed = 0;
    for (int i = 1; i <= kRounds; ++i) {
        if (first) s.speed_window_us = 100000 + i * 1000; else s.output_paced_allowance_us = i * 100;
        if (!store.save_if_changed(s)) ++failed;
    }
    return failed;
}

int player_synth(const std::wstring& path, bool first)
{
    IniFile file;
    file.load(path);
    const std::string mine = first ? "sonivox.volume" : "sonivox.voices", other = first ? "sonivox.voices" : "sonivox.volume";
    synths::SynthSettingsKeeper<IniFile> kept;
    kept.read(file);
    kept.loaded(file);
    const std::string other_value = file.get(other);   // this run's synth keeps what it loaded, as a real one does
    int failed = 0;
    for (int i = 1; i <= kRounds; ++i) {
        const synths::SettingsFileLock lock(path);
        IniFile disk;
        disk.load(path);
        IniFile now = disk;
        now.set_int(mine, i);
        now.set(other, other_value);
#ifdef MIDIBN_REVIEW24_UNREPAIRED   // as it was: everything this run holds
        if (!now.save(path)) ++failed;
#else
        if (kept.merged(disk, now).save(path)) kept.written(now); else ++failed;
#endif
    }
    return failed;
}

struct Child { HANDLE process = nullptr; };

bool start(const std::string& exe, const std::string& kind, const std::string& folder, const std::string& which, Child& c)
{
    std::string line = "\"" + exe + "\" " + kind + " \"" + folder + "\" " + which;
    STARTUPINFOA si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(nullptr, &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    c.process = pi.hProcess;
    return true;
}

int finish(Child& c)
{
    DWORD code = 999;
    if (WaitForSingleObject(c.process, 120000) != WAIT_OBJECT_0) TerminateProcess(c.process, 998);
    WaitForSingleObject(c.process, 5000);
    GetExitCodeProcess(c.process, &code);
    CloseHandle(c.process);
    return static_cast<int>(code);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 4) {
        const std::string kind = argv[1];
        const bool first = std::string(argv[3]) == "1";
        const std::wstring folder = wide(argv[2]);
        HANDLE go = OpenEventA(SYNCHRONIZE, FALSE, "midibn-review24-go");
        if (!go || WaitForSingleObject(go, 20000) != WAIT_OBJECT_0) return 997;
        const int failed = kind == "settings" ? player_settings(folder + L"\\review24-settings.ini", first) : player_synth(folder + L"\\review24-synth.ini", first);
        return failed > 900 ? 900 : failed;
    }
    if (argc != 2) { std::printf("ERROR: NOT RUN, no folder given\n"); return 2; }
    const std::string folder = argv[1];
    int checks = 0, failures = 0;
    auto check = [&](bool ok, const std::string& what) { ++checks; if (!ok) { ++failures; std::printf("FAIL %s\n", what.c_str()); } };

    const std::wstring settings = wide(folder) + L"\\review24-settings.ini", synth = wide(folder) + L"\\review24-synth.ini";
    DeleteFileW(settings.c_str());
    DeleteFileW(synth.c_str());
    {
        IniFile begin;
        begin.set("sonivox.volume", "77");
        begin.set("sonivox.voices", "256");
        if (!begin.save(synth)) { std::printf("ERROR: NOT RUN, cannot write into the folder\n"); return 2; }
        app::SettingsStore store(win32::make_settings_io(settings));
        app::RememberedSettings s = store.load().settings;
        s.borderless = !s.borderless;
        if (!store.save_if_changed(s)) { std::printf("ERROR: NOT RUN, cannot write the settings file\n"); return 2; }
    }
    for (const std::string kind : { "settings", "synth" }) {
        HANDLE go = CreateEventA(nullptr, TRUE, FALSE, "midibn-review24-go");
        Child a, b;
        if (!go || !start(argv[0], kind, folder, "1", a) || !start(argv[0], kind, folder, "2", b)) { std::printf("ERROR: NOT RUN, no second program\n"); return 2; }
        Sleep(400);
        SetEvent(go);
        const int fa = finish(a), fb = finish(b);
        CloseHandle(go);
        check(fa == 0 && fb == 0, kind + ": every save of both programs worked (" + std::to_string(fa) + " and " + std::to_string(fb) + " of " + std::to_string(kRounds) + " did not)");
    }
    {
        app::SettingsStore store(win32::make_settings_io(settings));
        const app::RememberedSettings s = store.load().settings;
        check(s.speed_window_us == 100000 + kRounds * 1000, "settings: the first program's last change is in the file (" + std::to_string(s.speed_window_us) + ")");
        check(s.output_paced_allowance_us == kRounds * 100, "settings: the second program's last change is in the file (" + std::to_string(s.output_paced_allowance_us) + ")");
        IniFile f;
        f.load(synth);
        check(f.get("sonivox.volume") == std::to_string(kRounds), "synth: the first program's last change is in the file (" + f.get("sonivox.volume") + ")");
        check(f.get("sonivox.voices") == std::to_string(kRounds), "synth: the second program's last change is in the file (" + f.get("sonivox.voices") + ")");
    }

    // The rules of the merge, one by one. `start` = the file at the start, `mine0` = with this run's values, then the file and this run's values now.
    typedef std::vector<std::pair<std::string, std::string>> Items;
    auto make = [](const Items& items) { IniFile f; for (const auto& kv : items) f.set(kv.first, kv.second); return f; };
    auto run = [&](const Items& file0, const Items& mine0, const Items& disk, const Items& now) {
        synths::SynthSettingsKeeper<IniFile> k;
        k.read(make(file0));
        k.loaded(make(mine0));
        return k.merged(make(disk), make(now));
    };
    IniFile r = run({ { "v", "1" } }, { { "v", "1" }, { "n", "0" } }, { { "v", "1" } }, { { "v", "2" }, { "n", "0" } });
    check(r.get("v") == "2" && r.get("n") == "0", "alone: written whole, new keys too");
    r = run({ { "x.old", "1" } }, { { "x.new", "1" } }, { { "x.old", "1" } }, { { "x.new", "1" } });
    check(!r.has("x.old") && r.get("x.new") == "1", "alone: a dropped old key goes away");
    r = run({ { "rev", "1" } }, { { "rev", "0" }, { "marker", "1" } }, { { "rev", "1" } }, { { "rev", "0" }, { "marker", "1" } });
    check(r.get("rev") == "0" && r.get("marker") == "1", "alone: a value moved to a new default once stays moved");
    r = run({ { "v", "1" } }, { { "v", "1" } }, {}, { { "v", "1" } });
    check(r.get("v") == "1", "file emptied or gone: written whole");
    r = run({ { "v", "1" } }, { { "v", "1" } }, { { "v", "5" } }, { { "v", "1" } });
    check(r.get("v") == "5", "changed by the other only: the other's stays");
    r = run({ { "v", "1" } }, { { "v", "1" } }, { { "v", "5" } }, { { "v", "2" } });
    check(r.get("v") == "2", "changed by both: the last one stands");
    r = run({ { "s.bank_mode", "2" }, { "s.bank_path", "P" } }, { { "s.bank_mode", "2" }, { "s.bank_path", "P" } }, { { "s.bank_mode", "0" }, { "s.bank_path", "P" } }, { { "s.bank_mode", "2" }, { "s.bank_path", "Q" } });
    check(r.get("s.bank_mode") == "2" && r.get("s.bank_path") == "Q", "sound bank: its kind and its file stay together");
    r = run({ { "s.recent.0", "a" } }, { { "s.recent.0", "a" } }, { { "s.recent.0", "b" }, { "s.recent.1", "a" } }, { { "s.recent.0", "a" }, { "v", "1" } });
    check(r.get("s.recent.0") == "b" && r.get("s.recent.1") == "a", "recent list: the other's stays when this run opened nothing");
    r = run({ { "s.recent.0", "a" } }, { { "s.recent.0", "a" } }, { { "s.recent.0", "b" }, { "s.recent.1", "a" } }, { { "s.recent.0", "c" }, { "s.recent.1", "a" } });
    check(r.get("s.recent.0") == "c" && r.get("s.recent.1") == "a" && r.get("s.recent.2") == "b" && !r.has("s.recent.3"), "recent list: files opened in both are all there");
    r = run({ { "b.font.count", "2" }, { "b.font.0.path", "p" }, { "b.font.1.path", "q" } }, { { "b.font.count", "2" }, { "b.font.0.path", "p" }, { "b.font.1.path", "q" } },
            { { "b.font.count", "1" }, { "b.font.0.path", "q" } }, { { "b.font.count", "2" }, { "b.font.0.path", "p" }, { "b.font.1.path", "q" } });
    check(r.get("b.font.count") == "1" && r.get("b.font.0.path") == "q" && !r.has("b.font.1.path"), "soundfonts: a list the other shortened stays short");
    {   // the second save: a value left to the other must not be taken back
        synths::SynthSettingsKeeper<IniFile> k;
        const IniFile start_file = make({ { "v", "1" }, { "w", "1" } });
        k.read(start_file);
        k.loaded(start_file);
        const IniFile now = make({ { "v", "1" }, { "w", "2" } });
        const IniFile out = k.merged(make({ { "v", "5" }, { "w", "1" } }), now);
        k.written(now);
        const IniFile out2 = k.merged(out, make({ { "v", "1" }, { "w", "3" } }));
        const IniFile out3 = k.merged(out, make({ { "v", "9" }, { "w", "3" } }));
        check(out.get("v") == "5" && out2.get("v") == "5" && out2.get("w") == "3", "second save: the other's value still stays");
        check(out3.get("v") == "9", "second save: changed here afterwards, it is written");
    }
    LARGE_INTEGER f, t0, t1;   // information only
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 50; ++i) { IniFile x; x.load(synth); x.set_int("sonivox.volume", i); x.save(synth); }
    QueryPerformanceCounter(&t1);
    std::printf("one save of synth.ini here: %.2f ms\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart / 50);
    DeleteFileW(settings.c_str());
    DeleteFileW(synth.c_str());
    std::printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "PASSED", checks, failures);
    return failures ? 1 : 0;
}
