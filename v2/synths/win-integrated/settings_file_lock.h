// One program at a time reads, changes and replaces a settings file. Two Players closed together ("Close all windows",
// signing out) saved at the same moment: both wrote the same temporary file, so one save failed, or one undid the other's change.
// A named mutex: nothing on the disk, and Windows frees it when a program ends. Taken again by the same thread it just counts.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace midibn {
namespace synths {

class SettingsFileLock {
public:
    explicit SettingsFileLock(const std::wstring& path)
    {
        uint64_t hash = 1469598103934665603ull;   // FNV-1a of the path, small and capital letters alike
        for (wchar_t c : path) {
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + 32);
            hash = (hash ^ static_cast<uint16_t>(c)) * 1099511628211ull;
        }
        char name[64];
        std::snprintf(name, sizeof name, "MIDIBottleneck settings file %08lx%08lx", static_cast<unsigned long>(hash >> 32), static_cast<unsigned long>(hash & 0xFFFFFFFFu));
        mutex_ = CreateMutexA(nullptr, FALSE, name);   // the A form: also on Windows 98
        if (!mutex_) return;
        // The other program needs a few milliseconds. After 2 seconds (it hangs, or its disk does) this one goes on as before the lock existed.
        const DWORD got = WaitForSingleObject(mutex_, 2000);
        held_ = got == WAIT_OBJECT_0 || got == WAIT_ABANDONED;
    }
    ~SettingsFileLock()
    {
        if (held_) ReleaseMutex(mutex_);
        if (mutex_) CloseHandle(mutex_);
    }
    SettingsFileLock(const SettingsFileLock&) = delete;
    SettingsFileLock& operator=(const SettingsFileLock&) = delete;

private:
    HANDLE mutex_ = nullptr;
    bool held_ = false;
};

} // namespace synths
} // namespace midibn
