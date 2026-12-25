// (project decision of 12-10): the XP build is compiled for plain x86 (/arch:IA32) and carries SSE2 copies of
// the hot Analysis code (the queue and gate projections, measured slower without SSE2: prompt 009, queue 1.34x, gates 1.14x).
//
// How the copies stay apart: each *_sse2.cpp here defines MIDIBN_SSE2_COPY, renames the namespace (#define midibn midibn_sse2)
// and includes the original .cpp, compiled with /arch:SSE2 and without /GL. All of our code in a copy, inline header functions
// included, so has its own names and cannot replace the IA32 code at link time; v2/tools/check-ia32-no-sse.ps1 checks the
// linked program for SSE instructions outside these files (build target ia32-sse-guard).
//
// This header names nothing of midibn, so it means the same in both kinds of file.
#pragma once
#include <cstdint>

namespace midibn_ia32_bridge {

// True when the SSE2 copies are used: the processor has SSE2 (IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE)),
// read once, and MIDIBN_NO_SSE2=1 is not in the environment. Compiled for IA32.
bool sse2_copies_enabled();
// Tests: 0 = plain x86 code, 1 = the SSE2 copies (only honoured when the processor has SSE2), -1 = back to the processor's answer.
void force_sse2_copies(int mode);
// One line on how the start choice was made (the 9x build: CPUID, Windows version, trial instruction, MIDIBN_NO_SSE2).
const char* sse2_choice_report();

// The SSE2 copy of midibn::analysis::project_configured (workload_analysis.cpp). The pointers are the midibn objects; the copy's
// types are the same declarations under another namespace name, so they have the same layout. Its ModelException comes back as
// midibn's (rethrow_model_exception), so callers catch it as before.
void project_configured_sse2(const void* song, void* result, const void* configuration, int64_t bucketMicroseconds,
    const void* control);
[[noreturn]] void rethrow_model_exception(const void* exception);

} // namespace midibn_ia32_bridge
