// (12-23): small improvements to the Player, their shared rules and the Windows file parts.
//  1. A song that another program holds open, that is not there, or that may not be read: each gets its own plain sentence.
//  2. What is said when several files, a folder or a file that is no MIDI file is dropped.
//  3. A damaged settings file is copied aside before it is replaced, and the note names the copy.
//  4. Settings lines this version does not know stay in the file.
//  6. Windows 11 is asked not to slow the player exactly while a song plays, once per change; earlier versions are never asked.
// (5, one restart per drag of the rate, is in app_tests.cpp; the window itself in review_win3/main_window_play_test.cpp.)
// Usage: review_playerideas_tests <folder it may write small files in>. Exit 0 = passed, 1 = failed, 2 = could not run.
#include "midibn/app/drop_text.h"
#include "midibn/app/error_text.h"
#include "midibn/app/settings_store.h"
#include "minimised_speed.h"
#include "settings_file.h"
#include "win32_platform.h"

#include <cstdio>
#include <memory>
#include <string>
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
void need(bool ok, const std::string& text)
{
    if (!ok) { std::printf("ERROR NOT RUN: %s\n", text.c_str()); std::exit(2); }
}
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void put(const std::wstring& path, const std::string& bytes)
{
    FILE* f = _wfopen(path.c_str(), L"wb");
    need(f && std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size() && std::fclose(f) == 0, "a test file could not be written");
}
std::string get(const std::wstring& path)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return "(no file)";
    std::string s(300000, '\0');
    s.resize(std::fread(&s[0], 1, s.size(), f));
    std::fclose(f);
    return s;
}

app::ErrorText open_error(const std::wstring& path)
{
    win32::Win32FileSystem files;
    std::string error;
    need(files.open_read(win32::wide_to_utf8(path), error) == nullptr, "a file that should not open was opened");
    return app::explain_load_error("IOException", error);
}

void open_errors(const std::wstring& folder)
{
    const std::wstring song = folder + L"\\ideas \x6771.mid";
    put(song, "MThd");
    HANDLE held = CreateFileW(song.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    need(held != INVALID_HANDLE_VALUE, "the song could not be held open");
    app::ErrorText e = open_error(song);
    check(has(e.plain, "Another program is using this file") && has(e.details, "(Windows error 32)"), "1 held open by another program: " + e.plain);
    CloseHandle(held);
    DeleteFileW(song.c_str());
    e = open_error(song);
    check(has(e.plain, "not found") && has(e.details, "(Windows error 2)"), "1 not there: " + e.plain);
    e = open_error(folder + L"\\no such folder\\a.mid");
    check(has(e.plain, "not found"), "1 its folder is not there");
    e = open_error(folder);   // Windows answers "access denied" for a folder, as for a file that may not be read
    check(has(e.plain, "permission") && has(e.details, "(Windows error 5)"), "1 may not be read: " + e.plain);
    auto linux_text = [](const char* code) { return app::explain_load_error("IOException", std::string("Could not open /home/a (1).mid (system error ") + code + ").").plain; };
    check(has(linux_text("2"), "not found") && has(linux_text("13"), "permission") && has(linux_text("26"), "Another program"), "1 the same from Linux' and Android's numbers");
    check(linux_text("5") == "The MIDI file could not be opened." && linux_text("32") == linux_text("5"), "1 any other number: the general sentence (32 is only Windows' number for a file in use)");
    check(app::explain_load_error("IOException", "Could not open C:\\(Windows error 32.mid").plain != "", "1 a name that looks like the number's text ends the reading safely");
}

void drops()
{
    check(app::drop_notice(1, "C:\\a\\Song.MID", false).text.empty() && app::drop_notice(1, "/a/b.zip", false).text.empty(), "2 one MIDI or ZIP file: nothing to say");
    app::DropNotice n = app::drop_notice(5, "C:\\a\\Song.mid", false);
    check(has(n.text, "one file at a time") && has(n.text, "5 were dropped"), "2 several: " + n.text);
    n = app::drop_notice(1, "C:\\a.b\\photo.jpg", false);
    check(n.text == "This is not a MIDI file: photo.jpg" && has(n.detail, "C:\\a.b\\photo.jpg"), "2 no MIDI file: " + n.text);
    check(!app::drop_notice(1, "C:\\a.mid\\noend", false).text.empty(), "2 a folder's name does not count as the file's ending");
    n = app::drop_notice(1, "C:\\a.mid", true);
    check(has(n.text, "folder"), "2 a folder, also one named like a song: " + n.text);
    check(!app::drop_notice(0, "", false).text.empty(), "2 something that is no file");
}

struct Disk { std::string content; bool refuse_copy = false, refuse_write = false; int copies = 0; };
class FakeIo : public app::SettingsIo {
public:
    explicit FakeIo(Disk& d) : d_(d) {}
    ReadResult read(std::string& bytes, std::string&) override { bytes = d_.content; return bytes.empty() ? ReadResult::Missing : ReadResult::Ok; }
    bool write_atomic(const std::string& bytes, std::string&) override { if (d_.refuse_write) return false; d_.content = bytes; return true; }
    bool keeps_copies() const override { return true; }
    bool keep_copy(std::string& where, std::string& detail) override
    {
        if (d_.refuse_copy) { detail = "Windows error 112"; return false; }
        where = "copy " + std::to_string(++d_.copies);
        return true;
    }
private:
    Disk& d_;
};
std::unique_ptr<app::SettingsIo> fake(Disk& d) { return std::unique_ptr<app::SettingsIo>(new FakeIo(d)); }

void damaged_copies(const std::wstring& folder)
{
    const std::wstring ini = folder + L"\\ideas \x6771.ini", first = folder + L"\\ideas \x6771 (damaged copy).ini", second = folder + L"\\ideas \x6771 (damaged copy 2).ini";
    DeleteFileW(first.c_str());
    DeleteFileW(second.c_str());
    const std::string damaged = "format=1\nalways_on_top=perhaps\nchannel_preset=broken\nscale_percent=150\n" + std::string("\0\x01", 2) + std::string(280000, 'x');   // larger than is read
    put(ini, damaged);
    {
        app::SettingsStore store(win32::make_settings_io(ini));
        app::RememberedSettings now = store.load().settings;
        check(has(store.note().detail, "copy"), "3 the note at the start says a copy will be kept");
        check(get(first) == "(no file)" && store.copy_note().empty(), "3 nothing is copied before a change");
        now.borderless = true;
        check(store.save_if_changed(now), "3 the change is saved");
        check(get(first) == damaged, "3 the copy holds the whole damaged file");
        check(store.copy_note().detail == "The copy: " + win32::wide_to_utf8(first), "3 the note names it: " + store.copy_note().detail);
        check(app::parse_settings(get(ini)).state == app::SettingsLoadState::Ok, "3 the settings file is whole again");
        now.borderless = false;
        check(store.save_if_changed(now) && get(second) == "(no file)", "3 the next change makes no other copy");
    }
    put(ini, "format=1\nkdmapi=x\n");
    {
        app::SettingsStore store(win32::make_settings_io(ini));
        app::RememberedSettings now = store.load().settings;
        now.borderless = true;
        store.save_if_changed(now);
    }
    check(get(second) == "format=1\nkdmapi=x\n" && get(first) == damaged, "3 damaged again: a second copy, the first stays");
    for (const std::wstring& p : { ini, first, second }) DeleteFileW(p.c_str());

    Disk disk;
    disk.content = "kdmapi=x\n";
    disk.refuse_copy = true;
    {
        app::SettingsStore store(fake(disk));
        app::RememberedSettings now = store.load().settings;
        now.borderless = true;
        check(!store.save_if_changed(now) && disk.content == "kdmapi=x\n" && has(store.note().detail, "Windows error 112"), "3 no copy possible: the damaged file is left alone and the reason said");
        disk.refuse_copy = false;
        disk.refuse_write = true;
        now.borderless_style = 1;
        store.save_if_changed(now);
        now.borderless_style = 2;
        store.save_if_changed(now);
        check(disk.copies == 1 && store.copy_note().empty(), "3 a refused write does not pile up copies");
        disk.refuse_write = false;
        now.borderless_style = 3;
        check(store.save_if_changed(now) && disk.copies == 1 && store.copy_note().detail == "The copy: copy 1", "3 the later write names that copy");
    }
    check(app::damaged_settings_copy_name("/a.b/settings", 1) == "/a.b/settings (damaged copy)" && app::damaged_settings_copy_name("C:\\x\\s.ini", 3) == "C:\\x\\s (damaged copy 3).ini", "3 the copy's name");
}

void unknown_lines()
{
    Disk disk;
    disk.content = "\xEF\xBB\xBF" "format=1\r\nfuture_look = blue \r\nkdmapi=0\r\nmidi_out_2=A = B\r\nfuture_look=red\r\n";
    app::SettingsStore store(fake(disk));
    app::SettingsLoad load = store.load();
    check(load.state == app::SettingsLoadState::Ok, "4 unknown lines are no damage");
    app::RememberedSettings now = load.settings;
    now.always_on_top = true;
    store.save_if_changed(now);
    const std::string tail = "future_look = blue \nmidi_out_2=A = B\nfuture_look=red\n";
    auto kept = [&] { return disk.content.size() > tail.size() && disk.content.compare(disk.content.size() - tail.size(), tail.size(), tail) == 0; };
    check(kept() && has(disk.content, "always_on_top=1\n"), "4 they stand in the saved file as they were, in their order");
    now.always_on_top = false;
    store.save_if_changed(now);
    const size_t size = disk.content.size();
    now.always_on_top = true;
    store.save_if_changed(now);
    check(kept() && disk.content.size() == size, "4 saved again and again: the same, not more");
    disk.content += "added_since=1\n";
    now.borderless = true;
    store.save_if_changed(now);
    check(has(disk.content, "\nadded_since=1\n"), "4 a line another version wrote meanwhile stays too");
    disk.content = "@@@";
    now.borderless = false;
    store.save_if_changed(now);
    check(has(disk.content, "\nadded_since=1\n") && disk.copies == 1, "4 damaged while the player runs: the lines read before are written again, the rest is in the copy");
    disk.content.clear();
    now.borderless = true;
    store.save_if_changed(now);
    check(!has(disk.content, "added_since"), "4 a file the user removed starts afresh");
}

std::vector<win32::MinimisedSpeed::State> g_asked;
BOOL WINAPI fake_ask(HANDLE process, int kind, void* data, DWORD size)
{
    need(process == GetCurrentProcess() && kind == 4 && size == 12, "the question has another form");
    g_asked.push_back(*static_cast<win32::MinimisedSpeed::State*>(data));
    return TRUE;
}

void minimised()
{
    win32::MinimisedSpeed eleven(22000, fake_ask), ten(19045, fake_ask);
    for (bool plays : { false, true, true, false, false, true, false }) { eleven.song_plays(plays); }
    check(g_asked.size() == 4, "6 Windows 11 is asked once per change (" + std::to_string(g_asked.size()) + " of 4)");
    check(g_asked.size() == 4 && g_asked[0].version == 1 && g_asked[0].control == 5 && g_asked[0].state == 0, "6 while a song plays: not slowed, the exact timer kept");
    check(g_asked.size() == 4 && g_asked[1].control == 0 && g_asked[1].state == 0 && g_asked[3].control == 0, "6 no song: Windows decides again");
    ten.song_plays(true);
    check(g_asked.size() == 4, "6 Windows 10 is not asked");
    win32::MinimisedSpeed real;
    real.song_plays(true);
    real.song_plays(false);
    check(true, "6 the real question runs on this Windows");
}
} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) { std::printf("ERROR usage: review_playerideas_tests <folder it may write small files in>\n"); return 2; }
    const std::wstring folder = win32::utf8_to_wide(argv[1]);
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) { std::printf("ERROR NOT RUN: no such folder\n"); return 2; }
    open_errors(folder);
    drops();
    damaged_copies(folder);
    unknown_lines();
    minimised();
    if (argc > 2) check(false, "wrong on purpose (a second argument)");
    std::printf("%s: %d checks, %d failed\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
