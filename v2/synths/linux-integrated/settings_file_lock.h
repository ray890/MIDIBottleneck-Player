// One program at a time reads, changes and replaces a settings file (the Linux half of
// win-integrated/settings_file_lock.h). flock() on the folder that holds the file: no extra file, and the system frees it when a
// program ends. Not counted per thread: never take it twice, one inside the other.
#pragma once

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>

namespace midibn {
namespace synths {

class SettingsFileLock {
public:
    explicit SettingsFileLock(const std::string& path)
    {
        const size_t slash = path.find_last_of('/');
        const std::string folder = slash == std::string::npos ? std::string(".") : slash == 0 ? std::string("/") : path.substr(0, slash);
        fd_ = ::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd_ < 0) return;   // no folder yet: nobody else has a file there
        // Asked for often: every 5 ms, a program that saves again and again took the lock back each time before this one looked.
        const long long last = last_end_ms().load();
        const long long until = last > 0 ? last : now_ms() + (last < 0 ? 100 : 2000);
        do { if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) return; ::usleep(200); } while (now_ms() < until);
        missed() = true;   // the other program hangs, or its disk does
        static bool told = false;
        if (last > 0 && !told) {
            told = true;
            std::fprintf(stderr, "MIDIBottleneck Player: the settings changed last were not saved: another program kept their folder locked (%s).\n", folder.c_str());
        }
    }
    ~SettingsFileLock() { if (fd_ >= 0) ::close(fd_); missed() = false; }
    // this thread did not get the lock: another program is in the middle of its save. IniFile::save then writes nothing
    // and says so, and the change goes into the file with the next save. (Writing all the same took the other program's new file away,
    // so that its save failed; with a name of its own, one of the two changes was lost without a word.)
    static bool& missed() { static thread_local bool m = false; return m; }
    // a change refused while the program closes had one more try of 2 s, and was lost when the other program needed longer.
    // While the window closes a save waits 0.1 s only, so the window goes at once (what is refused then is kept for the last saves);
    // once it is gone, last_saves() lets all the last saves together wait up to 10 s, and one that still cannot be made is told on stderr.
    static void window_closing(bool closing) { if (last_end_ms().load() <= 0) last_end_ms().store(closing ? -1 : 0); }
    static void last_saves() { if (last_end_ms().load() <= 0) last_end_ms().store(now_ms() + 10000); }
    SettingsFileLock(const SettingsFileLock&) = delete;
    SettingsFileLock& operator=(const SettingsFileLock&) = delete;

private:
    static std::atomic<long long>& last_end_ms() { static std::atomic<long long> t{0}; return t; }   // 0 = in use, -1 = the window is closing, else the end of the last saves
    static long long now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    int fd_ = -1;
};

} // namespace synths
} // namespace midibn
