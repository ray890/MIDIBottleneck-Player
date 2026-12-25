// (review P3-6): the integrated synth outputs collect the player's send group and hand it to the event buffer
// in groups (synth_midi_output.cpp, Windows and Linux copies). Checked here without any sound output: the order, where a group is
// handed over, that nothing is lost, and the counters. Included by both synths_tests.cpp after CHECK / CHECK_MSG.
#pragma once
#include <cstdint>
#include <vector>

namespace group_checks {

// Records every hand-over: 'g' a group, 'o' one message by itself, 'p' a panic marker, 'r' the queue discarded (reset).
class GroupRecorder : public midibn::synths::SynthMidiOutput {
public:
    struct Call { char kind; std::vector<uint32_t> msgs; };
    const char* backend_name() const override { return "group recorder"; }
    midibn::platform::OutputStatus open(uint32_t) override { open_ = true; return midibn::platform::OutputStatus::success(); }
    midibn::platform::OutputStatus close() override { open_ = false; return midibn::platform::OutputStatus::success(); }
    bool is_open() const override { return open_; }
    std::string display_name() const override { return "group recorder"; }
    midibn::synths::SynthTextStats statistics() const override { return midibn::synths::SynthTextStats(); }
    void save_settings(midibn::synths::IniFile&) const override {}
    void load_settings(const midibn::synths::IniFile&) override {}
    bool ready = true;        // group_ready(): may a message wait in the group
    bool handover = true;     // group_handover_ready(): may a collected group go in one step (false: lost output, Wait chosen)
    bool released = false;    // refuse as a sender Stop/Pause released would be
    size_t group_accepts = 1000;   // how many of a group the "event buffer" takes
    bool open_ = false;
    std::vector<Call> calls;
    std::vector<uint32_t> all() const   // every message that reached the "event buffer", in order
    {
        std::vector<uint32_t> v;
        for (const Call& c : calls) if (c.kind == 'g' || c.kind == 'o') v.insert(v.end(), c.msgs.begin(), c.msgs.end());
        return v;
    }
    size_t count(char kind) const { size_t n = 0; for (const Call& c : calls) if (c.kind == kind) ++n; return n; }
protected:
    static uint32_t pack(const uint8_t* b, size_t n) { return b[0] | (n > 1 ? b[1] << 8 : 0) | (n > 2 ? b[2] << 16 : 0); }
    bool deliver(const uint8_t* b, size_t n) override
    {
        if (released) { note_refused_on_release(); return false; }
        calls.push_back(Call{ 'o', { pack(b, n) } });
        return true;
    }
    void discard_queued() override { calls.push_back(Call{ 'r', {} }); }
    bool group_ready() override { return ready; }
    bool group_handover_ready() override { return handover; }
    size_t deliver_group(const midibn::output::SynthEventBuffer::BatchMessage* msgs, size_t count) override
    {
        Call c{ 'g', {} };
        for (size_t i = 0; i < count; ++i) c.msgs.push_back(pack(msgs[i].data, msgs[i].length));
        calls.push_back(c);
        return count < group_accepts ? count : group_accepts;
    }
    bool deliver_panic() override { calls.push_back(Call{ 'p', {} }); return true; }
};

inline uint32_t note(int i) { return 0x90u | (static_cast<uint32_t>(i & 0x7F) << 8) | (100u << 16); }

inline void run()
{
    {   // collected, handed over at the end of the send group, in order, counted then
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        for (int i = 0; i < 3; ++i) r.send_short(note(i));
        CHECK(r.calls.empty());
        CHECK(r.messages_in() == 0);
        r.end_send_batch();
        CHECK(r.calls.size() == 1 && r.calls[0].kind == 'g' && r.calls[0].msgs.size() == 3);
        CHECK(r.all() == (std::vector<uint32_t>{ note(0), note(1), note(2) }));
        CHECK(r.messages_in() == 3 && r.messages_dropped() == 0);
        r.send_short(note(9));   // outside a send group: one by one, at once
        CHECK(r.calls.size() == 2 && r.calls[1].kind == 'o');
    }
    {   // at most 64 per group
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        std::vector<uint32_t> sent;
        for (int i = 0; i < 130; ++i) { sent.push_back(note(i)); r.send_short(note(i)); }
        CHECK(r.calls.size() == 2 && r.calls[0].msgs.size() == 64 && r.calls[1].msgs.size() == 64);
        r.end_send_batch();
        CHECK(r.calls.size() == 3 && r.calls[2].msgs.size() == 2);
        CHECK(r.all() == sent);
        CHECK(r.messages_in() == 130);
    }
    {   // a message that may not wait first hands over what was collected; the player's pause hands over and keeps the group open
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        r.send_short(note(1)); r.send_short(note(2));
        r.ready = false;
        r.send_short(note(3));
        CHECK(r.calls.size() == 2 && r.calls[0].kind == 'g' && r.calls[1].kind == 'o');
        r.ready = true;
        r.send_short(note(4)); r.send_short(note(5));
        r.flush_send_batch();
        CHECK(r.calls.size() == 3 && r.calls[2].kind == 'g' && r.calls[2].msgs.size() == 2);
        r.send_short(note(6));
        CHECK(r.calls.size() == 3);   // still collecting after the pause
        r.end_send_batch();
        CHECK(r.all() == (std::vector<uint32_t>{ note(1), note(2), note(3), note(4), note(5), note(6) }));
        CHECK(r.messages_in() == 6);
    }
    {   // panic and reset come after the collected messages
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        r.send_short(note(1));
        r.panic();
        r.send_short(note(2));
        r.reset();
        r.end_send_batch();
        CHECK(r.calls.size() == 4 && r.calls[0].kind == 'g' && r.calls[1].kind == 'p' && r.calls[2].kind == 'g' && r.calls[3].kind == 'r');
    }
    {   // refused messages of a group are counted as dropped, each once
        GroupRecorder r; r.open(0); r.group_accepts = 1;
        r.begin_send_batch();
        for (int i = 0; i < 3; ++i) r.send_short(note(i));
        r.end_send_batch();
        CHECK(r.messages_in() == 3 && r.messages_dropped() == 2);
    }
    {   // the sound output was lost or Wait was chosen while collecting: one by one, as if never collected
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        for (int i = 0; i < 3; ++i) r.send_short(note(i));
        r.handover = false;
        r.end_send_batch();
        CHECK(r.calls.size() == 3 && r.count('o') == 3);
        CHECK(r.all() == (std::vector<uint32_t>{ note(0), note(1), note(2) }));
        CHECK(r.messages_in() == 3);
    }
    {   // ... and Stop or Pause released the wait meanwhile: kept, then sent before the player's next message, nothing lost
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        for (int i = 0; i < 3; ++i) r.send_short(note(i));
        r.handover = false; r.ready = false; r.released = true;
        r.end_send_batch();
        CHECK(r.calls.empty() && r.messages_in() == 0);
        CHECK(!r.take_refused_on_release());   // the end of the group refuses nothing the player sent last
        r.begin_send_batch();
        r.send_short(note(7));                 // still released: refused, so the player sends it again
        CHECK(r.take_refused_on_release());
        r.panic();                             // Stop all sound while paused: the kept messages stay kept
        r.end_send_batch();
        CHECK(r.count('o') == 0 && r.count('p') == 1);
        r.released = false;                    // the Pause ended
        r.begin_send_batch();
        r.send_short(note(7));
        r.end_send_batch();
        CHECK(!r.take_refused_on_release());
        CHECK(r.all() == (std::vector<uint32_t>{ note(0), note(1), note(2), note(7) }));
        CHECK(r.messages_in() == 4 + static_cast<uint64_t>(midibn::platform::kPanicMessageCount) && r.messages_dropped() == 0);
    }
    {   // ... and a Stop or jump (reset) drops the kept messages with the queue
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        r.send_short(note(1));
        r.handover = false; r.released = true;
        r.end_send_batch();
        r.reset();
        r.released = false; r.handover = true;
        r.send_short(note(2));
        CHECK(r.calls.size() == 2 && r.calls[0].kind == 'r' && r.calls[1].msgs == std::vector<uint32_t>{ note(2) });
        CHECK(r.messages_in() == 1);
    }
    {   // a closed output takes and counts nothing (as one by one)
        GroupRecorder r; r.open(0);
        r.begin_send_batch();
        r.send_short(note(1));
        r.close();
        r.end_send_batch();
        CHECK(r.calls.empty() && r.messages_in() == 0 && r.messages_dropped() == 0);
    }
}

}   // namespace group_checks
