// checks of faults found by reading the GTK player's synth pages and Analysis graph. Linked with the player's own window
// objects (all but main.o); run under Xvfb. No MIDI port and no sound device is opened (output None, or the simulated sound card).
//   gtk_review2_check step          a step with decimals counts (run it with a 1,5 language too)
//   gtk_review2_check sfz           an SFZ text converts to the same soundfont in every language
//   gtk_review2_check untick        the custom limits unticked: 0 is saved and the box takes no typing
//   gtk_review2_check slowbank FILE a soundfont that loads slowly at Play does not hold the window up
//   gtk_review2_check custom        a custom limit can be changed after the synth page is opened again
//   gtk_review2_check note FILE     a message of the synth page is not overwritten by the synth's lasting note
//   gtk_review2_check dark          CLIP can be read (run it with GTK_THEME=Adwaita:dark too)
//   gtk_review2_check escape        FM page: Escape undoes typing and keeps the page; a typed number counts when the window closes
//   gtk_review2_check sharp FILE    the Analysis graph is drawn in the screen's own pixels (GDK_SCALE=2)
//   gtk_review2_check swipe FILE    ten small touchpad steps zoom as much as one notch of the wheel
//   gtk_review2_check routing FILE  Track routing: the text of a tinted row can be read (run it with GTK_THEME=Adwaita:dark too)
//   gtk_review2_check height        the FM page fits a 1080 line screen at every Application scale
//   gtk_review2_check drop FILE     a file dropped while a question is open does not replace the song
//   gtk_review2_check colours FILE  every coloured text and number is at least 4.5 to 1 against what is behind it (run it in a light and a dark theme)
//   gtk_review2_check fit           the FM page fits this screen; where a tab is too high it scrolls to its end, elsewhere nothing scrolls
//   gtk_review2_check place FILE    Analysis opens beside the main window on a second monitor (a pretended one; needs a 4480 wide screen)
//   gtk_review2_check nomon FILE    ... and without a warning when no monitor is the primary one
//   gtk_review2_check trough FILE   a page step on the timeline is 5 seconds; the wheel does not move the marker away from the song
//   gtk_review2_check boxkeys       Up in a box with a typed number shows the number that is then in force
//   gtk_review2_check chanclose FILE  closing Channels with a number half typed logs no GTK warning
//   gtk_review2_check chanclick FILE   a double click on a channel number switches it off and on again
//   gtk_review2_check chanselect FILE  Channels: Ctrl+click selects, Escape clears, the Ch heading selects all
//   gtk_review2_check chanrange FILE   Channels: Shift+click selects a range, Space mutes all of it, a selected muted channel keeps the selection colour
//   gtk_review2_check graphfont        the graph's text is 8/9 of the window's
//   gtk_review2_check chanhead FILE    Channels at 200 %: the heading row stays while the rows scroll (needs a low screen: 1366 x 768)
//   gtk_review2_check chansize FILE    Channels keeps the size the user gave it when a column grows
//   gtk_review2_check badname FILE     a file name that is not UTF-8 is shown as correct text
//   gtk_review2_check helpsize         Help at 200 % is not larger than the screen
//   gtk_review2_check twosynth         a second open Player's change in synth.ini survives this one's save
//   gtk_review2_check stallsynth       synth.ini: a change refused while another program's save stands still is in the file after closing
//   gtk_review2_check fmtexts          the FM page has room for every statistics line, explains them, and has the notes of the Windows page
//   gtk_review2_check twosettings      two programs saving the Player's settings file at the same time keep each other's changes
// The program needs MIDIBN_SYNTHS_INI (a scratch settings file). Exit code: 0 pass, 1 fail, 2 could not run.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <clocale>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <gtk/gtk.h>
#define private public   // the checks press what a user presses, through the window's own functions
#include "main_window.h"
#include "workload_graph.h"
#undef private
#include "synth_page.h"
#include "scrub_entry.h"
#include "fm_page.h"
#include "midibn/app/ui_words.h"
#include "sfz_to_sf2.h"
#include "alsa_pcm_sink.h"
#include "synth_midi_output.h"
#include "settings_file.h"
#include "settings_file_lock.h"
#include "midibn/app/settings_store.h"
#include <sys/mman.h>
#include <sys/wait.h>

using namespace midibn;
using namespace midibn::gtkui;

// The pretended monitors of "place" and "nomon": this program's own versions of three GDK calls stand before the library's.
static int g_pretend = 0;   // 1: a second monitor of 2560 x 1080 to the right of a 1920 x 1080 primary one; 2: no primary monitor
static GdkMonitor* g_second = nullptr;
template <class F> static F real_call(const char* name) { return reinterpret_cast<F>(dlsym(RTLD_NEXT, name)); }
extern "C" GdkMonitor* gdk_display_get_monitor_at_window(GdkDisplay* d, GdkWindow* w)
{
    if (g_pretend == 1) {
        int x = 0, y = 0;
        gdk_window_get_origin(w, &x, &y);
        if (!g_second) g_second = GDK_MONITOR(g_object_new(GDK_TYPE_MONITOR, "display", d, nullptr));
        if (x >= 1920) return g_second;
    }
    return real_call<GdkMonitor* (*)(GdkDisplay*, GdkWindow*)>("gdk_display_get_monitor_at_window")(d, w);
}
extern "C" GdkMonitor* gdk_display_get_primary_monitor(GdkDisplay* d)
{
    return g_pretend == 2 ? nullptr : real_call<GdkMonitor* (*)(GdkDisplay*)>("gdk_display_get_primary_monitor")(d);
}
extern "C" void gdk_monitor_get_workarea(GdkMonitor* m, GdkRectangle* r)
{
    if (g_pretend == 1) { *r = m == g_second ? GdkRectangle{ 1920, 0, 2560, 1080 } : GdkRectangle{ 0, 0, 1920, 1080 }; return; }
    real_call<void (*)(GdkMonitor*, GdkRectangle*)>("gdk_monitor_get_workarea")(m, r);
}

namespace {
int g_warnings = 0;
std::string g_warning;
void count_warnings() { g_log_set_default_handler(+[](const gchar*, GLogLevelFlags l, const gchar* m, gpointer) { if (l & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)) { if (!g_warnings++) g_warning = m ? m : ""; } }, nullptr); }
void turn(int ms)
{
    const gint64 end = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < end) { while (gtk_events_pending()) gtk_main_iteration(); g_usleep(2000); }
}
int verdict(bool ok, const std::string& what) { std::printf("REVGTK %s: %s\n", ok ? "PASS" : "FAIL", what.c_str()); std::fflush(stdout); return ok ? 0 : 1; }
int not_run(const std::string& why) { std::printf("REVGTK NOT RUN: %s\n", why.c_str()); std::fflush(stdout); return 2; }

void walk(GtkWidget* w, const std::function<void(GtkWidget*)>& f)
{
    f(w);
    if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), +[](GtkWidget* c, gpointer d) { walk(c, *static_cast<const std::function<void(GtkWidget*)>*>(d)); }, const_cast<std::function<void(GtkWidget*)>*>(&f));
}
GtkWidget* find(GtkWidget* root, const std::function<bool(GtkWidget*)>& is)
{
    GtkWidget* r = nullptr;
    if (root) walk(root, [&](GtkWidget* w) { if (!r && is(w)) r = w; });
    return r;
}
std::string tip(GtkWidget* w) { gchar* t = gtk_widget_get_tooltip_text(w); const std::string s = t ? t : ""; g_free(t); return s; }
std::string file_text() { const char* p = std::getenv("MIDIBN_SYNTHS_INI"); std::ifstream f(p ? p : ""); std::stringstream s; s << f.rdbuf(); return s.str(); }
std::string half() { char b[8]; std::snprintf(b, sizeof b, "%.1f", 1.5); return std::string("numbers are written ") + b; }

// The widget of kind `type` in the same row as the label `text`.
GtkWidget* beside(GtkWidget* page, const char* text, GType type)
{
    GtkWidget* l = find(page, [&](GtkWidget* w) { return GTK_IS_LABEL(w) && std::strcmp(gtk_label_get_text(GTK_LABEL(w)), text) == 0; });
    GtkWidget* row = l ? gtk_widget_get_parent(l) : nullptr;
    return row ? find(row, [&](GtkWidget* w) { return G_TYPE_CHECK_INSTANCE_TYPE(w, type); }) : nullptr;
}

int check_step(GtkWidget* page)
{
    GtkWidget* box = beside(page, "ms (0.5 to 50)", GTK_TYPE_ENTRY);
    GtkWidget* list = beside(page, "ms (0.5 to 50)", GTK_TYPE_COMBO_BOX);
    if (!box || !list) return not_run("the step box was not found");
    gtk_combo_box_set_active(GTK_COMBO_BOX(list), 2);
    gtk_entry_set_text(GTK_ENTRY(box), "2.5");
    const bool ok = file_text().find("2500") != std::string::npos;
    const bool red = find(page, [](GtkWidget* w) { return GTK_IS_LABEL(w) && std::strstr(gtk_label_get_text(GTK_LABEL(w)), "Type a step from"); }) != nullptr;
    return verdict(ok && !red, half() + "; the step 2.5 ms was " + (ok ? "saved" : "not saved") + (red ? ", the page says to type a step from 0.5 to 50" : ""));
}

int check_sfz()
{
    std::vector<uint8_t> wav = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x44,0xAC,0,0, 0x88,0x58,1,0, 2,0, 16,0, 'd','a','t','a', 0xD0,7,0,0 };
    for (int i = 0; i < 1000; ++i) { wav.push_back(0); wav.push_back(static_cast<uint8_t>(i % 100)); }
    wav[4] = static_cast<uint8_t>((wav.size() - 8) & 255); wav[5] = static_cast<uint8_t>((wav.size() - 8) >> 8);
    const sfz::ReadFileFn read = [&](const std::string&, std::vector<uint8_t>& out, std::string&) { out = wav; return true; };
    const std::string text = "<region> sample=a.wav lokey=0 hikey=127 volume=-3.5 ampeg_release=1.5 pan=12.5 ampeg_attack=0.25\n";
    std::vector<uint8_t> here, plain, rounded;
    std::string err;
    const std::string how = half();
    bool ok = sfz::convert_to_sf2(text, "/t/a.sfz", read, here, err);
    std::setlocale(LC_NUMERIC, "C");
    ok = sfz::convert_to_sf2(text, "/t/a.sfz", read, plain, err) && ok;
    ok = sfz::convert_to_sf2("<region> sample=a.wav lokey=0 hikey=127\n", "/t/a.sfz", read, rounded, err) && ok;
    if (!ok || plain == rounded) return not_run("the SFZ text did not convert: " + err);
    return verdict(here == plain, how + "; the soundfont is " + (here == plain ? "the same as" : "not the same as") + " with 1.5 numbers" + (here == rounded ? " (all four settings with decimals were ignored)" : ""));
}

int check_custom(GtkWidget* parent)
{
    const std::string word = app::ui_word(app::UiWord::LatenessLimitHelp);
    auto parts = [&](GtkWidget*& list, GtkWidget*& box) {
        GtkWidget* page = SynthUi::get().page_window();
        list = find(page, [&](GtkWidget* w) { return GTK_IS_COMBO_BOX(w) && tip(w) == word; });
        box = find(page, [](GtkWidget* w) { return GTK_IS_ENTRY(w) && tip(w).compare(0, 35, "The lateness limit in milliseconds, from 10 to", 0, 35) == 0; });
        return list && box;
    };
    GtkWidget *list = nullptr, *box = nullptr;
    if (!parts(list, box)) return not_run("the lateness limit was not found");
    gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_tree_model_iter_n_children(gtk_combo_box_get_model(GTK_COMBO_BOX(list)), nullptr) - 1);
    gtk_entry_set_text(GTK_ENTRY(box), "1234");
    if (file_text().find("1234") == std::string::npos) return not_run("the first custom time was not saved");
    SynthUi::get().close_page();
    SynthUi::get().show_page(parent);
    turn(300);
    if (!parts(list, box) || std::string(gtk_entry_get_text(GTK_ENTRY(box))) != "1234") return not_run("the page opened again does not show the custom time");
    gtk_entry_set_text(GTK_ENTRY(box), "2345");
    const bool ok = file_text().find("2345") != std::string::npos;
    return verdict(ok, std::string("page opened again with a custom limit of 1234 ms, 2345 typed: ") + (ok ? "saved" : "not saved, 1234 stays"));
}

// The Wait limit's and the Lateness limit's own times, typed and then unticked.
int check_untick()
{
    int failed = 0;
    GtkWidget* page = SynthUi::get().page_window();
    GtkWidget* full = find(page, [](GtkWidget* w) { return GTK_IS_COMBO_BOX(w) && tip(w).find("The two \"events\" choices") != std::string::npos; });
    if (!full) return not_run("the When full list was not found");
    GtkTreeModel* rows = gtk_combo_box_get_model(GTK_COMBO_BOX(full));
    for (int late = 1; late >= 0; --late) {
        const std::string name = late ? "lateness limit" : "wait limit", time = late ? "1234" : "4321";
        if (!late) for (int i = 0; i < gtk_tree_model_iter_n_children(rows, nullptr); ++i) {
            GtkTreeIter it;
            gchar* t = nullptr;
            gtk_tree_model_iter_nth_child(rows, &it, nullptr, i);
            gtk_tree_model_get(rows, &it, 0, &t, -1);
            if (t && std::strncmp(t, "Wait", 4) == 0) gtk_combo_box_set_active(GTK_COMBO_BOX(full), i);
            g_free(t);
        }
        turn(100);
        // the list of the limit is the one in the row whose tick box shows; its last line is Custom...
        GtkWidget* lateBox = find(page, [](GtkWidget* w) { return GTK_IS_ENTRY(w) && tip(w).compare(0, 34, "The lateness limit in milliseconds") == 0; });
        GtkWidget* row = lateBox ? gtk_widget_get_parent(lateBox) : nullptr;   // (both limits stand in one row; one shows at a time)
        GtkWidget* tick = row ? find(row, [](GtkWidget* w) { return GTK_IS_CHECK_BUTTON(w) && gtk_widget_get_visible(w); }) : nullptr;
        GtkWidget* list = row ? find(row, [](GtkWidget* w) { return GTK_IS_COMBO_BOX(w) && gtk_widget_get_visible(w); }) : nullptr;
        if (!tick || !list) return not_run("the row of the " + name + " was not found");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tick), TRUE);
        gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_tree_model_iter_n_children(gtk_combo_box_get_model(GTK_COMBO_BOX(list)), nullptr) - 1);
        GtkWidget* box = find(row, [](GtkWidget* w) { return GTK_IS_ENTRY(w) && gtk_widget_get_visible(w); });
        if (!box) return not_run("the box of the " + name + " does not show");
        gtk_entry_set_text(GTK_ENTRY(box), time.c_str());
        if (file_text().find("=" + time) == std::string::npos) return not_run("the time typed for the " + name + " was not saved");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tick), FALSE);
        turn(1200);   // (longer than the page's own timer)
        const bool gone = file_text().find("=" + time) == std::string::npos, off = !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tick)), grey = !gtk_widget_is_sensitive(box);
        failed += verdict(gone && off && grey, name + " unticked: the time is " + (gone ? "not saved as the limit" : "still saved") + ", the tick is " + (off ? "off" : "back") + ", the box " + (grey ? "is greyed" : "takes typing"));
    }
    return failed ? 1 : 0;
}

// The soundfont is a pipe that gives nothing for 3 seconds: reading it at Play takes that long.
std::string g_pipe;
int check_slowbank(MainWindow& w)
{
    using clock = std::chrono::steady_clock;
    std::atomic<int> read{ 0 };
    std::thread writer([&] {
        std::this_thread::sleep_for(std::chrono::seconds(3));   // (a reader waits in its open until somebody writes)
        for (int i = 0; i < 100; ++i) {
            const int fd = open(g_pipe.c_str(), O_WRONLY | O_NONBLOCK);   // only works while somebody reads
            if (fd >= 0) { close(fd); ++read; return; }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    const clock::time_point start = clock::now();
    w.controller_->play_clicked();
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count();
    for (int i = 0; i < 160 && read == 0; ++i) { turn(50); w.controller_->pump(); }
    writer.detach();
    if (read == 0) return not_run("the soundfont was not read at Play");
    return verdict(ms < 1500, "Play with a soundfont that takes 3000 ms to read: the window stood still for " + std::to_string(ms) + " ms");
}

bool press(GtkWidget* w, const char* signal, GdkEvent* e)
{
    gboolean done = FALSE;
    e->any.window = gtk_widget_get_window(w) ? static_cast<GdkWindow*>(g_object_ref(gtk_widget_get_window(w))) : nullptr;
    e->any.send_event = TRUE;
    gdk_event_set_device(e, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())));
    g_signal_emit_by_name(w, signal, e, &done);
    gdk_event_free(e);
    return done != FALSE;
}
// The level meter's light: LIMIT while the limiter is on, else CLIP. Found by its screen reader name, which stays when its help is reworded.
GtkWidget* clip_box(GtkWidget* page)
{
    return find(page, [](GtkWidget* w) {
        if (!GTK_IS_EVENT_BOX(w)) return false;
        const char* name = atk_object_get_name(gtk_widget_get_accessible(w));
        return name && (std::strcmp(name, "LIMIT") == 0 || std::strcmp(name, "CLIP") == 0);
    });
}

int check_note(GtkWidget* page)
{
    auto note = [&] { return find(page, [](GtkWidget* w) { return GTK_IS_LABEL(w) && std::strstr(gtk_label_get_text(GTK_LABEL(w)), "sound bank could not be loaded"); }); };
    GtkWidget* status = nullptr;
    for (int i = 0; i < 100 && !(status = note()); ++i) turn(50);
    GtkWidget* clip = clip_box(page);
    if (!status || !clip) return not_run("the note about the missing sound bank did not come");
    GdkEvent* d = gdk_event_new(GDK_BUTTON_PRESS); d->button.button = 3; d->button.time = 10000; press(clip, "button-press-event", d);   // a right click always answers with a sentence
    turn(300);
    const std::string now = gtk_label_get_text(GTK_LABEL(status));
    const bool ok = !now.empty() && now.find("sound bank could not be loaded") == std::string::npos;
    return verdict(ok, "0.3 seconds after a right click on CLIP the status line says: " + now);
}

double luminance(const unsigned char* px)
{
    double s = 0;
    const double k[3] = { 0.0722, 0.7152, 0.2126 };   // blue, green, red
    for (int i = 0; i < 3; ++i) { const double c = px[i] / 255.0; s += k[i] * (c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4)); }
    return s;
}
cairo_surface_t* picture(GtkWidget* w, int scale, const char* save)
{
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, gtk_widget_get_allocated_width(w) * scale, gtk_widget_get_allocated_height(w) * scale);
    cairo_surface_set_device_scale(s, scale, scale);
    cairo_t* cr = cairo_create(s);
    gtk_widget_draw(w, cr);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    if (const char* dir = std::getenv("REVGTK_PICTURES")) cairo_surface_write_to_png(s, (std::string(dir) + "/" + save + ".png").c_str());
    return s;
}

int check_dark(GtkWidget* page)
{
    GtkWidget* clip = clip_box(page);
    int x = 0, y = 0;
    if (!clip || !gtk_widget_translate_coordinates(clip, page, 0, 0, &x, &y)) return not_run("CLIP was not found");
    cairo_surface_t* s = picture(page, 1, "synth-page");
    const int w = gtk_widget_get_allocated_width(clip), h = gtk_widget_get_allocated_height(clip), stride = cairo_image_surface_get_stride(s);
    const unsigned char* d = cairo_image_surface_get_data(s);
    const double ground = luminance(d + (y + 4) * stride + (x + 5) * 4);   // inside the box, left of the word
    double best = 1;
    for (int j = 4; j < h - 4; ++j) for (int i = 5; i < w - 5; ++i) {
        const double l = luminance(d + (y + j) * stride + (x + i) * 4);
        best = std::max(best, (std::max(l, ground) + 0.05) / (std::min(l, ground) + 0.05));
    }
    char b[160];
    std::snprintf(b, sizeof b, "CLIP against its box: contrast %.1f to 1 (3 is the least wanted), the box is %s", best, ground < 0.2 ? "dark" : "light");
    return verdict(best >= 3.0, b);
}

bool escape(GtkWidget* window)
{
    GdkEvent* e = gdk_event_new(GDK_KEY_PRESS);
    e->key.keyval = GDK_KEY_Escape;
    e->key.hardware_keycode = 9;
    e->any.window = static_cast<GdkWindow*>(g_object_ref(gtk_widget_get_window(window)));
    e->any.send_event = TRUE;
    gdk_event_set_device(e, gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_display_get_default())));
    gboolean done = FALSE;
    g_signal_emit_by_name(window, "key-press-event", e, &done);
    gdk_event_free(e);
    turn(200);
    return done != FALSE;
}

int check_escape(GtkWidget* parent)
{
    auto spin_of = [] { return find(fm_page_window(), [](GtkWidget* w) { return GTK_IS_SPIN_BUTTON(w); }); };
    auto open = [&] {
        SynthUi::get().show_fm_page(parent);
        turn(300);
        GtkWidget* book = find(fm_page_window(), [](GtkWidget* w) { return GTK_IS_NOTEBOOK(w); });
        if (book) gtk_notebook_set_current_page(GTK_NOTEBOOK(book), 2);
        turn(100);
    };
    open();
    GtkWidget* box = find(fm_page_window(), [](GtkWidget* w) { return g_object_get_data(G_OBJECT(w), "midibn-scrub") != nullptr; });
    if (!box || !spin_of()) return not_run("the FM page's boxes were not found");
    const std::string before = gtk_entry_get_text(GTK_ENTRY(box));
    gtk_widget_grab_focus(box);
    gtk_entry_set_text(GTK_ENTRY(box), "123");
    if (!static_cast<ScrubEntry*>(g_object_get_data(G_OBJECT(box), "midibn-scrub"))->typing) return not_run("the box did not take the typing");
    escape(fm_page_window());
    const bool kept = fm_page_window() != nullptr;
    const std::string after = kept ? gtk_entry_get_text(GTK_ENTRY(box)) : "-";
    if (kept) { escape(fm_page_window()); if (fm_page_window()) return verdict(false, "a second Escape does not close the page"); }
    open();
    gtk_entry_set_text(GTK_ENTRY(spin_of()), "77");
    GdkEvent* e = gdk_event_new(GDK_DELETE);
    press(fm_page_window(), "delete-event", e);
    turn(100);
    open();
    const std::string voices = spin_of() ? gtk_entry_get_text(GTK_ENTRY(spin_of())) : "-";
    return verdict(kept && after == before && voices == "77", std::string("Escape while typing: the page ") + (kept ? "stays, the box shows " + after + " (before: " + before + ")" : "closes") +
        "; 77 typed as Maximum notes and the window closed: opened again it shows " + voices);
}

GtkWidget* graph_of(CompanionWindow& a) { return find(a.widget(), [](GtkWidget* w) { return GTK_IS_DRAWING_AREA(w) && gtk_widget_get_has_tooltip(w) && gtk_widget_get_can_focus(w); }); }

const long kSharp = 20;
int check_sharp(MainWindow& w)
{
    w.open_analysis();
    turn(2500);
    GtkWidget* g = w.analysis_windows_.empty() ? nullptr : graph_of(*w.analysis_windows_.back());
    if (!g) return not_run("the graph was not found");
    const int scale = gtk_widget_get_scale_factor(g);
    cairo_surface_t* s = picture(g, scale, scale == 2 ? "graph-200" : "graph-100");
    const int W = cairo_image_surface_get_width(s), H = cairo_image_surface_get_height(s), stride = cairo_image_surface_get_stride(s);
    const unsigned char* d = cairo_image_surface_get_data(s);
    long big = 0, any = 0;   // edges between two neighbouring pixels: an enlarged picture spreads each edge over several small ones
    for (int y = 0; y < H; ++y) for (int x = 1; x < W; ++x) { const int step = std::abs(d[y * stride + x * 4 + 1] - d[y * stride + x * 4 - 3]); big += step >= 100; any += step >= 30; }
    if (any < 200) return not_run("the graph shows nothing to measure");
    const long share = 100 * big / any;
    return verdict(share >= kSharp, "screen at " + std::to_string(scale * 100) + " %: " + std::to_string(share) + " of 100 edges are sharp (" + std::to_string(kSharp) + " or more: drawn in the screen's own pixels)");
}

int check_swipe(MainWindow& w)
{
    w.open_analysis();
    w.open_analysis();
    turn(2500);
    if (w.analysis_windows_.size() < 2) return not_run("two Analysis windows were not opened");
    GtkWidget* g[2] = { graph_of(*w.analysis_windows_[0]), graph_of(*w.analysis_windows_[1]) };
    if (!g[0] || !g[1]) return not_run("the graphs were not found");
    auto send = [](GtkWidget* a, bool smooth) {
        GdkEvent* e = gdk_event_new(GDK_SCROLL);
        e->scroll.x = gtk_widget_get_allocated_width(a) / 2; e->scroll.y = gtk_widget_get_allocated_height(a) / 2;
        e->scroll.direction = smooth ? GDK_SCROLL_SMOOTH : GDK_SCROLL_UP;
        if (smooth) e->scroll.delta_y = -0.1;
        press(a, "scroll-event", e);
    };
    auto differ = [&](const char* a, const char* b) {
        cairo_surface_t* p = picture(g[0], 1, a);
        cairo_surface_t* q = picture(g[1], 1, b);
        long n = 0;
        const int W = std::min(cairo_image_surface_get_width(p), cairo_image_surface_get_width(q)), H = std::min(cairo_image_surface_get_height(p), cairo_image_surface_get_height(q));
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x)
            n += std::memcmp(cairo_image_surface_get_data(p) + y * cairo_image_surface_get_stride(p) + x * 4, cairo_image_surface_get_data(q) + y * cairo_image_surface_get_stride(q) + x * 4, 3) != 0;
        return n;
    };
    const long start = differ("swipe-0a", "swipe-0b");
    send(g[0], false);
    turn(300);
    const long one = differ("swipe-1a", "swipe-1b");
    for (int i = 0; i < 10; ++i) send(g[1], true);
    turn(300);
    const long end = differ("swipe-2a", "swipe-2b");
    if (start != 0 || one == 0) return not_run("the two graphs do not start alike, or a wheel notch changes nothing (" + std::to_string(start) + ", " + std::to_string(one) + " pixels)");
    return verdict(end == 0, "ten steps of a tenth against one wheel notch: the two graphs differ in " + std::to_string(end) + " pixels (one notch alone changes " + std::to_string(one) + ")");
}

// Track routing with one channel for the whole song, so parts are left out and their rows are tinted.
int check_routing(MainWindow& w)
{
    static int result, tries;
    result = -1;
    tries = 0;
    static auto dialog_tree = [](GtkWidget*& top) -> GtkWidget* {
        GtkWidget* tree = nullptr;
        GList* l = gtk_window_list_toplevels();
        for (GList* i = l; i && !tree; i = i->next) {
            tree = find(GTK_WIDGET(i->data), [](GtkWidget* x) { return GTK_IS_TREE_VIEW(x) && gtk_tree_view_get_model(GTK_TREE_VIEW(x)) && gtk_tree_model_get_n_columns(gtk_tree_view_get_model(GTK_TREE_VIEW(x))) == 10; });
            if (tree) top = GTK_WIDGET(i->data);
        }
        g_list_free(l);
        return tree;
    };
    static auto look = [](GtkWidget* top, GtkWidget* tree) -> int {   // -1: no tinted row yet
        GtkTreeModel* m = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
        cairo_surface_t* s = nullptr;
        double worst = 100;
        int rows = 0;
        GtkTreeIter it;
        for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
            gchar* tint = nullptr;
            gtk_tree_model_get(m, &it, 5, &tint, -1);
            GdkRGBA c;
            const bool tinted = tint && gdk_rgba_parse(&c, tint);
            g_free(tint);
            if (!tinted || gtk_tree_selection_iter_is_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &it)) continue;
            GtkTreePath* path = gtk_tree_model_get_path(m, &it);
            GdkRectangle r;
            gtk_tree_view_get_cell_area(GTK_TREE_VIEW(tree), path, gtk_tree_view_get_column(GTK_TREE_VIEW(tree), 0), &r);
            gtk_tree_path_free(path);
            int x = 0, y = 0;
            gtk_tree_view_convert_bin_window_to_widget_coords(GTK_TREE_VIEW(tree), r.x, r.y, &x, &y);
            if (!s) s = picture(tree, 1, "routing-list");
            if (y < 0 || y + r.height > cairo_image_surface_get_height(s)) continue;
            const unsigned char* d = cairo_image_surface_get_data(s);
            const int stride = cairo_image_surface_get_stride(s);
            const unsigned char ground_px[3] = { static_cast<unsigned char>(c.blue * 255 + 0.5), static_cast<unsigned char>(c.green * 255 + 0.5), static_cast<unsigned char>(c.red * 255 + 0.5) };
            if (std::memcmp(d + (y + r.height / 2) * stride + (x + 1) * 4, ground_px, 3) != 0) { g_print("the tint is not where the row is\n"); return 2; }
            const double ground = luminance(ground_px);
            double best = 1;
            for (int j = 2; j < r.height - 2; ++j) for (int i = 2; i < r.width - 2; ++i) {
                const double l = luminance(d + (y + j) * stride + (x + i) * 4);
                best = std::max(best, (std::max(l, ground) + 0.05) / (std::min(l, ground) + 0.05));
            }
            ++rows;
            worst = std::min(worst, best);
        }
        if (rows == 0) return -1;
        picture(top, 1, "routing-window");
        GtkWidget* box = find(top, [](GtkWidget* x) { return gtk_style_context_has_class(gtk_widget_get_style_context(x), "mb-route-banner") != FALSE; });
        GtkWidget* button = find(box, [](GtkWidget* x) { return GTK_IS_BUTTON(x) && gtk_widget_get_mapped(x); });
        if (!button) return not_run("the coloured box shows no button");
        cairo_surface_t* k = picture(button, 1, "routing-button");
        const unsigned char* d = cairo_image_surface_get_data(k);
        const int stride = cairo_image_surface_get_stride(k), W = gtk_widget_get_allocated_width(button), H = gtk_widget_get_allocated_height(button);
        const double ground = luminance(d + (H / 2) * stride + 6 * 4);   // left of the words
        double best = 1;
        for (int j = 5; j < H - 5; ++j) for (int i = 8; i < W - 8; ++i) {
            const double l = luminance(d + (j) * stride + i * 4);
            best = std::max(best, (std::max(l, ground) + 0.05) / (std::min(l, ground) + 0.05));
        }
        char b[240];
        std::snprintf(b, sizeof b, "%d tinted rows, the worst text has a contrast of %.1f to 1, a button in the coloured box %.1f to 1 (4.5 is the least wanted)", rows, worst, best);
        return verdict(worst >= 4.5 && best >= 4.5, b);
    };
    g_timeout_add(200, +[](gpointer) -> gboolean {
        GtkWidget* top = nullptr;
        GtkWidget* tree = dialog_tree(top);
        if (++tries == 3 && top) if (GtkWidget* spin = find(top, [](GtkWidget* x) { return GTK_IS_SPIN_BUTTON(x); })) gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), 1);
        if (tries > 6 && tree) result = look(top, tree);
        if (result < 0 && tries < 60) return G_SOURCE_CONTINUE;
        if (top) gtk_dialog_response(GTK_DIALOG(top), GTK_RESPONSE_CANCEL);
        return G_SOURCE_REMOVE;
    }, nullptr);
    if (!w.controller_->track_routing_available()) return not_run("Track routing is not available for this file");
    w.open_routing();
    return result < 0 ? not_run("no tinted row came") : result;
}

int check_height(MainWindow& w)
{
    std::string text;
    int most = 0;
    for (int percent : { 100, 150, 200 }) {
        w.apply_scale(percent, true);
        SynthUi::get().show_fm_page(w.window_);
        turn(300);
        GtkWidget* book = find(fm_page_window(), [](GtkWidget* x) { return GTK_IS_NOTEBOOK(x); });
        if (!book) return not_run("the FM page was not found");
        int least = 0, wide = 0;
        gtk_widget_get_preferred_height(fm_page_window(), &least, nullptr);
        gtk_widget_get_preferred_width(fm_page_window(), &wide, nullptr);
        text += (text.empty() ? "" : ", ") + std::to_string(percent) + " %: at least " + std::to_string(wide) + " x " + std::to_string(least) + " px";
        most = std::max(most, least);
        escape(fm_page_window());
        turn(100);
    }
    return verdict(most <= 1040, "the FM page's window at Application scale " + text + " (1040 fits a 1080 line screen)");
}

std::string g_undrawn;
struct Seen { int count = 0; double least = 99; std::string where; };
double contrast(double a, double b) { return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05); }
// Every mapped, usable label and entry of `window` whose text has a colour of its own, against the pixel behind it.
void collect(GtkWidget* window, const char* name, std::map<std::string, Seen>& seen)
{
    if (!window) return;
    cairo_surface_t* s = picture(window, 1, name);
    auto drawn = [&] { const unsigned char* p = cairo_image_surface_get_data(s) + 3 * cairo_image_surface_get_stride(s) + 12; return p[0] || p[1] || p[2]; };
    for (int i = 0; i < 40 && !drawn(); ++i) { cairo_surface_destroy(s); turn(7 + i); s = picture(window, 1, name); }   // a window being laid out draws nothing: its picture is black
    if (!drawn()) { g_undrawn += std::string(" ") + name; cairo_surface_destroy(s); return; }
    const unsigned char* data = cairo_image_surface_get_data(s);
    const int stride = cairo_image_surface_get_stride(s), W = cairo_image_surface_get_width(s), H = cairo_image_surface_get_height(s);
    auto add = [&](GtkWidget* w, int inset, unsigned r, unsigned g, unsigned b, const std::string& text) {
        int x = 0, y = 0;
        if (!gtk_widget_translate_coordinates(w, window, inset, inset, &x, &y) || x < 0 || y < 0 || x >= W || y >= H) return;
        const unsigned char px[3] = { static_cast<unsigned char>(b), static_cast<unsigned char>(g), static_cast<unsigned char>(r) };
        char key[16];
        std::snprintf(key, sizeof key, "#%02x%02x%02x", r & 255, g & 255, b & 255);
        Seen& e = seen[key];
        ++e.count;
        const double c = contrast(luminance(px), luminance(data + y * stride + x * 4));
        if (c < e.least) { e.least = c; e.where = std::string(name) + " \"" + text.substr(0, 24) + "\""; }
    };
    walk(window, [&](GtkWidget* w) {
        if (!gtk_widget_get_mapped(w) || !gtk_widget_is_sensitive(w)) return;
        if (GTK_IS_LABEL(w)) {
            const std::string text = gtk_label_get_text(GTK_LABEL(w));
            PangoAttrList* l = text.empty() ? nullptr : pango_layout_get_attributes(gtk_label_get_layout(GTK_LABEL(w)));
            if (!l) return;
            PangoAttrIterator* it = pango_attr_list_get_iterator(l);
            do {
                PangoAttribute* a = pango_attr_iterator_get(it, PANGO_ATTR_FOREGROUND);
                if (a && a->start_index < text.size()) { const PangoColor c = reinterpret_cast<PangoAttrColor*>(a)->color; add(w, 0, c.red >> 8, c.green >> 8, c.blue >> 8, text); }
            } while (pango_attr_iterator_next(it));
            pango_attr_iterator_destroy(it);
        } else if (GTK_IS_ENTRY(w)) {
            GtkStyleContext* sc = gtk_widget_get_style_context(w);
            if (!gtk_style_context_has_class(sc, "extreme-value") && !gtk_style_context_has_class(sc, "midibn-fm-extreme")) return;
            GdkRGBA c;
            gtk_style_context_get_color(sc, gtk_widget_get_state_flags(w), &c);
            add(w, 4, static_cast<unsigned>(c.red * 255 + 0.5), static_cast<unsigned>(c.green * 255 + 0.5), static_cast<unsigned>(c.blue * 255 + 0.5), std::string("box ") + gtk_entry_get_text(GTK_ENTRY(w)));
        } else if (GTK_IS_TEXT_VIEW(w)) {
            GtkTextTag* tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w))), "heading");
            GdkRGBA* c = nullptr;
            gboolean set = FALSE;
            if (tag) g_object_get(tag, "foreground-rgba", &c, "foreground-set", &set, nullptr);
            if (c && set) add(w, 1, static_cast<unsigned>(c->red * 255 + 0.5), static_cast<unsigned>(c->green * 255 + 0.5), static_cast<unsigned>(c->blue * 255 + 0.5), "headings");
            if (c) gdk_rgba_free(c);
        }
    });
    cairo_surface_destroy(s);
}
int check_colours(MainWindow& w)
{
    std::map<std::string, Seen> seen;
    w.controller_->set_queue_limit_checked(true);
    w.controller_->select_rate_choice(app::RateModelChoice::ProcessingTime);
    w.controller_->set_processing_value(20000);
    w.after_action();
    w.controller_->play_clicked();
    w.after_action();
    for (int i = 0; i < 8; ++i) { turn(150); collect(w.window_, "main", seen); }
    w.open_analysis();
    turn(800);
    if (w.analysis_windows_.empty()) return not_run("no Analysis window");
    collect(w.analysis_windows_.back()->widget(), "analysis", seen);
    SynthUi::get().show_page(w.window_);
    turn(500);
    GtkWidget* page = SynthUi::get().page_window();
    if (!page) return not_run("no Sonivox page");
    walk(page, [](GtkWidget* x) { if (GTK_IS_EXPANDER(x)) gtk_expander_set_expanded(GTK_EXPANDER(x), TRUE); });
    turn(400);
    collect(page, "sonivox-1", seen);
    std::vector<GtkWidget*> boxes;
    walk(page, [&](GtkWidget* x) { if (GTK_IS_ENTRY(x) && gtk_widget_get_mapped(x) && gtk_widget_is_sensitive(x)) boxes.push_back(x); });
    for (const char* typed : { "100000", "9" }) {   // too many, too few: the boxes and lines that then turn orange or red
        for (GtkWidget* b : boxes) { gtk_entry_set_text(GTK_ENTRY(b), typed); g_signal_emit_by_name(b, "activate"); turn(60); }
        turn(300);
        collect(page, typed[0] == '1' ? "sonivox-2" : "sonivox-3", seen);
    }
    SynthUi::get().show_fm_page(w.window_);
    turn(300);
    GtkWidget* book = find(fm_page_window(), [](GtkWidget* x) { return GTK_IS_NOTEBOOK(x); });
    if (!book) return not_run("no FM page");
    gtk_notebook_set_current_page(GTK_NOTEBOOK(book), 2);
    turn(100);
    GtkWidget* spin = find(book, [](GtkWidget* x) { return GTK_IS_SPIN_BUTTON(x) && gtk_widget_get_mapped(x); });
    if (!spin) return not_run("no box for the most notes");
    gtk_spin_button_spin(GTK_SPIN_BUTTON(spin), GTK_SPIN_END, 1);
    turn(300);
    collect(fm_page_window(), "fm-extreme", seen);
    escape(fm_page_window());
    w.controller_->select_output(0);
    w.after_action();
    turn(400);
    collect(page, "sonivox-idle", seen);   // the grey "Render time: -" line
    std::string text;
    bool ok = true;
    for (const auto& e : seen) {
        char b[160];
        std::snprintf(b, sizeof b, "%s%s %.1f (%s)", text.empty() ? "" : "; ", e.first.c_str(), e.second.least, e.second.where.c_str());
        text += b;
        ok = ok && e.second.least >= 4.45;
    }
    bool orange = false;
    for (const auto& e : seen) if (e.second.where.find("box 65535") != std::string::npos && (e.first == "#9c4400" || e.first == "#ffa040")) orange = true;
    if (!orange) { text += "; the FM page's 65535 is not orange"; ok = false; }
    if (!g_undrawn.empty()) return not_run("not drawn:" + g_undrawn);
    if (seen.size() < 3) return not_run("only " + std::to_string(seen.size()) + " colours came: " + text);
    return verdict(ok, std::to_string(seen.size()) + " colours: " + text);
}
int check_fit(MainWindow& w)
{
    const int screen = gdk_screen_get_height(gdk_screen_get_default());
    std::string text;
    bool ok = true;
    for (int percent : { 100, 150, 200 }) {
        w.apply_scale(percent, true);
        SynthUi::get().show_fm_page(w.window_);
        turn(300);
        GtkWidget* page = fm_page_window();
        GtkWidget* book = find(page, [](GtkWidget* x) { return GTK_IS_NOTEBOOK(x); });
        if (!book) return not_run("the FM page was not found");
        const int high = gtk_widget_get_allocated_height(page);
        int scrolled = 0, stuck = 0;
        for (int t = 0; t < gtk_notebook_get_n_pages(GTK_NOTEBOOK(book)); ++t) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(book), t);
            turn(200);
            const std::string name = "fm-" + std::to_string(screen) + "-" + std::to_string(percent) + "-tab" + std::to_string(t + 1);
            cairo_surface_destroy(picture(page, 1, name.c_str()));
            GtkWidget* tab = gtk_notebook_get_nth_page(GTK_NOTEBOOK(book), t);
            GtkAdjustment* a = GTK_IS_SCROLLED_WINDOW(tab) ? gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(tab)) : nullptr;
            const double more = a ? gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) : 0;
            if (more < 1) continue;
            ++scrolled;
            gtk_adjustment_set_value(a, more);
            turn(100);
            if (gtk_adjustment_get_value(a) < more - 1) ++stuck;
            cairo_surface_destroy(picture(page, 1, (name + "-end").c_str()));
        }
        const bool tall = screen >= 1080;
        ok = ok && high <= screen - 70 && stuck == 0 && !(tall && scrolled);
        text += (text.empty() ? "" : ", ") + std::to_string(percent) + " %: " + std::to_string(gtk_widget_get_allocated_width(page)) + " x " + std::to_string(high) + " px, " + std::to_string(scrolled) + " tabs scroll";
        escape(page);
        turn(100);
    }
    return verdict(ok, "screen " + std::to_string(screen) + " px high, room for " + std::to_string(screen - 70) + "; " + text);
}
int check_place(MainWindow& w, int pretend)
{
    if (pretend == 1 && gdk_screen_get_width(gdk_screen_get_default()) < 4480) return not_run("the screen is not 4480 wide");
    if (pretend == 1) gtk_window_move(GTK_WINDOW(w.window_), 1930, 20);
    turn(300);
    g_pretend = pretend;
    count_warnings();
    w.open_analysis();
    turn(300);
    if (w.analysis_windows_.empty()) return not_run("no Analysis window");
    int mx = 0, my = 0, mw = 0, mh = 0, x = 0, y = 0;
    gtk_window_get_position(GTK_WINDOW(w.window_), &mx, &my);
    gtk_window_get_size(GTK_WINDOW(w.window_), &mw, &mh);
    gtk_window_get_position(GTK_WINDOW(w.analysis_windows_.back()->widget()), &x, &y);
    return verdict((pretend == 2 || x >= mx + mw) && g_warnings == 0, "main window from " + std::to_string(mx) + " to " + std::to_string(mx + mw) + ", Analysis opens at " + std::to_string(x) + ", GTK warnings " + std::to_string(g_warnings) + " " + g_warning);
}
int check_trough(MainWindow& w)
{
    GtkWidget* line = find(w.window_, [](GtkWidget* x) { AtkObject* a = GTK_IS_SCALE(x) ? gtk_widget_get_accessible(x) : nullptr; const gchar* n = a ? atk_object_get_name(a) : nullptr; return n && std::strcmp(n, "Playback position") == 0; });
    if (!line) return not_run("the timeline was not found");
    gtk_range_set_range(GTK_RANGE(line), 0, 60000000);   // as with a song of one minute; the next refresh puts the file's own length back
    const double from = gtk_range_get_value(GTK_RANGE(line));
    g_signal_emit_by_name(line, "move-slider", GTK_SCROLL_PAGE_FORWARD);
    const double page = gtk_range_get_value(GTK_RANGE(line)) - from;
    gtk_range_set_value(GTK_RANGE(line), from);
    GdkEvent* e = gdk_event_new(GDK_SCROLL);
    e->any.window = static_cast<GdkWindow*>(g_object_ref(gtk_widget_get_window(line)));
    e->any.send_event = TRUE;
    e->scroll.direction = GDK_SCROLL_UP;
    gdk_event_set_device(e, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())));
    gtk_widget_event(line, e);
    gdk_event_free(e);
    const double wheel = gtk_range_get_value(GTK_RANGE(line)) - from;
    return verdict(page == 5000000 && std::fabs(wheel) < 100, "a page step moves the marker by " + std::to_string(static_cast<long long>(page)) + " us, a notch of the wheel by " + std::to_string(static_cast<long long>(wheel)) + " us");
}
int check_boxkeys(MainWindow& w)
{
    SynthUi::get().show_fm_page(w.window_);
    turn(300);
    GtkWidget* box = beside(fm_page_window(), "Sound buffer:", GTK_TYPE_ENTRY);
    if (!box) return not_run("the Sound buffer box was not found");
    const std::string first = gtk_entry_get_text(GTK_ENTRY(box));
    const int now = std::atoi(first.c_str());
    gtk_entry_set_text(GTK_ENTRY(box), (std::to_string(now - 1) + " ms").c_str());
    GdkEvent* e = gdk_event_new(GDK_KEY_PRESS);
    e->key.keyval = GDK_KEY_Up;
    e->any.window = static_cast<GdkWindow*>(g_object_ref(gtk_widget_get_window(fm_page_window())));
    gboolean done = FALSE;
    g_signal_emit_by_name(box, "key-press-event", e, &done);
    gdk_event_free(e);
    const std::string then = gtk_entry_get_text(GTK_ENTRY(box));
    return verdict(done && then == first, "in force " + first + "; typed one less, then Up: the box shows " + then);
}
int check_chanclose(MainWindow& w)
{
    w.open_channels();
    turn(400);
    GtkWidget* window = w.channels_window_ ? w.channels_window_->widget() : nullptr;
    GtkWidget* box = window ? find(window, [](GtkWidget* x) { return GTK_IS_ENTRY(x); }) : nullptr;
    if (!box) return not_run("the Channels window's box was not found");
    gtk_window_present(GTK_WINDOW(window));
    gtk_widget_set_no_show_all(box, FALSE);
    gtk_widget_show(box);
    gtk_widget_grab_focus(box);
    GdkEvent* in = gdk_event_new(GDK_FOCUS_CHANGE);   // no window manager here gives the window the keyboard: say so ourselves
    in->focus_change.window = static_cast<GdkWindow*>(g_object_ref(gtk_widget_get_window(window)));
    in->focus_change.in = TRUE;
    gtk_widget_event(window, in);
    gdk_event_free(in);
    if (!gtk_widget_has_focus(box)) return not_run("the box did not get the keyboard");
    gtk_entry_set_text(GTK_ENTRY(box), "5");
    if (!gtk_widget_get_visible(box)) return not_run("the box did not stay open");
    count_warnings();
    w.channels_window_->close();
    turn(200);
    return verdict(g_warnings == 0, "GTK warnings while closing: " + std::to_string(g_warnings) + " " + g_warning);
}
// the Channels window. Its class is private to its file, so these look at the drawn grid.
struct Grid {
    GtkWidget *window = nullptr, *area = nullptr;
    int row = 0, head = 0;
};
Grid open_grid(MainWindow& w)
{
    Grid g;
    w.open_channels();
    turn(500);
    g.window = w.channels_window_ ? w.channels_window_->widget() : nullptr;
    g.area = g.window ? find(g.window, [](GtkWidget* x) { return GTK_IS_DRAWING_AREA(x) != FALSE; }) : nullptr;
    int cw = 0, ch = 0;
    if (g.area) gtk_widget_get_size_request(g.area, &cw, &ch);
    g.row = ch / 17;   // sixteen rows and the heading, which is about a pixel higher
    g.head = ch - 16 * g.row;
    return g;
}
// The colour of the drawn grid at a point near the left edge of the Ch column (its background).
unsigned colour_at(const Grid& g, int x, int y)
{
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, gtk_widget_get_allocated_width(g.area), gtk_widget_get_allocated_height(g.area));
    cairo_t* cr = cairo_create(s);
    gtk_widget_draw(g.area, cr);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    const unsigned char* line = cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s);
    const unsigned c = reinterpret_cast<const uint32_t*>(line)[x] & 0xFFFFFF;
    cairo_surface_destroy(s);
    return c;
}
unsigned row_colour(const Grid& g, int row) { return colour_at(g, 2, g.head + row * g.row + 3); }
void click(const Grid& g, GdkEventType type, int x, int y, guint state)
{
    GdkEvent* e = gdk_event_new(type);
    e->button.button = 1;
    e->button.x = x;
    e->button.y = y;
    e->button.state = state;
    press(g.area, type == GDK_BUTTON_RELEASE ? "button-release-event" : "button-press-event", e);
}
std::string hex(unsigned c) { char b[16]; std::snprintf(b, sizeof b, "%06x", c); return b; }
int check_chanclick(MainWindow& w)
{
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    const int y = g.head + 2 * g.row + g.row / 2;
    const unsigned before = row_colour(g, 2);
    click(g, GDK_BUTTON_PRESS, 4, y, 0);
    click(g, GDK_BUTTON_RELEASE, 4, y, 0);
    turn(200);
    const unsigned once = row_colour(g, 2);
    if (once == before) return not_run("one click did not switch the channel off");
    click(g, GDK_BUTTON_PRESS, 4, y, 0);   // the order GTK sends the second press of a double click in
    turn(20);
    click(g, GDK_2BUTTON_PRESS, 4, y, 0);
    click(g, GDK_BUTTON_RELEASE, 4, y, 0);
    turn(300);
    const unsigned twice = row_colour(g, 2);
    return verdict(twice == before, "channel 3 on " + hex(before) + ", after one click " + hex(once) + ", after a double click " + hex(twice));
}
int check_chanselect(MainWindow& w)
{
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    const unsigned on = row_colour(g, 2), other = row_colour(g, 1);
    const int y = g.head + 2 * g.row + g.row / 2;
    click(g, GDK_BUTTON_PRESS, 4, y, GDK_CONTROL_MASK);
    click(g, GDK_BUTTON_RELEASE, 4, y, GDK_CONTROL_MASK);
    turn(200);
    const unsigned chosen = row_colour(g, 2), beside = row_colour(g, 1);
    const bool one = chosen != on && chosen != 0xF0F0F0 && beside == other;   // F0F0F0: a channel that is off
    GdkEvent* key = gdk_event_new(GDK_KEY_PRESS);
    key->key.keyval = GDK_KEY_Escape;
    press(g.area, "key-press-event", key);
    turn(200);
    const bool cleared = row_colour(g, 2) == on;
    click(g, GDK_BUTTON_PRESS, 4, g.head / 2, 0);
    click(g, GDK_BUTTON_RELEASE, 4, g.head / 2, 0);
    turn(200);
    const bool all = row_colour(g, 0) == chosen && row_colour(g, 15) == chosen;
    return verdict(one && cleared && all, "Ctrl+click " + hex(on) + " to " + hex(chosen) + ", Escape clears: " + (cleared ? "yes" : "no") + ", the heading selects all: " + (all ? "yes" : "no"));
}
// Ctrl+click channel 3, Shift+click channel 6, then Space: channels 3 to 6 are off, channel 7 is not.
int check_chanrange(MainWindow& w)
{
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    int cw = 0, ch = 0;
    gtk_widget_get_size_request(g.area, &cw, &ch);
    auto body = [&](int row) { return colour_at(g, cw - 4, g.head + row * g.row + 3); };   // the last column, beside the text
    auto key = [&](guint k) { GdkEvent* e = gdk_event_new(GDK_KEY_PRESS); e->key.keyval = k; press(g.area, "key-press-event", e); turn(300); };
    const unsigned on = row_colour(g, 6), body_on = body(6);
    if (body(3) != body_on) return not_run("the rows differ before the check");
    for (int row : { 2, 5 }) {
        const int y = g.head + row * g.row + g.row / 2;
        click(g, GDK_BUTTON_PRESS, 4, y, row == 2 ? GDK_CONTROL_MASK : GDK_SHIFT_MASK);
        click(g, GDK_BUTTON_RELEASE, 4, y, 0);
    }
    turn(200);
    const unsigned chosen = row_colour(g, 2);
    bool range = chosen != on && row_colour(g, 1) == on && row_colour(g, 6) == on;
    for (int row = 2; row <= 5; ++row) range = range && row_colour(g, row) == chosen && body(row) == body_on;
    key(GDK_KEY_space);
    bool muted = body(1) == body_on && body(6) == body_on;
    for (int row = 2; row <= 5; ++row) muted = muted && body(row) == 0xF0F0F0 && row_colour(g, row) == chosen;
    cairo_surface_destroy(picture(g.area, 1, "selected"));
    key(GDK_KEY_Escape);
    bool cleared = true;
    for (int row = 2; row <= 5; ++row) cleared = cleared && row_colour(g, row) == 0xF0F0F0;
    return verdict(range && muted && cleared, std::string("Shift+click selects 3 to 6: ") + (range ? "yes" : "no") + ", Space mutes them all: " + (muted ? "yes" : "no") + ", after Escape they show as off: " + (cleared ? "yes" : "no"));
}
int check_graphfont(MainWindow& w)
{
    app::AnalysisWindowHost host;
    host.wake = [] {};
    app::AnalysisWindowModel model(*w.controller_, host);
    WorkloadGraphWidget graph(&model, [] {});
    g_object_ref_sink(graph.widget());
    const std::string sample = "WWWW Messages per second 0123456789 WWWW Messages per second WWWW";   // wide letters: unlike 6 pixels a letter, the graph's stand-in without a layout
    const int graph_px = model.graph().measure_(sample, false).width;
    int theme_px = 0;
    PangoLayout* layout = gtk_widget_create_pango_layout(graph.widget(), sample.c_str());
    pango_layout_get_pixel_size(layout, &theme_px, nullptr);
    g_object_unref(layout);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    const bool absolute = pango_font_description_get_size_is_absolute(gtk_style_context_get_font(gtk_widget_get_style_context(graph.widget()), GTK_STATE_FLAG_NORMAL));
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (graph_px == static_cast<int>(sample.size()) * 6) return not_run("the graph measured with its stand-in");
    if (theme_px < 100) return not_run("the window's text has no width");
    const int percent = 100 * graph_px / theme_px;
    return verdict(percent >= 84 && percent <= 94, "the graph's text is " + std::to_string(percent) + " % of the window's text (89 wanted; " + std::to_string(graph_px) + " and " + std::to_string(theme_px) + " px, " + std::to_string(sample.size()) + " letters, size in " + (absolute ? "pixels" : "points") + ")");
}
int check_chanhead(MainWindow& w)
{
    w.apply_scale(200, true);
    turn(300);
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    GtkWidget* scroll = gtk_widget_get_ancestor(g.area, GTK_TYPE_SCROLLED_WINDOW);
    GtkAdjustment* v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    const int wanted = 2 * g.row;
    gtk_adjustment_set_value(v, wanted);
    turn(300);
    const int top = static_cast<int>(gtk_adjustment_get_value(v));
    if (top <= 0) return not_run("the grid does not scroll on this screen");
    int marks = 0;   // only the heading row has these light separators between the columns
    for (int x = 0, end = gtk_widget_get_allocated_width(g.area); x < end; ++x) if (colour_at(g, x, top + 4) == 0xE5E5E5) ++marks;
    click(g, GDK_BUTTON_PRESS, 4, top + g.head / 2, 0);   // the heading, where it is drawn: no channel is switched off
    click(g, GDK_BUTTON_RELEASE, 4, top + g.head / 2, 0);
    turn(300);
    int off = 0;
    for (int r = 0; r < 16; ++r) if (row_colour(g, r) == 0xF0F0F0) ++off;
    return verdict(marks >= 10 && off == 0, "scrolled by " + std::to_string(top) + ", heading separators at the top of the view: " + std::to_string(marks) + ", channels a press there switched off: " + std::to_string(off));
}
int check_chansize(MainWindow& w)
{
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    int before = 0, now = 0, ww = 0, wh = 0, h = 0;
    gtk_widget_get_size_request(g.area, &before, &h);
    gtk_window_get_size(GTK_WINDOW(g.window), &ww, &wh);
    const int user_w = ww + 90, user_h = wh + 70;
    gtk_window_resize(GTK_WINDOW(g.window), user_w, user_h);
    turn(300);
    w.controller_->play_clicked();
    w.after_action();
    for (int i = 0; i < 100 && now <= before; ++i) { turn(100); gtk_widget_get_size_request(g.area, &now, &h); }
    if (now <= before) return not_run("no column grew in 10 seconds of playing");
    turn(300);
    gtk_window_get_size(GTK_WINDOW(g.window), &ww, &wh);
    return verdict(ww == user_w && wh == user_h, "the user's size " + std::to_string(user_w) + " x " + std::to_string(user_h) + ", after a column grew " + std::to_string(ww) + " x " + std::to_string(wh));
}
// A file name that is not UTF-8 (caf, E9): every label, title and tooltip is correct text and GTK warns of nothing.
int check_badname(MainWindow& w, const char* file)
{
    const std::string copy = std::string(g_get_tmp_dir()) + "/caf\xE9 review.mid";
    { std::ifstream in(file, std::ios::binary); std::ofstream out(copy, std::ios::binary); out << in.rdbuf(); }
    count_warnings();
    w.controller_->open_file(copy);
    for (int i = 0; i < 100 && !(w.controller_->has_song() && !w.controller_->loading() && w.controller_->song_path() == copy); ++i) turn(50);
    const bool opened = w.controller_->song_path() == copy;
    w.after_action();
    turn(300);
    w.open_channels();
    turn(400);
    std::remove(copy.c_str());
    if (!opened) return not_run("the file with the other name did not open");
    int bad = 0, seen = 0;
    auto look = [&](GtkWidget* x) {
        std::vector<std::string> texts;
        if (GTK_IS_LABEL(x)) texts.push_back(gtk_label_get_text(GTK_LABEL(x)));
        if (GTK_IS_WINDOW(x) && gtk_window_get_title(GTK_WINDOW(x))) texts.push_back(gtk_window_get_title(GTK_WINDOW(x)));
        gchar* tip = gtk_widget_get_tooltip_text(x);
        if (tip) texts.push_back(tip);
        g_free(tip);
        for (const std::string& t : texts) {
            if (t.find("review.mid") != std::string::npos) ++seen;
            if (!g_utf8_validate(t.c_str(), -1, nullptr)) ++bad;
        }
    };
    walk(w.window_, look);
    if (w.channels_window_) walk(w.channels_window_->widget(), look);
    if (seen == 0) return not_run("the file's name is shown nowhere");
    return verdict(bad == 0 && g_warnings == 0, "texts with the name: " + std::to_string(seen) + ", not UTF-8: " + std::to_string(bad) + ", GTK warnings: " + std::to_string(g_warnings) + " " + g_warning.substr(0, 80));
}
int check_helpsize(MainWindow& w)
{
    w.apply_scale(200, true);
    w.show_help(0);
    turn(400);
    GtkWidget* window = w.help_window_ ? w.help_window_->widget() : nullptr;
    if (!window) return not_run("Help did not open");
    int ww = 0, wh = 0;
    gtk_window_get_size(GTK_WINDOW(window), &ww, &wh);
    const GdkRectangle work = work_area_of(window);
    return verdict(ww <= work.width && wh <= work.height, "Help at 200 %: " + std::to_string(ww) + " x " + std::to_string(wh) + ", the screen: " + std::to_string(work.width) + " x " + std::to_string(work.height));
}
int check_drop(MainWindow& w, const char* file)
{
    static MainWindow* win = nullptr;
    static std::string uri;
    static GtkWidget* question = nullptr;
    win = &w;
    const std::string copy = std::string(file) + ".other.mid";
    { std::ifstream in(file, std::ios::binary); std::ofstream out(copy, std::ios::binary); out << in.rdbuf(); }
    uri = "file://" + copy + "\r\n";
    auto shown = [&w] {   // the window names the other song
        const gchar* title = gtk_window_get_title(GTK_WINDOW(w.window_));
        return (title && std::strstr(title, ".other")) || find(w.window_, [](GtkWidget* x) {
            return (GTK_IS_LABEL(x) && std::strstr(gtk_label_get_text(GTK_LABEL(x)), ".other")) || (GTK_IS_ENTRY(x) && std::strstr(gtk_entry_get_text(GTK_ENTRY(x)), ".other")); }) != nullptr;
    };
    const bool before = shown();
    question = gtk_message_dialog_new(GTK_WINDOW(w.window_), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "A question");
    g_timeout_add(200, +[](gpointer) -> gboolean { win->open_dropped(uri); return G_SOURCE_REMOVE; }, nullptr);
    g_timeout_add(1500, +[](gpointer) -> gboolean { gtk_dialog_response(GTK_DIALOG(question), GTK_RESPONSE_NO); return G_SOURCE_REMOVE; }, nullptr);
    run_tracked_dialog(question);
    gtk_widget_destroy(question);
    turn(500);
    const bool during = shown();
    w.open_dropped(uri);
    turn(2000);
    const bool later = shown();
    std::remove(copy.c_str());
    if (before || !later) return not_run("a dropped file does not open even without a question");
    return verdict(!during, !during ? "the file dropped during a question was left alone; dropped again afterwards it opened" : "the file dropped during a question replaced the song");
}
}   // namespace

// ----
std::string label_with(GtkWidget* page, const char* part)
{
    GtkWidget* l = find(page, [part](GtkWidget* w) { return GTK_IS_LABEL(w) && std::strstr(gtk_label_get_text(GTK_LABEL(w)), part); });
    return l ? gtk_label_get_text(GTK_LABEL(l)) : "";
}
// The limiter is on by default: the box is LIMIT and the meter counts limited blocks; unticked it is CLIP and clipped blocks.
// the simulated sound card refuses to open from now on (its place in the class's table of functions is changed, so the program of before takes it too).
bool refuse_open(synths::SimulatedPcmDevice*, int, uint32_t, uint32_t, synths::PcmDevice::Params&, std::string& error, std::string&) { error = "The sound output could not be opened."; return false; }
bool card_refuses()
{
    static synths::SimulatedPcmDevice one;
    union { bool (synths::SimulatedPcmDevice::*member)(int, uint32_t, uint32_t, synths::PcmDevice::Params&, std::string&, std::string&); struct { std::ptrdiff_t place, adjust; } raw; } u;
    u.member = &synths::SimulatedPcmDevice::open;
    if (!(u.raw.place & 1)) return false;
    char* slot = *reinterpret_cast<char**>(&one) + (u.raw.place - 1);
    const long size = sysconf(_SC_PAGESIZE);
    char* start = reinterpret_cast<char*>(reinterpret_cast<uintptr_t>(slot) & ~static_cast<uintptr_t>(size - 1));
    if (mprotect(start, static_cast<size_t>(size) * 2, PROT_READ | PROT_WRITE) != 0) return false;
    *reinterpret_cast<void**>(slot) = reinterpret_cast<void*>(&refuse_open);
    return true;
}
// "Reset all settings..." while the sound output cannot start again: the page says so.
int check_reset(GtkWidget* page)
{
    GtkWidget* b = find(page, [](GtkWidget* w) { return GTK_IS_BUTTON(w) && gtk_button_get_label(GTK_BUTTON(w)) && std::string(gtk_button_get_label(GTK_BUTTON(w))) == "Reset all settings\xE2\x80\xA6"; });
    if (!b) return not_run("Reset all settings was not found");
    if (!card_refuses()) return not_run("the simulated card could not be made to refuse");
    static bool answered = false;
    g_timeout_add(300, +[](gpointer) -> gboolean {   // the question gets Yes; the player's own box about the lost output is closed
        GList* all = gtk_window_list_toplevels();
        for (GList* l = all; l; l = l->next) if (GTK_IS_MESSAGE_DIALOG(l->data) && gtk_widget_get_mapped(GTK_WIDGET(l->data))) {
            const gchar* title = gtk_window_get_title(GTK_WINDOW(l->data));
            const bool question = title && !std::strcmp(title, "Reset all settings");
            answered = answered || question;
            gtk_dialog_response(GTK_DIALOG(l->data), question ? GTK_RESPONSE_YES : GTK_RESPONSE_OK);
            break;
        }
        g_list_free(all);
        return G_SOURCE_CONTINUE;
    }, nullptr);
    gtk_button_clicked(GTK_BUTTON(b));
    turn(1500);
    if (!answered) return not_run("no question came");
    page = SynthUi::get().page_window();
    const std::string said = page ? label_with(page, "could not") : std::string();
    return verdict(said.find("back to their starting values") != std::string::npos && said.find("could not be opened") != std::string::npos, "the page after a reset without a sound device: \"" + said + "\"");
}
// The two custom boxes take digits only.
int check_digits(GtkWidget* page)
{
    std::string seen;
    bool ok = true;
    for (const char* start : { "The wait limit in milliseconds", "The lateness limit in milliseconds" }) {
        GtkWidget* box = find(page, [start](GtkWidget* w) { return GTK_IS_ENTRY(w) && tip(w).compare(0, std::strlen(start), start) == 0; });
        if (!box) return not_run(std::string("no box: ") + start);
        gtk_entry_set_text(GTK_ENTRY(box), "");
        for (const char* t : { "1", "2", "x", "3", " 4", "4" }) { gint at = gtk_entry_get_text_length(GTK_ENTRY(box)); gtk_editable_insert_text(GTK_EDITABLE(box), t, -1, &at); }
        const std::string text = gtk_entry_get_text(GTK_ENTRY(box));
        seen += " \"" + text + "\"";
        ok = ok && text == "1234";
    }
    return verdict(ok, "1, 2, x, 3, space 4, 4 typed; the boxes show" + seen);
}
// A saved fixed delay of 40 ms (not one of the list's own) is what the list shows, and another choice still saves its own value.
int check_delay(GtkWidget* page)
{
    GtkWidget* list = beside(page, "Fixed delay:", GTK_TYPE_COMBO_BOX);
    if (!list) return not_run("the Fixed delay list was not found");
    auto shown = [list] { gchar* t = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(list)); const std::string s = t ? t : ""; g_free(t); return s; };
    const std::string first = shown();
    gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_combo_box_get_active(GTK_COMBO_BOX(list)) + 1);
    const std::string then = shown();
    return verdict(first == "40 ms" && then == "50 ms" && file_text().find("sonivox.delay_ms=50") != std::string::npos, "40 ms saved, the list shows " + first + "; the next line is " + then + (file_text().find("sonivox.delay_ms=50") != std::string::npos ? " and is saved" : ", 50 not saved"));
}
int check_limit(GtkWidget* page)
{
    GtkWidget* tick = find(page, [](GtkWidget* w) { return GTK_IS_CHECK_BUTTON(w) && gtk_button_get_label(GTK_BUTTON(w)) && std::string(gtk_button_get_label(GTK_BUTTON(w))) == "Limiter"; });
    GtkWidget* clip = clip_box(page);
    if (!tick || !clip) return not_run("the Limiter box or CLIP was not found");
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tick))) return not_run("the limiter is not on at the start");
    cairo_surface_destroy(picture(page, 1, "limiter-on"));
    const std::string on = tip(clip), on_count = label_with(page, "LIMITED BLOCKS");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tick), FALSE);
    turn(400);
    cairo_surface_destroy(picture(page, 1, "limiter-off"));
    const std::string off = tip(clip), off_count = label_with(page, "CLIPPED BLOCKS");
    const bool ok = on.find("limiter had") != std::string::npos && !on_count.empty() && off.find("distorted (clipped)") != std::string::npos && !off_count.empty();
    return verdict(ok, "limiter on: \"" + on_count + "\", " + on.substr(0, 34) + "...; off: \"" + off_count + "\", " + off.substr(0, 34) + "...");
}
// Every control of the page that Windows explains has a tooltip, its label too.
int check_tips(GtkWidget* page)
{
    std::string missing;
    int seen = 0;
    auto own = [](GtkWidget* w) { return !tip(w).empty() || (gtk_widget_get_parent(w) && !tip(gtk_widget_get_parent(w)).empty()); };
    for (const char* name : { "Voice limit:", "Voices per key:", "Amount:", "Sound buffer:", "Fixed delay:", "Event buffer size:", "When full:", "Lateness limit:", "Wait limit:", "Take events:", "Timing:", "Stop and jump:", "ADVANCED", "ms (0.5 to 50)", "ms (50 to 10000)", "ms (10 to 10000)" }) {
        GtkWidget* l = find(page, [name](GtkWidget* w) { return GTK_IS_LABEL(w) && std::string(gtk_label_get_text(GTK_LABEL(w))) == name; });
        if (!l) { missing += std::string(" [not found: ") + name + "]"; continue; }
        ++seen;
        if (!own(l)) missing += std::string(" ") + name;
    }
    for (const char* name : { "Reset", "Apply" }) {
        GtkWidget* b = beside(page, "Event buffer size:", GTK_TYPE_BUTTON);
        GtkWidget* row = b ? gtk_widget_get_parent(b) : nullptr;
        GtkWidget* x = row ? find(row, [name](GtkWidget* w) { return GTK_IS_BUTTON(w) && gtk_button_get_label(GTK_BUTTON(w)) && std::string(gtk_button_get_label(GTK_BUTTON(w))) == name; }) : nullptr;
        if (!x) { missing += std::string(" [not found: ") + name + "]"; continue; }
        ++seen;
        if (tip(x).empty()) missing += std::string(" ") + name;
    }
    if (seen == 0) return not_run("none of the page's names was found");
    return verdict(missing.empty(), std::to_string(seen) + " names looked at, without an explanation:" + (missing.empty() ? " none" : missing));
}
// A sound bank whose file name is not UTF-8 (in Recent banks, and as the one that could not be loaded) is shown as correct text.
int check_badbank(GtkWidget* page)
{
    turn(700);
    int seen = 0, bad = 0;
    auto look = [&](const char* t) { if (!t) return; if (std::strstr(t, "bank.dls")) ++seen; if (!g_utf8_validate(t, -1, nullptr)) ++bad; };
    walk(page, [&](GtkWidget* w) {
        if (GTK_IS_LABEL(w)) look(gtk_label_get_text(GTK_LABEL(w)));
        if (GTK_IS_COMBO_BOX_TEXT(w)) {
            GtkTreeModel* m = gtk_combo_box_get_model(GTK_COMBO_BOX(w));
            GtkTreeIter it;
            for (gboolean more = gtk_tree_model_get_iter_first(m, &it); more; more = gtk_tree_model_iter_next(m, &it)) { gchar* t = nullptr; gtk_tree_model_get(m, &it, 0, &t, -1); look(t); g_free(t); }
        }
    });
    if (seen == 0) return not_run("the bank's name is shown nowhere");
    return verdict(bad == 0 && g_warnings == 0, "texts with the name: " + std::to_string(seen) + ", not UTF-8: " + std::to_string(bad) + ", GTK warnings: " + std::to_string(g_warnings) + " " + g_warning.substr(0, 80));
}
// The number pad with Num Lock off: in the Channels window two steps down and Space switch channel 3 as the ordinary arrows do; in a
// number box the pad's Up counts up; on the timeline the pad's End is taken.
int check_numpad(MainWindow& w)
{
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    auto key = [](GtkWidget* x, guint v) { GdkEvent* e = gdk_event_new(GDK_KEY_PRESS); e->key.keyval = v; const bool done = press(x, "key-press-event", e); turn(120); return done; };
    std::string dead;
    const std::pair<guint, const char*> keys[] = { { GDK_KEY_KP_Home, "Home" }, { GDK_KEY_KP_Down, "Down" }, { GDK_KEY_KP_Up, "Up" }, { GDK_KEY_KP_Right, "Right" }, { GDK_KEY_KP_Left, "Left" }, { GDK_KEY_KP_End, "End" }, { GDK_KEY_KP_Page_Down, "Page Down" }, { GDK_KEY_KP_Page_Up, "Page Up" }, { GDK_KEY_KP_Delete, "Delete" } };
    for (const auto& k : keys) if (!key(g.area, k.first)) dead += std::string(" ") + k.second;
    key(g.area, GDK_KEY_Page_Up); key(g.area, GDK_KEY_Home);
    const unsigned before = row_colour(g, 2);
    key(g.area, GDK_KEY_KP_Down); key(g.area, GDK_KEY_KP_Down); key(g.area, GDK_KEY_space);
    turn(200);
    const bool third = row_colour(g, 2) != before;
    GtkWidget* timeline = find(w.window_, [](GtkWidget* x) { AtkObject* a = GTK_IS_SCALE(x) ? gtk_widget_get_accessible(x) : nullptr; const gchar* n = a ? atk_object_get_name(a) : nullptr; return n && std::strcmp(n, "Playback position") == 0; });
    if (!timeline) return not_run("the timeline was not found");
    // GTK's own scale takes the pad's keys too, but only moves the marker: the song's position must follow, as for the ordinary key
    auto at = [&](guint v) { key(timeline, GDK_KEY_Home); key(timeline, v); turn(200); return w.controller_->view().position_us; };
    const int64_t usual = at(GDK_KEY_Page_Up), pad = at(GDK_KEY_KP_Page_Up);
    if (usual <= 0) return not_run("the ordinary Page Up did not move the song");
    if (pad != usual) dead += " Page Up on the timeline (" + std::to_string(pad) + ", the ordinary key " + std::to_string(usual) + ")";
    SynthUi::get().show_fm_page(w.window_);
    turn(300);
    GtkWidget* box = beside(fm_page_window(), "Sound buffer:", GTK_TYPE_ENTRY);
    if (!box) return not_run("the Sound buffer box was not found");
    const int was = std::atoi(gtk_entry_get_text(GTK_ENTRY(box)));
    GdkEvent* e = gdk_event_new(GDK_KEY_PRESS);
    e->key.keyval = GDK_KEY_KP_Up;
    e->any.window = static_cast<GdkWindow*>(g_object_ref(gtk_widget_get_window(fm_page_window())));
    gboolean done = FALSE;
    g_signal_emit_by_name(box, "key-press-event", e, &done);
    gdk_event_free(e);
    const int is = std::atoi(gtk_entry_get_text(GTK_ENTRY(box)));
    return verdict(dead.empty() && third && is == was + 1, "dead keys:" + (dead.empty() ? " none" : dead) + "; twice Down and Space switched channel 3: " + (third ? "yes" : "no") + "; a number box " + std::to_string(was) + " after Up: " + std::to_string(is));
}

// ---- what the Windows FM page has and this one lacked.
int check_fmtexts(MainWindow& w)
{
    SynthUi::get().show_fm_page(w.window_);
    turn(400);
    GtkWidget* page = fm_page_window();
    if (!page) return not_run("the FM page was not found");
    auto label = [page](const char* start) { return find(page, [start](GtkWidget* x) { return GTK_IS_LABEL(x) && std::strncmp(gtk_label_get_text(GTK_LABEL(x)), start, std::strlen(start)) == 0; }); };
    GtkWidget* first = label("Sample rate: ");   // the statistics line (the setting's label is "Sample rate:")
    if (!first) return not_run("the statistics were not found");
    GList* rows = gtk_container_get_children(GTK_CONTAINER(gtk_widget_get_parent(first)));
    const int count = static_cast<int>(g_list_length(rows));
    g_list_free(rows);
    GtkWidget* list = beside(page, "Sound set:", GTK_TYPE_COMBO_BOX);
    if (!list) return not_run("the sound list was not found");
    const bool gm = label("General MIDI") && std::string(gtk_label_get_text(GTK_LABEL(label("General MIDI")))) != "General MIDI Reset";
    gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_tree_model_iter_n_children(gtk_combo_box_get_model(GTK_COMBO_BOX(list)), nullptr) - 1);
    const bool other = label("no drum channel") != nullptr;
    const bool operators = find(page, [](GtkWidget* x) { return tip(x).find("Banks with six operators") != std::string::npos; }) != nullptr;
    const bool explained = tip(first) == "The rate the synth makes its sound at.";
    return verdict(count >= 11 && gm && other && operators && explained, std::to_string(count) + " statistics lines (up to 11 come); beside the sound list: General MIDI " + (gm ? "yes" : "no") + ", no drum channel " + (other ? "yes" : "no")
        + "; Operator limit names the banks " + (operators ? "yes" : "no") + "; statistics lines explained " + (explained ? "yes" : "no"));
}
// ---- two Players open at the same time
// The other Player changed synth.ini since this one read it: this one's next save, made by its Synth page, keeps that change.
int check_twosynth(GtkWidget* page)
{
    GtkWidget* list = beside(page, "Fixed delay:", GTK_TYPE_COMBO_BOX);
    if (!list) return not_run("the Fixed delay list was not found");
    const char* path = std::getenv("MIDIBN_SYNTHS_INI");
    synths::IniFile other;
    if (!other.load(path)) return not_run("no synth.ini");
    other.set("sonivox.volume", "33");
    other.set("sonivox.recent.0", "/tmp/other.sf2");
    if (!other.save(path)) return not_run("the other Player could not save");
    std::string seen;
    bool ok = true;
    for (int i = 0; i < 2; ++i) {   // twice: a change left alone must not be taken back by the next save either
        gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_combo_box_get_active(GTK_COMBO_BOX(list)) + 1);
        turn(100);
        synths::IniFile now;
        now.load(path);
        seen += " delay " + now.get("sonivox.delay_ms") + ", volume " + now.get("sonivox.volume") + ", last bank \"" + now.get("sonivox.recent.0") + "\";";
        ok = ok && now.get("sonivox.delay_ms") != "30" && now.get("sonivox.volume") == "33" && now.get("sonivox.recent.0") == "/tmp/other.sf2";
    }
    return verdict(ok, "the other Player saved volume 33 and a bank; after this one's two changes of the delay the file says:" + seen);
}
// the other Player's save of synth.ini stands still for 9 seconds. Two changes made here meanwhile (a synth setting, then a value
// of the page) are refused, the other one's save works, and both are in the file once this Player has closed (finish_jobs, as main.cpp).
int check_stallsynth(GtkWidget* page)
{
    GtkWidget* list = beside(page, "Fixed delay:", GTK_TYPE_COMBO_BOX);
    GtkWidget* compact = find(page, [](GtkWidget* x) { return GTK_IS_CHECK_BUTTON(x) && gtk_button_get_label(GTK_BUTTON(x)) && std::strcmp(gtk_button_get_label(GTK_BUTTON(x)), "Compact view") == 0; });
    if (!list || !compact) return not_run("the Fixed delay list or Compact view was not found");
    const std::string path = std::getenv("MIDIBN_SYNTHS_INI"), temp = path + ".tmp";
    auto text = [&path] { synths::IniFile f; f.load(path); return "delay " + f.get("sonivox.delay_ms") + ", boxes " + f.get("sonivox.figures_boxes", "0") + ", volume " + f.get("sonivox.volume"); };
    const std::string before = text();
    int ready[2];
    if (pipe(ready) != 0) return not_run("no pipe");
    std::fflush(stdout);
    const pid_t slow = fork();
    if (slow < 0) return not_run("no second program");
    if (slow == 0) {
        const synths::SettingsFileLock lock(path);
        synths::IniFile f;
        const bool ok = f.load(path) && (f.set("sonivox.volume", "33"), f.save(temp)) && write(ready[1], "r", 1) == 1;
        usleep(9000000);   // each refused save waits 2 seconds, and one change may save twice
        _exit(ok && std::rename(temp.c_str(), path.c_str()) == 0 ? 0 : 1);
    }
    char r = 0;
    close(ready[1]);
    const bool began = read(ready[0], &r, 1) == 1;
    close(ready[0]);
    gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_combo_box_get_active(GTK_COMBO_BOX(list)) + 1);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(compact), !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(compact)));
    int st = 0;
    const bool still = waitpid(slow, &st, WNOHANG) == 0;   // both changes were made inside the 9 seconds
    const bool ended = still && waitpid(slow, &st, 0) == slow && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    const std::string between = text();
    if (!began || !still) return not_run("the slow program did not begin, or had ended before both changes were made");
    SynthUi::get().finish_jobs();
    const std::string after = text();
    return verdict(ended && before == "delay 30, boxes 0, volume 77" && between == "delay 30, boxes 0, volume 33" && after == "delay 50, boxes 1, volume 33",
        "before: " + before + "; the other program saved volume 33 " + (ended ? "well" : "with a FAULT") + "; then: " + between + "; after closing: " + after);
}
// One Player's disk stands still for 3 seconds in the middle of its save: the other one's save is refused (it does not write over the
// half-written file), the first one's save works, and the refused change is in the file after the other one has closed.
std::string stalled_save(const std::string& path)
{
    std::unique_ptr<app::SettingsStore> other(new app::SettingsStore(make_settings_io(path)));   // loaded before: loading waits for the lock too
    app::RememberedSettings s = other->load().settings;
    s.speed_window_us = 123000;
    int ready[2];
    if (pipe(ready) != 0) return "no pipe";
    std::fflush(stdout);
    const pid_t slow = fork();
    if (slow < 0) return "no second program";
    if (slow == 0) {
        const synths::SettingsFileLock lock(path);
        const std::string temp = path + ".tmp";
        bool ok = false;
        { std::ifstream in(path.c_str(), std::ios::binary); std::ofstream out(temp.c_str(), std::ios::binary); out << in.rdbuf(); out.flush(); ok = in.good() && out.good(); }
        ok = ok && write(ready[1], "r", 1) == 1;
        usleep(3000000);
        _exit(ok && std::rename(temp.c_str(), path.c_str()) == 0 ? 0 : 1);
    }
    char r = 0;
    close(ready[1]);
    const bool began = read(ready[0], &r, 1) == 1;
    close(ready[0]);
    bool refused = false, ended = false;
    int st = 0;
    refused = !other->save_if_changed(s);
    ended = waitpid(slow, &st, 0) == slow && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    other.reset();   // closed: tried again
    app::SettingsStore store(make_settings_io(path));
    const long long kept = static_cast<long long>(store.load().settings.speed_window_us);
    if (!began) return "the slow program did not begin";
    if (!refused) return "a save went over the other program's half-written file";
    if (!ended) return "the slow program's own save failed";
    return kept == 123000 ? "" : "the refused change is not in the file after closing (" + std::to_string(kept) + ")";
}
// The Player's own settings file: two real programs change one option each, 150 times, as fast as they can.
int check_twosettings(const std::string& path)
{
    const int rounds = 150;
    std::remove(path.c_str());
    {
        app::SettingsStore store(make_settings_io(path));
        app::RememberedSettings s = store.load().settings;
        s.borderless = !s.borderless;
        if (!store.save_if_changed(s)) return not_run("the settings file could not be written");
    }
    int go[2];
    if (pipe(go) != 0) return not_run("no pipe");
    std::fflush(stdout);
    pid_t child[2];
    for (int i = 0; i < 2; ++i) {
        child[i] = fork();
        if (child[i] < 0) return not_run("no second program");
        if (child[i] != 0) continue;
        close(go[1]);
        app::SettingsStore store(make_settings_io(path));
        app::RememberedSettings s = store.load().settings;
        char c;
        if (read(go[0], &c, 1) != 0) _exit(250);
        int failed = 0;
        for (int n = 1; n <= rounds; ++n) {
            if (i == 0) s.speed_window_us = 100000 + n * 1000; else s.output_paced_allowance_us = n * 100;
            if (!store.save_if_changed(s)) ++failed;
        }
        _exit(failed);
    }
    close(go[0]);
    usleep(300000);
    close(go[1]);
    int failed[2] = { -1, -1 };
    for (int i = 0; i < 2; ++i) { int st = 0; if (waitpid(child[i], &st, 0) == child[i] && WIFEXITED(st)) failed[i] = WEXITSTATUS(st); }
    app::SettingsStore store(make_settings_io(path));
    const app::RememberedSettings s = store.load().settings;
    const std::string stalled = stalled_save(path);
    std::remove(path.c_str());
    if (!stalled.empty()) return verdict(false, "one Player's save stands still: " + stalled);
    return verdict(failed[0] == 0 && failed[1] == 0 && s.speed_window_us == 100000 + rounds * 1000 && s.output_paced_allowance_us == rounds * 100,
        "the last values in the file: " + std::to_string(s.speed_window_us) + " (set: 250000) and " + std::to_string(s.output_paced_allowance_us) + " (set: 15000); saves that failed: " + std::to_string(failed[0]) + " and " + std::to_string(failed[1]));
}
int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "twosettings") { const char* base = std::getenv("MIDIBN_SYNTHS_INI"); return base && *base ? check_twosettings(std::string(base) + ".player") : not_run("MIDIBN_SYNTHS_INI is not set"); }
    if (!gtk_init_check(&argc, &argv)) return not_run("no display");
    const std::string what = argc > 1 ? argv[1] : "";
    const std::set<std::string> plain = { "step", "custom", "untick", "dark", "escape", "height", "fit", "boxkeys", "helpsize", "graphfont", "limit", "tips", "badbank", "digits", "delay", "twosynth", "stallsynth", "fmtexts" }, song = { "reset", "numpad", "note", "slowbank", "sharp", "swipe", "drop", "routing", "colours", "place", "nomon", "trough", "chanclose", "chanclick", "chanselect", "chanrange", "chanhead", "chansize", "badname" };
    if (what == "sfz") return check_sfz();
    if (!plain.count(what) && !song.count(what)) return not_run("name a check: step, sfz, custom, note, dark, escape, height, sharp, swipe, routing, drop, colours, fit, place, nomon, trough, boxkeys, helpsize, badname, chanclose, chanclick, chanselect, chanrange, graphfont, chanhead or chansize");
    if (song.count(what) && (argc < 3 || !g_file_test(argv[2], G_FILE_TEST_IS_REGULAR))) return not_run("the MIDI file is missing");
    const char* ini = std::getenv("MIDIBN_SYNTHS_INI");
    if (!ini || !*ini) return not_run("MIDIBN_SYNTHS_INI is not set");
    std::remove(ini);
    if (what == "note" || what == "colours") { std::ofstream f(ini); f << "sonivox.bank_mode=1\nsonivox.bank_path=/nobank.dls\n"; }
    if (what == "badbank") {
        std::ofstream f(ini, std::ios::binary);
        f << "sonivox.recent.0=/tmp/caf\xE9 bank.dls\n";
        setenv("MIDIBN_TEST_LOAD_BANK", "/tmp/caf\xE9 bank.dls", 1);   // no such file: the page says it could not be loaded
        count_warnings();
    }
    if (what == "slowbank") {
        g_pipe = std::string(ini) + ".pipe.dls";
        std::remove(g_pipe.c_str());
        if (mkfifo(g_pipe.c_str(), 0600) != 0) return not_run("the pipe was not made");
        std::ofstream f(ini);
        f << "sonivox.bank_mode=1\nsonivox.bank_path=" << g_pipe << "\n";
    }
    if (what == "delay") { std::ofstream f(ini); f << "sonivox.delay_ms=40\n"; }
    if (what == "twosynth" || what == "stallsynth") { std::ofstream f(ini); f << "sonivox.delay_ms=30\nsonivox.volume=77\n"; }
    int result = 2;
    static MainWindow w;   // never closed here: the process ends with _exit
    Options o;
    o.no_settings = true;
    o.synth_test = true;   // a simulated sound card for the built-in synth
    if (!w.create(o)) return not_run("the window was not created");
    turn(300);
    if (song.count(what)) {
        int output = 0;
        if (what == "note" || what == "reset" || what == "colours" || what == "slowbank") {
            for (size_t i = 1; i < w.last_view_.output_items.size(); ++i) if (w.last_view_.output_items[i].find("(Sonivox)") != std::string::npos) output = static_cast<int>(i);
            if (output == 0) { not_run("the built-in synth is not in the output list"); _exit(2); }
        }
        w.controller_->select_output(output);
        w.controller_->open_file(argv[2]);
        for (int i = 0; i < 200 && !(w.controller_->has_song() && !w.controller_->loading()); ++i) turn(50);
        if (!w.controller_->has_song() || w.controller_->output_selection() != output) { not_run("the file did not open"); _exit(2); }
        w.after_action();
        if (what == "note" || what == "reset") { w.controller_->play_clicked(); w.after_action(); }
    }
    if (what == "step" || what == "custom" || what == "untick" || what == "note" || what == "dark" || what == "limit" || what == "tips" || what == "badbank" || what == "reset" || what == "digits" || what == "delay" || what == "twosynth" || what == "stallsynth") { SynthUi::get().show_page(w.window_); turn(400); }
    GtkWidget* page = SynthUi::get().page_window();
    if (what == "step") result = check_step(page);
    else if (what == "custom") result = check_custom(w.window_);
    else if (what == "untick") result = check_untick();
    else if (what == "slowbank") { result = check_slowbank(w); std::remove(g_pipe.c_str()); }
    else if (what == "note") result = check_note(page);
    else if (what == "dark") result = check_dark(page);
    else if (what == "escape") result = check_escape(w.window_);
    else if (what == "sharp") result = check_sharp(w);
    else if (what == "limit") result = check_limit(page);
    else if (what == "tips") result = check_tips(page);
    else if (what == "reset") result = check_reset(page);
    else if (what == "digits") result = check_digits(page);
    else if (what == "delay") result = check_delay(page);
    else if (what == "twosynth") result = check_twosynth(page);
    else if (what == "stallsynth") result = check_stallsynth(page);
    else if (what == "badbank") result = check_badbank(page);
    else if (what == "numpad") result = check_numpad(w);
    else if (what == "swipe") result = check_swipe(w);
    else if (what == "routing") result = check_routing(w);
    else if (what == "height") result = check_height(w);
    else if (what == "fmtexts") result = check_fmtexts(w);
    else if (what == "colours") result = check_colours(w);
    else if (what == "fit") result = check_fit(w);
    else if (what == "place" || what == "nomon") result = check_place(w, what == "place" ? 1 : 2);
    else if (what == "trough") result = check_trough(w);
    else if (what == "boxkeys") result = check_boxkeys(w);
    else if (what == "chanclose") result = check_chanclose(w);
    else if (what == "chanclick") result = check_chanclick(w);
    else if (what == "chanselect") result = check_chanselect(w);
    else if (what == "chanrange") result = check_chanrange(w);
    else if (what == "graphfont") result = check_graphfont(w);
    else if (what == "chanhead") result = check_chanhead(w);
    else if (what == "chansize") result = check_chansize(w);
    else if (what == "badname") result = check_badname(w, argv[2]);
    else if (what == "helpsize") result = check_helpsize(w);
    else result = check_drop(w, argv[2]);
    std::fflush(stdout);
    _exit(result);
}
