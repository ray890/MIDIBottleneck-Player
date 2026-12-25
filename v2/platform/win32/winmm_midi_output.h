// WinMM MIDI output (port of v1 WindowsMidiOutput.cs). XP-compatible: only
// winmm, kernel32 and version APIs present on Windows XP SP3 are used.
#pragma once

#include "midibn/midi_output.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace win32 {

struct LongBuffer;

// runs one driver call (a close, a reset, a stream termination) on a short-lived helper thread and waits at
// most limitMilliseconds. True (and *result set) when it returned; false when the helper is still inside the driver.
// When Windows has no thread or no memory for the helper, the call is made on the calling thread, with no limit.
bool call_driver_with_time_limit(const std::function<uint32_t()>& body, int limitMilliseconds, uint32_t* result);
// (DD-628): the reset of Stop and of a jump, with a time limit too: a driver that never returned from it kept the player's
// window open until Task Manager ended the program. False: the driver is given up. A slow synth needs 3 to 4 s (SnappySynth); the limit is
// below the 15 s the player waits for a last reset (kFinalResetHungMilliseconds), so its window can close.
// Windows 95/98: called directly, with no limit, as before: what a new thread for every Stop costs on a 386 was never measured.
const int kResetLimitMilliseconds = 12000;
bool reset_driver_with_time_limit(const std::function<uint32_t()>& body);

// keeps the libraries a driver loads while it opens a device loaded until the program ends. OmniMIDI unloads
// its synthesizer library (BASSMIDI) when the device closes; that library's unload code waits for its own threads, which
// in turn wait for Windows' loader lock that the unload holds: under CPU load the close deadlocked nearly every time
// (prompt 014's frozen window). A library that stays loaded is never unloaded, so that wait never happens; the driver
// still stops and frees everything it started. Take a snapshot before the driver call that opens the device, then
// pin_new() after it succeeded. Only modules that appeared in between are pinned (no file is copied or changed).
class DriverModulePin {
public:
    DriverModulePin();
    int pin_new();   // the number of modules pinned
private:
    std::vector<void*> before_;
};

class WinMmMidiOutput : public platform::MidiOutput {
public:
    // The native entry points the backend calls after open (handles and
    // headers are passed as void*). The default table calls winmm; v1's
    // internal test constructor injected only the short-message sender, this
    // table also covers the long-message calls, reset and the error text so a
    // test can drive every path without touching a device.
    struct Api {
        std::function<uint32_t(void* handle, uint32_t message)> short_msg;
        std::function<uint32_t(void* handle, void* header, uint32_t size)> prepare_header;
        std::function<uint32_t(void* handle, void* header, uint32_t size)> long_msg;
        std::function<uint32_t(void* handle, void* header, uint32_t size)> unprepare_header;
        std::function<uint32_t(void* handle)> reset;
        std::function<std::wstring(uint32_t code)> error_text;
        // the plain function the engine may call for a batch's channel messages instead of short_msg (see
        // direct_short_call below): function(0, 0, handle, message, 0) must do exactly what short_msg(handle, message)
        // does. Null (the default, so every injected test table that does not set it) keeps every send on short_msg.
        platform::MidiOutput::DirectShortCall::Function short_call = nullptr;
    };
    static Api native_api();

    WinMmMidiOutput();
    // v1 internal constructor WindowsMidiOutput(Func<IntPtr, uint, uint> sendShort): a deterministic
    // boundary. The output is "open" on a fake handle and never calls midiOutOpen/Close.
    explicit WinMmMidiOutput(const Api& boundary);
    ~WinMmMidiOutput() override;
    WinMmMidiOutput(const WinMmMidiOutput&) = delete;
    WinMmMidiOutput& operator=(const WinMmMidiOutput&) = delete;

    // v1 WindowsMidiOutput.GetDevices (midiOutGetNumDevs + midiOutGetDevCapsW only).
    static std::vector<platform::OutputDeviceInfo> enumerate_devices();
    // v1 IsPreparedLongMessageUnsafeDescription / IsCumulativeByteCountContract.
    static bool is_prepared_long_message_unsafe_description(const std::wstring& description);
    static bool is_cumulative_byte_count_contract(const std::vector<uint32_t>& results);
    // v1 GetLoadedModulePath: path of the loaded winmm.dll ("not loaded" / "unknown").
    static std::string loaded_module_path();
    // The error code reported when the readiness probes of an application-local provider never gave two accepted
    // results in a row within the time limit (register entry DD-010). v1 reported the code of the last probe; when
    // that one happened to be accepted (0) the open silently succeeded although the provider had never been ready.
    static uint32_t probe_failure_code(uint32_t lastResult, uint32_t lastNonZeroResult)
    { return lastResult != 0 ? lastResult : lastNonZeroResult; }

    const char* backend_name() const override { return "WinMM"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return enumerate_devices(); }
    platform::OutputStatus open(uint32_t deviceId) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return handle_ != nullptr; }
    bool open_may_block() const override { return true; }   // the driver may load its SoundFont here (seconds)
    platform::OutputStatus send_short(uint32_t packed) override;
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override;   // no status object on success
    // (project decision of 12-10: with Direct WinMM unticked "sending throughput regressed to last week's performance
    // (before the Direct WinMM speedup)"; diagnosis sendwhy-1210.md Q-A: standard WinMM never had the shortcut): the
    // engine's general call form (see MidiOutput::direct_short_call) for standard WinMM: midiOutShortMsg(handle,
    // message) through a plain function pointer, without the virtual call, the std::function and the reclaim call
    // per message. Offered only while a send would do nothing else per message: the device is open, inside a batch,
    // the table has a plain function (the real Windows functions; an injected test table has none unless it sets
    // one), no SysEx buffer waits to be reclaimed, and the provider's non-zero answers are errors (not the
    // byte-count provider). The stop word is set while no device is open, so the engine's check before every call
    // sees a close as try_send_short's handle test does. The batch itself takes no guard: this output has none (a
    // close is kept apart from the sending thread by the player, which stops the engine before it closes an output).
    void begin_send_batch() override { inBatch_ = true; sentSinceReset_ = true; }
    void end_send_batch() override { inBatch_ = false; }
    bool direct_short_call(DirectShortCall& call) const override;
    // The rest of try_send_short for an answer other than 0: the same failure status; only a
    // message the driver was too busy for is sent again.
    bool finish_direct_short_call(uint32_t packed, uint32_t answer, platform::OutputStatus& failure) override;
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override;
    platform::OutputStatus reset() override;
    platform::OutputStatus panic() override;
    bool sysex_supported() const override { return !preparedLongMessagesUnsafe_; }
    std::string sysex_disabled_reason() const override;
    void set_source_file(const std::string& path_utf8) override { sourceFile_ = path_utf8; }

    // State exposed for tests and diagnostics.
    bool uses_cumulative_byte_count_results() const { return usesCumulativeByteCountResults_; }
    // Tests only: stands in for open()'s finding that the provider answers with byte counts.
    void set_uses_cumulative_byte_count_results_for_test(bool value) { usesCumulativeByteCountResults_ = value; }
    const std::string& output_identity() const { return outputIdentity_; }
    size_t outstanding_long_messages() const { return longBuffers_.size(); }
    // how many open() calls found the same device still open and healthy and kept it (no close and reopen).
    int kept_open_count() const { return keptOpenCount_; }
    // how long a reset + close of the device may take before the device is given up (tests shorten it).
    void set_close_wait_milliseconds(int milliseconds) { closeWaitMilliseconds_ = milliseconds; }
    // true once a driver did not return from midiOutReset / midiOutClose (or KDMAPI's reset, session close or stream termination)
    // within the time limit in this process. OmniMIDI can deadlock inside its own close while it unloads its synthesizer
    // library; it then holds Windows' loader lock, so threads can no longer start or end normally and the process could
    // not exit normally. No WinMM device is opened again, and the window ends the process at once when it closes.
    static bool driver_close_stuck();
    static void mark_driver_close_stuck();

private:
    platform::OutputStatus ensure_local_provider_ready();
    bool still_answers();
    uint32_t again_when_busy(uint32_t result, const std::function<uint32_t()>& call);
    platform::OutputStatus send_long_packet(const output::SystemExclusivePacket& packet,
        const output::SystemExclusiveEvent& finalEvent);
    platform::OutputStatus long_error(uint32_t code, const char* operation, const output::SystemExclusivePacket& packet,
        const output::SystemExclusiveEvent& finalEvent, const void* headerCopy) const;
    platform::OutputStatus error_status(uint32_t code, const std::string& action) const;
    void reclaim_completed_long_messages();
    void reclaim_all_long_messages();
    bool dispose_handle();   // false: the driver did not return in time (the handle is forgotten, see driver_close_stuck)
    platform::OutputStatus close_stuck_status() const;
    std::string compute_output_identity() const;
    std::string unsafe_provider_message() const;

    Api api_;
    void* handle_ = nullptr;
    uint32_t deviceId_ = 0;
    std::string deviceName_;
    bool haveDeviceName_ = false;
    bool preparedLongMessagesUnsafe_ = false;
    bool usesCumulativeByteCountResults_ = false;
    bool testBoundary_ = false;
    bool failedSinceOpen_ = false;   // a send or panic failed since the device was opened: the next open() reopens it
    bool sentSinceReset_ = false;    // something was sent since the last reset (see still_answers)
    bool inBatch_ = false;           // the sending thread only: between begin_send_batch and end_send_batch
    std::atomic<uint32_t> directStop_{ 1 };   // 1 while no device is open (the call form's stop word), 0 while one is
    void set_handle(void* handle) { handle_ = handle; directStop_.store(handle == nullptr ? 1u : 0u, std::memory_order_release); }
    int keptOpenCount_ = 0;
    int closeWaitMilliseconds_ = 5000;
    std::string stuckDevice_;        // the device whose close did not return (for the message)
    DriverModulePin pin_;            // libraries the driver loads stay loaded
    std::string outputIdentity_;
    std::string sourceFile_;
    std::vector<LongBuffer*> longBuffers_;
    output::SystemExclusiveAssembler assembler_;
};

} // namespace win32
} // namespace midibn
