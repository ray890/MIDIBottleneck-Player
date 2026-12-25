#include "synth_page.h"
#include "../../synths/linux-integrated/settings_file_lock.h"
#include "midibn/synth_settings_merge.h"

#include "gtk_util.h"
#include "live_display.h"   // the player's one shared display adapter
#include "scrub_entry.h"    // the scrub-or-type boxes
#include "ms_box.h"         // the Sound buffer box
#include "settings_file.h"
#include "soundfont_drop.h"   //
#include "sonivox_linux_output.h"
#if defined(MIDIBN_HAVE_FM)
#include "fm_page.h"   // "Built-in synth (FM)" and its settings window
#endif
#include "midibn/forwarding_output.h"   // the shared pass-through output (same as Windows)
#include "midibn/app/ui_words.h"   // setting names come from the shared word table
#include "midibn/app/extreme_values.h"   // the four rules for a value set to something extreme

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>   // strcmp
#include <memory>
#include <vector>

namespace midibn {
namespace gtkui {
namespace {

#include "licence_text.inc"
#include "../win32/licence_gpl_text.inc"   // the full GPLv3 text: the same file the Windows Licences screen uses

using synths::IniFile;
using synths::SettingsFileLock;
using synths::SonivoxLinuxOutput;

const uint32_t kSonivoxId = 0xFFFF0A01u;
#if defined(MIDIBN_HAVE_FM)
const uint32_t kFmId = 0xFFFF0A03u;   // the same id as the Windows player's FM entry
#endif

// a name or choice from the shared word table (core/include/midibn/app/ui_words.def). `desktop_default` -2 = the table default.
std::string word(app::UiWord id, const char* suffix = "") { return std::string(app::ui_word(id)) + suffix; }
std::string choice(app::UiWord id, size_t index, int desktop_default = -2) {
    const std::vector<std::string> c = app::ui_choices(id);
    const int d = desktop_default == -2 ? app::ui_default_index(id) : desktop_default;
    return (index < c.size() ? c[index] : std::string()) + (d >= 0 && static_cast<size_t>(d) == index ? app::ui_word(app::UiWord::DefaultMark) : "");
}
// a text drop-down whose closed button shows the chosen line without " (default)" (the open list keeps it).
GtkWidget* choice_box() {
    GtkWidget* c = gtk_combo_box_text_new();
    hide_default_mark_when_closed(c);
    attach_type_ahead(c);
    return c;
}

// ------------------------------------------------------------------------------------------------ state

struct State {
    SonivoxLinuxOutput sonivox;
#if defined(MIDIBN_HAVE_FM)
    synths::FmLinuxOutput fm;            // "Built-in synth (FM)"
    bool fm_selected = false;
#endif
    std::string ini_path;
    synths::SynthSettingsKeeper<IniFile> kept;   // what a second open Player saved stays
    bool unsaved = false;                // the last save was refused (another program was in the middle of its own): tried again at the latest at closing
    std::vector<std::pair<std::string, int>> unsaved_page;   // ... and the page's own values (window size, open groups) that are not in the file yet
    bool selected = false;               // the output list's current choice is the built-in synth
    GtkWidget* button = nullptr;
    GtkWidget* main = nullptr;
    std::function<void(const std::string&)> song_dropped;   //
};

State& st()
{
    static State s;
    return s;
}

// The controller owns one "WinMM" output object (the ALSA sequencer output on Linux). This one passes everything to it, except when the
// built-in synth is the selected device: then the synth is opened and gets everything.
// (review fable-wait F1): every other call is passed on by the shared ForwardingOutput, the same as on Windows, so Stop,
// Pause and a seek now release a player waiting for the built-in synth in Wait mode (this class used to leave those calls out).
class DispatchOutput : public platform::ForwardingOutput {
public:
    explicit DispatchOutput(std::shared_ptr<platform::MidiOutput> inner) : inner_(std::move(inner)) {}
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return inner_ ? inner_->enumerate() : std::vector<platform::OutputDeviceInfo>(); }
    // a soundfont file loads in Sonivox's open(), so the player opens on a thread of its own and the window does not stand
    // still. Asked before open(), when the entry is not known here: yes for the other entries too then (their open runs there as well).
    bool open_may_block() const override { return st().sonivox.open_may_block() || (cur() && cur()->open_may_block()); }
    platform::OutputStatus open(uint32_t id) override
    {
        close();
        if (id == kSonivoxId) current_ = &st().sonivox;
#if defined(MIDIBN_HAVE_FM)
        else if (id == kFmId) current_ = &st().fm;
#endif
        else {
            current_ = nullptr;
            if (!inner_) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "No MIDI output is available.");
        }
        return cur()->open(id);
    }
    void set_source_file(const std::string& p) override
    {
        if (inner_) inner_->set_source_file(p);
        st().sonivox.set_source_file(p);
    }

protected:
    platform::MidiOutput* target() const override { return cur(); }

private:
    platform::MidiOutput* cur() const { platform::MidiOutput* c = current_; return c ? c : inner_.get(); }
    std::shared_ptr<platform::MidiOutput> inner_;
    std::atomic<platform::MidiOutput*> current_{ nullptr };   // (open() may run on the player's open thread)
};

void save_settings()
{
    State& s = st();
    if (s.ini_path.empty()) return;
    const SettingsFileLock lock(s.ini_path);
    IniFile disk;
    disk.load(s.ini_path);
    IniFile now = disk;
    s.sonivox.save_settings(now);
#if defined(MIDIBN_HAVE_FM)
    s.fm.save_settings(now);
#endif
    IniFile out = s.kept.merged(disk, now);
    for (const auto& kv : s.unsaved_page) out.set_int(kv.first, kv.second);
    s.unsaved = !out.save(s.ini_path);
    if (s.unsaved) return;
    s.kept.written(now);
    s.unsaved_page.clear();
}

// values of the page itself, not of a synth. One that could not be saved is kept for the next save.
void save_page_values(std::initializer_list<std::pair<const char*, int>> values)
{
    State& s = st();
    if (s.ini_path.empty()) return;
    for (const auto& v : values) {
        auto it = std::find_if(s.unsaved_page.begin(), s.unsaved_page.end(), [&v](const std::pair<std::string, int>& kv) { return kv.first == v.first; });
        if (it != s.unsaved_page.end()) it->second = v.second; else s.unsaved_page.emplace_back(v.first, v.second);
    }
    const SettingsFileLock lock(s.ini_path);
    IniFile ini;
    ini.load(s.ini_path);
    for (const auto& kv : s.unsaved_page) ini.set_int(kv.first, kv.second);
    if (ini.save(s.ini_path)) s.unsaved_page.clear();
}

// ------------------------------------------------------------------------------------------------ the synth page

const int kVoiceExtreme = static_cast<int>(app::kExtremePcVoicesAbove);     // above this the value is marked as extreme (16,384; the rule is in extreme_values.h)
const int kDelayValues[] = { 0, 10, 20, 30, 50, 80, 120, 200 };
const unsigned kWarningColour = 0x9C4400;   // the one orange of every platform (was #c85a00, below 4.5 to 1 on the grey window)
const unsigned kBadColour = 0xC81E1E;

// the name a screen reader says for a control whose words stand beside it.
void name_control(GtkWidget* w, std::string name)
{
    if (!name.empty() && name.back() == ':') name.pop_back();
    atk_object_set_name(gtk_widget_get_accessible(w), name.c_str());
}

// The controls below `w`: a box, list or slider gets the words of the label before it, a button its own; a name given already stays. A list
// is tied to its label instead: its name for a screen reader is the choice it shows.
void name_controls(GtkWidget* w, GtkWidget*& words)
{
    if (GTK_IS_LABEL(w)) { words = w; return; }
    if (GTK_IS_BUTTON(w) || GTK_IS_ENTRY(w) || GTK_IS_COMBO_BOX(w) || GTK_IS_RANGE(w)) {
        const gchar* own = GTK_IS_BUTTON(w) ? gtk_button_get_label(GTK_BUTTON(w)) : nullptr;
        const gchar* now = atk_object_get_name(gtk_widget_get_accessible(w));
        if (!words || (own && *own)) return;
        if (GTK_IS_COMBO_BOX(w)) {
            GList* tied = gtk_widget_list_mnemonic_labels(w);
            if (!tied) gtk_label_set_mnemonic_widget(GTK_LABEL(words), w);
            g_list_free(tied);
        }
        else if (!(now && *now)) name_control(w, gtk_label_get_text(GTK_LABEL(words)));
        return;
    }
    if (!GTK_IS_CONTAINER(w)) return;
    GList* list = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList* c = list; c; c = c->next) name_controls(GTK_WIDGET(c->data), words);
    g_list_free(list);
}

struct Page {
    GtkWidget* window = nullptr;
    int design_w = 560, design_h = 720;   // LINREST: the window's size in design units, as opened or as the user made it
    bool settled = false;
    int percent = 100, least_w = 0, least_h = 0, room_h = 900, shown_w = 0, shown_h = 0;   // the scale it is laid out for, its least size, the screen's room, the size asked for
    GtkWidget *bank = nullptr, *status = nullptr, *recent = nullptr, *vol_scale = nullptr, *vol_value = nullptr;
    GtkWidget *builtin = nullptr, *open_dls = nullptr, *speed[2] = {nullptr, nullptr};   // greyed while a bank loads
    GtkWidget *voice_combo = nullptr, *voice_note = nullptr, *amount_scale = nullptr, *amount_label = nullptr;   // the Amount label greys with its box while Reverb is Off (Windows: EnableWindow(p.amount_label, on))
    GtkWidget *level_label = nullptr, *peak_label = nullptr, *clipped_label = nullptr, *bar = nullptr, *clip = nullptr;
    GtkWidget *render_label = nullptr, *stats = nullptr;
    GtkWidget *advanced = nullptr, *keep = nullptr;   // the ADVANCED expander and the Keep up check box inside it
    GtkWidget* wait_block = nullptr;    // ADVANCED's "Per-block time limit in Wait" box
    GtkWidget* cheap_steal = nullptr;   // ADVANCED's "Cheaper voice cutting when behind" box
    GtkWidget* steal_combo = nullptr;   // ADVANCED's "Voice cutting" choice
    GtkWidget* steal_reset = nullptr;   // ... and its Reset button
    std::function<void()> buffer_follow;   // the Sound buffer box follows its setting
    GtkWidget *box = nullptr, *buttons = nullptr;   // the page's column and its button row (greyed as "Not in use")
    // the footer's items (buttons, tick box, the reset note) with their Windows design widths, flowed into foot_rows as
    // Windows' layout_page does (layout_footer); foot_at is the row each item is in now
    std::vector<GtkWidget*> foot;
    std::vector<int> foot_w, foot_at;
    GtkWidget* foot_rows[8] = {};
    bool unused_on = false;
    std::string note_shown;             // the synth's note last put in the status line
    GtkWidget* queue_line = nullptr;    // the synth queue size in force (and the saved one while not applied yet)
    GtkWidget* queue_entry = nullptr; GtkWidget* queue_apply = nullptr;   // Apply is on only while the typed size differs from the saved one
    SonivoxLinuxOutput::Live live;
    std::vector<std::string> recent_paths;
    bool filling = false;               // set while the page itself changes a control (no feedback into the synth)
    LivePage live_page;                 // updated by the shared live display (live_display.h), at the screen's rate
    // LINUXFIND.md finding 5; project decision): the Windows window's layout. The meter, volume and
    // Limiter are pinned at the top (top), the last message and the buttons at the bottom; the middle scrolls and holds the settings
    // groups (groups, in this order) and the figure groups (fgroups) in 1, 2 or 3 columns by width (cols, fcols).
    GtkWidget* parent = nullptr;        // the window the page was opened from (Reset all settings opens it again)
    GtkWidget* top = nullptr;           // greyed with the settings while another output is chosen
    GtkWidget* scroller = nullptr;
    GtkWidget* cols[3] = {nullptr, nullptr, nullptr};
    GtkWidget* fcols[3] = {nullptr, nullptr, nullptr};
    std::vector<GtkWidget*> groups;     // the settings groups (the bank rows first)
    std::vector<GtkWidget*> fgroups;    // the figure groups (built by build_figures)
    std::vector<GtkWidget*> fig_labels; // one per figure (index = FigId)
    std::vector<std::string> fig_shown; // what each figure label shows (markup), so only a change is set
    int ncols = 0, colw = 0;            // the column count and width (pixels) of the last layout
    bool layout_dirty = true, layout_queued = false;
    bool details_open = false;          // "Show details" (not saved, as on Windows)
    bool boxes = false;                 // "Compact view" unticked: the figures as boxes (sonivox.figures_boxes, as on Windows)
    GtkWidget *details_button = nullptr, *reset_button = nullptr;
    // level meter state
    double shown_level = -120.0;
    double bar_level = -1000.0, bar_peak = -1000.0;   // what the bar and CLIP last drew: redrawn only when it changes
    int clip_state = -1;
    int limiter_shown = -1;             // the box is LIMIT (1) or CLIP (0); -1 = not set yet
    uint64_t last_clipped = 0;
    int64_t bright_until_us = 0;
    // CLIP press
    bool pressed = false;
};

Page* g_page = nullptr;

int64_t now_us()
{
    return g_get_monotonic_time();
}

std::string markup_escape(const std::string& s)
{
    const std::string shown = shown_text(s);   // a bank's file name may hold any bytes
    gchar* e = g_markup_escape_text(shown.c_str(), static_cast<gssize>(shown.size()));
    std::string r = e;
    g_free(e);
    return r;
}

void set_markup_if_changed(GtkWidget* label, const std::string& markup)
{
    const gchar* cur = gtk_label_get_label(GTK_LABEL(label));
    if (markup != cur) gtk_label_set_markup(GTK_LABEL(label), markup.c_str());
}

void set_status(Page& p, const std::string& text) { gtk_label_set_text(GTK_LABEL(p.status), shown_text(text).c_str()); }

std::string coloured(const std::string& text, unsigned colour, bool bold = false)   // colour 0: the theme's own
{
    std::string m = "<span";
    if (colour) m += " foreground=\"" + text_colour(colour) + "\"";
    if (bold) m += " weight=\"bold\"";
    return m + ">" + markup_escape(text) + "</span>";
}

// Android's colours for the meter: green to 30 %, amber at 65 %, red from 92 % of full scale.
void set_rgb(cairo_t* cr, unsigned rgb, double alpha = 1.0)
{
    cairo_set_source_rgba(cr, ((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0, alpha);
}

void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r)
{
    r = std::min(r, std::min(w, h) / 2);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

double fraction_of_db(double db)
{
    if (db <= -119) return 0;
    return std::max(0.0, std::min(1.0, std::pow(10.0, db / 20.0)));
}

// "-16 dB", "+2 dB", "-- dB" below -60 dB.
std::string level_text(double db)
{
    if (db < -60.0) return "-- dB";
    char b[40];
    std::snprintf(b, sizeof(b), db > 0.5 ? "+%.0f dB" : "%.0f dB", db);
    return b;
}

std::string peak_text(double db)
{
    if (db < -99.0) return "-- dB";
    char b[40];
    std::snprintf(b, sizeof(b), db > 0.05 ? "+%.1f dB" : "%.1f dB", db);
    return b;
}

// "Clipped blocks" -> "CLIPPED BLOCKS" (the meter's small captions are capitals).
std::string upper_ascii(std::string s)
{
    for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

// the figures in the Windows window's groups and words (sonivox_panel.cpp fig_groups and stat_texts), as far as the
// Linux synth counts them. A detail figure shows only with "Show details", as a grey line inside its group; the groups NOT PLAYED
// PARTS and MORE hold only details. Each figure is one label, its text the whole "name value".
enum FigId {
    F_SOUNDING, F_MOST, F_STOLEN,
    F_OUT, F_BUF, F_DELAY, D_CLIPSAMP, D_LIMITED,
    F_SYNTHQ, D_QNOW, D_QMOST,
    F_RENDER, F_LONGEST, F_SLOW, F_GAPS, F_LATE, F_LATENESS, F_SHED, F_ERRORS, D_AVG, D_CLIPPED,
    F_EVBUF, F_WAITED, D_KEPT,
    F_DROPPED, F_NOTSTARTED, F_NOTINBANK, F_NOVAR, F_NOSOUND,
    D_NEWEST, D_OLDEST, D_WAITLIMIT, D_QUEUEPART, D_NOOUT, D_STOPPED,
    D_RECEIVED, D_BANK, kFigs
};
struct FigGroup { std::string title; std::vector<int> figs; };
bool fig_is_detail(int id) { return id == D_CLIPSAMP || id == D_LIMITED || id == D_QNOW || id == D_QMOST || id == D_AVG || id == D_CLIPPED || id >= D_NEWEST || id == D_KEPT; }
const std::vector<FigGroup>& fig_groups()
{
    static const std::vector<FigGroup> g = {
        { word(app::UiWord::GroupVoices), { F_SOUNDING, F_MOST, F_STOLEN } },
        { "SOUND OUT", { F_OUT, F_BUF, F_DELAY, D_CLIPSAMP, D_LIMITED } },
        { word(app::UiWord::GroupQueue), { F_SYNTHQ, D_QNOW, D_QMOST } },
        { word(app::UiWord::GroupLoad), { F_RENDER, F_LONGEST, F_SLOW, F_GAPS, F_LATE, F_LATENESS, F_SHED, F_ERRORS, D_AVG, D_CLIPPED } },
        { "EVENT BUFFER", { F_EVBUF, F_WAITED, D_KEPT } },
        { word(app::UiWord::GroupNotPlayed), { F_DROPPED, F_NOTSTARTED, F_NOTINBANK, F_NOVAR, F_NOSOUND } },
        { word(app::UiWord::GroupNotPlayedQueueParts), { D_NEWEST, D_OLDEST, D_WAITLIMIT, D_QUEUEPART, D_NOOUT, D_STOPPED } },
        { "MORE", { D_RECEIVED, D_BANK } },
    };
    return g;
}
bool fig_group_is_detail(const FigGroup& g) { for (int id : g.figs) if (!fig_is_detail(id)) return false; return true; }

// what each figure means, in the words of the Help page about the synth.
const char* fig_tip(int id)
{
    switch (id) {
    case F_SOUNDING: return "How many voices sound now, and the most allowed. One note can use two or more voices.";
    case F_MOST: return "The most voices that sounded at the same time.";
    case F_STOLEN: return "Notes that ended early because a new note needed their voice. A higher voice limit cuts off fewer notes.";
    case F_OUT: return "The sound output in use, and how many samples of sound it plays every second.";
    case F_BUF: return "How much sound is prepared ahead.";
    case F_DELAY: return "Every note waits this long, so notes keep their exact spacing.";
    case D_CLIPSAMP: return "Tiny pieces of sound (samples) that were too loud and got distorted.";
    case D_LIMITED: return "Short pieces of sound that the limiter turned down.";
    case F_SYNTHQ: return "How full the synth's own queue is. MIDI messages wait there until their time to play.";
    case D_QNOW: return "MIDI messages whose time has come but which the synth has not played yet.";
    case D_QMOST: return "The most messages that waited in the synth's queue at the same time.";
    case F_RENDER: return "How much of the available time the synth needs to make the sound. Near 100 % the sound stutters.";
    case F_LONGEST: return "The piece of sound that took the longest to make. At 100 % or more it was not ready in time.";
    case F_SLOW: return "Pieces of sound that took longer to make than to play.";
    case F_GAPS: return "How often the sound ran dry for a moment, which sounds like a stutter. A larger sound buffer helps.";
    case F_LATE: return "MIDI messages that were played after their exact time.";
    case F_LATENESS: return "How late messages reach the sound now: the worst of about the last half second, 0 when on time. With a Lateness limit, notes later than the limit are not played, but note endings always are, so this can be above the limit.";
    case F_SHED: return "Fading notes that \"Keep up under heavy load\" ended early because the PC could not keep up. Never a held note.";
    case F_ERRORS: return "How often the synth could not make a piece of sound.";
    case D_AVG: return "How much of the available time the synth needs on average.";
    case D_CLIPPED: return "Short pieces of sound that were too loud and got distorted.";
    case F_EVBUF: return "MIDI messages that wait for the synth now, and the size of the event buffer. \"most\" is the highest number so far.";
    case F_WAITED: return "How often and how long the song was held because the event buffer was full. It is held only with \"Wait so nothing is missed\".";
    case D_KEPT: return "Note endings that were kept although the event buffer was full, so that no note keeps sounding.";
    case F_DROPPED: return "MIDI messages that were lost, and where.";
    case F_NOTSTARTED: return "Notes that the synth could not start.";
    case F_NOTINBANK: return "Instruments the song asked for that the sound bank does not have. Another sound was used.";
    case F_NOVAR: return "Variations of an instrument that the sound bank does not have. The instrument's basic sound was used.";
    case F_NOSOUND: return "Instruments for which there was no sound at all.";
    case D_NEWEST: return "New messages that were dropped because the event buffer was full.";
    case D_OLDEST: return "Waiting messages that were dropped from the full event buffer to make room for new ones.";
    case D_WAITLIMIT: return "Messages that were dropped because the event buffer stayed full for longer than the Wait limit.";
    case D_QUEUEPART: return "Messages that were dropped because the synth's own queue was full.";
    case D_NOOUT: return "Messages that arrived while there was no sound output.";
    case D_STOPPED: return "Messages that arrived while the synth was stopped.";
    case D_RECEIVED: return "All MIDI messages that reached the synth.";
    case D_BANK: return "The sounds in use.";
    default: return "";
    }
}

struct FigText { std::string text; int tone = 0; };   // tone: 0 normal, 1 warning (orange), 2 a problem (red)

void fig_texts(const SonivoxLinuxOutput::Live& l, uint64_t received, int delay_ms, FigText* t)
{
    using app::UiWord;
    auto n = [](uint64_t v) { return synths::format_count(v); };
    auto ms = [](double v) { return synths::format_ms(v); };
    auto set = [&](int id, const std::string& s, bool bad = false) { t[id].text = s; t[id].tone = bad ? 2 : 0; };
    const android::SynthStats& s = l.s;
    const output::SynthEventBufferStats& e = l.event_buffer;
    const bool on = l.open;
    const std::string dash = "-";
    auto v = [&](uint64_t x) { return on ? n(x) : dash; };
    char b[160];
    // with "Automatic voice limit" on, "of" stays the user's own limit and the lowered limit in force is shown beside it
    set(F_SOUNDING, word(UiWord::Sounding, " ") + (!on ? dash : !s.auto_voices_on || s.voice_limit >= s.user_voice_limit ?
        n(s.voices) + " of " + n(s.voice_limit) : n(s.voices) + " of " + n(s.user_voice_limit) + " (limit now " + n(s.voice_limit) + ")"));
    set(F_MOST, word(UiWord::MostAtOnce, " ") + v(s.peak_voices));
    set(F_STOLEN, word(UiWord::NotesStolen, " ") + v(s.notes_stolen));
    set(F_OUT, on ? n(static_cast<uint64_t>(l.rate)) + " Hz, " + (l.device.empty() ? std::string("default device") : l.device) : std::string("Not running"));
    set(F_BUF, "Buffer in use " + (on && l.rate > 0 ? ms(1000.0 * l.ahead_frames / l.rate) : dash));
    set(F_DELAY, word(UiWord::FixedDelay, " ") + (on ? ms(s.event_delay_us / 1000.0) : delay_ms == 0 ? std::string("one buffer") : std::to_string(delay_ms) + " ms"));
    set(D_CLIPSAMP, "Clipped samples " + v(s.clipped_samples), on && s.clipped_samples > 0);
    set(D_LIMITED, "Limited blocks " + v(s.limited_blocks));
    if (on) std::snprintf(b, sizeof b, "Synth queue %.0f %% full", l.queue_fill_percent); else std::snprintf(b, sizeof b, "Synth queue -");
    set(F_SYNTHQ, b);
    set(D_QNOW, "Waiting past their time " + (on ? n(s.queue_pending) + " of " + n(s.queue_limit) : dash));
    set(D_QMOST, "Most waiting " + v(s.queue_peak));
    if (on) std::snprintf(b, sizeof b, " %.0f %% of the buffer", l.render_now_percent); else std::snprintf(b, sizeof b, " -");
    set(F_RENDER, word(UiWord::RenderTime) + b);
    t[F_RENDER].tone = !on ? 0 : l.render_worst_percent >= 100.0 ? 2 : (l.render_now_percent >= 60.0 ? 1 : 0);
    if (on) std::snprintf(b, sizeof b, " %.0f %%", l.render_worst_percent); else std::snprintf(b, sizeof b, " -");
    set(F_LONGEST, word(UiWord::SlowestBlock) + b, on && l.render_worst_percent >= 100.0);
    set(F_SLOW, word(UiWord::SlowBlocks, " ") + (on ? n(s.slow_buffers) + " of " + n(s.render_calls) : dash), on && s.slow_buffers > 0);
    set(F_GAPS, word(UiWord::SoundGaps, " ") + v(l.underruns), on && l.underruns > 0);
    set(F_LATE, word(UiWord::LateMessages, " ") + (!on ? dash : !s.timed_events ? std::string("not timed") :
        s.late_events > 0 ? n(s.late_events) + " (worst " + ms(s.late_max_us / 1000.0) + ")" : std::string("0")), on && s.timed_events && s.late_events > 0);
    // how late the sound is now; an output that stopped plays nothing, so it has none
    set(F_LATENESS, word(UiWord::Lateness, " ") + (!on || l.ended ? dash : !s.timed_events ? std::string("not timed") :
        s.late_now_us > 0 ? ms(s.late_now_us / 1000.0) : std::string("0 ms")), on && !l.ended && s.timed_events && s.late_now_us > 0);
    set(F_SHED, word(UiWord::CutShort, " ") + v(s.voices_shed), on && s.voices_shed > 0);
    set(F_ERRORS, "Errors " + v(s.render_errors), on && s.render_errors > 0);
    if (on) std::snprintf(b, sizeof b, " %.0f %%", l.load_percent); else std::snprintf(b, sizeof b, " -");
    set(D_AVG, word(UiWord::RenderTimeAverage) + b);
    set(D_CLIPPED, word(UiWord::ClippedBlocks, " ") + v(s.clipped_buffers), on && s.clipped_buffers > 0);
    set(F_EVBUF, word(UiWord::EventBuffer, " ") + (on ? n(e.fill) + " of " + n(e.size) + " (most " + n(e.peak_fill) + ")" : dash));
    set(F_WAITED, on && e.waited == 0 ? std::string("Player never waited") : "Player waited " + (!on ? dash :
        n(e.waited) + (e.waited == 1 ? " time, total " : " times, total ") + ms(e.wait_total_us / 1000.0) + ", longest " + ms(e.wait_max_us / 1000.0)));
    set(D_KEPT, "Note-offs kept in the reserve " + v(e.kept_releases));
    std::string parts = "event buffer " + n(l.dropped_evbuf) + ", synth queue " + n(l.dropped_queue);
    if (l.dropped_no_output > 0) parts += ", no sound output " + n(l.dropped_no_output);
    if (l.dropped_stopped > 0) parts += ", while stopped " + n(l.dropped_stopped);
    set(F_DROPPED, word(UiWord::NotPlayed, " ") + (on ? n(l.dropped) + "   (" + parts + ")" : dash), on && l.dropped > 0);
    set(F_NOTSTARTED, "Not started " + v(s.notes_dropped), on && s.notes_dropped > 0);
    set(F_NOTINBANK, "Not in bank " + v(s.dls_missing));
    set(F_NOVAR, "No variation " + v(s.bank_fallbacks));
    set(F_NOSOUND, "No sound " + v(s.no_instrument), on && s.no_instrument > 0);
    // (look review P3-6): the full event buffer's two kinds, newest and oldest (Windows' Details words)
    set(D_NEWEST, "Event buffer: newest " + v(e.dropped), on && e.dropped > 0);
    set(D_OLDEST, "Event buffer: oldest " + v(e.dropped_oldest), on && e.dropped_oldest > 0);
    set(D_WAITLIMIT, "Event buffer: waited too long " + v(e.timed_out), on && e.timed_out > 0);
    set(D_QUEUEPART, "Synth queue " + v(s.queue_dropped()), on && s.queue_dropped() > 0);
    set(D_NOOUT, "No sound output " + v(l.dropped_no_output), on && l.dropped_no_output > 0);
    set(D_STOPPED, "While stopped " + v(l.dropped_stopped));
    set(D_RECEIVED, "Received " + n(received) + (received == 1 ? " message" : " messages"));
    set(D_BANK, "Sounds " + l.bank);
}

void fill_recent(Page& p)
{
    p.filling = true;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(p.recent));
    p.recent_paths = st().sonivox.recent_banks();
    if (p.recent_paths.empty()) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(p.recent), "(none yet: banks you open appear here)");
    for (const std::string& path : p.recent_paths) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(p.recent), shown_text(path).c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(p.recent), p.recent_paths.empty() ? 0 : -1);   // the "none yet" line is shown, nothing is chosen
    gtk_widget_set_sensitive(p.recent, !p.recent_paths.empty() && !st().sonivox.bank_loading());
    p.filling = false;
}

void refresh_page(Page& p, bool statistics);

// ---- the columns (Windows layout_page): 3 from 1208 design units of width, 2 from 808, else 1 (the count follows the
// full width, so the scroll bar's strip never drops a column); a column is 380 to 480 units wide, and never narrower than the widest
// row (the pixel font at 50 % makes rows wider; then fewer columns fit). The settings groups are cut, in their order, where the
// tallest column is lowest; the figure groups below flow into the same columns the same way.
unsigned tone_colour(int tone) { return tone == 2 ? kBadColour : tone == 1 ? kWarningColour : 0; }

void layout_columns(Page& p, int width = 0);
void arrange_boxes(Page& p, int colW);
gboolean layout_idle(gpointer)
{
    if (g_page) { g_page->layout_queued = false; layout_columns(*g_page); }
    return G_SOURCE_REMOVE;
}
void queue_layout(Page& p, bool changed = true)
{
    if (changed) p.layout_dirty = true;
    if (!p.layout_queued) { p.layout_queued = true; g_idle_add(layout_idle, nullptr); }
}

void place_in(GtkWidget* w, GtkWidget* col, int pos)
{
    GtkWidget* parent = gtk_widget_get_parent(w);
    if (parent != col) {
        g_object_ref(w);
        if (parent) gtk_container_remove(GTK_CONTAINER(parent), w);
        gtk_box_pack_start(GTK_BOX(col), w, FALSE, FALSE, 0);
        g_object_unref(w);
    }
    gtk_box_reorder_child(GTK_BOX(col), w, pos);
}

// the typed boxes and the voice limit are
// a scrub-or-type box with a list of common values, as Windows' SynthForm::scrub and count_field (synth_form.cpp): drag sideways
// for 1 per 2 px (Shift: 1 per 4 px), or with the log feel of app::log_scrub_value when `log_feel` (Windows: a range wider than 200);
// click to type (Enter or leaving the box keeps it, Escape undoes); double-click, F4 or Alt+Down for the list, whose "Custom..." puts
// the caret in the box ready to type. `changed` runs for every new value (dragged, typed or picked); boxes whose value counts only at
// Apply pass none and follow the box's "changed" signal. `design_w` is the Windows box width in design units.
gtkui::ScrubEntry* scrub_box(int64_t value, int64_t lo, int64_t hi, int design_w, bool log_feel,
                             std::function<std::vector<app::CommonEntry>(int64_t)> list, std::function<void(int64_t)> changed)
{
    gtkui::ScrubEntry* se = new gtkui::ScrubEntry();   // lives as long as the program, as the page's other per-row state (KeyUi, Ev) did
    se->init(4);
    gtkui::set_design_width(se->entry, design_w);
    app::NumericFieldView v;
    v.value = value; v.minimum = lo; v.maximum = hi; v.increment = 1;
    v.coarse_units = 1; v.coarse_pixels = 2; v.fine_units = 1; v.fine_pixels = 4;
    v.scrub = log_feel ? app::ScrubKind::Queue : app::ScrubKind::None;
    se->view = v;
    if (log_feel)
        se->mapper = [lo, hi](int64_t start, int64_t px) {
            return static_cast<int64_t>(app::log_scrub_value(static_cast<int>(start), px, static_cast<int>(lo), static_cast<int>(std::min<int64_t>(hi, INT_MAX))));
        };
    se->commit = [se, changed](int64_t nv) { se->view.value = nv; se->show_value(); if (changed) changed(nv); };
    gtkui::attach_common_values(se->entry, [se, list] {
        gtkui::CommonList l;
        l.entries = list(se->view.value);
        l.selected = app::common_index_of(l.entries, se->view.value);
        return l;
    }, [se](const app::CommonEntry& e) { se->commit(e.value); });
    return se;
}
std::string digits_text(int64_t v) { return std::to_string(v); }   // Windows' "plain" boxes: digits only, so the text reads back as typed
bool digits_value(const std::string& t, int64_t& v)
{
    std::string a;
    for (char c : t) if (c != ' ' && c != ',') a += c;
    if (a.empty() || a.size() > 10) return false;
    for (char c : a) if (c < '0' || c > '9') return false;
    v = std::stoll(a);
    return true;
}

// The groups in order into n columns: the cut that makes the tallest column lowest (a hidden group, height < 0, takes no room).
std::vector<int> balance_columns(const std::vector<int>& h, int n, int gap)
{
    const size_t G = h.size();
    auto span = [&](size_t a, size_t b) { int s = 0, k = 0; for (size_t i = a; i < b; ++i) if (h[i] >= 0) { s += h[i] + (k++ ? gap : 0); } return s; };
    std::vector<int> col(G, 0);
    size_t c1 = G, c2 = G;
    int best = INT_MAX;
    if (n == 2) {
        for (size_t c = 0; c <= G; ++c) { const int m = std::max(span(0, c), span(c, G)); if (m < best) { best = m; c1 = c; } }
    } else if (n >= 3) {
        for (size_t c = 0; c <= G; ++c) for (size_t d = c; d <= G; ++d) {
            const int m = std::max(span(0, c), std::max(span(c, d), span(d, G)));
            if (m < best) { best = m; c1 = c; c2 = d; }
        }
    }
    for (size_t i = 0; i < G; ++i) col[i] = n <= 1 ? 0 : i < c1 ? 0 : (n == 2 || i < c2) ? 1 : 2;
    return col;
}

// the footer as Windows' layout_page flows it: each item at its design width or its text's (no wider than the row), 6 units
// apart, a new row when the next item would pass the right edge. A GtkFlowBox did not do this (3b710965's pictures: one button per line
// even 1,200 px wide), so the rows are filled here; an item moves only when the split changes.
void layout_footer(Page& p, int rowW)
{
    if (p.foot.empty() || !p.foot_rows[0] || rowW <= 1) return;
    const ScaleStyle& sc = ScaleStyle::instance();
    std::vector<int> at(p.foot.size(), 0);
    int x = 0, row = 0;
    for (size_t i = 0; i < p.foot.size(); ++i) {
        int mn = 0, nat = 0;
        gtk_widget_get_preferred_width(p.foot[i], &mn, &nat);
        const int w = std::min(std::max(sc.px(p.foot_w[i]), nat), rowW);
        if (x > 0 && x + w > rowW && row < 7) { x = 0; ++row; }
        at[i] = row;
        x += w + sc.px(6);
    }
    if (at == p.foot_at) return;
    for (size_t i = 0; i < p.foot.size(); ++i) {
        GtkWidget* w = p.foot[i];
        GtkWidget* want = p.foot_rows[at[i]];
        if (gtk_widget_get_parent(w) != want) {
            g_object_ref(w);
            if (GtkWidget* parent = gtk_widget_get_parent(w)) gtk_container_remove(GTK_CONTAINER(parent), w);
            gtk_box_pack_start(GTK_BOX(want), w, FALSE, FALSE, 0);
            g_object_unref(w);
        }
    }
    for (size_t i = 0; i < p.foot.size(); ++i) gtk_box_reorder_child(GTK_BOX(p.foot_rows[at[i]]), p.foot[i], -1);   // keep the order
    for (int r = 0; r < 8; ++r) gtk_widget_set_visible(p.foot_rows[r], r <= at.back());
    p.foot_at = at;
}

// `width`: the width to lay out for; 0 = the one the page has now.
void layout_columns(Page& p, int width)
{
    if (!p.scroller || !p.cols[0]) return;
    const ScaleStyle& sc = ScaleStyle::instance();
    const int full = width > 0 ? width : gtk_widget_get_allocated_width(p.scroller);
    if (full <= 1) return;
    layout_footer(p, full);   // the footer spans the same width as the scrolling part
    const int unit = std::max(1, sc.px(100));
    int sbw = 0;
    if (GtkWidget* bar = gtk_scrolled_window_get_vscrollbar(GTK_SCROLLED_WINDOW(p.scroller))) { int mn = 0, nat = 0; gtk_widget_get_preferred_width(bar, &mn, &nat); sbw = nat; }
    const int availW = std::max(1, full - sbw), gap = sc.px(14), ggap = sc.px(12);
    const int fdu = full * 100 / unit, cdu = availW * 100 / unit;
    int n = fdu >= 1208 ? 3 : fdu >= 808 ? 2 : 1;
    int need = 0;
    for (const std::vector<GtkWidget*>* list : { &p.groups, &p.fgroups })
        for (GtkWidget* g : *list) { int mn = 0, nat = 0; gtk_widget_get_preferred_width(g, &mn, &nat); need = std::max(need, mn); }
    int colW = 0;
    for (;;) {
        const int colD = std::max(380, std::min(480, (cdu - 20 - (n - 1) * 14) / n));
        colW = std::max(sc.px(colD), need);
        if (n == 1 || n * colW + (n - 1) * gap <= availW) break;
        --n;
    }
    if (n == p.ncols && colW == p.colw && !p.layout_dirty) return;
    p.ncols = n;
    p.colw = colW;
    p.layout_dirty = false;
    for (int c = 0; c < 3; ++c) {
        for (GtkWidget* col : { p.cols[c], p.fcols[c] }) {
            gtk_widget_set_size_request(col, colW, -1);
            gtk_widget_set_visible(col, c < n);
        }
    }
    if (p.boxes && p.fig_labels.size() == static_cast<size_t>(kFigs)) arrange_boxes(p, colW);
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<GtkWidget*>& list = pass == 0 ? p.groups : p.fgroups;
        GtkWidget* const* cols = pass == 0 ? p.cols : p.fcols;
        std::vector<int> h(list.size(), -1);
        for (size_t i = 0; i < list.size(); ++i)
            if (gtk_widget_get_visible(list[i])) { int mn = 0, nat = 0; gtk_widget_get_preferred_height_for_width(list[i], colW, &mn, &nat); h[i] = nat; }
        const std::vector<int> col = balance_columns(h, n, ggap);
        int pos[3] = { 0, 0, 0 };
        for (size_t i = 0; i < list.size(); ++i) place_in(list[i], cols[col[i]], pos[col[i]]++);
    }
}

// The places a figure takes in a row of per_row: the long ones take the row.
int figure_span(int id, int per_row)
{
    if (id == F_OUT || id == F_DROPPED || id == F_WAITED || id == D_BANK) return per_row;
    return (id == F_LATE || id == F_EVBUF) ? 2 : 1;   // two places, as on Windows, so a growing value does not wrap and push the page down
}

// the widest likely text of the figures that may take one place, for the two-to-a-row boxes below 100 % (the others always take the row).
std::string figure_widest(int id)
{
    using app::UiWord;
    switch (id) {
    case F_SOUNDING: return word(UiWord::Sounding, " ") + "1,024 of 1,024 (limit now 1,024)";
    case F_MOST: return word(UiWord::MostAtOnce, " ") + "1,024";
    case F_STOLEN: return word(UiWord::NotesStolen, " ") + "1,234,567";
    case F_BUF: return "Buffer in use " + synths::format_ms(200.0);
    case F_DELAY: return word(UiWord::FixedDelay, " ") + synths::format_ms(200.0);
    case F_SYNTHQ: return "Synth queue 100 % full";
    case F_RENDER: return word(UiWord::RenderTime) + " 1234 % of the buffer";
    case F_LONGEST: return word(UiWord::SlowestBlock) + " 1234 %";
    case F_SLOW: return word(UiWord::SlowBlocks, " ") + "12,345 of 12,345,678";
    case F_GAPS: return word(UiWord::SoundGaps, " ") + "1,234,567";
    case F_LATENESS: return word(UiWord::Lateness, " ") + synths::format_ms(10000.0);
    case F_SHED: return word(UiWord::CutShort, " ") + "1,234,567";
    case F_ERRORS: return "Errors 1,234,567";
    case F_NOTSTARTED: return "Not started 1,234,567";
    case F_NOTINBANK: return "Not in bank 1,234,567";
    case F_NOVAR: return "No variation 1,234,567";
    case F_NOSOUND: return "No sound 1,234,567";
    case D_CLIPSAMP: return "Clipped samples 1,234,567";
    case D_LIMITED: return "Limited blocks 1,234,567";
    case D_QNOW: return "Waiting past their time 380,000 of 380,000";
    case D_QMOST: return "Most waiting 380,000";
    case D_AVG: return word(UiWord::RenderTimeAverage) + " 1234 %";
    case D_CLIPPED: return word(UiWord::ClippedBlocks, " ") + "1,234,567";
    case D_KEPT: return "Note-offs kept in the reserve 1,234,567";
    case D_NEWEST: return "Event buffer: newest 1,234,567";
    case D_OLDEST: return "Event buffer: oldest 1,234,567";
    case D_WAITLIMIT: return "Event buffer: waited too long 1,234,567";
    case D_QUEUEPART: return "Synth queue 1,234,567";
    case D_NOOUT: return "No sound output 1,234,567";
    case D_STOPPED: return "While stopped 1,234,567";
    case D_RECEIVED: return "Received 1,234,567 messages";
    }
    return std::string();
}

// below 100 % Application scale the small text is wider for its box, and three boxes to a row could not hold "Notes stolen
// 1,437" on one line. There the boxes go two to a row, and a figure whose widest likely text needs more takes the whole row; measured from
// that widest text, so a growing value moves nothing. From 100 % on: three to a row, as built.
void arrange_boxes(Page& p, int colW)
{
    const int per_row = ScaleStyle::instance().percent() < 100 ? 2 : 3;
    for (const FigGroup& fg : fig_groups()) {
        int k = 0;
        for (int id : fg.figs) {
            GtkWidget* l = p.fig_labels[id];
            if (!l) continue;
            GtkWidget* cell = gtk_widget_get_parent(l);
            int span = figure_span(id, per_row);
            if (per_row == 2 && span == 1) {
                PangoLayout* t = gtk_widget_create_pango_layout(l, figure_widest(id).c_str());
                int w = 0;
                pango_layout_get_pixel_size(t, &w, nullptr);
                g_object_unref(t);
                if (w > (colW - 6) / 2 - 14) span = 2;   // 6: the gap between the boxes; 14: the text's margins and the frame
            }
            if (k % per_row + span > per_row) k += per_row - k % per_row;
            gtk_container_child_set(GTK_CONTAINER(gtk_widget_get_parent(cell)), cell, "left-attach", k % per_row, "top-attach", k / per_row, "width", span, nullptr);
            k += span;
        }
    }
}

// The figure groups, as the compact table (two figures to a row, the default) or as boxes (three to a row, "Compact view" unticked).
void apply_details(Page& p)
{
    const std::vector<FigGroup>& groups = fig_groups();
    for (size_t g = 0; g < groups.size() && g < p.fgroups.size(); ++g) {
        if (fig_group_is_detail(groups[g])) gtk_widget_set_visible(p.fgroups[g], p.details_open);
        for (int id : groups[g].figs) {
            if (!fig_is_detail(id) || !p.fig_labels[id]) continue;
            GtkWidget* cell = p.boxes ? gtk_widget_get_parent(p.fig_labels[id]) : p.fig_labels[id];
            gtk_widget_set_visible(cell, p.details_open);
            gtk_widget_set_visible(p.fig_labels[id], p.details_open);
        }
    }
    if (p.details_button) gtk_button_set_label(GTK_BUTTON(p.details_button), p.details_open ? "Hide details" : "Show details");
    queue_layout(p);
}

void build_figures(Page& p)
{
    for (GtkWidget* g : p.fgroups) gtk_widget_destroy(g);
    p.fgroups.clear();
    p.fig_labels.assign(kFigs, nullptr);
    p.fig_shown.assign(kFigs, std::string());
    const int per_row = p.boxes ? 3 : 2;
    for (const FigGroup& fg : fig_groups()) {
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget* title = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(title), ("<b>" + markup_escape(fg.title) + "</b>").c_str());
        gtk_widget_set_halign(title, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
        gtk_grid_set_row_spacing(GTK_GRID(grid), p.boxes ? 6 : 2);
        gtk_grid_set_column_spacing(GTK_GRID(grid), p.boxes ? 6 : 12);
        int k = 0;
        for (int id : fg.figs) {
            GtkWidget* l = make_label("");
            gtk_label_set_use_markup(GTK_LABEL(l), TRUE);
            wrap_text(l);
            set_tooltip(l, fig_tip(id));
            if (fig_is_detail(id)) add_class(l, "dim-label");   // "Show details": grey lines inside the group
            p.fig_labels[id] = l;
            GtkWidget* cell = l;
            if (p.boxes) {
                cell = gtk_frame_new(nullptr);
                gtk_widget_set_margin_start(l, 6); gtk_widget_set_margin_end(l, 6); gtk_widget_set_margin_top(l, 4); gtk_widget_set_margin_bottom(l, 4);
                gtk_container_add(GTK_CONTAINER(cell), l);
            }
            const int span = figure_span(id, per_row);
            if (k % per_row + span > per_row) k += per_row - k % per_row;
            gtk_grid_attach(GTK_GRID(grid), cell, k % per_row, k / per_row, span, 1);
            k += span;
            if (fig_is_detail(id)) { gtk_widget_set_no_show_all(cell, TRUE); gtk_widget_set_no_show_all(l, TRUE); }
        }
        gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
        if (fig_group_is_detail(fg)) gtk_widget_set_no_show_all(box, TRUE);
        p.fgroups.push_back(box);
        gtk_box_pack_start(GTK_BOX(p.fcols[0]), box, FALSE, FALSE, 0);
        gtk_widget_show_all(box);
    }
    apply_details(p);
}

// a box for a time in milliseconds takes digits only, as on Windows (ES_NUMBER): "1234x" counted as 1234 and stood there.
void digits_only(GtkWidget* entry)
{
    g_signal_connect(entry, "insert-text", G_CALLBACK(+[](GtkEditable* e, gchar* text, gint length, gint*, gpointer) {
        const size_t n = length < 0 ? std::strlen(text) : static_cast<size_t>(length);
        for (size_t i = 0; i < n; ++i) if (text[i] < '0' || text[i] > '9') { g_signal_stop_emission_by_name(e, "insert-text"); return; }
    }), nullptr);
}

// "Reset all settings..." (Windows): every tuning setting back to its starting value after a Yes/No question;
// the sound bank and the recent banks stay. As on Windows, the values come from load_settings's own defaults (an empty settings file),
// with the bank keys copied over; the sound output restarts for the buffer, delay and Keep up, and "Mono" / "16,000 Hz" go back to
// automatic through the same background restart as their boxes. The page is opened again afterwards.
void open_page(GtkWidget* parent);
void close_page_now();
bool g_reset_job = false, g_reopening = false;   // the restart under way belongs to a reset; the page is about to be opened again
std::string g_reopen_note;                        // what the page opened again says
const char kResetNoSound[] = "The settings are back to their starting values, but the sound output could not restart. ";   // as on Windows
gboolean reopen_page(gpointer parent)
{
    close_page_now();
    open_page(static_cast<GtkWidget*>(parent));
    g_reopening = false;
    if (g_page && !g_reopen_note.empty()) set_status(*g_page, g_reopen_note);
    g_reopen_note.clear();
    return G_SOURCE_REMOVE;
}
void post_job_finished();
void mark_job_started();
void reset_all_settings(Page& p)
{
    SonivoxLinuxOutput& sv = st().sonivox;
    if (sv.bank_loading()) { set_status(p, "A sound bank is still loading; reset again when it is done."); return; }
    GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(p.window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
        "Put every setting on this page back to its starting value?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "This covers volume, voices, voices per key, reverb, limiter, sound buffer, fixed delay, "
        "keep up under heavy load, the event buffer, the synthesizer queue and the performance and advanced settings. The sound bank and the recent banks stay.");
    gtk_window_set_title(GTK_WINDOW(d), "Reset all settings");
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_NO);
    const int answer = gtkui::run_tracked_dialog(d);
    gtk_widget_destroy(d);
    if (answer != GTK_RESPONSE_YES || g_page != &p || sv.bank_loading()) return;
    IniFile now, start;
    sv.save_settings(now);
    for (const char* k : { "sonivox.bank_mode", "sonivox.bank_path" }) start.set(k, now.get(k));
    for (int i = 0; i < 64; ++i) { const std::string k = "sonivox.recent." + std::to_string(i); const std::string v = now.get(k); if (!v.empty()) start.set(k, v); }
    sv.load_settings(start);
    std::string err;
    const bool sounds = sv.set_ahead_ms(sv.ahead_ms(), err);   // restarts the sound output (when running) with the restored buffer, delay and Keep up
    g_reopen_note = sounds ? std::string() : kResetNoSound + err;   // Windows says it, this page said nothing
    g_reopening = true;
    if (sv.begin_speed_change(sv.settings().mono.load(), sv.settings().rate16k.load(), post_job_finished) == SonivoxLinuxOutput::kRestartStarted) {
        mark_job_started();
        g_reset_job = true;
        g_reopen_note.clear();   // this restart starts the sound output too: job_finished() says how it went
    }
    save_settings();
    GtkWidget* parent = p.parent;
    g_idle_add(reopen_page, parent);
}

// project decision: loading SGM "causes the MIDIBottleneck Player UI to hang", reported on Windows; the Linux page
// did the same): a bank chosen here, and the restart "Mono" and "16,000 Hz" make (which loads the bank again), run on a thread of
// their own (SonivoxLinuxOutput::begin_bank_load, begin_speed_change), as on Windows since an earlier change/3. Meanwhile the status line says
// "Loading ..." and the bank controls and both boxes are greyed, so no second job can start beside it. The end is posted to the GTK
// main loop (g_idle_add, safe from any thread), so the choice is saved (and the page, when open, shows it) even when the page was
// closed during the load.
bool g_job_unanswered = false;   // a job started here has not reached job_finished() yet (SynthUi::finish_jobs at exit)

void set_bank_controls(Page& p)
{
    const bool idle = !st().sonivox.bank_loading();
    if (p.builtin) gtk_widget_set_sensitive(p.builtin, idle);
    if (p.open_dls) gtk_widget_set_sensitive(p.open_dls, idle);
    if (p.recent) gtk_widget_set_sensitive(p.recent, idle && !p.recent_paths.empty());
    for (GtkWidget* b : p.speed) if (b) gtk_widget_set_sensitive(b, idle);
    if (p.reset_button) gtk_widget_set_sensitive(p.reset_button, idle);   // as on Windows
}

gboolean job_finished(gpointer)
{
    g_job_unanswered = false;
    SonivoxLinuxOutput& sv = st().sonivox;
    const SonivoxLinuxOutput::BankLoadResult r = sv.bank_load_result();
    if (r.job == SonivoxLinuxOutput::kBankJob && r.ok) sv.bank_load_changed();   // the change callback select_dls_file calls, here on the main thread
    save_settings();
    const std::string trouble = r.ok ? std::string() : (g_reset_job ? kResetNoSound : "") + r.error;   //
    g_reset_job = false;
    if (g_reopening) g_reopen_note = trouble;   // the page of now closes in a moment
    if (!g_page) return G_SOURCE_REMOVE;
    Page& p = *g_page;
    if (r.job == SonivoxLinuxOutput::kBankJob) set_status(p, r.ok ? std::string("Sound bank loaded.") : "Could not load that file. " + r.error);
    else if (!r.ok) set_status(p, trouble);
    else if (sv.bank_mode() != SonivoxLinuxOutput::kBuiltIn) set_status(p, "Sound bank loaded.");
    fill_recent(p);
    set_bank_controls(p);
    refresh_page(p, true);
    return G_SOURCE_REMOVE;
}

void post_job_finished() { g_idle_add(job_finished, nullptr); }
void mark_job_started() { g_job_unanswered = true; }

void start_bank_load(Page& p, const std::string& path)
{
    if (!st().sonivox.begin_bank_load(path, post_job_finished)) {
        set_status(p, "A sound bank is still loading; choose again when it is done.");
        return;
    }
    g_job_unanswered = true;
    set_status(p, "Loading " + path.substr(path.find_last_of('/') + 1) + "\xE2\x80\xA6");
    set_bank_controls(p);   // (a load that could not get a thread has ended already: the posted end gives them back)
}

void show_voice_note(Page& p, int voices)
{
    // as on Windows, the note shows only for an extreme value ("notes sounding at once" is in the tooltip)
    set_markup_if_changed(p.voice_note, voices > kVoiceExtreme ? coloured("Extreme: this many voices can slow the PC down a lot. Use it only on a fast PC, for very dense songs.", kWarningColour) : std::string());
    if (gtk_widget_get_visible(p.voice_note) != (voices > kVoiceExtreme)) { gtk_widget_set_visible(p.voice_note, voices > kVoiceExtreme); queue_layout(p); }
    {   // the box's own text is in the warning colour for an extreme value, as on Windows (voice_row_text)
        GtkStyleContext* sc = gtk_widget_get_style_context(p.voice_combo);
        if (app::is_extreme(app::ExtremeBox::PcVoiceLimit, voices)) gtk_style_context_add_class(sc, "extreme-value");
        else gtk_style_context_remove_class(sc, "extreme-value");
    }
}

// Typed queue size: digits, with the thousands separators the event buffer box accepts (, . _ and spaces) skipped; -1 when not a number.
long parse_queue_size(const std::string& text)
{
    std::string digits;
    for (char c : text) {
        if (c >= '0' && c <= '9') digits += c;
        else if (c == ',' || c == ' ' || c == '_' || c == '.') continue;
        else return -1;
    }
    if (digits.empty() || digits.size() > 9) return -1;
    return std::strtol(digits.c_str(), nullptr, 10);
}

// the synthesizer queue row works as the event buffer row does. Apply is on only while the typed size is valid and differs
// from the saved one; while the typed size is invalid the line under the box gives the allowed range, in the same red as the event buffer row.
void update_queue_apply(Page& p)
{
    if (!p.queue_entry || !p.queue_apply) return;
    const std::string text = gtk_entry_get_text(GTK_ENTRY(p.queue_entry));
    const long v = parse_queue_size(text);
    const bool valid = v >= android::SynthSettings::kQueueMin && v <= android::SynthSettings::kQueueMax;
    gtk_widget_set_sensitive(p.queue_apply, valid && v != st().sonivox.queue_messages());
    if (!p.queue_line) return;
    if (!valid) {
        set_markup_if_changed(p.queue_line, coloured("Type a whole number for the synthesizer queue size, from " + synths::format_count(android::SynthSettings::kQueueMin) +
            " to " + synths::format_count(android::SynthSettings::kQueueMax) + ".", kBadColour));
        return;
    }
    const SonivoxLinuxOutput::Live& l = p.live;
    std::string q = "Synthesizer queue: at most " + synths::format_count(l.queue_size) + " messages waiting past their time";
    if (l.queue_wanted != 0 && l.queue_wanted != l.queue_size) q += " (not applied yet: " + synths::format_count(l.queue_wanted) + ")";
    set_markup_if_changed(p.queue_line, markup_escape(q));
}

// (project decision of 11-02, "with the limiter on, Level/Peak/"Limited buffers" show limiting, CLIP becomes LIMIT, and tap and hold
// apply to the limiter, on every platform"): what the meter counts and the highest level it shows, as on Windows.
uint64_t meter_count(const SonivoxLinuxOutput::Live& l) { return l.limiter_on ? l.s.limited_blocks : l.s.clipped_buffers; }
double meter_peak(const SonivoxLinuxOutput::Live& l) { return l.limiter_on ? std::max(l.peak_db, l.limit_peak_db) : l.peak_db; }

void refresh_page(Page& p, bool statistics = true)
{
    SonivoxLinuxOutput& sv = st().sonivox;
    p.live = sv.live();
    const SonivoxLinuxOutput::Live& l = p.live;
    set_text(GTK_LABEL(p.bank), l.bank);
    update_queue_apply(p);
    if (p.vol_scale && static_cast<int>(std::lround(gtk_range_get_value(GTK_RANGE(p.vol_scale)))) != l.volume_percent) {   // CLIP changed the volume
        p.filling = true;
        gtk_range_set_value(GTK_RANGE(p.vol_scale), l.volume_percent);
        p.filling = false;
    }
    // (project decision of 12-07): the level right
    // now on every update, as Windows (sonivox_panel.cpp) and Android (ClipMeterView) show it; no hold. PEAK and its mark on the
    // bar keep the highest level reached. The bar shows the same value.
    const int64_t now = now_us();
    p.shown_level = l.open ? l.level_db : -120.0;
    const double shown_level = p.shown_level;
    if (p.limiter_shown != (l.limiter_on ? 1 : 0)) {
        p.limiter_shown = l.limiter_on ? 1 : 0;
        p.bright_until_us = 0;
        p.last_clipped = l.open ? meter_count(l) : 0;
        set_tooltip(p.clip, l.limiter_on ? "Click LIMIT after a loud part: if the limiter had to turn the sound down, the volume goes down just enough that it no longer "
              "has to. A right-click does the same, but if nothing was limited, it sets the volume so that the loudest part is just below the maximum.\n\nWithout a mouse: press Tab until LIMIT has a frame around it. Space then works like a click, Shift+F10 like a right-click."
                                         : "Click CLIP after a loud part: if the sound was too loud and got distorted (clipped), the volume goes down just enough. "
              "A right-click does the same, but if nothing clipped, it sets the volume so that the loudest part is just below the maximum.\n\nWithout a mouse: press Tab until CLIP has a frame around it. Space then works like a click, Shift+F10 like a right-click.");
        if (AtkObject* a = gtk_widget_get_accessible(p.clip)) { atk_object_set_role(a, ATK_ROLE_PUSH_BUTTON); atk_object_set_name(a, l.limiter_on ? "LIMIT" : "CLIP"); }
    }
    const uint64_t count = l.open ? meter_count(l) : 0;
    const double peak = meter_peak(l);
    const bool clipped_now = count > 0;
    const std::string level = l.open ? level_text(shown_level) : "-- dB";
    set_markup_if_changed(p.level_label, "<small>LEVEL</small>  " + (shown_level > 0.05 ? coloured(level, kBadColour) : markup_escape(level)));
    set_markup_if_changed(p.peak_label, "<small>PEAK</small>  " + (l.open && peak > 0.05 ? coloured(peak_text(peak), kBadColour) : markup_escape(l.open ? peak_text(peak) : "-- dB")));
    set_markup_if_changed(p.clipped_label, "<small>" + upper_ascii(word(l.limiter_on ? app::UiWord::LimitedBlocks : app::UiWord::ClippedBlocks)) + "</small>  " + (clipped_now ? coloured(synths::format_count(count), kBadColour) : markup_escape(synths::format_count(count))));
    if (count > p.last_clipped) p.bright_until_us = now + 1000000;   // bright for 0.1 s from the refresh in which the count grew, then "hold" for a second
    p.last_clipped = count;
    // updated at the screen's rate, so the bar and CLIP are painted again only when what they show changed.
    const double bar_level = l.open ? shown_level : -1000.0, bar_peak = l.open ? peak : -1000.0;
    if (bar_level != p.bar_level || bar_peak != p.bar_peak) {
        p.bar_level = bar_level;
        p.bar_peak = bar_peak;
        gtk_widget_queue_draw(p.bar);
    }
    const int clip_state = (l.limiter_on ? 8 : 0) + (!l.open ? 0 : 1 + (clipped_now ? 1 : 0) + (now < p.bright_until_us - 900000 ? 4 : now < p.bright_until_us ? 2 : 0));
    if (clip_state != p.clip_state) {
        p.clip_state = clip_state;
        gtk_widget_queue_draw(p.clip);
    }
    // The figures follow the statistics rate (every update, or every second one on a tier that halves the statistics).
    const int64_t statistics_start = now_us();
    // the prominent figure: the render time as a share of the buffer, bold
    if (!statistics) {
    } else if (l.open) {
        char b[160];
        std::snprintf(b, sizeof(b), "Render time: %.0f %% of the buffer   (worst %.0f %%)", l.render_now_percent, l.render_worst_percent);
        const unsigned colour = l.render_worst_percent >= 100.0 ? kBadColour : (l.render_now_percent >= 60.0 ? kWarningColour : 0);
        set_markup_if_changed(p.render_label, coloured(b, colour, true));
        std::string note = l.note;
        if (l.ended) note += std::string(note.empty() ? "" : " ") + "The sound output stopped (the playback device was removed or changed). " + std::string(synths::SonivoxLinuxOutput::kReopenSentence);
        if (note != p.note_shown) {   // shown once when it changes (other messages may follow it), and taken away when it is over
            if (!note.empty()) set_status(p, note);
            else if (shown_text(p.note_shown) == gtk_label_get_text(GTK_LABEL(p.status))) set_status(p, "");
            p.note_shown = note;
        }
    } else {
        set_markup_if_changed(p.render_label, coloured("Render time: -   (shown while a song plays with the built-in synth)", 0x707070, true));
    }
    if (statistics && p.fig_labels.size() == static_cast<size_t>(kFigs)) {   // one label per figure, set only when it changed
        FigText t[kFigs];
        fig_texts(l, sv.messages_in(), sv.delay_ms(), t);
        for (int id = 0; id < kFigs; ++id) {
            if (!p.fig_labels[id]) continue;
            const std::string m = t[id].tone ? coloured(t[id].text, tone_colour(t[id].tone)) : markup_escape(t[id].text);
            if (m != p.fig_shown[id]) { gtk_label_set_markup(GTK_LABEL(p.fig_labels[id]), m.c_str()); p.fig_shown[id] = m; }
        }
    }
    if (statistics) live_display().page_statistics_cost(now_us() - statistics_start);
    // "Per-block time limit in Wait" counts only with When full = Wait while "Keep each audio block on time"
    // is off (that box wins); greyed otherwise, and it follows the saved setting (Reset all settings).
    if (p.wait_block) {
        const output::EventBufferSettings eb = sv.event_buffer();
        if ((gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(p.wait_block)) != FALSE) != eb.wait_block_limit) {
            p.filling = true;
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p.wait_block), eb.wait_block_limit);
            p.filling = false;
        }
        gtk_widget_set_sensitive(p.wait_block, eb.when_full == output::WhenFull::Wait && !eb.keep_block_on_time);
    }
    if (p.cheap_steal && (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(p.cheap_steal)) != FALSE) != sv.settings().cheap_steal_when_behind.load()) {   // follows the setting (Reset all settings)
        p.filling = true;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p.cheap_steal), sv.settings().cheap_steal_when_behind.load());
        p.filling = false;
    }
    if (p.steal_combo && gtk_combo_box_get_active(GTK_COMBO_BOX(p.steal_combo)) != sv.settings().steal_rule.load()) {   // follows the setting (Reset all settings)
        p.filling = true;
        gtk_combo_box_set_active(GTK_COMBO_BOX(p.steal_combo), sv.settings().steal_rule.load());
        p.filling = false;
    }
    if (p.buffer_follow) p.buffer_follow();
    // project decision): while another MIDI output is chosen, the page's settings and meter are greyed (GTK keeps each control's
    // own state underneath, so choosing the built-in synth again restores them) and the status line says so. The figures, the status
    // line and the buttons (Close) stay as they are.
    const bool unused = st().button != nullptr && !st().selected;
    static const char kNotInUse[] = "Not in use: the MIDI output is not the built-in synth (Sonivox). Choose \"Built-in synth (Sonivox)\" as the MIDI output to use these settings.";
    if (p.top && unused != p.unused_on) {
        p.unused_on = unused;
        // the pinned top (meter, volume, Limiter) and every settings group; the figures, status line and buttons stay
        gtk_widget_set_sensitive(p.top, !unused);
        for (GtkWidget* w : p.groups) gtk_widget_set_sensitive(w, !unused);
        if (unused) set_status(p, kNotInUse);
        else if (std::strcmp(gtk_label_get_text(GTK_LABEL(p.status)), kNotInUse) == 0) set_status(p, "");
    }
}

// the desktop's theme is a dark one (its text is light)
bool light_text(GtkWidget* w)
{
    GdkRGBA c;
    gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &c);
    return c.red * 0.3 + c.green * 0.6 + c.blue * 0.1 > 0.5;
}

void draw_bar(Page& p, cairo_t* cr, GtkWidget* w)
{
    const double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    // the track
    rounded_rect(cr, 0.5, 0.5, W - 1, H - 1, 4);
    cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.12);
    cairo_fill_preserve(cr);
    cairo_save(cr);
    cairo_clip(cr);
    const double shown = p.shown_level;
    const double frac = p.live.open ? fraction_of_db(shown) : 0.0;
    if (frac > 0) {
        cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, W, 0);   // one gradient over the whole width, so a colour stays where it is
        auto stop = [&](double at, unsigned rgb) { cairo_pattern_add_color_stop_rgb(g, at, ((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0); };
        stop(0.0, 0x41A55A); stop(0.30, 0x41A55A); stop(0.65, 0xD79B23); stop(0.92, 0xD24646); stop(1.0, 0xD24646);
        cairo_set_source(cr, g);
        cairo_rectangle(cr, 0, 0, W * frac, H);
        cairo_fill(cr);
        cairo_pattern_destroy(g);
    }
    const double peak = meter_peak(p.live);
    if (p.live.open && peak > -60.0) {   // a thin mark where the highest level reached
        const double pf = fraction_of_db(std::min(peak, 0.0));
        if (peak > 0.05) set_rgb(cr, 0xC81E1E); else { const double g = light_text(w) ? 0.85 : 0.25; cairo_set_source_rgba(cr, g, g, g, 0.9); }
        cairo_rectangle(cr, std::min(W - 2, W * pf), 0, 2, H);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    rounded_rect(cr, 0.5, 0.5, W - 1, H - 1, 4);
    cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.9);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

void draw_clip(Page& p, cairo_t* cr, GtkWidget* w)
{
    const double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    const bool counted = p.live.open && meter_count(p.live) > 0;
    const int64_t now = now_us();
    const bool bright = p.live.open && now < p.bright_until_us - 900000;      // the refresh(es) in which the count grew
    const bool hold = !bright && now < p.bright_until_us;                       // for one second after
    rounded_rect(cr, 1, 1, W - 2, H - 2, 4);
    if (bright) set_rgb(cr, 0xD24646);
    else if (hold) set_rgb(cr, 0xD24646, 0.25);
    else cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.12);
    cairo_fill_preserve(cr);
    if (bright) cairo_set_source_rgba(cr, 0, 0, 0, 0);
    else if (counted || hold) set_rgb(cr, 0xD24646);
    else cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.9);
    cairo_set_line_width(cr, (counted && !bright) ? 2.0 : 1.0);   // the outline stays red (2 px) while the count of clipped buffers is above 0
    if (!bright) cairo_stroke(cr); else cairo_new_path(cr);
    PangoLayout* layout = gtk_widget_create_pango_layout(w, p.live.limiter_on ? "LIMIT" : "CLIP");
    PangoFontDescription* fd = pango_font_description_new();
    pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    if (bright) cairo_set_source_rgb(cr, 1, 1, 1);
    else if (counted || hold) set_rgb(cr, 0xD24646);
    else { const double g = light_text(w) ? 0.75 : 0.35; cairo_set_source_rgba(cr, g, g, g, 1); }
    cairo_move_to(cr, (W - tw) / 2.0, (H - th) / 2.0);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
    if (gtk_widget_has_visible_focus(p.clip)) gtk_render_focus(gtk_widget_get_style_context(p.clip), cr, 3, 3, W - 6, H - 6);   // LINREST
}

void finish_clip_action(Page& p, const std::string& text)
{
    set_status(p, text);
    save_settings();
    refresh_page(p);
}

int g_saved_w = 0, g_saved_h = 0;   // the page's size when it was last closed (0 = not yet). LINREST: in design units, so it fits at every scale

// LINREST: the least size of the window: one column (at least 380 design units, or the widest row) beside the scroll bar, and the pinned
// top and bottom with 300 px (scaled) of the middle, so the page can shrink and scroll but never down to a strip.
void set_least_size(Page& p)
{
    const ScaleStyle& scale = ScaleStyle::instance();
    int need = scale.px(380);
    for (GtkWidget* g : p.groups) { int mn = 0, nat = 0; gtk_widget_get_preferred_width(g, &mn, &nat); need = std::max(need, mn); }
    int top_min = 0, top_nat = 0, foot_min = 0, foot_nat = 0, st_min = 0, st_nat = 0;
    gtk_widget_get_preferred_height(p.top, &top_min, &top_nat);
    gtk_widget_get_preferred_height_for_width(p.foot_rows[0], need, &foot_min, &foot_nat);
    gtk_widget_get_preferred_height_for_width(p.status, need, &st_min, &st_nat);
    GdkGeometry geo = {};
    p.least_w = geo.min_width = need + 24 + scale.px(20);
    p.least_h = geo.min_height = std::min(p.room_h, top_nat + foot_nat + st_nat + scale.px(300) + 24 + 30);   // never more than the screen has
    gtk_window_set_geometry_hints(GTK_WINDOW(p.window), nullptr, &geo, GDK_HINT_MIN_SIZE);
}

// The window's size in pixels for its size in design units.
void window_size(const Page& p, int& w, int& h)
{
    const ScaleStyle& scale = ScaleStyle::instance();
    w = std::max(p.least_w, scale.px(p.design_w));
    h = std::max(p.least_h, std::min(scale.px(p.design_h), p.room_h));
}

// Reads the size the user gave the window (at the scale it was laid out for). A size that is only the least size, or the screen's, is not the user's.
void read_window_size(Page& p)
{
    int w = 0, h = 0;
    gtk_window_get_size(GTK_WINDOW(p.window), &w, &h);
    if (w <= 0 || h <= 0 || !p.settled) return;
    if (std::abs(w - p.shown_w) > 2) p.design_w = w * 100 / p.percent;
    if (std::abs(h - p.shown_h) > 2) p.design_h = h * 100 / p.percent;
}

// The size the window really got (GTK can make it wider than asked for): only a later change is the user's.
void settle_size(Page& p)
{
    static guint waiting = 0;
    if (waiting) g_source_remove(waiting);
    p.settled = false;
    waiting = g_timeout_add(400, [](gpointer) -> gboolean {
        waiting = 0;
        if (g_page) { gtk_window_get_size(GTK_WINDOW(g_page->window), &g_page->shown_w, &g_page->shown_h); g_page->settled = true; }
        return G_SOURCE_REMOVE;
    }, nullptr);
}

void set_light_size(Page& p)
{
    int text_h = 16;
    PangoLayout* layout = gtk_widget_create_pango_layout(p.window, "CLIP");
    PangoFontDescription* fd = pango_font_description_new();
    pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    pango_layout_get_pixel_size(layout, nullptr, &text_h);
    g_object_unref(layout);
    gtk_widget_set_size_request(p.bar, 100, text_h + 8);
    gtk_widget_set_size_request(gtk_bin_get_child(GTK_BIN(p.clip)), ScaleStyle::instance().px(64), text_h + 8);
}

// The Application scale changed and its new letters are in force: the open window keeps the size the user gave it, at the new scale.
void rescale_page()
{
    if (!g_page) return;
    Page& p = *g_page;
    const ScaleStyle& scale = ScaleStyle::instance();
    if (p.percent == scale.percent()) return;
    p.percent = scale.percent();
    gtkui::rescale_design_sizes(p.window);
    set_light_size(p);
    set_least_size(p);
    window_size(p, p.shown_w, p.shown_h);
    p.layout_dirty = true;
    layout_columns(p, p.shown_w - 24);   // the columns for the new width first: the old ones would keep the window wide
    gtk_window_resize(GTK_WINDOW(p.window), p.shown_w, p.shown_h);
    settle_size(p);
}

void close_page_now()
{
    if (!g_page) return;
    Page* p = g_page;
    g_page = nullptr;
    live_display().detach_page(p->live_page);
    if (p->window) {
        GtkWidget* w = p->window;
        p->window = nullptr;
        // (Windows save_window_rect: the window's size is remembered): the page opens again at the size it had, also
        // after Reset all settings (it opened at its default size); kept for the run and in the synth settings file (sonivox.window_w/_h).
        if (gtk_widget_get_mapped(w)) {
            p->window = w;
            read_window_size(*p);
            p->window = nullptr;
            const int percent = p->percent, ww = (p->design_w * percent + 50) / 100, wh = (p->design_h * percent + 50) / 100;   // rounded, here and when read: else a pixel was lost at every closing
            if (ww > 0 && wh > 0) {
                g_saved_w = p->design_w; g_saved_h = p->design_h;
                save_page_values({ { "sonivox.window_w", ww }, { "sonivox.window_h", wh }, { "sonivox.window_scale", percent } });
            }
        }
        gtk_widget_destroy(w);
    }
    delete p;
}

GtkWidget* grid_label(const char* text, float xalign = 0.0f)
{
    GtkWidget* l = make_label(text, xalign);
    return l;
}

void open_page(GtkWidget* parent)
{
    if (g_page) {
        gtk_window_present(GTK_WINDOW(g_page->window));
        return;
    }
    g_page = new Page();
    Page& p = *g_page;
    State& s = st();
    SonivoxLinuxOutput& sv = s.sonivox;
    p.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(p.window), "Built-in synth (Sonivox)");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(p.window), GTK_WINDOW(parent));
    p.parent = parent;
    gtk_container_set_border_width(GTK_CONTAINER(p.window), 12);
    // the window never grows past the monitor's work area (the page scrolls inside), and Escape closes it, as on Windows.
    connect_event(p.window, "key-press-event", [](GdkEvent* e) {
        if (reinterpret_cast<GdkEventKey*>(e)->keyval != GDK_KEY_Escape) return false;
        if (g_page) {   // Escape in a box being typed in undoes the typing and keeps the page (Windows: controls_input.cpp abandon_typing)
            GtkWidget* f = gtk_window_get_focus(GTK_WINDOW(g_page->window));
            gtkui::ScrubEntry* se = f ? static_cast<gtkui::ScrubEntry*>(g_object_get_data(G_OBJECT(f), "midibn-scrub")) : nullptr;
            if (se && se->typing) return false;
        }
        g_idle_add(+[](gpointer) -> gboolean { close_page_now(); return G_SOURCE_REMOVE; }, nullptr);
        return true;
    });
    connect_delete(p.window, [] { close_page_now(); return true; });   // the page object goes; GTK must not destroy the window a second time

    // project decision, the Windows window): the meter, volume and Limiter pinned at the top; the last
    // message and the buttons pinned at the bottom; the middle scrolls: the settings groups in 1 to 3 columns, the status line, then the
    // figure groups in the same columns (layout_columns). The window is resizable both ways and opens two columns wide, never taller than
    // the monitor's work area.
    const ScaleStyle& scale = ScaleStyle::instance();
    GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(p.window), outer);
    p.top = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_pack_start(GTK_BOX(outer), p.top, FALSE, FALSE, 0);
    GtkWidget* top_meter = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);   // filled by the level meter below
    gtk_box_pack_start(GTK_BOX(p.top), top_meter, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);   // the scrolling middle
    gtkui::set_design_gap(box, 12);
    p.box = box;   //
    {
        GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
        p.scroller = scroller;
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroller), GTK_SHADOW_NONE);
        gtk_widget_set_vexpand(scroller, TRUE);
        gtk_container_add(GTK_CONTAINER(scroller), box);
        gtk_box_pack_start(GTK_BOX(outer), scroller, TRUE, TRUE, 0);
        g_signal_connect(scroller, "size-allocate", G_CALLBACK(+[](GtkWidget*, GdkRectangle*, gpointer) { if (g_page) queue_layout(*g_page, false); }), nullptr);
        int wa_h = 900;
        GdkDisplay* display = gdk_display_get_default();
        GdkMonitor* mon = nullptr;
        if (parent && gtk_widget_get_window(parent)) mon = gdk_display_get_monitor_at_window(display, gtk_widget_get_window(parent));
        if (!mon) mon = gdk_display_get_primary_monitor(display);
        if (!mon && gdk_display_get_n_monitors(display) > 0) mon = gdk_display_get_monitor(display, 0);
        if (mon) { GdkRectangle wa; gdk_monitor_get_workarea(mon, &wa); wa_h = wa.height; }
        // less the title bar and frame of the window manager (about 70)
        p.percent = scale.percent();
        p.room_h = std::max(300, wa_h - 70);
        if (g_saved_w <= 0 && !st().ini_path.empty()) {   // the size of the last closing, from an earlier run
            IniFile ini; ini.load(st().ini_path);
            g_saved_w = ini.get_int("sonivox.window_w", 0, 0, 100000); g_saved_h = ini.get_int("sonivox.window_h", 0, 0, 100000);
            const int at = ini.get_int("sonivox.window_scale", p.percent, 1, 1000);   // LINREST: the scale it was saved at (older files: not known, taken as this one)
            g_saved_w = (g_saved_w * 100 + at / 2) / at; g_saved_h = (g_saved_h * 100 + at / 2) / at;
        }
        if (g_saved_w >= 380 && g_saved_h >= 200) { p.design_w = g_saved_w; p.design_h = g_saved_h; p.room_h = wa_h - 40; }
        // first opening 560 x 720 design units as Windows (sonivox_panel.cpp, "First opening: 560 wide and 720 high"); was 860 x 820
    }
    GtkWidget* settings_cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget* figure_cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    for (GtkWidget* row : { settings_cols, figure_cols }) { gtk_widget_set_halign(row, GTK_ALIGN_START); gtkui::set_design_gap(row, 14); }
    for (int c = 0; c < 3; ++c) {
        p.cols[c] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        p.fcols[c] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtkui::set_design_gap(p.cols[c], 12);
        gtkui::set_design_gap(p.fcols[c], 12);
        gtk_box_pack_start(GTK_BOX(settings_cols), p.cols[c], FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(figure_cols), p.fcols[c], FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(box), settings_cols, FALSE, FALSE, 0);
    // a settings group: its heading (none for the bank rows) and its rows; it goes into a column at layout
    auto group = [&p](const std::string& heading) {
        GtkWidget* g = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        if (!heading.empty()) {
            GtkWidget* t = gtk_label_new(nullptr);
            gtk_label_set_markup(GTK_LABEL(t), ("<b>" + markup_escape(heading) + "</b>").c_str());
            gtk_widget_set_halign(t, GTK_ALIGN_START);
            gtk_box_pack_start(GTK_BOX(g), t, FALSE, FALSE, 0);
        }
        gtk_box_pack_start(GTK_BOX(p.cols[0]), g, FALSE, FALSE, 0);
        p.groups.push_back(g);
        return g;
    };
    GtkWidget* g_bank = group("");
    GtkWidget* g_voices = group(word(app::UiWord::GroupVoices));
    GtkWidget* g_sound = group("SOUND");
    GtkWidget* g_queue = group(word(app::UiWord::GroupQueue));
    GtkWidget* g_event = group("EVENT BUFFER");
    auto pack = [](GtkWidget* g, GtkWidget* w) { gtk_box_pack_start(GTK_BOX(g), w, FALSE, FALSE, 0); };

    // ---- sounds
    GtkWidget* sounds = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(sounds), 6);
    gtk_grid_set_column_spacing(GTK_GRID(sounds), 8);
    pack(g_bank, sounds);
    gtk_grid_attach(GTK_GRID(sounds), grid_label("Sounds in use:"), 0, 0, 1, 1);
    p.bank = grid_label("");
    {
        PangoAttrList* attrs = pango_attr_list_new();
        pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
        gtk_label_set_attributes(GTK_LABEL(p.bank), attrs);
        pango_attr_list_unref(attrs);
        gtk_label_set_ellipsize(GTK_LABEL(p.bank), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(p.bank, TRUE);
    }
    gtk_grid_attach(GTK_GRID(sounds), p.bank, 1, 0, 3, 1);
    GtkWidget* builtin = gtk_button_new_with_label("Built-in sounds");
    GtkWidget* open_dls = gtk_button_new_with_label("Open soundfont\xE2\x80\xA6");   //
    GtkWidget* sound_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(sound_buttons), builtin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sound_buttons), open_dls, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(sounds), sound_buttons, 1, 1, 3, 1);
    GtkWidget* recent_label = grid_label("Recent banks:");
    gtk_grid_attach(GTK_GRID(sounds), recent_label, 0, 2, 1, 1);
    p.recent = gtk_combo_box_text_new();
    gtk_label_set_mnemonic_widget(GTK_LABEL(recent_label), p.recent);
    attach_type_ahead(p.recent);
    gtk_widget_set_hexpand(p.recent, TRUE);
    {   // a long path is shortened in the middle, so the list fits a column (its full text stays in the open list's lines)
        GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(p.recent));
        for (GList* c = cells; c; c = c->next) g_object_set(c->data, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, "width-chars", 12, nullptr);
        g_list_free(cells);
    }
    gtk_grid_attach(GTK_GRID(sounds), p.recent, 1, 2, 3, 1);
    set_tooltip(p.recent, "Soundfonts and sound banks you opened before. Choose one to use it again.");
    set_tooltip(builtin, "Uses the instrument sounds that come with the player.");
    set_tooltip(open_dls, "Any DLS sound bank, SF2 or SFZ soundfont can be opened; the file is read where it is and is never copied or changed. You can also drag a soundfont file into this window.");
    fill_recent(p);

    // ---- volume, limiter, keep up
    GtkWidget* vol = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(vol), grid_label("Volume:"), FALSE, FALSE, 0);
    p.vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 200, 1);
    gtk_scale_set_draw_value(GTK_SCALE(p.vol_scale), TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(p.vol_scale), GTK_POS_RIGHT);
    gtk_range_set_value(GTK_RANGE(p.vol_scale), sv.settings().volume_percent.load());
    gtk_scale_add_mark(GTK_SCALE(p.vol_scale), 100, GTK_POS_BOTTOM, nullptr);
    gtk_widget_set_hexpand(p.vol_scale, TRUE);
    gtk_box_pack_start(GTK_BOX(vol), p.vol_scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(p.top), vol, FALSE, FALSE, 0);
    gtk_scale_set_digits(GTK_SCALE(p.vol_scale), 0);
    g_signal_connect(p.vol_scale, "format-value", G_CALLBACK(+[](GtkScale*, gdouble v, gpointer) -> gchar* { return g_strdup_printf("%d %%", static_cast<int>(std::lround(v))); }), nullptr);
    set_tooltip(p.vol_scale, "How loud the synth is, from 0 to 200 percent; 100 leaves the sound unchanged.");
    connect(p.vol_scale, "value-changed", [&p] {
        if (p.filling) return;
        st().sonivox.set_volume(static_cast<int>(std::lround(gtk_range_get_value(GTK_RANGE(p.vol_scale)))));
        save_settings();
    });
    GtkWidget* checks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    GtkWidget* limiter = gtk_check_button_new_with_label("Limiter");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(limiter), sv.settings().limiter_on.load());
    connect(limiter, "toggled", [limiter] { st().sonivox.settings().set_limiter_on(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(limiter))); save_settings(); });
    set_tooltip(limiter, "Turns very loud sound down smoothly instead of letting it distort.");
    gtk_box_pack_start(GTK_BOX(checks), limiter, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(p.top), checks, FALSE, FALSE, 0);

    // ---- "Stop and jump" (project decision "Advanced settings to add" item 5): read by the audio thread at every block
    // the last row of EVENT BUFFER, as on Windows; packed after the event buffer's rows)
    GtkWidget* stop_row = nullptr;
    {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_pack_start(GTK_BOX(row), grid_label(word(app::UiWord::StopAndJump, ":").c_str()), FALSE, FALSE, 0);
        GtkWidget* combo = choice_box();
        for (const std::string& t : { choice(app::UiWord::StopAndJump, 0), choice(app::UiWord::StopAndJump, 1) }) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), t.c_str());
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), sv.settings().stop_cut.load() ? 0 : 1);
        connect(combo, "changed", [combo] {
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
            if (i < 0) return;
            st().sonivox.settings().set_stop_cut(i != 1);
            save_settings();
        });
        gtk_box_pack_start(GTK_BOX(row), combo, FALSE, FALSE, 0);
        stop_row = row;
        for (GtkWidget* w : { row, combo }) set_tooltip(w, word(app::UiWord::StopAndJumpHelp) + " The reverb dies away on its own either way.");
    }

    // ---- voice limit
    GtkWidget* voices = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(voices), grid_label(word(app::UiWord::VoiceLimit, ":").c_str()), FALSE, FALSE, 0);
    {
        // a scrub-or-type box with the list of common values, applied at once (Windows: count_field, 128 wide)
        const int cur = sv.settings().voice_limit.load();
        const int64_t vmax = std::max(1, SonivoxLinuxOutput::max_voices());
        gtkui::ScrubEntry* vse = scrub_box(cur, 1, vmax, 128, vmax - 1 > 200, [vmax](int64_t now) {
            return app::common_values(app::CommonBox::VoiceLimit, 1, vmax, android::SynthSettings::kDefaultVoicesPc, now);
        }, [&p](int64_t v) {
            if (p.filling) return;
            st().sonivox.settings().set_voice_limit(static_cast<int>(v));
            show_voice_note(p, static_cast<int>(v));
            save_settings();
        });
        vse->show_value();
        p.voice_combo = vse->entry;
        gtk_box_pack_start(GTK_BOX(voices), p.voice_combo, FALSE, FALSE, 0);
        p.voice_note = grid_label("");
        wrap_text(p.voice_note);   // wraps to the column, below the row as on Windows
        gtk_widget_set_no_show_all(p.voice_note, TRUE);
        for (GtkWidget* w : { voices, p.voice_combo }) set_tooltip(w, "How many notes can sound at once. A higher limit cuts off fewer notes in busy songs but needs a faster PC. Drag to change, click to type, double-click for common values.");
        show_voice_note(p, cur);
    }
    pack(g_voices, voices);
    pack(g_voices, p.voice_note);
    {   // "Automatic voice limit" (project decision of 12-10: a default-off tick box in all synths; label: the recommended option of
        // QUESTIONS.md "Automatic voice limit", still open with the user, so the words are kept in this one place)
        GtkWidget* autov = gtk_check_button_new_with_label("Automatic voice limit");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(autov), sv.settings().auto_voices.load());
        connect(autov, "toggled", [autov] {
            st().sonivox.settings().set_auto_voices(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(autov)) != FALSE);
            save_settings();
        });
        set_tooltip(autov, "When the PC falls behind, the voice limit is lowered for a while (oldest notes end); it rises again up to your Voice limit.");
        pack(g_voices, autov);
    }

    // ---- "Voices per key" (project decision of 11-20): list 1, 2, 4, 8, 16, No limit (default, stored 0), Custom... (a box for 1 to 65535)
    {
        // the same scrub-or-type box as Windows (0 to 65535, 0 shows "No limit"; list 1, 2 (default),
        // 4, 8, 16, No limit; 128 wide; no log feel), in place of the list with a separate Custom box
        const std::string tip = word(app::UiWord::VoicesPerKeyHelp);
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* lab = grid_label(word(app::UiWord::VoicesPerKey, ":").c_str());
        gtk_box_pack_start(GTK_BOX(row), lab, FALSE, FALSE, 0);
        gtkui::ScrubEntry* kse = scrub_box(sv.settings().same_key_limit.load(), 0, 65535, 128, false, [](int64_t) {
            std::vector<app::CommonEntry> list;
            for (int64_t v : { 1, 2, 4, 8, 16, 0 }) {
                app::CommonEntry e;
                e.value = v;
                e.is_default = v == android::SynthSettings::kDefaultSameKey;
                e.label = (v == 0 ? std::string("No limit") : std::to_string(v)) + (e.is_default ? " (default)" : "");
                list.push_back(e);
            }
            return list;
        }, [](int64_t v) {
            st().sonivox.settings().set_same_key_limit(static_cast<int>(v));
            save_settings();
        });
        kse->to_text = [](int64_t v) { return v == 0 ? std::string("No limit") : std::to_string(v); };
        kse->from_text = [](const std::string& t, int64_t& v) {
            std::string a;
            for (char c : t) if (c != ' ' && c != ',') a += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (a == "nolimit" || a == "none") { v = 0; return true; }
            if (!digits_value(a, v)) return false;
            v = std::min<int64_t>(v, 65535);   // held at 65535, as Windows' self-check expects
            return true;
        };
        kse->show_value();
        gtk_box_pack_start(GTK_BOX(row), kse->entry, FALSE, FALSE, 0);
        for (GtkWidget* w : { row, lab, kse->entry }) gtk_widget_set_tooltip_text(w, tip.c_str());
        pack(g_voices, row);
    }

    // ---- reverb
    GtkWidget* reverb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(reverb), grid_label("Reverb:"), FALSE, FALSE, 0);
    {
        GtkWidget* combo = choice_box();
        for (const char* t : { "Off", "Large hall", "Hall", "Chamber", "Room" }) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), t);
        const bool on = sv.settings().reverb_on.load();
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), on ? sv.settings().reverb_preset.load() + 1 : 0);
        gtk_box_pack_start(GTK_BOX(reverb), combo, FALSE, FALSE, 0);
        set_tooltip(combo, "Reverb makes the sound roomier, as if it were played in a room or a hall. Off gives a drier sound.");
        p.amount_label = grid_label("Amount:");
        gtk_box_pack_start(GTK_BOX(reverb), p.amount_label, FALSE, FALSE, 0);
        // "turn the reverb amount into a scrub/type/dropdown beside the reverb off/on"): percent, 0 to 100, with the
        // list of common amounts (default 85); 82 wide; greyed while Reverb is Off (Windows: count_field)
        gtkui::ScrubEntry* ase = scrub_box(sv.settings().reverb_amount.load(), 0, 100, 82, false, [](int64_t now) {
            return app::common_values(app::CommonBox::ReverbAmount, 0, 100, 85, now);
        }, [](int64_t v) {
            st().sonivox.settings().set_reverb_amount(static_cast<int>(v));
            save_settings();
        });
        ase->show_value();
        p.amount_scale = ase->entry;
        for (GtkWidget* w : { p.amount_label, p.amount_scale }) set_tooltip(w, "How much reverb is mixed in, in percent (0 to 100). Drag to change, click to type, double-click for common values.");
        gtk_widget_set_sensitive(p.amount_scale, on);
        gtk_widget_set_sensitive(p.amount_label, on);
        gtk_box_pack_start(GTK_BOX(reverb), p.amount_scale, FALSE, FALSE, 0);
        connect(combo, "changed", [&p, combo] {
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
            if (i < 0) return;
            st().sonivox.settings().set_reverb_on(i > 0);
            if (i > 0) st().sonivox.settings().set_reverb_preset(i - 1);
            gtk_widget_set_sensitive(p.amount_scale, i > 0);
            gtk_widget_set_sensitive(p.amount_label, i > 0);
            save_settings();
        });
    }
    pack(g_sound, reverb);

    // ---- sound buffer and fixed delay
    GtkWidget* buffers = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(buffers), grid_label("Sound buffer:"), FALSE, FALSE, 0);
    {
        // the scrub-or-type box with the list of common values (as Windows' SynthForm::ms_box; the engine takes 20 to
        // 500 ms). Changing it restarts the sink, so a drag applies once when it ends.
        gtkui::ScrubEntry* se = gtkui::ms_box([] { return st().sonivox.ahead_ms(); }, 20, 500, 40, 110, [&p](const std::string& why) { set_status(p, why); }, [&p](int ms) {
            std::string err;
            const bool ok = st().sonivox.set_ahead_ms(ms, err);
            if (!ok) set_status(p, err);
            save_settings();
            return ok;
        }, p.buffer_follow);
        gtk_box_pack_start(GTK_BOX(buffers), se->entry, FALSE, FALSE, 0);
        // set_ahead_ms restarts the sink (the grey "restarts sound" note and the help are in the tooltip)
        for (GtkWidget* w : { buffers, se->entry }) set_tooltip(w, "How much sound is prepared ahead. A smaller buffer makes notes sound sooner but needs a faster PC; if the sound crackles, choose a larger one. Changing it restarts the sound. Drag to change, click to type, double-click for common values.");
        GtkWidget* automatic = gtk_check_button_new_with_label("Automatic");   // the words of the Windows page
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(automatic), sv.auto_buffer());
        connect(automatic, "toggled", [automatic] { st().sonivox.set_auto_buffer(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(automatic)) != FALSE); });   // (saves through the change callback)
        name_control(automatic, "Automatic sound buffer");
        set_tooltip(automatic, "Raises the Sound buffer by itself when the sound keeps breaking up, one step at a time up to 300 ms. Each step stops the sound for a moment. It never lowers the value; you can always set it yourself.");
        gtk_box_pack_start(GTK_BOX(buffers), automatic, FALSE, FALSE, 0);
        pack(g_sound, buffers);
        buffers = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);   // the Fixed delay row
        gtk_box_pack_start(GTK_BOX(buffers), grid_label(word(app::UiWord::FixedDelay, ":").c_str()), FALSE, FALSE, 0);
        GtkWidget* delay = choice_box();
        int dsel = 0;
        // a saved delay that is not one of the list's own (40 ms) has its own line; the list showed the next lower one.
        std::vector<int> delays(std::begin(kDelayValues), std::end(kDelayValues));
        const auto place = std::lower_bound(delays.begin(), delays.end(), sv.delay_ms());
        if (place == delays.end() || *place != sv.delay_ms()) delays.insert(place, sv.delay_ms());
        for (size_t i = 0; i < delays.size(); ++i) {
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(delay), delays[i] == 0 ? "One buffer" : (std::to_string(delays[i]) + " ms").c_str());
            if (delays[i] == sv.delay_ms()) dsel = static_cast<int>(i);
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(delay), dsel);
        connect(delay, "changed", [&p, delay, delays] {
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(delay));
            if (i < 0) return;
            std::string err;
            if (!st().sonivox.set_delay_ms(delays[static_cast<size_t>(i)], err)) set_status(p, err);
            save_settings();
        });
        gtk_box_pack_start(GTK_BOX(buffers), delay, FALSE, FALSE, 0);
        for (GtkWidget* w : { buffers, delay }) set_tooltip(w, "Every note waits this long, so notes keep their exact spacing. Changing it restarts the sound.");   // set_delay_ms restarts the sink
    }
    pack(g_sound, buffers);
    {   // the "evenly later" catch-up beside the fixed delay (the same words as the Windows page); read by the
        // audio thread at every block, so a change takes effect at once. Ticked = 25 % per second, off by default.
        GtkWidget* catchup = gtk_check_button_new_with_label(word(app::UiWord::EvenCatchUp).c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(catchup), sv.settings().smooth_catchup_on());
        connect(catchup, "toggled", [catchup] {
            st().sonivox.settings().set_smooth_catchup_on(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(catchup)) != FALSE);
            save_settings();
        });
        set_tooltip(catchup, word(app::UiWord::EvenCatchUpHelp));
        gtk_widget_set_halign(catchup, GTK_ALIGN_START);
        pack(g_sound, catchup);
    }
    // project decision): "Mono (faster)" and
    // "16,000 Hz (faster, duller)" (provisional names, the same words as the Windows page). Each shows what plays now; untouched it stays
    // automatic (the processor class decides), a click stores on or off; set_speed restarts the synth with the other Sonivox build.
    for (int which = 0; which < 2; ++which) {
        GtkWidget* b = gtk_check_button_new_with_label(word(which == 0 ? app::UiWord::SonivoxMono : app::UiWord::SonivoxRate16k).c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), which == 0 ? sv.settings().mono_on() : sv.settings().rate16k_on());
        p.speed[which] = b;
        connect(b, "toggled", [&p, b, which] {
            if (p.filling) return;
            const int on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) != FALSE ? 1 : 0;
            SonivoxLinuxOutput& v = st().sonivox;
            // the restart (and its bank load) off the main thread; the setting is stored and saved at once
            const SonivoxLinuxOutput::RestartStart s = v.begin_speed_change(which == 0 ? on : v.settings().mono.load(), which == 1 ? on : v.settings().rate16k.load(), post_job_finished);
            if (s == SonivoxLinuxOutput::kRestartBusy) {   // (the boxes are greyed meanwhile, so only a toggle already queued gets here)
                set_status(p, "A sound bank is still loading; choose again when it is done.");
                p.filling = true;
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), which == 0 ? v.settings().mono_on() : v.settings().rate16k_on());   // shows the setting again
                p.filling = false;
                return;
            }
            save_settings();
            if (s != SonivoxLinuxOutput::kRestartStarted) return;
            g_job_unanswered = true;
            if (v.bank_mode() != SonivoxLinuxOutput::kBuiltIn) set_status(p, "Loading the sound bank\xE2\x80\xA6");
            set_bank_controls(p);
        });
        // LINTIPS: the shared text ends with "Untouched, it is on only on a 386 ... processor", which no computer with this player has
        std::string help = word(which == 0 ? app::UiWord::SonivoxMonoHelp : app::UiWord::SonivoxRate16kHelp);
        const size_t old_pcs = help.find("Untouched, ");
        if (old_pcs != std::string::npos) help = help.substr(0, old_pcs) + "Off by default.";
        set_tooltip(b, help);
        gtk_widget_set_halign(b, GTK_ALIGN_START);
        pack(g_sound, b);
    }

    // ---- the event buffer in front of the synth (the same words as the Windows page)
    {
        struct Ev {
            GtkWidget *size = nullptr, *apply = nullptr, *memory = nullptr, *verdict = nullptr, *full = nullptr, *limit = nullptr, *limit_label = nullptr, *limit_note = nullptr;
            GtkWidget *intake = nullptr, *step = nullptr, *step_unit = nullptr, *timing = nullptr, *ceiling = nullptr;
            // (P1-5): the Wait limit's tick box (unticked = no limit), the custom time box and its unit
            GtkWidget *limit_tick = nullptr, *custom = nullptr, *custom_unit = nullptr;
            uint32_t remembered_ms = output::EventBufferSettings::kDefaultWaitLimitMs;   // the limit ticking the box again restores
            bool custom_open = false;   // "Custom..." was picked
            // (project decision of 12-13): the Lateness limit of the Drop choices, in the Wait limit's place (one set shows)
            GtkWidget *late_tick = nullptr, *late_label = nullptr, *late = nullptr, *late_custom = nullptr, *late_unit = nullptr;
            uint32_t late_remembered_ms = output::EventBufferSettings::kLateDropTickMs;   // what ticking the box gives
            bool late_custom_open = false;
            bool showing = false;      // refresh() is setting the controls (their signals change nothing)
            // (P1-4): "Keep each audio block on time" and its note (every "When full" choice)
            GtkWidget *keep = nullptr, *keep_note = nullptr;
            std::function<void()> refresh;
        };
        static const output::WhenFull kFullOrder[5] = { output::WhenFull::Drop, output::WhenFull::DropOldest, output::WhenFull::KeepNoteOffs, output::WhenFull::DropOldestNotes, output::WhenFull::Wait };
        static const int kFullDefaultIndex = 1;   // Drop oldest events
        auto step_us = [](const char* text) -> uint32_t {   // "1", "1.83", "0,5" -> microseconds; 0 when outside 0.5 to 50 ms
            std::string t = text ? text : "";
            for (char& c : t) if (c == ',') c = '.';
            char* end = nullptr;
            const double ms = g_ascii_strtod(t.c_str(), &end);   // always "."; strtod wants "," where the desktop's language does
            if (t.empty() || (end && *end != 0) || ms < 0.5 || ms > 50.0) return 0;
            return static_cast<uint32_t>(ms * 1000.0 + 0.5);
        };
        const output::EventBufferSettings eb = sv.event_buffer();
        std::shared_ptr<Ev> ev = std::make_shared<Ev>();

        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(row), grid_label("Event buffer size:"), FALSE, FALSE, 0);
        // a scrub-or-type box (digits only, 86 wide, the log feel) with the list of common sizes; a dragged,
        // typed or picked size fills the box and still counts only at Apply (Windows synth_form.cpp)
        const int64_t ebmax = std::min<int64_t>(output::max_event_buffer_size(), 0x7FFFFFFF);
        gtkui::ScrubEntry* size_se = scrub_box(eb.size, 1, ebmax, 86, ebmax - 1 > 200, [ebmax](int64_t now) {
            return app::common_values(app::CommonBox::EventBufferSize, 1, ebmax, output::EventBufferSettings::kDefaultSize, now);
        }, nullptr);
        size_se->to_text = digits_text;
        size_se->from_text = digits_value;
        size_se->show_value();
        ev->size = size_se->entry;
        gtk_box_pack_start(GTK_BOX(row), ev->size, FALSE, FALSE, 0);
        GtkWidget* reset = gtk_button_new_with_label("Reset");
        ev->apply = gtk_button_new_with_label("Apply");
        gtk_box_pack_start(GTK_BOX(row), reset, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), ev->apply, FALSE, FALSE, 0);
        ev->memory = make_label("");
        gtk_box_pack_start(GTK_BOX(row), ev->memory, FALSE, FALSE, 0);
        // the explanations of the Windows page
        for (GtkWidget* w : { row, ev->size }) set_tooltip(w, "How many MIDI messages can wait for the synth. 4096 is the usual size; a larger one helps when very dense songs lose notes. "
              "One place always stays free, so 4096 holds 4095 messages, and sizes 1 and 2 both hold one. With \"Wait so nothing is "
              "missed\", a very small size slows the song down the most. Press Apply to use a new size, also while a song plays.");
        set_tooltip(reset, "Puts the usual size, 4096, in the box. Press Apply to use it.");
        set_tooltip(ev->apply, "Uses the size in the box, also while a song plays. The button is grey when that size is already in use or is not allowed.");
        set_tooltip(ev->memory, "How much memory this size takes. If it is an eighth of the computer's memory or more, you also see how much is left for the system. "
              "More than a quarter is not allowed.");
        pack(g_event, row);
        ev->verdict = make_label("");
        gtk_label_set_use_markup(GTK_LABEL(ev->verdict), TRUE);
        wrap_text(ev->verdict);   // wraps to the column instead of widening it
        pack(g_event, ev->verdict);

        GtkWidget* full_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(full_row), grid_label(word(app::UiWord::WhenFull, ":").c_str()), FALSE, FALSE, 0);
        ev->full = choice_box();
        for (const std::string& t : { choice(app::UiWord::WhenFull, 0), choice(app::UiWord::WhenFull, 1), choice(app::UiWord::WhenFull, 2), choice(app::UiWord::WhenFull, 3), choice(app::UiWord::WhenFull, 4) })
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ev->full), t.c_str());
        int fi = kFullDefaultIndex;
        for (int i = 0; i < 5; ++i) if (kFullOrder[i] == eb.when_full) fi = i;
        gtk_combo_box_set_active(GTK_COMBO_BOX(ev->full), fi);
        gtk_container_add(GTK_CONTAINER(full_row), ev->full);
        // the Wait limit / Lateness limit set on its own row under "When full", at the left edge, as Windows' compact
        // layout places it (synth_form.cpp add_event_buffer_controls: tick box at x 0 on the row below)
        GtkWidget* limit_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        // (P1-5, project decision of 11-09 settings review item 2): the same choice as Android: a tick box (unticked = no
        // limit), the list 0.5 s, 1 s, 2 s (default), 5 s, 10 s, Custom...; Custom... shows a box for any time from 50 ms to 10 s
        // (applied as soon as a valid number stands in it)
        if (eb.wait_limit_ms != 0) ev->remembered_ms = eb.wait_limit_ms;
        ev->limit_tick = gtk_check_button_new_with_label(word(app::UiWord::WaitLimit, ":").c_str());   // the words are the tick box's own, so a click on them ticks it
        gtk_box_pack_start(GTK_BOX(limit_row), ev->limit_tick, FALSE, FALSE, 0);
        ev->limit_label = gtk_bin_get_child(GTK_BIN(ev->limit_tick));
        ev->limit = choice_box();
        for (int k = 0; k <= output::kWaitLimitListCount; ++k) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ev->limit), choice(app::UiWord::WaitLimit, k).c_str());
        gtk_box_pack_start(GTK_BOX(limit_row), ev->limit, FALSE, FALSE, 0);
        ev->custom = gtk_entry_new();
        gtk_entry_set_width_chars(GTK_ENTRY(ev->custom), 6);
        gtk_entry_set_max_length(GTK_ENTRY(ev->custom), 5);
        digits_only(ev->custom);
        gtk_box_pack_start(GTK_BOX(limit_row), ev->custom, FALSE, FALSE, 0);
        ev->custom_unit = grid_label("ms (50 to 10000)");
        gtk_box_pack_start(GTK_BOX(limit_row), ev->custom_unit, FALSE, FALSE, 0);
        for (GtkWidget* w : { ev->limit_tick, ev->limit_label, ev->limit }) set_tooltip(w, "The longest the song is held each time the event buffer is full; after that the message is dropped and counted. Choose 0.5 s, 1 s, 2 s (the default), 5 s, 10 s or Custom... from 50 ms to 10 s. "
            "Untick the box for no limit. Stop, Pause and closing always end a wait at once.");
        for (GtkWidget* w : { ev->custom, ev->custom_unit }) set_tooltip(w, "The wait limit in milliseconds, from 50 to 10000. It is used as soon as you type a valid number.");
        gtk_widget_set_no_show_all(ev->custom, TRUE);
        gtk_widget_set_no_show_all(ev->custom_unit, TRUE);
        // (project decision of 12-13Wait limit" setting whenever a drop mode is
        // enabled (instead of showing but greying the wait limit setting)"): the Lateness limit, the same controls right after
        // the Wait limit's in the same row; refresh shows one set at a time (Wait: the Wait limit; a Drop choice: this one).
        if (eb.late_drop_ms != 0) ev->late_remembered_ms = eb.late_drop_ms;
        ev->late_tick = gtk_check_button_new_with_label(word(app::UiWord::LatenessLimit, ":").c_str());
        gtk_box_pack_start(GTK_BOX(limit_row), ev->late_tick, FALSE, FALSE, 0);
        ev->late_label = gtk_bin_get_child(GTK_BIN(ev->late_tick));
        ev->late = choice_box();
        for (int k = 0; k <= output::kLateDropListCount; ++k) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ev->late), choice(app::UiWord::LatenessLimit, k).c_str());
        gtk_box_pack_start(GTK_BOX(limit_row), ev->late, FALSE, FALSE, 0);
        ev->late_custom = gtk_entry_new();
        gtk_entry_set_width_chars(GTK_ENTRY(ev->late_custom), 6);
        gtk_entry_set_max_length(GTK_ENTRY(ev->late_custom), 5);
        digits_only(ev->late_custom);
        gtk_box_pack_start(GTK_BOX(limit_row), ev->late_custom, FALSE, FALSE, 0);
        ev->late_unit = grid_label("ms (10 to 10000)");
        gtk_box_pack_start(GTK_BOX(limit_row), ev->late_unit, FALSE, FALSE, 0);
        {
            const std::string late_tip = word(app::UiWord::LatenessLimitHelp);
            for (GtkWidget* w : { ev->late_tick, ev->late_label, ev->late }) gtk_widget_set_tooltip_text(w, late_tip.c_str());
            for (GtkWidget* w : { ev->late_custom, ev->late_unit }) gtk_widget_set_tooltip_text(w, "The lateness limit in milliseconds, from 10 to 10000. It is used as soon as you type a valid number.");
        }
        // refresh() decides which set shows (show_all leaves these alone)
        for (GtkWidget* w : { ev->limit_tick, ev->limit_label, ev->limit, ev->late_tick, ev->late_label, ev->late, ev->late_custom, ev->late_unit })
            gtk_widget_set_no_show_all(w, TRUE);
        ev->limit_note = gtk_label_new("");   // "Used only by Wait" while the Wait limit is greyed
        gtk_style_context_add_class(gtk_widget_get_style_context(ev->limit_note), "dim-label");
        gtk_container_add(GTK_CONTAINER(full_row), ev->limit_note);
        pack(g_event, full_row);
        pack(g_event, limit_row);
        // (P1-4, project decision of 11-18): "Keep each audio block on time", a tick box (:
        // every "When full" choice; its help is the tooltip, also on the note). The synth reads it at every block, also while playing.
        GtkWidget* keep_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        ev->keep = gtk_check_button_new_with_label(word(app::UiWord::KeepBlockOnTime).c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ev->keep), eb.keep_block_on_time);
        gtk_widget_set_tooltip_text(ev->keep, word(app::UiWord::KeepBlockOnTimeHelp).c_str());
        gtk_box_pack_start(GTK_BOX(keep_row), ev->keep, FALSE, FALSE, 0);
        ev->keep_note = gtk_label_new("");
        gtk_style_context_add_class(gtk_widget_get_style_context(ev->keep_note), "dim-label");
        gtk_widget_set_tooltip_text(ev->keep_note, word(app::UiWord::KeepBlockOnTimeHelp).c_str());   //
        gtk_box_pack_start(GTK_BOX(keep_row), ev->keep_note, FALSE, FALSE, 0);
        pack(g_event, keep_row);

        GtkWidget* intake_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(intake_row), grid_label(word(app::UiWord::TakeEvents, ":").c_str()), FALSE, FALSE, 0);
        ev->intake = choice_box();
        for (const std::string& t : { choice(app::UiWord::TakeEvents, 0, 0), choice(app::UiWord::TakeEvents, 1, 0), choice(app::UiWord::TakeEvents, 2, 0) + ", every" }) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ev->intake), t.c_str());
        gtk_combo_box_set_active(GTK_COMBO_BOX(ev->intake), static_cast<int>(eb.intake));
        gtk_box_pack_start(GTK_BOX(intake_row), ev->intake, FALSE, FALSE, 0);
        // a scrub-or-type box in milliseconds (0.5 to 50; the value is microseconds; the log feel; 56 wide) with
        // the list of common steps; a new step is applied as typing it is (the box's "changed" below; Windows)
        gtkui::ScrubEntry* step_se = scrub_box(eb.intake_step_us, output::EventBufferSettings::kStepMinUs, output::EventBufferSettings::kStepMaxUs, 56, true,
            [](int64_t now) {
                return app::common_values(app::CommonBox::EventBufferStepUs, output::EventBufferSettings::kStepMinUs, output::EventBufferSettings::kStepMaxUs,
                                          output::EventBufferSettings::kStepDefaultUs, now);
            }, nullptr);
        step_se->to_text = [](int64_t us) { return app::common_value_step_ms_text(us); };
        step_se->from_text = [step_us](const std::string& t, int64_t& us) { const uint32_t v = step_us(t.c_str()); us = v; return v != 0; };
        step_se->show_value();
        ev->step = step_se->entry;
        gtk_box_pack_start(GTK_BOX(intake_row), ev->step, FALSE, FALSE, 0);
        ev->step_unit = grid_label("ms (0.5 to 50)");
        gtk_box_pack_start(GTK_BOX(intake_row), ev->step_unit, FALSE, FALSE, 0);
        for (GtkWidget* w : { intake_row, ev->intake }) set_tooltip(w, "When the synth takes the waiting events out of the event buffer. Immediately is the usual choice. With Wait and a small "
              "buffer, \"Per audio block\" slows the song down much more. \"Steadily\" takes events at the interval you type, 0.5 to "
              "50 ms, and each time at most as many as the buffer can hold.");
        for (GtkWidget* w : { ev->step, ev->step_unit }) set_tooltip(w, "How often events are taken: every 0.5 to 50 ms. Used only with \"Steadily\".");
        pack(g_event, intake_row);

        GtkWidget* timing_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(timing_row), grid_label("Timing:"), FALSE, FALSE, 0);
        ev->timing = choice_box();
        for (const char* t : { "Even (default)", "Bursts" }) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ev->timing), t);
        gtk_combo_box_set_active(GTK_COMBO_BOX(ev->timing), eb.timing == output::EventTiming::Bursts ? 1 : 0);
        gtk_box_pack_start(GTK_BOX(timing_row), ev->timing, FALSE, FALSE, 0);
        for (GtkWidget* w : { timing_row, ev->timing }) set_tooltip(w, "How slowed-down music sounds. Even spreads its notes out evenly; Bursts plays all notes that were taken together at the same "
              "moment.");
        pack(g_event, timing_row);

        ev->ceiling = make_label("");
        gtk_label_set_use_markup(GTK_LABEL(ev->ceiling), TRUE);
        gtk_label_set_xalign(GTK_LABEL(ev->ceiling), 0.0f);
        pack(g_event, ev->ceiling);
        set_tooltip(ev->ceiling, "The most events the synth can take every second with these settings.");
        for (GtkWidget* w : { full_row, ev->full }) set_tooltip(w, "What happens when the event buffer is full. The two \"events\" choices are the fastest, but a note may keep sounding when far too much arrives at once. The two "
              "\"notes\" choices make sure that every note ends. \"Wait so nothing is missed\" slows the song down until the synth has room "
              "(Stop and Pause still work at once); a message is lost only if a wait passes the Wait limit. With Wait, a smaller buffer, "
              "\"Per audio block\" and \"Steadily\" slow the song down more.");
        wrap_text(ev->ceiling);
        gtk_widget_set_no_show_all(ev->keep_note, TRUE);   // the short grey note is in the tooltip, set by refresh

        Ev* e = ev.get();   // the function lives inside the structure it uses
        ev->refresh = [e, step_us] {
            const output::EventBufferSettings s = st().sonivox.event_buffer();
            const output::SizeVerdict v = output::judge_event_buffer_size(gtk_entry_get_text(GTK_ENTRY(e->size)));
            gtk_widget_set_sensitive(e->apply, v.applicable() && v.size != s.size);
            gtk_label_set_text(GTK_LABEL(e->memory), v.applicable() ? v.memory_text.c_str() : "");
            std::string say;
            if (v.level == output::SizeVerdict::Refuse) say = coloured(v.text, kBadColour);
            else if (v.level == output::SizeVerdict::Warn) say = coloured(v.text, kWarningColour);
            else if (v.size <= 1) say = coloured("Up to 1 event waits for the synth, the same as size 2. Largest size here: " + output::group_digits(output::max_event_buffer_size()) + ".", kWarningColour);
            else say = markup_escape("Up to " + output::group_digits(output::event_buffer_holds(v.size)) + (output::event_buffer_holds(v.size) == 1 ? " event waits" : " events wait") +
                                     " for the synth (one place stays free). Largest size here: " +
                                     output::group_digits(output::max_event_buffer_size()) + ".");
            set_markup_if_changed(e->verdict, say);
            {   // the typed size itself is orange at 1 or 2 (a size that is not a number keeps the usual text)
                GtkStyleContext* sc = gtk_widget_get_style_context(e->size);
                if (v.applicable() && app::is_extreme(app::ExtremeBox::EventBufferSize, v.size)) gtk_style_context_add_class(sc, "extreme-value");
                else gtk_style_context_remove_class(sc, "extreme-value");
            }
            const bool waits = s.when_full == output::WhenFull::Wait;
            // (P1-5): the tick box, the list (on the limit in use, or the remembered one while unticked), the custom box
            e->showing = true;
            if (s.wait_limit_ms != 0) e->remembered_ms = s.wait_limit_ms;
            const bool limited = s.wait_limit_ms != 0;
            if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(e->limit_tick)) != (limited ? TRUE : FALSE)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(e->limit_tick), limited);
            const int li = output::wait_limit_list_index(e->remembered_ms);
            const bool custom = e->custom_open || li >= output::kWaitLimitListCount;
            const int shown_index = custom ? output::kWaitLimitListCount : li;
            e->custom_open = custom;   // a page opened with a saved custom time shows the box, so typing in it must count
            if (gtk_combo_box_get_active(GTK_COMBO_BOX(e->limit)) != shown_index) gtk_combo_box_set_active(GTK_COMBO_BOX(e->limit), shown_index);
            if (!gtk_widget_has_focus(e->custom)) gtk_entry_set_text(GTK_ENTRY(e->custom), std::to_string(e->remembered_ms).c_str());
            gtk_widget_set_sensitive(e->limit_tick, waits);
            gtk_widget_set_sensitive(e->limit, waits && limited);
            gtk_widget_set_sensitive(e->limit_label, waits);
            gtk_widget_set_visible(e->custom, waits && custom);
            gtk_widget_set_visible(e->custom_unit, waits && custom);
            gtk_widget_set_sensitive(e->custom, waits && limited);
            // (project decision of 12-13): Wait shows the Wait limit; a Drop choice shows the Lateness limit in its place
            // (neither greyed), so the "Used only by Wait" note stays empty
            gtk_widget_set_visible(e->limit_tick, waits);
            gtk_widget_set_visible(e->limit_label, waits);
            gtk_widget_set_visible(e->limit, waits);
            if (s.late_drop_ms != 0) e->late_remembered_ms = s.late_drop_ms;
            const bool late_on = s.late_drop_ms != 0;
            if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(e->late_tick)) != (late_on ? TRUE : FALSE)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(e->late_tick), late_on);
            const int lli = output::late_drop_list_index(e->late_remembered_ms);
            const bool late_custom = e->late_custom_open || lli >= output::kLateDropListCount;
            const int late_shown = late_custom ? output::kLateDropListCount : lli;
            e->late_custom_open = late_custom;
            if (gtk_combo_box_get_active(GTK_COMBO_BOX(e->late)) != late_shown) gtk_combo_box_set_active(GTK_COMBO_BOX(e->late), late_shown);
            if (!gtk_widget_has_focus(e->late_custom)) gtk_entry_set_text(GTK_ENTRY(e->late_custom), std::to_string(e->late_remembered_ms).c_str());
            gtk_widget_set_visible(e->late_tick, !waits);
            gtk_widget_set_visible(e->late_label, !waits);
            gtk_widget_set_visible(e->late, !waits);
            gtk_widget_set_visible(e->late_custom, !waits && late_custom);
            gtk_widget_set_visible(e->late_unit, !waits && late_custom);
            gtk_widget_set_sensitive(e->late, late_on);
            gtk_widget_set_sensitive(e->late_custom, late_on);
            gtk_widget_set_sensitive(e->late_unit, late_on);
            gtk_label_set_text(GTK_LABEL(e->limit_note), "");
            // (P1-4); used with every "When full" choice; the note says what happens
            if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(e->keep)) != (s.keep_block_on_time ? TRUE : FALSE)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(e->keep), s.keep_block_on_time);

            gtk_label_set_text(GTK_LABEL(e->keep_note), waits ? "(the sound stays on time; the song slows down instead)" : "(the sound stays on time; what does not fit is dropped)");
            gtk_widget_set_tooltip_text(e->keep, (word(app::UiWord::KeepBlockOnTimeHelp) + "\n\n" + gtk_label_get_text(GTK_LABEL(e->keep_note))).c_str());   //
            e->showing = false;
            const bool steady = s.intake == output::IntakeMode::Steady;
            gtk_widget_set_sensitive(e->step, steady);
            gtk_widget_set_sensitive(e->step_unit, steady);
            output::EventBufferSettings c = s;
            if (v.applicable()) c.size = v.size;
            const uint32_t us = step_us(gtk_entry_get_text(GTK_ENTRY(e->step)));
            std::string line;
            if (steady && us == 0) line = coloured("Type a time from 0.5 to 50 ms.", kBadColour);
            else { if (steady) c.intake_step_us = us; line = markup_escape(output::describe_intake_ceiling(c)); }
            set_markup_if_changed(e->ceiling, line);
        };
        connect(ev->size, "changed", [ev] { ev->refresh(); });
        connect(reset, "clicked", [size_se] { size_se->commit(output::EventBufferSettings::kDefaultSize); });
        connect(ev->apply, "clicked", [ev] {
            const output::SizeVerdict v = output::judge_event_buffer_size(gtk_entry_get_text(GTK_ENTRY(ev->size)));
            if (!v.applicable()) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            s.size = v.size;
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
            if (st().sonivox.event_buffer().size != v.size)
                set_markup_if_changed(ev->verdict, coloured("There is not enough free memory for that size, so the earlier size stays.", kBadColour));
        });
        connect(ev->full, "changed", [ev] {
            output::EventBufferSettings s = st().sonivox.event_buffer();
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(ev->full));
            s.when_full = kFullOrder[i < 0 || i > 4 ? kFullDefaultIndex : i];
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->limit, "changed", [ev] {
            if (ev->showing) return;
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(ev->limit));
            if (i >= output::kWaitLimitListCount) {   // "Custom...": the box beside the list takes the time
                ev->custom_open = true;
                ev->refresh();
                gtk_widget_grab_focus(ev->custom);
                return;
            }
            ev->custom_open = false;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            s.wait_limit_ms = output::wait_limit_list_ms()[i < 0 ? 2 : i];
            ev->remembered_ms = s.wait_limit_ms;
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->limit_tick, "toggled", [ev] {   // (P1-5): unticked = no limit; ticking again restores the remembered limit
            if (ev->showing) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            const bool on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ev->limit_tick));
            if (!on && s.wait_limit_ms != 0) ev->remembered_ms = s.wait_limit_ms;
            s.wait_limit_ms = on ? ev->remembered_ms : 0;
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->custom, "changed", [ev] {
            if (ev->showing || !ev->custom_open) return;
            const long v = std::strtol(gtk_entry_get_text(GTK_ENTRY(ev->custom)), nullptr, 10);
            if (v < static_cast<long>(output::EventBufferSettings::kWaitLimitMinMs) || v > static_cast<long>(output::EventBufferSettings::kWaitLimitMaxMs)) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            if (s.wait_limit_ms == static_cast<uint32_t>(v)) return;
            s.wait_limit_ms = static_cast<uint32_t>(v);
            ev->remembered_ms = s.wait_limit_ms;
            st().sonivox.set_event_buffer(s);
            save_settings();
        });
        // the Lateness limit's list, tick box and custom box, as the Wait limit's (10 ms to 10 s; unticked = off)
        connect(ev->late, "changed", [ev] {
            if (ev->showing) return;
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(ev->late));
            if (i >= output::kLateDropListCount) {   // "Custom...": the box beside the list takes the time
                ev->late_custom_open = true;
                ev->refresh();
                gtk_widget_grab_focus(ev->late_custom);
                return;
            }
            ev->late_custom_open = false;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            s.late_drop_ms = output::late_drop_list_ms()[i < 0 ? 2 : i];
            ev->late_remembered_ms = s.late_drop_ms;
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->late_tick, "toggled", [ev] {
            if (ev->showing) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            const bool on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ev->late_tick));
            if (!on && s.late_drop_ms != 0) ev->late_remembered_ms = s.late_drop_ms;
            s.late_drop_ms = on ? ev->late_remembered_ms : 0;
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->late_custom, "changed", [ev] {
            if (ev->showing || !ev->late_custom_open) return;
            const long v = std::strtol(gtk_entry_get_text(GTK_ENTRY(ev->late_custom)), nullptr, 10);
            if (v < static_cast<long>(output::EventBufferSettings::kLateDropMinMs) || v > static_cast<long>(output::EventBufferSettings::kLateDropMaxMs)) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            if (s.late_drop_ms == static_cast<uint32_t>(v)) return;
            s.late_drop_ms = static_cast<uint32_t>(v);
            ev->late_remembered_ms = s.late_drop_ms;
            st().sonivox.set_event_buffer(s);
            save_settings();
        });
        // a time outside the limits is not used; when the box is left it shows the time in use again.
        for (GtkWidget* w : { ev->custom, ev->late_custom }) connect_event(w, "focus-out-event", [ev](GdkEvent*) { if (g_page && !ev->showing) ev->refresh(); return false; });
        gtk_label_set_mnemonic_widget(GTK_LABEL(ev->limit_label), ev->limit);
        name_control(ev->custom, word(app::UiWord::WaitLimit, " in milliseconds"));
        gtk_label_set_mnemonic_widget(GTK_LABEL(ev->late_label), ev->late);
        name_control(ev->late_custom, word(app::UiWord::LatenessLimit, " in milliseconds"));
        name_control(ev->step, "Milliseconds between two takes, used with Steadily");
        connect(ev->keep, "toggled", [ev] {   // (P1-4)
            if (ev->showing) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            s.keep_block_on_time = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ev->keep)) != FALSE;
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->intake, "changed", [ev] {
            output::EventBufferSettings s = st().sonivox.event_buffer();
            const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(ev->intake));
            s.intake = static_cast<output::IntakeMode>(i < 0 || i > 2 ? 0 : i);
            st().sonivox.set_event_buffer(s);
            save_settings();
            ev->refresh();
        });
        connect(ev->step, "changed", [ev, step_us] {
            const uint32_t us = step_us(gtk_entry_get_text(GTK_ENTRY(ev->step)));
            if (us) {
                output::EventBufferSettings s = st().sonivox.event_buffer();
                if (s.intake_step_us != us) { s.intake_step_us = us; st().sonivox.set_event_buffer(s); save_settings(); }
            }
            ev->refresh();
        });
        connect(ev->timing, "changed", [ev] {
            output::EventBufferSettings s = st().sonivox.event_buffer();
            s.timing = gtk_combo_box_get_active(GTK_COMBO_BOX(ev->timing)) == 1 ? output::EventTiming::Bursts : output::EventTiming::Even;
            st().sonivox.set_event_buffer(s);
            save_settings();
        });
        ev->refresh();
        pack(g_event, stop_row);   // Stop and jump last, as on Windows
    }

    // the synthesizer's own queue behind the event buffer, in messages. A new size counts after Apply; it is put in force
    // at once, keeping the waiting messages, and the line below shows the size in force.
    {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(row), grid_label("Synthesizer queue size:"), FALSE, FALSE, 0);
        // a scrub-or-type box (digits only, 86 wide, the log feel) with the list of common queue sizes; a new
        // size still counts only at Apply (Windows)
        const int64_t qlo = android::SynthSettings::kQueueMin, qhi = android::SynthSettings::kQueueMax;
        gtkui::ScrubEntry* queue_se = scrub_box(sv.queue_messages(), qlo, qhi, 86, qhi - qlo > 200, [qlo, qhi](int64_t now) {
            return app::common_values(app::CommonBox::SynthQueueSize, qlo, qhi, SonivoxLinuxOutput::kDefaultQueueMessages, now);
        }, nullptr);
        queue_se->to_text = digits_text;
        queue_se->from_text = digits_value;
        queue_se->show_value();
        GtkWidget* entry = queue_se->entry;
        gtk_box_pack_start(GTK_BOX(row), entry, FALSE, FALSE, 0);
        GtkWidget* reset = gtk_button_new_with_label("Reset");
        GtkWidget* apply = gtk_button_new_with_label("Apply");
        gtk_box_pack_start(GTK_BOX(row), reset, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), apply, FALSE, FALSE, 0);
        pack(g_queue, row);
        p.queue_line = make_label("");
        wrap_text(p.queue_line);   // wraps to the column
        pack(g_queue, p.queue_line);
        p.queue_entry = entry; p.queue_apply = apply;
        connect(entry, "changed", [&p] { update_queue_apply(p); });
        connect(reset, "clicked", [queue_se] { queue_se->commit(SonivoxLinuxOutput::kDefaultQueueMessages); });
        connect(apply, "clicked", [&p, entry] {
            const std::string text = gtk_entry_get_text(GTK_ENTRY(entry));
            const long v = parse_queue_size(text);
            if (v < android::SynthSettings::kQueueMin || v > android::SynthSettings::kQueueMax) {
                set_status(p, "Type a whole number for the synthesizer queue size, from " + synths::format_count(android::SynthSettings::kQueueMin) +
                    " to " + synths::format_count(android::SynthSettings::kQueueMax) + ".");
                return;
            }
            st().sonivox.set_queue_messages(static_cast<int>(v));
            save_settings();
            refresh_page(p);
        });
    }

    // ---- the PERFORMANCE section (project decision of 11-27, "Lets put them under Performance."), before ADVANCED:
    // settings that save processor time at some cost in sound. Read by the audio thread at every block (takes effect at once).
    {
        // a plain headed group, as on Windows (sonivox_panel.cpp: heading(GroupPerformance)); it folded open before
        GtkWidget* perf = group(word(app::UiWord::GroupPerformance));
        GtkWidget* fast = gtk_check_button_new_with_label(word(app::UiWord::FastRelease).c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fast), sv.settings().fast_release.load());
        connect(fast, "toggled", [fast] {
            st().sonivox.settings().set_fast_release(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fast)) != FALSE);
            save_settings();
        });
        set_tooltip(fast, word(app::UiWord::FastReleaseHelp));
        gtk_box_pack_start(GTK_BOX(perf), fast, FALSE, FALSE, 0);
    }

    // ---- the ADVANCED group (project decision of 11-20): closed by default, remembered ("sonivox.advanced_open" in synth.ini)
    {
        GtkWidget* title = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(title), "<b>ADVANCED</b>");
        p.advanced = gtk_expander_new(nullptr);
        gtk_expander_set_label_widget(GTK_EXPANDER(p.advanced), title);
        set_tooltip(title, "Show or hide the advanced settings");
        GtkWidget* inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_set_margin_top(inner, 6);
        p.keep = gtk_check_button_new_with_label("Keep up under heavy load");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p.keep), sv.keep_up());
        GtkWidget* keep = p.keep;
        connect(keep, "toggled", [&p, keep] {
            std::string err;
            if (!st().sonivox.set_keep_up(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(keep)), err)) set_status(p, err);
            save_settings();
        });
        set_tooltip(p.keep, "When the PC cannot keep up, notes that are already fading are cut short; never a held note.");
        gtk_box_pack_start(GTK_BOX(inner), p.keep, FALSE, FALSE, 0);
        // project decision): "Per-block time limit in Wait" (provisional name),
        // saved with the event buffer settings; greyed unless When full = Wait and "Keep each audio block on time" is off (refresh_page).
        p.wait_block = gtk_check_button_new_with_label(word(app::UiWord::WaitBlockLimit).c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p.wait_block), sv.event_buffer().wait_block_limit);
        GtkWidget* wb = p.wait_block;
        connect(wb, "toggled", [&p, wb] {
            if (p.filling) return;
            output::EventBufferSettings s = st().sonivox.event_buffer();
            s.wait_block_limit = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(wb)) != FALSE;
            st().sonivox.set_event_buffer(s);
            save_settings();
        });
        set_tooltip(p.wait_block, word(app::UiWord::WaitBlockLimitHelp));
        gtk_box_pack_start(GTK_BOX(inner), p.wait_block, FALSE, FALSE, 0);
        // project decision): "Cheaper voice cutting when behind" (provisional name), on by
        // default; saved as sonivox.burst_cheap_steal; read by the audio thread at every block.
        p.cheap_steal = gtk_check_button_new_with_label(word(app::UiWord::CheapStealWhenBehind).c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p.cheap_steal), sv.settings().cheap_steal_when_behind.load());
        GtkWidget* cs = p.cheap_steal;
        connect(cs, "toggled", [&p, cs] {
            if (p.filling) return;
            st().sonivox.settings().set_cheap_steal_when_behind(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(cs)) != FALSE);
            save_settings();
        });
        set_tooltip(p.cheap_steal, word(app::UiWord::CheapStealWhenBehindHelp));
        gtk_box_pack_start(GTK_BOX(inner), p.cheap_steal, FALSE, FALSE, 0);
        // project decision): "Voice cutting", a choice of four with a Reset to Least audible (the default); saved as sonivox.steal_rule; read by the
        // audio thread at every block.
        {
            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            GtkWidget* label = grid_label(word(app::UiWord::StealRule, ":").c_str());
            gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
            p.steal_combo = choice_box();
            GtkWidget* combo = p.steal_combo;
            for (const std::string& t : { word(app::UiWord::StealRuleLeast) + word(app::UiWord::DefaultMark), word(app::UiWord::StealRuleSonivox), word(app::UiWord::StealRuleOldest), word(app::UiWord::StealRuleQuietest) })
                gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), t.c_str());
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), sv.settings().steal_rule.load());
            connect(combo, "changed", [&p, combo] {
                if (p.filling) return;
                const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
                if (i < 0) return;
                st().sonivox.settings().set_steal_rule(i);
                save_settings();
            });
            gtk_box_pack_start(GTK_BOX(row), combo, FALSE, FALSE, 0);
            GtkWidget* reset = gtk_button_new_with_label("Reset");
            p.steal_reset = reset;
            connect(reset, "clicked", [combo] { gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0); });   // the "changed" handler stores it
            gtk_box_pack_start(GTK_BOX(row), reset, FALSE, FALSE, 0);
            set_tooltip(label, word(app::UiWord::StealRuleHelp));
            set_tooltip(combo, word(app::UiWord::StealRuleHelp));
            set_tooltip(reset, "Back to Least audible, the default.");
            gtk_box_pack_start(GTK_BOX(inner), row, FALSE, FALSE, 0);
        }
        gtk_container_add(GTK_CONTAINER(p.advanced), inner);
        bool open = false;
        if (!st().ini_path.empty()) { IniFile ini; ini.load(st().ini_path); open = ini.get_int("sonivox.advanced_open", 0, 0, 1) != 0; }
        gtk_expander_set_expanded(GTK_EXPANDER(p.advanced), open);
        g_signal_connect(p.advanced, "notify::expanded", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer) {
            if (st().ini_path.empty()) return;
            save_page_values({ { "sonivox.advanced_open", gtk_expander_get_expanded(GTK_EXPANDER(o)) ? 1 : 0 } });
            if (g_page) queue_layout(*g_page);   // the columns balance again
        }), nullptr);
        gtk_box_pack_start(GTK_BOX(p.cols[0]), p.advanced, FALSE, FALSE, 0);
        p.groups.push_back(p.advanced);
    }

    // ---- level meter: the numbers above, the bar and the CLIP box (both as tall as the CLIP text) below
    GtkWidget* numbers = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    p.level_label = make_label("");
    p.peak_label = make_label("");
    p.clipped_label = make_label("");
    gtk_label_set_use_markup(GTK_LABEL(p.level_label), TRUE);
    gtk_label_set_use_markup(GTK_LABEL(p.peak_label), TRUE);
    gtk_label_set_use_markup(GTK_LABEL(p.clipped_label), TRUE);
    gtk_box_pack_start(GTK_BOX(numbers), p.level_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(numbers), p.clipped_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(numbers), p.peak_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top_meter), numbers, FALSE, FALSE, 0);
    GtkWidget* meter = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    p.bar = gtk_drawing_area_new();
    p.clip = gtk_event_box_new();
    GtkWidget* clip_area = gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(p.clip), clip_area);
    set_light_size(p);
    gtk_widget_set_hexpand(p.bar, TRUE);
    gtk_box_pack_start(GTK_BOX(meter), p.bar, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(meter), p.clip, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top_meter), meter, FALSE, FALSE, 0);
    connect_draw(p.bar, [&p](cairo_t* cr, GtkWidget* w) { draw_bar(p, cr, w); });
    connect_draw(clip_area, [&p](cairo_t* cr, GtkWidget* w) { draw_clip(p, cr, w); });
    // CLIP: a left click lowers the volume (when buffers clipped); a right click sets it from the highest level (when nothing clipped)
    gtk_widget_add_events(p.clip, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    connect_event(p.clip, "button-press-event", [&p](GdkEvent* e) {
        if (e->button.button == 3) {
            // a double or triple right-click runs the action once: GTK sends press, press, 2-button press, so also
            // ignore a right-click within the system's double-click time of the one that ran
            if (e->type != GDK_BUTTON_PRESS) return true;
            static guint32 last_time = 0;
            static bool have_last = false;
            gint dbl = 400;
            g_object_get(gtk_settings_get_default(), "gtk-double-click-time", &dbl, nullptr);
            // every right click, ignored ones included, restarts the window, so a triple click counts once
            const bool quick = have_last && static_cast<guint32>(e->button.time - last_time) < static_cast<guint32>(dbl);
            have_last = true; last_time = e->button.time;
            if (quick) return true;
            finish_clip_action(p, st().sonivox.clip_normalize()); return true; }
        if (e->button.button != 1) return false;
        p.pressed = true;
        return true;
    });
    connect_event(p.clip, "button-release-event", [&p](GdkEvent* e) {
        if (e->button.button != 1) return false;
        const bool was_tap = p.pressed;
        p.pressed = false;
        if (was_tap) finish_clip_action(p, st().sonivox.clip_tap());
        return true;
    });
    // LINREST: the light works without a mouse too: Tab reaches it, Space or Enter is the click, Shift+F10 or the Menu key the right-click
    gtk_widget_set_can_focus(p.clip, TRUE);
    connect_event(p.clip, "key-press-event", [&p](GdkEvent* e) {
        const guint key = gtkui::plain_key(e->key.keyval), mods = e->key.state & gtk_accelerator_get_default_mod_mask();
        if ((key == GDK_KEY_F10 && mods == GDK_SHIFT_MASK) || (key == GDK_KEY_Menu && mods == 0)) { finish_clip_action(p, st().sonivox.clip_normalize()); return true; }
        if (mods != 0 || (key != GDK_KEY_space && key != GDK_KEY_Return)) return false;
        finish_clip_action(p, st().sonivox.clip_tap());
        return true;
    });
    for (const char* signal : { "focus-in-event", "focus-out-event" })
        connect_event(p.clip, signal, [&p](GdkEvent*) { gtk_widget_queue_draw(p.clip); return false; });
    // (the CLIP or LIMIT help is its tooltip: refresh_page sets it)

    // ---- the status line, then the figures in the same columns (the compact table by default, boxes with "Compact view" off)
    p.render_label = make_label("");
    gtk_label_set_use_markup(GTK_LABEL(p.render_label), TRUE);
    wrap_text(p.render_label);
    gtk_box_pack_start(GTK_BOX(box), p.render_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), figure_cols, FALSE, FALSE, 0);
    if (!s.ini_path.empty()) { IniFile ini; ini.load(s.ini_path); p.boxes = ini.get_int("sonivox.figures_boxes", 0, 0, 1) != 0; }
    build_figures(p);

    // ---- pinned at the bottom: the last message, then the buttons (they wrap when the window is narrow)
    gtk_box_pack_start(GTK_BOX(outer), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    p.status = make_label("");
    wrap_text(p.status);
    gtk_label_set_lines(GTK_LABEL(p.status), 2);
    gtk_box_pack_start(GTK_BOX(outer), p.status, FALSE, FALSE, 0);
    // the footer rows, filled by layout_footer as Windows flows them (packed at the left, each item at its width, 6 units
    // apart, wrapping when the window is narrow). The rows sit in a scrolled window that ignores their width (GTK_POLICY_EXTERNAL), so
    // a row never stops the window from being made narrower; the next layout wraps it.
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtkui::set_design_gap(buttons, 6);
    for (GtkWidget*& r : p.foot_rows) {
        r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtkui::set_design_gap(r, 6);
        gtk_widget_set_no_show_all(r, TRUE);
        gtk_box_pack_start(GTK_BOX(buttons), r, FALSE, FALSE, 0);
    }
    gtk_widget_show(p.foot_rows[0]);
    GtkWidget* foot_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(foot_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
    gtk_container_add(GTK_CONTAINER(foot_scroll), buttons);
    gtk_box_pack_start(GTK_BOX(outer), foot_scroll, FALSE, FALSE, 0);
    // each item at least its Windows design width (Stop all sound 130, Reset counters 110, Show details 158, Compact view 130,
    // Close 108, Reset all settings... 150, the note 250), or its text's
    auto foot = [&p](GtkWidget* w, int design_w) {
        gtkui::set_design_width(w, design_w);
        gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
        gtk_widget_show(w);
        p.foot.push_back(w);
        p.foot_w.push_back(design_w);
        gtk_box_pack_start(GTK_BOX(p.foot_rows[0]), w, FALSE, FALSE, 0);
    };
    GtkWidget* stop_all = gtk_button_new_with_label("Stop all sound");
    GtkWidget* clear = gtk_button_new_with_label(word(app::UiWord::ResetCounters).c_str());
    p.details_button = gtk_button_new_with_label("Show details");
    GtkWidget* compact = gtk_check_button_new_with_label("Compact view");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(compact), !p.boxes);
    set_tooltip(compact, "Compact view: show the figures as a compact table. Untick it to show them as boxes.");
    p.reset_button = gtk_button_new_with_label("Reset all settings\xE2\x80\xA6");
    GtkWidget* reset_note = make_label("Resetting keeps the sound bank and the recent banks.");
    add_class(reset_note, "dim-label");
    GtkWidget* close = gtk_button_new_with_label("Close");
    // Windows' order: Close before Reset all settings...
    foot(stop_all, 130); foot(clear, 110); foot(p.details_button, 158); foot(compact, 130); foot(close, 108); foot(p.reset_button, 150);
    // the note follows the buttons in the same flow, as on Windows (a label 250 units wide, on the last row when it fits)
    gtk_label_set_xalign(GTK_LABEL(reset_note), 0.0f);
    foot(reset_note, 250);
    set_tooltip(stop_all, "Silences every note that is sounding right now. The song itself carries on.");
    set_tooltip(clear, "Puts the peak level, the count of limited or clipped blocks and the slowest block back to zero. Your settings stay.");
    set_tooltip(p.details_button, "Show or hide more figures, for finding out why something does not sound right.");
    set_tooltip(p.reset_button, "Puts every setting on this page back to its starting value. Resetting keeps the sound bank and the recent banks.");
    p.buttons = buttons;   //
    connect(stop_all, "clicked", [] { st().sonivox.stop_all_sound(); });
    connect(clear, "clicked", [&p] { st().sonivox.clear_levels(); refresh_page(p); });
    connect(close, "clicked", [] { close_page_now(); });
    connect(p.details_button, "clicked", [&p] { p.details_open = !p.details_open; apply_details(p); });
    connect(compact, "toggled", [&p, compact] {
        p.boxes = !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(compact));
        save_page_values({ { "sonivox.figures_boxes", p.boxes ? 1 : 0 } });
        build_figures(p);
        refresh_page(p);
    });
    connect(p.reset_button, "clicked", [&p] { reset_all_settings(p); });

    // ---- sound bank buttons
    p.builtin = builtin;
    p.open_dls = open_dls;
    connect(builtin, "clicked", [&p] {
        if (st().sonivox.bank_loading()) return;   // greyed meanwhile (a click already queued does nothing)
        st().sonivox.select_builtin();
        save_settings();
        set_status(p, "Using the built-in sounds.");
        refresh_page(p);
    });
    connect(open_dls, "clicked", [&p] {
        if (st().sonivox.bank_loading()) return;   //
        GtkWidget* dialog = gtk_file_chooser_dialog_new("Open a soundfont (DLS, SF2 or SFZ)", GTK_WINDOW(p.window), GTK_FILE_CHOOSER_ACTION_OPEN,
            "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
        // the same choices as on Windows: every kind first, then DLS, SF2 and SFZ only, all files
        GtkFileFilter* both = gtk_file_filter_new();
        gtk_file_filter_set_name(both, "Sound banks (*.dls; *.sf2; *.sfz)");
        for (const char* pattern : {"*.[dD][lL][sS]", "*.[sS][fF]2", "*.[sS][fF][zZ]"}) gtk_file_filter_add_pattern(both, pattern);
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), both);
        GtkFileFilter* sf2 = gtk_file_filter_new();
        gtk_file_filter_set_name(sf2, "SF2 soundfonts (*.sf2)");
        gtk_file_filter_add_pattern(sf2, "*.[sS][fF]2");
        GtkFileFilter* dls = gtk_file_filter_new();
        gtk_file_filter_set_name(dls, "DLS sound banks (*.dls)");
        gtk_file_filter_add_pattern(dls, "*.[dD][lL][sS]");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), dls);
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), sf2);
        GtkFileFilter* sfz = gtk_file_filter_new();
        gtk_file_filter_set_name(sfz, "SFZ soundfonts (*.sfz)");
        gtk_file_filter_add_pattern(sfz, "*.[sS][fF][zZ]");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), sfz);
        GtkFileFilter* all = gtk_file_filter_new();
        gtk_file_filter_set_name(all, "All files");
        gtk_file_filter_add_pattern(all, "*");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);
        std::string path;
        if (gtkui::run_tracked_dialog(dialog) == GTK_RESPONSE_ACCEPT) {
            char* file = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
            if (file) { path = file; g_free(file); }
        }
        gtk_widget_destroy(dialog);
        if (path.empty() || g_page != &p) return;   // (the page can close while the file box is open)
        start_bank_load(p, path);   // on a thread of its own; job_finished() saves, fills Recent banks and refreshes
    });
    connect(p.recent, "changed", [&p] {
        const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(p.recent));
        if (p.filling || i < 0 || i >= static_cast<int>(p.recent_paths.size()) || st().sonivox.bank_loading()) return;
        const std::string path = p.recent_paths[static_cast<size_t>(i)];
        start_bank_load(p, path);   // on a thread of its own; job_finished() finishes
    });

    // test aid (Xvfb screenshots of the Loading state, WINUI-LINUX.md): MIDIBN_TEST_LOAD_BANK=<file> starts that bank's
    // load as the page opens, exactly as a choice in the Open soundfont box does (the file is only read).
    if (const char* test_bank = std::getenv("MIDIBN_TEST_LOAD_BANK")) if (*test_bank && !sv.bank_loading()) start_bank_load(p, test_bank);
    // a dropped soundfont does what "Open soundfont..." does with a chosen file; nothing while that button is greyed.
    gtkui::take_dropped_files(p.window, [](const gtkui::Drop& drop) {
        if (!g_page) return;
        const int which = gtkui::soundfont_of_drop(drop.files, " dls sf2 sfz ", static_cast<bool>(st().song_dropped));
        if (which == gtkui::kDropToPlayer) { st().song_dropped(drop.uri_list); return; }
        if (which < 0 || !gtk_widget_is_sensitive(g_page->open_dls) || st().sonivox.bank_loading()) return;
        start_bank_load(*g_page, drop.files[static_cast<size_t>(which)]);
    });
    set_bank_controls(p);   // greyed when the page opens during a load or restart
    if (sv.bank_loading()) set_status(p, "Loading the sound bank\xE2\x80\xA6");
    name_control(p.amount_scale, "Reverb amount");
    for (GtkWidget* part : { p.top, p.box }) { GtkWidget* words = nullptr; name_controls(part, words); }
    refresh_page(p);
    // (project decision of 12-07): no timer
    // of its own (it was 10 per second); the shared live display updates the page with the main window's live elements, at the
    // screen's rate, under the same tier, its time counted (live_display.h). Hidden or minimized, it is not updated.
    p.live_page.window = p.window;
    p.live_page.data = &p;
    p.live_page.update = +[](void* d, bool statistics) {
        Page* pg = static_cast<Page*>(d);
        if (pg == g_page) refresh_page(*pg, statistics);
    };
    live_display().attach_page(p.live_page);
    gtk_widget_show_all(outer);
    set_least_size(p);
    window_size(p, p.shown_w, p.shown_h);
    gtk_window_set_default_size(GTK_WINDOW(p.window), p.shown_w, p.shown_h);
    gtk_widget_show_all(p.window);
    settle_size(p);
    count_window_paint(p.window);   // this window's painting is counted by the shared display adapter
}

}   // namespace

// ------------------------------------------------------------------------------------------------ SynthUi

SynthUi& SynthUi::get()
{
    static SynthUi ui;
    return ui;
}

const std::string& SynthUi::settings_path() const { return st().ini_path; }

bool SynthUi::page_open() const { return g_page != nullptr; }

app::SynthBrief SynthUi::brief()
{
    if (st().fm_selected) {   // (project decision of 12-17): the built-in FM synth's four figures
        const synths::FmCore::BriefReading r = st().fm.brief_reading(static_cast<uint32_t>(g_get_monotonic_time() / 1000), 0);   // at the screen's rate
        return app::make_fm_brief(r.running, r.busy_pct, r.voices, r.limit, r.queued, r.late);
    }
    if (!st().selected) return app::SynthBrief();
    return app::make_synth_brief_from_live(st().sonivox.live());
}

bool SynthUi::sound_lost()
{
#if defined(MIDIBN_HAVE_FM)
    if (st().fm_selected) return st().fm.sound_output_lost();
#endif
    return st().selected && st().sonivox.live().ended;
}

void SynthUi::scale_changed()
{
    if (g_page) { read_window_size(*g_page); g_page->settled = false; }   // now: the new letters alone can already make the window wider
    g_timeout_add(300, [](gpointer) -> gboolean {   // the new letters are in force a moment later
        rescale_page();
#if defined(MIDIBN_HAVE_FM)
        fm_page_scale_changed();
#endif
        return G_SOURCE_REMOVE;
    }, nullptr);
}

GtkWidget* SynthUi::page_window() const { return g_page ? g_page->window : nullptr; }

// after the main loop: a bank load or restart still running ends first, and a bank that loaded is saved as chosen
// (its posted job_finished() never runs once the loop has ended).
void SynthUi::finish_jobs()
{
    if (g_job_unanswered) {
        g_job_unanswered = false;
        SonivoxLinuxOutput& sv = st().sonivox;
        sv.wait_for_job();   // about as long as the load itself
        const SonivoxLinuxOutput::BankLoadResult r = sv.bank_load_result();
        if (r.job == SonivoxLinuxOutput::kBankJob && r.ok) sv.bank_load_changed();
        st().unsaved = true;
    }
    SettingsFileLock::last_saves();   // after the load, which may take long itself
    if (st().unsaved || !st().unsaved_page.empty()) save_settings();   // a save that was refused: the last try
}

void SynthUi::close_page()
{
    close_page_now();
#if defined(MIDIBN_HAVE_FM)
    fm_page_close();
#endif
}

// test (--synth-advanced-check): the Keep up check box sits inside the ADVANCED expander, which starts closed and is remembered.
// every control of the page (not the list inside a combo box) goes to `each`.
static void for_controls(GtkWidget* w, const std::function<void(GtkWidget*)>& each)
{
    if (GTK_IS_ENTRY(w) || GTK_IS_COMBO_BOX(w) || GTK_IS_BUTTON(w) || GTK_IS_RANGE(w)) { each(w); return; }
    if (!GTK_IS_CONTAINER(w)) return;
    GList* list = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList* c = list; c; c = c->next) for_controls(GTK_WIDGET(c->data), each);
    g_list_free(list);
}

int SynthUi::advanced_check()
{
    int failures = 0;
    auto check = [&failures](bool ok, const char* what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++failures; };
    State& s = st();
    char* tmp = g_build_filename(g_get_tmp_dir(), "midibn-advanced-check.ini", nullptr);
    s.ini_path = tmp;
    std::remove(tmp);
    open_page(nullptr);
    check(g_page && g_page->advanced && g_page->keep, "page has the expander and the check box");
    if (g_page && g_page->advanced && g_page->keep) {
        check(gtk_widget_is_ancestor(g_page->keep, g_page->advanced), "Keep up sits inside the expander");
        check(!gtk_expander_get_expanded(GTK_EXPANDER(g_page->advanced)), "the expander starts closed");
        gtk_expander_set_expanded(GTK_EXPANDER(g_page->advanced), TRUE);
        IniFile ini;
        ini.load(tmp);
        check(ini.get_int("sonivox.advanced_open", 0, 0, 1) == 1, "opening is remembered");
        // "Voice cutting" sits inside the expander with its four choices; a choice reaches the settings and the file; Reset puts back Least audible
        GtkWidget* sc = g_page->steal_combo;
        check(sc && g_page->steal_reset && gtk_widget_is_ancestor(sc, g_page->advanced), "Voice cutting and its Reset sit inside the expander");
        if (sc && g_page->steal_reset) {
            check(gtk_tree_model_iter_n_children(gtk_combo_box_get_model(GTK_COMBO_BOX(sc)), nullptr) == android::SynthSettings::kStealRuleCount, "Voice cutting lists every rule");
            check(gtk_combo_box_get_active(GTK_COMBO_BOX(sc)) == s.sonivox.settings().steal_rule.load(), "Voice cutting shows the setting");
            for (int want : { 3, 1, 2 }) {
                gtk_combo_box_set_active(GTK_COMBO_BOX(sc), want);
                IniFile again;
                again.load(tmp);
                check(s.sonivox.settings().steal_rule.load() == want && again.get_int("sonivox.steal_rule", -1, -1, 99) == want, ("choosing Voice cutting " + std::to_string(want) + " reaches the settings and the file").c_str());
            }
            gtk_button_clicked(GTK_BUTTON(g_page->steal_reset));
            IniFile reset_ini;
            reset_ini.load(tmp);
            check(s.sonivox.settings().steal_rule.load() == 0 && gtk_combo_box_get_active(GTK_COMBO_BOX(sc)) == 0 && reset_ini.get_int("sonivox.steal_rule", -1, -1, 99) == 0, "Reset puts back Least audible");
        }
    }
    close_page_now();
    open_page(nullptr);
    check(g_page && g_page->advanced && gtk_expander_get_expanded(GTK_EXPANDER(g_page->advanced)), "a new page starts open when it was left open");
    if (g_page) {   // a tick box without words is a small mark to hit, and a screen reader says nothing for it or for a box without a name
        int controls = 0, nameless = 0;
        for_controls(g_page->window, [&](GtkWidget* w) {
            ++controls;
            if (GTK_IS_COMBO_BOX(w)) {   // (its name for a screen reader is the choice it shows, so it needs its label)
                GList* tied = gtk_widget_list_mnemonic_labels(w);
                const bool has = tied != nullptr;
                g_list_free(tied);
                if (has) return;
            }
            else {
                const gchar* name = atk_object_get_name(gtk_widget_get_accessible(w));
                if (name && *name) return;
            }
            ++nameless;
            gchar* tip = gtk_widget_get_tooltip_text(w);
            std::printf("  no name: %s (%.50s)\n", G_OBJECT_TYPE_NAME(w), tip ? tip : "no tooltip");
            g_free(tip);
        });
        check(controls > 25 && nameless == 0, "every control of the page has a name");
    }
    close_page_now();
    {   // a time outside the limits is not used, so it does not stay in the box either
        const output::EventBufferSettings before = s.sonivox.event_buffer();
        for (const bool wait : { true, false }) {
            output::EventBufferSettings eb = before;
            eb.when_full = wait ? output::WhenFull::Wait : output::WhenFull::DropOldest;
            eb.wait_limit_ms = wait ? 1234 : before.wait_limit_ms;
            eb.late_drop_ms = wait ? before.late_drop_ms : 1234;
            s.sonivox.set_event_buffer(eb);
            open_page(nullptr);
            GtkWidget* box = nullptr;
            for_controls(g_page->window, [&](GtkWidget* w) { if (GTK_IS_ENTRY(w) && std::strcmp(gtk_entry_get_text(GTK_ENTRY(w)), "1234") == 0) box = w; });
            check(box != nullptr, wait ? "a saved custom Wait limit is shown" : "a saved custom Lateness limit is shown");
            if (box) {
                gtk_entry_set_text(GTK_ENTRY(box), "3");
                GdkEvent* e = gdk_event_new(GDK_FOCUS_CHANGE);
                e->focus_change.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(g_page->window)));
                gtk_widget_send_focus_change(box, e);   // "in" is 0: the box is left
                gdk_event_free(e);
                check(std::strcmp(gtk_entry_get_text(GTK_ENTRY(box)), "1234") == 0, "leaving the box with 3 ms typed shows the time in use again");
                gtk_entry_set_text(GTK_ENTRY(box), "4321");
                const output::EventBufferSettings now = s.sonivox.event_buffer();
                check((wait ? now.wait_limit_ms : now.late_drop_ms) == 4321, "an allowed time is used at once");
            }
            close_page_now();
        }
        s.sonivox.set_event_buffer(before);
    }
    std::remove(tmp);
    g_free(tmp);
    s.ini_path.clear();
    std::printf("SYNTH-ADVANCED %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

void SynthUi::on_song_dropped(std::function<void(const std::string& uri_list)> to_player) { st().song_dropped = std::move(to_player); }

void SynthUi::reset_peak()
{
    st().sonivox.reset_peak();
    if (g_page) refresh_page(*g_page);
}

void SynthUi::install(app::PlayerEnvironment& env, bool remember, const std::string& explicit_settings_file)
{
    State& s = st();
    const char* over = std::getenv("MIDIBN_SYNTHS_INI");
    if (over && *over) s.ini_path = over;
    else if (remember) s.ini_path = default_synth_settings_path(explicit_settings_file);
    else s.ini_path.clear();
    if (!s.ini_path.empty()) {
        IniFile ini;
        ini.load(s.ini_path);
        s.kept.read(ini);
        s.sonivox.load_settings(ini);
#if defined(MIDIBN_HAVE_FM)
        s.fm.load_settings(ini);
#endif
        s.sonivox.save_settings(ini);
#if defined(MIDIBN_HAVE_FM)
        s.fm.save_settings(ini);
#endif
        s.kept.loaded(ini);
    }
    s.sonivox.set_change_callback([] { save_settings(); });
    // a raise happens on the synth's helper thread; the file is written on the window's thread, as every other save
    s.sonivox.set_buffer_raised_callback([] { g_idle_add([](gpointer) -> gboolean { save_settings(); return G_SOURCE_REMOVE; }, nullptr); });
#if defined(MIDIBN_HAVE_FM)
    s.fm.set_change_callback([] { save_settings(); });
    s.fm.set_buffer_raised_callback([] { g_idle_add([](gpointer) -> gboolean { save_settings(); return G_SOURCE_REMOVE; }, nullptr); });   // as Sonivox's above
    s.fm.follow_when_full(&s.sonivox.settings().queue_rule);   // FM follows the player's event-buffer "When full" choice (the Sonivox page's: set_event_buffer and load_settings keep queue_rule current), unless fm.when_full is written by hand, as on Windows
#endif

    auto listOriginal = env.list_devices;
    env.list_devices = [listOriginal] {
        std::vector<platform::OutputDeviceInfo> d = listOriginal ? listOriginal() : std::vector<platform::OutputDeviceInfo>();
        platform::OutputDeviceInfo info;
        info.device_id = kSonivoxId;
        info.name = output_name();
        info.technology = 7;   // a software synthesizer
        d.push_back(info);
#if defined(MIDIBN_HAVE_FM)
        platform::OutputDeviceInfo fmi;   // the second built-in synth, below the first
        fmi.device_id = kFmId;
        fmi.name = synths::FmLinuxOutput::output_name();
        fmi.technology = 7;
        d.push_back(fmi);
#endif
        return d;
    };
    auto createOriginal = env.create_winmm;
    env.create_winmm = [createOriginal] {
        std::shared_ptr<platform::MidiOutput> inner = createOriginal ? createOriginal() : nullptr;
        return std::shared_ptr<platform::MidiOutput>(new DispatchOutput(inner));
    };
}

GtkWidget* SynthUi::make_button(GtkWidget* parent_window)
{
    State& s = st();
    s.main = parent_window;
    s.button = gtk_button_new_with_label("Synth\xE2\x80\xA6");
    set_tooltip(s.button, "Settings, level meter and statistics of the built-in synth");
    gtk_widget_set_no_show_all(s.button, TRUE);   // shown only while the built-in synth is the output
    connect(s.button, "clicked", [] { SynthUi::get().show_page(st().main); });
    return s.button;
}

void SynthUi::set_selected_output(const std::string& name)
{
    State& s = st();
    const bool now = name == output_name();
    bool fm_now = false;
#if defined(MIDIBN_HAVE_FM)
    fm_now = name == synths::FmLinuxOutput::output_name();
    s.fm_selected = fm_now;
#endif
    if (now == s.selected && s.button && gtk_widget_get_visible(s.button) == (now || fm_now)) return;
    s.selected = now;
    if (s.button) gtk_widget_set_visible(s.button, now || fm_now);
}

// The page of the built-in synth selected now; before one was ever selected (--show synth), the Sonivox page.
void SynthUi::show_page(GtkWidget* parent_window)
{
#if defined(MIDIBN_HAVE_FM)
    if (st().fm_selected) { fm_page_open(parent_window, st().fm, st().song_dropped); return; }
#endif
    open_page(parent_window);
}

#if defined(MIDIBN_HAVE_FM)
void SynthUi::show_fm_page(GtkWidget* parent_window) { fm_page_open(parent_window, st().fm, st().song_dropped); }
int SynthUi::fm_page_check(GtkWidget* parent_window, const std::string& folder) { return gtkui::fm_page_check(parent_window, st().fm, folder); }
#endif

void SynthUi::use_simulated_card()
{
    st().sonivox.sink().set_device_factory([] { return std::unique_ptr<synths::PcmDevice>(new synths::SimulatedPcmDevice()); });
}

std::string SynthUi::licences_text()
{
    std::string text = kProgramNotice;
    text +=
        "Included software\n"
        "=================\n\n"
        "Built-in synth (Sonivox)\n"
        "The output \"Built-in synth (Sonivox)\" plays MIDI with Sonivox EAS, the software synthesizer of the Android Open Source Project, "
        "with its own built-in sounds. Sonivox is included in this program and used under the Apache License, Version 2.0. "
        "Its notice and the licence text follow. The program's changes to the Sonivox files (a larger voice maximum, faster note handling) "
        "are marked in the source files.\n\n"
        "Any DLS sound bank, SF2 or SFZ soundfont you open is read where it is; it is not part of this program and is never copied or shipped with it.\n\n"
        "---- Sonivox NOTICE ----\n\n";
    text += kSonivoxNotice;
    text += "\n---- dr_flac (FLAC decoder, public domain) ----\n\n";   //
    text += kDrFlacNotice;
    text += "\n---- Apache License, Version 2.0 ----\n\n";
    text += kApacheLicence;
    text += "\n---- MIDIBottleneck Player: GNU General Public License, version 3 ----\n\n";
    text += kGplLicence;
    return text;
}

void SynthUi::show_licences(GtkWidget* parent_window)
{
    GtkWidget* dialog = gtk_dialog_new_with_buttons("Licences", GTK_WINDOW(parent_window), GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 640, 480);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_IN);
    GtkWidget* view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    const std::string text = licences_text();
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text.c_str(), static_cast<gint>(text.size()));
    gtk_container_add(GTK_CONTAINER(scroll), view);
    gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 0);
    gtk_widget_show_all(dialog);
    gtkui::run_tracked_dialog(dialog);
    gtk_widget_destroy(dialog);
}

}   // namespace gtkui
}   // namespace midibn
