// corners of the Linux windows that no other check looks at. Uses the helpers of gtk_review2_check.cpp. Files are dropped by a real
// drag: the pointer of the test's own X server (Xvfb) moves and presses. Pictures of the whole screen go to REVGTK_PICTURES.
//   gtk_review4_check drops FILE      a file dropped on the main window, on a number box, on the synth and FM windows, and while a file box is open
//   gtk_review4_check custom FILE     Analysis: words or 0 typed as the custom resolution are refused in words; 2.5 is taken
//   gtk_review4_check divider FILE    Analysis: a moved divider keeps its place in proportion at another Application scale and back
//   gtk_review4_check small FILE      Analysis on this screen and scale: every control, the graph and the report can be reached; the same at 150 % and back while open
//   gtk_review4_check typing FILE     Channels: what is being typed stays, and moves with its row, when a row above grows
//   gtk_review4_check details FILE    the synth window with "Show details" while a song plays: nothing cut
//   gtk_review4_check look FILE       pictures: Analysis, FM window with its meter, synth window, Presets menu, Import and Export boxes (REVGTK_SCALE)
// Exit code: 0 pass, 1 fail, 2 could not run.
#define main review2_main
#include "gtk_review2_check.cpp"
#undef main
#include "midibn/app/channel_presets.h"
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <gdk/gdkx.h>

namespace {
int (*g_button)(Display*, unsigned, Bool, unsigned long) = nullptr;
int (*g_motion)(Display*, int, int, int, unsigned long) = nullptr;
int (*g_key)(Display*, unsigned, Bool, unsigned long) = nullptr;
GtkWidget* g_source = nullptr;
std::string g_uri;
std::vector<std::string> g_wrong;
int g_seen = 0;
Display* dpy() { return gdk_x11_get_default_xdisplay(); }
void expect(bool ok, const std::string& what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); ++g_seen; if (!ok) g_wrong.push_back(what); }
void shot(const std::string& name)
{
    const char* dir = std::getenv("REVGTK_PICTURES");
    GdkWindow* root = gdk_get_default_root_window();
    GdkPixbuf* p = dir ? gdk_pixbuf_get_from_window(root, 0, 0, gdk_window_get_width(root), gdk_window_get_height(root)) : nullptr;
    if (p) { gdk_pixbuf_save(p, (std::string(dir) + "/" + name + ".png").c_str(), "png", nullptr, nullptr); g_object_unref(p); }
}
void at(int x, int y) { g_motion(dpy(), -1, x, y, 0); XFlush(dpy()); turn(30); }
void press(bool down) { g_button(dpy(), 1, down, 0); XFlush(dpy()); turn(40); }
void key(KeySym k) { const unsigned c = XKeysymToKeycode(dpy(), k); g_key(dpy(), c, True, 0); g_key(dpy(), c, False, 0); XFlush(dpy()); turn(120); }
bool pointer_ready()
{
    void* l = dlopen("libXtst.so.6", RTLD_NOW);
    if (!l) return false;
    g_button = reinterpret_cast<decltype(g_button)>(dlsym(l, "XTestFakeButtonEvent"));
    g_motion = reinterpret_cast<decltype(g_motion)>(dlsym(l, "XTestFakeMotionEvent"));
    g_key = reinterpret_cast<decltype(g_key)>(dlsym(l, "XTestFakeKeyEvent"));
    return g_button && g_motion && g_key;
}
void place(GtkWidget* win, int x, int y) { gtk_window_move(GTK_WINDOW(win), x, y); gdk_window_raise(gtk_widget_get_window(win)); gdk_window_focus(gtk_widget_get_window(win), 0); turn(250); }
void middle(GtkWidget* w, int& x, int& y)
{
    GtkWidget* top = gtk_widget_get_toplevel(w);
    int ox = 0, oy = 0, dx = 0, dy = 0;
    gdk_window_get_origin(gtk_widget_get_window(top), &ox, &oy);
    gtk_widget_translate_coordinates(w, top, 0, 0, &dx, &dy);
    x = ox + dx + gtk_widget_get_allocated_width(w) / 2;
    y = oy + dy + gtk_widget_get_allocated_height(w) / 2;
}
void drag_file(const std::string& file, GtkWidget* onto)   // a real drag of `file` from a small window of the test (a group of its own: no question blocks it)
{
    if (!g_source) {
        static const GtkTargetEntry t[] = { { const_cast<char*>("text/uri-list"), 0, 0 } };
        g_source = gtk_window_new(GTK_WINDOW_POPUP);
        GtkWidget* box = gtk_event_box_new();
        gtk_container_add(GTK_CONTAINER(g_source), box);
        gtk_window_group_add_window(gtk_window_group_new(), GTK_WINDOW(g_source));
        gtk_window_resize(GTK_WINDOW(g_source), 60, 40);
        gtk_drag_source_set(box, GDK_BUTTON1_MASK, t, 1, GDK_ACTION_COPY);
        g_signal_connect(box, "drag-data-get", G_CALLBACK(+[](GtkWidget*, GdkDragContext*, GtkSelectionData* d, guint, guint, gpointer) {
            gchar* uris[2] = {};   // (no comma in braces: G_CALLBACK is a macro)
            uris[0] = const_cast<gchar*>(g_uri.c_str());
            gtk_selection_data_set_uris(d, uris);
        }), nullptr);
        gtk_widget_show_all(g_source);
        GdkWindow* root = gdk_get_default_root_window();
        gtk_window_move(GTK_WINDOW(g_source), gdk_window_get_width(root) - 70, gdk_window_get_height(root) - 50);
    }
    gdk_window_raise(gtk_widget_get_window(g_source));
    turn(150);
    gchar* u = g_filename_to_uri(file.c_str(), nullptr, nullptr);
    g_uri = u;
    g_free(u);
    int sx = 0, sy = 0, x = 0, y = 0;
    middle(g_source, sx, sy);
    middle(onto, x, y);
    at(sx, sy); press(true); at(sx - 12, sy - 12); at(sx - 40, sy - 40); turn(100);
    for (int i = 1; i <= 6; ++i) at(sx + (x - sx) * i / 6, sy + (y - sy) * i / 6);
    turn(150); at(x + 1, y); turn(100);
    press(false);
    turn(900);
}
std::string words(GtkWidget* page, const char* part) { return label_with(page, part); }
std::string shown_song(MainWindow& w) { const gchar* t = gtk_window_get_title(GTK_WINDOW(w.window_)); std::string s = t ? t : ""; walk(w.window_, [&](GtkWidget* x) { if (GTK_IS_LABEL(x)) s += std::string("|") + gtk_label_get_text(GTK_LABEL(x)); if (GTK_IS_ENTRY(x)) s += std::string("|") + gtk_entry_get_text(GTK_ENTRY(x)); }); return s; }
bool names(MainWindow& w, const char* part) { return shown_song(w).find(part) != std::string::npos; }
GtkWidget* dialog_now() { GtkWidget* d = tracked_modal_dialog(); return d && gtk_widget_get_visible(d) ? d : nullptr; }
// Runs `open` (which waits in a box) and `inside` while its box is there; then the box is cancelled.
bool with_box(const std::function<void()>& open, const std::function<void(GtkWidget*)>& inside, int wait = 500)
{
    static const std::function<void(GtkWidget*)>* act;
    static bool ran;
    act = &inside;
    ran = false;
    g_timeout_add(static_cast<guint>(wait), +[](gpointer) -> gboolean {
        GtkWidget* d = dialog_now();
        if (!d) return G_SOURCE_REMOVE;
        ran = true;
        (*act)(d);
        if (dialog_now() == d) gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
        return G_SOURCE_REMOVE;
    }, nullptr);
    open();
    turn(wait + 200);
    return ran;
}
void write_file(const std::string& path, const std::string& bytes) { std::ofstream(path, std::ios::binary) << bytes; }
std::string copy_song(const char* file, const std::string& to) { std::ifstream in(file, std::ios::binary); std::ofstream out(to, std::ios::binary); out << in.rdbuf(); return to; }

int done(const std::string& what)
{
    std::string s;
    for (const std::string& x : g_wrong) s += "; " + x;
    return g_seen == 0 ? not_run(what + ": nothing was looked at") : verdict(g_wrong.empty(), what + ": " + std::to_string(g_seen) + " looked at" + (s.empty() ? "" : ", wrong" + s));
}

int check_drops(MainWindow& w, const char* file)
{
    const std::string dir = std::string(std::getenv("MIDIBN_SYNTHS_INI")) + ".drops";
    g_mkdir_with_parents(dir.c_str(), 0700);
    auto song = [&](const char* n) { return copy_song(file, dir + "/" + n + ".mid"); };
    const std::string badsf2 = dir + "/broken.sf2", badsyx = dir + "/broken.syx";
    write_file(badsf2, "RIFF\x10\x00\x00\x00sfbkJUNK");
    write_file(badsyx, "\xF0\x43 not a bank");
    place(w.window_, 0, 0);
    drag_file(song("plain"), w.window_);
    expect(names(w, "plain.mid"), "a MIDI file dropped on the main window opens");
    if (!names(w, "plain.mid")) { shot("drag"); return not_run("the drag itself does not work here"); }
    GtkWidget* number = find(w.window_, [](GtkWidget* x) { return GTK_IS_ENTRY(x) && gtk_widget_get_mapped(x) && gtk_widget_get_sensitive(x); });
    if (number) { drag_file(song("onbox"), number); expect(names(w, "onbox.mid"), "a MIDI file dropped on a number box of the main window opens"); }
    with_box([&] { w.choose_file(); }, [&](GtkWidget*) { drag_file(song("behind"), w.window_); expect(!names(w, "behind.mid"), "Open MIDI is open: the drop is left alone"); });
    turn(300);
    expect(!names(w, "behind.mid"), "... and after Cancel nothing opens late");

    SynthUi::get().show_page(w.window_);
    turn(500);
    GtkWidget* page = SynthUi::get().page_window();
    place(page, 0, 0);
    drag_file(badsf2, page);
    turn(500);
    shot("synth-damaged");
    expect(!words(page, "Could not load that file").empty(), "a damaged soundfont on the synth window is answered: " + words(page, "Could not load that file"));
    drag_file(song("onsynth"), page);
    expect(names(w, "onsynth.mid"), "a MIDI file dropped on the synth window opens in the player");
    GtkWidget* open = find(page, [](GtkWidget* x) { const gchar* t = GTK_IS_BUTTON(x) ? gtk_button_get_label(GTK_BUTTON(x)) : nullptr; return t && std::strstr(t, "soundfont"); });
    if (!open) return not_run("no Open soundfont button");
    const bool a = with_box([&] { gtk_button_clicked(GTK_BUTTON(open)); }, [&](GtkWidget*) { drag_file(song("behindsynth"), page); });
    expect(a && !names(w, "behindsynth.mid"), "the synth window's file box is open: the drop is left alone");
    SynthUi::get().close_page();

    SynthUi::get().show_fm_page(w.window_);
    turn(500);
    GtkWidget* fm = fm_page_window();
    if (!fm) return not_run("the FM page was not found");
    place(fm, 0, 0);
    drag_file(badsyx, fm);
    shot("fm-damaged");
    expect(!words(fm, "The sound set was not changed").empty(), "a damaged .syx on the FM window is answered: " + words(fm, "The sound set was not changed"));
    if (const char* good = std::getenv("REVGTK_SYX")) {   // a good DX7 file
        drag_file(good, fm);
        shot("fm-good");
        GtkWidget* sets = beside(fm, "Sound set:", GTK_TYPE_COMBO_BOX);
        gchar* now = nullptr;
        GtkTreeIter it;
        if (sets && gtk_combo_box_get_active_iter(GTK_COMBO_BOX(sets), &it)) gtk_tree_model_get(gtk_combo_box_get_model(GTK_COMBO_BOX(sets)), &it, 0, &now, -1);
        gchar* base = g_path_get_basename(good);
        expect(now && std::strstr(now, base) && words(fm, "The sound set was not changed").empty(), std::string("a good .syx dropped on the FM window is chosen: ") + (now ? now : "nothing"));
        g_free(base); g_free(now);
    }
    drag_file(song("onfm"), fm);
    expect(names(w, "onfm.mid"), "a MIDI file dropped on the FM window opens in the player");
    GtkWidget* list = beside(fm, "Sound set:", GTK_TYPE_COMBO_BOX);
    const bool b = list && with_box([&] {
        GtkTreeModel* m = gtk_combo_box_get_model(GTK_COMBO_BOX(list));
        for (int i = gtk_tree_model_iter_n_children(m, nullptr) - 1; i >= 0; --i) {
            GtkTreeIter it; gchar* t = nullptr;
            gtk_tree_model_iter_nth_child(m, &it, nullptr, i);
            gtk_tree_model_get(m, &it, 0, &t, -1);
            const bool from = t && std::strstr(t, "From a file") != nullptr;
            g_free(t);
            if (from) { gtk_combo_box_set_active(GTK_COMBO_BOX(list), i); break; }
        }
        turn(1500);
    }, [&](GtkWidget*) { shot("fm-filebox"); drag_file(song("behindfm"), fm); }, 800);
    expect(b && !names(w, "behindfm.mid"), "the FM window's file box is open: the drop is left alone");
    return done("drops");
}

GtkWidget* analysis(MainWindow& w)
{
    w.open_analysis();
    turn(1200);
    return w.analysis_windows_.empty() ? nullptr : w.analysis_windows_.back()->widget();
}
GtkWidget* resolution_list(GtkWidget* win)
{
    return find(win, [](GtkWidget* x) {
        if (!GTK_IS_COMBO_BOX(x)) return false;
        GtkTreeModel* m = gtk_combo_box_get_model(GTK_COMBO_BOX(x));
        const int n = gtk_tree_model_iter_n_children(m, nullptr);
        GtkTreeIter it; gchar* t = nullptr;
        if (n < 1 || !gtk_tree_model_iter_nth_child(m, &it, nullptr, n - 1)) return false;
        gtk_tree_model_get(m, &it, 0, &t, -1);
        const bool yes = t && std::strstr(t, "ustom") != nullptr;
        g_free(t);
        return yes;
    });
}
int check_custom_resolution(MainWindow& w)
{
    GtkWidget* win = analysis(w);
    GtkWidget* list = win ? resolution_list(win) : nullptr;
    if (!list) return not_run("Analysis or its resolution list was not found");
    // Each step is a timer of its own that ends at once: the box's code after OK runs only when no step is still at work above it.
    static std::vector<std::string> said;
    static const char* now;
    static bool ran, stays;
    for (const char* typed : { "abc", "0", "-3", "2.5" }) {
        said.clear();
        now = typed;
        ran = stays = false;
        const bool good = std::strcmp(typed, "2.5") == 0;
        g_timeout_add(500, +[](gpointer) -> gboolean {
            GtkWidget* d = dialog_now();
            GtkWidget* e = d ? find(d, [](GtkWidget* x) { return GTK_IS_SPIN_BUTTON(x) != FALSE; }) : nullptr;
            if (!e) return G_SOURCE_REMOVE;
            ran = true;
            gdk_window_focus(gtk_widget_get_window(d), 0);
            gtk_widget_grab_focus(e);
            turn(100);
            gtk_entry_set_text(GTK_ENTRY(e), now);
            turn(100);
            shot(std::string("custom-") + now);
            key(XK_Return);
            return G_SOURCE_REMOVE;
        }, nullptr);
        g_timeout_add(1500, +[](gpointer) -> gboolean {
            GtkWidget* m = dialog_now();
            if (m && GTK_IS_MESSAGE_DIALOG(m)) { gchar* t = nullptr; g_object_get(m, "text", &t, nullptr); said.push_back(t ? t : ""); g_free(t); shot("custom-refused"); gtk_dialog_response(GTK_DIALOG(m), GTK_RESPONSE_OK); }
            return G_SOURCE_REMOVE;
        }, nullptr);
        g_timeout_add(2200, +[](gpointer) -> gboolean {
            GtkWidget* d = dialog_now();
            if (d) { stays = !GTK_IS_MESSAGE_DIALOG(d); shot("custom-after"); gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL); }
            return G_SOURCE_REMOVE;
        }, nullptr);
        gtk_combo_box_set_active(GTK_COMBO_BOX(list), gtk_tree_model_iter_n_children(gtk_combo_box_get_model(GTK_COMBO_BOX(list)), nullptr) - 1);   // (a value that was taken adds a line)
        turn(2600);
        if (!ran) return not_run("the custom resolution box did not open");
        turn(300);
        if (good) expect(said.empty() && !stays, "2.5 is taken");
        else expect(said.size() == 1 && stays, std::string("\"") + typed + "\" is refused in words, the box stays: " + (said.empty() ? "no message" : said[0]) + (stays ? "" : ", box closed"));
        gtk_combo_box_set_active(GTK_COMBO_BOX(list), 0);
        turn(300);
    }
    return done("custom resolution");
}
int check_divider(MainWindow& w)
{
    GtkWidget* win = analysis(w);
    GtkWidget* pane = win ? find(win, [](GtkWidget* x) { return GTK_IS_PANED(x) != FALSE; }) : nullptr;
    if (!pane) return not_run("Analysis was not found");
    const int own = gtk_paned_get_position(GTK_PANED(pane));
    gtk_paned_set_position(GTK_PANED(pane), own + 90);
    turn(400);
    const int moved = gtk_paned_get_position(GTK_PANED(pane));
    if (moved < own + 40) return not_run("the divider did not move");
    w.apply_scale(150, true); turn(1000);
    const int big = gtk_paned_get_position(GTK_PANED(pane));
    shot("divider-150");
    w.apply_scale(100, true); turn(1000);
    const int back = gtk_paned_get_position(GTK_PANED(pane));
    shot("divider-100");
    expect(std::abs(big - moved * 1.5) < moved * 0.12, "150 %: " + std::to_string(moved) + " became " + std::to_string(big));
    expect(std::abs(back - moved) <= 3, "back at 100 %: " + std::to_string(back));
    return done("divider");
}
int check_typing(MainWindow& w)
{
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    place(g.window, 0, 0);
    app::PlayerController& c = *w.controller_;
    GtkWidget* over = gtk_widget_get_ancestor(g.area, GTK_TYPE_OVERLAY);
    GtkWidget* box = nullptr;
    int ox = 0, oy = 0;
    gdk_window_get_origin(gtk_widget_get_window(g.area), &ox, &oy);
    const int width = gtk_widget_get_allocated_width(g.area), y = oy + g.head + 4 * g.row + g.row / 2;
    for (int part = 30; part <= 80 && !box; part += 5) {   // a cell that can be typed in
        at(ox + width * part / 100, y); press(true); press(false); turn(200);
        box = over ? find(over, [](GtkWidget* x) { return GTK_IS_ENTRY(x) && gtk_widget_get_visible(x); }) : nullptr;
    }
    if (!box) { shot("typing"); return not_run("no cell opened for typing"); }
    key(XK_5); key(XK_3);
    const std::string typed = gtk_entry_get_text(GTK_ENTRY(box));
    int x = 0, before = 0, after = 0;   // on the screen: the box has a window of its own, in which it is always at 0
    middle(box, x, before);
    if (typed != "53") { shot("typing"); return not_run("the keys gave \"" + typed + "\""); }
    c.engine().set_channel_override(0, ChannelAttribute::Volume, 77);   // row 1 grows: the song's value goes under the forced one
    w.after_action();
    turn(600);
    middle(box, x, after);
    shot("typing-grown");
    expect(gtk_widget_get_visible(box) && std::string(gtk_entry_get_text(GTK_ENTRY(box))) == "53", std::string("what was typed stays: \"") + gtk_entry_get_text(GTK_ENTRY(box)) + "\"");
    expect(after > before + 5, "the box moves down with its row: " + std::to_string(before) + " to " + std::to_string(after));
    key(XK_7);
    expect(std::string(gtk_entry_get_text(GTK_ENTRY(box))) == "537", std::string("typing goes on: \"") + gtk_entry_get_text(GTK_ENTRY(box)) + "\"");
    key(XK_Escape);
    w.controller_->play_clicked(); w.after_action(); turn(2500);
    shot("typing-songvalues");
    return done("typing");
}
// Labels whose words are wider than their place (not those that wrap or end in dots on purpose).
std::string cut_words(GtkWidget* win)
{
    std::string s;
    walk(win, [&](GtkWidget* x) {
        if (!GTK_IS_LABEL(x) || !gtk_widget_get_mapped(x)) return;
        GtkWidget* group = gtk_widget_get_ancestor(x, GTK_TYPE_EXPANDER);   // in a closed group nothing is shown but its heading
        if (group && !gtk_expander_get_expanded(GTK_EXPANDER(group)) && x != gtk_expander_get_label_widget(GTK_EXPANDER(group))) return;
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(gtk_label_get_layout(GTK_LABEL(x)), &tw, &th);
        if (tw > gtk_widget_get_allocated_width(x) + 1 || th > gtk_widget_get_allocated_height(x) + 1 || pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(x)))) s += std::string(" [") + gtk_label_get_text(GTK_LABEL(x)) + "]";
    });
    return s;
}
int scale_wanted() { const char* s = std::getenv("REVGTK_SCALE"); return s ? std::atoi(s) : 100; }
int check_details(MainWindow& w)
{
    w.apply_scale(scale_wanted(), true);
    SynthUi::get().show_page(w.window_);
    turn(600);
    GtkWidget* page = SynthUi::get().page_window();
    place(page, 0, 0);
    GtkWidget* b = find(page, [](GtkWidget* x) { const gchar* t = GTK_IS_BUTTON(x) ? gtk_button_get_label(GTK_BUTTON(x)) : nullptr; return t && std::strcmp(t, "Show details") == 0; });
    if (!b) return not_run("no Show details");
    w.controller_->play_clicked(); w.after_action();
    turn(1500);
    expect(cut_words(page).empty(), "playing, details hidden: cut" + cut_words(page));
    gtk_button_clicked(GTK_BUTTON(b));
    turn(1500);
    shot("synth-details");
    expect(cut_words(page).empty(), "playing, details shown: cut" + cut_words(page));
    return done("details");
}
int check_look(MainWindow& w, const char* file)
{
    const int scale = scale_wanted();
    const GdkRectangle room = { 0, 0, gdk_window_get_width(gdk_get_default_root_window()), gdk_window_get_height(gdk_get_default_root_window()) };
    if (scale != 100) { w.apply_scale(scale, true); turn(500); }
    const std::string named = copy_song(file, std::string(std::getenv("MIDIBN_SYNTHS_INI")) + ".A song with a very long name, as they come from collections - final version 2 (remastered, all channels, with choir) [128 voices].mid");
    w.controller_->open_file(named);
    turn(1500);
    w.after_action();
    w.controller_->play_clicked(); w.after_action();
    turn(1500);
    auto report = [&](const char* name, GtkWidget* win) {
        int W = 0, H = 0, mw = 0, mh = 0;
        gtk_window_get_size(GTK_WINDOW(win), &W, &H);
        gtk_widget_get_preferred_width(win, &mw, nullptr); gtk_widget_get_preferred_height(win, &mh, nullptr);
        shot(name);
        std::printf("  %s: %dx%d, least %dx%d, screen %dx%d; cut:%s\n", name, W, H, mw, mh, room.width, room.height, cut_words(win).c_str());
        ++g_seen;
    };
    GtkWidget* win = analysis(w);
    if (win) {
        place(win, 0, 0);
        turn(1000);
        report("analysis", win);
        if (GtkWidget* list = resolution_list(win)) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(list), 1);
            GtkWidget* bar = find(win, [](GtkWidget* x) { return GTK_IS_PROGRESS_BAR(x) != FALSE; });
            bool seen = false;
            for (int i = 0; i < 150 && !seen; ++i) { turn(4); if (bar && gtk_widget_get_mapped(bar)) { seen = true; shot("analysis-bar"); } }
            std::printf("  recalculation bar seen: %s\n", seen ? "yes" : "no");
        }
        w.close_companions();
    }
    GtkWidget* ch = open_grid(w).window;
    if (ch) {
        place(ch, 0, 0);
        report("channels", ch);
        GtkWidget* presets = find(ch, [](GtkWidget* x) { const gchar* t = GTK_IS_BUTTON(x) ? gtk_button_get_label(GTK_BUTTON(x)) : nullptr; return t && std::strstr(t, "resets"); });
        if (presets) {
            gtk_button_clicked(GTK_BUTTON(presets));
            turn(400);
            shot("presets-menu");
            GList* tops = gtk_window_list_toplevels();
            GtkWidget *in = nullptr, *out = nullptr;
            for (GList* l = tops; l; l = l->next) walk(GTK_WIDGET(l->data), [&](GtkWidget* x) {
                const gchar* t = GTK_IS_MENU_ITEM(x) ? gtk_menu_item_get_label(GTK_MENU_ITEM(x)) : nullptr;
                if (t && std::strstr(t, "mport")) in = x;
                if (t && std::strstr(t, "xport")) out = x;
            });
            g_list_free(tops);
            for (GtkWidget* item : { in, out }) if (item) {
                const bool sens = gtk_widget_get_sensitive(item);
                const bool ran = with_box([&] { gtk_menu_shell_activate_item(GTK_MENU_SHELL(gtk_widget_get_parent(item)), item, TRUE); turn(1200); }, [&](GtkWidget*) { shot(item == in ? "presets-import" : "presets-export"); }, 900);
                std::printf("  %s: %s, box %s\n", item == in ? "Import" : "Export", sens ? "can be chosen" : "grey", ran ? "opened" : "did not open");
            }
        }
        w.close_companions();
    }
    SynthUi::get().show_page(w.window_); turn(600);
    if (GtkWidget* page = SynthUi::get().page_window()) { place(page, 0, 0); report("synth", page); SynthUi::get().close_page(); }
    int output = 0;
    for (size_t i = 1; i < w.last_view_.output_items.size(); ++i) if (w.last_view_.output_items[i].find("FM") != std::string::npos) output = static_cast<int>(i);
    if (output) { w.controller_->select_output(output); w.after_action(); turn(1500); }
    SynthUi::get().show_fm_page(w.window_); turn(800);
    if (GtkWidget* fm = fm_page_window()) {
        place(fm, 0, 0);
        report("fm", fm);
        GtkWidget* close = find(fm, [](GtkWidget* x) { const gchar* t = GTK_IS_BUTTON(x) ? gtk_button_get_label(GTK_BUTTON(x)) : nullptr; return t && std::strstr(t, "lose"); });
        int x = 0, y = 0;
        if (close) middle(close, x, y);
        expect(close && x < room.width && y < room.height, "FM Close is on the screen: at " + std::to_string(x) + "," + std::to_string(y));
    }
    std::remove(named.c_str());
    return done("look");
}
GtkWidget* button_with(GtkWidget* in, const char* part) { return find(in, [part](GtkWidget* x) { const gchar* t = GTK_IS_BUTTON(x) ? gtk_button_get_label(GTK_BUTTON(x)) : nullptr; return t && std::strstr(t, part); }); }
// LINREST3: every tab of the FM window: Close stays on the screen, and what is wider than the tab can be scrolled to (at 100 % nothing is).
int check_fmtabs(MainWindow& w)
{
    const int scale = scale_wanted(), room = gdk_window_get_width(gdk_get_default_root_window()), low = gdk_window_get_height(gdk_get_default_root_window());
    if (scale != 100) { w.apply_scale(scale, true); turn(500); }
    SynthUi::get().show_fm_page(w.window_); turn(800);
    GtkWidget* fm = fm_page_window();
    if (!fm) return not_run("the FM page was not found");
    place(fm, 0, 0);
    GtkWidget* book = find(fm, [](GtkWidget* x) { return GTK_IS_NOTEBOOK(x) != FALSE; });
    GtkWidget* close = button_with(fm, "lose");
    if (!book || !close) return not_run("no tabs or no Close");
    int W = 0, H = 0, x = 0, y = 0;
    gtk_window_get_size(GTK_WINDOW(fm), &W, &H);
    middle(close, x, y);
    expect(W <= room && x < room && y < low, "the window is " + std::to_string(W) + "x" + std::to_string(H) + " on " + std::to_string(room) + "x" + std::to_string(low) + ", Close at " + std::to_string(x) + "," + std::to_string(y));
    for (int i = 0; i < gtk_notebook_get_n_pages(GTK_NOTEBOOK(book)); ++i) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(book), i); turn(400);
        GtkWidget* tab = gtk_notebook_get_nth_page(GTK_NOTEBOOK(book), i);
        GtkAdjustment* a = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(tab));
        GtkPolicyType sideways = GTK_POLICY_NEVER;
        gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(tab), &sideways, nullptr);
        const int more = static_cast<int>(gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
        shot("fm-tab-" + std::to_string(i));
        const std::string cut = cut_words(fm);
        std::string over;   // LINREST4: a tick box that runs over the lower edge of its frame
        walk(tab, [&](GtkWidget* x) {
            GtkWidget* frame = GTK_IS_CHECK_BUTTON(x) && gtk_widget_get_mapped(x) ? gtk_widget_get_ancestor(x, GTK_TYPE_FRAME) : nullptr;
            int left = 0, top = 0;
            if (!frame || !gtk_widget_translate_coordinates(x, frame, 0, 0, &left, &top)) return;
            if (top + gtk_widget_get_allocated_height(x) > gtk_widget_get_allocated_height(frame)) over += std::string(" [") + gtk_button_get_label(GTK_BUTTON(x)) + "]";
        });
        expect(over.empty(), "tab " + std::to_string(i + 1) + ": over the edge of its frame:" + over);
        expect(cut.empty() && more >= 0 && (more == 0 || (sideways == GTK_POLICY_AUTOMATIC && scale > 100)), "tab " + std::to_string(i + 1) + ": " + std::to_string(more) + " px more sideways; cut:" + cut);
    }
    return done("fmtabs");
}
// LINREST4: the Analysis window: its buttons, lists and tick boxes, the graph, the table and the report are on the screen, on one of its tabs where it has some.
void small_look(GtkWidget* win, const std::string& name)
{
    gtk_window_move(GTK_WINDOW(win), 0, 0); turn(900);
    const int room = gdk_window_get_width(gdk_get_default_root_window()), low = gdk_window_get_height(gdk_get_default_root_window());
    at(room - 1, low - 1);   // no help text of the pointer's over the graph
    GtkWidget* book = find(win, [](GtkWidget* x) { return GTK_IS_NOTEBOOK(x) != FALSE; });
    int W = 0, H = 0;
    gtk_window_get_size(GTK_WINDOW(win), &W, &H);
    std::set<std::string> graph_or_report;
    for (int i = 0; i < (book ? gtk_notebook_get_n_pages(GTK_NOTEBOOK(book)) : 1); ++i) {
        if (book) { gtk_notebook_set_current_page(GTK_NOTEBOOK(book), i); turn(400); }
        shot("small-" + name + "-" + std::to_string(i));
        std::string off;
        int seen = 0;
        walk(win, [&](GtkWidget* x) {
            const char* kind = GTK_IS_DRAWING_AREA(x) ? "graph" : GTK_IS_SCROLLED_WINDOW(x) ? (GTK_IS_TEXT_VIEW(gtk_bin_get_child(GTK_BIN(x))) ? "report" : nullptr) : GTK_IS_FRAME(x) && GTK_IS_STACK(gtk_bin_get_child(GTK_BIN(x))) ? "table" : GTK_IS_BUTTON(x) || GTK_IS_COMBO_BOX(x) ? "control" : nullptr;
            if (!kind || !gtk_widget_get_mapped(x) || (GTK_IS_TOGGLE_BUTTON(x) && !GTK_IS_CHECK_BUTTON(x))) return;   // (a list's own inner button)
            graph_or_report.insert(kind);
            if (GTK_IS_DRAWING_AREA(x) && gtk_widget_get_allocated_height(x) < ScaleStyle::instance().px(180)) off += " (the graph is too low for its key: " + std::to_string(gtk_widget_get_allocated_height(x)) + ")";
            if (GtkWidget* scroller = gtk_widget_get_ancestor(gtk_widget_get_parent(x), GTK_TYPE_SCROLLED_WINDOW)) x = scroller;   // it can be scrolled to: its scroller must be on the screen
            int left = 0, top = 0;
            gtk_widget_translate_coordinates(x, win, 0, 0, &left, &top);
            const int right = left + gtk_widget_get_allocated_width(x), bottom = top + gtk_widget_get_allocated_height(x);
            ++seen;
            if (left < 0 || top < 0 || right > room || bottom > low) off += std::string(" ") + kind + " " + std::to_string(left) + "," + std::to_string(top) + "-" + std::to_string(right) + "," + std::to_string(bottom);
        });
        const std::string cut = cut_words(win);
        expect(seen >= 8 && off.empty() && cut.empty(), name + (book ? ", tab " + std::to_string(i + 1) : std::string(", no tabs")) + ": " + std::to_string(seen) + " parts, window " + std::to_string(W) + "x" + std::to_string(H) + " on " + std::to_string(room) + "x" + std::to_string(low) + "; off the screen:" + off + "; cut:" + cut);
    }
    expect(graph_or_report.size() == 4, name + ": the graph, its table and the report can be reached");
    if (book) gtk_notebook_set_current_page(GTK_NOTEBOOK(book), 0);
}
int check_small(MainWindow& w)
{
    const int scale = scale_wanted();
    if (scale != 100) { w.apply_scale(scale, true); turn(500); }
    GtkWidget* win = analysis(w);
    if (!win) return not_run("no Analysis window");
    small_look(win, "opened");
    if (scale == 100) {
        w.apply_scale(150, true); turn(1200);
        small_look(win, "then-150");
        w.apply_scale(100, true); turn(1200);
        small_look(win, "back-at-100");
    }
    return done("small");
}
// LINREST3: Manage presets with its Import and Export, and the MIDI In window.
int check_windows(MainWindow& w, bool with_preset)   // with_preset: Export's file box (LINREST4)
{
    if (with_preset) {
        app::ChannelPreset p;
        p.name = "Piano for all channels";
        w.host_.set_channel_presets(0, { app::serialize_channel_preset(p) });
    }
    const int scale = scale_wanted();
    if (scale != 100) { w.apply_scale(scale, true); turn(500); }
    w.open_midi_in(); turn(900);
    GtkWidget *midi = nullptr, *manage = nullptr;
    GList* tops = gtk_window_list_toplevels();
    for (GList* l = tops; l; l = l->next) { const gchar* t = GTK_IS_WINDOW(l->data) ? gtk_window_get_title(GTK_WINDOW(l->data)) : nullptr; if (t && std::strcmp(t, "MIDI In") == 0) midi = GTK_WIDGET(l->data); }
    g_list_free(tops);
    if (!midi) return not_run("no MIDI In window");
    place(midi, 0, 0); shot("midi-in");
    expect(cut_words(midi).empty(), "MIDI In: cut:" + cut_words(midi));
    GtkWidget* ch = open_grid(w).window;
    GtkWidget* presets = ch ? button_with(ch, "resets") : nullptr;
    if (!presets) return not_run("no Presets button");
    place(ch, 0, 0);
    gtk_button_clicked(GTK_BUTTON(presets)); turn(400);
    tops = gtk_window_list_toplevels();
    for (GList* l = tops; l; l = l->next) walk(GTK_WIDGET(l->data), [&](GtkWidget* x) { const gchar* t = GTK_IS_MENU_ITEM(x) ? gtk_menu_item_get_label(GTK_MENU_ITEM(x)) : nullptr; if (t && std::strstr(t, "Manage")) manage = x; });
    g_list_free(tops);
    if (!manage) return not_run("no Manage in the menu");
    std::string cut;
    bool in = false, grey = false, out = false;
    const bool opened = with_box([&] { gtk_menu_shell_activate_item(GTK_MENU_SHELL(gtk_widget_get_parent(manage)), manage, TRUE); turn(4500); }, [&](GtkWidget* box) {
        turn(300); shot("presets-manage"); cut = cut_words(box);
        GtkWidget *i = button_with(box, "mport"), *e = button_with(box, "xport");
        grey = e && !gtk_widget_get_sensitive(e);
        if (with_preset && e && !grey) out = with_box([&] { gtk_button_clicked(GTK_BUTTON(e)); }, [&](GtkWidget*) { shot("presets-export"); }, 900);
        else if (i) in = with_box([&] { gtk_button_clicked(GTK_BUTTON(i)); }, [&](GtkWidget*) { shot("presets-import"); }, 900);
    }, 900);
    expect(opened && cut.empty(), "Manage presets opens; cut:" + cut);
    if (with_preset) { expect(out, "Export opens its file box while there is a preset"); return done("export"); }
    expect(in, "Import opens its file box");
    expect(grey, "Export is grey while there is no preset");
    return done("windows");
}
}   // namespace

#ifndef REVIEW4_NO_MAIN   // (gtk_review5_check.cpp uses the helpers above)
int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) return not_run("no display");
    const std::string what = argc > 1 ? argv[1] : "";
    if (!std::set<std::string>{ "drops", "custom", "divider", "typing", "details", "look", "fmtabs", "windows", "small", "export" }.count(what)) return not_run("name a check: drops, custom, divider, typing, details, look, fmtabs, windows, small or export");
    if (argc < 3 || !g_file_test(argv[2], G_FILE_TEST_IS_REGULAR)) return not_run("the MIDI file is missing");
    if (!pointer_ready()) return not_run("no XTest (libXtst.so.6)");
    const char* ini = std::getenv("MIDIBN_SYNTHS_INI");
    if (!ini || !*ini) return not_run("MIDIBN_SYNTHS_INI is not set");
    std::remove(ini);
    static MainWindow w;
    Options o;
    o.no_settings = true;
    o.synth_test = true;
    if (!w.create(o)) return not_run("the window was not created");
    turn(300);
    int output = 0;
    if (what == "details" || what == "look" || what == "drops") for (size_t i = 1; i < w.last_view_.output_items.size(); ++i) if (w.last_view_.output_items[i].find("(Sonivox)") != std::string::npos) output = static_cast<int>(i);
    w.controller_->select_output(output);
    w.controller_->open_file(argv[2]);
    for (int i = 0; i < 200 && !(w.controller_->has_song() && !w.controller_->loading()); ++i) turn(50);
    if (!w.controller_->has_song()) { not_run("the file did not open"); _exit(2); }
    w.after_action();
    int r = 2;
    if (what == "drops") r = check_drops(w, argv[2]);
    else if (what == "custom") r = check_custom_resolution(w);
    else if (what == "divider") r = check_divider(w);
    else if (what == "typing") r = check_typing(w);
    else if (what == "details") r = check_details(w);
    else if (what == "fmtabs") r = check_fmtabs(w);
    else if (what == "small") r = check_small(w);
    else if (what == "windows") r = check_windows(w, false);
    else if (what == "export") r = check_windows(w, true);
    else r = check_look(w, argv[2]);
    std::fflush(stdout);
    _exit(r);
}
#endif
