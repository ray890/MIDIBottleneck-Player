// the built-in synth (FM) on Linux when the sound device is taken away and comes back, with a simulated sound card (no
// sound): the loss is noticed, the sound comes back by itself and a note let go meanwhile does not hang (FmCore::reopen_tick); a dense
// song without a sound output does not use ever more memory (FmCore::kLostBacklog). Exit 0 = passed, 1 = a check failed.
#include "../fm_linux_output.h"
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace midibn;
using namespace midibn::synths;

namespace {
std::string buffer_key() { return fm_detail::key_of(kFmBufferMs); }
int failed = 0, checks = 0, not_run = 0;
void check(bool ok, const char* what) { ++checks; if (!ok) ++failed; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); std::fflush(stdout); }

struct Card { std::atomic<bool> dry{false}, gone{false}; std::atomic<int> opens{0}; };
class TestCard : public SimulatedPcmDevice {
public:
    explicit TestCard(std::shared_ptr<Card> c) : c_(std::move(c)) {}
    bool open(int rate, uint32_t b, uint32_t p, Params& out, std::string& e, std::string& d) override
    {
        if (c_->gone) { e = "no device"; return false; }
        ++c_->opens;
        return SimulatedPcmDevice::open(rate, b, p, out, e, d);
    }
    long writable() override { return c_->gone ? -ENODEV : c_->dry.exchange(false) ? -EPIPE : SimulatedPcmDevice::writable(); }
    long write(const int16_t* f, uint32_t n) override { return c_->gone ? -ENODEV : SimulatedPcmDevice::write(f, n); }
private:
    std::shared_ptr<Card> c_;
};
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
template <class F> bool within(int ms, F f) { for (int t = 0; t < ms; t += 10) { if (f()) return true; sleep_ms(10); } return f(); }
uint32_t msg(uint8_t a, uint8_t b, uint8_t c) { return static_cast<uint32_t>(a) | static_cast<uint32_t>(b) << 8 | static_cast<uint32_t>(c) << 16; }
FmCore::BriefReading brief(FmLinuxOutput& fm)
{
    return fm.brief_reading(static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()));
}

void run(output::WhenFull mode, const char* name)
{
    std::printf("-- When full: %s\n", name);
    auto c = std::make_shared<Card>();
    FmLinuxOutput fm;
    fm.set_device_factory([c]() { return std::unique_ptr<PcmDevice>(new TestCard(c)); });
    fm.set_when_full(static_cast<int>(mode));
    check(fm.open(0).ok(), "it opens");
    fm.send_short(msg(0xC0, 19, 0));   // an organ: it sounds as long as the key is held
    fm.send_short(msg(0x90, 60, 100));
    check(within(5000, [&] { return brief(fm).voices > 0; }), "a held note sounds");
    if (brief(fm).voices == 0) std::printf("     %llu skipped as too late, %llu still wait\n", static_cast<unsigned long long>(brief(fm).late), static_cast<unsigned long long>(brief(fm).queued));
    c->gone = true;
    check(within(5000, [&] { return fm.sound_output_lost(); }), "the loss is noticed");
    fm.send_short(msg(0x80, 60, 0));
    sleep_ms(1500);
    std::atomic<bool> stop{false};
    std::atomic<int> sent{0};
    std::thread sender([&] { for (int k = 0; k < 1500000 && !stop; ++k) for (int on = 1; on >= 0; --on) { fm.send_short(msg(0x91, static_cast<uint8_t>(k & 127), static_cast<uint8_t>(on))); ++sent; } stop = true; });   // always whole pairs
    // far more than the million that may be kept (Wait: until the sender is held). Before, the wait ended at the first
    // million, so on a slow PC the check below could pass with no limit in the program at all.
    const bool waits = mode == output::WhenFull::Wait;
    within(40000, [&] { return stop || sent > (waits ? 990000 : 1500000); });
    sleep_ms(500);
    if (sent <= (waits ? 990000 : 1200000)) { ++not_run; std::printf("NOT RUN: the limit: only %d messages could be sent in 40 s\n", sent.load()); }
    if (waits) { const int before = sent; sleep_ms(500); check(sent == before && !stop, "Wait: the sender is held once a million messages wait"); }
    std::printf("     %d messages sent, %llu kept\n", sent.load(), static_cast<unsigned long long>(brief(fm).queued));
    check(brief(fm).queued <= 1100000, "no more than about a million messages are kept");
    stop = true;
    c->gone = false;
    sender.join();   // Wait: the sender goes on as soon as the sound is back
    check(within(6000, [&] { return c->opens.load() >= 2 && !fm.sound_output_lost(); }), "the sound comes back by itself");
    check(within(60000, [&] { return brief(fm).queued == 0 && brief(fm).voices == 0; }), "the note let go meanwhile does not hang");
    fm.send_short(msg(0x90, 64, 100));
    check(within(5000, [&] { return brief(fm).voices > 0; }), "a new note sounds");
    fm.close();
}

// a device that runs dry, with the box "Automatic" off and then on; then a step for which no device is there
void run_automatic()
{
    std::printf("-- Automatic beside the Sound buffer\n");
    auto c = std::make_shared<Card>();
    FmLinuxOutput fm;
    std::atomic<int> saves{0}, raises{0};
    fm.set_change_callback([&] { ++saves; });
    fm.set_buffer_raised_callback([&] { ++raises; });
    fm.set_device_factory([c]() { return std::unique_ptr<PcmDevice>(new TestCard(c)); });
    fm.put_setting(kFmBufferMs, 40);
    check(!fm.auto_buffer(), "it is off at first");
    check(fm.open(0).ok(), "it opens");
    fm.send_short(msg(0xC0, 19, 0));
    fm.send_short(msg(0x90, 60, 100));
    const auto gaps = [&](int n) { for (int i = 0; i < n; ++i) { sleep_ms(2000); c->dry = true; sleep_ms(200); c->dry = true; } sleep_ms(2000); };   // two at a time: one hiccup
    sleep_ms(500);
    const int saved = saves;
    gaps(4);
    check(fm.sound_dropouts() >= 8, "box off: the gaps are counted");
    check(fm.setting(kFmBufferMs) == 40 && c->opens == 1 && saves == saved && raises == 0, "box off: nothing changes, nothing is restarted or saved");
    fm.set_auto_buffer(true);
    check(saves == saved + 1, "the box is saved");
    sleep_ms(2500);
    gaps(2);
    check(fm.setting(kFmBufferMs) == 40, "two hiccups of two gaps each are two, not four: no step");
    gaps(1);
    check(fm.setting(kFmBufferMs) == 60 && c->opens == 2 && raises == 1, "the third raises 40 to 60 ms: one restart, told to the window");
    check(brief(fm).voices > 0 && !fm.sound_output_lost(), "the note plays on");
    IniFile ini;
    fm.save_settings(ini);
    check(ini.get("fm.auto_buffer") == "1" && ini.get(buffer_key()) == "60", "the file has both");
    FmLinuxOutput again;
    again.load_settings(ini);
    check(again.auto_buffer() && again.setting(kFmBufferMs) == 60, "a new start has both");
    again.reset_settings();
    check(!again.auto_buffer() && again.setting(kFmBufferMs) == 60, "the defaults turn it off");
    { IniFile none; again.set_auto_buffer(true); again.load_settings(none); check(!again.auto_buffer(), "\"Reset all settings\" (an empty file) turns it off"); }
    sleep_ms(5500);
    c->gone = true;
    check(within(5000, [&] { return fm.sound_output_lost(); }) && fm.setting(kFmBufferMs) == 60, "a lost device changes nothing in the setting");
    c->gone = false;
    check(within(6000, [&] { return !fm.sound_output_lost(); }), "the sound comes back by itself with the box on");
    fm.close();
}
}

int main(int argc, char** argv)
{
    run_automatic();
    if (argc > 1 && std::string(argv[1]) == "auto") { std::printf("%d checks, %d failed\n", checks, failed); return failed ? 1 : 0; }
    run(output::WhenFull::DropOldest, "Drop oldest events");
    run(output::WhenFull::DropOldestNotes, "Drop oldest notes");
    run(output::WhenFull::Wait, "Wait");
    std::printf("%d checks, %d failed, %d not run\n", checks, failed, not_run);
    return failed ? 1 : not_run ? 2 : 0;
}
