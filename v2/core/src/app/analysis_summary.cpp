#include "midibn/app/analysis_summary.h"

#include "midibn/app/common_values.h"
#include "midibn/app/analysis_format.h"
#include "midibn/format/display_format.h"

#include <algorithm>

namespace midibn {
namespace app {

using analysis::AnalysisConfiguration;
using analysis::ProjectionState;
using analysis::WorkloadAnalysis;
using format::format_n;
using format::format_n0;
using models::ServiceDurationMode;

const char* const kInspectionPlaceholder = "Hover over the graph to inspect a time. Click to pin; double-click to seek.";
const char* const kAnalysisPendingSummary = "Analysis will appear here when calculation completes.";
const char* const kAnalysisCalculatingMessage = "Calculating workload analysis\xE2\x80\xA6";
const char* const kAnalysisCancelledMessage = "Analysis calculation cancelled.";
const char* const kAnalysisNoFileMessage = "No MIDI file is attached.";
const char* const kAnalysisLoadingMessage = "Loading new MIDI\xE2\x80\xA6";

namespace {

const char* const kNl = "\r\n";
const size_t kLabelWidth = 26;   // the value column of the report (the labels are padded with spaces; the report is shown in a fixed-width font)

struct Text {
    std::string value;
    void line(const std::string& s) { value += s; value += kNl; }
    void blank() { value += kNl; }
    void row(const std::string& label, const std::string& text) { line(pad_right_utf16(label, kLabelWidth) + text); }
    void note(const std::string& s) { line("- " + s); }
};

// One row of the "events in groups of N or more" table: the count right-aligned, then its share of all events.
void append_group_row(Text& text, const char* threshold, int64_t count, int64_t total, const format::NumberCulture& c)
{
    double percent = total == 0 ? 0 : 100.0 * static_cast<double>(count) / static_cast<double>(total);
    text.row(std::string("  ") + threshold, pad_left_utf16(format_n0(count, c), 12) + "  (" + format_n(percent, 2, c) + "%)");
}

} // namespace

// The report is laid out for reading: each section starts with its title in capitals, settings come before results,
// related rows sit together (a blank line separates the groups), values carry their units, and the few explanatory
// sentences are short notes at the end of the section. Every figure the earlier layout showed is still here.
std::string build_analysis_summary(const AnalysisSongInfo& song, const AnalysisResultView& view,
    const format::NumberCulture& c)
{
    const WorkloadAnalysis& analysis = view.workload();
    const AnalysisConfiguration* cfg = view.configuration.get();
    const std::string micro = std::string(format::kMicro);
    Text text;
    text.line("MIDI FILE");
    text.row("File name", song.file_name);
    text.row("File size", analysis_format_bytes(song.file_size_bytes, c));
    text.row("Duration", analysis_format_clock(song.duration_us));
    text.row("SMF format", format::format_integer(song.smf_format));
    text.row("Tracks", format_n0(song.track_count, c));
    text.row("Ticks per quarter note", format_n0(song.ticks_per_quarter_note, c));
    text.row("Notes (note-ons)", format_n0(song.note_count, c));
    text.row("Playable events", format_n0(analysis.total_events, c));
    text.blank();
    text.line("WORKLOAD");
    text.row("Scope", std::string("Whole file, ") + analysis_format_clock(0) + " " + format::kEnDash + " " +
        analysis_format_clock(analysis.duration_us));
    text.row("Graph resolution", analysis_format_resolution(analysis.bucket_us, c));
    text.row("Unique timestamps", format_n0(analysis.unique_timestamps, c));
    text.row("MIDI message bytes", format_n0(analysis.total_bytes, c));
    text.blank();
    text.row("Average events/sec", format_n(analysis.average_events_per_second, 1, c));
    text.row("Peak events/sec", format_n(analysis.peak_events_per_second, 1, c));
    text.row("Peak bytes/sec", format_n(analysis.peak_bytes_per_second, 1, c));
    if (cfg != nullptr && cfg->override_projection != nullptr) {
        text.blank();
        text.line("FORCED OVERRIDE PROJECTION");
        text.row("Snapshot", "This Analysis window only");
        text.row("Playback", "Not changed by this setting");
        text.row("Order", "Track routing first, then forced overrides");
        text.blank();
        text.row("Forced messages", format_n0(cfg->override_projection->forced_message_count(), c));
        if (view.state == ProjectionState::Complete) {
            text.row("Generated forced", format_n0(analysis.override_projected_forced_messages, c) + " MIDI messages");
            text.row("Competing removed", format_n0(analysis.override_filtered_source_messages, c) + " source MIDI messages");
        } else {
            text.row("Status", "Projection pending");
        }
    }
    if (!view.has_queue_projection() && !view.has_gate_projection()) {
        text.blank();
        bool gatePending = view.uses_gate();
        bool delayedPending = gatePending && cfg->delayed_note_off_enabled;
        bool attackPending = gatePending && cfg->note_attack_limit_enabled;
        bool outputPending = gatePending && cfg->output_rate_limit_enabled;
        text.line(gatePending ? (outputPending ? "OUTPUT RATE GATE PROJECTION"
                                   : attackPending ? "NOTE START RATE GATE PROJECTION"
                                   : delayedPending ? "DELAYED NOTEOFF PROJECTION" : "PER-NOTE PROJECTION")
                              : "QUEUE PROJECTION");
        if (view.state == ProjectionState::Pending) {
            text.row("Status", std::string(outputPending ? "Output rate gate"
                : attackPending ? "Note start rate gate"
                : delayedPending ? "Delayed NoteOff" : gatePending ? "Per-note gate" : "Queue") + " projection pending");
        } else if (view.state == ProjectionState::Cancelled) {
            text.row("Status", std::string("Workload only ") + format::kEmDash + " projection cancelled");
        } else {
            text.row("Status", std::string("Workload only ") + format::kEmDash + " " + (outputPending ? "Output rate gate"
                : attackPending ? "Note start rate gate"
                : delayedPending ? "Delayed NoteOff" : gatePending ? "Per-note" : "queue") + " projection failed");
            if (!view.failure_reason.empty()) text.row("Failure", view.failure_reason);
        }
    }
    if (view.has_gate_projection()) {
        text.blank();
        bool delayed = cfg->delayed_note_off_enabled;
        bool attackLimit = cfg->note_attack_limit_enabled;
        bool outputLimit = cfg->output_rate_limit_enabled;
        text.line(outputLimit ? "OUTPUT RATE GATE PROJECTION" : attackLimit ? "NOTE START RATE GATE PROJECTION"
            : delayed ? "DELAYED NOTEOFF PROJECTION" : "PER-NOTE PROJECTION");
        if (outputLimit)
            text.row("Maximum output rate", cfg->events_per_second == 0 ? std::string("Unlimited")
                : format_n0(cfg->events_per_second, c) + " events/sec, paced progressively");
        else if (attackLimit)
            text.row("Maximum note starts", cfg->events_per_second == 0 ? std::string("Unlimited")
                : format_n0(cfg->events_per_second, c) + " starts/sec, paced progressively");
        else
            text.row(delayed ? "Minimum NoteOn" : "Gate interval", format_n0(cfg->processing_us, c) + " " + micro + "s");
        if (delayed) {
            int64_t recovery = std::min<int64_t>(cfg->processing_us / 4, 40000);
            text.row("Recovery (derived)", format_n0(recovery, c) + " " + micro + "s");
        }
        text.blank();
        text.row("Source events", format_n0(analysis.total_events, c));
        text.row("Projected output", format_n0(analysis.gate_output_events, c) + " MIDI messages");
        int64_t projectedGateDropped = outputLimit
            ? analysis.output_rate_rejected_attacks + analysis.output_rate_suppressed_releases + analysis.output_rate_rejected_other_messages
            : attackLimit ? analysis.musical_limit_rejected_attacks + analysis.musical_limit_suppressed_releases
            : analysis.gate_filtered_note_events;
        text.row("Dropped", format_n0(projectedGateDropped, c) +
            (outputLimit ? " source MIDI messages" : " source note messages"));
        if (outputLimit) {
            text.row("  Rejected attacks", format_n0(analysis.output_rate_rejected_attacks, c));
            text.row("  Suppressed releases", format_n0(analysis.output_rate_suppressed_releases, c));
            text.row("  Rejected other messages", format_n0(analysis.output_rate_rejected_other_messages, c));
        } else if (attackLimit) {
            text.row("  Rejected attacks", format_n0(analysis.musical_limit_rejected_attacks, c));
            text.row("  Suppressed releases", format_n0(analysis.musical_limit_suppressed_releases, c));
        } else {
            text.row(delayed ? "  Coalesced note messages" : "  Gate-filtered notes",
                format_n0(analysis.gate_filtered_note_events, c) + " source note messages");
        }
        text.row("Note transitions", format_n0(analysis.gate_output_note_transitions, c) +
            (delayed ? ", after coalescing inside the minimum NoteOn time" : ", including required retrigger releases"));
        text.row("Other MIDI messages", format_n0(analysis.gate_output_non_note_events, c));
        if (outputLimit)
            text.row("Sent over target", format_n0(analysis.output_rate_safety_soft_excess, c) +
                " required messages");
        text.blank();
        text.row("Peak output rate", format_n(analysis.gate_peak_events_per_second, 1, c) + " messages/sec");
        text.row("Source end", analysis_format_clock(song.duration_us));
        text.row("Projected last send", analysis.gate_output_events == 0 ? std::string("No MIDI messages")
            : analysis_format_clock(analysis.gate_output_completion_us));
        text.blank();
        text.note("Blue graph: source MIDI. Amber graph: projected output at gate times.");
        text.note(outputLimit
            ? "Ideal result for an output that never blocks. Live playback uses real send times, so a blocking driver can change it."
            : "Based on the file alone; not a queue-overflow or real-output prediction.");
        text.note(cfg->override_projection == nullptr
            ? "Not included: driver delays, synth tails, live channel mutes, forced overrides."
            : "Includes this window's forced overrides. Not included: driver delays, synth tails, live channel mutes.");
    }
    if (view.has_queue_projection() && cfg != nullptr) {
        text.blank();
        text.line("PROCESSING MODEL");
        bool virtualForward = !cfg->simulate_slowdown && cfg->queue_length_limit_enabled && cfg->apply_queue_limit_without_slowdown;
        text.row("Simulate slowdown", cfg->simulate_slowdown ? "On" : "Off (accepted output is immediate)");
        text.row("Output-paced timeline", cfg->output_paced_timeline
            ? (cfg->output_paced_allowance_us > 0
                  ? "On (source time waits only beyond an allowance of " +
                        std::to_string((cfg->output_paced_allowance_us + 500) / 1000) + " ms)"
                  : std::string("On (source time waits for simulated acceptance)"))
            : std::string("Off (source time follows the file)"));
        if (virtualForward)
            text.row("Forward queue limit", "On (can reject new MIDI; never delays or takes back sent MIDI)");
        const bool immediate = !cfg->simulate_slowdown && !virtualForward;   // then no rate limits the output ("0.0 bytes/sec" was shown)
        if (immediate) {   // the main window's Rate model is None then; the report named the last slowdown's figure, which nothing used
            text.row("Rate model", "None");
            text.row("Maximum rate", "Immediate (simulated)");
        } else if (cfg->service_duration_mode == ServiceDurationMode::MidiBitrate) {
            text.row("Rate model", "MIDI serial bitrate, " + format_n0(cfg->midi_bitrate, c) + " bit/s");
            text.row("Maximum rate", immediate ? std::string("Immediate (simulated)")
                : format_n(analysis.byte_service_capacity_per_second, 1, c) + " bytes/sec");
        } else if (cfg->service_duration_mode == ServiceDurationMode::EventsPerSecond) {
            text.row("Rate model", "Events per second, " + (cfg->events_per_second == 0 ? std::string("Unlimited / immediate")
                : format_n0(cfg->events_per_second, c) + " events/sec"));
            text.row("Maximum rate", immediate || cfg->events_per_second == 0 ? std::string("Immediate (simulated)")
                : format_n0(cfg->events_per_second, c) + " events/sec");
        } else {
            text.row("Rate model", "Processing time, " + common_value_us_as_ms3_text(cfg->processing_us) + " ms/event");
            text.row("Maximum rate", (immediate || cfg->processing_us == 0
                ? std::string("Immediate (simulated)")
                : format_n(analysis.event_service_capacity_per_second, 1, c) + " events/sec"));
        }
        text.blank();
        text.line("QUEUE PROJECTION");
        if (cfg->queue_age_limit_enabled)
            text.row("Queue waiting limit", format_n0(cfg->queue_age_limit_us, c) + " " + micro + "s");
        else
            text.row("Queue length limit", cfg->queue_length_limit_enabled ? format_n0(cfg->queue_length_limit, c) + " event slots" : std::string("Unlimited"));
        if (cfg->queue_length_limit_enabled) text.row("Overflow policy", analysis_format_overflow_policy(cfg->overflow_policy));
        text.blank();
        text.row("Peak queue usage", format_n0(analysis.predicted_maximum_occupancy, c) + (analysis.predicted_maximum_occupancy == 1 ? " event" : " events"));
        if (cfg->queue_age_limit_enabled)
            text.row("Peak waiting time", format_n0(analysis.predicted_peak_queue_age_us, c) + " " + micro + "s");
        text.row("Dropped", format_n0(analysis.predicted_dropped_events, c));
        if (analysis.predicted_buffer_clears > 0) text.row("Predicted clears", format_n0(analysis.predicted_buffer_clears, c));
        text.blank();
        text.row("Source end", analysis_format_clock(song.duration_us));
        text.row("Predicted completion", analysis_format_clock(analysis.predicted_output_completion_us));
        int64_t predictedOverrun = std::max<int64_t>(0, analysis.predicted_output_completion_us - song.duration_us);
        if (predictedOverrun > 0) text.row("Predicted overrun", analysis_format_clock(predictedOverrun) + " after source end");
        text.blank();
        text.note(virtualForward
            ? "Completion is the last accepted event; virtual queue work does not delay accepted output."
            : "Completion is when the last accepted event is served; synthesizer and audible tail are not included.");
        if (virtualForward) text.note("Delay inside a MIDI driver or synthesizer is not predicted.");
        text.note("A simulation from the file alone, not a hardware measurement.");
        text.note("Live channel mutes and overrides are not applied.");
    }
    text.blank();
    text.line("SIMULTANEOUS EVENTS");
    text.row("Most simultaneous events", format_n0(analysis.largest_timestamp_cluster, c));
    text.line("Events in groups of");
    append_group_row(text, "2 or more", analysis.events_in_clusters_at_least_2, analysis.total_events, c);
    append_group_row(text, "10 or more", analysis.events_in_clusters_at_least_10, analysis.total_events, c);
    append_group_row(text, "50 or more", analysis.events_in_clusters_at_least_50, analysis.total_events, c);
    append_group_row(text, "100 or more", analysis.events_in_clusters_at_least_100, analysis.total_events, c);
    text.blank();
    text.line("MESSAGE TYPES");
    text.line("Type                     Events       Bytes");
    if (analysis.message_types != nullptr) {
        for (size_t i = 0; i < analysis.message_types->size(); ++i) {
            const analysis::MessageTypeWorkload& type = (*analysis.message_types)[i];
            text.value += pad_right_utf16(event_kind_name(type.kind), 24);
            text.value += pad_left_utf16(format_n0(type.event_count, c), 10);
            text.value += pad_left_utf16(format_n0(type.byte_count, c), 12);
            text.value += kNl;
        }
    }
    return text.value;
}

const std::vector<std::string>& analysis_summary_headings()
{
    static const std::vector<std::string> headings = { "MIDI FILE", "WORKLOAD", "FORCED OVERRIDE PROJECTION", "PROCESSING MODEL",
        "QUEUE PROJECTION", "PER-NOTE PROJECTION", "OUTPUT RATE GATE PROJECTION", "NOTE START RATE GATE PROJECTION",
        "DELAYED NOTEOFF PROJECTION", "SIMULTANEOUS EVENTS", "MESSAGE TYPES" };
    return headings;
}

std::vector<SummaryHeadingSpan> find_summary_headings(const std::string& summary)
{
    // Only whole lines count (v1 formats the first occurrence anywhere, so a file named like a
    // heading is coloured instead of the heading; AD-006). Offsets are RichEdit positions: UTF-16
    // units with each "\r\n" counted once.
    std::vector<SummaryHeadingSpan> spans;
    const std::vector<std::string>& headings = analysis_summary_headings();
    std::vector<bool> found(headings.size(), false);
    size_t position = 0;
    size_t lineStart = 0;
    while (lineStart <= summary.size()) {
        size_t lineEnd = summary.find("\r\n", lineStart);
        size_t end = lineEnd == std::string::npos ? summary.size() : lineEnd;
        std::string line = summary.substr(lineStart, end - lineStart);
        for (size_t i = 0; i < headings.size(); ++i) {
            if (!found[i] && line == headings[i]) {
                found[i] = true;
                SummaryHeadingSpan span;
                span.start = position;
                span.length = utf16_length(line);
                spans.push_back(span);
            }
        }
        position += utf16_length(line);
        if (lineEnd == std::string::npos) break;
        position += 1;
        lineStart = lineEnd + 2;
    }
    return spans;
}

// The inspection box as a table (prompt 016 step 8; the picture inspection-box-as-table.png). The cells are label/value
// pairs in reading order; the Windows and Linux box shows two pairs per row, the phone one pair per row. Cells:
//   Cursor / Pinned   0:04.800                      (always)
//   Range             0:04.800-0:04.900              (an en dash; one time when both ends are the same)
//   Events/sec        420.0                          (with a gate: "Source events/sec", then "Gate output/sec";
//                                                     with event counts: "Events in range", "Gate output in range")
//   MIDI bytes/sec    1,260.0
//   Most simultaneous events   8
//   Queue usage       8 of 40                        (only with a queue limit; with a waiting-time limit: "Queue wait")
//   Dropped           0                              (only with a queue limit)
// Notes (full width under the table): "Waiting-time limit ..." (with Queue wait) and "Predicted buffer clear in this range".
// Times are minutes:seconds with milliseconds, e.g. 2:19.645 (DD-199). The values of the last three rows come from the
// queue simulation, not from a measurement (the report's QUEUE PROJECTION and the Help say so).
InspectionTable build_inspection_table(const AnalysisResultView& view, bool showEventCounts, int64_t time, bool pinned,
    const format::NumberCulture& c)
{
    InspectionTable table;
    if (!view.valid()) return table;
    const WorkloadAnalysis& analysis = view.workload();
    const analysis::WorkloadBucket* bucket = analysis_bucket_at(view, time);
    int32_t bucketIndex = analysis_bucket_index_at(view, time);
    int64_t start = static_cast<int64_t>(bucketIndex) * analysis.bucket_us;
    int64_t end = std::min(analysis.duration_us, start + analysis.bucket_us);
    double seconds = static_cast<double>(analysis.bucket_us) / 1000000.0;
    const AnalysisConfiguration* cfg = view.configuration.get();
    bool gate = view.has_gate_projection();
    auto gateBucket = [&](int32_t index) -> int64_t {
        return index >= 0 && static_cast<size_t>(index) < analysis.gate_output_buckets.size()
            ? analysis.gate_output_buckets[static_cast<size_t>(index)] : 0;
    };
    table.add(pinned ? "Pinned" : "Cursor", analysis_format_minutes_seconds(time, false, c));
    table.add("Range", analysis_format_step_range(start, end, c));
    if (bucket != nullptr) {
        double bytes = static_cast<double>(bucket->byte_count) / seconds;
        if (showEventCounts) {
            table.add(gate ? "Source events in range" : "Events in range", format_n0(bucket->event_count, c));
            table.add("MIDI bytes/sec", format_n(bytes, 1, c));
            if (gate) table.add("Gate output in range", format_n0(gateBucket(bucketIndex), c));
        } else {
            table.add(gate ? "Source events/sec" : "Events/sec", format_n(static_cast<double>(bucket->event_count) / seconds, 1, c));
            table.add("MIDI bytes/sec", format_n(bytes, 1, c));
            if (gate) table.add("Gate output/sec", format_n(static_cast<double>(gateBucket(bucketIndex)) / seconds, 1, c));
        }
        table.add("Most simultaneous events", format_n0(bucket->largest_cluster, c));
        if (view.has_queue_projection() && cfg != nullptr && cfg->queue_length_limit_enabled) {
            if (cfg->queue_age_limit_enabled) {
                table.add("Queue wait", format_n0(bucket->predicted_peak_queue_age_us, c) + " " + format::kMicro + "s");
                table.notes.push_back("Waiting-time limit " + format_n0(cfg->queue_age_limit_us, c) + " " + format::kMicro + "s");
            } else {
                table.add("Queue usage", format_n0(bucket->predicted_peak_occupancy, c) + " of " + format_n0(cfg->queue_length_limit, c));
            }
            table.add("Dropped", format_n0(bucket->predicted_dropped_events, c));
            if (bucket->predicted_buffer_clears > 0) table.notes.push_back("Predicted buffer clear in this range");
        }
    }
    return table;
}

bool InspectionTable::operator==(const InspectionTable& o) const
{
    if (cells.size() != o.cells.size() || notes != o.notes) return false;
    for (size_t i = 0; i < cells.size(); ++i)
        if (cells[i].label != o.cells[i].label || cells[i].value != o.cells[i].value) return false;
    return true;
}

// The same facts as text (what a screen reader or a copy gets): two pairs per line, "Label: value", three spaces
// between the pairs; the notes on lines of their own.
std::string inspection_table_text(const InspectionTable& table)
{
    std::string text;
    for (size_t i = 0; i < table.cells.size(); i += 2) {
        text += table.cells[i].label + ": " + table.cells[i].value;
        if (i + 1 < table.cells.size()) text += "   " + table.cells[i + 1].label + ": " + table.cells[i + 1].value;
        text += kNl;
    }
    for (size_t i = 0; i < table.notes.size(); ++i) text += table.notes[i] + kNl;
    if (text.size() >= 2) text.resize(text.size() - 2);   // no line end after the last line
    return text;
}

std::string build_inspection_text(const AnalysisResultView& view, bool showEventCounts, int64_t time, bool pinned,
    const format::NumberCulture& c)
{
    return inspection_table_text(build_inspection_table(view, showEventCounts, time, pinned, c));
}

} // namespace app
} // namespace midibn
