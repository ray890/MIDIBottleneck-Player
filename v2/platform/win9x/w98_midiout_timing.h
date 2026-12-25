// (Trial 20): the Windows 98 player's MIDI Out timing log, midiout-timing.txt next to the program (or in the
// Windows temporary folder when the program's folder cannot be written). Off unless the test switch --midiout-log is given.
// Logging only: nothing about what is sent or when changes. Cost while on, per short message on the sending thread: two
// QueryPerformanceCounter reads around midiOutShortMsg, one critical section, one 16-byte record (the first 20,000 messages of a
// session are kept), and the engine's due time (one lock and a few additions per message, one per burst on the burst path).
// Nothing is written to disk while playing; the figures are written when playback stops (midiOutReset / panic / close).
#pragma once
#include <windows.h>
#include <cstdint>

namespace w98midiout {

// The output's hooks (inline, so every program that links the output but not the log still links): null = the log is off.
struct Hooks { void (*sent)(int64_t t0, int64_t t1, uint32_t packed); void (*flush)(const char* device, const char* why); };
inline Hooks g_hooks{nullptr, nullptr};
// QueryPerformanceCounter now (raw ticks; the engine's clock uses the same counter).
inline int64_t now() { LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart; }

// Installs the engine's due-time probe and the output's hooks (the log is on from here). slice_ms and yields read the
// --few-cpu-slice setting and the count of yields while behind (win32_timing.h), for the log's header line.
void enable(int (*slice_ms)(), long (*yields)());
// The output, after midiOutShortMsg returned: t0 = the clock just before the call, t1 just after; packed = the message.
void sent(int64_t t0, int64_t t1, uint32_t packed);
// The engine, right after the output returned: the clock reading at which the message just sent was due.
void due(int64_t due_ticks);
// Writes the session's figures (if any message was sent since the last write) and starts a new session.
// device = the MIDI Out device's name; why = what ended the session ("reset", "panic", "close").
void flush(const char* device, const char* why);

// three more readers for the header line ("Let other programs run" yield in ms, 0 = off or not offered; the engine's
// --engine-catchup percent and maximum ms), given by main.cpp so programs that link the log without the engine still link.
void set_header_readers(int (*yield_ms)(), int (*catchup_pct)(), int (*catchup_max_ms)());
// writes one line as it is (the MIDI Out device list, the --midiout-match choice or why the run was skipped) to
// midiout-timing.txt; the first write of the run starts the file. Works with or without --midiout-log.
void note(const char* line);

} // namespace w98midiout
