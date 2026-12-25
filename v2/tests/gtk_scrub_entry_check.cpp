// the Linux main window's scrub-or-type number box (frontends/gtk/scrub_entry.h), driven with made-up pointer events
// on a real GtkEntry under Xvfb. A double-click (which opens the list of common values; its menu then takes the button release)
// must not leave the box ready to drag, and moving the pointer with no button held must never change the value. A plain press
// and drag still changes it. Exit code 0 when every check passes (also 0, "skipped", when there is no display).
#include "scrub_entry.h"

#include <cstdio>
#include <string>

using namespace midibn;

namespace {

int g_checks = 0, g_failures = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

GdkDevice* pointer()
{
    return gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default()));
}

void send(GtkWidget* w, GdkEvent* e, const char* signal)
{
    gdk_event_set_device(e, pointer());
    gboolean handled = FALSE;
    g_signal_emit_by_name(w, signal, e, &handled);
    gdk_event_free(e);
}

void press(GtkWidget* w, GdkEventType type, double x)
{
    GdkEvent* e = gdk_event_new(type);
    e->button.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(w)));
    e->button.send_event = TRUE;
    e->button.time = GDK_CURRENT_TIME;
    e->button.button = 1;
    e->button.x = e->button.x_root = x;
    e->button.y = e->button.y_root = 5;
    send(w, e, "button-press-event");
}

void release(GtkWidget* w, double x)
{
    GdkEvent* e = gdk_event_new(GDK_BUTTON_RELEASE);
    e->button.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(w)));
    e->button.send_event = TRUE;
    e->button.button = 1;
    e->button.state = GDK_BUTTON1_MASK;
    e->button.x = e->button.x_root = x;
    e->button.y = e->button.y_root = 5;
    send(w, e, "button-release-event");
}

void motion(GtkWidget* w, double x, guint state)
{
    GdkEvent* e = gdk_event_new(GDK_MOTION_NOTIFY);
    e->motion.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(w)));
    e->motion.send_event = TRUE;
    e->motion.state = state;
    e->motion.x = e->motion.x_root = x;
    e->motion.y = e->motion.y_root = 5;
    send(w, e, "motion-notify-event");
}

}   // namespace

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) { std::printf("gtk scrub entry: skipped (no display)\n"); return 0; }

    GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtkui::ScrubEntry se;
    se.init(8);
    gtk_container_add(GTK_CONTAINER(window), se.entry);
    gtk_widget_show_all(window);
    gtk_widget_realize(se.entry);

    int commits = 0;
    se.commit = [&](int64_t v) { ++commits; se.view.value = v; };
    app::NumericFieldView view;
    view.value = 100;
    view.minimum = 0;
    view.maximum = 1000;
    view.increment = 1;
    view.coarse_units = 1;
    view.coarse_pixels = 1;
    view.fine_units = 1;
    view.fine_pixels = 1;
    view.visible = true;
    view.enabled = true;
    se.apply(view);
    check(gtk_widget_get_window(se.entry) != nullptr, "the box has a window to receive events");

    // 1. a double-click whose release went to the list's menu: the box is not left armed
    press(se.entry, GDK_BUTTON_PRESS, 100);
    press(se.entry, GDK_2BUTTON_PRESS, 100);
    check(!se.armed && !se.scrubbing, "a double-click leaves the box not ready to drag");
    motion(se.entry, 160, 0);
    check(commits == 0 && se.view.value == 100, "moving the pointer afterwards with no button changes nothing");
    motion(se.entry, 220, GDK_BUTTON1_MASK);
    check(commits == 0 && se.view.value == 100, "even a motion reported with the button down does not drag without a new press");

    // 2. a single press whose release was lost: a motion with the button up disarms instead of dragging
    press(se.entry, GDK_BUTTON_PRESS, 100);
    check(se.armed, "a single press arms the box");
    motion(se.entry, 160, 0);
    check(commits == 0 && se.view.value == 100 && !se.armed, "a motion with the button up does not drag and disarms the box");
    motion(se.entry, 200, GDK_BUTTON1_MASK);
    check(commits == 0 && se.view.value == 100, "and stays disarmed until the next press");

    // 3. a normal press and drag still changes the value, the release ends it
    press(se.entry, GDK_BUTTON_PRESS, 100);
    motion(se.entry, 150, GDK_BUTTON1_MASK);
    check(commits >= 1 && se.view.value == 150, "a press and drag to the right changes the value: " + std::to_string(se.view.value));
    release(se.entry, 150);
    check(!se.armed && !se.scrubbing, "the release ends the drag");
    const int before = commits;
    motion(se.entry, 300, 0);
    check(commits == before && se.view.value == 150, "after the release, moving the pointer changes nothing");

    // 4. a box with a list of common values shows a drop-down arrow only while it is in typing mode (has focus)
    auto focus_event = [&](GtkWidget* w, bool in) {
        GdkEvent* e = gdk_event_new(GDK_FOCUS_CHANGE);
        e->focus_change.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(w)));
        e->focus_change.send_event = TRUE;
        e->focus_change.in = in ? 1 : 0;
        gboolean handled = FALSE;
        g_signal_emit_by_name(w, in ? "focus-in-event" : "focus-out-event", e, &handled);
        gdk_event_free(e);
    };
    auto arrow = [](GtkWidget* w) {
        const char* n = gtk_entry_get_icon_name(GTK_ENTRY(w), GTK_ENTRY_ICON_SECONDARY);
        return std::string(n ? n : "");
    };
    gtkui::ScrubEntry plain;   // no list
    plain.init(8);
    GtkWidget* window2 = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_container_add(GTK_CONTAINER(window2), plain.entry);
    gtk_widget_show_all(window2);
    gtk_widget_realize(plain.entry);
    focus_event(plain.entry, true);
    check(arrow(plain.entry).empty(), "a box without a list of common values never shows the arrow");
    focus_event(plain.entry, false);
    gtkui::attach_common_values(se.entry, [] { return gtkui::CommonList(); }, [](const app::CommonEntry&) {});
    check(arrow(se.entry).empty(), "a box with a list shows no arrow before it is in typing mode");
    focus_event(se.entry, true);
    check(arrow(se.entry) == "pan-down-symbolic", "typing mode shows the drop-down arrow: " + arrow(se.entry));
    focus_event(se.entry, false);
    check(arrow(se.entry).empty(), "the arrow goes away when typing ends");

    gtk_widget_destroy(window2);
    gtk_widget_destroy(window);
    std::printf("gtk scrub entry: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
