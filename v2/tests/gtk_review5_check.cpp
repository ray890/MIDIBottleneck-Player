// the last Linux window points without a check. Uses the helpers of gtk_review4_check.cpp (real clicks and keys through XTest;
// pictures of the whole screen go to REVGTK_PICTURES).
//   gtk_review5_check stats FILE       Analysis with "Playback statistics" ticked while a song plays
//   gtk_review5_check cancel FILE      Analysis: the bar while it is calculated again, and Cancel: the list names what the graph shows, the keyboard keeps a place
//   gtk_review5_check first FILE       Analysis: the first calculation cancelled, then the entry that is chosen already picked again
//   gtk_review5_check order FILE       the Tab key visits every control of Analysis and of the synth window
//   gtk_review5_check setkeys FILE     FM window: the arrow keys alone reach every sound set, and no file box opens on the way
//   gtk_review5_check boxes FILE       the synth window with "Compact view" unticked while a song plays: nothing cut
//   gtk_review5_check songvalues FILE  picture: Channels with a made song's own programs, volumes and pans
// REVGTK_SCALE: the Application scale. Exit code: 0 pass, 1 fail, 2 could not run.
#define REVIEW4_NO_MAIN
#include "gtk_review4_check.cpp"

namespace {
// A made song: a note on each of the 16 channels every 60 ticks, `notes` times, after a program, a volume and a pan for each channel.
std::string made_song(const std::string& name, int notes)
{
    std::string t;
    auto b = [&](std::initializer_list<int> l) { for (int x : l) t += static_cast<char>(x); };
    for (int c = 0; c < 16; ++c) b({ 0, 0xC0 | c, 5 + 7 * c, 0, 0xB0 | c, 7, 40 + 5 * c, 0, 0xB0 | c, 10, 8 * c });
    for (int n = 0; n < notes; ++n) {
        for (int c = 0; c < 16; ++c) b({ 0, 0x90 | c, 40 + (n + c) % 40, 90 });
        for (int c = 0; c < 16; ++c) b({ c ? 0 : 60, 0x80 | c, 40 + (n + c) % 40, 0 });
    }
    b({ 0, 0xFF, 0x2F, 0 });
    std::string s("MThd\0\0\0\6\0\0\0\1\1\xE0MTrk", 18);
    for (int shift : { 24, 16, 8, 0 }) s += static_cast<char>((t.size() >> shift) & 255);
    const std::string path = std::string(std::getenv("MIDIBN_SYNTHS_INI")) + "." + name + ".mid";
    write_file(path, s + t);
    return path;
}
bool open_song(MainWindow& w, const std::string& path)
{
    w.controller_->open_file(path);
    turn(300);
    for (int i = 0; i < 400 && w.controller_->loading(); ++i) turn(50);
    w.after_action();
    turn(300);
    std::remove(path.c_str());
    return w.controller_->has_song() && names(w, path.substr(path.rfind('/') + 1).c_str());
}
void click(GtkWidget* x) { int px = 0, py = 0; middle(x, px, py); at(px, py); press(true); press(false); turn(200); }
std::string called(GtkWidget* x)
{
    if (!x) return "nothing";
    std::string s = G_OBJECT_TYPE_NAME(x);
    const gchar* t = GTK_IS_BUTTON(x) ? gtk_button_get_label(GTK_BUTTON(x)) : GTK_IS_ENTRY(x) ? gtk_entry_get_text(GTK_ENTRY(x)) : nullptr;
    return t && *t ? "\"" + std::string(t) + "\"" : s.compare(0, 3, "Gtk") == 0 ? s.substr(3) : s;
}
// What the Tab key stops at: a list box instead of the button inside it.
GtkWidget* control_of(GtkWidget* x) { GtkWidget* c = x ? gtk_widget_get_ancestor(x, GTK_TYPE_COMBO_BOX) : nullptr; return c ? c : x; }
void tab_order(GtkWidget* win, const std::string& name)
{
    place(win, 0, 0);
    gtk_window_set_focus(GTK_WINDOW(win), nullptr);
    std::vector<GtkWidget*> seen;
    std::string way, off;
    bool round = false;
    int last = -1, back = 0;
    for (int i = 0; i < 90 && !round; ++i) {
        key(XK_Tab);
        GtkWidget* f = control_of(gtk_window_get_focus(GTK_WINDOW(win)));
        if (!f) continue;
        if (std::find(seen.begin(), seen.end(), f) != seen.end()) { round = f == seen[0]; if (!round) { way += " STUCK at " + called(f); break; } continue; }
        seen.push_back(f);
        int x = 0, y = 0;
        gtk_widget_translate_coordinates(f, win, 0, 0, &x, &y);
        if (y < last - 4) ++back;
        last = y;
        way += " > " + called(f) + "@" + std::to_string(x) + "," + std::to_string(y);
        if (!gtk_widget_get_mapped(f)) off += " " + called(f);
    }
    std::string missed;
    walk(win, [&](GtkWidget* x) {
        if (!gtk_widget_get_mapped(x) || !gtk_widget_is_sensitive(x) || control_of(x) != x) return;
        const bool wanted = GTK_IS_COMBO_BOX(x) || ((GTK_IS_BUTTON(x) || GTK_IS_ENTRY(x) || GTK_IS_NOTEBOOK(x) || GTK_IS_TEXT_VIEW(x) || GTK_IS_DRAWING_AREA(x)) && gtk_widget_get_can_focus(x));
        if (wanted && std::find(seen.begin(), seen.end(), x) == seen.end()) missed += " " + called(x);
    });
    std::printf("  %s, the way of the Tab key (%d steps up):%s\n", name.c_str(), back, way.c_str());
    expect(round && seen.size() > 4 && missed.empty() && off.empty(), name + ": " + std::to_string(seen.size()) + " stops" + (round ? "" : ", never back at the first") + "; never reached:" + missed + "; not on the screen:" + off);
}
int check_order(MainWindow& w)
{
    GtkWidget* win = analysis(w);
    if (!win) return not_run("no Analysis window");
    GtkWidget* book = find(win, [](GtkWidget* x) { return GTK_IS_NOTEBOOK(x) != FALSE; });
    if (book) { expect(gtk_notebook_get_current_page(GTK_NOTEBOOK(book)) == 0, "Analysis opens on its first tab, Graph"); shot("order-opened"); }
    tab_order(win, book ? "Analysis, tab Graph" : "Analysis");
    if (book) {
        gtk_widget_grab_focus(book); turn(100);
        key(XK_Right); turn(200);
        expect(gtk_notebook_get_current_page(GTK_NOTEBOOK(book)) == 1, "the Right key on the tabs goes from Graph to Report");
        tab_order(win, "Analysis, tab Report");
        shot("order-report");
    }
    w.close_companions();
    SynthUi::get().show_page(w.window_); turn(600);
    GtkWidget* page = SynthUi::get().page_window();
    if (!page) return not_run("no synth window");
    tab_order(page, "synth window");
    shot("order-synth");
    return done("order");
}
int check_stats(MainWindow& w)
{
    if (!open_song(w, made_song("stats", 3000))) return not_run("the made song did not open");   // three minutes
    GtkWidget* win = analysis(w);
    GtkWidget* tick = win ? button_with(win, "Playback statistics") : nullptr;
    if (!tick) return not_run("no Analysis window or no Playback statistics");
    place(win, 0, 0);
    w.controller_->play_clicked(); w.after_action(); turn(1200);
    shot("stats-off");
    click(tick);
    at(gdk_window_get_width(gdk_get_default_root_window()) - 1, 1);
    turn(1800);
    shot("stats-on");
    expect(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tick)) && w.controller_->engine().state() == engine::PlaybackState::Playing, "ticked while the song plays");
    expect(cut_words(win).empty(), "cut:" + cut_words(win));
    click(tick); turn(400);
    expect(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tick)), "unticked again");
    return done("stats");
}
// Holds every calculation of the open song by its cache's lock, so it lasts as long as the check wants, on any PC.
struct Held {
    std::shared_ptr<app::SongAnalysisCaches> caches;
    bool on = false;
    explicit Held(MainWindow& w) : caches(app::song_analysis_caches(w.controller_->effective_song())) { on = caches->workloads.try_enter(1000); }
    void release() { if (on) caches->workloads.leave(); on = false; }
    ~Held() { release(); }
};
std::string report_text(GtkWidget* win)
{
    std::string all;
    walk(win, [&](GtkWidget* x) {
        if (!GTK_IS_TEXT_VIEW(x)) return;
        GtkTextBuffer* t = gtk_text_view_get_buffer(GTK_TEXT_VIEW(x));
        GtkTextIter from, to;
        gtk_text_buffer_get_bounds(t, &from, &to);
        gchar* c = gtk_text_buffer_get_text(t, &from, &to, FALSE);
        all += c; g_free(c);
    });
    return all;
}
// The report's own words for the length of the graph's steps ("" when nothing is shown).
std::string graph_steps(GtkWidget* win)
{
    const std::string t = report_text(win), name = "Graph resolution";
    const size_t p = t.find(name);
    if (p == std::string::npos) return "";
    std::string v = t.substr(p + name.size(), t.find('\n', p) - p - name.size());
    const size_t q = v.find_first_not_of(" \t:");
    return q == std::string::npos ? "" : v.substr(q);
}
std::string listed(GtkWidget* list) { gchar* t = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(list)); std::string s = t ? t : ""; g_free(t); return s; }
struct Parts { GtkWidget *win, *list, *bar, *cancel; };
Parts analysis_parts(MainWindow& w)
{
    GtkWidget* win = analysis(w);
    return { win, win ? resolution_list(win) : nullptr, win ? find(win, [](GtkWidget* x) { return GTK_IS_PROGRESS_BAR(x) != FALSE; }) : nullptr, win ? button_with(win, "Cancel") : nullptr };
}
bool wait_shown(GtkWidget* x, bool there, int ms) { for (int i = 0; i < ms / 5 && (gtk_widget_get_mapped(x) != FALSE) != there; ++i) turn(5); return (gtk_widget_get_mapped(x) != FALSE) == there; }
int check_cancel(MainWindow& w)
{
    if (!open_song(w, made_song("cancel", 3000))) return not_run("the made song did not open");
    const Parts p = analysis_parts(w);
    if (!p.list || !p.bar || !p.cancel) return not_run("no Analysis, no list, no bar or no Cancel");
    place(p.win, 0, 0);
    for (int i = 0; i < 400 && graph_steps(p.win).empty(); ++i) turn(50);
    const std::string shown = graph_steps(p.win), name = listed(p.list);
    if (shown.empty() || !wait_shown(p.bar, false, 20000)) return not_run("the first calculation did not end");
    shot("cancel-before");
    const int own = gtk_combo_box_get_active(GTK_COMBO_BOX(p.list)), other = own == 4 ? 5 : 4;
    for (bool keys : { false, true }) {
        const std::string how = keys ? "by key: " : "by click: ";
        Held held(w);
        if (!held.on) return not_run("the calculation could not be held");
        gtk_widget_child_focus(p.list, GTK_DIR_TAB_FORWARD);
        gtk_combo_box_set_active(GTK_COMBO_BOX(p.list), other);
        const std::string wanted = listed(p.list);
        if (!wait_shown(p.bar, true, 5000)) return not_run("no bar: the calculation was not held");
        turn(300);
        const std::string cut = cut_words(p.win);
        expect(cut.empty(), "with the bar: cut:" + cut);
        if (!keys) shot("cancel-bar");
        if (keys) { gtk_widget_grab_focus(p.cancel); turn(100); key(XK_space); turn(200); } else click(p.cancel);
        expect(!gtk_widget_get_mapped(p.bar) && !gtk_widget_get_mapped(p.cancel), how + "Cancel ends it: the bar and the button go");
        GtkWidget* f = control_of(gtk_window_get_focus(GTK_WINDOW(p.win)));
        expect(f && gtk_widget_get_mapped(f), how + "the keyboard after Cancel is at " + called(f));
        expect(listed(p.list) == name, how + "chose \"" + wanted + "\"; after Cancel the list says \"" + listed(p.list) + "\", the graph shows " + graph_steps(p.win) + " (\"" + name + "\")");
        shot(keys ? "cancel-cancelled-key" : "cancel-cancelled");
        if (listed(p.list) != name) return done("cancel");   // the old program: the rest needs the list back at its place
        held.release();
        turn(1500);
        expect(!gtk_widget_get_mapped(p.bar) && graph_steps(p.win) == shown, how + "it does not begin again by itself");
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(p.list), other);
    for (int i = 0; i < 100 && graph_steps(p.win) == shown; ++i) turn(50);
    expect(graph_steps(p.win) == listed(p.list) && graph_steps(p.win) != shown, "the cancelled entry \"" + listed(p.list) + "\" chosen again is calculated: the graph shows " + graph_steps(p.win));
    return done("cancel");
}
// The very first calculation is cancelled: the entry that is chosen already, picked in the list again, starts it.
int check_first(MainWindow& w)
{
    for (bool keys : { false, true }) {
        const std::string how = keys ? "by key: " : "by click: ";
        if (!open_song(w, made_song(keys ? "first-key" : "first", keys ? 3100 : 3000))) return not_run("the made song did not open");
        Held held(w);
        if (!held.on) return not_run("the calculation could not be held");
        const Parts p = analysis_parts(w);
        if (!p.list || !p.bar || !p.cancel) return not_run("no Analysis, no list, no bar or no Cancel");
        place(p.win, 0, 0);
        if (!wait_shown(p.cancel, true, 5000)) return not_run("no Cancel: the calculation was not held");
        if (!keys) shot("first-bar");
        click(p.cancel);
        held.release();
        turn(1000);
        const std::string name = listed(p.list);
        if (!graph_steps(p.win).empty() || gtk_widget_get_mapped(p.bar)) return not_run("something is shown after Cancel");
        if (!keys) shot("first-cancelled");
        auto open_list = [&] {
            if (keys) { gtk_widget_child_focus(p.list, GTK_DIR_TAB_FORWARD); turn(100); key(XK_space); } else click(p.list);
            turn(700);
            gboolean there = FALSE;
            g_object_get(p.list, "popup-shown", &there, nullptr);
            return there != FALSE;
        };
        if (!open_list()) return not_run(how + "the list did not open");
        key(XK_Escape); turn(1500);
        expect(graph_steps(p.win).empty(), how + "the list opened and closed with Escape calculates nothing");
        if (!open_list()) return not_run(how + "the list did not open again");
        if (!keys) shot("first-list");
        if (keys) key(XK_Return); else click(p.list);
        for (int i = 0; i < 100 && graph_steps(p.win).empty(); ++i) turn(50);
        expect(!graph_steps(p.win).empty(), how + "\"" + name + "\" picked again after Cancel is calculated: the list says \"" + listed(p.list) + "\", the graph shows " + graph_steps(p.win));
        if (!keys) shot("first-after");
        w.close_companions();
        turn(300);
    }
    return done("first");
}
int check_setkeys(MainWindow& w)
{
    SynthUi::get().show_fm_page(w.window_); turn(800);
    GtkWidget* fm = fm_page_window();
    GtkWidget* list = fm ? beside(fm, "Sound set:", GTK_TYPE_COMBO_BOX) : nullptr;
    if (!list) return not_run("no FM window or no sound set list");
    place(fm, 0, 0);
    GtkTreeModel* m = gtk_combo_box_get_model(GTK_COMBO_BOX(list));
    std::set<std::string> sets, reached;
    auto text = [&](int i) { GtkTreeIter it; gchar* t = nullptr; std::string s; if (i >= 0 && gtk_tree_model_iter_nth_child(m, &it, nullptr, i)) { gtk_tree_model_get(m, &it, 0, &t, -1); s = t ? t : ""; g_free(t); } return s; };
    const int rows = gtk_tree_model_iter_n_children(m, nullptr);
    std::string file;
    for (int i = 0; i < rows; ++i) {
        GtkTreeIter it; gboolean can = FALSE;
        gtk_tree_model_iter_nth_child(m, &it, nullptr, i);
        gtk_tree_model_get(m, &it, 1, &can, -1);
        if (text(i).find("From a file") != std::string::npos) file = text(i); else if (can) sets.insert(text(i));
    }
    if (file.empty() || sets.size() < 4) return not_run("the list has no file line or too few sets");
    static int boxes;
    boxes = 0;
    const guint watch = g_timeout_add(100, +[](gpointer) -> gboolean {
        if (GtkWidget* d = dialog_now()) { if (++boxes == 1) shot("set-box"); gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL); }
        return G_SOURCE_CONTINUE;
    }, nullptr);
    gtk_widget_child_focus(list, GTK_DIR_TAB_FORWARD); turn(150);
    const int own = gtk_combo_box_get_active(GTK_COMBO_BOX(list));
    for (KeySym k : { XK_Down, XK_Up, XK_Page_Down, XK_Page_Up }) {
        reached.clear();
        reached.insert(text(gtk_combo_box_get_active(GTK_COMBO_BOX(list))));
        std::string way;
        for (int i = 0; i < rows + 2; ++i) { key(k); turn(150); const std::string now = text(gtk_combo_box_get_active(GTK_COMBO_BOX(list))); reached.insert(now); way += " > " + now; GtkWidget* f = control_of(gtk_window_get_focus(GTK_WINDOW(fm))); if (f != list) way += " (the keys are at " + called(f) + ")"; }
        std::printf("  way:%s\n", way.c_str());
        std::string missed;
        for (const std::string& s : sets) if (!reached.count(s)) missed += " [" + s + "]";
        const char* n = k == XK_Down ? "Down" : k == XK_Up ? "Up" : k == XK_Page_Down ? "Page Down" : "Page Up";
        if (k == XK_Down && own != 0) missed.clear();   // it did not start at the top
        expect(missed.empty(), std::string(n) + " reaches every set; never reached:" + missed);
        shot(std::string("set-") + n);
    }
    expect(boxes == 0, "file boxes opened on the way: " + std::to_string(boxes));
    int px = 0, py = 0;   // the wheel over the closed list
    middle(list, px, py); at(px, py);
    for (unsigned b : { 5u, 4u }) for (int i = 0; i < rows + 2; ++i) { g_button(dpy(), b, True, 0); g_button(dpy(), b, False, 0); XFlush(dpy()); turn(200); }
    expect(boxes == 0, "... and with the wheel: " + std::to_string(boxes));
    // still there for the keys: the opened list, its file line, Enter
    boxes = 0;
    gtk_widget_child_focus(list, GTK_DIR_TAB_FORWARD); turn(150);
    key(XK_F); turn(900);
    expect(boxes > 0, "the letter F still opens the file box");
    g_source_remove(watch);
    return done("setkeys");
}
int check_boxes(MainWindow& w)
{
    SynthUi::get().show_page(w.window_); turn(600);
    GtkWidget* page = SynthUi::get().page_window();
    GtkWidget* compact = page ? button_with(page, "ompact") : nullptr;
    if (!compact) return not_run("no synth window or no Compact view");
    place(page, 0, 0);
    w.controller_->play_clicked(); w.after_action(); turn(1200);
    shot("boxes-compact");
    click(compact); turn(1200);
    expect(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(compact)), "Compact view is unticked by a click");
    int W = 0, H = 0;
    gtk_window_get_size(GTK_WINDOW(page), &W, &H);
    shot("boxes");
    walk(page, [](GtkWidget* x) { if (GTK_IS_SCROLLED_WINDOW(x)) { GtkAdjustment* a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(x)); gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a)); } });
    turn(500);
    shot("boxes-low");
    expect(cut_words(page).empty() && H <= gdk_window_get_height(gdk_get_default_root_window()), "as boxes, " + std::to_string(W) + "x" + std::to_string(H) + ": cut:" + cut_words(page));
    if (GtkWidget* more = button_with(page, "Show details")) { click(more); turn(1200); shot("boxes-details"); expect(cut_words(page).empty(), "as boxes with details: cut:" + cut_words(page)); }
    return done("boxes");
}
int check_songvalues(MainWindow& w)
{
    if (!open_song(w, made_song("values", 200))) return not_run("the made song did not open");
    w.controller_->play_clicked(); w.after_action(); turn(1000);
    const Grid g = open_grid(w);
    if (!g.area) return not_run("the Channels window did not open");
    place(g.window, 0, 0); turn(800);
    shot("songvalues");
    expect(cut_words(g.window).empty(), "cut:" + cut_words(g.window));
    w.controller_->engine().set_channel_override(1, ChannelAttribute::Volume, 77);
    w.after_action(); turn(800);
    shot("songvalues-forced");
    return done("songvalues (its values are judged from the picture)");
}
}   // namespace

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) return not_run("no display");
    const std::string what = argc > 1 ? argv[1] : "";
    if (!std::set<std::string>{ "stats", "cancel", "first", "order", "setkeys", "boxes", "songvalues" }.count(what)) return not_run("name a check: stats, cancel, first, order, setkeys, boxes or songvalues");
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
    if (what != "cancel" && what != "first" && what != "setkeys") for (size_t i = 1; i < w.last_view_.output_items.size(); ++i) if (w.last_view_.output_items[i].find("(Sonivox)") != std::string::npos) output = static_cast<int>(i);
    w.controller_->select_output(output);
    w.controller_->open_file(argv[2]);
    for (int i = 0; i < 200 && !(w.controller_->has_song() && !w.controller_->loading()); ++i) turn(50);
    if (!w.controller_->has_song()) { not_run("the file did not open"); _exit(2); }
    w.after_action();
    if (scale_wanted() != 100) { w.apply_scale(scale_wanted(), true); turn(500); }
    const int r = what == "stats" ? check_stats(w) : what == "cancel" ? check_cancel(w) : what == "first" ? check_first(w) : what == "order" ? check_order(w) : what == "setkeys" ? check_setkeys(w) : what == "boxes" ? check_boxes(w) : check_songvalues(w);
    std::fflush(stdout);
    _exit(r);
}
