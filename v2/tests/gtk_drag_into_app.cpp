// drags a file with a real pointer (XTest) from a small window of its own into another program's window, as from a file manager.
//   gtk_drag_into_app FILE TITLE PICTURE.png    TITLE: how the other window's title begins. Run it on Xvfb only: it moves the pointer.
// Build: g++ gtk_drag_into_app.cpp -o gtk_drag_into_app $(pkg-config --cflags --libs gtk+-3.0) -lX11 -ldl
// Exit code: 0 the other window took the file, 1 it did not, 2 could not run.
#include <X11/Xlib.h>
#include <dlfcn.h>
#include <gdk/gdkx.h>
#include <gtk/gtk.h>

#include <cstdio>
#include <cstring>
#include <string>

static std::string g_uri;
static bool g_asked = false, g_taken = false;
static void turn(int ms) { const gint64 end = g_get_monotonic_time() + ms * 1000; while (g_get_monotonic_time() < end) { while (gtk_events_pending()) gtk_main_iteration(); g_usleep(2000); } }
static Window find_window(Display* d, Window in, const char* title)
{
    char* name = nullptr;
    if (XFetchName(d, in, &name) && name) { const bool yes = std::strncmp(name, title, std::strlen(title)) == 0; XFree(name); XWindowAttributes a; if (yes && XGetWindowAttributes(d, in, &a) && a.map_state == IsViewable) return in; }
    Window root, parent, *kids = nullptr, found = 0;
    unsigned n = 0;
    if (XQueryTree(d, in, &root, &parent, &kids, &n)) for (unsigned i = 0; i < n && !found; ++i) found = find_window(d, kids[i], title);
    if (kids) XFree(kids);
    return found;
}
int main(int argc, char** argv)
{
    if (argc != 4) { std::puts("NOT RUN: FILE TITLE PICTURE"); return 2; }
    if (!g_file_test(argv[1], G_FILE_TEST_IS_REGULAR)) { std::puts("NOT RUN: the file is missing"); return 2; }
    if (!gtk_init_check(&argc, &argv)) { std::puts("NOT RUN: no display"); return 2; }
    void* l = dlopen("libXtst.so.6", RTLD_NOW);
    auto button = l ? reinterpret_cast<int (*)(Display*, unsigned, Bool, unsigned long)>(dlsym(l, "XTestFakeButtonEvent")) : nullptr;
    auto motion = l ? reinterpret_cast<int (*)(Display*, int, int, int, unsigned long)>(dlsym(l, "XTestFakeMotionEvent")) : nullptr;
    if (!button || !motion) { std::puts("NOT RUN: no XTest"); return 2; }
    Display* d = gdk_x11_get_default_xdisplay();
    Window other = 0;
    gdk_x11_display_error_trap_push(gdk_display_get_default());   // a window may close while it is asked for its name
    for (int i = 0; i < 100 && !other; ++i) { other = find_window(d, DefaultRootWindow(d), argv[2]); if (!other) turn(100); }
    gdk_x11_display_error_trap_pop_ignored(gdk_display_get_default());
    if (!other) { std::puts("NOT RUN: no window with that title"); return 2; }
    turn(1500);
    XWindowAttributes a;
    int ox = 0, oy = 0;
    Window child;
    XGetWindowAttributes(d, other, &a);
    XTranslateCoordinates(d, other, DefaultRootWindow(d), 0, 0, &ox, &oy, &child);
    gchar* full = g_canonicalize_filename(argv[1], nullptr);
    gchar* u = g_filename_to_uri(full, nullptr, nullptr);
    g_uri = u;
    static const GtkTargetEntry t[] = { { const_cast<char*>("text/uri-list"), 0, 0 } };
    GtkWidget* win = gtk_window_new(GTK_WINDOW_POPUP);
    GtkWidget* box = gtk_event_box_new();
    gtk_container_add(GTK_CONTAINER(win), box);
    gtk_window_resize(GTK_WINDOW(win), 60, 40);
    gtk_drag_source_set(box, GDK_BUTTON1_MASK, t, 1, GDK_ACTION_COPY);
    g_signal_connect(box, "drag-data-get", G_CALLBACK(+[](GtkWidget*, GdkDragContext*, GtkSelectionData* s, guint, guint, gpointer) {
        gchar* uris[2] = {};
        uris[0] = const_cast<gchar*>(g_uri.c_str());
        gtk_selection_data_set_uris(s, uris);
        g_asked = true;
    }), nullptr);
    g_signal_connect(box, "drag-end", G_CALLBACK(+[](GtkWidget*, GdkDragContext* c, gpointer) { g_taken = gdk_drag_context_get_selected_action(c) == GDK_ACTION_COPY && gdk_drag_drop_succeeded(c); }), nullptr);
    gtk_widget_show_all(win);
    GdkWindow* root = gdk_get_default_root_window();
    const int sx = gdk_window_get_width(root) - 40, sy = gdk_window_get_height(root) - 30, x = ox + a.width / 2, y = oy + a.height / 2;
    gtk_window_move(GTK_WINDOW(win), sx - 30, sy - 20);
    turn(400);
    auto at = [&](int px, int py) { motion(d, -1, px, py, 0); XFlush(d); turn(40); };
    at(sx, sy); button(d, 1, True, 0); XFlush(d); turn(60);
    at(sx - 12, sy - 12); at(sx - 20, sy - 20); turn(100);
    for (int i = 1; i <= 6; ++i) at(sx + (x - sx) * i / 6, sy + (y - sy) * i / 6);
    turn(200); at(x + 1, y); turn(200);
    button(d, 1, False, 0); XFlush(d);
    turn(2500);
    at(sx, 1); turn(300);
    if (GdkPixbuf* p = gdk_pixbuf_get_from_window(root, 0, 0, gdk_window_get_width(root), gdk_window_get_height(root))) gdk_pixbuf_save(p, argv[3], "png", nullptr, nullptr);
    std::printf("%s: asked for the file %d, taken %d\n", g_asked && g_taken ? "PASS" : "FAIL", g_asked, g_taken);
    return g_asked && g_taken ? 0 : 1;
}
