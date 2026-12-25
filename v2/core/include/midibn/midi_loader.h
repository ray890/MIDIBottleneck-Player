// MIDI file loading: container probe, preflight scan and memory projection,
// and the production parser (v1 MidiFileContent / MidiLargeFilePreflight /
// DirectCompactMidiParser equivalents; results and messages are v1's except where the
// improvement register, v2/docs/DIFFERENCES_FROM_V1.md, says otherwise).
#pragma once

#include "midibn/channel_index.h"
#include "midibn/event_store.h"
#include "midibn/load_progress.h"
#include "midibn/platform.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace midibn {

// A failure reported exactly as v1 reports it: the .NET exception type name
// and the user-visible message.
struct LoadError {
    std::string type;
    std::string message;
};

struct TrackMetadata {
    std::u16string name;  // UTF-16 code units, as v1 stores them
    bool name_truncated = false;
    std::u16string instrument;
    bool instrument_truncated = false;
};

struct TempoMapEntry {
    int64_t tick;
    int64_t time_us;
    int32_t microseconds_per_quarter;
    int32_t track;
    int32_t order;
};

// Harmless damage the loader repaired (DD-566). A file that the strict reading (v1's rules) refuses is read once
// more with these repairs; anything else still refuses it. All zero for a file read without repairs.
struct LoadRepairs {
    bool leading_bytes = false;        // bytes before the MIDI header skipped (for example a MacBinary header)
    int64_t unknown_chunks = 0;        // chunks that are not tracks, skipped
    int64_t missing_tracks = 0;        // the header names more tracks than the file holds
    int64_t tracks_cut_short = 0;      // a track's data ends early (an incomplete last event dropped)
    int64_t lengths_corrected = 0;     // a track's stated length is wrong (it ends at its end marker or the next track)
    int64_t loose_track_ends = 0;      // a few stray bytes (or a lone delta time) after a track's end, ignored
    int64_t values_limited = 0;        // data values above 127 read as 127
    int64_t messages_dropped = 0;      // a channel message cut short by a status byte, dropped
    int64_t spare_bytes = 0;           // bytes a copy made as text had added to the file, left out
    int64_t track_names_corrected = 0; // "MTrk" with one damaged letter, read as a track
    int64_t tracks_cut_at_damage = 0;  // a track read up to its first damaged byte (the rest of its stated length skipped)
    int64_t lost_bytes = 0;            // bytes a copy had taken out of the header or a track's length, put back
    bool header_corrected = false;     // one wrong byte in the header's format number
    bool any() const
    {
        return leading_bytes || unknown_chunks != 0 || missing_tracks != 0 || tracks_cut_short != 0 ||
            lengths_corrected != 0 || loose_track_ends != 0 || values_limited != 0 || messages_dropped != 0 ||
            tracks_cut_at_damage != 0 || spare_bytes != 0 || track_names_corrected != 0 ||
            lost_bytes != 0 || header_corrected;
    }
};

// one song of a format 2 file (every track of such a file is a song of its own).
struct SequenceInfo {
    std::u16string name;   // its track name; empty when it has none
    int64_t notes = 0;
};

struct Song {
    int64_t file_size = 0;
    int format = 0;
    int track_count = 0;
    int division = 0;
    int64_t note_count = 0;
    int64_t running_status_repairs = 0;
    LoadRepairs repairs;               // DD-566
    int64_t duration_us = 0;
    std::vector<TrackMetadata> tracks;
    EventStore store;
    SourceValueIndex source_index;  // built in the merge pass, as in v1
    ChaseIndex chase_index;
    std::vector<TempoMapEntry> tempo_map;  // filled only when requested
    // a 32-bit player that ran out of memory loaded only the song's first part.
    // Every track was read up to cut_tick (ticks are shared by all tracks, so this is one time for the whole song);
    // notes still sounding there end at cut_tick, so duration_us is the loaded part's length. Not partial: both 0.
    bool partial = false;
    int64_t cut_tick = 0;
    int64_t full_duration_us = 0;   // the whole song's length (partial only)
    // a format 2 file with more than one song that holds notes: those songs in file order, and the index of
    // the one loaded here. Only that one is in this Song (one track, its own tempos). Every other file: empty and -1.
    std::vector<SequenceInfo> sequences;
    int sequence_index = -1;
};

struct MergeStatistics;
struct SplitStatistics;

struct LoadOptions {
    bool collect_tempo_map = false;
    LoadMonitor* monitor = nullptr;  // progress and cancellation; may be null
    // Parallel track parsing (prompt 019). The loaded song, the progress reports, the cancellation checks and the
    // errors are the same with any setting; only the speed differs. The helper threads come from the platform layer
    // (ARCHITECTURE.md §8): `threads` starts them (start_thread) and says how many processors this program may use
    // (usable_processors, the count behind the few-processor setting). Null: every track is parsed on the calling
    // thread. It must outlive the call; every helper has finished when load_song returns.
    platform::EngineServices* threads = nullptr;
    // 0 = automatic (one helper thread per usable processor, at most 8; none when only one is usable); 1 = parse every
    // track on the calling thread; n > 1 = n helper threads (tests and measurements). Needs `threads`.
    int parse_threads = 0;
    // Most raw track bytes read ahead for the helper threads at once; tracks longer than a quarter of it are parsed
    // on the calling thread straight from the file. 0 = automatic (256 MiB with 64-bit pointers, 64 MiB with 32-bit).
    int64_t parse_window_bytes = 0;
    // Parallel merge (prompt 019): with helper threads (as for parsing: `threads` and parse_threads), big songs are
    // merged in waves of about this many events, each wave split by tick among the threads. 0 = automatic: for
    // every song (DD-567; no minimum size), waves of a 128th of the song, but at least 16,384 events and 8 for each track; n > 0 = waves of n events (tests);
    // -1 (or any other negative value) = always the one-thread merge (tests and measurements).
    int64_t merge_wave_events = 0;
    // Tests and measurements: when set, filled with how the parallel merge went (MergeStatistics).
    MergeStatistics* merge_statistics = nullptr;
    // Tests and measurements: when set, counts how long tracks were parsed in parts on helpers (SplitStatistics).
    SplitStatistics* split_statistics = nullptr;
    // Tests only: in every wave of the parallel merge, the range with this number fails after its first event as if
    // out of memory (the wave is then finished on the loading thread from that range on). -1 = never.
    int merge_fault_range = -1;
    // events at this tick and later are not loaded; notes still sounding there end at it (Song::partial
    // is set when any track reaches it). INT64_MAX: the whole song.
    int64_t cut_tick = INT64_MAX;
    // which song of a format 2 file to load, an index into Song::sequences; -1 or an index the file does not
    // have: the first song that holds notes. Ignored for every other file.
    int sequence = -1;
};

// How the parallel merge went (LoadOptions::merge_statistics; the song is the same either way).
struct MergeStatistics {
    int workers = 0;                 // threads that merged, the loading thread included (0: the one-thread merge)
    int64_t waves = 0;               // waves merged entirely by the threads
    int64_t refined_waves = 0;       // waves whose range ends were found exactly (ticks holding very many events, or
                                     // where the estimate from a sample of the events was far off)
    int64_t partly_redone_waves = 0; // waves kept up to a failed range, the rest merged on the loading thread
    int64_t redone_waves = 0;        // waves merged entirely on the loading thread (first range failed, or too big)
    int64_t long_events = 0;         // long events (SysEx of 4 bytes or more) merged by the threads
    int64_t released_segments = 0;   // unused record segments of 28 KB freed at the end
};

// How long tracks were split (LoadOptions::split_statistics; the song is the same either way). Added to, not reset.
struct SplitStatistics {
    int64_t tracks = 0;        // tracks parsed in parts on helper threads
    int64_t parts = 0;         // parts parsed by helpers and joined
    int64_t rest_here = 0;     // tracks whose rest was parsed on the loading thread (damage, giant event, out of memory)
};

// Returns false and fills `error` on failure (cancellation included; see
// is_cancellation). After a failure `song` is incomplete and may be inconsistent: it must not be read, only
// discarded or loaded into again.
bool load_song(platform::ByteSource& source, const LoadOptions& options, Song& song, LoadError& error);
bool is_cancellation(const LoadError& error);

// Container probe: true for bare SMF or RIFF/RMID with a data chunk.
bool probe_container(platform::ByteSource& source, bool& is_rmid, LoadError& error);

struct PreflightCounts {
    int64_t file_size = 0;
    int format = 0;
    int track_count = 0;
    int division = 0;
    int64_t dispatchable_events = 0;
    int64_t note_ons = 0;
    int64_t final_long_payload_bytes = 0;
    int64_t final_long_payload_events = 0;  // SysEx messages of 4 bytes or more (not part of v1's trace)
    int64_t provisional_payload_bytes = 0;
    int64_t tempo_changes = 0;
    int64_t source_value_entries = 0;
    int64_t chase_state_entries = 0;
    int64_t chase_parameter_value_entries = 0;
    int64_t running_status_repairs = 0;
    int64_t routing_lanes = 0;
    int64_t routing_patch_state_events = 0;
    int64_t routing_patch_timeline_upper_bound = 0;
    int64_t routing_generated_state_upper_bound = 0;
    std::vector<int64_t> events_by_track;
    std::vector<int64_t> payload_bytes_by_track;
    std::vector<int64_t> tempo_changes_by_track;
    std::array<int64_t, 16 * 9> source_entries_by_slot = {};
    std::array<int64_t, 16> routing_note_lanes_by_channel = {};
    std::array<int64_t, 16> routing_patch_state_events_by_channel = {};
};

struct MemoryProjection {
    int64_t retained = 0;
    int64_t peak_low = 0;
    int64_t peak_high = 0;
    int64_t provisional = 0;
    int64_t merge_workspace = 0;
    int64_t retained_names = 0;
    int64_t routing_retained = 0;
    int64_t routing_peak = 0;
    int64_t retained_with_routing = 0;
    int64_t routing_peak_total = 0;
    int pointer_size = 0;
    bool architecture_risk = false;
    int64_t warning_threshold = 0;
    bool x64_alternative = true;   // display only: false on a system with no x64 version to advise (Windows 98)
};

// `parallel` (optional): its thread starter and parse settings let the strict reading count tracks on helper threads,
// as the load parses them; the counts, progress reports and errors are the same as on one thread.
// A format 2 file: the counts are those of the one song that loads (LoadOptions::sequence).
bool preflight_scan(platform::ByteSource& source, PreflightCounts& counts, LoadError& error,
    LoadMonitor* monitor = nullptr, const LoadOptions* parallel = nullptr);
// Test and comparison tools only: the same scan with the previous, slower per-event counting of the
// strict reading (before 12-05). Its counts, reports and errors must equal preflight_scan's.
bool preflight_scan_reference(platform::ByteSource& source, PreflightCounts& counts, LoadError& error,
    LoadMonitor* monitor = nullptr, const LoadOptions* parallel = nullptr);
// v1 MidiLargeFilePreflight.Estimate for a CLR pointer size of 4 or 8.
// warning_threshold 0 = the built-in value for the pointer size (v1's: 4 GiB for 8, 1 GiB for 4).
MemoryProjection preflight_estimate(const PreflightCounts& counts, int pointer_size, int64_t warning_threshold = 0);
// 32-bit builds: half of the process's real user-mode address space (GetSystemInfo lpMaximumApplicationAddress), rounded
// to the nearest 64 MiB so that the 64 KiB guard at the top does not show: 0x7FFEFFFF -> 1 GiB (32-bit Windows, XP),
// 0xBFFEFFFF -> 1.5 GiB (/3GB), 0xFFFEFFFF -> 2 GiB (32-bit large-address-aware program on 64-bit Windows).
// Returns 0 (= use the built-in value) when the address is 0.
int64_t half_address_space_warning_threshold(uint64_t maximum_application_address);
bool preflight_requires_warning(const MemoryProjection& projection);
bool preflight_required(int64_t file_size, int pointer_size, int64_t warning_threshold = 0);

// v1 MidiFileParser.LoadWithPreflight: large files (or forced) are inspected
// first; when v1's projection requires a warning (or forced) the decision is
// asked, and a refusal ends the flow without loading.
enum class LoadFlowResult { Loaded, Declined, Failed };

struct LoadFlowOptions {
    LoadMonitor* monitor = nullptr;
    // Empty, or returning false, declines the load (v1: null result).
    std::function<bool(const PreflightCounts&, const MemoryProjection&)> decision;
    bool force_preflight = false;
    bool force_warning = false;
    int64_t warning_threshold = 0;   // 0 = the built-in value for the pointer size
    bool collect_tempo_map = false;
    platform::EngineServices* threads = nullptr;   // as LoadOptions
    int parse_threads = 0;                          // as LoadOptions
    int64_t parse_window_bytes = 0;                 // as LoadOptions
    int64_t merge_wave_events = 0;                  // as LoadOptions
    // PARTLOAD.md recommendation 1): when memory runs out, load the song's first
    // part instead of failing (32-bit players). The flow counts the song's events by time (a separate pass, run only
    // then), picks the latest time whose events fit the free memory less a margin, and loads up to it; if memory
    // still runs out it tries again with an earlier time, at most kPartialRetries times. When the inspection shows
    // that even the lowest estimate exceeds the free memory, it cuts at once. `free_memory`: bytes this process can
    // still allocate now (0 or empty: unknown; the cut then comes from the retries alone).
    bool partial_load = false;
    std::function<int64_t()> free_memory;
    int64_t cut_tick = INT64_MAX;   // tests only: load up to this tick (as LoadOptions::cut_tick)
    SplitStatistics* split_statistics = nullptr;   // tests only: as LoadOptions (every load of the flow adds to it)
    int sequence = -1;                             // as LoadOptions
};

// the margin left for what playing needs after loading (note lists, the synth, a soundfont), as a share
// of the free memory, and the most extra tries with an earlier cut.
extern const double kPartialLoadMargin;
const int kPartialRetries = 3;

// Lenient loading's last retry (waiting for the user's decision): a track still refused after the other
// repairs, whose stated length ends at the next track or the end of the file, keeps its events up to its first damaged
// byte. On by default (kCutTracksAtDamage in midi_loader.cpp is the one line to change); off, such a file stays
// refused. The setter is for tests and the load-scan tool; it applies to loads and inspections started afterwards.
bool cut_tracks_at_damage();
void set_cut_tracks_at_damage(bool on);

// Unless it returns Loaded, `song` must not be read (as load_song after a failure).
LoadFlowResult load_with_preflight(platform::ByteSource& source, int pointer_size, const LoadFlowOptions& options,
    Song& song, LoadError& error);

} // namespace midibn
