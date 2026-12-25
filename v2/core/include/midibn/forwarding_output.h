// (review fable-wait F1): an output that passes every call on to another one, chosen by the derived class (target()).
// The Windows and Linux windows' "selected device" outputs both derive from it, so neither can forget a call again: the Linux one
// used to leave out release_blocked_sender / resume_blocked_sender / take_refused_on_release, so Stop, Pause and a seek could not
// free a player waiting for the built-in synth's event buffer in Wait mode (a 2-second hang and a "did not return" error).
// Header only; no state. target() may be null (nothing selected and no fallback): every call is then a harmless no-op.
#pragma once

#include "midibn/midi_output.h"

#include <string>
#include <vector>

namespace midibn {
namespace platform {

class ForwardingOutput : public MidiOutput {
public:
    const char* backend_name() const override { return target() ? target()->backend_name() : "None"; }
    OutputStatus close() override { return target() ? target()->close() : OutputStatus::success(); }
    bool is_open() const override { return target() && target()->is_open(); }
    OutputStatus send_short(uint32_t p) override { return target() ? target()->send_short(p) : not_open(); }
    bool try_send_short(uint32_t p, OutputStatus& f) override
    {
        if (target()) return target()->try_send_short(p, f);
        f = not_open();
        return false;
    }
    // the target's group hand-over, passed on as it is (the refused mark is the target's too).
    bool takes_short_groups() const override { return target() && target()->takes_short_groups(); }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, OutputStatus& f) override
    {
        if (target()) return target()->try_send_short_group(packed, count, processed, f);
        f = not_open();
        return false;
    }
    OutputStatus send_long(const output::SystemExclusiveEvent& e) override { return target() ? target()->send_long(e) : not_open(); }
    OutputStatus reset() override { return target() ? target()->reset() : OutputStatus::success(); }
    OutputStatus panic() override { return target() ? target()->panic() : OutputStatus::success(); }
    bool sysex_supported() const override { return target() && target()->sysex_supported(); }
    std::string sysex_disabled_reason() const override { return target() ? target()->sysex_disabled_reason() : std::string(); }
    std::string path_description() const override { return target() ? target()->path_description() : std::string(); }
    bool driver_stopped_answering() const override { return target() && target()->driver_stopped_answering(); }
    void begin_send_batch() override { if (target()) target()->begin_send_batch(); }
    void end_send_batch() override { if (target()) target()->end_send_batch(); }
    void flush_send_batch() override { if (target()) target()->flush_send_batch(); }
    // the call form of the selected output is passed on too (the Windows player's standard WinMM output
    // sits behind this class; without these two its call form would never reach the engine). An answer other than 0
    // goes back to the same output, which must not send that message a second time. direct_short_entry() is not
    // passed on: no output behind this class offers it.
    bool direct_short_call(DirectShortCall& call) const override { return target() && target()->direct_short_call(call); }
    bool finish_direct_short_call(uint32_t packed, uint32_t answer, OutputStatus& failure) override
    {
        if (target()) return target()->finish_direct_short_call(packed, answer, failure);
        failure = not_open();
        return false;
    }
    // Stop, Pause and a seek must not wait for a sender held by the selected output: an integrated synth's event buffer
    // in Wait mode, or a USB write. and the engine must learn that the last send was refused by that release.
    void release_blocked_sender() override { if (target()) target()->release_blocked_sender(); }
    void resume_blocked_sender() override { if (target()) target()->resume_blocked_sender(); }
    bool take_refused_on_release() override { return target() && target()->take_refused_on_release(); }
    // a seek and "Reset statistics" start the selected output's own counts again: without this line
    // the built-in synths' late messages and sound gaps kept counting on over a seek.
    void restart_statistics() override { if (target()) target()->restart_statistics(); }
    // and a new song reaches it (the earlier change's level meter starts again); without this line the FM output was never told.
    void new_song_started() override { if (target()) target()->new_song_started(); }
    // enumerate(), open() and set_source_file() stay with the derived class (they decide what is selected).
    // sends_to() is deliberately not forwarded: this object stays the one output the controller knows, whatever is selected.

protected:
    virtual MidiOutput* target() const = 0;

private:
    static OutputStatus not_open() { return OutputStatus::failure(OutputErrorKind::InvalidOperation, "No MIDI output is open."); }
};

} // namespace platform
} // namespace midibn
