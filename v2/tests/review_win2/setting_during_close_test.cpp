// a synth setting that restarts the sound output (buffer, fixed delay, "Keep up", Reset all settings) must never leave the
// sound running on a synth that was closed meanwhile. A made-up sound device takes the place of Windows' own: nothing is heard, no
// device is opened.
// Each round: setting 1 holds the lock while its device opens; setting 2 has seen "open" and waits for the lock; then the synth closes.
//   setting_during_close_test [folder with bass.dll and bassmidi.dll [case 1 to 5]]     exit 0 = pass, 1 = fail, 2 = could not run
#include "bassmidi_win_output.h"
#include "sonivox_win_output.h"
#include "wasapi_sink.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
using namespace midibn;
using namespace midibn::synths;

namespace {
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* synth, const char* what, const char* detail)
{
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAIL %s, %s: %s\n", synth, what, detail); std::fflush(stdout); }
}

struct Device {
    std::atomic<int> opens{0};
    std::atomic<int> hold{0};          // the number of the open that waits (0: none)
    std::atomic<bool> held{false};
    HANDLE go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Device() { CloseHandle(go); }
};
class MadeUpStream : public WasapiStream {
public:
    explicit MadeUpStream(std::shared_ptr<Device> d) : d_(std::move(d)) {}
    bool open(int, bool is_float, int, Opened& o, std::string&, std::string&) override
    {
        if (++d_->opens == d_->hold.load()) { d_->held = true; WaitForSingleObject(d_->go, 10000); }
        o.device = "made up"; o.buffer_frames = 4800; o.period_us = 10000;
        buf_.assign(static_cast<size_t>(4800) * (is_float ? 8 : 4), 0);
        return true;
    }
    bool wait(uint32_t) override { Sleep(2); held_ -= held_ < 480 ? held_ : 480; return true; }
    long padding(uint32_t& f) override { f = held_; return S_OK; }
    long get_buffer(uint32_t f, uint8_t*& data) override { if (f > 4800 - held_) return E_FAIL; data = buf_.data(); return S_OK; }
    long release_buffer(uint32_t f) override { held_ += f; return S_OK; }
    long start() override { return S_OK; }
    void stop() override {}
private:
    std::shared_ptr<Device> d_;
    std::vector<uint8_t> buf_;
    uint32_t held_ = 0;
};

const char* g_now = "";
[[noreturn]] void ended_hard()
{
    std::printf("FAIL %s: the program was ended (a sound thread was joined twice or left running)\n", g_now);
    std::fflush(stdout);
    _exit(1);
}
LONG WINAPI crashed(EXCEPTION_POINTERS*) { ended_hard(); }

// Returns false when the round could not be made here (then nothing was tested).
template <class Out>
bool one_round(const char* synth, const char* what, const std::function<void(Out&)>& prepare, const std::function<void(Out&, int)>& first,
               const std::function<void(Out&)>& second)
{
    g_now = what;
    std::shared_ptr<Device> d = std::make_shared<Device>();
    Out out;
    out.sink_for_tests().set_stream_factory([d] { return std::unique_ptr<WasapiStream>(new MadeUpStream(d)); });
    prepare(out);
    const platform::OutputStatus st = out.open(0);
    if (!st.ok()) { std::printf("ERROR %s does not open: %s %s\n", synth, st.message.c_str(), st.inner.c_str()); return false; }
    d->hold = d->opens.load() + 1;
    std::thread one([&] { std::set_terminate(ended_hard); first(out, 100); });
    for (int i = 0; i < 2000 && !d->held.load(); ++i) Sleep(1);
    if (!d->held.load()) { std::printf("ERROR %s, %s: the first setting did not restart the sound\n", synth, what); SetEvent(d->go); one.join(); return false; }
    std::thread two([&] { std::set_terminate(ended_hard); second(out); });
    Sleep(60);                                       // it has read "open" and waits
    std::thread closing([&] { std::set_terminate(ended_hard); out.close(); });
    Sleep(60);
    SetEvent(d->go);
    one.join(); two.join(); closing.join();
    const bool running = out.sink_for_tests().running();
    const uint64_t f0 = out.sink_for_tests().frames_written();
    Sleep(40);
    const uint64_t f1 = out.sink_for_tests().frames_written();
    check(!running && f1 == f0, synth, what, "the sound runs on the closed synth");
    check(out.open(0).ok() && out.sink_for_tests().running(), synth, what, "it does not open again");
    out.close();
    check(!out.sink_for_tests().running(), synth, what, "the second close leaves the sound running");
    return true;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::set_terminate(ended_hard);   // and in each thread below: Windows keeps this per thread
    SetUnhandledExceptionFilter(crashed);
    bool ran = true;
    typedef SonivoxWinOutput S;
    const auto nothing = [](S&) {};
    const auto ahead = [](S& o, int ms) { std::string x; o.set_ahead_ms(ms, x); };
    const int only = argc > 2 ? _wtoi(argv[2]) : 0;   // one case alone, as a crash ends the program
    if (!only || only == 1) ran = one_round<S>("Sonivox", "Sound buffer", nothing, ahead, [](S& o) { std::string x; o.set_ahead_ms(80, x); }) && ran;
    if (!only || only == 2) ran = one_round<S>("Sonivox", "Fixed delay", nothing, ahead, [](S& o) { std::string x; o.set_delay_ms(80, x); }) && ran;
    if (!only || only == 3) ran = one_round<S>("Sonivox", "Keep up", nothing, ahead, [](S& o) { std::string x; o.set_keep_up(true, x); }) && ran;
    if (!only || only == 4) ran = one_round<S>("Sonivox", "Reset all settings", nothing, ahead, [](S& o) { std::string x; o.reset_settings(x); }) && ran;
    if (!only || only == 5) {
        if (argc < 2) std::printf("NOT RUN: BASSMIDI (no folder with bass.dll and bassmidi.dll given)\n");
        else {
            typedef BassMidiWinOutput B;
            const std::wstring folder = argv[1];
            ran = one_round<B>("BASSMIDI", "Sound buffer", [&](B& o) { o.set_bass_folder(folder); }, [](B& o, int ms) { std::string x; o.set_buffer_ms(ms, x); },
                               [](B& o) { std::string x; o.set_buffer_ms(80, x); }) && ran;
        }
    }
    std::printf("%d checks, %d failed%s\n", g_checks, g_failed, ran ? "" : ", NOT ALL COULD RUN");
    return !ran ? 2 : (g_failed ? 1 : 0);
}
