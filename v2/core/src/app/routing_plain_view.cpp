// The plain-words layer of the redesigned Track routing window (see routing_plain_view.h).
#include "midibn/app/routing_plain_view.h"

#include "midibn/format/net_format.h"

#include <algorithm>
#include <map>
#include <set>

namespace midibn {
namespace app {

namespace {

using routing::CompiledTrackRoute;
using routing::TrackRouteAssignment;
using routing::TrackRouteDestinationPreview;
using routing::TrackRouteLaneProfile;

// UTF-8 (culture separators, planner messages) to UTF-16.
std::u16string w(const std::string& utf8)
{
    std::u16string out;
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        uint32_t cp = c;
        size_t extra = 0;
        if (c >= 0xF0) { cp = c & 0x07u; extra = 3; }
        else if (c >= 0xE0) { cp = c & 0x0Fu; extra = 2; }
        else if (c >= 0xC0) { cp = c & 0x1Fu; extra = 1; }
        if ((c >= 0x80 && extra == 0) || (extra != 0 && i + extra >= utf8.size())) {
            out += static_cast<char16_t>(0xFFFD);
            ++i;
            continue;
        }
        for (size_t k = 1; k <= extra; ++k) cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3Fu);
        i += extra + 1;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out += static_cast<char16_t>(0xD800 + (cp >> 10));
            out += static_cast<char16_t>(0xDC00 + (cp & 0x3FF));
        }
        else out += static_cast<char16_t>(cp);
    }
    return out;
}

std::u16string num(int64_t value) { return w(std::to_string(value)); }

bool ends_with(const std::string& text, const std::string& tail)
{
    return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

// "and"-joined list: "A", "A and B", "A, B and C".
std::u16string join_and(const std::vector<std::u16string>& items)
{
    std::u16string text;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i != 0) text += i + 1 == items.size() ? u" and " : u", ";
        text += items[i];
    }
    return text;
}

const char kUnroutable[] = " cannot be routed within the selected capacity and tier.";
const char kNoMelodic[] = "No usable melodic destination channel is selected.";
const char kDrums[] = " is percussion but destination channel 10 is unavailable.";
const char kManualUnavailable[] = " has an unavailable manual destination.";
const char kManualOver[] = "Manual corrections use more melodic destinations than the selected capacity.";
const char kSplitHead[] = "Source channel ";
const char kSplitTail[] = " has global state but its MIDI tracks use multiple destinations.";

enum class ErrorKind { Unroutable, NoMelodic, Drums, ManualUnavailable, ManualOver, Split, Other };

ErrorKind classify(const std::string& error, int& splitChannel)
{
    splitChannel = -1;
    if (ends_with(error, kUnroutable)) return ErrorKind::Unroutable;
    if (error == kNoMelodic) return ErrorKind::NoMelodic;
    if (ends_with(error, kDrums)) return ErrorKind::Drums;
    if (ends_with(error, kManualUnavailable)) return ErrorKind::ManualUnavailable;
    if (error == kManualOver) return ErrorKind::ManualOver;
    if (error.compare(0, sizeof(kSplitHead) - 1, kSplitHead) == 0 && ends_with(error, kSplitTail)) {
        splitChannel = std::atoi(error.c_str() + sizeof(kSplitHead) - 1) - 1;
        return ErrorKind::Split;
    }
    return ErrorKind::Other;
}

// What happens to one part (design 3.5).
enum class PartKind { Own, SharesSame, SharesMixed, PlaysAs, Other, Manual, LeftOut, NoChannel };

struct PartFacts {
    const TrackRouteLaneProfile* profile = nullptr;
    const TrackRouteAssignment* assignment = nullptr;
    const TrackRouteDestinationPreview* destination = nullptr;
    PartKind kind = PartKind::NoChannel;
    bool problem = false;
};

struct PlanFacts {
    std::vector<PartFacts> parts;   // in compiled.lanes order (= the model's rows)
    int64_t total_notes = 0;
    int32_t shared = 0, similar = 0, other = 0, manual = 0, left_out = 0;
    int64_t left_out_notes = 0;
    bool shares_mixed = false;   // parts with different instruments take turns on one channel
};

PlanFacts plan_facts(const CompiledTrackRoute& compiled)
{
    std::map<routing::TrackLaneKey, const TrackRouteAssignment*> byLane;
    for (const auto& a : compiled.assignments) byLane[a->profile->lane] = a.get();
    std::map<int32_t, const TrackRouteDestinationPreview*> byDestination;
    for (const TrackRouteDestinationPreview& d : compiled.destinations) byDestination[d.destination_channel] = &d;
    std::set<int32_t> splitChannels;
    for (const std::string& error : compiled.errors) {
        int channel = -1;
        if (classify(error, channel) == ErrorKind::Split && channel >= 0) splitChannels.insert(channel);
    }
    PlanFacts facts;
    for (const auto& lanePtr : compiled.lanes) {
        PartFacts p;
        p.profile = lanePtr.get();
        facts.total_notes += p.profile->attack_count;
        auto found = byLane.find(p.profile->lane);
        p.assignment = found == byLane.end() ? nullptr : found->second;
        if (p.assignment != nullptr && !p.assignment->omitted) {
            auto d = byDestination.find(p.assignment->destination_channel);
            if (d != byDestination.end()) p.destination = d->second;
        }
        const TrackRouteAssignment* a = p.assignment;
        if (a == nullptr) p.kind = PartKind::NoChannel;
        else if (a->omitted) p.kind = PartKind::LeftOut;
        else if (a->manual) p.kind = PartKind::Manual;
        // An exact share keeps every part's own instrument (the channel switches between them), so it is never "Plays as".
        else if (a->tier != routing::TrackRoutingTier::ExactSafe)
            p.kind = p.destination != nullptr && p.profile->representative_patch != p.destination->representative_patch ? PartKind::PlaysAs : PartKind::Other;
        else if (p.destination != nullptr && p.destination->assignments.size() > 1) {
            bool mixed = false;
            for (const auto& other : p.destination->assignments)
                mixed = mixed || other->profile->representative_patch != p.destination->representative_patch;
            p.kind = mixed ? PartKind::SharesMixed : PartKind::SharesSame;
        }
        else p.kind = PartKind::Own;
        p.problem = a == nullptr || splitChannels.count(p.profile->lane.source_channel) != 0;
        if (p.destination != nullptr && p.destination->assignments.size() > 1) ++facts.shared;
        switch (p.kind) {
        case PartKind::PlaysAs: ++facts.similar; break;
        case PartKind::Other: ++facts.other; break;
        case PartKind::SharesMixed: facts.shares_mixed = true; break;
        case PartKind::Manual: ++facts.manual; break;
        case PartKind::LeftOut: ++facts.left_out; facts.left_out_notes += p.profile->attack_count; break;
        default: break;
        }
        facts.parts.push_back(p);
    }
    return facts;
}

std::u16string instrument_name(const TrackRouteLaneProfile& lane)
{
    if (lane.lane.source_channel == 9) return u"Drums";
    std::u16string name = gm_program_name(lane.representative_patch.program);
    return name.empty() ? std::u16string(u"No instrument set") : name;
}

std::u16string patch_name(const routing::MidiPatchIdentity& patch, int32_t destination)
{
    if (destination == 9) return u"Drums";
    std::u16string name = gm_program_name(patch.program);
    return name.empty() ? std::u16string(u"no instrument") : name;
}

// A channel setting (routing::TrackRouteSettingKey) in plain words, e.g. "volume", "sustain pedal", "pitch bend".
std::u16string setting_name(int32_t key)
{
    using namespace routing;
    if (key == kTrackRoutePitchBend) return u"pitch bend";
    if (key == kTrackRouteChannelPressure || (key >= kTrackRoutePolyPressure && key < kTrackRoutePolyPressure + 128)) return u"key pressure";
    if (key == kTrackRouteParameterSelect) return u"pitch range or tuning";
    if (key >= kTrackRouteParameter) {
        int32_t rel = (key - kTrackRouteParameter) % (4 * 16384);
        const int kind = rel / 16384, msb = (rel % 16384) / 128, lsb = rel % 128;
        if (kind == 1 && msb == 0 && lsb == 0) return u"pitch bend range";
        if (kind == 1 && msb == 0 && (lsb == 1 || lsb == 2)) return u"tuning";
        return u"sound settings";
    }
    switch (key) {
    case 1: return u"vibrato";
    case 5: case 65: case 84: return u"glide";
    case 7: return u"volume";
    case 8: case 10: return u"left-right position";
    case 11: return u"expression (volume)";
    case 64: return u"sustain pedal";
    case 66: return u"sostenuto pedal";
    case 67: return u"soft pedal";
    case 68: case 69: return u"hold pedal";
    case 71: case 74: return u"brightness";
    case 72: case 73: return u"attack or release time";
    case 91: return u"reverb";
    case 93: return u"chorus";
    case 124: case 126: return u"one-note-at-a-time mode";
    default: return u"sound settings";
    }
}

// "the part on channel 4" / "the parts on channels 1, 2 and 5" / "... 1 to 3 and 5 to 16" (output channels, as in the Plays on column).
std::u16string on_channels(const std::vector<int32_t>& destinations)
{
    std::vector<std::u16string> names;
    for (size_t i = 0; i < destinations.size(); ++i) {
        size_t last = i;
        while (last + 1 < destinations.size() && destinations[last + 1] == destinations[last] + 1) ++last;
        const bool run = last >= i + 2;   // three or more in a row (LINTIPS: sixteen numbers one by one were hard to read)
        names.push_back(run ? num(destinations[i] + 1) + u" to " + num(destinations[last] + 1) : num(destinations[i] + 1));
        if (run) i = last;
    }
    return (destinations.size() == 1 ? u"the part on channel " : u"the parts on channels ") + join_and(names);
}

// Why a part that is not played could not share a channel without changing what is heard (user
// "it'd be nice to know what exact sound I'd be losing"); empty when the planner recorded no reason.
std::u16string refusal_sentence(const CompiledTrackRoute& compiled, const routing::TrackLaneKey& lane)
{
    auto found = compiled.share_refusals.find(lane);
    if (found == compiled.share_refusals.end() || found->second.empty()) return std::u16string();
    std::vector<int32_t> instrument, sameNotes, cuts;
    std::vector<std::pair<std::u16string, std::vector<int32_t>>> settings;   // in first-seen order
    for (const routing::TrackRouteShareRefusal& r : found->second) {
        if (r.reason == routing::TrackRouteShareReason::Instrument) instrument.push_back(r.destination_channel);
        else if (r.reason == routing::TrackRouteShareReason::SameNotes) sameNotes.push_back(r.destination_channel);
        else if (r.setting_key == routing::kTrackRouteCutsNotes) cuts.push_back(r.destination_channel);
        else {
            const std::u16string name = setting_name(r.setting_key);
            size_t k = 0;
            while (k < settings.size() && settings[k].first != name) ++k;
            if (k == settings.size()) settings.push_back(std::make_pair(name, std::vector<int32_t>()));
            settings[k].second.push_back(r.destination_channel);
        }
    }
    std::vector<std::u16string> parts;
    if (!instrument.empty()) parts.push_back(u"it needs a different instrument from " + on_channels(instrument));
    for (const auto& s : settings) parts.push_back(u"its " + s.first + u" differs from " + on_channels(s.second));
    if (!cuts.empty()) parts.push_back(u"one would cut off the other's notes with " + on_channels(cuts));
    if (!sameNotes.empty()) parts.push_back(u"it plays the same notes at the same time as " + on_channels(sameNotes));
    std::u16string text = u"Sharing a channel would change what you hear: ";
    for (size_t i = 0; i < parts.size(); ++i) text += (i == 0 ? u"" : u"; ") + parts[i];
    return text + u".";
}

// The planner's warnings for a part that shares a channel, in plain words (empty when there are none).
std::u16string warning_sentence(const TrackRouteAssignment& a)
{
    std::vector<std::u16string> parts;
    if (a.state_conflict) parts.push_back(u"its " + setting_name(a.state_conflict_key) + u" differs from another part on this channel");
    if (a.same_key_overlap) parts.push_back(u"it plays the same notes at the same time as another part on this channel");
    const bool exact = !a.manual && !a.omitted && a.tier == routing::TrackRoutingTier::ExactSafe;
    if (a.retimbred && !exact) parts.push_back(u"it plays with another part's instrument");
    else if (a.time_handoff || a.retimbred) parts.push_back(u"the instrument switches between parts on this channel");
    if (a.percussion_exception) parts.push_back(a.profile && a.profile->lane.source_channel == 9
        ? u"drums play on an instrument channel" : u"it plays on the drum channel");
    for (const std::string& warning : a.warnings) {
        if (warning.compare(0, 8, "Omitted ") == 0) parts.push_back(u"its notes are left out");
        if (warning.compare(0, 10, "GM-family ") == 0) parts.push_back(u"its sound bank is not a standard one, so the similar instrument is a guess");
    }
    if (parts.empty()) return std::u16string();
    std::u16string text = u"May sound different: ";
    if (a.omitted || a.manual || (exact && parts.size() == 1 && (a.time_handoff || a.retimbred))) text = u"";
    for (size_t i = 0; i < parts.size(); ++i) text += (i == 0 ? u"" : u"; ") + parts[i];
    if (!text.empty() && text[0] >= u'a' && text[0] <= u'z') text[0] = static_cast<char16_t>(text[0] - 32);
    return text + u".";
}

class Words {
public:
    explicit Words(const RoutingDialogModel& model) : model_(model) {}
    std::u16string n0(int64_t v) const { return w(format::format_n0(v, model_.culture())); }
    // "1 part" / "214 parts"
    std::u16string count(int64_t v, const char16_t* one, const char16_t* many) const
    {
        return n0(v) + u" " + (v == 1 ? one : many);
    }
    std::u16string parts(int64_t v) const { return count(v, u"part", u"parts"); }
    std::u16string channels(int64_t v) const { return count(v, u"channel", u"channels"); }
    std::u16string notes(int64_t v) const { return count(v, u"note", u"notes"); }
    // "1 part plays" / "3 parts play"
    std::u16string verb(int64_t v, const char16_t* one, const char16_t* many) const { return parts(v) + u" " + (v == 1 ? one : many); }

private:
    const RoutingDialogModel& model_;
};

int32_t manual_channel_count(const RoutingDialogModel& model)
{
    const routing::TrackRoutingSettings& s = model.settings();
    std::set<int32_t> manual;
    const CompiledTrackRoute* compiled = model.compiled();
    if (compiled == nullptr) return 0;
    for (const auto& lane : compiled->lanes) {
        auto found = s.manual_destinations.find(lane->lane);
        if (found == s.manual_destinations.end()) continue;
        int32_t d = found->second;
        if (d < 0 || d > 15 || !s.usable_destination_channels[static_cast<size_t>(d)]) continue;
        if (s.percussion_policy == routing::PercussionRoutingPolicy::ReserveChannel10 && d == 9 && lane->lane.source_channel == 9) continue;
        manual.insert(d);
    }
    return static_cast<int32_t>(manual.size());
}

void add_fix(std::vector<RoutingFixButton>& fixes, RoutingFix fix, const std::u16string& label, int32_t value = 0)
{
    for (const RoutingFixButton& f : fixes)
        if (f.fix == fix && f.value == value) return;
    RoutingFixButton button;
    button.fix = fix;
    button.value = value;
    button.label = label;
    fixes.push_back(button);
}

std::u16string quoted_choice(int tier) { return std::u16string(u"'") + RoutingWords::fit_choice(tier) + u"'"; }

// The red banner's sentences and fixes for a plan with errors (design section 5).
void explain_errors(const RoutingDialogModel& model, const std::vector<std::string>& errors, std::u16string& text,
    std::vector<RoutingFixButton>& fixes)
{
    const Words words(model);
    const int tier = model.tier_index();
    int unroutable = 0, manualUnavailable = 0;
    bool noMelodic = false, drums = false, manualOver = false;
    std::vector<int> split;
    std::vector<std::u16string> other;
    // A drum part without channel 10 and a part set to a switched-off channel are also reported as "cannot be routed";
    // they are explained once, by their own sentence.
    std::set<std::string> explainedLanes;
    for (const std::string& error : errors) {
        if (ends_with(error, kDrums)) explainedLanes.insert(error.substr(0, error.size() - (sizeof(kDrums) - 1)));
        if (ends_with(error, kManualUnavailable)) explainedLanes.insert(error.substr(0, error.size() - (sizeof(kManualUnavailable) - 1)));
    }
    for (const std::string& error : errors) {
        int channel = -1;
        switch (classify(error, channel)) {
        case ErrorKind::Unroutable:
            if (explainedLanes.count(error.substr(0, error.size() - (sizeof(kUnroutable) - 1))) == 0) ++unroutable;
            break;
        case ErrorKind::NoMelodic: noMelodic = true; break;
        case ErrorKind::Drums: drums = true; break;
        case ErrorKind::ManualUnavailable: ++manualUnavailable; break;
        case ErrorKind::ManualOver: manualOver = true; break;
        case ErrorKind::Split: if (std::find(split.begin(), split.end(), channel) == split.end()) split.push_back(channel); break;
        case ErrorKind::Other: other.push_back(w(error)); break;
        }
    }
    std::vector<std::u16string> sentences;
    if (noMelodic) {
        sentences.push_back(u"No channel is free for instruments. Tick at least one channel under More choices.");
        add_fix(fixes, RoutingFix::OpenMoreChoices, u"Open More choices");
    }
    if (drums) {
        sentences.push_back(u"Drum parts need channel 10, but it is switched off.");
        add_fix(fixes, RoutingFix::TurnChannel10On, u"Turn channel 10 on");
        add_fix(fixes, RoutingFix::UntickKeepDrums, u"Don't keep channel 10 for drums");
    }
    if (manualUnavailable > 0) {
        sentences.push_back(u"You set " + words.parts(manualUnavailable) + u" to a channel that is now switched off.");
        add_fix(fixes, RoutingFix::ShowProblems, u"Show those parts");
        add_fix(fixes, RoutingFix::ResetManual, u"Reset them to Automatic");
    }
    if (manualOver) {
        const int32_t used = manual_channel_count(model);
        sentences.push_back(u"Your hand-set parts use more channels than allowed (" + words.n0(used) + u" of " +
            words.n0(model.capacity()) + u").");
        if (used >= 1 && used <= 16) add_fix(fixes, RoutingFix::UseChannels, u"Use " + words.channels(used), used);
        add_fix(fixes, RoutingFix::ResetManual, u"Reset hand-set parts");
    }
    if (unroutable > 0) {
        sentences.push_back(words.verb(unroutable, u"has", u"have") + u" no channel with " + quoted_choice(tier) + u" and " +
            words.channels(model.capacity()) + u".");
        if (tier < 1) add_fix(fixes, RoutingFix::AllowSimilar, RoutingWords::fit_choice(1));
        if (tier < 2) add_fix(fixes, RoutingFix::FitAtAnyCost, RoutingWords::fit_choice(2));
        add_fix(fixes, RoutingFix::ShowProblems, u"Show the parts");
    }
    if (!split.empty()) {
        std::sort(split.begin(), split.end());
        std::vector<std::u16string> names;
        for (int c : split) names.push_back(num(c + 1));
        if (split.size() == 1)
            sentences.push_back(u"Parts on MIDI channel " + names[0] + u" would end up on different output channels, but that "
                u"channel's settings (volume, pedal, pitch bend) can only go to one.");
        else
            sentences.push_back(u"Parts on MIDI channels " + join_and(names) + u" would each end up on different output "
                u"channels, but a channel's settings (volume, pedal, pitch bend) can only go to one.");
        if (tier < 1) add_fix(fixes, RoutingFix::AllowSimilar, RoutingWords::fit_choice(1));
        if (tier < 2) add_fix(fixes, RoutingFix::FitAtAnyCost, RoutingWords::fit_choice(2));
        if (!model.settings().manual_destinations.empty()) add_fix(fixes, RoutingFix::ResetManual, u"Reset hand-set parts");
        add_fix(fixes, RoutingFix::ShowProblems, u"Show those parts");
    }
    for (const std::u16string& o : other) sentences.push_back(o);
    for (size_t i = 0; i < sentences.size(); ++i) {
        if (i != 0) text += u" ";
        text += sentences[i];
    }
}

// The "for example" pair of the first "plays as" part whose two names differ. Two kits or banks can share one name, and
// "Drums plays as Drums" explains nothing; empty when no part has a differing pair.
std::u16string example_pair(const PlanFacts& facts)
{
    for (const PartFacts& p : facts.parts) {
        if (p.kind != PartKind::PlaysAs) continue;
        const std::u16string from = instrument_name(*p.profile);
        const std::u16string to = patch_name(p.destination->representative_patch, p.destination->destination_channel);
        if (from == to || (from == u"No instrument set" && to == u"no instrument")) continue;
        return from + u" plays as " + to;
    }
    return std::u16string();
}

std::u16string similar_sentence(const Words& words, const PlanFacts& facts, bool withExample)
{
    std::u16string s = words.verb(facts.similar, u"will play", u"will play") + u" with a similar instrument";
    const std::u16string example = withExample ? example_pair(facts) : std::u16string();
    if (!example.empty()) s += u" (for example " + example + u")";
    return s + u".";
}

void change_sentences(const Words& words, const PlanFacts& facts, bool withExample, std::u16string& text)
{
    if (facts.similar > 0) text += u" " + similar_sentence(words, facts, withExample);
    if (facts.manual > 0) text += u" " + words.verb(facts.manual, u"is", u"are") + u" set by you.";
    if (facts.other > 0) text += u" " + words.verb(facts.other, u"shares", u"share") + u" a channel and may sound slightly different.";
}

std::u16string percent(const RoutingDialogModel& model, int64_t part, int64_t total)
{
    if (total <= 0) return u"0 %";
    const double value = 100.0 * static_cast<double>(part) / static_cast<double>(total);
    if (value > 0 && value < 0.005) return u"less than " + w(format::format_n(0.01, 2, model.culture())) + u" %";
    return w(format::format_n(value, 2, model.culture())) + u" %";
}

} // namespace

// ---------------------------------------------------------------- words

const char16_t* RoutingWords::channels_question() { return u"How many channels can your output use?"; }
const char16_t* RoutingWords::channels_label() { return u"Channels for instruments:"; }
const char16_t* RoutingWords::keep_drums() { return u"Keep channel 10 for drums"; }
const char16_t* RoutingWords::more_choices() { return u"More choices"; }
const char16_t* RoutingWords::usable_label() { return u"Channels it may use"; }
const char16_t* RoutingWords::fit_question() { return u"When parts don't fit, what may change?"; }

const char16_t* RoutingWords::fit_choice(int index)
{
    static const char16_t* const items[3] = { u"Keep every sound exact", u"Allow similar instruments", u"Fit at any cost" };
    return index >= 0 && index < 3 ? items[index] : u"";
}

const char16_t* RoutingWords::fit_explanation(int index)
{
    // (project decision of 12-17: put "Large songs may not fit." and "You confirm before applying." on a second line
    // rather than letting the window width break the line at an unnatural point)
    static const char16_t* const items[3] = {
        u"Parts share a channel only where nothing sounds different.\nLarge songs may not fit.",
        u"Parts with a similar instrument may share a channel and play with its sound.\nYou confirm before applying.",
        u"Balances the whole song; small parts may be left out.\nYou confirm before applying." };
    return index >= 0 && index < 3 ? items[index] : u"";
}

const char16_t* RoutingWords::parts_heading() { return u"Parts of the song"; }

const char16_t* RoutingWords::column(int index)
{
    static const char16_t* const items[5] = { u"Part", u"Instrument", u"Notes", u"Plays on", u"What happens" };
    return index >= 0 && index < 5 ? items[index] : u"";
}

const char16_t* RoutingWords::filter_name(int index)
{
    static const char16_t* const items[4] = { u"All", u"Changed", u"Left out", u"Problems" };
    return index >= 0 && index < 4 ? items[index] : u"";
}

const char16_t* RoutingWords::details_heading() { return u"Full plan details"; }
const char16_t* RoutingWords::apply() { return u"Apply"; }
const char16_t* RoutingWords::cancel() { return u"Cancel"; }
const char16_t* RoutingWords::turn_off() { return u"Turn routing off"; }
const char16_t* RoutingWords::turn_off_disabled_tip() { return u"Track routing is not in use now, so there is nothing to turn off."; }

std::u16string RoutingWords::plays_on_item(int comboIndex)
{
    if (comboIndex <= 0) return u"Automatic";
    return u"Channel " + num(comboIndex);
}

// ---------------------------------------------------------------- intro and channels

std::u16string routing_intro(const RoutingDialogModel& model)
{
    std::u16string text = u"Your output plays up to 16 instruments at once. ";
    const CompiledTrackRoute* compiled = model.compiled();
    if (compiled != nullptr) {
        const Words words(model);
        const int64_t n = static_cast<int64_t>(compiled->lanes.size());
        text += u"This song has " + words.parts(n) + u". ";
        text += n == 1 ? u"Choose how it uses the channels. " : u"Choose how they share the channels. ";
    }
    else text += u"Choose how the song's parts share the channels. ";
    return text + u"The song file is never changed.";
}

std::u16string routing_channels_summary(const RoutingDialogModel& model)
{
    const Words words(model);
    const bool keepDrums = model.percussion_index() == 0;
    const std::array<bool, 16>& usable = model.usable();
    int32_t free = 0;
    for (int c = 0; c < 16; ++c)
        if (usable[static_cast<size_t>(c)] && !(keepDrums && c == 9)) ++free;
    const int32_t instruments = std::min(free, static_cast<int32_t>(model.capacity()));
    if (!keepDrums)
        return words.channels(instruments) + u" in total, shared by instruments and drums.";
    if (!usable[9]) return words.channels(instruments) + u" in total, for instruments. Channel 10 is switched off.";
    return words.channels(instruments + 1) + u" in total: " + words.n0(instruments) + u" for instruments and channel 10 for drums.";
}

// ---------------------------------------------------------------- banner

RoutingBanner routing_banner(const RoutingDialogModel& model, int64_t elapsedSeconds)
{
    RoutingBanner banner;
    const Words words(model);
    if (model.plan_pending()) {
        banner.state = RoutingBannerState::Calculating;
        banner.headline = u"Working out the plan… " + num(elapsedSeconds < 0 ? 0 : elapsedSeconds) + u" s.";
        banner.text = elapsedSeconds >= 5 ? u"This song is large; it can take up to a minute. You can still change the choices above."
                                          : u"You can still change the choices above.";
        return banner;
    }
    if (model.plan_has_failed() || model.compiled() == nullptr) {
        banner.state = RoutingBannerState::Failed;
        banner.headline = u"The plan could not be worked out.";
        banner.text = model.failure_message();
        if (!banner.text.empty()) banner.text += u" ";
        banner.text += u"The current routing stays as it is.";
        return banner;
    }
    const CompiledTrackRoute& compiled = *model.compiled();
    if (!compiled.is_valid()) {
        banner.state = RoutingBannerState::CannotFit;
        banner.headline = u"This doesn't fit.";
        explain_errors(model, compiled.errors, banner.text, banner.fixes);
        return banner;
    }
    const PlanFacts facts = plan_facts(compiled);
    const int64_t parts = static_cast<int64_t>(compiled.lanes.size());
    const int64_t destinations = compiled.statistics.destination_count;
    if (facts.left_out > 0) {
        banner.state = RoutingBannerState::FitsLossy;
        banner.headline = u"Fits, but some notes are left out.";
        banner.text = words.parts(facts.left_out) + u" (" + words.n0(compiled.statistics.omitted_note_start_count) + u" of " +
            words.notes(facts.total_notes) + u", " + percent(model, compiled.statistics.omitted_note_start_count, facts.total_notes) +
            u") will not play.";
        change_sentences(words, facts, false, banner.text);
    }
    else if (compiled.requires_explicit_apply) {
        banner.state = RoutingBannerState::FitsChanged;
        banner.headline = u"Fits, with changes.";
        banner.text = words.parts(parts) + u" on " + words.channels(destinations) + u".";
        change_sentences(words, facts, true, banner.text);
    }
    else {
        banner.state = RoutingBannerState::FitsExact;
        banner.headline = u"Everything fits.";
        banner.text = words.verb(parts, u"plays", u"play") + u" on " + words.channels(destinations) + u".";
        if (facts.shared > 0) banner.text += u" " + words.verb(facts.shared, u"shares", u"share") + (facts.shares_mixed ? u" a channel; those with different instruments take turns." : u" a channel with the same instrument.");
        banner.text += u" Nothing sounds different.";
    }
    return banner;
}

bool apply_routing_fix(RoutingDialogModel& model, const RoutingFixButton& fix)
{
    switch (fix.fix) {
    case RoutingFix::AllowSimilar: model.set_tier(1); return true;
    case RoutingFix::FitAtAnyCost: model.set_tier(2); return true;
    case RoutingFix::TurnChannel10On: model.set_usable(9, true); return true;
    case RoutingFix::UntickKeepDrums: model.set_percussion(1); return true;
    case RoutingFix::ResetManual: model.reset_manual_destinations(); return true;
    case RoutingFix::UseChannels: model.set_capacity(fix.value); return true;
    case RoutingFix::OpenMoreChoices:
    case RoutingFix::ShowProblems: return false;
    }
    return false;
}

std::u16string routing_error_sentence(const std::string& plannerError, const RoutingDialogModel& model)
{
    std::u16string text;
    std::vector<RoutingFixButton> fixes;
    explain_errors(model, std::vector<std::string>(1, plannerError), text, fixes);
    return text;
}

// ---------------------------------------------------------------- parts list

std::u16string routing_instrument_tip(const routing::MidiPatchIdentity& patch)
{
    if (patch.program < 0 || patch.program >= 128) return u"The song does not choose an instrument for this part.";
    const std::u16string name = u"Program " + num(patch.program + 1) + u" — " + gm_program_name(patch.program);
    if (patch.is_general_midi_bank()) return name + u" (General MIDI).";
    if (patch.bank_msb < 0 && patch.bank_lsb < 0) return name + u". This is the standard name; the song does not say which sound bank to use.";
    std::u16string bank = num(patch.bank_msb < 0 ? patch.bank_lsb : patch.bank_msb);
    if (patch.bank_msb >= 0 && patch.bank_lsb >= 0) bank += u"/" + num(patch.bank_lsb);
    return name + u". This is the standard name; sound bank " + bank + u" may have a different sound here.";
}

std::vector<RoutingPartRow> routing_part_rows(const RoutingDialogModel& model)
{
    std::vector<RoutingPartRow> rows;
    const CompiledTrackRoute* compiled = model.compiled();
    if (compiled == nullptr || model.plan_has_failed()) return rows;
    const Words words(model);
    const PlanFacts facts = plan_facts(*compiled);
    const std::vector<RoutingDialogRow>& modelRows = model.rows();
    rows.reserve(facts.parts.size());
    for (size_t i = 0; i < facts.parts.size(); ++i) {
        const PartFacts& p = facts.parts[i];
        const TrackRouteLaneProfile& lane = *p.profile;
        RoutingPartRow row;
        row.lane = lane.lane;
        row.part = lane.display_name() + u" · ch " + num(lane.lane.source_channel + 1);
        row.instrument = instrument_name(lane);
        row.instrument_tip = routing_instrument_tip(lane.representative_patch);
        row.notes = words.n0(lane.attack_count);
        row.notes_tip = words.notes(lane.attack_count) + u", " + words.n0(lane.event_count) +
            (lane.event_count == 1 ? u" MIDI event" : u" MIDI events");
        row.plays_on_index = routing::route_correction_index(model.settings(), lane.lane);
        const int32_t destination = p.destination != nullptr ? p.destination->destination_channel : -1;
        const std::u16string channel = num(destination + 1);
        if (row.plays_on_index > 0) row.plays_on = RoutingWords::plays_on_item(row.plays_on_index);
        else if (row.plays_on_index < 0) row.plays_on = u"Channel that is not available";
        else if (p.kind == PartKind::LeftOut) row.plays_on = u"Automatic (left out)";
        else if (destination < 0) row.plays_on = u"Automatic (no channel)";
        else row.plays_on = u"Automatic (channel " + channel + u")";
        switch (p.kind) {
        case PartKind::Own: row.what_happens = u"Own channel"; break;
        case PartKind::SharesSame: row.what_happens = u"Shares channel " + channel + u" (same instrument)"; break;
        case PartKind::SharesMixed: row.what_happens = u"Shares channel " + channel; break;
        case PartKind::PlaysAs: row.what_happens = u"Plays as " + patch_name(p.destination->representative_patch, destination); break;
        case PartKind::Other: row.what_happens = u"Shares channel " + channel + u" (may sound slightly different)"; break;
        case PartKind::Manual: row.what_happens = u"Set by you"; break;
        case PartKind::LeftOut: row.what_happens = u"Left out (" + words.notes(lane.attack_count) + u")"; break;
        case PartKind::NoChannel: row.what_happens = u"Not played: no free channel"; break;
        }
        const std::u16string refused = refusal_sentence(*compiled, lane.lane);
        if (!refused.empty()) row.what_happens_tip = refused;
        else if (p.assignment != nullptr) row.what_happens_tip = warning_sentence(*p.assignment);
        else {
            const std::string prefix = lane.lane.to_string() + " ";
            for (const std::string& error : compiled->errors)
                if (error.compare(0, prefix.size(), prefix) == 0) { row.what_happens_tip = routing_error_sentence(error, model); break; }
        }
        if (p.problem && p.kind != PartKind::NoChannel) {
            int unused = -1;
            for (const std::string& error : compiled->errors)
                if (classify(error, unused) == ErrorKind::Split && unused == lane.lane.source_channel) {
                    if (!row.what_happens_tip.empty()) row.what_happens_tip += u" ";
                    row.what_happens_tip += routing_error_sentence(error, model);
                    break;
                }
        }
        row.style = i < modelRows.size() ? modelRows[i].row.style : routing::RouteRowStyle::Normal;
        if (p.kind == PartKind::PlaysAs || p.kind == PartKind::Other || p.kind == PartKind::Manual) row.filters |= kRoutingChanged;
        if (p.kind == PartKind::LeftOut) row.filters |= kRoutingLeftOut;
        if (p.problem) row.filters |= kRoutingProblem;
        rows.push_back(row);
    }
    return rows;
}

bool routing_row_matches(const RoutingPartRow& row, RoutingFilter filter)
{
    switch (filter) {
    case RoutingFilter::All: return true;
    case RoutingFilter::Changed: return (row.filters & kRoutingChanged) != 0;
    case RoutingFilter::LeftOut: return (row.filters & kRoutingLeftOut) != 0;
    case RoutingFilter::Problems: return (row.filters & kRoutingProblem) != 0;
    }
    return false;
}

std::array<int32_t, 4> routing_filter_counts(const std::vector<RoutingPartRow>& rows)
{
    std::array<int32_t, 4> counts = { 0, 0, 0, 0 };
    for (const RoutingPartRow& row : rows)
        for (int f = 0; f < 4; ++f)
            if (routing_row_matches(row, static_cast<RoutingFilter>(f))) ++counts[static_cast<size_t>(f)];
    return counts;
}

std::u16string routing_filter_label(RoutingFilter filter, int32_t count)
{
    return std::u16string(RoutingWords::filter_name(static_cast<int>(filter))) + u" (" + num(count) + u")";
}

// ---------------------------------------------------------------- confirm and apply

std::u16string routing_confirmation_text(const RoutingDialogModel& model)
{
    if (!model.lossy_confirmation_visible() || model.compiled() == nullptr) return std::u16string();
    const Words words(model);
    const PlanFacts facts = plan_facts(*model.compiled());
    std::vector<std::u16string> clauses;
    if (facts.similar > 0) clauses.push_back(words.verb(facts.similar, u"plays", u"play") + u" with a similar instrument");
    if (facts.left_out > 0)
        clauses.push_back(words.parts(facts.left_out) + u" (" + words.notes(facts.left_out_notes) + u") " +
            (facts.left_out == 1 ? u"is" : u"are") + u" left out");
    if (facts.manual > 0) clauses.push_back(words.verb(facts.manual, u"is", u"are") + u" set by hand");
    if (facts.other > 0) clauses.push_back(words.verb(facts.other, u"shares", u"share") + u" a channel and may sound slightly different");
    if (clauses.empty()) return u"I accept the changes described above.";
    return u"I accept that " + join_and(clauses) + u".";
}

std::u16string routing_apply_note(const RoutingDialogModel& model)
{
    if (model.lossy_confirmation_visible()) return std::u16string();
    if (model.plan_pending()) return u"Waiting for the plan…";
    if (model.plan_has_failed() || model.compiled() == nullptr || !model.compiled()->is_valid()) return u"Fix the problem above first.";
    return u"Nothing is lost: no confirmation needed.";
}

} // namespace app
} // namespace midibn
