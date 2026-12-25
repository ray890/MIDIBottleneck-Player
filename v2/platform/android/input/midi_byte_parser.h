// MIDI In on Android (DD-234): turns the raw MIDI bytes android.media.midi delivers (MidiReceiver.onSend: any
// number of messages, running status, real-time bytes between data bytes, a System Exclusive message in several pieces)
// into the short messages and SysEx pieces of platform::MidiInputSink. Plain C++ with no Android or JNI use, so the same
// parser is tested on Windows and Linux (tests/live_input_tests.cpp). One parser per opened input; not thread safe (one
// delivery thread per device).
#pragma once

#include "midibn/midi_input.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace midibn {
namespace android {

class MidiByteParser {
public:
    // A SysEx message longer than this is handed on in pieces (the session assembles them up to 1 MiB).
    static constexpr size_t kPieceBytes = 4096;

    MidiByteParser(platform::MidiInputSink* sink, int source) : sink_(sink), source_(source) {}

    void feed(const uint8_t* bytes, size_t count)
    {
        for (size_t i = 0; i < count; ++i) byte(bytes[i]);
    }

private:
    void byte(uint8_t b)
    {
        if (b >= 0xF8) { emit(b, 0, 0); return; }   // real-time: may appear anywhere, changes nothing else
        if (b == 0xF0) { sysex_.assign(1, 0xF0); inSysex_ = true; need_ = 0; return; }
        if (b == 0xF7) {
            if (inSysex_) { sysex_.push_back(0xF7); flush(); }
            inSysex_ = false;
            return;
        }
        if (b & 0x80) {   // a status byte
            if (inSysex_) { inSysex_ = false; sysex_.clear(); }   // a status inside SysEx ends it without an F7: dropped
            if (b < 0xF0) { running_ = b; status_ = b; need_ = (b >= 0xC0 && b < 0xE0) ? 1 : 2; have_ = 0; return; }
            running_ = 0;
            if (b == 0xF1 || b == 0xF3) { status_ = b; need_ = 1; have_ = 0; return; }
            if (b == 0xF2) { status_ = b; need_ = 2; have_ = 0; return; }
            if (b == 0xF6) { emit(b, 0, 0); need_ = 0; return; }
            need_ = 0;   // F4, F5: undefined, ignored
            return;
        }
        if (inSysex_) {
            sysex_.push_back(b);
            if (sysex_.size() >= kPieceBytes) flush();
            return;
        }
        if (need_ == 0) {
            if (running_ == 0) return;   // a data byte with no status: ignored
            status_ = running_; need_ = (status_ >= 0xC0 && status_ < 0xE0) ? 1 : 2; have_ = 0;   // running status
        }
        data_[have_++] = b;
        if (have_ >= need_) {
            emit(status_, data_[0], need_ > 1 ? data_[1] : 0);
            have_ = 0;
            need_ = 0;   // the next data byte starts a new message through running status (if any)
        }
    }
    void emit(uint8_t status, uint8_t d1, uint8_t d2)
    {
        sink_->on_short_message(source_, status | (uint32_t(d1) << 8) | (uint32_t(d2) << 16));
    }
    void flush()
    {
        if (!sysex_.empty()) sink_->on_long_data(source_, sysex_.data(), sysex_.size());
        sysex_.clear();
    }

    platform::MidiInputSink* sink_;
    int source_;
    uint8_t running_ = 0, status_ = 0;
    size_t need_ = 0, have_ = 0;
    uint8_t data_[2] = { 0, 0 };
    bool inSysex_ = false;
    std::vector<uint8_t> sysex_;
};

} // namespace android
} // namespace midibn
