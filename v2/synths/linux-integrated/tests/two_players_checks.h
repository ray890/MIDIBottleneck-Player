// two Players open at the same time and one synth.ini, with two real programs (the Linux half of v2/tests/review_core24_two_players_tests.cpp;
// the merge's own rules are checked there). Each changes only its own setting, as fast as it can, and goes on holding what it loaded of the other's.
// `check`: bool ok, const char* what. Everything in `folder`, which must exist. Call it before the program starts threads (it forks).
#pragma once

#include "midibn/synth_settings_merge.h"
#include "settings_file_lock.h"
#include "synth_midi_output.h"

#include <cstdio>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

inline int two_players_one(const std::string& path, bool first, bool repaired, int go, int rounds)
{
    using midibn::synths::IniFile;
    IniFile file;
    file.load(path);
    const std::string mine = first ? "sonivox.volume" : "sonivox.voices", other = first ? "sonivox.voices" : "sonivox.volume";
    midibn::synths::SynthSettingsKeeper<IniFile> kept;
    kept.read(file);
    kept.loaded(file);
    const std::string other_value = file.get(other);
    char c;
    if (::read(go, &c, 1) != 0) return 250;   // the other end is closed: go
    int failed = 0;
    for (int i = 1; i <= rounds; ++i) {
        std::unique_ptr<midibn::synths::SettingsFileLock> lock(repaired ? new midibn::synths::SettingsFileLock(path) : nullptr);
        IniFile disk;
        disk.load(path);
        IniFile now = disk;
        now.set_int(mine, i);
        now.set(other, other_value);
        if (!repaired) { if (!now.save(path)) ++failed; }   // as it was: everything this run holds
        else if (kept.merged(disk, now).save(path)) kept.written(now);
        else ++failed;
    }
    return failed > 200 ? 200 : failed;
}

template <class Check>
void two_players_checks(const std::string& folder, Check check)
{
    using midibn::synths::IniFile;
    const std::string path = folder + "/synth.ini";
    const int rounds = 150;
    for (const bool repaired : { false, true }) {
        IniFile begin;
        begin.set("sonivox.volume", "77");
        begin.set("sonivox.voices", "256");
        int go[2];
        if (!begin.save(path) || ::pipe(go) != 0) { check(false, "the test could not begin"); return; }
        pid_t child[2];
        std::fflush(stdout);
        for (int i = 0; i < 2; ++i) {
            child[i] = ::fork();
            if (child[i] < 0) { check(false, "no second program"); ::close(go[0]); ::close(go[1]); return; }   // the first one ends by itself
            if (child[i] == 0) { ::close(go[1]); ::_exit(two_players_one(path, i == 0, repaired, go[0], rounds)); }
        }
        ::close(go[0]);
        ::usleep(200000);
        ::close(go[1]);
        int failed[2] = { -1, -1 };
        for (int i = 0; i < 2; ++i) { int st = 0; if (::waitpid(child[i], &st, 0) == child[i] && WIFEXITED(st)) failed[i] = WEXITSTATUS(st); }
        IniFile f;
        f.load(path);
        const bool both = f.get("sonivox.volume") == std::to_string(rounds) && f.get("sonivox.voices") == std::to_string(rounds);
        std::printf("  two Players, %s: volume %s, voices %s (each was set to %d last); saves that failed: %d and %d\n", repaired ? "now" : "as it was", f.get("sonivox.volume").c_str(), f.get("sonivox.voices").c_str(), rounds, failed[0], failed[1]);
        if (!repaired) check(!both, "two Players, as it was: the control lost nothing, so this test sees nothing");
        else { check(failed[0] == 0 && failed[1] == 0, "two Players: every save worked"); check(both, "two Players: each one's last change is in the file"); }
    }
    // one program is in the middle of its save for longer than the other one waits (a disk that stands still)
    int ready[2];
    if (::pipe(ready) != 0) { check(false, "the test could not begin"); return; }
    std::fflush(stdout);
    const pid_t slow = ::fork();
    if (slow < 0) { check(false, "no second program"); return; }
    if (slow == 0) {
        const midibn::synths::SettingsFileLock lock(path);
        const std::string temp = path + ".tmp";
        std::FILE* f = std::fopen(temp.c_str(), "w");
        const bool wrote = f && std::fputs("sonivox.volume=5\n", f) >= 0 && std::fclose(f) == 0 && ::write(ready[1], "r", 1) == 1;
        ::usleep(3000000);
        ::_exit(wrote && std::rename(temp.c_str(), path.c_str()) == 0 ? 0 : 1);
    }
    char r = 0;
    ::close(ready[1]);
    const bool began = ::read(ready[0], &r, 1) == 1;
    ::close(ready[0]);
    { const midibn::synths::SettingsFileLock lock(path); IniFile f; f.set("sonivox.volume", "6"); check(began && !f.save(path), "two Players, one stands still in its save: the other one is told that nothing was saved"); }
    int st = 0;
    check(::waitpid(slow, &st, 0) == slow && WIFEXITED(st) && WEXITSTATUS(st) == 0, "two Players, one stands still in its save: its own save works");
    { IniFile f; f.load(path); check(f.get("sonivox.volume") == "5", "two Players, one stands still in its save: the file is whole"); }
    { const midibn::synths::SettingsFileLock lock(path); IniFile f; f.set("sonivox.volume", "6"); check(f.save(path), "two Players, one stands still in its save: the next save works"); }
    ::unlink(path.c_str());
}
