// the player's chosen output (synth_page.cpp, DispatchOutput) with a made-up Windows MIDI output and a made-up built-in
// synth that count what reaches them. No device is opened, no window is made.
//   chosen_output_test [seek]     seek: also that a seek restarts the chosen output's own counts (needs the repair of ForwardingOutput)
//   exit 0 = pass, 1 = fail, 2 = could not run
#include "synth_page.h"
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
using namespace midibn;

namespace {
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}
platform::OutputStatus good() { return platform::OutputStatus::success(); }

// Counts the closes of an open device; as the real one, it keeps the same device open at the next Play and changes to another by itself.
class MadeUpWinMm : public platform::MidiOutput {
public:
    int closes = 0, opens = 0, restarts = 0;
    bool refuse = false;
    uint32_t device = 0;
    bool up = false;
    const char* backend_name() const override { return "made-up WinMM"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return std::vector<platform::OutputDeviceInfo>(); }
    platform::OutputStatus open(uint32_t id) override
    {
        if (up && id == device && !refuse) return good();
        close();
        if (refuse) return platform::OutputStatus::failure(platform::OutputErrorKind::IoError, "refused");
        ++opens; up = true; device = id;
        return good();
    }
    platform::OutputStatus close() override { if (up) ++closes; up = false; return good(); }
    bool is_open() const override { return up; }
    platform::OutputStatus send_short(uint32_t) override { return good(); }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent&) override { return good(); }
    platform::OutputStatus reset() override { return good(); }
    platform::OutputStatus panic() override { return good(); }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string&) override {}
    std::string path_description() const override { return std::string(); }
    void restart_statistics() override { ++restarts; }
};
class MadeUpSynth : public synths::SynthMidiOutput {
public:
    int new_songs = 0;
    void new_song_started() override { ++new_songs; }
    int closes = 0, opens = 0, restarts = 0;
    bool up = false;
    const char* backend_name() const override { return "made-up synth"; }
    platform::OutputStatus open(uint32_t) override { ++opens; up = true; return good(); }
    platform::OutputStatus close() override { if (up) ++closes; up = false; return good(); }
    bool is_open() const override { return up; }
    std::string path_description() const override { return std::string(); }
    std::string display_name() const override { return "made-up synth"; }
    synths::SynthTextStats statistics() const override { return synths::SynthTextStats(); }
    void save_settings(synths::IniFile&) const override {}
    void load_settings(const synths::IniFile&) override {}
    void restart_statistics() override { ++restarts; }
protected:
    bool deliver(const uint8_t*, size_t) override { return true; }
    void discard_queued() override {}
};
} // namespace

int main(int argc, char** argv)
{
    const bool seek = argc > 1 && std::strcmp(argv[1], "seek") == 0;
    if (argc > 1 && !seek) { std::printf("ERROR: the only argument is seek\n"); return 2; }
    std::shared_ptr<MadeUpWinMm> mm(new MadeUpWinMm());
    static MadeUpSynth synth;
    const uint32_t kSynth = 0xFFFF0AEEu;
    app::PlayerEnvironment env;
    env.create_winmm = [mm] { return std::shared_ptr<platform::MidiOutput>(mm); };
    win32::SynthUi& ui = win32::SynthUi::get();
    ui.install(env, false);
    win32::SynthUi::Entry e;
    e.id = kSynth;
    e.name = "made-up synth";
    e.synth = &synth;
    ui.add_entry(e);
    std::shared_ptr<platform::MidiOutput> out = env.create_winmm ? env.create_winmm() : nullptr;
    if (!out || out == mm) { std::printf("ERROR: the player's own output was not put in between\n"); return 2; }

    bool played = true;
    for (int i = 0; i < 3; ++i) played = out->open(3).ok() && played;
    std::printf("     three Plays on one Windows device: opened %d, closed %d\n", mm->opens, mm->closes);
    check(played && mm->opens == 1 && mm->closes == 0, "Play again on the same Windows device leaves it open");
    check(out->open(4).ok() && mm->closes == 1 && mm->device == 4, "another Windows device: the first is closed");
    if (seek) { out->restart_statistics(); check(mm->restarts == 1, "a seek reaches the Windows output"); }
    check(out->open(kSynth).ok() && synth.up && !mm->up && mm->closes == 2, "to the built-in synth: the Windows device is closed");
    if (seek) { out->restart_statistics(); check(synth.restarts == 1 && mm->restarts == 1, "a seek restarts the built-in synth's counts"); }
    out->new_song_started();
    check(synth.new_songs == 1, "a new song is told to the built-in synth");
    check(out->open(kSynth).ok() && synth.opens == 2 && synth.closes == 1, "Play again on the synth starts it afresh, as before");
    check(out->open(4).ok() && !synth.up && mm->up && synth.closes == 2, "back to the Windows device: the synth is closed");
    mm->refuse = true;
    check(!out->open(4).ok() && !out->is_open(), "a device that refuses is reported and not open");
    mm->refuse = false;
    check(out->open(4).ok() && out->close().ok() && !mm->up, "close closes the Windows device");
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
