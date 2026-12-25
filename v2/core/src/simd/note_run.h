// Vector fast paths for runs of note events (project decision of 12-05).
//
// A "note run" is a stretch of consecutive events that each are: a delta time of 1 to 4 bytes (the 4th byte below
// 0x80), then a note-off or note-on (status 8n or 9n), written out or by running status, with two data bytes below
// 0x80. These make up nearly all of a dense ("black") MIDI file. The kernels walk such a run with a 32-byte AVX2
// load per block and the block's high-bit mask, so delta lengths, status presence and data-byte checks become bit
// operations instead of one branch per byte. They stop, without consuming it, before the first event that is not of
// that form, before an event that would end less than 32 bytes before the end of the given bytes, and after
// `max_events` events; the caller then reads on with its usual (scalar) code, which stays the reference.
//
// Only in the 64-bit Windows and Linux x86 builds (MIDIBN_VECTOR_PATHS=1, set by CMake); the 32-bit, XP, Win9x and
// ARM builds contain none of this. The kernels are chosen once, at the first use, by CPUID (AVX2 and the operating
// system's YMM state); the environment variable MIDIBN_SCALAR=1 (or set_vector_paths(false), for tests) forces the
// scalar path for A/B comparisons.
#pragma once

#include <cstddef>
#include <cstdint>

namespace midibn::simd {

// The inspection's totals for a run (lean_scan_track's l.events / l.track_events, l.note_ons, l.lanes).
struct NoteScanTotals {
    int64_t events = 0;
    int64_t note_ons = 0;
    int64_t lanes = 0;
};

// Walks a note run from `p` (`size` bytes available). `running`: the running status, in and out (left unchanged when
// nothing is consumed). A note-on with velocity above 0 counts in `note_ons`; the first one per channel sets
// lanes[channel], adds 1 to note_lanes[channel] and to `lanes`. Returns the bytes consumed; totals.events grows by
// the events walked.
using NoteScanFn = size_t (*)(const uint8_t* p, size_t size, uint8_t& running, int64_t max_events,
    NoteScanTotals& totals, uint8_t* lanes, int64_t* note_lanes);

// One decoded event of a run: its delta time and its message (status | data1 << 8 | data2 << 16).
struct NoteRunEvent {
    uint32_t delta;
    uint32_t packed;
};

// Decodes a note run from `p` into `out` (room for `max_events`); returns the bytes consumed, `produced` the events.
using NoteParseFn = size_t (*)(const uint8_t* p, size_t size, uint8_t& running, size_t max_events,
    NoteRunEvent* out, size_t& produced);

struct Kernels {
    NoteScanFn scan = nullptr;    // null: the scalar path only
    NoteParseFn parse = nullptr;
    const char* name = "scalar";
};

// The kernels in use (chosen once; null pointers on processors without AVX2 or with MIDIBN_SCALAR=1).
const Kernels& kernels();
// The selection rule on given CPUID values (leaf 0 EAX, leaf 1 ECX, leaf 7 EBX), for tests: false below leaf 7, without
// OSXSAVE and AVX (leaf 1 ECX bits 27, 28), when read_xcr0() lacks bits 1 and 2, or without AVX2 (EBX bit 5);
// read_xcr0 is not called before OSXSAVE and AVX are seen.
bool avx2_from_cpu_bits(uint32_t max_leaf, uint32_t ecx1, uint32_t ebx7, uint64_t (*read_xcr0)());
// True when this processor and system can run the AVX2 kernels (regardless of forcing).
bool avx2_supported();
// Tests and A/B tools: on (the processor permitting) or off. Not to be called while a load runs.
void set_vector_paths(bool on);

// The AVX2 kernels themselves (note_run_avx2.cpp, compiled with /arch:AVX2 or -mavx2). Call only when
// avx2_supported(); the self-test compares them with its own scalar reference.
size_t scan_note_run_avx2(const uint8_t* p, size_t size, uint8_t& running, int64_t max_events,
    NoteScanTotals& totals, uint8_t* lanes, int64_t* note_lanes);
size_t parse_note_run_avx2(const uint8_t* p, size_t size, uint8_t& running, size_t max_events,
    NoteRunEvent* out, size_t& produced);

} // namespace midibn::simd
