// Canonical load trace (v2/harness/TRACE_FORMAT.md, version 1).
#pragma once

#include "midibn/platform.h"

#include <string>

namespace midibn {

// Produces the full trace text for one input. `producer` and `input_name`
// appear only in ignored comment lines.
std::string write_load_trace(platform::ByteSource& source, const std::string& input_name,
    bool summary, const std::string& producer);

// Load-flow trace ("kind flow"): progress sequences, large-file decisions and
// scripted cancellation outcomes of load_with_preflight for one pointer size.
std::string write_flow_trace(platform::ByteSource& source, const std::string& input_name,
    bool summary, int pointer_size, const std::string& producer);

// How the two traces above parse tracks (LoadOptions::threads, parse_threads and parse_window_bytes; default null, 0
// and 0 = one thread). For checks that the parallel parse gives the same traces as one thread (prompt 019). `threads`
// must outlive every trace written afterwards.
void set_trace_parse_options(platform::EngineServices* threads, int parse_threads, int64_t parse_window_bytes);
// And their LoadOptions::merge_wave_events (default 0): n > 0 merges every song in parallel waves of n events with the
// threads above, for checks that the parallel merge gives the same traces as one thread (prompt 019).
void set_trace_merge_wave(int64_t merge_wave_events);

// Removes comment lines (starting with '#') for parity comparison.
std::string strip_trace_comments(const std::string& trace);

} // namespace midibn
