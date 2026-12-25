// (12-23): settings kept at closing, and figures that must be true.
//  1. A settings file that could not be written (a virus scanner held it) is tried once more when the Player closes.
//  2. Windows: a save goes through when another program holds the settings file, or the new one, for a moment only.
//  3. Pause, going on and a move in the song do not flash "dropped" when nothing new was dropped.
//  4. Two outputs with the same name: reading the list again keeps the second one selected.
//  5. The tip of the rate figure names the time it is really measured over.
// Usage: review_appcore_tests <folder it may write small files in>. Exit 0 = passed, 1 = failed, 2 = could not run.
#include "midibn/app/effective_speed.h"
#include "midibn/app/player_controller.h"
#include "midibn/app/settings_store.h"
#include "midibn/app/statistics_tips.h"
#include "settings_file.h"
#include "midibn/format/display_format.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;

namespace {
int g_checks = 0, g_failures = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
void need(bool ok, const std::string& text)   // the scene itself: without it the part has shown nothing
{
    if (!ok) { std::printf("ERROR NOT RUN: %s\n", text.c_str()); std::exit(2); }
}

// ---- 1
struct Disk { std::string content; bool fail = false; int writes = 0, tries = 0; };
class FakeIo : public app::SettingsIo {
public:
    explicit FakeIo(Disk& d) : d_(d) {}
    ReadResult read(std::string& bytes, std::string&) override { bytes = d_.content; return d_.content.empty() ? ReadResult::Missing : ReadResult::Ok; }
    bool write_atomic(const std::string& bytes, std::string& detail) override
    {
        ++d_.tries;
        if (d_.fail) { detail = "Windows error 5"; return false; }
        d_.content = bytes;
        ++d_.writes;
        return true;
    }
private:
    Disk& d_;
};

void save_at_closing()
{
    Disk disk;
    {
        app::SettingsStore store(std::unique_ptr<app::SettingsIo>(new FakeIo(disk)));
        app::RememberedSettings now = store.load().settings;
        disk.fail = true;
        now.always_on_top = true;
        check(!store.save_if_changed(now), "1 the refused save is reported as not saved");
        check(!store.save_if_changed(now) && disk.tries == 1, "1 not tried again at every refresh");
        disk.fail = false;
    }
    check(app::parse_settings(disk.content).settings.always_on_top, "1 the option is in the file after closing");
    const int writes = disk.writes;
    {
        app::SettingsStore store(std::unique_ptr<app::SettingsIo>(new FakeIo(disk)));
        app::RememberedSettings now = store.load().settings;
        store.save_if_changed(now);
    }
    check(disk.writes == writes, "1 nothing is written at closing when nothing was refused");
    disk.content = "format=2\nalways_on_top=0\n";
    {
        app::SettingsStore store(std::unique_ptr<app::SettingsIo>(new FakeIo(disk)));
        app::RememberedSettings now = store.load().settings;
        now.always_on_top = true;
        store.save_if_changed(now);
    }
    check(disk.content == "format=2\nalways_on_top=0\n", "1 a newer version's file stays as it is at closing too");
}

// ---- 2
void held_for_a_moment(const std::wstring& folder, bool theNewFile)
{
    const std::wstring path = folder + L"\\appcore-settings.ini", held = theNewFile ? path + L".tmp" : path;
    const std::string name = theNewFile ? "2 the new file held for 40 ms: " : "2 the settings file held for 40 ms: ";
    DeleteFileW(path.c_str());
    std::unique_ptr<app::SettingsIo> io = win32::make_settings_io(path);
    std::string detail;
    need(io->write_atomic("format=1\n", detail), "the first write failed: " + detail);
    // read sharing only, as a scanner opens a file: it can be read, not replaced
    HANDLE scanner = CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(scanner != INVALID_HANDLE_VALUE, "the file could not be held");
    std::thread release([scanner] { Sleep(40); CloseHandle(scanner); });
    const bool ok = io->write_atomic("format=1\nalways_on_top=1\n", detail);
    release.join();
    check(ok, name + "saved " + detail);
    std::string bytes;
    io->read(bytes, detail);
    check(bytes == "format=1\nalways_on_top=1\n", name + "the file holds the new text");
    // held for good: refused, the old file whole
    scanner = CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(scanner != INVALID_HANDLE_VALUE, "the file could not be held again");
    detail.clear();
    check(!io->write_atomic("format=1\n", detail) && !detail.empty(), name + "held for good: refused with a reason");
    CloseHandle(scanner);
    io->read(bytes, detail);
    check(bytes == "format=1\nalways_on_top=1\n", name + "held for good: the old file is whole");
    DeleteFileW(path.c_str());
    DeleteFileW((path + L".tmp").c_str());
}

// ---- 3, 4
class Quiet : public platform::NullMidiOutput {   // a named device that takes everything
public:
    platform::OutputStatus open(uint32_t) override { return platform::OutputStatus::success(); }
    platform::OutputStatus send_short(uint32_t) override { return platform::OutputStatus::success(); }
};

bool write_song(const std::wstring& path)   // 40 chords of 10 notes, one every quarter of a second
{
    std::string t;
    for (int c = 0; c < 40; ++c) {
        for (int n = 0; n < 10; ++n) { t += '\0'; t += '\x90'; t += static_cast<char>(40 + n); t += '\x64'; }
        for (int n = 0; n < 10; ++n) { t += n == 0 ? '\x30' : '\0'; t += '\x80'; t += static_cast<char>(40 + n); t += '\0'; }
    }
    t += std::string("\0\xFF\x2F\0", 4);
    std::string f("MThd\0\0\0\6\0\0\0\1\0\x60MTrk", 18);
    for (int s = 24; s >= 0; s -= 8) f += static_cast<char>((t.size() >> s) & 0xFF);
    f += t;
    FILE* out = _wfopen(path.c_str(), L"wb");
    if (!out) return false;
    const bool ok = std::fwrite(f.data(), 1, f.size(), out) == f.size();
    return std::fclose(out) == 0 && ok;
}

struct Player {
    win32::Win32FileSystem files;
    std::vector<std::string> names{ "Device A", "USB MIDI", "USB MIDI" };
    std::unique_ptr<app::PlayerController> c;
    Player()
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [this] {
            std::vector<platform::OutputDeviceInfo> d(names.size());
            for (size_t i = 0; i < d.size(); ++i) { d[i].device_id = static_cast<uint32_t>(i); d[i].name = names[i]; }
            return d;
        };
        env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(new Quiet()); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        c.reset(new app::PlayerController(env));
    }
    bool until(const std::function<bool()>& done, int ms)
    {
        for (int i = 0; i < ms / 5 && !done(); ++i) { c->pump(); c->refresh(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        return done();
    }
};

void dropped_flash(const std::string& song)
{
    Player p;
    p.c->open_file(song);
    need(p.until([&] { return p.c->has_song(); }, 15000), "the song did not load");
    p.c->select_output(1);
    p.c->select_rate_choice(app::RateModelChoice::EventsPerSecond);
    p.c->set_processing_value(5);
    p.c->set_queue_value(2);
    p.c->set_queue_limit_checked(true);
    p.c->play_clicked();
    need(p.until([&] { return p.c->view().statistics.overflow_pulse; }, 8000), "nothing was dropped");
    check(true, "3 a real drop shows");
    p.c->play_clicked();
    need(p.c->engine().state() == engine::PlaybackState::Paused, "not paused");
    p.c->refresh();
    p.c->refresh();
    check(!p.c->view().statistics.overflow_pulse, "3 Pause does not flash \"dropped\"");
    const int64_t before = format::total_dropped_events(p.c->engine().snapshot());
    p.c->play_clicked();
    p.c->refresh();
    const bool flashed = p.c->view().statistics.overflow_pulse;
    if (format::total_dropped_events(p.c->engine().snapshot()) == before) check(!flashed, "3 going on does not flash \"dropped\"");
    else std::printf("note 3 a real drop came at once after going on: that check was not possible\n");
    check(p.until([&] { return p.c->view().statistics.overflow_pulse; }, 3000), "3 the next real drop shows again");
    p.c->stop_clicked();
}

void same_names()
{
    Player p;
    p.c->select_output(3);
    p.c->refresh_devices();
    check(p.c->view().output_selected == 3, "4 the second \"USB MIDI\" stays selected");
    p.names.insert(p.names.begin(), "New device");
    p.c->refresh_devices();
    check(p.c->view().output_selected == 4, "4 also when a new output comes before it");
    p.names = { "Device A", "USB MIDI" };
    p.c->refresh_devices();
    check(p.c->view().output_selected == 2, "4 only one left: that one, as before");
    p.names = { "Device A" };
    p.c->refresh_devices();
    check(p.c->view().output_selected == 0, "4 none left: None");
}

// ---- 5
void rate_tip()
{
    // a burst, then a slow stretch: what the figure is worth after 0.3 s tells whether it looks back 250 ms or a second
    app::RollingOutputRate rate;
    int64_t count = 0;
    std::optional<double> last;
    for (int64_t t = 0; t <= 900000; t += 50000) { count += t <= 500000 ? 100 : 1; last = rate.add(count, t); }
    const bool second = last.has_value() && *last > 500;   // 250 ms back there were 20 events a second
    const std::string tip = app::statistics_cell_tooltip(app::StatisticsText(), 2);
    check(second, "5 the figure looks back a second");
    check(tip.find("250 ms") == std::string::npos && tip.find("second") != std::string::npos, "5 the tip does not say 250 ms");
}
} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) { std::printf("ERROR usage: review_appcore_tests <folder it may write small files in>\n"); return 2; }
    const std::wstring folder = win32::utf8_to_wide(argv[1]);
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) { std::printf("ERROR NOT RUN: no such folder\n"); return 2; }
    save_at_closing();
    held_for_a_moment(folder, false);
    held_for_a_moment(folder, true);
    const std::wstring song = folder + L"\\appcore-song.mid";
    need(write_song(song), "the song could not be written");
    dropped_flash(std::string(argv[1]) + "\\appcore-song.mid");
    same_names();
    rate_tip();
    DeleteFileW(song.c_str());
    std::printf("%s: %d checks, %d failed\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
