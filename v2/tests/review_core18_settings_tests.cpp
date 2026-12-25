// a settings file that exists but cannot be read at the start is never replaced by this run's standard values.
// Usage: review_core18_settings_tests <folder for its own settings file>   (the folder part is Windows only)
#include "midibn/app/channel_presets.h"
#include "midibn/app/settings_store.h"

#include <cstdio>
#include <memory>
#include <string>

#ifdef _WIN32
#include "settings_file.h"
#include <windows.h>
#include <sddl.h>
#endif

using namespace midibn::app;

namespace {
int g_checks = 0, g_failures = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

struct Disk {
    SettingsIo::ReadResult mode = SettingsIo::ReadResult::Failed;
    std::string content;
    bool fail_write = false;
    int writes = 0, reads = 0;
};

class FakeIo : public SettingsIo {
public:
    explicit FakeIo(Disk& disk) : disk_(disk) {}
    ReadResult read(std::string& bytes, std::string& detail) override
    {
        ++disk_.reads;
        if (disk_.mode == ReadResult::Failed) detail = "Windows error 32 while opening x";
        bytes = disk_.mode == ReadResult::Ok ? disk_.content : std::string();
        return disk_.mode;
    }
    bool write_atomic(const std::string& bytes, std::string& detail) override
    {
        if (disk_.fail_write) { detail = "Windows error 112 while writing x"; return false; }
        disk_.content = bytes;
        disk_.mode = ReadResult::Ok;
        ++disk_.writes;
        return true;
    }
private:
    Disk& disk_;
};

std::string preset(const std::string& name, int off)
{
    ChannelPreset p;
    p.name = name;
    p.sets_enabled = true;
    p.off_mask = static_cast<uint16_t>(off);
    return serialize_channel_preset(p);
}

RememberedSettings stored()
{
    RememberedSettings s;
    s.output_name = "My Synth";
    s.kdmapi = true;
    s.queue_age_limit = true;
    s.scale_percent = 150;
    s.speed_window_us = 1000000;
    s.timer_mode = 2;
    s.midi_in_names = { "Keys", "Pads" };
    s.channel_presets = { preset("One", 1), preset("Two", 2) };
    return s;
}

void fake_cases()
{
    {
        Disk disk;
        disk.content = serialize_settings(stored());
        const std::string original = disk.content;
        SettingsStore store(std::unique_ptr<SettingsIo>(new FakeIo(disk)));
        RememberedSettings now = store.load().settings;
        const std::string note = store.note().text;
        now.always_on_top = true;
        check(!store.save_if_changed(now) && disk.writes == 0 && disk.content == original, "still unreadable: the file is left alone");
        check(store.note().text == note, "still unreadable: the note stays as it was");
        const int reads = disk.reads;
        for (int i = 0; i < 5; ++i) store.save_if_changed(now);
        check(disk.reads == reads, "still unreadable: the same settings are not tried again and again");

        disk.mode = SettingsIo::ReadResult::Ok;
        now.scale_percent = 75;
        check(store.save_if_changed(now) && disk.writes == 1, "readable again: the next change is saved");
        RememberedSettings want = stored();
        want.always_on_top = true;
        want.scale_percent = 75;
        check(parse_settings(disk.content).settings == want, "readable again: both changes are in, everything else is the user's own");
        now.scale_percent = 100;   // the standard value, chosen: not the file's 150
        now.midi_in_names.push_back("Drums");
        now.channel_presets.push_back(preset("Two", 4));
        now.channel_presets.push_back(preset("Three", 8));
        check(store.save_if_changed(now) && disk.writes == 2, "later change: saved");
        want.scale_percent = 100;
        want.midi_in_names.push_back("Drums");
        want.channel_presets = { preset("One", 1), preset("Two", 4), preset("Three", 8) };
        check(parse_settings(disk.content).settings == want, "later change: the lists keep the user's entries, a preset of the same name is replaced");
        now.midi_in_names.clear();
        now.channel_presets.pop_back();
        now.apply_queue_limit = true;
        now.output_name = "Other";
        disk.fail_write = true;
        check(!store.save_if_changed(now), "a failed write");
        disk.fail_write = false;
        now.show_statistics = false;
        check(store.save_if_changed(now), "the write after it");
        want.midi_in_names.pop_back();
        want.channel_presets.pop_back();
        want.apply_queue_limit = true;
        want.queue_age_limit = false;
        want.output_name = "Other";
        want.kdmapi = false;
        want.show_statistics = false;
        check(parse_settings(disk.content).settings == want, "changes of a failed write are not lost; options that exclude each other go together");
        check(!store.save_if_changed(now) && disk.writes == 3, "nothing changed: nothing written");
    }
    {
        Disk disk;
        SettingsStore store(std::unique_ptr<SettingsIo>(new FakeIo(disk)));
        RememberedSettings now = store.load().settings;
        disk.mode = SettingsIo::ReadResult::Ok;
        disk.content = "format=2\nkdmapi=1\nfuture=1\n";
        now.always_on_top = true;
        check(!store.save_if_changed(now) && store.read_only() && disk.writes == 0, "a newer version's file, read late, is left alone");
        check(store.note().text.find("newer version") != std::string::npos, "a newer version's file: the usual note");
    }
    {
        Disk disk;
        SettingsStore store(std::unique_ptr<SettingsIo>(new FakeIo(disk)));
        RememberedSettings now = store.load().settings;
        disk.mode = SettingsIo::ReadResult::Missing;
        now.always_on_top = true;
        check(store.save_if_changed(now) && parse_settings(disk.content).settings == now, "the file is gone: this run's settings are written");
    }
    {   // as before: a missing file, and an empty one
        for (SettingsIo::ReadResult mode : { SettingsIo::ReadResult::Missing, SettingsIo::ReadResult::Ok }) {
            Disk disk;
            disk.mode = mode;
            SettingsStore store(std::unique_ptr<SettingsIo>(new FakeIo(disk)));
            RememberedSettings now = store.load().settings;
            check(store.note().empty() && !store.save_if_changed(now) && disk.writes == 0, "first start: nothing said, nothing written");
            now.kdmapi = true;
            check(store.save_if_changed(now) && disk.reads == 2 && parse_settings(disk.content).settings == now, "first start: a change is written at once");
        }
    }
}

#ifdef _WIN32
bool set_rights(const std::wstring& path, const wchar_t* text)
{
    PSECURITY_DESCRIPTOR rights = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &rights, nullptr)) return false;
    const bool ok = SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, rights) != 0;
    LocalFree(rights);
    return ok;
}

// Real files, in the folder given: one held open by another program, one without permission to read (it can still be replaced).
bool real_files(const std::wstring& folder)
{
    const std::wstring path = folder + L"\\review18-settings.ini";
    for (int without_permission = 0; without_permission < 2; ++without_permission) {
        const std::string what = without_permission ? "no permission to read: " : "held open: ";
        DeleteFileW(path.c_str());
        std::string detail;
        if (!midibn::win32::make_settings_io(path)->write_atomic(serialize_settings(stored()), detail)) return false;
        HANDLE held = INVALID_HANDLE_VALUE;
        if (without_permission) {
            if (!set_rights(path, L"D:P(D;;0x1;;;WD)(A;;FA;;;WD)")) return false;
        } else {
            held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (held == INVALID_HANDLE_VALUE) return false;
        }
        SettingsStore store(midibn::win32::make_settings_io(path));
        const SettingsLoad load = store.load();
        check(load.state == SettingsLoadState::Unreadable, what + "the file cannot be read");
        RememberedSettings now = load.settings;
        now.always_on_top = true;
        store.save_if_changed(now);
        if (without_permission) set_rights(path, L"D:P(A;;FA;;;WD)");
        else CloseHandle(held);
        check(parse_settings([&] { std::string b, d; midibn::win32::make_settings_io(path)->read(b, d); return b; }()).settings == stored(),
            what + "the user's file is as it was");
        now.show_processing = false;
        check(store.save_if_changed(now), what + "readable again: saved");
        RememberedSettings want = stored();
        want.always_on_top = true;
        want.show_processing = false;
        check(SettingsStore(midibn::win32::make_settings_io(path)).load().settings == want, what + "the user's settings and both changes are in the file");
        DeleteFileW(path.c_str());
    }
    return true;
}
#endif
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: NOT RUN, no folder given\n"); return 2; }
    fake_cases();
#ifdef _WIN32
    const std::string folder = argv[1];
    const std::wstring wide(folder.begin(), folder.end());   // an ordinary test folder's name
    if (GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES || !real_files(wide)) { std::printf("ERROR: NOT RUN, the test files could not be set up\n"); return 2; }
#endif
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
