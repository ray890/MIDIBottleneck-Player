// checks of faults found by reading the GTK player's windows. Linked with the player's own window objects (all but main.o);
// run under Xvfb with output None: no MIDI port and no sound device is opened.
//   gtk_review_check scale            the Application scale changes the size of the text (run it with a decimal-comma locale too)
//   gtk_review_check speed FILE       opening the Effective speed menu does not change the measurement window
//   gtk_review_check pressure FILE    the text beside the queue bar is on the screen and follows the queue while playing
//   gtk_review_check rows FILE        the queue row and the loading row are on the screen with what they hold
//   gtk_review_check width            hiding and showing Statistics keeps the window's width (GTK_CSD=1: borders drawn by GTK, as on Wayland;
//                                     REVGTK_COMPOSITE=1 too: with shadows, as every Wayland desktop shows them)
// Exit code: 0 pass, 1 fail, 2 could not run.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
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
#include <gtk/gtk.h>
#define private public   // the checks press what a user presses, through the window's own functions
#include "main_window.h"
#undef private
#include "midibn/format/display_format.h"
#include <gdk/gdkx.h>   // last: X11 defines None and Success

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

// What the label beside the queue bar shows ("x / y events - z%"), with "(hidden)" when it is not on the screen.
std::string pressure_shown(GtkWidget* w)
{
    if (GTK_IS_LABEL(w) && std::strstr(gtk_label_get_text(GTK_LABEL(w)), " \xE2\x80\x94 ") && std::strchr(gtk_label_get_text(GTK_LABEL(w)), '%'))
        return std::string(gtk_label_get_text(GTK_LABEL(w))) + (gtk_widget_get_mapped(w) ? "" : " (hidden)");
    if (!GTK_IS_CONTAINER(w)) return std::string();
    std::string found;
    GList* l = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList* i = l; i && found.empty(); i = i->next) found = pressure_shown(GTK_WIDGET(i->data));
    g_list_free(l);
    return found;
}

bool shows(GtkWidget* w, const std::string& text)
{
    if (GTK_IS_LABEL(w) && gtk_widget_get_mapped(w) && text == gtk_label_get_text(GTK_LABEL(w))) return true;
    if (!GTK_IS_CONTAINER(w)) return false;
    bool found = false;
    GList* l = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList* i = l; i && !found; i = i->next) found = shows(GTK_WIDGET(i->data), text);
    g_list_free(l);
    return found;
}

GtkWidget* find_type(GtkWidget* w, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type)) return w;
    if (!GTK_IS_CONTAINER(w)) return nullptr;
    GtkWidget* found = nullptr;
    GList* l = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList* i = l; i && !found; i = i->next) found = find_type(GTK_WIDGET(i->data), type);
    g_list_free(l);
    return found;
}
void save_picture(GtkWidget* w, const char* name)
{
    const char* dir = std::getenv("REVGTK_PICTURES");
    if (!dir) return;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
    cairo_t* cr = cairo_create(s);
    gtk_widget_draw(w, cr);
    cairo_destroy(cr);
    cairo_surface_write_to_png(s, (std::string(dir) + "/" + name + ".png").c_str());
    cairo_surface_destroy(s);
}

int check_scale()
{
    GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget* label = gtk_label_new("Tempo:");
    gtk_container_add(GTK_CONTAINER(window), label);
    gtk_widget_show_all(window);
    int height[2];
    const int percents[2] = { 100, 200 };
    for (int i = 0; i < 2; ++i) {
        ScaleStyle::instance().set_percent(percents[i]);
        turn(100);
        PangoLayout* layout = gtk_widget_create_pango_layout(label, "Tempo:");
        pango_layout_get_pixel_size(layout, nullptr, &height[i]);
        g_object_unref(layout);
    }
    char half[8];
    std::snprintf(half, sizeof half, "%.1f", 1.5);
    return verdict(height[1] > height[0] * 3 / 2, std::string("numbers are written ") + half + "; a line of text is " + std::to_string(height[0]) + " px at 100 % and " + std::to_string(height[1]) + " px at 200 %");
}
}   // namespace

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) return not_run("no display");
    const std::string what = argc > 1 ? argv[1] : "";
    if (what == "scale") return check_scale();
    if (what != "speed" && what != "pressure" && what != "width" && what != "rows") return not_run("name a check: scale, speed, pressure, rows or width");
    if (what != "width" && (argc < 3 || !g_file_test(argv[2], G_FILE_TEST_IS_REGULAR))) return not_run("the MIDI file is missing");
    int result = 2;
    const bool shadows = std::getenv("REVGTK_COMPOSITE") != nullptr;
    if (shadows) {   // GTK draws shadows only where a compositor says it is there: a window that owns the compositor's name is enough
        GtkWidget* owner = gtk_invisible_new();
        gtk_widget_show(owner);
        gtk_selection_owner_set(owner, gdk_atom_intern("_NET_WM_CM_S0", FALSE), GDK_CURRENT_TIME);
        // ... and where the window manager says it knows the shadows' size
        const gulong id = GDK_WINDOW_XID(gtk_widget_get_window(owner));
        GdkAtom known[2] = { gdk_atom_intern("_GTK_FRAME_EXTENTS", FALSE), gdk_atom_intern("_NET_SUPPORTING_WM_CHECK", FALSE) };
        GdkWindow* root = gdk_screen_get_root_window(gdk_screen_get_default());
        for (GdkWindow* where : { root, gtk_widget_get_window(owner) })
            gdk_property_change(where, known[1], gdk_atom_intern("WINDOW", FALSE), 32, GDK_PROP_MODE_REPLACE, reinterpret_cast<const guchar*>(&id), 1);
        gdk_property_change(root, gdk_atom_intern("_NET_SUPPORTED", FALSE), gdk_atom_intern("ATOM", FALSE), 32, GDK_PROP_MODE_REPLACE, reinterpret_cast<const guchar*>(known), 2);
        turn(300);
        if (!gdk_screen_is_composited(gdk_screen_get_default())) return not_run("the display does not count as composited");
    }
    static MainWindow w;   // never closed here: the process ends with _exit
    Options o;
    o.no_settings = true;
    if (!w.create(o)) return not_run("the window was not created");
    turn(300);
    if (what == "width") {
        int before = 0, after = 0, h = 0;
        gtk_window_get_size(GTK_WINDOW(w.window_), &before, &h);
        if (shadows && gtk_widget_get_allocated_width(w.window_) == before) { not_run("GTK draws no shadows here"); _exit(2); }
        for (int i = 0; i < 4; ++i) { w.set_section_visible(false, i % 2 == 1); turn(200); }
        gtk_window_get_size(GTK_WINDOW(w.window_), &after, &h);
        result = verdict(before == after, "window width " + std::to_string(before) + " px, after hiding and showing Statistics twice " + std::to_string(after) + " px (with borders " + std::to_string(gtk_widget_get_allocated_width(w.window_)) + ")");
    } else {
        w.controller_->select_output(0);
        w.controller_->open_file(argv[2]);
        bool loading_seen = false, loading_shown = false;
        if (what == "rows") {
            w.after_action();
            loading_seen = w.last_view_.loading;
            GtkWidget* bar = find_type(w.window_, GTK_TYPE_PROGRESS_BAR);
            loading_shown = bar && gtk_widget_is_visible(bar);
        }
        for (int i = 0; i < 200 && !(w.controller_->has_song() && !w.controller_->loading()); ++i) turn(50);
        if (!w.controller_->has_song() || w.controller_->output_selection() != 0) result = not_run("the file did not open on output None");
        else if (what == "speed") {
            w.controller_->set_effective_speed_window(500000);
            w.show_speed_menu(nullptr);
            turn(200);
            const int64_t now = w.controller_->effective_speed_window();
            result = verdict(now == 500000, "measurement window 500000 us, after only opening its menu " + std::to_string(now) + " us");
        } else {
            w.controller_->set_queue_limit_checked(true);
            w.controller_->select_rate_choice(app::RateModelChoice::ProcessingTime);
            w.controller_->set_processing_value(20000);
            w.after_action();
            w.controller_->play_clicked();
            w.after_action();
            if (what == "rows") {
                turn(400);
                save_picture(w.window_, "queue-row");
                const std::string text = pressure_shown(w.window_);
                const bool queue_shown = !text.empty() && text.find("(hidden)") == std::string::npos;
                if (!loading_seen || !w.last_view_.statistics.queue_limited) result = not_run("the file was not loading, or no queue limit is in force");
                else result = verdict(loading_shown && queue_shown, std::string("while a file loads its bars are ") + (loading_shown ? "shown" : "not shown") + "; with a queue limit the queue's text is " + (queue_shown ? "shown: " : "not shown: ") + text);
                std::fflush(stdout);
                _exit(result);
            }
            int looked = 0, wrong = 0;
            std::string example, last_shown, last_want;
            for (int i = 0; i < 40; ++i) {
                turn(50);
                const app::StatisticsText& s = w.last_view_.statistics;
                if (!s.queue_limited || s.occupied <= 0) continue;
                ++looked;
                const std::string want = format::format_queue_pressure_text(s.virtual_queue, s.age_pressure, s.occupied, s.limit, false);
                const std::string now = pressure_shown(w.window_);
                // wrong: hidden, or standing still while the figures moved (on a slow PC the figures change at every second update only, so one that moved but lags is not wrong)
                if (!shows(w.window_, want) && (now.find("(hidden)") != std::string::npos || (now == last_shown && want != last_want))) { ++wrong; example = want + "; shown: " + now; }
                last_shown = now;
                last_want = want;
            }
            if (looked < 5) result = not_run("the queue never filled (" + std::to_string(looked) + " looks)");
            else result = verdict(wrong == 0, std::to_string(looked) + " looks while playing, the text was hidden or stood still in " + std::to_string(wrong) + (wrong ? " (wanted: " + example + ")" : ""));
        }
    }
    std::fflush(stdout);
    _exit(result);
}
