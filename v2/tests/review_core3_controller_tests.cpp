// (12-23): a song whose file ends later than its last event has played to its end; Play must play it again from
// the beginning, and after a Seek in the finished song from the place chosen. Needs REVCORE3-play-again.patch.
// Usage: review_core3_controller_tests <folder it may write its small song in>. Exit 0 = passed, 1 = failed, 2 = could not run.
#define main review_controller_tests_main
#include "review_controller_tests.cpp"
#undef main

namespace {

// Two notes (key 60 at 0, key 62 half a second later), the last event at 750 ms; the file ends `rest` ticks after it.
bool write_short_song(const std::string& path, uint8_t rest)
{
    const uint8_t t[] = { 0, 0x90, 60, 100, 48, 0x80, 60, 0, 48, 0x90, 62, 100, 48, 0x80, 62, 0, rest, 0xFF, 0x2F, 0 };
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, sizeof t };
    file.insert(file.end(), t, t + sizeof t);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    const bool ok = std::fwrite(file.data(), 1, file.size(), f) == file.size();
    return std::fclose(f) == 0 && ok;
}

class CountsNotes : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (packed == 0x643C90) ++first;
        if (packed == 0x643E90) ++second;
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return true; }
    std::atomic<int> first{ 0 }, second{ 0 };
};

void play_again(const std::string& path, uint8_t rest, bool seekFirst)
{
    const std::string name = "file ends " + std::to_string(rest) + " ticks after its last event" + (seekFirst ? ", Seek to 0.3 s first" : "");
    if (!write_short_song(path, rest)) { std::printf("ERROR cannot write %s\n", path.c_str()); std::exit(2); }
    win32::Win32FileSystem files;
    auto out = std::make_shared<CountsNotes>();
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Device A"; return d; };
    env.create_winmm = [out] { return std::shared_ptr<platform::MidiOutput>(out); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    app::PlayerController c(env);
    c.open_file(path);
    auto until = [&](const std::function<bool()>& done, int ms) {
        for (int i = 0; i < ms / 5 && !done(); ++i) { c.pump(); c.refresh(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        return done();
    };
    if (!until([&] { return c.has_song(); }, 15000)) { std::printf("ERROR the song did not load\n"); std::exit(2); }
    c.select_output(1);
    c.play_clicked();
    check(until([&] { return c.engine().state() == engine::PlaybackState::Completed; }, 10000), (name + ": plays to its end").c_str());
    check(out->first == 1 && out->second == 1, (name + ": both notes played once").c_str());
    c.refresh();
    if (seekFirst) c.seek_to(300000);
    c.play_clicked();
    until([&] { return out->second == 2; }, 3000);
    const int first = out->first, second = out->second;
    std::printf("%s: after Play again the notes were played %d and %d times\n", name.c_str(), first, second);
    check(second == 2 && first == (seekFirst ? 1 : 2), (name + (seekFirst ? ": Play starts at the place chosen" : ": Play starts from the beginning")).c_str());
    c.stop_clicked();
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) { std::printf("ERROR usage: review_core3_controller_tests <folder it may write in>\n"); return 2; }
    const std::string path = std::string(argv[1]) + "\\revcore3-short-song.mid";
    play_again(path, 0, false);
    play_again(path, 96, false);
    play_again(path, 96, true);
    std::remove(path.c_str());
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
