// Playback engine tests (Milestone 5, Group D). Deterministic: the real
// engine runs on a real worker thread under the lock-step virtual clock
// (platform/virtual/lockstep_services.h) with a recording output; one smoke
// test runs the Win32 services in real time against the None output. No
// test opens a MIDI device or loads a provider. These are smoke and property
// tests; the exact comparison with v1's recordings is the Group E harness.
// Exit code 0 when all checks pass.
#include "midibn/app/live_input.h"
#include "midibn/engine/playback_engine.h"
#include "midibn/engine/engine_catchup.h"   //
#include "midibn/engine/send_timing_probe.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "midibn/user_messages.h"
#include "lockstep_scheduler.h"
#include "lockstep_services.h"
#include "scenario_file.h"
#include "scenario_runner.h"
#include "win32_timing.h"

#include <stdexcept>
#include <exception>
#include <cstdlib>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using engine::EngineError;
using engine::OverflowPolicy;
using engine::PlaybackEngine;
using engine::PlaybackSnapshot;
using engine::PlaybackState;
using engine::ProcessingMode;
using engine::ServiceDurationMode;

namespace {

int g_failures = 0;
int g_checks = 0;
std::string g_scenario;

std::vector<std::string>* g_held_failures = nullptr;   // while a try may be repeated, a failure is held, not printed

void check(bool condition, const char* what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        if (g_held_failures) g_held_failures->push_back(std::string("[") + g_scenario + "] " + what);
        else std::printf("FAIL [%s] %s\n", g_scenario.c_str(), what);
    }
}

// the timing scenarios whose limits are wall-clock times (a Stop that must come back well before a 1.5 s reset)
// can be broken by a PC kept busy by other work for a second or two (a first run on such a PC: Stop 1,997 ms, start 1,413 ms;
// two reruns passed). Such a scenario is run up to three times; it fails only when every try fails, so a product that really
// waits (Stop waiting for the reset) still fails every time. The failed tries are printed as RETRY lines.
void run_timing_scenario(void (*scenario)())
{
    for (int attempt = 1; attempt <= 3; ++attempt) {
        std::vector<std::string> held;
        const int failuresBefore = g_failures;
        g_held_failures = &held;
        scenario();
        g_held_failures = nullptr;
        if (g_failures == failuresBefore) return;
        if (attempt == 3) {
            for (const std::string& line : held) std::printf("FAIL %s\n", line.c_str());
            return;
        }
        g_failures = failuresBefore;   // not counted: tried again
        for (const std::string& line : held) std::printf("RETRY (try %d of 3) %s\n", attempt, line.c_str());
    }
}

// ---------------------------------------------------------------- songs

class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset >= size()) return 0;
        size_t available = bytes_.size() - static_cast<size_t>(offset);
        size_t n = count < available ? count : available;
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }

private:
    std::vector<uint8_t> bytes_;
};

struct TrackEvent {
    uint32_t tick;
    std::vector<uint8_t> bytes;  // as written in the file (after the delta time)
};

void put_vlq(std::vector<uint8_t>& out, uint32_t value)
{
    uint8_t buffer[5];
    int n = 0;
    buffer[n++] = static_cast<uint8_t>(value & 0x7F);
    while ((value >>= 7) != 0) buffer[n++] = static_cast<uint8_t>(0x80 | (value & 0x7F));
    while (n > 0) out.push_back(buffer[--n]);
}

// Format 0, 96 ticks per quarter note, 500,000 us per quarter (one tick = 5208.33 us).
std::vector<uint8_t> make_smf(const std::vector<TrackEvent>& events)
{
    std::vector<uint8_t> track;
    put_vlq(track, 0);
    const uint8_t tempo[] = { 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20 };
    track.insert(track.end(), tempo, tempo + sizeof(tempo));
    uint32_t last = 0;
    for (const TrackEvent& e : events) {
        put_vlq(track, e.tick - last);
        last = e.tick;
        track.insert(track.end(), e.bytes.begin(), e.bytes.end());
    }
    put_vlq(track, 0);
    track.push_back(0xFF);
    track.push_back(0x2F);
    track.push_back(0x00);
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    uint32_t length = static_cast<uint32_t>(track.size());
    file.push_back(static_cast<uint8_t>(length >> 24));
    file.push_back(static_cast<uint8_t>(length >> 16));
    file.push_back(static_cast<uint8_t>(length >> 8));
    file.push_back(static_cast<uint8_t>(length));
    file.insert(file.end(), track.begin(), track.end());
    return file;
}

struct LoadedSong {
    std::shared_ptr<Song> song;
    std::shared_ptr<engine::PlaybackSong> playback;
};

LoadedSong load(const std::vector<TrackEvent>& events)
{
    LoadedSong result;
    result.song = std::make_shared<Song>();
    MemorySource source(make_smf(events));
    LoadError error;
    bool ok = load_song(source, LoadOptions(), *result.song, error);
    check(ok, "fixture song loads");
    result.playback = engine::make_playback_song(*result.song, "memory.mid", result.song);
    return result;
}

// Bank/volume/program state, four notes on channel 0 (one every 96 ticks,
// held 48 ticks), a SysEx, and one note on channel 1.
std::vector<TrackEvent> basic_events()
{
    return {
        { 0, { 0xB0, 0x07, 100 } },
        { 0, { 0xC0, 5 } },
        { 0, { 0x90, 60, 100 } },
        { 48, { 0x80, 60, 0 } },
        { 96, { 0x90, 62, 100 } },
        { 120, { 0xF0, 0x05, 0x7E, 0x7F, 0x09, 0x01, 0xF7 } },
        { 144, { 0x80, 62, 0 } },
        { 192, { 0x90, 64, 100 } },
        { 192, { 0x91, 40, 90 } },
        { 240, { 0x80, 64, 0 } },
        { 240, { 0x81, 40, 0 } },
        { 288, { 0x90, 65, 100 } },
        { 336, { 0x80, 65, 0 } },
    };
}

// A dense burst: `count` notes on channel 0, one tick apart.
std::vector<TrackEvent> dense_events(int count)
{
    std::vector<TrackEvent> events;
    for (int i = 0; i < count; ++i) {
        uint8_t key = static_cast<uint8_t>(36 + (i % 48));
        events.push_back({ static_cast<uint32_t>(i), { 0x90, key, 100 } });
        events.push_back({ static_cast<uint32_t>(i + 2), { 0x80, key, 0 } });
    }
    std::sort(events.begin(), events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    return events;
}

// ---------------------------------------------------------------- output

struct Sent {
    int64_t time;
    bool worker;
    platform::RecordedMessage::Kind kind;
    uint32_t packed;
    std::vector<uint8_t> bytes;
};

// The recording output plus virtual send cost, the sending party and the
// virtual time of every send; optionally fails the Nth short send.
class TestOutput : public platform::RecordingMidiOutput {
public:
    explicit TestOutput(lockstep::LockStepEngineServices* services, int64_t cost = 0)
        : services_(services), cost_(cost) { open(0); }

    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (before_send) before_send(static_cast<int>(sent.size()) + 1);
        if (fail_at_ > 0 && ++short_sends_ == fail_at_)
            return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "Injected send failure.");
        platform::OutputStatus status = RecordingMidiOutput::send_short(packed);
        log(platform::RecordedMessage::Short, packed, std::vector<uint8_t>());
        if (services_ != nullptr) {
            // The first send may cost more than the others (a stall that leaves a backlog behind it).
            // cost_every > 1 charges the cost for every cost_every-th send only, a send faster than the
            // virtual clock's one microsecond.)
            services_->advance(first_send_cost >= 0 && sent.size() == 1 ? first_send_cost
                : (cost_every <= 1 || sent.size() % static_cast<size_t>(cost_every) == 0 ? cost_ : 0));
        }
        return status;
    }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override
    {
        size_t before = messages.size();
        platform::OutputStatus status = RecordingMidiOutput::send_long(fragment);
        if (messages.size() > before) log(platform::RecordedMessage::Long, 0, messages.back().bytes);
        if (services_ != nullptr) services_->advance(cost_);
        return status;
    }
    platform::OutputStatus reset() override
    {
        log(platform::RecordedMessage::Reset, 0, std::vector<uint8_t>());
        return RecordingMidiOutput::reset();
    }
    platform::OutputStatus panic() override
    {
        panics++;
        return RecordingMidiOutput::panic();
    }

    // the call form of the engine's shortcut (MidiOutput::direct_short_call), offered inside a batch when
    // offer_call is set. The entry point records the message as send_short does; it answers 67 (busy) for the
    // busy_at_-th direct call and 11 where send_short would fail, both without sending, so the default finish (the
    // ordinary send) completes those messages.
#if defined(_WIN32)
    static uint32_t __stdcall call_entry(uint32_t first, uint32_t second, uintptr_t third, uintptr_t message, uintptr_t last)
#else
    static uint32_t call_entry(uint32_t first, uint32_t second, uintptr_t third, uintptr_t message, uintptr_t last)
#endif
    {
        TestOutput* self = reinterpret_cast<TestOutput*>(third);
        if (first != 7 || second != 0x3C7 || last != 0) ++self->bad_call_arguments;
        ++self->direct_calls;
        if (self->busy_at_ > 0 && self->direct_calls == self->busy_at_) return 67;
        if (self->fail_at_ > 0 && self->short_sends_ + 1 == self->fail_at_) return 11;
        self->send_short(static_cast<uint32_t>(message));
        return 0;
    }
    void begin_send_batch() override { in_batch_ = true; }
    void end_send_batch() override { in_batch_ = false; }
    bool direct_short_call(DirectShortCall& call) const override
    {
        if (!offer_call || !in_batch_) return false;
        ++call_offers;
        call.function = &call_entry;
        call.first = 7;
        call.second = 0x3C7;
        call.third = reinterpret_cast<uintptr_t>(this);
        call.stop = &stop_word;
        call.stopMask = 0x80000000u;
        return true;
    }
    bool finish_direct_short_call(uint32_t packed, uint32_t answer, platform::OutputStatus& failure) override
    {
        ++finishes;
        return RecordingMidiOutput::finish_direct_short_call(packed, answer, failure);
    }
    // the first form of the shortcut (MidiOutput::direct_short_entry, a bare entry point as KDMAPI gives),
    // offered inside a batch when offer_entry is set; it records the message as send_short does. One output at a time.
    static TestOutput*& entry_target() { static TestOutput* target = nullptr; return target; }
#if defined(_WIN32)
    static void __stdcall short_entry(unsigned long message)
#else
    static void short_entry(unsigned long message)
#endif
    {
        TestOutput* self = entry_target();
        ++self->entry_calls;
        self->send_short(static_cast<uint32_t>(message));
    }
    DirectShortEntry direct_short_entry() const override
    {
        if (!offer_entry || !in_batch_) return nullptr;
        entry_target() = const_cast<TestOutput*>(this);
        return &short_entry;
    }
    // with take_groups the output asks for the group hand-over. group_take_limit 0 = the interface's
    // default (a loop over try_send_short); k > 0 = at most k messages of a call are taken and the rest come back.
    bool takes_short_groups() const override { return take_groups; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override
    {
        ++group_calls;
        group_messages += static_cast<int>(count);
        if (static_cast<int>(count) > group_largest) group_largest = static_cast<int>(count);
        if (group_take_limit <= 0) return platform::MidiOutput::try_send_short_group(packed, count, processed, failure);
        for (uint32_t i = 0; i < count && i < static_cast<uint32_t>(group_take_limit); ++i) {
            if (!try_send_short(packed[i], failure)) return false;
            processed = i + 1;
        }
        return true;
    }
    bool take_groups = false;
    int group_take_limit = 0;
    int group_calls = 0, group_messages = 0, group_largest = 0;
    bool offer_entry = false;
    int entry_calls = 0;
    // (option 1): with `timed` the output asks for due times and records each (the due clock reading and the clock
    // when it arrived); the message is then recorded as send_short does.
    bool timed = false;
    struct DueRecord { int64_t due, arrived; uint32_t packed; };
    std::vector<DueRecord> dues;
    bool takes_due_times() const override { return timed && in_batch_; }
    bool try_send_short_due(uint32_t packed, int64_t due, platform::OutputStatus& failure) override
    {
        dues.push_back({ due, services_ != nullptr ? services_->now() : 0, packed });
        return try_send_short(packed, failure);
    }
    int cost_every = 1;
    bool offer_call = false;
    bool in_batch_ = false;
    mutable int call_offers = 0;
    int direct_calls = 0, finishes = 0, bad_call_arguments = 0, busy_at_ = 0;
    std::atomic<uint32_t> stop_word{ 0 };

    std::vector<Sent> sent;
    int panics = 0;
    int fail_at_ = 0;
    int64_t first_send_cost = -1;
    std::function<void(int)> before_send;   // called on the sending thread with the number of the send about to happen

    int count_short(uint32_t packed) const
    {
        int n = 0;
        for (const Sent& s : sent) if (s.kind == platform::RecordedMessage::Short && s.packed == packed) ++n;
        return n;
    }
    int count_status(uint8_t statusHigh) const
    {
        int n = 0;
        for (const Sent& s : sent)
            if (s.kind == platform::RecordedMessage::Short && (s.packed & 0xF0) == statusHigh) ++n;
        return n;
    }
    const Sent* first_short(uint32_t packed) const
    {
        for (const Sent& s : sent) if (s.kind == platform::RecordedMessage::Short && s.packed == packed) return &s;
        return nullptr;
    }

private:
    void log(platform::RecordedMessage::Kind kind, uint32_t packed, std::vector<uint8_t> bytes)
    {
        Sent s;
        s.time = services_ != nullptr ? services_->now() : 0;
        s.worker = services_ != nullptr && services_->on_worker_thread();
        s.kind = kind;
        s.packed = packed;
        s.bytes = std::move(bytes);
        sent.push_back(std::move(s));
    }
    lockstep::LockStepEngineServices* services_;
    int64_t cost_;
    int short_sends_ = 0;
};

uint32_t msg(uint8_t a, uint8_t b, uint8_t c = 0) { return a | (static_cast<uint32_t>(b) << 8) | (static_cast<uint32_t>(c) << 16); }

// One engine under lock-step time with event counters.
struct Rig {
    std::shared_ptr<lockstep::LockStepEngineServices> services_owner;
    lockstep::LockStepEngineServices& services;
    std::shared_ptr<TestOutput> output_owner;
    TestOutput& output;
    PlaybackEngine engine;
    std::atomic<int> ended{ 0 };
    std::atomic<int> failed{ 0 };
    EngineError failure;
    std::vector<int32_t> sent_indices;

    // `observe` false leaves the send observer unset, which lets the engine send straight from the stored events
    // (the fast path of register entry DD-065).
    explicit Rig(int64_t cost = 0, bool observe = true)
        : services_owner(std::make_shared<lockstep::LockStepEngineServices>()), services(*services_owner),
          output_owner(std::make_shared<TestOutput>(services_owner.get(), cost)), output(*output_owner),
          engine(services_owner)
    {
        engine.set_playback_ended_handler([this] { ended++; });
        engine.set_playback_failed_handler([this](const EngineError& e) { failure = e; failed++; });
        if (observe)
            engine.set_send_observer([this](const models::EventView& e) { sent_indices.push_back(e.event_index()); });
    }
    EngineError start(const LoadedSong& song, ProcessingMode mode, int64_t at = 0, bool paused = false,
        bool continuation = false)
    {
        EngineError error;
        services.command([&] { error = engine.start(song.playback, output_owner, mode, at, paused, continuation); });
        return error;
    }
    EngineError run(const std::function<EngineError()>& command)
    {
        EngineError error;
        services.command([&] { error = command(); });
        return error;
    }
    void play_to_end() { check(services.run_until_idle(), "run_until_idle finishes"); }
};

// ---------------------------------------------------------------- scenarios

void test_time_conversion()
{
    g_scenario = "time";
    engine::TimeConversion qpc(10000000);
    check(qpc.microseconds_to_ticks(1234567) == 12345670, "us->ticks at 10 MHz");
    check(qpc.ticks_to_microseconds(12345679) == 1234567, "ticks->us truncates");
    check(qpc.ticks_to_microseconds(-15) == -1, "negative ticks truncate toward zero");
    engine::TimeConversion odd(3579545);
    check(odd.microseconds_to_ticks(1000000) == 3579545 && odd.microseconds_to_ticks(999999) == 3579541,
        "split quotient/remainder formula");
    bool overflow = false;
    try { qpc.microseconds_to_ticks(models::kInt64Max); }
    catch (const models::ModelException& e) { overflow = std::string(e.type) == "OverflowException"; }
    check(overflow, "checked overflow raises OverflowException");
    engine::TimeConversion huge(10000000000000LL);  // decimal branch
    check(huge.microseconds_to_ticks(3) == 30000000, "decimal branch us->ticks");
    check(huge.ticks_to_microseconds(30000001) == 3, "decimal branch ticks->us");

    // Register entry DD-066: the due threshold is exactly the largest time whose tick count is not above `ticks`.
    bool thresholdExact = true;
    int64_t unused;
    for (int64_t frequency : { int64_t(1000000), int64_t(3579545), int64_t(10000000), int64_t(14318180), int64_t(1000000000),
                               int64_t(2500000000LL), int64_t(7), int64_t(999999), int64_t(1000001) }) {
        engine::TimeConversion conversion(frequency);
        uint64_t seed = 88172645463325252ull ^ static_cast<uint64_t>(frequency);
        for (int sample = 0; sample < 4000; ++sample) {
            seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
            int64_t ticks = sample < 200 ? sample : static_cast<int64_t>(seed % (sample < 2000 ? 100000000ull : 9000000000000ull));
            int64_t latest;
            if (!conversion.latest_microseconds_due(ticks, latest)) { thresholdExact = false; break; }
            if (conversion.microseconds_to_ticks(latest) > ticks) thresholdExact = false;
            if (latest < models::kInt64Max / 1000000 && conversion.microseconds_to_ticks(latest + 1) <= ticks) thresholdExact = false;
        }
    }
    check(thresholdExact, "latest_microseconds_due is the exact inverse of microseconds_to_ticks");

    // the multiply-shift divider equals the division for every divisor class (powers of two, odd,
    // even, near 2^32 and 2^62) at small numbers, every multiple of the divisor +-1 near the samples, the top of the
    // 64-bit range and random numbers; the inline ticks_to_microseconds equals the former code (value or overflow)
    // for the clock frequencies in use and odd ones, at the same kinds of inputs plus negative ones and both sides of
    // the fast-path limit.
    bool dividerExact = true;
    {
        uint64_t seed = 0x9E3779B97F4A7C15ull;
        auto next = [&]() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
        std::vector<uint64_t> divisors = { 1, 2, 3, 5, 7, 10, 25, 641, 1000, 1000000, 3579545, 10000000, 14318180,
            24000000, 1000000000, 2500000000ull, 4294967295ull, 4294967296ull, 4294967297ull, 9223372036854ull,
            (1ull << 62) - 1, (1ull << 62) + 1 };
        for (int i = 0; i < 200; ++i) divisors.push_back(1 + next() % (1ull << (1 + i % 62)));
        for (uint64_t d : divisors) {
            engine::TimeConversion::Divider divider;
            divider.prepare(d);
            auto same = [&](uint64_t n) { if (divider.divide(n) != n / d) dividerExact = false; };
            for (uint64_t n = 0; n < 3000; ++n) same(n);
            for (uint64_t n = ~0ull; n > ~0ull - 3000; --n) same(n);
            for (int i = 0; i < 3000; ++i) {
                uint64_t n = next();
                same(n);
                uint64_t k = n / d;
                if (k > 0) { same(k * d - 1); same(k * d); if (k * d + 1 != 0) same(k * d + 1); }
            }
        }
    }
    check(dividerExact, "the multiply-shift divider equals 64-bit division");
    bool conversionSame = true;
    {
        uint64_t seed = 0x2545F4914F6CDD1Dull;
        auto next = [&]() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
        auto outcome = [](const engine::TimeConversion& c, int64_t t, bool fast, int64_t& value) {
            try { value = fast ? c.ticks_to_microseconds(t) : c.ticks_to_microseconds_general(t); return true; }
            catch (const models::ModelException&) { value = 0; return false; }
        };
        for (int64_t frequency : { int64_t(1), int64_t(3), int64_t(7), int64_t(1000), int64_t(250000), int64_t(999999),
                 int64_t(1000000), int64_t(1000001), int64_t(2000000), int64_t(3579545), int64_t(10000000),
                 int64_t(14318180), int64_t(24000000), int64_t(1000000000), int64_t(2500000000LL), int64_t(1LL << 32),
                 int64_t(9223372036854LL), int64_t(9223372036855LL), int64_t(10000000000000LL) }) {
            engine::TimeConversion c(frequency);
            auto same = [&](int64_t t) {
                int64_t a = 0, b = 0;
                bool okA = outcome(c, t, true, a), okB = outcome(c, t, false, b);
                if (okA != okB || a != b) conversionSame = false;
            };
            for (int64_t t = -3000; t < 3000; ++t) same(t);
            for (int64_t t = models::kInt64Max; t > models::kInt64Max - 2000; --t) same(t);
            for (int64_t t = models::kInt64Min; t < models::kInt64Min + 2000; ++t) same(t);
            for (int i = 0; i < 20000; ++i) {
                const uint64_t r = next();
                int64_t t = static_cast<int64_t>((r >> (i % 64)) & static_cast<uint64_t>(models::kInt64Max));
                if (i & 1) t = -t;
                same(t);
                // around multiples of the frequency, and around where the product with 1e6 leaves 64 bits
                int64_t k = (t < 0 ? -t : t) / frequency;
                if (k < models::kInt64Max / frequency) { same(k * frequency - 1); same(k * frequency); same(k * frequency + 1); }
                const int64_t jitter = static_cast<int64_t>(r % 4096) - 2048;
                const int64_t edge = models::kInt64Max / 1000000 + jitter;
                if (frequency <= models::kInt64Max / (edge + 1)) {
                    same(edge * frequency - 1); same(edge * frequency); same(edge * frequency + 1);
                }
                same(edge);
                if (1000000 % frequency == 0 && frequency != 1000000)
                    same(models::kInt64Max / (1000000 / frequency) + jitter);
            }
        }
    }
    check(conversionSame, "the inline ticks_to_microseconds equals the former conversion for every input tested");
    check(!qpc.latest_microseconds_due(-1, unused) && !huge.latest_microseconds_due(5, unused) &&
        !qpc.latest_microseconds_due(models::kInt64Max / 1000000, unused),
        "the threshold is not offered where 64-bit arithmetic cannot give it");
    {   // the multiply-high threshold and the fixed quotients equal the former divisions
        const int64_t frequencies[] = { 1, 3, 60, 125, 1000, 1193182, 3579545, 10000000, 3187484000ll, 2400000000ll,
            999999937ll, 1000000, 7, 500000, 1ll << 33, models::kInt64Max / 1000000 };
        bool dueSame = true, quotientsSame = true;
        uint64_t state = 0x9E3779B97F4A7C15ull;
        for (int64_t f : frequencies) {
            engine::TimeConversion c(f);
            quotientsSame = quotientsSame && c.frequency_over_60() == f / 60 && c.frequency_over_100() == f / 100 &&
                c.frequency_over_125() == f / 125 && c.frequency_over_500000() == f / 500000;
            const int64_t top = models::kInt64Max / 1000000 - 2;
            for (int i = 0; i < 200000 && dueSame; ++i) {
                state ^= state << 13; state ^= state >> 7; state ^= state << 17;
                int64_t t = i < 1000 ? i : (i < 2000 ? top - (i - 1000) : static_cast<int64_t>(state % static_cast<uint64_t>(top + 1)));
                if (i >= 2000 && (i & 1)) t = static_cast<int64_t>(state % 100000000000ull);   // counter values seen in use
                int64_t got = -1;
                if (!c.latest_microseconds_due(t, got) || got != ((t + 1) * 1000000 - 1) / f) dueSame = false;
            }
        }
        check(dueSame, "latest_microseconds_due's multiply equals the former division for every counter value tested");
        check(quotientsSame, "the fixed frequency quotients equal the divisions at the uses");
    }
}

void test_play_to_end()
{
    g_scenario = "queue play to end";
    LoadedSong song = load(basic_events());
    Rig rig;
    check(rig.engine.state() == PlaybackState::Stopped, "starts stopped");
    EngineError error = rig.start(song, ProcessingMode::Queue);
    check(error.ok(), "start succeeds");
    check(rig.engine.state() == PlaybackState::Playing, "playing after start");
    check(rig.engine.has_live_worker(), "worker alive");
    // The first Start has no previous output to reset (v1 Stop sees _output == null).
    check(rig.output.panics == 0, "first start sends no reset");
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed, "completed");
    check(rig.ended.load() == 1 && rig.failed.load() == 0, "PlaybackEnded raised once");
    check(!rig.engine.has_live_worker(), "worker exited");
    PlaybackSnapshot s = rig.engine.snapshot();
    check(s.processed_events == song.song->store.count(), "every event processed");
    check(s.dropped_events == 0, "nothing dropped");
    check(s.playback_microseconds == song.song->duration_us, "transport frozen at the end");
    const Sent* noteOn = rig.output.first_short(msg(0x90, 62, 100));
    check(noteOn != nullptr && noteOn->time == 500000 && noteOn->worker, "second note sent at 500 ms by the worker");
    const Sent* last = rig.output.first_short(msg(0x80, 65, 0));
    check(last != nullptr && last->time == 1750000, "last note-off at 1.75 s");
    bool sysex = false;
    for (const Sent& m : rig.output.sent)
        if (m.kind == platform::RecordedMessage::Long && m.bytes.size() == 6 && m.bytes[0] == 0xF0 && m.bytes[5] == 0xF7)
            sysex = true;
    check(sysex, "SysEx delivered as one F0...F7 packet");
    check(static_cast<int64_t>(rig.sent_indices.size()) == song.song->store.count(), "observer saw every send");
    check(rig.services.spins() == 0, "no spin needed under the lock-step waiter");
}

void test_stop_restart_chase()
{
    g_scenario = "stop/restart chase";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(600000);
    size_t before = rig.output.sent.size();
    EngineError error = rig.run([&] { return rig.engine.stop(); });
    check(error.ok(), "stop succeeds");
    check(rig.engine.state() == PlaybackState::Stopped, "stopped");
    check(!rig.engine.has_live_worker(), "worker joined");
    // The stopped worker resets and silences on its own thread.
    bool workerReset = false;
    for (size_t i = before; i < rig.output.sent.size(); ++i)
        if (rig.output.sent[i].kind == platform::RecordedMessage::Reset && rig.output.sent[i].worker) workerReset = true;
    check(workerReset, "worker exit resets the output");
    check(rig.ended.load() == 0, "a stop is not an end");

    rig.output.sent.clear();
    error = rig.start(song, ProcessingMode::Queue, 1000000);
    check(error.ok(), "restart at 1 s");
    rig.play_to_end();
    // Chase restores program and volume before the first note at the new position.
    size_t program = rig.output.sent.size(), volume = rig.output.sent.size(), firstNote = rig.output.sent.size();
    for (size_t i = 0; i < rig.output.sent.size(); ++i) {
        const Sent& m = rig.output.sent[i];
        if (m.kind != platform::RecordedMessage::Short || !m.worker) continue;
        if (m.packed == msg(0xC0, 5) && program == rig.output.sent.size()) program = i;
        if (m.packed == msg(0xB0, 7, 100) && volume == rig.output.sent.size()) volume = i;
        if ((m.packed & 0xF0) == 0x90 && firstNote == rig.output.sent.size()) firstNote = i;
    }
    check(program < firstNote && volume < firstNote, "chase precedes the first note after restart");
    check(rig.output.count_short(msg(0x90, 60, 100)) == 0, "notes before the position are not replayed");
    check(rig.engine.state() == PlaybackState::Completed, "restart completes");
}

void test_pause_resume_classic()
{
    g_scenario = "pause/resume classic";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(700000);
    EngineError error = rig.run([&] { return rig.engine.pause(); });
    check(error.ok(), "pause succeeds");
    check(rig.engine.state() == PlaybackState::Paused, "paused");
    check(rig.engine.has_live_worker() && rig.services.worker_parked_untimed(), "replacement worker waits while paused");
    PlaybackSnapshot paused = rig.engine.snapshot();
    check(paused.playback_microseconds == 700000, "pause freezes the transport");
    rig.services.run_until(5000000);
    check(rig.engine.snapshot().playback_microseconds == 700000, "time does not move the paused transport");
    rig.run([&] { rig.engine.resume(); return EngineError(); });
    check(rig.engine.state() == PlaybackState::Playing, "resumed");
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1, "completes after resume");
    const Sent* last = rig.output.first_short(msg(0x80, 65, 0));
    check(last != nullptr && last->time == 1750000 + 4300000, "remaining events shifted by the pause");
}

void test_seek_classic()
{
    g_scenario = "seek classic";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(300000);
    EngineError error = rig.run([&] { return rig.engine.seek(1400000); });
    check(error.ok(), "seek succeeds");
    check(rig.engine.state() == PlaybackState::Playing, "still playing after seek");
    rig.play_to_end();
    check(rig.output.count_short(msg(0x90, 62, 100)) == 0 && rig.output.count_short(msg(0x90, 64, 100)) == 0,
        "events between the old and new position are skipped");
    check(rig.output.count_short(msg(0x90, 65, 100)) == 1, "events after the target play");
    check(rig.engine.state() == PlaybackState::Completed, "completes after seek");
    // Stopped seek only moves the position.
    rig.run([&] { return rig.engine.seek(250000); });
    check(rig.engine.state() == PlaybackState::Stopped && rig.engine.snapshot().playback_microseconds == 250000,
        "seek while stopped moves the position only");
}

void test_drop_mode()
{
    g_scenario = "drop newest";
    LoadedSong song = load(dense_events(200));
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
    rig.engine.set_queue_length_limit(4);
    rig.engine.set_overflow_policy(OverflowPolicy::DropNewest);
    rig.start(song, ProcessingMode::Drop);
    rig.play_to_end();
    PlaybackSnapshot s = rig.engine.snapshot();
    check(rig.engine.state() == PlaybackState::Completed, "drop run completes");
    check(s.dropped_events > 0, "a finite queue drops under pressure");
    check(s.processed_events + s.dropped_events == song.song->store.count(), "every event is processed or dropped");
    check(s.maximum_queue_length >= 4, "the queue fills to its limit (releases may exceed it as soft-limit traffic)");
    check(rig.output.count_status(0x80) >= rig.output.count_status(0x90) - 1, "releases are protected");

    g_scenario = "drop oldest complete note";
    Rig rig2;
    rig2.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
    rig2.engine.set_queue_length_limit(6);
    rig2.engine.set_overflow_policy(OverflowPolicy::DropOldestCompleteNote);
    rig2.start(song, ProcessingMode::Drop);
    rig2.play_to_end();
    PlaybackSnapshot s2 = rig2.engine.snapshot();
    check(rig2.engine.state() == PlaybackState::Completed && s2.dropped_events > 0, "complete-note eviction drops");
    check(s2.processed_events + s2.dropped_events == song.song->store.count(), "counts conserved");
    check(rig2.output.count_status(0x90) == rig2.output.count_status(0x80), "every sent attack has its release");

    g_scenario = "drop age limit clear";
    Rig rig3;
    rig3.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
    rig3.engine.set_queue_age_limit_enabled(true);
    rig3.engine.set_queue_age_limit_microseconds(50000);
    rig3.engine.set_overflow_policy(OverflowPolicy::ClearBufferAndCatchUp);
    rig3.start(song, ProcessingMode::Drop);
    rig3.play_to_end();
    PlaybackSnapshot s3 = rig3.engine.snapshot();
    check(rig3.engine.state() == PlaybackState::Completed && s3.dropped_events > 0, "age limit clears the buffer");
    check(rig3.output.panics > 1, "clearing panics the output");

    g_scenario = "virtual forward";
    Rig rig4;
    rig4.engine.set_simulate_slowdown(false);
    rig4.engine.set_apply_queue_limit_without_slowdown(true);
    rig4.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
    rig4.engine.set_queue_length_limit(3);
    rig4.engine.set_overflow_policy(OverflowPolicy::DropIncomingCompleteNotes);
    rig4.start(song, ProcessingMode::Drop);
    rig4.play_to_end();
    PlaybackSnapshot s4 = rig4.engine.snapshot();
    check(s4.virtual_queue_active && s4.dropped_events > 0, "forward-only virtual queue drops");
    check(s4.virtual_maximum_queue_length >= 3, "virtual queue fills to its limit (safety admissions may exceed it)");
    check(s4.processed_events + s4.dropped_events == song.song->store.count(), "virtual counts conserved");
}

// DD-041: the overflow-time Clear buffer (finite queue full, policy Clear buffer) filters the skipped events of a
// muted channel instead of counting them as dropped, as the waiting-time Clear buffer always did.
void test_clear_buffer_filters_muted_channel()
{
    g_scenario = "clear buffer with a muted channel (DD-041)";
    std::vector<TrackEvent> events;
    int channelZero = 0;
    for (int i = 0; i < 200; ++i) {
        uint8_t key = static_cast<uint8_t>(36 + (i % 48));
        events.push_back({ static_cast<uint32_t>(i), { 0x90, key, 100 } });
        events.push_back({ static_cast<uint32_t>(i + 2), { 0x80, key, 0 } });
        events.push_back({ static_cast<uint32_t>(i), { 0x91, key, 100 } });
        events.push_back({ static_cast<uint32_t>(i + 2), { 0x81, key, 0 } });
        channelZero += 2;
    }
    std::stable_sort(events.begin(), events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    LoadedSong song = load(events);
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
    rig.engine.set_queue_length_limit(4);
    rig.engine.set_overflow_policy(OverflowPolicy::ClearBufferAndCatchUp);
    EngineError e = rig.engine.set_channel_enabled(1, false);
    check(e.ok(), "channel 2 muted before the start");
    rig.start(song, ProcessingMode::Drop);
    rig.play_to_end();
    PlaybackSnapshot s = rig.engine.snapshot();
    check(rig.engine.state() == PlaybackState::Completed && s.dropped_events > 0 && rig.output.panics > 1,
        "the full queue was cleared at least once");
    check(rig.output.count_status(0x91) == 0 && rig.output.count_status(0x81) == 0, "nothing of the muted channel is sent");
    check(s.processed_events + s.dropped_events == channelZero,
        "every event of the audible channel is processed or dropped, and none of the muted channel is counted");
}

void test_start_errors()
{
    g_scenario = "start errors";
    LoadedSong song = load(basic_events());
    Rig rig;
    EngineError e = rig.engine.start(nullptr, rig.output_owner, ProcessingMode::Queue);
    check(e.type == "ArgumentNullException" && e.message == "No song was supplied to start playback.",
        "null song text");
    rig.engine.set_simulate_slowdown(false);
    rig.engine.set_apply_queue_limit_without_slowdown(true);
    rig.engine.set_queue_age_limit_enabled(true);
    e = rig.engine.start(song.playback, rig.output_owner, ProcessingMode::Drop);
    check(e.type == "InvalidOperationException" &&
        e.message == "Queue waiting-time limits require a retained delayed queue and cannot be combined with forward-only admission.",
        "age limit with forward-only admission");
    rig.engine.set_queue_age_limit_enabled(false);
    rig.engine.set_overflow_policy(OverflowPolicy::DropOldest);
    e = rig.engine.start(song.playback, rig.output_owner, ProcessingMode::Drop);
    check(e.message == "This overflow policy can remove MIDI that was already sent. Turn on Simulate slowdown, or choose Drop incoming complete notes or Drop newest events.",
        "forward-only policy text");
    check(rig.engine.state() == PlaybackState::Stopped, "refused start leaves the engine stopped");
}

void test_failure_event()
{
    g_scenario = "send failure";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.output.fail_at_ = 3;  // the third short message (the first Start sends no reset)
    rig.start(song, ProcessingMode::Queue);
    rig.play_to_end();
    check(rig.failed.load() == 1 && rig.ended.load() == 0, "PlaybackFailed raised once");
    check(rig.failure.type == "InvalidOperationException" && rig.failure.message == "Injected send failure.",
        "failure carries the output's exception type and text");
    check(rig.engine.state() == PlaybackState::Stopped, "failure stops playback");
    check(rig.output.panics == 1, "worker failure panics the output once");
}

void test_overrides_and_disabled_channels()
{
    g_scenario = "overrides";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.engine.set_channel_monitoring(true);
    EngineError e = rig.engine.set_channel_override(0, ChannelAttribute::Volume, 50);
    check(e.ok(), "override accepted");
    e = rig.engine.set_channel_override(0, ChannelAttribute::Volume, 200);
    check(e.type == "ArgumentOutOfRangeException", "override range checked");
    e = rig.engine.set_channel_enabled(1, false);
    check(e.ok() && !rig.engine.is_channel_enabled(1), "channel 1 disabled without a worker");
    rig.start(song, ProcessingMode::Queue);
    rig.play_to_end();
    check(rig.output.count_short(msg(0xB0, 7, 50)) == 1, "forced volume sent once");
    check(rig.output.count_short(msg(0xB0, 7, 100)) == 0, "source volume suppressed");
    check(rig.output.count_short(msg(0x91, 40, 90)) == 0, "disabled channel filtered");
    std::shared_ptr<const engine::ChannelPlaybackSnapshot> channels = rig.engine.channel_snapshot();
    check(channels != nullptr, "channel monitoring publishes a snapshot");
    if (channels) {
        check(channels->channels[0].volume == 50 && channels->channels[0].forced_volume == 50,
            "monitor shows the forced value");
        check(channels->channels[0].override_suppressed_events == 1, "suppressed source event counted");
        check(!channels->channels[1].enabled && channels->channels[1].muted_filtered_events == 2,
            "muted channel and its filtered events");
        check(channels->channels[0].program == 5, "program tracked");
    }
    check(rig.engine.snapshot().processed_events == song.song->store.count() - 3, "filtered events are not processed");

    g_scenario = "override while stopped";
    rig.output.sent.clear();
    e = rig.engine.set_channel_override(2, ChannelAttribute::Program, 7);
    check(e.ok() && rig.output.count_short(msg(0xC2, 7)) == 1 && !rig.output.sent.back().worker,
        "with no worker the override is sent at once on the control thread");
    e = rig.engine.chase_latest_source_channel_attribute(1, ChannelAttribute::Volume);
    check(e.type == "InvalidOperationException" && e.message == "Enable this MIDI channel before restoring its source value.",
        "chase on a disabled channel");
    e = rig.engine.chase_latest_source_channel_attribute(0, ChannelAttribute::Pan);
    check(e.message == "No source MIDI value for this channel attribute exists at the current position.",
        "chase without a source value");
    e = rig.engine.set_channel_override(0, ChannelAttribute::Volume, engine::ChannelOverrideState::kAutoValue);
    check(e.ok() && rig.engine.channel_override(0, ChannelAttribute::Volume) == engine::ChannelOverrideState::kAutoValue,
        "override cleared");
    rig.output.sent.clear();
    e = rig.engine.chase_latest_source_channel_attribute(0, ChannelAttribute::Volume);
    check(e.ok() && rig.output.count_short(msg(0xB0, 7, 100)) == 1, "chase restores the source volume");
    e = rig.engine.set_channel_enabled(1, true);
    check(e.ok() && rig.engine.is_channel_enabled(1), "channel re-enabled");
}

void test_live_controls_while_playing()
{
    g_scenario = "live controls";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    std::atomic<int> completions(0);
    EngineError controlError;
    rig.run([&] {
        return rig.engine.send_explicit_channel_attribute(3, ChannelAttribute::Pan, 10,
            [&](const EngineError& error) { controlError = error; completions++; });
    });
    rig.run([&] { return rig.engine.set_channel_enabled(0, false); });
    rig.play_to_end();
    check(completions.load() == 1 && controlError.ok(), "queued control completes at the worker boundary");
    check(rig.output.count_short(msg(0xB3, 10, 10)) == 1, "explicit attribute sent");
    check(rig.output.count_short(msg(0xB0, 64, 0)) == 1 && rig.output.count_short(msg(0xB0, 123, 0)) >= 1,
        "disabling a channel silences it");
    check(rig.output.count_short(msg(0x90, 62, 100)) == 0, "notes on the disabled channel are filtered");
}

// One pitch retriggered every tick: interval gates must merge the repeats.
std::vector<TrackEvent> repeated_pitch_events(int count)
{
    std::vector<TrackEvent> events;
    for (int i = 0; i < count; ++i) {
        events.push_back({ static_cast<uint32_t>(2 * i), { 0x90, 60, 100 } });
        events.push_back({ static_cast<uint32_t>(2 * i + 1), { 0x80, 60, 0 } });
    }
    return events;
}

void test_gates()
{
    LoadedSong song = load(dense_events(120));
    LoadedSong repeated = load(repeated_pitch_events(60));

    g_scenario = "per-note gate";
    Rig a;
    a.engine.set_processing_microseconds(40000);
    a.start(repeated, ProcessingMode::PerNoteIntervalGate);
    a.play_to_end();
    PlaybackSnapshot sa = a.engine.snapshot();
    check(a.engine.state() == PlaybackState::Completed, "per-note gate completes");
    check(sa.processed_events > 0 && sa.processed_events < repeated.song->store.count(), "per-note gate thins output");
    check(sa.gate_filtered_events > 0, "gate-filtered events counted");
    check(sa.effective_speed_frontier_microseconds > 0, "gate frontier advances");
    for (const Sent& m : a.output.sent)
        if (m.worker && m.kind == platform::RecordedMessage::Short && (m.packed & 0xF0) == 0x90)
            check(m.time % 40000 == 0, "per-note attacks land on interval boundaries");

    g_scenario = "delayed note-off";
    Rig b;
    b.engine.set_processing_microseconds(60000);
    b.start(song, ProcessingMode::DelayedNoteOff);
    b.play_to_end();
    check(b.engine.state() == PlaybackState::Completed && b.ended.load() == 1, "delayed note-off completes");
    check(b.output.count_status(0x90) == b.output.count_status(0x80), "delayed note-off releases every attack");

    g_scenario = "note start rate";
    Rig c;
    c.engine.set_events_per_second(20);
    c.start(song, ProcessingMode::NoteAttackLimit);
    c.play_to_end();
    PlaybackSnapshot sc = c.engine.snapshot();
    check(c.engine.state() == PlaybackState::Completed, "note start gate completes");
    check(sc.musical_limit_rejected_attacks > 0, "note start gate rejects attacks");
    check(c.output.count_status(0x90) == c.output.count_status(0x80), "rejected attacks lose their releases too");

    g_scenario = "output rate";
    Rig d;
    d.engine.set_events_per_second(30);
    d.start(song, ProcessingMode::OutputRateLimit);
    d.play_to_end();
    PlaybackSnapshot sd = d.engine.snapshot();
    check(d.engine.state() == PlaybackState::Completed, "output rate gate completes");
    check(sd.output_rate_rejected_attacks > 0, "output rate gate rejects attacks");
}

void test_service_models()
{
    LoadedSong song = load(dense_events(20));

    g_scenario = "events per second";
    Rig a;
    a.engine.set_service_configuration(ServiceDurationMode::EventsPerSecond, 0, 31250, 100);
    a.start(song, ProcessingMode::Queue);
    a.play_to_end();
    PlaybackSnapshot sa = a.engine.snapshot();
    check(sa.processed_events == song.song->store.count(), "rate-limited queue sends everything");
    std::vector<int64_t> times;
    for (const Sent& m : a.output.sent) if (m.worker && m.kind == platform::RecordedMessage::Short) times.push_back(m.time);
    bool spaced = times.size() > 2;
    for (size_t i = 2; i < times.size(); ++i) if (times[i] - times[i - 1] != 10000) spaced = false;
    check(spaced, "100 events/s spaces completions 10 ms apart");
    check(sa.maximum_lag_microseconds > 0, "lag measured");

    g_scenario = "MIDI bitrate";
    Rig b;
    b.engine.set_service_configuration(ServiceDurationMode::MidiBitrate, 0, 31250, 0);
    b.start(song, ProcessingMode::Queue);
    b.play_to_end();
    times.clear();
    for (const Sent& m : b.output.sent) if (m.worker && m.kind == platform::RecordedMessage::Short) times.push_back(m.time);
    check(times.size() == static_cast<size_t>(song.song->store.count()), "bitrate queue sends everything");
    check(times.size() > 3 && times[3] - times[2] >= 960, "3-byte messages need 960 us at 31,250 bit/s");

    g_scenario = "output-paced timeline";
    Rig c(500);
    c.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 3000, 31250, 0);
    c.engine.set_output_paced_timeline(true);
    c.start(song, ProcessingMode::Queue);
    c.play_to_end();
    check(c.engine.state() == PlaybackState::Completed, "output-paced timeline completes");
    PlaybackSnapshot sc = c.engine.snapshot();
    check(sc.processed_events == song.song->store.count() && sc.current_lag_microseconds == 0,
        "output-paced timeline holds the transport");
}

// the Output-paced timeline allowance. None (0) pauses the song during every send, as before; with an
// allowance, lateness up to it is absorbed (mild overloads keep the song's time) and only the excess makes the song
// slip (heavy overloads), never won back by a faster clock.
// expectations re-derived from first principles. The recorded time of a message is the start of its
// send (real send cost: TestOutput advances the clock after logging) or the end of its simulated service.
struct PacedRun {
    std::vector<int64_t> times;   // every short message at the output, in order
    bool complete = false;        // ended normally, every message sent once, in song order
};

static PacedRun paced_run(const LoadedSong& song, int64_t cost, bool paced, int64_t allowanceUs, bool ordered,
    int64_t simulatedServiceUs)
{
    PacedRun run;
    Rig rig(cost);
    if (ordered) rig.engine.set_preserve_playback_queue_on_pause_seek(true);
    if (simulatedServiceUs > 0) rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, simulatedServiceUs, 31250, 0);
    rig.engine.set_output_paced_timeline(paced);
    rig.engine.set_output_paced_allowance_microseconds(allowanceUs);
    rig.start(song, ProcessingMode::Queue);
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed, "allowance run completes");
    for (const Sent& m : rig.output.sent) if (m.worker && m.kind == platform::RecordedMessage::Short) run.times.push_back(m.time);
    const size_t total = static_cast<size_t>(song.song->store.count());
    bool inOrder = rig.sent_indices.size() == total;
    for (size_t i = 0; inOrder && i < total; ++i) if (rig.sent_indices[i] != static_cast<int32_t>(i)) inOrder = false;
    run.complete = rig.engine.state() == PlaybackState::Completed && run.times.size() == total && inOrder;
    check(run.complete, "allowance run sends every message once, in song order");
    return run;
}

static LoadedSong paced_song(const std::vector<uint32_t>& gapsInTicks)
{
    std::vector<TrackEvent> events;
    uint32_t tick = 0;
    for (size_t i = 0; i < gapsInTicks.size(); ++i) {
        tick += gapsInTicks[i];
        events.push_back({ tick, { 0x90, static_cast<uint8_t>(36 + (i % 48)), 100 } });
    }
    return load(events);
}

static int64_t max_lateness(const std::vector<int64_t>& times, const std::vector<int64_t>& reference)
{
    int64_t late = 0;
    for (size_t i = 0; i < times.size() && i < reference.size(); ++i) late = std::max(late, times[i] - reference[i]);
    return late;
}

// (project decision of 12-10: the Output-paced timeline "is slower enabled than disabled, setting an allowance makes it
// much furthermore slower, although I expected the performance of the alternative timeline mode to be identical to the
// main timeline mode"): the Output-paced timeline with an output that sends fast. No send observer (with one the
// engine decodes every event and the shortcut forms are not asked for), and a send cost of 1 microsecond for every
// fourth send, so that the burst loop's send groups grow beyond one message under the 1 MHz virtual clock. The
// counters show which route ran: holds (two locks and two clock readings around one message), group slips (one lock
// for a whole group) and the output's shortcut calls.
void check_text(bool ok, const std::string& text);   // (defined further down)

struct FastPacedRun {
    std::vector<int64_t> times;
    std::vector<uint32_t> messages;
    int64_t groupSlips = 0, holds = 0;
    int directCalls = 0, entryCalls = 0;
    int clockSamples = 0, clockBackSteps = 0;
    bool complete = false;
};

// form: 0 = the ordinary send, 1 = the call form (direct WinMM, WinMM), 2 = the bare entry point (KDMAPI).
static FastPacedRun fast_paced_run(const LoadedSong& song, bool paced, int64_t allowanceUs, int form)
{
    FastPacedRun run;
    Rig rig(1, false);
    rig.output.cost_every = 4;
    rig.output.offer_call = form == 1;
    rig.output.offer_entry = form == 2;
    rig.engine.set_output_paced_timeline(paced);
    rig.engine.set_output_paced_allowance_microseconds(allowanceUs);
    // The song clock, read before every send (so between any two groups and inside them): it never steps backwards.
    int64_t lastClock = INT64_MIN;
    rig.output.before_send = [&](int) {
        if (!rig.services.on_worker_thread()) return;
        const int64_t clock = rig.engine.snapshot().playback_microseconds;
        if (clock < lastClock) ++run.clockBackSteps;
        lastClock = clock;
        ++run.clockSamples;
    };
    const int64_t slipsBefore = engine::EngineCore::test_output_paced_group_slips();
    const int64_t holdsBefore = engine::EngineCore::test_output_paced_holds();
    rig.start(song, ProcessingMode::Queue);
    rig.play_to_end();
    run.groupSlips = engine::EngineCore::test_output_paced_group_slips() - slipsBefore;
    run.holds = engine::EngineCore::test_output_paced_holds() - holdsBefore;
    run.directCalls = rig.output.direct_calls;
    run.entryCalls = rig.output.entry_calls;
    for (const Sent& m : rig.output.sent)
        if (m.worker && m.kind == platform::RecordedMessage::Short) { run.times.push_back(m.time); run.messages.push_back(m.packed); }
    run.complete = rig.engine.state() == PlaybackState::Completed &&
        run.times.size() == static_cast<size_t>(song.song->store.count()) && rig.output.bad_call_arguments == 0;
    return run;
}

void test_output_paced_fast_output()
{
    // Four blocks of 64 notes, each block due at one moment, 208 ms apart. A block's 64 sends take 16 microseconds.
    std::vector<uint32_t> gaps;
    for (int block = 0; block < 4; ++block) {
        gaps.push_back(block == 0 ? 4 : 40);
        for (int i = 1; i < 64; ++i) gaps.push_back(0);
    }
    const LoadedSong song = paced_song(gaps);
    const int total = 256;
    static const char* const kForm[3] = { "ordinary send", "call form", "entry point" };

    for (int form = 0; form < 3; ++form) {
        g_scenario = std::string("output-paced, fast output (") + kForm[form] + ")";
        auto report = [&](const char* name, const FastPacedRun& r) {
            std::printf("    %s, %s: holds %lld, group slips %lld, call-form calls %d, entry calls %d, clock samples %d (back %d), last block starts at %lld\n",
                kForm[form], name, static_cast<long long>(r.holds), static_cast<long long>(r.groupSlips), r.directCalls, r.entryCalls,
                r.clockSamples, r.clockBackSteps, static_cast<long long>(r.times.size() > 192 ? r.times[192] : -1));
        };
        const FastPacedRun main = fast_paced_run(song, false, 0, form);
        report("main timeline", main);
        check(main.complete && main.times.size() == static_cast<size_t>(total) && main.groupSlips == 0 && main.holds == 0,
            "the main timeline sends everything, no pacing");
        if (!main.complete || main.times.size() != static_cast<size_t>(total)) continue;
        check(main.times[63] - main.times[0] == 15 && main.times[127] - main.times[64] == 15,
            "(a block's 64 sends take 16 microseconds: the output is faster than one message a microsecond)");
        check(main.directCalls == (form == 1 ? total : 0) && main.entryCalls == (form == 2 ? total : 0),
            "(the main timeline sends every message by the shortcut the output offers)");
        check(main.clockSamples == total && main.clockBackSteps == 0, "(the main timeline's song clock never steps backwards)");

        // None: the song waits for every send, summed per group. Every later block starts later by the 16
        // microseconds each block before it took (within 1 a block); nothing is held message by message except the
        // very first message of the playback (nothing is known about the output's speed yet).
        const FastPacedRun none = fast_paced_run(song, true, 0, form);
        report("None", none);
        check(none.complete && none.messages == main.messages, "None: the same messages in the same order");
        if (!none.complete) continue;
        check(none.holds <= 1, "None: no hold around each message (at most the playback's first)");
        check(none.groupSlips >= 4 && none.groupSlips <= total / 4, "None: paced once per group of several messages");
        check(none.directCalls == main.directCalls && none.entryCalls == main.entryCalls,
            "None: the shortcut is used for every message, as on the main timeline");
        bool noneSlips = true;
        for (int block = 1; block < 4; ++block) {
            const int64_t late = none.times[block * 64] - main.times[block * 64];
            if (late < 16 * block - block || late > 16 * block + block) noneSlips = false;
        }
        check(noneSlips, "None: the song is held back by the summed send time of the groups (16 us a block)");
        check(none.times[0] == main.times[0], "None: the first block starts on time");
        check(none.clockSamples == total && none.clockBackSteps == 0, "None: the song clock never steps backwards");

        // An allowance the lateness stays within (at most 16 us late): nothing is done at all. The same times as the
        // main timeline, no shift of the song clock, no hold but the playback's first message, the shortcut throughout.
        const FastPacedRun within = fast_paced_run(song, true, 5000, form);
        report("allowance 5 ms", within);
        check(within.complete && within.messages == main.messages && within.times == main.times,
            "allowance not exceeded: the main timeline's messages at the main timeline's times");
        check(within.groupSlips == 0 && within.holds <= 1,
            "allowance not exceeded: no shift of the song clock and no hold (at most the playback's first message)");
        check(within.directCalls == main.directCalls && within.entryCalls == main.entryCalls,
            "allowance not exceeded: the shortcut is used for every message, as on the main timeline");
        check(within.clockSamples == total && within.clockBackSteps == 0, "allowance not exceeded: the song clock never steps backwards");

        // A small allowance (5 us): only the lateness beyond it holds the song back (16 - 5 = 11 us a block, within 2).
        const FastPacedRun beyond = fast_paced_run(song, true, 5, form);
        report("allowance 5 us", beyond);
        check(beyond.complete && beyond.messages == main.messages, "small allowance: the same messages in the same order");
        if (!beyond.complete) continue;
        check(beyond.holds <= 1 && beyond.groupSlips >= 4 && beyond.groupSlips < none.groupSlips,
            "small allowance: paced per group, and only the groups that end beyond the allowance");
        bool beyondSlips = true;
        for (int block = 1; block < 4; ++block) {
            const int64_t late = beyond.times[block * 64] - main.times[block * 64];
            if (late < 11 * block - 2 * block || late > 11 * block + 2 * block) beyondSlips = false;
        }
        check(beyondSlips, "small allowance: the song is held back by the excess only (11 us a block)");
        check(beyond.directCalls == main.directCalls && beyond.entryCalls == main.entryCalls,
            "small allowance: the shortcut is used for every message");
        check(beyond.clockSamples == total && beyond.clockBackSteps == 0, "small allowance: the song clock never steps backwards");
    }
}

// Pause, Resume, Seek and a speed change while the Output-paced timeline paces a fast output per group:
// the output receives exactly what it receives on the main timeline (nothing sent twice, nothing skipped), the paused
// position stands still, and the song ends.
struct FastPacedCommands {
    std::vector<uint32_t> messages;
    int64_t pausedAt = -1, pausedLater = -2, afterSeek = -1;
    int64_t groupSlips = 0;
    bool complete = false;
};

static FastPacedCommands fast_paced_commands(const LoadedSong& song, bool paced, int64_t allowanceUs)
{
    FastPacedCommands run;
    Rig rig(1, false);
    rig.output.cost_every = 4;
    rig.output.offer_call = true;
    rig.engine.set_output_paced_timeline(paced);
    rig.engine.set_output_paced_allowance_microseconds(allowanceUs);
    const int64_t slipsBefore = engine::EngineCore::test_output_paced_group_slips();
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    rig.run([&] { return rig.engine.pause(); });
    run.pausedAt = rig.engine.snapshot().playback_microseconds;
    rig.services.run_until(150000);
    run.pausedLater = rig.engine.snapshot().playback_microseconds;
    rig.run([&] { rig.engine.resume(); return EngineError(); });
    rig.services.run_until(rig.services.now() + 60000);
    rig.run([&] { return rig.engine.seek(60000); });
    run.afterSeek = rig.engine.snapshot().playback_microseconds;
    rig.services.run_until(rig.services.now() + 50000);
    rig.run([&] { rig.engine.set_tempo_scale(200); return EngineError(); });
    rig.services.run_until(rig.services.now() + 30000);
    rig.run([&] { rig.engine.set_tempo_scale(100); return EngineError(); });
    rig.play_to_end();
    run.groupSlips = engine::EngineCore::test_output_paced_group_slips() - slipsBefore;
    for (const Sent& m : rig.output.sent) if (m.kind == platform::RecordedMessage::Short) run.messages.push_back(m.packed);
    run.complete = rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1 && rig.failed.load() == 0;
    return run;
}

// (option 1): an output that takes due times receives, for every channel message, the clock reading at which it
// was due: the virtual clock when the message is sent on time (the lockstep clock is exact), after a Pause and Resume, a Seek and
// a tempo change, and at a speed other than 1 (the due time is the timeline's, speed included).
static void timed_run(int tempoPercent, bool timed, std::vector<TestOutput::DueRecord>& dues, std::vector<uint32_t>& messages, bool& complete)
{
    std::vector<uint32_t> gaps;
    for (int chord = 0; chord < 40; ++chord) { gaps.push_back(2); for (int i = 1; i < 8; ++i) gaps.push_back(0); }
    const LoadedSong song = paced_song(gaps);
    Rig rig(0, false);
    rig.output.timed = timed;
    if (tempoPercent != 100) rig.run([&] { rig.engine.set_tempo_scale(tempoPercent); return EngineError(); });
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    rig.run([&] { return rig.engine.pause(); });
    rig.services.run_until(150000);
    rig.run([&] { rig.engine.resume(); return EngineError(); });
    rig.services.run_until(rig.services.now() + 60000);
    rig.run([&] { return rig.engine.seek(60000); });
    rig.services.run_until(rig.services.now() + 50000);
    rig.run([&] { rig.engine.set_tempo_scale(tempoPercent == 100 ? 200 : 100); return EngineError(); });
    rig.services.run_until(rig.services.now() + 30000);
    rig.run([&] { rig.engine.set_tempo_scale(tempoPercent); return EngineError(); });
    rig.play_to_end();
    dues = rig.output.dues;
    for (const Sent& m : rig.output.sent) if (m.kind == platform::RecordedMessage::Short) messages.push_back(m.packed);
    complete = rig.engine.state() == PlaybackState::Completed && rig.failed.load() == 0;
}

void test_timed_output_due_times()
{
    g_scenario = "timed output (due times)";
    const int speeds[3] = { 100, 50, 150 };
    std::vector<uint32_t> plainMessages;
    for (int speed : speeds) {
        std::vector<TestOutput::DueRecord> dues, none;
        std::vector<uint32_t> messages, plain;
        bool complete = false, plainComplete = false;
        timed_run(speed, true, dues, messages, complete);
        std::vector<TestOutput::DueRecord> ignored;
        timed_run(speed, false, ignored, plain, plainComplete);
        const std::string name = "tempo " + std::to_string(speed) + " %: ";
        check(complete && plainComplete && !dues.empty(), (name + "the song ends and the output received due times").c_str());
        check(ignored.empty() && messages == plain && dues.size() == messages.size(),
            (name + "every channel message came with a due time, the same messages in the same order as without (" + std::to_string(dues.size()) + ")").c_str());
        int64_t worst = 0;
        bool nondecreasing = true;
        for (size_t i = 0; i < dues.size(); ++i) {
            const int64_t d = dues[i].arrived - dues[i].due;
            if (d < -worst) worst = -d;
            if (d > worst) worst = d;
            if (i > 0 && dues[i].due < dues[i - 1].due && dues[i].due < dues[i - 1].arrived - 1000000) nondecreasing = false;
        }
        std::printf("    %s%zu messages, largest arrival minus due time %lld us\n", name.c_str(), dues.size(), static_cast<long long>(worst));
        check(worst <= 2, (name + "each due time equals the clock when the message went out on time (also after Pause, Resume, Seek, a tempo change)").c_str());
        check(nondecreasing, (name + "due times do not go back except across the Seek").c_str());
    }
}

void test_output_paced_fast_commands()
{
    g_scenario = "output-paced, fast output, transport commands";
    // 40 chords of 8 notes, 10.4 ms apart (the commands fall between two chords).
    std::vector<uint32_t> gaps;
    for (int chord = 0; chord < 40; ++chord) {
        gaps.push_back(2);
        for (int i = 1; i < 8; ++i) gaps.push_back(0);
    }
    const LoadedSong song = paced_song(gaps);
    const FastPacedCommands main = fast_paced_commands(song, false, 0);
    check(main.complete && main.messages.size() > 320, "the main timeline ends after Pause, Resume, Seek back and two speed changes");
    check(main.pausedAt == main.pausedLater && main.afterSeek >= 60000 && main.afterSeek < 61000, "(the main timeline's positions)");
    const int64_t allowances[3] = { 0, 5000, 1 };
    for (int64_t allowance : allowances) {
        const FastPacedCommands run = fast_paced_commands(song, true, allowance);
        const std::string name = "allowance " + std::to_string(allowance) + " us: ";
        check(run.complete, (name + "the song ends").c_str());
        check(run.messages == main.messages, (name + "the output receives exactly the main timeline's messages, in its order (" +
            std::to_string(run.messages.size()) + " against " + std::to_string(main.messages.size()) + ")").c_str());
        check_text(run.pausedAt == run.pausedLater && run.pausedAt <= main.pausedAt && run.pausedAt >= main.pausedAt - 200,
            name + "the paused position stands still, at most the summed send time behind the main timeline's");
        check_text(run.afterSeek == main.afterSeek, name + "a Seek lands where it lands on the main timeline");
        check_text(allowance == 5000 ? run.groupSlips == 0 : run.groupSlips > 0,
            name + "group slips " + std::to_string(run.groupSlips) + (allowance == 5000 ? " (none expected)" : " (some expected)"));
    }
}

void test_output_paced_allowance()
{
    // The fixture's tempo: 120 beats a minute at 96 ticks a beat, so one tick is 5,208 1/3 microseconds.
    const int64_t tickUs = 5208;
    std::vector<uint32_t> evenGaps(200, 4);           // 200 notes, 20.8 ms apart
    evenGaps[0] = 0;
    std::vector<uint32_t> burstGaps;                   // 10 times: 6 notes 5.2 ms apart, then 4 notes 83 ms apart
    for (int b = 0; b < 10; ++b) {
        for (int i = 0; i < 6; ++i) burstGaps.push_back(b == 0 && i == 0 ? 0 : (i == 0 ? 16 : 1));
        for (int i = 0; i < 4; ++i) burstGaps.push_back(16);
    }
    std::vector<uint32_t> heavyGaps(100, 1);          // 100 notes 5.2 ms apart, then 60 notes 41.7 ms apart
    heavyGaps[0] = 0;
    for (int i = 0; i < 60; ++i) heavyGaps.push_back(8);
    LoadedSong even = paced_song(evenGaps);
    LoadedSong bursts = paced_song(burstGaps);
    LoadedSong heavySong = paced_song(heavyGaps);

    for (int ordered = 0; ordered < 2; ++ordered) {
        const bool o = ordered != 0;
        g_scenario = std::string("output-paced allowance") + (o ? " (ordered)" : "");
        PacedRun freeEven = paced_run(even, 0, false, 0, o, 0);
        PacedRun freeBursts = paced_run(bursts, 0, false, 0, o, 0);
        PacedRun freeHeavy = paced_run(heavySong, 0, false, 0, o, 0);
        if (!freeEven.complete || !freeBursts.complete || !freeHeavy.complete) continue;
        const int64_t span = freeEven.times.back() - freeEven.times.front();
        const int64_t spacing = span / 199;
        check(spacing >= 4 * tickUs && spacing <= 4 * tickUs + 2, "the even test song is 20.8 ms a note");

        for (int simulated = 0; simulated < 2; ++simulated) {
            g_scenario = std::string("output-paced allowance") + (o ? " (ordered)" : "") + (simulated ? " (simulated service)" : "");
            auto run = [&](const LoadedSong& s, int64_t sendUs, int64_t allowanceUs) {
                return paced_run(s, simulated ? 0 : sendUs, true, allowanceUs, o, simulated ? sendUs : 0);
            };
            // The output's delay of a message that is sent at once: none for a real send (recorded at its start), the
            // service time for a simulated one (recorded at its end).
            auto own = [&](int64_t sendUs) { return simulated ? sendUs : int64_t(0); };

            // 1. No overload (each send takes half the spacing). None: the song stops during every send, as before.
            const int64_t half = spacing / 2;
            PacedRun none = run(even, half, 0);
            PacedRun noneAgain = run(even, half, 0);
            PacedRun allow = run(even, half, 20000);
            if (!none.complete || !noneAgain.complete || !allow.complete) continue;
            check(none.times == noneAgain.times, "None repeats exactly");
            check(none.times.back() - none.times.front() >= span + 199 * half - 199,
                "None pauses the song for every send (the song is longer by one send per message)");
            check(max_lateness(allow.times, freeEven.times) <= own(half) + 2,
                "a 20 ms allowance keeps the song's time when nothing is overloaded");

            // 2. Mild overload: in each burst of 6 notes 5.2 ms apart, 10.4 ms sends fall up to 26 ms behind; the output
            // catches up in the gaps. A 50 ms allowance absorbs it: the song keeps its time.
            const int64_t send = 2 * tickUs;
            PacedRun mildNone = run(bursts, send, 0);
            PacedRun mildAllow = run(bursts, send, 50000);
            if (!mildNone.complete || !mildAllow.complete) continue;
            const int64_t mildLate = max_lateness(mildAllow.times, freeBursts.times);
            check(mildLate >= 5 * tickUs - 5 && mildLate <= 5 * tickUs + own(send) + 5,
                "within a burst the notes are late by the output's time only (the song is not paused)");
            check(mildAllow.times.back() - freeBursts.times.back() <= own(send) + 2,
                "a mild overload inside the allowance keeps the song's time (the song ends on time)");
            check(mildNone.times.back() - freeBursts.times.back() >= 99 * send,
                "None makes the same song longer by every send");

            // 3. Heavy overload: 100 notes 5.2 ms apart with 10.4 ms sends (twice the spacing), then 60 notes 41.7 ms
            // apart that the output keeps up with. With a 50 ms allowance the song slips by the excess only (the
            // lateness of the dense part beyond 50 ms). Afterwards the song does not run faster to win the time back:
            // the sparse notes keep their own spacing, all late by the same slip.
            const int64_t allowanceUs = 50000;
            PacedRun heavyNone = run(heavySong, send, 0);
            PacedRun heavyAllow = run(heavySong, send, allowanceUs);
            PacedRun heavyUnpaced = paced_run(heavySong, simulated ? 0 : send, false, 0, o, simulated ? send : 0);
            if (!heavyNone.complete || !heavyAllow.complete || !heavyUnpaced.complete) continue;
            const std::vector<int64_t>& h = heavyAllow.times;
            const std::vector<int64_t>& f = freeHeavy.times;
            check(h[99] - h[0] >= 99 * send && h[99] - h[0] <= 99 * send + 2,
                "the dense part is sent back to back (the output's own pace)");
            // The last dense note is late by 99 sends minus 99 gaps; the allowance absorbs 50 ms of that.
            const int64_t excess = (99 * send - (f[99] - f[0])) - allowanceUs;
            const int64_t slip = h[101] - f[101] - own(send);   // note 100 may still be late within the allowance; 101 is on time
            check(slip >= excess - 2 * send && slip <= excess + 2 * send,
                "a heavy overload slips the song by the excess beyond the allowance");
            bool keepsSpacing = true;
            for (size_t i = 102; i < h.size(); ++i)
                if (h[i] - h[i - 1] < f[i] - f[i - 1] - 2 || h[i] - h[i - 1] > f[i] - f[i - 1] + 2) keepsSpacing = false;
            check(keepsSpacing, "after the overload the song keeps its spacing (no catch-up, no further slip)");
            const int64_t noneSlip = heavyNone.times[101] - f[101] - own(send);
            check(noneSlip >= 101 * send - 2 && slip <= noneSlip - allowanceUs + 2 * send,
                "None slips by every send, the allowance less");
            // Without the Output-paced timeline the song runs on: the output is late after the dense part and then
            // catches up (sparse notes sent closer together than their spacing).
            check(heavyUnpaced.times[101] - heavyUnpaced.times[100] < f[101] - f[100],
                "without Output-paced the late output catches up afterwards");
            std::fprintf(stderr, "P19-PACEALLOW2%s%s: no overload max late %lld us; bursts max late %lld us, end late %lld us "
                "(None %lld us); heavy slip %lld us (excess %lld us, None %lld us)\n", o ? " ordered" : "",
                simulated ? " simulated" : "", static_cast<long long>(max_lateness(allow.times, freeEven.times)),
                static_cast<long long>(mildLate), static_cast<long long>(mildAllow.times.back() - freeBursts.times.back()),
                static_cast<long long>(mildNone.times.back() - freeBursts.times.back()), static_cast<long long>(slip),
                static_cast<long long>(excess), static_cast<long long>(noneSlip));
        }

        // 4. Drop (the finite queue; with "Preserve playback queue on Pause and Seek" its own ordered loop): a simulated
        // service longer than the gap between notes, None and an allowance, ends (the ordered loops
        // polled the clock for the rest of every such service: under lock-step time the run never ended).
        for (int64_t allowanceUs : { int64_t(0), int64_t(50000) }) {
            g_scenario = std::string("output-paced allowance, Drop") + (o ? " (ordered)" : "") + (allowanceUs ? " 50 ms" : " None");
            Rig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(o);
            rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 2 * tickUs, 31250, 0);
            rig.engine.set_output_paced_timeline(true);
            rig.engine.set_output_paced_allowance_microseconds(allowanceUs);
            rig.start(heavySong, ProcessingMode::Drop);
            rig.play_to_end();
            check(rig.engine.state() == PlaybackState::Completed, "Drop with a long simulated service ends");
            bool inOrder = !rig.sent_indices.empty();
            for (size_t i = 1; i < rig.sent_indices.size(); ++i) if (rig.sent_indices[i] <= rig.sent_indices[i - 1]) inOrder = false;
            check(inOrder, "Drop keeps the song's order");
            if (allowanceUs == 0)
                check(rig.sent_indices.size() == static_cast<size_t>(heavySong.song->store.count()),
                    "None never drops (the song waits for every send)");
        }
    }
}

// (design A2): a restart while playing (Rate model, Output, ...) is stop + continuation start at the
// song clock's position. In Wait (Queue) mode with the output behind, the waiting events are older than the song clock.
// This counts every message at the output across such a restart: none may be lost or sent twice, in song order.
// (review waitrestart P3-4 (a)): also with "Preserve playback queue on Pause and Seek" on (the ordered loop).
static void restart_while_behind_wait_mode(bool ordered)
{
    g_scenario = ordered ? "restart while behind (wait mode, ordered)" : "restart while behind (wait mode)";
    std::vector<TrackEvent> events;
    for (int i = 0; i < 60; i++) {
        events.push_back({ static_cast<uint32_t>(i * 10), { 0x90, static_cast<uint8_t>(30 + i), 100 } });
        events.push_back({ static_cast<uint32_t>(i * 10 + 5), { 0x80, static_cast<uint8_t>(30 + i), 0 } });
    }
    LoadedSong song = load(events);
    const size_t total = static_cast<size_t>(song.song->store.count());
    Rig rig;
    rig.engine.set_preserve_playback_queue_on_pause_seek(ordered);
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(1000000);
    PlaybackSnapshot before = rig.engine.snapshot();
    check(before.queue_length > 0, "a queue of waiting events has built up before the restart");
    size_t sentBefore = rig.sent_indices.size();
    check(sentBefore > 0 && sentBefore < total, "the song is part way through");
    // what the controller does: stop, then continue at the song clock's position
    rig.run([&] { return rig.engine.stop(); });
    const int32_t resume = rig.engine.resume_event_index();
    check(resume == static_cast<int32_t>(sentBefore), "the engine reports the first event not yet sent after the stop");
    rig.engine.request_next_start_event_index(resume);
    rig.start(song, ProcessingMode::Queue, before.intended_timeline_microseconds, false, true);
    rig.play_to_end();
    check(rig.sent_indices.size() == total, "every event reached the output exactly once across the restart");
    bool inOrder = true;
    for (size_t i = 0; i < rig.sent_indices.size(); i++)
        if (rig.sent_indices[i] != static_cast<int32_t>(i)) inOrder = false;
    check(inOrder, "the events reached the output in song order with none skipped or repeated");
    int on = 0, off = 0;
    for (const Sent& m : rig.output.sent)
        if (m.kind == platform::RecordedMessage::Short && (m.packed & 0xF0) == 0x90) on++;
        else if (m.kind == platform::RecordedMessage::Short && (m.packed & 0xF0) == 0x80) off++;
    check(on == 60 && off == 60, "every note-on has its note-off at the output");
    std::fprintf(stderr, "count%s: song %zu events, sent before restart %zu, sent in total %zu (queue %lld)\n",
        ordered ? " (ordered)" : "", total, sentBefore, rig.sent_indices.size(), static_cast<long long>(before.queue_length));
}

void test_restart_while_behind_wait_mode()
{
    restart_while_behind_wait_mode(false);
    restart_while_behind_wait_mode(true);
}

// what the controller does for a restart (stop, pass the engine's place, continuation start).
static void restart_like_controller(Rig& rig, const LoadedSong& song, int64_t position, bool paused)
{
    rig.run([&] { return rig.engine.stop(); });
    const int32_t resume = rig.engine.resume_event_index();
    if (resume >= 0) rig.engine.request_next_start_event_index(resume);
    rig.start(song, ProcessingMode::Queue, position, paused, true);
}

// (review owed-018 section 2, P2-1): with the built-in synth the engine keeps up, and what waits is in the
// SYNTH: messages it accepted (the engine counted them as sent) but has not played yet. The output here stands in for such
// a synth: it plays nothing during the test, it has played the first half of what it accepted when the restart comes,
// and a reset throws away whatever it holds unplayed (as SynthEventStage::discard_pending does). A restart while playing
// in Wait mode, done as the player does it, must leave every message of the song played exactly once, in order.
static size_t count_resets(const TestOutput& o, size_t from)
{
    size_t n = 0;
    for (size_t i = from; i < o.sent.size(); ++i) if (o.sent[i].kind == platform::RecordedMessage::Reset) ++n;
    return n;
}

void test_restart_keeps_synth_backlog_wait_mode()
{
    g_scenario = "restart keeps the synth's backlog (wait mode)";
    std::vector<TrackEvent> events;
    for (int i = 0; i < 60; i++) {
        events.push_back({ static_cast<uint32_t>(i * 10), { 0x90, static_cast<uint8_t>(30 + i), 100 } });
        events.push_back({ static_cast<uint32_t>(i * 10 + 5), { 0x80, static_cast<uint8_t>(30 + i), 0 } });
    }
    LoadedSong song = load(events);
    std::vector<uint32_t> expected;
    for (const TrackEvent& e : events)
        expected.push_back(static_cast<uint32_t>(e.bytes[0]) | (static_cast<uint32_t>(e.bytes[1]) << 8) | (static_cast<uint32_t>(e.bytes[2]) << 16));
    auto isNote = [](const Sent& m) {
        return m.kind == platform::RecordedMessage::Short && ((m.packed & 0xF0) == 0x90 || (m.packed & 0xF0) == 0x80);
    };

    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(song.song->duration_us / 2);
    const size_t acceptedBefore = rig.output.sent.size();
    check(acceptedBefore > 4 && acceptedBefore < expected.size(), "the song is part way through at the restart");
    const size_t played = acceptedBefore / 2;   // the stand-in synth holds the rest, unplayed
    // what the player does for a restart while playing (PlayerController::restart_for_processing_mode_change)
    PlaybackSnapshot before = rig.engine.snapshot();
    rig.run([&] { return rig.engine.stop_for_restart(); });
    const int32_t resume = rig.engine.resume_event_index();
    check(resume >= 0, "the engine reports the first event not yet sent");
    if (resume >= 0) rig.engine.request_next_start_event_index(resume);
    rig.start(song, ProcessingMode::Queue, before.intended_timeline_microseconds, false, true);
    const size_t resetsAtRestart = count_resets(rig.output, acceptedBefore);
    rig.play_to_end();
    check(resetsAtRestart == 0, "the restart does not reset the output (its backlog is kept)");
    std::vector<uint32_t> heard;
    for (size_t i = 0; i < rig.output.sent.size(); ++i) {
        const Sent& m = rig.output.sent[i];
        if (!isNote(m)) continue;
        // held unplayed at the restart and reset away there: never heard
        if (i >= played && i < acceptedBefore && resetsAtRestart > 0) continue;
        heard.push_back(m.packed);
    }
    check(heard == expected, "every message of the song is played exactly once, in song order, across the restart");
    std::fprintf(stderr, "song %zu messages, accepted before restart %zu, held by the synth %zu, heard %zu, resets at restart %zu\n",
        expected.size(), acceptedBefore, acceptedBefore - played, heard.size(), resetsAtRestart);

    // Today's reset stays where the backlog may be discarded: a Drop mode, a change from Wait to Drop, and the user's Stop.
    g_scenario = "restart in a Drop mode still resets the output";
    Rig d;
    d.start(song, ProcessingMode::Drop);
    d.services.run_until(song.song->duration_us / 2);
    size_t mark = d.output.sent.size();
    PlaybackSnapshot dropBefore = d.engine.snapshot();
    d.run([&] { return d.engine.stop_for_restart(); });
    d.start(song, ProcessingMode::Drop, dropBefore.intended_timeline_microseconds, false, true);
    check(count_resets(d.output, mark) > 0 && d.output.panics > 0, "Drop mode: the restart resets and silences the output");
    d.play_to_end();

    g_scenario = "restart from Wait into Drop still resets the output";
    Rig w;
    w.start(song, ProcessingMode::Queue);
    w.services.run_until(song.song->duration_us / 2);
    mark = w.output.sent.size();
    PlaybackSnapshot waitBefore = w.engine.snapshot();
    w.run([&] { return w.engine.stop_for_restart(); });
    check(count_resets(w.output, mark) == 0, "Wait mode: the stop of a restart leaves the output alone");
    w.start(song, ProcessingMode::Drop, waitBefore.intended_timeline_microseconds, false, true);
    check(count_resets(w.output, mark) > 0, "a restart into a Drop mode resets the kept backlog");
    w.play_to_end();

    g_scenario = "the user's Stop still resets the output in Wait mode";
    Rig s;
    s.start(song, ProcessingMode::Queue);
    s.services.run_until(song.song->duration_us / 2);
    mark = s.output.sent.size();
    s.run([&] { return s.engine.stop(); });
    check(count_resets(s.output, mark) > 0 && s.output.panics > 0, "Stop resets and silences the output");
}

static std::vector<TrackEvent> backlog_song(bool chords)
{
    std::vector<TrackEvent> events;
    for (int i = 0; i < 60; i++) {
        const int voices = chords ? 3 : 1;   // a chord: three note-ons at one time, three note-offs at one time
        for (int v = 0; v < voices; v++)
            events.push_back({ static_cast<uint32_t>(i * 10), { 0x90, static_cast<uint8_t>(30 + i + v * 12), 100 } });
        for (int v = 0; v < voices; v++)
            events.push_back({ static_cast<uint32_t>(i * 10 + 5), { 0x80, static_cast<uint8_t>(30 + i + v * 12), 0 } });
    }
    return events;
}

// (review P1-1): Wait mode, Pause (without "Preserve playback queue on Pause and Seek"), optionally a
// seek while paused, then a restarting setting change while paused, then Play. The restart must send exactly what
// playing on without it sends: no stale place from the worker before the Pause (minutes of music at once). Since
// (the user's answer B to handoff question 10) the Pause keeps the waiting events in Wait, and the restart
// keeps them too. Returns the event indices sent after the Pause (*beforePause: those sent before it).
static std::vector<int32_t> pause_seek_scenario(bool seek, bool restart, std::vector<int32_t>* beforePause = nullptr)
{
    LoadedSong song = load(backlog_song(false));
    Rig rig;
    rig.engine.set_preserve_playback_queue_on_pause_seek(false);
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(1000000);
    check(rig.engine.snapshot().queue_length > 0, "a queue of waiting events has built up before the Pause");
    rig.run([&] { return rig.engine.pause(); });
    const size_t sentAtPause = rig.sent_indices.size();
    if (beforePause) beforePause->assign(rig.sent_indices.begin(), rig.sent_indices.end());
    if (seek) rig.run([&] { return rig.engine.seek(2000001); });
    if (restart) restart_like_controller(rig, song, rig.engine.snapshot().intended_timeline_microseconds, true);
    rig.run([&] { rig.engine.resume(); return EngineError(); });
    rig.play_to_end();
    return std::vector<int32_t>(rig.sent_indices.begin() + static_cast<std::ptrdiff_t>(sentAtPause), rig.sent_indices.end());
}

void test_restart_after_pause_and_seek_wait_mode()
{
    g_scenario = "restart after pause and seek (wait mode)";
    std::vector<int32_t> reference = pause_seek_scenario(true, false);
    std::vector<int32_t> restarted = pause_seek_scenario(true, true);
    check(!reference.empty() && restarted == reference,
        "a restart while paused after a seek sends exactly what playing on from the seek target sends");
    std::fprintf(stderr, "pause+seek: after the pause, reference %zu events, with restart %zu (first %d vs %d)\n",
        reference.size(), restarted.size(), reference.empty() ? -1 : reference.front(), restarted.empty() ? -1 : restarted.front());
    g_scenario = "restart after pause (wait mode, waiting events kept)";
    std::vector<int32_t> before;
    reference = pause_seek_scenario(false, false, &before);
    restarted = pause_seek_scenario(false, true);
    check(!reference.empty() && restarted == reference,
        "a restart while paused sends exactly what playing on without it sends");
    // (answer B to handoff question 10): Wait loses nothing across the Pause: every event once, in order
    std::vector<int32_t> all(before);
    all.insert(all.end(), reference.begin(), reference.end());
    bool everyOnce = !all.empty();
    for (size_t i = 0; i < all.size() && everyOnce; ++i) everyOnce = all[i] == static_cast<int32_t>(i);
    check(everyOnce, "Pause in Wait (Preserve off) keeps the waiting events: every event is sent exactly once, in order");
    std::fprintf(stderr, "pause: after the pause, reference %zu events, with restart %zu\n",
        reference.size(), restarted.size());
}

// (review P3-1, P2-2): events that share one time inside the backlog, and the simulated pacing of the
// re-sent events: none lost or repeated, in order, and the restart does not send the whole simulated lag at once.
void test_restart_while_behind_chords_wait_mode()
{
    g_scenario = "restart while behind, chords (wait mode)";
    LoadedSong song = load(backlog_song(true));
    const size_t total = static_cast<size_t>(song.song->store.count());
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(1000000);
    PlaybackSnapshot before = rig.engine.snapshot();
    check(before.queue_length > 3, "a queue of waiting chord events has built up before the restart");
    const size_t sentBefore = rig.sent_indices.size();
    restart_like_controller(rig, song, before.intended_timeline_microseconds, false);
    rig.services.run_until(rig.services.now() + 20000);
    const size_t sentSoonAfter = rig.sent_indices.size() - sentBefore;
    check(sentSoonAfter <= 2, "the re-sent events keep the simulated pace (30 ms each), not one burst");
    rig.play_to_end();
    bool ordered = rig.sent_indices.size() == total;
    for (size_t i = 0; ordered && i < rig.sent_indices.size(); i++)
        if (rig.sent_indices[i] != static_cast<int32_t>(i)) ordered = false;
    check(ordered, "every chord event reached the output exactly once, in song order");
    std::fprintf(stderr, "chords: song %zu, before restart %zu, within 20 ms after %zu, total %zu (queue %lld)\n",
        total, sentBefore, sentSoonAfter, rig.sent_indices.size(), static_cast<long long>(before.queue_length));
}

// (review P2-3): a place request left over (for example by a restart whose start failed) is not used
// by a later, unrelated start: a Play from a chosen position starts there.
void test_left_over_restart_request_ignored()
{
    g_scenario = "left-over restart request (wait mode)";
    LoadedSong song = load(backlog_song(false));
    Rig rig;
    rig.engine.request_next_start_event_index(0);
    rig.start(song, ProcessingMode::Queue, 2000001);
    rig.play_to_end();
    check(!rig.sent_indices.empty() && rig.sent_indices.front() > 0, "a Play from a chosen position starts there");
    rig.run([&] { return rig.engine.stop(); });
    rig.sent_indices.clear();
    rig.start(song, ProcessingMode::Queue, 2000001, false, true);
    rig.play_to_end();
    check(!rig.sent_indices.empty() && rig.sent_indices.front() > 0, "the request was consumed by the first start");
}

void ordered_scenario(const char* name, ProcessingMode mode, const std::function<void(PlaybackEngine&)>& configure)
{
    g_scenario = std::string("ordered ") + name;
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.engine.set_preserve_playback_queue_on_pause_seek(true);
    configure(rig.engine);
    rig.start(song, mode);
    rig.services.run_until(600000);
    EngineError error = rig.run([&] { return rig.engine.pause(); });
    check(error.ok(), "preserving pause acknowledged");
    check(rig.engine.state() == PlaybackState::Paused && rig.engine.has_live_worker(), "worker kept while paused");
    error = rig.run([&] { return rig.engine.seek(1400000); });
    check(error.ok(), "preserving seek queued");
    check(rig.engine.snapshot().intended_timeline_microseconds == 1400000, "intended timeline shows the target");
    rig.run([&] { rig.engine.resume(); return EngineError(); });
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1, "completes after pause/seek/resume");
    check(rig.output.count_short(msg(0xB0, 123, 0)) >= 1, "seek marker sends all-notes-off");
    check(rig.output.count_short(msg(0x90, 65, 100)) == 1, "events after the target play");
    check(rig.output.count_short(msg(0x90, 64, 100)) == 0, "skipped region not played");
}

void test_ordered()
{
    ordered_scenario("queue", ProcessingMode::Queue, [](PlaybackEngine& e) { e.set_processing_microseconds(1000); });
    ordered_scenario("queue no slowdown", ProcessingMode::Queue, [](PlaybackEngine& e) { e.set_simulate_slowdown(false); });
    ordered_scenario("drop", ProcessingMode::Drop, [](PlaybackEngine& e) {
        e.set_processing_microseconds(1500);
        e.set_queue_length_limit(32);
    });
    ordered_scenario("per-note", ProcessingMode::PerNoteIntervalGate, [](PlaybackEngine& e) { e.set_processing_microseconds(20000); });
    ordered_scenario("delayed", ProcessingMode::DelayedNoteOff, [](PlaybackEngine& e) { e.set_processing_microseconds(20000); });
    ordered_scenario("note start", ProcessingMode::NoteAttackLimit, [](PlaybackEngine& e) { e.set_events_per_second(50); });
    ordered_scenario("output rate", ProcessingMode::OutputRateLimit, [](PlaybackEngine& e) { e.set_events_per_second(500); });
    ordered_scenario("virtual forward", ProcessingMode::Drop, [](PlaybackEngine& e) {
        e.set_simulate_slowdown(false);
        e.set_apply_queue_limit_without_slowdown(true);
        e.set_overflow_policy(OverflowPolicy::DropNewest);
    });

    g_scenario = "ordered output-paced";
    LoadedSong song = load(dense_events(30));
    Rig rig(400);
    rig.engine.set_preserve_playback_queue_on_pause_seek(true);
    rig.engine.set_output_paced_timeline(true);
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 2000, 31250, 0);
    rig.start(song, ProcessingMode::Queue);
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.engine.snapshot().processed_events == song.song->store.count(),
        "ordered output-paced queue completes");

    g_scenario = "ordered stop while paused";
    LoadedSong basic = load(basic_events());
    Rig r2;
    r2.engine.set_preserve_playback_queue_on_pause_seek(true);
    r2.start(basic, ProcessingMode::Queue);
    r2.services.run_until(300000);
    r2.run([&] { return r2.engine.pause(); });
    EngineError error = r2.run([&] { return r2.engine.stop(); });
    check(error.ok() && r2.engine.state() == PlaybackState::Stopped && !r2.engine.has_live_worker(),
        "stop while paused retires the preserved worker");
}

void test_channel_control_failure()
{
    g_scenario = "channel-control failure";
    LoadedSong song = load(basic_events());
    Rig rig;
    std::atomic<int> failures(0);
    int failedChannel = -1;
    EngineError eventError;
    rig.engine.set_channel_control_failed_handler([&](int channel, ChannelAttribute, const EngineError& error) {
        failedChannel = channel;
        eventError = error;
        failures++;
    });
    // DD-033: the detail handler also says whether the failed request was a mute / unmute.
    std::atomic<int> detailFailures(0);
    bool detailMute = true;
    ChannelAttribute detailAttribute = ChannelAttribute::BankMsb;
    rig.engine.set_channel_control_failure_detail_handler([&](int, ChannelAttribute attribute, bool isEnableRequest, const EngineError&) {
        detailAttribute = attribute;
        detailMute = isEnableRequest;
        detailFailures++;
    });
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    rig.run([&] { return rig.engine.set_channel_enabled(5, false); });
    EngineError completionError;
    rig.run([&] {
        return rig.engine.send_explicit_channel_attribute(5, ChannelAttribute::Volume, 1,
            [&](const EngineError& error) { completionError = error; });
    });
    rig.play_to_end();
    check(failures.load() == 1 && failedChannel == 5, "ChannelControlFailed raised for the queued control");
    check(eventError.type == "InvalidOperationException" &&
        eventError.message == "Enable this MIDI channel before restoring its source value.", "control failure text");
    check(completionError.message == eventError.message, "completion receives the same failure");
    check(detailFailures.load() == 1 && !detailMute && detailAttribute == ChannelAttribute::Volume,
        "the detail handler reports an attribute request as such");

    g_scenario = "control while paused";
    Rig r2;
    r2.engine.set_preserve_playback_queue_on_pause_seek(true);
    r2.start(song, ProcessingMode::Queue);
    r2.services.run_until(100000);
    r2.run([&] { return r2.engine.pause(); });
    EngineError pausedResult = EngineError::make("pending", "");
    r2.run([&] {
        return r2.engine.send_explicit_channel_attribute(2, ChannelAttribute::Pan, 3,
            [&](const EngineError& error) { pausedResult = error; });
    });
    check(pausedResult.ok() && r2.output.count_short(msg(0xB2, 10, 3)) == 1,
        "a control queued while paused is applied by the paused worker");
    check(r2.engine.state() == PlaybackState::Paused && r2.services.worker_parked_untimed(), "still paused afterwards");
    EngineError stopped = r2.run([&] { return r2.engine.stop(); });
    check(stopped.ok() && !r2.engine.has_live_worker(), "stop while paused");
}
// Two identical runs produce identical output (times, bytes, threads).
void test_determinism()
{
    g_scenario = "determinism";
    LoadedSong song = load(dense_events(80));
    std::vector<Sent> logs[2];
    PlaybackSnapshot snaps[2];
    for (int run = 0; run < 2; ++run) {
        Rig rig(250);
        rig.engine.set_preserve_playback_queue_on_pause_seek(true);
        rig.engine.set_service_configuration(ServiceDurationMode::EventsPerSecond, 0, 31250, 400);
        rig.start(song, ProcessingMode::Drop);
        rig.services.run_until(150000);
        rig.run([&] { return rig.engine.pause(); });
        rig.run([&] { return rig.engine.seek(250000); });
        rig.services.run_until(400000);
        rig.run([&] { rig.engine.resume(); return EngineError(); });
        rig.play_to_end();
        logs[run] = rig.output.sent;
        snaps[run] = rig.engine.snapshot();
    }
    bool same = logs[0].size() == logs[1].size();
    for (size_t i = 0; same && i < logs[0].size(); ++i)
        same = logs[0][i].time == logs[1][i].time && logs[0][i].packed == logs[1][i].packed &&
            logs[0][i].worker == logs[1][i].worker && logs[0][i].kind == logs[1][i].kind;
    check(same && !logs[0].empty(), "repeated runs are identical");
    check(snaps[0].processed_events == snaps[1].processed_events && snaps[0].dropped_events == snaps[1].dropped_events &&
        snaps[0].maximum_queue_length == snaps[1].maximum_queue_length, "repeated snapshots are identical");
}

// Defects of v1's engine that v2 fixed (register entries DD-007 and DD-009; ENGINE_PORT_NOTES.md).
// These checks state the corrected behaviour.
void test_fixed_v1_defects()
{
    g_scenario = "pause on an event time (DD-007)";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(500000);  // the note at 500 ms has just been sent
    check(rig.output.count_short(msg(0x90, 62, 100)) == 1, "note at 500 ms sent before the pause");
    rig.run([&] { return rig.engine.pause(); });
    rig.run([&] { rig.engine.resume(); return EngineError(); });
    rig.play_to_end();
    check(rig.output.count_short(msg(0x90, 62, 100)) == 1,
        "DD-007: Pause and Resume do not send again the note that landed exactly on the paused time (v1 did)");

    {   // Pause that restarts the worker (Preserve playback queue off): the restart place is after the paused time.
        Rig plain;
        plain.engine.set_preserve_playback_queue_on_pause_seek(false);
        plain.start(song, ProcessingMode::Queue);
        plain.services.run_until(500000);
        check(plain.output.count_short(msg(0x90, 62, 100)) == 1, "note at 500 ms sent before the restarting pause");
        plain.run([&] { return plain.engine.pause(); });
        plain.run([&] { plain.engine.resume(); return EngineError(); });
        plain.play_to_end();
        check(plain.output.count_short(msg(0x90, 62, 100)) == 1,
            "DD-007: a restarting Pause (queue preservation off) does not send again the note on the paused time");
    }

    g_scenario = "continuation start (DD-007)";
    Rig again;
    again.start(song, ProcessingMode::Queue);
    again.services.run_until(500000);
    check(again.output.count_short(msg(0x90, 62, 100)) == 1, "note at 500 ms sent before the restart");
    again.run([&] { return again.engine.stop(); });
    again.start(song, ProcessingMode::Queue, 500000, false, true);
    again.play_to_end();
    check(again.output.count_short(msg(0x90, 62, 100)) == 1, "a continuation start does not send the events at the start position again");
    Rig chosen;
    chosen.start(song, ProcessingMode::Queue, 500000);
    chosen.play_to_end();
    check(chosen.output.count_short(msg(0x90, 62, 100)) == 1, "a start the person chose at 500 ms plays the event at 500 ms");

    g_scenario = "ordered gate pressure (DD-009)";
    Rig gate;
    gate.engine.set_preserve_playback_queue_on_pause_seek(true);
    gate.engine.set_processing_microseconds(20000);
    gate.start(song, ProcessingMode::PerNoteIntervalGate);
    gate.services.run_until(1300000);
    PlaybackSnapshot s = gate.engine.snapshot();
    check(s.queue_length < 8, "DD-009: ordered gate pressure counts only the work that is really waiting, not everything since event 0");
    gate.run([&] { return gate.engine.stop(); });
}

void test_statistics()
{
    g_scenario = "statistics";
    LoadedSong song = load(dense_events(60));
    Rig rig;
    rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 30000, 31250, 0);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(400000);
    PlaybackSnapshot mid = rig.engine.snapshot();
    check(mid.state == PlaybackState::Playing && mid.processing_mode == ProcessingMode::Queue, "snapshot state and mode");
    check(mid.queue_length > 0 && mid.outstanding_events == mid.queue_length + 1, "backlog visible while serving");
    check(mid.current_lag_microseconds > 0 && mid.maximum_lag_microseconds >= mid.current_lag_microseconds, "lag tracked");
    check(mid.processing_microseconds == 30000 && mid.simulate_slowdown, "settings reported");
    rig.run([&] { rig.engine.reset_statistics(); return EngineError(); });
    PlaybackSnapshot reset = rig.engine.snapshot();
    check(reset.processed_events == 0 && reset.maximum_lag_microseconds == reset.current_lag_microseconds,
        "reset statistics");
    rig.run([&] { return rig.engine.stop(); });
    check(rig.engine.snapshot().queue_length == 0 && rig.engine.snapshot().outstanding_events == 0,
        "stop clears the queue figures");
    EngineError e = rig.engine.unload();
    check(e.ok() && !rig.engine.has_attached_song() && !rig.engine.has_attached_output(), "unload detaches");
}

// Every message shape the compact store holds: one-, two- and three-byte channel messages, a very short SysEx, a
// long SysEx, and a dense run of notes; several at one instant.
std::vector<TrackEvent> mixed_shape_events()
{
    std::vector<TrackEvent> events = basic_events();
    events.push_back({ 0, { 0xD0, 40 } });
    events.push_back({ 0, { 0xE0, 0, 64 } });
    events.push_back({ 0, { 0xA0, 60, 20 } });
    events.push_back({ 0, { 0xF0, 0x01, 0xF7 } });
    events.push_back({ 48, { 0xB1, 0x0A, 33 } });
    events.push_back({ 48, { 0xC1, 9 } });
    std::vector<TrackEvent> dense = dense_events(150);
    events.insert(events.end(), dense.begin(), dense.end());
    std::stable_sort(events.begin(), events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    return events;
}

// Register entry DD-092: with channel monitoring on, the immediate burst records a group of sends at once (taken
// from the stored form on the direct path). The channel monitor must end exactly where recording every sent event one
// by one (v1 RecordSuccessful) ends, on both paths.
bool same_tracked_state(const engine::MidiChannelSnapshot& a, const engine::MidiChannelSnapshot& b)
{
    return a.channel == b.channel && a.keys_down == b.keys_down && a.peak_keys_down == b.peak_keys_down &&
        a.sent_events == b.sent_events && a.bank_msb == b.bank_msb && a.bank_lsb == b.bank_lsb && a.program == b.program &&
        a.volume == b.volume && a.expression == b.expression && a.pan == b.pan && a.sustain == b.sustain &&
        a.pitch_bend == b.pitch_bend && a.channel_pressure == b.channel_pressure &&
        a.last_dispatched_microseconds == b.last_dispatched_microseconds &&
        a.historical_attribute_mask == b.historical_attribute_mask && a.last_position_historical == b.last_position_historical;
}

void check_monitor_matches_reference(const LoadedSong& song, Rig& observed, Rig& direct)
{
    engine::ChannelStateTracker reference;
    for (int32_t i = 0; i < song.playback->events.count(); ++i) reference.record_successful(song.playback->events.at(i));
    std::shared_ptr<engine::ChannelPlaybackSnapshot> expected = reference.create_snapshot();
    std::shared_ptr<const engine::ChannelPlaybackSnapshot> a = observed.engine.channel_snapshot();
    std::shared_ptr<const engine::ChannelPlaybackSnapshot> b = direct.engine.channel_snapshot();
    bool same = a != nullptr && b != nullptr;
    for (int channel = 0; same && channel < 16; ++channel)
        same = same_tracked_state(a->channels[static_cast<size_t>(channel)], expected->channels[static_cast<size_t>(channel)]) &&
            same_tracked_state(b->channels[static_cast<size_t>(channel)], expected->channels[static_cast<size_t>(channel)]);
    check(same, "the channel monitor records every sent event as recording them one by one does (DD-092)");

    // The two ways of reading a sent message give the same record for every stored message shape.
    bool sameRecords = true;
    const EventStore& store = song.song->store;
    for (int64_t i = 0; sameRecords && i < store.count(); ++i) {
        const RecordMessage record = store.records.message_at(i);
        if (record.is_long() || record.kind() == EventKind::SystemExclusive) continue;
        engine::ChannelStateTracker::SentRecord x = engine::ChannelStateTracker::sent_record(record, store.records.micros_at(i));
        engine::ChannelStateTracker::SentRecord y = engine::ChannelStateTracker::sent_record(models::EventView::from_store(store, i));
        sameRecords = x.micros == y.micros && x.channel == y.channel && x.status == y.status && x.first == y.first && x.second == y.second;
    }
    check(sameRecords, "a stored short message gives the same monitor record as its event view");
}

// Register entry DD-093: the snapshot's eligible count after a moved start, from the per-block counts, against v1's
// algorithm (a full rescan whenever the start moves) for long random call sequences.
struct ReferenceEligibleCounter {   // the port of v1 CountSnapshotEligible before DD-093
    int32_t start = -1, end = -1, first = -1, routing = -1, override_ = -1;
    int64_t total = 0;
    template <typename Eligible>
    int64_t count(int32_t s, int32_t e, bool active, int32_t r, int32_t o, Eligible eligible)
    {
        if (s >= e) { first = -1; return 0; }
        if (!active) { first = s; return static_cast<int64_t>(e) - s; }
        int32_t scan;
        int64_t c;
        if (start == s && end >= s && end <= e && routing == r && override_ == o) { scan = end; c = total; }
        else { scan = s; c = 0; first = -1; start = s; routing = r; override_ = o; }
        for (int32_t i = scan; i < e; ++i) {
            if (!eligible(i)) continue;
            if (first < 0) first = i;
            ++c;
        }
        end = e;
        total = c;
        return c;
    }
    void reset() { start = -1; end = -1; total = 0; first = -1; }
};

void test_snapshot_eligible_counter()
{
    g_scenario = "snapshot eligible count (DD-093)";
    const int32_t space = 60000;
    int32_t generation = 0;
    // Generation-dependent filters with long runs of filtered events (whole blocks of 4,096 and more), as a forced
    // override on a busy channel gives.
    auto eligible = [&generation](int32_t index) {
        uint32_t h = static_cast<uint32_t>(index) * 2654435761u ^ static_cast<uint32_t>(generation) * 40503u;
        if (((index / 5000) + generation) % 4 == 0) return false;
        return (h >> 7) % 5 != 0;
    };
    engine::SnapshotEligibleCounter counter;
    ReferenceEligibleCounter reference;
    uint64_t seed = 0x9E3779B97F4A7C15ull;
    auto next = [&seed](uint32_t range) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        return static_cast<int32_t>(seed % range);
    };
    int32_t s = 0, e = 0;
    bool active = true;
    bool same = true;
    int steps = 0;
    for (; steps < 4000 && same; ++steps) {
        int choice = next(100);
        if (choice < 45) s = std::min(space, s + next(choice < 15 ? 6000 : 300));          // the worker sends
        else if (choice < 85) e = std::min(space, e + next(choice < 60 ? 9000 : 200));     // events become due
        else if (choice < 88) s = next(static_cast<uint32_t>(space));                      // seek / rewind
        else if (choice < 91) e = next(static_cast<uint32_t>(space));
        else if (choice < 94) ++generation;                                                // the user changes a filter
        else if (choice < 96) active = !active;
        else if (choice < 97) { counter.reset(); reference.reset(); }                      // statistics reset
        else { s = 0; e = 0; }
        if (s >= space && e >= space) { s = next(1000); e = s + next(20000); }
        int32_t g = generation;
        int64_t a = counter.count(s, e, active, g, g * 3, eligible);
        int64_t b = reference.count(s, e, active, g, g * 3, eligible);
        same = a == b && counter.first_eligible() == reference.first;
    }
    check(same, "the same count and first eligible event as v1's rescan for every call");
    check(steps == 4000, "the random sequence ran to its end");
}

// Register entry DD-065: with no send observer (and monitoring off) the engine sends straight from the stored
// events instead of building an event view first. The messages, their order and times, and the statistics must be
// the same as on the observed path, for every message shape, with and without send cost, and with monitoring on.
void test_direct_send_equivalence()
{
    g_scenario = "direct send (DD-065)";
    LoadedSong song = load(mixed_shape_events());
    for (int64_t cost : { int64_t(0), int64_t(320) }) {
        for (int monitoring = 0; monitoring < 2; ++monitoring) {
            Rig observed(cost, true);
            Rig direct(cost, false);
            observed.engine.set_channel_monitoring(monitoring != 0);
            direct.engine.set_channel_monitoring(monitoring != 0);
            observed.start(song, ProcessingMode::Queue);
            direct.start(song, ProcessingMode::Queue);
            observed.play_to_end();
            direct.play_to_end();
            bool same = observed.output.sent.size() == direct.output.sent.size() && !direct.output.sent.empty();
            for (size_t i = 0; same && i < observed.output.sent.size(); ++i) {
                const Sent& a = observed.output.sent[i];
                const Sent& b = direct.output.sent[i];
                same = a.time == b.time && a.kind == b.kind && a.packed == b.packed && a.bytes == b.bytes;
            }
            check(same, "the direct path sends the same messages at the same times as the observed path");
            PlaybackSnapshot a = observed.engine.snapshot();
            PlaybackSnapshot b = direct.engine.snapshot();
            check(a.processed_events == b.processed_events && a.processed_events == song.song->store.count(),
                "the same number of events is processed");
            check(a.dropped_events == b.dropped_events && a.current_lag_microseconds == b.current_lag_microseconds &&
                a.maximum_lag_microseconds == b.maximum_lag_microseconds &&
                a.last_dispatched_timeline_microseconds == b.last_dispatched_timeline_microseconds,
                "the same lag and dispatch statistics");
            check(direct.ended.load() == 1 && direct.failed.load() == 0, "the direct run ends normally");
            if (monitoring != 0) check_monitor_matches_reference(song, observed, direct);
        }
    }

    // The same with the Drop mode (its unfiltered burst) and a failing output.
    Rig observedDrop(0, true);
    Rig directDrop(0, false);
    observedDrop.start(song, ProcessingMode::Drop);
    directDrop.start(song, ProcessingMode::Drop);
    observedDrop.play_to_end();
    directDrop.play_to_end();
    check(observedDrop.output.sent.size() == directDrop.output.sent.size() &&
        observedDrop.engine.snapshot().processed_events == directDrop.engine.snapshot().processed_events,
        "Drop mode: the direct path sends the same messages");

    Rig failing(0, false);
    failing.output.fail_at_ = 5;
    failing.start(song, ProcessingMode::Queue);
    failing.play_to_end();
    check(failing.failed.load() == 1 && failing.failure.message == "Injected send failure.",
        "a send failure on the direct path ends playback with the output's message");
}

// an output that offers the call form of the shortcut (the direct WinMM output's driver call)
// gets the same messages at the same times, with the same statistics, as one that does not; a busy answer, a stop sign
// and an error in the middle take the output's ordinary route for that message.
void check_text(bool ok, const std::string& text) { check(ok, text.c_str()); }

void test_direct_call_equivalence()
{
    g_scenario = "direct call";
    LoadedSong song = load(mixed_shape_events());
    auto same_sent = [](const Rig& a, const Rig& b) {
        bool same = a.output.sent.size() == b.output.sent.size() && !b.output.sent.empty();
        for (size_t i = 0; same && i < a.output.sent.size(); ++i) {
            const Sent& x = a.output.sent[i];
            const Sent& y = b.output.sent[i];
            same = x.time == y.time && x.kind == y.kind && x.packed == y.packed && x.bytes == y.bytes;
        }
        return same;
    };
    for (int64_t cost : { int64_t(0), int64_t(320) }) {
        for (int variant = 0; variant < 4; ++variant) {   // 0 plain, 1 channel monitoring, 2 a busy answer, 3 the stop sign from the 4th send
            Rig plain(cost, false);
            Rig called(cost, false);
            called.output.offer_call = true;
            int callsAtStop = -1;
            plain.engine.set_channel_monitoring(variant == 1);
            called.engine.set_channel_monitoring(variant == 1);
            if (variant == 2) called.output.busy_at_ = 3;
            if (variant == 3) called.output.before_send = [&called, &callsAtStop](int number) { if (number == 4) { called.output.stop_word.store(0x80000000u); callsAtStop = called.output.direct_calls; } };
            plain.start(song, ProcessingMode::Queue);
            called.start(song, ProcessingMode::Queue);
            plain.play_to_end();
            called.play_to_end();
            const std::string name = " (cost " + std::to_string(cost) + ", variant " + std::to_string(variant) + ")";
            check_text(same_sent(plain, called), "the call form sends the same messages at the same times" + name);
            PlaybackSnapshot a = plain.engine.snapshot();
            PlaybackSnapshot b = called.engine.snapshot();
            check_text(a.processed_events == b.processed_events && a.processed_events == song.song->store.count() &&
                a.dropped_events == b.dropped_events && a.current_lag_microseconds == b.current_lag_microseconds &&
                a.maximum_lag_microseconds == b.maximum_lag_microseconds &&
                a.last_dispatched_timeline_microseconds == b.last_dispatched_timeline_microseconds,
                "the call form: the same counts, lag and dispatch statistics" + name);
            check_text(called.ended.load() == 1 && called.failed.load() == 0 && called.output.bad_call_arguments == 0,
                "the call form: the run ends normally and every call carried the output's fixed arguments" + name);
            check_text(called.output.direct_calls > 0 && called.output.call_offers > 0 && plain.output.direct_calls == 0,
                "the call form was used (" + std::to_string(called.output.direct_calls) + " calls, asked " +
                std::to_string(called.output.call_offers) + " times)" + name);
            if (variant == 2) check_text(called.output.finishes == 1, "one busy answer was finished by the output, once" + name);
            if (variant == 3) check_text(called.output.direct_calls == callsAtStop && callsAtStop >= 0 && called.output.finishes == 0,
                "after the stop sign no further direct call is made (" + std::to_string(callsAtStop) + " before it)" + name);
            if (variant == 1) check_monitor_matches_reference(song, plain, called);
        }
    }
    Rig plainFailing(0, false);
    Rig failing(0, false);
    failing.output.offer_call = true;
    plainFailing.output.fail_at_ = 5;
    failing.output.fail_at_ = 5;
    plainFailing.start(song, ProcessingMode::Queue);
    failing.start(song, ProcessingMode::Queue);
    plainFailing.play_to_end();
    failing.play_to_end();
    check_text(failing.failed.load() == 1 && failing.failure.message == "Injected send failure." && failing.output.finishes == 1 &&
        failing.output.sent.size() == plainFailing.output.sent.size() &&
        failing.engine.snapshot().processed_events == plainFailing.engine.snapshot().processed_events,
        "the call form: an error answer ends playback with the output's message, after the same messages");
}

double seconds_since(const win32::QpcClock& clock, int64_t start);

// (project decision of 12-10): an output that takes groups gets the same messages, in
// the same order and at the same times, with the same statistics and channel records, as one sent to one by one.
// Bursts of channel messages with a SysEx, a message without a third byte and a program change in between.
std::vector<TrackEvent> group_shape_events()
{
    std::vector<TrackEvent> events = mixed_shape_events();
    for (int burst = 0; burst < 4; ++burst) {
        const uint32_t tick = static_cast<uint32_t>(burst * 240);
        for (int i = 0; i < 50; ++i) {
            const uint8_t channel = static_cast<uint8_t>((i + burst) % 16);
            if (i == 7 || i == 30) events.push_back({ tick, { 0xF0, static_cast<uint8_t>(0x10 + burst), static_cast<uint8_t>(i), 0xF7 } });
            if (i == 19) events.push_back({ tick, { static_cast<uint8_t>(0xC0 | channel), static_cast<uint8_t>(burst) } });
            if (i == 41) events.push_back({ tick, { static_cast<uint8_t>(0xD0 | channel), 55 } });
            events.push_back({ tick, { static_cast<uint8_t>((i & 1 ? 0x80 : 0x90) | channel), static_cast<uint8_t>(36 + i), static_cast<uint8_t>(i & 1 ? 0 : 90) } });
        }
    }
    return events;
}

void test_group_send_equivalence()
{
    g_scenario = "group hand-over";
    LoadedSong song = load(group_shape_events());
    auto same_sent = [](const Rig& a, const Rig& b) {
        bool same = a.output.sent.size() == b.output.sent.size() && !b.output.sent.empty();
        for (size_t i = 0; same && i < a.output.sent.size(); ++i) {
            const Sent& x = a.output.sent[i];
            const Sent& y = b.output.sent[i];
            same = x.time == y.time && x.kind == y.kind && x.packed == y.packed && x.bytes == y.bytes;
        }
        return same;
    };
    auto same_statistics = [](Rig& x, Rig& y) {
        PlaybackSnapshot a = x.engine.snapshot();
        PlaybackSnapshot b = y.engine.snapshot();
        return a.processed_events == b.processed_events && a.dropped_events == b.dropped_events &&
            a.current_lag_microseconds == b.current_lag_microseconds && a.maximum_lag_microseconds == b.maximum_lag_microseconds &&
            a.last_dispatched_timeline_microseconds == b.last_dispatched_timeline_microseconds;
    };
    int groupedRuns = 0;
    // cost: 0 = free sends (groups grow to 16), 1 with every 4th send charged = sends faster than the clock's step,
    // 320 = a slow device (every group is one message, so nothing is handed over as a group).
    for (int costCase = 0; costCase < 3; ++costCase) {
        const int64_t cost = costCase == 0 ? 0 : (costCase == 1 ? 1 : 320);
        for (int variant = 0; variant < 6; ++variant) {   // 0 plain, 1 channel monitoring, 2 at most 3 taken per call, 3 at most 1, 4 Drop mode, 5 monitoring and at most 5
            Rig plain(cost, false);
            Rig grouped(cost, false);
            if (costCase == 1) { plain.output.cost_every = 4; grouped.output.cost_every = 4; }
            grouped.output.take_groups = true;
            grouped.output.group_take_limit = variant == 2 ? 3 : (variant == 3 ? 1 : (variant == 5 ? 5 : 0));
            const bool monitoring = variant == 1 || variant == 5;
            plain.engine.set_channel_monitoring(monitoring);
            grouped.engine.set_channel_monitoring(monitoring);
            const ProcessingMode mode = variant == 4 ? ProcessingMode::Drop : ProcessingMode::Queue;
            plain.start(song, mode);
            grouped.start(song, mode);
            plain.play_to_end();
            grouped.play_to_end();
            const std::string name = " (cost case " + std::to_string(costCase) + ", variant " + std::to_string(variant) + ")";
            check_text(same_sent(plain, grouped), "groups: the same messages in the same order at the same times" + name);
            check_text(same_statistics(plain, grouped) && (mode == ProcessingMode::Drop || plain.engine.snapshot().processed_events == song.song->store.count()),
                "groups: the same counts, lag and dispatch statistics" + name);
            check_text(grouped.ended.load() == 1 && grouped.failed.load() == 0 && plain.output.group_calls == 0,
                "groups: the run ends normally, and an output that does not ask gets no group" + name);
            if (cost != 320) {
                check_text(grouped.output.group_calls > 0 && grouped.output.group_largest >= 2 && grouped.output.group_largest <= 16,
                    "groups were handed over (" + std::to_string(grouped.output.group_calls) + " calls, " +
                    std::to_string(grouped.output.group_messages) + " messages offered, largest " + std::to_string(grouped.output.group_largest) + ")" + name);
                ++groupedRuns;
            }
            else check_text(grouped.output.group_calls == 0, "a slow output's groups of one message are sent one by one" + name);
            if (monitoring) check_monitor_matches_reference(song, plain, grouped);
        }
    }
    check(groupedRuns == 12, "the group path ran in every fast case");

    // A send that fails and a send that throws in the middle of a group: the same messages before it, the same
    // counts and the same end as one by one. (Send 23 is inside a burst; 5 is among the first messages.)
    for (int failAt : { 5, 23, 61 }) {
        for (int kind = 0; kind < 2; ++kind) {
            Rig plain(0, false);
            Rig grouped(0, false);
            grouped.output.take_groups = true;
            if (kind == 0) { plain.output.fail_at_ = failAt; grouped.output.fail_at_ = failAt; }
            else {
                plain.output.before_send = [failAt](int number) { if (number == failAt) throw EngineError::make("InjectedException", "Injected exception."); };
                grouped.output.before_send = plain.output.before_send;
            }
            plain.start(song, ProcessingMode::Queue);
            grouped.start(song, ProcessingMode::Queue);
            plain.play_to_end();
            grouped.play_to_end();
            const std::string name = std::string(kind == 0 ? " (failure" : " (exception") + " at send " + std::to_string(failAt) + ")";
            check_text(same_sent(plain, grouped) && plain.failed.load() == grouped.failed.load() && plain.ended.load() == grouped.ended.load() &&
                plain.failure.message == grouped.failure.message && same_statistics(plain, grouped) &&
                plain.engine.state() == grouped.engine.state(),
                "groups: the same messages, counts and end as one by one" + name);
            check_text(grouped.output.group_calls > 0, "groups were handed over before it" + name);
        }
    }
}

// an output in the "Wait so nothing is missed" situation that takes groups. Once groups of four or more
// arrive, the third message of one waits; Stop releases it: it comes back refused, the call returns with the messages
// before it taken and that one marked, and the engine keeps it and the rest of the group for the restart.
class GroupRefusingOutput : public platform::NullMidiOutput {
public:
    bool takes_short_groups() const override { return true; }
    bool try_send_short(uint32_t packed, platform::OutputStatus&) override { one(packed, false); return true; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus&) override
    {
        ++group_calls;
        for (uint32_t i = 0; i < count; ++i) {
            one(packed[i], !entered.load() && taken_ >= 40 && count >= 4 && i == 2);
            processed = i + 1;
            if (refused_) { block_place.store(static_cast<int>(i)); block_count.store(static_cast<int>(count)); return true; }
        }
        return true;
    }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_.store(true); }
    void resume_blocked_sender() override { released_.store(false); }
    std::vector<uint32_t> copy_received() { std::lock_guard<std::mutex> lock(mu_); return received; }
    std::atomic<bool> entered{ false };
    std::atomic<int> refusals{ 0 }, group_calls{ 0 }, block_place{ -1 }, block_count{ 0 };
private:
    void one(uint32_t packed, bool block)
    {
        refused_ = false;
        if (released_.load()) { refused_ = true; refusals++; return; }
        if (block) {
            entered.store(true);
            for (int i = 0; i < 30000 && !released_.load(); ++i) { win32::Win32WakeEvent idle; idle.wait(1); }
            if (released_.load()) { refused_ = true; refusals++; return; }
        }
        ++taken_;
        std::lock_guard<std::mutex> lock(mu_);
        if ((packed & 0xE0) == 0x80) received.push_back(packed);   // the song's notes (not the engine's own silencing)
    }
    int taken_ = 0;
    bool refused_ = false;
    std::atomic<bool> released_{ false };
    std::mutex mu_;
    std::vector<uint32_t> received;
};

// The engine sizes a group by how many messages the output takes within about 2 microseconds each (clock readings included).
// On a device whose clock reads cost that much by themselves (the Android emulator) no group ever forms with the real clock, so
// this test reads the clock in whole milliseconds: a burst falls into a few ticks and groups form as on a fast PC. Only the group
// sizing sees the difference; the song is all due at time 0.
class MillisecondClockServices : public win32::Win32EngineServices {
public:
    platform::Clock& clock() override { return coarse_; }
private:
    class Coarse : public platform::Clock {
    public:
        explicit Coarse(platform::Clock& real) : real_(real) {}
        int64_t now_ticks() const override { const int64_t step = real_.frequency() / 1000; return real_.now_ticks() / step * step; }
        int64_t frequency() const override { return real_.frequency(); }
    private:
        platform::Clock& real_;
    };
    Coarse coarse_{ win32::Win32EngineServices::clock() };
};

void group_send_refused_on_release(bool throughHub)
{
    g_scenario = throughHub ? "group hand-over through the MIDI In song view: Stop in the middle of a group, Wait mode" : "group hand-over: Stop in the middle of a group, Wait mode";
    std::vector<TrackEvent> events;
    std::vector<uint32_t> expected;
    for (int i = 0; i < 6000; ++i) {   // all due at once: one long burst
        const uint8_t status = static_cast<uint8_t>((i & 1 ? 0x80 : 0x90) | (i % 16));
        const uint8_t key = static_cast<uint8_t>(i % 128);
        const uint8_t velocity = static_cast<uint8_t>(i & 1 ? 0 : 1 + (i / 128) % 100);
        events.push_back({ 0, { status, key, velocity } });
        expected.push_back(msg(status, key, velocity));
    }
    LoadedSong song = load(events);
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<MillisecondClockServices>();
    std::shared_ptr<GroupRefusingOutput> output = std::make_shared<GroupRefusingOutput>();
    win32::QpcClock clock;
    // the same through the song view of a MIDI In session (SharedOutputHub), which passes the groups on in pieces of 16.
    std::shared_ptr<app::SharedOutputHub> hub = throughHub ? std::make_shared<app::SharedOutputHub>(output) : nullptr;
    std::shared_ptr<platform::MidiOutput> sink = throughHub ? hub->song_view() : std::shared_ptr<platform::MidiOutput>(output);
    PlaybackEngine engine(services);
    EngineError e = engine.start(song.playback, sink, ProcessingMode::Queue);
    check(e.ok(), "start");
    int64_t waitStart = clock.now_ticks();
    while (!output->entered.load() && engine.state() == PlaybackState::Playing && seconds_since(clock, waitStart) < 30) { win32::Win32WakeEvent idle; idle.wait(1); }
    check(output->entered.load(), "the worker waits inside the output, in the middle of a group");
    const int64_t position = engine.snapshot().intended_timeline_microseconds;
    e = engine.stop();
    check(e.ok(), "Stop succeeds");
    check(output->refusals.load() >= 1 && output->block_place.load() == 2 && output->block_count.load() >= 4,
        "the third message of a group of four or more came back refused");
    const size_t before = output->copy_received().size();
    const int32_t resume = engine.resume_event_index();
    check(resume == static_cast<int32_t>(before), "the engine's place is the refused message: the ones before it in the group count as sent");
    if (resume >= 0) engine.request_next_start_event_index(resume);
    e = engine.start(song.playback, sink, ProcessingMode::Queue, position, false, true);
    check(e.ok(), "the restart starts");
    waitStart = clock.now_ticks();
    while (engine.state() != PlaybackState::Completed && seconds_since(clock, waitStart) < 10) { win32::Win32WakeEvent idle; idle.wait(2); }
    check(engine.state() == PlaybackState::Completed, "the restarted song plays to the end");
    engine.stop();
    const std::vector<uint32_t> got = output->copy_received();
    check(got == expected, "every message arrives exactly once, in song order, across the restart");
    check(output->group_calls.load() > 0, "the output got groups");
    std::fprintf(stderr, "refused: resume %d, group of %d, received %zu of %zu, group calls %d\n", static_cast<int>(resume),
        output->block_count.load(), got.size(), expected.size(), output->group_calls.load());
}

void test_group_send_refused_on_release() { group_send_refused_on_release(false); }
void test_group_send_through_live_view() { group_send_refused_on_release(true); }   //

// the MIDI Out timing probe (--midiout-log) is called once per message even for an output that takes groups:
// with a probe set, nothing is handed over as a group.
static std::atomic<int> g_probe_calls{ 0 };
static void counting_due_probe(int64_t) { g_probe_calls.fetch_add(1); }
void test_group_send_with_timing_probe()
{
    g_scenario = "group hand-over with the MIDI Out timing probe";
    std::vector<TrackEvent> events;
    for (int i = 0; i < 200; ++i) events.push_back({ 0, { 0x90, static_cast<uint8_t>(30 + i % 60), 100 } });
    LoadedSong song = load(events);
    for (int withProbe = 0; withProbe < 2; ++withProbe) {
        Rig rig(0, false);
        rig.output.take_groups = true;
        g_probe_calls.store(0);
        if (withProbe) engine::g_send_due_probe.store(&counting_due_probe);
        rig.start(song, ProcessingMode::Queue);
        rig.play_to_end();
        engine::g_send_due_probe.store(nullptr);
        check(rig.ended.load() == 1 && rig.failed.load() == 0, "the run ends normally");
        if (withProbe) {
            check_text(rig.output.group_calls == 0, "with a probe set no group is handed over (" + std::to_string(rig.output.group_calls) + " group calls)");
            check_text(g_probe_calls.load() == 200, "the probe is called once per message (" + std::to_string(g_probe_calls.load()) + " of 200)");
        }
        else check(rig.output.group_calls > 0, "without a probe groups are handed over");
    }
}
double seconds_since(const win32::QpcClock& clock, int64_t start);

// Register entry DD-065: the lag statistics of a burst. One hundred events are due at the same instant and each send
// takes `cost` microseconds of virtual time, so the event sent last is `100 * cost` late: that is the maximum lag.
// The clock is read once per group of events (the group is longer the cheaper the send), and the lag of the last
// event of the burst must come out exactly the same for every group size. The same test passes on the engine as it
// was before that change (a clock read after every send).
void test_burst_lag_statistics()
{
    g_scenario = "burst lag (DD-065)";
    std::vector<TrackEvent> events;
    for (int i = 0; i < 100; ++i) events.push_back({ 0, { 0x90, static_cast<uint8_t>(30 + i % 60), 100 } });
    LoadedSong song = load(events);
    for (int64_t cost : { int64_t(0), int64_t(1), int64_t(3), int64_t(7), int64_t(320) }) {
        for (int observe = 0; observe < 2; ++observe) {
            Rig rig(cost, observe != 0);
            rig.start(song, ProcessingMode::Queue);
            rig.play_to_end();
            PlaybackSnapshot s = rig.engine.snapshot();
            check(rig.ended.load() == 1 && rig.failed.load() == 0, "the run ends normally");
            check(s.processed_events == 100, "all events are processed");
            check(s.maximum_lag_microseconds == 100 * cost, "the last event of the burst, sent 100 sends late, sets the maximum lag");        }
    }
}

// the send group size is 16 (today's behaviour) unless a measuring tool or a test overrides it; the
// override is clamped to 1..64, and whichever size is used, every event is sent and the lag statistic is the same.
void test_send_group_max_override()
{
    g_scenario = "send group max override";
    check(engine::EngineCore::kDefaultSendGroupMax == 16, "the shipped group size is 16");
    check(engine::EngineCore::test_send_group_max() == 16, "no override: the group size is 16");
    std::vector<TrackEvent> events;
    for (int i = 0; i < 100; ++i) events.push_back({ 0, { 0x90, static_cast<uint8_t>(30 + i % 60), 100 } });
    LoadedSong song = load(events);
    for (int32_t value : { 1, 4, 64, 1000, 0 }) {
        engine::EngineCore::set_test_send_group_max(value);
        check(engine::EngineCore::test_send_group_max() == (value < 1 ? 1 : value > 64 ? 64 : value), "the override is clamped to 1..64");
        Rig rig(3, false);
        rig.start(song, ProcessingMode::Queue);
        rig.play_to_end();
        PlaybackSnapshot s = rig.engine.snapshot();
        check(rig.ended.load() == 1 && rig.failed.load() == 0, "the run ends normally");
        check(s.processed_events == 100, "all events are processed");
        check(s.maximum_lag_microseconds == 100 * 3, "the lag statistic does not depend on the group size");
    }
    engine::EngineCore::set_test_send_group_max(engine::EngineCore::kDefaultSendGroupMax);
    check(engine::EngineCore::test_send_group_max() == 16, "restored: the group size is 16 again");
}

// TRACE-3 row 7, the part OPTIM1 left out): the test switch "one clock reading per burst". With
// it on, an immediate burst starts its stopwatch at the reading the worker took for the song clock instead of reading
// again. The virtual clock moves only on sends, so the time between the two readings is zero here: every message, its
// time, the lag statistics and the Output-paced pacing must come out exactly as with the switch off. What must differ:
// the bursts that reused the reading (counted), and only with Output-paced off (with it on the switch does nothing).
void test_one_clock_read_switch()
{
    g_scenario = "one clock reading per burst";
    check(!engine::EngineCore::test_one_clock_read(), "the switch is off unless set");
    // 40 chords of 4 notes, 2 ticks apart (each chord is one burst), then a 100-note burst at one instant.
    std::vector<TrackEvent> events;
    for (int c = 0; c < 40; ++c)
        for (int n = 0; n < 4; ++n) events.push_back({ static_cast<uint32_t>(c * 2), { 0x90, static_cast<uint8_t>(40 + n * 3 + c % 7), 100 } });
    for (int i = 0; i < 100; ++i) events.push_back({ 90, { 0x90, static_cast<uint8_t>(30 + i % 60), 100 } });
    LoadedSong song = load(events);
    struct Result {
        std::vector<int64_t> times; std::vector<uint32_t> messages;
        int64_t processed = 0, maximumLag = 0, slips = 0, holds = 0; int32_t reused = 0; bool ended = false;
    };
    auto runOnce = [&](bool on, ProcessingMode mode, int64_t cost, bool paced, int costEvery) {
        engine::EngineCore::set_test_one_clock_read(on);
        Result r;
        Rig rig(cost, false);
        rig.output.cost_every = costEvery;
        rig.engine.set_output_paced_timeline(paced);
        const int32_t reusedBefore = engine::EngineCore::test_one_clock_reads_reused();
        const int64_t slipsBefore = engine::EngineCore::test_output_paced_group_slips();
        const int64_t holdsBefore = engine::EngineCore::test_output_paced_holds();
        rig.start(song, mode);
        rig.play_to_end();
        r.reused = engine::EngineCore::test_one_clock_reads_reused() - reusedBefore;
        r.slips = engine::EngineCore::test_output_paced_group_slips() - slipsBefore;
        r.holds = engine::EngineCore::test_output_paced_holds() - holdsBefore;
        PlaybackSnapshot s = rig.engine.snapshot();
        r.processed = s.processed_events;
        r.maximumLag = s.maximum_lag_microseconds;
        r.ended = rig.ended.load() == 1 && rig.failed.load() == 0;
        for (const Sent& m : rig.output.sent)
            if (m.worker && m.kind == platform::RecordedMessage::Short) { r.times.push_back(m.time); r.messages.push_back(m.packed); }
        engine::EngineCore::set_test_one_clock_read(false);
        return r;
    };
    for (ProcessingMode mode : { ProcessingMode::Queue, ProcessingMode::Drop }) {
        const std::string name = mode == ProcessingMode::Queue ? "Queue" : "Drop";
        for (int64_t cost : { int64_t(0), int64_t(3), int64_t(320) }) {
            for (int paced = 0; paced < 2; ++paced) {
                const std::string what = name + ", send cost " + std::to_string(cost) + (paced ? ", Output-paced" : "");
                const Result off = runOnce(false, mode, cost, paced != 0, paced ? 4 : 1);
                const Result on = runOnce(true, mode, cost, paced != 0, paced ? 4 : 1);
                check_text(off.ended && on.ended, what + ": both runs end normally");
                check_text(off.processed == 260 && on.processed == 260, what + ": all 260 events are processed (" +
                    std::to_string(off.processed) + " off, " + std::to_string(on.processed) + " on)");
                check_text(on.messages == off.messages, what + ": the same messages in the same order");
                check_text(on.times == off.times, what + ": every message at the same (virtual) time");
                check_text(on.maximumLag == off.maximumLag, what + ": the same maximum lag (" + std::to_string(off.maximumLag) +
                    " off, " + std::to_string(on.maximumLag) + " on)");
                check_text(on.slips == off.slips && on.holds == off.holds, what + ": the same Output-paced group slips and holds");
                check_text(off.reused == 0, what + ": switch off, no burst reuses the reading");
                if (paced) check_text(on.reused == 0, what + ": Output-paced on, no burst reuses the reading (" + std::to_string(on.reused) + ")");
                else check_text(on.reused >= 41, what + ": switch on, every burst reuses the reading (" + std::to_string(on.reused) + " of at least 41)");
            }
        }
    }
    check(!engine::EngineCore::test_one_clock_read(), "restored: the switch is off again");
}

// the test-only "evenly later" catch-up for Wait mode. A song of note-ons 2 ticks (10.4 ms)
// apart; the first send stalls 100 ms (a paint, a slow driver call). Without the catch-up the messages due meanwhile go out
// in one burst; with it they keep their written spacing (shortened by the catch-up speed) and the song comes back on time.
static std::vector<int64_t> engcatch_run(int pct, int maxMs, ProcessingMode mode, std::vector<uint32_t>* order = nullptr,
    int notes = 200)
{
    engine::set_test_engine_catchup(pct, maxMs);
    std::vector<TrackEvent> events;
    for (int i = 0; i < notes; ++i)
        events.push_back({ static_cast<uint32_t>(2 * i), { 0x90, static_cast<uint8_t>(30 + i % 60), 100 } });
    LoadedSong song = load(events);
    Rig rig(0, false);
    rig.output.first_send_cost = 100000;
    rig.start(song, mode);
    rig.play_to_end();
    engine::set_test_engine_catchup(0, 1000);
    check(rig.ended.load() == 1 && rig.failed.load() == 0, "engcatch: the run ends normally");
    std::vector<int64_t> times;
    for (const Sent& s : rig.output.sent) {
        if (s.kind != platform::RecordedMessage::Short || (s.packed & 0xF0) != 0x90) continue;
        times.push_back(s.time);
        if (order != nullptr) order->push_back(s.packed);
    }
    return times;
}

static int engcatch_largest_same_time(const std::vector<int64_t>& t)
{
    int best = 1, run = 1;
    for (size_t i = 1; i < t.size(); ++i) { run = t[i] == t[i - 1] ? run + 1 : 1; best = std::max(best, run); }
    return best;
}

void test_engine_catchup()
{
    g_scenario = "engine catch-up";
    const int64_t spacing = 10416;   // 2 ticks of 5208.33 us (rounded down)
    // The math on its own (1 MHz ticks): the lag shrinks by pct % of the elapsed time; the wait target is never early.
    engine::EngineCatchup c;
    c.configure(10, 1000, 1000000);
    check(c.on() && c.max_ticks == 1000000 && c.slack_ticks == 2000, "engcatch: configure 10 %, 1000 ms");
    c.update(0);
    check(!c.note_first_due(-1000, 0), "engcatch: 1 ms late is jitter, no lag");
    check(c.note_first_due(-100000, 0) && c.lag_ticks == 100000, "engcatch: 100 ms late sets a 100 ms lag");
    check(c.admit_time(0) == -100000, "engcatch: messages are compared with now minus the lag");
    check(c.due_time(-90000, 0) == 9091, "engcatch: the next message, 10 ms later in the song, is due 10/1.1 ms later");
    c.update(9091);
    check(c.admit_time(9091) >= -90000, "engcatch: and is admitted then");
    c.update(1009091);
    check(c.lag_ticks == 0, "engcatch: after 1 s at 10 % the 100 ms lag is gone");
    check(c.due_time(2000000, 1009091) == 2000000, "engcatch: no lag, no shift");
    c.configure(10, 20, 1000000);
    c.update(0);
    check(c.note_first_due(-100000, 0) && c.lag_ticks == 20000, "engcatch: the lag never exceeds the maximum");
    c.configure(0, 1000, 1000000);
    c.update(0);
    check(!c.on() && !c.note_first_due(-100000, 0) && c.admit_time(0) == 0, "engcatch: 0 % is off");
    engine::set_test_engine_catchup(250, 9999);
    check(engine::test_engine_catchup_percent() == 100 && engine::test_engine_catchup_max_ms() == 5000, "engcatch: the switch is clamped");
    engine::set_test_engine_catchup(0, 1000);
    check(engine::test_engine_catchup_percent() == 0, "engcatch: off by default after the reset");

    // Off: today's burst after the stall (the control).
    std::vector<uint32_t> orderOff, orderOn;
    std::vector<int64_t> off = engcatch_run(0, 1000, ProcessingMode::Queue, &orderOff);
    check(off.size() == 200, "engcatch off: every note is sent");
    check(engcatch_largest_same_time(off) >= 9, "engcatch off: the notes due during the stall go out together");

    // On, 10 %, at most 1000 ms: no two notes together, each gap at least the written spacing / 1.1, same order, back on time.
    std::vector<int64_t> on = engcatch_run(10, 1000, ProcessingMode::Queue, &orderOn);
    check(on.size() == 200 && orderOn == orderOff, "engcatch on: every note is sent, in the same order");
    check(engcatch_largest_same_time(on) == 1, "engcatch on: no burst after the stall");
    int64_t smallest = INT64_MAX;
    for (size_t i = 2; i < on.size(); ++i) smallest = std::min(smallest, on[i] - on[i - 1]);
    check(smallest >= spacing * 100 / 110 - 2, "engcatch on: every gap after the stall is at least the written spacing / 1.1");
    check(on[2] - on[1] >= spacing * 100 / 110 - 2 && on[1] >= 100000, "engcatch on: the second note starts the even catch-up");
    check(on.back() - off.back() <= 2 && on.back() >= 199 * spacing, "engcatch on: the last note is back on time");
    check(on[20] > off[20] + 30000, "engcatch on: notes stay late longer (the downside)");

    // A maximum of 20 ms: lateness beyond it still goes out together, but less of it than with the catch-up off.
    std::vector<int64_t> capped = engcatch_run(10, 20, ProcessingMode::Queue);
    int cappedRun = engcatch_largest_same_time(capped);
    check(capped.size() == 200 && cappedRun > 1 && cappedRun < engcatch_largest_same_time(off), "engcatch max 20 ms: a smaller burst");

    // The Drop modes do not use it: the same send times with it on and off.
    check(engcatch_run(10, 1000, ProcessingMode::Drop) == engcatch_run(0, 1000, ProcessingMode::Drop), "engcatch: Drop mode unchanged");
}

// An output that blocks inside its Nth short send until released.
class BlockAtOutput: public platform::NullMidiOutput {
public:
    explicit BlockAtOutput(int blockAt) : blockAt_(blockAt) {}
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t) override
    {
        if (++sends_ == blockAt_) {
            entered.store(true);
            release_.wait(30000);
        }
        return platform::OutputStatus::success();
    }
    void release() { release_.set(); }
    std::atomic<bool> entered{ false };

private:
    int blockAt_;
    std::atomic<int> sends_{ 0 };
    win32::Win32WakeEvent release_;
};

// Register entry DD-065: the burst publishes the event being sent without the engine lock. A reader that looks
// while the output call is blocked must see the same picture as before: the event in service, and everything
// already due behind it as the queue.
void test_burst_snapshot_while_send_blocked()
{
    g_scenario = "burst snapshot (DD-065)";
    std::vector<TrackEvent> events;
    for (int i = 0; i < 40; ++i) events.push_back({ 0, { 0x90, static_cast<uint8_t>(30 + i), 100 } });
    LoadedSong song = load(events);
    const int64_t due = song.song->store.count();
    check(due == 40, "forty events, all due at once");
    for (int blockAt : { 1, 3, 17 }) {
        std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
        std::shared_ptr<BlockAtOutput> output = std::make_shared<BlockAtOutput>(blockAt);
        win32::QpcClock clock;
        PlaybackEngine engine(services);
        EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
        check(e.ok(), "start");
        int64_t waitStart = clock.now_ticks();
        while (!output->entered.load() && seconds_since(clock, waitStart) < 30) {
            win32::Win32WakeEvent idle;
            idle.wait(1);
        }
        check(output->entered.load(), "the worker is blocked in the output call");
        PlaybackSnapshot s = engine.snapshot();
        // 40 events are due; blockAt - 1 are gone, one is in the output call, the rest wait.
        check(s.outstanding_events == due + 1 - blockAt && s.queue_length == due - blockAt,
            "while a send is blocked the snapshot shows the event in service and the due events behind it");
        output->release();
        win32::Win32WakeEvent done;
        int64_t releaseStart = clock.now_ticks();
        while (engine.state() == PlaybackState::Playing && seconds_since(clock, releaseStart) < 5) done.wait(1);
        PlaybackSnapshot end = engine.snapshot();
        check(end.processed_events == 40 && end.outstanding_events == 0, "released: all events are processed");
    }
}

void test_win32_services_smoke()
{
    g_scenario = "win32 services";
    LoadedSong song = load({ { 0, { 0x90, 60, 100 } }, { 2, { 0x80, 60, 0 } }, { 4, { 0x90, 62, 100 } },
        { 6, { 0x80, 62, 0 } } });
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<platform::NullMidiOutput> output = std::make_shared<platform::NullMidiOutput>();
    std::atomic<int> ended(0);
    {
        PlaybackEngine engine(services);
        engine.set_playback_ended_handler([&] { ended++; });
        EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
        check(e.ok(), "real-time start");
        win32::QpcClock clock;
        int64_t deadline = clock.now_ticks() + clock.frequency() * 5;
        // The state turns Completed first; the ended handler runs a moment later (engine_worker.cpp: state_ is set under the lock, the handler is called after it). Wait for both.
        while ((engine.state() == PlaybackState::Playing || ended.load() == 0) && clock.now_ticks() < deadline) {
            win32::Win32WakeEvent idle;
            idle.wait(2);
        }
        check(engine.state() == PlaybackState::Completed && ended.load() == 1, "real-time playback completes");
        check(engine.snapshot().processed_events == 4, "real-time playback sends everything");
    }
}

// An output whose first short send blocks (like a hung driver call) until
// the test releases it.
class BlockingOutput : public platform::NullMidiOutput {
public:
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t) override
    {
        if (!blocked_once_.exchange(true)) {
            entered.store(true);
            release_.wait(30000);
        }
        sends++;
        return platform::OutputStatus::success();
    }
    platform::OutputStatus reset() override
    {
        resets++;
        return platform::OutputStatus::success();
    }
    void release() { release_.set(); }
    std::atomic<bool> entered{ false };
    std::atomic<int> sends{ 0 };
    std::atomic<int> resets{ 0 };

private:
    std::atomic<bool> blocked_once_{ false };
    win32::Win32WakeEvent release_;
};

double seconds_since(const win32::QpcClock& clock, int64_t start)
{
    return static_cast<double>(clock.now_ticks() - start) / static_cast<double>(clock.frequency());
}

// a device that vanishes mid-song refuses every send, then the reset and the all-notes-off. The worker
// ends on the failure; Stop and Dispose must still finish without an error, and nothing stays attached.
class VanishingOutput : public platform::NullMidiOutput {
public:
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t) override
    {
        if (++sends > 2 || silenceBroken) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device was unplugged.");
        return platform::OutputStatus::success();
    }
    platform::OutputStatus reset() override
    {
        if (silenceBroken || sends > 2) { ++refused; return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device was unplugged."); }
        return platform::OutputStatus::success();
    }
    platform::OutputStatus panic() override
    {
        if (silenceBroken || sends > 2) { ++refused; return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device was unplugged."); }
        return platform::OutputStatus::success();
    }
    std::atomic<int> sends{ 0 };
    std::atomic<int> refused{ 0 };
    std::atomic<bool> silenceBroken{ false };
};

void test_stop_and_dispose_after_device_loss()
{
    g_scenario = "device loss";
    std::vector<TrackEvent> events;
    for (int i = 0; i < 40; ++i) events.push_back({ static_cast<uint32_t>(i * 20), { 0x90, 60, 100 } });
    LoadedSong song = load(events);
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    win32::QpcClock clock;
    {
        std::shared_ptr<VanishingOutput> output = std::make_shared<VanishingOutput>();
        std::unique_ptr<PlaybackEngine> engine(new PlaybackEngine(services));
        check(engine->start(song.playback, output, ProcessingMode::Queue).ok(), "start");
        int64_t t0 = clock.now_ticks();
        while (engine->has_live_worker() && seconds_since(clock, t0) < 5) { win32::Win32WakeEvent idle; idle.wait(1); }
        check(!engine->has_live_worker(), "the worker ended on the failed send");
        check(output->refused.load() >= 1, "the worker tried its panic and the device refused it");
        EngineError e = engine->stop();
        check(e.ok(), "Stop after the device loss returns without an error");
        e = engine->stop();
        check(e.ok(), "a second Stop returns without an error");
        e = engine->dispose();
        check(e.ok(), "Dispose after the device loss returns without an error");
        check(!engine->has_live_worker(), "no worker after Dispose");
        check(!engine->has_attached_output() && !engine->has_attached_song(), "the song and the output are detached");
    }
    {
        // Control: a healthy output (no earlier failure) whose reset and panic fail is still reported by Stop and Dispose.
        std::shared_ptr<VanishingOutput> output = std::make_shared<VanishingOutput>();
        output->sends = -1000000;   // sends succeed
        std::unique_ptr<PlaybackEngine> engine(new PlaybackEngine(services));
        LoadedSong shortSong = load({ { 0, { 0x90, 60, 100 } }, { 2, { 0x80, 60, 0 } } });
        check(engine->start(shortSong.playback, output, ProcessingMode::Queue).ok(), "control: start");
        int64_t t0 = clock.now_ticks();
        while (engine->state() == PlaybackState::Playing && seconds_since(clock, t0) < 5) { win32::Win32WakeEvent idle; idle.wait(1); }
        output->silenceBroken.store(true);
        EngineError e = engine->stop();
        check(!e.ok(), "control: a failing silence with no earlier failure is still reported by Stop");
        e = engine->dispose();
        check(!e.ok(), "control: and by Dispose");
        check(!engine->has_attached_output(), "control: but Dispose still detached the output");
    }
}

// v1 abandons a worker blocked in an output call after its bounded waits:
// Stop and Dispose return after v1's 2000 ms timeout with v1's text, and the
// released worker later finishes against memory it still owns.
void test_hung_output_abandoned()
{
    g_scenario = "hung output";
    LoadedSong song = load({ { 0, { 0x90, 60, 100 } }, { 2, { 0x80, 60, 0 } }, { 4, { 0x90, 62, 100 } },
        { 6, { 0x80, 62, 0 } } });
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<BlockingOutput> output = std::make_shared<BlockingOutput>();
    win32::QpcClock clock;
    std::unique_ptr<PlaybackEngine> engine(new PlaybackEngine(services));
    EngineError e = engine->start(song.playback, output, ProcessingMode::Queue);
    check(e.ok(), "start");
    int64_t waitStart = clock.now_ticks();
    while (!output->entered.load() && seconds_since(clock, waitStart) < 30) {
        win32::Win32WakeEvent idle;
        idle.wait(1);
    }
    check(output->entered.load(), "worker is blocked in the output call");

    int64_t stopStart = clock.now_ticks();
    e = engine->stop();
    double stopSeconds = seconds_since(clock, stopStart);
    check(e.type == "PlaybackWorkerTimeoutException" &&
        e.message == "The MIDI output call did not return within 2000 ms while stopping playback. Playback remains "
            "stopped and no replacement scheduler was started. The output is not reset concurrently with its active "
            "call; a final reset and all-notes-off panic will run after that call returns.",
        "Stop times out with v1's text");
    check(stopSeconds >= 1.9 && stopSeconds < 4.0, "Stop returns after v1's 2000 ms wait");
    check(engine->state() == PlaybackState::Stopped && engine->has_live_worker(), "stopped, worker still blocked");

    int64_t disposeStart = clock.now_ticks();
    engine.reset();  // v1 Dispose: Unload -> Stop times out again, then the worker is abandoned
    double disposeSeconds = seconds_since(clock, disposeStart);
    check(disposeSeconds >= 1.9 && disposeSeconds < 4.0, "Dispose returns after v1's 2000 ms wait");
    check(output.use_count() > 1, "the abandoned worker still owns the output");

    output->release();
    int64_t releaseStart = clock.now_ticks();
    while (output.use_count() > 1 && seconds_since(clock, releaseStart) < 5) {
        win32::Win32WakeEvent idle;
        idle.wait(1);
    }
    check(output.use_count() == 1, "the released worker finished and freed the engine");
    check(output->resets.load() == 1, "the worker's final reset ran after the call returned");
}

// an output that makes the sender wait (a synth with a full event buffer, "Wait", no limit) and is told by
// release_blocked_sender() to let it go. Stop and Pause must call it before they wait for the worker.
class ReleasableOutput : public platform::NullMidiOutput {
public:
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t) override
    {
        if (!released_.load()) {
            entered.store(true);
            // wait on a condition that release_blocked_sender() signals, not a 1 ms poll: on a loaded PC every poll
            // step can be delayed, and the test would then measure the poll, not the engine. (Same 30 s limit as before.)
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait_for(lock, std::chrono::seconds(30), [this] { return released_.load(); });
        }
        return platform::OutputStatus::success();
    }
    void release_blocked_sender() override { releases++; { std::lock_guard<std::mutex> lock(mu_); released_.store(true); } cv_.notify_all(); }
    void resume_blocked_sender() override { resumes++; std::lock_guard<std::mutex> lock(mu_); released_.store(false); }
    std::atomic<bool> entered{ false };
    std::atomic<int> releases{ 0 };
    std::atomic<int> resumes{ 0 };
private:
    std::atomic<bool> released_{ false };
    std::mutex mu_;
    std::condition_variable cv_;
};

void test_stop_releases_waiting_sender()
{
    g_scenario = "release waiting sender";
    for (int variant = 0; variant < 2; ++variant) {   // 0 = Stop, 1 = Pause
        LoadedSong song = load({ { 0, { 0x90, 60, 100 } }, { 2, { 0x80, 60, 0 } }, { 4, { 0x90, 62, 100 } },
            { 6, { 0x80, 62, 0 } } });
        std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
        std::shared_ptr<ReleasableOutput> output = std::make_shared<ReleasableOutput>();
        win32::QpcClock clock;
        PlaybackEngine engine(services);
        EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
        check(e.ok(), "start");
        int64_t waitStart = clock.now_ticks();
        while (!output->entered.load() && seconds_since(clock, waitStart) < 30) { win32::Win32WakeEvent idle; idle.wait(1); }
        check(output->entered.load(), "worker is waiting inside the output");
        int64_t t0 = clock.now_ticks();
        e = variant == 0 ? engine.stop() : engine.pause();
        double s = seconds_since(clock, t0);
        check(e.ok(), variant == 0 ? "Stop succeeds" : "Pause succeeds");
        check(s < 0.1, variant == 0 ? "Stop returns within 100 ms of a waiting sender" : "Pause returns within 100 ms of a waiting sender");
        check(output->releases.load() >= 1, "the output was told to release its waiting sender");
        engine.stop();
        // Playing again lets the sender wait again (the output is resumed before the new worker starts).
        output->entered.store(false);
        e = engine.start(song.playback, output, ProcessingMode::Queue);
        check(e.ok() && output->resumes.load() >= 1, "starting again resumes the output");
        engine.stop();
    }
}

// (review P1-2 of an earlier change): like an integrated synth with a full event buffer in "Wait so nothing is
// missed": the send of message `block_at` waits; when Stop releases it, that message comes back refused ("stopped while
// waiting") and reports so through take_refused_on_release(); later sends are refused the same way until resumed.
class RefusingOnReleaseOutput : public platform::NullMidiOutput {
public:
    explicit RefusingOnReleaseOutput(int blockAt) : block_at_(blockAt) {}
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (released_.load()) { refused_ = true; refusals++; return platform::OutputStatus::success(); }
        if (++sends_ == block_at_) {
            entered.store(true);
            for (int i = 0; i < 30000 && !released_.load(); ++i) { win32::Win32WakeEvent idle; idle.wait(1); }
            if (released_.load()) { refused_ = true; refusals++; return platform::OutputStatus::success(); }
        }
        std::lock_guard<std::mutex> lock(mu_);
        if ((packed & 0xE0) == 0x80) received.push_back(packed);   // the song's notes (not the engine's own silencing)
        return platform::OutputStatus::success();
    }
    bool take_refused_on_release() override { takes++; const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_.store(true); }
    void resume_blocked_sender() override { released_.store(false); }
    std::vector<uint32_t> copy_received() { std::lock_guard<std::mutex> lock(mu_); return received; }
    std::atomic<bool> entered{ false };
    std::atomic<int> refusals{ 0 };
    std::atomic<int> takes{ 0 };
private:
    int block_at_;
    int sends_ = 0;
    bool refused_ = false;
    std::atomic<bool> released_{ false };
    std::mutex mu_;
    std::vector<uint32_t> received;
};

// Wait (Queue) mode: a restart (Stop, continue at the engine's place) after the refused message sends it again, so every
// message arrives exactly once, in song order. 0 = the immediate burst, 1 = the simulated service time (one event in
// service at a time). Drop mode (2): a refusal there is an ordinary drop and the engine never asks.
void test_restart_after_refused_on_release()
{
    g_scenario = "restart after a send refused at Stop";
    for (int variant = 0; variant < 3; ++variant) {
        std::vector<TrackEvent> events;
        std::vector<uint32_t> expected;
        for (int i = 0; i < 20; ++i) {
            events.push_back({ static_cast<uint32_t>(i * 4), { 0x90, static_cast<uint8_t>(40 + i), 100 } });
            events.push_back({ static_cast<uint32_t>(i * 4 + 2), { 0x80, static_cast<uint8_t>(40 + i), 0 } });
            expected.push_back(0x90u | (static_cast<uint32_t>(40 + i) << 8) | (100u << 16));
            expected.push_back(0x80u | (static_cast<uint32_t>(40 + i) << 8));
        }
        LoadedSong song = load(events);
        const int blockAt = 7;   // the 7th message: the note-on of the 4th note
        std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
        std::shared_ptr<RefusingOnReleaseOutput> output = std::make_shared<RefusingOnReleaseOutput>(blockAt);
        win32::QpcClock clock;
        PlaybackEngine engine(services);
        if (variant == 1) {
            engine.set_simulate_slowdown(true);
            engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 2000, 31250, 0);
        }
        const ProcessingMode mode = variant == 2 ? ProcessingMode::Drop : ProcessingMode::Queue;
        EngineError e = engine.start(song.playback, output, mode);
        check(e.ok(), "start");
        int64_t waitStart = clock.now_ticks();
        while (!output->entered.load() && seconds_since(clock, waitStart) < 30) { win32::Win32WakeEvent idle; idle.wait(1); }
        check(output->entered.load(), "the worker waits inside the output");
        const int64_t position = engine.snapshot().intended_timeline_microseconds;
        e = engine.stop();
        check(e.ok(), "Stop succeeds");
        check(output->refusals.load() >= 1, "the waiting message came back refused");
        if (variant == 2) {
            check(output->takes.load() == 0, "Drop mode: the engine does not ask about refusals (a refusal is a drop)");
            check(engine.resume_event_index() < 0, "Drop mode: no place is kept for a restart");
            continue;
        }
        const int32_t resume = engine.resume_event_index();
        check(resume == blockAt - 1, "Wait mode: the engine's place is the refused message, not the one after it");
        if (resume >= 0) engine.request_next_start_event_index(resume);
        e = engine.start(song.playback, output, ProcessingMode::Queue, position, false, true);
        check(e.ok(), "the restart starts");
        waitStart = clock.now_ticks();
        while (engine.state() != PlaybackState::Completed && seconds_since(clock, waitStart) < 10) {
            win32::Win32WakeEvent idle;
            idle.wait(2);
        }
        check(engine.state() == PlaybackState::Completed, "the restarted song plays to the end");
        engine.stop();
        const std::vector<uint32_t> got = output->copy_received();
        check(got == expected, variant == 0
            ? "Wait mode, burst: every message arrives exactly once, in song order, across the restart"
            : "Wait mode, service time: every message arrives exactly once, in song order, across the restart");
        std::fprintf(stderr, "variant %d: resume %d, received %zu of %zu, refusals %d\n", variant,
            static_cast<int>(resume), got.size(), expected.size(), output->refusals.load());
    }
}

// an output whose send number `block_at` waits. With `fail_on_release` the engine's Stop releases it and the
// send fails (the device went away while stopping); otherwise only go() lets it return (a stuck driver call). Records
// short messages, resets and panics in order.
class StopRaceOutput : public platform::NullMidiOutput {
public:
    enum Kind { Short, Reset, Panic };
    struct Entry { Kind kind; uint32_t packed; };
    StopRaceOutput(int blockAt, bool failOnRelease) : block_at_(blockAt), fail_on_release_(failOnRelease) {}
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t packed) override
    {
        if (++sends_ == block_at_) {
            entered.store(true);
            for (int i = 0; i < 10000 && !go_.load() && !(fail_on_release_ && released_.load()); ++i) {
                win32::Win32WakeEvent idle;
                idle.wait(1);
            }
            if (fail_on_release_ && released_.load())
                return platform::OutputStatus::failure(platform::OutputErrorKind::IoError, "Injected: the device went away.");
        }
        add(Short, packed);
        return platform::OutputStatus::success();
    }
    platform::OutputStatus reset() override { add(Reset, 0); return platform::OutputStatus::success(); }
    platform::OutputStatus panic() override { add(Panic, 0); return platform::OutputStatus::success(); }
    void release_blocked_sender() override { released_.store(true); }
    void resume_blocked_sender() override { released_.store(false); }
    void go() { go_.store(true); }
    std::vector<Entry> copy() { std::lock_guard<std::mutex> lock(mu_); return log_; }
    std::atomic<bool> entered{ false };
private:
    void add(Kind kind, uint32_t packed) { std::lock_guard<std::mutex> lock(mu_); log_.push_back({ kind, packed }); }
    int block_at_;
    bool fail_on_release_;
    int sends_ = 0;
    std::atomic<bool> go_{ false };
    std::atomic<bool> released_{ false };
    std::mutex mu_;
    std::vector<Entry> log_;
};

// real threads, but the stop's timed join can be made to give up at a chosen moment: when armed, the join first
// runs the hook (which lets the stuck output call return), then waits until the worker has really finished, then reports
// "did not finish in time". That is the worst case of the review's window: the worker's call returned after the join gave
// up and before the stop took the engine's lock again.
class JoinRaceServices : public platform::EngineServices {
public:
    explicit JoinRaceServices(std::shared_ptr<win32::Win32EngineServices> inner) : inner_(std::move(inner)) {}
    platform::Clock& clock() override { return inner_->clock(); }
    std::unique_ptr<platform::WakeEvent> create_wake_event(platform::WakeEventRole role, bool initiallySet, bool autoReset) override
    {
        return inner_->create_wake_event(role, initiallySet, autoReset);
    }
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError& error) override
    {
        return inner_->create_waiter(wake, error);
    }
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority,
        const char* name, platform::PlatformError& error) override
    {
        std::unique_ptr<platform::Thread> t = inner_->start_thread(std::move(body), priority, name, error);
        if (!t) return t;
        return std::unique_ptr<platform::Thread>(new RaceThread(std::move(t), this));
    }
    std::function<void()> on_timed_join;   // set by the test; used once
private:
    class RaceThread : public platform::Thread {
    public:
        RaceThread(std::unique_ptr<platform::Thread> inner, JoinRaceServices* owner) : inner_(std::move(inner)), owner_(owner) {}
        void join() override { inner_->join(); }
        bool join(int32_t timeoutMilliseconds) override
        {
            std::function<void()> hook;
            hook.swap(owner_->on_timed_join);
            if (!hook) return inner_->join(timeoutMilliseconds);
            hook();
            inner_->join();
            return false;
        }
        bool is_alive() const override { return inner_->is_alive(); }
        bool is_current() const override { return inner_->is_current(); }
        void detach() override { inner_->detach(); }
    private:
        std::unique_ptr<platform::Thread> inner_;
        JoinRaceServices* owner_;
    };
    std::shared_ptr<win32::Win32EngineServices> inner_;
};

static std::vector<TrackEvent> wrfix_song(uint32_t firstTick, std::vector<uint32_t>& expected)
{
    std::vector<TrackEvent> events;
    for (int i = 0; i < 20; ++i) {
        events.push_back({ firstTick + static_cast<uint32_t>(i * 4), { 0x90, static_cast<uint8_t>(40 + i), 100 } });
        events.push_back({ firstTick + static_cast<uint32_t>(i * 4 + 2), { 0x80, static_cast<uint8_t>(40 + i), 0 } });
        expected.push_back(0x90u | (static_cast<uint32_t>(40 + i) << 8) | (100u << 16));
        expected.push_back(0x80u | (static_cast<uint32_t>(40 + i) << 8));
    }
    return events;
}

// holds every worker thread it starts until `release` says so (at most 30 s): a PC too busy to run it.
class HeldWorkerServices : public JoinRaceServices {
public:
    explicit HeldWorkerServices(std::shared_ptr<win32::Win32EngineServices> inner) : JoinRaceServices(std::move(inner)) {}
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority priority,
        const char* name, platform::PlatformError& error) override
    {
        if (!hold.load()) return JoinRaceServices::start_thread(std::move(body), priority, name, error);
        return JoinRaceServices::start_thread([this, body] {
            const auto t0 = std::chrono::steady_clock::now();
            while (!release() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            body();
        }, priority, name, error);
    }
    std::atomic<bool> hold{ false };
    std::function<bool()> release;
};

// two option switches in Wait mode, the second before the first restart's worker has run at all (seen on a busy
// PC: two to three notes missing). The place to continue from must be known without that worker; it used to be "unknown" until the
// worker ran, so the second restart went by the clock and every message due meanwhile was lost.
void test_restart_before_worker_runs()
{
    g_scenario = "restart before the worker has run";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_song(0, expected));
    std::shared_ptr<HeldWorkerServices> services = std::make_shared<HeldWorkerServices>(std::make_shared<win32::Win32EngineServices>());
    std::shared_ptr<platform::RecordingMidiOutput> output = std::make_shared<platform::RecordingMidiOutput>();
    check(output->open(0).ok(), "the recording output opens");
    win32::QpcClock clock;
    PlaybackEngine engine(services);
    services->release = [&engine] { return engine.state() != PlaybackState::Playing; };   // it runs only once the stop has begun
    services->hold = true;
    EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
    check(e.ok(), "start");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // several notes become due while the worker has not run
    const int64_t position = engine.snapshot().intended_timeline_microseconds;
    check(position > 0, "the song clock moved on");
    e = engine.stop_for_restart();
    check(e.ok(), "stop for restart");
    const int32_t resume = engine.resume_event_index();
    check(resume == 0, ("the place to continue from is the first message, none was sent (got " + std::to_string(resume) + ")").c_str());
    services->hold = false;
    if (resume >= 0) engine.request_next_start_event_index(resume);
    e = engine.start(song.playback, output, ProcessingMode::Queue, position, false, true);
    check(e.ok(), "restart");
    const int64_t t0 = clock.now_ticks();
    while (engine.state() == PlaybackState::Playing && seconds_since(clock, t0) < 30) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    engine.stop();
    std::vector<int> ons;
    for (const platform::RecordedMessage& r : output->messages)
        if (r.kind == platform::RecordedMessage::Short && (r.packed & 0xFF) == 0x90) ons.push_back(static_cast<int>((r.packed >> 8) & 0x7F));
    bool all = ons.size() == 20;
    for (size_t i = 0; all && i < ons.size(); ++i) all = ons[i] == 40 + static_cast<int>(i);
    check(all, ("every note is sent once, in order (" + std::to_string(ons.size()) + " of 20)").c_str());
}

// the same song with one more note 10 minutes later: it is still playing at Stop, however busy the PC is.
static std::vector<TrackEvent> wrfix_long_song(uint32_t firstTick, std::vector<uint32_t>& expected)
{
    std::vector<TrackEvent> events = wrfix_song(firstTick, expected);
    events.push_back({ 600000, { 0x90, 90, 100 } });
    events.push_back({ 600002, { 0x80, 90, 0 } });
    return events;
}

// Review waitrestart P3-1: the stop of a Wait-mode restart keeps the output's backlog (no reset); when that stop times out
// no restart follows, so the backlog must be silenced. If the stuck call returns just after the join gave up, the worker
// has already decided "no silence" and leaves; the stop must then silence the output itself.
void test_restart_stop_timeout_race_silences()
{
    g_scenario = "restart stop timeout race";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_song(0, expected));
    std::shared_ptr<JoinRaceServices> services = std::make_shared<JoinRaceServices>(std::make_shared<win32::Win32EngineServices>());
    std::shared_ptr<StopRaceOutput> output = std::make_shared<StopRaceOutput>(3, false);
    win32::QpcClock clock;
    PlaybackEngine engine(services);
    EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
    check(e.ok(), "start");
    int64_t waitStart = clock.now_ticks();
    while (!output->entered.load() && seconds_since(clock, waitStart) < 30) { win32::Win32WakeEvent idle; idle.wait(1); }
    check(output->entered.load(), "the worker is inside a stuck output call");
    services->on_timed_join = [&] { output->go(); };
    const size_t mark = output->copy().size();
    e = engine.stop_for_restart();
    check(e.type == "PlaybackWorkerTimeoutException", "the restart's stop times out (no restart follows)");
    check(!engine.has_live_worker(), "the worker has left");
    std::vector<StopRaceOutput::Entry> log = output->copy();
    int resets = 0, panics = 0;
    for (size_t i = mark; i < log.size(); ++i) {
        if (log[i].kind == StopRaceOutput::Reset) ++resets;
        if (log[i].kind == StopRaceOutput::Panic) ++panics;
    }
    check(resets >= 1 && panics >= 1, "the output is reset and silenced after the timed-out stop (no backlog left sounding)");
    std::fprintf(stderr, "P3-1: resets %d, panics %d after the timed-out restart stop\n", resets, panics);
    engine.stop();
}

#if defined(_WIN32)   // Windows timer-period bookkeeping only (the Linux stand-in has none)
// (project decision of 12-17): on the real Windows services, the playback waiter holds the 1 ms timer period only while playing: none while
// paused (both pause kinds: the queue-keeping pause of the ordered loops and the classic one) or stopped, again after Play.
// Every waiter is made to want the period (as on XP, Windows 7 and 9x), since this PC may have a high-resolution timer.
void test_timer_period_released_while_paused()
{
    g_scenario = "timer period released while paused";
    win32::set_waiter_wants_period_for_tests(true);
    std::vector<TrackEvent> events;
    for (int i = 0; i < 2000; ++i) {   // minutes long: the test stops it
        events.push_back({ static_cast<uint32_t>(i * 96), { 0x90, 60, 100 } });
        events.push_back({ static_cast<uint32_t>(i * 96 + 48), { 0x80, 60, 0 } });
    }
    LoadedSong song = load(events);
    win32::QpcClock clock;
    auto holders_become = [&](int wanted) {
        const int64_t t0 = clock.now_ticks();
        while (win32::timer_period_holders() != wanted && seconds_since(clock, t0) < 5) { win32::Win32WakeEvent idle; idle.wait(2); }
        return win32::timer_period_holders() == wanted;
    };
    check(win32::timer_period_holders() == 0, "no timer period held before playback");
    const ProcessingMode modes[2] = { ProcessingMode::Queue, ProcessingMode::Drop };
    for (ProcessingMode mode : modes) {
        PlaybackEngine engine(std::make_shared<win32::Win32EngineServices>());
        std::shared_ptr<platform::NullMidiOutput> output = std::make_shared<platform::NullMidiOutput>();
        EngineError e = engine.start(song.playback, output, mode);
        check(e.ok(), "start");
        check(holders_become(1), "playing: the waiter holds the 1 ms timer period");
        e = engine.pause();
        check(e.ok() && engine.state() == PlaybackState::Paused, "paused");
        check(holders_become(0), "paused: no timer period held");
        const bool workerKept = engine.has_live_worker();
        engine.resume();
        check(holders_become(1), "playing again: the period is taken again");
        e = engine.pause();
        check(holders_become(0), "paused a second time: none held");
        engine.stop();
        check(holders_become(0), "stopped: none held");
        std::fprintf(stderr, "mode %d, worker kept while paused: %s\n", static_cast<int>(mode), workerKept ? "yes" : "no");
    }
    PlaybackEngine paused(std::make_shared<win32::Win32EngineServices>());
    EngineError e = paused.start(song.playback, std::make_shared<platform::NullMidiOutput>(), ProcessingMode::Queue, 0, true);
    check(e.ok() && paused.state() == PlaybackState::Paused, "a start in the paused state");
    win32::Win32WakeEvent settle;
    settle.wait(200);
    check(win32::timer_period_holders() == 0, "started paused: no timer period held");
    paused.stop();
    win32::set_waiter_wants_period_for_tests(false);
}
#endif

// (project decision of 12-11: with a larger SoundFont in SnappySynth "our Player's play/stop/seek timeout gets triggered most of
// the time"): a final reset that takes seconds finishes on the old worker in the background. Stop returns within the grace, a new
// start sends nothing until the reset is over, and its clock waits too (the song starts from its beginning, not late).
class SlowResetOutput : public platform::NullMidiOutput {
public:
    std::atomic<int> reset_ms{0}, sends{0}, sends_during_reset{0};
    std::atomic<int> resets{0};   // every reset() call, held, slow or not
    std::atomic<bool> in_reset{false};
    std::atomic<bool> hold{false};   // a held reset lasts until the test lets it go (at most 20 s), however busy the PC is
    std::atomic<int64_t> reset_end_us{0}, first_send_us{0};
    static int64_t now_us()
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }
    platform::OutputStatus send_short(uint32_t) override
    {
        if (in_reset.load()) ++sends_during_reset;
        if (sends.fetch_add(1) == 0) first_send_us.store(now_us());
        return platform::OutputStatus::success();
    }
    platform::OutputStatus reset() override
    {
        ++resets;
        const int ms = reset_ms.exchange(0);
        if (ms > 0 || hold.load()) {
            in_reset.store(true);
            if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            const int64_t h0 = now_us();
            while (hold.load() && now_us() - h0 < 20000000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            reset_end_us.store(now_us());
            in_reset.store(false);
        }
        return platform::OutputStatus::success();
    }
    // Stop waits only its grace (300 ms) for a reset on the engine's own thread; on a busy PC the thread may
    // reach the reset after Stop returned. True once the reset is running; false when it has already ended (or never came).
    bool wait_until_in_reset()
    {
        const int64_t t0 = now_us();
        while (!in_reset.load() && reset_end_us.load() == 0 && now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return in_reset.load();
    }
};

// waits (at most 30 s) until the engine counts its running final reset's milliseconds above 0.
static bool wait_reset_reported(PlaybackEngine& engine)
{
    const int64_t t0 = SlowResetOutput::now_us();
    while (engine.final_reset_running_milliseconds() <= 0 && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return engine.final_reset_running_milliseconds() > 0;
}

void test_slow_final_reset_runs_in_background()
{
    g_scenario = "slow final reset in the background";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_song(400, expected));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<SlowResetOutput> output = std::make_shared<SlowResetOutput>();
    PlaybackEngine engine(services);
    // A normal start: how long until the first note (the song's lead-in).
    int64_t t0 = SlowResetOutput::now_us();
    check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "start");
    while (output->sends.load() == 0 && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const int64_t leadIn = output->first_send_us.load() - t0;
    check(output->sends.load() > 0, "the first run sends");
    // Stop while the output's final reset runs: the test holds it open, so no time limit decides the result.
    output->hold.store(true);
    const int64_t s0 = SlowResetOutput::now_us();
    EngineError e = engine.stop();
    const int64_t stopUs = SlowResetOutput::now_us() - s0;
    check(e.ok(), "the stop succeeds");
    check(output->wait_until_in_reset(), "Stop returns while its final reset still runs");
    check(wait_reset_reported(engine), "the engine reports the running reset");
    // Start again at once: nothing is sent into the running reset, and the song begins after it from its start.
    output->sends.store(0);
    output->first_send_us.store(0);
    const int64_t p0 = SlowResetOutput::now_us();
    check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "the second start");
    const int64_t startUs = SlowResetOutput::now_us() - p0;
    check(output->in_reset.load(), "start does not wait for the old reset");
    // Held past the lead-in: a start that did not wait would send into the reset by now.
    std::this_thread::sleep_for(std::chrono::microseconds(std::max<int64_t>(1500000, leadIn + 300000)));
    check(output->sends_during_reset.load() == 0, "no message is sent while the old reset runs (held)");
    output->hold.store(false);
    const int64_t r1 = SlowResetOutput::now_us();
    while (output->sends.load() < static_cast<int>(expected.size()) && SlowResetOutput::now_us() - r1 < 30000000)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    check(output->sends_during_reset.load() == 0, "no message is sent while the old reset runs");
    check(output->sends.load() >= static_cast<int>(expected.size()), "the second run sends the whole song");
    const int64_t afterReset = output->first_send_us.load() - output->reset_end_us.load();
    check(afterReset >= 0, "the first message comes after the reset");
    if (leadIn > 100000) check(afterReset > leadIn / 2, "the clock waited: the lead-in is kept after the reset");
    else std::fprintf(stderr, "  lead-in only %lld us: the clock check is skipped\n", static_cast<long long>(leadIn));
    std::fprintf(stderr, "stop %.1f ms, start %.1f ms, lead-in %.1f ms, first note %.1f ms after the reset\n",
        stopUs / 1000.0, startUs / 1000.0, leadIn / 1000.0, afterReset / 1000.0);
    engine.stop();
}

// (21208c64) skips a stop's reset when the output was already reset since the engine last
// sent to it, but only a worker start counted as a send: an override sent straight to the output while stopped left the
// next Start without its reset (engine harness, override-while-stopped on all 23 fixtures; v1 and a7f36a19 reset there).
void test_direct_send_while_stopped_resets_at_start()
{
    g_scenario = "a direct send while stopped is reset by the next start";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(600000);
    check(rig.run([&] { return rig.engine.stop(); }).ok(), "stop succeeds");
    check(rig.engine.state() == PlaybackState::Stopped && !rig.engine.has_live_worker(), "stopped, worker joined");
    // Nothing sent since that stop's reset: a start does not reset again (OPENRACE-3 kept).
    size_t mark = rig.output.sent.size();
    check(rig.start(song, ProcessingMode::Queue, 1000000).ok(), "first restart");
    check(count_resets(rig.output, mark) == 0, "a start after a reset with nothing sent since does not reset again");
    check(rig.run([&] { return rig.engine.stop(); }).ok(), "second stop succeeds");
    // A direct send while stopped makes the output need a reset again.
    mark = rig.output.sent.size();
    check(rig.run([&] { return rig.engine.set_channel_override(0, ChannelAttribute::Volume, 30); }).ok(), "override while stopped");
    check(rig.output.sent.size() > mark && rig.output.count_short(msg(0xB0, 7, 30)) >= 1, "the override is sent directly while stopped");
    mark = rig.output.sent.size();
    check(rig.start(song, ProcessingMode::Queue, 1000000).ok(), "start after the direct send");
    check(count_resets(rig.output, mark) > 0, "the start after a direct send while stopped resets the output");
    rig.run([&] { return rig.engine.stop(); });
}

// MIDI In's live view sends through SharedOutputHub, not through the song's engine. A key played while the
// song is stopped must make the song's next Stop and Start reset the output (the real reset, which also ends a held live
// note), as at an earlier commit; after an earlier change both were skipped because the song's engine had sent nothing since its reset.
void test_live_view_send_while_stopped_resets_song()
{
    g_scenario = "a MIDI In send while the song is stopped is reset by the song's next stop and start";
    LoadedSong song = load(basic_events());
    Rig rig;
    std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(rig.output_owner);
    std::shared_ptr<platform::MidiOutput> songView = hub->song_view();
    std::shared_ptr<platform::MidiOutput> liveView = hub->live_view();
    auto startOnView = [&](int64_t at) {
        EngineError e;
        rig.services.command([&] { e = rig.engine.start(song.playback, songView, ProcessingMode::Queue, at, false, false); });
        return e;
    };
    auto livePlays = [&](uint32_t packed) {
        bool ok = false;
        rig.services.command([&] { ok = liveView->send_short(packed).ok(); });
        return ok;
    };
    check(startOnView(0).ok(), "start on the song view");
    rig.services.run_until(600000);
    check(rig.run([&] { return rig.engine.stop(); }).ok(), "stop");
    size_t mark = rig.output.sent.size();
    check(startOnView(1000000).ok(), "restart");
    check(count_resets(rig.output, mark) == 0, "nothing sent since the stop's reset: the start does not reset again");
    check(rig.run([&] { return rig.engine.stop(); }).ok(), "second stop");
    mark = rig.output.sent.size();
    check(rig.run([&] { return rig.engine.stop(); }).ok() && count_resets(rig.output, mark) == 0,
        "a Stop while stopped with nothing sent since does not reset again (OPENRACE-3 kept)");
    // A key from MIDI In while the song is stopped.
    check(livePlays(msg(0x90, 60, 100)), "MIDI In plays a key while the song is stopped");
    check(rig.output.count_short(msg(0x90, 60, 100)) >= 1, "the key reaches the shared output");
    mark = rig.output.sent.size();
    check(rig.run([&] { return rig.engine.stop(); }).ok(), "Stop while stopped after the key");
    check(count_resets(rig.output, mark) > 0, "a Stop while stopped after a MIDI In key resets the output");
    check(livePlays(msg(0x90, 62, 100)), "MIDI In plays another key");
    mark = rig.output.sent.size();
    check(startOnView(1000000).ok(), "start after the key");
    check(count_resets(rig.output, mark) > 0, "the start after a MIDI In key while stopped resets the output");
    rig.run([&] { return rig.engine.stop(); });
}

// (m2-after-ss: Seek, Stop and Play while stopped held the window 3.1-3.9 s, SnappySynth reloading its SoundFont in
// each reset): with no worker, the transition's reset also runs off the calling thread; the next start waits for it.
void test_slow_stopped_reset_runs_in_background()
{
    g_scenario = "slow reset while stopped in the background";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_song(400, expected));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<SlowResetOutput> output = std::make_shared<SlowResetOutput>();
    PlaybackEngine engine(services);
    check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "start");
    const int64_t t0 = SlowResetOutput::now_us();
    while (output->sends.load() == 0 && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    // the song ends by itself (no final silence), so the output still needs its reset. Before item 3 this test
    // stopped here and expected a second Stop while stopped to reset again; a stop with nothing sent since the last reset
    // now skips it (one reset per run), so the stopped-state reset is reached after a natural end instead.
    while (engine.has_live_worker() && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    check(!engine.has_live_worker() && engine.final_reset_running_milliseconds() == 0, "ended by itself, no reset running");
    // Stop while stopped, then Seek, with a reset the test holds open: neither waits for it.
    output->hold.store(true);
    int64_t s0 = SlowResetOutput::now_us();
    EngineError e = engine.stop();
    const int64_t stopUs = SlowResetOutput::now_us() - s0;
    check(e.ok(), "the stopped Stop succeeds");
    check(output->wait_until_in_reset(), "a Stop while stopped returns while its reset still runs");
    check(wait_reset_reported(engine), "the reset runs on and is reported");
    s0 = SlowResetOutput::now_us();
    e = engine.seek(0);
    const int64_t seekUs = SlowResetOutput::now_us() - s0;
    check(e.ok() && output->in_reset.load(), "a Seek during that reset returns at once");
    // Start during the reset: nothing is sent into it, the song plays after it.
    output->sends.store(0);
    s0 = SlowResetOutput::now_us();
    check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "the start during the reset");
    const int64_t startUs = SlowResetOutput::now_us() - s0;
    check(output->in_reset.load(), "start does not wait for the reset");
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));   // past the song's lead-in: a send that does not wait shows
    check(output->sends_during_reset.load() == 0, "no message is sent while the stopped-state reset runs (held)");
    output->hold.store(false);
    const int64_t r1 = SlowResetOutput::now_us();
    while (output->sends.load() < static_cast<int>(expected.size()) && SlowResetOutput::now_us() - r1 < 30000000)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    check(output->sends_during_reset.load() == 0, "no message is sent while the stopped-state reset runs");
    check(output->sends.load() >= static_cast<int>(expected.size()), "the run after the reset sends the whole song");
    std::fprintf(stderr, "stopped Stop %.1f ms, Seek %.1f ms, start %.1f ms against a held reset\n",
        stopUs / 1000.0, seekUs / 1000.0, startUs / 1000.0);
    engine.stop();
    // that Stop silenced the output; a Stop again while stopped has nothing new to reset.
    const int64_t r0 = SlowResetOutput::now_us();
    auto settled = [&] {
        while ((engine.has_live_worker() || engine.final_reset_running_milliseconds() != 0) && SlowResetOutput::now_us() - r0 < 30000000)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
    };
    settled();
    const int resetsBefore = output->resets.load();
    const bool secondStop = engine.stop().ok();
    settled();
    check(secondStop && engine.final_reset_running_milliseconds() == 0 && output->resets.load() == resetsBefore,
        "a second Stop while stopped does not reset again");
}

// (3 of 30 busy-PC runs of engine-tests and app-tests ended in abort, 0xc0000409, just after a test): a background
// reset that outlived the grace held only a raw pointer to its output; the engine's unload (its destructor) dropped its own
// reference and the test's last reference destroyed the output while the reset was still calling it. The reset thread now
// owns the output until reset_and_silence returns. The output here is never really freed (its deleter only records the
// release), so the old code shows up as a failed check instead of a crash.
class ReleaseProbeOutput : public SlowResetOutput {
public:
    std::atomic<bool> released{false}, called_after_release{false}, reset_done{false};
    platform::OutputStatus send_short(uint32_t p) override
    {
        if (released.load()) called_after_release.store(true);
        return SlowResetOutput::send_short(p);
    }
    platform::OutputStatus reset() override
    {
        platform::OutputStatus s = SlowResetOutput::reset();
        if (released.load()) called_after_release.store(true);
        reset_done.store(true);
        return s;
    }
};

void test_background_reset_keeps_its_output_alive()
{
    g_scenario = "a background reset outliving the engine and the output's owner";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_song(20, expected));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::unique_ptr<ReleaseProbeOutput> storage(new ReleaseProbeOutput());
    ReleaseProbeOutput* probe = storage.get();
    std::shared_ptr<platform::MidiOutput> output(probe, [](platform::MidiOutput* o) { static_cast<ReleaseProbeOutput*>(o)->released.store(true); });
    {
        PlaybackEngine engine(services);
        check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "start");
        const int64_t t0 = SlowResetOutput::now_us();
        while (engine.has_live_worker() && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        check(!engine.has_live_worker(), "the song ends by itself");
        probe->hold.store(true);   // past the 300 ms grace
        check(engine.stop().ok(), "the stopped Stop succeeds");
        check(!probe->reset_done.load(), "the reset runs on after Stop returned");
    }   // the engine goes: its unload drops its reference
    output.reset();   // and the owner lets go while the reset still runs
    probe->hold.store(false);
    const int64_t w0 = SlowResetOutput::now_us();
    while (!(probe->reset_done.load() && probe->released.load()) && SlowResetOutput::now_us() - w0 < 30000000)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    check(probe->reset_done.load(), "the reset finished");
    check(probe->released.load(), "the output was released once the reset was over");
    check(!probe->called_after_release.load(), "nothing called the output after its last owner let go (the reset thread owns it)");
    if (!probe->released.load() || probe->called_after_release.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        (void)storage.release();   // old behaviour: the thread may still use it; leak rather than free under it
    }
}

// the worker's own final reset (a Stop while a run plays) also outlives Stop's grace. A start with another
// output meanwhile replaced output_owner_; with the caller's reference gone too, the output was destroyed while the
// worker's reset still called it. The worker now owns the output until its reset returns.
void test_worker_final_reset_keeps_its_output_alive()
{
    g_scenario = "a worker's final reset outliving a start with another output";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_long_song(400, expected));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::unique_ptr<ReleaseProbeOutput> storage(new ReleaseProbeOutput());
    ReleaseProbeOutput* probe = storage.get();
    std::shared_ptr<platform::MidiOutput> output(probe, [](platform::MidiOutput* o) { static_cast<ReleaseProbeOutput*>(o)->released.store(true); });
    std::shared_ptr<SlowResetOutput> other = std::make_shared<SlowResetOutput>();
    {
        PlaybackEngine engine(services);
        check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "start");
        const int64_t t0 = SlowResetOutput::now_us();
        while (probe->sends.load() == 0 && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(probe->sends.load() > 0 && engine.has_live_worker(), "the run plays");
        probe->hold.store(true);   // past the 300 ms grace, and the second grace in the next start's stop (held, not timed)
        check(engine.stop().ok(), "the Stop succeeds");
        check(probe->wait_until_in_reset() && !probe->reset_done.load(), "the worker's reset runs on after Stop returned");
        output.reset();   // the owner lets go while the reset still runs
        check(engine.start(song.playback, other, ProcessingMode::Queue).ok(), "a start with another output");
        check(!probe->reset_done.load(), "the start returned while the old reset still runs");
        probe->hold.store(false);
        const int64_t w0 = SlowResetOutput::now_us();
        while (!(probe->reset_done.load() && probe->released.load()) && SlowResetOutput::now_us() - w0 < 30000000)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        check(engine.stop().ok(), "the second run stops");
    }
    check(probe->reset_done.load(), "the reset finished");
    check(probe->released.load(), "the output was released once the reset was over");
    check(!probe->called_after_release.load(), "nothing called the output after its last owner let go (the worker owns it)");
    if (!probe->released.load() || probe->called_after_release.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        (void)storage.release();   // old behaviour: leak rather than free under a thread that may still use it
    }
}

// a channel mute or a sent value made after Stop returned, while the worker's slow final reset still runs,
// was queued for the worker (thread_ still set) and cancelled when it left ("Playback ended ..."): the user's mute was
// lost. It must be applied after the reset (never during it), and its completion must report success.
// with the song already over (mode 1) Stop's reset runs with no worker and the control went out in the middle
// of it; mode 2 presses Play again while the control waits: it is still applied, by the new run.
static void channel_control_during_final_reset(int mode)
{
    static const char* const names[] = { "a channel control submitted during the worker's final reset",
        "a channel control submitted during Stop's reset after the song's end",
        "a channel control submitted during Stop's reset after the song's end, then Play" };
    g_scenario = names[mode];
    std::vector<uint32_t> expected;
    LoadedSong song = load(mode == 0 ? wrfix_long_song(400, expected) : wrfix_song(0, expected));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<SlowResetOutput> output = std::make_shared<SlowResetOutput>();
    struct Done { std::atomic<bool> called{false}; std::atomic<int64_t> at_us{0}; std::mutex m; std::string type; };
    std::shared_ptr<Done> done = std::make_shared<Done>();
    PlaybackEngine engine(services);
    check(engine.start(song.playback, output, ProcessingMode::Queue).ok(), "start");
    const int64_t t0 = SlowResetOutput::now_us();
    while (output->sends.load() == 0 && SlowResetOutput::now_us() - t0 < 30000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(output->sends.load() > 0, "the run plays");
    if (mode != 0) {
        while ((engine.state() != PlaybackState::Completed || engine.has_live_worker()) && SlowResetOutput::now_us() - t0 < 30000000)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(engine.state() == PlaybackState::Completed && !engine.has_live_worker(), "the song is over before Stop");
    }
    check(engine.is_channel_enabled(3), "channel 4 starts enabled");
    output->hold.store(true);   // the controls below are certainly made during the reset
    check(engine.stop().ok(), "the Stop succeeds");
    check(output->wait_until_in_reset() && engine.has_live_worker() == (mode == 0), "the final reset runs on after Stop returned");
    const int sendsBefore = output->sends.load();
    check(engine.set_channel_enabled(3, false).ok(), "the mute is accepted during the reset");
    check(engine.send_explicit_channel_attribute(5, ChannelAttribute::Volume, 90, [done](const EngineError& error) {
        { std::lock_guard<std::mutex> lock(done->m); done->type = error.type; }
        done->at_us.store(SlowResetOutput::now_us());
        done->called.store(true);
    }).ok(), "the sent value is accepted during the reset");
    if (mode == 1) check(engine.stop().ok(), "a second Stop during the reset");
    if (mode == 2) check(engine.start(load(wrfix_long_song(400, expected)).playback, output, ProcessingMode::Queue).ok(), "Play during the reset");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));   // a control applied early would show in sends_during_reset
    output->hold.store(false);
    const int64_t w0 = SlowResetOutput::now_us();
    while (!(done->called.load() && (mode == 2 || !engine.has_live_worker())) && SlowResetOutput::now_us() - w0 < 30000000)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    std::string type;
    { std::lock_guard<std::mutex> lock(done->m); type = done->type; }
    check(done->called.load(), "the sent value's completion arrives");
    check(type.empty(), "the sent value is not cancelled (it was: OperationCanceledException)");
    check(!engine.is_channel_enabled(3), "the mute is applied (it was dropped)");
    check(output->sends_during_reset.load() == 0, "nothing was sent in the middle of the reset");
    check(done->at_us.load() >= output->reset_end_us.load() && output->reset_end_us.load() != 0, "the control ran after the reset");
    check(output->sends.load() >= sendsBefore + 4, "the mute's three controllers and the value were sent after the reset");
    std::fprintf(stderr, "completion '%s', muted %d, sends after the reset %d, during it %d\n", type.c_str(),
        engine.is_channel_enabled(3) ? 0 : 1, output->sends.load() - sendsBefore, output->sends_during_reset.load());
    check(engine.stop().ok(), "the last Stop succeeds");
}

void test_channel_control_during_final_reset_is_applied_after_it()
{
    for (int mode = 0; mode < 3; ++mode) channel_control_during_final_reset(mode);
}

// Review waitrestart P3-2: the restart's own stop resets the output (the old run's output failed while stopping), so the
// start must not continue from the later place the old run published: those events were in the backlog just reset.
void test_restart_after_device_failure_while_stopping()
{
    g_scenario = "restart after the device failed while stopping";
    std::vector<uint32_t> expected;
    LoadedSong song = load(wrfix_song(10, expected));
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<StopRaceOutput> output = std::make_shared<StopRaceOutput>(6, true);
    win32::QpcClock clock;
    PlaybackEngine engine(services);
    EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
    check(e.ok(), "start");
    int64_t waitStart = clock.now_ticks();
    while (!output->entered.load() && seconds_since(clock, waitStart) < 30) { win32::Win32WakeEvent idle; idle.wait(1); }
    check(output->entered.load(), "the worker waits inside the output");
    e = engine.stop_for_restart();   // the send fails when released: the device went away while stopping
    const int32_t resume = engine.resume_event_index();
    check(resume > 0, "the old run published a place after some sent events");
    if (resume >= 0) engine.request_next_start_event_index(resume);
    // the position read before the stop: before every event (the events sent after it are in the backlog)
    e = engine.start(song.playback, output, ProcessingMode::Queue, 0, false, true);
    check(e.ok(), "the restart starts (the device works again)");
    waitStart = clock.now_ticks();
    while (engine.state() != PlaybackState::Completed && seconds_since(clock, waitStart) < 10) { win32::Win32WakeEvent idle; idle.wait(2); }
    check(engine.state() == PlaybackState::Completed, "the restarted song plays to the end");
    engine.stop();
    // What is heard: everything after the last reset before the restart's sends (a reset throws the backlog away).
    std::vector<StopRaceOutput::Entry> log = output->copy();
    size_t lastReset = 0;
    bool sawReset = false;
    for (size_t i = 0; i < log.size(); ++i) {
        if (log[i].kind == StopRaceOutput::Reset) {
            bool songAfter = false;
            for (size_t j = i + 1; j < log.size(); ++j) if (log[j].kind == StopRaceOutput::Short && (log[j].packed & 0xE0) == 0x80 && log[j].packed != 0) { songAfter = true; break; }
            if (songAfter) { lastReset = i; sawReset = true; }
        }
    }
    check(sawReset, "the restart reset the output (the old run's output failed)");
    std::vector<uint32_t> heard;
    for (size_t i = lastReset; i < log.size(); ++i)
        if (log[i].kind == StopRaceOutput::Short && ((log[i].packed & 0xF0) == 0x90 || (log[i].packed & 0xF0) == 0x80) &&
            ((log[i].packed >> 8) & 0x7F) >= 40)
            heard.push_back(log[i].packed);
    check(heard == expected, "after that reset every message of the song is sent again, in order (none lost with the backlog)");
    std::fprintf(stderr, "P3-2: resume %d, heard after the reset %zu of %zu\n", static_cast<int>(resume), heard.size(), expected.size());
}

// Review waitrestart P3-3: turning MIDI In on while a song plays moves the song onto MIDI In's shared view of the same
// output. In Wait mode that restart must keep the synth's backlog like any other restart on the same output.
// Plus the review's untested ways out of a kept stop, which must all reset and silence the output: a start that fails,
// a start on another output, a seek, unloading, and the Stop the controller runs when its settings step fails.
void test_restart_kept_backlog_paths()
{
    std::vector<TrackEvent> events = backlog_song(false);
    LoadedSong song = load(events);
    std::vector<uint32_t> expected;
    for (const TrackEvent& e : events)
        expected.push_back(static_cast<uint32_t>(e.bytes[0]) | (static_cast<uint32_t>(e.bytes[1]) << 8) | (static_cast<uint32_t>(e.bytes[2]) << 16));
    auto isNote = [](const Sent& m) {
        return m.kind == platform::RecordedMessage::Short && ((m.packed & 0xF0) == 0x90 || (m.packed & 0xF0) == 0x80);
    };

    g_scenario = "restart onto MIDI In's shared view keeps the synth's backlog (wait mode)";
    {
        Rig rig;
        std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(rig.output_owner);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(song.song->duration_us / 2);
        const size_t acceptedBefore = rig.output.sent.size();
        PlaybackSnapshot before = rig.engine.snapshot();
        rig.run([&] { return rig.engine.stop_for_restart(); });
        const int32_t resume = rig.engine.resume_event_index();
        if (resume >= 0) rig.engine.request_next_start_event_index(resume);
        std::shared_ptr<platform::MidiOutput> view = hub->song_view();
        EngineError e;
        rig.services.command([&] {
            e = rig.engine.start(song.playback, view, ProcessingMode::Queue, before.intended_timeline_microseconds, false, true);
        });
        check(e.ok(), "the song restarts on the shared view");
        const size_t resets = count_resets(rig.output, acceptedBefore);
        rig.play_to_end();
        check(resets == 0, "moving onto MIDI In's view of the same output does not reset it (the synth's backlog is kept)");
        std::vector<uint32_t> heard;
        for (size_t i = 0; i < rig.output.sent.size(); ++i) {
            const Sent& m = rig.output.sent[i];
            if (!isNote(m)) continue;
            if (i >= acceptedBefore / 2 && i < acceptedBefore && resets > 0) continue;   // held unplayed and reset away
            heard.push_back(m.packed);
        }
        check(heard == expected, "every message of the song is played exactly once, in order, across turning MIDI In on");
        std::fprintf(stderr, "P3-3: accepted before %zu, resets at the move %zu, heard %zu of %zu\n",
            acceptedBefore, resets, heard.size(), expected.size());
        rig.run([&] { return rig.engine.stop(); });
    }

    for (int path = 0; path < 5; ++path) {
        static const char* const names[] = { "a start that fails after a kept stop resets the output",
            "a start on another output resets the kept output", "a seek after a kept stop resets the output",
            "unloading after a kept stop resets the output", "the controller's Stop after a failed settings step resets the output" };
        g_scenario = names[path];
        Rig rig;
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(song.song->duration_us / 2);
        PlaybackSnapshot before = rig.engine.snapshot();
        rig.run([&] { return rig.engine.stop_for_restart(); });
        const size_t mark = rig.output.sent.size();
        const int panicsBefore = rig.output.panics;
        check(count_resets(rig.output, 0) == 0, "the restart's stop left the output alone");
        const int32_t resume = rig.engine.resume_event_index();
        if (resume >= 0) rig.engine.request_next_start_event_index(resume);
        std::shared_ptr<TestOutput> other = std::make_shared<TestOutput>(&rig.services);
        if (path == 0) {
            EngineError e;
            rig.services.command([&] {
                e = rig.engine.start(nullptr, rig.output_owner, ProcessingMode::Queue, before.intended_timeline_microseconds, false, true);
            });
            check(!e.ok(), "the start fails");
        }
        else if (path == 1) {
            EngineError e;
            rig.services.command([&] {
                e = rig.engine.start(song.playback, other, ProcessingMode::Queue, before.intended_timeline_microseconds, false, true);
            });
            check(e.ok(), "the start on the other output succeeds");
        }
        else if (path == 2) rig.run([&] { return rig.engine.seek(before.intended_timeline_microseconds / 2); });
        else if (path == 3) rig.run([&] { return rig.engine.unload(); });
        else rig.run([&] { return rig.engine.stop(); });
        check(count_resets(rig.output, mark) > 0 && rig.output.panics > panicsBefore, names[path]);
        if (path == 1) {
            rig.play_to_end();
            check(count_resets(*other, 0) == 0 || other->sent.size() > 0, "the other output plays");
        }
        rig.run([&] { return rig.engine.stop(); });
    }
}

// A worker thread that cannot be started (v1: Thread.Start throws).
class FailingStartServices : public lockstep::LockStepEngineServices {
public:
    std::unique_ptr<platform::Thread> start_thread(std::function<void()>, platform::ThreadPriority, const char*,
        platform::PlatformError& error) override
    {
        error.type = "OutOfMemoryException";
        error.message = messages::playback_thread_not_started();
        return nullptr;
    }
};

void test_thread_start_failure()
{
    g_scenario = "thread start failure";
    LoadedSong song = load(basic_events());
    std::shared_ptr<FailingStartServices> services = std::make_shared<FailingStartServices>();
    std::shared_ptr<TestOutput> output = std::make_shared<TestOutput>(services.get());
    PlaybackEngine engine(services);
    EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
    check(e.type == "OutOfMemoryException" && e.message == messages::playback_thread_not_started(),
        "start failure says that Windows could not start the playback thread and what to do");
    check(engine.state() == PlaybackState::Stopped && !engine.has_live_worker(),
        "DD-045: the engine is Stopped when the thread cannot be started (v1 stayed Playing with no worker)");
    e = engine.stop();
    check(e.ok(), "DD-003: Stop after the failed start stops cleanly (v1: ThreadStateException \"Thread has not been started.\")");
    check(engine.state() == PlaybackState::Stopped, "stopped");
    e = engine.stop();
    check(e.ok(), "a second Stop is harmless");
}


// A v1 defect fixed by DD-006 (ENGINE_PORT_NOTES.md; ENGINE_SCENARIOS.md section 11): in v1, on the ordered
// path, clearing the last override before the worker applied the pending one leaves the pending
// mask set. All ordered workers then stop admitting source events and loop at the top of their loop reading the
// clock, so playback freezes with the worker spinning. Repro: ordered path, Pause, override 0 volume 20,
// override 0 volume auto (both while paused: the paused worker applies channel controls but not overrides),
// Resume. Under the lock-step harness's virtual clock v1's spin ended in the clock-read livelock guard (5,000,000
// reads at one virtual time), which v1's engine reports as PlaybackFailed; the classic path was never affected.
// The same repro ran against the real v1 engine in the v1 spike (evidence-ordered-override-livelock).
// v2 cancels the pending message when the override is cleared, so the run plays to the end.
void test_ordered_override_set_clear_while_paused()
{
    g_scenario = "ordered stale override mask (DD-006)";
    const char* text =
        "format 1\n"
        "scenario repro-ordered\n"
        "  snapshots on\n"
        "  set preserve-playback-queue-on-pause-seek on\n"
        "  at 0 start queue 0\n"
        "  at 2/10 pause\n"
        "  at 3/10 override 0 volume 20\n"
        "  at 4/10 override 0 volume auto\n"
        "  at 5/10 resume\n"
        "scenario repro-classic\n"
        "  snapshots on\n"
        "  at 0 start queue 0\n"
        "  at 2/10 pause\n"
        "  at 3/10 override 0 volume 20\n"
        "  at 4/10 override 0 volume auto\n"
        "  at 5/10 resume\n";
    std::vector<harness::ScenarioDefinition> scenarios;
    std::string parseError;
    check(harness::load_scenario_file(text, "inline", scenarios, parseError) && scenarios.size() == 2, "repro scenarios parse");
    if (scenarios.size() != 2) return;
    LoadedSong song = load(basic_events());

    harness::EngineRunResult ordered;
    harness::run_engine_scenario(song.song, "basic.mid", scenarios[0], ordered);
    // DD-006: v1 left the queued message flagged, the ordered workers waited for it and froze; v2 cancels it when
    // the override is cleared, so the ordered path plays to the end like the classic path.
    check(ordered.ok() && ordered.out.find("PlaybackFailed") == std::string::npos &&
        ordered.out.find(" W EVENT PlaybackEnded\n") != std::string::npos,
        "DD-006: ordered path: Resume after set+clear while paused plays to the end");
    size_t resumeAt = ordered.out.find(" H CMD Resume\n");
    check(resumeAt != std::string::npos && ordered.out.find(" SEND ", resumeAt) != std::string::npos,
        "DD-006: ordered path: events are sent after Resume");

    harness::EngineRunResult classic;
    harness::run_engine_scenario(song.song, "basic.mid", scenarios[1], classic);
    check(classic.ok() && classic.out.find("PlaybackFailed") == std::string::npos &&
        classic.out.find(" W EVENT PlaybackEnded\n") != std::string::npos, "classic path: it plays to the end (as before)");
}
// ---------------------------------------------------------------- tempo scale (DD-180)

// The basic song plays its second note at 500 ms and its last note-off at 1.75 s; scale S moves them to
// 500 ms * 100 / S and 1.75 s * 100 / S, whatever S is, and the song position stays in the song's own time.
void tempo_run_whole(int percent, bool observe, int64_t secondNote, int64_t lastOff)
{
    LoadedSong song = load(basic_events());
    Rig rig(0, observe);
    rig.engine.set_tempo_scale(percent);
    check(rig.engine.tempo_scale() == percent, "scale reads back");
    rig.start(song, ProcessingMode::Queue);
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1, "scaled song completes");
    const Sent* second = rig.output.first_short(msg(0x90, 62, 100));
    check(second != nullptr && second->time == secondNote, "second note at the scaled time");
    const Sent* last = rig.output.first_short(msg(0x80, 65, 0));
    check(last != nullptr && last->time == lastOff, "last note-off at the scaled time");
    PlaybackSnapshot s = rig.engine.snapshot();
    check(s.processed_events == song.song->store.count() && s.dropped_events == 0, "every event processed once, none dropped");
    check(s.playback_microseconds == song.song->duration_us, "position reported in song time at the end");
}

void test_tempo_scale_whole_song()
{
    g_scenario = "tempo scale whole song";
    tempo_run_whole(200, true, 250000, 875000);
    tempo_run_whole(200, false, 250000, 875000);      // the direct-send fast path
    tempo_run_whole(50, true, 1000000, 3500000);
    tempo_run_whole(400, true, 125000, 437500);       // the upper end
    tempo_run_whole(10, true, 5000000, 17500000);     // the lower end
    tempo_run_whole(100, true, 500000, 1750000);      // 100 % is the unscaled engine
    tempo_run_whole(100, false, 500000, 1750000);
}

void test_tempo_scale_position_and_seek()
{
    g_scenario = "tempo scale position and seek";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.engine.set_tempo_scale(200);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(400000);
    check(rig.engine.snapshot().playback_microseconds == 800000, "at 200 % 0.4 s of playing is 0.8 s of song");
    // Seek in song time: 1.4 s of song is 0.7 s of playing; the note at 1.2 s of song is skipped, the one at 1.44 s plays.
    EngineError error = rig.run([&] { return rig.engine.seek(1400000); });
    check(error.ok(), "seek succeeds at a scale");
    check(rig.engine.snapshot().playback_microseconds == 1400000, "seek lands at the song time asked");
    rig.play_to_end();
    check(rig.output.count_short(msg(0x90, 64, 100)) == 0, "events before the seek target are skipped");
    check(rig.output.count_short(msg(0x90, 65, 100)) == 1, "events after the target play once");
    const Sent* last = rig.output.first_short(msg(0x80, 65, 0));
    check(last != nullptr && last->time == 400000 + (1750000 - 1400000) / 2, "the rest plays at the scaled speed");
    // Pause and resume keep the position in song time.
    Rig second;
    second.engine.set_tempo_scale(50);
    second.start(song, ProcessingMode::Queue);
    second.services.run_until(500000);
    second.run([&] { return second.engine.pause(); });
    check(second.engine.snapshot().playback_microseconds == 250000, "paused position in song time at 50 %");
    second.run([&] { second.engine.resume(); return EngineError(); });
    second.play_to_end();
    check(second.engine.state() == PlaybackState::Completed, "completes after pause and resume at a scale");
    check(second.output.count_short(msg(0x90, 62, 100)) == 1 && second.output.count_short(msg(0x80, 62, 0)) == 1,
        "no event repeated or lost over the pause");
}

// A change while playing re-anchors at the current position (a 5 ms guard ahead of the clock): events already due keep
// their times, later ones follow the new scale; nothing is lost or repeated.
void test_tempo_scale_change_while_playing()
{
    g_scenario = "tempo scale change while playing";
    for (int observe = 0; observe < 2; ++observe) {
        LoadedSong song = load(basic_events());
        Rig rig(0, observe != 0);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(300000);
        rig.run([&] { rig.engine.set_tempo_scale(200); return EngineError(); });
        // anchor: timeline 305,000 = song 305,000; later song times t -> 305,000 + (t - 305,000) / 2 (rounded half up)
        rig.play_to_end();
        check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1, "completes after a change");
        const Sent* first = rig.output.first_short(msg(0x90, 60, 100));
        check(first != nullptr && first->time == 0, "an event already played keeps its time");
        const Sent* off = rig.output.first_short(msg(0x80, 60, 0));
        check(off != nullptr && off->time == 250000, "the note-off at 250 ms (before the change) is unchanged");
        const Sent* second = rig.output.first_short(msg(0x90, 62, 100));
        check(second != nullptr && second->time == 305000 + (500000 - 305000 + 1) / 2,
            "the next note follows the new scale from the anchor");
        const Sent* last = rig.output.first_short(msg(0x80, 65, 0));
        check(last != nullptr && last->time == 305000 + (1750000 - 305000 + 1) / 2, "the last note-off follows the new scale");
        check(rig.output.count_short(msg(0x90, 62, 100)) == 1 && rig.output.count_short(msg(0x90, 64, 100)) == 1 &&
            rig.output.count_short(msg(0x90, 65, 100)) == 1, "no note lost or repeated");
        PlaybackSnapshot s = rig.engine.snapshot();
        check(s.processed_events == song.song->store.count() && s.dropped_events == 0, "every event processed once");
        int64_t before = -1;
        bool ordered = true;
        for (const Sent& m : rig.output.sent) { if (m.time < before) ordered = false; before = m.time; }
        check(ordered, "sends stay in time order across the change");
    }
}

void test_tempo_scale_several_changes()
{
    g_scenario = "tempo scale several changes";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    rig.run([&] { rig.engine.set_tempo_scale(400); return EngineError(); });
    rig.services.run_until(200000);
    rig.run([&] { rig.engine.set_tempo_scale(10); return EngineError(); });
    rig.services.run_until(300000);
    rig.run([&] { rig.engine.set_tempo_scale(100); return EngineError(); });
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1, "completes after three changes");
    PlaybackSnapshot s = rig.engine.snapshot();
    check(s.processed_events == song.song->store.count() && s.dropped_events == 0, "every event processed once");
    check(rig.output.count_status(0x90) == 5 && rig.output.count_status(0x80) == 5, "five notes on, five off");
    int64_t before = -1;
    bool ordered = true;
    for (const Sent& m : rig.output.sent) { if (m.time < before) ordered = false; before = m.time; }
    check(ordered, "sends stay in time order");
    check(s.playback_microseconds == song.song->duration_us, "position reported in song time at the end");
}

void test_tempo_scale_modes()
{
    g_scenario = "tempo scale in other modes";
    // The rate models see the scaled stream: the song at 200 % in the other modes still plays to its end.
    const ProcessingMode modes[] = { ProcessingMode::Drop, ProcessingMode::PerNoteIntervalGate, ProcessingMode::OutputRateLimit };
    for (ProcessingMode mode : modes) {
        LoadedSong song = load(basic_events());
        Rig rig;
        rig.engine.set_tempo_scale(200);
        rig.start(song, mode);
        rig.play_to_end();
        check(rig.engine.state() == PlaybackState::Completed && rig.failed.load() == 0, "mode completes at 200 %");
        PlaybackSnapshot s = rig.engine.snapshot();
        check(s.playback_microseconds == song.song->duration_us, "position in song time at the end");
    }
}

// ---------------------------------------------------------------- tempo scale: Seek with the queue preserved, Pause, the cap

// The send times of one short message, in order.
std::vector<int64_t> send_times(const Rig& rig, uint32_t packed)
{
    std::vector<int64_t> times;
    for (const Sent& s : rig.output.sent)
        if (s.kind == platform::RecordedMessage::Short && s.packed == packed) times.push_back(s.time);
    return times;
}

// 100 % until 705 ms of playing, 200 % from there (change made at 700 ms of the clock, 5 ms guard), then, at 900 ms, a
// Seek back to 300 ms of the song with "Preserve playback queue on Pause and Seek" on. The part after the target must
// play at 200 %, exactly as after a plain Seek: before the fix it played at the 100 % of the earlier part of the pass.
void test_tempo_scale_preserved_seek_backward()
{
    g_scenario = "tempo scale preserved seek backward";
    for (int plain = 0; plain < 2; ++plain) {
        LoadedSong song = load(basic_events());
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(plain == 0);
        rig.engine.set_simulate_slowdown(false);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(700000);
        rig.run([&] { rig.engine.set_tempo_scale(200); return EngineError(); });
        rig.services.run_until(900000);
        int64_t at = rig.services.now();
        int64_t intendedBefore = rig.engine.snapshot().playback_microseconds;
        check(intendedBefore > 1000000 && intendedBefore < 1200000, "before the Seek the position is past 1.0 s of the song");
        EngineError error = rig.run([&] { return rig.engine.seek(300000); });
        check(error.ok(), plain ? "plain seek back succeeds" : "preserving seek back succeeds");
        // 300 ms of song is 150 ms of the timeline at 200 %; 100 ms later the song is at 500 ms.
        rig.services.run_until(at + 100000);
        int64_t position = rig.engine.snapshot().playback_microseconds;
        check(position >= 495000 && position <= 505000, "100 ms after the Seek the song is 200 ms further on (200 %)");
        rig.play_to_end();
        check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1 && rig.failed.load() == 0,
            "completes after the Seek back");
        std::vector<int64_t> n62 = send_times(rig, msg(0x90, 62, 100));
        std::vector<int64_t> n64 = send_times(rig, msg(0x90, 64, 100));
        std::vector<int64_t> n65 = send_times(rig, msg(0x90, 65, 100));
        check(n62.size() == 2 && n64.size() == 2 && n65.size() == 1, "the part after the target plays once more, nothing repeated or lost");
        if (n62.size() == 2 && n64.size() == 2 && n65.size() == 1) {
            check(n62[1] - at == 100000, "second pass: the note at 500 ms of song comes 100 ms after the Seek (200 %)");
            check(n64[1] - n62[1] == 250000, "second pass: 500 ms of song later is 250 ms later (200 %)");
            check(n65[0] - n64[1] == 250000, "second pass: and again");
        }
        PlaybackSnapshot s = rig.engine.snapshot();
        check(s.dropped_events == 0, "nothing dropped");
        check(s.playback_microseconds == song.song->duration_us, "position reported in song time at the end");
        check(rig.engine.tempo_scale() == 200, "the scale is still 200 %");
    }
}

// A forward Seek after a change, and a second Seek (back, then forward) with the queue preserved: always the scale set.
void test_tempo_scale_preserved_seek_forward_and_twice()
{
    g_scenario = "tempo scale preserved seek forward and twice";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.engine.set_preserve_playback_queue_on_pause_seek(true);
    rig.engine.set_simulate_slowdown(false);
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(200000);
    rig.run([&] { rig.engine.set_tempo_scale(50); return EngineError(); });
    rig.services.run_until(300000);
    int64_t first = rig.services.now();
    check(rig.run([&] { return rig.engine.seek(900000); }).ok(), "forward seek succeeds");   // 450 ms of timeline at 50 %
    rig.services.run_until(first + 500000);
    int64_t second = rig.services.now();
    check(rig.run([&] { return rig.engine.seek(400000); }).ok(), "then a seek back");
    rig.run([&] { rig.engine.set_tempo_scale(400); return EngineError(); });   // a change right after: a segment at the target
    rig.services.run_until(second + 50000);
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1 && rig.failed.load() == 0, "completes");
    std::vector<int64_t> n62 = send_times(rig, msg(0x90, 62, 100));
    std::vector<int64_t> n64 = send_times(rig, msg(0x90, 64, 100));
    std::vector<int64_t> n65 = send_times(rig, msg(0x90, 65, 100));
    // The forward Seek skips the 500 ms note; the 1.0 s note plays once before the second Seek and once after it; the
    // 1.5 s note only after the second Seek.
    check(n62.size() == 1, "the note at 500 ms plays once (after the second seek only)");
    check(n64.size() == 2 && n65.size() == 1, "the later notes are not repeated beyond the second seek");
    if (n62.size() == 1 && n64.size() == 2 && n65.size() == 1) {
        // After the forward seek (target 900 ms of song = 1.8 s of timeline at 50 %) the 1.0 s note is 200 ms away.
        check(n64[0] - first == 200000, "the forward seek lands at the scale shown (50 %)");
        // The change to 400 % is made right after the second seek, so it starts 5 ms (the guard) after the target:
        // timeline 805,000 = song 402,500. The 500 ms note is (500,000 - 402,500) / 4 = 24,375 later, the 1.0 s note
        // (1,000,000 - 402,500) / 4 = 149,375 later.
        check(n62[0] - second == 5000 + 24375, "after the second seek the notes follow 400 %");
        check(n64[1] - second == 5000 + 149375, "the 1.0 s note follows 400 % too");
        check(n65[0] - n64[1] == 125000, "500 ms of song later is 125 ms later at 400 %");
    }
    check(rig.engine.snapshot().dropped_events == 0, "nothing dropped");
}

// Every mode that keeps the queue: a change, a Seek back, and the song still completes with each event handled once.
void test_tempo_scale_preserved_seek_modes()
{
    g_scenario = "tempo scale preserved seek in other modes";
    struct Case { const char* name; ProcessingMode mode; std::function<void(PlaybackEngine&)> configure; };
    std::vector<Case> cases;
    cases.push_back({ "queue", ProcessingMode::Queue, [](PlaybackEngine& e) { e.set_processing_microseconds(1000); } });
    cases.push_back({ "drop", ProcessingMode::Drop, [](PlaybackEngine& e) { e.set_processing_microseconds(1500); e.set_queue_length_limit(32); } });
    cases.push_back({ "per-note", ProcessingMode::PerNoteIntervalGate, [](PlaybackEngine& e) { e.set_processing_microseconds(20000); } });
    cases.push_back({ "delayed", ProcessingMode::DelayedNoteOff, [](PlaybackEngine& e) { e.set_processing_microseconds(20000); } });
    cases.push_back({ "note start", ProcessingMode::NoteAttackLimit, [](PlaybackEngine& e) { e.set_events_per_second(50); } });
    cases.push_back({ "output rate", ProcessingMode::OutputRateLimit, [](PlaybackEngine& e) { e.set_events_per_second(500); } });
    cases.push_back({ "virtual forward", ProcessingMode::Drop, [](PlaybackEngine& e) {
        e.set_simulate_slowdown(false);
        e.set_apply_queue_limit_without_slowdown(true);
        e.set_overflow_policy(OverflowPolicy::DropNewest);
    } });
    for (const Case& c : cases) {
        g_scenario = std::string("tempo scale preserved seek in ") + c.name;
        LoadedSong song = load(basic_events());
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(true);
        c.configure(rig.engine);
        rig.start(song, c.mode);
        rig.services.run_until(300000);
        rig.run([&] { rig.engine.set_tempo_scale(200); return EngineError(); });
        rig.services.run_until(600000);
        int64_t at = rig.services.now();
        check(rig.run([&] { return rig.engine.seek(100000); }).ok(), "seek back succeeds");
        rig.services.run_until(at + 100000);
        int64_t position = rig.engine.snapshot().playback_microseconds;
        check(position >= 200000 && position <= 330000, "the song runs at the scale shown after the Seek");
        rig.play_to_end();
        check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1 && rig.failed.load() == 0,
            "completes");
        check(rig.engine.snapshot().playback_microseconds >= song.song->duration_us, "position at the end");
        check(rig.output.count_short(msg(0x90, 65, 100)) == 1 && rig.output.count_short(msg(0x80, 65, 0)) == 1,
            "the last note once");
        check(rig.engine.tempo_scale() == 200, "the scale is unchanged");
    }
}

// A change made while paused adds nothing to the map until playback resumes; any number of them are accepted, and the
// last one is the one that plays.
void test_tempo_scale_paused_changes()
{
    g_scenario = "tempo scale changes while paused";
    for (int preserve = 0; preserve < 2; ++preserve) {
        LoadedSong song = load(basic_events());
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(preserve != 0);
        rig.engine.set_simulate_slowdown(false);
        rig.start(song, ProcessingMode::Queue);
        rig.services.run_until(300000);
        check(rig.run([&] { return rig.engine.pause(); }).ok(), "pause succeeds");
        int64_t paused = rig.engine.snapshot().playback_microseconds;
        rig.run([&] {
            for (int i = 0; i < 20000; ++i) rig.engine.set_tempo_scale(10 + (i % 390));   // far more than the map holds
            rig.engine.set_tempo_scale(200);
            return EngineError();
        });
        check(rig.engine.tempo_scale() == 200, "every change while paused is accepted; the last one stands");
        check(rig.engine.snapshot().playback_microseconds == paused, "the position does not move");
        rig.services.run_until(1000000);
        int64_t resumed = rig.services.now();
        rig.run([&] { rig.engine.resume(); return EngineError(); });
        rig.play_to_end();
        check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1 && rig.failed.load() == 0, "completes after the resume");
        std::vector<int64_t> n62 = send_times(rig, msg(0x90, 62, 100));
        check(n62.size() == 1 && n62[0] - resumed == (500000 - paused) / 2, "after the resume the song plays at 200 % from where it stopped");
        check(rig.output.count_short(msg(0x90, 65, 100)) == 1 && rig.engine.snapshot().dropped_events == 0, "no note lost or repeated");
    }
}

// The map holds 16,384 segments. A longer series of changes while playing is refused from then on, and the engine
// reports the scale it really plays (the controller shows that number in the box).
void test_tempo_scale_map_full()
{
    g_scenario = "tempo scale map full";
    LoadedSong song = load(basic_events());
    Rig rig;
    rig.start(song, ProcessingMode::Queue);
    rig.services.run_until(100000);
    int lastAccepted = 100;
    rig.run([&] {
        for (int i = 0; i < 20000; ++i) {
            int value = i % 2 == 0 ? 150 : 250;   // every call is a change
            rig.engine.set_tempo_scale(value);
            if (i < 16383) lastAccepted = value;
        }
        return EngineError();
    });
    check(rig.engine.tempo_scale() == lastAccepted, "when the map is full the engine reports the scale it really plays");
    rig.play_to_end();
    check(rig.engine.state() == PlaybackState::Completed && rig.ended.load() == 1 && rig.failed.load() == 0, "plays on to the end");
    check(rig.engine.snapshot().processed_events == song.song->store.count(), "every event processed once");
}

// ---------------------------------------------------------------- engine-comparison scheduler: hang detection

// The comparison harness's real-time limit (lockstep_scheduler.h) is progress-based. The first version gave the worker
// a fixed 20 s to reach its first park; on a 75 to 300 MHz single-processor PC the worker's first stretch of work on the
// largest fixture (pure calculation, no scheduler call) took longer and was reported as a hang. These checks use a
// short limit (0.8 s) and a worker that
//  - calculates for 2 s without calling the scheduler: not a hang (it uses processor time);
//  - sleeps for 3 s (blocked, no processor time): a hang after about 0.8 s;
//  - calculates for 2.5 s with a processor-time cap of 0.3 s: reported as a runaway.
void busy_for_milliseconds(int milliseconds)
{
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    volatile uint64_t sink = 1;
    while (std::chrono::steady_clock::now() - started < std::chrono::milliseconds(milliseconds))
        for (int i = 0; i < 20000; ++i) sink = sink * 6364136223846793005ULL + 1442695040888963407ULL;
}

// Runs one worker body on a scheduler with a 0.8 s limit; returns the harness-side outcome of wait_quiescent.
// outcome: 1 parked, 0 exited, -1 error (text in `errorText`); elapsed_ms is the real time of the wait.
void scheduler_wait_outcome(const std::function<void()>& body, int64_t cpuCapMilliseconds, int& outcome,
    std::string& errorText, int64_t& elapsedMs)
{
    harness::LockStepScheduler scheduler(800);
    if (cpuCapMilliseconds > 0) scheduler.set_cpu_cap_ms(cpuCapMilliseconds);
    std::shared_ptr<platform::WakeEvent> wake(scheduler.create_wake_event(platform::WakeEventRole::Wake, false, true));
    platform::PlatformError startError;
    std::unique_ptr<platform::Thread> thread = scheduler.start_thread([&scheduler, wake, body] {
        platform::PlatformError error;
        std::unique_ptr<platform::Waiter> waiter = scheduler.create_waiter(*wake, error);
        if (!waiter) return;
        body();
        waiter->wait(1000000, error);   // parks until the harness releases or aborts it
    }, platform::ThreadPriority::Normal, "scheduler-test", startError);
    int64_t deadline = 0, seq = 0;
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    outcome = 0;
    try {
        scheduler.wait_for_worker_generation(1);   // the worker has registered; its work starts after that
        outcome = scheduler.wait_quiescent(0, deadline, seq) ? 1 : 0;
    }
    catch (const EngineError& e) {
        outcome = -1;
        errorText = e.message;
    }
    elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    scheduler.abort_and_join();
}

void test_scheduler_hang_detection_is_progress_based()
{
    g_scenario = "comparison scheduler: hang detection";
    int outcome = 0;
    std::string text;
    int64_t elapsed = 0;

    // the limit is 0.8 s of real time with no movement of the worker's processor time; on a PC busy with other
    // work the worker can be kept off the processor that long and the (correct) hang report fails the check. A busy PC alone
    // can do this, so these two checks take the best of three tries; a harness that really reports a hang fails all three.
    for (int attempt = 0; attempt < 3; ++attempt) {
        scheduler_wait_outcome([] { busy_for_milliseconds(2000); }, 0, outcome, text, elapsed);
        if (outcome == 1) break;
    }
    check(outcome == 1, "a worker that calculates for 2 s without a scheduler call (limit 0.8 s) is not a hang");
    check(elapsed >= 1500, "the wait lasted as long as the calculation");

    for (int attempt = 0; attempt < 3; ++attempt) {   // best of three too (the report must come at 0.7 to 2.5 s)
        scheduler_wait_outcome([] { std::this_thread::sleep_for(std::chrono::milliseconds(3000)); }, 0, outcome, text, elapsed);
        if (outcome == -1 && text.find("neither parked nor exited (hang)") != std::string::npos && elapsed >= 700 && elapsed < 2500) break;
    }
    check(outcome == -1 && text.find("neither parked nor exited (hang)") != std::string::npos,
        "a blocked worker (no processor time) is reported as a hang");
    check(elapsed >= 700 && elapsed < 2500, "the hang is reported after about the limit");

    for (int attempt = 0; attempt < 3; ++attempt) {   // best of three, as above (a starved worker may not reach the 0.3 s cap in 2.5 s)
        scheduler_wait_outcome([] { busy_for_milliseconds(2500); }, 300, outcome, text, elapsed);
        if (outcome == -1 && text.find("processor time") != std::string::npos) break;
    }
    check(outcome == -1 && text.find("processor time") != std::string::npos,
        "a worker that calculates past the processor-time cap is reported as a runaway");
}

// ---------------------------------------------------------------- ordered loops and the clean start

// One note every quarter on channel 0, with the song's own volume 100 and program 5 at the start.
std::vector<TrackEvent> slow_song(int notes)
{
    std::vector<TrackEvent> e = { { 0, { 0xB0, 0x07, 100 } }, { 0, { 0xC0, 5 } } };
    for (int i = 0; i < notes; ++i) {
        e.push_back({ static_cast<uint32_t>(i * 96), { 0x90, 60, 100 } });
        e.push_back({ static_cast<uint32_t>(i * 96 + 48), { 0x80, 60, 0 } });
    }
    std::stable_sort(e.begin(), e.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    return e;
}

// Index of the first short message `packed` at or after `from`, or -1.
int first_short_from(const TestOutput& out, uint32_t packed, size_t from)
{
    for (size_t i = from; i < out.sent.size(); ++i)
        if (out.sent[i].kind == platform::RecordedMessage::Short && out.sent[i].packed == packed) return static_cast<int>(i);
    return -1;
}

struct LoopCase {
    const char* name;
    bool preserve;
    ProcessingMode mode;
    std::function<void(PlaybackEngine&)> configure;
};

// The six ordered loops ("Preserve playback queue on Pause and Seek" ticked) and two classic loops as the reference.
std::vector<LoopCase> clean_start_loops()
{
    std::vector<LoopCase> cases;
    cases.push_back({ "classic queue", false, ProcessingMode::Queue, [](PlaybackEngine& e) { e.set_processing_microseconds(1000); } });
    cases.push_back({ "classic drop", false, ProcessingMode::Drop, [](PlaybackEngine& e) {
        e.set_processing_microseconds(1500); e.set_queue_length_limit(2000); } });
    cases.push_back({ "ordered queue", true, ProcessingMode::Queue, [](PlaybackEngine& e) { e.set_processing_microseconds(1000); } });
    cases.push_back({ "ordered drop", true, ProcessingMode::Drop, [](PlaybackEngine& e) {
        e.set_processing_microseconds(1500); e.set_queue_length_limit(2000); } });
    cases.push_back({ "ordered virtual forward", true, ProcessingMode::Drop, [](PlaybackEngine& e) {
        e.set_simulate_slowdown(false); e.set_apply_queue_limit_without_slowdown(true);
        e.set_overflow_policy(OverflowPolicy::DropNewest); } });
    cases.push_back({ "ordered per-note", true, ProcessingMode::PerNoteIntervalGate, [](PlaybackEngine& e) {
        e.set_processing_microseconds(20000); } });
    cases.push_back({ "ordered note start", true, ProcessingMode::NoteAttackLimit, [](PlaybackEngine& e) { e.set_events_per_second(50); } });
    cases.push_back({ "ordered output rate", true, ProcessingMode::OutputRateLimit, [](PlaybackEngine& e) { e.set_events_per_second(500); } });
    return cases;
}

// (DD-280 clean start): a new output started at 1 s with "Chase MIDI state on Play and seek" off gets
// the reset, the song's state and the forced values; the output's "ready" while playing (rechase_output) gets them
// again, the forced values after the reset; a new song on a device kept open gets the reset before its first note.
// Every loop, classic and ordered.
void test_clean_start_every_loop()
{
    const uint32_t reset = msg(0xB0, 121, 0);
    const uint32_t songProgram = msg(0xC0, 5);
    const uint32_t songVolume = msg(0xB0, 7, 100);
    const uint32_t forcedExpression = msg(0xB0, 11, 50);
    const uint32_t noteOn = msg(0x90, 60, 100);
    LoadedSong song = load(slow_song(8));
    for (const LoopCase& c : clean_start_loops()) {
        g_scenario = std::string("clean start, new output: ") + c.name;
        {
            Rig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(c.preserve);
            rig.engine.set_chase_midi_state_on_play_seek(false);
            c.configure(rig.engine);
            rig.engine.set_channel_override(0, ChannelAttribute::Expression, 50);
            rig.engine.request_clean_start(true, false);
            EngineError error = rig.start(song, c.mode, 1000000);
            check(error.ok(), "starts at 1 s");
            rig.services.run_until(1600000);
            const int firstNote = first_short_from(rig.output, noteOn, 0);
            const int firstReset = first_short_from(rig.output, reset, 0);
            check(firstReset >= 0 && firstNote > firstReset, "the new output gets reset all controllers before the first note");
            check(first_short_from(rig.output, songProgram, 0) >= 0 && first_short_from(rig.output, songProgram, 0) < firstNote,
                "the new output gets the song's instrument before the first note (chase option off)");
            check(first_short_from(rig.output, songVolume, 0) >= 0, "the new output gets the song's volume");
            check(first_short_from(rig.output, forcedExpression, 0) > firstReset, "the forced Expression follows the reset");

            g_scenario = std::string("clean start, output ready while playing: ") + c.name;
            const size_t mark = rig.output.sent.size();
            rig.services.command([&] { rig.engine.rechase_output(); });
            rig.services.run_until(2600000);
            const int readyReset = first_short_from(rig.output, reset, mark);
            check(readyReset >= 0, "the output's ready gets reset all controllers");
            check(first_short_from(rig.output, songProgram, mark) > readyReset, "then the song's instrument");
            check(first_short_from(rig.output, forcedExpression, mark) > readyReset,
                "then the forced Expression again (the reset undid it on the device)");
            rig.run([&] { return rig.engine.stop(); });
        }
        g_scenario = std::string("clean start, new song on a device kept open: ") + c.name;
        {
            Rig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(c.preserve);
            rig.engine.set_chase_midi_state_on_play_seek(false);
            c.configure(rig.engine);
            rig.engine.request_clean_start(false, true);
            rig.start(song, c.mode, 0);
            rig.services.run_until(300000);
            const int firstReset = first_short_from(rig.output, reset, 0);
            check(firstReset >= 0 && first_short_from(rig.output, noteOn, 0) > firstReset,
                "the new song's device gets reset all controllers before the first note");
            rig.run([&] { return rig.engine.stop(); });
        }
    }
}

// project decision, DD-434): the song's "reset all controllers" on a channel with a forced
// Expression and a forced Sustain is no longer swallowed: it goes through, and the forced values follow it straight
// after, before the channel's next song event. The forced values are not song events (not counted as processed) and
// the reset is no longer counted as suppressed. Every loop, classic and ordered.
void test_song_reset_keeps_forced_values()
{
    const uint32_t reset = msg(0xB0, 121, 0);
    const uint32_t forcedExpression = msg(0xB0, 11, 50);
    const uint32_t forcedSustain = msg(0xB0, 64, 127);
    const uint32_t noteOn = msg(0x90, 60, 100);
    std::vector<TrackEvent> events = slow_song(8);
    events.push_back({ 200, { 0xB0, 121, 0 } });   // between the third note's start (192) and its end (240)
    std::stable_sort(events.begin(), events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    LoadedSong song = load(events);
    for (const LoopCase& c : clean_start_loops()) {
        g_scenario = std::string("song reset keeps forced values: ") + c.name;
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(c.preserve);
        rig.engine.set_channel_monitoring(true);
        c.configure(rig.engine);
        rig.engine.set_channel_override(0, ChannelAttribute::Expression, 50);
        rig.engine.set_channel_override(0, ChannelAttribute::Sustain, 1);
        check(rig.start(song, c.mode, 0).ok(), "starts");
        rig.play_to_end();
        const int firstNote = first_short_from(rig.output, noteOn, 0);
        const int songReset = firstNote < 0 ? -1 : first_short_from(rig.output, reset, static_cast<size_t>(firstNote));
        check(songReset >= 0, "the song's reset all controllers is sent");
        if (songReset < 0) continue;
        // The next channel-0 song event after the reset (forced values are not song events).
        int nextSongEvent = -1;
        for (size_t i = static_cast<size_t>(songReset) + 1; i < rig.output.sent.size(); ++i) {
            const auto& m = rig.output.sent[i];
            if (m.kind != platform::RecordedMessage::Short || (m.packed & 0x0F) != 0) continue;
            if (m.packed == forcedExpression || m.packed == forcedSustain) continue;
            nextSongEvent = static_cast<int>(i);
            break;
        }
        const int expressionAfter = first_short_from(rig.output, forcedExpression, static_cast<size_t>(songReset));
        const int sustainAfter = first_short_from(rig.output, forcedSustain, static_cast<size_t>(songReset));
        check(expressionAfter > songReset && (nextSongEvent < 0 || expressionAfter < nextSongEvent),
            "the forced Expression is sent again straight after the reset, before the channel's next song event");
        check(sustainAfter > songReset && (nextSongEvent < 0 || sustainAfter < nextSongEvent),
            "the forced Sustain is sent again straight after the reset, before the channel's next song event");
        std::shared_ptr<const engine::ChannelPlaybackSnapshot> channels = rig.engine.channel_snapshot();
        check(channels != nullptr && channels->channels[0].override_suppressed_events == 0,
            "the reset is not counted as suppressed");
        if (channels) {
            check(channels->channels[0].expression == 50 && channels->channels[0].sustain == 1,
                "the channel monitor shows the forced values after the reset");
        }
        if (c.mode == ProcessingMode::Queue) {
            check(rig.engine.snapshot().processed_events == song.song->store.count(),
                "every song event processed, the reset included; the forced values are not counted as song events");
        }
    }
}

// (review finding 7 of the engine review, 2026-11-17): more cases for the song's "reset all controllers"
// on a channel with forced values (project decision, DD-434). The reset goes through, and the forced values the
// reset undid are sent again straight after it, before the channel's next song event. Forced values equal to the
// reset's own value are not sent again, and nothing is sent for a channel with nothing forced.
struct ForcedValue {
    ChannelAttribute attribute;
    int32_t value;
    uint32_t packed;    // the message the engine sends for it (the same one at the start and after a reset)
    bool resent;        // false: the value equals what the reset sets, so nothing is sent again
};

// The loops of test_song_reset_keeps_forced_values plus the classic musical gates and the delayed ordered loop.
std::vector<LoopCase> reset_resend_loops()
{
    std::vector<LoopCase> cases = clean_start_loops();
    cases.push_back({ "classic per-note", false, ProcessingMode::PerNoteIntervalGate, [](PlaybackEngine& e) {
        e.set_processing_microseconds(20000); } });
    cases.push_back({ "classic delayed note off", false, ProcessingMode::DelayedNoteOff, [](PlaybackEngine& e) {
        e.set_processing_microseconds(20000); } });
    cases.push_back({ "classic note start", false, ProcessingMode::NoteAttackLimit, [](PlaybackEngine& e) {
        e.set_events_per_second(50); } });
    cases.push_back({ "classic output rate", false, ProcessingMode::OutputRateLimit, [](PlaybackEngine& e) {
        e.set_events_per_second(500); } });
    cases.push_back({ "ordered delayed note off", true, ProcessingMode::DelayedNoteOff, [](PlaybackEngine& e) {
        e.set_processing_microseconds(20000); } });
    return cases;
}

// Several notes and a reset, every event on channel 0 due at the same instant: the immediate burst sends them back to
// back (with no send observer, straight from the stored events: the fast path).
std::vector<TrackEvent> burst_reset_song()
{
    return { { 0, { 0xC0, 5 } }, { 0, { 0x90, 60, 100 } }, { 0, { 0x90, 62, 100 } }, { 0, { 0xB0, 121, 0 } },
             { 0, { 0x90, 64, 100 } }, { 0, { 0x80, 60, 0 } }, { 0, { 0x80, 62, 0 } }, { 0, { 0x80, 64, 0 } } };
}

void apply_forced(PlaybackEngine& engine, const std::vector<ForcedValue>& forced)
{
    for (const ForcedValue& f : forced) engine.set_channel_override(0, f.attribute, f.value);
}

// After the (first) reset of channel 0 in the output: every forced value that the reset undid follows it before the
// channel's next song event; values equal to the reset's are not sent again.
void check_resent_after_reset(const TestOutput& out, const std::vector<ForcedValue>& forced, size_t from)
{
    const int songReset = first_short_from(out, msg(0xB0, 121, 0), from);
    check(songReset >= 0, "the song's reset all controllers is sent");
    if (songReset < 0) return;
    int nextSongEvent = -1;
    for (size_t i = static_cast<size_t>(songReset) + 1; i < out.sent.size() && nextSongEvent < 0; ++i) {
        const Sent& m = out.sent[i];
        if (m.kind != platform::RecordedMessage::Short || (m.packed & 0x0F) != 0) continue;
        bool isForced = false;
        for (const ForcedValue& f : forced) isForced = isForced || m.packed == f.packed;
        if (!isForced) nextSongEvent = static_cast<int>(i);
    }
    for (const ForcedValue& f : forced) {
        const int again = first_short_from(out, f.packed, static_cast<size_t>(songReset) + 1);
        if (f.resent)
            check(again > songReset && (nextSongEvent < 0 || again < nextSongEvent),
                "the forced value is sent again straight after the reset, before the channel's next song event");
        else
            check(again < 0, "a forced value equal to what the reset sets is not sent again");
    }
}

void run_reset_resend(const char* what, const std::vector<ForcedValue>& forced, bool includeBurst)
{
    std::vector<TrackEvent> slow = slow_song(8);
    slow.push_back({ 200, { 0xB0, 121, 0 } });
    std::stable_sort(slow.begin(), slow.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    LoadedSong slowSong = load(slow);
    for (const LoopCase& c : reset_resend_loops()) {
        g_scenario = std::string("song reset, ") + what + ": " + c.name;
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(c.preserve);
        c.configure(rig.engine);
        apply_forced(rig.engine, forced);
        check(rig.start(slowSong, c.mode, 0).ok(), "starts");
        rig.play_to_end();
        check_resent_after_reset(rig.output, forced, 0);
    }
    if (!includeBurst) return;
    LoadedSong burstSong = load(burst_reset_song());
    const struct { const char* name; ProcessingMode mode; int64_t micros; int32_t perSecond; } burstModes[] = {
        { "queue", ProcessingMode::Queue, 0, 0 }, { "drop", ProcessingMode::Drop, 0, 0 },
        { "per-note", ProcessingMode::PerNoteIntervalGate, 1, 0 }, { "delayed note off", ProcessingMode::DelayedNoteOff, 1, 0 },
        { "note start", ProcessingMode::NoteAttackLimit, 0, 100000 }, { "output rate", ProcessingMode::OutputRateLimit, 0, 100000 } };
    for (const auto& b : burstModes) {
        for (int observe = 0; observe < 2; ++observe) {
            for (int monitoring = 0; monitoring < 2; ++monitoring) {
                g_scenario = std::string("song reset in a burst, ") + what + ": " + b.name + (observe ? ", observed" : ", direct") +
                    (monitoring ? ", monitored" : "");
                Rig rig(0, observe != 0);
                if (b.micros > 0) rig.engine.set_processing_microseconds(b.micros);
                if (b.perSecond > 0) rig.engine.set_events_per_second(b.perSecond);
                rig.engine.set_channel_monitoring(monitoring != 0);
                apply_forced(rig.engine, forced);
                check(rig.start(burstSong, b.mode, 0).ok(), "starts");
                rig.play_to_end();
                check_resent_after_reset(rig.output, forced, 0);
                if (monitoring != 0 && rig.engine.channel_snapshot() != nullptr) {
                    // The reset was recorded before the forced values, so the monitor ends on the forced ones.
                    std::shared_ptr<const engine::ChannelPlaybackSnapshot> ch = rig.engine.channel_snapshot();
                    for (const ForcedValue& f : forced) {
                        if (f.attribute == ChannelAttribute::Expression) check(ch->channels[0].expression == f.value, "the monitor shows the forced Expression");
                        if (f.attribute == ChannelAttribute::Pan) check(ch->channels[0].pan == f.value, "the monitor shows the forced Pan");
                    }
                }
            }
        }
    }
}

// The classic musical gates and a burst certain to take the fast path (Expression and Sustain forced).
void test_song_reset_gates_and_burst()
{
    run_reset_resend("Expression and Sustain", { { ChannelAttribute::Expression, 50, msg(0xB0, 11, 50), true },
        { ChannelAttribute::Sustain, 1, msg(0xB0, 64, 127), true } }, true);
}

// Pan, Pitch bend and Aftertouch, each forced alone (and all three together).
void test_song_reset_pan_pitch_bend_aftertouch()
{
    const ForcedValue pan = { ChannelAttribute::Pan, 20, msg(0xB0, 10, 20), true };
    const ForcedValue bend = { ChannelAttribute::PitchBend, 1000, msg(0xE0, 104, 71), true };   // 1000 + 8192 = 71 * 128 + 104
    const ForcedValue touch = { ChannelAttribute::Aftertouch, 40, msg(0xD0, 40), true };
    run_reset_resend("forced Pan", { pan }, true);
    run_reset_resend("forced Pitch bend", { bend }, true);
    run_reset_resend("forced Aftertouch", { touch }, true);
    run_reset_resend("forced Pan, Pitch bend and Aftertouch", { pan, bend, touch }, false);
}

// A forced value equal to what the reset sets (Expression 127, Pan 64 (centre), Sustain off, Pitch bend 0 (centre),
// Aftertouch 0): the reset leaves the device on the forced value, so nothing is sent again. Next to one that differs.
void test_song_reset_equal_value_not_resent()
{
    const ForcedValue same[] = {
        { ChannelAttribute::Expression, 127, msg(0xB0, 11, 127), false }, { ChannelAttribute::Pan, 64, msg(0xB0, 10, 64), false },
        { ChannelAttribute::Sustain, 0, msg(0xB0, 64, 0), false }, { ChannelAttribute::PitchBend, 0, msg(0xE0, 0, 64), false },
        { ChannelAttribute::Aftertouch, 0, msg(0xD0, 0), false } };
    run_reset_resend("every forced value equal to the reset's", std::vector<ForcedValue>(same, same + 5), true);
    std::vector<ForcedValue> mixed(same, same + 5);
    mixed[0] = { ChannelAttribute::Expression, 50, msg(0xB0, 11, 50), true };
    run_reset_resend("one value differs, the rest equal", mixed, false);
}

// A reset on an unforced channel 1 next to a forced channel 0: channel 1 gets exactly the song's messages, and the
// forced channel-0 values are sent again only after channel 0's own reset (twice in all: at the start and once more).
void test_song_reset_unforced_channel_nothing_extra()
{
    std::vector<TrackEvent> events = slow_song(8);
    events.push_back({ 200, { 0xB0, 121, 0 } });
    events.push_back({ 100, { 0x91, 64, 100 } });
    events.push_back({ 150, { 0x81, 64, 0 } });
    events.push_back({ 300, { 0xB1, 121, 0 } });
    events.push_back({ 340, { 0x91, 66, 100 } });
    events.push_back({ 380, { 0x81, 66, 0 } });
    std::stable_sort(events.begin(), events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    LoadedSong song = load(events);
    for (const LoopCase& c : reset_resend_loops()) {
        g_scenario = std::string("song reset on an unforced channel: ") + c.name;
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(c.preserve);
        c.configure(rig.engine);
        rig.engine.set_channel_override(0, ChannelAttribute::Expression, 50);
        rig.engine.set_channel_override(0, ChannelAttribute::Pan, 20);
        check(rig.start(song, c.mode, 0).ok(), "starts");
        rig.play_to_end();
        int channelOneMessages = 0;
        for (const Sent& s : rig.output.sent)
            if (s.kind == platform::RecordedMessage::Short && (s.packed & 0x0F) == 1) ++channelOneMessages;
        // The drop modes and gates may drop a song note; they never add a message.
        const bool mayDrop = c.mode != ProcessingMode::Queue && c.mode != ProcessingMode::DelayedNoteOff;
        check(mayDrop ? channelOneMessages <= 5 : channelOneMessages == 5, "channel 1 gets only its own song messages, nothing extra");
        check(rig.output.count_short(msg(0xB1, 121, 0)) <= 1, "channel 1's reset is sent once");
        check(rig.output.count_short(msg(0xB0, 11, 50)) == 2, "the forced Expression: once at the start, once after channel 0's reset, none for channel 1's reset");
        check(rig.output.count_short(msg(0xB0, 10, 20)) == 2, "the forced Pan: once at the start, once after channel 0's reset, none for channel 1's reset");
    }
}

// Like an integrated synth in "Wait so nothing is missed": the first send of `block` (after `after` was received, when
// `after` is not 0) waits inside the output; Stop or Pause releases it and it comes back refused
// (take_refused_on_release()), and so does every send until the engine resumes the output. The output's reset and
// panic (the engine's silencing) are recorded as the markers kResetMarker and kPanicMarker.
class BlockOnceOutput : public platform::NullMidiOutput {
public:
    static const uint32_t kResetMarker = 0xFF000001u;
    static const uint32_t kPanicMarker = 0xFF000002u;
    BlockOnceOutput(uint32_t block, uint32_t after) : block_(block), after_(after), sawAfter_(after == 0) {}
    bool try_send_short(uint32_t p, platform::OutputStatus& f) override { return platform::MidiOutput::try_send_short(p, f); }   // through this double's send_short
    platform::OutputStatus send_short(uint32_t packed) override
    {
        refused_ = false;
        if (released_.load()) { refused_ = true; ++refusals; return platform::OutputStatus::success(); }
        if (slowMessage != 0 && packed == slowMessage) {   // a slow send: the worker comes back late, with the next messages all due
            const int64_t start = slowClock_.now_ticks();
            while (seconds_since(slowClock_, start) < 0.02) { win32::Win32WakeEvent idle; idle.wait(1); }
        }
        if (packed == block_ && sawAfter_ && !fired_) {
            fired_ = true;
            entered.store(true);
            for (int i = 0; i < 30000 && !released_.load(); ++i) { win32::Win32WakeEvent idle; idle.wait(1); }
            if (released_.load()) { refused_ = true; ++refusals; return platform::OutputStatus::success(); }
        }
        if (packed == after_) sawAfter_ = true;
        std::lock_guard<std::mutex> lock(mu_);
        received.push_back(packed);
        return platform::OutputStatus::success();
    }
    platform::OutputStatus reset() override { mark(kResetMarker); return platform::OutputStatus::success(); }
    platform::OutputStatus panic() override { mark(kPanicMarker); return platform::OutputStatus::success(); }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    void release_blocked_sender() override { released_.store(true); }
    void resume_blocked_sender() override { released_.store(false); }
    std::vector<uint32_t> copy_received() { std::lock_guard<std::mutex> lock(mu_); return received; }
    std::atomic<bool> entered{ false };
    std::atomic<int> refusals{ 0 };
    uint32_t slowMessage = 0;   // set before the start: sending this message takes 20 ms
private:
    win32::QpcClock slowClock_;
    void mark(uint32_t marker) { std::lock_guard<std::mutex> lock(mu_); received.push_back(marker); }
    uint32_t block_, after_;
    bool sawAfter_, fired_ = false, refused_ = false;
    std::atomic<bool> released_{ false };
    std::mutex mu_;
    std::vector<uint32_t> received;
};

// The twelve-note song of the Wait-mode Stop/Pause tests: note i starts at tick 4i and ends at 4i+2 (96 ticks per
// quarter at 120 bpm: 5,208 us per tick); optionally the song's reset all controllers at tick 21 (inside note 6).
struct TimedMessage { uint32_t packed; int64_t micros; };
static std::vector<TimedMessage> twelve_note_song(bool withReset, std::vector<TrackEvent>& events)
{
    std::vector<TimedMessage> expected;
    auto at = [](uint32_t tick) { return static_cast<int64_t>(tick) * 500000 / 96; };
    for (int i = 0; i < 12; ++i) {
        const uint32_t on = static_cast<uint32_t>(i * 4), off = on + 2;
        events.push_back({ on, { 0x90, static_cast<uint8_t>(40 + i), 100 } });
        events.push_back({ off, { 0x80, static_cast<uint8_t>(40 + i), 0 } });
        expected.push_back({ msg(0x90, static_cast<uint8_t>(40 + i), 100), at(on) });
        if (withReset && i == 5) {
            events.push_back({ 21, { 0xB0, 121, 0 } });
            expected.push_back({ msg(0xB0, 121, 0), at(21) });
        }
        expected.push_back({ msg(0x80, static_cast<uint8_t>(40 + i), 0), at(off) });
    }
    std::stable_sort(events.begin(), events.end(), [](const TrackEvent& a, const TrackEvent& b) { return a.tick < b.tick; });
    return expected;
}

// One Wait-mode run of the Stop/Pause tests: the output blocks on `block` (after `after`); once the song clock has passed
// `holdUntilMicros` (so the next song messages are due and waiting), Stop (then a restart at the engine's place, as the
// player's restart does) or Pause (then Play). Returns what the output received; `pausedMicros` is the paused place.
static std::vector<uint32_t> run_blocked_stop_or_pause(const LoadedSong& song, uint32_t block, uint32_t after, bool pause,
    bool ordered, bool forceExpression, int64_t holdUntilMicros, int64_t& pausedMicros, uint32_t slowMessage = 0)
{
    std::shared_ptr<win32::Win32EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<BlockOnceOutput> output = std::make_shared<BlockOnceOutput>(block, after);
    output->slowMessage = slowMessage;
    win32::QpcClock clock;
    PlaybackEngine engine(services);
    engine.set_preserve_playback_queue_on_pause_seek(ordered);
    if (forceExpression) engine.set_channel_override(0, ChannelAttribute::Expression, 50);
    EngineError e = engine.start(song.playback, output, ProcessingMode::Queue);
    check(e.ok(), "start");
    int64_t waitStart = clock.now_ticks();
    while (!output->entered.load() && seconds_since(clock, waitStart) < 30) { win32::Win32WakeEvent idle; idle.wait(1); }
    check(output->entered.load(), "the worker waits inside the output");
    pausedMicros = -1;
    if (!output->entered.load()) { engine.stop(); return output->copy_received(); }
    // Deterministic: the messages after the blocked one are due (waiting) before Stop or Pause comes.
    while (engine.snapshot().intended_timeline_microseconds <= holdUntilMicros && seconds_since(clock, waitStart) < 5) {
        win32::Win32WakeEvent idle;
        idle.wait(1);
    }
    const int64_t position = engine.snapshot().intended_timeline_microseconds;
    check(position > holdUntilMicros, "the song clock passed the waiting messages before Stop or Pause");
    if (pause) {
        e = engine.pause();
        check(e.ok(), "Pause succeeds");
        check(output->refusals.load() >= 1, "the waiting message came back refused");
        pausedMicros = engine.snapshot().intended_timeline_microseconds;
        engine.resume();
    }
    else {
        e = engine.stop();
        check(e.ok(), "Stop succeeds");
        check(output->refusals.load() >= 1, "the waiting message came back refused");
        const int32_t resume = engine.resume_event_index();
        check(resume >= 0, "the engine reports its place (the first message not yet sent) for the restart");
        if (resume >= 0) engine.request_next_start_event_index(resume);
        e = engine.start(song.playback, output, ProcessingMode::Queue, position, false, true);
        check(e.ok(), "the restart starts");
    }
    waitStart = clock.now_ticks();
    while (engine.state() != PlaybackState::Completed && seconds_since(clock, waitStart) < 10) {
        win32::Win32WakeEvent idle;
        idle.wait(2);
    }
    check(engine.state() == PlaybackState::Completed, "the song plays to the end");
    std::vector<uint32_t> received = output->copy_received();   // without the silencing of the final Stop below
    engine.stop();
    return received;
}

// What must arrive: every song message exactly once, in song order; with discardWaiting, without the messages that
// were due and still waiting at the paused place. (Until a Pause in Wait WITHOUT "Preserve playback queue
// on Pause and Seek" discarded them; the user's answer B to handoff question 10, 11-20, keeps them in Wait.)
static std::vector<uint32_t> expected_after(const std::vector<TimedMessage>& song, bool discardWaiting, int64_t blockedMicros,
    int64_t pausedMicros)
{
    std::vector<uint32_t> result;
    for (const TimedMessage& m : song)
        if (!discardWaiting || m.micros < blockedMicros || m.micros > pausedMicros) result.push_back(m.packed);
    return result;
}

// No note is left sounding: every note-on that has no later note-off is followed by the engine's silencing.
static bool no_note_left_sounding(const std::vector<uint32_t>& received)
{
    for (size_t i = 0; i < received.size(); ++i) {
        const uint32_t m = received[i];
        if ((m & 0xF0) != 0x90 || ((m >> 16) & 0x7F) == 0) continue;
        bool ended = false;
        for (size_t j = i + 1; j < received.size() && !ended; ++j) {
            const uint32_t n = received[j];
            ended = n == BlockOnceOutput::kPanicMarker ||
                (((n & 0xF0) == 0x80 || ((n & 0xF0) == 0x90 && ((n >> 16) & 0x7F) == 0)) && (n & 0xFF0F) == (m & 0xFF0F));
        }
        if (!ended) return false;
    }
    return true;
}

// Wait (Queue) mode: Stop (then a restart from the engine's place) or Pause (then resume) while the forced value after
// the song's reset is being sent, once the next song messages are due (deterministic). The messages stay in order and
// none is lost: the song's messages arrive exactly once each (since an earlier change also after a Pause without "Preserve
// playback queue on Pause and Seek"), no note is left sounding, and the forced Expression follows
// the reset before the channel's next song message (sent again after the release, since the refused one never reached
// the device).
void test_song_reset_resend_stop_or_pause_in_wait()
{
    const uint32_t reset = msg(0xB0, 121, 0);
    const uint32_t forced = msg(0xB0, 11, 50);
    std::vector<TrackEvent> events;
    const std::vector<TimedMessage> timed = twelve_note_song(true, events);
    std::vector<uint32_t> songMessages;
    for (const TimedMessage& m : timed) songMessages.push_back(m.packed);
    LoadedSong song = load(events);
    const int64_t resetMicros = 21 * 500000 / 96;
    for (int variant = 0; variant < 8; ++variant) {
        const bool pause = (variant & 1) != 0;
        const bool ordered = (variant & 2) != 0;
        // with a late worker (the send of note 6's start, tick 20, takes 20 ms, as on a busy PC), the reset
        // (tick 21) and the next song message (tick 22) are both due and taken in together before the forced value blocks
        const bool late = (variant & 4) != 0;
        g_scenario = std::string("Wait mode, ") + (pause ? "Pause" : "Stop") + " during the forced value after a song reset, " +
            (ordered ? "ordered" : "classic") + (late ? ", late worker" : "");
        int64_t pausedMicros = -1;
        // the output blocks on the forced value after the reset; Stop or Pause once the note end (tick 22) and the next
        // note start (tick 24, 125,000 us) are due
        const std::vector<uint32_t> received = run_blocked_stop_or_pause(song, forced, reset, pause, ordered, true, 125000,
            pausedMicros, late ? msg(0x90, 45, 100) : 0);
        // a Pause in Wait keeps the waiting messages also with Preserve off (answer B to handoff question 10)
        const std::vector<uint32_t> expected = expected_after(timed, false, resetMicros + 1, pausedMicros);
        std::vector<uint32_t> got, order;
        for (uint32_t m : received) {
            if (m == forced) { order.push_back(m); continue; }
            if (std::find(songMessages.begin(), songMessages.end(), m) != songMessages.end()) { got.push_back(m); order.push_back(m); }
        }
        if (got != expected) {
            std::fprintf(stderr, "LOST: song messages got %zu, expected %zu:", got.size(), expected.size());
            for (uint32_t m : got) std::fprintf(stderr, " %06X", m);
            std::fprintf(stderr, "\n");
        }
        check(got == expected, "every song message arrives exactly once, in song order");
        check(no_note_left_sounding(received), "no note is left sounding");
        const auto resetAt = std::find(order.begin(), order.end(), reset);
        const auto forcedAfter = resetAt == order.end() ? order.end() : std::find(resetAt, order.end(), forced);
        check(forcedAfter != order.end() && forcedAfter == resetAt + 1,
            "the forced value follows the reset straight away (before the channel's next song message)");
    }
}

// the same without a reset or a forced value: an ordinary song message (the sixth note's end, tick 22)
// waits in the output when Stop or Pause comes, once the next note's start (tick 24) is due too. With "Preserve playback
// queue on Pause and Seek" on, Pause keeps the worker: the refused message must be sent when playing goes on (it used to
// be counted as sent and lost, leaving the note sounding). A restart after Stop continues at the engine's place in both
// loops (the ordered loop used to report no place, so the restart lost the waiting messages).
void test_blocked_song_message_stop_or_pause_in_wait()
{
    std::vector<TrackEvent> events;
    const std::vector<TimedMessage> timed = twelve_note_song(false, events);
    LoadedSong song = load(events);
    const uint32_t blocked = msg(0x80, 45, 0);
    const int64_t blockedMicros = 22 * 500000 / 96;
    for (int variant = 0; variant < 4; ++variant) {
        const bool pause = (variant & 1) != 0;
        const bool ordered = (variant & 2) != 0;
        g_scenario = std::string("Wait mode, ") + (pause ? "Pause" : "Stop") + " while a song message waits in the output, " +
            (ordered ? "ordered" : "classic");
        int64_t pausedMicros = -1;
        const std::vector<uint32_t> received = run_blocked_stop_or_pause(song, blocked, 0, pause, ordered, false, 125000,
            pausedMicros);
        // a Pause in Wait keeps the waiting messages also with Preserve off (answer B to handoff question 10)
        const std::vector<uint32_t> expected = expected_after(timed, false, blockedMicros, pausedMicros);
        std::vector<uint32_t> got;
        for (uint32_t m : received) if ((m & 0xE0) == 0x80) got.push_back(m);
        if (got != expected) {
            std::fprintf(stderr, "LOST: song messages got %zu, expected %zu:", got.size(), expected.size());
            for (uint32_t m : got) std::fprintf(stderr, " %06X", m);
            std::fprintf(stderr, "\n");
        }
        check(got == expected, "every song message arrives exactly once, in song order");
        check(no_note_left_sounding(received), "no note is left sounding");
    }
}

// with "Queue age limit" on, the count limit (hidden in the window) is not enforced, in either loop.
void test_age_limit_ignores_count_limit()
{
    LoadedSong song = load(dense_events(200));
    const OverflowPolicy policies[] = { OverflowPolicy::ClearBufferAndCatchUp, OverflowPolicy::DropOldest };
    for (OverflowPolicy policy : policies) {
        int64_t dropped[2] = { -1, -1 };
        int panics[2] = { -1, -1 };
        for (int preserve = 0; preserve < 2; ++preserve) {
            g_scenario = std::string("age limit hides the count limit, ") + (preserve ? "ordered" : "classic") +
                (policy == OverflowPolicy::DropOldest ? ", drop oldest" : ", clear buffer");
            Rig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(preserve != 0);
            rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
            rig.engine.set_queue_length_limit(4);   // what the box held before "Queue age limit" was ticked
            rig.engine.set_queue_age_limit_enabled(true);
            rig.engine.set_queue_age_limit_microseconds(60000000);
            rig.engine.set_overflow_policy(policy);
            check(rig.start(song, ProcessingMode::Drop).ok(), "starts");
            rig.play_to_end();
            dropped[preserve] = rig.engine.snapshot().dropped_events;
            panics[preserve] = rig.output.panics;
        }
        check(dropped[0] == 0 && dropped[1] == 0, "nothing near the 60 s age limit, so nothing is dropped in either loop");
        check(panics[0] == panics[1], "the same number of clears in both loops");
    }
}

// forced values queued at the start in the ordered finite queue survive "Clear buffer" and are sent before
// the first note, as in the classic loop (where they never enter the queue).
void test_forced_values_survive_clear_buffer()
{
    LoadedSong song = load(slow_song(8));
    const uint32_t forced[] = { msg(0xC0, 9), msg(0xB0, 7, 50), msg(0xB0, 10, 20), msg(0xB0, 11, 60), msg(0xC1, 30),
                                msg(0xB1, 7, 70) };
    int notes[2] = { -1, -1 };
    for (int preserve = 0; preserve < 2; ++preserve) {
        g_scenario = std::string("forced values and Clear buffer at the start, ") + (preserve ? "ordered" : "classic");
        Rig rig;
        rig.engine.set_channel_monitoring(true);
        rig.engine.set_preserve_playback_queue_on_pause_seek(preserve != 0);
        rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
        rig.engine.set_queue_length_limit(4);
        rig.engine.set_overflow_policy(OverflowPolicy::ClearBufferAndCatchUp);
        rig.engine.set_channel_override(0, ChannelAttribute::Program, 9);
        rig.engine.set_channel_override(0, ChannelAttribute::Volume, 50);
        rig.engine.set_channel_override(0, ChannelAttribute::Pan, 20);
        rig.engine.set_channel_override(0, ChannelAttribute::Expression, 60);
        rig.engine.set_channel_override(1, ChannelAttribute::Program, 30);
        rig.engine.set_channel_override(1, ChannelAttribute::Volume, 70);
        check(rig.start(song, ProcessingMode::Drop).ok(), "starts");
        rig.services.run_until(1500000);
        const int firstNote = first_short_from(rig.output, msg(0x90, 60, 100), 0);
        bool allBefore = firstNote >= 0;
        for (uint32_t m : forced) {
            const int at = first_short_from(rig.output, m, 0);
            if (at < 0 || at > firstNote) allBefore = false;
        }
        check(allBefore, "all six forced values reach the output before the first note");
        notes[preserve] = rig.output.count_short(msg(0x90, 60, 100));
        rig.run([&] { return rig.engine.stop(); });
    }
    check(notes[0] == notes[1], "the same notes are played in both loops");
}

// what a device holds after the messages sent so far. `resetClears`: "reset all controllers" also puts the bend range
// back (as Sonivox does); otherwise it stays, as MIDI's own rule RP-015 says (as the FM synth does).
struct HeldState { int range = 2, volume = 100, selected = 0x3FFF; };
HeldState held_before(const TestOutput& out, size_t end, bool resetClears)
{
    HeldState h;
    for (size_t i = 0; i < end && i < out.sent.size(); ++i) {
        const uint32_t p = out.sent[i].packed;
        if (out.sent[i].kind != platform::RecordedMessage::Short || (p & 0xFF) != 0xB0) continue;
        const int controller = (p >> 8) & 0x7F, value = (p >> 16) & 0x7F;
        if (controller == 7) h.volume = value;
        else if (controller == 101) h.selected = (h.selected & 0x7F) | (value << 7);
        else if (controller == 100) h.selected = (h.selected & 0x3F80) | value;
        else if (controller == 6 && h.selected == 0) h.range = value;
        else if (controller == 121) { h.selected = 0x3FFF; if (resetClears) h.range = 2; }
    }
    return h;
}

// A song that sets bend range 12, then sends "reset all controllers", then plays: MIDI keeps the 12. The clean start of an
// output change in the middle of it may not leave 2 there.
void test_clean_start_keeps_the_songs_bend_range()
{
    const uint32_t noteOn = msg(0x90, 60, 100);
    std::vector<TrackEvent> events = { { 0, { 0xB0, 101, 0 } }, { 0, { 0xB0, 100, 0 } }, { 0, { 0xB0, 6, 12 } }, { 0, { 0xB0, 121, 0 } } };
    for (const TrackEvent& e : slow_song(8)) events.push_back(e);
    LoadedSong song = load(events);
    for (const LoopCase& c : clean_start_loops()) {
        g_scenario = std::string("the song's bend range after a clean start in the middle: ") + c.name;
        Rig rig;
        rig.engine.set_preserve_playback_queue_on_pause_seek(c.preserve);
        c.configure(rig.engine);
        check(rig.start(song, c.mode, 0).ok(), "starts");
        rig.services.run_until(700000);
        rig.run([&] { return rig.engine.stop(); });
        const size_t mark = rig.output.sent.size();
        rig.engine.request_clean_start(true, false);
        check(rig.start(song, c.mode, 1000000).ok(), "starts again at 1 s");
        rig.services.run_until(3000000);
        const int note = first_short_from(rig.output, noteOn, mark);
        check(note >= 0, "a note plays");
        check(held_before(rig.output, note < 0 ? 0 : note, false).range == 12, "a device that keeps the range at a reset has the song's 12");
        check(held_before(rig.output, note < 0 ? 0 : note, true).range == 2, "a device that clears it at a reset has 2, as when the song is played through");
        check(held_before(rig.output, note < 0 ? 0 : note, false).selected == 0x3FFF, "no parameter is left selected");
        rig.run([&] { return rig.engine.stop(); });
    }
}

// "Clear buffer and jump to realtime" in the middle of a channel's clean start: the channel still gets all of it.
void test_clean_start_cut_by_a_clear()
{
    LoadedSong first = load({ { 0, { 0xB0, 7, 20 } }, { 0, { 0xB0, 101, 0 } }, { 0, { 0xB0, 100, 0 } }, { 0, { 0xB0, 6, 12 } },
                              { 0, { 0x90, 50, 100 } }, { 48, { 0x80, 50, 0 } } });
    std::vector<TrackEvent> dense;
    for (uint32_t i = 0; i < 400; ++i) dense.push_back({ i * 2, { static_cast<uint8_t>(i % 2 ? 0x80 : 0x90), 60, static_cast<uint8_t>(i % 2 ? 0 : 100) } });
    LoadedSong second = load(dense);
    for (int preserve = 0; preserve < 2; ++preserve)
        for (int limit : { 1, 4, 8, 12, 20 }) {
            g_scenario = std::string("a clean start cut by a clear, ") + (preserve ? "ordered" : "classic") + ", limit " + std::to_string(limit);
            Rig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(preserve != 0);
            rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
            check(rig.start(first, ProcessingMode::Queue).ok(), "the first song starts");
            rig.services.run_until(1000000);
            rig.run([&] { return rig.engine.stop(); });
            const size_t mark = rig.output.sent.size();
            rig.engine.set_queue_length_limit(limit);
            rig.engine.set_overflow_policy(OverflowPolicy::ClearBufferAndCatchUp);
            rig.output.before_send = [&](int number) { if (number > static_cast<int>(mark)) rig.services.advance(5000); };   // a slow output
            rig.engine.request_clean_start(false, true);
            check(rig.start(second, ProcessingMode::Drop).ok(), "the second song starts");
            rig.services.run_until(4000000);
            const int note = first_short_from(rig.output, msg(0x90, 60, 100), mark);
            check(note >= 0, "a note plays");
            const HeldState h = held_before(rig.output, note < 0 ? 0 : note, false);
            check(h.range == 2, ("the bend range is 2 again before the first note, not " + std::to_string(h.range)).c_str());
            check(h.volume == 100, ("the volume is 100 again before the first note, not " + std::to_string(h.volume)).c_str());
            rig.run([&] { return rig.engine.stop(); });
        }
}

// the Channels window's per-channel Dropped count and held keys in the ordered finite queue.
void test_ordered_channel_drop_record()
{
    LoadedSong song = load(dense_events(200));
    const OverflowPolicy policies[] = { OverflowPolicy::DropNewest, OverflowPolicy::ClearBufferAndCatchUp };
    for (OverflowPolicy policy : policies) {
        for (int preserve = 0; preserve < 2; ++preserve) {
            g_scenario = std::string("channel drop record, ") + (preserve ? "ordered" : "classic") +
                (policy == OverflowPolicy::DropNewest ? ", drop newest" : ", clear buffer");
            Rig rig;
            rig.engine.set_channel_monitoring(true);
            rig.engine.set_preserve_playback_queue_on_pause_seek(preserve != 0);
            rig.engine.set_service_configuration(ServiceDurationMode::ProcessingTime, 20000, 31250, 0);
            rig.engine.set_queue_length_limit(4);
            rig.engine.set_overflow_policy(policy);
            check(rig.start(song, ProcessingMode::Drop).ok(), "starts");
            rig.play_to_end();
            const int64_t total = rig.engine.snapshot().dropped_events;
            std::shared_ptr<const engine::ChannelPlaybackSnapshot> ch = rig.engine.channel_snapshot();
            check(ch != nullptr, "channel snapshot");
            if (!ch) continue;
            check(total > 0 && ch->channels[0].dropped_events == total, "the channel's Dropped equals the dropped total");
            check(ch->channels[0].keys_down == 0, "no key is counted as held at the end of the song");
        }
    }
}
} // namespace

// An optional argument runs only the tests whose name contains it (no argument: every test, as before).
#include "shared_live_engine_checks.h"   //
static const char* g_only = nullptr;
#define RUN(test) do { if (g_only == nullptr || std::strstr(#test, g_only) != nullptr) { std::printf("-- %s\n", #test); test(); } } while (0)
// as RUN, for a scenario with a fixed wall-clock limit (best of three tries, see run_timing_scenario)
#define RUN_TIMING(test) do { if (g_only == nullptr || std::strstr(#test, g_only) != nullptr) { std::printf("-- %s\n", #test); run_timing_scenario(test); } } while (0)

// two of 15 runs on a busy PC ended with exit code 0xc0000409 (the CRT's fast fail after std::terminate) and a
// log that stopped without a word. The handler says what was thrown, so the next such run names its cause.
static void report_terminate()
{
    std::fprintf(stderr, "TERMINATE (scenario [%s]): ", g_scenario.c_str());
    try {
        std::exception_ptr current = std::current_exception();
        if (current) std::rethrow_exception(current);
        std::fprintf(stderr, "called with no exception (a joinable thread destroyed, or abort)\n");
    }
    catch (const EngineError& e) { std::fprintf(stderr, "EngineError %s: %s\n", e.type.c_str(), e.message.c_str()); }
    catch (const std::exception& e) { std::fprintf(stderr, "exception: %s\n", e.what()); }
    catch (...) { std::fprintf(stderr, "unknown exception\n"); }
    std::fflush(stderr);
    std::abort();
}

int main(int argc, char** argv)
{
    std::set_terminate(report_terminate);
    if (argc > 1) g_only = argv[1];
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    RUN(test_time_conversion);
    RUN(test_direct_send_equivalence);
    RUN(test_direct_call_equivalence);
    RUN(test_group_send_equivalence);
    RUN(test_group_send_refused_on_release);
    RUN(test_group_send_through_live_view);
    RUN(test_group_send_with_timing_probe);
    RUN(test_snapshot_eligible_counter);
    RUN(test_burst_lag_statistics);
    RUN(test_send_group_max_override);
    RUN(test_one_clock_read_switch);
    RUN(test_engine_catchup);
    RUN(test_burst_snapshot_while_send_blocked);
    RUN(test_play_to_end);
    RUN(test_output_paced_allowance);
    RUN(test_output_paced_fast_output);
    RUN(test_output_paced_fast_commands);
    RUN(test_timed_output_due_times);
    RUN(test_stop_restart_chase);
    RUN(test_pause_resume_classic);
    RUN(test_seek_classic);
    RUN(test_tempo_scale_whole_song);
    RUN(test_tempo_scale_position_and_seek);
    RUN(test_tempo_scale_change_while_playing);
    RUN(test_tempo_scale_several_changes);
    RUN(test_tempo_scale_modes);
    RUN(test_tempo_scale_preserved_seek_backward);
    RUN(test_tempo_scale_preserved_seek_forward_and_twice);
    RUN(test_tempo_scale_preserved_seek_modes);
    RUN(test_tempo_scale_paused_changes);
    RUN(test_tempo_scale_map_full);
    RUN(test_drop_mode);
    RUN(test_clear_buffer_filters_muted_channel);
    RUN(test_start_errors);
    RUN(test_failure_event);
    RUN(test_overrides_and_disabled_channels);
    RUN(test_direct_send_while_stopped_resets_at_start);
    RUN(test_live_view_send_while_stopped_resets_song);   //
    RUN(test_live_controls_while_playing);
    RUN(test_gates);
    RUN(test_service_models);
    RUN(test_ordered);
    RUN(test_channel_control_failure);
    RUN(test_determinism);
    RUN(test_fixed_v1_defects);
    RUN(test_statistics);
    RUN(test_shared_live_queue_backlog);
    RUN(test_shared_live_every_mode);
    RUN(test_shared_live_transitions);
    RUN(test_shared_live_preserve_joins_queue_tail);   //
    RUN(test_shared_live_preserve_seek);
    RUN(test_shared_live_preserve_pause);
    RUN(test_shared_live_preserve_keeps_own_engine);
    RUN(test_shared_live_channels_window_applies_to_keys);
    RUN(test_shared_live_wait_restart);
    RUN(test_shared_live_gate_tail_order);
#ifdef _WIN32
    RUN(test_shared_live_stress);
#endif
    RUN(test_win32_services_smoke);
    RUN(test_ordered_override_set_clear_while_paused);
    RUN(test_thread_start_failure);
    RUN_TIMING(test_hung_output_abandoned);   // Stop and Dispose must take 1.9 to 4.0 s
    RUN(test_stop_and_dispose_after_device_loss);
    RUN_TIMING(test_stop_releases_waiting_sender);   // Stop and Pause must return within 100 ms
    RUN(test_restart_after_refused_on_release);
    RUN(test_restart_while_behind_wait_mode);
    RUN(test_restart_keeps_synth_backlog_wait_mode);
    RUN(test_restart_before_worker_runs);
    RUN(test_restart_stop_timeout_race_silences);
#if defined(_WIN32)
    RUN(test_timer_period_released_while_paused);
#endif
    if (g_only == nullptr || std::strstr("test_slow_final_reset_runs_in_background", g_only) != nullptr) {
        std::printf("-- test_slow_final_reset_runs_in_background\n");
        run_timing_scenario(test_slow_final_reset_runs_in_background);
    }
    if (g_only == nullptr || std::strstr("test_slow_stopped_reset_runs_in_background", g_only) != nullptr) {
        std::printf("-- test_slow_stopped_reset_runs_in_background\n");
        run_timing_scenario(test_slow_stopped_reset_runs_in_background);
    }
    RUN(test_background_reset_keeps_its_output_alive);
    RUN(test_worker_final_reset_keeps_its_output_alive);
    RUN(test_channel_control_during_final_reset_is_applied_after_it);
    RUN(test_restart_after_device_failure_while_stopping);
    RUN(test_restart_kept_backlog_paths);
    RUN(test_restart_after_pause_and_seek_wait_mode);
    RUN(test_restart_while_behind_chords_wait_mode);
    RUN(test_left_over_restart_request_ignored);
    RUN(test_scheduler_hang_detection_is_progress_based);
    RUN(test_clean_start_every_loop);
    RUN(test_clean_start_keeps_the_songs_bend_range);
    RUN(test_clean_start_cut_by_a_clear);
    RUN(test_song_reset_keeps_forced_values);
    RUN(test_song_reset_gates_and_burst);
    RUN(test_song_reset_pan_pitch_bend_aftertouch);
    RUN(test_song_reset_equal_value_not_resent);
    RUN(test_song_reset_unforced_channel_nothing_extra);
    RUN(test_song_reset_resend_stop_or_pause_in_wait);
    RUN(test_blocked_song_message_stop_or_pause_in_wait);
    RUN(test_age_limit_ignores_count_limit);
    RUN(test_forced_values_survive_clear_buffer);
    RUN(test_ordered_channel_drop_record);
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
