// checks of the GTK player's main window against the Windows one. Linked with the player's own window objects (all but main.o);
// run under Xvfb with output None: no MIDI port and no sound device is opened.
//   gtk_review3_check mouse FILE     a mouse press and release on the timeline moves the song there (the known good case)
//   gtk_review3_check touch FILE     a finger on the timeline does the same
//   gtk_review3_check grab FILE      a message that comes up while the timeline is dragged does not leave its marker standing still
//   gtk_review3_check chooser FILE   Open MIDI lists names like "Song.Mid"
//   gtk_review3_check words          Reset statistics is explained, and the output list's text names the built-in synths
// Exit code: 0 pass, 1 fail, 2 could not run.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include <gtk/gtk.h>
#define private public   // the checks press what a user presses, through the window's own functions
#include "main_window.h"
#undef private
#include "gtk_util.h"

using namespace midibn;
using namespace midibn::gtkui;

namespace {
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
GtkWidget* named(GtkWidget* root, const char* name)   // by accessible name
{
    GtkWidget* r = nullptr;
    walk(root, [&](GtkWidget* w) { const gchar* n = atk_object_get_name(gtk_widget_get_accessible(w)); if (!r && n && std::strcmp(n, name) == 0) r = w; });
    return r;
}
GtkWidget* button(GtkWidget* root, const char* label)
{
    GtkWidget* r = nullptr;
    walk(root, [&](GtkWidget* w) { if (!r && GTK_IS_BUTTON(w)) { const gchar* t = gtk_button_get_label(GTK_BUTTON(w)); if (t && std::strcmp(t, label) == 0) r = w; } });
    return r;
}
std::string tip(GtkWidget* w) { gchar* t = w ? gtk_widget_get_tooltip_text(w) : nullptr; const std::string s = t ? t : ""; g_free(t); return s; }

// The window that takes the slider's mouse and touch events (GtkRange keeps an input-only one of its own).
GdkWindow* input_window(GtkWidget* line)
{
    GdkWindow* found = nullptr;
    GList* l = gdk_window_get_children(gtk_widget_get_window(line));
    for (GList* i = l; i; i = i->next) { gpointer owner = nullptr; gdk_window_get_user_data(GDK_WINDOW(i->data), &owner); if (owner == line) found = GDK_WINDOW(i->data); }
    g_list_free(l);
    return found;
}
void send(GtkWidget* line, GdkEventType type, double part)   // at `part` of the slider's length, through GTK's own way of handing out events
{
    GdkWindow* win = input_window(line);
    GdkEvent* e = gdk_event_new(type);
    e->any.window = GDK_WINDOW(g_object_ref(win));
    e->any.send_event = TRUE;
    const double x = gdk_window_get_width(win) * part, y = gdk_window_get_height(win) / 2.0;
    int ox = 0, oy = 0;
    gdk_window_get_origin(win, &ox, &oy);
    if (type == GDK_TOUCH_BEGIN || type == GDK_TOUCH_END) {
        e->touch.time = static_cast<guint32>(g_get_monotonic_time() / 1000);
        e->touch.x = x; e->touch.y = y; e->touch.x_root = ox + x; e->touch.y_root = oy + y;
        e->touch.sequence = reinterpret_cast<GdkEventSequence*>(static_cast<gsize>(7));
        e->touch.emulating_pointer = TRUE;
    }
    else {
        e->button.time = static_cast<guint32>(g_get_monotonic_time() / 1000);
        e->button.x = x; e->button.y = y; e->button.x_root = ox + x; e->button.y_root = oy + y;
        e->button.button = 1;
        if (type == GDK_BUTTON_RELEASE) e->button.state = GDK_BUTTON1_MASK;
    }
    gdk_event_set_device(e, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_window_get_display(win))));
    gtk_main_do_event(e);
    gdk_event_free(e);
}
std::string seconds(int64_t us) { char b[32]; std::snprintf(b, sizeof b, "%.3f s", us / 1e6); return b; }

int check_press(MainWindow& w, GtkWidget* line, bool finger)
{
    if (!input_window(line)) return not_run("the slider has no input window");
    const bool takes_touch = (gdk_window_get_events(input_window(line)) & GDK_TOUCH_MASK) != 0;
    if (finger && !takes_touch) return not_run("the slider does not take touch events: X turns them into mouse events (the mouse case covers it)");
    const int64_t length = w.controller_->view().duration_us, before = w.controller_->view().position_us;
    send(line, finger ? GDK_TOUCH_BEGIN : GDK_BUTTON_PRESS, 0.75);
    turn(60);
    send(line, finger ? GDK_TOUCH_END : GDK_BUTTON_RELEASE, 0.75);
    turn(400);
    w.after_action();
    const int64_t after = w.controller_->view().position_us;
    return verdict(before == 0 && after > length * 6 / 10 && after < length * 9 / 10,
        std::string(finger ? "a finger" : "the mouse") + " at three quarters of the timeline: the song went from " + seconds(before) + " to " + seconds(after) + " of " + seconds(length));
}

int check_grab(MainWindow& w, GtkWidget* line)
{
    send(line, GDK_BUTTON_PRESS, 0.5);
    turn(60);
    if (!w.controller_->view().seek_enabled) return not_run("the timeline cannot be used");
    GtkWidget* dialog = gtk_message_dialog_new(GTK_WINDOW(w.window_), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "a message");
    g_timeout_add(300, +[](gpointer d) -> gboolean { gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_OK); return G_SOURCE_REMOVE; }, dialog);
    w.run_dialog(dialog);   // the button is let go over the message: the timeline hears nothing of it
    gtk_widget_destroy(dialog);
    turn(100);
    const int64_t target = w.controller_->view().duration_us / 4;
    w.controller_->seek_to(target);
    w.after_action();
    const double shown = gtk_range_get_value(GTK_RANGE(line));
    return verdict(std::fabs(shown - target) < 200000, "after the message the song is at " + seconds(w.controller_->view().position_us) + " and the marker at " + seconds(static_cast<int64_t>(shown)));
}

std::string g_chooser_problem;
bool g_chooser_seen = false;
int check_chooser(MainWindow& w)
{
    g_timeout_add(1500, +[](gpointer) -> gboolean {
        GtkWidget* d = tracked_modal_dialog();
        if (!d || !GTK_IS_FILE_CHOOSER(d)) return G_SOURCE_CONTINUE;
        g_chooser_seen = true;
        GtkFileFilter* f = gtk_file_chooser_get_filter(GTK_FILE_CHOOSER(d));
        for (const char* name : { "a.mid", "A.MID", "Song.Mid", "Song.Midi", "x.Kar", "x.Rmi", "x.Zip" }) {
            GtkFileFilterInfo i = {};
            i.contains = static_cast<GtkFileFilterFlags>(GTK_FILE_FILTER_DISPLAY_NAME | GTK_FILE_FILTER_FILENAME);
            i.display_name = name; i.filename = name;
            if (!f || !gtk_file_filter_filter(f, &i)) g_chooser_problem += std::string(name) + " is not listed; ";
        }
        GtkFileFilterInfo t = {};
        t.contains = static_cast<GtkFileFilterFlags>(GTK_FILE_FILTER_DISPLAY_NAME | GTK_FILE_FILTER_FILENAME);
        t.display_name = t.filename = "notes.txt";
        if (f && gtk_file_filter_filter(f, &t)) g_chooser_problem += "notes.txt is listed; ";
        gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
        return G_SOURCE_REMOVE;
    }, nullptr);
    w.choose_file();
    if (!g_chooser_seen) return not_run("no file window came up");
    return verdict(g_chooser_problem.empty(), g_chooser_problem.empty() ? "every spelling of the endings is listed" : g_chooser_problem);
}

int check_words(MainWindow& w)
{
    GtkWidget* output = named(w.window_, "MIDI output");
    GtkWidget* reset = button(w.window_, "Reset statistics");
    if (!output || !reset) return not_run("the output list or the Reset statistics button was not found");
    bool built_in = false;
    for (const std::string& s : w.last_view_.output_items) if (s.find("Built-in synth") != std::string::npos) built_in = true;
    if (!built_in) return not_run("no built-in synth is in the output list");
    const bool a = !tip(reset).empty(), b = tip(output).find("uilt-in synth") != std::string::npos;
    return verdict(a && b, std::string("Reset statistics ") + (a ? "is explained" : "has no explanation") + "; the output list's text " + (b ? "names" : "does not name") + " the built-in synths");
}
}   // namespace

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) return not_run("no display");
    const std::string what = argc > 1 ? argv[1] : "";
    const std::set<std::string> song = { "mouse", "touch", "grab", "chooser" };
    if (what != "words" && !song.count(what)) return not_run("name a check: mouse, touch, grab, chooser or words");
    if (song.count(what) && (argc < 3 || !g_file_test(argv[2], G_FILE_TEST_IS_REGULAR))) return not_run("the MIDI file is missing");
    static MainWindow w;   // never closed here: the process ends with _exit
    Options o;
    o.no_settings = true;
    o.synth_test = true;   // a simulated sound card for the built-in synth
    if (!w.create(o)) return not_run("the window was not created");
    turn(300);
    int result = 2;
    if (song.count(what)) {
        w.controller_->select_output(0);
        w.controller_->open_file(argv[2]);
        for (int i = 0; i < 200 && !(w.controller_->has_song() && !w.controller_->loading()); ++i) turn(50);
        if (!w.controller_->has_song() || w.controller_->output_selection() != 0) { not_run("the file did not open"); _exit(2); }
        w.after_action();
        turn(100);
        GtkWidget* line = named(w.window_, "Playback position");
        if (!line) { not_run("the timeline was not found"); _exit(2); }
        if (what == "mouse" || what == "touch") result = check_press(w, line, what == "touch");
        else if (what == "grab") result = check_grab(w, line);
        else result = check_chooser(w);
    }
    else result = check_words(w);
    std::fflush(stdout);
    _exit(result);
}
