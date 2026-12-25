// Test of "Adjust channels" on the Linux Channels page. The real page is opened with a recording output (no sound, no
// device); clicks and keys go through GTK's own event handling. Needs a display with a window manager: only under xvfb.
// Usage: channel_editor_gtk_check <song.mid> [--picture <file.png> <scale percent>]
// Exit 0: all passed; 1: a check failed; 2: could not run.
#include "companion.h"
#include "gtk_util.h"
#include "scrub_entry.h"
#include "midibn/app/channel_navigation.h"
#include "midibn/app/channel_session.h"
#include "midibn/app/ui_mappings.h"
#include <pango/pangocairo.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#define private public   // only for the page and the editor below: the test asks them where their parts are
#include "../frontends/gtk/channels_window.cpp"
#undef private

#include "linux_platform.h"
#include "midibn/null_output.h"

#include <cstdio>
#include <cstring>

using namespace midibn;
typedef midibn::ChannelAttribute Attr;

namespace {
int g_checks = 0, g_failures = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

posix::PosixFileSystem g_files;
std::unique_ptr<app::PlayerController> g_controller;
std::unique_ptr<gtkui::CompanionWindow> g_page;

void turn(int milliseconds)
{
    const gint64 end = g_get_monotonic_time() + milliseconds * 1000;
    do {
        for (int i = 0; i < 200 && gtk_events_pending(); ++i) gtk_main_iteration_do(FALSE);
        g_controller->pump();
        g_controller->refresh();
        if (g_page && g_page->alive()) g_page->on_refresh();
        g_usleep(5000);
    } while (g_get_monotonic_time() < end);
}
void wait_active(GtkWidget* window)
{
    for (int i = 0; i < 100 && !gtk_window_is_active(GTK_WINDOW(window)); ++i) turn(20);
}

gtkui::ChannelsWindow& page() { return *static_cast<gtkui::ChannelsWindow*>(g_page.get()); }
gtkui::ChannelEditorWindow& ed() { return *page().channel_editor_; }
bool is_open() { return page().channel_editor_ && page().channel_editor_->widget(); }
GtkWidget* box(int i) { return ed().fields_[i].entry; }
std::string shown(int i) { return gtk_entry_get_text(GTK_ENTRY(box(i))); }
int number(int channel, int which)   // Transpose, or one of Velocity's four numbers, as the engine has it
{
    const engine::ChannelNoteRule r = g_controller->engine().channel_note_rule(channel);
    return which == app::AdjustTranspose ? r.key_shift : app::channel_adjust_number(r.velocity, app::AdjustVelocity, which);
}
engine::ChannelRule rule(int channel, Attr a) { return g_controller->engine().channel_rule(channel, a); }
GtkWidget* focus() { return gtk_window_get_focus(GTK_WINDOW(ed().widget())); }
bool on_list() { return focus() && gtk_widget_is_ancestor(focus(), ed().list_); }
void choose(int value) { gtk_combo_box_set_active(GTK_COMBO_BOX(ed().list_), value); turn(40); }

void press(guint key, guint state = 0, GtkWidget* window = nullptr)
{
    if (!window) window = ed().widget();
    GdkEvent* e = gdk_event_new(GDK_KEY_PRESS);
    e->key.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(window)));
    e->key.keyval = key;
    e->key.state = state;
    e->key.send_event = TRUE;
    GdkKeymapKey* keys = nullptr;
    gint count = 0;
    if (gdk_keymap_get_entries_for_keyval(gdk_keymap_get_for_display(gdk_display_get_default()), key, &keys, &count) && count > 0) {
        e->key.hardware_keycode = static_cast<guint16>(keys[0].keycode);
        g_free(keys);
    }
    gdk_event_set_device(e, gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_display_get_default())));
    gtk_widget_event(window, e);
    gdk_event_free(e);
    turn((state & GDK_MOD1_MASK) != 0 ? 500 : 40);   // GTK presses a button a quarter of a second after its key
}
void type(int i, const char* text, bool enter = true)
{
    gtk_widget_grab_focus(box(i));
    gtk_entry_set_text(GTK_ENTRY(box(i)), text);
    if (enter) press(GDK_KEY_Return);
}
void mouse(GtkWidget* w, GdkEventType kind, int button, double x, double y, guint state)
{
    GdkEvent* e = gdk_event_new(kind);
    GdkWindow* at = gtk_widget_get_window(w);
    gint ox = 0, oy = 0;
    gdk_window_get_origin(at, &ox, &oy);
    if (kind == GDK_MOTION_NOTIFY) {
        e->motion.window = GDK_WINDOW(g_object_ref(at));
        e->motion.x = x; e->motion.y = y; e->motion.x_root = ox + x; e->motion.y_root = oy + y; e->motion.state = state;
    }
    else {
        e->button.window = GDK_WINDOW(g_object_ref(at));
        e->button.button = static_cast<guint>(button);
        e->button.x = x; e->button.y = y; e->button.x_root = ox + x; e->button.y_root = oy + y; e->button.state = state;
    }
    gdk_event_set_device(e, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())));
    gtk_widget_event(w, e);
    gdk_event_free(e);
}
void drag(int i, int pixels)
{
    GtkWidget* w = box(i);
    mouse(w, GDK_BUTTON_PRESS, 1, 10, 8, 0);
    for (int k = 1; k <= 4; ++k) mouse(w, GDK_MOTION_NOTIFY, 0, 10 + pixels * k / 4, 8, GDK_BUTTON1_MASK);
    mouse(w, GDK_BUTTON_RELEASE, 1, 10 + pixels, 8, GDK_BUTTON1_MASK);
    turn(40);
}
void middle(int row, int column)
{
    const GdkRectangle c = page().cell_rect(row, column);
    mouse(page().area_, GDK_BUTTON_PRESS, 2, c.x + c.width / 2, c.y + c.height / 2, 0);
    mouse(page().area_, GDK_BUTTON_RELEASE, 2, c.x + c.width / 2, c.y + c.height / 2, GDK_BUTTON2_MASK);
    turn(60);
}
bool at(int row, int value) { return is_open() && ed().channels() == 1u << row && ed().value() == value && gtk_combo_box_get_active(GTK_COMBO_BOX(ed().list_)) == value; }
bool pick(int i, const char* label)   // from the box's list, without showing it
{
    GtkWidget* menu = gtkui::build_common_menu(box(i));
    if (!menu) return false;
    bool found = false;
    GList* children = gtk_container_get_children(GTK_CONTAINER(menu));
    for (GList* c = children; c && !found; c = c->next) {
        const char* text = GTK_IS_SEPARATOR_MENU_ITEM(c->data) ? nullptr : gtk_menu_item_get_label(GTK_MENU_ITEM(c->data));
        if (text && !std::strcmp(text, label)) { found = true; gtk_menu_item_activate(GTK_MENU_ITEM(c->data)); }
    }
    g_list_free(children);
    turn(40);
    return found;
}
void channel(int number_shown) { gtk_button_clicked(GTK_BUTTON(ed().channel_[number_shown - 1])); turn(40); }
void open_editor()
{
    gtk_button_clicked(GTK_BUTTON(page().channel_editor_button_));
    turn(200);
    if (is_open()) wait_active(ed().widget());
}
void rows_fit(const std::string& when)
{
    GtkAdjustment* v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page().scroll_));
    int w = 0, h = 0, top = 0;
    gtk_window_get_size(GTK_WINDOW(g_page->widget()), &w, &h);
    gtk_widget_get_preferred_height(page().channel_editor_button_, nullptr, &top);
    check(gtk_adjustment_get_page_size(v) >= page().content_h_, "all 16 rows are in view " + when + ": " + std::to_string(static_cast<int>(gtk_adjustment_get_page_size(v))) + " of " +
        std::to_string(page().content_h_) + " pixels (window " + std::to_string(w) + "x" + std::to_string(h) + ", content " + std::to_string(page().content_w_) + " wide, button " + std::to_string(top) +
        " high, text " + std::to_string(gtk_widget_get_allocated_height(page().explanation_)) + ")");
}
std::string name_of(GtkWidget* entry)
{
    AtkRelationSet* set = atk_object_ref_relation_set(gtk_widget_get_accessible(entry));
    AtkRelation* r = atk_relation_set_get_relation_by_type(set, ATK_RELATION_LABELLED_BY);
    std::string name;
    if (r && atk_relation_get_target(r)->len > 0) {
        const char* n = atk_object_get_name(ATK_OBJECT(g_ptr_array_index(atk_relation_get_target(r), 0)));
        name = n ? n : "";
    }
    g_object_unref(set);
    return name;
}

bool save_screen(const std::string& file, bool editor_only)
{
    GdkRectangle all = {}, e = {};
    gdk_window_get_frame_extents(gtk_widget_get_window(ed().widget()), &e);
    gdk_window_get_frame_extents(gtk_widget_get_window(g_page->widget()), &all);
    if (editor_only) all = e;
    else gdk_rectangle_union(&all, &e, &all);
    GdkWindow* root = gdk_get_default_root_window();
    const GdkRectangle screen = { 0, 0, gdk_window_get_width(root), gdk_window_get_height(root) };
    if (!gdk_rectangle_intersect(&all, &screen, &all)) return false;
    GdkPixbuf* p = gdk_pixbuf_get_from_window(root, all.x, all.y, all.width, all.height);
    const bool ok = p && gdk_pixbuf_save(p, file.c_str(), "png", nullptr, nullptr);
    if (p) g_object_unref(p);
    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2 || !g_file_test(argv[1], G_FILE_TEST_IS_REGULAR)) { std::printf("ADJUST CHANNELS GTK CHECK: NOT RUN (no song file)\n"); return 2; }
    const char* picture = argc >= 5 && !std::strcmp(argv[2], "--picture") ? argv[3] : nullptr;
    const int scale = picture ? std::atoi(argv[4]) : 100;
    if (!gtk_init_check(&argc, &argv)) { std::printf("ADJUST CHANNELS GTK CHECK: NOT RUN (no display)\n"); return 2; }
    std::shared_ptr<platform::RecordingMidiOutput> output = std::make_shared<platform::RecordingMidiOutput>();
    app::PlayerEnvironment env;
    env.services = std::make_shared<posix::PosixEngineServices>();
    env.files = &g_files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Recording device"; return d; };
    env.create_winmm = [output] { return std::shared_ptr<platform::MidiOutput>(output); };
    env.create_kdmapi = [output] { return std::shared_ptr<platform::MidiOutput>(output); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.wake_ui = [] {};
    g_controller.reset(new app::PlayerController(env));
    g_controller->open_file(argv[1]);
    for (int i = 0; i < 1000 && !g_controller->has_song(); ++i) turn(10);
    if (!g_controller->has_song()) { std::printf("ADJUST CHANNELS GTK CHECK: NOT RUN (the song did not load)\n"); return 2; }
    gtkui::ScaleStyle::instance().set_percent(scale);
    gtkui::CompanionHost host;
    host.controller = g_controller.get();
    host.request_refresh = [] {};
    std::vector<int> helps;
    host.show_help = [&helps](int topic) { helps.push_back(topic); };
    g_page = gtkui::create_channels_window(host);
    if (!g_page) { std::printf("ADJUST CHANNELS GTK CHECK: NOT RUN (the page did not open)\n"); return 2; }
    turn(500);
    engine::PlaybackEngine& engine = g_controller->engine();

    if (picture) {
        open_editor();
        if (!is_open()) { std::printf("ADJUST CHANNELS GTK CHECK: picture FAILED (no editor)\n"); return 1; }
        ed().close();
        g_controller->play_clicked();   // the page grows when playing starts, so the window is opened after that
        turn(1200);
        middle(2, app::ColVolume);
        if (!is_open()) { std::printf("ADJUST CHANNELS GTK CHECK: picture FAILED (no window)\n"); return 1; }
        type(app::AdjustScale, "60");
        type(app::AdjustTranspose, "12");
        channel(1);   // channels 1 and 3 differ now
        turn(400);
        const std::string file = picture;
        const bool saved = save_screen(file, false) && save_screen(file + ".editor.png", true);
        std::printf("ADJUST CHANNELS GTK CHECK: picture %s\n", saved ? "saved" : "FAILED");
        g_page->close();
        return saved ? 0 : 1;
    }

    // ---- the page has room for all 16 rows under the row with the button, also after playing made its columns wider
    rows_fit("at first");
    g_controller->play_clicked();
    turn(1200);
    g_controller->stop_clicked();
    turn(300);
    rows_fit("after playing");

    // ---- opening
    page().set_current(2, app::ColVolume);
    check(!is_open(), "closed at first");
    check(!std::strcmp(gtk_button_get_label(GTK_BUTTON(page().channel_editor_button_)), "Adjust channels"), "the button's name");
    open_editor();
    if (!is_open()) { check(false, "the button opens the editor"); std::printf("ADJUST CHANNELS GTK CHECK: FAIL (%d checks, %d failures)\n", g_checks, g_failures); return 1; }
    GtkWidget* first = ed().widget();
    check(!gtk_window_get_modal(GTK_WINDOW(first)) && GTK_WIDGET(gtk_window_get_transient_for(GTK_WINDOW(first))) == g_page->widget(), "a tool window over the page that blocks nothing");
    check(!std::strcmp(gtk_window_get_title(GTK_WINDOW(first)), "Adjust channels"), "title");
    check(ed().channels() == 1u << 2, "starts with the current row's channel");
    check(gtk_window_is_active(GTK_WINDOW(first)), "the editor has the keyboard after opening");
    open_editor();
    check(ed().widget() == first, "a second press brings the same window forward");
    for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
        check(name_of(box(i)) == app::channel_adjust_info(app::AdjustVelocity, i).label, "a screen reader's name of box " + std::to_string(i) + ": " + name_of(box(i)));
        check(shown(i) == app::channel_adjust_text(i, app::channel_adjust_info(app::AdjustVelocity, i).unchanged), "start value of box " + std::to_string(i) + ": " + shown(i));
    }
    check(name_of(ed().list_) == "Value", "a screen reader's name of the list: " + name_of(ed().list_));
    check(at(2, app::AdjustVelocity), "the list starts with Velocity");
    std::string names;
    for (int v = 0; v < app::kChannelAdjustValueCount; ++v) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(ed().list_), v);
        gchar* text = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ed().list_));
        names += std::string(text ? text : "?") + ";";
        g_free(text);
    }
    check(names == "Velocity;Volume;Expression;Pan;Pitch bend;Aftertouch;", "the list: " + names);
    choose(app::AdjustVelocity);

    // ---- typing, on one channel
    type(app::AdjustScale, "80");
    check(number(2, app::AdjustScale) == 80 && number(3, app::AdjustScale) == 100, "Enter applies the number to the chosen channel only");
    type(app::AdjustScale, "300");
    check(number(2, app::AdjustScale) == 80 && shown(app::AdjustScale) == "80%", "a number out of range is not taken");
    type(app::AdjustShift, "\xE2\x88\x92" "10");
    check(number(2, app::AdjustShift) == -10, "the typographic minus sign is read");
    type(app::AdjustTranspose, "7", false);
    press(GDK_KEY_Escape);
    check(is_open() && number(2, app::AdjustTranspose) == 0 && shown(app::AdjustTranspose) == "0", "Escape undoes the typing and keeps the window");
    type(app::AdjustTranspose, "5", false);
    press(GDK_KEY_Tab);
    check(number(2, app::AdjustTranspose) == 5, "leaving the box applies what was typed");
    type(app::AdjustTranspose, "0");

    // ---- several channels
    channel(4);
    check(ed().channels() == 0xC && shown(app::AdjustScale).empty() && shown(app::AdjustTranspose) == "0", "a box is empty where the channels differ");
    type(app::AdjustScale, "");
    check(number(2, app::AdjustScale) == 80 && number(3, app::AdjustScale) == 100, "an empty box left alone changes nothing");
    drag(app::AdjustScale, 20);
    check(number(2, app::AdjustScale) == 90 && number(3, app::AdjustScale) == 90 && shown(app::AdjustScale) == "90%",
        "a drag starts from the first channel's number and changes both: " + std::to_string(number(2, app::AdjustScale)) + ", " + std::to_string(number(3, app::AdjustScale)) + ", " + shown(app::AdjustScale));
    check(number(2, app::AdjustShift) == -10 && number(3, app::AdjustShift) == 0, "the other numbers stay as each channel has them");
    gtk_widget_grab_focus(box(app::AdjustShift));
    press(GDK_KEY_Up);
    check(number(2, app::AdjustShift) == -9 && number(3, app::AdjustShift) == -9, "Up in an empty box starts from the first channel's number");
    check(pick(app::AdjustScale, "50%") && number(2, app::AdjustScale) == 50 && number(3, app::AdjustScale) == 50, "a value from the list");
    channel(3);
    type(app::AdjustMinimum, "60");
    channel(3);
    check(shown(app::AdjustMinimum).empty(), "Minimum differs");
    type(app::AdjustMaximum, "50");
    check(number(2, app::AdjustMaximum) == 127 && number(3, app::AdjustMaximum) == 127, "Maximum cannot go below Minimum on any chosen channel");
    type(app::AdjustMaximum, "70", false);
    channel(4);
    check(number(2, app::AdjustMaximum) == 70 && number(3, app::AdjustMaximum) == 70 && ed().channels() == 4, "a number being typed belongs to the channels chosen until then");

    // ---- none, all
    channel(3);
    check(ed().channels() == 0 && !gtk_widget_get_sensitive(box(0)) && shown(0).empty(), "no channel: grey, empty boxes");
    press(GDK_KEY_a, GDK_MOD1_MASK);
    check(ed().channels() == 0xFFFF && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ed().channel_[15])), "Alt+A takes all channels");
    type(app::AdjustTranspose, "-12");
    bool every = true;
    for (int c = 0; c < 16; ++c) every = every && number(c, app::AdjustTranspose) == -12;
    check(every, "a change goes to all 16 channels");
    for (int c = 0; c < 16; ++c) engine.set_channel_note_rule(c, engine::ChannelNoteRule());
    turn(60);
    check(shown(app::AdjustTranspose) == "0" && shown(app::AdjustScale) == "100%", "a change made elsewhere is shown");
    gtk_button_clicked(GTK_BUTTON(ed().all_));
    turn(40);
    check(ed().channels() == 0, "All pressed again takes none");
    check(page().current_row_ == 2 && page().session_->selection().mask() == 0, "the page's own row and selection are untouched");

    // ---- keys
    channel(1);
    gtk_widget_grab_focus(ed().channel_[0]);
    press(GDK_KEY_Right);
    check(focus() == ed().channel_[1], "the arrow keys move between the channels");
    press(GDK_KEY_Tab);
    check(focus() == ed().all_, "Tab leaves the channels for All");
    for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
        if (i == app::AdjustScale) { press(GDK_KEY_Tab); check(on_list(), "Tab goes to the list between Transpose and Scale"); }
        press(GDK_KEY_Tab);
        check(focus() == box(i), "Tab goes to box " + std::to_string(i));
    }
    press(GDK_KEY_Tab);
    check(focus() == ed().channel_[1], "Tab goes from the last box back to the channel last used");
    press(GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
    check(focus() == box(app::kChannelAdjustNumberCount - 1), "Shift+Tab goes back");
    for (int i = 0; i < 4; ++i) press(GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
    check(on_list(), "Shift+Tab reaches the list");

    // ---- F1: Help at the Channels topic, from the window (also while typing: the number stays) and from the page
    type(app::AdjustShift, "3", false);
    press(GDK_KEY_F1);
    check(helps == std::vector<int>(1, static_cast<int>(app::HelpTopic::Channels)) && is_open() && shown(app::AdjustShift) == "3", "F1 opens Help at Channels and leaves the typing alone");
    press(GDK_KEY_Escape);
    press(GDK_KEY_F1, 0, g_page->widget());
    check(helps == std::vector<int>(2, static_cast<int>(app::HelpTopic::Channels)), "F1 on the page opens Help at Channels");
    press(GDK_KEY_F2, 0, ed().widget());
    check(helps.size() == 2, "another key opens no Help");

    // ---- every value of the list, with a middle click on the page
    struct Column { int column, value; Attr attribute; };
    const Column columns[] = { { app::ColVolume, app::AdjustVolume, Attr::Volume }, { app::ColExpression, app::AdjustExpression, Attr::Expression },
        { app::ColPan, app::AdjustPan, Attr::Pan }, { app::ColBend, app::AdjustPitchBend, Attr::PitchBend }, { app::ColAftertouch, app::AdjustAftertouch, Attr::Aftertouch } };
    int row = 6;
    for (const Column& c : columns) {
        middle(row, c.column);
        const std::string name = app::channel_adjust_value_name(c.value);
        check(at(row, c.value), "a middle click on a " + name + " cell moves the open window to that channel and value");
        check(page().current_row_ == row && page().current_column_ == c.column && page().session_->selection().empty() && !page().editor_visible(), name + ": the click opens no box and selects nothing");
        type(app::AdjustScale, "80");
        type(app::AdjustShift, "-5");
        type(app::AdjustMinimum, "10");
        type(app::AdjustMaximum, "100");
        const engine::ChannelRule r = rule(row, c.attribute);
        check(r.percent == 80 && r.shift == -5 && r.low == 10 && r.high == 100, name + ": the four numbers reach the engine");
        type(app::AdjustMaximum, "9");
        check(rule(row, c.attribute).high == 100 && shown(app::AdjustMaximum) == "100", name + ": Maximum below Minimum is refused");
        check(!engine.channel_note_rule(row).active(), name + ": the notes are left alone");
        ++row;
    }
    middle(6, app::ColVolume);
    check(at(6, app::AdjustVolume) && shown(app::AdjustScale) == "80%", "back on the first cell its numbers are shown");
    middle(3, app::ColKeysDown);
    check(at(3, app::AdjustVelocity), "Polyphony, where changed notes are shown: Velocity");
    middle(8, app::ColPan);
    middle(2, app::ColProgram);
    check(at(2, app::AdjustPan), "Program is not in the list: the channel only, the value stays");
    type(app::AdjustShift, "33", false);
    middle(5, app::ColVolume);
    check(rule(2, Attr::Pan).shift == 33 && at(5, app::AdjustVolume) && !rule(5, Attr::Volume).active(), "typed, then a middle click elsewhere: the number belongs to the cell before");
    type(app::AdjustShift, "-7", false);
    choose(app::AdjustExpression);
    check(rule(5, Attr::Volume).shift == -7 && at(5, app::AdjustExpression) && shown(app::AdjustShift) == "0", "typed, then another value chosen in the list: the number is kept");
    type(app::AdjustShift, "-8", false);
    press(GDK_KEY_v, GDK_MOD1_MASK);
    check(on_list() && rule(5, Attr::Expression).shift == -8, "Alt+V goes to the list, the typed number is kept");
    press(GDK_KEY_Down);
    check(at(5, app::AdjustPan) && shown(app::AdjustShift) == "0", "Down in the list takes the next value");
    choose(app::AdjustPitchBend);
    drag(app::AdjustShift, 20);
    check(rule(5, Attr::PitchBend).shift == 640, "a drag moves the pitch bend in larger steps: " + std::to_string(rule(5, Attr::PitchBend).shift));
    channel(12);
    choose(app::AdjustExpression);
    type(app::AdjustScale, "60");
    check(rule(5, Attr::Expression).percent == 60 && rule(11, Attr::Expression).percent == 60, "Expression on two channels at once");
    // a middle click on the page's own open box, while it shows a number and while it is typed in; and on the heading
    for (int typed = 0; typed < 2; ++typed) {
        const GdkRectangle c = page().cell_rect(9, app::ColVolume);
        mouse(page().area_, GDK_BUTTON_PRESS, 1, c.x + 5, c.y + 5, 0);
        if (typed) mouse(page().area_, GDK_BUTTON_RELEASE, 1, c.x + 5, c.y + 5, GDK_BUTTON1_MASK);
        else page().session_->editor().end_gesture();
        turn(40);
        check(page().editor_visible() && page().editor_typing_ == (typed != 0), "a left click still opens the page's box");
        ed().move_to(1, app::AdjustPan);
        mouse(page().editor_, GDK_BUTTON_PRESS, 2, 3, 3, 0);
        turn(60);
        check(at(9, app::AdjustVolume) && !page().editor_visible(), "a middle click on that box: the window goes to its cell, typed in: " + std::to_string(typed));
        engine.set_channel_override(9, Attr::Volume, engine::ChannelOverrideState::kAutoValue);
        turn(40);
    }
    mouse(page().area_, GDK_BUTTON_PRESS, 2, 60, 4, 0);
    turn(40);
    check(at(9, app::AdjustVolume), "a middle click on the headings does nothing");
    const GdkRectangle ruled = page().cell_rect(6, app::ColVolume);
    mouse(page().area_, GDK_BUTTON_PRESS, 3, ruled.x + ruled.width / 2, ruled.y + ruled.height / 2, 0);
    turn(60);
    check(!rule(6, Attr::Volume).active() && at(9, app::AdjustVolume), "a right-click gives the value back to the song and leaves the window where it is");
    for (int c = 0; c < 16; ++c) for (const Column& k : columns) engine.set_channel_rule(c, k.attribute, engine::ChannelRule());
    middle(0, app::ColKeysDown);
    check(at(0, app::AdjustVelocity), "back to channel 1 and Velocity");

    // ---- size
    int w1 = 0, h1 = 0, w2 = 0, h2 = 0;
    gtk_window_get_size(GTK_WINDOW(ed().widget()), &w1, &h1);
    gtkui::ScaleStyle::instance().set_percent(150);
    g_page->on_scale_changed();
    turn(200);
    gtk_window_get_size(GTK_WINDOW(ed().widget()), &w2, &h2);
    check(w2 > w1 * 13 / 10 && h2 > h1 * 13 / 10, "the window follows the scale: " + std::to_string(w1) + "x" + std::to_string(h1) + " to " + std::to_string(w2) + "x" + std::to_string(h2));
    gtkui::ScaleStyle::instance().set_percent(100);
    g_page->on_scale_changed();
    for (int i = 0; i < 100 && (w2 != w1 || h2 != h1); ++i) { turn(20); gtk_window_get_size(GTK_WINDOW(ed().widget()), &w2, &h2); }
    check(w2 == w1 && h2 == h1, "and back: " + std::to_string(w2) + "x" + std::to_string(h2) + " instead of " + std::to_string(w1) + "x" + std::to_string(h1));

    // large letters, then small ones: as large as a window opened at that scale
    for (int to : { 200, 50 }) {
        gtkui::ScaleStyle::instance().set_percent(to);
        g_page->on_scale_changed();
        turn(700);
        int list1 = 0, list2 = 0, a = 0, b = 0, c = 0, d = 0;
        gtk_window_get_size(GTK_WINDOW(ed().widget()), &a, &b);
        gtk_widget_get_preferred_width(ed().list_, nullptr, &list1);
        const uint16_t channels = ed().channels();
        const int value = ed().value();
        ed().close();
        page().open_channel_editor();
        turn(300);
        gtk_window_get_size(GTK_WINDOW(ed().widget()), &c, &d);
        gtk_widget_get_preferred_width(ed().list_, nullptr, &list2);
        ed().move_to(channels, value);
        turn(100);
        const std::string sizes = std::to_string(a) + "x" + std::to_string(b) + ", list " + std::to_string(list1) + "; opened there: " + std::to_string(c) + "x" + std::to_string(d) + ", list " + std::to_string(list2);
        std::printf("scale changed to %d: %s\n", to, sizes.c_str());
        check(a == c && b == d && list1 == list2, "scale changed to " + std::to_string(to) + ": " + sizes);
    }
    gtkui::ScaleStyle::instance().set_percent(100);
    g_page->on_scale_changed();
    turn(700);

    // ---- the page stays usable: a right-click releases a forced value at once, with no question
    engine.set_channel_override(4, Attr::Volume, 90);
    turn(100);
    const GdkRectangle cell = page().cell_rect(4, app::ColVolume);
    mouse(page().area_, GDK_BUTTON_PRESS, 3, cell.x + cell.width / 2, cell.y + cell.height / 2, 0);
    turn(100);
    check(engine.channel_override(4, Attr::Volume) == engine::ChannelOverrideState::kAutoValue && !gtk_menu_get_for_attach_widget(page().area_),
        "a right-click on the page releases at once");

    // ---- closing
    type(app::AdjustScale, "70");
    type(app::AdjustScale, "75", false);
    GdkEvent* del = gdk_event_new(GDK_DELETE);
    del->any.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(ed().widget())));
    gtk_main_do_event(del);
    gdk_event_free(del);
    turn(100);
    check(!is_open() && g_page->alive() && number(0, app::AdjustScale) == 75, "the close button keeps what was typed and leaves the page open");
    open_editor();
    check(at(4, app::AdjustVelocity), "opens again, with the page's present row");
    press(GDK_KEY_Escape);
    check(!is_open(), "Escape closes the editor");
    middle(7, app::ColPan);
    check(at(7, app::AdjustPan), "a middle click opens the window on that channel and value");
    g_page->close();
    check(!g_page->alive() && !page().channel_editor_, "closing the page closes the editor");
    turn(50);
    g_page.reset();
    turn(50);
    std::printf("ADJUST CHANNELS GTK CHECK: %s (%d checks, %d failures)\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
