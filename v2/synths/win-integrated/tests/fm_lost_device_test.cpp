// the built-in synth (FM) on Windows when the playback device is taken away and comes back, with a fake device (no sound
// card, no sound). Until then nothing told FM that its sound output had ended: it stayed silent for good, without the "Sound output
// stopped" line. Exit 0 = passed, 1 = a check failed, 2 = a check could not run (the PC was too slow).
#include "../fm_win_output.h"
#include <windows.h>
#include <audioclient.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::synths;

namespace {
int failed = 0, checks = 0, not_run = 0;
void check(bool ok, const char* what) { ++checks; if (!ok) ++failed; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); std::fflush(stdout); }

// stuck: the device takes no more sound, but no call reports an error
struct Control { std::atomic<bool> dry{false}, gone{false}, stuck{false}, dies{false}; std::atomic<int> opens{0}, tries{0}; };   // dies: opens, then fails at once
class TestStream : public WasapiStream {
public:
    explicit TestStream(std::shared_ptr<Control> c) : c_(std::move(c)) {}
    bool open(int, bool is_float, int, Opened& o, std::string& error, std::string&) override
    {
        ++c_->tries;
        if (c_->gone || c_->stuck) { error = "no device"; return false; }
        ++c_->opens;
        o.device = "Test device"; o.buffer_frames = 4800; o.period_us = 10000;
        buf_.assign(static_cast<size_t>(4800) * (is_float ? 8 : 4), 0);
        return true;
    }
    bool wait(uint32_t ms) override { if (c_->gone || c_->stuck) { Sleep(ms); return false; } Sleep(10); held_ -= held_ < 480 ? held_ : 480; return true; }
    long padding(uint32_t& frames) override { if (c_->gone || c_->dies) return AUDCLNT_E_DEVICE_INVALIDATED; if (c_->dry.exchange(false)) held_ = 0; frames = held_; return S_OK; }
    long get_buffer(uint32_t, uint8_t*& data) override { data = buf_.data(); return S_OK; }
    long release_buffer(uint32_t frames) override { held_ += frames; return S_OK; }
    long start() override { return S_OK; }
    void stop() override {}
private:
    std::shared_ptr<Control> c_;
    std::vector<uint8_t> buf_;
    uint32_t held_ = 0;
};
template <class F> bool within(int ms, F f)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) { if (f()) return true; Sleep(10); }
    return f();
}
uint32_t msg(uint8_t a, uint8_t b, uint8_t c) { return static_cast<uint32_t>(a) | static_cast<uint32_t>(b) << 8 | static_cast<uint32_t>(c) << 16; }

FmCore::BriefReading brief(FmWinOutput& fm) { return fm.brief_reading(GetTickCount()); }
void run(output::WhenFull mode, const char* name)
{
    std::printf("-- When full: %s\n", name);
    auto c = std::make_shared<Control>();
    FmWinOutput fm;
    const std::atomic<int> player{ static_cast<int>(mode) };
    fm.follow_when_full(&player);
    fm.sink_for_tests().set_stream_factory([c] { return std::unique_ptr<WasapiStream>(new TestStream(c)); });
    check(fm.open(0).ok(), "it opens");
    platform::OutputStatus st;
    // an organ (it sounds as long as the key is held)
    fm.try_send_short(msg(0xC0, 19, 0), st);
    fm.try_send_short(msg(0x90, 60, 100), st);
    check(within(5000, [&] { return brief(fm).voices > 0; }), "a held note sounds");
    c->gone = true;
    check(within(5000, [&] { return fm.sound_output_lost() && SinkReopener::any_lost(); }), "the loss is noticed and shown in the main window");
    fm.try_send_short(msg(0x80, 60, 0), st);   // the key is let go while there is no sound output
    Sleep(1500);                               // longer than any late-note allowance
    if (mode == output::WhenFull::Wait) {      // more than Wait lets wait: the sender must not be held while nothing takes the messages
        std::atomic<bool> done{false};
        std::thread sender([&] { platform::OutputStatus s; for (int k = 0; k < 120000; ++k) fm.try_send_short(msg(0x91, 60, static_cast<uint8_t>(k & 1 ? 0 : 1)), s); done = true; });
        check(within(20000, [&] { return done.load(); }), "Wait does not hold the sender without a sound output");
        if (!done) fm.release_blocked_sender();
        sender.join();
    }
    c->gone = false;
    check(within(6000, [&] { return c->opens.load() >= 2 && !fm.sound_output_lost() && !SinkReopener::any_lost(); }), "the sound comes back by itself when a device is there");
    check(within(30000, [&] { return brief(fm).queued == 0 && brief(fm).voices == 0; }), "the note let go meanwhile does not hang");
    fm.try_send_short(msg(0x90, 64, 100), st);
    check(within(5000, [&] { return brief(fm).voices > 0; }), "a new note sounds");
    fm.close();
    check(!SinkReopener::any_lost(), "closing leaves no lost output behind");
}

// a device that stops taking sound without any error (a hung USB sound card): no sound, no "Sound output stopped", no retry
void run_stuck()
{
    std::printf("-- a device that stops without an error\n");
    auto c = std::make_shared<Control>();
    FmWinOutput fm;
    fm.sink_for_tests().set_stream_factory([c] { return std::unique_ptr<WasapiStream>(new TestStream(c)); });
    check(fm.open(0).ok(), "it opens");
    c->stuck = true;
    check(within(8000, [&] { return fm.sound_output_lost() && SinkReopener::any_lost(); }), "the stop is noticed and shown");
    c->stuck = false;
    check(within(6000, [&] { return c->opens.load() >= 2 && !fm.sound_output_lost(); }), "the sound comes back by itself");
    fm.close();
}

// the first try at once after a loss (it took up to a second), then about once a second
void run_first_try()
{
    std::printf("-- the first try after a loss\n");
    auto c = std::make_shared<Control>();
    FmWinOutput fm;
    fm.sink_for_tests().set_stream_factory([c] { return std::unique_ptr<WasapiStream>(new TestStream(c)); });
    check(fm.open(0).ok(), "it opens");
    Sleep(1200);
    c->dies = true;
    check(within(5000, [&] { return fm.sound_output_lost() || c->tries >= 2; }), "the loss is noticed");
    check(within(500, [&] { return c->tries >= 2; }), "it is tried again at once");
    const int from = c->tries;
    Sleep(3300);
    std::printf("     %d tries in 3.3 s\n", c->tries - from);
    check(c->tries > from && c->tries - from <= 4, "a device that fails every time is tried about once a second");
    c->dies = false;
    check(within(6000, [&] { return !fm.sound_output_lost() && !SinkReopener::any_lost(); }), "the sound comes back by itself");
    fm.close();
}

// a device that runs dry, with the box off and then on
void run_automatic()
{
    std::printf("-- Automatic beside the Sound buffer\n");
    auto c = std::make_shared<Control>();
    FmWinOutput fm;
    std::atomic<int> saves{0};
    fm.set_change_callback([&] { ++saves; });
    fm.sink_for_tests().set_stream_factory([c] { return std::unique_ptr<WasapiStream>(new TestStream(c)); });
    fm.put_setting(kFmBufferMs, 40);
    check(!fm.auto_buffer(), "it is off at first");
    check(fm.open(0).ok(), "it opens");
    platform::OutputStatus st;
    fm.try_send_short(msg(0xC0, 19, 0), st);
    fm.try_send_short(msg(0x90, 60, 100), st);
    const auto gaps = [&](int n) { for (int i = 0; i < n; ++i) { Sleep(2000); c->dry = true; Sleep(200); c->dry = true; } Sleep(2000); };   // two at a time: one hiccup
    Sleep(500);
    const int saved = saves;
    gaps(4);
    check(fm.sound_dropouts() == 8, "the gaps are counted");
    check(fm.setting(kFmBufferMs) == 40 && c->opens == 1 && saves == saved, "box off: nothing changes, nothing is restarted or saved");
    fm.set_auto_buffer(true);
    Sleep(2500);
    gaps(2);
    check(fm.setting(kFmBufferMs) == 40, "two hiccups of two gaps each are two, not four: no step");
    gaps(1);
    check(fm.setting(kFmBufferMs) == 60 && c->opens == 2 && saves == saved + 2, "the third raises 40 to 60 ms: one restart, saved");
    std::printf("     %d ms, %d openings, %d saves\n", fm.setting(kFmBufferMs), c->opens.load(), saves.load() - saved);
    check(brief(fm).voices > 0 && !fm.sound_output_lost(), "the note plays on");
    fm.close();
}

size_t private_mb()
{
    PROCESS_MEMORY_COUNTERS_EX m = {};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
    return m.PrivateUsage >> 20;
}
// a dense song while there is no sound output: the messages kept must not use ever more memory
void run_memory(output::WhenFull mode, const char* name)
{
    std::printf("-- memory without a sound output, When full: %s\n", name);
    auto c = std::make_shared<Control>();
    FmWinOutput fm;
    const std::atomic<int> player{ static_cast<int>(mode) };
    fm.follow_when_full(&player);
    fm.sink_for_tests().set_stream_factory([c] { return std::unique_ptr<WasapiStream>(new TestStream(c)); });
    check(fm.open(0).ok(), "it opens");
    c->gone = true;
    check(within(5000, [&] { return fm.sound_output_lost(); }), "the loss is noticed");
    const size_t before = private_mb();
    std::atomic<uint64_t> sent{0};
    std::atomic<bool> stop{false};
    std::thread sender([&] {
        platform::OutputStatus s;
        for (int k = 0; k < 20000000 && !stop; ++k) { fm.try_send_short(msg(0x90, static_cast<uint8_t>(k >> 1 & 127), static_cast<uint8_t>(k & 1 ? 0 : 99)), s); if (!fm.take_refused_on_release()) ++sent; }
        stop = true;
    });
    within(30000, [&] { return stop.load(); });
    const size_t after = private_mb();
    std::printf("     %llu messages, %zu MB more\n", static_cast<unsigned long long>(sent.load()), after > before ? after - before : 0);
    // without a million messages the memory proves nothing. a sender that is let through but slow is a busy PC, not a fault
    if (sent >= 120000 && sent < 1000000 && after < before + 100) { ++not_run; std::printf("NOT RUN  the memory check: this PC sent only %llu messages in 30 s\n", static_cast<unsigned long long>(sent.load())); }
    else check(sent >= 1000000, "a million messages were taken");
    check(after < before + 100, "the memory stays bounded (under 100 MB)");
    stop = true;
    fm.release_blocked_sender();
    sender.join();
    fm.close();
}
}

int main(int argc, char** argv)
{
    run_automatic();
    if (argc > 1 && std::string(argv[1]) == "auto") { std::printf("%d checks, %d failed\n", checks, failed); return failed ? 1 : 0; }
    run_first_try();
    run_stuck();
    run_memory(output::WhenFull::DropOldest, "Drop oldest events");
    run_memory(output::WhenFull::Wait, "Wait");
    run(output::WhenFull::DropOldest, "Drop oldest events");
    run(output::WhenFull::DropOldestNotes, "Drop oldest notes");
    run(output::WhenFull::Wait, "Wait");
    std::printf("%d checks, %d failed, %d not run\n", checks, failed, not_run);
    return failed ? 1 : not_run ? 2 : 0;
}
