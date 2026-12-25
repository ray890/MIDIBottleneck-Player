// Common part of the integrated synth outputs (Sonivox, BASSMIDI): the player's MidiOutput contract on top of one
// function, deliver(bytes), which queues whole MIDI messages for the synth's audio thread. Neutral: no Sonivox, no BASS here,
// so either synth module can be built without the other.
#pragma once
#include "midibn/midi_output.h"
#include "midibn/sysex_assembler.h"
#include "midibn/synth_event_stage.h"   // ShortMessageGroup

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace synths {

// A tiny key=value settings file (UTF-8, one pair per line), read and written whole.
class IniFile {
public:
    bool load(const std::wstring& path);                 // missing file = empty, false
    // atomic (temp file + replace); false on failure. flush: on the disk before it returns, so a power cut leaves the old or the new file
    bool save(const std::wstring& path, bool flush = true) const;
    // false while the mouse button is down: a dragged slider saves at every step, and on a slow disk each flush would hold
    // the drag up. Its last save comes after the button is up, and flushes.
    static bool flush_now();
    std::string get(const std::string& key, const std::string& def = std::string()) const;
    int get_int(const std::string& key, int def, int lo, int hi) const;
    void set(const std::string& key, const std::string& value);
    void set_int(const std::string& key, int value) { set(key, std::to_string(value)); }
    void erase_prefix(const std::string& prefix);
    bool has(const std::string& key) const;
    const std::vector<std::pair<std::string, std::string>>& items() const { return items_; }   // for SynthSettingsKeeper
    void set_header(const std::string& line) { header_ = line; }   // the file's first line (a comment naming the program that writes it)
private:
    std::vector<std::pair<std::string, std::string>> items_;
    bool unread_ = false;   // load() found a file it could not read; save() then leaves it alone
    std::string header_ = "# MIDIBottleneck Player: built-in synth settings";
};

// The statistics the window shows, as ready text (the window only displays them).
struct SynthTextStats {
    std::vector<std::string> lines;
};

class SynthMidiOutput : public platform::MidiOutput {
public:
    // MidiOutput: everything except open/close/is_open/backend_name.
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return std::vector<platform::OutputDeviceInfo>(); }
    platform::OutputStatus send_short(uint32_t packed) override;
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override;   // no status object on success
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override;
    platform::OutputStatus reset() override;
    platform::OutputStatus panic() override;
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string&) override {}
    // the last send was refused because Stop/Pause released the waiting sender (see MidiOutput).
    // (project decision of 12-10): the player's send groups arrive as arrays: the restart guard and the "may it wait in the group" question are
    // passed once per array instead of once per message; each message is then collected, delivered, counted and refused exactly as
    // try_send_short does it (Wait mode included: one by one through deliver(), and the call stops at a message Stop released).
    bool takes_short_groups() const override { return true; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override;
    bool take_refused_on_release() override { const bool r = refused_on_release_; refused_on_release_ = false; return r; }
    // inside the player's send group (DD-110) short messages are collected and handed to the event
    // buffer in groups of up to 64 (one clock reading, one lock, one wake-up per group); see try_send_short for what is never
    // collected. The group is handed over when it is full, at the end of the send group, and before any other kind of call.
    void begin_send_batch() override { in_group_ = true; }
    void end_send_batch() override { in_group_ = false; SendScope s(*this); if (s.inside()) flush_group(false); }
    // (review P2-1): the player is about to pause (it is behind): the collected messages go first.
    void flush_send_batch() override { SendScope s(*this); if (s.inside()) flush_group(false); }
    // (thread-safety review): runs `restart` (the synth's close() and open(), on the window's thread) while no send is
    // inside this output, so the sending thread never writes into a ring, an event buffer or a split-message state that open()
    // empties. A waiting sender is released (Stop's way: the player sends that message again); sends that arrive meanwhile are
    // counted as received and dropped and succeed, so playback goes on (the restart stops the notes anyway). Returns restart().
    bool restart_without_senders(const std::function<bool()>& restart);

    // Synth side.
    virtual std::string display_name() const = 0;              // "Built-in synth (Sonivox)"
    virtual SynthTextStats statistics() const = 0;             // any thread
    virtual void save_settings(IniFile& ini) const = 0;
    virtual void load_settings(const IniFile& ini) = 0;
    // Called (any thread) after a setting changed through the dialog, so the owner can save the file.
    void set_change_callback(std::function<void()> cb) { on_change_ = std::move(cb); }

    // the player's "Reset statistics" also starts this synth's counters again from zero.
    virtual void reset_counters() { in_.store(0); dropped_.store(0); }
    // a seek starts the counts again (MidiOutput::restart_statistics); each synth clears its own, never the level peak.
    void restart_statistics() override { in_.store(0); dropped_.store(0); }
    uint64_t messages_in() const { return in_.load(); }
    uint64_t messages_dropped() const { return dropped_.load(); }

protected:
    // Queues one complete MIDI message. False = it could not be queued (counted by the caller as dropped).
    virtual bool deliver(const uint8_t* bytes, size_t length) = 0;
    virtual void discard_queued() = 0;
    // true = this short message may wait in the group (the synth decides: never live input, never while the
    // sound output is lost, never in Wait mode, where a message Stop released must go back to the player one by one).
    virtual bool group_ready() { return false; }
    // (review P3-1, P3-2): true = a collected group may go to the event buffer in one step now. False (the
    // synth is not ready, its sound output was lost or Wait was chosen since the messages were collected): they go one by one
    // through deliver(), exactly as if they had never been collected ("no sound output", Wait and its release by Stop included).
    virtual bool group_handover_ready() { return group_ready(); }
    // Hands a collected group to the event buffer in one step; returns how many were accepted (the rest are counted as dropped).
    virtual size_t deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count)
    {
        size_t accepted = 0;
        for (size_t i = 0; i < count; ++i) if (deliver(msgs[i].data, msgs[i].length)) ++accepted;
        return accepted;
    }
    // retry_held false: a group Stop or Pause released (see group_held_) is kept for the next message rather than tried again.
    void flush_group(bool retry_held = true);
    bool send_short_inside(uint32_t packed, platform::OutputStatus& failure);   // try_send_short's work inside its SendScope
    bool hold_if_group_held();
    // all notes off as one step that never waits and is never dropped (the event buffer's panic marker).
    // False = not offered; panic() then delivers the messages one by one.
    virtual bool deliver_panic() { return false; }
    // deliver() calls this when its message was refused because the waiting sender was released (the
    // event buffer's "stopped while waiting"), not for a Drop. Sending thread only, like deliver().
    void note_refused_on_release() { refused_on_release_ = true; }

    void changed() { if (on_change_) on_change_(); }
    // Written only by the sending thread (a relaxed load and store, not a locked add: the send call is the hot path);
    // reset_counters() from another thread is a plain store, so a reset that lands exactly between the sender's load and
    // store can be undone once (the shown count is then the old one plus one), which is accepted.
    static void bump(std::atomic<uint64_t>& c, uint64_t n = 1) { c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
    std::atomic<uint64_t> in_{0}, dropped_{0};
    bool refused_on_release_ = false;   // sending thread only: cleared at the start of every send
    bool in_group_ = false;             // sending thread only
    // (review P3-1): Wait was chosen while messages were collected and Stop or Pause released the wait while
    // they were handed over one by one: the rest stay here (the player has already counted them as sent). They go before the next
    // message the player sends (after a Pause), which waits for them; a reset (Stop, a jump) drops them with everything queued.
    bool group_held_ = false;
    output::ShortMessageGroup group_;
    output::SystemExclusiveAssembler assembler_;
    std::function<void()> on_change_;
    // the sends inside the output now, and whether restart_without_senders is waiting or restarting.
    std::atomic<int> senders_{0};
    std::atomic<bool> restarting_{false};
    struct SendScope {   // one per public send call (sending thread); inside() false = the synth restarts right now
        explicit SendScope(SynthMidiOutput& o) : o_(o), inside_(true)
        {
            o_.senders_.fetch_add(1);
            if (o_.restarting_.load()) { o_.senders_.fetch_sub(1); inside_ = false; }
        }
        ~SendScope() { if (inside_) o_.senders_.fetch_sub(1); }
        bool inside() const { return inside_; }
        SendScope(const SendScope&) = delete;
        SendScope& operator=(const SendScope&) = delete;
        SynthMidiOutput& o_;
        bool inside_;
    };
};

// Text helpers used by both statistics blocks.
std::string format_ms(double ms);
std::string format_count(uint64_t n);

} // namespace synths
} // namespace midibn
