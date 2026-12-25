// the settings window of "Built-in synth (FM)" in the GTK player (see fm_page.h). The controls, labels and tooltips follow the
// Windows window (frontends/win32/fm_settings_page.inc); every control changes one row of FmCore (fm_rows()) and applies at once.
// One change from Windows' older design, by project decision: the Mode choice is gone; one sound list holds the General MIDI
// banks, a divider, then the other banks (fm_sound_choices()), and picking a bank sets the mode. "FM-1" appears only where a bank's own
// title says it (the factory bank).
#include "fm_page.h"

#include "gtk_util.h"
#include "ms_box.h"         // the Sound buffer box
#include "soundfont_drop.h"   // a dropped bank of FM sounds
#include "live_display.h"   // the player's one shared display adapter
#include "midibn/app/extreme_values.h"
#include "midibn/app/ui_words.h"   // "Limited blocks", "Clipped blocks"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace gtkui {
namespace {

using synths::FmCore;
using synths::FmRow;

const int kTabs = 5;
const int kStatLines = 11;   // every line FmLinuxOutput::statistics() can give (with 9, "Sound gaps" fell off as soon as a rate note or a refused voice limit came in)
// the rows of the sound list that are not in fm_sound_choices() (Page::sound_map)
const int kDividerRow = -1, kFileRow = -2, kOpenFileRow = -3;   // the divider, the remembered file, "From a file..."
const char kDivider[] = "------ Not General MIDI (no drum channel) ------";   // Windows' words (fm_settings_page.inc)
const char kExtremeClass[] = "midibn-fm-extreme";   // its colour: gtk_util.cpp

struct Page {
    synths::FmLinuxOutput* fm = nullptr;
    GtkWidget* window = nullptr;
    GtkWidget* notebook = nullptr;
    GtkWidget *sound_set = nullptr, *set_note = nullptr, *file_line = nullptr, *drums = nullptr, *gm_reset = nullptr, *meter = nullptr, *meter_text = nullptr, *voices_text = nullptr;
    GtkWidget *voices_warn = nullptr, *rate_combo = nullptr, *voice_spin = nullptr;
    GtkWidget* stat_line[kStatLines] = {};
    std::vector<std::pair<uint16_t, GtkWidget*>> checks;   // tick boxes by setting (Reverb and Chorus are on two tabs: kept in step)
    std::map<uint16_t, GtkWidget*> scales, combos;
    std::vector<int> sound_map;                            // sound list row -> fm_sound_choices() index, or k...Row
    std::string file_info, file_error;                     // about the file in force; why the last file was refused
    bool file_bad = false;                                 // the file in force cannot be played: file_info says why
    std::function<std::string()> ask_file;                 // the scripted check's answer instead of the file box
    int64_t test_gaps = -1;                                // the scripted check: this figure instead of the sound gaps counted
    bool filling = false;                                  // the page itself changes a control (no feedback into the synth)
    std::function<void()> buffer_follow;   // the Sound buffer box follows its setting
    LivePage live_page;    // updated by the shared live display (live_display.h), at the screen's rate
    int busy_shown = 0;    // the meter: the load of the callbacks since the previous refresh, kept while none came
    // (project decision of 12-23): the Sound
    // tab's level meter, with the look and words of the Sonivox page's (synth_page.cpp). The reading is FmCore's (fm_core.h, meter_reading).
    GtkWidget *level_label = nullptr, *peak_label = nullptr, *over_label = nullptr, *gaps_label = nullptr, *level_bar = nullptr, *level_light = nullptr, *reset_counts = nullptr;
    FmCore::MeterReading level;
    bool limiter_shown = true;
    uint64_t over_seen = 0;
    gint64 bright_until_us = 0;                          // the light: bright for 0.1 s after the count grew, then pale for a second
    int bar_drawn = -2, mark_drawn = -2, light_drawn = -1;   // what the bar and the light last drew: painted again only when it changes
    guint timer = 0;       // only the Sound buffer box's following (on_timer), no drawing
};

Page* g_page = nullptr;
int g_last_tab = 0;
std::function<void(const std::string&)> g_song_dropped;

const FmRow* row_of(uint16_t id)
{
    for (const FmRow& r : synths::fm_rows()) if (r.id == id) return &r;
    return nullptr;
}

std::string value_text(uint16_t id, int v)
{
    char b[48];
    if (id == synths::kFmVolume) std::snprintf(b, sizeof b, "%d %%", v);
    else if (id == synths::kFmDelayMs || id == synths::kFmBufferMs) std::snprintf(b, sizeof b, "%d ms", v);
    else if (id == 0x0803) std::snprintf(b, sizeof b, v > 0 ? "+%d dB" : "%d dB", v);
    else std::snprintf(b, sizeof b, "%d", v);
    return b;
}

std::string default_text(uint16_t id)
{
    const FmRow* r = row_of(id);
    if (!r) return std::string();
    if (r->kind == 0) return r->def ? "on" : "off";
    if (r->kind == 2) { for (const std::pair<int, const char*>& o : r->opts) if (o.first == r->def) return o.second; }
    return value_text(id, r->def);
}

std::string tip_text(uint16_t id, const std::string& what) { return what + " Default: " + default_text(id) + "."; }

void sync_checks(uint16_t id, bool on, GtkWidget* except)
{
    if (!g_page) return;
    for (const std::pair<uint16_t, GtkWidget*>& k : g_page->checks)
        if (k.first == id && k.second != except && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(k.second)) != on)
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(k.second), on);
}

GtkWidget* check(Page& p, GtkWidget* grid, int col, int row, int span, uint16_t id, const char* text, const std::string& what)
{
    GtkWidget* c = gtk_check_button_new_with_label(text);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c), p.fm->setting(id) != 0);
    set_tooltip(c, tip_text(id, what));
    synths::FmLinuxOutput* fm = p.fm;
    connect(c, "toggled", [fm, id, c] {
        if (!g_page || g_page->filling) return;
        const bool on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c));
        fm->put_setting(id, on ? 1 : 0);
        sync_checks(id, on, c);
    });
    p.checks.push_back(std::make_pair(id, c));
    if (grid) gtk_grid_attach(GTK_GRID(grid), c, col, row, span, 1);
    return c;
}

// A slider with its value beside it.
GtkWidget* slider(Page& p, GtkWidget* grid, int row, int col, uint16_t id, const char* text, const std::string& what, int track_px, int label_chars = 0)
{
    const FmRow* r = row_of(id);
    const int lo = r ? r->lo : 0, hi = r ? r->hi : 127;
    GtkWidget* name = make_label(text);
    if (label_chars > 0) gtk_label_set_width_chars(GTK_LABEL(name), label_chars);
    GtkWidget* name_box = gtk_event_box_new();
    gtk_container_add(GTK_CONTAINER(name_box), name);
    GtkWidget* sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, 1);
    gtk_scale_set_draw_value(GTK_SCALE(sc), FALSE);
    gtk_range_set_value(GTK_RANGE(sc), p.fm->setting(id));
    gtk_range_set_increments(GTK_RANGE(sc), 1, hi - lo > 40 ? 10 : 1);
    gtk_widget_set_size_request(sc, track_px, -1);
    gtk_widget_set_hexpand(sc, TRUE);
    GtkWidget* val = make_label(value_text(id, p.fm->setting(id)).c_str());
    gtk_label_set_width_chars(GTK_LABEL(val), 7);
    gtk_label_set_xalign(GTK_LABEL(val), 1.0f);
    const std::string tip = tip_text(id, what) + " Double-click the slider or click its name to return to the default.";
    set_tooltip(sc, tip);
    set_tooltip(name_box, tip);
    synths::FmLinuxOutput* fm = p.fm;
    connect(sc, "value-changed", [fm, id, sc, val] {
        const int nv = static_cast<int>(gtk_range_get_value(GTK_RANGE(sc)) + (gtk_range_get_value(GTK_RANGE(sc)) < 0 ? -0.5 : 0.5));
        gtk_label_set_text(GTK_LABEL(val), value_text(id, nv).c_str());
        if (!g_page || g_page->filling) return;
        if (nv != fm->setting(id)) fm->put_setting(id, nv);
    });
    connect_event(sc, "button-press-event", [sc, id](GdkEvent* e) {
        GdkEventButton* b = reinterpret_cast<GdkEventButton*>(e);
        if (b->type == GDK_2BUTTON_PRESS) { const FmRow* rr = row_of(id); if (rr) gtk_range_set_value(GTK_RANGE(sc), rr->def); return true; }
        return false;
    });
    connect_event(name_box, "button-press-event", [sc, id](GdkEvent*) {
        const FmRow* rr = row_of(id);
        if (rr) gtk_range_set_value(GTK_RANGE(sc), rr->def);
        return true;
    });
    gtk_grid_attach(GTK_GRID(grid), name_box, col, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sc, col + 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), val, col + 2, row, 1, 1);
    p.scales[id] = sc;
    return sc;
}

GtkWidget* combo_row(Page& p, GtkWidget* grid, int row, int col, uint16_t id, const char* text, const std::string& what)
{
    const FmRow* r = row_of(id);
    GtkWidget* name = make_label(text);
    GtkWidget* c = gtk_combo_box_text_new();
    hide_default_mark_when_closed(c);
    attach_type_ahead(c);
    int sel = 0;
    std::vector<std::pair<int, const char*>> opts;
    if (r) opts = r->opts;
    for (size_t i = 0; i < opts.size(); i++) {
        std::string t = opts[i].second;
        if (r && opts[i].first == r->def) t += " (default)";
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), t.c_str());
        if (opts[i].first == p.fm->setting(id)) sel = static_cast<int>(i);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), sel);
    set_tooltip(c, tip_text(id, what));
    set_tooltip(name, tip_text(id, what));
    synths::FmLinuxOutput* fm = p.fm;
    connect(c, "changed", [fm, id, c, opts] {
        if (!g_page || g_page->filling) return;
        const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(c));
        if (i >= 0 && i < static_cast<int>(opts.size()) && opts[static_cast<size_t>(i)].first != fm->setting(id)) fm->put_setting(id, opts[static_cast<size_t>(i)].first);
    });
    gtk_grid_attach(GTK_GRID(grid), name, col, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), c, col + 1, row, 1, 1);
    p.combos[id] = c;
    return c;
}

GtkWidget* new_tab(Page& p, const char* title)
{
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    // on a screen too low for the page the tab scrolls; elsewhere the window opens at the tab's full height
    GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroller), GTK_SHADOW_NONE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
    gtk_container_add(GTK_CONTAINER(scroller), box);
    gtk_viewport_set_shadow_type(GTK_VIEWPORT(gtk_bin_get_child(GTK_BIN(scroller))), GTK_SHADOW_NONE);
    gtk_notebook_append_page(GTK_NOTEBOOK(p.notebook), scroller, gtk_label_new(title));
    return box;
}

GtkWidget* new_grid()
{
    GtkWidget* g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 6);
    gtk_grid_set_column_spacing(GTK_GRID(g), 8);
    return g;
}

GtkWidget* framed(GtkWidget* box, const char* title, GtkWidget* content)
{
    GtkWidget* f = gtk_frame_new(title);
    gtk_container_set_border_width(GTK_CONTAINER(content), 8);
    gtk_container_add(GTK_CONTAINER(f), content);
    gtk_box_pack_start(GTK_BOX(box), f, FALSE, FALSE, 0);
    return f;
}

GtkWidget* note(const char* text)
{
    GtkWidget* l = make_label(text);
    wrap_text(l, 70);
    return l;
}

// what the figures of a Statistics line count, by the line's first label, as on Windows (fm_settings_page.inc fm_stat_tip).
const char* stat_tip(const std::string& line)
{
    static const struct { const char* start; const char* tip; } kTips[] = {
        { "Sample rate:", "The rate the synth makes its sound at." },
        { "Voice limit:", "Voice limit: the most notes that can sound at once now. Maximum: the highest limit this engine takes. Voices reserved: "
                          "the voices the engine has memory set aside for now. Engine resets: how many times the engine's settings went back to "
                          "their defaults and the player put its voice limit back." },
        { "Refused voice limit:", "A voice limit the engine could not reserve memory for, and how many times that happened; the limit before it stays." },
        { "Received:", "Received: MIDI messages that reached the synth. Dropped: messages it threw away (\"too late\": of those, the ones that "
                       "came too late to play). Skipped at Stop: messages still waiting when playback stopped." },
        { "Queued:", "Queued: messages received but not yet given to the engine, now. Blocks carried over: pieces of sound that ended with "
                     "messages still queued, which then went into the next piece." },
        { "Sound output:", "The sound device in use, the rate it runs at, and how much sound is kept ready for it." },
        { "Given to engine:", "The engine's own counts: messages given to it, refused by it, played, and played late." },
        { "Voices playing:", "Notes sounding now, and the most at once since the statistics were last reset." },
        { "Automatic voice limit:", "Cap: the most voices the automatic voice limit allows. Allowed now: what it allows at this moment. Faded out: "
                                    "notes it faded out early to keep up." },
        { "Sound gaps:", "How many times the sound output ran out of sound (an audio dropout), since the statistics were last reset." },
    };
    for (const auto& t : kTips) if (line.compare(0, std::char_traits<char>::length(t.start), t.start) == 0) return t.tip;
    return "";
}

// General MIDI sounds chosen or not: the note beside the list, and what works only with them.
void show_mode(Page& p, bool gm)
{
    gtk_label_set_text(GTK_LABEL(p.set_note), gm ? "General MIDI" : "no drum channel");
    gtk_widget_set_sensitive(p.drums, gm);
    gtk_widget_set_sensitive(p.gm_reset, gm);
}

// the line about the file (what it is and lacks, or in red why it was refused or cannot be played) in the place of Stereo
// drums, which is only for the native sounds: never both. The window grows by what the line needs more.
void place_file_line(Page& p)
{
    const std::string& all = p.file_error.empty() ? p.file_info : p.file_error;
    gchar* safe = g_markup_escape_text(all.c_str(), -1);
    const bool bad = !p.file_error.empty() || p.file_bad;
    gtk_label_set_markup(GTK_LABEL(p.file_line), bad && !all.empty() ? ("<span foreground=\"" + text_colour(0xC81E1E) + "\">" + safe + "</span>").c_str() : safe);
    g_free(safe);
    set_tooltip(p.file_line, all);
    gtk_widget_set_visible(p.file_line, !all.empty());
    gtk_widget_set_visible(p.drums, all.empty());
    if (!gtk_widget_get_mapped(p.window)) return;
    const int width = gtk_widget_get_allocated_width(p.window), height = gtk_widget_get_allocated_height(p.window);
    int need = 0;
    gtk_widget_get_preferred_height_for_width(p.window, width, nullptr, &need);
    const GdkRectangle work = work_area_of(p.window);
    if (work.height > 0) need = std::min(need, std::max(300, work.height - 70));
    if (need > height) gtk_window_resize(GTK_WINDOW(p.window), width, need);
}

// ---- the Sound tab's list: General MIDI banks, the remembered file, "From a file...", a divider, the other banks. A remembered file of DX7
// voices is not General MIDI: its line is the last one, below the divider (model: fill_sound_set in fm_settings_page.inc)
void fill_sound_set(Page& p)
{
    p.filling = true;
    const synths::FmBankState file = p.fm->bank_file();
    GtkListStore* list = GTK_LIST_STORE(gtk_combo_box_get_model(GTK_COMBO_BOX(p.sound_set)));
    auto add = [&](const std::string& text, int what) {   // (the divider cannot be chosen: the list passes over it)
        gtk_list_store_insert_with_values(list, nullptr, -1, 0, text.c_str(), 1, what != kDividerRow, -1);
        p.sound_map.push_back(what);
    };
    const std::vector<synths::FmSoundChoice>& all = synths::fm_sound_choices();
    const bool gm = p.fm->setting(0x0C00) != 0;
    const int in_force = p.fm->file_choice();   // 0 another set, 1 the file as a General MIDI set, 2 as DX7 voices
    const bool keys = gtk_container_get_focus_child(GTK_CONTAINER(p.sound_set)) != nullptr;   // GTK takes the keyboard from a list while it is empty
    gtk_list_store_clear(list);
    p.sound_map.clear();
    int sel = -1;
    bool divided = false;
    auto file_line = [&](bool dx7) {
        if (dx7 ? in_force == 2 : gm && in_force == 1) sel = static_cast<int>(p.sound_map.size());
        if (!file.path.empty() && file.dx7 == dx7) add(shown_text(file.name) + " (file)", kFileRow);
    };
    p.file_info.clear();
    p.file_bad = false;
    if (in_force == 2 || (gm && in_force == 1)) {
        p.file_bad = !file.error.empty();
        p.file_info = p.file_bad ? file.error : file.format + ".";
        if (!p.file_bad) for (const std::string& n : file.notes) p.file_info += " " + n;
        p.file_info = shown_text(p.file_info);
    }
    for (size_t i = 0; i < all.size(); i++) {
        if (!all[i].gm_mode && !divided && !p.sound_map.empty()) {
            file_line(false);
            add("From a file...", kOpenFileRow);
            add(kDivider, kDividerRow);
            divided = true;
        }
        const FmRow* r = row_of(all[i].row);
        std::string t = all[i].label;
        if (r && all[i].value == r->def && (all[i].gm_mode != 0) == (row_of(0x0C00)->def != 0)) t += " (default)";
        if ((all[i].gm_mode != 0) == gm && all[i].value == p.fm->setting(all[i].row)) sel = static_cast<int>(p.sound_map.size());
        add(t, static_cast<int>(i));
    }
    file_line(true);
    gtk_combo_box_set_active(GTK_COMBO_BOX(p.sound_set), sel);
    if (keys) gtk_widget_grab_focus(p.sound_set);   // the next arrow key went to another control, up to the volume
    show_mode(p, gm);
    p.filling = false;
    place_file_line(p);
}

// The next line of the closed list that is a set; at either end it stays where it is. Always true: the step is dealt with.
bool step_sound_set(int by)
{
    if (!g_page) return false;
    const Page& p = *g_page;
    const int n = static_cast<int>(p.sound_map.size());
    int i = gtk_combo_box_get_active(GTK_COMBO_BOX(p.sound_set));
    if (i < 0) return false;
    do i += by; while (i >= 0 && i < n && (p.sound_map[static_cast<size_t>(i)] == kOpenFileRow || p.sound_map[static_cast<size_t>(i)] == kDividerRow));
    if (i >= 0 && i < n) gtk_combo_box_set_active(GTK_COMBO_BOX(p.sound_set), i);
    return true;
}

// (project decision). Refused: its sentence is shown and the set that played goes on.
void choose_bank_file(Page& p, const std::string& path)
{
    std::string error;
    const bool ok = p.fm->load_bank_file(path, error);
    p.file_error = ok ? std::string() : shown_text(error) + " The sound set was not changed.";
    fill_sound_set(p);
}
const char kBankTypes[] = " wopl opli op2 tmb ibk sbi bnk ad opl syx ";   // the box and a drop take the same endings, in capitals too (Windows: ask_bank_file)
GtkFileFilter* bank_filter()
{
    GtkFileFilter* banks = gtk_file_filter_new();
    std::string name;
    gchar** types = g_strsplit(std::string(kBankTypes + 1, sizeof kBankTypes - 3).c_str(), " ", -1);
    for (int i = 0; types[i]; ++i) {
        std::string pattern = "*.";
        for (const char* c = types[i]; *c; ++c) {
            if (g_ascii_isalpha(*c)) pattern += std::string("[") + *c + static_cast<char>(g_ascii_toupper(*c)) + "]"; else pattern += *c;
        }
        gtk_file_filter_add_pattern(banks, pattern.c_str());
        name += std::string(name.empty() ? "*." : "; *.") + types[i];
    }
    g_strfreev(types);
    gtk_file_filter_set_name(banks, ("FM sound banks (" + name + ")").c_str());
    return banks;
}
std::string ask_bank_file(GtkWidget* window)
{
    GtkWidget* dialog = gtk_file_chooser_dialog_new("Open a bank of FM sounds", GTK_WINDOW(window), GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), bank_filter());
    GtkFileFilter* all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);
    std::string path;
    if (run_tracked_dialog(dialog) == GTK_RESPONSE_ACCEPT)
        if (char* file = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog))) { path = file; g_free(file); }
    gtk_widget_destroy(dialog);
    return path;
}
gboolean open_bank_file(gpointer)   // after the list has closed; Cancel keeps the set
{
    if (!g_page) return G_SOURCE_REMOVE;
    const std::string path = g_page->ask_file ? g_page->ask_file() : ask_bank_file(g_page->window);
    if (!g_page) return G_SOURCE_REMOVE;   // the window was closed meanwhile
    if (path.empty()) fill_sound_set(*g_page); else choose_bank_file(*g_page, path);
    return G_SOURCE_REMOVE;
}

// ---- the Sound tab's level meter. The bar, the light and the number formats are the Sonivox page's (synth_page.cpp
// draw_bar, draw_clip, level_text, peak_text: private to that file; keep the two in step).
const unsigned kBadColour = 0xC81E1E, kLightColour = 0xD24646;
void set_rgb(cairo_t* cr, unsigned rgb, double alpha = 1.0) { cairo_set_source_rgba(cr, ((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0, alpha); }
double fraction_of_db(double db) { return db <= -119 ? 0.0 : std::max(0.0, std::min(1.0, std::pow(10.0, db / 20.0))); }
std::string db_text(double db, bool tenths)
{
    if (db < (tenths ? -99.0 : -60.0)) return "-- dB";
    char b[40];
    if (tenths) std::snprintf(b, sizeof b, db > 0.05 ? "+%.1f dB" : "%.1f dB", db);
    else std::snprintf(b, sizeof b, db > 0.5 ? "+%.0f dB" : "%.0f dB", db);
    return b;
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
bool light_text(GtkWidget* w)   // the desktop's theme is a dark one (its text is light)
{
    GdkRGBA c;
    gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &c);
    return c.red * 0.3 + c.green * 0.6 + c.blue * 0.1 > 0.5;
}
// "LEVEL  -12 dB": a small caption, then the number, red when `bad`
void level_words(GtkWidget* label, const std::string& caption, const std::string& value, bool bad)
{
    std::string m = "<small>" + caption + "</small>  ";
    m += bad ? "<span foreground=\"" + text_colour(kBadColour) + "\">" + value + "</span>" : value;
    if (m != gtk_label_get_label(GTK_LABEL(label))) gtk_label_set_markup(GTK_LABEL(label), m.c_str());
}
void draw_level_bar(Page& p, cairo_t* cr, GtkWidget* w)
{
    const double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    rounded_rect(cr, 0.5, 0.5, W - 1, H - 1, 4);
    cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.12);
    cairo_fill_preserve(cr);
    cairo_save(cr);
    cairo_clip(cr);
    const double frac = p.level.running ? fraction_of_db(FmCore::meter_db(p.level.level)) : 0.0, peak = FmCore::meter_db(p.level.peak);
    if (frac > 0) {
        cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, W, 0);   // one gradient over the whole width, so a colour stays where it is
        auto stop = [&](double at, unsigned rgb) { cairo_pattern_add_color_stop_rgb(g, at, ((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0); };
        stop(0.0, 0x41A55A); stop(0.30, 0x41A55A); stop(0.65, 0xD79B23); stop(0.92, kLightColour); stop(1.0, kLightColour);
        cairo_set_source(cr, g);
        cairo_rectangle(cr, 0, 0, W * frac, H);
        cairo_fill(cr);
        cairo_pattern_destroy(g);
    }
    if (p.level.running && peak > -60.0) {   // a thin mark where the highest level reached
        if (peak > 0.05) set_rgb(cr, kBadColour); else { const double g = light_text(w) ? 0.85 : 0.25; cairo_set_source_rgba(cr, g, g, g, 0.9); }
        cairo_rectangle(cr, std::min(W - 2, W * fraction_of_db(peak)), 0, 2, H);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    rounded_rect(cr, 0.5, 0.5, W - 1, H - 1, 4);
    cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.9);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}
// 1 = the count grew just now, 2 = less than a second ago, 4 = something is counted, 8 = the limiter is on (LIMIT, else CLIP)
int level_light_state(const Page& p)
{
    const gint64 left = p.bright_until_us - g_get_monotonic_time();
    return (left > 900000 ? 1 : left > 0 ? 2 : 0) | (p.level.over > 0 ? 4 : 0) | (p.level.limiter ? 8 : 0);
}
PangoLayout* light_layout(GtkWidget* w, const char* text)
{
    PangoLayout* layout = gtk_widget_create_pango_layout(w, text);
    PangoFontDescription* fd = pango_font_description_new();
    pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    return layout;
}
void draw_level_light(Page& p, cairo_t* cr, GtkWidget* w)
{
    const double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    const int s = p.light_drawn < 0 ? 0 : p.light_drawn;
    const bool bright = (s & 1) != 0, red = (s & 6) != 0;
    rounded_rect(cr, 1, 1, W - 2, H - 2, 4);
    if (bright) set_rgb(cr, kLightColour); else if (s & 2) set_rgb(cr, kLightColour, 0.25); else cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.12);
    cairo_fill_preserve(cr);
    if (red) set_rgb(cr, kLightColour); else cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.9);
    cairo_set_line_width(cr, red ? 2.0 : 1.0);   // the outline stays red while something is counted
    if (!bright) cairo_stroke(cr); else cairo_new_path(cr);
    PangoLayout* layout = light_layout(w, (s & 8) ? "LIMIT" : "CLIP");
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    if (bright) cairo_set_source_rgb(cr, 1, 1, 1); else if (red) set_rgb(cr, kLightColour); else { const double g = light_text(w) ? 0.75 : 0.35; cairo_set_source_rgba(cr, g, g, g, 1); }
    cairo_move_to(cr, (W - tw) / 2.0, (H - th) / 2.0);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}
// The bar and the light are as tall as the light's word, at the present Application scale.
void set_level_sizes(Page& p)
{
    if (!p.level_bar) return;
    int tw = 0, th = 16;
    PangoLayout* layout = light_layout(p.window, "LIMIT");
    pango_layout_get_pixel_size(layout, &tw, &th);
    g_object_unref(layout);
    gtk_widget_set_size_request(p.level_bar, 100, th + 8);
    gtk_widget_set_size_request(p.level_light, std::max(ScaleStyle::instance().px(64), tw + 8), th + 8);
}
void level_tips(Page& p)
{
    set_tooltip(p.level_light, p.limiter_shown
        ? "Lights up when the limiter turns a loud passage down. To stop that, lower FM gain on the Advanced tab; Volume makes everything quieter but does not change it."
        : "Lights up when the sound is too loud and gets cut (clipped), which distorts it. To stop that, lower FM gain or turn on the Limiter, both on the Advanced tab.");
    set_tooltip(p.over_label, p.limiter_shown
        ? "How many short pieces of sound (blocks) the limiter turned down."
        : "How many short pieces of sound (blocks) were too loud and got cut.");
}
// Measured while the window is shown and not minimised (no cost otherwise), on every tab: turning it on starts the highest level and the
// count again, and FM gain and the Limiter, which act on them, are on the Advanced tab.
void level_watch() { if (g_page) g_page->fm->meter_watch(LiveDisplay::page_visible(g_page->live_page)); }
void refresh_level(Page& p)
{
    if (!p.level_bar) return;
    const gint64 now = g_get_monotonic_time();
    if (p.fm->limiter_acts() != p.limiter_shown) {   // the count changes its meaning: it starts again
        p.limiter_shown = !p.limiter_shown;
        p.fm->meter_reset();
        level_tips(p);
    }
    p.level = p.fm->meter_reading(static_cast<uint32_t>(now / 1000));
    p.level.level = std::min(p.level.level, p.level.peak);   // (after a reset the level is still falling: never above the highest)
    const FmCore::MeterReading& m = p.level;
    if (m.over > p.over_seen) p.bright_until_us = now + 1000000; else if (m.over == 0) p.bright_until_us = 0;
    p.over_seen = m.over;
    if (p.notebook && gtk_notebook_get_current_page(GTK_NOTEBOOK(p.notebook)) > 0) return;   // another tab is shown
    const double level = FmCore::meter_db(m.level), peak = FmCore::meter_db(m.peak);
    std::string count = app::ui_word(m.limiter ? app::UiWord::LimitedBlocks : app::UiWord::ClippedBlocks);
    for (char& c : count) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    level_words(p.level_label, "LEVEL", m.running ? db_text(level, false) : "-- dB", m.running && level > 0.05);
    level_words(p.peak_label, "PEAK", m.running ? db_text(peak, true) : "-- dB", m.running && peak > 0.05);
    level_words(p.over_label, count, synths::format_count(m.over), m.over > 0);
    const uint64_t gaps = p.test_gaps >= 0 ? static_cast<uint64_t>(p.test_gaps) : p.fm->sound_dropouts();   // (project decision): the Statistics tab's figure
    level_words(p.gaps_label, "SOUND GAPS", synths::format_count(gaps), gaps > 0);
    const int w = gtk_widget_get_allocated_width(p.level_bar);
    const int bar = m.running ? static_cast<int>(w * fraction_of_db(level)) : 0;
    const int mark = m.running && peak > -60.0 ? static_cast<int>(w * fraction_of_db(peak)) * 2 + (peak > 0.05 ? 1 : 0) : -1;
    if (bar != p.bar_drawn || mark != p.mark_drawn) { p.bar_drawn = bar; p.mark_drawn = mark; gtk_widget_queue_draw(p.level_bar); }
    const int light = level_light_state(p);
    if (light != p.light_drawn) { p.light_drawn = light; gtk_widget_queue_draw(p.level_light); }
}
void build_level(Page& p, GtkWidget* tab)
{
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget* numbers = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    for (GtkWidget** l : { &p.level_label, &p.peak_label, &p.over_label, &p.gaps_label }) { *l = make_label(""); gtk_label_set_use_markup(GTK_LABEL(*l), TRUE); }
    gtk_box_pack_start(GTK_BOX(numbers), p.level_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(numbers), p.gaps_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(numbers), p.over_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(numbers), p.peak_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), numbers, FALSE, FALSE, 0);
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    p.level_bar = gtk_drawing_area_new();
    p.level_light = gtk_drawing_area_new();
    p.reset_counts = gtk_button_new_with_label("Reset counters");
    for (GtkWidget* w : { p.level_bar, p.level_light }) gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    set_level_sizes(p);
    gtk_box_pack_start(GTK_BOX(row), p.level_bar, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), p.level_light, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), p.reset_counts, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab), box, FALSE, FALSE, 0);
    Page* pp = &p;
    connect_draw(p.level_bar, [pp](cairo_t* cr, GtkWidget* w) { draw_level_bar(*pp, cr, w); });
    connect_draw(p.level_light, [pp](cairo_t* cr, GtkWidget* w) { draw_level_light(*pp, cr, w); });
    const char* tip = "How loud the sound is now. Above 0 dB, in red, is how much too loud it is before the limiter turns it down or, with the limiter off, before it is cut.";
    set_tooltip(p.level_bar, tip);
    set_tooltip(p.level_label, tip);
    set_tooltip(p.peak_label, "The highest level since this window was opened, a new song started, the position in the song was changed or the counters were reset.");
    set_tooltip(p.gaps_label, "How many times the sound stopped for a moment because the next piece was not ready in time. If this grows, raise the Sound buffer or lower Maximum notes at once. Counted since the counters were last reset.");
    set_tooltip(p.reset_counts, "Puts PEAK, the counts above and the counts on the Statistics tab back to zero.");
    synths::FmLinuxOutput* fm = p.fm;
    connect(p.reset_counts, "clicked", [fm] { fm->restart_statistics(); if (g_page) refresh_level(*g_page); });
    p.limiter_shown = fm->limiter_acts();
    level_tips(p);
}

// called at the screen's rate (live_display.h), so nothing is set that did not change. `statistics`: the figures
// follow the statistics rate (every update, or every second one on a tier that halves the statistics).
void refresh_meter(Page& p, bool statistics = true)
{
    refresh_level(p);
    FmCore::LoadReading r = p.fm->load_reading();
    // (project decision; "UI drawings
    // are supposed to have the same high refresh rate everywhere on all platforms"): the busiest callback since the previous refresh,
    // at every refresh (the screen's rate), kept while no callback came (LoadReading::fresh), as the Windows FM page. Was: the busiest
    // of the last half second.
    if (r.fresh || !r.running) p.busy_shown = r.running ? r.busy_pct : 0;
    r.busy_pct = p.busy_shown;
    const double level = r.running ? std::min(100, r.busy_pct) : 0;
    if (level != gtk_level_bar_get_value(GTK_LEVEL_BAR(p.meter))) gtk_level_bar_set_value(GTK_LEVEL_BAR(p.meter), level);
    char b[200];
    // (project decision of 12-17 so far" wording after 'most' (or restructure the "Voices playing:" line
    // to how a UI is supposed to present it), and let the limit number automatically update based on how the limit changes with automatic
    // voice limit"): the Windows player's line (fm_settings_page.inc refresh_meter), the limit being what the automatic limit allows now.
    const synths::FmCore::AutoVoiceReading al = p.fm->auto_voice_reading();
    const unsigned limit_now = (r.running && al.enabled && al.allowed > 0) ? static_cast<unsigned>(al.allowed) : r.voice_limit;
    if (!r.running) {
        set_text(GTK_LABEL(p.meter_text), "not playing");
        std::snprintf(b, sizeof b, "Voices playing: - of %u", limit_now);
    } else {
        std::snprintf(b, sizeof b, r.busy_pct > 100 ? "%d %%  (too slow)" : "%d %%", r.busy_pct);
        set_text(GTK_LABEL(p.meter_text), b);
        std::snprintf(b, sizeof b, "Voices playing: %u of %u    Most: %u", r.voices, limit_now, r.voices_peak);
    }
    set_text(GTK_LABEL(p.voices_text), b);
    char w[220] = {};
    if (r.running && r.voice_in_force != 0 && r.voice_in_force != r.voice_limit)
        std::snprintf(w, sizeof w, "Not enough memory for %u notes at once: the limit in force is %u.", r.voice_limit, r.voice_in_force);
    set_text(GTK_LABEL(p.voices_warn), w);
    // after a refused rate change the rate in force is shown again
    const FmRow* rr = row_of(synths::kFmRateHz);
    if (rr && p.rate_combo) {
        for (size_t i = 0; i < rr->opts.size(); i++)
            if (rr->opts[i].first == static_cast<int>(p.fm->sample_rate()) && gtk_combo_box_get_active(GTK_COMBO_BOX(p.rate_combo)) != static_cast<int>(i)) {
                p.filling = true;
                gtk_combo_box_set_active(GTK_COMBO_BOX(p.rate_combo), static_cast<int>(i));
                p.filling = false;
            }
    }
    if (!statistics) return;
    const gint64 t0 = g_get_monotonic_time();
    const synths::SynthTextStats t = p.fm->statistics();
    for (int i = 0; i < kStatLines; i++) {
        const std::string s = static_cast<size_t>(i) < t.lines.size() ? t.lines[static_cast<size_t>(i)] : std::string();
        if (s != gtk_label_get_text(GTK_LABEL(p.stat_line[i]))) { gtk_label_set_text(GTK_LABEL(p.stat_line[i]), s.c_str()); set_tooltip(p.stat_line[i], stat_tip(s)); }
    }
    live_display().page_statistics_cost(g_get_monotonic_time() - t0);
}

// Not drawing: the Sound buffer box shows a setting changed from outside. the meter and the figures are no longer
// updated from this timer; the shared live display updates them at the screen's rate, see open_now.)
gboolean on_timer(gpointer)
{
    if (!g_page) return G_SOURCE_REMOVE;
    if (g_page->buffer_follow) g_page->buffer_follow();
    return G_SOURCE_CONTINUE;
}

void rebuild_after_reset();

void build_sound(Page& p)
{
    GtkWidget* tab = new_tab(p, "Sound");
    GtkWidget* g = new_grid();
    GtkWidget* sl = make_label("Sound set:");
    GtkListStore* list = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_BOOLEAN);   // the text, and whether the row can be chosen
    p.sound_set = gtk_combo_box_new_with_model(GTK_TREE_MODEL(list));
    g_object_unref(list);
    GtkCellRenderer* cell = gtk_cell_renderer_text_new();
    g_object_set(cell, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, "width-chars", 30, nullptr);   // a long file name does not widen the window
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(p.sound_set), cell, TRUE);
    gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(p.sound_set), cell, "text", 0, "sensitive", 1, nullptr);
    hide_default_mark_when_closed(p.sound_set);
    attach_type_ahead(p.sound_set);
    gtk_widget_set_hexpand(p.sound_set, TRUE);
    const std::string tip = "The sounds the synth plays. The General MIDI sounds above the divider play MIDI files: every channel plays the "
        "instrument the song chooses, and channel 10 plays drums. \"From a file...\" plays a bank of FM sounds that was made for the Sound "
        "Blaster's FM chip (WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL), or the voices of a Yamaha DX7 (SYX); you can also drop such a file on this window. The sets "
        "below the divider are not General MIDI: the FM-1 factory DX7 voices, and a DX7 file once you have chosen one. There each channel plays one of "
        "these voices by its program number, and there is no drum channel (channel 10 plays an ordinary voice). Picking a sound sets "
        "the mode, silences the notes and resets all 16 channels. Default: Sonivox native FM sounds.";
    set_tooltip(p.sound_set, tip);
    set_tooltip(sl, tip);
    gtk_grid_attach(GTK_GRID(g), sl, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), p.sound_set, 1, 0, 2, 1);
    p.set_note = make_label("");
    gtk_label_set_width_chars(GTK_LABEL(p.set_note), 15);   // the longer of its two texts: the list keeps its width
    gtk_grid_attach(GTK_GRID(g), p.set_note, 3, 0, 1, 1);
    p.drums = check(p, g, 1, 1, 2, 0x0C05, "Stereo drums (Sonivox native sounds)",
                    "Spreads the drums of the Sonivox native sounds left and right (General MIDI sounds only).");
    p.file_line = make_label("");   // in the place of Stereo drums while there is something to say
    wrap_text(p.file_line, 40);
    gtk_label_set_lines(GTK_LABEL(p.file_line), 2);
    gtk_label_set_ellipsize(GTK_LABEL(p.file_line), PANGO_ELLIPSIZE_END);   // (the tooltip has all of it)
    gtk_grid_attach(GTK_GRID(g), p.file_line, 1, 1, 3, 1);
    for (GtkWidget* w : { p.file_line, p.drums }) gtk_widget_set_no_show_all(w, TRUE);
    slider(p, g, 2, 0, synths::kFmVolume, "Volume:", "How loud the synth plays, from 0 to 200 percent.", 300);
    gtk_box_pack_start(GTK_BOX(tab), g, FALSE, FALSE, 0);
    build_level(p, tab);

    GtkWidget* rg = new_grid();
    check(p, rg, 0, 0, 1, 0x0550, "Reverb", "Adds the sound of a room (reverb). Its settings are on the Effects tab.");
    slider(p, rg, 0, 1, 0x0C03, "Reverb send for new songs:", "How much reverb every channel starts with (controller 91). A change counts from the next General MIDI reset, which many songs send at their start.", 180);
    check(p, rg, 0, 1, 1, 0x0530, "Chorus", "Makes the sound wider and fuller (chorus). Its settings are on the Effects tab.");
    framed(tab, "Reverb and chorus", rg);

    p.gm_reset = gtk_button_new_with_label("General MIDI Reset");
    set_tooltip(p.gm_reset, "Sets all 16 channels back to their General MIDI starting values: volume, pan, reverb send, bend range and program. Works only with the General MIDI sounds.");
    synths::FmLinuxOutput* fm = p.fm;
    connect(p.gm_reset, "clicked", [fm] { fm->send_gm_reset(); });
    GtkWidget* rb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(rb), p.gm_reset, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rb), note("Sets all 16 channels back to their starting values, as a song can do itself (General MIDI System On)."), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(tab), rb, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab), note("Every change applies at once, also while a song plays."), FALSE, FALSE, 0);

    connect(p.sound_set, "changed", [fm] {
        if (!g_page || g_page->filling) return;
        Page& pp = *g_page;
        const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(pp.sound_set));
        if (i < 0 || i >= static_cast<int>(pp.sound_map.size())) return;
        const int what = pp.sound_map[static_cast<size_t>(i)];
        if (what == kOpenFileRow) { g_idle_add(open_bank_file, nullptr); return; }
        if (what == kFileRow) { choose_bank_file(pp, fm->bank_file().path); return; }   // read again: it may be back or changed
        pp.file_error.clear();
        if (what < 0) { fill_sound_set(pp); return; }   // the divider is not a choice
        const synths::FmSoundChoice& c = synths::fm_sound_choices()[static_cast<size_t>(pp.sound_map[static_cast<size_t>(i)])];
        if ((fm->setting(0x0C00) != 0) != (c.gm_mode != 0)) fm->put_setting(0x0C00, c.gm_mode);   // the bank sets the mode
        if (fm->setting(c.row) != c.value) fm->put_setting(c.row, c.value);
        fill_sound_set(pp);
    });
    // the closed list goes from set to set with the arrow keys and the wheel. On "From a file..." that opens the file box, and
    // Cancel goes back to the set above it, so the sets below are out of reach: these steps pass over that line. The opened list has it.
    connect_event(p.sound_set, "key-press-event", [](GdkEvent* e) {
        if (e->key.state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SHIFT_MASK | GDK_SUPER_MASK)) return false;
        switch (e->key.keyval) {
        case GDK_KEY_Down: case GDK_KEY_KP_Down: case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: return step_sound_set(1);
        case GDK_KEY_Up: case GDK_KEY_KP_Up: case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: return step_sound_set(-1);
        default: return false;
        }
    });
    connect_event(p.sound_set, "scroll-event", [](GdkEvent* e) {
        return e->scroll.direction == GDK_SCROLL_DOWN ? step_sound_set(1) : e->scroll.direction == GDK_SCROLL_UP ? step_sound_set(-1) : false;
    });
    fill_sound_set(p);
}

GtkWidget* effect_box(Page& p, uint16_t on_id, const char* name, const char* what,
                      std::initializer_list<std::pair<uint16_t, const char*>> rows)
{
    GtkWidget* g = new_grid();
    int r = 0;
    for (const std::pair<uint16_t, const char*>& rr : rows) {
        if (rr.first == 0x0511) combo_row(p, g, r, 0, rr.first, rr.second, "Which part of the sound the filter lets through.");
        else slider(p, g, r, 0, rr.first, rr.second, "0 to 127.", 120, 10);
        ++r;
    }
    GtkWidget* f = gtk_frame_new(nullptr);
    GtkWidget* c = check(p, nullptr, 0, 0, 1, on_id, name, what);
    gtk_frame_set_label_widget(GTK_FRAME(f), c);
    gtk_container_set_border_width(GTK_CONTAINER(g), 8);
    gtk_container_add(GTK_CONTAINER(f), g);
    return f;
}

void build_effects(Page& p)
{
    GtkWidget* tab = new_tab(p, "Effects");
    GtkWidget* cols = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(cols), 8);
    gtk_grid_set_column_spacing(GTK_GRID(cols), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(cols), TRUE);
    gtk_grid_attach(GTK_GRID(cols), effect_box(p, 0x0550, "Reverb", "Adds the sound of a room.", { { 0x0551, "Time:" }, { 0x0552, "Return:" }, { 0x0553, "Damping:" } }), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(cols), effect_box(p, 0x0540, "Delay", "Repeats the sound as an echo.", { { 0x0541, "Time:" }, { 0x0542, "Feedback:" }, { 0x0543, "Return:" }, { 0x0544, "Damping:" } }), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(cols), effect_box(p, 0x0530, "Chorus", "Makes the sound wider and fuller.", { { 0x0531, "Rate:" }, { 0x0532, "Depth:" }, { 0x0533, "Mix:" } }), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(cols), effect_box(p, 0x0520, "Phaser", "Adds a slow, swirling change to the sound.", { { 0x0521, "Rate:" }, { 0x0522, "Depth:" }, { 0x0523, "Feedback:" }, { 0x0524, "Mix:" } }), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(cols), effect_box(p, 0x0500, "Distortion", "Makes the sound rough, like an overdriven amplifier.", { { 0x0501, "Drive:" }, { 0x0502, "Tone:" }, { 0x0503, "Level:" } }), 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(cols), effect_box(p, 0x0510, "Filter", "Lets only the low, the middle or the high part of the sound through.", { { 0x0511, "Type:" }, { 0x0512, "Cutoff:" }, { 0x0513, "Resonance:" } }), 1, 2, 1, 1);
    gtk_box_pack_start(GTK_BOX(tab), cols, FALSE, FALSE, 0);
    check(p, nullptr, 0, 0, 1, 0x0571, "Bypass all effects (their settings are kept)", "Skips the six effects above without changing their settings.");
    gtk_box_pack_start(GTK_BOX(tab), p.checks.back().second, FALSE, FALSE, 0);
}

void build_performance(Page& p)
{
    GtkWidget* tab = new_tab(p, "Performance");
    const FmRow* vr = row_of(0x0400);
    const int lo = vr ? vr->lo : 1, hi = vr ? vr->hi : FmCore::kMaxVoices;
    GtkWidget* vg = new_grid();
    GtkWidget* vl = make_label("Maximum notes at once:");
    p.voice_spin = gtk_spin_button_new_with_range(lo, hi, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(p.voice_spin), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(p.voice_spin), p.fm->setting(0x0400));
    gtk_entry_set_width_chars(GTK_ENTRY(p.voice_spin), 7);
    const std::string vtip = tip_text(0x0400, "The most notes the synth plays at once; more notes need a faster computer. It stays the same after a reset.");
    set_tooltip(p.voice_spin, vtip);
    set_tooltip(vl, vtip);
    synths::FmLinuxOutput* fm = p.fm;
    GtkWidget* spin = p.voice_spin;
    auto colour = [spin](int v) {
        GtkStyleContext* sc = gtk_widget_get_style_context(spin);
        if (app::is_extreme(app::ExtremeBox::PcFmVoiceLimit, v)) gtk_style_context_add_class(sc, kExtremeClass);
        else gtk_style_context_remove_class(sc, kExtremeClass);
    };
    colour(p.fm->setting(0x0400));
    connect(spin, "value-changed", [fm, spin, colour] {   // arrows apply at once; a typed number when Enter is pressed or the box loses focus
        const int v = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin));
        colour(v);
        if (!g_page || g_page->filling) return;
        if (v != fm->setting(0x0400)) fm->put_setting(0x0400, v);
    });
    char range[48];
    std::snprintf(range, sizeof range, "(%d to %d)", lo, hi);
    gtk_grid_attach(GTK_GRID(vg), vl, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(vg), p.voice_spin, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(vg), make_label(range), 2, 0, 1, 1);
    // the label is the lead's recommended wording (the user's wording question is open): change it here, in
    // win32/fm_settings_page.inc and in Android's FmSettingsActivity together.
    check(p, vg, 0, 1, 3, 0x0401, "Automatic voice limit",
          "Off by default. On: when making the sound takes nearly all the time there is, new notes start in a simpler form; while the computer cannot make the sound in time (for longer than a moment), the synth fades some notes out early; when there is less to do, it allows more again. Off: every note plays in full, up to Maximum notes at once.");
    framed(tab, "Voices", vg);

    GtkWidget* tg = new_grid();
    {   // the scrub-or-type box with the list of common values
        const FmRow* r = row_of(synths::kFmBufferMs);
        synths::FmLinuxOutput* fm = p.fm;
        GtkWidget* name = make_label("Sound buffer:");
        gtk_label_set_width_chars(GTK_LABEL(name), 13);
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtkui::ScrubEntry* se = gtkui::ms_box([fm] { return fm->setting(synths::kFmBufferMs); }, r ? r->lo : 20, r ? r->hi : 500, r ? r->def : 40, 110, nullptr,
                                              [fm](int ms) { fm->put_setting(synths::kFmBufferMs, ms); return true; }, p.buffer_follow);
        GtkWidget* automatic = gtk_check_button_new_with_label("Automatic");   // the words of the Windows page
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(automatic), fm->auto_buffer());
        connect(automatic, "toggled", [fm, automatic] { fm->set_auto_buffer(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(automatic)) != FALSE); });
        atk_object_set_name(gtk_widget_get_accessible(automatic), "Automatic sound buffer");
        set_tooltip(automatic, "Raises the Sound buffer by itself when the sound keeps breaking up, one step at a time up to 300 ms. Each step stops the sound for a moment. It never lowers the value; you can always set it yourself.");
        GtkWidget* both = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_pack_start(GTK_BOX(both), se->entry, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(both), automatic, FALSE, FALSE, 0);
        const std::string tip = tip_text(synths::kFmBufferMs, "The sound card's buffer: larger is safer on a slow computer, smaller answers faster. A change restarts the sound.")
            + " Drag to change, click to type, double-click for common values.";
        set_tooltip(name, tip);
        set_tooltip(se->entry, tip);
        gtk_grid_attach(GTK_GRID(tg), name, 0, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(tg), both, 1, 0, 2, 1);
    }
    slider(p, tg, 1, 0, synths::kFmDelayMs, "Fixed delay:", "How much later the notes sound, so that each one can be placed at its exact time.", 300, 13);
    check(p, tg, 0, 2, 3, synths::kFmExactTiming, "Exact note timing",
          "On: each note plays at its exact place, even with a long Sound buffer. At very high message rates this costs some speed. Off: when the Sound buffer is longer than the Fixed delay, notes may play up to about 10 ms early or late.");
    framed(tab, "Timing", tg);

    GtkWidget* og = new_grid();
    p.rate_combo = combo_row(p, og, 0, 0, synths::kFmRateHz, "Sample rate:",
                             "The rate the synth makes its sound at. A change restarts the sound: notes that are sounding stop, and play on from the next note.");
    GtkWidget* ml = make_label("Engine load:");
    p.meter = gtk_level_bar_new_for_interval(0, 100);
    gtk_level_bar_set_mode(GTK_LEVEL_BAR(p.meter), GTK_LEVEL_BAR_MODE_CONTINUOUS);
    gtk_widget_set_hexpand(p.meter, TRUE);
    gtk_widget_set_size_request(p.meter, 260, 14);
    p.meter_text = make_label("");
    const char* mtip = "How much of the available time the computer needs to make the sound. Near 100 % the sound starts to break up.";
    set_tooltip(p.meter, mtip);
    set_tooltip(ml, mtip);
    gtk_grid_attach(GTK_GRID(og), ml, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(og), p.meter, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(og), p.meter_text, 2, 1, 1, 1);
    p.voices_text = make_label("");
    gtk_grid_attach(GTK_GRID(og), p.voices_text, 0, 2, 3, 1);
    framed(tab, "Output", og);
    p.voices_warn = make_label("");
    gtk_label_set_markup(GTK_LABEL(p.voices_warn), "");
    gtk_box_pack_start(GTK_BOX(tab), p.voices_warn, FALSE, FALSE, 0);
}

void build_advanced(Page& p)
{
    GtkWidget* tab = new_tab(p, "Advanced");
    GtkWidget* sg = new_grid();
    check(p, sg, 0, 0, 1, 0x0C01, "Songs may switch the mode (General MIDI System On and Off messages)",
          "On: a song can change between the General MIDI sounds and the other sounds. Off: it cannot; its General MIDI On message still resets the channels while General MIDI sounds are chosen.");
    check(p, sg, 0, 1, 1, 0x0204, "Obey a song's master volume message", "On: a song can change the synth's volume with a Master Volume message.");
    framed(tab, "Songs", sg);
    GtkWidget* lg = new_grid();
    slider(p, lg, 0, 0, 0x0803, "FM gain:", "Sets how loud the sound goes into the limiter, from -24 to +12 dB. Higher makes quiet passages louder, and the limiter turns loud ones down more often. Lower it if LIMIT or CLIP on the Sound tab lights up often.", 300, 9);
    check(p, lg, 0, 1, 3, 0x0804, "Limiter (prevents clipping)", "On: loud passages are turned down smoothly, to just under full level, instead of being cut, which distorts them. Quieter sound is not changed. Off: whatever is too loud is cut.");
    framed(tab, "Output level", lg);
    // (project decision of 12-15): the name is provisional (the user approves it); change it here, in win32/fm_settings_page.inc and in Android's FmSettingsActivity together.
    GtkWidget* og = new_grid();
    combo_row(p, og, 0, 0, 0x0809, "Operator limit:",
              "Off by default (every operator plays). A note started from now on plays with at most 5, 4, 3, 2 or 1 of its operators, which takes less processor time and changes the sound. Banks with six operators per note (such as the DX7 banks) change at every choice; banks with four (such as DMXOPL) change only from 3 operators down. Notes already sounding are not changed.");
    combo_row(p, og, 1, 0, 0x0808, "Drop quiet operators sooner:",   // (project decision of 12-15); name provisional
              "Off by default. An operator that has become very quiet (below 72 dB or 60 dB) is dropped sooner, which takes less processor time and can cut the end of a fading note short.");
    framed(tab, "Processor use", og);
}

void build_statistics(Page& p)
{
    GtkWidget* tab = new_tab(p, "Statistics");
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    for (int i = 0; i < kStatLines; i++) {
        p.stat_line[i] = make_label("");
        wrap_text(p.stat_line[i], 72);
        gtk_label_set_selectable(GTK_LABEL(p.stat_line[i]), TRUE);
        gtk_box_pack_start(GTK_BOX(box), p.stat_line[i], FALSE, FALSE, 0);
    }
    framed(tab, "Synth statistics", box);
}

void close_now()
{
    if (!g_page) return;
    Page* p = g_page;
    g_page = nullptr;
    if (p->timer) g_source_remove(p->timer);
    live_display().detach_page(p->live_page);
    p->fm->meter_watch(false);   // no measuring without the window
    if (p->notebook) g_last_tab = std::max(0, gtk_notebook_get_current_page(GTK_NOTEBOOK(p->notebook)));   // reopened on the tab last shown
    if (p->window) {
        GtkWidget* w = p->window;
        p->window = nullptr;
        gtk_widget_destroy(w);
    }
    delete p;
}

// a screen narrower than the page (640x480; 800 px wide at 150 %): shorter sliders and lists, the effects in one column,
// long tick box texts on two lines, and what is still too wide scrolls sideways inside its tab, so Close and the tabs stay on the screen. Elsewhere nothing changes.
void fit_narrow(GtkWidget* w, int room)
{
    if (GTK_IS_SCALE(w) || GTK_IS_LEVEL_BAR(w)) {
        int height = -1;
        gtk_widget_get_size_request(w, nullptr, &height);
        gtk_widget_set_size_request(w, ScaleStyle::instance().px(100), height);
    } else if (GTK_IS_CHECK_BUTTON(w)) {
        GtkWidget* text = gtk_bin_get_child(GTK_BIN(w));
        if (GTK_IS_LABEL(text)) {
            // a text just too long for its line gets its own line break. GTK measured such a tick box with one line and drew it
            // with two, so the box under it lay over the frame's lower edge (the Advanced tab, 800x600 at 150 %).
            int natural = 0;
            gtk_widget_get_preferred_width(w, nullptr, &natural);
            std::string s = gtk_label_get_text(GTK_LABEL(text));
            size_t cut = s.find(" (");
            if (cut == std::string::npos) cut = s.find(' ', s.size() / 2);
            if (natural > room - ScaleStyle::instance().px(60) && cut != std::string::npos) { s[cut] = '\n'; gtk_label_set_text(GTK_LABEL(text), s.c_str()); }
            wrap_text(text, 60);
        }
    } else if (GTK_IS_SCROLLED_WINDOW(w)) {
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(w), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    } else if (GTK_IS_NOTEBOOK(w)) {
        gtk_notebook_set_scrollable(GTK_NOTEBOOK(w), TRUE);
    } else if (GTK_IS_GRID(w) && gtk_grid_get_column_homogeneous(GTK_GRID(w))) {   // the six effects: one column
        gtk_container_foreach(GTK_CONTAINER(w), +[](GtkWidget* child, gpointer grid) {
            int left = 0, top = 0;
            gtk_container_child_get(GTK_CONTAINER(grid), child, "left-attach", &left, "top-attach", &top, nullptr);
            gtk_container_child_set(GTK_CONTAINER(grid), child, "left-attach", 0, "top-attach", top * 2 + left, nullptr);
        }, w);
    }
    if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), +[](GtkWidget* child, gpointer room) { fit_narrow(child, GPOINTER_TO_INT(room)); }, GINT_TO_POINTER(room));
}

void open_now(GtkWidget* parent, synths::FmLinuxOutput& fm)
{
    if (g_page) { gtk_window_present(GTK_WINDOW(g_page->window)); return; }
    g_page = new Page();
    Page& p = *g_page;
    p.fm = &fm;
    p.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(p.window), "Built-in synth (FM)");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(p.window), GTK_WINDOW(parent));
    gtk_window_set_default_size(GTK_WINDOW(p.window), ScaleStyle::instance().px(640), -1);   // scales with the Application scale (it stayed 640 px at 50 %)
    gtk_container_set_border_width(GTK_CONTAINER(p.window), 12);
    connect_event(p.window, "key-press-event", [](GdkEvent* e) {
        if (reinterpret_cast<GdkEventKey*>(e)->keyval != GDK_KEY_Escape) return false;
        GtkWidget* f = g_page ? gtk_window_get_focus(GTK_WINDOW(g_page->window)) : nullptr;   // Escape in a box being typed in undoes the typing and keeps the page, as on the Sonivox page
        gtkui::ScrubEntry* se = f ? static_cast<gtkui::ScrubEntry*>(g_object_get_data(G_OBJECT(f), "midibn-scrub")) : nullptr;
        if (se && se->typing) return false;
        g_idle_add(+[](gpointer) -> gboolean { close_now(); return G_SOURCE_REMOVE; }, nullptr);
        return true;
    });
    connect_delete(p.window, [] { if (g_page && g_page->voice_spin) gtk_spin_button_update(GTK_SPIN_BUTTON(g_page->voice_spin)); close_now(); return true; });   // a number typed there counts
    GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(p.window), outer);
    p.notebook = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(outer), p.notebook, TRUE, TRUE, 0);
    build_sound(p);
    build_effects(p);
    build_performance(p);
    build_advanced(p);
    build_statistics(p);

    GtkWidget* bb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* restore = gtk_button_new_with_label("Restore Defaults");
    GtkWidget* close = gtk_button_new_with_label("Close");
    set_tooltip(restore, "Sets every setting of this synth back to its default.");
    gtk_box_pack_end(GTK_BOX(bb), close, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bb), restore, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), bb, FALSE, FALSE, 0);
    synths::FmLinuxOutput* fmp = &fm;
    connect(restore, "clicked", [fmp] { fmp->reset_settings(); g_idle_add(+[](gpointer) -> gboolean { rebuild_after_reset(); return G_SOURCE_REMOVE; }, nullptr); });
    connect(close, "clicked", [] { g_idle_add(+[](gpointer) -> gboolean { close_now(); return G_SOURCE_REMOVE; }, nullptr); });

    // a dropped bank of FM sounds does what "From a file..." does; other files are refused in words, a MIDI file goes to the player
    take_dropped_files(p.window, [](const Drop& drop) {
        if (!g_page) return;
        const int which = soundfont_of_drop(drop.files, kBankTypes, static_cast<bool>(g_song_dropped));
        if (which == kDropToPlayer) { g_song_dropped(drop.uri_list); return; }
        if (which < 0) return;
        gtk_notebook_set_current_page(GTK_NOTEBOOK(g_page->notebook), 0);   // where the answer is shown
        choose_bank_file(*g_page, drop.files[static_cast<size_t>(which)]);
    });
    p.live_page.window = p.window;
    connect(p.window, "map", [] { level_watch(); });
    connect(p.window, "unmap", [] { level_watch(); });
    connect_event(p.window, "window-state-event", [](GdkEvent*) { level_watch(); return false; });   // minimised, or shown again

    gtk_widget_show_all(outer);
    {   // never taller than the screen has room for, less a title bar (as the Sonivox page)
        int width = 0, height = 0, least = 0, natural = 0;
        gtk_window_get_default_size(GTK_WINDOW(p.window), &width, &height);
        gtk_widget_get_preferred_width(p.window, &least, nullptr);
        const GdkRectangle work = work_area_of(parent);
        const int room = work.width - 12;   // less the window's edges
        if (work.width > 0 && std::max(width, least) > room) {
            fit_narrow(outer, room);
            gtk_label_set_width_chars(GTK_LABEL(p.set_note), -1);
            GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(p.sound_set));
            for (GList* c = cells; c; c = c->next) g_object_set(c->data, "width-chars", 16, nullptr);
            g_list_free(cells);
            gtk_widget_get_preferred_width(p.window, &least, nullptr);
            width = std::max(room, least);
            gtk_window_set_default_size(GTK_WINDOW(p.window), width, height);
        }
        gtk_widget_get_preferred_height_for_width(p.window, std::max(width, least), nullptr, &natural);
        if (work.height > 0 && natural > work.height - 70) gtk_window_set_default_size(GTK_WINDOW(p.window), width, std::max(300, work.height - 70));
    }
    gtk_widget_show_all(p.window);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), g_last_tab);
    refresh_meter(p);
    count_window_paint(p.window);   // this window's painting is counted by the shared display adapter
    p.timer = g_timeout_add(250, on_timer, nullptr);
    // (project decision of 12-07): the meter
    // and the figures were updated twice a second by the page's own timer; now the shared live display updates them with the
    // main window's live elements, at the screen's rate, under the same tier, their time counted. Hidden: not updated.
    p.live_page.data = &p;
    p.live_page.update = +[](void* d, bool statistics) {
        Page* pg = static_cast<Page*>(d);
        if (pg == g_page) refresh_meter(*pg, statistics);
    };
    live_display().attach_page(p.live_page);
}

void rebuild_after_reset()
{
    if (!g_page) return;
    synths::FmLinuxOutput* fm = g_page->fm;
    GtkWidget* parent = GTK_WIDGET(gtk_window_get_transient_for(GTK_WINDOW(g_page->window)));
    close_now();
    open_now(parent, *fm);
}

void pump()
{
    const gint64 until = g_get_monotonic_time() + 400000;   // 0.4 s: the window is laid out and drawn before it is photographed
    while (g_get_monotonic_time() < until) { while (gtk_events_pending()) gtk_main_iteration(); g_usleep(10000); }
}

bool save_png(GtkWidget* w, const std::string& path)
{
    const int width = gtk_widget_get_allocated_width(w), height = gtk_widget_get_allocated_height(w);
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
    cairo_t* cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    gtk_widget_draw(w, cr);
    cairo_destroy(cr);
    const bool ok = cairo_surface_write_to_png(s, path.c_str()) == CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(s);
    return ok;
}

// the scripted check of the level meter, on a simulated sound card (no sound is heard): a loud chord with the limiter on
// and off, the light, Reset counters, a new song, another tab, the window hidden, nothing over anything else or cut.
void check_level(synths::FmLinuxOutput& fm, const std::string& folder, const std::function<void(bool, const std::string&)>& expect)
{
    Page& p = *g_page;
    fm.reset_settings();
    const bool was_open = fm.is_open();
    if (!was_open) {
        fm.set_device_factory([] { return std::unique_ptr<synths::PcmDevice>(new synths::SimulatedPcmDevice()); });
        fm.open(0);
    }
    if (!fm.is_open()) { expect(false, "level meter: the synth opens on a simulated sound card"); return; }
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), 0);
    auto text = [](GtkWidget* l) { return std::string(gtk_label_get_text(GTK_LABEL(l))); };
    auto figures = [&] { return text(p.level_label) + ", " + text(p.peak_label) + ", " + text(p.over_label); };
    auto chord = [&](int gain) {
        fm.put_setting(0x0803, gain);
        for (unsigned c = 0; c < 4; c++) for (unsigned k = 0; k < 8; k++) fm.send_short(0x7F0090u | c | ((36 + k * 5) << 8));
        pump();
    };
    auto quiet = [&] { for (unsigned c = 0; c < 4; c++) fm.send_short(0x0078B0u | c); pump(); pump(); };
    auto cleared = [&] { return p.level.over == 0 && p.level.peak <= FmCore::kMeterFull; };
    pump();
    fm.restart_statistics();
    refresh_level(p);
    expect(p.level.running && text(p.over_label) == "LIMITED BLOCKS  0", "level meter: measured while the window is shown, starts at 0 (" + figures() + ")");
    save_png(p.window, folder + "/fm-level-rest.png");
    chord(12);
    expect(p.level.over > 0 && p.level.peak > FmCore::kMeterFull && (p.light_drawn & 8) && (p.light_drawn & 3), "level meter: a loud chord lights LIMIT (" + figures() + ")");
    expect(text(p.level_label).compare(0, 8, "LEVEL  +") == 0 && std::string(gtk_label_get_label(GTK_LABEL(p.peak_label))).find("foreground") != std::string::npos,
           "level meter: above 0 dB the numbers have a plus and are red");
    save_png(p.window, folder + "/fm-level-limit.png");
    {   // the rows of the tab: nothing over its neighbour, no text cut short, and the tab needs no scroll bar at its own height
        std::vector<GtkWidget*> all = { p.level_label, p.peak_label, p.over_label, p.gaps_label, p.level_bar, p.level_light, p.reset_counts, p.scales[synths::kFmVolume], p.gm_reset };
        std::vector<GdkRectangle> at;
        bool apart = true, whole = true;
        for (GtkWidget* w : all) {
            GdkRectangle r = { 0, 0, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w) };
            gtk_widget_translate_coordinates(w, p.window, 0, 0, &r.x, &r.y);
            for (const GdkRectangle& o : at) if (gdk_rectangle_intersect(&o, &r, nullptr)) apart = false;
            at.push_back(r);
            GtkRequisition need;
            gtk_widget_get_preferred_size(w, &need, nullptr);
            if (r.width < need.width || r.height < need.height || r.x + r.width > gtk_widget_get_allocated_width(p.window)) whole = false;
        }
        expect(apart, "level meter: nothing lies over anything else");
        expect(whole, "level meter: nothing is cut");
        GtkWidget* scroller = gtk_notebook_get_nth_page(GTK_NOTEBOOK(p.notebook), 0);
        GtkAdjustment* a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
        std::printf("INFO window %d x %d; Sound tab: %.0f of %.0f high shown\n", gtk_widget_get_allocated_width(p.window), gtk_widget_get_allocated_height(p.window),
                    gtk_adjustment_get_page_size(a), gtk_adjustment_get_upper(a));
    }
    quiet();
    gtk_widget_grab_focus(p.reset_counts);
    expect(gtk_widget_is_focus(p.reset_counts), "level meter: Reset counters takes the keyboard");
    const bool some = fm.messages_in() > 0;
    gtk_widget_activate(p.reset_counts);   // what the space bar does; GTK gives the click a quarter second later
    for (int i = 0; i < 20 && fm.messages_in() > 0; i++) pump();
    expect(some && fm.messages_in() == 0, "Reset counters: the Statistics tab's counts start again");
    pump();
    expect(cleared() && text(p.over_label) == "LIMITED BLOCKS  0" && (p.light_drawn & 7) == 0, "level meter: Reset counters clears it (" + figures() + ")");
    chord(12);
    quiet();
    const bool counted = p.level.over > 0;
    fm.new_song_started();
    pump();
    expect(counted && cleared(), "level meter: a new song clears it (" + figures() + ")");
    chord(12);
    quiet();
    const std::string before = text(p.over_label);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), 3);
    for (const std::pair<uint16_t, GtkWidget*>& k : p.checks) if (k.first == 0x0804) {   // (on first: the box still shows an earlier check's value, reset_settings does not change it)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(k.second), TRUE);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(k.second), FALSE);
    }
    pump();
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), 0);
    pump();
    expect(before != "LIMITED BLOCKS  0" && text(p.over_label) == "CLIPPED BLOCKS  0" && !(p.light_drawn & 8), "level meter: switching the Limiter off starts it again as CLIP (" + before + " -> " + figures() + ")");
    chord(12);
    expect(p.level.over > 0 && (p.light_drawn & 3), "level meter: a loud chord without the limiter lights CLIP (" + figures() + ")");
    save_png(p.window, folder + "/fm-level-clip.png");
    quiet();
    gtk_widget_hide(p.window);
    expect(!fm.meter_reading(0).running, "level meter: not measured while the window is hidden");
    gtk_widget_show(p.window);
    pump();
    expect(p.level.running && cleared() && p.level.over == 0, "level meter: measured again, from 0, when it is shown");
    fm.put_setting(0x0804, 1);
    fm.put_setting(0x0803, 0);
    if (!was_open) fm.close();
}

// the DX7 file is in force, its line is the last one, and the line under the list says what `says` holds
bool dx7_shown(Page& p, const char* says)
{
    const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(p.sound_set)), last = static_cast<int>(p.sound_map.size()) - 1;
    return p.fm->file_choice() == 2 && p.fm->setting(0x0C00) == 0 && i == last && last > 0 && p.sound_map[static_cast<size_t>(last)] == kFileRow
        && std::count(p.sound_map.begin(), p.sound_map.end(), kFileRow) == 1 && gtk_widget_get_visible(p.file_line)
        && std::string(gtk_label_get_text(GTK_LABEL(p.file_line))).find(says) != std::string::npos;
}
void save_open_list(Page& p, const std::string& file)
{
    gtk_combo_box_popup(GTK_COMBO_BOX(p.sound_set));
    pump();
    AtkObject* acc = gtk_combo_box_get_popup_accessible(GTK_COMBO_BOX(p.sound_set));
    GtkWidget* menu = acc && GTK_IS_ACCESSIBLE(acc) ? gtk_accessible_get_widget(GTK_ACCESSIBLE(acc)) : nullptr;
    if (menu) save_png(menu, file);
    gtk_combo_box_popdown(GTK_COMBO_BOX(p.sound_set));
    pump();
}
// a file of 32 DX7 voices: chosen, a damaged one refused, remembered, ended by a General MIDI set, dropped, gone. It leaves the
// file and the settings ("remembered.ini") behind, for a second start of the player with them (fm_page_check).
void check_dx7_file(synths::FmLinuxOutput& fm, const std::string& folder, const std::function<void(bool, const std::string&)>& expect)
{
    Page& p = *g_page;
    std::string bank("\xF0\x43\x00\x09\x20\x00", 6);
    unsigned sum = 0;
    for (int i = 0; i < 4096; i++) { const int b = (i * 7 + 1) & 127; bank += static_cast<char>(b); sum += static_cast<unsigned>(b); }
    bank += static_cast<char>((128 - (sum & 127)) & 127);
    bank += '\xF7';
    const std::string good = folder + "/DX7 voices.syx", bad = folder + "/damaged.syx";
    expect(g_file_set_contents(good.c_str(), bank.data(), static_cast<gssize>(bank.size()), nullptr) && g_file_set_contents(bad.c_str(), bank.data(), 2000, nullptr), "DX7 file: the check's files are written");
    auto row = [&](int what) { return static_cast<int>(std::find(p.sound_map.begin(), p.sound_map.end(), what) - p.sound_map.begin()); };
    auto pick = [&](int what) { gtk_combo_box_set_active(GTK_COMBO_BOX(p.sound_set), row(what)); pump(); };
    auto text = [&] { return std::string(gtk_label_get_text(GTK_LABEL(p.file_line))); };
    const char kVoices[] = "The file has 32 voices: program numbers 1 to 32";
    p.ask_file = [&] { return good; };
    pick(kOpenFileRow);
    expect(dx7_shown(p, kVoices) && !p.file_bad && fm.setting(0x0C04) != synths::kFmSetFromFile && !gtk_widget_get_sensitive(p.gm_reset), "DX7 file: chosen, the last line below the divider (" + text() + ")");
    save_png(p.window, folder + "/fm-dx7-chosen.png");
    save_open_list(p, folder + "/fm-dx7-list-open.png");
    p.ask_file = [&] { return bad; };
    pick(kOpenFileRow);
    expect(dx7_shown(p, "damaged or cut short") && fm.bank_file().path == good && fm.bank_file().loaded, "DX7 file: a damaged one is refused and the first plays on (" + text() + ")");
    save_png(p.window, folder + "/fm-dx7-refused.png");
    p.file_error.clear();
    synths::IniFile ini;
    fm.save_settings(ini);
    expect(ini.save(folder + "/remembered.ini"), "DX7 file: the settings are saved");
    fm.reset_settings();
    fm.load_settings(ini);
    fill_sound_set(p);
    pump();
    expect(dx7_shown(p, kVoices) && fm.bank_file().loaded, "DX7 file: remembered");
    pick(0);
    expect(fm.file_choice() == 0 && fm.setting(0x0C00) == 1 && !gtk_widget_get_visible(p.file_line) && row(kFileRow) == static_cast<int>(p.sound_map.size()) - 1, "DX7 file: a General MIDI set ends it, its line stays the last one");
    pick(kFileRow);
    expect(dx7_shown(p, kVoices), "DX7 file: chosen again from its line");
    pick(p.sound_map[static_cast<size_t>(row(kDividerRow)) + 1]);
    expect(fm.file_choice() == 0 && fm.setting(0x0C00) == 0 && gtk_combo_box_get_active(GTK_COMBO_BOX(p.sound_set)) == row(kDividerRow) + 1, "DX7 file: the factory voices end it");
    fm.load_settings(ini);
    std::remove(good.c_str());
    fm.restore_bank_file(good);
    fill_sound_set(p);
    pump();
    expect(dx7_shown(p, "The FM-1 factory DX7 voices play instead.") && p.file_bad, "DX7 file: gone, said in red (" + text() + ")");
    save_png(p.window, folder + "/fm-dx7-gone.png");
    g_file_set_contents(good.c_str(), bank.data(), static_cast<gssize>(bank.size()), nullptr);
    std::remove(bad.c_str());
}

// the scripted check of "From a file...": chosen, cancelled, refused, gone, dropped, another set; and the sound gaps' red.
void check_bank_file(synths::FmLinuxOutput& fm, const std::string& folder, const std::function<void(bool, const std::string&)>& expect)
{
    Page& p = *g_page;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), 0);
    unsigned char sbi[52] = { 'S', 'B', 'I', 0x1A, 'T', 'e', 's', 't' };
    const unsigned char regs[11] = { 0x21, 0x21, 0x10, 0x00, 0xF0, 0xF0, 0x05, 0x05, 0, 0, 0 };
    std::copy(regs, regs + 11, sbi + 36);
    const std::string good = folder + "/one sound.sbi", bad = folder + "/not a bank.wopl";
    const bool made = g_file_set_contents(good.c_str(), reinterpret_cast<char*>(sbi), sizeof sbi, nullptr) && g_file_set_contents(bad.c_str(), "nothing", 7, nullptr);
    expect(made, "bank file: the check's files are written");
    auto row = [&](int what) { for (size_t i = 0; i < p.sound_map.size(); i++) if (p.sound_map[i] == what) return static_cast<int>(i); return -1; };
    auto pick = [&](int what) { gtk_combo_box_set_active(GTK_COMBO_BOX(p.sound_set), row(what)); pump(); };
    auto now = [&] { const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(p.sound_set)); return i < 0 ? -99 : p.sound_map[static_cast<size_t>(i)]; };
    auto line = [&] { return gtk_widget_get_visible(p.file_line) ? std::string(gtk_label_get_text(GTK_LABEL(p.file_line))) : std::string(); };
    auto red = [&] { return std::string(gtk_label_get_label(GTK_LABEL(p.file_line))).find("foreground") != std::string::npos; };
    auto one_of_two = [&] { return gtk_widget_get_visible(p.drums) != gtk_widget_get_visible(p.file_line); };
    pick(0);
    expect(row(kFileRow) < 0 && row(kOpenFileRow) + 1 == row(kDividerRow) && line().empty() && one_of_two(), "bank file: \"From a file...\" stands above the divider");
    GtkTreeIter it;
    gboolean can = TRUE;
    gchar* words = nullptr;
    if (gtk_tree_model_iter_nth_child(gtk_combo_box_get_model(GTK_COMBO_BOX(p.sound_set)), &it, nullptr, row(kDividerRow)))
        gtk_tree_model_get(gtk_combo_box_get_model(GTK_COMBO_BOX(p.sound_set)), &it, 0, &words, 1, &can, -1);
    expect(words && std::string(words) == kDivider && !can, "sound list: the divider has Windows' words and cannot be chosen");
    g_free(words);
    const int set = fm.setting(0x0C04);
    p.ask_file = [] { return std::string(); };
    pick(kOpenFileRow);
    expect(now() == 0 && fm.setting(0x0C04) == set, "bank file: Cancel keeps the set");
    p.ask_file = [&] { return bad; };
    pick(kOpenFileRow);
    expect(now() == 0 && fm.setting(0x0C04) == set && red() && line().find("The sound set was not changed.") != std::string::npos && one_of_two(), "bank file: refused in red (" + line() + ")");
    save_png(p.window, folder + "/fm-file-refused.png");
    p.ask_file = [&] { return good; };
    pick(kOpenFileRow);
    expect(now() == kFileRow && fm.setting(0x0C04) == synths::kFmSetFromFile && fm.bank_file().loaded && !line().empty() && !red() && one_of_two(), "bank file: chosen (" + line() + ")");
    save_png(p.window, folder + "/fm-file-chosen.png");
    {   // a Miles bank with one sound: number 0, bank 0, at byte 8; the end of the list; the sound's length, transpose and registers
        const unsigned char miles[22] = { 0, 0, 8, 0, 0, 0, 0xFF, 0xFF, 14, 0, 0, 0x21, 0x10, 0xF0, 0x05, 0, 0, 0x21, 0x00, 0xF0, 0x05, 0 };
        const std::string ad = folder + "/one sound.AD";
        g_file_set_contents(ad.c_str(), reinterpret_cast<const char*>(miles), sizeof miles, nullptr);
        p.ask_file = [&] { return ad; };
        pick(kOpenFileRow);
        expect(now() == kFileRow && fm.bank_file().loaded && fm.bank_file().path == ad && line().find("Miles") != std::string::npos && !red(), "bank file: a Miles bank (.AD) chosen (" + line() + ")");
        std::remove(ad.c_str());
        GtkFileFilter* filter = GTK_FILE_FILTER(g_object_ref_sink(bank_filter()));
        std::string wrong;
        for (const char* name : { "a.ad", "a.AD", "a.opl", "a.OPL", "a.op2", "a.OP2", "a.wopl", "a.Bnk", "a.syx", "a.SYX", "-a.txt", "-a.opl.txt", "-ad" }) {
            GtkFileFilterInfo info = {};
            info.contains = GTK_FILE_FILTER_DISPLAY_NAME;
            info.display_name = name[0] == '-' ? name + 1 : name;
            const bool want = name[0] != '-';
            if ((gtk_file_filter_filter(filter, &info) != FALSE) != want || file_type_in(info.display_name, kBankTypes) != want) wrong += std::string(" ") + name;
        }
        expect(wrong.empty(), std::string("bank file: the box (") + gtk_file_filter_get_name(filter) + ") and a drop take the right endings" + wrong);
        g_object_unref(filter);
    }
    check_dx7_file(fm, folder, expect);
    std::remove(good.c_str());
    p.ask_file = [&] { return good; };
    pick(0);
    fm.put_setting(0x0C04, synths::kFmSetFromFile);
    fm.restore_bank_file(good);
    fill_sound_set(p);
    pump();
    expect(now() == kFileRow && red() && line().find("default set") != std::string::npos, "bank file: gone, said in red (" + line() + ")");
    save_png(p.window, folder + "/fm-file-gone.png");
    g_file_set_contents(good.c_str(), reinterpret_cast<char*>(sbi), sizeof sbi, nullptr);
    pick(0);
    expect(line().empty() && one_of_two() && row(kFileRow) >= 0, "bank file: another set: Stereo drums again, the file stays in the list");
    gchar* uri = g_filename_to_uri(good.c_str(), nullptr, nullptr);
    gchar* uris[] = { uri, nullptr };
    GtkSelectionData* data = nullptr;   // what a file manager gives (no real drag)
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), 1);
    {
        static const GtkTargetEntry t[] = { { const_cast<char*>("text/uri-list"), 0, 0 } };
        GtkClipboard* c = gtk_clipboard_get(GDK_SELECTION_PRIMARY);
        static gchar** given;
        given = uris;
        gtk_clipboard_set_with_data(c, t, 1, +[](GtkClipboard*, GtkSelectionData* d, guint, gpointer) { gtk_selection_data_set_uris(d, given); }, nullptr, nullptr);
        data = gtk_clipboard_wait_for_contents(c, gdk_atom_intern("text/uri-list", FALSE));
    }
    if (data) { g_signal_emit_by_name(p.window, "drag-data-received", nullptr, 5, 5, data, 0u, 0u); gtk_selection_data_free(data); }
    pump();
    expect(now() == kFileRow && gtk_notebook_get_current_page(GTK_NOTEBOOK(p.notebook)) == 0, "bank file: dropped on the window it plays, on the Sound tab");
    g_free(uri);
    p.ask_file = nullptr;
    p.test_gaps = 0;
    refresh_level(p);
    auto gaps_red = [&] { return std::string(gtk_label_get_label(GTK_LABEL(p.gaps_label))).find("foreground") != std::string::npos; };
    const bool calm = !gaps_red();
    p.test_gaps = 1234;
    refresh_level(p);
    expect(calm && gaps_red() && std::string(gtk_label_get_text(GTK_LABEL(p.gaps_label))) == "SOUND GAPS  1,234", "sound gaps: red above 0 only");
    pump();
    save_png(p.window, folder + "/fm-gaps.png");
    p.test_gaps = -1;
    refresh_level(p);
    pick(0);
    std::remove(good.c_str());
    std::remove(bad.c_str());
}

}   // namespace

void fm_page_open(GtkWidget* parent, synths::FmLinuxOutput& fm, std::function<void(const std::string&)> song_dropped)
{
    g_song_dropped = std::move(song_dropped);
    open_now(parent, fm);
}
void fm_page_close() { close_now(); }
void fm_page_scale_changed()
{
    if (!g_page) return;
    GtkWidget* w = g_page->window;
    set_level_sizes(*g_page);
    gtkui::rescale_design_sizes(w);
    int least = 0, height = 0;
    gtk_widget_get_preferred_width(w, &least, nullptr);
    const int width = std::max(least, ScaleStyle::instance().px(640));
    gtk_widget_get_preferred_height_for_width(w, width, nullptr, &height);
    const GdkRectangle work = work_area_of(w);
    if (work.height > 0) height = std::min(height, std::max(300, work.height - 70));   // as when it opens
    gtk_window_resize(GTK_WINDOW(w), width, std::max(1, height));
}

GtkWidget* fm_page_window() { return g_page ? g_page->window : nullptr; }

int fm_page_check(GtkWidget* parent, synths::FmLinuxOutput& fm, const std::string& folder)
{
    int failures = 0;
    auto expect = [&failures](bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str()); if (!ok) ++failures; };
    g_last_tab = 0;
    open_now(parent, fm);
    pump();
    expect(g_page && g_page->window, "the FM window opens");
    if (!g_page) return 1;
    Page& p = *g_page;
    if (fm.file_choice() == 2) {   // a second start, with the settings check_dx7_file left: only this
        const bool there = fm.bank_file().loaded;
        std::printf("INFO restart: the DX7 file %s\n", there ? "is there" : "is gone");
        expect(dx7_shown(p, there ? "The file has 32 voices" : "The FM-1 factory DX7 voices play instead.") && p.file_bad == !there, std::string("DX7 file: a restart shows it (") + gtk_label_get_text(GTK_LABEL(p.file_line)) + ")");
        save_png(p.window, folder + (there ? "/fm-dx7-restart.png" : "/fm-dx7-restart-gone.png"));
        close_now();
        std::printf("FM-PAGE %s\n", failures ? "FAIL" : "PASS");
        return failures ? 1 : 0;
    }
    expect(gtk_notebook_get_n_pages(GTK_NOTEBOOK(p.notebook)) == kTabs, "five tabs");
    // the sound list: General MIDI banks, a divider, the other banks
    {
        const std::vector<synths::FmSoundChoice>& all = synths::fm_sound_choices();
        int gm = 0, other = 0, seps = 0;
        for (int m : p.sound_map) { if (m == kDividerRow) ++seps; else if (m < 0) continue; else if (all[static_cast<size_t>(m)].gm_mode) ++gm; else ++other; }
        expect(gm > 0 && other == 1 && seps == 1, "the sound list holds GM banks, one divider, then only the factory voices (" + std::to_string(gm) + " + " + std::to_string(other) + ")");
        size_t first_other = 0;
        for (size_t i = 0; i < p.sound_map.size(); i++) if (p.sound_map[i] >= 0 && !all[static_cast<size_t>(p.sound_map[i])].gm_mode) { first_other = i; break; }
        expect(first_other > 0 && p.sound_map[first_other - 1] == -1, "the divider sits between them");
    }
    for (int t = 0; t < kTabs; t++) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), t);
        pump();
        if (t == 0) {   // list: pick the first non-GM bank, then read the mode and bank back
            const std::vector<synths::FmSoundChoice>& all = synths::fm_sound_choices();
            int row = -1;
            for (size_t i = 0; i < p.sound_map.size(); i++) if (p.sound_map[i] >= 0 && !all[static_cast<size_t>(p.sound_map[i])].gm_mode) { row = static_cast<int>(i); break; }
            const synths::FmSoundChoice c = all[static_cast<size_t>(p.sound_map[static_cast<size_t>(row)])];
            gtk_combo_box_set_active(GTK_COMBO_BOX(p.sound_set), row);
            expect(fm.setting(0x0C00) == 0 && fm.setting(c.row) == c.value, std::string("Sound list: picking \"") + c.label + "\" sets the mode to keyboard voices and the bank");
            expect(!gtk_widget_get_sensitive(p.drums), "Stereo drums is greyed outside the General MIDI sounds");
            pump();
            save_png(p.window, folder + "/fm-tab-1-sound-nonGM.png");
            const synths::FmSoundChoice g = all[static_cast<size_t>(p.sound_map[0])];
            gtk_combo_box_set_active(GTK_COMBO_BOX(p.sound_set), 0);
            expect(fm.setting(0x0C00) == 1 && fm.setting(g.row) == g.value, std::string("Sound list: picking \"") + g.label + "\" sets General MIDI mode");
            const int drums = fm.setting(0x0C05);
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p.drums), drums == 0);   // tick
            expect(fm.setting(0x0C05) == (drums == 0 ? 1 : 0), "Sound tab, tick: Stereo drums reads back from FmCore");
            GtkWidget* vol = p.scales[synths::kFmVolume];
            gtk_range_set_value(GTK_RANGE(vol), 130);   // number
            expect(fm.setting(synths::kFmVolume) == 130, "Sound tab, number: Volume 130 reads back from FmCore");
        } else if (t == 1) {
            gtk_range_set_value(GTK_RANGE(p.scales[0x0551]), 77);
            expect(fm.setting(0x0551) == 77, "Effects tab, number: Reverb time 77 reads back from FmCore");
            GtkWidget* fc = p.combos[0x0511];
            const FmRow* fr = row_of(0x0511);
            gtk_combo_box_set_active(GTK_COMBO_BOX(fc), static_cast<int>(fr->opts.size()) - 1);
            expect(fm.setting(0x0511) == fr->opts.back().first, "Effects tab, list: Filter type reads back from FmCore");
            GtkWidget* bypass = nullptr;
            for (const std::pair<uint16_t, GtkWidget*>& k : p.checks) if (k.first == 0x0571) bypass = k.second;
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bypass), TRUE);
            expect(fm.setting(0x0571) == 1, "Effects tab, tick: Bypass all effects reads back from FmCore");
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bypass), FALSE);
        } else if (t == 2) {
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(p.voice_spin), 96);
            expect(fm.setting(0x0400) == 96 && fm.voice_limit() == 96, "Performance tab, number: Maximum notes 96 reads back from FmCore");
            GtkWidget* exact = nullptr;
            for (const std::pair<uint16_t, GtkWidget*>& k : p.checks) if (k.first == synths::kFmExactTiming) exact = k.second;
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(exact), FALSE);
            expect(fm.setting(synths::kFmExactTiming) == 0, "Performance tab, tick: Exact note timing off reads back from FmCore");
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(exact), TRUE);
        } else if (t == 3) {
            GtkWidget* lim = nullptr;
            for (const std::pair<uint16_t, GtkWidget*>& k : p.checks) if (k.first == 0x0804) lim = k.second;
            const int was = fm.setting(0x0804);
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(lim), was == 0);
            expect(fm.setting(0x0804) == (was == 0 ? 1 : 0), "Advanced tab, tick: Limiter reads back from FmCore");
            gtk_range_set_value(GTK_RANGE(p.scales[0x0803]), -6);
            expect(fm.setting(0x0803) == -6, "Advanced tab, number: FM gain -6 dB reads back from FmCore");
        } else {
            refresh_meter(p);
            std::string lines;
            for (int i = 0; i < kStatLines; i++) lines += gtk_label_get_text(GTK_LABEL(p.stat_line[i]));
            expect(!lines.empty(), "Statistics tab: the synth's figures are shown");
        }
        gtk_widget_queue_resize(p.window);
        pump();
        pump();
        char name[96];
        static const char* const names[kTabs] = { "sound", "effects", "performance", "advanced", "statistics" };
        std::snprintf(name, sizeof name, "/fm-tab-%d-%s.png", t + 1, names[t]);
        expect(save_png(p.window, folder + name), std::string("screenshot ") + name);
    }
    // the tab's own screenshot again after the last changes (the Sound tab with the General MIDI sounds picked)
    gtk_notebook_set_current_page(GTK_NOTEBOOK(p.notebook), 0);
    pump();
    // the opened sound list (the divider between the General MIDI sounds and the others)
    gtk_combo_box_popup(GTK_COMBO_BOX(p.sound_set));
    pump();
    AtkObject* acc = gtk_combo_box_get_popup_accessible(GTK_COMBO_BOX(p.sound_set));
    GtkWidget* menu = acc && GTK_IS_ACCESSIBLE(acc) ? gtk_accessible_get_widget(GTK_ACCESSIBLE(acc)) : nullptr;
    expect(menu && save_png(menu, folder + "/fm-sound-list-open.png"), "screenshot of the opened sound list");
    gtk_combo_box_popdown(GTK_COMBO_BOX(p.sound_set));
    check_level(fm, folder, expect);
    check_bank_file(fm, folder, expect);
    fm.reset_settings();
    expect(fm.setting(synths::kFmVolume) == 100 && fm.setting(0x0400) == FmCore::kDefaultVoices, "Restore Defaults: volume and voice limit back to their defaults");
    close_now();
    std::printf("FM-PAGE %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

}   // namespace gtkui
}   // namespace midibn
