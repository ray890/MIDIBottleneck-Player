// Faults of the playing loops looked for in an earlier change (12-23), with the helpers of review_core_tests.cpp.
// Arguments: any of clear, refused, race (none = all). Exit 0 = passed, 1 = a check failed, 2 = unknown argument.
// The repairs are in the engine (applied by an earlier change).
#define main review_core_tests_main
#include "review_core_tests.cpp"
#undef main
#include <cstring>

namespace {

const uint32_t kPanic = 0xFFFFFFFFu;

// Keeps what a synth would hear, a panic or reset included.
class HearingOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override { add(packed); return platform::OutputStatus::success(); }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    platform::OutputStatus panic() override { add(kPanic); return platform::OutputStatus::success(); }
    platform::OutputStatus reset() override { add(kPanic); return platform::OutputStatus::success(); }
    void add(uint32_t m) { std::lock_guard<std::mutex> lock(m_); sent_.push_back(m); }
    std::vector<uint32_t> sent() { std::lock_guard<std::mutex> lock(m_); return sent_; }
    int count(uint32_t packed) { int n = 0; for (uint32_t s : sent()) if (s == packed) ++n; return n; }
    bool sounding(int key)   // channel 1
    {
        bool on = false;
        for (uint32_t s : sent()) {
            if (s == kPanic) { on = false; continue; }
            const int status = s & 0xFF, note = (s >> 8) & 0x7F, velocity = (s >> 16) & 0x7F;
            if (status == 0xB0 && (note == 120 || note == 123)) on = false;
            if (note == key && status == 0x90 && velocity != 0) on = true;
            else if (note == key && (status == 0x80 || status == 0x90)) on = false;
        }
        return on;
    }
private:
    std::mutex m_;
    std::vector<uint32_t> sent_;
};

// Drop with simulated slowdown (60 ms per message), queue limit 2, "Clear buffer and jump to realtime". The note's start is in
// service when the clear removes its end. `clearing` false: a limit that is never reached (the ordinary course).
void note_in_service_at_a_clear(bool preserve, bool clearing)
{
    const std::string name = std::string("Clear buffer, Preserve ") + (preserve ? "on" : "off") + (clearing ? "" : ", limit not reached");
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    auto out = std::make_shared<HearingOutput>();
    PlaybackEngine engine{ services };
    engine.set_preserve_playback_queue_on_pause_seek(preserve);
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 60000, 31250, 1000);
    engine.set_simulate_slowdown(true);
    engine.set_queue_length_limit(clearing ? 2 : 1000);
    engine.set_overflow_policy(models::OverflowPolicy::ClearBufferAndCatchUp);
    // 96 ticks = 500 ms: the note's end after 5 ms, controllers after 10 and 16 ms, another one after 2 seconds.
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 1, { 0x80, 60, 0 } }, { 2, { 0xB0, 7, 90 } }, { 3, { 0xB0, 7, 91 } }, { 384, { 0xB0, 7, 92 } } });
    check(engine.start(song.playback, out, ProcessingMode::Drop).ok(), name + ": starts");
    check(wait_for([&] { return out->count(0x643C90) == 1; }, 3000), name + ": the note starts");
    sleep_ms(500);
    check(!out->sounding(60), name + ": the note still sounds half a second later (its end was cleared)");
    engine.stop();
    engine.unload();
}

// Preserve on: a synth in "Wait so nothing is missed" is full when the note's end arrives, and the person presses Pause. The
// Pause releases the waiting send and the message comes back refused; after Play it has to be sent.
class FullSynth : public HearingOutput {
public:
    explicit FullSynth(uint32_t blockOn) : block_on_(blockOn) {}
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (packed == block_on_ && !once_.exchange(true)) {
            entered = true;
            for (int i = 0; i < 10000 && !released_.load(); ++i) sleep_ms(1);
        }
        if (released_.load()) { refused_ = true; refusals++; return platform::OutputStatus::success(); }
        return HearingOutput::send_short(packed);
    }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    std::atomic<bool> entered{ false };
    std::atomic<int> refusals{ 0 };
private:
    uint32_t block_on_;
    std::atomic<bool> once_{ false }, released_{ false };
    bool refused_ = false;   // sending thread only
};

void refused_at_a_preserving_pause(ProcessingMode mode, const char* text)
{
    const std::string name = std::string("Pause with a full synth, ") + text;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    auto out = std::make_shared<FullSynth>(0x003C80u);
    PlaybackEngine engine{ services };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    engine.set_service_configuration(models::ServiceDurationMode::ProcessingTime, 1000, 31250, 1000);
    engine.set_simulate_slowdown(false);
    engine.set_overflow_policy(models::OverflowPolicy::DropIncomingCompleteNotes);
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 48, { 0x80, 60, 0 } }, { 60, { 0xB0, 7, 91 } }, { 768, { 0xB0, 7, 92 } } });
    check(engine.start(song.playback, out, mode).ok(), name + ": starts");
    check(wait_for([&] { return out->entered.load(); }, 3000), name + ": the note's end waits in the synth");
    check(engine.pause().ok(), name + ": pauses");
    check(out->refusals.load() == 1, name + ": the waiting message came back refused");
    engine.resume();
    check(wait_for([&] { return out->count(0x5B07B0) == 1; }, 3000), name + ": plays on");
    check(!out->sounding(60), name + ": the note still sounds after Play (its end was lost)");
    engine.stop();
    engine.unload();
}

// Preserve on: a Pause that lands between the loop's look at "paused" and its waiting. Sends that come well before their time
// in the song after Play show it. Dense chords keep the loop at work; each message carries its tick in its two data bytes.
class EarlyOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if ((packed & 0xFF) == 0xB0 && engine) {
            const int64_t due = static_cast<int64_t>(((packed >> 8) & 0x7F) | ((packed >> 9) & 0x3F80)) * 500000 / 96;
            const int64_t early = due - engine->snapshot().playback_microseconds;
            if (early > worst.load()) worst = early;
        }
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    PlaybackEngine* engine = nullptr;
    std::atomic<int64_t> worst{ -1000000000 };
};

void pause_against_the_loop(ProcessingMode mode, const char* text)
{
    const std::string name = std::string("Pauses against a busy loop, ") + text;
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    auto out = std::make_shared<EarlyOutput>();
    PlaybackEngine engine{ services };
    engine.set_preserve_playback_queue_on_pause_seek(true);
    engine.set_simulate_slowdown(false);
    engine.set_queue_length_limit(1000000);
    std::vector<TrackEvent> events;
    for (uint32_t tick = 0; tick < 700; ++tick)
        for (int i = 0; i < 400; ++i)
            events.push_back({ tick, { 0xB0, static_cast<uint8_t>(tick & 0x7F), static_cast<uint8_t>(tick >> 7) } });
    const Loaded song = load(events);
    int pauses = 0, hits = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (hits == 0 && std::chrono::steady_clock::now() < end) {
        out->engine = &engine;
        if (!engine.start(song.playback, out, mode).ok()) { check(false, name + ": starts"); break; }
        for (int i = 0; i < 100 && engine.state() == PlaybackState::Playing; ++i) {
            sleep_ms(2);
            if (!engine.pause().ok()) break;
            if (engine.state() != PlaybackState::Paused) break;
            ++pauses;
            sleep_ms(60);
            engine.resume();
        }
        engine.stop();
        if (out->worst.load() > 25000) ++hits;
    }
    check(pauses > 20, name + ": " + std::to_string(pauses) + " pauses made");
    check(hits == 0, name + ": a message came " + std::to_string(out->worst.load() / 1000) + " ms before its time after a Pause (" +
        std::to_string(pauses) + " pauses)");
    out->engine = nullptr;
    engine.unload();
}

} // namespace

int main(int argc, char** argv)
{
    bool clear = argc < 2, refused = argc < 2, race = argc < 2;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "clear")) clear = true;
        else if (!std::strcmp(argv[i], "refused")) refused = true;
        else if (!std::strcmp(argv[i], "race")) race = true;
        else { std::printf("ERROR: unknown argument %s\n", argv[i]); return 2; }
    }
    if (clear)
        for (bool preserve : { false, true })
            for (bool clearing : { false, true }) note_in_service_at_a_clear(preserve, clearing);
    if (refused) {
        refused_at_a_preserving_pause(ProcessingMode::Queue, "Wait");
        refused_at_a_preserving_pause(ProcessingMode::Drop, "Drop incoming complete notes");
        refused_at_a_preserving_pause(ProcessingMode::DelayedNoteOff, "delayed note end");
        refused_at_a_preserving_pause(ProcessingMode::PerNoteIntervalGate, "per-note interval");
        refused_at_a_preserving_pause(ProcessingMode::NoteAttackLimit, "note start rate");
        refused_at_a_preserving_pause(ProcessingMode::OutputRateLimit, "output rate");
    }
    if (race) {
        pause_against_the_loop(ProcessingMode::Queue, "Wait");
        pause_against_the_loop(ProcessingMode::Drop, "Drop");
    }
    std::printf("review core 3 engine: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
