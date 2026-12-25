// (project decision): the XP builds' synth sound output. When it is made it picks WASAPI shared mode (the x64 and x86
// builds' output, the same code) on Windows 7 and later, and waveOut on Windows XP and Vista; every call then goes to that one.
// Why Windows 7, not Vista: the WASAPI output asks Windows to convert the format (AUTOCONVERTPCM), and it has only ever run where
// the modern builds run (Windows 7 and later); Vista keeps the waveOut output with its 200 ms floor, as before.
// Test switch: the environment variable MIDIBN_TEST_XP_PATHS (any value) makes it pick waveOut, as on XP.
#pragma once
#include "wasapi_sink.h"
#include "waveout_sink.h"

namespace midibn {
namespace synths {

// True when ChosenSink picks WASAPI on this PC: Windows 7 or later and MIDIBN_TEST_XP_PATHS not set.
bool wasapi_usable_here();

class ChosenSink {
public:
    typedef WasapiSink::RenderFn RenderFn;
    typedef SinkInfo Info;

    ChosenSink() { if (wasapi_usable_here()) wasapi_.reset(new WasapiSink()); else waveout_.reset(new WaveOutSink()); }
    ChosenSink(const ChosenSink&) = delete;
    ChosenSink& operator=(const ChosenSink&) = delete;

    bool uses_wasapi() const { return wasapi_ != nullptr; }
    bool takes_float() const { return uses_wasapi(); }

#define MIDIBN_CHOSEN(call) (wasapi_ ? wasapi_->call : waveout_->call)
    bool start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail)
    { return MIDIBN_CHOSEN(start(rate, float32, ahead_ms, std::move(render), error, detail)); }
    uint32_t queued_frames_now() const { return MIDIBN_CHOSEN(queued_frames_now()); }
    void stop() { MIDIBN_CHOSEN(stop()); }
    bool running() const { return MIDIBN_CHOSEN(running()); }
    bool ended_unexpectedly() const { return MIDIBN_CHOSEN(ended_unexpectedly()); }
    std::string end_detail() const { return MIDIBN_CHOSEN(end_detail()); }
    bool reopen(std::string& error, std::string& detail) { return MIDIBN_CHOSEN(reopen(error, detail)); }
    bool reopen_due(uint32_t interval_ms = 1000) const { return MIDIBN_CHOSEN(reopen_due(interval_ms)); }
    uint32_t reopen_attempts() const { return MIDIBN_CHOSEN(reopen_attempts()); }
    uint32_t reopened() const { return MIDIBN_CHOSEN(reopened()); }
    uint64_t underruns() const { return MIDIBN_CHOSEN(underruns()); }
    uint64_t frames_written() const { return MIDIBN_CHOSEN(frames_written()); }
    uint64_t wakeups() const { return MIDIBN_CHOSEN(wakeups()); }
    Info info() const { return MIDIBN_CHOSEN(info()); }
#undef MIDIBN_CHOSEN
    uint32_t device_switches() const { return wasapi_ ? wasapi_->device_switches() : 0; }

    // Tests only: each reaches the output it belongs to and does nothing when the other one was picked.
    void set_stream_factory(WasapiSink::StreamFactory factory) { if (wasapi_) wasapi_->set_stream_factory(std::move(factory)); }
    void set_fault_for_tests(int fault) { if (waveout_) waveout_->set_fault_for_tests(fault); }

private:
    std::unique_ptr<WasapiSink> wasapi_;
    std::unique_ptr<WaveOutSink> waveout_;
};

} // namespace synths
} // namespace midibn
