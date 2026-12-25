// (project decision of 12-13 item 1): the four synth figures the players' Statistics group shows under the
// playback rows (a 1-pixel black line, then 2 rows x 2 columns, no heading). The same kind as the Android player's SYNTH STATISTICS
// (SynthBrief.java: Render time, Voices, Queue fill, Late messages), from the same live figures the synth window shows. Header only,
// portable (plain numbers in, text out), so the Windows and GTK players share one rule. Order: row 1 = Render time, Voices;
// row 2 = Queue fill, Lateness (for FM Late messages).
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "midibn/app/ui_words.h"

namespace midibn {
namespace app {

struct SynthBriefInput {
    bool open = false;                  // the synth is running
    double render_now_percent = 0;      // Render time now: share of the buffer (the synth window's figure)
    double render_worst_percent = 0;    // the worst buffer since the start or the last reset (red at 100 % or more, as the window)
    uint64_t voices = 0, voice_limit = 0;
    uint64_t event_fill = 0, event_size = 0;   // the event buffer in front of the synth
    double queue_fill_percent = 0;      // the synth's own queue
    bool timed_events = false;
    double late_max_ms = 0, late_now_ms = 0;   // the worst since the start or the last reset, and how late the sound is now
};

struct SynthBrief {
    static const int kCount = 4;
    bool shown = false;                 // false: no built-in synth is the output; the group has no synth rows
    std::string caption[kCount], value[kCount];
    bool problem[kCount] = { false, false, false, false };
    bool operator==(const SynthBrief& o) const
    {
        if (shown != o.shown) return false;
        for (int i = 0; i < kCount; ++i)
            if (caption[i] != o.caption[i] || value[i] != o.value[i] || problem[i] != o.problem[i]) return false;
        return true;
    }
};

inline std::string synth_brief_count(uint64_t v)   // 12,345
{
    std::string s = std::to_string(v), out;
    for (size_t i = 0; i < s.size(); ++i) { if (i && (s.size() - i) % 3 == 0) out += ','; out += s[i]; }
    return out;
}

// the present lateness in the place of the count of late messages: "0 ms", or "3.1 ms (worst 45.0 ms)".
inline void set_brief_lateness(SynthBrief& b, double now_ms, double worst_ms)
{
    b.caption[3] = ui_word(UiWord::Lateness);
    if (worst_ms < now_ms) worst_ms = now_ms;   // just after a reset the present figure still remembers the last half second
    char t[96];
    if (now_ms <= 0 && worst_ms <= 0) std::snprintf(t, sizeof t, "0 ms");
    else std::snprintf(t, sizeof t, now_ms > 0 ? "%.1f ms (worst %.1f ms)" : "%.0f ms (worst %.1f ms)", now_ms, worst_ms);
    b.value[3] = t;
    b.problem[3] = now_ms > 0;
}

inline SynthBrief make_synth_brief(const SynthBriefInput& in)
{
    SynthBrief b;
    b.shown = true;
    b.caption[0] = ui_word(UiWord::RenderTime);
    b.caption[1] = ui_word(UiWord::Voices);
    b.caption[2] = ui_word(UiWord::QueueFill);
    b.caption[3] = ui_word(UiWord::Lateness);
    if (!in.open) { for (int i = 0; i < SynthBrief::kCount; ++i) b.value[i] = "-"; return b; }
    char t[96];
    std::snprintf(t, sizeof t, "%.0f %%", in.render_now_percent);
    b.value[0] = t;
    b.problem[0] = in.render_worst_percent >= 100.0;
    b.value[1] = synth_brief_count(in.voices) + " / " + synth_brief_count(in.voice_limit);
    const double evPct = in.event_size > 0 ? 100.0 * static_cast<double>(in.event_fill) / static_cast<double>(in.event_size) : 0.0;
    std::snprintf(t, sizeof t, "Events %.0f %%, Synth %.0f %%", evPct, in.queue_fill_percent);
    b.value[2] = t;
    if (!in.timed_events) b.value[3] = "not timed";
    else set_brief_lateness(b, in.late_now_ms, in.late_max_ms);
    return b;
}

// MIDIBottleneck Synth through the KDMAPI bridge: the bridge reports only render time, voices and what the sending programs lost
// (MBSynth_GetStats and the app's status block); it has no queue-fill or late-message figure. So the third cell is the loss count under
// the synth app's own caption ("Lost in the sending programs", its Not played group) and the fourth cell is empty (no caption).
inline SynthBrief make_companion_brief(bool app_running, double render_percent, uint64_t voices, uint64_t lost_in_programs)
{
    SynthBrief b;
    b.shown = true;
    b.caption[0] = ui_word(UiWord::RenderTime);
    b.caption[1] = ui_word(UiWord::Voices);
    b.caption[2] = "Lost in the sending programs";
    if (!app_running) { b.value[0] = b.value[1] = b.value[2] = "-"; return b; }
    char t[64];
    std::snprintf(t, sizeof t, "%.0f %%", render_percent);
    b.value[0] = t;
    b.problem[0] = render_percent >= 100.0;
    b.value[1] = synth_brief_count(voices);
    b.value[2] = synth_brief_count(lost_in_programs);
    b.problem[2] = lost_in_programs > 0;
    return b;
}

// (project decision of 12-17): the built-in FM synth (FmCore::brief_reading), the figures the Android player shows for FM
// (SynthBrief.fmValues) plus the FM window's "Queued": FM has no queue-fill share, so the third cell is the messages not yet given to the
// engine under the FM window's own caption. Render time red at 100 % or more, Late messages red above 0 (as on Android).
inline SynthBrief make_fm_brief(bool running, int render_percent, uint64_t voices, uint64_t voice_limit, uint64_t queued, uint64_t late)
{
    SynthBrief b;
    b.shown = true;
    b.caption[0] = ui_word(UiWord::RenderTime);
    b.caption[1] = ui_word(UiWord::Voices);
    b.caption[2] = "Queued";
    b.caption[3] = ui_word(UiWord::LateMessages);
    if (!running) { for (int i = 0; i < SynthBrief::kCount; ++i) b.value[i] = "-"; return b; }
    char t[32];
    std::snprintf(t, sizeof t, "%d %%", render_percent);
    b.value[0] = t;
    b.problem[0] = render_percent >= 100;
    b.value[1] = synth_brief_count(voices) + " / " + synth_brief_count(voice_limit);
    b.value[2] = synth_brief_count(queued);
    b.value[3] = synth_brief_count(late);
    b.problem[3] = late > 0;
    return b;
}

// For any Live-like record (the Windows and Linux Sonivox outputs' Live: same field names).
template <class Live>
SynthBrief make_synth_brief_from_live(const Live& l)
{
    SynthBriefInput in;
    in.open = l.open && !l.ended;
    in.render_now_percent = l.render_now_percent;
    in.render_worst_percent = l.render_worst_percent;
    in.voices = l.s.voices;
    in.voice_limit = l.s.voice_limit;
    in.event_fill = l.event_buffer.fill;
    in.event_size = l.event_buffer.size;
    in.queue_fill_percent = l.queue_fill_percent;
    in.timed_events = l.s.timed_events;
    in.late_now_ms = l.s.late_now_us / 1000.0;
    in.late_max_ms = l.s.late_max_us / 1000.0;
    return make_synth_brief(in);
}

} // namespace app
} // namespace midibn
