// Portable output backends that make no sound and touch no OS API:
//  - NullMidiOutput: v1 NullMidiOutput, the diagnostic "None" sink.
//  - RecordingMidiOutput: a test double (not in v1) that behaves like a real
//    backend (open state, SysEx assembly, v1 Panic order) and records what a
//    device would have received.
#pragma once

#include "midibn/midi_output.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace midibn {
namespace platform {

// v1 NullMidiOutput.cs: every call succeeds and does nothing. DisplayName is
// the text v1 shows for the synthetic selector item.
class NullMidiOutput : public MidiOutput {
public:
    static const char* display_name() { return "None"; }

    const char* backend_name() const override { return "None"; }
    std::vector<OutputDeviceInfo> enumerate() const override { return std::vector<OutputDeviceInfo>(); }
    OutputStatus open(uint32_t) override { return OutputStatus::success(); }
    OutputStatus close() override { source_file_.clear(); return OutputStatus::success(); }   // v1 Close clears SourceFile
    bool is_open() const override { return true; }
    OutputStatus send_short(uint32_t) override { return OutputStatus::success(); }
    bool try_send_short(uint32_t, OutputStatus&) override { return true; }   // no status object per message
    OutputStatus send_long(const output::SystemExclusiveEvent&) override { return OutputStatus::success(); }
    OutputStatus reset() override { return OutputStatus::success(); }
    OutputStatus panic() override { return OutputStatus::success(); }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string& path_utf8) override { source_file_ = path_utf8; }
    const std::string& source_file() const { return source_file_; }

private:
    std::string source_file_;
};

// (U4, project decision of 12-10): the player's
// "None" output. The same as NullMidiOutput, and it takes the engine's send groups whole in one call (every message succeeds
// and does nothing). A class of its own and final, because tests and measuring tools derive from NullMidiOutput to count or
// block single sends: those must keep getting every message through try_send_short, and measurements stay comparable.
class NoneMidiOutput final : public NullMidiOutput {
public:
    bool takes_short_groups() const override { return true; }
    bool try_send_short_group(const uint32_t*, uint32_t count, uint32_t& processed, OutputStatus&) override
    {
        if (test_cost_ns() > 0) spin(static_cast<int64_t>(count) * test_cost_ns());
        processed = count;
        return true;
    }
    OutputStatus send_short(uint32_t) override { if (test_cost_ns() > 0) spin(test_cost_ns()); return OutputStatus::success(); }
    bool try_send_short(uint32_t, OutputStatus&) override { if (test_cost_ns() > 0) spin(test_cost_ns()); return true; }
    // test switch (0 = off, the default; Windows: environment variable MIDIBN_TEST_NONE_COST_NS, read once at start):
    // every message costs this much processor time on the playback thread, as a driver does (the model of the few-processor
    // measurement's output None with a send cost), so that a measurement can make playback fall behind without any device or sound.
    static int& test_cost_ns() { static int cost = 0; return cost; }

private:
    static void spin(int64_t ns)
    {
        const std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(ns);
        while (std::chrono::steady_clock::now() < end) {}
    }
};

// One thing the recording output received, in order.
struct RecordedMessage {
    enum Kind { Short, Long, Reset } kind;
    uint32_t packed;               // Short
    std::vector<uint8_t> bytes;    // Long: the assembled F0...F7 packet
};

class RecordingMidiOutput : public MidiOutput {
public:
    const char* backend_name() const override { return "Recording"; }
    std::vector<OutputDeviceInfo> enumerate() const override { return std::vector<OutputDeviceInfo>(); }
    OutputStatus open(uint32_t) override { open_ = true; return OutputStatus::success(); }
    OutputStatus close() override;
    bool is_open() const override { return open_; }
    void restart_statistics() override { ++statistics_restarts; }   // tests count how often the player restarted the output's statistics
    std::atomic<int> statistics_restarts{ 0 };
    void new_song_started() override { ++new_songs; }   // tests count how often a song other than the last one started here
    std::atomic<int> new_songs{ 0 };
    OutputStatus send_short(uint32_t packed) override;
    OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override;
    OutputStatus reset() override;
    OutputStatus panic() override;
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string& path_utf8) override { source_file_ = path_utf8; }

    std::vector<RecordedMessage> messages;

private:
    bool open_ = false;
    std::string source_file_;
    output::SystemExclusiveAssembler assembler_;
};

} // namespace platform
} // namespace midibn
