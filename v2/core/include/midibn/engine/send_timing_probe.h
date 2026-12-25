// (Trial 20): a test-only probe for the Windows 98 MIDI Out timing log (midiout-timing.txt).
// When a probe is installed (only the 98 player's --midiout-log switch does that), the engine calls it on the sending thread right
// after each scheduled message was handed to the output, with the clock reading (the engine clock's ticks, QueryPerformanceCounter
// on Windows) at which that message was due: the moment the transport reached the message's place. The log pairs it with the time
// the output measured around its own send. Not installed (the default): one relaxed atomic load per send, nothing else.
#pragma once
#include <atomic>
#include <cstdint>

namespace midibn { namespace engine {

using SendDueProbe = void (*)(int64_t due_clock_ticks);
inline std::atomic<SendDueProbe> g_send_due_probe{nullptr};

}} // namespace midibn::engine
