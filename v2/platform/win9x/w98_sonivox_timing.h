// Windows 98 build only (trial 8): the built-in synth's timing log, sonivox-timing.txt next to the program (or in the
// Windows temporary folder when the program's folder cannot be written, such as on a CD).
#pragma once
#include <cstdint>

namespace w98timing {

// Before the sound output starts (no render callback running): writes a header with the clock in use.
// burst_mapping = sonivox.burst_mapping. keep_block = "Keep each audio block on time" (1 on, 0 off).
// the same log for the FM test program's "Built-in synth (FM)": synth = the name in the header, file = the file name next
// to the program, sample_rate = the synth's rate, extra = one more header line (for example the voice limit) or nullptr.
// The defaults give Sonivox's log exactly as before. Every log now ends with a summary line (see close_session).
void open_session(int delay_ms, int ahead_ms, int burst_mapping = 0, int keep_block = -1, const char* synth = "Sonivox",
                  const char* file = "sonivox-timing.txt", int sample_rate = 22050, const char* extra = nullptr);
// The clock the log's times use (microseconds), for callers that have no clock of their own.
uint64_t clock_us();
// Render thread, after each audio callback. t0_us/spent_us on steady_clock; the note figures since the last call.
void on_callback(uint64_t t0_us, uint64_t spent_us, uint32_t frames, uint32_t notes, uint32_t late,
                 int64_t err_min_us, int64_t err_max_us, int64_t err_sum_us, int64_t offset_us, int64_t delay_us,
                 uint64_t held_back_total = 0,    // the synth's running count of blocks that held messages back
                 uint64_t device_gaps_total = UINT64_MAX);   // the sound device's running count of wake-ups at which it
                                                             // had run dry (WaveOutSink::underruns); UINT64_MAX = not known
// render thread, once per block of sound: the messages handed to the synth for that block (0 too). Feeds the
// log's BATCHING line. Only for the log; nothing about the sound changes.
void block_messages(uint32_t messages);
// the test-only "evenly later" catch-up (midibn/overload_smooth.h), for the log's WOBBLE line: its settings and figures
// at the stop (call before close_session; pct 0 = off).
void smooth_lag_report(int pct, int max_ms, uint64_t raised, int64_t peak_us);
// (Trial 19, Wait against Drop): render thread, once per note-on the synth plays: when it sounds (the start of its block)
// and its place (where it should sound), both in microseconds on the caller's own clock, and its key. The first 20,000 notes of a
// session are kept; close_session writes them after the SUMMARY line ("N sounded place key", microseconds after the first note
// sounded) with a SMOOTHNESS line. Only for the log; nothing about the sound changes.
void note_on(int64_t sounded_us, int64_t place_us, uint8_t key);
// After the sound output stopped.
// what ended the run; written as the log's last "END:" line.
void set_end_reason(const char* reason);
void close_session();

} // namespace w98timing
