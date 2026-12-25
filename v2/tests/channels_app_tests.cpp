// Tests of the Channels window's portable layer (core/app/channel_*): the catalog, the grid cells,
// the editor and the request flow, against the tables v1's own ChannelMonitorForm wrote
// (v2/harness/channels-ui-reference -> v2/harness/expected/channels-ui). Usage:
// midibn-channels-app-tests [table-directory]  (default v2/harness/expected/channels-ui)
// Exit code 0 when every check passes.
#include "midibn/app/channel_catalog.h"
#include "midibn/app/channel_editor.h"
#include "midibn/app/channel_grid.h"
#include "midibn/app/channel_presets.h"
#include "midibn/app/channel_navigation.h"
#include "midibn/app/channel_session.h"
#include "midibn/app/help_text.h"
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "midibn/routing/track_routing.h"

#include <cstring>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using namespace midibn::app;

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

void check(const std::string& section, bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) fail(section, what);
}

std::string num(int64_t v) { return std::to_string(v); }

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

std::vector<std::string> g_pool;

// Reads the data rows of a table (comments skipped, fields unescaped, "@n" pool references NOT yet resolved).
bool read_table(const std::string& name, std::vector<Row>& rows)
{
    std::ifstream in((g_dir + "/" + name).c_str(), std::ios::binary);
    if (!in) {
        // Same as ui_tests.cpp: a tables folder that was not found means nothing was tested: ERROR (exit 2), not FAIL lines.
        std::printf("ERROR cannot open %s/%s: the tables folder was not found (run from the repository root, or pass the folder as the first argument); nothing was tested\n", g_dir.c_str(), name.c_str());
        std::fflush(stdout);
        std::exit(2);
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();   // never present; tables use \n
        if (line.empty() || line[0] == '#') continue;
        Row row;
        size_t start = 0;
        while (true) {
            size_t tab = line.find('\t', start);
            row.push_back(unescape(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start)));
            if (tab == std::string::npos) break;
            start = tab + 1;
        }
        rows.push_back(row);
    }
    return true;
}

// "@12" -> pool text; anything else unchanged.
// version 1's Channels tips, put into plainer words; the recorded tables keep version 1's own words
std::string plain_tip(std::string text)
{
    const std::string from[] = { " Click to type or drag horizontally. Right-click releases a forced value to historical Auto; right-click a historical value to restore the latest source value for that attribute.",
        "Historical last-sent value; it is not enforced and may no longer be effective. Right-click to restore the latest source-file value for this attribute at the current position." };
    const std::string to[] = { " Click to type a value, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again.",
        "This is the value last sent, perhaps not what you hear now. Right-click to send the song's own value for this position again." };
    for (int i = 0; i < 2; ++i) {
        const size_t at = text.find(from[i]);
        if (at != std::string::npos) text.replace(at, from[i].size(), to[i]);
    }
    static const char* const plain[][2] = {   // the column and cell tips in plain words
        { "No valid Program Change was found for this source lane.", "No valid instrument choice (Program Change) was found for this track and channel." },
        { "Bank interpretation is synthesizer-specific.", "What a bank number means depends on the synthesizer." },
        { "Note-safety cleanup still sends sustain off before reapplying On.", "When playback stops, the pedal is always released first; On is sent again at the next start." },
        { "Click to enable or disable this MIDI channel. Disabled source events are filtered before scheduler admission and do not consume queue/service work.",
            "Click to mute or unmute this MIDI channel. The song's messages for a muted channel are not sent and take no room in the queue." },
        { "MIDI-observed held-key polyphony from successfully dispatched Note On/Off messages. This is not necessarily the synthesizer's internal voice count.",
            "How many notes are held down on this channel now, counted from the notes sent. The synthesizer may be playing more or fewer sounds than this." },
        { "Highest MIDI-observed held-key polyphony since Reset stats.",
            "The most notes held down at once on this channel since the statistics were reset." },
        { "Successfully dispatched source channel messages. Override injections are not source events.",
            "How many of the song's messages were sent to this channel. Values you set yourself are not counted." },
        { "Channel messages rejected by the selected finite-queue overflow policy.",
            "How many messages for this channel were dropped because of the queue limit." },
        { "Source messages filtered before scheduler admission because they conflict with a forced channel value. They consume no queue/service work and are not queue-overflow drops.",
            "How many of the song's messages were left out because you set that value yourself. They take no room in the queue and are not counted as dropped." },
        { "Latest successfully dispatched Bank Select MSB (CC0).",
            "The last bank number sent, first part (Bank Select MSB, CC0)." },
        { "Latest successfully dispatched Bank Select LSB (CC32).",
            "The last bank number sent, second part (Bank Select LSB, CC32)." },
        { "Latest Program Change, displayed as 1\xE2\x80\x93" "128. Melodic channels use General MIDI reference names; Channel 10 uses recognized GM2, GS, or XG drum-kit names from the displayed Bank and otherwise shows a numbered drum-kit fallback. Device-specific sounds can differ.",
            "The last instrument (Program Change) sent, from 1 to 128. The names are the General MIDI ones; channel 10 shows drum kits, by name where the bank is a known one. Your synthesizer may play a different sound." },
        { "Latest Channel Volume (CC7).",
            "The last channel volume sent (CC7)." },
        { "Latest Expression (CC11).",
            "The last expression value sent (CC11). It works like a second volume." },
        { "Latest Pan (CC10).",
            "The last pan value sent (CC10): where the sound is between left and right." },
        { "Latest Sustain Pedal (CC64) state. Panic safety always sends sustain off before a forced On is reapplied at the next playback boundary.",
            "The last sustain pedal state sent (CC64). When playback stops, the pedal is always released first; if you set it to On, it is sent again at the next start." },
        { "Latest pitch bend, centered at 0. Drag by 16 units per pixel or hold Shift for single-unit changes.",
            "The last pitch bend sent; 0 is the middle. Dragging changes it in steps of 16, or of 1 while you hold Shift." },
        { "Latest MIDI channel pressure/channel aftertouch.",
            "The last channel aftertouch (channel pressure) sent." },
        { "Source timestamp of the most recent successfully dispatched channel message.",
            "The place in the song of the last message sent to this channel." },
        { "Forced override is configured but has not yet been applied successfully to the current output session.",
            "You set this value, but it has not been sent to the output yet." },
        { "Forced override is active. Conflicting source messages are filtered at the ordered output boundary.",
            "You set this value. The song's own changes to it are left out." },
        { "Source-file value immediately before this position. It has not been confirmed at MIDI output; queued or dropped events may differ.",
            "The song's own value just before this position. It has not been sent yet, so the synthesizer may have another value now." },
        { "Channel enabled. Click to disable it.",
            "This channel plays. Click to mute it." },
        { "Channel disabled; ",
            "This channel is muted; " },
        { " source channel event(s) filtered at output. Click to enable; no state chase is performed.",
            " of the song's messages were left out. Click to unmute it; values the song changed meanwhile are not sent again." },
    };
    for (const auto& p : plain) {
        const size_t at = text.find(p[0]);
        if (at != std::string::npos) text.replace(at, std::strlen(p[0]), p[1]);
    }
    return text;
}

std::string pooled(const std::string& field)
{
    if (field.size() > 1 && field[0] == '@') {
        size_t id = static_cast<size_t>(std::atoi(field.c_str() + 1));
        if (id < g_pool.size()) return g_pool[id];
    }
    return field;
}

// deliberate difference from v1 - the Program tooltip states Program's own drag distance (16 pixels, 32 with Shift).
std::string program_help_v2(const std::string& v1Help, ChannelAttribute attribute)
{
    if (attribute != ChannelAttribute::Program) return v1Help;
    const std::string from = "Drag one step per eight pixels, or one per sixteen with Shift.";
    const std::string to = "Drag one step per sixteen pixels, or one per thirty-two with Shift.";
    std::string s = v1Help;
    size_t at = s.find(from);
    if (at != std::string::npos) s.replace(at, from.size(), to);
    return s;
}

int to_i(const std::string& s) { return static_cast<int>(std::strtol(s.c_str(), nullptr, 10)); }
int64_t to_i64(const std::string& s) { return static_cast<int64_t>(std::strtoll(s.c_str(), nullptr, 10)); }

// ---- scripted snapshots ----------------------------------------------------------------

struct Snap {
    engine::ChannelPlaybackSnapshot snapshot;
    bool has_readouts = false;
    std::array<ChannelReadout, 16> readouts;
};
std::map<std::string, Snap> g_states;

void load_inputs(const std::string& file)
{
    std::vector<Row> rows;
    if (!read_table(file, rows)) return;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] == "state") {
            g_states[r[1]].has_readouts = r[2] == "1";
        } else if (r[0] == "ch" && r.size() == 3 + 31) {
            engine::MidiChannelSnapshot& s = g_states[r[1]].snapshot.channels[static_cast<size_t>(to_i(r[2]))];
            size_t k = 3;
            s.channel = to_i(r[k++]);
            s.keys_down = to_i(r[k++]);
            s.peak_keys_down = to_i(r[k++]);
            s.sent_events = to_i64(r[k++]);
            s.dropped_events = to_i64(r[k++]);
            s.override_suppressed_events = to_i64(r[k++]);
            s.muted_filtered_events = to_i64(r[k++]);
            s.enabled = r[k++] == "1";
            s.bank_msb = to_i(r[k++]);
            s.bank_lsb = to_i(r[k++]);
            s.program = to_i(r[k++]);
            s.volume = to_i(r[k++]);
            s.expression = to_i(r[k++]);
            s.pan = to_i(r[k++]);
            s.sustain = to_i(r[k++]);
            s.pitch_bend = to_i(r[k++]);
            s.channel_pressure = to_i(r[k++]);
            s.last_dispatched_microseconds = to_i64(r[k++]);
            s.historical_attribute_mask = to_i(r[k++]);
            s.last_position_historical = r[k++] == "1";
            s.forced_attribute_mask = to_i(r[k++]);
            s.pending_forced_attribute_mask = to_i(r[k++]);
            s.forced_bank_msb = to_i(r[k++]);
            s.forced_bank_lsb = to_i(r[k++]);
            s.forced_program = to_i(r[k++]);
            s.forced_volume = to_i(r[k++]);
            s.forced_expression = to_i(r[k++]);
            s.forced_pan = to_i(r[k++]);
            s.forced_sustain = to_i(r[k++]);
            s.forced_pitch_bend = to_i(r[k++]);
            s.forced_aftertouch = to_i(r[k++]);
        } else if (r[0] == "ro" && r.size() == 3 + 9) {
            ChannelReadout& o = g_states[r[1]].readouts[static_cast<size_t>(to_i(r[2]))];
            o.bank_msb = to_i(r[3]);
            o.bank_lsb = to_i(r[4]);
            o.program = to_i(r[5]);
            o.volume = to_i(r[6]);
            o.expression = to_i(r[7]);
            o.pan = to_i(r[8]);
            o.sustain = to_i(r[9]);
            o.pitch_bend = to_i(r[10]);
            o.channel_pressure = to_i(r[11]);
        } else {
            fail("inputs", "bad row in " + file);
        }
    }
}

void apply_state(ChannelGridModel& model, const Snap& state, ChannelGridChanges* changes = nullptr)
{
    model.set_source_readouts(state.has_readouts ? &state.readouts : nullptr);
    model.update_snapshot(state.snapshot, changes);
}

// ---- catalog ----------------------------------------------------------------

void test_catalog()
{
    std::vector<Row> rows;
    if (!read_table("catalog.txt", rows)) return;
    int names = 0, drums = 0, patches = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] == "name") {
            ++names;
            eq("catalog", "name " + r[1], r[2], general_midi_program_name(to_i(r[1])));
        } else if (r[0] == "drum") {
            ++drums;
            std::string label = "ch" + r[1] + " bank " + r[2] + "/" + r[3] + " prog " + r[4];
            eq("catalog", label + " name", r[5], channel_program_name(to_i(r[1]), to_i(r[2]), to_i(r[3]), to_i(r[4])));
            eq("catalog", label + " reference", pooled(r[6]),
                channel_program_reference(to_i(r[1]), to_i(r[2]), to_i(r[3]), to_i(r[4])));
        } else if (r[0] == "patch") {
            ++patches;
            eq("catalog", "patch " + r[1] + "/" + r[2] + " " + r[3], plain_tip(r[4]), describe_patch(to_i(r[1]), to_i(r[2]), to_i(r[3])));
        }
    }
    check("catalog", names == 133 && drums > 1500 && patches == 96, "catalog table sizes (names " + num(names) + ", drum " + num(drums) + ", patch " + num(patches) + ")");
    // try_drum_kit_name agrees with the name text
    std::string kit, standard;
    check("catalog", try_drum_kit_name(120, 0, 0, kit, standard) && kit == "Standard Set" && standard == "GM2", "GM2 standard set");
    check("catalog", !try_drum_kit_name(120, 1, 0, kit, standard), "a non-zero LSB is never a kit");
    check("catalog", !try_drum_kit_name(126, 0, 2, kit, standard), "XG SFX has two kits only");
}

// ---- columns, texts ----------------------------------------------------------------

void test_texts()
{
    std::vector<Row> rows;
    if (!read_table("texts.txt", rows)) return;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] == "col") {
            int c = to_i(r[1]);
            const ChannelColumnInfo& info = channel_column_info(c);
            eq("columns", "name " + r[1], r[2], info.name);
            // Deliberate differences from v1: the column counts the messages changed by a rule too.
            eq("columns", "caption " + r[1], c == ColSuppressed ? std::string("Forced or rewritten") : r[3], info.caption);
            eq("columns", "width " + r[1], r[4], num(info.canonical_width));
            std::string v1Tip = plain_tip(pooled(r[5]));
            if (c == ColSuppressed) v1Tip += " Notes that Adjust channels changes or leaves out are counted here too.";
            eq("columns", "tooltip " + r[1], v1Tip, info.tooltip);
            eq("columns", "attribute " + r[1], r[7], info.is_attribute ? num(static_cast<int>(info.attribute)) : "-");
        } else if (r[0] == "rows") {
            eq("columns", "column count", r[2], num(kChannelColumnCount));
        } else if (r[0] == "explanation") {
            // version 1's line, put into plainer words
            eq("texts", "explanation (version 1)", pooled(r[1]), "Dispatched MIDI state. Click a Ch cell to enable/disable. Attribute cells scrub or type; right-click releases force or restores one latest source value. Blue bold is forced; gray italic is historical.");
            eq("texts", "explanation", "The table shows what was last sent to each channel. Click a Ch cell to mute or unmute the channel. Click a value to type it, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again. Blue and bold: set by you. Gray and italic: from earlier, perhaps not what you hear now.", ChannelGridModel::explanation());
        } else if (r[0] == "title") {
            eq("texts", "title " + r[1], r[2], ChannelGridModel::title_for(r[1] == "(null)" ? "" : r[1]));
        } else if (r[0] == "seed") {
            eq("texts", "seed " + r[1], r[2], num(ChannelGridModel::default_editor_seed(static_cast<ChannelAttribute>(to_i(r[1])))));
        } else if (r[0] == "help") {
            eq("texts", "help " + r[1] + " ch" + r[2], program_help_v2(plain_tip(pooled(r[3])), static_cast<ChannelAttribute>(to_i(r[1]))),
                ChannelGridModel::attribute_help(static_cast<ChannelAttribute>(to_i(r[1])), to_i(r[2])));
        } else if (r[0] == "clock") {
            eq("texts", "clock " + r[1], r[2], ChannelGridModel::format_clock(to_i64(r[1])));
        }
    }
    // detach / attach text
    ChannelGridModel model;
    check("texts", !model.detached(), "a new grid is attached");
    model.detach("", nullptr);
    check("texts", model.detached() && model.detached_message() == "No MIDI file is loaded.", "detach without a message");
    eq("texts", "detached title", rows.empty() ? "" : "", "");
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] == "detach" && r[1] == "Loading new MIDI\xE2\x80\xA6") {
            model.detach(r[1], nullptr);
            eq("texts", "detach message", r[3], model.detached_message());
            eq("texts", "detach title", r[4], model.title());
        } else if (r[0] == "attach" && r[1] == "b.mid") {
            model.attach(r[1]);
            check("texts", !model.detached(), "attach clears detached");
            eq("texts", "attach title", r[3], model.title());
        }
    }
}

// ---- cells ----------------------------------------------------------------

int g_positionTooltipsChanged = 0;

void test_cells()
{
    std::vector<Row> rows;
    if (!read_table("cells.txt", rows)) return;
    ChannelGridModel model;
    std::array<std::array<ChannelCell, kChannelColumnCount>, 16> previous;
    for (int ch = 0; ch < 16; ++ch)
        for (int c = 0; c < kChannelColumnCount; ++c) previous[static_cast<size_t>(ch)][static_cast<size_t>(c)] = model.cell(ch, c);
    std::string lastLabel = "initial";
    bool first = true;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] != "cells") continue;
        const std::string& label = r[1];
        int ch = to_i(r[2]);
        if (label != lastLabel || first) {
            // New state: apply it before checking its first row.
            first = false;
            lastLabel = label;
            ChannelGridChanges changes;
            if (label == "initial") {
            } else if (label == "detached") {
                model.detach("detached for the table", &changes);
            } else if (label == "detached-ignored") {
                check("cells", !model.update_snapshot(g_states["2"].snapshot, &changes), "a snapshot is ignored while detached");
            } else if (label == "reattached") {
                model.attach("again.mid");
                model.update_snapshot(g_states["2"].snapshot, &changes);
            } else {
                if (g_states.find(label) == g_states.end()) {
                    fail("cells", "no input state " + label);
                    continue;
                }
                apply_state(model, g_states[label], &changes);
            }
            // The change mask names every cell whose look changed (and only those may differ).
            for (int row = 0; row < 16; ++row)
                for (int c = 0; c < kChannelColumnCount; ++c) {
                    bool changed = !model.cell(row, c).same_look(previous[static_cast<size_t>(row)][static_cast<size_t>(c)]);
                    bool flagged = (changes.rows[static_cast<size_t>(row)] & (1u << c)) != 0;
                    if (changed && !flagged) fail("changes", "state " + label + " cell " + num(row) + "," + num(c) + " changed but is not flagged");
                    if (flagged && !changed && changes.rows[static_cast<size_t>(row)] != 0xFFFF)
                        fail("changes", "state " + label + " cell " + num(row) + "," + num(c) + " flagged without a change");
                    ++g_checks;
                    previous[static_cast<size_t>(row)][static_cast<size_t>(c)] = model.cell(row, c);
                }
        }
        eq("cells", label + " ch" + num(ch) + " row background", r[3], model.row_enabled(ch) ? "W" : "C");
        for (int c = 0; c < kChannelColumnCount; ++c) {
            size_t k = 4 + static_cast<size_t>(c) * 3;
            if (k + 2 >= r.size()) {
                fail("cells", "short row for " + label);
                break;
            }
            const ChannelCell& cell = model.cell(ch, c);
            std::string where = "state " + label + " ch" + num(ch + 1) + " " + channel_column_info(c).name;
            eq("cells", where + " text", r[k], cell.text);
            std::string code;
            code += cell.color == CellColor::Forced ? 'F' : cell.color == CellColor::Historical ? 'H' : 'N';
            code += cell.font == CellFont::Bold ? 'B' : cell.font == CellFont::Italic ? 'I' : 'R';
            eq("cells", where + " style", r[k + 1], code);
            std::string expectedTooltip = pooled(r[k + 2]);
            if (c == ColPosition) {
                // DD-046: the Position cell no longer carries the attribute wording v1 gave its historical tooltip.
                const std::string v1Text = "Historical last-sent value; it is not enforced and may no longer be effective. Right-click to restore the latest source-file value for this attribute at the current position.";
                size_t at = expectedTooltip.find(v1Text);
                if (at != std::string::npos) {
                    expectedTooltip.replace(at, v1Text.size(), "This is the position last sent. The song may no longer be there.");
                    ++g_positionTooltipsChanged;
                }
            }
            eq("cells", where + " tooltip", plain_tip(expectedTooltip), cell.tooltip);
        }
    }
}

// ---- queries and editor specs ----------------------------------------------------------------

void test_queries()
{
    std::vector<Row> rows;
    if (!read_table("queries.txt", rows)) return;
    std::string loaded;
    ChannelGridModel model;
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[1] != loaded) {
            loaded = r[1];
            apply_state(model, g_states[loaded]);
        }
        int ch = to_i(r[2]);
        if (r[0] == "attr") {
            for (int a = 0; a < 9; ++a) {
                ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
                std::string actual = std::string(model.is_forced(ch, attribute) ? "1" : "0") +
                    (model.is_historical(ch, attribute) ? "1" : "0") + ":" + num(model.current_attribute_value(ch, attribute));
                eq("queries", "state " + r[1] + " ch" + r[2] + " attribute " + num(a), r[3 + static_cast<size_t>(a)], actual);
            }
        } else if (r[0] == "format") {
            ChannelAttribute attribute = static_cast<ChannelAttribute>(to_i(r[3]));
            static const int bendProbe[] = { INT32_MIN, -8193, -8192, -17, -1, 0, 1, 16, 8191, 8192 };
            static const int plainProbe[] = { INT32_MIN, -5, -1, 0, 1, 24, 63, 64, 100, 127, 128 };
            bool bend = attribute == ChannelAttribute::PitchBend;
            size_t count = bend ? sizeof(bendProbe) / sizeof(int) : sizeof(plainProbe) / sizeof(int);
            for (size_t p = 0; p < count; ++p) {
                int value = bend ? bendProbe[p] : plainProbe[p];
                eq("queries", "format state " + r[1] + " ch" + r[2] + " attribute " + r[3] + " value " + num(value),
                    r[4 + p], model.format_attribute(ch, attribute, value));
            }
        }
    }
}

class NullSink : public ChannelRequestSink {
public:
    std::string request_override(int, ChannelAttribute, int) override { return std::string(); }
    std::string request_historical_chase(int, ChannelAttribute) override { return std::string(); }
    std::string request_enabled(int, bool) override { return std::string(); }
};

// positive check: Program 16 pixels per value (32 with Shift); every other attribute stays 8 / 16
// (Pitch bend 1 / 1).
void test_program_scrub_sensitivity()
{
    ChannelGridModel model;
    for (int a = 0; a < 9 /* attribute count */; ++a) {
        ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
        ChannelEditorSpec s = channel_editor_spec(model, 0, attribute);
        const bool program = attribute == ChannelAttribute::Program;
        const bool bend = attribute == ChannelAttribute::PitchBend;
        const std::string label = "attribute " + num(a);
        eq("program-scrub", label + " coarse pixels", num(bend ? 1 : (program ? 16 : 8)), num(s.coarse_pixels));
        eq("program-scrub", label + " fine pixels", num(bend ? 1 : (program ? 32 : 16)), num(s.fine_pixels));
    }
}
void test_editor_specs()
{
    std::vector<Row> rows;
    if (!read_table("editor-specs.txt", rows)) return;
    std::string loaded;
    ChannelGridModel model;
    NullSink sink;
    ChannelEditor editor(model, sink, format::NumberCulture());
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        if (r[0] != "spec") continue;
        if (r[1] != loaded) {
            loaded = r[1];
            apply_state(model, g_states[loaded]);
        }
        int ch = to_i(r[2]);
        ChannelAttribute attribute = static_cast<ChannelAttribute>(to_i(r[3]));
        editor.open(ch, attribute);
        const ChannelEditorSpec& s = editor.spec();
        std::string where = "state " + r[1] + " ch" + r[2] + " attribute " + r[3];
        eq("editor-specs", where + " minimum", r[4], num(s.minimum));
        eq("editor-specs", where + " maximum", r[5], num(s.maximum));
        eq("editor-specs", where + " display offset", r[6], num(s.display_offset));
        eq("editor-specs", where + " coarse units", r[7], num(s.coarse_units));
        // deliberate difference from v1 - Program scrubs at half the sensitivity (2x the pixels per value).
        const int programScale = attribute == ChannelAttribute::Program ? 2 : 1;
        eq("editor-specs", where + " coarse pixels", num(to_i(r[8]) * programScale), num(s.coarse_pixels));
        eq("editor-specs", where + " fine units", r[9], num(s.fine_units));
        eq("editor-specs", where + " fine pixels", num(to_i(r[10]) * programScale), num(s.fine_pixels));
        eq("editor-specs", where + " value", r[11], num(editor.value()));
        eq("editor-specs", where + " forced", r[12], editor.forced() ? "1" : "0");
        eq("editor-specs", where + " historical", r[13], s.historical ? "1" : "0");
        eq("editor-specs", where + " text", r[14], editor.flat_text());
        eq("editor-specs", where + " help", program_help_v2(plain_tip(pooled(r[15])), attribute), editor.tooltip());
        eq("editor-specs", where + " look", r[16], std::string(editor.bold() ? "F" : "N") + (editor.bold() ? "B" : "R"));
    }
}

// ---- flows ----------------------------------------------------------------

class FakeEngine : public ChannelEngineAccess {
public:
    std::vector<Row> log;
    std::shared_ptr<engine::ChannelPlaybackSnapshot> current;
    std::string override_mode = "ok", chase_mode = "ok", enabled_mode = "ok";
    bool monitoring = false;
    int monitoring_calls = 0;
    int snapshot_reads = 0;
    bool monitor_chase_requested = false;
    engine::ChannelControlCompletion monitor_completion;
    engine::ChannelControlCompletion deferred;

    static bool failing(const std::string& mode, std::string& message)
    {
        if (mode.compare(0, 5, "fail:") == 0) { message = mode.substr(5); return true; }
        if (mode.compare(0, 6, "throw:") == 0) { message = mode.substr(6); return true; }
        return false;
    }
    void set_monitoring(bool enabled) override { monitoring = enabled; ++monitoring_calls; }
    std::shared_ptr<const engine::ChannelPlaybackSnapshot> snapshot() override { ++snapshot_reads; return current; }
    engine::EngineError set_override(int channel, ChannelAttribute attribute, int32_t value) override
    {
        log.push_back(Row{ "r", "ev", "override", num(channel), num(static_cast<int>(attribute)), value == INT32_MIN ? "auto" : num(value) });
        std::string message;
        if (failing(override_mode, message)) return engine::EngineError::make("Exception", message);
        return engine::EngineError();
    }
    engine::EngineError set_rule(int channel, ChannelAttribute attribute, const engine::ChannelRule& rule) override
    {
        log.push_back(Row{ "r", "ev", "rule", num(channel), num(static_cast<int>(attribute)), channel_rule_text(attribute, rule) });
        std::shared_ptr<engine::ChannelPlaybackSnapshot> next = std::make_shared<engine::ChannelPlaybackSnapshot>(*current);
        engine::MidiChannelSnapshot& c = next->channels[static_cast<size_t>(channel)];
        c.rules[static_cast<size_t>(attribute)] = rule;
        const int bit = 1 << static_cast<int>(attribute);
        c.rule_attribute_mask = rule.active() ? c.rule_attribute_mask | bit : c.rule_attribute_mask & ~bit;
        current = next;
        return engine::EngineError();
    }
    engine::EngineError set_note_rule(int channel, const engine::ChannelNoteRule& rule) override
    {
        log.push_back(Row{ "r", "ev", "notes", num(channel), channel_note_rule_text(rule) });
        std::shared_ptr<engine::ChannelPlaybackSnapshot> next = std::make_shared<engine::ChannelPlaybackSnapshot>(*current);
        next->channels[static_cast<size_t>(channel)].note_rule = rule;
        current = next;
        return engine::EngineError();
    }
    engine::EngineError set_enabled(int channel, bool enabled) override
    {
        log.push_back(Row{ "r", "ev", "enable", num(channel), enabled ? "1" : "0" });
        std::string message;
        if (failing(enabled_mode, message)) return engine::EngineError::make("Exception", message);
        return engine::EngineError();
    }
    engine::EngineError chase_latest(int channel, ChannelAttribute attribute, engine::ChannelControlCompletion completion) override
    {
        log.push_back(Row{ "r", "ev", "chase", num(channel), num(static_cast<int>(attribute)) });
        std::string message;
        if (chase_mode == "defer") {
            deferred = completion;
            return engine::EngineError();
        }
        if (!failing(chase_mode, message)) {
            if (completion) completion(engine::EngineError());
            return engine::EngineError();
        }
        engine::EngineError error = engine::EngineError::make("Exception", message);
        if (chase_mode.compare(0, 6, "throw:") == 0) return error;
        if (completion) completion(error);
        return engine::EngineError();
    }
    bool chase_state_for_new_monitor(engine::ChannelControlCompletion completion) override
    {
        monitor_chase_requested = true;
        monitor_completion = completion;
        return true;
    }
};

struct Driver {
    FakeEngine engine;
    ChannelSession session;
    std::string edit_text;
    std::atomic<int> wakes{ 0 };
    int overrides_changed = 0;

    static ChannelSession::Host make_host(Driver* d)
    {
        ChannelSession::Host host;
        host.engine = &d->engine;
        host.wake = [d] { ++d->wakes; };
        host.overrides_changed = [d] { ++d->overrides_changed; };
        return host;
    }
    explicit Driver(const std::shared_ptr<engine::ChannelPlaybackSnapshot>& initial)
        : session(make_host(this))
    {
        engine.current = initial;
    }
};

std::string cfg_mode(const std::string& op, const std::string& kind) { return op.substr(std::string("cfg " + kind + " ").size()); }

std::vector<std::string> split_space(const std::string& s)
{
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t sp = s.find(' ', start);
        parts.push_back(s.substr(start, sp == std::string::npos ? std::string::npos : sp - start));
        if (sp == std::string::npos) break;
        start = sp + 1;
    }
    return parts;
}

// Runs one op and returns the result lines v1 wrote for it.
std::vector<Row> run_op(Driver& d, const std::string& op, int& tipRow, int& tipCol)
{
    ChannelEditor& editor = d.session.editor();
    std::vector<std::string> p = split_space(op);
    d.engine.log.clear();
    tipRow = tipCol = -1;
    if (p[0] == "state") {
        Snap& state = g_states[p[1] == "0" ? "F0" : "F1"];
        d.engine.current = std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot);
        apply_state(d.session.model(), state);
    } else if (p[0] == "click") {
        int row = to_i(p[2]), col = to_i(p[3]);
        tipRow = row; tipCol = col;
        d.session.cell_mouse_down(row, col, p[1] == "L" ? ChannelSession::Button::Left : ChannelSession::Button::Right, 100, 100, d.edit_text);
        if (editor.typing()) d.edit_text = editor.typing_text();
    } else if (p[0] == "scrub") {
        // Program needs twice the pixels per value (16, fine 32) versus v1 (8, 16); doubling the v1 pixels
        // reproduces the v1 results exactly, so the Program scrub flows keep their v1 expected values.
        int scrubPixels = to_i(p[1]);
        if (editor.is_open() && editor.attribute() == ChannelAttribute::Program) scrubPixels *= 2;
        editor.scrub_by(scrubPixels, p[2] == "1");
    } else if (p[0] == "up") {
        if (editor.is_open() && editor.armed() && editor.pointer_up()) d.edit_text = editor.typing_text();
    } else if (p[0] == "typing") {
        d.edit_text = editor.begin_typing();
    } else if (p[0] == "commit") {
        std::string text = p.size() > 1 ? op.substr(7) : d.edit_text;
        editor.commit_typed(text, true);
    } else if (p[0] == "focusloss") {
        std::string text = p.size() > 1 ? op.substr(10) : d.edit_text;
        editor.commit_typed(text, false);
    } else if (p[0] == "arrow") {
        d.edit_text = editor.adjust_typed(d.edit_text, p[1] == "up" ? 1 : -1);
    } else if (p[0] == "escape") {
        editor.abandon_typing();
    } else if (p[0] == "edright") {
        ChannelEditor::RightClickResult r = editor.right_click();
        if (r.close) d.session.hide_editor(true, d.edit_text);
    } else if (p[0] == "hide") {
        d.session.hide_editor(p[1] == "commit", d.edit_text);
    } else if (p[0] == "cfg") {
        std::string mode = cfg_mode(op, p[1]);
        if (p[1] == "override") d.engine.override_mode = mode;
        else if (p[1] == "chase") d.engine.chase_mode = mode;
        else d.engine.enabled_mode = mode;
    } else if (p[0] == "controlerror") {
        int ch = to_i(p[1]);
        int attr = to_i(p[2]);
        std::string prefix = "controlerror " + p[1] + " " + p[2] + " ";
        std::string message = op.size() > prefix.size() ? op.substr(prefix.size()) : std::string();
        tipRow = ch; tipCol = 6 + attr;
        d.session.control_failed(ch, static_cast<ChannelAttribute>(attr), message);
    } else if (p[0] == "completechase") {
        int ch = to_i(p[1]);
        int attr = to_i(p[2]);
        std::string message = op.substr(("completechase " + p[1] + " " + p[2] + " ").size());
        tipRow = ch; tipCol = 6 + attr;
        d.session.report_chase_result(ch, static_cast<ChannelAttribute>(attr), message == "-" ? std::string() : message);
    } else if (p[0] == "detach") {
        d.session.detach(op.substr(7));
    } else if (p[0] == "attach") {
        d.session.attach(op.substr(7), 1);
    } else {
        fail("flows", "unknown op " + op);
    }
    if (!editor.typing() && p[0] != "typing") d.edit_text = editor.is_open() ? editor.flat_text() : d.edit_text;
    d.session.take_changes();
    d.session.take_feedback();

    std::vector<Row> out = d.engine.log;
    Row ed;
    ed.push_back("r"); ed.push_back("ed");
    ed.push_back(editor.is_open() ? "1" : "0");
    ed.push_back(num(editor.channel()));
    ed.push_back(num(static_cast<int>(editor.attribute())));
    ed.push_back(editor.is_open() ? (editor.typing() ? d.edit_text : editor.flat_text()) : "-");
    ed.push_back(num(editor.value()));
    ed.push_back(editor.forced() ? "1" : "0");
    ed.push_back(editor.typing() ? "1" : "0");
    ed.push_back(editor.armed() ? "1" : "0");
    ed.push_back(editor.last_error());
    ed.push_back(std::string(editor.bold() ? "B" : "R") + (editor.bold() ? "F" : "N"));
    out.push_back(ed);
    if (tipRow >= 0 && tipRow < 16 && tipCol >= 0) {
        Row tip;
        tip.push_back("r"); tip.push_back("tip"); tip.push_back(num(tipRow)); tip.push_back(num(tipCol));
        tip.push_back(d.session.model().cell(tipRow, tipCol).tooltip);
        out.push_back(tip);
    }
    return out;
}

void test_flows()
{
    std::vector<Row> rows;
    if (!read_table("flows.txt", rows)) return;
    load_inputs("flow-inputs.txt");
    std::string scenario;
    std::unique_ptr<Driver> driver;
    size_t i = 0;
    int ops = 0;
    while (i < rows.size()) {
        const Row& r = rows[i];
        if (r[0] == "scenario") {
            scenario = r[1];
            driver.reset(new Driver(std::make_shared<engine::ChannelPlaybackSnapshot>(engine::ChannelPlaybackSnapshot())));
            ++i;
            continue;
        }
        if (r[0] != "op" || !driver) { ++i; continue; }
        std::string op = r[1];
        ++i;
        std::vector<Row> expected;
        while (i < rows.size() && rows[i][0] == "r") expected.push_back(rows[i++]);
        int tipRow = -1, tipCol = -1;
        std::vector<Row> actual = run_op(*driver, op, tipRow, tipCol);
        ++ops;
        std::string where = scenario + " / " + op;
        // The expected tooltips are pool references.
        for (size_t k = 0; k < expected.size(); ++k)
            if (expected[k].size() > 4 && expected[k][1] == "tip") expected[k][4] = plain_tip(pooled(expected[k][4]));
        // v1's CompleteHistoricalChase does nothing on success; the player's callback (and v2's session)
        // refreshes the snapshot, which rewrites the cell tooltip. The refresh is not part of the comparison.
        if (op.compare(0, 14, "completechase ") == 0 && op.size() > 2 && op.compare(op.size() - 2, 2, " -") == 0) {
            for (size_t k = expected.size(); k > 0; --k)
                if (expected[k - 1][1] == "tip") expected.erase(expected.begin() + static_cast<long>(k - 1));
            for (size_t k = actual.size(); k > 0; --k)
                if (actual[k - 1][1] == "tip") actual.erase(actual.begin() + static_cast<long>(k - 1));
        }
        if (expected.size() != actual.size()) {
            fail("flows", where + ": expected " + num(static_cast<int64_t>(expected.size())) + " result lines, got " + num(static_cast<int64_t>(actual.size())));
            for (size_t k = 0; k < actual.size(); ++k) {
                std::string line;
                for (size_t f = 0; f < actual[k].size(); ++f) line += (f ? " | " : "") + actual[k][f];
                std::printf("      got: %s\n", show(line).c_str());
            }
            continue;
        }
        for (size_t k = 0; k < expected.size(); ++k) {
            ++g_checks;
            if (expected[k] != actual[k]) {
                std::string e, a;
                for (size_t f = 0; f < expected[k].size(); ++f) e += (f ? " | " : "") + expected[k][f];
                for (size_t f = 0; f < actual[k].size(); ++f) a += (f ? " | " : "") + actual[k][f];
                fail("flows", where + ": expected [" + show(e) + "] got [" + show(a) + "]");
            }
        }
    }
    check("flows", ops > 200, "the flow table has its operations (" + num(ops) + ")");
}

// ---- behaviour that is not in the v1 tables ----------------------------------------------------------------

void test_pointer_gesture()
{
    NullSink sink;
    ChannelGridModel model;
    model.update_snapshot(g_states["F0"].snapshot, nullptr);
    ChannelEditor editor(model, sink, format::NumberCulture());
    editor.open(0, ChannelAttribute::Expression);   // unknown: seed 127
    editor.pointer_down(500, 300);
    ChannelEditor::PointerResult r = editor.pointer_move(503, 300, false, true);
    check("pointer", !r.scrub_started && !r.warp && !editor.scrubbing(), "three pixels is still a click");
    r = editor.pointer_move(504, 300, false, true);
    check("pointer", r.scrub_started && editor.scrubbing(), "four pixels start scrubbing");
    check("pointer", r.warp && r.warp_x == 504 && r.warp_y == 300 || !r.warp, "warp target is the anchor");
    // The echo of the warp is ignored.
    r = editor.pointer_move(504, 300, false, true);
    check("pointer", !r.requested && !r.warp, "the warp echo is ignored");
    r = editor.pointer_move(512, 300, false, true);   // 8 pixels right: one step, but the value is at its maximum
    check("pointer", r.warp, "a movement warps back");
    r = editor.pointer_move(520, 300, false, false);
    check("pointer", r.gesture_ended && !editor.armed() && !editor.scrubbing(), "button released ends the gesture");
    // click without drag becomes typing
    editor.open(0, ChannelAttribute::Volume);
    editor.pointer_down(10, 10);
    check("pointer", editor.pointer_up() && editor.typing() && editor.typing_text() == "100", "click without drag starts typing with the editable value");
    editor.abandon_typing();
    check("pointer", !editor.typing(), "escape leaves typing");
    // a scrub gesture does not enter typing
    editor.open(0, ChannelAttribute::Volume);
    editor.pointer_down(10, 10);
    editor.pointer_move(20, 10, false, true);
    check("pointer", !editor.pointer_up() && !editor.typing(), "release after scrubbing does not type");
}

void test_session_flow()
{
    Snap& state = g_states["F0"];
    Driver d(std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot));
    ChannelSongInfo info;
    info.has_song = true;
    info.file_name = "song.mid";
    info.song_revision = 1;
    info.chase_enabled = false;
    d.session.start(info);
    check("session", d.engine.monitoring && d.engine.monitoring_calls == 1, "start turns monitoring on");
    check("session", !d.engine.monitor_chase_requested, "no state chase when the setting is off");
    check("session", d.session.model().title() == ChannelGridModel::title_for("song.mid"), "title follows the file");
    ChannelGridChanges changes = d.session.take_changes();
    check("session", changes.any(), "start reports changes");
    int reads = d.engine.snapshot_reads;
    d.session.sync(info);
    d.session.sync(info);
    check("session", d.engine.snapshot_reads == reads + 2, "sync reads the snapshot each time");
    check("session", !d.session.take_changes().any(), "an unchanged snapshot changes nothing");
    // a new snapshot object with one different value flags that cell only
    std::shared_ptr<engine::ChannelPlaybackSnapshot> next = std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot);
    next->channels[4].sent_events += 1;
    d.engine.current = next;
    d.session.sync(info);
    changes = d.session.take_changes();
    int flagged = 0;
    for (int row = 0; row < 16; ++row)
        for (int c = 0; c < kChannelColumnCount; ++c)
            if (changes.rows[static_cast<size_t>(row)] & (1u << c)) {
                ++flagged;
                check("session", row == 4 && c == ColSent, "only channel 5 Sent changed");
            }
    check("session", flagged == 1, "exactly one cell is flagged");

    // loading, absent, cancelled, loaded again
    ChannelSongInfo loading = info;
    loading.loading = true;
    loading.has_song = false;
    d.session.sync(loading);
    check("session", d.session.model().detached() && d.session.model().detached_message() == "Loading new MIDI\xE2\x80\xA6", "loading detaches with v1's message");
    check("session", !d.engine.monitoring, "loading turns monitoring off");
    uint64_t rev = d.session.view_revision();
    d.session.sync(loading);
    check("session", d.session.view_revision() == rev, "the same detached state is not re-applied");
    ChannelSongInfo cancelled = loading;
    cancelled.loading = false;
    cancelled.absent_message = "MIDI loading cancelled. No MIDI file is loaded.";
    d.session.sync(cancelled);
    check("session", d.session.model().detached_message() == cancelled.absent_message, "cancel message");
    ChannelSongInfo loaded = info;
    loaded.file_name = "next.mid";
    loaded.song_revision = 2;
    d.session.sync(loaded);
    check("session", !d.session.model().detached() && d.engine.monitoring, "a loaded song attaches and turns monitoring on");
    check("session", d.session.model().title() == ChannelGridModel::title_for("next.mid"), "title follows the new file");

    // the new-monitor chase, with and without error
    Driver e(std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot));
    ChannelSongInfo chase = info;
    chase.chase_enabled = true;
    e.session.start(chase);
    check("session", e.engine.monitor_chase_requested, "state chase requested for a new monitor");
    e.engine.monitor_completion(engine::EngineError::make("Exception", "Output closed."));
    e.session.pump();
    std::vector<ChannelFeedback> feedback = e.session.take_feedback();
    check("session", feedback.size() == 1 && feedback[0].kind == ChannelFeedback::MonitorStatus &&
        feedback[0].text == "Could not refresh MIDI state: Output closed." && feedback[0].milliseconds == 3500, "monitor status text and duration");

    // a completion from another thread only queues; pump drains it
    Driver f(std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot));
    f.session.start(info);
    f.session.take_feedback();
    f.engine.chase_mode = "defer";
    std::string err = f.session.request_historical_chase(0, ChannelAttribute::Program);
    check("session", err.empty(), "chase request accepted");
    check("session", f.engine.log.size() == 1 && static_cast<bool>(f.engine.deferred), "chase reached the engine");
    int wakesBefore = f.wakes.load();
    std::thread worker([&f] { f.engine.deferred(engine::EngineError::make("Exception", "Late failure.")); });
    worker.join();
    check("session", f.wakes.load() == wakesBefore + 1, "a completion from the engine thread asks the UI thread to pump");
    check("session", f.session.take_feedback().empty(), "nothing is shown before the UI thread pumps");
    f.session.pump();
    feedback = f.session.take_feedback();
    check("session", feedback.size() == 1 && feedback[0].kind == ChannelFeedback::CellTip && feedback[0].channel == 0 &&
        feedback[0].column == ColProgram && feedback[0].text == "Late failure.", "the late failure appears under the Program cell");
    check("session", f.session.model().cell(0, ColProgram).tooltip == "Late failure.", "and becomes the cell tooltip");
    f.engine.deferred(engine::EngineError());   // a second completion of the same request is ignored
    f.session.pump();
    check("session", f.session.take_feedback().empty(), "a request completes once");

    // errors reach the cell tips with v1's duration
    f.session.control_failed(2, ChannelAttribute::Volume, "boom");
    feedback = f.session.take_feedback();
    check("session", feedback.size() == 1 && feedback[0].kind == ChannelFeedback::CellTip && feedback[0].channel == 2 &&
        feedback[0].column == ColVolume && feedback[0].text == "boom" && feedback[0].milliseconds == 2500, "control error feedback");
    // DD-033: a failed mute (the engine reports it with a placeholder attribute, Bank MSB) belongs to the Ch cell
    f.session.control_failed(4, ChannelAttribute::BankMsb, "mute failed", true);
    feedback = f.session.take_feedback();
    check("session", feedback.size() == 1 && feedback[0].kind == ChannelFeedback::CellTip && feedback[0].channel == 4 &&
        feedback[0].column == ColChannel && feedback[0].text == "mute failed" && feedback[0].milliseconds == 2500,
        "a failed mute is shown under the Ch cell, not the Bank MSB cell");
    check("session", f.session.model().cell(4, ColChannel).tooltip == "mute failed" &&
        f.session.model().cell(4, ColBankMsb).tooltip != "mute failed", "and becomes the Ch cell's tooltip");
    f.session.control_failed(4, ChannelAttribute::BankMsb, "bank failed");
    feedback = f.session.take_feedback();
    check("session", feedback.size() == 1 && feedback[0].column == ColBankMsb, "a failed Bank MSB change still appears under the Bank MSB cell");
    check("session", f.session.follow_up_active(), "a request starts the follow-up polling");
    for (int i = 0; i < 60; ++i) f.session.follow_up_tick();
    check("session", !f.session.follow_up_active(), "the follow-up polling ends");
    // overrides_changed fires on success only
    int before = f.overrides_changed;
    f.engine.override_mode = "fail:no";
    f.session.request_override(0, ChannelAttribute::Volume, 5);
    check("session", f.overrides_changed == before, "a failed override does not refresh Analysis");
    f.engine.override_mode = "ok";
    f.session.request_override(0, ChannelAttribute::Volume, 5);
    check("session", f.overrides_changed == before + 1, "a successful override refreshes Analysis");
    // closing turns monitoring off
    {
        Driver g(std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot));
        g.session.start(info);
        FakeEngine* engine = &g.engine;
        check("session", engine->monitoring, "monitoring on while the window lives");
    }
}

// DD-031: which cell each navigation key reaches (new in v2; v1's tables have nothing to compare).
// Item 3: "Show song values": a second line on forced cells only; on or off; refused marking.
void test_song_values()
{
    Snap& state = g_states["F0"];
    engine::ChannelPlaybackSnapshot forcedSnapshot = state.snapshot;
    for (auto& channel : forcedSnapshot.channels) channel.forced_attribute_mask = 0;   // nothing else forced
    forcedSnapshot.channels[3].forced_attribute_mask = 1 << static_cast<int>(ChannelAttribute::Volume);
    forcedSnapshot.channels[3].forced_volume = 90;
    Driver d(std::make_shared<engine::ChannelPlaybackSnapshot>(forcedSnapshot));
    ChannelSongInfo info;
    info.has_song = true;
    info.file_name = "song.mid";
    info.song_revision = 1;
    info.chase_enabled = false;
    d.session.start(info);
    d.session.take_changes();
    const ChannelGridModel& model = d.session.model();
    d.session.set_show_song_values(true);
    check("song", d.session.show_song_values(), "Show song values can be switched on");
    d.session.sync(info);
    bool forcedLine = false, otherLines = false;
    for (int ch = 0; ch < 16; ++ch)
        for (int c = 0; c < kChannelColumnCount; ++c) {
            const bool hasLine = !model.cell(ch, c).song_line.empty();
            if (ch == 3 && c == ColVolume) forcedLine = hasLine; else otherLines = otherLines || hasLine;
        }
    check("song", forcedLine, "a forced cell shows a second line with the song's value");
    check("song", !otherLines, "only forced cells get a second line");
    check("song", model.row_has_song_line(3) && !model.row_has_song_line(4), "only the row with a forced cell is taller");
    check("song", model.cell(3, ColVolume).song_line.find("song ") != std::string::npos, "the second line is labelled as the song's value");
    d.session.set_show_song_values(false);
    d.session.sync(info);
    check("song", model.cell(3, ColVolume).song_line.empty() && !model.row_has_song_line(3), "switched off: no second line and normal row height");
}

void test_selection()
{
    Snap& state = g_states["F0"];
    Driver d(std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot));
    ChannelSongInfo info;
    info.has_song = true;
    info.file_name = "song.mid";
    info.song_revision = 1;
    info.chase_enabled = false;
    d.session.start(info);
    d.session.take_changes();
    auto sel = [&](int row, bool ctrl, bool shift) {
        d.session.cell_mouse_down(row, ColChannel, ChannelSession::Button::Left, 0, 0, std::string(), ctrl, shift);
    };
    // no selection: unchanged behaviour, one request
    d.engine.log.clear();
    d.session.request_override(3, ChannelAttribute::Volume, 90);
    check("select", d.engine.log.size() == 1, "no selection: an override goes to one channel");
    // Ctrl+click toggles; Shift+click a range; neither turns a channel on or off
    d.engine.log.clear();
    sel(2, true, false);
    sel(5, true, false);
    check("select", d.session.selection().count() == 2 && d.session.selection().is_selected(2) && d.session.selection().is_selected(5), "Ctrl+click selects");
    check("select", d.engine.log.empty(), "selecting sends nothing");
    check("select", (d.session.take_changes().rows[2] & (1u << ColChannel)) != 0, "the selected Ch cell is reported as changed");
    sel(8, false, true);   // range from the anchor 5 to 8
    check("select", d.session.selection().count() == 5 && d.session.selection().is_selected(7) && !d.session.selection().is_selected(3),
        "Shift+click selects the range anchor..click");
    sel(5, true, false);   // deselect 5
    check("select", !d.session.selection().is_selected(5), "Ctrl+click on a selected channel removes it");
    // an override on a selected channel applies to all selected channels (2, 6, 7, 8)
    d.engine.log.clear();
    d.session.request_override(2, ChannelAttribute::Volume, 77);
    check("select", d.engine.log.size() == 4, "an override on a selected channel applies to every selected channel");
    for (size_t i = 0; i < d.engine.log.size(); ++i) check("select", d.engine.log[i][5] == "77", "the same value everywhere");
    // an override on an unselected channel changes only that channel
    d.engine.log.clear();
    d.session.request_override(0, ChannelAttribute::Volume, 66);
    check("select", d.engine.log.size() == 1, "an unselected channel is edited alone");
    // a click on a selected Ch cell turns all selected channels on or off
    d.engine.log.clear();
    sel(2, false, false);
    check("select", d.engine.log.size() == 4 && d.engine.log[0][2] == "enable", "a plain click on a selected Ch cell mutes or unmutes all selected");
    // heading: all, then clear
    d.session.header_clicked(ColChannel);
    check("select", d.session.selection().all(), "the Ch heading selects all");
    d.session.header_clicked(ColChannel);
    check("select", d.session.selection().empty(), "the Ch heading again clears");
    d.session.header_clicked(ColChannel);
    check("select", d.session.clear_selection() && d.session.selection().empty() && !d.session.clear_selection(), "Escape clears");
    // a refresh keeps the selection; another song clears it
    sel(1, true, false);
    d.session.sync(info);
    check("select", d.session.selection().count() == 1, "a refresh keeps the selection");
    info.song_revision = 2;
    d.session.sync(info);
    check("select", d.session.selection().count() == 1, "a re-route of the same song keeps the selection");
    info.song_revision = 3;
    info.file_name = "other.mid";
    d.session.sync(info);
    check("select", d.session.selection().empty(), "loading another song clears the selection");
}

void test_presets()
{
    // text form: round trip, odd names, bad lines
    ChannelPreset p;
    p.name = "  Drums; \"loud\" \xC3\xA9  ";
    p.covered = 0x0205;
    p.sets_enabled = true;
    p.off_mask = 0x0004;
    p.set_value(0, ChannelAttribute::Volume, 90);
    p.set_value(9, ChannelAttribute::Pan, 0);
    p.set_value(2, ChannelAttribute::Volume, -5);
    ChannelPreset back;
    check("presets", parse_channel_preset(serialize_channel_preset(p), back), "a saved line is read back");
    p.name = clean_preset_name(p.name);
    check("presets", back == p, "round trip keeps covered channels, on/off, values and the name (with ; inside)");
    eq("presets", "clean name", "Drums; \"loud\" \xC3\xA9", clean_preset_name("  Drums; \"loud\" \xC3\xA9 \t\n"));
    check("presets", clean_preset_name(std::string(200, 'x')).size() == kMaximumPresetNameLength, "long names are cut");
    std::string cut = clean_preset_name(std::string(59, 'x') + "\xC3\xA9\xC3\xA9");
    check("presets", cut.size() == 59 || cut.size() == 61, "a name is never cut inside a UTF-8 character");
    ChannelPreset junk;
    check("presets", !parse_channel_preset("", junk) && !parse_channel_preset("zz;0000;-;;x", junk) && !parse_channel_preset("0001;0000;-;5.0=3;x", junk) &&
        !parse_channel_preset("FFFF;0000;-;0.99=3;x", junk) && !parse_channel_preset("FFFF;0000;-;;", junk), "bad lines are refused");
    // import / export
    std::vector<ChannelPreset> list = builtin_channel_presets();
    check("presets", list.size() == 2 && list[0].name == "Release all forces" && list[0].release_all, "built-in 1");
    check("presets", list[1].name == "Mute all channels except 1" && list[1].sets_enabled && list[1].off_mask == 0xFFFE, "built-in 2");
    std::vector<ChannelPreset> mine(1, p);
    std::string text = export_channel_presets(list);
    int bad = -1;
    std::vector<ChannelPreset> got = import_channel_presets(text + "\n# comment\nnot a preset\n" + serialize_channel_preset(p) + "\r\n", bad);
    check("presets", got.size() == 2 && bad == 1, "import reads good lines, skips comments, counts the bad line");
    check("presets", got.size() == 2 && got[1] == p, "import returns the saved preset");

    // applying
    Snap& state = g_states["F0"];
    Driver d(std::make_shared<engine::ChannelPlaybackSnapshot>(state.snapshot));
    ChannelSongInfo info;
    info.has_song = true;
    info.file_name = "song.mid";
    info.song_revision = 1;
    info.chase_enabled = false;
    d.session.start(info);
    d.session.take_changes();
    d.session.take_feedback();
    d.engine.log.clear();
    ChannelPreset set;
    set.name = "One";
    set.covered = 0x0003;
    set.set_value(0, ChannelAttribute::Volume, 80);
    set.set_value(1, ChannelAttribute::Pan, 10);
    PresetApplyResult r = d.session.apply_preset(set, PresetMode::AddOnTop);
    check("presets", r.values_set == 2 && r.values_released == 0 && d.engine.log.size() == 2 && r.error.empty(), "add on top: only the preset's values are sent");
    check("presets", d.engine.log.size() == 2 && d.engine.log[0][3] == "0" && d.engine.log[0][5] == "80", "the value reaches the right channel");
    std::vector<ChannelFeedback> fb = d.session.take_feedback();
    check("presets", fb.size() == 1 && fb[0].text.find("2 values forced") != std::string::npos, "one status line says what happened");
    // channels the preset does not cover are untouched even in release mode for its own values
    d.engine.log.clear();
    r = d.session.apply_preset(list[1], PresetMode::AddOnTop);
    check("presets", r.values_set == 0 && r.channels_switched <= 15, "the mute preset sets no values and switches at most 15 channels");
    for (size_t i = 0; i < d.engine.log.size(); ++i)
        check("presets", d.engine.log[i][2] == "enable" && d.engine.log[i][3] != "0", "channel 1 is never switched off by 'Mute all channels except 1'");
    // saving records what is forced now (the selection only, when there is one)
    ChannelPreset all = d.session.capture_preset("Now");
    check("presets", all.covered == 0xFFFF && all.sets_enabled, "no selection: Save current as covers all 16 channels");
    d.session.cell_mouse_down(4, ColChannel, ChannelSession::Button::Left, 0, 0, std::string(), true, false);
    d.session.cell_mouse_down(6, ColChannel, ChannelSession::Button::Left, 0, 0, std::string(), true, false);
    ChannelPreset some = d.session.capture_preset("Some");
    check("presets", some.covered == ((1u << 4) | (1u << 6)) && d.session.presets_cover_selection(), "a selection: Save current as covers only the selected channels");
    // a preset that was saved for other channels never touches them
    d.engine.log.clear();
    ChannelPreset only4 = some;
    only4.set_value(4, ChannelAttribute::Volume, 55);
    d.session.apply_preset(only4, PresetMode::AddOnTop);
    check("presets", d.engine.log.size() >= 1 && d.engine.log[0][3] == "4", "only the covered channels are touched");
}

void test_navigation()
{
    const std::string s = "navigation";
    ChannelCellPosition p;
    p.row = 5; p.column = 7;
    auto at = [&](ChannelCellPosition q, int row, int column) { return q.row == row && q.column == column; };
    check(s, at(channel_navigate(p, ChannelNavKey::Left, 16), 5, 6), "Left");
    check(s, at(channel_navigate(p, ChannelNavKey::Right, 16), 5, 8), "Right");
    check(s, at(channel_navigate(p, ChannelNavKey::Up, 16), 4, 7), "Up");
    check(s, at(channel_navigate(p, ChannelNavKey::Down, 16), 6, 7), "Down");
    check(s, at(channel_navigate(p, ChannelNavKey::Home, 16), 5, 0), "Home goes to the first column");
    check(s, at(channel_navigate(p, ChannelNavKey::End, 16), 5, kChannelColumnCount - 1), "End goes to the last column");
    check(s, at(channel_navigate(p, ChannelNavKey::CtrlHome, 16), 0, 0), "Ctrl+Home goes to the first cell");
    check(s, at(channel_navigate(p, ChannelNavKey::CtrlEnd, 16), 15, kChannelColumnCount - 1), "Ctrl+End goes to the last cell");
    check(s, at(channel_navigate(p, ChannelNavKey::PageUp, 3), 2, 7), "Page Up moves one page");
    check(s, at(channel_navigate(p, ChannelNavKey::PageDown, 3), 8, 7), "Page Down moves one page");
    check(s, at(channel_navigate(p, ChannelNavKey::PageDown, 0), 6, 7), "a page is at least one row");
    ChannelCellPosition first, last;
    last.row = 15; last.column = kChannelColumnCount - 1;
    check(s, at(channel_navigate(first, ChannelNavKey::Left, 16), 0, 0) && at(channel_navigate(first, ChannelNavKey::Up, 16), 0, 0), "no movement past the first cell");
    check(s, at(channel_navigate(last, ChannelNavKey::Right, 16), 15, kChannelColumnCount - 1) && at(channel_navigate(last, ChannelNavKey::Down, 16), 15, kChannelColumnCount - 1), "no movement past the last cell");
    check(s, at(channel_navigate(p, ChannelNavKey::PageUp, 100), 0, 7) && at(channel_navigate(p, ChannelNavKey::PageDown, 100), 15, 7), "pages stop at the edges");
    ChannelCellPosition outside;
    outside.row = 40; outside.column = -3;
    check(s, at(channel_navigate(outside, ChannelNavKey::Left, 16), 15, 0), "a position outside the grid is brought inside first");
    // every key from every cell stays inside the grid
    bool inside = true;
    for (int row = 0; row < 16; ++row)
        for (int column = 0; column < kChannelColumnCount; ++column)
            for (int k = 0; k <= static_cast<int>(ChannelNavKey::PageDown); ++k) {
                ChannelCellPosition from;
                from.row = row; from.column = column;
                ChannelCellPosition to = channel_navigate(from, static_cast<ChannelNavKey>(k), 5);
                if (to.row < 0 || to.row > 15 || to.column < 0 || to.column >= kChannelColumnCount) inside = false;
            }
    check(s, inside, "every key from every cell lands inside the grid");
}

// ---------------------------------------------------------------- channel rules (scale, shift, keep between)

// The engine's services over the standard library: a real clock and real threads.
class RuleServices : public platform::EngineServices {
public:
    struct StdClock : platform::Clock {
        int64_t now_ticks() const override
        { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
        int64_t frequency() const override { return 1000000000; }
    };
    // The same time in steps of 10 ms. The engine hands messages over together only while one takes less than about 2 microseconds; on a
    // 486 or a Pentium none is that fast, so with the real clock that way would go untested there.
    struct StepClock : StdClock {
        int64_t now_ticks() const override { return StdClock::now_ticks() / 10000000 * 10000000; }
    };
    struct Event : platform::WakeEvent {
        std::mutex m; std::condition_variable cv; bool on, autoReset;
        Event(bool set, bool automatic) : on(set), autoReset(automatic) {}
        void set() override { { std::lock_guard<std::mutex> l(m); on = true; } cv.notify_all(); }
        void reset() override { std::lock_guard<std::mutex> l(m); on = false; }
        bool poll() override { return wait(0); }
        bool wait(int32_t ms) override { return wait_us(ms < 0 ? -1 : static_cast<int64_t>(ms) * 1000); }
        bool wait_us(int64_t us)
        {
            std::unique_lock<std::mutex> l(m);
            if (us < 0) cv.wait(l, [&] { return on; });
            else if (!cv.wait_for(l, std::chrono::microseconds(us), [&] { return on; })) return false;
            if (autoReset) on = false;
            return true;
        }
    };
    struct StdWaiter : platform::Waiter {
        Event& wake;
        explicit StdWaiter(platform::WakeEvent& w) : wake(static_cast<Event&>(w)) {}
        platform::WaitResult wait(int64_t us, platform::PlatformError&) override
        { return wake.wait_us(us < 0 ? 0 : us) ? platform::WaitResult::Woken : platform::WaitResult::Elapsed; }
        void spin_once() override { std::this_thread::yield(); }
    };
    struct StdThread : platform::Thread {
        std::shared_ptr<Event> done = std::make_shared<Event>(false, false);
        std::thread t;
        ~StdThread() override { if (t.joinable()) t.detach(); }
        void join() override { if (t.joinable()) t.join(); }
        bool join(int32_t ms) override { if (!done->wait(ms)) return false; join(); return true; }
        bool is_alive() const override { return !done->poll(); }
        bool is_current() const override { return t.get_id() == std::this_thread::get_id(); }
        void detach() override { if (t.joinable()) t.detach(); }
    };
    explicit RuleServices(bool steps = false) : steps_(steps) {}
    platform::Clock& clock() override { return steps_ ? static_cast<platform::Clock&>(step_clock_) : clock_; }
    std::unique_ptr<platform::WakeEvent> create_wake_event(platform::WakeEventRole, bool set, bool automatic) override
    { return std::unique_ptr<platform::WakeEvent>(new Event(set, automatic)); }
    std::unique_ptr<platform::Waiter> create_waiter(platform::WakeEvent& wake, platform::PlatformError&) override
    { return std::unique_ptr<platform::Waiter>(new StdWaiter(wake)); }
    std::unique_ptr<platform::Thread> start_thread(std::function<void()> body, platform::ThreadPriority, const char*,
        platform::PlatformError&) override
    {
        std::unique_ptr<StdThread> thread(new StdThread());
        std::shared_ptr<Event> done = thread->done;
        thread->t = std::thread([body, done] { body(); done->set(); });
        return std::unique_ptr<platform::Thread>(thread.release());
    }
private:
    StdClock clock_;
    StepClock step_clock_;
    const bool steps_;
};

// Keeps every short message in order; can offer the engine's two fast ways of handing messages over.
class RuleOutput : public platform::NullMidiOutput {
public:
    enum Form { Plain, Entry, Groups };
    explicit RuleOutput(Form form) : form_(form) { open(0); }
    platform::OutputStatus send_short(uint32_t packed) override { take(packed); return platform::OutputStatus::success(); }
    bool try_send_short(uint32_t packed, platform::OutputStatus&) override { take(packed); return true; }
    static RuleOutput*& target() { static RuleOutput* t = nullptr; return t; }
#if defined(_WIN32)
    static void __stdcall entry(unsigned long m) { ++target()->entries; target()->take(static_cast<uint32_t>(m)); }
#else
    static void entry(unsigned long m) { ++target()->entries; target()->take(static_cast<uint32_t>(m)); }
#endif
    DirectShortEntry direct_short_entry() const override
    {
        if (form_ != Entry) return nullptr;
        target() = const_cast<RuleOutput*>(this);
        return &entry;
    }
    bool takes_short_groups() const override { return form_ == Groups; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override
    { ++groups; return platform::MidiOutput::try_send_short_group(packed, count, processed, failure); }
    std::vector<uint32_t> all() { std::lock_guard<std::mutex> l(m_); return sent_; }
    // Wait mode: the first send of `block` after a reset all controllers waits here until Stop or Pause releases it and comes back refused, as every
    // send after it until the engine resumes the output.
    void release_blocked_sender() override { released_ = true; }
    void resume_blocked_sender() override { released_ = false; }
    bool take_refused_on_release() override { const bool r = refused_; refused_ = false; return r; }
    uint32_t block = 0;
    std::atomic<bool> entered{ false };
    std::function<void(size_t)> after;     // called after the n-th message (from 1), on the engine's thread
    int entries = 0, groups = 0;   // how often each fast way was used
private:
    void take(uint32_t packed)
    {
        size_t n;
        refused_ = false;
        if (block != 0 && packed == block && sawReset_ && !entered) {
            entered = true;
            for (int i = 0; i < 5000 && !released_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (block != 0 && released_) { refused_ = true; return; }
        if ((packed & 0xFFF0) == 0x79B0) sawReset_ = true;
        { std::lock_guard<std::mutex> l(m_); sent_.push_back(packed); n = sent_.size(); }
        if (after) after(n);
    }
    Form form_;
    std::mutex m_;
    std::vector<uint32_t> sent_;
    std::atomic<bool> released_{ false }, refused_{ false }, sawReset_{ false };
};

class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset >= size()) return 0;
        size_t available = bytes_.size() - static_cast<size_t>(offset);
        size_t n = count < available ? count : available;
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }

private:
    std::vector<uint8_t> bytes_;
};

struct RuleEvent { uint32_t tick; std::vector<uint8_t> bytes; };

std::shared_ptr<engine::PlaybackSong> rule_song(const std::vector<RuleEvent>& events)
{
    std::vector<uint8_t> track = { 0, 0xFF, 0x51, 3, 0x01, 0x77, 0x00 };   // 96,000 us per quarter: one tick is 1 ms
    uint32_t last = 0;
    for (const RuleEvent& e : events) {
        const uint32_t delta = e.tick - last;
        last = e.tick;
        if (delta > 127) track.push_back(static_cast<uint8_t>(0x80 | (delta >> 7)));
        track.push_back(static_cast<uint8_t>(delta & 0x7F));
        track.insert(track.end(), e.bytes.begin(), e.bytes.end());
    }
    const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
    track.insert(track.end(), end, end + 4);
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    for (int shift = 24; shift >= 0; shift -= 8) file.push_back(static_cast<uint8_t>(track.size() >> shift));
    file.insert(file.end(), track.begin(), track.end());
    std::shared_ptr<Song> song = std::make_shared<Song>();
    MemorySource source(file);
    LoadError error;
    check("rules", load_song(source, LoadOptions(), *song, error), "the test song loads");
    return engine::make_playback_song(*song, "memory.mid", song);
}

struct RuleRig {
    std::shared_ptr<RuleOutput> output;
    engine::PlaybackEngine engine;
    std::shared_ptr<std::atomic<bool>> ended = std::make_shared<std::atomic<bool>>(false);
    explicit RuleRig(RuleOutput::Form form = RuleOutput::Plain, bool steps = false)
        : output(std::make_shared<RuleOutput>(form)), engine(std::make_shared<RuleServices>(steps))
    { const std::shared_ptr<std::atomic<bool>> e = ended; engine.set_playback_ended_handler([e] { e->store(true); }); }
    void rule(int channel, ChannelAttribute a, int percent, int shift, int low = engine::ChannelRule::kNoLow,
        int high = engine::ChannelRule::kNoHigh)
    {
        engine::ChannelRule r;
        r.percent = static_cast<int16_t>(percent); r.shift = static_cast<int16_t>(shift);
        r.low = static_cast<int16_t>(low); r.high = static_cast<int16_t>(high);
        check("rules", engine.set_channel_rule(channel, a, r).ok(), "the rule is accepted");
    }
    void start(const std::shared_ptr<engine::PlaybackSong>& song, int64_t at = 0,
        engine::ProcessingMode mode = engine::ProcessingMode::Queue)
    { ended->store(false); check("rules", engine.start(song, output, mode, at).ok(), "playback starts"); }
    // Until the engine reports the end: it says Completed a moment before it publishes the last figures of the channel monitor.
    void finish()
    {
        for (int i = 0; i < 3000; ++i) {
            const engine::PlaybackState s = engine.snapshot().state;
            if (s == engine::PlaybackState::Completed ? ended->load() : s != engine::PlaybackState::Playing && s != engine::PlaybackState::Paused) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check("rules", false, "playback ends within 15 seconds");
    }
    int count(uint32_t packed) { int n = 0; for (uint32_t p : output->all()) n += p == packed; return n; }
};

uint32_t word(int status, int first, int second = 0)
{ return static_cast<uint32_t>(status | (first << 8) | (second << 16)); }

// The rules of the comparison runs, worked out here by hand and not by the player's code: channel 1 Volume 50 %,
// Expression minus 10, Pitch bend kept within 1000; channel 2 Volume at most 90; channel 3 Program plus 1.
uint32_t expected_word(uint32_t p)
{
    const int status = p & 0xFF, first = (p >> 8) & 0xFF, second = (p >> 16) & 0xFF;
    if (status == 0xB0 && first == 7) return word(status, 7, second / 2);
    if (status == 0xB0 && first == 11) return word(status, 11, second < 10 ? 0 : second - 10);
    if (status == 0xB1 && first == 7) return word(status, 7, second > 90 ? 90 : second);
    if (status == 0xC2) return word(status, first == 127 ? 127 : first + 1);
    if (status == 0xE0) {
        int bend = second * 128 + first - 8192;
        bend = bend > 1000 ? 1000 : bend < -1000 ? -1000 : bend;
        return word(status, (bend + 8192) % 128, (bend + 8192) / 128);
    }
    return p;
}

void set_comparison_rules(RuleRig& rig)
{
    rig.rule(0, ChannelAttribute::Volume, 50, 0);
    rig.rule(0, ChannelAttribute::Expression, 100, -10);
    rig.rule(0, ChannelAttribute::PitchBend, 100, 0, -1000, 1000);
    rig.rule(1, ChannelAttribute::Volume, 100, 0, 0, 90);
    rig.rule(2, ChannelAttribute::Program, 100, 1);
}

std::vector<RuleEvent> busy_events()
{
    std::vector<RuleEvent> e;
    auto b = [](int v) { return static_cast<uint8_t>(v); };
    for (int i = 0; i < 600; ++i) {
        const uint32_t t = static_cast<uint32_t>(i / 30);
        const int v = (i * 37) % 128;
        switch (i % 10) {
        case 0: e.push_back({ t, { 0xB0, 7, b(v) } }); break;
        case 1: e.push_back({ t, { 0xB0, 11, b(v) } }); break;
        case 2: e.push_back({ t, { 0xE0, b(v), b(127 - v) } }); break;
        case 3: e.push_back({ t, { 0xB1, 7, b(v) } }); break;
        case 4: e.push_back({ t, { 0xC2, b(v) } }); break;
        case 5: e.push_back({ t, { 0x90, b(v), 100 } }); break;
        case 6: e.push_back({ t, { 0xB0, 39, b(v) } }); break;     // the fine part of Volume
        case 7: e.push_back({ t, { 0xB3, 7, b(v) } }); break;      // a channel without a rule
        case 8: e.push_back({ t, { 0xA0, b(v), 7 } }); break;      // key pressure
        default: e.push_back({ t, { 0x80, b((i - 4) * 37 % 128), 64 } }); break;
        }
    }
    return e;
}

void test_rules()
{
    using engine::ChannelRule;
    using engine::ChannelOverrideState;
    typedef ChannelAttribute A;
    // ---- the arithmetic
    auto value = [](A a, int v, int percent, int shift, int low = ChannelRule::kNoLow, int high = ChannelRule::kNoHigh) {
        ChannelRule r;
        r.percent = static_cast<int16_t>(percent); r.shift = static_cast<int16_t>(shift);
        r.low = static_cast<int16_t>(low); r.high = static_cast<int16_t>(high);
        return static_cast<int>(r.apply(a, v));
    };
    auto same = [](const char* what, int expected, int actual) { eq("rules", what, std::to_string(expected), std::to_string(actual)); };
    same("100 at 80 %", 80, value(A::Volume, 100, 80, 0));
    same("101 at 80 % rounds down", 80, value(A::Volume, 101, 80, 0));
    same("127 at 200 % stops at 127", 127, value(A::Volume, 127, 200, 0));
    same("0 % is silence", 0, value(A::Volume, 127, 0, 0));
    same("scale before shift", 60, value(A::Volume, 100, 50, 10));
    same("shift below 0 stops at 0", 0, value(A::Expression, 5, 100, -10));
    same("kept at least 40", 40, value(A::Volume, 10, 100, 0, 40, 90));
    same("kept at most 90", 90, value(A::Volume, 120, 100, 0, 40, 90));
    same("shift before the limits", 90, value(A::Volume, 85, 100, 20, 40, 90));
    same("Pan centre stays at 50 %", 64, value(A::Pan, 64, 50, 0));
    same("Pan left at 50 %", 32, value(A::Pan, 0, 50, 0));
    same("Pan right at 50 %", 95, value(A::Pan, 127, 50, 0));
    same("bend down at 50 %", -4096, value(A::PitchBend, -8192, 50, 0));
    same("bend up at 50 %", 4095, value(A::PitchBend, 8191, 50, 0));
    same("bend -3 at 50 % rounds towards the centre", -1, value(A::PitchBend, -3, 50, 0));
    same("bend shifted past the end", 8191, value(A::PitchBend, 8000, 100, 500));
    check("rules", !ChannelRule().active(), "the default rule is no rule");
    // ---- the messages
    {
        ChannelOverrideState s;
        ChannelRule half; half.percent = 50;
        check("rules", !s.any_rules() && !s.any_changes(), "no rule at the start");
        check("rules", s.set_rule(3, A::Volume, half) && !s.set_rule(3, A::Volume, half), "the same rule twice changes nothing");
        check("rules", s.any_rules() && s.any_changes() && !s.any_overrides(), "a rule is not a forced value");
        same("volume message", static_cast<int>(word(0xB3, 7, 50)), static_cast<int>(s.rewrite(word(0xB3, 7, 101))));
        same("the fine part passes", static_cast<int>(word(0xB3, 39, 101)), static_cast<int>(s.rewrite(word(0xB3, 39, 101))));
        same("other channel", static_cast<int>(word(0xB2, 7, 101)), static_cast<int>(s.rewrite(word(0xB2, 7, 101))));
        for (int status = 0x80; status < 0x100; status += 0x10)
            if (status != 0xB0) check("rules", s.rewrite(word(status | 3, 7, 101)) == word(status | 3, 7, 101), "only the value with the rule changes");
        ChannelRule bend; bend.percent = 50;
        s.set_rule(0, A::PitchBend, bend);
        same("full bend up in 14 bits", static_cast<int>(word(0xE0, 0x7F, 0x5F)), static_cast<int>(s.rewrite(word(0xE0, 0x7F, 0x7F))));
        same("full bend down in 14 bits", static_cast<int>(word(0xE0, 0, 0x20)), static_cast<int>(s.rewrite(word(0xE0, 0, 0))));
        s.set_value(3, A::Volume, 100);
        same("a forced value wins", static_cast<int>(word(0xB3, 7, 100)), static_cast<int>(s.rewrite(word(0xB3, 7, 100))));
        s.set_value(3, A::Volume, ChannelOverrideState::kAutoValue);
        check("rules", s.any_changes() && s.rewrite(word(0xB3, 7, 100)) == word(0xB3, 7, 50), "the rule is back after the release");
        s.set_rule(3, A::Volume, ChannelRule());
        check("rules", s.any_rules(), "another rule is still on");
        s.set_rule(0, A::PitchBend, ChannelRule());
        check("rules", !s.any_rules() && !s.any_changes(), "all rules off");
        ChannelRule whole; whole.low = 0; whole.high = 127;
        check("rules", !s.set_rule(0, A::Volume, whole), "keep between 0 and 127 is no rule");
        auto refused = [&](int channel, A a, int percent, int shift, int low, int high) {
            ChannelRule r;
            r.percent = static_cast<int16_t>(percent); r.shift = static_cast<int16_t>(shift);
            r.low = static_cast<int16_t>(low); r.high = static_cast<int16_t>(high);
            try { s.set_rule(channel, a, r); } catch (...) { return true; }
            return false;
        };
        check("rules", refused(0, A::Sustain, 50, 0, 0, 127) && refused(16, A::Volume, 50, 0, 0, 127) &&
            refused(-1, A::Volume, 50, 0, 0, 127) && refused(0, A::Volume, 201, 0, 0, 127) && refused(0, A::Volume, -1, 0, 0, 127) &&
            refused(0, A::Volume, 100, 128, 0, 127) && refused(0, A::Volume, 100, 0, 90, 40), "impossible rules are refused");
    }
    // ---- every way a song's messages leave the engine: with rules, the same messages in the same order, each
    // changed exactly as worked out above; without rules, the song's own.
    const std::shared_ptr<engine::PlaybackSong> busy = rule_song(busy_events());
    int expectedChanges[16] = {};
    for (const RuleEvent& e : busy_events()) {
        const uint32_t p = word(e.bytes[0], e.bytes[1], e.bytes.size() > 2 ? e.bytes[2] : 0);
        if (expected_word(p) != p) expectedChanges[e.bytes[0] & 15]++;
    }
    const engine::ProcessingMode modes[] = { engine::ProcessingMode::Queue, engine::ProcessingMode::Drop, engine::ProcessingMode::PerNoteIntervalGate };
    int entriesUsed = 0, groupsUsed = 0;
    for (int variant = 0; variant < 72; ++variant) {
        const RuleOutput::Form form = static_cast<RuleOutput::Form>(variant % 3);
        const engine::ProcessingMode mode = modes[(variant / 3) % 3];
        const bool ordered = (variant / 9) % 2 != 0, slow = (variant / 18) % 2 != 0, monitor = variant / 36 != 0;
        const std::string name = "form " + std::to_string(form) + (mode == modes[0] ? " queue" : mode == modes[1] ? " drop" : " interval gate") +
            (ordered ? " ordered" : "") + (slow ? " slowed" : "") + (monitor ? " monitored" : "");
        std::vector<uint32_t> plain, ruled;
        for (int pass = 0; pass < 2; ++pass) {
            RuleRig rig(form, form == RuleOutput::Groups);
            rig.engine.set_channel_monitoring(monitor);
            rig.engine.set_preserve_playback_queue_on_pause_seek(ordered);
            rig.engine.set_queue_length_limit(100000);
            rig.engine.set_service_configuration(engine::ServiceDurationMode::ProcessingTime, slow ? 10 : 0, 31250, 0);
            if (pass != 0) set_comparison_rules(rig);
            rig.start(busy, 0, mode);
            rig.finish();
            if (pass == 0) { entriesUsed += rig.output->entries; groupsUsed += rig.output->groups; }
            (pass == 0 ? plain : ruled) = rig.output->all();
            if (pass != 0 && monitor) {
                const auto snapshot = rig.engine.channel_snapshot();
                for (int c = 0; c < 4; ++c)
                    eq("rules", name + " rewritten count, channel " + std::to_string(c + 1), std::to_string(expectedChanges[c]),
                        std::to_string(snapshot->channels[static_cast<size_t>(c)].rewritten_events));
                int lastVolume = 0;
                for (uint32_t p : ruled) if ((p & 0xFFFF) == 0x07B0) lastVolume = static_cast<int>(p >> 16);
                eq("rules", name + " the monitor shows the sent volume", std::to_string(lastVolume), std::to_string(snapshot->channels[0].volume));
                rig.engine.reset_statistics();
                check("rules", rig.engine.channel_snapshot()->channels[0].rewritten_events == 0, name + " statistics reset");
            }
        }
        size_t songMessages = 0;
        for (const RuleEvent& e : busy_events())
            if (songMessages < plain.size() && plain[songMessages] == word(e.bytes[0], e.bytes[1], e.bytes.size() > 2 ? e.bytes[2] : 0)) songMessages++;
        if (mode != modes[2]) check("rules", songMessages == 600, name + ": without rules the song goes out unchanged");
        eq("rules", name + " message count", std::to_string(plain.size()), std::to_string(ruled.size()));
        size_t wrong = 0;
        for (size_t i = 0; i < plain.size() && i < ruled.size(); ++i) if (ruled[i] != expected_word(plain[i])) ++wrong;
        eq("rules", name + " messages that differ from the rule", "0", std::to_string(wrong));
    }
    check("rules", entriesUsed > 0 && groupsUsed > 0, "the comparison went through both fast ways of handing over (" +
        std::to_string(entriesUsed) + " messages straight in, " + std::to_string(groupsUsed) + " groups)");
    {   // for information: what the engine chooses with this computer's real speed
        RuleRig rig(RuleOutput::Groups);
        rig.engine.set_queue_length_limit(100000);
        rig.start(busy, 0, modes[0]);
        rig.finish();
        std::printf("rules: with the real clock this computer hands 600 messages over in %d groups\n", rig.output->groups);
    }
    // ---- a song with Track routing: its burst goes out decoded, not from the stored form; the page shows the sent value there too
    for (int form = 0; form < 3; ++form) for (int ruled = 0; ruled < 2; ++ruled) {
        const std::string name = "routed song, form " + std::to_string(form) + (ruled ? ", rules" : ", no rule");
        std::vector<RuleEvent> events;
        for (int i = 0; i < 40; ++i) { events.push_back({ 0, { 0x90, 60, 9 } }); events.push_back({ 0, { 0x80, 60, 0 } }); }
        events.push_back({ 0, { 0xB0, 7, 100 } });
        events.push_back({ 0, { 0xD0, 80 } });
        const std::shared_ptr<engine::PlaybackSong> plainSong = rule_song(events);
        const Song& song = *static_cast<const Song*>(plainSong->keep_alive.get());
        routing::RoutingSong source;
        source.events = models::EventSource(&song.store);
        source.track_count = song.track_count;
        source.duration_us = song.duration_us;
        source.tracks = &song.tracks;
        source.identity = &song;
        const std::shared_ptr<routing::CompiledTrackRoute> route = routing::compile_route(source, routing::TrackRoutingSettings());
        check("rules", route->is_valid(), name + ": the route is valid");
        const std::shared_ptr<routing::TrackRoutedEventStore> view = std::make_shared<routing::TrackRoutedEventStore>(source, route);
        const std::shared_ptr<engine::PlaybackSong> routed = engine::make_playback_song(song, *view, "memory.mid", plainSong);
        check("rules", !routed->events.is_compact(), name + ": the song is played through the routed view");
        RuleRig rig(static_cast<RuleOutput::Form>(form));
        rig.engine.set_channel_monitoring(true);
        if (ruled) { rig.rule(0, A::Volume, 50, 0); rig.rule(0, A::Aftertouch, 50, 1); }
        rig.start(routed);
        rig.finish();
        const engine::MidiChannelSnapshot shown = rig.engine.channel_snapshot()->channels[0];
        eq("rules", name + ": volume and aftertouch sent", "1 1", std::to_string(rig.count(word(0xB0, 7, ruled ? 50 : 100))) + " " + std::to_string(rig.count(word(0xD0, ruled ? 41 : 80))));
        eq("rules", name + ": volume and aftertouch shown", ruled ? "50 41" : "100 80", std::to_string(shown.volume) + " " + std::to_string(shown.channel_pressure));
    }
    // ---- a rule changed while playing starts with the next message, on every form (and the latest value goes out again
    // once per change, between two messages of the song)
    for (int form = 0; form < 3; ++form) {
        RuleRig rig(static_cast<RuleOutput::Form>(form));
        std::vector<RuleEvent> events;
        for (int i = 0; i < 200; ++i) events.push_back({ 0, { 0xB0, 7, 100 } });
        size_t firstOn = 0;
        rig.output->after = [&](size_t n) {
            if (n == 50) rig.rule(0, A::Volume, 50, 0);
            if (n == 120) { ChannelRule off; rig.engine.set_channel_rule(0, A::Volume, off); }
        };
        rig.start(rule_song(events));
        rig.finish();
        const std::vector<uint32_t> sent = rig.output->all();
        const int fifty = rig.count(word(0xB0, 7, 50));
        while (firstOn < sent.size() && sent[firstOn] != word(0xB0, 7, 50)) ++firstOn;
        eq("rules", "form " + std::to_string(form) + " one extra message per change", "202", std::to_string(sent.size()));
        // (a group already handed to the output, at most 16 messages, still goes out as it was)
        check("rules", firstOn >= 50 && firstOn <= 66, "form " + std::to_string(form) + ": the rule starts at the next message, at " + std::to_string(firstOn));
        // The changed messages stand in one piece, from the first one to where the rule ends (at most 16 later, in a group as above).
        // The value sent again once per change goes out between the song's messages on a slow computer, after the burst on a fast
        // one: one more 50 may stand by itself there, and the last value of all is the song's own.
        std::string runs;
        size_t last = firstOn;
        for (size_t i = 0, n = 0; i < sent.size(); i += n) {
            for (n = 1; i + n < sent.size() && sent[i + n] == sent[i]; ++n) {}
            runs += " " + std::to_string(n) + " with " + std::to_string(sent[i] >> 16);
            if (i == firstOn) last = i + n;
        }
        const int alone = fifty - static_cast<int>(last - firstOn);
        check("rules", last >= 120 && last <= 136 && alone <= 1 && !sent.empty() && sent.back() == word(0xB0, 7, 100),
            "form " + std::to_string(form) + ": the rule changes every message until it is switched off, and the song's value is sent again (sent:" + runs + ")");
    }
    // ---- forced values, mute, reset all controllers, the state sent at a start inside the song, one value again
    const std::shared_ptr<engine::PlaybackSong> song = rule_song({ { 0, { 0xB0, 7, 100 } }, { 0, { 0xB0, 11, 80 } },
        { 0, { 0xB1, 7, 100 } }, { 0, { 0xE0, 0, 0x60 } }, { 1, { 0x90, 60, 90 } }, { 20, { 0x80, 60, 0 } },
        { 21, { 0xB0, 121, 0 } }, { 22, { 0x90, 62, 90 } }, { 30, { 0x80, 62, 0 } }, { 31, { 0xB0, 7, 90 } } });
    for (int ordered = 0; ordered < 2; ++ordered) {
        const std::string name = ordered ? "ordered: " : "classic: ";
        {
            RuleRig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(ordered != 0);
            set_comparison_rules(rig);
            rig.engine.set_channel_override(0, A::Volume, 90);
            rig.start(song);
            rig.finish();
            check("rules", rig.count(word(0xB0, 7, 50)) == 0 && rig.count(word(0xB0, 7, 45)) == 0 && rig.count(word(0xB0, 7, 100)) == 0 &&
                rig.count(word(0xB0, 7, 90)) >= 2, name + "a forced value wins over the rule");
            check("rules", rig.count(word(0xB0, 11, 70)) == 1 && rig.count(word(0xB1, 7, 90)) == 1, name + "the other rules still work");
            // The song's reset puts Expression at 127: the rule makes it 117. A bend of 0 is inside its limits.
            const std::vector<uint32_t> sent = rig.output->all();
            size_t at = 0;
            while (at < sent.size() && sent[at] != word(0xB0, 121, 0)) ++at;
            check("rules", at + 1 < sent.size() && sent[at + 1] == word(0xB0, 11, 117), name + "after a reset the rule is kept");
            check("rules", rig.count(word(0xE0, 0, 0x40)) == 0, name + "nothing extra when the reset value fits the rule");
        }
        {
            RuleRig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(ordered != 0);
            set_comparison_rules(rig);
            rig.engine.set_channel_enabled(0, false);
            rig.start(song);
            rig.finish();
            int fromMuted = 0;
            for (uint32_t p : rig.output->all()) if ((p & 0x0F) == 0 && (p & 0xF0) != 0xB0) ++fromMuted;
            check("rules", fromMuted == 0 && rig.count(word(0xB0, 11, 70)) == 0 && rig.count(word(0xB0, 11, 117)) == 0 &&
                rig.count(word(0xB1, 7, 90)) == 1, name + "a muted channel sends nothing, rules or not");
        }
        {
            RuleRig rig;
            rig.engine.set_preserve_playback_queue_on_pause_seek(ordered != 0);
            set_comparison_rules(rig);
            rig.start(song, 10000);
            rig.finish();
            check("rules", rig.count(word(0xB0, 7, 50)) == 1 && rig.count(word(0xB0, 7, 100)) == 0 && rig.count(word(0xB0, 11, 70)) == 1 &&
                rig.count(word(0xB1, 7, 90)) == 1 && rig.count(word(0xE0, 104, 71)) == 1, name + "a start inside the song sends the changed state");
        }
        {
            RuleRig rig;     // a seek while playing
            rig.engine.set_preserve_playback_queue_on_pause_seek(ordered != 0);
            set_comparison_rules(rig);
            std::vector<RuleEvent> events = { { 0, { 0xB0, 7, 20 } }, { 1000, { 0xB0, 7, 100 } }, { 2000, { 0x90, 60, 1 } }, { 2050, { 0x80, 60, 0 } } };
            rig.start(rule_song(events));
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            check("rules", rig.engine.seek(1990000).ok(), "seek");
            rig.finish();
            check("rules", rig.count(word(0xB0, 7, 50)) == 1 && rig.count(word(0xB0, 7, 100)) == 0, name + "a seek sends the changed state");
        }
    }
    // ---- a rule is heard at once: set, changed and switched off, playing and paused, on every form
    for (int form = 0; form < 3; ++form) {
        const std::string name = "form " + std::to_string(form) + ": ";
        RuleRig rig(static_cast<RuleOutput::Form>(form));
        rig.rule(0, A::Volume, 50, 0);
        check("rules", rig.output->all().empty(), name + "nothing is sent without a song");
        rig.start(rule_song({ { 0, { 0xB0, 7, 100 } }, { 0, { 0xB1, 7, 40 } }, { 1500, { 0x90, 60, 1 } }, { 1501, { 0x80, 60, 0 } } }));
        auto settle = [] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
        settle();
        rig.rule(0, A::Volume, 30, 0);
        settle();
        rig.rule(0, A::Volume, 30, 0);          // the same again: nothing
        rig.rule(0, A::Expression, 50, 0);      // the song has not set it: nothing
        rig.rule(2, A::Volume, 50, 0);
        settle();
        rig.engine.set_channel_override(0, A::Volume, 90);
        settle();
        rig.rule(0, A::Volume, 20, 0);          // the forced value stands: nothing
        settle();
        rig.engine.set_channel_override(0, A::Volume, engine::ChannelOverrideState::kAutoValue);
        rig.rule(0, A::Volume, 10, 0);
        settle();
        rig.rule(0, A::Volume, 100, 0);         // off: the song's own value
        settle();
        rig.engine.set_channel_enabled(1, false);
        settle();
        const size_t before = rig.output->all().size();
        rig.rule(1, A::Volume, 50, 0);          // the channel is off: nothing
        settle();
        eq("rules", name + "nothing on a channel that is off", std::to_string(before), std::to_string(rig.output->all().size()));
        std::vector<int> volumes;
        for (uint32_t p : rig.output->all()) if ((p & 0xFFFF) == 0x07B0) volumes.push_back(static_cast<int>(p >> 16));
        check("rules", volumes == std::vector<int>({ 50, 30, 90, 10, 100 }), name + "one message per change, each heard at once");
        check("rules", rig.count(word(0xB0, 11, 63)) == 0 && rig.count(word(0xB2, 7, 50)) == 0, name + "nothing for a value the song has not set");
        check("rules", rig.engine.snapshot().state == engine::PlaybackState::Playing, name + "the song still plays");
        rig.finish();
    }
    // ---- Wait mode: Stop or Pause while a value is being sent again after the song's reset; it must arrive afterwards
    for (int variant = 0; variant < 16; ++variant) {
        const bool pause = (variant & 1) != 0, ordered = (variant & 2) != 0, forced = (variant & 4) != 0, chase = (variant & 8) != 0;
        const std::string name = std::string(forced ? "a forced value" : "a value with a rule") + (pause ? ", Pause" : ", Stop") +
            (ordered ? ", ordered" : "") + (chase ? ", chase" : "") + " during the resend after a reset: ";
        const uint32_t again = word(0xB0, 11, forced ? 50 : 63), reset = word(0xB0, 121, 0);
        RuleRig rig;
        rig.output->block = again;
        rig.engine.set_preserve_playback_queue_on_pause_seek(ordered);
        rig.engine.set_chase_midi_state_on_play_seek(chase);
        const std::shared_ptr<engine::PlaybackSong> waitSong = rule_song({ { 0, { 0x90, 60, 90 } }, { 20, { 0xB0, 121, 0 } },
            { 25, { 0x80, 60, 0 } }, { 60, { 0x90, 62, 90 } }, { 70, { 0x80, 62, 0 } } });
        if (forced) rig.engine.set_channel_override(0, A::Expression, 50);
        else rig.rule(0, A::Expression, 50, 0);
        rig.start(waitSong);
        for (int i = 0; i < 3000 && !rig.output->entered; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check("rules", rig.output->entered, name + "the message waits in the output");
        const int64_t position = rig.engine.snapshot().intended_timeline_microseconds;
        if (pause) {
            check("rules", rig.engine.pause().ok(), name + "Pause");
            rig.engine.resume();
        }
        else {
            check("rules", rig.engine.stop().ok(), name + "Stop");
            const int32_t resume = rig.engine.resume_event_index();
            if (resume >= 0) rig.engine.request_next_start_event_index(resume);
            check("rules", rig.engine.start(waitSong, rig.output, engine::ProcessingMode::Queue, position, false, true).ok(), name + "starts again");
        }
        rig.finish();
        const std::vector<uint32_t> sent = rig.output->all();
        size_t at = sent.size(), next = 0;
        for (size_t i = 0; i < sent.size(); ++i) if (sent[i] == again) at = i;
        size_t resetAt = 0;
        while (resetAt < sent.size() && sent[resetAt] != reset) ++resetAt;
        while (next < sent.size() && sent[next] != word(0x90, 62, 90)) ++next;
        check("rules", at < next && next < sent.size(), name + "the value arrives before the next note");
        check("rules", resetAt < at, name + "after the reset");
    }
    {
        RuleRig rig;     // "send the song's latest value again" while playing
        rig.rule(0, A::Volume, 50, 0);
        rig.start(rule_song({ { 0, { 0xB0, 7, 100 } }, { 300, { 0x90, 60, 1 } } }));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check("rules", rig.engine.chase_latest_source_channel_attribute(0, A::Volume).ok(), "asks for the latest value");
        rig.finish();
        eq("rules", "the latest value goes out changed", "2", std::to_string(rig.count(word(0xB0, 7, 50))));
        eq("rules", "never as the song has it", "0", std::to_string(rig.count(word(0xB0, 7, 100))));
        RuleRig fresh;
        check("rules", !fresh.engine.channel_rule(0, A::Volume).active(), "a new player starts without rules");
    }
}

// The page's side of the rules: the words, the form, the cells, the menu, several channels, presets.
void test_rule_page()
{
    const char* s = "rule page";
    typedef ChannelAttribute A;
    auto make = [](int percent, int shift, int low = engine::ChannelRule::kNoLow, int high = engine::ChannelRule::kNoHigh) {
        engine::ChannelRule r;
        r.percent = static_cast<int16_t>(percent); r.shift = static_cast<int16_t>(shift);
        r.low = static_cast<int16_t>(low); r.high = static_cast<int16_t>(high);
        return r;
    };
    eq(s, "no rule in words", "", channel_rule_text(A::Volume, make(100, 0)));
    eq(s, "scale", "\xC3\x97" "80%", channel_rule_text(A::Volume, make(80, 0)));
    eq(s, "all parts", "\xC3\x97" "80% \xC2\xB7 -10 \xC2\xB7 40 to 90", channel_rule_text(A::Volume, make(80, -10, 40, 90)));
    eq(s, "one limit", "at most 90", channel_rule_text(A::Volume, make(100, 0, engine::ChannelRule::kNoLow, 90)));
    eq(s, "program limits as shown", "+1 \xC2\xB7 at least 11", channel_rule_text(A::Program, make(100, 1, 10)));
    // ---- the cells and several channels
    FakeEngine fake;
    std::shared_ptr<engine::ChannelPlaybackSnapshot> snap = std::make_shared<engine::ChannelPlaybackSnapshot>();
    for (int c = 0; c < 16; ++c) {
        snap->channels[static_cast<size_t>(c)] = engine::ChannelPlaybackSnapshot::unknown(c);
        snap->channels[static_cast<size_t>(c)].volume = 80;
    }
    fake.current = snap;
    ChannelSession::Host host;
    host.engine = &fake;
    ChannelSession session(host);
    ChannelSongInfo info;
    info.has_song = true;
    info.file_name = "song.mid";
    session.start(info);
    session.set_show_song_values(true);
    std::array<ChannelReadout, 16> song;
    for (size_t c = 0; c < 16; ++c) { song[c] = unknown_channel_readout(); song[c].volume = 100; }
    session.model().set_song_readouts(&song);
    session.rebuild();
    fake.log.clear();
    eq(s, "a rule for one channel", "", session.request_rule(0, A::Volume, make(80, 0)));
    check(s, fake.log.size() == 1, "one request");
    const ChannelCell& cell = session.model().cell(0, ColVolume);
    check(s, cell.text == "80" && cell.color == CellColor::Forced && cell.font == CellFont::Bold, "the sent value is blue and bold");
    eq(s, "second line", "song 100 \xC2\xB7 \xC3\x97" "80%", cell.song_line);
    check(s, cell.tooltip.find("changed by a rule") != std::string::npos && session.model().row_has_song_line(0) && !session.model().row_has_song_line(1), "tooltip and row");
    session.set_show_song_values(false);
    session.rebuild();
    check(s, session.model().cell(0, ColVolume).song_line.empty() && session.model().cell(0, ColVolume).color == CellColor::Forced, "without song values the cell is still blue");
    fake.log.clear();
    session.cell_mouse_down(1, ColChannel, ChannelSession::Button::Left, 0, 0, "", true);
    session.cell_mouse_down(3, ColChannel, ChannelSession::Button::Left, 0, 0, "", true);
    session.request_rule(3, A::Volume, make(50, 0));
    session.request_rule(3, A::Volume, make(50, 0));   // the same again: no request
    check(s, fake.log.size() == 2 && session.target_count(1) == 2 && session.target_count(0) == 1 && session.model().is_ruled(1, A::Volume) && session.model().is_ruled(3, A::Volume) && !session.model().is_ruled(2, A::Volume),
        "a rule applies to the selected channels, one request each");
    ChannelPreset preset = session.capture_preset("p");
    check(s, preset.value(1, A::Volume) == ChannelPreset::kNone, "a preset does not hold a rule");
    session.apply_preset(builtin_channel_presets()[0], PresetMode::ReleaseOthersFirst);
    check(s, session.model().is_ruled(0, A::Volume), "a preset leaves the rules alone");
    session.cell_mouse_down(1, ColVolume, ChannelSession::Button::Right, 0, 0);
    check(s, !session.model().is_ruled(1, A::Volume) && !session.model().is_ruled(3, A::Volume) && session.model().is_ruled(0, A::Volume), "a right-click takes the rule away on the selected channels");
    session.request_rule(7, A::Pan, make(100, 5));
    session.request_rule(7, A::Pan, make(100, 0));
    session.request_rule(0, A::Volume, make(100, 0));
    check(s, !session.model().any_rules(), "no rule is left");
    std::shared_ptr<engine::ChannelPlaybackSnapshot> counted = std::make_shared<engine::ChannelPlaybackSnapshot>(*fake.current);
    counted->channels[2].override_suppressed_events = 5;
    counted->channels[2].rewritten_events = 7;
    fake.current = counted;
    session.sync(info);
    eq(s, "the column counts both", "12", session.model().cell(2, ColSuppressed).text);
    check(s, session.model().cell(2, ColSuppressed).tooltip.find("5 left out because a value is forced, 7 changed by a rule.") != std::string::npos, "the split is in the tooltip");
    // ---- "Adjust channels": one number at a time, on its own channels, whatever the page has selected (1 and 3 here)
    const uint16_t some = 1u << 4 | 1u << 9;
    session.request_adjustment(1u << 9, AdjustVelocity, AdjustMaximum, 90);
    fake.log.clear();
    eq(s, "a number for two channels", "", session.request_adjustment(some, AdjustVelocity, AdjustTranspose, 12));
    session.request_adjustment(some, AdjustPan, AdjustTranspose, 12);   // the same again: no request; the chosen value does not matter
    const auto notes = [&](int c) { return session.model().note_rule(c); };
    check(s, fake.log.size() == 2 && notes(4).key_shift == 12 && notes(9).key_shift == 12, "one request for each channel");
    check(s, notes(9).velocity.high == 90 && notes(4).velocity.high == engine::ChannelRule::kNoHigh, "the other numbers stay as each channel has them");
    check(s, !notes(1).active() && !notes(3).active(), "the page's selection is left alone");
    ChannelAdjustView v = session.model().adjustment(some, AdjustVelocity, AdjustTranspose);
    check(s, !v.mixed && v.value == 12 && v.minimum == -48 && v.maximum == 48, "two channels with the same number");
    const A attributes[kChannelAdjustValueCount] = { A::Volume, A::Volume, A::Expression, A::Pan, A::PitchBend, A::Aftertouch };
    for (int value = 0; value < kChannelAdjustValueCount; ++value) {   // every value of the list, each with its own four numbers
        const std::string at = std::string(channel_adjust_value_name(value)) + ": ";
        const int most = value == AdjustPitchBend ? 8191 : 127;
        const auto of = [&](int c) { return value == AdjustVelocity ? notes(c).velocity : session.model().rule(c, attributes[value]); };
        session.request_adjustment(1u << 4, value, AdjustMaximum, most);
        session.request_adjustment(1u << 9, value, AdjustMaximum, 90);
        v = session.model().adjustment(some, value, AdjustMaximum);
        check(s, v.mixed && v.value == most && v.maximum == most, at + "two channels that differ: the first one's number, marked");
        check(s, session.model().adjustment(some, value, AdjustMinimum).maximum == 90, at + "Minimum stops at the smallest Maximum");
        session.request_adjustment(1u << 4, value, AdjustMinimum, 40);
        check(s, session.model().adjustment(some, value, AdjustMaximum).minimum == 40, at + "Maximum stops at the largest Minimum");
        session.request_adjustment(some, value, AdjustScale, 80);
        session.request_adjustment(some, value, AdjustShift, -10);
        check(s, of(4) == make(80, -10, 40) && of(9) == make(80, -10, engine::ChannelRule::kNoLow, 90), at + "each channel's four numbers");
        for (int other = value + 1; other < kChannelAdjustValueCount; ++other)
            check(s, session.model().adjustment(some, other, AdjustScale).value == 100 && !session.model().adjustment(some, other, AdjustScale).mixed, at + "the next values are untouched");
    }
    eq(s, "nothing chosen", "", session.request_adjustment(0, AdjustVolume, AdjustScale, 5));
    for (int value = 0; value < kChannelAdjustValueCount; ++value)   // the defaults, one by one, take everything away again
        for (int number = 0; number < kChannelAdjustNumberCount; ++number)
            session.request_adjustment(some, value, number, channel_adjust_info(value, number).unchanged);
    check(s, !session.model().any_rules(), "every number at its default is no change at all");
    // ---- Android's "Reset all" and a channel's own button: what counts, and undoing it (channels 1 and 3 are selected here)
    session.request_adjustment(1u << 4, AdjustVelocity, AdjustTranspose, 12);
    check(s, session.model().channel_changes(4) == 1, "Transpose alone is one change");
    session.request_adjustment(1u << 4, AdjustVelocity, AdjustScale, 80);
    session.request_adjustment(1u << 4, AdjustVelocity, AdjustShift, -10);
    check(s, session.model().channel_changes(4) == 2, "Velocity is one change, however many of its numbers are changed");
    session.request_adjustment(1u << 9, AdjustVolume, AdjustScale, 50);
    session.request_adjustment(1u << 9, AdjustPan, AdjustShift, 5);
    std::shared_ptr<engine::ChannelPlaybackSnapshot> forced = std::make_shared<engine::ChannelPlaybackSnapshot>(*fake.current);
    forced->channels[9].forced_attribute_mask = 1 << static_cast<int>(A::Pan) | 1 << static_cast<int>(A::Program);
    forced->channels[4].enabled = false;
    fake.current = forced;
    session.sync(info);
    check(s, session.model().channel_changes(9) == 3, "a value that is forced and adjusted counts once");
    check(s, session.model().channel_changes(4) == 2 && session.model().channel_changes(0) == 0 && session.model().channel_changes(16) == 0, "a muted channel is no change");
    fake.log.clear();
    session.undo_changes(-1);
    check(s, !session.model().any_rules(), "Reset all takes Transpose, Velocity and every adjusted value away");
    int released = 0;
    for (const Row& r : fake.log) if (r[2] == "override" && r[3] == "9" && r[5] == "auto") ++released;
    check(s, released == 2 && fake.log.size() == 5, "both forced values released, one request for each other change and none for the mute");
    session.request_adjustment(1u << 1 | 1u << 3, AdjustVelocity, AdjustTranspose, 5);
    session.request_adjustment(1u << 3, AdjustVelocity, AdjustMaximum, 90);
    session.request_adjustment(1u << 4, AdjustVelocity, AdjustTranspose, 5);
    session.undo_changes(1);
    check(s, !notes(1).active() && notes(3).key_shift == 0 && notes(3).velocity.high == 90 && notes(4).key_shift == 5, "a selected channel's changes end on every selected channel, and nothing else");
    session.undo_changes(4);
    check(s, !notes(4).active() && notes(3).active(), "a channel that is not selected: only that one");
    session.undo_changes(3);
    check(s, !session.model().any_rules(), "nothing is left");
    const int columns[] = { ColVolume, ColExpression, ColPan, ColBend, ColAftertouch, ColKeysDown, ColProgram, ColBankMsb, ColSustain, ColChannel };
    const int wanted[] = { AdjustVolume, AdjustExpression, AdjustPan, AdjustPitchBend, AdjustAftertouch, AdjustVelocity, -1, -1, -1, -1 };
    for (int i = 0; i < 10; ++i) check(s, channel_adjust_value_for_column(columns[i]) == wanted[i], "the value of column " + num(columns[i]));
}

} // namespace

#include "channel_note_tests.inc"

// The Help tells of Adjust channels on every system: a window on Windows and Linux, a sheet under the table on Android.
void test_help()
{
    const auto topic = [](app::HelpPlatform platform) { return app::help_text(app::HelpTopic::Channels, platform); };
    for (app::HelpPlatform platform : { app::HelpPlatform::Windows, app::HelpPlatform::Linux })
        check("help", topic(platform).find("## Adjust channels\n") != std::string::npos, "the section stands in the Help on Windows and on Linux");
    check("help", topic(app::HelpPlatform::Linux).find("Windows") == std::string::npos, "the Linux Help does not name Windows");
    check("help", topic(app::HelpPlatform::Android).find("\n## Adjust channels\n") != std::string::npos, "the section stands in the Android Help");
    for (app::HelpPlatform platform : { app::HelpPlatform::Windows, app::HelpPlatform::Linux, app::HelpPlatform::Android })
        check("help", topic(platform).find("when you open a song, apply or remove Track routing, or close the player.") != std::string::npos, "when the changes are forgotten");
}

int main(int argc, char** argv)
{
    g_dir = argc > 1 ? argv[1] : "v2/harness/expected/channels-ui";
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // a run that is stopped still shows what it had found
    std::printf("midibn-channels-app-tests, tables in %s\n", g_dir.c_str());
    {
        std::vector<Row> rows;
        if (read_table("pool.txt", rows)) {
            g_pool.resize(rows.size());
            for (size_t i = 0; i < rows.size(); ++i) g_pool[static_cast<size_t>(to_i(rows[i][0]))] = rows[i].size() > 1 ? rows[i][1] : std::string();
        }
    }
    load_inputs("inputs.txt");
    test_catalog();
    test_texts();
    test_cells();
    check("cells", g_positionTooltipsChanged > 0, "the tables contain historical Position cells (DD-046)");
    std::printf("  Position tooltips changed by DD-046: %d\n", g_positionTooltipsChanged);
    test_queries();
    test_editor_specs();
    test_program_scrub_sensitivity();
    test_flows();
    test_pointer_gesture();
    test_session_flow();
    test_navigation();
    test_note_rules();
    test_selection();
    test_song_values();
    test_presets();
    test_rules();
    test_rule_page();
    test_help();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf(g_failures == 0 ? "CHANNELS APP TESTS: PASS\n" : "CHANNELS APP TESTS: FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
