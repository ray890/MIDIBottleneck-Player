// independent review of the song list of format 2 files and ZIP files: cases the format 2 tests do not
// have. Windows only (it drives the player's controller). Every file is made here in the temporary folder and removed.
// Usage: midibn-format2-review-tests [--require-file <path>]; exit code 0 passed, 1 failed, 2 could not run.
#include "midibn/app/player_controller.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <process.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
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

std::string be(uint32_t v, int n) { std::string s; for (int i = n - 1; i >= 0; --i) s += static_cast<char>(v >> (8 * i)); return s; }
std::string le(uint32_t v, int n) { std::string s = be(v, n); std::reverse(s.begin(), s.end()); return s; }
std::string header(int format, int tracks) { return "MThd" + be(6, 4) + be(static_cast<uint32_t>(format), 2) + be(static_cast<uint32_t>(tracks), 2) + be(480, 2); }
std::string track(const std::string& name, int notes)   // each note a quarter long, one second for two at 120 beats a minute
{
    std::string t;
    if (!name.empty()) t += std::string("\0\xFF\x03", 3) + static_cast<char>(name.size()) + name;
    for (int i = 0; i < notes; ++i) t += std::string("\0\x90\x3C\x64\x83\x60\x80\x3C\0", 9);
    t += std::string("\0\xFF\x2F\0", 4);
    return "MTrk" + be(static_cast<uint32_t>(t.size()), 4) + t;
}
std::string zip_of(const std::vector<std::pair<std::string, std::string>>& members)   // stored
{
    std::string z, cd;
    for (const auto& m : members) {
        uint32_t crc = 0xFFFFFFFFu;
        for (char ch : m.second) { crc ^= static_cast<uint8_t>(ch); for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0); }
        crc = ~crc;
        const std::string common = le(20, 2) + le(0, 2) + le(0, 2) + le(0, 2) + le(0x21, 2) + le(crc, 4) + le(static_cast<uint32_t>(m.second.size()), 4) +
            le(static_cast<uint32_t>(m.second.size()), 4) + le(static_cast<uint32_t>(m.first.size()), 2) + le(0, 2);
        cd += le(0x02014b50, 4) + le(20, 2) + common + le(0, 2) + le(0, 2) + le(0, 2) + le(0, 4) + le(static_cast<uint32_t>(z.size()), 4) + m.first;
        z += le(0x04034b50, 4) + common + m.first + m.second;
    }
    const uint32_t start = static_cast<uint32_t>(z.size()), n = static_cast<uint32_t>(members.size());
    return z + cd + le(0x06054b50, 4) + le(0, 4) + le(n, 2) + le(n, 2) + le(static_cast<uint32_t>(cd.size()), 4) + le(start, 4) + le(0, 2);
}

struct File {
    std::string path;
    File(const std::string& name, const std::string& bytes)
    {
        const char* t = std::getenv("TEMP");
        path = std::string(t ? t : ".") + "\\midibn-revfmt2-" + std::to_string(_getpid()) + "-" + name;
        std::ofstream out(path, std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) { std::printf("ERROR cannot write %s\n", path.c_str()); std::exit(2); }
    }
    ~File() { std::remove(path.c_str()); }
};

struct Player {
    win32::Win32FileSystem files;
    std::unique_ptr<app::PlayerController> c;
    double longest_pump_ms = 0;   // the longest time the window's thread was busy with one pump()
    Player()
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
        const auto out = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<platform::RecordingMidiOutput>()); };
        env.create_winmm = env.create_kdmapi = env.create_winmm_direct = out;
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [] {};
        c.reset(new app::PlayerController(env));
    }
    void pump()
    {
        const auto from = std::chrono::steady_clock::now();
        c->pump();
        longest_pump_ms = std::max(longest_pump_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
    }
    bool wait()
    {
        for (int i = 0; i < 12000; ++i) {
            pump();
            if (!c->loading()) return c->has_song();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::printf("ERROR a load did not end within 60 s\n");
        std::exit(2);
    }
    bool open(const std::string& path) { c->open_file(path); return wait(); }
    size_t songs() const { return c->listed_songs().size(); }
    int64_t length() { return static_cast<int64_t>(c->view().duration_us); }
};

bool valid_utf8(const std::string& s)
{
    for (size_t i = 0; i < s.size();) {
        const unsigned b = static_cast<unsigned char>(s[i]);
        const size_t more = b < 0x80 ? 0 : b >= 0xC2 && b < 0xE0 ? 1 : b >= 0xE0 && b < 0xF0 ? 2 : b >= 0xF0 && b < 0xF5 ? 3 : 9;
        if (more == 9 || i + more >= s.size()) return false;
        for (size_t k = 1; k <= more; ++k) if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        const unsigned second = more ? static_cast<unsigned char>(s[i + 1]) : 0;
        if ((b == 0xE0 && second < 0xA0) || (b == 0xED && second > 0x9F) || (b == 0xF0 && second < 0x90) || (b == 0xF4 && second > 0x8F)) return false;
        i += more + 1;
    }
    return true;
}

// Opening, choosing, cancelling and failing, as the menus do it.
void test_choices()
{
    const File three("three.mid", header(2, 3) + track("One", 2) + track("Two & more", 4) + track("Three", 6)), plain("plain.mid", header(1, 1) + track("P", 1));
    Player p;
    check(p.open(three.path) && p.songs() == 3 && p.length() == 1000000, "three songs open");
    p.c->select_output(0);
    p.c->play_clicked();
    check(p.c->view().state_text != "Stopped", "it plays");
    p.c->open_listed_song(2);
    p.c->open_listed_song(1);   // a second choice before the first has loaded: there is no list then
    check(p.songs() == 0 && p.c->loading(), "no list while the chosen song loads");
    check(p.wait() && p.c->listed_song_index() == 2 && p.length() == 3000000 && p.c->view().state_text == "Stopped", "the first choice loads and is stopped");
    p.c->play_clicked();
    check(p.c->view().state_text != "Stopped", "the chosen song plays");
    p.c->stop_clicked();
    p.c->open_listed_song(1);
    p.c->cancel_load();
    p.pump();
    check(!p.c->loading() && !p.c->has_song() && p.songs() == 0 && p.c->listed_song_index() == -1 && p.c->take_messages().empty(), "cancelled: no song, no list, no message");
    p.c->open_listed_song(1);
    check(!p.c->loading(), "nothing to choose after that");
    check(p.open(three.path) && p.c->listed_song_index() == 0, "the file opens again at its first song");

    p.c->set_force_large_file_checks_for_tests(true, true);
    for (const bool yes : { true, false }) {
        p.c->open_listed_song(1);
        std::string title, heading, body;
        for (int i = 0; i < 2000 && !p.c->large_file_decision_pending(title, heading, body); ++i) { p.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        check(!heading.empty(), "the large-file question comes for a chosen song");
        p.c->answer_large_file(yes);
        const bool loaded = p.wait();
        check(loaded == yes && p.songs() == (yes ? 3u : 0u) && p.c->listed_song_index() == (yes ? 1 : -1), yes ? "yes: that song loads" : "no: nothing is loaded");
    }
    p.c->set_force_large_file_checks_for_tests(false, false);

    {
        const File gone("gone.mid", header(2, 2) + track("One", 2) + track("Two", 4));
        check(p.open(gone.path) && p.songs() == 2, "a file that is then deleted opens");
        std::remove(gone.path.c_str());
        p.c->take_messages();
        p.c->open_listed_song(1);
        check(!p.wait() && p.songs() == 0 && p.c->take_messages().size() == 1, "deleted meanwhile: one message, no song, no list");
    }
    {   // it has fewer songs than when the list was made
        const File less("less.mid", header(2, 3) + track("One", 2) + track("Two", 4) + track("Three", 6));
        check(p.open(less.path) && p.songs() == 3, "a file that then changes opens");
        std::ofstream(less.path, std::ios::binary) << header(2, 2) + track("One", 2) + track("Two", 4);
        p.c->open_listed_song(2);
        check(p.wait() && p.songs() == 2 && p.c->listed_song_index() == 0, "changed meanwhile: its first song, and its new list");
    }
    std::string broken = track("Broken", 2);
    broken.replace(8, 4, std::string("\xFF\xFF\xFF\xFF", 4));   // no time value here can be read
    const File damaged("damaged.mid", header(2, 3) + track("One", 2) + broken + track("Three", 6));
    check(p.open(damaged.path) && p.length() == 1000000 && p.songs() >= 2, "one damaged song of three: the file opens");
    p.c->open_listed_song(static_cast<int>(p.songs()) - 1);
    check(p.wait() && p.length() == 3000000, "one damaged song of three: the last one is chosen and whole");
    check(p.open(plain.path) && p.songs() == 0 && p.length() == 500000, "an ordinary file has no list");
}

// A ZIP file's names are bytes in whatever encoding its maker used. GTK takes only UTF-8.
void test_zip_names()
{
    const std::string song = header(1, 1) + track("", 1), shiftJis = "\x93\x8C\x95\xFB.mid", western = "caf\xE9.mid";
    const File zip("names.zip", zip_of({ { shiftJis, song }, { western, song }, { "caf\xC3\xA9 2.mid", song } }));
    Player p;
    check(p.open(zip.path) && p.songs() == 3, "a zip with names that are not UTF-8 opens");
    bool good = true;
    for (const auto& s : p.c->listed_songs()) good = good && valid_utf8(s.label) && valid_utf8(s.menu_name);
    check(good, "zip names: every line of the song menu is valid UTF-8");
    check(p.songs() == 3 && p.c->listed_songs()[2].label.compare(0, 11, "caf\xC3\xA9 2.mid") == 0, "zip names: a UTF-8 name stays as it is");
    p.c->open_listed_song(1);
    check(p.wait() && p.c->listed_song_index() == 1, "zip names: a file whose name is not UTF-8 is chosen and found");
    check(valid_utf8(p.c->view().file_text) && valid_utf8(p.c->view().file_tooltip), "zip names: the shown file name is valid UTF-8");
    // two files of one name, half a second and two seconds long
    const File twice("twice.zip", zip_of({ { "same.mid", header(1, 1) + track("", 1) }, { "same.mid", header(1, 1) + track("", 4) } }));
    check(p.open(twice.path) && p.songs() == 2, "two files of one name: both are listed");
    p.c->open_listed_song(0);
    const bool first = p.wait() && p.c->listed_song_index() == 0;
    const auto one = p.length();
    p.c->open_listed_song(1);
    check(first && p.wait() && p.c->listed_song_index() == 1 && p.length() > one, "two files of one name: the second opens when it is chosen");
}

// The list is made on the window's thread when a load ends: it must not hold the window up.
void test_many()
{
    std::string many = header(2, 40000);
    for (int i = 0; i < 40000; ++i) many += track(i % 2 ? "Track" : "Piece " + std::to_string(i), 1);
    const File file("many.mid", many);
    Player p;
    const bool opened = p.open(file.path);
    check(opened && p.songs() == 40000, "40,000 songs open");
    check(p.songs() == 40000 && p.c->listed_songs()[1].label == "Track (song 2)" && p.c->listed_songs()[2].label == "Piece 2", "their names");
    check(p.longest_pump_ms < 1000, "40,000 songs: the window's thread is held up less than a second (" + std::to_string(static_cast<int>(p.longest_pump_ms)) + " ms)");
}

// Names of every kind: no crash, short enough, valid, and different when the whole names are.
void test_menu_names()
{
    uint32_t seed = 20261222;
    const auto next = [&seed](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
    const char* const pieces[] = { "a", "b", " ", "\t", "\xC3\xBC", "\xE6\x9D\xB1", "\xF0\x9F\x8E\xB9", "aaaaaaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "(song 3)", "\xE2\x80\xA6" };
    int longer = 0, invalid = 0, alike = 0;
    for (int round = 0; round < 4000; ++round) {
        std::vector<std::string> labels(1 + next(12));
        const std::string start(next(2) ? 45 : 0, 'a'), end(next(2) ? 45 : 0, 'z');
        for (std::string& l : labels) {
            l = start;
            for (uint32_t k = next(12); k > 0; --k) l += pieces[next(11)];
            l += end;
        }
        const std::vector<std::string> names = app::song_menu_names(labels);
        std::map<std::string, std::string> seen;
        for (size_t i = 0; i < names.size(); ++i) {
            if (std::count_if(names[i].begin(), names[i].end(), [](char ch) { return (static_cast<unsigned char>(ch) & 0xC0) != 0x80; }) > 80) ++longer;
            if (!valid_utf8(names[i])) ++invalid;
            const auto at = seen.insert({ names[i], labels[i] });
            if (!at.second && at.first->second != labels[i]) ++alike;
        }
    }
    check(longer == 0 && invalid == 0, "4,000 random lists: no name over 80 characters (" + std::to_string(longer) + "), none cut inside a character (" + std::to_string(invalid) + ")");
    check(alike == 0, "4,000 random lists: different names stay different (" + std::to_string(alike) + " alike)");
    std::vector<std::string> many;
    for (int i = 0; i < 60000; ++i) many.push_back("Collection of evening pieces/Volume 1/" + std::to_string(i) + " A rather long name for a song, as collections from the web often have.mid  (1 KB)");
    const auto from = std::chrono::steady_clock::now();
    const size_t made = app::song_menu_names(many).size();
    const int ms = static_cast<int>(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
    check(made == 60000 && ms < 1000, "60,000 long names in a zip take less than a second (" + std::to_string(ms) + " ms)");
}

} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 3 && std::string(argv[1]) == "--require-file") {
        if (!std::ifstream(argv[2])) { std::printf("ERROR missing %s\n", argv[2]); return 2; }
    }
    else if (argc != 1) { std::printf("ERROR usage: midibn-format2-review-tests [--require-file <path>]\n"); return 2; }
    test_choices();
    test_zip_names();
    test_menu_names();
    test_many();
    std::printf("format2 review: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
