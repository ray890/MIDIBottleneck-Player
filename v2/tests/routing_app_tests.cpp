// Tests of the Track routing editor's state machine (app::RoutingDialogModel) against
// v1's own TrackRoutingForm. harness/routing-ui-reference drives v1's dialog through
// scripted sessions and records the dialog state after every action
// (harness/expected/routing-ui/<fixture>.txt, RoutingUiReference.cs documents the format);
// this program replays the same actions against the model and requires identical states.
// It also checks the plan flow (stale results are ignored, failures keep Apply off).
//
// A few states differ from v1 on purpose (register entry DD-044: a track name is cut between whole characters;
// DD-565: the Aggressive and GM-family tiers keep each source channel on one destination, so their plans are no longer refused).
// DD-624: the preview counts the messages the instruments really need. Those are listed in harness\expected-v2-ui\routing-ui\explained-states.txt (key line, then v2's state line);
// such a state must still differ from v1's table, and must equal the listed line.
//
// Usage: midibn-routing-app-tests [fixtureDirectory [tablesDirectory [explainedStatesFile]]] [--write-explained FILE]
//        (defaults: v2\harness\fixtures, v2\harness\expected\routing-ui,
//         v2\harness\expected-v2-ui\routing-ui\explained-states.txt;
//         --write-explained writes the states that differ from v1 instead of failing on them)
#include "midibn/app/routing_dialog_model.h"
#include "midibn/app/routing_plain_view.h"
#include "midibn/midi_loader.h"
#include "win32_platform.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace midibn;
using namespace midibn::app;

namespace {

int g_failures = 0;
int g_checks = 0;
int g_sessions = 0;
int g_states = 0;
int g_explained = 0;
std::map<std::string, std::string> g_explainedStates;   // "table<TAB>session<TAB>what" -> v2's line
std::map<std::string, bool> g_explainedUsed;
std::map<std::string, int> g_occurrence;
std::string g_writeExplainedPath;
std::vector<std::string> g_writtenExplained;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
    }
}

// ---------------------------------------------------------------- text helpers

std::string esc(const std::u16string& value)
{
    std::string out;
    for (char16_t c : value) {
        if (c == u'\\') out += "\\\\";
        else if (c == u'\t') out += "\\t";
        else if (c == u'\r') out += "\\r";
        else if (c == u'\n') out += "\\n";
        else if (c < 0x20 || c > 0x7E) {
            char buffer[8];
            std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(c));
            out += buffer;
        }
        else out += static_cast<char>(c);
    }
    return out;
}

std::string digest(const std::u16string& text)
{
    uint64_t hash = 14695981039346656037ULL;
    for (char16_t c : text) {
        hash ^= static_cast<uint64_t>(c & 0xFF);
        hash *= 1099511628211ULL;
        hash ^= static_cast<uint64_t>(c >> 8);
        hash *= 1099511628211ULL;
    }
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(hash));
    return buffer;
}

std::u16string ascii16(const std::string& text) { return std::u16string(text.begin(), text.end()); }

std::vector<std::string> split(const std::string& text, char separator)
{
    std::vector<std::string> parts;
    std::string current;
    for (char c : text) {
        if (c == separator) { parts.push_back(current); current.clear(); }
        else current += c;
    }
    parts.push_back(current);
    return parts;
}

std::string lane_token(const routing::TrackLaneKey& lane)
{
    return std::to_string(lane.track) + "." + std::to_string(lane.source_channel);
}

std::string settings_text(const routing::TrackRoutingSettings& s)
{
    int mask = 0;
    for (int channel = 0; channel < 16; ++channel)
        if (s.usable_destination_channels[static_cast<size_t>(channel)]) mask |= 1 << channel;
    std::vector<std::string> parts;
    for (const auto& pair : s.manual_destinations) parts.push_back(lane_token(pair.first) + "=" + std::to_string(pair.second));
    std::sort(parts.begin(), parts.end());
    char hex[8];
    std::snprintf(hex, sizeof(hex), "%04X", mask);
    std::string manual = "-";
    for (size_t i = 0; i < parts.size(); ++i) manual = (i == 0 ? "" : manual + ";") + parts[i];
    return "tier=" + std::to_string(static_cast<int>(s.maximum_automatic_tier)) + ",cap=" + std::to_string(s.target_capacity) +
        ",perc=" + std::to_string(static_cast<int>(s.percussion_policy)) + ",usable=" + hex + ",manual=" + manual;
}

routing::TrackRoutingSettings parse_settings(const std::string& text)
{
    routing::TrackRoutingSettings settings;
    for (const std::string& part : split(text, ',')) {
        size_t eq = part.find('=');
        std::string key = part.substr(0, eq), value = part.substr(eq + 1);
        if (key == "tier") settings.maximum_automatic_tier = static_cast<routing::TrackRoutingTier>(std::atoi(value.c_str()));
        else if (key == "cap") settings.target_capacity = std::atoi(value.c_str());
        else if (key == "perc") settings.percussion_policy = static_cast<routing::PercussionRoutingPolicy>(std::atoi(value.c_str()));
        else if (key == "usable") {
            int mask = static_cast<int>(std::strtol(value.c_str(), nullptr, 16));
            for (int channel = 0; channel < 16; ++channel)
                settings.usable_destination_channels[static_cast<size_t>(channel)] = (mask & (1 << channel)) != 0;
        }
        else if (key == "manual" && value != "-") {
            for (const std::string& entry : split(value, ';')) {
                size_t dot = entry.find('.'), equal = entry.find('=');
                routing::TrackLaneKey lane(std::atoi(entry.substr(0, dot).c_str()), std::atoi(entry.substr(dot + 1, equal - dot - 1).c_str()));
                settings.manual_destinations[lane] = std::atoi(entry.substr(equal + 1).c_str());
            }
        }
    }
    return settings;
}

// ---------------------------------------------------------------- the song

struct LoadedSong {
    std::shared_ptr<Song> song;
    routing::RoutingSong routing;
};

bool load_fixture(const std::string& path, LoadedSong& out)
{
    win32::Win32FileSystem files;
    std::string error;
    std::unique_ptr<platform::ByteSource> source = files.open_read(path, error);
    if (!source) { std::printf("cannot open %s: %s\n", path.c_str(), error.c_str()); return false; }
    out.song = std::make_shared<Song>();
    LoadError loadError;
    if (!load_song(*source, LoadOptions(), *out.song, loadError)) {
        std::printf("cannot load %s: %s\n", path.c_str(), loadError.message.c_str());
        return false;
    }
    out.routing.events = models::EventSource(&out.song->store);
    out.routing.track_count = out.song->track_count;
    out.routing.duration_us = out.song->duration_us;
    out.routing.tracks = &out.song->tracks;
    out.routing.identity = out.song.get();
    return true;
}

// ---------------------------------------------------------------- the state line (RoutingUiReference.cs State())

std::string state_line(const RoutingDialogModel& model)
{
    std::u16string rows;
    for (const RoutingDialogRow& r : model.rows()) {
        rows += ascii16(lane_token(r.row.lane));
        rows += u"|" + r.row.lane_text + u"|" + r.row.patch_text + u"|" + r.row.counts_text + u"|" + r.row.destination_text +
            u"|" + r.row.status_text + u"|" + ascii16(std::to_string(static_cast<int>(r.row.style))) + u"|" +
            (r.patch_tooltip == u"No valid instrument choice (Program Change) was found for this track and channel."   // DD-635: the recorded sums hold version 1's sentence
                ? std::u16string(u"No valid Program Change was found for this source lane.") : r.patch_tooltip) + u"\n";
    }
    const routing::CompiledTrackRoute* compiled = model.compiled();
    bool valid = compiled != nullptr && compiled->is_valid();
    std::string used, usable;
    for (int channel = 0; channel < 16; ++channel) {
        used += model.used()[static_cast<size_t>(channel)] ? '1' : '0';
        usable += model.usable()[static_cast<size_t>(channel)] ? '1' : '0';
    }
    std::string line = "S";
    line += "\t" + std::to_string(model.rows().size());
    line += "\t" + digest(rows);
    line += "\t" + digest(model.preview());
    line += "\t" + used;
    line += "\t" + usable;
    line += "\t" + std::to_string(model.tier_index()) + "," + std::to_string(model.capacity()) + "," + std::to_string(model.percussion_index());
    line += "\t" + (model.selected_row() < 0 ? std::string("-") : std::to_string(model.selected_row()));
    line += std::string("\t") + (model.destination_enabled() ? "1" : "0") + "," + std::to_string(model.destination_index());
    line += std::string("\t") + (valid ? "1" : "0") + (valid && compiled->requires_explicit_apply ? "1" : "0") +
        (model.apply_enabled() ? "1" : "0") + (model.status_is_error() ? "1" : "0") + (model.lossy_confirmation_checked() ? "1" : "0") +
        (model.original_enabled() ? "1" : "0");
    line += "\t" + esc(model.status_text());
    line += "\t" + esc(RoutingDialogTexts::lane_caption());
    return line;
}

std::string outcome_line(const RoutingDialogModel& model)
{
    const RoutingDialogOutcome& outcome = model.outcome();
    std::string kind = outcome.kind == RoutingDialogOutcome::UseOriginal ? "original"
        : outcome.kind == RoutingDialogOutcome::Apply ? "apply" : "none";
    return "O\t" + kind + "\t" + (outcome.explicitly_confirmed ? "1" : "0") + "\t" +
        (outcome.kind == RoutingDialogOutcome::Apply ? settings_text(outcome.settings) : std::string("-"));
}

format::NumberCulture culture_named(const std::string& name)
{
    format::NumberCulture culture;
    if (name == "de-DE") { culture.decimal_separator = ","; culture.group_separator = "."; }
    return culture;
}

void do_action(RoutingDialogModel& model, const std::string& action)
{
    std::vector<std::string> f = split(action, ' ');
    if (f[0] == "tier") model.set_tier(std::atoi(f[1].c_str()));
    else if (f[0] == "cap") model.set_capacity(std::atoi(f[1].c_str()));
    else if (f[0] == "perc") model.set_percussion(std::atoi(f[1].c_str()));
    else if (f[0] == "usable") model.set_usable(std::atoi(f[1].c_str()), f[2] == "1");
    else if (f[0] == "select") model.select_row(std::atoi(f[1].c_str()));
    else if (f[0] == "dest") model.set_selected_lane_destination(std::atoi(f[1].c_str()));
    else if (f[0] == "confirm") model.set_lossy_confirmed(f[1] == "1");
    else if (f[0] == "apply") model.apply();
    else if (f[0] == "original") model.use_original();
    else check(false, "unknown action " + action);
    // The plan is computed synchronously here (the dialog does it on a worker thread).
    if (model.plan_pending()) model.recompute_now();
}

// ---------------------------------------------------------------- a table

struct Reader {
    std::vector<std::string> lines;
    size_t at = 0;
    bool more() const { return at < lines.size(); }
    const std::string& peek() const { return lines[at]; }
    const std::string& next() { return lines[at++]; }
};

void expect_line(const std::string& table, int session, const std::string& what, const std::string& expected, const std::string& actual)
{
    ++g_states;
    if (expected != actual) {
        // The same action text can occur more than once in a session: the key carries the occurrence number.
        const std::string base = table + "\t" + std::to_string(session) + "\t" + what;
        const std::string key = base + "\t#" + std::to_string(++g_occurrence[base]);
        if (!g_writeExplainedPath.empty()) {
            g_writtenExplained.push_back(key);
            g_writtenExplained.push_back(actual);
            ++g_checks;
            return;
        }
        std::map<std::string, std::string>::const_iterator known = g_explainedStates.find(key);
        if (known != g_explainedStates.end() && known->second == actual) {
            g_explainedUsed[key] = true;
            ++g_explained;
            ++g_checks;
            return;
        }
        check(false, table + " session " + std::to_string(session) + " " + what + "\n  expected: " + expected.substr(0, 400) + "\n  actual:   " + actual.substr(0, 400));
    }
    else ++g_checks;
}

void run_table(const std::string& fixtureDir, const std::string& tablePath, const std::string& tableName)
{
    std::ifstream file(tablePath, std::ios::binary);
    if (!file) { check(false, "cannot open " + tablePath); return; }
    Reader reader;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        reader.lines.push_back(line);
    }
    std::string fixture;
    LoadedSong loaded;
    while (reader.more()) {
        const std::string& head = reader.next();
        if (head.empty() || head[0] == '#') continue;
        std::vector<std::string> f = split(head, '\t');
        if (f[0] == "fixture") {
            fixture = f[1];
            if (!load_fixture(fixtureDir + "\\" + fixture, loaded)) { check(false, "fixture " + fixture); return; }
            continue;
        }
        if (f[0] != "session") { check(false, tableName + ": unexpected line " + head.substr(0, 80)); return; }
        int number = std::atoi(f[1].c_str());
        routing::TrackRoutingSettings initial = parse_settings(f[2].substr(5));
        bool active = f[3] == "active=1";
        std::string cultureName = f[4].substr(8);
        ++g_sessions;
        RoutingDialogModel model(loaded.routing, initial, active, culture_named(cultureName));
        model.recompute_now();
        // The first line is the dialog's creation: its state, or the exception v1 threw.
        const std::string& first = reader.next();
        if (first.compare(0, 2, "X\t") == 0) {
            std::vector<std::string> x = split(first, '\t');
            check(model.plan_has_failed(), tableName + " session " + std::to_string(number) + ": v1 could not build the plan, v2 did");
            std::string message;
            for (char16_t c : model.failure_message()) message += static_cast<char>(c);
            expect_line(tableName, number, "failure message", "X\t" + x[1] + "\t" + x[2], "X\t" + x[1] + "\t" + esc(model.failure_message()));
            check(!model.apply_enabled() && model.status_is_error() && model.rows().empty(), tableName + ": failed plan keeps Apply off");
            check(!model.apply() && !model.finished(), tableName + ": Apply refused after a failed plan");
            // consume "end"
            if (reader.more() && reader.peek() == "end") reader.next();
            continue;
        }
        expect_line(tableName, number, "initial state", first, state_line(model));
        while (reader.more()) {
            const std::string& entry = reader.next();
            if (entry == "end") break;
            if (entry.compare(0, 2, "A\t") == 0) {
                std::string action = entry.substr(2);
                do_action(model, action);
                const std::string& expectedState = reader.next();
                expect_line(tableName, number, "after '" + action + "'", expectedState, state_line(model));
            }
            else if (entry.compare(0, 2, "O\t") == 0) {
                expect_line(tableName, number, "outcome", entry, outcome_line(model));
                check(model.finished(), tableName + ": dialog closed");
            }
            else check(false, tableName + ": unexpected entry " + entry.substr(0, 60));
        }
    }
}

// ---------------------------------------------------------------- plan flow

void test_plan_flow(const std::string& fixtureDir)
{
    LoadedSong loaded;
    if (!load_fixture(fixtureDir + "\\routing-lanes.mid", loaded)) { check(false, "routing-lanes.mid"); return; }
    RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), true);
    check(model.plan_pending() && !model.apply_enabled() && model.rows().empty(), "nothing is shown before the first plan");
    check(model.status_text() == u"Calculating the routing plan…" && !model.status_is_error(), "pending status text");
    check(!model.apply(), "Apply refused while the first plan is pending");
    uint64_t first = model.generation();
    model.set_tier(2);
    uint64_t second = model.generation();
    check(second == first + 1 && model.plan_pending(), "a setting change starts a new generation");
    // A result for the older generation is ignored.
    std::shared_ptr<const routing::CompiledTrackRoute> stale = routing::compile_route(loaded.routing, routing::TrackRoutingSettings());
    check(!model.plan_ready(first, stale) && model.plan_pending(), "stale plan ignored");
    std::shared_ptr<const routing::CompiledTrackRoute> fresh = routing::compile_route(loaded.routing, model.settings());
    check(model.plan_ready(second, fresh) && !model.plan_pending(), "current plan accepted");
    check(model.rows().size() == fresh->lanes.size() && model.selected_row() == 0, "rows built, first row selected");
    // The confirmation is cleared by every change and enables Apply only for a lossy plan.
    check(model.lossy_confirmation_visible() == (fresh->is_valid() && fresh->requires_explicit_apply), "confirmation visible for a valid lossy plan");
    if (fresh->is_valid() && fresh->requires_explicit_apply) {
        check(!model.apply_enabled(), "lossy plan needs the confirmation");
        model.set_lossy_confirmed(true);
        check(model.apply_enabled(), "confirmed lossy plan can be applied");
        model.set_usable(0, false);
        check(!model.lossy_confirmation_checked() && model.plan_pending() && !model.apply_enabled(), "a change clears the confirmation and pends the plan");
        model.recompute_now();
    }
    // Selecting a row and a destination keeps the selection across the new plan.
    model.set_tier(0);
    model.recompute_now();
    model.select_row(3);
    routing::TrackLaneKey lane;
    check(model.selected_lane(lane), "row 3 selected");
    model.set_selected_lane_destination(5);
    check(model.plan_pending() && model.destination_index() == 5, "manual destination recorded at once");
    model.recompute_now();
    routing::TrackLaneKey after;
    check(model.selected_lane(after) && after == lane, "selection follows the lane across the new plan");
    check(model.settings().manual_destinations.count(lane) == 1 && model.settings().manual_destinations.at(lane) == 4, "output channel 5 is destination index 4");
    model.set_selected_lane_destination(0);
    check(model.settings().manual_destinations.count(lane) == 0, "Automatic suggestion removes the manual destination");
    // Use original routing is available only with an active route.
    RoutingDialogModel noRoute(loaded.routing, routing::TrackRoutingSettings(), false);
    check(!noRoute.original_enabled() && !noRoute.use_original(), "Use original routing disabled without an active route");
    check(model.original_enabled() && model.use_original() && model.outcome().kind == RoutingDialogOutcome::UseOriginal, "Use original routing closes the dialog");
}

void test_failure_flow(const std::string& fixtureDir)
{
    LoadedSong loaded;
    if (!load_fixture(fixtureDir + "\\routing-patches-4097.mid", loaded)) { check(false, "routing-patches-4097.mid"); return; }
    RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
    model.recompute_now();
    check(model.plan_has_failed() && !model.plan_pending(), "planner limit reported");
    check(model.status_is_error() && !model.apply_enabled(), "failed plan: error status, Apply off");
    check(model.status_text().find(u"Track-routing analysis exceeded the bounded distinct-patch limit") == 0, "failure message first in the status");
    check(model.preview().find(u"THE ROUTING PLAN COULD NOT BE CALCULATED") == 0, "failure message in the preview");
    // Changing a setting starts over (the song still fails).
    model.set_capacity(3);
    check(model.plan_pending(), "a change after a failure re-plans");
}

void test_patch_descriptions()
{
    check(routing_instrument_tip(routing::MidiPatchIdentity(0, 0, 0)) == u"Program 1 — Acoustic Grand Piano (General MIDI).", "tip: GM bank");
    check(routing_instrument_tip(routing::MidiPatchIdentity(2, -1, 127)) == u"Program 128 — Gunshot. This is the standard name; sound bank 2 may have a different sound here.", "tip: one bank number");
    check(routing_instrument_tip(routing::MidiPatchIdentity(1, 3, 0)) == u"Program 1 — Acoustic Grand Piano. This is the standard name; sound bank 1/3 may have a different sound here.", "tip: both bank numbers");
    check(routing_instrument_tip(routing::MidiPatchIdentity(-1, -1, 0)) == u"Program 1 — Acoustic Grand Piano. This is the standard name; the song does not say which sound bank to use.", "tip: no bank");
    check(routing_instrument_tip(routing::MidiPatchIdentity(0, 0, -1)) == u"The song does not choose an instrument for this part.", "tip: no program");
    check(describe_patch(routing::MidiPatchIdentity(0, 0, 0)) == u"Program 1 — Acoustic Grand Piano (General MIDI).", "GM bank description");
    check(describe_patch(routing::MidiPatchIdentity(2, -1, 127)) == u"Program 128 — Gunshot (General MIDI reference only; bank 2/? may use a different sound).", "other bank description");
    check(describe_patch(routing::MidiPatchIdentity(0, 0, -1)) == u"No valid instrument choice (Program Change) was found for this track and channel.", "no program");
    check(describe_patch(routing::MidiPatchIdentity(0, 0, 128)) == u"No valid instrument choice (Program Change) was found for this track and channel.", "program out of range");
    check(std::u16string(RoutingDialogTexts::title()) == u"Track routing — MIDIBottleneck Player", "title");
    check(RoutingDialogTexts::destination_item(0) == u"Automatic suggestion" && RoutingDialogTexts::destination_item(16) == u"Output channel 16", "destination items");
}

// ---------------------------------------------------------------- memory bound (DD-027)

// The large-file warning counts at most one generated Bank/Program group per note start or patch-state event and at
// most three generated events per such event (the preflight counts). The compiled route must stay inside both bounds
// for every setting, including the most merging one (capacity 1, aggressive).
void test_generated_bounds(const std::string& fixtureDir)
{
    const char* names[] = { "routing-lanes", "routing-many-lanes", "routing-exact-merge", "models-notes", "index-chase-rich",
        "many-tracks-ties", "f0-all-message-types", "metadata-names", "routing-patches-4096" };
    for (const char* name : names) {
        const std::string path = fixtureDir + "\\" + name + ".mid";
        win32::Win32FileSystem files;
        std::string error;
        std::unique_ptr<platform::ByteSource> source = files.open_read(path, error);
        PreflightCounts counts;
        LoadError loadError;
        if (!source || !preflight_scan(*source, counts, loadError)) { check(false, std::string("preflight ") + name); continue; }
        LoadedSong loaded;
        if (!load_fixture(path, loaded)) { check(false, std::string("load ") + name); continue; }
        const int64_t groupBound = counts.note_ons + counts.routing_patch_state_events;
        for (int variant = 0; variant < 4; ++variant) {
            routing::TrackRoutingSettings settings;
            if (variant == 1) settings.maximum_automatic_tier = routing::TrackRoutingTier::GmFamily;
            if (variant >= 2) settings.maximum_automatic_tier = routing::TrackRoutingTier::Aggressive;
            if (variant == 3) settings.target_capacity = 1;
            std::shared_ptr<routing::CompiledTrackRoute> route = routing::compile_route(loaded.routing, settings);
            const std::string what = std::string(name) + " variant " + std::to_string(variant);
            int64_t events = 0;
            int32_t previous = -1;
            bool ordered = true;
            for (const routing::TrackRouteGeneratedPatch& group : route->generated_patches()) {
                events += group.event_count();
                ordered = ordered && group.source_event_index > previous && group.event_count() >= 1;
                previous = group.source_event_index;
            }
            check(static_cast<int64_t>(route->generated_patches().size()) <= groupBound, "generated groups within the preflight bound: " + what);
            check(events <= counts.routing_generated_state_upper_bound, "generated events within the preflight bound: " + what);
            check(ordered, "generated groups ascend by source event: " + what);
            if (route->is_valid()) {
                routing::TrackRoutedEventStore view(loaded.routing, route);
                check(view.count() == route->statistics.routed_output_event_count, "routed view size: " + what);
                bool generatedFound = false;
                for (int32_t i = 0; i < view.count() && !generatedFound; ++i) generatedFound = view.at(i).source_index < 0;
                check(route->generated_patches().empty() || generatedFound,
                    "generated events appear in the routed view: " + what);
            }
        }
    }
}

// ---------------------------------------------------------------- Aggressive keeps a source channel together (DD-565)

class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(const std::vector<uint8_t>& bytes) : bytes_(bytes) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size()) return 0;
        const size_t n = std::min(count, static_cast<size_t>(size() - offset));
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }

private:
    const std::vector<uint8_t>& bytes_;
};

// A format-1 file shaped like a large "black MIDI": 20 note tracks on all 16 channels, channels 1-4 used by two tracks
// each (different instruments), every track with Program Change, Volume, Pan and Pitch Bend, notes overlapping across tracks.
// sameFamily: the second track of a shared channel plays the neighbouring program of the first one's GM family.
std::vector<uint8_t> shared_channel_song(bool sameFamily = false)
{
    auto be32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s)); };
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 21, 0x01, 0xE0 };
    std::vector<uint8_t> tempo = { 0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20, 0x00, 0xFF, 0x2F, 0x00 };
    file.insert(file.end(), { 'M', 'T', 'r', 'k' });
    be32(file, static_cast<uint32_t>(tempo.size()));
    file.insert(file.end(), tempo.begin(), tempo.end());
    for (int t = 0; t < 20; ++t) {
        const uint8_t ch = static_cast<uint8_t>(t % 16);
        const uint8_t program = static_cast<uint8_t>(sameFamily && t >= 16 ? (((t - 16) * 7 + 3) % 128) ^ 1 : (t * 7 + 3) % 128);
        std::vector<uint8_t> track = { 0x00, static_cast<uint8_t>(0xC0 | ch), program,
            0x00, static_cast<uint8_t>(0xB0 | ch), 7, static_cast<uint8_t>(90 + t),
            0x00, static_cast<uint8_t>(0xB0 | ch), 10, static_cast<uint8_t>(t * 6) };
        // The second track of a shared channel plays louder and longer, so it outranks the first one: v1's Aggressive
        // tier then picked both tracks of that channel as separate destinations and refused its own plan.
        const bool second = t >= 16;
        for (int n = 0; n < 24; ++n) {
            const uint8_t key = static_cast<uint8_t>(48 + (n * 5 + t) % 24);
            track.insert(track.end(), { static_cast<uint8_t>(n == 0 ? 0 : 60), static_cast<uint8_t>(0x90 | ch), key,
                static_cast<uint8_t>(second ? 127 : 90) });
            if (n % 6 == 3) track.insert(track.end(), { 0x00, static_cast<uint8_t>(0xE0 | ch), 0x00, static_cast<uint8_t>(64 + n) });
            track.insert(track.end(), { static_cast<uint8_t>(second ? 0x83 : 0x81), static_cast<uint8_t>(second ? 0x00 : 0x40),
                static_cast<uint8_t>(0x80 | ch), key, 0 });   // held 384 or 192 ticks
        }
        track.insert(track.end(), { 0x00, 0xFF, 0x2F, 0x00 });
        file.insert(file.end(), { 'M', 'T', 'r', 'k' });
        be32(file, static_cast<uint32_t>(track.size()));
        file.insert(file.end(), track.begin(), track.end());
    }
    return file;
}

// Two piano parts on channels 1 and 2 (different keys), four 480-tick notes each from start1 / start2;
// volume1 / volume2 (< 0: none) sent at tick1 / tick2.
std::vector<uint8_t> two_part_song(int start1, int volume1, int tick1, int start2, int volume2, int tick2)
{
    auto be32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s)); };
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0x01, 0xE0 };
    for (int t = 0; t < 2; ++t) {
        const uint8_t ch = static_cast<uint8_t>(t);
        std::vector<std::pair<int, std::vector<uint8_t>>> events;
        events.push_back(std::make_pair(0, std::vector<uint8_t>{ static_cast<uint8_t>(0xC0 | ch), 0 }));
        const int volume = t == 0 ? volume1 : volume2, tick = t == 0 ? tick1 : tick2, start = t == 0 ? start1 : start2;
        if (volume >= 0) events.push_back(std::make_pair(tick, std::vector<uint8_t>{ static_cast<uint8_t>(0xB0 | ch), 7, static_cast<uint8_t>(volume) }));
        for (int n = 0; n < 4; ++n) {
            const uint8_t key = static_cast<uint8_t>(60 + 12 * t + n);
            events.push_back(std::make_pair(start + 480 * n, std::vector<uint8_t>{ static_cast<uint8_t>(0x90 | ch), key, 100 }));
            events.push_back(std::make_pair(start + 480 * n + 470, std::vector<uint8_t>{ static_cast<uint8_t>(0x80 | ch), key, 0 }));
        }
        std::stable_sort(events.begin(), events.end(), [](const std::pair<int, std::vector<uint8_t>>& a,
            const std::pair<int, std::vector<uint8_t>>& b) { return a.first < b.first; });
        std::vector<uint8_t> track;
        int now = 0;
        for (const auto& e : events) {
            uint32_t delta = static_cast<uint32_t>(e.first - now);
            now = e.first;
            uint8_t bytes[5];
            int count = 0;
            bytes[count++] = static_cast<uint8_t>(delta & 0x7F);
            while ((delta >>= 7) != 0) bytes[count++] = static_cast<uint8_t>(0x80 | (delta & 0x7F));
            while (count > 0) track.push_back(bytes[--count]);
            track.insert(track.end(), e.second.begin(), e.second.end());
        }
        track.insert(track.end(), { 0x00, 0xFF, 0x2F, 0x00 });
        file.insert(file.end(), { 'M', 'T', 'r', 'k' });
        be32(file, static_cast<uint32_t>(track.size()));
        file.insert(file.end(), track.begin(), track.end());
    }
    return file;
}

bool load_bytes(const std::vector<uint8_t>& bytes, LoadedSong& loaded);

// "Keep every sound exact" compares the settings in effect while each part sounds, not when they were sent
// project decision). One instrument channel: the two parts fit only if they can share it exactly.
void test_exact_settings()
{
    struct Case { const char* what; int s1, v1, t1, s2, v2, t2; bool shares; const char16_t* tip; };
    const Case cases[] = {
        { "same volume sent at different times", 0, 100, 0, 200, 100, 100, true, u"" },
        { "same volume, the second part sends it while the first plays", 0, 100, 0, 200, 100, 150, true, u"" },
        { "a real volume difference", 0, 100, 0, 200, 60, 100, false,
            u"Sharing a channel would change what you hear: its volume differs from the part on channel 1." },
        { "a volume one part leaves behind for a later part that never sets it", 0, 40, 0, 6000, -1, 0, false,
            u"Sharing a channel would change what you hear: its volume differs from the part on channel 1." },
        { "neither sets the volume", 0, -1, 0, 200, -1, 0, true, u"" },
        { "a later part's own volume, sent long after the first part's release", 0, 100, 0, 8000, 60, 7900, true, u"" },
    };
    for (const Case& c : cases) {
        const std::string what = std::string("exact settings: ") + c.what;
        LoadedSong loaded;
        if (!load_bytes(two_part_song(c.s1, c.v1, c.t1, c.s2, c.v2, c.t2), loaded)) return;
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        model.set_capacity(1);
        model.recompute_now();
        const routing::CompiledTrackRoute* route = model.compiled();
        check(route != nullptr, what + ": a plan");
        if (route == nullptr) continue;
        check(route->is_valid() == c.shares, what + (c.shares ? ": the parts share the channel" : ": the parts do not share"));
        std::vector<RoutingPartRow> rows = routing_part_rows(model);
        check(rows.size() == 2, what + ": two rows");
        int notPlayed = 0;
        for (const RoutingPartRow& row : rows)
            if (row.what_happens == u"Not played: no free channel") {
                ++notPlayed;
                check(row.what_happens_tip == c.tip, what + ": reason \"" + esc(row.what_happens_tip) + "\"");
            }
        check(notPlayed == (c.shares ? 0 : 1), what + ": rows not played");
    }
}

bool load_bytes(const std::vector<uint8_t>& bytes, LoadedSong& loaded)
{
    MemorySource source(bytes);
    loaded.song = std::make_shared<Song>();
    LoadError loadError;
    if (!load_song(source, LoadOptions(), *loaded.song, loadError)) { check(false, "generated song loads: " + loadError.message); return false; }
    loaded.routing.events = models::EventSource(&loaded.song->store);
    loaded.routing.track_count = loaded.song->track_count;
    loaded.routing.duration_us = loaded.song->duration_us;
    loaded.routing.tracks = &loaded.song->tracks;
    loaded.routing.identity = loaded.song.get();
    return true;
}

// Aggressive (tier 2) on the file whose shared channels hold different GM families, and GM-family (tier 1) on the file
// whose shared channels hold two programs of one family: v1 split those source channels in both tiers and refused
// its own plans (DD-565). GM-family must give a valid plan wherever the families allow one (16 channels here; fewer cannot hold 16 families).
void test_shared_channels(int tier)
{
    const std::vector<uint8_t> bytes = shared_channel_song(tier == 1);
    LoadedSong loaded;
    if (!load_bytes(bytes, loaded)) return;
    for (int capacity : { 7, 3, 1, 16 }) {
        const std::string what = std::string(tier == 2 ? " (Aggressive, " : " (GM-family, ") + std::to_string(capacity) + " output channels)";
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        model.set_tier(tier);
        model.set_capacity(capacity);
        model.recompute_now();
        std::shared_ptr<routing::CompiledTrackRoute> route = routing::compile_route(loaded.routing, model.settings());
        check(route->lanes.size() == 20, "20 track/channel rows" + what);
        bool split = false;
        for (const std::string& error : route->errors) split = split || error.find("global state") != std::string::npos;
        check(!split, "no source channel is split over two destinations" + what);
        if (tier == 1 && capacity < 16) continue;   // GM-family cannot fit 16 families into fewer channels
        check(route->is_valid(), "the plan has no hard error" + what + (route->errors.empty() ? "" : ": " + route->errors[0]));
        check(model.lossy_confirmation_visible() && !model.apply_enabled(), "the confirmation box is shown and Apply waits for it" + what);
        model.set_lossy_confirmed(true);
        check(model.apply_enabled(), "ticking the box enables Apply" + what);
        int destination[16];
        for (int c = 0; c < 16; ++c) destination[c] = -1;
        bool together = true;
        for (const auto& assignment : route->assignments) {
            if (assignment->omitted || assignment->destination_channel < 0) continue;
            int& d = destination[assignment->profile->lane.source_channel];
            together = together && (d < 0 || d == assignment->destination_channel);
            d = assignment->destination_channel;
        }
        check(together, "every source channel has one destination" + what);
        if (route->is_valid()) {
            routing::TrackRoutedEventStore view(loaded.routing, route);
            check(view.count() == route->statistics.routed_output_event_count, "the routed view builds" + what);
        }
    }
}

// ---------------------------------------------------------------- plain words of the redesigned window

// Three tracks: Acoustic Grand Piano on channel 1, Bright Acoustic Piano on channel 2 (same GM family), drums on channel 10.
std::vector<uint8_t> small_song()
{
    auto be32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s)); };
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 3, 0x01, 0xE0 };
    const uint8_t channels[3] = { 0, 1, 9 };
    for (int t = 0; t < 3; ++t) {
        const uint8_t ch = channels[t];
        std::vector<uint8_t> track = { 0x00, static_cast<uint8_t>(0xC0 | ch), static_cast<uint8_t>(t == 1 ? 1 : 0) };
        for (int n = 0; n < 4 + t; ++n) {
            const uint8_t key = static_cast<uint8_t>(60 + n);
            track.insert(track.end(), { 0x00, static_cast<uint8_t>(0x90 | ch), key, 100, 0x83, 0x60, static_cast<uint8_t>(0x80 | ch), key, 0 });
        }
        track.insert(track.end(), { 0x00, 0xFF, 0x2F, 0x00 });
        file.insert(file.end(), { 'M', 'T', 'r', 'k' });
        be32(file, static_cast<uint32_t>(track.size()));
        file.insert(file.end(), track.begin(), track.end());
    }
    return file;
}

// PLAYERPAGES: two parts, one after the other, on one output channel; SECOND = the second part's instrument.
std::vector<uint8_t> turn_song(uint8_t second)
{
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0x01, 0xE0 };
    for (int t = 0; t < 2; ++t) {
        const uint8_t ch = static_cast<uint8_t>(t);
        std::vector<uint8_t> track;
        if (t == 1) track.insert(track.end(), { 0xBC, 0x00 });   // 7,680 ticks later, long after the first part's note
        else track.push_back(0x00);
        track.insert(track.end(), { static_cast<uint8_t>(0xC0 | ch), t == 1 ? second : static_cast<uint8_t>(0),
            0x00, static_cast<uint8_t>(0x90 | ch), 60, 100, 0x83, 0x60, static_cast<uint8_t>(0x80 | ch), 60, 0, 0x00, 0xFF, 0x2F, 0x00 });
        file.insert(file.end(), { 'M', 'T', 'r', 'k', 0, 0, 0, static_cast<uint8_t>(track.size()) });
        file.insert(file.end(), track.begin(), track.end());
    }
    return file;
}

void eq16(const std::string& what, const std::u16string& expected, const std::u16string& actual)
{
    check(expected == actual, what + ": expected \"" + esc(expected) + "\", got \"" + esc(actual) + "\"");
}

bool has_fix(const RoutingBanner& banner, RoutingFix fix)
{
    for (const RoutingFixButton& f : banner.fixes)
        if (f.fix == fix) return true;
    return false;
}

// The banner said "with the same instrument" also when parts with different instruments take turns on one channel.
void test_banner_of_shared_channel()
{
    for (int second : { 0, 25 }) {
        LoadedSong loaded;
        if (!load_bytes(turn_song(static_cast<uint8_t>(second)), loaded)) return;
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        model.set_capacity(1);
        model.recompute_now();
        const RoutingBanner banner = routing_banner(model, 0);
        check(banner.state == RoutingBannerState::FitsExact, "turns: both parts fit on one channel");
        eq16(second ? "turns: different instruments" : "turns: one instrument", second
            ? u"2 parts play on 1 channel. 2 parts share a channel; those with different instruments take turns. Nothing sounds different."
            : u"2 parts play on 1 channel. 2 parts share a channel with the same instrument. Nothing sounds different.", banner.text);
    }
}

void test_plain_words(const std::string& fixtureDir)
{
    eq16("words: choice 1", u"Keep every sound exact", RoutingWords::fit_choice(0));
    eq16("words: choice 2", u"Allow similar instruments", RoutingWords::fit_choice(1));
    eq16("words: choice 3", u"Fit at any cost", RoutingWords::fit_choice(2));
    eq16("words: question 2", u"When parts don't fit, what may change?", RoutingWords::fit_question());
    eq16("words: columns", u"Part|Instrument|Notes|Plays on|What happens", std::u16string(RoutingWords::column(0)) + u"|" +
        RoutingWords::column(1) + u"|" + RoutingWords::column(2) + u"|" + RoutingWords::column(3) + u"|" + RoutingWords::column(4));
    eq16("words: button", u"Turn routing off", RoutingWords::turn_off());
    eq16("words: details", u"Full plan details", RoutingWords::details_heading());
    eq16("words: plays on items", u"Automatic|Channel 16", RoutingWords::plays_on_item(0) + u"|" + RoutingWords::plays_on_item(16));

    const std::vector<uint8_t> bytes = small_song();
    LoadedSong loaded;
    if (!load_bytes(bytes, loaded)) return;

    // Calculating, then failed.
    {
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        RoutingBanner banner = routing_banner(model, 12);
        check(banner.state == RoutingBannerState::Calculating, "pending: Calculating banner");
        eq16("pending: headline", u"Working out the plan… 12 s.", banner.headline);
        eq16("pending: text", u"This song is large; it can take up to a minute. You can still change the choices above.", banner.text);
        eq16("pending: short wait", u"You can still change the choices above.", routing_banner(model, 2).text);
        eq16("pending: apply note", u"Waiting for the plan…", routing_apply_note(model));
        eq16("pending: intro without a count", u"Your output plays up to 16 instruments at once. Choose how the song's parts share the "
            u"channels. The song file is never changed.", routing_intro(model));
        check(routing_part_rows(model).empty() && routing_confirmation_text(model).empty(), "pending: no rows, no tick box");
        model.plan_failed(model.generation(), "There is not enough memory to calculate the routing plan.");
        banner = routing_banner(model, 0);
        check(banner.state == RoutingBannerState::Failed, "failed: Failed banner");
        eq16("failed: text", u"There is not enough memory to calculate the routing plan. The current routing stays as it is.", banner.text);
        eq16("failed: apply note", u"Fix the problem above first.", routing_apply_note(model));
    }

    // Everything fits; then one part set by hand.
    {
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), true);
        model.recompute_now();
        RoutingBanner banner = routing_banner(model, 0);
        check(banner.state == RoutingBannerState::FitsExact, "fits: green banner");
        eq16("fits: headline", u"Everything fits.", banner.headline);
        eq16("fits: text", u"3 parts play on 3 channels. Nothing sounds different.", banner.text);
        eq16("fits: intro", u"Your output plays up to 16 instruments at once. This song has 3 parts. Choose how they share the "
            u"channels. The song file is never changed.", routing_intro(model));
        eq16("fits: apply note", u"Nothing is lost: no confirmation needed.", routing_apply_note(model));
        eq16("channels: 16 + drums", u"16 channels in total: 15 for instruments and channel 10 for drums.", routing_channels_summary(model));
        std::vector<RoutingPartRow> rows = routing_part_rows(model);
        check(rows.size() == 3 && rows.size() == model.rows().size(), "fits: one plain row per model row");
        if (rows.size() == 3) {
            eq16("row 1 part", u"Track 1 · ch 1", rows[0].part);
            eq16("row 1 instrument", u"Acoustic Grand Piano", rows[0].instrument);
            eq16("row 1 notes", u"4", rows[0].notes);
            eq16("row 1 notes tip", u"4 notes, 9 MIDI events", rows[0].notes_tip);
            eq16("row 1 plays on", u"Automatic (channel 1)", rows[0].plays_on);
            eq16("row 1 what happens", u"Own channel", rows[0].what_happens);
            eq16("row 3 instrument", u"Drums", rows[2].instrument);
            eq16("row 3 plays on", u"Automatic (channel 10)", rows[2].plays_on);
        }
        std::array<int32_t, 4> counts = routing_filter_counts(rows);
        check(counts[0] == 3 && counts[1] == 0 && counts[2] == 0 && counts[3] == 0, "fits: filter counts 3/0/0/0");
        eq16("filter label", u"All (3)", routing_filter_label(RoutingFilter::All, counts[0]));
        eq16("filter label 2", u"Left out (0)", routing_filter_label(RoutingFilter::LeftOut, counts[2]));

        model.set_row_destination(0, 16);
        check(model.plan_pending(), "a row's Plays on choice asks for a new plan");
        model.recompute_now();
        rows = routing_part_rows(model);
        check(!rows.empty() && rows[0].plays_on_index == 16, "set by hand: drop-down index 16");
        if (!rows.empty()) {
            eq16("set by hand: plays on", u"Channel 16", rows[0].plays_on);
            eq16("set by hand: what happens", u"Set by you", rows[0].what_happens);
            check((rows[0].filters & kRoutingChanged) != 0, "set by hand: in Changed");
        }
        banner = routing_banner(model, 0);
        check(banner.state == RoutingBannerState::FitsChanged, "set by hand: yellow banner");
        eq16("set by hand: text", u"3 parts on 3 channels. 1 part is set by you.", banner.text);
        eq16("set by hand: tick box", u"I accept that 1 part is set by hand.", routing_confirmation_text(model));
        eq16("set by hand: no apply note while the tick box shows", u"", routing_apply_note(model));
        model.reset_manual_destinations();
        model.recompute_now();
        check(routing_banner(model, 0).state == RoutingBannerState::FitsExact, "reset hand-set parts: green again");
    }

    // Does not fit with one channel; the fix "Allow similar instruments" makes it fit.
    {
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        model.set_capacity(1);
        model.recompute_now();
        eq16("channels: 1 + drums", u"2 channels in total: 1 for instruments and channel 10 for drums.", routing_channels_summary(model));
        RoutingBanner banner = routing_banner(model, 0);
        check(banner.state == RoutingBannerState::CannotFit, "no fit: red banner");
        eq16("no fit: headline", u"This doesn't fit.", banner.headline);
        eq16("no fit: text", u"1 part has no channel with 'Keep every sound exact' and 1 channel.", banner.text);
        check(has_fix(banner, RoutingFix::AllowSimilar) && has_fix(banner, RoutingFix::FitAtAnyCost) && has_fix(banner, RoutingFix::ShowProblems),
            "no fit: fixes Allow similar instruments, Fit at any cost, Show the parts");
        eq16("no fit: apply note", u"Fix the problem above first.", routing_apply_note(model));
        std::vector<RoutingPartRow> rows = routing_part_rows(model);
        check(routing_filter_counts(rows)[3] == 1, "no fit: one problem row");
        for (const RoutingPartRow& row : rows)
            if (routing_row_matches(row, RoutingFilter::Problems)) {
                eq16("no fit: row", u"Not played: no free channel", row.what_happens);
                eq16("no fit: row plays on", u"Automatic (no channel)", row.plays_on);
            }
        RoutingFixButton show;
        show.fix = RoutingFix::ShowProblems;
        check(!apply_routing_fix(model, show), "Show the parts is the window's job");
        RoutingFixButton allow;
        allow.fix = RoutingFix::AllowSimilar;
        check(apply_routing_fix(model, allow) && model.tier_index() == 1 && model.plan_pending(), "Allow similar instruments: tier 1, new plan");
        model.recompute_now();
        banner = routing_banner(model, 0);
        check(banner.state == RoutingBannerState::FitsChanged, "similar: yellow banner");
        check(banner.text.find(u"3 parts on 2 channels. 1 part will play with a similar instrument (for example ") == 0,
            "similar: text: " + esc(banner.text));
        eq16("similar: tick box", u"I accept that 1 part plays with a similar instrument.", routing_confirmation_text(model));
        check(routing_filter_counts(routing_part_rows(model))[1] == 1, "similar: one changed row");
    }

    // The "for example" pair never names the same instrument twice (routing-lanes.mid: two kits, both "Drums").
    {
        LoadedSong lanes;
        check(load_fixture(fixtureDir + "\\routing-lanes.mid", lanes), "example: routing-lanes.mid loads");
        int sentences = 0;
        for (int tier = 1; tier <= 2; ++tier)
            for (int capacity = 1; capacity <= 15; ++capacity) {
                RoutingDialogModel model(lanes.routing, routing::TrackRoutingSettings(), false);
                model.set_capacity(capacity);
                model.set_tier(tier);
                model.recompute_now();
                const std::u16string text = routing_banner(model, 0).text;
                if (text.find(u"similar instrument") != std::u16string::npos) ++sentences;
                check(text.find(u"Drums plays as Drums") == std::u16string::npos, "example: names differ: " + esc(text));
            }
        check(sentences > 0, "example: the similar-instrument sentence was reached");
    }

    // Drums with channel 10 switched off; no channel for instruments.
    {
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        model.set_usable(9, false);
        model.recompute_now();
        RoutingBanner banner = routing_banner(model, 0);
        eq16("drums: text", u"Drum parts need channel 10, but it is switched off.", banner.text);
        check(has_fix(banner, RoutingFix::TurnChannel10On) && has_fix(banner, RoutingFix::UntickKeepDrums), "drums: fixes");
        eq16("channels: 10 off", u"15 channels in total, for instruments. Channel 10 is switched off.", routing_channels_summary(model));
        for (int c = 0; c < 16; ++c) model.set_usable(c, false);
        model.recompute_now();
        banner = routing_banner(model, 0);
        check(banner.text.find(u"No channel is free for instruments. Tick at least one channel under More choices.") == 0,
            "no channel: text: " + esc(banner.text));
        check(has_fix(banner, RoutingFix::OpenMoreChoices), "no channel: Open More choices");
        model.set_percussion(1);
        eq16("channels: no drums kept", u"0 channels in total, shared by instruments and drums.", routing_channels_summary(model));
    }

    // Each planner error in plain words (design section 5).
    {
        RoutingDialogModel model(loaded.routing, routing::TrackRoutingSettings(), false);
        model.set_capacity(7);
        model.recompute_now();
        eq16("error: unroutable", u"1 part has no channel with 'Keep every sound exact' and 7 channels.",
            routing_error_sentence("track 2, ch 1 cannot be routed within the selected capacity and tier.", model));
        eq16("error: no melodic", u"No channel is free for instruments. Tick at least one channel under More choices.",
            routing_error_sentence("No usable melodic destination channel is selected.", model));
        eq16("error: drums", u"Drum parts need channel 10, but it is switched off.",
            routing_error_sentence("track 3, ch 10 is percussion but destination channel 10 is unavailable.", model));
        eq16("error: manual unavailable", u"You set 1 part to a channel that is now switched off.",
            routing_error_sentence("track 2, ch 1 has an unavailable manual destination.", model));
        eq16("error: manual over", u"Your hand-set parts use more channels than allowed (0 of 7).",
            routing_error_sentence("Manual corrections use more melodic destinations than the selected capacity.", model));
        eq16("error: split", u"Parts on MIDI channel 4 would end up on different output channels, but that channel's settings "
            u"(volume, pedal, pitch bend) can only go to one.",
            routing_error_sentence("Source channel 4 has global state but its MIDI tracks use multiple destinations.", model));
        eq16("error: other", u"Something new.", routing_error_sentence("Something new.", model));
    }

    // Left out: the Aggressive tier on the 20-track file at one or a few channels leaves parts out.
    {
        const std::vector<uint8_t> big = shared_channel_song();
        LoadedSong shared;
        if (!load_bytes(big, shared)) return;
        bool foundLossy = false;
        for (int capacity = 1; capacity <= 4 && !foundLossy; ++capacity) {
            RoutingDialogModel model(shared.routing, routing::TrackRoutingSettings(), false);
            model.set_tier(2);
            model.set_capacity(capacity);
            model.recompute_now();
            RoutingBanner banner = routing_banner(model, 0);
            if (banner.state != RoutingBannerState::FitsLossy) continue;
            foundLossy = true;
            eq16("lossy: headline", u"Fits, but some notes are left out.", banner.headline);
            std::vector<RoutingPartRow> rows = routing_part_rows(model);
            const std::array<int32_t, 4> counts = routing_filter_counts(rows);
            int64_t notes = 0;
            for (const auto& a : model.compiled()->assignments)
                if (a->omitted) notes += a->profile->attack_count;
            const std::u16string parts = ascii16(std::to_string(counts[2])) + (counts[2] == 1 ? u" part (" : u" parts (");
            check(banner.text.find(parts + ascii16(std::to_string(notes)) + u" of 480 notes, ") == 0, "lossy: text: " + esc(banner.text));
            const std::u16string confirm = routing_confirmation_text(model);
            check(confirm.find(parts + ascii16(std::to_string(notes)) + u" notes) " + (counts[2] == 1 ? u"is" : u"are") + u" left out") !=
                std::u16string::npos && confirm.find(u"I accept that ") == 0 && confirm.back() == u'.', "lossy: tick box: " + esc(confirm));
            for (const RoutingPartRow& row : rows)
                if (routing_row_matches(row, RoutingFilter::LeftOut))
                    check(row.what_happens.find(u"Left out (") == 0 && row.plays_on == u"Automatic (left out)", "lossy: row: " + esc(row.what_happens));
        }
        check(foundLossy, "the Aggressive tier leaves parts out at 1-4 channels on the 20-track file");
    }
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--write-explained" && i + 1 < argc) g_writeExplainedPath = argv[++i];
        else positional.push_back(a);
    }
    std::string fixtures = positional.size() > 0 ? positional[0] : "v2/harness/fixtures";
    std::string tables = positional.size() > 1 ? positional[1] : "v2/harness/expected/routing-ui";
    std::string explainedFile = positional.size() > 2 ? positional[2] : "v2/harness/expected-v2-ui/routing-ui/explained-states.txt";
    if (g_writeExplainedPath.empty()) {
        std::ifstream in(explainedFile, std::ios::binary);
        std::string keyLine, valueLine;
        while (in && std::getline(in, keyLine) && std::getline(in, valueLine)) {
            if (!keyLine.empty() && keyLine.back() == '\r') keyLine.pop_back();
            if (!valueLine.empty() && valueLine.back() == '\r') valueLine.pop_back();
            g_explainedStates[keyLine] = valueLine;
        }
    }
    const char* names[] = { "routing-lanes", "routing-many-lanes", "routing-exact-merge", "models-notes", "index-chase-rich",
        "many-tracks-ties", "f0-all-message-types", "metadata-names", "empty-tracks", "routing-patches-4096", "routing-patches-4097" };
    test_patch_descriptions();
    test_plan_flow(fixtures);
    test_failure_flow(fixtures);
    test_generated_bounds(fixtures);
    test_shared_channels(2);
    test_shared_channels(1);
    test_plain_words(fixtures);
    test_banner_of_shared_channel();
    test_exact_settings();
    for (const char* name : names) run_table(fixtures, tables + "/" + name + ".txt", name);
    if (!g_writeExplainedPath.empty()) {
        std::ofstream out(g_writeExplainedPath, std::ios::binary);
        for (size_t i = 0; i < g_writtenExplained.size(); ++i) out << g_writtenExplained[i] << "\n";
        std::printf("wrote %zu explained states to %s\n", g_writtenExplained.size() / 2, g_writeExplainedPath.c_str());
    }
    else {
        for (std::map<std::string, std::string>::const_iterator it = g_explainedStates.begin(); it != g_explainedStates.end(); ++it)
            if (!g_explainedUsed[it->first]) check(false, "explained state no longer occurs: " + it->first);
    }
    std::printf("%s: %d checks, %d failures (%d sessions, %d dialog states compared with v1, %d of them explained by DD-044, DD-565 and DD-624)\n",
        g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures, g_sessions, g_states, g_explained);
    return g_failures == 0 ? 0 : 1;
}
