// the synths' settings file (synth.ini) on Linux: one that cannot be read keeps the user's settings, one that is
// half written gives the lines it has, and a save that breaks off leaves the old file. `check`: bool ok, const char* what. Everything in `folder`,
// which must exist and be open to everybody (the check without the right to read runs as the user "nobody": root may read every file).
#pragma once

#include "synth_midi_output.h"

#include <csignal>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

template <class Check>
void ini_file_checks(const std::string& folder, Check check)
{
    using midibn::synths::IniFile;
    const std::string path = folder + "/synth.ini", temp = path + ".tmp";
    auto put = [](const std::string& where, const std::string& text) { std::ofstream(where, std::ios::binary) << text; };
    auto text_of = [](const std::string& where) { std::ifstream f(where, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); };
    const std::string mine = "bank=mine\nsonivox.volume=55\n";
    // 1. Something that is no file stands there.
    ::mkdir(path.c_str(), 0755);
    {
        IniFile f;
        check(!f.load(path), "a folder at its place: not read");
        f.set_int("window_x", 5);
        check(!f.save(path), "a folder at its place: the caller is told that nothing was saved");
        struct stat st;
        check(::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && ::access(temp.c_str(), F_OK) != 0, "a folder at its place: untouched, nothing left beside it");
    }
    ::rmdir(path.c_str());
    // 2. The user's file without the right to read it.
    {
        const bool root = ::geteuid() == 0;
        if (root && ::seteuid(65534) != 0) { check(false, "cannot become the user nobody"); return; }
        put(path, mine);
        ::chmod(path.c_str(), 0200);
        IniFile f;
        check(!f.load(path), "no right to read: not read");
        f.set_int("window_x", 5);
        const bool saved = f.save(path);
        ::chmod(path.c_str(), 0600);
        check(text_of(path) == mine, "no right to read: the user's settings are still in the file");
        check(!saved, "no right to read: the caller is told that nothing was saved");
        IniFile again;
        check(again.load(path), "readable again: read");
        again.set_int("window_x", 5);
        IniFile after;
        check(again.save(path) && after.load(path) && after.get("bank") == "mine" && after.get("window_x") == "5", "readable again: the change is added");
        ::unlink(path.c_str());
        if (root && ::seteuid(0) != 0) { check(false, "cannot become root again"); return; }
    }
    // 3. A file that ends in the middle of a line (the PC lost power): the whole lines count, and the next save keeps them.
    put(path, mine + "sonivox.limi");
    {
        IniFile f, after;
        check(f.load(path) && f.get("bank") == "mine" && f.get("sonivox.volume") == "55" && f.get("sonivox.limi").empty(), "half written: the whole lines are read");
        f.set_int("window_x", 5);
        check(f.save(path) && after.load(path) && after.get("bank") == "mine" && after.get("sonivox.volume") == "55" && after.get("window_x") == "5", "half written: the next save keeps them");
    }
    // 4. A half written new file left beside it by a save that broke off is never read and is replaced.
    put(path, mine);
    put(temp, "bank=oth");
    {
        IniFile f;
        check(f.load(path) && f.get("bank") == "mine", "a broken new file beside it: the old one is read");
        check(f.save(path) && ::access(temp.c_str(), F_OK) != 0, "a broken new file beside it: gone after the next save");
    }
    // 5. The save itself breaks off (as on a full disk): the old file stays whole.
    put(path, mine);
    {
        IniFile f;
        f.load(path);
        for (int i = 0; i < 500; ++i) f.set("sonivox.recent." + std::to_string(i), std::string(100, 'x'));
        struct rlimit was, small;
        ::getrlimit(RLIMIT_FSIZE, &was);
        small = was; small.rlim_cur = 8192;
        void (*old)(int) = std::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &small);
        const bool saved = f.save(path);
        ::setrlimit(RLIMIT_FSIZE, &was);
        std::signal(SIGXFSZ, old);
        check(!saved, "the disk is full in the middle: the caller is told");
        check(text_of(path) == mine && ::access(temp.c_str(), F_OK) != 0, "the disk is full in the middle: the old file is whole, nothing left beside it");
    }
    ::unlink(path.c_str());
}
