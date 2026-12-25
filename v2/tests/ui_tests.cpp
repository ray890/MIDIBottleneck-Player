// Tests for the portable UI layer (core/format and core/app). Every table in
// v2/harness/expected/ui was written by v1's own code through
// v2/harness/ui-reference; this program recomputes each value with the v2 port
// and compares. Usage: midibn-ui-tests [table-directory [UiWords.java]]
// (default v2/harness/expected/ui, relative to the current directory). The word-table drift check is skipped only when
// no UiWords.java path is given and the current directory is not a repository root (the phone and self-test runs).
// Exit code 0 when every check passes.
#include "midibn/app/display_adapter.h"
#include "midibn/app/display_pacing_shell.h"
#include "midibn/app/display_tier.h"
#include "midibn/app/effective_speed.h"
#include "midibn/app/help_text.h"
#include "midibn/app/statistics.h"
#include "midibn/app/synth_status_line.h"
#include "midibn/app/ui_mappings.h"
#include "midibn/app/ui_words_java.h"
#include "midibn/format/display_format.h"
#include "midibn/format/net_format.h"
#include "../core/src/format/format_digits.h"   // the digit writers, compared with the former code

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using format::NumberCulture;
using models::ServiceDurationMode;

namespace {

int g_checks = 0;
int g_failures = 0;
std::map<std::string, int> g_shown;
std::string g_dir;

void fail(const std::string& section, const std::string& message)
{
    ++g_failures;
    if (++g_shown[section] <= 8) std::printf("FAIL [%s] %s\n", section.c_str(), message.c_str());
    else if (g_shown[section] == 9) std::printf("FAIL [%s] ... further failures in this section not shown\n", section.c_str());
}

std::string show(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x20 && c < 0x7F && c != '\\') out += static_cast<char>(c);
        else {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\x%02X", c);
            out += buf;
        }
    }
    return out;
}

void eq(const std::string& section, const std::string& label, const std::string& expected, const std::string& actual)
{
    ++g_checks;
    if (expected != actual) fail(section, label + ": expected \"" + show(expected) + "\" got \"" + show(actual) + "\"");
}

void eq_i(const std::string& section, const std::string& label, int64_t expected, int64_t actual)
{
    ++g_checks;
    if (expected != actual)
        fail(section, label + ": expected " + std::to_string(expected) + " got " + std::to_string(actual));
}

void check(const std::string& section, bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) fail(section, what);
}

// ---- table reading ----------------------------------------------------------------

void append_utf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string unescape(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out += s[i];
            continue;
        }
        char c = s[++i];
        if (c == '\\') out += '\\';
        else if (c == 't') out += '\t';
        else if (c == 'r') out += '\r';
        else if (c == 'n') out += '\n';
        else if (c == 'u' && i + 4 < s.size() + 0u) {
            uint32_t unit = static_cast<uint32_t>(std::strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16));
            i += 4;
            if (unit >= 0xD800 && unit < 0xDC00 && i + 6 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u') {
                uint32_t low = static_cast<uint32_t>(std::strtoul(s.substr(i + 3, 4).c_str(), nullptr, 16));
                if (low >= 0xDC00 && low < 0xE000) {
                    unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                }
            }
            append_utf8(out, unit);
        } else {
            out += '\\';
            out += c;
        }
    }
    return out;
}

typedef std::vector<std::string> Row;

bool read_lines(const std::string& name, std::vector<std::string>& lines)
{
    std::ifstream in((g_dir + "/" + name).c_str(), std::ios::binary);
    if (!in) {
        // 12-17 (script-fault report case 12): started from another folder, 29 tests printed FAIL for files that were never found.
        // Nothing was tested, so this is an ERROR (exit 2, no FAIL lines), not a failure of the program under test.
        std::printf("ERROR cannot open %s/%s: the tables folder was not found (run from the repository root, or pass the folder as the first argument); nothing was tested\n", g_dir.c_str(), name.c_str());
        std::fflush(stdout);
        std::exit(2);
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line[0] == '#') continue;
        lines.push_back(line);
    }
    return true;
}

// Tab-separated rows with escaped fields.
bool read_rows(const std::string& name, std::vector<Row>& rows)
{
    std::vector<std::string> lines;
    if (!read_lines(name, lines)) return false;
    for (size_t i = 0; i < lines.size(); ++i) {
        Row row;
        size_t start = 0;
        while (true) {
            size_t tab = lines[i].find('\t', start);
            if (tab == std::string::npos) {
                row.push_back(unescape(lines[i].substr(start)));
                break;
            }
            row.push_back(unescape(lines[i].substr(start, tab - start)));
            start = tab + 1;
        }
        rows.push_back(row);
    }
    return true;
}

// One decimal integer per line (the grid tables).
bool read_values(const std::string& name, std::vector<int64_t>& values)
{
    std::vector<std::string> lines;
    if (!read_lines(name, lines)) return false;
    for (size_t i = 0; i < lines.size(); ++i) values.push_back(std::strtoll(lines[i].c_str(), nullptr, 10));
    return true;
}

int64_t to_i(const std::string& s) { return std::strtoll(s.c_str(), nullptr, 10); }
bool to_b(const std::string& s) { return s == "1"; }

double bits_to_double(const std::string& hex)
{
    uint64_t bits = std::strtoull(hex.c_str(), nullptr, 16);
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

std::optional<double> opt_bits(const std::string& s)
{
    if (s == "null") return std::nullopt;
    return bits_to_double(s);
}

float bits_to_float(const std::string& hex)
{
    uint32_t bits = static_cast<uint32_t>(std::strtoul(hex.c_str(), nullptr, 16));
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

uint32_t float_to_bits(float f)
{
    uint32_t bits;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

std::string hex32(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08x", v);
    return buf;
}

NumberCulture culture_from_row(const Row& row)
{
    NumberCulture c;
    c.decimal_separator = row[2];
    c.group_separator = row[3];
    return c;
}

// ---- number formatting ----------------------------------------------------------------

void test_format_n()
{
    const char* cultures[] = { "en-US", "de-DE" };
    for (size_t k = 0; k < 2; ++k) {
        std::string section = std::string("format-n ") + cultures[k];
        std::vector<Row> rows;
        if (!read_rows(std::string("format-n-") + cultures[k] + ".txt", rows)) return;
        NumberCulture c = culture_from_row(rows[0]);
        const Row& columns = rows[1];
        int perColumn = 0;
        for (size_t i = 2; i < rows.size(); ++i) {
            double v = bits_to_double(rows[i][0]);
            ++perColumn;
            for (size_t col = 1; col < columns.size(); ++col) {
                int places = std::atoi(columns[col].c_str() + 1);
                std::string actual = columns[col][0] == 'N' ? format::format_n(v, places, c) : format::format_trimmed(v, places, c);
                eq(section, rows[i][0] + " " + columns[col], rows[i][col], actual);
            }
        }
        std::printf("  %s: %d inputs x %d formats\n", section.c_str(), perColumn, static_cast<int>(columns.size()) - 1);
    }
    std::vector<Row> rows;
    if (!read_rows("format-n0.txt", rows)) return;
    NumberCulture en;
    NumberCulture de;
    de.decimal_separator = ",";
    de.group_separator = ".";
    for (size_t i = 0; i < rows.size(); ++i) {
        int64_t v = to_i(rows[i][0]);
        eq("format-n0", rows[i][0] + " en-US", rows[i][1], format::format_n0(v, en));
        eq("format-n0", rows[i][0] + " de-DE", rows[i][2], format::format_n0(v, de));
    }
    // A few facts that do not depend on the tables.
    eq("format-n", "2.675 N2", "2.68", format::format_n(2.675, 2));
    eq("format-n", "1.005 N2", "1.01", format::format_n(1.005, 2));
    eq("format-n", "-0.0001 N2", "0.00", format::format_n(-0.0001, 2));
    eq("format-n", "0.5 N0", "1", format::format_n(0.5, 0));
    eq("format-n", "1e15 N1", "1,000,000,000,000,000.0", format::format_n(1e15, 1));
    eq("format-n", "trimmed 0.1+0.2", "0.3", format::format_trimmed(0.1 + 0.2, 3));
    eq("format-n", "integer", "-42", format::format_integer(-42));
    eq("format-n", "int64 min", "-9,223,372,036,854,775,808", format::format_n0(INT64_MIN));
    eq_i("round", "half even 0.5", 0, format::round_half_even(0.5));
    eq_i("round", "half even 1.5", 2, format::round_half_even(1.5));
    eq_i("round", "half even 2.5", 2, format::round_half_even(2.5));
    eq_i("round", "half even -0.5", 0, format::round_half_even(-0.5));
    eq_i("round", "half even -1.5", -2, format::round_half_even(-1.5));
    eq_i("round", "away 0.5", 1, format::round_away_from_zero(0.5));
    eq_i("round", "away 2.5", 3, format::round_away_from_zero(2.5));
    eq_i("round", "away -2.5", -3, format::round_away_from_zero(-2.5));
    eq_i("round", "away 0.49999999999999994", 0, format::round_away_from_zero(0.49999999999999994));
    eq_i("round", "nan", INT64_MIN, format::round_half_even(std::nan("")));
    eq_i("round", "big", INT64_MIN, format::round_half_even(1e19));
}

// ---- display strings ----------------------------------------------------------------------

engine::PlaybackSnapshot snapshot_from_csv(const std::string& csv)
{
    std::vector<int64_t> v;
    size_t start = 0;
    while (true) {
        size_t comma = csv.find(',', start);
        v.push_back(std::strtoll(csv.substr(start, comma == std::string::npos ? std::string::npos : comma - start).c_str(), nullptr, 10));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    engine::PlaybackSnapshot s;
    size_t i = 0;
    s.state = static_cast<engine::PlaybackState>(v[i++]);
    s.processed_events = v[i++];
    s.dropped_events = v[i++];
    s.gate_filtered_events = v[i++];
    s.musical_limit_rejected_attacks = v[i++];
    s.musical_limit_suppressed_releases = v[i++];
    s.output_rate_rejected_attacks = v[i++];
    s.output_rate_suppressed_releases = v[i++];
    s.output_rate_rejected_other_messages = v[i++];
    s.output_rate_safety_soft_excess = v[i++];
    s.virtual_queue_active = v[i++] != 0;
    s.simulate_slowdown = v[i++] != 0;
    s.service_duration_mode = static_cast<ServiceDurationMode>(v[i++]);
    s.processing_microseconds = v[i++];
    s.midi_bitrate = v[i++];
    s.events_per_second = v[i++];
    s.processing_mode = static_cast<engine::ProcessingMode>(v[i++]);
    s.outstanding_events = v[i++];
    s.maximum_queue_length = v[i++];
    s.intended_timeline_microseconds = v[i++];
    s.last_dispatched_timeline_microseconds = v[i++];
    s.current_lag_microseconds = v[i++];
    s.maximum_lag_microseconds = v[i++];
    return s;
}

std::string rgb_text(format::Rgb c)
{
    return std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b);
}

// DD-645: a number that rounds to a full thousand of its unit is written in the next unit (version 1: "1000K", "1000M").
std::string v2_compact(const std::string& v1) { return v1 == "1000K" ? "1M" : v1 == "1000M" ? "1B" : v1; }

void test_compact_steps()
{
    static const struct { int64_t value; const char* text; } edges[] = {
        { 999949, "999.9K" }, { 999950, "1M" }, { 999999, "1M" }, { 1000000, "1M" }, { 1049999, "1M" }, { 1050000, "1.1M" },
        { 999949999, "999.9M" }, { 999950000, "1B" }, { 999999999, "1B" }, { 1000000000, "1B" }, { -999949, "-999.9K" }, { -999950, "-1M" },
    };
    for (const auto& e : edges) eq("compact steps", std::to_string(e.value), e.text, format::format_compact_pressure_number(e.value));
    eq("compact steps", "queue bar", "1M / 1B \xE2\x80\x94 0%", format::format_queue_pressure_text(false, false, 999950, 999999999, true));
}

void test_display_file(const std::string& name)
{
    std::string section = "display " + name;
    std::vector<Row> rows;
    if (!read_rows(name, rows)) return;
    NumberCulture c = culture_from_row(rows[0]);
    std::map<std::string, engine::PlaybackSnapshot> snapshots;
    std::map<std::string, int> counts;
    for (size_t i = 1; i < rows.size(); ++i) {
        const Row& r = rows[i];
        const std::string& fn = r[0];
        ++counts[fn];
        std::string label = fn + " #" + std::to_string(i);
        if (fn == "snap") {
            snapshots[r[1]] = snapshot_from_csv(r[2]);
        } else if (fn == "time") {
            eq(section, label + " " + r[1], r[2], format::format_time(to_i(r[1])));
        } else if (fn == "duration") {
            eq(section, label + " " + r[1], r[2], format::format_duration(to_i(r[1]), c));
        } else if (fn == "lag") {
            eq(section, label + " " + r[1], r[2], format::format_lag_milliseconds(to_i(r[1]), c));
        } else if (fn == "delayednoteoff") {
            eq(section, label + " " + r[1], r[3], format::format_delayed_note_off_duration(to_i(r[1]), to_b(r[2]), c));
        } else if (fn == "pernote") {
            eq(section, label + " " + r[1], r[3], format::format_per_note_frame_rate(to_i(r[1]), to_b(r[2]), c));
        } else if (fn == "window") {
            eq(section, label + " " + r[1], r[2], format::describe_speed_window(to_i(r[1]), c));
        } else if (fn == "bytes") {
            eq(section, label + " " + r[1], r[2], format::format_bytes(to_i(r[1]), c));
        } else if (fn == "pressurenumber") {
            eq(section, label + " " + r[1], v2_compact(r[2]), format::format_compact_pressure_number(to_i(r[1]), c));
        } else if (fn == "telemetry") {
            eq(section, label + " " + r[1] + " " + r[2], r[4], format::format_loading_telemetry(to_i(r[1]), to_i(r[2]), to_b(r[3]), c));
        } else if (fn == "loadingelapsed") {
            eq_i(section, label, to_i(r[6]), format::compute_loading_elapsed_seconds(to_i(r[1]), to_i(r[2]), to_i(r[3]), to_i(r[4]), to_i(r[5])));
        } else if (fn == "loadstatus") {
            eq(section, label, r[4], format::format_load_status(r[1], static_cast<int>(to_i(r[2])), static_cast<int>(to_i(r[3])), c));
        } else if (fn == "fileinfo") {
            format::FileSummary summary;
            summary.event_count = to_i(r[1]);
            summary.track_count = to_i(r[2]);
            summary.note_count = to_i(r[3]);
            summary.duration_us = to_i(r[4]);
            summary.running_status_repairs = to_i(r[5]);
            eq(section, label, r[7], format::format_file_information(summary, to_b(r[6]), c));
        } else if (fn == "repairmessage") {
            eq(section, label, r[2], format::format_running_status_repair_message(to_i(r[1]), c));
        } else if (fn == "largemessage") {
            MemoryProjection p;
            p.retained = to_i(r[3]);
            p.peak_low = to_i(r[4]);
            p.peak_high = to_i(r[5]);
            p.retained_with_routing = to_i(r[6]);
            p.routing_peak_total = to_i(r[7]);
            p.architecture_risk = to_b(r[8]);
            // DD-634: two texts of the message in plainer words; version 1's table keeps its own.
            std::string expected = r[9];
            const char* const reworded[][2] = {
                { "while planning/applying a route: ", "while Track routing is worked out and applied: " },
                { "too large for the x86 version. Use the x64 version if possible.", "too large for the 32-bit version of the player. Use the 64-bit version if you can." } };
            for (const auto& pair : reworded) {
                const size_t at = expected.find(pair[0]);
                if (at != std::string::npos) expected.replace(at, std::strlen(pair[0]), pair[1]);
            }
            eq(section, label, expected, format::create_large_midi_message(r[1], to_i(r[2]), p, c));
        } else if (fn == "observed") {
            eq(section, label, r[3], format::format_observed_maximum_rate(opt_bits(r[1]), to_b(r[2]), c));
        } else if (fn == "speed") {
            eq(section, label, r[2], format::format_effective_speed(opt_bits(r[1]), c));
        } else if (fn == "outputrate") {
            eq(section, label, r[2], format::format_output_rate(opt_bits(r[1]), c));
        } else if (fn == "dropped") {
            eq_i(section, label, to_i(r[2]), format::total_dropped_events(snapshots[r[1]]));
        } else if (fn == "counts") {
            eq(section, label, r[3], format::format_event_counts(snapshots[r[1]], to_b(r[2]), c));
        } else if (fn == "maxrate") {
            eq(section, label, r[4], format::format_maximum_rate(snapshots[r[1]], opt_bits(r[2]), to_b(r[3]), c));
        } else if (fn == "cells") {
            const engine::PlaybackSnapshot& s = snapshots[r[1]];
            format::ConfiguredRateInputs in;
            in.per_note_interval_gate_enabled = r[2][0] == '1';
            in.delayed_note_off_enabled = r[2][1] == '1';
            in.note_attack_limit_enabled = r[2][2] == '1';
            in.output_rate_limit_enabled = r[2][3] == '1';
            in.engine_processing_microseconds = to_i(r[3]);
            in.engine_events_per_second = to_i(r[4]);
            format::StatisticsText t = format::format_statistics(s, in, opt_bits(r[7]), opt_bits(r[6]), opt_bits(r[5]), to_b(r[8]), c);
            eq(section, label + " timeline", r[9], t.timeline_output);
            eq(section, label + " queue", r[10], t.queue);
            eq(section, label + " maximum rate", r[11], t.maximum_rate);
            eq(section, label + " output rate", r[12], t.output_rate);
            eq(section, label + " events", r[13], t.events);
            eq(section, label + " speed", r[14], t.effective_speed);
            eq(section, label + " max lag", r[15], t.maximum_lag);
            eq(section, label + " lag", r[16], t.current_lag);
        } else if (fn == "analysis") {
            const engine::PlaybackSnapshot& s = snapshots[r[1]];
            eq(section, label + " queue", r[2], format::format_analysis_queue(s, c));
            eq(section, label + " lag", r[3], format::format_analysis_lag(s, c));
        } else if (fn == "pressure") {
            bool virtualQueue = to_b(r[1]);
            bool age = to_b(r[2]);
            eq(section, label, r[5], format::format_queue_pressure_text(virtualQueue, age, to_i(r[3]), to_i(r[4]), false, c));
            eq(section, label + " compact", r[6], format::format_queue_pressure_text(virtualQueue, age, to_i(r[3]), to_i(r[4]), true, c));
        } else if (fn == "color") {
            format::PressureColor color = format::choose_pressure_color(bits_to_double(r[1]), to_i(r[2]) == 1);
            const char* names[] = { "Low", "Medium", "High", "OverLimit" };
            eq(section, label, r[3], names[static_cast<int>(color)]);
            eq(section, label + " rgb", r[4], rgb_text(format::pressure_color_rgb(color)));
        } else if (fn == "palette") {
            eq(section, "palette background", r[1], rgb_text(format::kPressureBackgroundRgb));
            eq(section, "palette outline", r[2], rgb_text(format::kPressureOutlineRgb));
        } else if (fn == "stopwatchfrequency") {
            counts[fn] = 1;
        } else if (fn == "stopwatch") {
            // The reference ran with the machine's Stopwatch.Frequency (stored in the 'stopwatchfrequency' row).
            int64_t frequency = 0;
            for (size_t k = 1; k < rows.size(); ++k)
                if (rows[k][0] == "stopwatchfrequency") frequency = to_i(rows[k][1]);
            eq_i(section, label + " " + r[1], to_i(r[2]), format::stopwatch_ticks_to_microseconds(to_i(r[1]), frequency));
        } else {
            fail(section, "unknown row kind " + fn);
        }
    }
    int total = 0;
    for (std::map<std::string, int>::const_iterator it = counts.begin(); it != counts.end(); ++it) total += it->second;
    std::printf("  %s: %d rows, %d function kinds\n", section.c_str(), total, static_cast<int>(counts.size()));
}

// ---- slider, scrub and timeline mappings ----------------------------------------------------------

struct Compare {
    std::string section;
    std::vector<int64_t> expected;
    size_t index = 0;
    bool ok = true;

    explicit Compare(const std::string& name) : section(name)
    {
        ok = read_values(name + ".txt", expected);
    }
    void next(int64_t actual, const std::string& input)
    {
        if (!ok) return;
        if (index >= expected.size()) {
            fail(section, "table is shorter than the grid (input " + input + ")");
            ++index;
            return;
        }
        eq_i(section, "line " + std::to_string(index + 1) + " input " + input, expected[index], actual);
        ++index;
    }
    void finish()
    {
        if (ok && index != expected.size())
            fail(section, "grid has " + std::to_string(index) + " inputs, table has " + std::to_string(expected.size()));
        std::printf("  %s: %d values\n", section.c_str(), static_cast<int>(index));
    }
};

void test_sliders()
{
    {
        Compare t("slider-microseconds");
        for (int s = 0; s <= 10000; ++s) t.next(app::slider_to_microseconds(s), std::to_string(s));
        t.finish();
    }
    {
        Compare t("microseconds-slider");
        for (int64_t v = -3; v <= 6000; ++v) t.next(app::microseconds_to_slider(v), std::to_string(v));
        for (int s = 0; s <= 10000; ++s) {
            int64_t m = app::slider_to_microseconds(s);
            t.next(app::microseconds_to_slider(m), std::to_string(m));
            if (s > 6000 && s % 3 == 0) {
                t.next(app::microseconds_to_slider(m - 1), std::to_string(m - 1));
                t.next(app::microseconds_to_slider(m + 1), std::to_string(m + 1));
            }
        }
        for (int64_t i = 0;; ++i) {
            int64_t v = 5000 + i * i;
            if (v > 1100000) break;
            t.next(app::microseconds_to_slider(v), std::to_string(v));
        }
        t.finish();
    }
    {
        Compare t("slider-bitrate");
        for (int s = 0; s <= 10000; ++s) t.next(app::slider_to_bitrate(s), std::to_string(s));
        t.finish();
    }
    {
        Compare t("bitrate-slider");
        for (int64_t v = -5; v <= 300; ++v) t.next(app::bitrate_to_slider(v), std::to_string(v));
        for (int s = 0; s <= 10000; ++s) {
            int64_t b = app::slider_to_bitrate(s);
            t.next(app::bitrate_to_slider(b), std::to_string(b));
            if (s % 10 == 0) {
                t.next(app::bitrate_to_slider(b - 1), std::to_string(b - 1));
                t.next(app::bitrate_to_slider(b + 1), std::to_string(b + 1));
            }
        }
        for (int64_t v = 100; v <= 200000000; v += std::max<int64_t>(1, v / 200)) t.next(app::bitrate_to_slider(v), std::to_string(v));
        t.finish();
    }
    {
        Compare t("slider-eventrate");
        for (int s = 0; s <= 10000; ++s) t.next(app::slider_to_event_rate(s), std::to_string(s));
        t.finish();
    }
    {
        Compare t("eventrate-slider");
        for (int64_t v = -3; v <= 3000; ++v) t.next(app::event_rate_to_slider(v), std::to_string(v));
        for (int s = 0; s <= 10000; ++s) {
            int64_t b = app::slider_to_event_rate(s);
            t.next(app::event_rate_to_slider(b), std::to_string(b));
            if (s % 10 == 0) {
                t.next(app::event_rate_to_slider(b - 1), std::to_string(b - 1));
                t.next(app::event_rate_to_slider(b + 1), std::to_string(b + 1));
            }
        }
        for (int64_t v = 100; v <= 20000000; v += std::max<int64_t>(1, v / 200)) t.next(app::event_rate_to_slider(v), std::to_string(v));
        t.finish();
    }
    {
        Compare a("processing-eventrate");
        Compare b("eventrate-processing");
        for (int64_t v = -3; v <= 2100; ++v) {
            a.next(app::processing_to_event_rate(v), std::to_string(v));
            b.next(app::event_rate_to_processing(v), std::to_string(v));
        }
        for (int64_t v = 2100; v <= 2000000; v += std::max<int64_t>(1, v / 50)) {
            a.next(app::processing_to_event_rate(v), std::to_string(v));
            b.next(app::event_rate_to_processing(v), std::to_string(v));
        }
        a.finish();
        b.finish();
    }
    {
        Compare t("track-point");
        const int ranges[][2] = { { 0, 10000 }, { 0, 100 }, { 5, 9 }, { 0, 1 }, { 0, 0 }, { 3, 2 }, { -5, 5 } };
        const int widths[] = { -1, 0, 1, 2, 3, 10, 17, 18, 19, 40, 100, 299, 300, 801 };
        for (size_t ri = 0; ri < 7; ++ri)
            for (size_t wi = 0; wi < 14; ++wi) {
                int step = widths[wi] <= 40 ? 1 : 3;
                for (int x = -10; x <= widths[wi] + 10; x += step)
                    t.next(app::value_from_track_point(x, widths[wi], ranges[ri][0], ranges[ri][1]),
                        std::to_string(x) + "," + std::to_string(widths[wi]));
            }
        t.finish();
    }
}

std::vector<int64_t> scrub_pixels()
{
    std::vector<int64_t> list = { -2000001, -2000000, -1000001, -1000000, -999999, -100000, -10000, -5001, -5000, -1000, -501, -500, -100, -50 };
    for (int64_t p = -40; p <= 40; ++p) list.push_back(p);
    const int64_t more[] = { 50, 100, 499, 500, 501, 1000, 5000, 5001, 10000, 100000, 999999, 1000000, 1000001, 2000000, 2000001 };
    for (size_t i = 0; i < sizeof more / sizeof more[0]; ++i) list.push_back(more[i]);
    return list;
}

void scrub_table(const std::string& name, const std::vector<int>& starts, const std::vector<int>& dense,
    const std::function<int(int, int64_t)>& map)
{
    Compare t(name);
    std::vector<int64_t> pixels = scrub_pixels();
    for (size_t i = 0; i < starts.size(); ++i)
        for (size_t p = 0; p < pixels.size(); ++p)
            t.next(map(starts[i], pixels[p]), std::to_string(starts[i]) + "," + std::to_string(pixels[p]));
    for (size_t i = 0; i < dense.size(); ++i)
        for (int64_t p = -700; p <= 700; ++p) t.next(map(dense[i], p), std::to_string(dense[i]) + "," + std::to_string(p));
    t.finish();
}

void test_scrubs()
{
    scrub_table("scrub-rate-processing",
        { 0, 1, 2, 3, 10, 100, 1000, 4999, 5000, 5001, 5002, 6000, 10000, 50000, 123456, 500000, 999999, 1000000, 1000001, -1 },
        { 0, 5000 }, [](int s, int64_t p) { return app::map_rate_scrub_value(ServiceDurationMode::ProcessingTime, s, p); });
    scrub_table("scrub-rate-bitrate",
        { 0, 1, 50, 99, 100, 101, 300, 1000, 31250, 38400, 115200, 1000000, 12345678, 99999999, 100000000, 100000001 },
        { 99, 31250 }, [](int s, int64_t p) { return app::map_rate_scrub_value(ServiceDurationMode::MidiBitrate, s, p); });
    scrub_table("scrub-rate-eventrate",
        { 0, 1, 2, 50, 99, 100, 101, 500, 1000, 9999, 10000, 100000, 1234567, 9999998, 9999999, 10000000 },
        { 50, 100 }, [](int s, int64_t p) { return app::map_rate_scrub_value(ServiceDurationMode::EventsPerSecond, s, p); });
    scrub_table("scrub-queue",
        { -3, 0, 1, 2, 3, 10, 100, 250, 499, 500, 501, 502, 1000, 2000, 10000, 50000, 123456, 999999, 1000000, 1000001 },
        { 500, 1 }, app::map_queue_scrub_value);
    scrub_table("scrub-queue-age",
        { -5, 0, 1, 10, 249, 250, 251, 1000, 100000, 999999, 1000000, 1000001, 5000000, 100000000, 1799999999, 1800000000, 1800000001 },
        { 1000000, 1000 }, app::map_queue_age_scrub_value);
}

// DD-104: the logarithmic pointer feel of the scrub boxes (limits as v1's: queue 1..1,000,000, waiting time
// 1..1,800,000,000, processing time 0..1,000,000, bitrate 1..100,000,000, events/s 0..9,999,999).
void test_log_scrub()
{
    struct Range { const char* name; int lo, hi; } ranges[] = {
        { "queue", 1, 1000000 }, { "age", 1, 1800000000 }, { "processing", 0, 1000000 },
        { "bitrate", 1, 100000000 }, { "eventrate", 0, 9999999 } };
    for (size_t r = 0; r < sizeof ranges / sizeof ranges[0]; ++r) {
        const std::string sec = std::string("log-scrub-") + ranges[r].name;
        const int lo = ranges[r].lo, hi = ranges[r].hi;
        int previous = lo;
        int firstTop = -1;
        bool monotonic = true, inRange = true, steady = true;
        int lastStep = 0;
        for (int p = 0; p <= 4000; ++p) {
            int v = app::log_scrub_value(lo, p, lo, hi);
            if (v < previous) monotonic = false;
            if (v < lo || v > hi) inRange = false;
            if (firstTop < 0 && v == hi) firstTop = p;
            int step = v - previous;
            if (p > 1 && step + 1 < lastStep && v < hi) steady = false;   // steps never shrink (rounding tolerance 1)
            lastStep = step;
            previous = v;
        }
        check(sec, monotonic, "non-decreasing with pointer travel");
        check(sec, inRange, "always within the limits");
        check(sec, steady, "steps get steadily coarser");
        check(sec, firstTop > 0 && firstTop < 4000, "reaches the upper limit within 4000 pixels");
        eq_i(sec, "reaches the upper limit", hi, app::log_scrub_value(lo, 1000000, lo, hi));
        eq_i(sec, "reaches the lower limit", lo, app::log_scrub_value(hi, -1000000, lo, hi));
        eq_i(sec, "0 pixels keeps the start", lo, app::log_scrub_value(lo, 0, lo, hi));
        eq_i(sec, "0 pixels keeps a high start", hi, app::log_scrub_value(hi, 0, lo, hi));
        check(sec, app::log_scrub_value(lo, 3, lo, hi) == lo + 1, "one unit up from the lower limit within 3 pixels");
        int mid = lo + (hi - lo) / 7;
        for (int p = -300; p <= 300; p += 25)
            if (app::log_scrub_value(mid, p, lo, hi) != app::log_scrub_value(mid, p, lo, hi)) check(sec, false, "deterministic");
        // round trip: out by p pixels and back by p pixels returns to the start (the mapping is relative to the start)
        for (int p = 1; p <= 400; p += 37) {
            int out = app::log_scrub_value(mid, p, lo, hi);
            int back = app::log_scrub_value(mid, p - p, lo, hi);
            check(sec, back == mid && out >= mid, "round trip returns the start value");
        }
    }
    eq_i("log-scrub-queue", "1 to 2 in 3 pixels", 2, app::log_scrub_value(1, 3, 1, 1000000));
    check("log-scrub-queue", app::log_scrub_value(1, 2, 1, 1000000) <= 2, "1 to 2 within a few pixels");
    check("log-scrub-queue", app::log_scrub_value(2, 6, 1, 1000000) >= 3, "2 to 3 within a few more pixels");
    eq_i("log-scrub-age", "1 to 2 in 3 pixels", 2, app::log_scrub_value(1, 3, 1, 1800000000));
    eq_i("log-scrub-processing", "0 to 1 in 3 pixels", 1, app::log_scrub_value(0, 3, 0, 1000000));
    // a start of 1000 goes up a visibly coarser step per pixel than a start of 2
    check("log-scrub-queue", app::log_scrub_value(1000, 1, 1, 1000000) - 1000 > app::log_scrub_value(2, 1, 1, 1000000) - 2,
        "coarser further up");
    // going out and back along the cumulative travel is stable (same start, the same travel gives the same value)
    check("log-scrub-queue", app::log_scrub_value(5000, 100, 1, 1000000) == app::log_scrub_value(5000, 100, 1, 1000000),
        "same travel, same value");
}

void test_timeline()
{
    {
        std::vector<Row> rows;
        if (read_rows("timeline-position.txt", rows)) {
            for (size_t i = 0; i < rows.size(); ++i) {
                int x = static_cast<int>(to_i(rows[i][3]));
                int left = static_cast<int>(to_i(rows[i][4]));
                int width = static_cast<int>(to_i(rows[i][5]));
                int64_t duration = to_i(rows[i][1]);
                eq_i("timeline-position", "line " + std::to_string(i + 1), to_i(rows[i][6]),
                    app::timeline_position_from_x(x, left, width, duration));
            }
            std::printf("  timeline-position: %d rows\n", static_cast<int>(rows.size()));
        }
    }
    {
        std::vector<Row> rows;
        if (read_rows("timeline-keys.txt", rows)) {
            std::map<std::string, app::TimelineKey> keys;
            keys["Home"] = app::TimelineKey::Home;
            keys["End"] = app::TimelineKey::End;
            keys["Left"] = app::TimelineKey::Left;
            keys["Right"] = app::TimelineKey::Right;
            keys["PageUp"] = app::TimelineKey::PageUp;
            keys["PageDown"] = app::TimelineKey::PageDown;
            for (size_t i = 0; i < rows.size(); ++i)
                eq_i("timeline-keys", rows[i][0] + " " + rows[i][1] + "/" + rows[i][2], to_i(rows[i][3]),
                    app::timeline_key_target(keys[rows[i][0]], to_i(rows[i][1]), to_i(rows[i][2])));
            std::printf("  timeline-keys: %d rows\n", static_cast<int>(rows.size()));
        }
    }
    check("timeline", app::clamp_timeline_position(-5, 100) == 0 && app::clamp_timeline_position(500, 100) == 100 &&
        app::clamp_timeline_duration(-3) == 0, "timeline clamps");
    check("timeline", app::timeline_fill_width(300, 50, 100) == 150 && app::timeline_fill_width(300, 5, 0) == 0, "fill width");
}

void test_scale_and_fonts()
{
    const int canonical[] = { -50, -17, -8, -4, -3, -1, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 14, 16, 18, 20, 24, 28, 32, 40, 48, 64, 100, 235, 640 };
    {
        Compare t("scale-metric");
        for (int percent = 50; percent <= 200; ++percent)
            for (size_t i = 0; i < sizeof canonical / sizeof canonical[0]; ++i)
                t.next(app::scale_metric(canonical[i], percent), std::to_string(canonical[i]) + "@" + std::to_string(percent));
        t.finish();
    }
    {
        Compare t("scale-metric-min1");
        for (int percent = 50; percent <= 200; ++percent)
            for (size_t i = 0; i < sizeof canonical / sizeof canonical[0]; ++i)
                t.next(app::scale_metric_min1(canonical[i], percent), std::to_string(canonical[i]) + "@" + std::to_string(percent));
        t.finish();
    }
    std::vector<Row> rows;
    if (read_rows("ui-font.txt", rows)) {
        for (size_t i = 0; i < rows.size(); ++i) {
            float canonicalPoints = bits_to_float(rows[i][1]);
            int percent = static_cast<int>(to_i(rows[i][2]));
            app::UiFontChoice choice = app::ui_font_choice(canonicalPoints, percent);
            std::string label = rows[i][0] + " " + rows[i][1] + " @" + rows[i][2];
            eq("ui-font", label + " family", rows[i][3], app::ui_font_family(rows[i][0] == "mono", choice.small_family));
            eq("ui-font", label + " points", rows[i][4], hex32(float_to_bits(choice.points)));
        }
        std::printf("  ui-font: %d rows\n", static_cast<int>(rows.size()));
    }
}

// ---- ScrubOrTypeTextBox -------------------------------------------------------------------------------

void configure_kind(app::ScrubField& f, const std::string& kind)
{
    if (kind == "numeric") f.configure_numeric(1234, 0, 1000000, 1, 4, 1, 2);
    else if (kind == "channel") f.configure(5, 0, 127, 1, 1, 4, 1, 8, false, false);
    else if (kind == "offset0") f.configure(5, 0, 127, 0, 1, 4, 1, 8, false, false);
    else f.configure(0, 0, 1, 0, 1, 1, 1, 1, false, false);
}

void test_scrub_parse()
{
    const char* cultures[] = { "en-US", "de-DE" };
    for (size_t k = 0; k < 2; ++k) {
        std::string section = std::string("scrub-parse ") + cultures[k];
        std::vector<Row> rows;
        if (!read_rows(std::string("scrub-parse-") + cultures[k] + ".txt", rows)) return;
        NumberCulture c = culture_from_row(rows[0]);
        std::map<std::string, app::ScrubField> fields;
        const char* kinds[] = { "numeric", "channel", "toggle" };
        for (size_t i = 0; i < 3; ++i) configure_kind(fields[kinds[i]], kinds[i]);
        int parseRows = 0;
        for (size_t i = 1; i < rows.size(); ++i) {
            const Row& r = rows[i];
            app::ScrubField& f = fields[r[1]];
            if (r[0] == "parse") {
                int value = 0;
                bool ok = f.try_parse_editable(r[2], value, c);
                ++parseRows;
                std::string label = r[1] + " \"" + show(r[2]) + "\"";
                if (r[3] == "1" && !r[2].empty() && r[2][r[2].size() - 1] == '\0') {
                    // DD-042: v1's .NET parser accepted NUL characters after the number; v2 refuses them.
                    eq(section, label + " ok (DD-042: v1 accepted trailing NUL characters)", "0", ok ? "1" : "0");
                } else {
                    eq(section, label + " ok", r[3], ok ? "1" : "0");
                    eq_i(section, label + " value", to_i(r[4]), value);
                }
            } else if (r[0] == "format") {
                eq(section, r[1] + " format " + r[2], r[3], f.format_editable(static_cast<int>(to_i(r[2])), c));
            } else if (r[0] == "flat") {
                f.set_value(static_cast<int>(to_i(r[2])));
                eq(section, r[1] + " flat " + r[2], r[3], f.flat_text(c));
            }
        }
        std::printf("  %s: %d parse cases\n", section.c_str(), parseRows);
    }
    // try_parse_int32 facts (also covered by the tables)
    int32_t v = 0;
    check("parse", app::try_parse_int32("1,234", true, v) && v == 1234, "thousands parse");
    check("parse", !app::try_parse_int32("1,234", false, v), "no thousands");
    check("parse", app::try_parse_int32("-2147483648", false, v) && v == INT32_MIN, "int32 min");
    check("parse", !app::try_parse_int32("2147483648", false, v), "int32 overflow");
    check("parse", app::trim_net("\xC2\xA0 x \xE2\x80\x83") == "x", "trim");
}

struct ScriptBox {
    app::ScrubField f;
    std::string text;
    std::string error;
    bool typing = false;
    std::function<int(int, int64_t)> mapping;

    void set_flat()
    {
        if (!typing) text = f.flat_text();
    }
    // RequestValue as the control runs it (typing flag as it is at the call).
    void request(int value)
    {
        app::ScrubField::Change change = f.request_value(value);
        if (!change.changed) return;
        error.clear();
        set_flat();
    }
    void exit_typing()
    {
        typing = false;
        text = f.flat_text();
    }
};

std::function<int(int, int64_t)> mapping_by_name(const std::string& name)
{
    if (name == "queue") return app::map_queue_scrub_value;
    if (name == "age") return app::map_queue_age_scrub_value;
    if (name == "rate0") return [](int s, int64_t p) { return app::map_rate_scrub_value(ServiceDurationMode::ProcessingTime, s, p); };
    if (name == "rate1") return [](int s, int64_t p) { return app::map_rate_scrub_value(ServiceDurationMode::MidiBitrate, s, p); };
    if (name == "rate2") return [](int s, int64_t p) { return app::map_rate_scrub_value(ServiceDurationMode::EventsPerSecond, s, p); };
    return std::function<int(int, int64_t)>();
}

void test_scrub_scripts()
{
    std::vector<Row> rows;
    if (!read_rows("scrub-scripts.txt", rows)) return;
    std::unique_ptr<ScriptBox> box;
    std::string scenario;
    int ops = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] == "scenario") {
            box.reset(new ScriptBox());
            scenario = r[1];
            const std::string& kind = r[2];
            int value = static_cast<int>(to_i(r[3])), minimum = static_cast<int>(to_i(r[4])), maximum = static_cast<int>(to_i(r[5]));
            int cu = static_cast<int>(to_i(r[6])), cp = static_cast<int>(to_i(r[7])), fu = static_cast<int>(to_i(r[8])), fp = static_cast<int>(to_i(r[9]));
            int offset = static_cast<int>(to_i(r[10])), increment = static_cast<int>(to_i(r[11]));
            if (kind == "numeric") {
                box->f.configure_numeric(value, minimum, maximum, cu, cp, fu, fp);
                box->f.set_numeric_scrub_mapping(mapping_by_name(r[12]));
                box->f.set_increment(increment);
                box->f.set_thousands_separator(true);
            } else {
                box->f.configure(value, minimum, maximum, offset, cu, cp, fu, fp, false, false);
            }
            box->text = box->f.flat_text();
            continue;
        }
        // op row: op, args..., value, forced, typing, error, text
        const std::string& op = r[0];
        size_t argCount = r.size() - 6;
        std::string label = scenario + " op #" + std::to_string(i) + " " + op;
        ScriptBox& b = *box;
        if (op == "scrub") {
            std::optional<int> requested = b.f.scrub(static_cast<int>(to_i(r[1])), to_b(r[2]));
            if (requested.has_value()) b.request(*requested);
        } else if (op == "begin") {
            b.f.start_scrubbing();
        } else if (op == "end") {
            b.f.end_gesture(false);
            b.set_flat();
        } else if (op == "key") {
            bool up = r[1] == "up";
            if (b.f.numeric_only() && !b.typing) b.request(b.f.step_value(up));
            else if (b.typing) {
                b.text = b.f.adjust_typed_text(b.text, up ? 1 : -1);
                b.error.clear();
            }
        } else if (op == "type") {
            b.f.end_gesture(false);
            b.set_flat();
            b.typing = true;
            b.text = b.f.begin_typing();
        } else if (op == "commit") {
            app::ScrubField::CommitResult result = b.f.commit_typed(r[1], r[2] == "1");
            if (!result.accepted) {
                b.error = result.error;
            } else if (result.request) {
                b.request(result.value);   // still typing here, as in the control
            } else {
                b.error.clear();
            }
            b.exit_typing();
        } else if (op == "arrow") {
            if (b.typing) {
                b.text = b.f.adjust_typed_text(b.text, r[1] == "up" ? 1 : -1);
                b.error.clear();
            }
        } else if (op == "escape") {
            if (b.typing) {
                b.error.clear();
                b.f.abandon_typing();
                b.exit_typing();
            }
            b.f.end_gesture(false);
            b.set_flat();
        } else if (op == "request") {
            b.request(static_cast<int>(to_i(r[1])));
        } else {
            fail("scrub-scripts", "unknown op " + op);
            continue;
        }
        ++ops;
        eq_i("scrub-scripts", label + " value", to_i(r[argCount + 1]), b.f.value());
        eq_i("scrub-scripts", label + " forced", to_i(r[argCount + 2]), b.f.forced() ? 1 : 0);
        eq_i("scrub-scripts", label + " typing", to_i(r[argCount + 3]), b.typing ? 1 : 0);
        eq("scrub-scripts", label + " error", r[argCount + 4], b.error);
        eq("scrub-scripts", label + " text", r[argCount + 5], b.text);
    }
    std::printf("  scrub-scripts: %d operations\n", ops);
}

// ---- effective speed / output rate ---------------------------------------------------------------------

std::string opt_hex(const std::optional<double>& value)
{
    if (!value.has_value()) return "null";
    uint64_t bits;
    std::memcpy(&bits, &*value, sizeof bits);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(bits));
    return buf;
}

void test_speed_windows()
{
    {
        std::vector<Row> rows;
        if (read_rows("speed-window.txt", rows)) {
            for (size_t i = 0; i < rows.size(); ++i) {
                const Row& r = rows[i];
                if (r[0] == "window") {
                    int64_t w = to_i(r[1]);
                    eq("speed-window", "valid " + r[1], r[2], app::EffectivePlaybackSpeed::is_valid_window(w) ? "1" : "0");
                    app::EffectivePlaybackSpeed speed;
                    eq("speed-window", "set " + r[1], r[3], speed.set_window(w) ? "ok" : "E");
                }
                // The "parse" rows of v1's table test its settings-file reader; v2 keeps no settings file (DD-026).
            }
        }
    }
    {
        std::vector<Row> rows;
        if (read_rows("effective-speed.txt", rows)) {
            app::EffectivePlaybackSpeed speed;
            int adds = 0;
            for (size_t i = 0; i < rows.size(); ++i) {
                const Row& r = rows[i];
                if (r[0] == "window") {
                    speed = app::EffectivePlaybackSpeed();
                    speed.set_window(to_i(r[1]));
                } else if (r[0] == "set") {
                    speed.set_window(to_i(r[1]));
                } else {
                    std::optional<double> result = speed.add(to_i(r[1]), to_i(r[2]), to_i(r[3]), to_i(r[4]), to_b(r[5]), to_i(r[6]));
                    eq("effective-speed", "row " + std::to_string(i + 1), r[7], opt_hex(result));
                    ++adds;
                }
            }
            std::printf("  effective-speed: %d samples\n", adds);
        }
    }
    {
        std::vector<Row> rows;
        if (read_rows("output-rate.txt", rows)) {
            app::RollingOutputRate rate;
            int adds = 0;
            for (size_t i = 0; i < rows.size(); ++i) {
                const Row& r = rows[i];
                if (r[0] == "run") rate = app::RollingOutputRate();
                else if (r[0] == "restart") rate.restart_window();
                else if (r[0] == "reset") rate.reset();
                else {
                    std::optional<double> result = rate.add(to_i(r[1]), to_i(r[2]));
                    eq("output-rate", "row " + std::to_string(i + 1), r[3], opt_hex(result));
                    eq("output-rate", "maximum row " + std::to_string(i + 1), r[4], opt_hex(rate.maximum_observed()));
                    ++adds;
                }
            }
            std::printf("  output-rate: %d samples\n", adds);
        }
    }
}

void test_statistics_state()
{
    app::LiveStatistics stats;
    engine::PlaybackSnapshot s;
    s.state = engine::PlaybackState::Playing;
    int64_t t = 1000000;
    app::StatisticsSample sample = stats.update(s, t);
    check("statistics", !sample.overflow_pulse && sample.synchronized, "first sample is synchronized, no pulse");
    s.dropped_events = 5;
    t += 50000;
    sample = stats.update(s, t);
    check("statistics", sample.overflow_pulse && sample.total_dropped == 5, "drop starts the pulse");
    t += 799999;
    check("statistics", stats.update(s, t).overflow_pulse, "pulse lasts 800 ms");
    t += 1;
    check("statistics", !stats.update(s, t).overflow_pulse, "pulse ends");
    s.state = engine::PlaybackState::Stopped;
    t += 1000;
    sample = stats.update(s, t);
    check("statistics", !sample.effective_speed.has_value() && !sample.output_rate.has_value(), "no rates while stopped");
    stats.reset();
    check("statistics", !stats.output_rate().maximum_observed().has_value(), "reset clears the maximum");
    s.processing_mode = engine::ProcessingMode::OutputRateLimit;
    check("statistics", !app::statistics_synchronized(s), "gates are never synchronized");
    s.processing_mode = engine::ProcessingMode::Queue;
    s.outstanding_events = 1;
    check("statistics", !app::statistics_synchronized(s), "backlog is not synchronized");
    app::QueuePressureInput in = app::queue_pressure_input(s, true, false, false, false, false, false, 100);
    check("statistics", in.limited && in.occupied == 1 && in.limit == 100 && !in.virtual_queue && !in.age_pressure, "pressure input");
    in = app::queue_pressure_input(s, true, true, false, false, false, false, 100);
    check("statistics", !in.limited, "gates hide the bar");
    s.queue_age_microseconds = -4;
    s.queue_age_limit_microseconds = 0;
    in = app::queue_pressure_input(s, true, false, false, false, false, true, 100);
    check("statistics", in.age_pressure && in.occupied == 0 && in.limit == 1, "age pressure clamps");
    check("statistics", app::speed_window_presets().size() == 5 && app::speed_window_presets()[4].microseconds == 1500000, "speed presets");
    check("statistics", app::speed_window_dialog_initial_ms(0) == 250.0 && app::speed_window_dialog_initial_ms(10000000) == 10000.0 &&
        app::speed_window_dialog_initial_ms(30000) == 30.0, "dialog start");
    check("statistics", app::speed_window_from_dialog_ms(30.0) == 30000 && app::speed_window_from_dialog_ms(1500.0) == 1500000, "dialog result");
    // queue pressure tooltip = the bar text, the explanation, the purple note
    std::string tip = format::queue_pressure_tooltip(true, false, 5, 10);
    check("statistics", tip.find("Virtual 5 / 10 \xE2\x80\x94 50%\r\nVirtual pressure uses") == 0 &&
        tip.find("\r\nPurple means protected pending work has exceeded the configured soft limit.") != std::string::npos, "pressure tooltip");
}

// steady playback at exactly 100% with notes playing. Now and then a refresh catches one event still
// outstanding (or a moment of lag), so that sample is unsynchronized and its frontier is the last event sent, a few
// milliseconds behind the intended timeline. The statistic must keep measuring: never "-" once the window has
// filled, and every value close to the true 100%. Before the fix each such sample restarted the window: "-" for
// about 100 ms, then values from two or three samples.
void test_effective_speed_steady()
{
    const int64_t windows[] = { 250000, 100000, 500000, 1500000 };
    for (int64_t window : windows) {
        app::LiveStatistics stats;
        stats.effective_speed().set_window(window);
        engine::PlaybackSnapshot s;
        s.state = engine::PlaybackState::Playing;
        s.processing_mode = engine::ProcessingMode::Queue;
        uint32_t random = 12345;
        const int64_t start = 5000000;
        const int64_t eventSpacing = 7000;   // a note event every 7 ms of song time
        int64_t sampleTime = start;
        int samples = 0, dashes = 0, unsynchronized = 0;
        double lowest = 1e9, highest = -1e9;
        while (sampleTime - start < 20000000) {
            random = random * 1103515245u + 12345u;
            sampleTime += 12000 + static_cast<int64_t>((random >> 16) % 9000);   // refreshes 12-21 ms apart
            int64_t song = sampleTime - start;                                    // exactly 100%
            int64_t lastSent = song / eventSpacing * eventSpacing;
            bool caught = ((random >> 8) % 5) == 0;   // one refresh in five sees an event still outstanding
            s.playback_microseconds = song;
            s.intended_timeline_microseconds = song;
            s.outstanding_events = caught ? 1 : 0;
            s.current_lag_microseconds = caught && ((random >> 4) % 2) ? 300 : 0;
            s.last_dispatched_timeline_microseconds = caught ? lastSent - eventSpacing : lastSent;
            s.effective_speed_frontier_microseconds = s.last_dispatched_timeline_microseconds;
            s.processed_events = s.last_dispatched_timeline_microseconds / eventSpacing;
            app::StatisticsSample sample = stats.update(s, sampleTime);
            if (!sample.synchronized) unsynchronized++;
            if (song < window + 100000) continue;   // the window is still filling
            samples++;
            if (!sample.effective_speed.has_value()) { dashes++; continue; }
            lowest = std::min(lowest, *sample.effective_speed);
            highest = std::max(highest, *sample.effective_speed);
        }
        std::printf("  steady 100%% (window %lld ms): %d samples, %d unsynchronized, %d dashes, %.2f%% .. %.2f%%\n",
            static_cast<long long>(window / 1000), samples, unsynchronized, dashes, lowest, highest);
        std::string w = std::to_string(window / 1000) + " ms";
        check("effective-speed-steady", unsynchronized > 100, w + ": the script really has unsynchronized refreshes");
        check("effective-speed-steady", dashes == 0, w + ": no \"-\" while playing steadily");
        // One refresh in five lags by up to one event spacing: a real dip, whose weight shrinks as the window grows.
        double tolerance = 2500000.0 / static_cast<double>(window);   // 25% at 100 ms, 10% at 250 ms, 1.7% at 1.5 s
        check("effective-speed-steady", lowest >= 100.0 - tolerance && highest <= 100.0 + tolerance,
            w + ": values stay close to 100%");
    }
}

// v2's Help is its own text (UD-008 resolved), not v1's. The test checks what must hold for every topic and that the
// subjects v2 changed are explained, using the register's wording for the names the user sees.
void test_help()
{
    std::vector<Row> titles;
    const char* names[] = { "Overview", "FileAndOutput", "RateModel", "QueueAndOverflow", "Playback", "Analysis", "Statistics", "Channels" };
    // The topic titles and their order are v1's: the F1 mapping and the list box depend on them.
    if (read_rows("help-titles.txt", titles)) {
        for (int i = 0; i < app::kHelpTopicCount; ++i) {
            eq("help", std::string("title ") + names[i], titles[static_cast<size_t>(i)][1], app::help_topic_title(static_cast<app::HelpTopic>(i)));
            eq("help", std::string("title key ") + names[i], names[i], titles[static_cast<size_t>(i)][0]);
        }
    }
    // Phrases each topic must contain (names of menu items, choices and windows exactly as the program shows them).
    const char* const required[8][6] = {
        /* Overview */ { "Application scale", "Borderless main window", "Integrated header", "Auto-hide overlay", "remembers", "settings.ini" },
        /* FileAndOutput */ { "Direct WinMM driver access", "Track routing", "Turn routing off", "KDMAPI", "None", nullptr },
        /* RateModel */ { "Per-note interval gate", "Delayed NoteOff", "Note start rate gate", "Maximum output rate", "Events per second", nullptr },
        /* QueueAndOverflow */ { "Limit queue by waiting time", "Clear buffer and jump to realtime", "Drop oldest complete note", "Drop newest events", "Drop background notes", "Interval polyphony" },
        /* Playback */ { "Chase MIDI state on Play/Seek", "Preserve playback queue on Pause and Seek", "Output-paced timeline", "Direct WinMM", nullptr, nullptr },
        /* Analysis */ { "Include values set in Channels", "Seek to pin", "in the **Resolution** list", nullptr, nullptr, nullptr },
        /* Statistics */ { "Reset statistics", "Effective speed", "Maximum lag", "Current lag", "Events sent / dropped", "Maximum rate" },
        /* Channels */ { "With the keyboard", "**Blue bold** values", "cancels an edit", nullptr, nullptr, nullptr },
    };
    for (int i = 0; i < app::kHelpTopicCount; ++i) {
        std::string text = app::help_text(static_cast<app::HelpTopic>(i), app::HelpPlatform::Windows);
        check("help", !text.empty(), std::string("topic ") + names[i] + " is not empty");
        // The text is markup with "\n" line breaks (a "\r" before one is ignored by the parser); it starts with the topic heading, and
        // every block parses to something non-empty.
        std::vector<app::HelpBlock> blocks = app::parse_help_markup(text);
        check("help", !blocks.empty() && blocks[0].kind == app::HelpBlockKind::Heading &&
            blocks[0].runs[0].text == app::help_topic_title(static_cast<app::HelpTopic>(i)), std::string("topic ") + names[i] + " starts with its heading");
        int longParagraphs = 0, subheadings = 0;
        for (size_t k = 0; k < blocks.size(); ++k) {
            size_t len = 0;
            for (size_t r = 0; r < blocks[k].runs.size(); ++r) len += blocks[k].runs[r].text.size();
            if (blocks[k].kind == app::HelpBlockKind::Paragraph && len > 450) ++longParagraphs;
            if (blocks[k].kind == app::HelpBlockKind::Subheading) ++subheadings;
        }
        check("help", longParagraphs == 0, std::string("topic ") + names[i] + " has no wall-of-text paragraph");
        check("help", subheadings >= 1, std::string("topic ") + names[i] + " has section headings");
        for (int k = 0; k < 6; ++k) {
            if (!required[i][k]) continue;
            check("help", text.find(required[i][k]) != std::string::npos, std::string("topic ") + names[i] + " mentions \"" + required[i][k] + "\"");
        }
        // v1's old overflow names must not come back.
        check("help", text.find("Drop newest or Drop oldest") == std::string::npos, std::string("topic ") + names[i] + " has no v1 overflow names");
        std::printf("  help %s: %d bytes\n", names[i], static_cast<int>(text.size()));
    }
    check("help", app::help_text(static_cast<app::HelpTopic>(99)) == app::help_text(app::HelpTopic::Overview), "out-of-range topic is the overview");

    // The Linux wording (DD-126): same eight topics and titles, ALSA instead of WinMM/KDMAPI, no Windows-only items; checked on every build.
    for (int i = 0; i < app::kHelpTopicCount; ++i) {
        const app::HelpTopic topic = static_cast<app::HelpTopic>(i);
        const std::string fullText = app::help_text(topic, app::HelpPlatform::Linux);
        const std::vector<app::HelpBlock> blocks = app::parse_help_markup(fullText);
        // the synth page's switch "Imitate OmniMIDI's timing" carries that name on Linux too (the label is the
        // user's wording); the Linux text may name the switch, nothing else Windows-only.
        std::string text = fullText;
        for (size_t at; (at = text.find("Imitate OmniMIDI's timing")) != std::string::npos;) text.erase(at, 25);
        check("help-linux", !blocks.empty() && blocks[0].kind == app::HelpBlockKind::Heading &&
            blocks[0].runs[0].text == app::help_topic_title(topic), std::string("topic ") + names[i] + " starts with its heading");
        const char* const windowsOnly[] = { "WinMM", "KDMAPI", "OmniMIDI", "VirtualMIDISynth", "title-bar", "Alt+Space", "Windows", "Borderless", "borderless", "Integrated header", "Auto-hide", "Wavetable", "taskbar" };
        for (const char* word : windowsOnly)
            check("help-linux", text.find(word) == std::string::npos, std::string("topic ") + names[i] + " has no \"" + word + "\" on Linux");
        // Everything the Linux text still describes must stay (the rest of the topic is shared with Windows).
        if (i == static_cast<int>(app::HelpTopic::Channels))
            check("help-linux", text.find("## Presets") != std::string::npos && text.find("With the keyboard") != std::string::npos, "Linux Channels help has the Presets section and the rest"),
            check("help-linux", text.find("## Selecting several channels") != std::string::npos && text.find("## Song values") != std::string::npos && text.find("Save selected") != std::string::npos,
                "Linux Channels help tells how to select several channels, and has the song values");
        if (i == static_cast<int>(app::HelpTopic::Overview) || i == static_cast<int>(app::HelpTopic::FileAndOutput))
            check("help-linux", text.find("ALSA") != std::string::npos, std::string("topic ") + names[i] + " names ALSA");
        if (i != static_cast<int>(app::HelpTopic::Overview) && i != static_cast<int>(app::HelpTopic::FileAndOutput) && i != static_cast<int>(app::HelpTopic::Playback) &&
            i != static_cast<int>(app::HelpTopic::QueueAndOverflow) && i != static_cast<int>(app::HelpTopic::Analysis) &&
            i != static_cast<int>(app::HelpTopic::Statistics))   // Statistics: Shift+F10 is only in the Windows text
            check("help-linux", text == app::help_text(topic, app::HelpPlatform::Windows), std::string("topic ") + names[i] + " is shared with Windows");
    }
    check("help-linux", app::help_text(app::HelpTopic::Statistics, app::HelpPlatform::Linux).find("Shift+F10") == std::string::npos
        && app::help_text(app::HelpTopic::Statistics, app::HelpPlatform::Windows).find("Shift+F10") != std::string::npos, "Shift+F10 for the speed menu: Windows only");
    check("help-linux", app::help_text(app::HelpTopic::FileAndOutput, app::HelpPlatform::Linux).find("Turn routing off") != std::string::npos, "Linux File and output keeps Track routing");
    check("help-linux", app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Linux).find("Output-paced timeline") != std::string::npos, "Linux Playback keeps its options");
    check("help-linux", app::help_text(app::HelpTopic::QueueAndOverflow, app::HelpPlatform::Linux).find("Limit queue by waiting time") != std::string::npos, "Linux Queue keeps its options");
    {   // the Timer mode section is Windows-only (Linux and Android have a fixed 200 us waiter and no menu item)
        const std::string timerHeading = "## Timer mode";
        check("help-timer", app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Windows).find(timerHeading) != std::string::npos, "Windows Playback help has the Timer mode section");
        check("help-timer", app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Linux).find(timerHeading) == std::string::npos, "Linux Playback help leaves out the Timer mode section");
        check("help-timer", app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Android).find(timerHeading) == std::string::npos, "Android Playback help leaves out the Timer mode section");
        for (int i = 0; i < app::kHelpTopicCount; ++i) {
            const auto topic = static_cast<app::HelpTopic>(i);
            check("help-timer", app::help_text(topic, app::HelpPlatform::Linux).find("Timer mode") == std::string::npos, "Linux help names no Timer mode (topic " + std::to_string(i) + ")");
            check("help-timer", app::help_text(topic, app::HelpPlatform::Android).find("Timer mode") == std::string::npos, "Android help names no Timer mode (topic " + std::to_string(i) + ")");
        }
    }
    // The Android wording: same eight topics and titles; file picker, USB MIDI devices and the built-in Sonivox synthesizer, touch, screen-off playback.
    for (int i = 0; i < app::kHelpTopicCount; ++i) {
        const app::HelpTopic topic = static_cast<app::HelpTopic>(i);
        const std::string text = app::help_text(topic, app::HelpPlatform::Android);
        const std::vector<app::HelpBlock> blocks = app::parse_help_markup(text);
        check("help-android", !blocks.empty() && blocks[0].kind == app::HelpBlockKind::Heading &&
            blocks[0].runs[0].text == app::help_topic_title(topic), std::string("topic ") + names[i] + " starts with its heading");
        const char* const notOnAndroid[] = { "WinMM", "KDMAPI", "OmniMIDI", "VirtualMIDISynth", "title-bar", "Alt+Space", "Windows", "Borderless", "borderless", "Integrated header",
            "Auto-hide", "Wavetable", "taskbar", "ALSA", "FluidSynth", "audio** group", "drag one file", "onto the main window", "Right-click", "Ctrl+", "mouse", "keyboard", "Hover", "F1", "Direct WinMM", "menu button" };
        // The event buffer's switch is named after OmniMIDI on every platform; its label alone is allowed.
        std::string scan = text;
        for (const std::string label = "**Imitate OmniMIDI's timing**"; scan.find(label) != std::string::npos;)
            scan.erase(scan.find(label), label.size());
        for (const char* word : notOnAndroid)
            check("help-android", scan.find(word) == std::string::npos, std::string("topic ") + names[i] + " has no \"" + word + "\" on Android");
        // Every topic has phone wording now (the Pages and options sheet, the Live tab tiles, the touch controls).
        check("help-android", text != app::help_text(topic, app::HelpPlatform::Windows), std::string("topic ") + names[i] + " differs from Windows");
    }
    {   // The names of the options and tiles as the phone shows them, and no control that was removed.
        const std::string rate = app::help_text(app::HelpTopic::RateModel, app::HelpPlatform::Android);
        check("help-android", rate.find("Scale note interval by note traffic") != std::string::npos,
            "Android Rate model uses the same name as Windows, Scale note interval by note traffic");
        const std::string stats = app::help_text(app::HelpTopic::Statistics, app::HelpPlatform::Android);
        check("help-android", stats.find("**Reset statistics**") != std::string::npos && stats.find("**Reset stats**") == std::string::npos &&
            stats.find("**Lag current / maximum**") != std::string::npos && stats.find("**Live** tab") != std::string::npos,
            "Android Statistics names the Live tab, Reset statistics and the Lag tile");
        const std::string playback = app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Android);
        check("help-android", playback.find("**TEMPO** button") != std::string::npos && playback.find("Chase MIDI state on Play/Seek") != std::string::npos &&
            playback.find("Preserve playback queue on Pause and Seek") != std::string::npos && playback.find("**MIDI In** row") != std::string::npos,
            "Android Playback names the TEMPO button, the Windows option names and the MIDI In row");
        for (int w = 0; w < app::kHelpTopicCount; ++w) {
            const std::string t = app::help_text(static_cast<app::HelpTopic>(w), app::HelpPlatform::Android);
            // "BASSMIDI" is allowed again: the synth tab describes the separate BASSMIDI Synth app
            const char* const removed[] = { "Rescan", "Open any file", "Playback options...", "(polyphony)" };
            for (const char* word : removed)
                check("help-android", t.find(word) == std::string::npos, std::string("topic ") + names[w] + " has no removed control \"" + word + "\"");
        }
    }
    {   // MIDI In and the few-processor option are described on every platform; the priority sentence is Windows only.
        const char* const platforms[] = { "Windows", "Linux" };
        for (int pf = 0; pf < 2; ++pf) {
            const app::HelpPlatform platform = pf == 0 ? app::HelpPlatform::Windows : app::HelpPlatform::Linux;
            const std::string ov = app::help_text(app::HelpTopic::Overview, platform);
            check("help", ov.find("**MIDI In**") != std::string::npos && ov.find("**Let other programs run while playback is behind**") != std::string::npos,
                std::string(platforms[pf]) + " Overview lists MIDI In and the few-processor option");
        }
        check("help", app::help_text(app::HelpTopic::Overview, app::HelpPlatform::Windows).find("normal instead of above-normal priority") != std::string::npos,
            "Windows Overview says the few-processor option lowers the playback priority");
        check("help", app::help_text(app::HelpTopic::Overview, app::HelpPlatform::Linux).find("priority") == std::string::npos, "Linux Overview does not talk about priority");
        check("help", app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Windows).find("off at every start") == std::string::npos,
            "Windows Playback does not contradict the remembered Direct WinMM tick");
    }
    {
        const std::string overview = app::help_text(app::HelpTopic::Overview, app::HelpPlatform::Android);
        check("help-android", overview.find("file picker") != std::string::npos, "Android Overview names the file picker");
        check("help-android", overview.find("USB MIDI") != std::string::npos, "Android Overview names USB MIDI devices");
        check("help-android", overview.find("Sonivox (Built-in)") != std::string::npos && overview.find("no built-in MIDI synthesizer") == std::string::npos,
            "Android Overview names the built-in synthesizer");
        check("help-android", overview.find("Sonivox") != std::string::npos && overview.find("Apache License 2.0") != std::string::npos && overview.find("licence text is in the app") != std::string::npos,
            "Android Overview credits Sonivox, its licence and the licence text in the app");
        check("help-android", overview.find("screen") != std::string::npos && overview.find("notification") != std::string::npos, "Android Overview explains screen-off playback through the notification");
        check("help-android", overview.find("appears in the output list by itself") != std::string::npos, "Android Overview says a plugged-in device appears by itself");
        const std::string output = app::help_text(app::HelpTopic::FileAndOutput, app::HelpPlatform::Android);
        check("help-android", output.find("file picker") != std::string::npos && output.find("USB MIDI device") != std::string::npos && output.find("Turn routing off") != std::string::npos,
            "Android File and output has the picker, USB devices and Track routing");
        check("help-android", output.find("Tap a part to choose where it plays") != std::string::npos && output.find("Allow similar instruments") != std::string::npos &&
            output.find("Use original routing") == std::string::npos && output.find("Selected MIDI track/channel output") == std::string::npos &&
            output.find("## Lists of common values") != std::string::npos,
            "Android Track routing help is its own section in the redesign's words");
        check("help-android", output.find("the output is None") != std::string::npos && output.find("is not connected") != std::string::npos, "Android File and output says an output that is not connected means the output is None");
        check("help-android", output.find("**When Android asks for permission**") != std::string::npos && output.find("only when you actually use a **(direct USB)** entry") != std::string::npos,
            "Android File and output says when Android asks for the USB permission");
        check("help-android", app::help_text(app::HelpTopic::FileAndOutput, app::HelpPlatform::Windows).find("asks for permission") == std::string::npos &&
            app::help_text(app::HelpTopic::FileAndOutput, app::HelpPlatform::Linux).find("asks for permission") == std::string::npos,
            "the USB permission note is Android only");
        check("help-android", output.find("**Sonivox (Built-in)**") != std::string::npos && output.find("Apache License 2.0") != std::string::npos,
            "Android File and output describes the built-in synth and its licence");
        for (int w = 0; w < app::kHelpTopicCount; ++w)
            if (w != static_cast<int>(app::HelpTopic::Overview) && w != static_cast<int>(app::HelpTopic::FileAndOutput))
                check("help-android", app::help_text(static_cast<app::HelpTopic>(w), app::HelpPlatform::Android).find("Sonivox") == std::string::npos, "the Sonivox credit is only in Overview and File and output");
        for (int w = 0; w < app::kHelpTopicCount; ++w)
            for (app::HelpPlatform other : { app::HelpPlatform::Windows, app::HelpPlatform::Linux }) {
                // The desktop Help names Sonivox in File and output, in the Overview (which output to choose) and in Statistics (its four rows) since 2026-12-23.
                const bool namesIt = w == static_cast<int>(app::HelpTopic::FileAndOutput) || w == static_cast<int>(app::HelpTopic::Overview) || w == static_cast<int>(app::HelpTopic::Statistics);
                check("help-android", namesIt || app::help_text(static_cast<app::HelpTopic>(w), other).find("Sonivox") == std::string::npos,
                    "Windows and Linux Help name Sonivox only in Overview, File and output and Statistics");
            }
        check("help-android", app::help_text(app::HelpTopic::Playback, app::HelpPlatform::Android).find("Output-paced timeline") != std::string::npos, "Android Playback keeps its options");
        check("help-android", app::help_text(app::HelpTopic::QueueAndOverflow, app::HelpPlatform::Android).find("In the Pages and options sheet, **Limit queue by waiting time**") != std::string::npos,
            "Android Queue points at the Pages and options sheet");
        check("help-android", overview.find("## The tabs and the Pages and options button") != std::string::npos && overview.find("**Synth settings**") == std::string::npos &&
            overview.find("**Help**") != std::string::npos, "Android Overview describes the tabs and the Pages and options sheet with Help (no Synth settings page since P16)");
        check("help-android", output.find("## The synth tab") != std::string::npos && output.find("**Open soundfont...**") != std::string::npos &&
            output.find("**CLIP**") != std::string::npos && output.find("build maximum is 65,535") != std::string::npos &&
            output.find("Values above 16,384 are shown in orange") != std::string::npos, "Android File and output describes the synth tab (voice maximum 65,535 and above 16,384 extreme)");
        check("help-android", output.find("**Sound output**") != std::string::npos && output.find("**Sound buffer**") != std::string::npos &&
            output.find("equalizer apps") != std::string::npos && output.find("AAudio") != std::string::npos,
            "Android synth tab Help describes Sound output, Sound buffer and equalizer apps");
        for (int w = 0; w < app::kHelpTopicCount; ++w)
            check("help-android", app::help_text(static_cast<app::HelpTopic>(w), app::HelpPlatform::Android).find("More settings") == std::string::npos,
                "the Android Help no longer names the removed More settings section");
        for (int w = 0; w < app::kHelpTopicCount; ++w)
            for (app::HelpPlatform other : { app::HelpPlatform::Windows, app::HelpPlatform::Linux })
                check("help-android", app::help_text(static_cast<app::HelpTopic>(w), other).find("Synth settings") == std::string::npos, "Windows and Linux Help have no Synth settings");
        check("help-android", app::help_text(static_cast<app::HelpTopic>(99), app::HelpPlatform::Android) == overview, "out-of-range topic is the Android overview");
        {   // The Analysis page exists on Android: its Help has the touch wording and no "not yet" note; Channels keeps the note.
            const std::string analysisHelp = app::help_text(app::HelpTopic::Analysis, app::HelpPlatform::Android);
            const std::string channelsHelp = app::help_text(app::HelpTopic::Channels, app::HelpPlatform::Android);
            check("help-android", analysisHelp.find("Not on Android yet") == std::string::npos, "Android Analysis Help has no \"not yet\" note");
            check("help-android", channelsHelp.find("Not on Android yet") == std::string::npos, "Android Channels Help has no \"not yet\" note (the page exists)");
            check("help-android", channelsHelp.find("**Touch and hold**") != std::string::npos && channelsHelp.find("**Return to Auto**") != std::string::npos &&
                channelsHelp.find("**Type a value**") != std::string::npos && channelsHelp.find("**Fine**") != std::string::npos &&
                channelsHelp.find("Right-click") == std::string::npos && channelsHelp.find("mouse") == std::string::npos &&
                channelsHelp.find("Escape") == std::string::npos && channelsHelp.find("from Analysis to") == std::string::npos,
                "Android Channels Help is in touch wording and names the editor's controls");
            for (int w = 0; w < app::kHelpTopicCount; ++w)
                check("help-android", app::help_text(static_cast<app::HelpTopic>(w), app::HelpPlatform::Android).find("not on Android yet") == std::string::npos &&
                    app::help_text(static_cast<app::HelpTopic>(w), app::HelpPlatform::Android).find("Not on Android yet") == std::string::npos,
                    "no Android Help topic says a page is not on Android yet");
            check("help-android", analysisHelp.find("pinch to zoom") != std::string::npos && analysisHelp.find("double-tap") != std::string::npos &&
                analysisHelp.find("divider") == std::string::npos && analysisHelp.find("click") == std::string::npos,
                "Android Analysis Help is in touch wording");
            check("help-android", analysisHelp.find("**Follow**") != std::string::npos && analysisHelp.find("**Resolution**") != std::string::npos &&
                analysisHelp.find("**Cancel**") != std::string::npos && analysisHelp.find("**Seek to pin**") != std::string::npos,
                "Android Analysis Help names the page's controls");
        }
    }
    check("help", app::help_text(app::HelpTopic::FileAndOutput) == app::help_text(app::HelpTopic::FileAndOutput, app::kNativeHelpPlatform), "the one-argument form is the native wording");

    // The markup parser (portable; the Win32 and a later GTK front end both draw its blocks).
    using app::HelpBlockKind;
    std::vector<app::HelpBlock> b = app::parse_help_markup("# Title\r\n\r\n## Part\nPlain **bold** and plain.\n- item **one**\n12. step twelve\n3.not a step\n**unclosed bold\n");
    check("help-markup", b.size() == 7, "seven blocks (blank lines are ignored, CR is ignored)");
    if (b.size() == 7) {
        check("help-markup", b[0].kind == HelpBlockKind::Heading && b[0].runs.size() == 1 && b[0].runs[0].text == "Title" && !b[0].runs[0].bold, "heading");
        check("help-markup", b[1].kind == HelpBlockKind::Subheading && b[1].runs[0].text == "Part", "subheading");
        check("help-markup", b[2].kind == HelpBlockKind::Paragraph && b[2].runs.size() == 3 && b[2].runs[0].text == "Plain " && !b[2].runs[0].bold &&
            b[2].runs[1].text == "bold" && b[2].runs[1].bold && b[2].runs[2].text == " and plain." && !b[2].runs[2].bold, "bold inside a paragraph");
        check("help-markup", b[3].kind == HelpBlockKind::Bullet && b[3].runs.size() == 2 && b[3].runs[0].text == "item " && b[3].runs[1].bold && b[3].runs[1].text == "one", "bullet with bold");
        check("help-markup", b[4].kind == HelpBlockKind::Step && b[4].number == 12 && b[4].runs[0].text == "step twelve", "numbered step keeps its number");
        check("help-markup", b[5].kind == HelpBlockKind::Paragraph && b[5].runs[0].text == "3.not a step", "a number without a space is plain text");
        check("help-markup", b[6].kind == HelpBlockKind::Paragraph && b[6].runs.size() == 1 && b[6].runs[0].text == "**unclosed bold" && !b[6].runs[0].bold,
            "an unclosed ** stays literal");
    }
    check("help-markup", app::parse_help_markup("").empty(), "empty text has no blocks");
    std::vector<app::HelpBlock> e = app::parse_help_markup("- \n");
    check("help-markup", e.size() == 1 && e[0].kind == HelpBlockKind::Paragraph, "a bullet marker without text is not a bullet (trailing space is trimmed)");
}
} // namespace

// ---- adaptive display rate: the tier rule (display_tier.h), pure --------------------------------------------------------

app::DisplaySample sim_sample(const app::DisplayLadder& ladder, int native, int tier, double movingUs, double statsFullUs, bool behind)
{
    app::DisplaySample s;
    const int rate = app::display_tier_rate(ladder, tier, native);
    s.window_us = 500000;
    s.updates = rate / 2;
    s.moving_us = static_cast<int64_t>(s.updates * movingUs);
    s.statistics_us = static_cast<int64_t>(s.updates * statsFullUs * (ladder.half_statistics[tier] ? 0.5 : 1.0));
    s.behind = behind;
    return s;
}

// Runs the rule in a closed loop (the cost depends on the tier it chose); returns the tier after each window.
std::vector<int> run_tiers(const app::DisplayLadder& ladder, int native, int windows, double movingUs, double statsUs, int startTier = 0,
    int behindFrom = -1, int behindTo = -1)
{
    std::vector<int> tiers;
    app::DisplayTierState st;
    st.tier = startTier;
    app::DisplayTierParams params;
    for (int w = 0; w < windows; ++w) {
        const bool behind = w >= behindFrom && w < behindTo;
        st = app::next_display_tier(ladder, native, st, sim_sample(ladder, native, st.tier, movingUs, statsUs, behind), params);
        tiers.push_back(st.tier);
    }
    return tiers;
}

void test_display_tiers()
{
    const std::string sec = "display-tiers";
    // the budget by processor count: scarcer processors, tighter budget
    check(sec, app::display_budget_for_processors(1) < app::display_budget_for_processors(2) &&
        app::display_budget_for_processors(2) < app::display_budget_for_processors(3), "budget grows with the processor count");
    eq_i(sec, "budget 12 processors = 3", 0, app::display_budget_for_processors(12) == app::display_budget_for_processors(3) ? 0 : 1);
    eq_i(sec, "budget unknown count (0) is the tightest", 0, app::display_budget_for_processors(0) == app::display_budget_for_processors(1) ? 0 : 1);
    // ladders: rungs clearly below the screen's rate only
    app::DisplayLadder l144 = app::make_display_ladder(144), l60 = app::make_display_ladder(60), l30 = app::make_display_ladder(30);
    eq_i(sec, "ladder 144 count", 6, l144.count);
    eq_i(sec, "ladder 144 rung 2", 60, l144.rate_hz[2]);
    eq_i(sec, "ladder 144 last", 10, l144.rate_hz[5]);
    eq_i(sec, "ladder 60 count (no 60 rung)", 5, l60.count);
    eq_i(sec, "ladder 60 rung 2", 30, l60.rate_hz[2]);
    eq_i(sec, "ladder 59 (59.94 Hz) like 60", 5, app::make_display_ladder(59).count);
    eq_i(sec, "ladder 30 count", 4, l30.count);
    eq_i(sec, "ladder unknown rate reads as 60", 5, app::make_display_ladder(0).count);
    check(sec, !l144.half_statistics[0] && l144.half_statistics[1] && l144.half_statistics[5], "half statistics from tier 1 on, never at tier 0");
    eq_i(sec, "rate tier 0 is native", 144, app::display_tier_rate(l144, 0, 144));
    eq_i(sec, "rate tier 1 is native", 144, app::display_tier_rate(l144, 1, 144));
    eq_i(sec, "rate tier 2", 60, app::display_tier_rate(l144, 2, 144));
    // a modern PC stays at full rate for a long time (60 Hz: 300 us per update; 144 Hz: 500 us per update, 7 %)
    {
        std::vector<int> a = run_tiers(l60, 60, 200, 100, 200), b = run_tiers(l144, 144, 200, 200, 300);
        int maxA = 0, maxB = 0;
        for (size_t i = 0; i < a.size(); ++i) maxA = std::max(maxA, a[i]);
        for (size_t i = 0; i < b.size(); ++i) maxB = std::max(maxB, b[i]);
        eq_i(sec, "modern 60 Hz PC stays at tier 0", 0, maxA);
        eq_i(sec, "modern 144 Hz PC stays at tier 0", 0, maxB);
    }
    // one window over the budget is not enough; two in a row are; far over steps at once
    {
        app::DisplayTierParams p;
        app::DisplayTierState st;
        app::DisplaySample over = sim_sample(l60, 60, 0, 2400, 0, false);   // 60 x 2.4 ms = 14 % of the thread
        check(sec, app::display_busy_share(over) > p.budget && app::display_busy_share(over) < p.budget * p.far_over, "test sample is over, not far over");
        st = app::next_display_tier(l60, 60, st, over, p);
        eq_i(sec, "one window over: still tier 0", 0, st.tier);
        st = app::next_display_tier(l60, 60, st, over, p);
        eq_i(sec, "two windows over: tier 1", 1, st.tier);
        app::DisplaySample far = sim_sample(l60, 60, 1, 6000, 0, false);
        st = app::next_display_tier(l60, 60, app::DisplayTierState(), far, p);
        eq_i(sec, "far over: tier 1 at once", 1, st.tier);
        // an over window followed by a good one resets the count
        app::DisplayTierState s2 = app::next_display_tier(l60, 60, app::DisplayTierState(), over, p);
        s2 = app::next_display_tier(l60, 60, s2, sim_sample(l60, 60, 0, 300, 0, false), p);
        s2 = app::next_display_tier(l60, 60, s2, over, p);
        eq_i(sec, "over, good, over: still tier 0", 0, s2.tier);
        // nothing measured: no change
        app::DisplaySample none;
        eq_i(sec, "empty window: unchanged", 0, app::next_display_tier(l60, 60, st, none, p).tier == st.tier ? 0 : 1);
    }
    // heavy fixed cost (4 ms per update at 60 Hz): walks down to 15 per second and stays there
    {
        std::vector<int> t = run_tiers(l60, 60, 60, 4000, 0);
        eq_i(sec, "heavy cost settles at the 15/s rung (tier 3)", 3, t.back());
        bool monotone = true;
        for (size_t i = 1; i < t.size(); ++i) if (t[i] < t[i - 1]) monotone = false;
        check(sec, monotone, "heavy cost: tiers only go down");
        int changesLate = 0;
        for (size_t i = 30; i < t.size(); ++i) if (t[i] != t[i - 1]) ++changesLate;
        eq_i(sec, "heavy cost: no change in the last 30 windows", 0, changesLate);
    }
    // statistics-heavy cost: halving the statistics is the first step and, with the 30/s rung, enough
    {
        std::vector<int> t = run_tiers(l60, 60, 40, 200, 3000);   // 60 x 3.2 ms = 19 %; half: 60 x 1.7 ms = 10 %; 30/s: 5 %
        int firstChange = -1;
        for (size_t i = 0; i < t.size() && firstChange < 0; ++i) if (t[i] != 0) firstChange = static_cast<int>(i);
        eq_i(sec, "statistics-heavy: first step is tier 1 (half statistics)", 1, t[static_cast<size_t>(firstChange)]);
        eq_i(sec, "statistics-heavy: settles at tier 2 (30/s)", 2, t.back());
    }
    // release: cost gone, one rung per 6 calm windows, never before
    {
        app::DisplayTierParams p;
        app::DisplayTierState st;
        st.tier = 3;
        int steps = 0;
        std::vector<int> when;
        for (int w = 0; w < 60; ++w) {
            int before = st.tier;
            st = app::next_display_tier(l60, 60, st, sim_sample(l60, 60, st.tier, 300, 300, false), p);
            if (st.tier != before) when.push_back(w + 1);
            if (st.tier > before) ++steps;
        }
        eq_i(sec, "release: back to tier 0", 0, st.tier);
        eq_i(sec, "release: never steps down again", 0, steps);
        eq_i(sec, "release: three rungs", 3, static_cast<int64_t>(when.size()));
        check(sec, when.size() == 3 && when[0] == p.calm_windows && when[1] == 2 * p.calm_windows && when[2] == 3 * p.calm_windows,
            "release: one rung per calm_windows windows");
    }
    // hysteresis: for any steady cost the loop settles and then never changes (no flicker), going up never re-triggers going down
    {
        int worstReversals = 0, worstLate = 0;
        for (int native = 60; native <= 144; native += 84) {
            app::DisplayLadder l = app::make_display_ladder(native);
            for (double cost = 50; cost <= 30000; cost *= 1.07) {
                for (double statsShare = 0; statsShare <= 1; statsShare += 0.5) {
                    std::vector<int> t = run_tiers(l, native, 120, cost * (1 - statsShare) + 1, cost * statsShare * 2);
                    int reversals = 0, late = 0;
                    for (size_t i = 2; i < t.size(); ++i)
                        if ((t[i] - t[i - 1]) * (t[i - 1] - t[i - 2]) < 0) ++reversals;
                    for (size_t i = 60; i < t.size(); ++i) if (t[i] != t[i - 1]) ++late;
                    worstReversals = std::max(worstReversals, reversals);
                    worstLate = std::max(worstLate, late);
                }
            }
        }
        eq_i(sec, "no flicker: direction reversals over all steady costs", 0, worstReversals);
        eq_i(sec, "no flicker: changes after settling (windows 60-120)", 0, worstLate);
    }
    // playback behind: backs off one rung per window, to the bottom and no further; stepping up needs calm afterwards
    {
        std::vector<int> t = run_tiers(l60, 60, 40, 100, 100, 0, 5, 15);   // light cost, behind during windows 5..14
        eq_i(sec, "behind: tier before", 0, t[4]);
        eq_i(sec, "behind: one rung per window", 1, t[5]);
        eq_i(sec, "behind: second window", 2, t[6]);
        eq_i(sec, "behind: bottom rung and no further", l60.count - 1, t[14]);
        eq_i(sec, "behind over: not up at once", l60.count - 1, t[15]);
        eq_i(sec, "behind over: back at full rate later", 0, t.back());
        // behind wins over a good cost: never steps up while behind
        std::vector<int> u = run_tiers(l60, 60, 30, 100, 100, 3, 0, 30);
        eq_i(sec, "behind: held at the bottom, never up", l60.count - 1, u.back());
    }
    // the 018 design's rule (part SYN-A, items A to C; "only when drawing is very expensive ... weak single-core")
    const app::DisplayTierParams many = app::display_params_for_processors(12), one = app::display_params_for_processors(1);
    auto window_at = [](const app::DisplayLadder& l, int native, int tier, double share, int64_t fixedUs) {
        app::DisplaySample s;
        s.window_us = 500000;
        s.updates = app::display_tier_rate(l, tier, native) / 2;
        s.moving_us = static_cast<int64_t>(share * 500000.0) - fixedUs;
        s.fixed_us = fixedUs;
        return s;
    };
    // (1) 12 processors: one window at 60 % between normal ones never steps down
    {
        app::DisplayTierState st;
        st = app::next_display_tier(l60, 60, st, window_at(l60, 60, 0, 0.60, 0), many);
        for (int w = 0; w < 10; ++w) st = app::next_display_tier(l60, 60, st, window_at(l60, 60, st.tier, 0.11, 0), many);
        eq_i(sec, "12 processors: one 60 % window does not step down", 0, st.tier);
    }
    // (2) 12 processors: a normal 22 % at 144 Hz after a step down climbs back to the top within 12 seconds (24 windows)
    {
        app::DisplayTierState st;
        st.tier = 2;
        int when = -1;
        for (int w = 0; w < 24 && when < 0; ++w) {
            st = app::next_display_tier(l144, 144, st, sim_sample(l144, 144, st.tier, 220000.0 / 144.0, 0, false), many);
            if (st.tier == 0) when = w;
        }
        check(sec, when >= 0, "12 processors: 22 % at 144 Hz climbs back to the top within 12 s");
    }
    // (3) a fixed cost (another window's paints) is not scaled: the prediction does not grow as the step goes down
    {
        const app::DisplaySample a = window_at(l60, 60, 3, 0.10, 50000), b = window_at(l60, 60, 2, 0.10, 50000);
        const double from3 = app::display_predicted_share(l60, 60, 3, 2, a, many), from2 = app::display_predicted_share(l60, 60, 2, 1, b, many);
        check(sec, from3 <= 0.1001 && from2 <= 0.1001, "a fixed 10 % share is predicted as 10 % at any rung (not doubled per rung)");
    }
    // (4) 1 processor, playback behind: steps down one rung per window as before (no change for weak PCs)
    {
        app::DisplayTierState st;
        app::DisplaySample s = window_at(l60, 60, 0, 0.02, 0);
        s.behind = true;
        st = app::next_display_tier(l60, 60, st, s, one);
        st = app::next_display_tier(l60, 60, st, s, one);
        eq_i(sec, "1 processor, behind: two windows, two rungs down", 2, st.tier);
        eq_i(sec, "1 processor: the budget is 10 %", 100, static_cast<int64_t>(one.budget * 1000.0 + 0.5));
    }
    // (5) 12 processors: 2 seconds (4 windows) saturated at 60 % step down; 3 do not
    {
        app::DisplayTierState st;
        for (int w = 0; w < 3; ++w) st = app::next_display_tier(l60, 60, st, window_at(l60, 60, 0, 0.60, 0), many);
        eq_i(sec, "12 processors: 3 windows at 60 % keep the top rung", 0, st.tier);
        st = app::next_display_tier(l60, 60, st, window_at(l60, 60, 0, 0.60, 0), many);
        eq_i(sec, "12 processors: the 4th window at 60 % steps down", 1, st.tier);
    }
    // (C) the try one rung up: after 10 s at a lower rung it is tried even when the prediction says no; 2 windows over go back down
    {
        app::DisplayTierState st;
        st.tier = 2;
        int w = 0;
        for (; w < 40 && st.tier == 2; ++w) st = app::next_display_tier(l60, 60, st, window_at(l60, 60, 2, 0.40, 0), many);   // 30/s at 40 %
        eq_i(sec, "try up: after 20 windows (10 s) at the lower rung", 20, w);
        eq_i(sec, "try up: one rung", 1, st.tier);
        st = app::next_display_tier(l60, 60, st, window_at(l60, 60, 1, 0.80, 0), many);
        st = app::next_display_tier(l60, 60, st, window_at(l60, 60, 1, 0.80, 0), many);
        eq_i(sec, "try up: 2 windows over the budget go back down", 2, st.tier);
        app::DisplayTierState t1;
        t1.tier = 2;
        for (int k = 0; k < 40; ++k) t1 = app::next_display_tier(l60, 60, t1, window_at(l60, 60, 2, 0.40, 0), one);
        eq_i(sec, "1 processor: no try up (today's rule)", l60.count - 1, t1.tier);   // 40 % is far over its 10 % budget: down to the bottom
    }
    // P21-486LIVE: what a self-test may expect of a page in one second (the FM window check on the 486 VM)
    eq_i(sec, "page floor: normal PC, no cap, cost unknown", 15, app::live_page_floor_hz(0, 0, 15));
    eq_i(sec, "page floor: normal PC, cap 30", 15, app::live_page_floor_hz(30, 2000, 15));
    eq_i(sec, "page floor: a cheap update (2 ms) keeps 15", 15, app::live_page_floor_hz(0, 2000, 15));
    eq_i(sec, "page floor: cap 15 = three quarters", 12, app::live_page_floor_hz(15, 5000, 15));
    eq_i(sec, "page floor: cap 10 = three quarters", 8, app::live_page_floor_hz(10, 5000, 15));
    eq_i(sec, "page floor: 45 ms update uncapped: a third of 22", 7, app::live_page_floor_hz(0, 45000, 15));
    eq_i(sec, "page floor: 100 ms update at cap 10: a third of 10 = 3", 3, app::live_page_floor_hz(10, 100000, 15));
    eq_i(sec, "page floor: 200 ms update at cap 10: 1", 1, app::live_page_floor_hz(10, 200000, 15));
    eq_i(sec, "page floor: 20 ms update at cap 10 keeps three quarters", 8, app::live_page_floor_hz(10, 20000, 15));
    eq_i(sec, "page floor: a huge cost never below 1", 1, app::live_page_floor_hz(10, 5000000, 15));
}

// ---- adaptive display rate: the shared feeder (display_adapter.h), pure ---------------------------------------------------
// project decision of 12-07 Design note adaptdraw-design-1207.md, step 1: the feeder with unit tests, no frontend change.

// Feeds the adapter one half-second window of evenly spaced updates (the last one ends exactly on the half second), each costing
// movingUs (as DisplayCost::Update) + statsUs + fixedUs / updates. Returns the time after the window. Clock: microseconds.
int64_t adapter_window(app::DisplayAdapter& a, int64_t start, int updates, int64_t movingUs, int64_t statsUs, int64_t fixedWindowUs,
    int64_t lagUs = 0)
{
    a.add_cost(app::DisplayCost::Fixed, fixedWindowUs);
    for (int i = 0; i < updates; ++i) {
        a.add_cost(app::DisplayCost::Update, movingUs + statsUs);
        a.add_cost(app::DisplayCost::StatisticsInUpdate, statsUs);
        a.end_update(start + static_cast<int64_t>(i + 1) * 500000 / updates, lagUs);
    }
    return start + 500000;
}

// The adapter in the same closed loop as run_tiers (the cost depends on the tier it chose); the tier after each window.
std::vector<int> run_adapter_tiers(int native, int windows, double movingUs, double statsUs)
{
    app::DisplayAdapter a;
    app::DisplayAdapterOptions o;
    o.processors = 1;   // display_params_for_processors(1) is the default DisplayTierParams that run_tiers uses
    a.configure(o);
    a.set_screen_rate(native);
    int64_t now = 1000;
    a.begin_run(now);
    std::vector<int> tiers;
    for (int w = 0; w < windows; ++w) {
        // the very first window has no ladder yet (it is made at the first update, as on Windows): the rate is the screen's
        const int updates = a.rate_hz() / 2;
        const bool half = a.half_statistics();
        // the same per-window sums as sim_sample: updates x cost, truncated once
        a.add_cost(app::DisplayCost::Update, static_cast<int64_t>(updates * movingUs));
        a.add_cost(app::DisplayCost::Statistics, static_cast<int64_t>(updates * statsUs * (half ? 0.5 : 1.0)));
        now = adapter_window(a, now, updates, 0, 0, 0);
        tiers.push_back(a.tier());
    }
    return tiers;
}

// (design note, step 2: "Windows uses the adapter, identical behaviour"): the Windows player's hand-written feeding
// code as it was at an earlier commit (main_window.cpp update_refresh_timer's new-run part, set_display_tier, adapt_display), kept here
// only as the reference the adapter is compared with. Times and costs are performance-counter ticks.
struct OldWindowsFeeder {
    struct Meter { int64_t tick = 0, stats_set = 0, paint_timeline = 0, paint_stats = 0, paint_other = 0, paint_companions = 0, updates = 0; };
    int processors = 0, fixed_tier = -1, budget_permille = 0;
    bool adaptive = true;
    int64_t qpc_frequency_ = 1;
    Meter meter_window_;
    app::DisplayLadder ladder_;
    app::DisplayTierState tier_state_;
    app::DisplayTierParams tier_params_;
    int tier_processors_ = 0, tier_native_hz_ = 60, tier_changes_ = 0;
    int64_t window_start_qpc_ = 0, tier_since_qpc_ = 0, subscribe_qpc_ = 0;
    int64_t tier_time_qpc_[app::DisplayLadder::MaxTiers] = {};
    std::string tier_log_;
    int pacer_limit = -1, pacer_calls = 0, lag_reads = 0;

    void begin_run(int64_t now)
    {
        if (subscribe_qpc_ == 0) { subscribe_qpc_ = now; tier_since_qpc_ = now; }
        window_start_qpc_ = now;
        meter_window_ = Meter();
        if (tier_processors_ >= 3 && ladder_.count > 0 && tier_state_.tier != 0 && fixed_tier < 0 && adaptive) {
            set_display_tier(0, now, "a new run of live updates starts at the top");
            tier_state_ = app::DisplayTierState();
        }
    }
    void set_display_tier(int tier, int64_t nowQpc, const char* why)
    {
        if (tier == tier_state_.tier && tier_since_qpc_ != 0 && ladder_.count > 0) return;
        if (tier_since_qpc_ != 0) tier_time_qpc_[tier_state_.tier] += nowQpc - tier_since_qpc_;
        char line[160];
        std::snprintf(line, sizeof(line), "t=%.2fs tier %d->%d rate=%d half_stats=%d (%s)\n",
            subscribe_qpc_ ? static_cast<double>(nowQpc - subscribe_qpc_) / static_cast<double>(qpc_frequency_) : 0.0, tier_state_.tier, tier,
            app::display_tier_rate(ladder_, tier, tier_native_hz_), ladder_.half_statistics[tier] ? 1 : 0, why);
        tier_log_ += line;
        ++tier_changes_;
        tier_state_.tier = tier;
        tier_since_qpc_ = nowQpc;
        pacer_limit = ladder_.rate_hz[tier];
        ++pacer_calls;
    }
    void adapt_display(int64_t nowQpc, int pacerNative, int64_t lagUs, bool forceBehind)
    {
        if (ladder_.count == 0) {
            tier_native_hz_ = pacerNative > 0 ? pacerNative : 60;
            ladder_ = app::make_display_ladder(tier_native_hz_);
            tier_params_ = app::display_params_for_processors(processors);
            tier_processors_ = processors;
            if (budget_permille > 0) tier_params_.budget = budget_permille / 1000.0;
            if (subscribe_qpc_ == 0) subscribe_qpc_ = nowQpc;
            if (tier_since_qpc_ == 0) tier_since_qpc_ = nowQpc;
            if (fixed_tier >= 0) set_display_tier(std::min(fixed_tier, ladder_.count - 1), nowQpc, "fixed by test switch");
        }
        if (nowQpc - window_start_qpc_ < qpc_frequency_ / 2) return;
        const Meter w = meter_window_;
        meter_window_ = Meter();
        const int64_t windowTicks = nowQpc - window_start_qpc_;
        window_start_qpc_ = nowQpc;
        if (fixed_tier >= 0 || !adaptive) return;
        const int native = pacerNative;
        if (native > 0 && (native * 100 > tier_native_hz_ * 115 || native * 115 < tier_native_hz_ * 100)) {
            tier_native_hz_ = native;
            ladder_ = app::make_display_ladder(native);
            if (tier_state_.tier >= ladder_.count) tier_state_.tier = ladder_.count - 1;
        }
        app::DisplaySample sample;
        sample.window_us = windowTicks * 1000000 / qpc_frequency_;
        sample.updates = static_cast<int>(w.updates);
        const int64_t statisticsTicks = w.stats_set + w.paint_stats;
        sample.statistics_us = statisticsTicks * 1000000 / qpc_frequency_;
        sample.moving_us = (w.tick - w.stats_set + w.paint_timeline + w.paint_companions) * 1000000 / qpc_frequency_;
        sample.fixed_us = w.paint_other * 1000000 / qpc_frequency_;
        bool behind = false;
        if (tier_params_.behind_backoff) { ++lag_reads; behind = lagUs >= tier_params_.behind_lag_us; }   // the engine's snapshot was read here
        if (forceBehind) behind = true;
        sample.behind = behind;
        app::DisplayTierState next = app::next_display_tier(ladder_, tier_native_hz_, tier_state_, sample, tier_params_);
        if (next.tier != tier_state_.tier) {
            char why[96];
            std::snprintf(why, sizeof(why), behind ? "playback behind, drawing %.1f%%" : "drawing %.1f%% of the interface thread",
                100.0 * app::display_busy_share(sample));
            const int tier = next.tier;
            next.tier = tier_state_.tier;
            tier_state_ = next;
            set_display_tier(tier, nowQpc, why);
            tier_state_.tier = tier;
        }
        else tier_state_ = next;
    }
};

// The Windows player's calls to the adapter since an earlier change (main_window.cpp update_refresh_timer, note_tier_change, adapt_display).
struct NewWindowsFeeder {
    app::DisplayAdapterOptions options;   // what Windows reads at the first update
    app::DisplayAdapter a;
    std::string tier_log_;
    int pacer_limit = -1, pacer_calls = 0, lag_reads = 0;

    void note(int before)
    {
        if (a.tier_changes() == before) return;
        char line[160];
        app::format_display_tier_line(line, sizeof(line), a.last_change());
        tier_log_ += line;
        pacer_limit = a.rate_cap_hz();
        ++pacer_calls;
    }
    void begin_run(int64_t now) { const int before = a.tier_changes(); a.begin_run(now); note(before); }
    void adapt_display(int64_t nowQpc, int pacerNative, int64_t lagUs, bool forceBehind)
    {
        if (a.ladder().count == 0) a.configure(options);
        a.set_screen_rate(pacerNative);
        int64_t lag = 0;
        if (a.lag_wanted(nowQpc)) { ++lag_reads; lag = lagUs; }
        const int before = a.tier_changes();
        a.end_update(nowQpc, lag, forceBehind);
        note(before);
    }
};

// Thousands of generated runs (costs that rise and fall, stops and new runs, a screen rate learnt late or changing, playback
// behind, every test switch, four clock units) through both: the tier, the log text, the pacer's cap and the time per tier
// must be the same after every update.
void test_display_adapter_matches_windows()
{
    const std::string sec = "display-adapter-windows";
    uint64_t seed = 0x1207AD2ull;
    auto rnd = [&seed](int n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return static_cast<int>((seed >> 33) % static_cast<uint64_t>(n)); };
    static const int procChoices[] = { 0, 1, 1, 2, 2, 3, 12, 12 };
    static const int fixedChoices[] = { -1, -1, -1, -1, -1, -1, 0, 2, 9 };
    static const int nativeChoices[] = { 60, 60, 75, 144, 240, 30 };
    static const int64_t clockChoices[] = { 10000000, 3579545, 1000000, 2533117 };
    int mismatches = 0, cases = 0, totalChanges = 0, casesWithChanges = 0, lagReads = 0;
    std::string firstMismatch;
    for (int c = 0; c < 3000; ++c) {
        OldWindowsFeeder o;
        NewWindowsFeeder n;
        const int64_t f = clockChoices[rnd(4)];
        o.qpc_frequency_ = f;                   n.options.ticks_per_second = f;
        o.processors = procChoices[rnd(8)];     n.options.processors = o.processors;
        o.fixed_tier = fixedChoices[rnd(9)];    n.options.fixed_tier = o.fixed_tier;
        o.budget_permille = rnd(4) == 0 ? 50 + rnd(400) : 0;   n.options.budget_permille = o.budget_permille;
        o.adaptive = rnd(10) != 0;              n.options.adaptive = o.adaptive;
        int native = nativeChoices[rnd(6)];
        const int nativeKnownAfter = rnd(3) == 0 ? rnd(40) : 0;   // the pacer reports 0 for the first updates
        int64_t now = 1000 + rnd(100000);
        bool running = false, ok = true;
        int updateUs = 100, statsPermille = 300, lagUs = 0, updatesInPhase = 0, phaseLength = 0;
        bool force = false;
        for (int step = 0; step < 1500 && ok; ++step) {
            if (!running) {
                now += f / 1000 * (1 + rnd(3000));
                o.begin_run(now); n.begin_run(now);
                running = true;
            }
            if (updatesInPhase >= phaseLength) {   // a new phase: other costs, maybe behind, maybe another screen
                updatesInPhase = 0;
                phaseLength = 20 + rnd(400);
                updateUs = rnd(3) == 0 ? 50 + rnd(600) : 500 + rnd(24000);
                statsPermille = rnd(900);
                lagUs = rnd(4) == 0 ? rnd(400000) : 0;
                force = rnd(12) == 0;
                if (rnd(10) == 0) native = nativeChoices[rnd(6)];
            }
            ++updatesInPhase;
            // paints dispatched since the last update, then the update itself
            const int64_t paintTimeline = rnd(300) * f / 1000000, paintStats = rnd(900) * f / 1000000;
            const int64_t paintOther = rnd(5) == 0 ? rnd(4000) * f / 1000000 : 0, paintCompanions = rnd(3) == 0 ? rnd(2000) * f / 1000000 : 0;
            const int64_t tick = static_cast<int64_t>(updateUs + rnd(200)) * f / 1000000, statsSet = tick * statsPermille / 1000;
            o.meter_window_.paint_timeline += paintTimeline;      n.a.add_cost(app::DisplayCost::Moving, paintTimeline);
            o.meter_window_.paint_stats += paintStats;            n.a.add_cost(app::DisplayCost::Statistics, paintStats);
            o.meter_window_.paint_other += paintOther;            n.a.add_cost(app::DisplayCost::Fixed, paintOther);
            o.meter_window_.paint_companions += paintCompanions;  n.a.add_cost(app::DisplayCost::Moving, paintCompanions);
            o.meter_window_.stats_set += statsSet;                n.a.add_cost(app::DisplayCost::StatisticsInUpdate, statsSet);
            o.meter_window_.tick += tick;                         n.a.add_cost(app::DisplayCost::Update, tick);
            ++o.meter_window_.updates;
            // the next update comes one period of the present rate later, or later still when the update itself took longer
            const int rate = o.ladder_.count > 0 ? app::display_tier_rate(o.ladder_, o.tier_state_.tier, o.tier_native_hz_) : native;
            now += std::max<int64_t>(f / std::max(1, rate) + rnd(200) - 100, tick + rnd(100));
            const int reported = step < nativeKnownAfter ? 0 : native;
            const bool half = o.ladder_.count > 0 && o.ladder_.half_statistics[o.tier_state_.tier];
            if (half != n.a.half_statistics()) ok = false;   // what refresh_tick reads before the update
            o.adapt_display(now, reported, lagUs, force);
            n.adapt_display(now, reported, lagUs, force);
            if (rnd(250) == 0) running = false;   // playback stops; the next step starts a new run
            if (o.tier_state_.tier != n.a.tier() || o.tier_changes_ != n.a.tier_changes() || o.pacer_limit != n.pacer_limit ||
                o.pacer_calls != n.pacer_calls || o.tier_native_hz_ != n.a.native_hz() || o.ladder_.count != n.a.ladder().count ||
                o.tier_params_.budget != n.a.params().budget || o.tier_log_ != n.tier_log_ || o.lag_reads != n.lag_reads) ok = false;
            for (int t = 0; t < app::DisplayLadder::MaxTiers && ok; ++t) {
                const int64_t oldTime = o.tier_time_qpc_[t] + (o.tier_since_qpc_ != 0 && t == o.tier_state_.tier ? now - o.tier_since_qpc_ : 0);
                if (oldTime != n.a.tier_ticks(t, now)) ok = false;
            }
            if (!ok && firstMismatch.empty())
                firstMismatch = "case " + std::to_string(c) + " step " + std::to_string(step) + "\nold:\n" + o.tier_log_ + "new:\n" + n.tier_log_;
        }
        ++cases;
        if (!ok) ++mismatches;
        totalChanges += o.tier_changes_;
        if (o.tier_changes_ > 0) ++casesWithChanges;
        lagReads += o.lag_reads;
    }
    eq(sec, "the adapter decides as the Windows player's own code did (first difference, if any)", "", firstMismatch);
    eq_i(sec, "generated runs that differ", 0, mismatches);
    eq_i(sec, "generated runs", 3000, cases);
    check(sec, casesWithChanges > 1500 && totalChanges > 10000, "the generated runs move the tier (a comparison of idle runs proves nothing)");
    check(sec, lagReads > 1000, "the generated runs read the engine's lag");
    std::printf("display-adapter-windows: %d runs, %d tier changes in %d of them, %d lag reads, %d differ\n", cases, totalChanges, casesWithChanges, lagReads, mismatches);
}

// (design note, step 3: "Linux uses the adapter"): the Linux player's hand-written feeding code as it was at
// c2fa88b1 (v2/frontends/gtk/main_window.cpp update_refresh, on_tick, refresh_tick, set_display_tier, adapt_display), kept here
// only as the reference the adapter is compared with. Times are microseconds. Linux differs from Windows in the order of its
// calls: it counts the screen's frames itself, applies the rate cap itself (85 % of the period since the last update), closes a
// window also on a skipped frame, and keeps the tier on a new run.
struct OldLinuxFeeder {
    struct Meter { int64_t tick = 0, stats_set = 0, paint = 0, updates = 0, frames = 0; };
    int processors = 0, fixed_tier = -1;
    bool adaptive = true;
    int64_t last_update_us_ = 0, window_start_us_ = 0;
    Meter meter_window_;
    app::DisplayLadder ladder_;
    app::DisplayTierState tier_state_;
    app::DisplayTierParams tier_params_;
    int tier_native_hz_ = 60, tier_changes_ = 0;
    bool ladder_ready_ = false;
    std::string tier_log_;
    int lag_reads = 0;

    void begin_run(int64_t now)   // update_refresh: a new tick callback
    {
        last_update_us_ = 0;
        window_start_us_ = now;
        meter_window_ = Meter();
    }
    bool frame(int64_t frame_us, int64_t now, int64_t lagUs)   // on_tick; true = refresh_tick follows
    {
        ++meter_window_.frames;
        if (!ladder_ready_) {
            tier_native_hz_ = 60;
            ladder_ = app::make_display_ladder(tier_native_hz_);
            tier_params_ = app::display_params_for_processors(processors);
            ladder_ready_ = true;
            if (fixed_tier >= 0) set_display_tier(std::min(fixed_tier, ladder_.count - 1), now, "fixed by test switch");
        }
        const int rate = app::display_tier_rate(ladder_, tier_state_.tier, tier_native_hz_);
        const int64_t interval = 1000000 / std::max(1, rate);
        if (last_update_us_ != 0 && frame_us - last_update_us_ < interval * 85 / 100) {
            adapt_display(now, lagUs);
            return false;
        }
        last_update_us_ = frame_us;
        return true;
    }
    void update_done(int64_t tick, int64_t end, int64_t lagUs, bool stillRunning)   // the end of refresh_tick
    {
        meter_window_.tick += tick;
        ++meter_window_.updates;
        if (stillRunning) adapt_display(end, lagUs);
    }
    void set_display_tier(int tier, int64_t, const char* why)
    {
        if (tier == tier_state_.tier && ladder_.count > 0 && tier_changes_ > 0) return;
        char line[160];
        std::snprintf(line, sizeof(line), "tier %d->%d rate=%d half_stats=%d (%s)\n", tier_state_.tier, tier,
            app::display_tier_rate(ladder_, tier, tier_native_hz_), ladder_.half_statistics[tier] ? 1 : 0, why);
        tier_log_ += line;
        ++tier_changes_;
        tier_state_.tier = tier;
    }
    void adapt_display(int64_t now, int64_t lagUs)
    {
        if (now - window_start_us_ < 500000) return;
        const Meter w = meter_window_;
        meter_window_ = Meter();
        const int64_t window_us = now - window_start_us_;
        window_start_us_ = now;
        if (fixed_tier >= 0 || !adaptive) return;
        const int native = static_cast<int>(std::lround(w.frames * 1000000.0 / std::max<int64_t>(1, window_us)));
        if (native > 20 && (native * 100 > tier_native_hz_ * 115 || native * 115 < tier_native_hz_ * 100)) {
            tier_native_hz_ = native;
            ladder_ = app::make_display_ladder(native);
            if (tier_state_.tier >= ladder_.count) tier_state_.tier = ladder_.count - 1;
        }
        app::DisplaySample sample;
        sample.window_us = window_us;
        sample.updates = static_cast<int>(w.updates);
        sample.statistics_us = w.stats_set;
        sample.moving_us = std::max<int64_t>(0, w.tick - w.stats_set) + w.paint;
        bool behind = false;
        if (tier_params_.behind_backoff) { ++lag_reads; behind = lagUs >= tier_params_.behind_lag_us; }   // the engine's snapshot was read here
        sample.behind = behind;
        app::DisplayTierState next = app::next_display_tier(ladder_, tier_native_hz_, tier_state_, sample, tier_params_);
        if (next.tier != tier_state_.tier) {
            char why[96];
            std::snprintf(why, sizeof(why), sample.behind ? "playback behind, drawing %.1f%%" : "drawing %.1f%% of the interface thread",
                100.0 * app::display_busy_share(sample));
            const int tier = next.tier;
            next.tier = tier_state_.tier;
            tier_state_ = next;
            set_display_tier(tier, now, why);
            tier_state_.tier = tier;
        }
        else tier_state_ = next;
    }
};

// The Linux player's calls to the adapter since an earlier change (main_window.cpp update_refresh, on_tick, refresh_tick,
// note_tier_change, log_tier_change, adapt_display).
struct NewLinuxFeeder {
    app::DisplayAdapter a;
    int fixed_tier = -1;
    bool fixed_tier_noted_ = false;
    int tier_changes_ = 0, lag_reads = 0;
    std::string tier_log_;

    void configure(int processors, int fixedTier, bool adaptive)
    {
        app::DisplayAdapterOptions o;
        o.ticks_per_second = 1000000;
        o.processors = processors;
        o.fixed_tier = fixedTier;
        o.adaptive = adaptive;
        o.count_screen_rate = true;
        o.clamp_update_cost = true;
        o.cap_from_last_update = true;
        o.keep_tier_on_new_run = true;
        a.configure(o);
        fixed_tier = fixedTier;
    }
    void log(const app::DisplayTierChange& c)
    {
        char line[160];
        app::format_display_tier_line(line, sizeof(line), c, false);
        tier_log_ += line;
        ++tier_changes_;
    }
    void note(int before) { if (a.tier_changes() != before) log(a.last_change()); }
    void begin_run(int64_t now) { a.begin_run(now); }
    void adapt_display(int64_t now, int64_t lagUs, bool updated)
    {
        int64_t lag = 0;
        if (a.lag_wanted(now)) { ++lag_reads; lag = lagUs; }
        const int before = a.tier_changes();
        if (updated) a.end_update(now, lag); else a.idle(now, lag);
        note(before);
    }
    bool frame(int64_t frame_us, int64_t now, int64_t lagUs)
    {
        const int before = a.tier_changes();
        const bool draw = a.frame(frame_us);
        note(before);
        if (!fixed_tier_noted_ && fixed_tier >= 0) {
            fixed_tier_noted_ = true;
            if (a.tier_changes() == before) {
                app::DisplayTierChange c;
                c.from = c.to = a.tier();
                c.rate = a.rate_hz();
                c.half_statistics = a.half_statistics();
                std::snprintf(c.why, sizeof(c.why), "%s", "fixed by test switch");
                log(c);
            }
        }
        if (!draw) adapt_display(now, lagUs, false);
        return draw;
    }
    void update_done(int64_t tick, int64_t end, int64_t lagUs, bool stillRunning)
    {
        a.add_cost(app::DisplayCost::Update, tick);
        if (stillRunning) adapt_display(end, lagUs, true);
    }
};

// Thousands of generated runs, frame by frame (screens of 30 to 240 frames per second that may change, costs that rise and
// fall, stops and new runs, playback behind, the test switches) through both: whether each frame is drawn, the tier, the
// believed screen rate, the ladder, the log text and the reads of the engine's lag must be the same after every frame.
void test_display_adapter_matches_linux()
{
    const std::string sec = "display-adapter-linux";
    uint64_t seed = 0x1207AD3ull;
    auto rnd = [&seed](int n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return static_cast<int>((seed >> 33) % static_cast<uint64_t>(n)); };
    static const int procChoices[] = { 0, 1, 1, 2, 2, 3, 12, 12 };
    static const int fixedChoices[] = { -1, -1, -1, -1, -1, -1, 0, 2, 9 };
    static const int nativeChoices[] = { 60, 60, 75, 144, 240, 30, 90 };
    int mismatches = 0, cases = 0, totalChanges = 0, casesWithChanges = 0, lagReads = 0;
    long long skipped = 0, drawn = 0;
    std::string firstMismatch;
    for (int c = 0; c < 3000; ++c) {
        OldLinuxFeeder o;
        NewLinuxFeeder n;
        o.processors = procChoices[rnd(8)];
        o.fixed_tier = fixedChoices[rnd(9)];
        o.adaptive = rnd(10) != 0;
        n.configure(o.processors, o.fixed_tier, o.adaptive);
        int native = nativeChoices[rnd(7)];
        int64_t now = 1000 + rnd(100000);
        bool running = false, ok = true;
        int updateUs = 100, statsPermille = 300, lagUs = 0, framesInPhase = 0, phaseLength = 0;
        for (int step = 0; step < 4000 && ok; ++step) {
            if (!running) {
                now += 1000 * (1 + rnd(3000));
                o.begin_run(now); n.begin_run(now);
                running = true;
            }
            if (framesInPhase >= phaseLength) {   // a new phase: other costs, maybe behind, maybe another screen
                framesInPhase = 0;
                phaseLength = 40 + rnd(900);
                updateUs = rnd(3) == 0 ? 50 + rnd(600) : 500 + rnd(24000);
                statsPermille = rnd(1100);   // above 1000: the statistics part measured longer than the update (the clamp)
                lagUs = rnd(4) == 0 ? rnd(400000) : 0;
                if (rnd(10) == 0) native = nativeChoices[rnd(7)];
            }
            ++framesInPhase;
            // one frame of the screen: the frame clock's time is a little before the call
            const int64_t frame_us = now - rnd(300);
            const bool half = o.ladder_ready_ && o.ladder_.half_statistics[o.tier_state_.tier];
            if (half != n.a.half_statistics()) ok = false;   // what apply_view reads during the update
            const bool drawOld = o.frame(frame_us, now, lagUs), drawNew = n.frame(frame_us, now, lagUs);
            if (drawOld != drawNew) ok = false;
            int64_t busy = 0;
            if (drawOld && drawNew) {
                ++drawn;
                const int64_t tick = updateUs + rnd(200), statsSet = tick * statsPermille / 1000;
                o.meter_window_.stats_set += statsSet;   n.a.add_cost(app::DisplayCost::StatisticsInUpdate, statsSet);
                const bool stop = rnd(600) == 0;         // playback ended during this update
                o.update_done(tick, now + tick, lagUs, !stop);
                n.update_done(tick, now + tick, lagUs, !stop);
                if (stop) running = false;
                const int64_t paint = rnd(1500);         // the frame's painting, after the update
                o.meter_window_.paint += paint;          n.a.add_cost(app::DisplayCost::Moving, paint);
                busy = tick + paint;
            }
            else ++skipped;
            // the next frame: one period of the screen later, or later still when the drawing took longer
            now += std::max<int64_t>(1000000 / native + rnd(200) - 100, busy + rnd(100));
            if (o.tier_state_.tier != n.a.tier() || o.tier_changes_ != n.tier_changes_ || o.tier_native_hz_ != n.a.native_hz() ||
                o.ladder_.count != n.a.ladder().count || o.tier_params_.budget != n.a.params().budget || o.tier_log_ != n.tier_log_ ||
                o.lag_reads != n.lag_reads) ok = false;
            if (!ok && firstMismatch.empty())
                firstMismatch = "case " + std::to_string(c) + " step " + std::to_string(step) + "\nold:\n" + o.tier_log_ + "new:\n" + n.tier_log_;
        }
        ++cases;
        if (!ok) ++mismatches;
        totalChanges += o.tier_changes_;
        if (o.tier_changes_ > 0) ++casesWithChanges;
        lagReads += o.lag_reads;
    }
    eq(sec, "the adapter decides as the Linux player's own code did (first difference, if any)", "", firstMismatch);
    eq_i(sec, "generated runs that differ", 0, mismatches);
    eq_i(sec, "generated runs", 3000, cases);
    check(sec, casesWithChanges > 1500 && totalChanges > 10000, "the generated runs move the tier (a comparison of idle runs proves nothing)");
    check(sec, lagReads > 1000, "the generated runs read the engine's lag");
    check(sec, skipped > 100000 && drawn > 100000, "the generated runs both draw and skip frames (the rate cap is compared)");
    std::printf("display-adapter-linux: %d runs, %d tier changes in %d of them, %d lag reads, %lld frames drawn, %lld skipped, %d differ\n",
        cases, totalChanges, casesWithChanges, lagReads, drawn, skipped, mismatches);
}

// The shared drawing rule as Android uses it (DisplayPacingShell), against drawing-rule-table.txt in the table folder. The same table
// is run by the MIDIBottleneck Synth's own copy of the rule (android/companion-bass DrawingRuleHostTest), so the two stay equal
// (the user, 3:00 PM and 4:40 PM 12-10, the project decisions). The table is written by v2/tools/drawing_rule_table_gen.cpp from this rule.
void test_drawing_rule_table()
{
    const std::string sec = "drawing-rule-table";
    std::vector<std::string> lines;
    if (!read_lines("drawing-rule-table.txt", lines)) return;
    std::unique_ptr<app::DisplayPacingShell> shell;
    int scripts = 0, calls = 0, wrong = 0;
    auto st = [](int64_t s, int& tier, int& half, int& rate) {
        tier = static_cast<int>(s & 0xFF); half = (s & app::DisplayPacingShell::StateHalf) ? 1 : 0; rate = static_cast<int>(s >> 16 & 0xFFFF);
    };
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& l = lines[i];
        if (l.empty()) continue;
        const size_t bar = l.find('|');
        std::istringstream a(l.substr(0, bar)), e(l.substr(bar + 1));
        std::string op;
        a >> op;
        int tier = 0, half = 0, rate = 0, xt = 0, xh = 0, xr = 0;
        bool same = true;
        if (op == "S") {
            std::string name; int p = 0, hz = 0;
            a >> name >> p >> hz;
            shell.reset(new app::DisplayPacingShell(p, hz));
            ++scripts;
        }
        else if (op == "I") {
            int budget = 0;
            e >> xt >> xh >> xr >> budget;
            st(shell->state(), tier, half, rate);
            same = tier == xt && half == xh && rate == xr && static_cast<int>(shell->state() >> 32 & 0xFFFF) == budget;
        }
        else if (op == "B") {
            long long t = 0; a >> t; e >> xt >> xh >> xr;
            st(shell->begin_run(t), tier, half, rate);
            same = tier == xt && half == xh && rate == xr;
        }
        else if (op == "F") {
            long long t = 0, over = 0; int hz = 0, xrun = 0, xwin = 0;
            a >> t >> over >> hz; e >> xrun >> xwin >> xt >> xh >> xr;
            const int64_t s = shell->frame(t, over, hz);
            st(s, tier, half, rate);
            same = ((s & app::DisplayPacingShell::StateRun) ? 1 : 0) == xrun && ((s & app::DisplayPacingShell::StateWindow) ? 1 : 0) == xwin
                && tier == xt && half == xh && rate == xr;
            ++calls;
        }
        else if (op == "E") {
            long long t = 0, moving = 0, stats = 0, lag = 0, draw = 0;
            a >> t >> moving >> stats >> lag >> draw; e >> xt >> xh >> xr;
            st(shell->end_update(t, moving, stats, lag, draw), tier, half, rate);
            same = tier == xt && half == xh && rate == xr;
            ++calls;
        }
        else same = false;
        if (!same && ++wrong == 1) fail(sec, "first difference at table line " + std::to_string(i + 1) + ": " + l);
    }
    check(sec, wrong == 0, "every call of the table gives the table's decision");
    check(sec, scripts >= 8 && calls > 1000, "the table has " + std::to_string(scripts) + " scripts and " + std::to_string(calls) + " calls");
}

void test_display_adapter()
{
    const std::string sec = "display-adapter";
    // DD-109: playback behind (the engine's lag over 20 ms) backs drawing off only with 1-2 processors; with 3 or more the adapter
    // ignores the lag (playback has a processor of its own) and never reads it
    {
        const int procs[] = {1, 2, 3, 12};
        for (int p : procs) {
            app::DisplayAdapter a;
            app::DisplayAdapterOptions o;
            o.processors = p;
            a.configure(o);
            a.set_screen_rate(60);
            int64_t now = 1000;
            a.begin_run(now);
            for (int w = 0; w < 10; ++w) now = adapter_window(a, now, 30, 100, 0, 0, 200000);   // cheap drawing, lag 200 ms every update
            const std::string name = std::to_string(p) + " processors, playback behind: ";
            if (p <= 2) check(sec, a.tier() >= 2, name + "steps down");
            else eq_i(sec, name + "ten windows, still the top rung", 0, a.tier());
            eq_i(sec, name + "the rule is " + (p <= 2 ? "on" : "off"), p <= 2 ? 1 : 0, a.params().behind_backoff ? 1 : 0);
        }
    }
    // window accumulation: nothing is decided before half a second; then the three buckets hold the sums
    {
        app::DisplayAdapter a;
        app::DisplayAdapterOptions o;
        o.processors = 12;
        a.configure(o);
        a.set_screen_rate(60);
        a.begin_run(1000);
        for (int i = 1; i <= 29; ++i) {   // 29 updates, 16,000 us apart: 464,000 us
            a.add_cost(app::DisplayCost::Update, 700);
            a.add_cost(app::DisplayCost::StatisticsInUpdate, 200);
            a.add_cost(app::DisplayCost::Moving, 50);
            a.add_cost(app::DisplayCost::Statistics, 30);
            a.add_cost(app::DisplayCost::Fixed, 10);
            a.end_update(1000 + i * 16000, 0);
        }
        eq_i(sec, "window: not closed before half a second", 0, a.windows());
        a.add_cost(app::DisplayCost::Update, 700);
        a.end_update(1000 + 500000, 0);
        eq_i(sec, "window: closed at half a second", 1, a.windows());
        const app::DisplaySample s = a.last_sample();
        eq_i(sec, "window: length", 500000, static_cast<int>(s.window_us));
        eq_i(sec, "window: updates", 30, s.updates);
        eq_i(sec, "window: moving = update - statistics inside it + other moving", 30 * 700 - 29 * 200 + 29 * 50, static_cast<int>(s.moving_us));
        eq_i(sec, "window: statistics", 29 * 230, static_cast<int>(s.statistics_us));
        eq_i(sec, "window: fixed", 290, static_cast<int>(s.fixed_us));
        a.add_cost(app::DisplayCost::Update, 400);
        a.end_update(1000 + 1000000, 0);
        eq_i(sec, "window: the next one starts empty", 400, static_cast<int>(a.last_sample().moving_us + a.last_sample().statistics_us + a.last_sample().fixed_us));
        eq_i(sec, "window: 12 processors use the 50 % budget", 0, a.params().budget == app::display_budget_for_processors(12) ? 0 : 1);
        // the clock's own ticks (Windows: the performance counter): sums are converted once per window
        app::DisplayAdapter q;
        o.ticks_per_second = 3000000;
        q.configure(o);
        q.begin_run(7);
        for (int i = 1; i <= 3; ++i) { q.add_cost(app::DisplayCost::Update, 1000); q.end_update(7 + i * 500000, 0); }   // 3 x 1000 ticks = 1000 us
        eq_i(sec, "ticks: window closes at half a second of ticks", 1, q.windows());
        eq_i(sec, "ticks: summed, then converted", 1000, static_cast<int>(q.last_sample().moving_us));
        eq_i(sec, "ticks: window length in microseconds", 500000, static_cast<int>(q.last_sample().window_us));
    }
    // the Windows player's order of calls: begin_run when live updates start, the options only at the first update
    // (its clock's unit and processors are read there), and the engine's lag read only when lag_wanted says a window will use it
    {
        app::DisplayAdapter a;
        a.begin_run(5000);                         // before configure: only the window's start is taken
        eq_i(sec, "windows order: no lag wanted inside the first half second", 0, a.lag_wanted(5000 + 100) ? 1 : 0);
        app::DisplayAdapterOptions o;
        o.ticks_per_second = 2000000;
        o.processors = 1;
        a.configure(o);
        a.set_screen_rate(60);
        eq_i(sec, "windows order: no lag wanted before half a second of ticks", 0, a.lag_wanted(5000 + 999999) ? 1 : 0);
        eq_i(sec, "windows order: lag wanted when the window closes (rule not chosen yet)", 1, a.lag_wanted(5000 + 1000000) ? 1 : 0);
        a.add_cost(app::DisplayCost::Update, 100);
        a.end_update(5000 + 1000000, 0);
        eq_i(sec, "windows order: the window closed in the configured ticks", 1, a.windows());
        eq_i(sec, "windows order: window length", 500000, static_cast<int>(a.last_sample().window_us));
        eq_i(sec, "windows order: 1 processor backs off for lag, so it is wanted at each close", 1, a.lag_wanted(5000 + 2000000) ? 1 : 0);
        eq_i(sec, "windows order: but not between closes", 0, a.lag_wanted(5000 + 1500000) ? 1 : 0);
        // the lag given only when wanted decides the same as the lag given on every update
        app::DisplayAdapter every, wanted;
        o.ticks_per_second = 1000000;
        every.configure(o); wanted.configure(o);
        every.set_screen_rate(60); wanted.set_screen_rate(60);
        every.begin_run(1000); wanted.begin_run(1000);
        const int64_t lag = every.params().behind_lag_us + 1;
        for (int i = 1; i <= 240; ++i) {
            const int64_t now = 1000 + static_cast<int64_t>(i) * 16667;
            every.add_cost(app::DisplayCost::Update, 300); wanted.add_cost(app::DisplayCost::Update, 300);
            every.end_update(now, lag);
            wanted.end_update(now, wanted.lag_wanted(now) ? lag : 0);
        }
        eq_i(sec, "windows order: lag only when wanted, same tier", every.tier(), wanted.tier());
        eq_i(sec, "windows order: lag only when wanted, same changes", every.tier_changes(), wanted.tier_changes());
        eq_i(sec, "windows order: the lag moved the tier", 1, every.tier_changes() > 0 ? 1 : 0);
        // 3 or more processors, a fixed tier, or adapting off: the lag is never read
        app::DisplayAdapter many, fixed, off;
        o.processors = 12; many.configure(o);
        many.begin_run(1000); many.end_update(1000 + 500000, 0);
        eq_i(sec, "windows order: 12 processors never want the lag", 0, many.lag_wanted(1000 + 1000000) ? 1 : 0);
        o.processors = 1; o.fixed_tier = 2; fixed.configure(o);
        fixed.begin_run(1000);
        eq_i(sec, "windows order: a fixed tier never wants the lag", 0, fixed.lag_wanted(1000 + 500000) ? 1 : 0);
        o.fixed_tier = -1; o.adaptive = false; off.configure(o);
        off.begin_run(1000);
        eq_i(sec, "windows order: adapting off never wants the lag", 0, off.lag_wanted(1000 + 500000) ? 1 : 0);
    }
    // the screen's rate: the ladder is rebuilt when it differs by more than 15 %, and the tier stays inside the new ladder
    {
        app::DisplayAdapter a;
        app::DisplayAdapterOptions o;
        o.processors = 1;
        a.configure(o);
        a.set_screen_rate(144);
        a.begin_run(1000);
        int64_t now = adapter_window(a, 1000, 72, 100, 0, 0);
        eq_i(sec, "rate: first ladder is the reported screen's", 6, a.ladder().count);
        a.set_screen_rate(160);   // +11 %: kept
        now = adapter_window(a, now, 72, 100, 0, 0);
        eq_i(sec, "rate: +11 % keeps the ladder's rate", 144, a.native_hz());
        for (int w = 0; w < 8; ++w) now = adapter_window(a, now, a.rate_hz() / 2, 30000, 0, 0);   // far over every window: to the bottom
        eq_i(sec, "rate: heavy cost reaches the last rung of the 144 ladder", 5, a.tier());
        a.set_screen_rate(60);
        now = adapter_window(a, now, 5, 30000, 0, 0);
        eq_i(sec, "rate: 144 -> 60 rebuilds the ladder", 5, a.ladder().count);
        eq_i(sec, "rate: native follows", 60, a.native_hz());
        eq_i(sec, "rate: the tier stays inside the new ladder", 4, a.tier());
        a.set_screen_rate(0);   // unknown: kept
        now = adapter_window(a, now, 5, 30000, 0, 0);
        eq_i(sec, "rate: an unknown rate changes nothing", 60, a.native_hz());
        // counted from the frames (Linux today): 120 frames per second seen, half of them drawn
        app::DisplayAdapter c;
        o.count_screen_rate = true;
        o.processors = 12;
        c.configure(o);
        c.begin_run(1000);
        for (int i = 1; i <= 60; ++i) {
            const int64_t t = 1000 + i * 500000 / 60;
            if (c.frame(t) && i % 2 == 0) c.end_update(t, 0); else c.idle(t, 0);
        }
        eq_i(sec, "rate: counted from the frames", 120, c.native_hz());
        eq_i(sec, "rate: counted ladder has the 60 rung", 6, c.ladder().count);
    }
    // a new run starts at the top tier with 3 or more processors; with 1 or 2 the tier is kept
    {
        for (int processors = 2; processors <= 3; ++processors) {
            app::DisplayAdapter a;
            app::DisplayAdapterOptions o;
            o.processors = processors;
            a.configure(o);
            a.set_screen_rate(60);
            a.begin_run(1000);
            int64_t now = 1000;
            for (int w = 0; w < 4; ++w) now = adapter_window(a, now, 30, 10000, 0, 0);   // 60 % of the thread
            check(sec, a.tier() > 0, "new run: the heavy run stepped down");
            const int before = a.tier(), changes = a.tier_changes();
            now += 3000000;
            a.begin_run(now);
            if (processors >= 3) {
                eq_i(sec, "new run, 3 processors: back at the top tier", 0, a.tier());
                eq_i(sec, "new run, 3 processors: one more tier change", changes + 1, a.tier_changes());
                char line[200];
                app::format_display_tier_line(line, sizeof(line), a.last_change());
                char expected[200];
                std::snprintf(expected, sizeof(expected), "t=5.00s tier %d->0 rate=60 half_stats=0 (a new run of live updates starts at the top)\n", before);
                check(sec, std::string(line) == expected, std::string("new run: log line, got ") + line);
                app::format_display_tier_line(line, sizeof(line), a.last_change(), false);
                check(sec, std::string(line).compare(0, 5, "tier ") == 0, "log line without the time (Linux today)");
                eq_i(sec, "new run: the counters start afresh", 0, a.state().over + a.state().calm + a.state().lower + a.state().probation);
            }
            else {
                eq_i(sec, "new run, 2 processors: the tier is kept", before, a.tier());
                eq_i(sec, "new run, 2 processors: no tier change", changes, a.tier_changes());
            }
            // the window starts afresh: costs from before the run began are not counted
            a.add_cost(app::DisplayCost::Update, 123);
            a.begin_run(now);
            now = adapter_window(a, now, 30, 10, 0, 0);
            eq_i(sec, "new run: the window starts empty", 300, static_cast<int>(a.last_sample().moving_us));
        }
        // the step-down line names the share
        app::DisplayAdapter a;
        app::DisplayAdapterOptions o;
        o.processors = 1;
        a.configure(o);
        a.set_screen_rate(60);
        a.begin_run(1000);
        const bool changed = [&] { a.add_cost(app::DisplayCost::Update, 150000); return a.end_update(501000, 0); }();
        char line[200];
        app::format_display_tier_line(line, sizeof(line), a.last_change());
        check(sec, changed && std::string(line) == "t=0.50s tier 0->1 rate=60 half_stats=1 (drawing 30.0% of the interface thread)\n",
            std::string("step-down log line, got ") + line);
        a.end_update(1001000, 20000);   // playback behind (1 processor): one more step
        app::format_display_tier_line(line, sizeof(line), a.last_change());
        check(sec, std::string(line) == "t=1.00s tier 1->2 rate=30 half_stats=1 (playback behind, drawing 0.0%)\n", std::string("behind log line, got ") + line);
        eq_i(sec, "time in tier 0", 500000, static_cast<int>(a.tier_ticks(0, 1500000)));
        eq_i(sec, "time in the current tier runs on", 499000, static_cast<int>(a.tier_ticks(2, 1500000)));
    }
    // the rate cap is an accumulating deadline: a 90 Hz screen capped at 60 averages 60, a 144 Hz one too; no cap at 60 Hz
    {
        const int screens[3] = { 90, 144, 60 };
        for (int k = 0; k < 3; ++k) {
            app::DisplayAdapter a;
            app::DisplayAdapterOptions o;
            o.processors = 12;
            o.fixed_tier = 2;   // 90 and 144 Hz: the 60 per second rung; 60 Hz: the 30 per second rung
            a.configure(o);
            a.set_screen_rate(screens[k]);
            a.begin_run(1);
            int updates = 0, longestSkipRun = 0, skipRun = 0;
            const int frames = screens[k] * 100;   // 100 seconds
            for (int i = 0; i < frames; ++i) {
                const int64_t t = 1 + static_cast<int64_t>(i) * 1000000 / screens[k];
                if (a.frame(t)) { ++updates; skipRun = 0; a.end_update(t + 100, 0); }
                else { ++skipRun; longestSkipRun = std::max(longestSkipRun, skipRun); a.idle(t, 0); }
            }
            const int wanted = (screens[k] == 60 ? 30 : 60) * 100;
            check(sec, updates >= wanted - 30 && updates <= wanted + 30,
                "rate cap: " + std::to_string(screens[k]) + " Hz screen averages " + std::to_string(wanted / 100) + " updates per second, got " +
                std::to_string(updates) + " in 100 s");
            eq_i(sec, "rate cap: skipped frames are counted (" + std::to_string(screens[k]) + " Hz)", frames - updates, static_cast<int>(a.cap_skipped()));
            eq_i(sec, "rate cap: evenly spread (" + std::to_string(screens[k]) + " Hz)", screens[k] == 144 ? 2 : 1, longestSkipRun);
            eq_i(sec, "rate cap: rate_cap_hz", wanted / 100, a.rate_cap_hz());
        }
        app::DisplayAdapter a;   // tier 0: every frame is drawn
        app::DisplayAdapterOptions o;
        o.processors = 12;
        a.configure(o);
        a.set_screen_rate(90);
        a.begin_run(1);
        int updates = 0;
        for (int i = 0; i < 900; ++i) if (a.frame(1 + static_cast<int64_t>(i) * 1000000 / 90)) ++updates;
        eq_i(sec, "rate cap: none at tier 0", 900, updates);
        eq_i(sec, "rate cap: rate_cap_hz 0 at tier 0", 0, a.rate_cap_hz());
    }
    // fixed cost is not scaled with the rate: 4 % of the thread as fixed cost lets the 30/s rung climb, the same 4 % as
    // per-update cost does not (it would be 8 % at 60 per second)
    {
        for (int asFixed = 0; asFixed <= 1; ++asFixed) {
            app::DisplayAdapter a;
            app::DisplayAdapterOptions o;
            o.processors = 1;
            a.configure(o);
            a.set_screen_rate(60);
            a.begin_run(1000);
            int64_t now = 1000;
            for (int w = 0; w < 2; ++w) now = adapter_window(a, now, a.rate_hz() / 2, 10000, 0, 0);   // far over twice: tier 2 (30/s)
            eq_i(sec, "fixed cost: starts at the 30/s rung", 2, a.tier());
            for (int w = 0; w < 6; ++w) {
                if (asFixed) now = adapter_window(a, now, 15, 0, 0, 20000);
                else { a.add_cost(app::DisplayCost::Update, 20000); now = adapter_window(a, now, 15, 0, 0, 0); }
            }
            eq_i(sec, asFixed ? "fixed cost: 4 % fixed climbs after 6 calm windows" : "fixed cost: 4 % per-update cost stays", asFixed ? 1 : 2, a.tier());
            eq_i(sec, "fixed cost: the bucket it was counted in", 20000, static_cast<int>(asFixed ? a.last_sample().fixed_us : a.last_sample().moving_us));
        }
    }
    // replay: the same samples as the display-tiers closed loops give the same tier sequence
    {
        check(sec, run_adapter_tiers(60, 60, 4000, 0) == run_tiers(app::make_display_ladder(60), 60, 60, 4000, 0), "replay: heavy cost at 60 Hz, same tiers as the rule");
        check(sec, run_adapter_tiers(60, 40, 200, 3000) == run_tiers(app::make_display_ladder(60), 60, 40, 200, 3000), "replay: statistics-heavy at 60 Hz, same tiers");
        check(sec, run_adapter_tiers(144, 60, 1500, 600) == run_tiers(app::make_display_ladder(144), 144, 60, 1500, 600), "replay: 144 Hz, same tiers");
        std::vector<int> t = run_adapter_tiers(60, 60, 4000, 0);
        eq_i(sec, "replay: heavy cost settles at the 15/s rung (tier 3)", 3, t.back());
    }
    // test switches: a fixed tier never moves; adapting off never moves
    {
        app::DisplayAdapter a, b;
        app::DisplayAdapterOptions o;
        o.processors = 1;
        o.fixed_tier = 9;
        a.configure(o);
        o.fixed_tier = -1;
        o.adaptive = false;
        b.configure(o);
        int64_t na = 1000, nb = 1000;
        a.set_screen_rate(60); b.set_screen_rate(60);
        a.begin_run(na); b.begin_run(nb);
        for (int w = 0; w < 4; ++w) { na = adapter_window(a, na, 30, 10000, 0, 0); nb = adapter_window(b, nb, 30, 10000, 0, 0); }
        eq_i(sec, "fixed tier: limited to the ladder and kept", 4, a.tier());
        eq_i(sec, "fixed tier: one logged change", 1, a.tier_changes());
        eq_i(sec, "adapting off: tier 0 kept", 0, b.tier() + b.tier_changes());
    }
}

// the adapter as Android's player calls it (display_pacing_shell.h is the code behind PlayerBridge.RefreshPacing's JNI
// calls). The cases are the ones PacingHostTest.java ran against the Java copy of the rule, now with the shared numbers.
struct PacingSim {
    app::DisplayPacingShell shell;
    int64_t frameNs;
    int64_t now = 1000000000;
    int64_t frames = 0, updates = 0;
    int maxStep = 0, lastTier = 0;
    int64_t drawingNs = 0;   // the drawing thread's processor time per update, handed over with every update
    int64_t state = 0;
    PacingSim(int processors, int hz) : shell(processors, hz), frameNs(1000000000 / hz) { state = shell.begin_run(now); }
    int tier() const { return static_cast<int>(state & 0xFF); }
    int rate() const { return static_cast<int>((state >> 16) & 0xFFFF); }
    bool half() const { return (state & app::DisplayPacingShell::StateHalf) != 0; }
    void run(double seconds, int64_t costNs, int64_t lagUs, int hz)
    {
        const int64_t end = now + static_cast<int64_t>(seconds * 1e9);
        while (now < end) {
            ++frames;
            state = shell.frame(now, 0, hz);
            int64_t next = now + frameNs;
            if (state & app::DisplayPacingShell::StateRun) {
                ++updates;
                state = shell.end_update(now, costNs * 3 / 4, costNs / 4, lagUs, drawingNs);   // drawingNs: the drawing thread's cost of the update (the phone's budget is one whole processor for the two threads)
                if (costNs > frameNs) next = now + ((costNs + frameNs - 1) / frameNs) * frameNs;
            }
            const int step = tier() > lastTier ? tier() - lastTier : lastTier - tier();
            if (step > maxStep) maxStep = step;
            lastTier = tier();
            now = next;
        }
    }
};

void test_display_pacing_shell()
{
    const std::string sec = "display-pacing-shell";
    // the packed state before the first frame: tier 0, the reported rate, the shared budgets
    {
        app::DisplayPacingShell one(1, 60), two(2, 90), many(8, 120);
        // (project decision of 12-07: one whole processor for the two threads together on phones): the shared numbers times two
        eq_i(sec, "phone budget 1 processor: 20 %", 200, static_cast<int>((one.state() >> 32) & 0xFFFF));
        eq_i(sec, "phone budget 2 processors: 30 %", 300, static_cast<int>((two.state() >> 32) & 0xFFFF));
        eq_i(sec, "phone budget 3 or more processors: one whole processor", 1000, static_cast<int>((many.state() >> 32) & 0xFFFF));
        eq_i(sec, "the platform setting: 100 leaves the shared numbers (10, 15, 50 %)", 100 + 150 + 500,
            static_cast<int>(app::display_budget_for_processors(1, 100) * 1000 + 0.5) + static_cast<int>(app::display_budget_for_processors(2, 100) * 1000 + 0.5) +
            static_cast<int>(app::display_budget_for_processors(8, 100) * 1000 + 0.5));
        eq_i(sec, "the platform setting: the default is 100", 0, app::display_budget_for_processors(8) == 0.50 && app::display_params_for_processors(2).budget == 0.15 ? 0 : 1);
        eq_i(sec, "the platform setting: never above one whole processor", 1000, static_cast<int>(app::display_budget_for_processors(8, 400) * 1000 + 0.5));
        {
            app::DisplayAdapterOptions o; o.processors = 8;
            app::DisplayAdapter desktop; desktop.configure(o); desktop.set_screen_rate(60); desktop.begin_run(1000000); desktop.frame(1000000); desktop.end_update(1000000, 0);
            eq_i(sec, "an adapter without the setting keeps 50 % (Windows, Linux)", 500, static_cast<int>(desktop.params().budget * 1000 + 0.5));
        }
        eq_i(sec, "before the first frame: tier 0, not half", 0, static_cast<int>(many.state() & 0x3FF));
        eq_i(sec, "before the first frame: the reported rate", 120, static_cast<int>((many.state() >> 16) & 0xFFFF));
        eq_i(sec, "ticks are nanoseconds: the first frame runs", 1, (many.frame(5000000000LL, 0, 120) & app::DisplayPacingShell::StateRun) ? 1 : 0);
    }
    // cheap updates stay at the screen's rate
    {
        PacingSim s(8, 60);
        s.run(10, 1500000, 0, 60);
        eq_i(sec, "cheap: tier 0", 0, s.tier());
        eq_i(sec, "cheap: an update on every frame", s.frames, s.updates);
        eq_i(sec, "cheap: rate 60, all statistics", 60, s.rate() + (s.half() ? 1000 : 0));
    }
    // 8 processors: 5 ms of each 16.7 ms frame is 30 %: over the old Java budget (25 %), under the shared one (50 %): no step
    {
        PacingSim s(8, 60);
        s.run(10, 5000000, 0, 60);
        eq_i(sec, "30 % of the thread with 3+ processors: stays at tier 0", 0, s.tier());
    }
    // 12 ms of 16.7 ms is 72 %: with 3+ processors one step after 4 windows over (2 s), never at once, one tier at a time
    {
        PacingSim s(8, 60);
        s.drawingNs = 8000000;   // with the drawing thread 120 % of a processor, over the phone budget of one whole processor
        s.run(1.6, 12000000, 0, 60);
        eq_i(sec, "120 %: no step in the first three windows (no at-once step with 3+ processors)", 0, s.tier());
        s.run(0.6, 12000000, 0, 60);
        eq_i(sec, "120 %: one step down after four windows over", 1, s.tier());
        s.run(12, 12000000, 0, 60);
        eq_i(sec, "120 %: never more than one tier per decision", 1, s.maxStep);
        check(sec, s.tier() >= 2 && s.rate() <= 30, "120 %: a persistent cost reaches a capped tier (30 a second or less)");
        // back up: cheap updates bring it to the top (the shared rule's climb)
        s.drawingNs = 0;
        s.run(40, 1000000, 0, 60);
        eq_i(sec, "cheap again: back at tier 0", 0, s.tier());
    }
    // a new run: with 3+ processors it starts at the top, with 2 the tier is kept (Android kept it always before)
    {
        PacingSim many(8, 60), few(2, 60);
        many.drawingNs = 8000000;
        many.run(8, 12000000, 0, 60);
        few.run(8, 12000000, 0, 60);
        check(sec, many.tier() >= 1 && few.tier() >= 1, "new run: both stepped down first");
        const int fewTier = few.tier();
        many.now += 3000000000LL; few.now += 3000000000LL;
        many.state = many.shell.begin_run(many.now);
        few.state = few.shell.begin_run(few.now);
        eq_i(sec, "new run with 8 processors: the top tier", 0, many.tier());
        eq_i(sec, "new run with 2 processors: the tier is kept", fewTier, few.tier());
    }
    // playback behind backs off only with 1 or 2 processors
    {
        PacingSim few(2, 60), many(8, 60);
        few.run(3, 500000, 30000, 60);
        many.run(3, 500000, 30000, 60);
        check(sec, few.tier() >= 1, "2 processors: playback 30 ms late steps the display down");
        eq_i(sec, "8 processors: playback lag does not change the display", 0, many.tier());
        few.run(60, 500000, 30000, 60);
        eq_i(sec, "60 Hz ladder: half statistics, then 30, 15, 10", 4 * 100 + 10, few.tier() * 100 + few.rate());
        PacingSim few120(2, 120);
        few120.run(60, 500000, 30000, 120);
        eq_i(sec, "120 Hz ladder: also 60 below the screen", 5 * 100 + 10, few120.tier() * 100 + few120.rate());
    }
    // a 60 cap on a 90 Hz screen averages 60 updates per second (the accumulating deadline)
    {
        PacingSim s(2, 90);
        int guard = 0;
        while (s.rate() > 60 && guard++ < 100) s.run(0.5, 300000, 30000, 90);
        eq_i(sec, "90 Hz: reached the 60 cap", 60, s.rate());
        check(sec, s.half(), "90 Hz: capped tiers draw half the statistics");
        const int64_t u = s.updates, f = s.frames;
        s.run(0.45, 100000, 0, 90);   // less than a window: the tier cannot move
        const double perSecond = static_cast<double>(s.updates - u) / (static_cast<double>(s.frames - f) / 90.0);
        check(sec, perSecond > 55.0 && perSecond < 65.0, "90 Hz capped at 60: about 60 updates per second");
    }
    // the whole cost. The Sony's figures of 12-07 (60 Hz, 8 processors): interface thread 7 ms an update (42 %),
    // drawing thread 7 ms an update (42 %), the latter handed over with the update that closes a window.
    {
        struct Whole {
            app::DisplayPacingShell shell;
            int64_t now = 1000000000, frameNs = 1000000000 / 60, state = 0, sinceRead = 0, updates = 0, asked = 0;
            int lowest = 0;
            Whole() : shell(8, 60) { state = shell.begin_run(now); }
            int tier() const { return static_cast<int>(state & 0xFF); }
            int rate() const { return static_cast<int>((state >> 16) & 0xFFFF); }
            void run(double seconds, int64_t interfaceNs, int64_t drawingNs)
            {
                const int64_t end = now + static_cast<int64_t>(seconds * 1e9);
                for (; now < end; now += frameNs) {
                    const int64_t f = shell.frame(now, 0, 60);
                    state = f;
                    if (!(f & app::DisplayPacingShell::StateRun)) continue;
                    ++updates; ++sinceRead;
                    int64_t drawing = 0;
                    if (f & app::DisplayPacingShell::StateWindow) { drawing = drawingNs * sinceRead; sinceRead = 0; ++asked; }
                    state = shell.end_update(now, interfaceNs - 500000, 500000, 0, drawing);
                    if (tier() > lowest) lowest = tier();
                }
            }
        };
        Whole alone;
        alone.run(30, 7000000, 0);
        eq_i(sec, "whole cost: the interface thread alone at 42 % stays at the top", 0, alone.lowest);
        check(sec, alone.asked >= 55 && alone.asked <= 60, "whole cost: the drawing thread is asked for once per half-second window");
        eq_i(sec, "whole cost: a window closes exactly on each update that was asked", static_cast<int>(alone.asked), alone.shell.adapter().windows());
        Whole both;
        both.run(1.9, 7000000, 12000000);
        eq_i(sec, "whole cost 114 %: no step in the first three windows", 0, both.tier());
        both.run(0.4, 7000000, 12000000);
        eq_i(sec, "whole cost 114 %: half statistics after four windows over", 1, both.tier());
        both.run(2.3, 7000000, 12000000);
        eq_i(sec, "whole cost 114 %: 30 updates a second after four more", 2 * 100 + 30, both.tier() * 100 + both.rate());
        both.lowest = 0;
        const int64_t u = both.updates;
        both.run(60, 7000000, 12000000);
        eq_i(sec, "whole cost 57 % at 30 a second: never lower than 30", 2, both.lowest);
        // every 10 seconds one rung up is tried (60 a second with half the statistics) and given up after two windows over
        const double perSecond = static_cast<double>(both.updates - u) / 60.0;
        check(sec, perSecond > 31.0 && perSecond < 35.0, "whole cost: 30 a second with about one second in eleven at 60");
        both.state = both.shell.begin_run(both.now);
        eq_i(sec, "whole cost: a new run starts at the top again", 0, both.tier());
    }
    // the late-frame overrun is counted as cost of the updates
    {
        PacingSim with(1, 60), without(1, 60);
        for (int i = 0; i < 40; ++i) {   // 0.67 s of frames, each update 0.5 ms (3 %); `with` also reports 8 ms overrun a frame (51 %; far over the phone budget of 20 % with 1 processor is above 40 %)
            with.state = with.shell.frame(with.now, i ? 8000000 : 0, 60);
            with.state = with.shell.end_update(with.now, 400000, 100000, 0);
            without.state = without.shell.frame(without.now, 0, 60);
            without.state = without.shell.end_update(without.now, 400000, 100000, 0);
            with.now += with.frameNs; without.now += without.frameNs;
        }
        eq_i(sec, "overrun counted: 1 processor far over 20 % steps down at the first window", 1, with.tier());
        eq_i(sec, "no overrun: stays", 0, without.tier());
        // the screen's rate reported with the frames rebuilds the ladder when it differs by more than 15 %
        eq_i(sec, "ladder made for the reported 60", 60, with.shell.adapter().native_hz());
        for (int i = 0; i < 80; ++i) { with.shell.frame(with.now, 0, 90); with.state = with.shell.end_update(with.now, 100000, 0, 0); with.now += 11111111; }
        eq_i(sec, "ladder rebuilt for a screen measured at 90", 90, with.shell.adapter().native_hz());
    }
}

// The shared word table (prompt 019, W1): sanity of the table and the drift guard for the checked-in Java file.
std::string g_words_java = "v2/android/words/src/main/java/org/midibottleneck/words/UiWords.java";
bool g_words_java_given = false;   // the path came from the command line (then a missing file is always a failure)

void test_ui_words()
{
    using app::UiWord;
    check("ui-words", std::string(app::ui_word(UiWord::SoundGaps)) == "Sound gaps", "name lookup");
    check("ui-words", std::string(app::ui_word(UiWord::QueueAgeLimitOption)) == "Limit queue by waiting time (\xC2\xB5" "s)", "Windows wording of the title-bar option");
    std::vector<std::string> wl = app::ui_choices(UiWord::WaitLimit);
    check("ui-words", wl.size() == 6 && wl[2] == "2 s" && app::ui_default_index(UiWord::WaitLimit) == 2, "Wait limit choices and default");
    check("ui-words", app::ui_choice_shown(UiWord::WaitLimit, 2) == "2 s (default)" && app::ui_choice_shown(UiWord::WaitLimit, 1) == "1 s", "default mark");
    // the closed drop-down box shows the line without " (default)"; the open list keeps it
    check("ui-words", app::ui_without_default_mark(app::ui_choice_shown(UiWord::WaitLimit, 2)) == "2 s" && app::ui_without_default_mark("1 s") == "1 s"
        && app::ui_without_default_mark("Wait (default), every") == "Wait, every" && app::ui_without_default_mark("") == "", "closed box drops the default mark");
    check("ui-words", std::string(app::ui_unit(UiWord::ExtraDelay)) == "ms" && std::string(app::ui_unit(UiWord::SoundGaps)).empty(), "units");
    check("ui-words", (app::ui_flags(UiWord::WaitLimit) & app::kUiWAIT_ONLY) != 0 && app::ui_flags(UiWord::SoundGaps) == 0, "flags");
    // every text is non-empty and no two ids share the same text (a name must mean one thing)
    bool ok = true;
    for (int i = 0; i < static_cast<int>(UiWord::Count_); ++i) {
        const std::string a = app::ui_word(static_cast<UiWord>(i));
        if (a.empty()) ok = false;
        for (int k = i + 1; k < static_cast<int>(UiWord::Count_); ++k)
            if (a == app::ui_word(static_cast<UiWord>(k))) { ok = false; std::printf("  duplicate word text: %s\n", a.c_str()); }
    }
    check("ui-words", ok, "no empty text, no two ids with the same text");
    // (review F8): a line break must not reach Java as \u000a (Java reads that as a real line break: compile error)
    check("ui-words", app::ui_words_java_detail::literal("a\nb\tc\rd") == "\"a\\nb\\tc\\rd\"", "Java literal: line break, tab and return as \\n \\t \\r");
    check("ui-words", app::ui_words_java_detail::literal("\x01" "\xC2\xB5" "\"\\") == "\"\\u0001\\u00b5\\\"\\\\\"", "Java literal: other control and non-ASCII characters as \\uXXXX, quote and backslash escaped");
    // (review F4): the companion's "Queue age limit" box is in milliseconds (AdvancedOptions: range 0 to 5000 ms)
    check("ui-words", std::string(app::ui_unit(UiWord::QueueAgeLimitBox)) == "ms", "Queue age limit box unit is ms");
    // drift guard: the checked-in Java file must be exactly what the tool writes
    std::ifstream f(g_words_java.c_str(), std::ios::binary);
    if (!f && !g_words_java_given && !std::ifstream("v2/CMakeLists.txt")) {
        // (review F2): the phone run and the Linux self-test package carry only v2/harness, not the Android sources.
        // Outside a repository checkout, and with no path given, there is nothing to compare: say so instead of failing. From the
        // repository root (v2/CMakeLists.txt is there) or with the path passed as the second argument, a missing file still fails.
        std::printf("  ui-words-java: skipped (no repository here and no UiWords.java path given; the repository runs check it)\n");
        return;
    }
    std::string have((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    have.erase(std::remove(have.begin(), have.end(), '\r'), have.end());
    check("ui-words-java", !have.empty() && have == app::ui_words_java_text(),
          "UiWords.java is out of date or missing: run  midibn-ui-words-java " + g_words_java + "  (from the repository root) and commit the result");
}

// (review F1, F3, F5, F6, F9): the pages take these names from the shared word table; the old hand-typed names (or
// typed copies of table names) must not come back in their sources. Run from the repository root only (the phone run and the Linux
// self-test package carry no sources: skipped there, as the drift check is).
void test_page_sources_use_table()
{
    if (!std::ifstream("v2/CMakeLists.txt")) { std::printf("  ui-words-pages: skipped (not run from the repository root)\n"); return; }
    struct Page { const char* path; std::vector<const char*> banned; };
    const std::string j = "v2/android/player/src/main/java/org/midibottleneck/player/";
    const Page pages[] = {
        { "v2/frontends/win32/synth_page.cpp", { "L\"Late audio", "L\"Late buffers", "L\"Longest buffer", "L\"Late MIDI", "L\"Stolen ", "L\"Shed ",
            "L\"Clipped buffers", "{ L\"DROPPED\",", "{ L\"VOICES\",", "{ L\"LOAD\",", "L\"Most \"", "(D_NOOUT, L\"", "(D_STOPPED, L\"" } },
        { "v2/frontends/gtk/synth_page.cpp", { "Underruns", "\"Shed to keep up", "Slow buffers", "\"Clipped buffers", "CLIPPED BUFFERS", "\"Load (average)",
            "Stolen %s", "Dropped because full", "Hit the wait limit" } },
        { "v2/frontends/win32/main_window.cpp", { "L\"Reset statistics\"", "L\"&Window\"", "L\"&Playback\"", "L\"Overflow:\"", "L\"Chase MIDI state",
            "L\"Preserve playback queue", "L\"Limit queue by waiting", "L\"Scale note interval", "Reset counters and" } },
        { "v2/frontends/gtk/main_window.cpp", { "\"Reset statistics\"", "\"_Window\"", "\"_Playback\"", "\"Overflow:\"", "check(\"Chase MIDI",
            "check(\"Preserve playback", "check(\"Limit queue", "check(\"Scale note" } },
        { "v2/synths/win-synth/src/main.cpp", { "When the event buffer is full", "wait_limit_choices_ms" } },
        { "v2/synths/desktop-common/src/stats_view.cpp", { "\"VOICES\"", "\"NOT PLAYED\"", "\"EVENT BUFFER\"", "\"When full\"" } },
        { "v2/core/src/app/help_text.cpp", { "**Late audio**", "**Underruns**", "**Late buffers**", "**Longest buffer**", "**Late MIDI**", "**QUEUE**: **Dropped**", "**Dropped**, **Late**", "parts of **Dropped**",
            "CLIPPED BUFFERS", "**Clipped buffers**" } },
    };
    const Page android_pages[] = {
        { "SynthTabText.java", { "\"Dropped, ", "\"VOICES\"", "\"EVENT BUFFER\"", "\"Queue fill (of hard limit)\"", "\"Reverb\"," } },
        { "SynthStatsText.java", { "\"Dropped, ", "add(\"Sounding\"", "add(\"Most at once\"", "add(\"Notes stolen\"" } },
        { "MainActivity.java", { "\"Reset statistics\"", "\"Overflow:\"" } },
        { "SynthTabModel.java", { "\"VOICES\"", "\"NOT PLAYED\"" } },
    };
    auto check_page = [](const std::string& path, const std::vector<const char*>& banned) {
        std::ifstream f(path.c_str(), std::ios::binary);
        const std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        check("ui-words-pages", !src.empty(), "read " + path);
        for (const char* b : banned) check("ui-words-pages", src.find(b) == std::string::npos, path + " has no hand-typed " + b);
    };
    // A release tree without the synth apps has no v2/synths/win-synth or desktop-common: their two pages are skipped there
    // (from a full checkout, win-synth/LICENSE is there and a missing page still fails).
    const bool synthApps = static_cast<bool>(std::ifstream("v2/synths/win-synth/LICENSE"));
    for (const Page& p : pages) {
        if (!synthApps && std::string(p.path).compare(0, 10, "v2/synths/") == 0) { std::printf("  ui-words-pages: skipped %s (synth apps not in this tree)\n", p.path); continue; }
        check_page(p.path, p.banned);
    }
    for (const Page& p : android_pages) check_page(j + p.path, p.banned);
    // the Not played parts the pages show under a NOT PLAYED heading are the table's names without "Not played, "
    check("ui-words-pages", std::string(app::ui_word(app::UiWord::NotPlayedNoOutput)) == "Not played, no sound output" &&
          std::string(app::ui_word(app::UiWord::NotPlayedWhileStopped)) == "Not played, while stopped", "Not played parts in the table");
}

// the shared status line rules (decision 12), the same scenarios as Android's SynthStatusLineHostTest, so the desktop
// copy and the Android copy cannot drift apart.
void test_synth_status_line()
{
    using app::SynthStatusLine;
    using app::SynthStatusReading;
    using app::SynthStatusShown;
    using app::SynthStatusState;
    using app::SynthStatusBox;
    using app::SynthStatusOutline;
    const char* sec = "status-line";
    auto companion = [] { SynthStatusReading r; r.known = true; r.companion = true; r.slow_blocks = 0; r.gaps = 0; r.late_messages = 0; r.busy_held_ms = 0; r.send_held_ms = 0; return r; };
    auto inside = [] { SynthStatusReading r; r.known = true; r.slow_blocks = 0; r.gaps = 0; r.late_messages = 0; r.busy_held_ms = 0; r.mix_held_ms = 0; return r; };
    auto state = [](const SynthStatusShown* s) { return s ? static_cast<int>(s->state) : -1; };
    const int NORMAL = 0, SEND = 1, BUSY = 2, SLOW = 3, GAPS = 4, STOPPED = 5;
    const SynthStatusOutline WARN = SynthStatusOutline::Warn, DANGER = SynthStatusOutline::Danger;

    check(sec, std::string(app::synth_status_name(SynthStatusState::Normal)) == "Playing normally" && std::string(app::synth_status_name(SynthStatusState::SendLimit)) == "Held by the send limit"
          && std::string(app::synth_status_name(SynthStatusState::Busy)) == "Synth busy" && std::string(app::synth_status_name(SynthStatusState::TooSlow)) == "Synth too slow"
          && std::string(app::synth_status_name(SynthStatusState::Gaps)) == "Sound gaps", "the five decided state names");
    check(sec, SynthStatusLine::kHoldMs == 750 && SynthStatusLine::kHeldMsPerSecond == 20 && SynthStatusLine::kHeldRunMs == 50, "hold 750 ms, 20 ms a second, 50 ms in a row (as Android)");

    SynthStatusLine l;
    check(sec, l.update(companion(), false, 0) != nullptr && l.update(companion(), false, 10)->state == SynthStatusState::Stopped && l.update(companion(), false, 20)->text == "Stopped", "paused or stopped: the line says Stopped");
    check(sec, l.update(SynthStatusReading(), true, 0) == nullptr, "no figures from the synth: no line");

    l = SynthStatusLine();
    const SynthStatusShown* s = l.update(companion(), true, 1000);
    bool none = true;
    for (int i = 0; s && i < app::kSynthStatusBoxCount; ++i) none = none && s->outline[i] == SynthStatusOutline::None;
    check(sec, state(s) == NORMAL && s->text == "Playing normally" && none, "nothing wrong: Playing normally, no outline");
    const uint64_t changes = l.changes();
    check(sec, l.update(companion(), true, 1100) == s && l.changes() == changes, "an unchanged state is not a change (nothing redrawn)");

    // Held by the send limit
    l = SynthStatusLine();
    SynthStatusReading r = companion();
    l.update(r, true, 0);
    r.send_held_ms = 10; check(sec, state(l.update(r, true, 100)) == NORMAL, "10 ms held in a second: still normal");
    r.send_held_ms = 25; s = l.update(r, true, 400);
    check(sec, state(s) == SEND && s->text == "Held by the send limit" && s->box(SynthStatusBox::QueueFill) == WARN, "25 ms held in a second: Held by the send limit, queue outlined amber");
    // (the total rose at 400; a waiting-time cause counts only on the reading where it rose, so it is held until 400 + 750)
    bool held_on = true;
    for (int t = 500; t <= 1100; t += 100) held_on = held_on && state(l.update(r, true, t)) == SEND;
    check(sec, held_on, "the state stays for 0.75 s after its cause was last seen");
    check(sec, state(l.update(r, true, 1200)) == NORMAL, "then back to normal");
    l = SynthStatusLine();
    r = companion(); r.send_held_now = true;
    check(sec, state(l.update(r, true, 0)) == NORMAL, "a hold just started is not shown yet");
    check(sec, state(l.update(r, true, 60)) == SEND, "one hold of 50 ms or more: shown while it runs");
    l = SynthStatusLine();
    r = companion();
    bool ever_held = false;
    for (int t = 0; t < 10000; t += 100) { r.send_held_ms += 1; ever_held = ever_held || state(l.update(r, true, t)) == SEND; }
    check(sec, !ever_held, "10 ms a second of tiny holds never shows the send limit");

    // Synth busy (companion)
    l = SynthStatusLine();
    r = companion(); r.companion_busy = true;
    s = l.update(r, true, 0);
    check(sec, state(s) == BUSY && s->text == "Synth busy (MIDIBottleneck Synth asked to wait)" && s->box(SynthStatusBox::QueueFill) == WARN, "companion BUSY: Synth busy, queue outlined");
    r.companion_busy = false; r.send_held_ms = 100;
    check(sec, state(l.update(r, true, 500)) == BUSY, "busy wins over the send limit");

    // Synth busy (a synth inside the player)
    l = SynthStatusLine();
    r = inside(); r.buffer_full = true;
    s = l.update(r, true, 0);
    check(sec, state(s) == BUSY && s->text == "Synth busy (event buffer full)" && s->box(SynthStatusBox::EventBufferFill) == WARN, "event buffer full: Synth busy, event buffer outlined");
    l = SynthStatusLine();
    r = inside(); l.update(r, true, 0); r.busy_held_ms = 30;
    check(sec, state(l.update(r, true, 200)) == BUSY, "the player waited 30 ms for the event buffer within a second: Synth busy");
    l = SynthStatusLine();
    r = inside(); l.update(r, true, 0); r.mix_held_ms = 40;
    s = l.update(r, true, 200);
    check(sec, state(s) == BUSY && s->text == "Synth busy (mixing near its limit)" && s->box(SynthStatusBox::RenderNow) == WARN, "render wait holding: Synth busy, Render time outlined");
    l = SynthStatusLine();
    r = inside(); r.send_held_now = true; r.send_held_ms = 500;
    l.update(r, true, 0);
    check(sec, state(l.update(r, true, 100)) == NORMAL, "a synth inside the player has no send limit");

    // Synth too slow
    l = SynthStatusLine();
    r = companion(); r.render_over = true;
    s = l.update(r, true, 0);
    check(sec, state(s) == SLOW && s->text == "Synth too slow (render over 100 %)" && s->box(SynthStatusBox::RenderNow) == DANGER
          && s->box(SynthStatusBox::LateMessages) == SynthStatusOutline::None && s->box(SynthStatusBox::SoundGaps) == SynthStatusOutline::None,
          "render over 100 %: Synth too slow, Render time red; Late messages (still 0) and Sound gaps (not rising) not outlined");
    l = SynthStatusLine();
    r = inside(); l.update(r, true, 0); r.slow_blocks = 3;
    s = l.update(r, true, 100);
    check(sec, state(s) == SLOW && s->box(SynthStatusBox::SlowBlocks) == DANGER && s->box(SynthStatusBox::RenderNow) == SynthStatusOutline::None
          && s->box(SynthStatusBox::RenderMax) == SynthStatusOutline::None && s->box(SynthStatusBox::LateMessages) == SynthStatusOutline::None,
          "a new slow block: Synth too slow, Slow blocks red; Render time (under 100 %), slowest block (under 100 %) and Late messages (not rising) not outlined");
    r.render_max_over = true; r.slow_blocks = 4; r.late_messages = 2;
    s = l.update(r, true, 150);
    check(sec, state(s) == SLOW && s->box(SynthStatusBox::RenderMax) == DANGER && s->box(SynthStatusBox::LateMessages) == WARN,
          "the slowest block reads 100 % or more: red; late messages counted now: amber");
    r.gaps = 4; r.buffer_full = true;
    s = l.update(r, true, 200);
    check(sec, state(s) == SLOW && s->box(SynthStatusBox::SoundGaps) == DANGER, "too slow wins over sound gaps and busy, and outlines the gaps it makes");
    for (int t = 300; t <= 900; t += 100) l.update(r, true, t);
    check(sec, state(l.update(r, true, 950)) == BUSY, "after the hold of too slow (750 ms) the full event buffer (still full) shows");
    check(sec, state(l.update(r, true, 1050)) == BUSY, "and it stays");

    // Readings that stopped (the page was closed or hidden): what was counted meanwhile is not "now" (review F1)
    l = SynthStatusLine();
    r = inside(); l.update(r, true, 0); l.update(r, true, 100);
    r.gaps = 1; r.slow_blocks = 2; r.busy_held_ms = 500;
    check(sec, state(l.update(r, true, 10100)) == NORMAL, "a gap, a slow block and a wait counted during a 10 s break are not shown");
    r.gaps = 2;
    check(sec, state(l.update(r, true, 10200)) == GAPS, "a gap after the break is shown");
    l = SynthStatusLine();
    r = companion(); l.update(r, true, 0); r.send_held_ms = 400;
    check(sec, state(l.update(r, true, 1200)) == NORMAL, "held time booked over a break is not a hold now");

    // Sound gaps
    l = SynthStatusLine();
    r = companion(); l.update(r, true, 0); r.gaps = 1;
    s = l.update(r, true, 100);
    check(sec, state(s) == GAPS && s->text == "Sound gaps (sound ran dry)" && s->box(SynthStatusBox::SoundGaps) == DANGER, "a new gap: Sound gaps, its box red");
    l = SynthStatusLine();
    r = inside(); r.gaps = 5;
    check(sec, state(l.update(r, true, 0)) == NORMAL, "gaps from before (the first reading) are not new");
    l = SynthStatusLine();
    r = inside(); r.gaps = -1; r.output_lost = true;
    s = l.update(r, true, 0);
    check(sec, state(s) == GAPS && s->text == "Sound gaps (sound output stopped)" && s->box(SynthStatusBox::SoundOutput) == DANGER, "the sound output stopped: Sound gaps");
    l = SynthStatusLine();
    r = inside(); r.gaps = 9; l.update(r, true, 0); r.gaps = 0;
    check(sec, state(l.update(r, true, 100)) == NORMAL, "a count that fell (reset) is not a gap");
    l = SynthStatusLine();
    r = inside(); r.render_over = true; l.update(r, true, 0);
    check(sec, state(l.update(r, false, 100)) == STOPPED && state(l.update(inside(), true, 200)) == NORMAL, "Stop forgets the causes: the next play starts normal");
}

// ---- (TRACE-3 rows 1 and 9): the new digit writers against the former code ----
// The former net_format.cpp / display_format.cpp code, copied unchanged (tip 06fabb85), is the reference.
namespace {
namespace old_ref {

typedef std::vector<uint32_t> Limbs;
const uint32_t kBase = 1000000000u;

void multiply_small(Limbs& v, uint32_t m)
{
    uint64_t carry = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        uint64_t cur = static_cast<uint64_t>(v[i]) * m + carry;
        v[i] = static_cast<uint32_t>(cur % kBase);
        carry = cur / kBase;
    }
    while (carry != 0) {
        v.push_back(static_cast<uint32_t>(carry % kBase));
        carry /= kBase;
    }
}

std::string limbs_to_string(const Limbs& v)
{
    std::string text;
    char piece[16];
    for (size_t i = v.size(); i-- > 0;) {
        if (text.empty()) std::snprintf(piece, sizeof piece, "%u", v[i]);
        else std::snprintf(piece, sizeof piece, "%09u", v[i]);
        text += piece;
    }
    return text;
}

struct DecimalDigits {
    std::string digits;
    int scale = 0;
    bool negative = false;
};

DecimalDigits double_to_digits15(double value)
{
    DecimalDigits result;
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    result.negative = (bits >> 63) != 0;
    int exponent = static_cast<int>((bits >> 52) & 0x7FF);
    uint64_t mantissa = bits & 0xFFFFFFFFFFFFFull;
    if (exponent == 0) exponent = 1;
    else mantissa |= 1ull << 52;
    if (mantissa == 0) return result;
    exponent -= 1075;
    Limbs n;
    while (mantissa != 0) {
        n.push_back(static_cast<uint32_t>(mantissa % kBase));
        mantissa /= kBase;
    }
    int decimalExponent = 0;
    if (exponent >= 0) {
        int remaining = exponent;
        while (remaining > 0) {
            int step = remaining > 28 ? 28 : remaining;
            multiply_small(n, 1u << step);
            remaining -= step;
        }
    } else {
        int remaining = -exponent;
        while (remaining > 0) {
            int step = remaining > 13 ? 13 : remaining;
            uint32_t power = 1;
            for (int i = 0; i < step; ++i) power *= 5;
            multiply_small(n, power);
            remaining -= step;
        }
        decimalExponent = exponent;
    }
    std::string text = limbs_to_string(n);
    int scale = static_cast<int>(text.size()) + decimalExponent;
    if (text.size() > 15) {
        bool up = text[15] >= '5';
        text.resize(15);
        if (up) {
            int i = 14;
            while (i >= 0 && text[static_cast<size_t>(i)] == '9') {
                text[static_cast<size_t>(i)] = '0';
                --i;
            }
            if (i < 0) {
                text.insert(text.begin(), '1');
                text.resize(15);
                ++scale;
            } else {
                ++text[static_cast<size_t>(i)];
            }
        }
    }
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (text.empty()) return result;
    result.digits = text;
    result.scale = scale;
    return result;
}

void round_number(DecimalDigits& number, int pos)
{
    std::string& dig = number.digits;
    int length = static_cast<int>(dig.size());
    int i = 0;
    while (i < pos && i < length) ++i;
    if (i == pos && i < length && dig[static_cast<size_t>(i)] >= '5') {
        while (i > 0 && dig[static_cast<size_t>(i - 1)] == '9') --i;
        if (i > 0) ++dig[static_cast<size_t>(i - 1)];
        else {
            ++number.scale;
            dig[0] = '1';
            i = 1;
        }
    } else {
        while (i > 0 && dig[static_cast<size_t>(i - 1)] == '0') --i;
    }
    if (i == 0) {
        number.scale = 0;
        number.negative = false;
        dig.clear();
    } else {
        dig.resize(static_cast<size_t>(i));
    }
}

bool special_value(double value, std::string& text)
{
    if (std::isnan(value)) { text = "NaN"; return true; }
    if (std::isinf(value)) { text = value < 0 ? "-\xE2\x88\x9E" : "\xE2\x88\x9E"; return true; }
    return false;
}

std::string group_digits(const std::string& integerDigits, const format::NumberCulture& culture)
{
    std::string out;
    size_t length = integerDigits.size();
    for (size_t i = 0; i < length; ++i) {
        if (i != 0 && (length - i) % 3 == 0) out += culture.group_separator;
        out += integerDigits[i];
    }
    return out;
}

char digit_at(const DecimalDigits& number, int index)
{
    if (index >= 0 && index < static_cast<int>(number.digits.size())) return number.digits[static_cast<size_t>(index)];
    return '0';
}

std::string integer_part(const DecimalDigits& number)
{
    std::string text;
    if (number.scale > 0) {
        for (int i = 0; i < number.scale; ++i) text += digit_at(number, i);
    } else {
        text = "0";
    }
    return text;
}

std::string format_n(double value, int decimals, const format::NumberCulture& culture)
{
    std::string special;
    if (special_value(value, special)) return special;
    if (decimals < 0) decimals = 0;
    DecimalDigits number = double_to_digits15(value);
    round_number(number, number.scale + decimals);
    std::string text;
    if (number.negative) text += '-';
    text += group_digits(integer_part(number), culture);
    if (decimals > 0) {
        text += culture.decimal_separator;
        for (int k = 0; k < decimals; ++k) text += digit_at(number, number.scale + k);
    }
    return text;
}

std::string format_n0(int64_t value, const format::NumberCulture& culture)
{
    bool negative = value < 0;
    uint64_t magnitude = negative ? (~static_cast<uint64_t>(value) + 1) : static_cast<uint64_t>(value);
    std::string digits = std::to_string(magnitude);
    std::string text;
    if (negative) text += '-';
    text += group_digits(digits, culture);
    return text;
}

std::string format_trimmed(double value, int maxDecimals, const format::NumberCulture& culture)
{
    std::string special;
    if (special_value(value, special)) return special;
    if (maxDecimals < 0) maxDecimals = 0;
    DecimalDigits number = double_to_digits15(value);
    round_number(number, number.scale + maxDecimals);
    std::string text;
    if (number.negative) text += '-';
    text += integer_part(number);
    int lastFraction = 0;
    for (int k = 0; k < maxDecimals; ++k) {
        if (digit_at(number, number.scale + k) != '0') lastFraction = k + 1;
    }
    if (lastFraction > 0) {
        text += culture.decimal_separator;
        for (int k = 0; k < lastFraction; ++k) text += digit_at(number, number.scale + k);
    }
    return text;
}

std::string format_integer(int64_t value)
{
    bool negative = value < 0;
    uint64_t magnitude = negative ? (~static_cast<uint64_t>(value) + 1) : static_cast<uint64_t>(value);
    std::string text;
    if (negative) text += '-';
    text += std::to_string(magnitude);
    return text;
}

std::string pad_int(int32_t value, int width)
{
    bool negative = value < 0;
    uint64_t magnitude = negative ? (~static_cast<uint64_t>(static_cast<int64_t>(value)) + 1) : static_cast<uint64_t>(value);
    std::string digits = std::to_string(magnitude);
    while (static_cast<int>(digits.size()) < width) digits.insert(digits.begin(), '0');
    return negative ? "-" + digits : digits;
}

std::string format_time(int64_t microseconds)
{
    if (microseconds < 0) microseconds = 0;
    int64_t ticks = static_cast<int64_t>(static_cast<uint64_t>(microseconds) * 10u);
    int32_t totalMinutes = format::double_to_int32(static_cast<double>(ticks) / 600000000.0);
    int32_t seconds = static_cast<int32_t>((ticks / 10000000) % 60);
    int32_t milliseconds = static_cast<int32_t>((ticks / 10000) % 1000);
    return pad_int(totalMinutes, 2) + ":" + pad_int(seconds, 2) + "." + pad_int(milliseconds, 3);
}

} // namespace old_ref

uint64_t splitmix64(uint64_t& state)
{
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// A 64-bit value with a random number of significant bits (so every length of digits is common), random sign.
int64_t random_width_value(uint64_t& state)
{
    uint64_t raw = splitmix64(state);
    int bits = static_cast<int>(splitmix64(state) % 65);
    uint64_t value = bits == 64 ? raw : (raw & ((1ull << bits) - 1));
    return static_cast<int64_t>(value);
}

// The comparisons for one integer value (counted in `checks`, mismatches through fail()).
void compare_integer_value(int64_t v, const format::NumberCulture& en, const format::NumberCulture& de, int64_t& checks)
{
    checks += 3;
    std::string a = format::format_n0(v, en), b = old_ref::format_n0(v, en);
    if (a != b) fail("digits", "format_n0 en " + b + " got " + a);
    a = format::format_n0(v, de); b = old_ref::format_n0(v, de);
    if (a != b) fail("digits", "format_n0 de " + show(b) + " got " + show(a));
    a = format::format_integer(v); b = old_ref::format_integer(v);
    if (a != b) fail("digits", "format_integer " + b + " got " + a);
}

void compare_padded(int32_t v, int width, int64_t& checks)
{
    ++checks;
    char buffer[64];
    std::string a(buffer, format::digits::put_padded(buffer, v, width));
    std::string b = old_ref::pad_int(v, width);
    if (a != b) fail("digits", "pad_int(" + std::to_string(v) + ", " + std::to_string(width) + ") " + b + " got " + a);
}

void test_digits()
{
    format::NumberCulture en;
    format::NumberCulture de;
    de.decimal_separator = ",";
    de.group_separator = ".";
    format::NumberCulture wide;   // a separator longer than one byte (U+202F), as some cultures use
    wide.decimal_separator = ",";
    wide.group_separator = "\xE2\x80\xAF";
    int64_t checks = 0;
    for (int64_t v = -200000; v <= 200000; ++v) compare_integer_value(v, en, wide, checks);
    // Around every power of ten and of two, both signs, and the ends of the range.
    for (int k = 0; k < 64; ++k) {
        uint64_t p2 = 1ull << k;
        uint64_t p10 = 1;
        for (int j = 0; j < k && j < 19; ++j) p10 *= 10;
        for (int d = -3; d <= 3; ++d) {
            compare_integer_value(static_cast<int64_t>(p2 + static_cast<uint64_t>(d)), en, de, checks);
            compare_integer_value(-static_cast<int64_t>(p2 + static_cast<uint64_t>(d)), en, de, checks);
            compare_integer_value(static_cast<int64_t>(p10 + static_cast<uint64_t>(d)), en, de, checks);
            compare_integer_value(-static_cast<int64_t>(p10 + static_cast<uint64_t>(d)), en, de, checks);
        }
    }
    compare_integer_value(INT64_MIN, en, de, checks);
    compare_integer_value(INT64_MAX, en, de, checks);
    compare_integer_value(INT64_MIN + 1, en, de, checks);
    uint64_t state = 20261217u;
    for (int i = 0; i < 2000000; ++i) compare_integer_value(random_width_value(state), en, de, checks);
    // pad_int: small values at every width used and beyond, random int32 values, the ends of int32.
    for (int32_t v = -20000; v <= 20000; ++v)
        for (int width = 0; width <= 6; ++width) compare_padded(v, width, checks);
    for (int i = 0; i < 1000000; ++i)
        compare_padded(static_cast<int32_t>(static_cast<uint32_t>(splitmix64(state))), static_cast<int>(splitmix64(state) % 14), checks);
    for (int width = 0; width <= 40; ++width) {
        compare_padded(INT32_MIN, width, checks);
        compare_padded(INT32_MAX, width, checks);
        compare_padded(0, width, checks);
    }
    // format_time over small and random times (wrapping ones included).
    for (int64_t us = 0; us <= 4000000; us += 997) {
        ++checks;
        if (format::format_time(us) != old_ref::format_time(us)) fail("digits", "format_time " + std::to_string(us));
    }
    for (int i = 0; i < 1000000; ++i) {
        int64_t us = random_width_value(state);
        if (splitmix64(state) & 1) us = -us;
        ++checks;
        std::string a = format::format_time(us), b = old_ref::format_time(us);
        if (a != b) fail("digits", "format_time " + std::to_string(us) + " " + b + " got " + a);
    }
    for (int compact = 0; compact < 2; ++compact) {
        ++checks;
        std::string expected = old_ref::format_time(61234567) + (compact ? format::kCompactSeparator : " / ") +
            old_ref::format_time(7000000000000);
        if (format::format_timeline_output(61234567, 7000000000000, compact != 0) != expected)
            fail("digits", "format_timeline_output compact " + std::to_string(compact));
    }
    // format_n and format_trimmed: random bit patterns (subnormals, NaN and infinities included), random magnitudes,
    // and values at the 15-digit rounding edge.
    std::vector<double> values = { 0.0, -0.0, 0.5, 1.5, 2.5, 0.05, 0.15, 999999999999999.5, 9999999999999999.0,
        0.99999999999999994, 0.999999999999999944, 9.9999999999999995e22, 1e15, 1e16, 1e300, 1.7976931348623157e308,
        4.9406564584124654e-324, 2.2250738585072014e-308, 123456789.125, -0.0049999999999999999 };
    for (int i = 0; i < 300000; ++i) {
        uint64_t bits = splitmix64(state);
        double d;
        std::memcpy(&d, &bits, sizeof d);
        values.push_back(d);
        values.push_back(static_cast<double>(random_width_value(state)) / static_cast<double>(1ull << (splitmix64(state) % 40)));
    }
    for (size_t i = 0; i < values.size(); ++i) {
        int decimals = static_cast<int>(i % 9);
        checks += 3;
        std::string a = format::format_n(values[i], decimals, en), b = old_ref::format_n(values[i], decimals, en);
        if (a != b) fail("digits", "format_n " + b + " got " + a);
        a = format::format_n(values[i], 20, de); b = old_ref::format_n(values[i], 20, de);
        if (a != b) fail("digits", "format_n de 20 " + b + " got " + a);
        a = format::format_trimmed(values[i], decimals + 1, en); b = old_ref::format_trimmed(values[i], decimals + 1, en);
        if (a != b) fail("digits", "format_trimmed " + b + " got " + a);
    }
    g_checks += static_cast<int>(checks);
    std::printf("digits: %lld comparisons with the former code\n", static_cast<long long>(checks));
}

// `midibn-ui-tests --digits-exhaustive [threads] [first] [count]`: every 32-bit value (or count values from first)
// through the new writers against std::to_string, snprintf "%u" / "%09u" and the former format_n0, format_integer
// and pad_int. Run by hand (minutes); prints the mismatches and the total.
int run_digits_exhaustive(int threadCount, uint64_t first, uint64_t count)
{
    std::vector<std::thread> threads;
    std::vector<uint64_t> mismatches(static_cast<size_t>(threadCount), 0);
    std::vector<uint64_t> done(static_cast<size_t>(threadCount), 0);
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([t, threadCount, first, count, &mismatches, &done] {
            format::NumberCulture en;
            uint64_t bad = 0;
            uint64_t from = first + count * static_cast<uint64_t>(t) / static_cast<uint64_t>(threadCount);
            uint64_t to = first + count * static_cast<uint64_t>(t + 1) / static_cast<uint64_t>(threadCount);
            char buffer[64];
            char printed[32];
            for (uint64_t x = from; x < to; ++x) {
                const uint32_t u = static_cast<uint32_t>(x);
                char* const end = buffer + 32;
                std::string a(format::digits::write_u32(end, u), end);
                std::snprintf(printed, sizeof printed, "%u", u);
                bool ok = a == std::to_string(u) && a == printed;
                if (u < 1000000000u) {
                    std::snprintf(printed, sizeof printed, "%09u", u);
                    ok = ok && std::string(format::digits::write_9(end, u), end) == printed;
                }
                const int32_t s = static_cast<int32_t>(u);
                ok = ok && format::format_n0(s, en) == old_ref::format_n0(s, en) &&
                    format::format_n0(static_cast<int64_t>(u), en) == old_ref::format_n0(static_cast<int64_t>(u), en) &&
                    format::format_integer(s) == old_ref::format_integer(s) &&
                    format::format_integer(static_cast<int64_t>(u)) == old_ref::format_integer(static_cast<int64_t>(u));
                for (int width = 2; width <= 3; ++width)
                    ok = ok && std::string(buffer, format::digits::put_padded(buffer, s, width)) == old_ref::pad_int(s, width);
                if (!ok && ++bad <= 5) std::printf("MISMATCH at %u\n", u);
            }
            mismatches[static_cast<size_t>(t)] = bad;
            done[static_cast<size_t>(t)] = to - from;
        });
    }
    for (size_t i = 0; i < threads.size(); ++i) threads[i].join();
    uint64_t totalBad = 0, totalDone = 0;
    for (int t = 0; t < threadCount; ++t) {
        totalBad += mismatches[static_cast<size_t>(t)];
        totalDone += done[static_cast<size_t>(t)];
    }
    std::printf("digits-exhaustive: %llu values from %llu, %llu mismatches\n", static_cast<unsigned long long>(totalDone),
        static_cast<unsigned long long>(first), static_cast<unsigned long long>(totalBad));
    std::printf("DIGITS EXHAUSTIVE: %s\n", totalBad == 0 ? "PASS" : "FAIL");
    return totalBad == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && std::strcmp(argv[1], "--digits-exhaustive") == 0) {
        int threads = argc > 2 ? std::atoi(argv[2]) : 1;
        uint64_t first = argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 0;
        uint64_t count = argc > 4 ? std::strtoull(argv[4], nullptr, 10) : (1ull << 32);
        return run_digits_exhaustive(threads < 1 ? 1 : threads, first, count);
    }
    g_dir = argc > 1 ? argv[1] : "v2/harness/expected/ui";
    if (argc > 2) { g_words_java = argv[2]; g_words_java_given = true; }
    std::printf("midibn-ui-tests, tables in %s\n", g_dir.c_str());
    test_format_n();
    test_digits();
    for (int i = 0; i < 2; ++i) test_display_file(i == 0 ? "display-en-US.txt" : "display-de-DE.txt");
    test_sliders();
    test_scrubs();
    test_log_scrub();
    test_timeline();
    test_scale_and_fonts();
    test_scrub_parse();
    test_scrub_scripts();
    test_speed_windows();
    test_statistics_state();
    test_effective_speed_steady();
    test_compact_steps();
    test_help();
    test_display_tiers();
    test_display_adapter();
    test_drawing_rule_table();
    test_display_adapter_matches_windows();
    test_display_adapter_matches_linux();
    test_display_pacing_shell();
    test_ui_words();
    test_page_sources_use_table();
    test_synth_status_line();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) std::printf("UI TESTS: PASS\n");
    else std::printf("UI TESTS: FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
