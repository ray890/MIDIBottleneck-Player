// MIDI output contract (Milestone 6; ARCHITECTURE.md section 3 "Output
// contract" and section 4 "MidiOutput"). Port of v1 Model.cs IMidiOutput,
// IMidiOutputContext and MidiOutputSafety. Backends: WinMM and KDMAPI
// (platform/win32), None and the recording test double (core/src/output).
//
// Errors cross this boundary as OutputStatus values carrying the user-visible
// message text (v1's wording, or the plain sentences of register entry DD-003);
// nothing here throws. Calls are synchronous and
// made from the worker thread or, with no worker, from the app thread under
// the engine lock (as v1 does); a backend does no locking of its own.
#pragma once

#include "midibn/sysex_assembler.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace midibn {
namespace platform {

// The .NET exception type v1 would have thrown (decides how a caller words or
// classifies the failure; `message` is v1's exception Message).
enum class OutputErrorKind : uint8_t {
    None = 0,
    InvalidOperation,   // InvalidOperationException
    NotSupported,       // NotSupportedException
    Win32,              // Win32Exception; native_code is the (signed) native code
    FileNotFound,       // FileNotFoundException
    BadImageFormat,     // BadImageFormatException
    EntryPointNotFound, // EntryPointNotFoundException
    DirectoryNotFound,  // DirectoryNotFoundException
    DriveNotFound,      // DriveNotFoundException
    PathTooLong,        // PathTooLongException
    UnauthorizedAccess, // UnauthorizedAccessException
    IoError,            // IOException
    OperationCanceled,  // OperationCanceledException
    OutOfMemory         // OutOfMemoryException
};

struct OutputStatus {
    OutputErrorKind kind = OutputErrorKind::None;
    int32_t native_code = 0;
    std::string message;   // UTF-8, v1 text
    std::string inner;     // inner exception messages (v1 InnerException), newline separated; usually empty

    bool ok() const { return kind == OutputErrorKind::None; }
    static OutputStatus success() { return OutputStatus(); }
    static OutputStatus failure(OutputErrorKind kind, std::string message, int32_t nativeCode = 0)
    {
        OutputStatus status;
        status.kind = kind;
        status.native_code = nativeCode;
        status.message = std::move(message);
        return status;
    }
};

// One output device with its WinMM MIDIOUTCAPS fields (v1 MidiOutputDeviceInfo
// carries only DeviceId and Name; the capability fields are additions for the
// enumeration tool and the device list).
struct OutputDeviceInfo {
    uint32_t device_id = 0;
    std::string name;            // UTF-8; v1 substitutes "MIDI output <id>" for an empty name
    uint16_t manufacturer_id = 0;
    uint16_t product_id = 0;
    uint32_t driver_version = 0;
    uint16_t technology = 0;     // MOD_* value
    uint16_t voices = 0;
    uint16_t notes = 0;
    uint16_t channel_mask = 0;
    uint32_t support = 0;        // MIDICAPS_* flags
    // it only passes messages on to other programs and makes no sound by itself (Linux: ALSA's "Midi Through"). It
    // is listed and chosen like any other; only the first choice, which the player makes by itself, goes to the next entry.
    bool passes_on_only = false;
};

class MidiOutput {
public:
    virtual ~MidiOutput() {}

    virtual const char* backend_name() const = 0;
    // v1 GetDevices (WinMM). KDMAPI and None have no device list and return nothing.
    virtual std::vector<OutputDeviceInfo> enumerate() const = 0;

    // v1 Open(uint deviceId) for WinMM; KDMAPI and None ignore `device_id`.
    virtual OutputStatus open(uint32_t device_id) = 0;
    // v1 Close/Dispose. A reported failure leaves the output closed.
    virtual OutputStatus close() = 0;
    virtual bool is_open() const = 0;
    // true when open() can take long enough to freeze a window (a provider loading its SoundFont, a driver
    // starting): the player then calls open() on a thread of its own and touches nothing else of this output meanwhile.
    virtual bool open_may_block() const { return false; }
    // the same for the device about to be opened. An output that stands for several (the built-in synths and the Windows
    // devices behind one list) answers for that one alone: the others' slow opens are not its own.
    virtual bool open_may_block_for(uint32_t device_id) const { (void)device_id; return open_may_block(); }

    // v1 Send for a non-SysEx event: `packed` is v1 PackedShortMessage
    // (status | data1 << 8 | data2 << 16). The caller skips events with no data
    // (v1 returns at DataLength == 0).
    virtual OutputStatus send_short(uint32_t packed) = 0;
    // The same send with a cheap success path (scan P11 item 1): returns true when the message was sent and builds no
    // status then. On failure it returns false and stores exactly the status send_short would have returned in
    // `failure` (same kind, text, native code). The default calls send_short; every output the player sends the song
    // to overrides it (None, WinMM, direct WinMM, KDMAPI, WinUSB, ALSA, the built-in synths, the Android route and MIDI
    // In's shared view) so the per-message path creates and destroys no strings. A class that derives
    // from one of them and overrides send_short must override this form too, or the engine's sends skip its send_short.
    virtual bool try_send_short(uint32_t packed, OutputStatus& failure)
    {
        OutputStatus status = send_short(packed);
        if (status.ok()) return true;
        failure = std::move(status);
        return false;
    }
    // a provider entry point that sends one short message exactly as try_send_short would right
    // now and cannot fail (KDMAPI's SendDirectData while the stream is open, not collecting, with no SysEx buffer to
    // reclaim), or null. The engine asks once per send batch, right after begin_send_batch(), and again after any other
    // kind of send in that batch, and calls it for the batch's channel messages instead of the virtual try_send_short.
#if defined(_WIN32)
    typedef void(__stdcall* DirectShortEntry)(unsigned long message);
#else
    typedef void (*DirectShortEntry)(unsigned long message);
#endif
    virtual DirectShortEntry direct_short_entry() const { return nullptr; }
    // project decision of 12-06): the second form of the shortcut, for a provider whose entry point takes fixed arguments
    // beside the message and can answer "not now" (the direct WinMM output: the driver's modMessage(device, MODM_DATA,
    // instance, message, 0)). The engine asks once per send batch, after begin_send_batch() and direct_short_entry()
    // said null, and again after any other kind of send in that batch. For each channel message of the batch it then
    //   1. reads *stop: when (value & stopMask) != 0 the output no longer takes direct calls (a close was asked for):
    //      the message goes to try_send_short as before, which answers what it always answered;
    //   2. calls function(first, second, third, message, 0);
    //   3. on any answer other than 0 calls finish_direct_short_call(message, answer, failure), which does for that
    //      message what try_send_short does after the same answer (waiting while busy, statistics, the error status).
    // An output offers this only while every send of the batch would do exactly that and nothing else per message (no
    // per-message diagnostics switched on, nothing to reclaim), and only inside a batch, so whatever guard its batch
    // holds covers the calls. `stop` is never null in an offered call.
    struct DirectShortCall {
#if defined(_WIN32)
        typedef uint32_t(__stdcall* Function)(uint32_t first, uint32_t second, uintptr_t third, uintptr_t message, uintptr_t last);
#else
        typedef uint32_t (*Function)(uint32_t first, uint32_t second, uintptr_t third, uintptr_t message, uintptr_t last);
#endif
        Function function = nullptr;
        uint32_t first = 0;
        uint32_t second = 0;
        uintptr_t third = 0;
        const std::atomic<uint32_t>* stop = nullptr;
        uint32_t stopMask = 0;
    };
    virtual bool direct_short_call(DirectShortCall&) const { return false; }
    // The default sends the message the ordinary way (right for an output whose entry point did nothing when it
    // answered non-zero); an output whose entry point must not be called twice for one answer overrides it.
    virtual bool finish_direct_short_call(uint32_t packed, uint32_t /*answer*/, OutputStatus& failure) { return try_send_short(packed, failure); }
    // (project decision of 12-10; sendwhy-1210.md Q-B): the group hand-over. An output that answers true to takes_short_groups() gets
    // the channel messages of a send batch that are due together as an array, in one call, instead of one virtual
    // try_send_short per message; it can then take its lock or pass its gate once per group. The engine asks once per
    // send batch, after begin_send_batch() and only when neither shortcut above was offered; it hands a group over
    // before any other kind of send (a SysEx, a forced value), and never for a message that must be handled alone (a
    // paced hold, the rate gate's record, a pause because the player is behind). Default: false, so an output that
    // does not ask for groups is sent to exactly as before.
    virtual bool takes_short_groups() const { return false; }
    // Sends packed[0 .. count-1] in this order, each exactly as try_send_short(packed[i]) would (same result, same
    // counting). `processed` is 0 at the call and is raised after every message that is finished, so it is right at
    // every way out:
    //   true, processed == count: all were sent.
    //   true, processed < count: the call stopped early right after message processed-1, because that message was
    //     refused by release_blocked_sender() (take_refused_on_release() answers true for it, and the engine asks as
    //     it does after a single send), or for a reason of the output's own. The engine sends the rest again, each
    //     after its usual checks; nothing is lost or sent twice. With processed == 0 the engine sends one by one.
    //   false: message packed[processed] failed with `failure`, exactly as try_send_short's false.
    //   an exception: message packed[processed] threw.
    // The default loops over try_send_short. It cannot look at the refused mark without clearing it, so an output
    // whose take_refused_on_release() can answer true and that takes groups must override this and stop there.
    virtual bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, OutputStatus& failure)
    {
        for (uint32_t i = 0; i < count; ++i) {
            if (!try_send_short(packed[i], failure)) return false;
            processed = i + 1;
        }
        return true;
    }
    // (option 1; project decision of 12-13): an output that places each message at a time
    // stamp of its own (SVMS's native session behind KDMAPI) answers true after begin_send_batch(). The engine then offers
    // none of the shortcuts above for that batch and sends its channel messages with try_send_short_due, giving the engine
    // clock reading (QueryPerformanceCounter ticks on Windows) at which each was due; the synth then sounds it that long
    // after its due time that it would have sounded it after its arrival, so a late wake no longer delays it. Same result
    // and counting as try_send_short otherwise. Default: false, and try_send_short_due is try_send_short.
    virtual bool takes_due_times() const { return false; }
    virtual bool try_send_short_due(uint32_t packed, int64_t /*due_clock_ticks*/, OutputStatus& failure) { return try_send_short(packed, failure); }
    // v1 Send for a SysEx event: the fragment is assembled and only a complete
    // F0...F7 packet is submitted. A zero-length fragment is ignored (v1 DataLength == 0).
    virtual OutputStatus send_long(const output::SystemExclusiveEvent& fragment) = 0;
    // v1 Reset: discards queued and native work and any unfinished SysEx.
    virtual OutputStatus reset() = 0;
    // v1 Panic: CC120, CC123, CC64=0 on every channel (see panic_message).
    virtual OutputStatus panic() = 0;

    // Capability flags. SysEx is "disabled" when the selected provider cannot
    // take prepared long messages safely; send_long then fails with the same
    // text sysex_disabled_reason returns. A KDMAPI provider is optimistic
    // (true) until it has been loaded.
    virtual bool sysex_supported() const = 0;
    virtual std::string sysex_disabled_reason() const = 0;

    // v1 IMidiOutputContext.SourceFile (UTF-8), used in SysEx failure text.
    virtual void set_source_file(const std::string& path_utf8) = 0;

    // Which path this output actually uses, in one plain sentence for the status line, or empty when there is nothing to
    // say (DD-085: the direct WinMM output names its driver and whether that driver has been tested).
    virtual std::string path_description() const { return std::string(); }
    // DD-094: true once a reset or close of this output's driver did not return within its time limit; the output then
    // sends nothing more and the driver is not called again in this process. Safe to call from any thread.
    virtual bool driver_stopped_answering() const { return false; }

    // DD-110: optional. The calling thread is about to make many send_short calls in a row (a burst of events
    // that are due at once) and calls end_send_batch() right after the last one, whatever happens in between (use
    // SendBatch below). An output that guards every call against a concurrent close (the direct WinMM output) takes that
    // guard once for the whole batch instead of once per message, which is much cheaper on old processors. Same thread
    // for both calls; a batch is short (milliseconds) and never spans a wait. The default does nothing.
    virtual void begin_send_batch() {}
    virtual void end_send_batch() {}
    // inside a batch, the calling thread is about to pause (the player is behind and lets other threads run):
    // an output that collects messages within a batch hands them over now; the batch stays open. The default does nothing.
    virtual void flush_send_batch() {}

    // Stop, Pause, a seek and closing must never hang on an output that makes the sender wait (a synth whose
    // event buffer is full, "Wait so nothing is missed", with no wait limit). The engine calls release_blocked_sender()
    // from the controlling thread BEFORE it waits for the worker: a message the worker is waiting to hand over comes back
    // at once, refused and counted as "stopped while waiting", and later sends are refused too. resume_blocked_sender() is
    // called before a worker is started again (and when a Pause that kept the worker ends). Any thread; both are cheap and
    // never wait. Default: nothing (outputs that never make the sender wait).
    virtual void release_blocked_sender() {}
    virtual void resume_blocked_sender() {}
    // true when the LAST send_short / try_send_short / send_long call handed nothing over because
    // release_blocked_sender() had released the sender (the message came back refused, "stopped while waiting"); reading
    // it clears it. The engine asks right after a send, only while a Stop, Pause or seek is under way, and in its Wait
    // mode it then keeps that message as not yet sent, so a restart sends it again (nothing lost, order kept). A message
    // refused for any other reason (a Drop rule, a full buffer, a send error) never sets it. Same thread as the sends.
    // Default: false (outputs whose sends are never refused this way).
    virtual bool take_refused_on_release() { return false; }
    // (review waitrestart P3-3): the output object whose device this one really sends to. An output that only
    // passes everything on to another one (MIDI In's shared view of the song's output) returns that one; the engine then
    // knows a restart onto it continues on the same device and keeps what the device has not played yet (Wait mode).
    // Default: this object.
    virtual const MidiOutput* sends_to() const { return this; }
    // how many messages another sender has sent to the same device through the object this one shares it
    // with (MIDI In's live view, when this is the song's view of MIDI In's shared output), counted since that sharing began.
    // The engine treats a change as sends it did not make, so its next Stop or Start resets the device again (
    // skips that reset only when nothing was sent since the last one). Any thread. Default: 0 (nobody else sends).
    virtual uint64_t sends_by_others() const { return 0; }
    // "late messages isn't resetting on seek as the rest of statistics do"): the player's statistics
    // start again (a seek, "Reset statistics", a Play after a Stop): an output that keeps counts of its own (a built-in synth's late messages, sound
    // gaps, received and played) starts them from zero too, as the player's own counts do, and its highest level.
    // Any thread, safe while playing. Default: nothing to restart.
    virtual void restart_statistics() {}
    virtual void new_song_started() {}   // a song other than the last one starts on the output, which may have stayed open since
};

// Brackets a run of send_short calls (see MidiOutput::begin_send_batch). A null output pointer does nothing.
class SendBatch {
public:
    explicit SendBatch(MidiOutput* output) : output_(output) { if (output_) output_->begin_send_batch(); }
    ~SendBatch() { if (output_) output_->end_send_batch(); }
    SendBatch(const SendBatch&) = delete;
    SendBatch& operator=(const SendBatch&) = delete;
private:
    MidiOutput* output_;
};

// ---------------------------------------------------------------- shared v1 rules

// v1 KdmApiMidiOutput.PackShortMessage: data[0] | data[1] << 8 | data[2] << 16,
// reading at most three bytes; 0 for an empty message.
uint32_t pack_short_message(const uint8_t* data, size_t length);

// v1 Panic order, shared by every backend: for each channel 0..15,
// CC120 (all sound off), CC123 (all notes off), CC64 = 0 (sustain off).
struct PanicMessage {
    uint32_t packed;
    const char* name;   // v1 WinMM error wording: "CC120", "CC123", "sustain-off"
};
const int kPanicMessageCount = 48;
PanicMessage panic_message(int index);   // 0 <= index < kPanicMessageCount

// v1 MidiOutputSafety.ResetAndSilence: Reset, then Panic even if Reset failed,
// so the controller messages cannot be discarded by the reset.
OutputStatus reset_and_silence(MidiOutput* output);

} // namespace platform
} // namespace midibn
