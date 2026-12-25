// two Players and other programs changing the settings file while this one runs; the drawing rate's cap after the screen's
// rate changed.   Usage: review_core21_tests <folder for its own settings file>   (the folder part is Windows only)
#include "midibn/app/channel_presets.h"
#include "midibn/app/display_adapter.h"
#include "midibn/app/settings_store.h"

#include <cstdio>
#include <functional>
#include <memory>
#include <string>

#ifdef _WIN32
#include "settings_file.h"
#include <windows.h>
#endif

using namespace midibn::app;

namespace {
int g_checks = 0, g_failures = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

typedef SettingsIo::ReadResult Read;
struct Disk {
    Read mode = Read::Ok;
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
        if (disk_.mode == Read::Failed) detail = "Windows error 32 while opening x";
        bytes = disk_.mode == Read::Ok ? disk_.content : std::string();
        return disk_.mode;
    }
    bool write_atomic(const std::string& bytes, std::string& detail) override
    {
        if (disk_.fail_write) { detail = "Windows error 112 while writing x"; return false; }
        disk_.content = bytes;
        disk_.mode = Read::Ok;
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
    s.scale_percent = 150;
    s.midi_in_names = { "Keys", "Pads" };
    s.channel_presets = { preset("One", 1), preset("Two", 2) };
    return s;
}

struct Player {
    SettingsStore store;
    RememberedSettings now;
    explicit Player(std::unique_ptr<SettingsIo> io) : store(std::move(io)) { now = store.load().settings; }
    explicit Player(Disk& disk) : Player(std::unique_ptr<SettingsIo>(new FakeIo(disk))) {}
    bool save() { return store.save_if_changed(now); }
};
RememberedSettings on(const Disk& disk) { return parse_settings(disk.content).settings; }

void two_players(Player& a, Player& b, const std::string& what, const std::function<RememberedSettings()>& file)
{
    RememberedSettings want = file();
    b.now.always_on_top = true;
    b.now.channel_presets.push_back(preset("Second", 4));
    check(b.save(), what + "the second Player saves");
    a.now.scale_percent = 75;
    a.now.channel_presets.erase(a.now.channel_presets.begin());
    check(a.save(), what + "the first Player saves after it");
    want.always_on_top = true;
    want.scale_percent = 75;
    want.channel_presets = { preset("Two", 2), preset("Second", 4) };
    check(file() == want, what + "both Players' changes are in the file");
    b.now.scale_percent = 200;   // the last choice of the same option wins
    check(b.save(), what + "the second Player saves again");
    want.scale_percent = 200;
    check(file() == want, what + "the last choice of the same option holds");
}

void settings_cases()
{
    {
        Disk disk;
        disk.content = serialize_settings(stored());
        Player a(disk), b(disk);
        two_players(a, b, "two Players: ", [&] { return on(disk); });
    }
    {   // first start of both: no file yet
        Disk disk;
        disk.mode = Read::Missing;
        Player a(disk), b(disk);
        b.now.kdmapi = true;
        b.save();
        a.now.scale_percent = 125;
        a.save();
        RememberedSettings want;
        want.kdmapi = true;
        want.scale_percent = 125;
        check(on(disk) == want, "two Players, no file at first: both changes are in it");
    }
    {   // a newer version saved meanwhile
        Disk disk;
        disk.content = serialize_settings(stored());
        Player a(disk);
        const std::string newer = "format=2\nkdmapi=1\nfuture=1\n";
        disk.content = newer;
        a.now.always_on_top = true;
        check(!a.save() && disk.content == newer && a.store.read_only(), "a newer version's file, written since the start, is left alone");
        check(a.store.note().text.find("newer version") != std::string::npos, "a newer version's file: the usual note");
    }
    for (const char* since : { "", " \r\n", "\xEF\xBB\xBF\r\n", "format=1\nscale_pe", "gone", "zeros" }) {   // emptied, cut off, removed, zeros after a power cut
        Disk disk;
        disk.content = serialize_settings(stored());
        Player a(disk);
        const std::string name = since;
        disk.content = name == "zeros" ? std::string(300, '\0') : name == "gone" ? std::string() : name;
        if (name == "gone") disk.mode = Read::Missing;
        a.now.always_on_top = true;
        check(a.save() && on(disk) == a.now, "a file spoilt since the start (" + name + ") is written whole from what this run knows");
    }
    {   // there, but not readable when an option changes
        Disk disk;
        disk.content = serialize_settings(stored());
        const std::string original = disk.content;
        Player a(disk);
        disk.mode = Read::Failed;
        a.now.always_on_top = true;
        check(!a.save() && disk.content == original && disk.writes == 0, "not readable at the change: left alone");
        check(a.store.note().detail.find("Windows error 32") != std::string::npos, "not readable at the change: said, with the reason");
        const int reads = disk.reads;
        for (int i = 0; i < 5; ++i) a.save();
        check(disk.reads == reads, "not readable at the change: not tried again on every refresh");
        disk.mode = Read::Ok;
        a.now.kdmapi = true;
        check(a.save() && on(disk) == a.now, "readable again: the next change saves both");
    }
    {   // a full disk, then the option put back
        Disk disk;
        disk.content = serialize_settings(stored());
        Player a(disk);
        disk.fail_write = true;
        a.now.scale_percent = 50;
        check(!a.save() && on(disk) == stored(), "full disk: the old file stays");
        for (int i = 0; i < 5; ++i) a.save();
        check(disk.reads == 2, "full disk: not tried again on every refresh");
        disk.fail_write = false;
        a.now = stored();
        check(a.save() && on(disk) == stored(), "full disk, option put back: saving works again and says so");
        check(!a.save() && disk.writes == 1, "nothing changed: nothing written");
    }
    {   // one Player alone, and a damaged file from the start: as before
        Disk disk;
        disk.content = "format=1\nkdmapi=1\nscale_percent=77\n";
        Player a(disk);
        a.now.always_on_top = true;
        check(a.save() && on(disk) == a.now, "a file damaged from the start: rewritten with the next change");
    }
}

// Updates a second at the 60-a-second rung on a `to` Hz screen, for a screen that ran at `from` Hz when the live updates began.
int updates_after_change(double from, double to, int reported)
{
    DisplayAdapter a;
    DisplayAdapterOptions o;
    o.ticks_per_second = 1000000000;
    o.processors = 12;
    o.budget_permille = 100;
    a.configure(o);
    a.set_screen_rate(static_cast<int>(from + 0.5));
    double t = 1000;
    a.begin_run(1000);
    for (int i = 0; i < 300; ++i, t += 1e9 / from) if (a.frame(static_cast<int64_t>(t))) a.end_update(static_cast<int64_t>(t), 0);
    a.set_screen_rate(reported);
    int updates = 0, frames = 0;
    for (int i = 0; i < 4000; ++i, t += 1e9 / to) {
        const bool run = a.frame(static_cast<int64_t>(t));
        if (a.tier() == 2) { ++frames; if (run) ++updates; }
        // drawing dear enough to go down to the 60-a-second rung and no further: 1.4 ms an update
        if (run) { a.add_cost(DisplayCost::Update, 1400000); a.end_update(static_cast<int64_t>(t), 0); } else a.idle(static_cast<int64_t>(t), 0);
    }
    return frames > 100 ? static_cast<int>(updates * to / frames + 0.5) : -1;
}

void pacing_cases()
{
    const int same = updates_after_change(120, 120, 120);
    check(same >= 58 && same <= 63, "120 Hz screen from the start: about 60 updates a second at the 60 rung, got " + std::to_string(same));
    const int up = updates_after_change(59.94, 120, 120);
    check(up >= 58 && up <= 63, "a 60 Hz screen that went to 120 Hz: about 60 updates a second at the 60 rung, got " + std::to_string(up));
    const int up144 = updates_after_change(59.94, 144, 144);
    check(up144 >= 58 && up144 <= 63, "a 60 Hz screen that went to 144 Hz: about 60 updates a second at the 60 rung, got " + std::to_string(up144));
}

#ifdef _WIN32
bool real_files(const std::wstring& folder)
{
    const std::wstring path = folder + L"\\review21-settings.ini";
    DeleteFileW(path.c_str());
    std::string detail;
    if (!midibn::win32::make_settings_io(path)->write_atomic(serialize_settings(stored()), detail)) return false;
    auto file = [&] { std::string b, d; midibn::win32::make_settings_io(path)->read(b, d); return parse_settings(b).settings; };
    Player a(midibn::win32::make_settings_io(path)), b(midibn::win32::make_settings_io(path));
    two_players(a, b, "real file, two Players: ", file);
    const RememberedSettings before = file();
    HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (held == INVALID_HANDLE_VALUE) return false;
    a.now.show_processing = !a.now.show_processing;
    const bool saved = a.save();
    CloseHandle(held);
    check(!saved && file() == before, "real file held open: left alone");
    a.now.kdmapi = !a.now.kdmapi;
    RememberedSettings want = before;
    want.show_processing = a.now.show_processing;
    want.kdmapi = a.now.kdmapi;
    check(a.save() && file() == want, "real file free again: both changes are in it, and the other Player's");
    DeleteFileW(path.c_str());
    return true;
}
#endif
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: NOT RUN, no folder given\n"); return 2; }
    settings_cases();
    pacing_cases();
#ifdef _WIN32
    const std::string folder = argv[1];
    const std::wstring wide(folder.begin(), folder.end());   // an ordinary test folder's name
    if (GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES || !real_files(wide)) { std::printf("ERROR: NOT RUN, the test files could not be set up\n"); return 2; }
#endif
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
