// LINUXGAPS: the GTK player's Open MIDI folder, device lists, typed channel number and MIDI In window against the Windows ones. Linked with
// the player's own window objects (all but main.o), run under Xvfb. The ALSA sequencer is a stand-in in this file: no real port is touched.
//   gtk_gaps_check folder FILE SETTINGS        Open MIDI starts in the folder used last
//   gtk_gaps_check folder-start FILE SETTINGS  ... also after a new start (run after "folder" with the same SETTINGS)
//   gtk_gaps_check plug                        a device plugged in or out changes the output list and an open MIDI In window by itself
//   gtk_gaps_check quiet                       the program's own ports bring no new look at the lists
//   gtk_gaps_check capacity FILE               a typed channel number in Track routing counts shortly after the last key
//   gtk_gaps_check midiin                      the MIDI In window stays open while its boxes are ticked
//   gtk_gaps_check drop FILE                   what cannot be opened is said in place of the file name, for 8 seconds; the song stays
//   gtk_gaps_check soundfont FILE              soundfonts dropped on the synth window (GAPS_FONT: a good one; MIDIBN_SYNTHS_INI: a new file)
//   gtk_gaps_check damaged SETTINGS            a damaged settings file is copied beside itself before it is replaced, and the window says so
//   gtk_gaps_check slider FILE, number FILE    a drag of the rate slider or of its number restarts playback once, at its end
//   gtk_gaps_check presets FILE SETTINGS       the Channels window's presets: save, release, apply, add, manage, import and export; kept in SETTINGS
//   gtk_gaps_check presets-start FILE SETTINGS ... also after a new start (run after "presets" with the same SETTINGS)
//   gtk_gaps_check songvalues FILE             "Show song values" gives a row with a forced value a second line, and takes it away
//   gtk_gaps_check lost FILE                   the sound card goes away under each built-in synth: the main window says so, with its explanation, until it is back
//                                              or another output is chosen. The sound card is a stand-in too: no real one is opened.
//                                              GAPS_SCALE=50 sets the Application scale, GAPS_MIDI_IN=1 adds MIDI In's figures to the same line,
//                                              GAPS_SYNTH_PICTURE=file.png takes a picture of the whole synth page meanwhile
//   gtk_gaps_check pages FILE SETTINGS         pictures of the menus, message boxes and tooltips into the folder GAPS_PAGES, at the scale GAPS_SCALE;
//                                              fails when one is missing, or when a tooltip's lines touch at 50 %
//   gtk_gaps_check rescale FILE SETTINGS       windows that are open while the Application scale changes get the size they have when opened at that scale
//   gtk_gaps_check boxes|light FILE SETTINGS   the number boxes with - and + at every scale; the LIMIT/CLIP light by keyboard, and its frame
//   gtk_gaps_check tips FILE SETTINGS          the tooltips of Track routing (each cell), Analysis (the graph) and the synth page, drawn into GAPS_PAGES
//   gtk_gaps_check pointer FILE SETTINGS       where the main window's tooltips open with the pointer
//   gtk_gaps_check saved FILE SETTINGS         the synth window opens with the size (GAPS_WANT=560x720) that MIDIBN_SYNTHS_INI holds from an earlier run
// Exit code: 0 pass, 1 fail, 2 could not run. With -DGAPS_BEFORE it builds against the player before these changes (no MIDI In window).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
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
#include <alsa/asoundlib.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <gtk/gtk.h>
#define private public
#include "main_window.h"
#undef private
#include "synth_page.h"
#include "fm_page.h"
#include "gtk_util.h"
#include "midibn/app/channel_session.h"
#if __has_include("channel_preset_dialogs.h")
#include "channel_preset_dialogs.h"
#define GAPS_PRESETS 1
#endif

using namespace midibn;
using namespace midibn::gtkui;

// ---- the stand-in sequencer
namespace {
struct FakePort { int client; std::string name; bool own; };
std::vector<FakePort> g_ports;
int g_event = -1, g_lists = 0;
void announce() { const uint64_t one = 1; if (::write(g_event, &one, 8) != 8) std::printf("eventfd\n"); }
}
extern "C" {
int snd_seq_open(snd_seq_t** h, const char*, int, int) { *h = reinterpret_cast<snd_seq_t*>(&g_ports); return 0; }
int snd_seq_close(snd_seq_t*) { return 0; }
int snd_seq_set_client_name(snd_seq_t*, const char*) { return 0; }
int snd_seq_client_id(snd_seq_t*) { return 200; }
int snd_seq_set_client_pool_input(snd_seq_t*, size_t) { return 0; }
int snd_seq_set_input_buffer_size(snd_seq_t*, size_t) { return 0; }
int snd_seq_create_simple_port(snd_seq_t*, const char*, unsigned, unsigned) { return 0; }
int snd_seq_connect_from(snd_seq_t*, int, int, int) { return 0; }
int snd_seq_poll_descriptors(snd_seq_t*, struct pollfd* p, unsigned, short) { p->fd = g_event; return 1; }
int snd_seq_event_input(snd_seq_t*, snd_seq_event_t**) { uint64_t n; if (::read(g_event, &n, 8) == 8) return -ENOSPC; return -EAGAIN; }
int snd_seq_query_next_client(snd_seq_t*, snd_seq_client_info_t* c)
{
    const int now = snd_seq_client_info_get_client(c);
    if (now < 0) ++g_lists;
    for (const FakePort& p : g_ports) if (p.client > now) { snd_seq_client_info_set_client(c, p.client); snd_seq_client_info_set_name(c, p.name.c_str()); return 0; }
    return -ENOENT;
}
int snd_seq_query_next_port(snd_seq_t*, snd_seq_port_info_t* q)
{
    if (static_cast<unsigned char>(snd_seq_port_info_get_port(q)) != 255) return -ENOENT;   // -1 is kept in one byte
    for (const FakePort& p : g_ports) if (p.client == snd_seq_port_info_get_client(q)) {
        snd_seq_port_info_set_port(q, 0);
        snd_seq_port_info_set_name(q, p.name.c_str());
        snd_seq_port_info_set_capability(q, SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE);
        snd_seq_port_info_set_type(q, SND_SEQ_PORT_TYPE_MIDI_GENERIC);
        return 0;
    }
    return -ENOENT;
}
int snd_seq_client_info_get_pid(const snd_seq_client_info_t* c)
{
    for (const FakePort& p : g_ports) if (p.client == snd_seq_client_info_get_client(c) && p.own) return ::getpid();
    return -1;
}
}

// ---- the stand-in sound card: takes sound at its own speed; while g_unplugged it fails as a card pulled out does
namespace {
std::atomic<bool> g_unplugged{ false };
std::atomic<int> g_card_opens{ 0 }, g_card_refused{ 0 };
struct Card { long buffer = 0, rate = 48000, written = 0; bool running = false; std::chrono::steady_clock::time_point since; } g_card;   // one at a time
std::mutex g_card_lock;
long card_room()
{
    if (!g_card.running) return g_card.buffer - g_card.written;
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_card.since).count();
    const long played = static_cast<long>(s * static_cast<double>(g_card.rate));
    if (played > g_card.written) { g_card.written = 0; g_card.since = std::chrono::steady_clock::now(); return g_card.buffer; }   // ran dry (busy PC): goes on
    return g_card.buffer - (g_card.written - played);
}
}
extern "C" {
int snd_pcm_open(snd_pcm_t** h, const char*, snd_pcm_stream_t, int)
{
    if (g_unplugged) { ++g_card_refused; return -ENOENT; }
    std::lock_guard<std::mutex> g(g_card_lock);
    g_card = Card();
    ++g_card_opens;
    *h = reinterpret_cast<snd_pcm_t*>(&g_card);
    return 0;
}
int snd_pcm_close(snd_pcm_t*) { return 0; }
int snd_pcm_drop(snd_pcm_t*) { return 0; }
int snd_pcm_set_params(snd_pcm_t*, snd_pcm_format_t, snd_pcm_access_t, unsigned, unsigned rate, int, unsigned us)
{
    std::lock_guard<std::mutex> g(g_card_lock);
    g_card.rate = static_cast<long>(rate);
    g_card.buffer = static_cast<long>(static_cast<double>(rate) * us / 1e6);
    return 0;
}
int snd_pcm_get_params(snd_pcm_t*, snd_pcm_uframes_t* b, snd_pcm_uframes_t* p)
{
    std::lock_guard<std::mutex> g(g_card_lock);
    *b = static_cast<snd_pcm_uframes_t>(g_card.buffer); *p = *b / 4;
    return 0;
}
int snd_pcm_sw_params_current(snd_pcm_t*, snd_pcm_sw_params_t*) { return -EINVAL; }
int snd_pcm_hw_params_current(snd_pcm_t*, snd_pcm_hw_params_t*) { return -EINVAL; }
int snd_pcm_info(snd_pcm_t*, snd_pcm_info_t*) { return -EINVAL; }
snd_pcm_state_t snd_pcm_state(snd_pcm_t*) { std::lock_guard<std::mutex> g(g_card_lock); return g_card.running ? SND_PCM_STATE_RUNNING : SND_PCM_STATE_PREPARED; }
int snd_pcm_start(snd_pcm_t*) { std::lock_guard<std::mutex> g(g_card_lock); g_card.running = true; g_card.since = std::chrono::steady_clock::now(); return 0; }
int snd_pcm_recover(snd_pcm_t*, int e, int) { return e; }
snd_pcm_sframes_t snd_pcm_avail_update(snd_pcm_t*) { std::lock_guard<std::mutex> g(g_card_lock); return g_unplugged ? -ENODEV : card_room(); }
int snd_pcm_wait(snd_pcm_t*, int ms) { if (g_unplugged) return -ENODEV; std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 5))); return 1; }
snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t*, const void*, snd_pcm_uframes_t n)
{
    std::lock_guard<std::mutex> g(g_card_lock);
    if (g_unplugged) return -ENODEV;
    const long take = std::min(card_room(), static_cast<long>(n));
    if (take <= 0) return -EAGAIN;
    g_card.written += take;
    return take;
}
}

namespace {
void turn(int ms)
{
    const gint64 end = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < end) { while (gtk_events_pending()) gtk_main_iteration(); g_usleep(2000); }
}
int verdict(bool ok, const std::string& what) { std::printf("GAPS %s: %s\n", ok ? "PASS" : "FAIL", what.c_str()); std::fflush(stdout); return ok ? 0 : 1; }
int not_run(const std::string& why) { std::printf("GAPS NOT RUN: %s\n", why.c_str()); std::fflush(stdout); return 2; }
void walk(GtkWidget* w, const std::function<void(GtkWidget*)>& f)
{
    f(w);
    if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), +[](GtkWidget* c, gpointer d) { walk(c, *static_cast<const std::function<void(GtkWidget*)>*>(d)); }, const_cast<std::function<void(GtkWidget*)>*>(&f));
}
GtkWidget* box_starting(GtkWidget* root, const std::string& text)
{
    GtkWidget* r = nullptr;
    walk(root, [&](GtkWidget* w) { if (!r && GTK_IS_CHECK_BUTTON(w)) { const gchar* t = gtk_button_get_label(GTK_BUTTON(w)); if (t && std::string(t).compare(0, text.size(), text) == 0) r = w; } });
    return r;
}
GtkWidget* named(GtkWidget* root, const char* name, GType type)
{
    GtkWidget* r = nullptr;
    walk(root, [&](GtkWidget* w) {
        const gchar* n = atk_object_get_name(gtk_widget_get_accessible(w));
        if (!r && n && std::strcmp(n, name) == 0 && G_TYPE_CHECK_INSTANCE_TYPE(w, type)) r = w;
    });
    return r;
}
std::string contents(const std::string& path) { std::ifstream in(path, std::ios::binary); std::stringstream s; s << in.rdbuf(); return s.str(); }
// A mouse event at `x` pixels from the left of the widget's own input window, through GTK's own way of handing out events.
bool mouse(GtkWidget* w, GdkEventType type, double x)
{
    GdkWindow* win = nullptr;
    GList* l = gdk_window_get_children(gtk_widget_get_window(w));
    for (GList* i = l; i; i = i->next) { gpointer owner = nullptr; gdk_window_get_user_data(GDK_WINDOW(i->data), &owner); if (owner == w) win = GDK_WINDOW(i->data); }
    g_list_free(l);
    if (!win) return false;
    GdkEvent* e = gdk_event_new(type);
    e->any.window = GDK_WINDOW(g_object_ref(win));
    e->any.send_event = TRUE;
    int ox = 0, oy = 0;
    gdk_window_get_origin(win, &ox, &oy);
    const double y = gdk_window_get_height(win) / 2.0;
    const guint32 at = static_cast<guint32>(g_get_monotonic_time() / 1000);
    if (type == GDK_MOTION_NOTIFY) { e->motion.time = at; e->motion.x = x; e->motion.y = y; e->motion.x_root = ox + x; e->motion.y_root = oy + y; e->motion.state = GDK_BUTTON1_MASK; }
    else { e->button.time = at; e->button.x = x; e->button.y = y; e->button.x_root = ox + x; e->button.y_root = oy + y; e->button.button = 1; if (type == GDK_BUTTON_RELEASE) e->button.state = GDK_BUTTON1_MASK; }
    gdk_event_set_device(e, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_window_get_display(win))));
    gtk_main_do_event(e);
    gdk_event_free(e);
    return true;
}
// With GAPS_PICTURE set: the window as it is now, as a PNG file of that name (for looking at, no verdict).
void picture(GtkWidget* window, const char* variable = "GAPS_PICTURE")
{
    const char* to = std::getenv(variable);
    if (!to) return;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, gtk_widget_get_allocated_width(window), gtk_widget_get_allocated_height(window));
    cairo_t* c = cairo_create(s);
    gtk_widget_draw(window, c);
    cairo_destroy(c);
    if (cairo_surface_write_to_png(s, to) != CAIRO_STATUS_SUCCESS) std::printf("no picture\n");
    cairo_surface_destroy(s);
}
std::string outputs(MainWindow& w) { std::string s; for (const std::string& i : w.last_view_.output_items) s += i + "|"; return s; }
// Runs `drive` once, `ms` after a modal window's own loop has begun.
void later(int ms, std::function<void()> drive)
{
    g_timeout_add(ms, [](gpointer d) -> gboolean { auto* f = static_cast<std::function<void()>*>(d); (*f)(); delete f; return G_SOURCE_REMOVE; }, new std::function<void()>(std::move(drive)));
}
std::string folder_offered(MainWindow& w, const std::string& choose)
{
    std::string offered;
    later(1200, [&] {
        GtkWidget* d = tracked_modal_dialog();
        gchar* f = gtk_file_chooser_get_current_folder(GTK_FILE_CHOOSER(d));
        offered = f ? f : "(recently used)";
        g_free(f);
        if (choose.empty()) { gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL); return; }
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(d), choose.c_str());
        turn(800);
        gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    });
    w.choose_file();
    return offered;
}

// ---- the Channels window
GtkWidget* button_with(GtkWidget* root, const std::string& text)
{
    GtkWidget* r = nullptr;
    walk(root, [&](GtkWidget* w) { if (!r && GTK_IS_BUTTON(w)) { const gchar* t = gtk_button_get_label(GTK_BUTTON(w)); if (t && std::string(t).find(text) != std::string::npos) r = w; } });
    return r;
}
// Opens the menu of `button`, and returns the entry that begins with `text`.
GtkWidget* menu_line(GtkWidget* button, const std::string& text)
{
    gtk_button_clicked(GTK_BUTTON(button));
    turn(150);
    GtkWidget* r = nullptr;
    for (GList* m = gtk_menu_get_for_attach_widget(button); m; m = m->next)
        walk(GTK_WIDGET(m->data), [&](GtkWidget* w) { if (!r && GTK_IS_MENU_ITEM(w)) { const gchar* t = gtk_menu_item_get_label(GTK_MENU_ITEM(w)); if (t && std::string(t).compare(0, text.size(), text) == 0) r = w; } });
    return r;
}
bool choose(GtkWidget* button, const std::string& text)
{
    GtkWidget* item = menu_line(button, text);
    if (!item) return false;
    gtk_menu_shell_activate_item(GTK_MENU_SHELL(gtk_widget_get_parent(item)), item, TRUE);
    turn(250);
    return true;
}
int forced(MainWindow& w, int channel, ChannelAttribute a)
{
    auto snap = w.controller_->engine().channel_snapshot();
    return snap && (snap->channels[static_cast<size_t>(channel)].forced_attribute_mask & (1 << static_cast<int>(a))) != 0;
}
// The next modal box: types `text` when it has a line for it, then answers.
void answer(const std::string& text, int response)
{
    later(400, [text, response] {
        GtkWidget* d = tracked_modal_dialog();
        if (!d) return;
        GtkWidget* entry = nullptr;
        walk(d, [&](GtkWidget* x) { if (!entry && GTK_IS_ENTRY(x)) entry = x; });
        if (entry) gtk_entry_set_text(GTK_ENTRY(entry), text.c_str());
        gtk_dialog_response(GTK_DIALOG(d), response);
    });
}
int run_channels(MainWindow& w, const std::string& check, const std::string& file, const std::string& settings)
{
    w.controller_->open_file(file);
    w.after_action();
    for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
    w.open_channels();
    turn(400);
    if (!w.channels_window_) return not_run("no Channels window");
    GtkWidget* window = w.channels_window_->widget();
    engine::PlaybackEngine& engine = w.controller_->engine();
    const ChannelAttribute volume = ChannelAttribute::Volume, pan = ChannelAttribute::Pan;
    if (check == "songvalues") {
        GtkWidget *box = button_with(window, "how song values"), *area = nullptr;
        walk(window, [&](GtkWidget* x) { if (!area && G_OBJECT_TYPE(x) == GTK_TYPE_DRAWING_AREA) area = x; });
        if (!area) return not_run("no table");
        if (!box) return verdict(false, "no \"Show song values\" in the Channels window");
        auto height = [&] { turn(300); int h = 0; gtk_widget_get_size_request(area, nullptr, &h); return h; };
        const int plain = height();
        engine.set_channel_override(0, volume, 77);
        engine.set_channel_override(0, pan, 20);
        engine.set_channel_override(3, ChannelAttribute::Program, 40);
        w.after_action();
        const int with = height();
        picture(window);
        gtk_button_clicked(GTK_BUTTON(box));
        const int without = height();
        gtk_button_clicked(GTK_BUTTON(box));
        const int again = height();
        engine.set_channel_override(0, volume, INT32_MIN);
        engine.set_channel_override(0, pan, INT32_MIN);
        engine.set_channel_override(3, ChannelAttribute::Program, INT32_MIN);
        w.after_action();
        const int released = height();
        w.close_companions();
        w.open_channels();
        turn(300);
        GtkWidget* fresh = button_with(w.channels_window_->widget(), "how song values");
        const bool on = fresh && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fresh));
        return verdict(with > plain && without == plain && again == with && released == plain && on, "table height: nothing forced " + std::to_string(plain) + ", two rows with forced values " +
            std::to_string(with) + ", box off " + std::to_string(without) + ", on " + std::to_string(again) + ", released " + std::to_string(released) + ", on in a new window " + std::to_string(on));
    }
    GtkWidget* button = button_with(window, "resets ");
    if (!button) return verdict(false, "no Presets button in the Channels window");
    std::string wrong;
    if (check == "presets-start") {
        if (!choose(button, "Test two") || !forced(w, 0, volume)) wrong += " the preset is gone;";
        GtkWidget* mode = menu_line(button, "Applying a preset adds");
        if (!mode || !gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(mode))) wrong += " the mode is gone;";
        return verdict(wrong.empty(), "after a new start:" + (wrong.empty() ? std::string(" preset and mode are there") : wrong));
    }
#ifdef GAPS_PRESETS
    engine.set_channel_override(0, volume, 77);
    w.after_action();
    turn(200);
    answer("  Test one ", GTK_RESPONSE_OK);
    if (!choose(button, "Save current as")) wrong += " no Save current as;";
    if (contents(settings).find("Test one") == std::string::npos) wrong += " not saved;";
    if (!choose(button, "Release all forces") || forced(w, 0, volume)) wrong += " not released;";
    engine.set_channel_override(1, pan, 20);
    if (!choose(button, "Test one") || !forced(w, 0, volume) || forced(w, 1, pan)) wrong += " not applied, or the other value stayed;";
    if (!choose(button, "Applying a preset adds")) wrong += " no mode;";
    engine.set_channel_override(1, pan, 20);
    if (!choose(button, "Test one") || !forced(w, 0, volume) || !forced(w, 1, pan)) wrong += " adding released the other value;";
    if (!choose(button, "Mute all channels except 1")) wrong += " no built-in;";
    // the same name: Cancel keeps the old one, a built-in name is refused
    const std::string before = contents(settings);
    later(400, [] { if (GtkWidget* d = tracked_modal_dialog()) { answer("", GTK_RESPONSE_CANCEL); walk(d, [](GtkWidget* x) { if (GTK_IS_ENTRY(x)) gtk_entry_set_text(GTK_ENTRY(x), "Test one"); }); gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_OK); } });
    choose(button, "Save current as");
    turn(600);
    if (tracked_modal_dialog() || contents(settings) != before) wrong += " Cancel replaced the preset;";
    // Manage: rename, then the empty list after a delete
    std::vector<std::string> seen;
    later(400, [&] {
        GtkWidget* d = tracked_modal_dialog();
        if (!d) return;
        GtkWidget *rename = button_with(d, "ename"), *remove = button_with(d, "elete"), *list = named(d, "Saved presets", GTK_TYPE_LIST_BOX);
        if (rename && remove && list && gtk_widget_get_sensitive(rename)) seen.push_back("open");
        answer("Test two", GTK_RESPONSE_OK);
        gtk_button_clicked(GTK_BUTTON(rename));
        turn(200);
        if (contents(settings).find("Test two") != std::string::npos && contents(settings).find("Test one") == std::string::npos) seen.push_back("renamed");
        picture(d);
        answer("", GTK_RESPONSE_CANCEL);
        gtk_button_clicked(GTK_BUTTON(remove));
        if (contents(settings).find("Test two") != std::string::npos) seen.push_back("kept");
        gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CLOSE);
    });
    choose(button, "Manage");
    if (seen.size() != 3) wrong += " Manage: only " + std::to_string(seen.size()) + " of 3 steps;";
    // Export and import
    std::vector<app::ChannelPreset> list(2), back;
    list[0].name = "A"; list[1].name = "B"; list[1].set_value(2, volume, 5);
    const std::string to = settings + ".presets.txt";
    std::string told;
    bool opened = false;
    if (!presets::export_to(to, list) || !presets::import_from(to, back, told, opened) || !(back == list) || told != "2 presets added, 0 with the same name replaced.") wrong += " import after export: " + told;
    if (presets::export_to("/nowhere/x.txt", list)) wrong += " an export to nowhere counts as written;";
    if (presets::import_from("/nowhere/x.txt", back, told, opened) || opened || back.size() != 2) wrong += " a missing file counts as read;";
    if (presets::import_from(to, back, told, opened) == false || told != "0 presets added, 2 with the same name replaced.") wrong += " second import: " + told;
#endif
    return verdict(wrong.empty(), "save, release, apply, add, Cancel, manage, export, import:" + (wrong.empty() ? std::string(" all right") : wrong));
}

#ifdef GAPS_PRESETS
// ---- pictures of the menus, boxes and tooltips
struct Pages {
    std::string folder, missing;
    int made = 0;
    static cairo_surface_t* drawn(GtkWidget* w)
    {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
        cairo_t* c = cairo_create(s);
        cairo_set_source_rgb(c, 1, 1, 1);
        cairo_paint(c);
        gtk_widget_draw(w, c);
        cairo_destroy(c);
        return s;
    }
    void keep(cairo_surface_t* s, const std::string& name)
    {
        if (cairo_surface_write_to_png(s, (folder + "/" + name + ".png").c_str()) == CAIRO_STATUS_SUCCESS) ++made;
        else missing += " " + name;
        cairo_surface_destroy(s);
    }
    void take(GtkWidget* w, const std::string& name)
    {
        if (!w || !gtk_widget_get_mapped(w)) { missing += " " + name; return; }
        keep(drawn(gtk_widget_get_toplevel(w)), name);
    }
};
// The box that is open `ms` after now: its picture, then `drive` (may be empty), then the answer.
void look_at_box(Pages& p, const std::string& name, int response, std::function<void(GtkWidget*)> drive = {}, int ms = 500)
{
    later(ms, [&p, name, response, drive] {
        GtkWidget* d = tracked_modal_dialog();
        p.take(d, name);
        if (!d) return;
        if (drive) drive(d);
        if (tracked_modal_dialog() == d) gtk_dialog_response(GTK_DIALOG(d), response);
    });
}
GtkWidget* tooltip_window()
{
    GtkWidget* r = nullptr;
    GList* all = gtk_window_list_toplevels();
    for (GList* i = all; i; i = i->next) if (std::strcmp(G_OBJECT_TYPE_NAME(i->data), "GtkTooltipWindow") == 0) r = GTK_WIDGET(i->data);
    g_list_free(all);
    return r;
}
// Draws the tooltip of every widget of `window` that has one, under one another. They are GTK's own tooltip window and text, but shown from here:
// on the hidden display neither the pointer nor Ctrl+F1 brings them up (LINPICS).
// LINTIPS: also those a table or a drawing gives for a place in it (query-tooltip): every cell of the table, every 24th pixel of the drawing.
std::vector<std::pair<GtkWidget*, std::string>> tips_of(GtkWidget* window)
{
    std::vector<std::pair<GtkWidget*, std::string>> with;
    std::vector<GtkWidget*> asked;
    walk(window, [&](GtkWidget* w) {
        if (!gtk_widget_get_mapped(w) || !gtk_widget_get_child_visible(w)) return;
        gchar* t = gtk_widget_get_tooltip_text(w);
        if (t && *t) with.push_back({ w, t });
        else if (gtk_widget_get_has_tooltip(w) && (GTK_IS_TREE_VIEW(w) || GTK_IS_DRAWING_AREA(w))) asked.push_back(w);
        g_free(t);
    });
    for (GtkWidget* w : asked) {
        gboolean done = FALSE;
        g_signal_emit_by_name(w, "show-help", GTK_WIDGET_HELP_TOOLTIP, &done);   // GTK makes its tooltip object now
        gpointer object = g_object_get_data(G_OBJECT(gtk_widget_get_display(window)), "gdk-display-current-tooltip");
        auto ask = [&](int x, int y) {
            gboolean shown = FALSE;
            if (object) g_signal_emit_by_name(w, "query-tooltip", x, y, FALSE, object, &shown);
            std::string text;
            if (GtkWidget* tip = shown ? tooltip_window() : nullptr) walk(tip, [&](GtkWidget* l) { if (GTK_IS_LABEL(l)) text = gtk_label_get_text(GTK_LABEL(l)); });
            for (const auto& have : with) if (have.second == text) return;
            if (!text.empty()) with.push_back({ w, text });
        };
        if (GTK_IS_DRAWING_AREA(w)) {
            for (int y = 2; y < gtk_widget_get_allocated_height(w); y += 24) for (int x = 2; x < gtk_widget_get_allocated_width(w); x += 24) ask(x, y);
            continue;
        }
        GtkTreeModel* model = gtk_tree_view_get_model(GTK_TREE_VIEW(w));
        GList* columns = gtk_tree_view_get_columns(GTK_TREE_VIEW(w));
        for (int row = 0; row < gtk_tree_model_iter_n_children(model, nullptr) && row < 60; ++row) for (GList* c = columns; c; c = c->next) {
            GtkTreePath* path = gtk_tree_path_new_from_indices(row, -1);
            gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(w), path, nullptr, FALSE, 0, 0);
            turn(20);   // DROPLIN: with 0 the scrolling was often not finished, and only 9 to 41 of 84 texts were found
            GdkRectangle r;
            int x = 0, y = 0;
            gtk_tree_view_get_cell_area(GTK_TREE_VIEW(w), path, GTK_TREE_VIEW_COLUMN(c->data), &r);
            gtk_tree_view_convert_bin_window_to_widget_coords(GTK_TREE_VIEW(w), r.x + r.width / 2, r.y + r.height / 2, &x, &y);
            ask(x, y);
            gtk_tree_path_free(path);
        }
        g_list_free(columns);
    }
    return with;
}
void tooltips(Pages& p, GtkWidget* window, const std::string& name, std::string& touching)
{
    GdkDisplay* display = gtk_widget_get_display(window);   // the pointer out of the way: over a graph or a table GTK opens that one's tooltip in between
    gdk_device_warp(gdk_seat_get_pointer(gdk_display_get_default_seat(display)), gdk_display_get_default_screen(display), 1919, 1079);
    turn(700);
    const auto with = tips_of(window);
    std::vector<cairo_surface_t*> all;
    std::set<std::string> seen;
    gtk_window_present(GTK_WINDOW(window));
    int none = 0;
    bool told = false;
    for (const auto& tip_of : with) {
        GtkWidget* w = tip_of.first;
        const std::string& text = tip_of.second;
        if (!seen.insert(text).second) continue;
        if (std::getenv("GAPS_TEXTS")) std::printf("TIP %s | %s\n", name.c_str(), text.c_str());
        gboolean done = FALSE;   // GTK makes its tooltip window now
        g_signal_emit_by_name(w, "show-help", GTK_WIDGET_HELP_TOOLTIP, &done);
        gpointer object = g_object_get_data(G_OBJECT(gtk_widget_get_display(window)), "gdk-display-current-tooltip");
        GtkWidget* tip = tooltip_window();
        if (!tip || !object) { ++none; continue; }
        gtk_tooltip_set_text(GTK_TOOLTIP(object), text.c_str());
        gtk_widget_show(tip);
        turn(60);
        auto shows = [&] {
            std::string shown;
            walk(tip, [&](GtkWidget* l) { if (GTK_IS_LABEL(l)) shown = gtk_label_get_text(GTK_LABEL(l)); });
            return shown == text;
        };
        for (int again = 0; again < 8 && !shows(); ++again) {   // GTK put the text of the widget with the keyboard over it
            gtk_window_set_focus(GTK_WINDOW(window), nullptr);
            gtk_tooltip_set_text(GTK_TOOLTIP(object), text.c_str());
            gtk_widget_show(tip);
            turn(60);
        }
        walk(tip, [&](GtkWidget* l) {
            if (!GTK_IS_LABEL(l) || !gtk_widget_get_mapped(l)) return;
            PangoLayout* layout = gtk_label_get_layout(GTK_LABEL(l));
            int height = 0;
            pango_layout_get_pixel_size(layout, nullptr, &height);
            const int lines = pango_layout_get_line_count(layout);
            GdkRectangle screen;
            gdk_monitor_get_workarea(gdk_display_get_monitor(gtk_widget_get_display(tip), 0), &screen);
            gchar* own = gtk_widget_get_tooltip_text(w);   // (Analysis changes its text while it works the graph out)
            const std::string shown = gtk_label_get_text(GTK_LABEL(l)), now = own ? own : "";
            g_free(own);
            if (shown != text && shown != now) std::printf("tooltips: wanted \"%s\", shown \"%s\", now \"%s\"\n", text.c_str(), shown.c_str(), now.c_str());
            if ((shown != text && shown != now) || pango_layout_is_ellipsized(layout) || gtk_widget_get_allocated_height(tip) > screen.height || gtk_widget_get_allocated_width(tip) > screen.width)
                p.missing += " whole text of \"" + text.substr(0, 40) + "\"";
            if (lines > 1 && height < 10 * lines - 2 && touching.empty()) touching = std::string(" ") + std::to_string(lines) + " lines in " + std::to_string(height) + " pixels: " + gtk_label_get_text(GTK_LABEL(l));
            if (lines > 1 && ScaleStyle::instance().percent() == 50 && !told) {   // the same text with GTK's own line distance: what this check is there to find
                told = true;
                PangoLayout* plain = pango_layout_copy(layout);
                pango_layout_set_attributes(plain, nullptr);
                int own = 0;
                pango_layout_get_pixel_size(plain, nullptr, &own);
                g_object_unref(plain);
                std::printf("tooltips: %d lines are %d pixels high, without the line distance %d%s\n", lines, height, own, own < 10 * lines - 2 ? " (would fail)" : "");
            }
        });
        for (int again = 0; again < 8 && gtk_widget_get_allocated_width(tip) < 30; ++again) {   // the window has only just been made: once more
            gtk_tooltip_set_text(GTK_TOOLTIP(object), text.c_str());
            gtk_widget_show(tip);
            gtk_widget_queue_resize(tip);
            turn(100);
            if (again == 7 && gtk_widget_get_allocated_width(tip) < 30) { std::printf("tooltips: empty: \"%s\"\n", text.c_str()); ++none; }
        }
        all.push_back(Pages::drawn(tip));
        gtk_widget_hide(tip);
        g_signal_emit_by_name(w, "show-help", GTK_WIDGET_HELP_TOOLTIP, &done);
        turn(30);
    }
    if (none > 0) p.missing += " " + std::to_string(none) + " of " + name;
    std::printf("tooltips of %s: %zu found, %zu different texts, %zu drawn, %d did not show\n", name.c_str(), with.size(), seen.size(), all.size(), none);
    if (with.empty()) return;   // a window without tooltips (MIDI In)
    if (all.empty()) { p.missing += " " + name; return; }
    int width = 0, height = 0, column = 0, from = 0;
    std::vector<std::pair<int, int>> at;
    for (cairo_surface_t* s : all) {   // columns of at most 1000 pixels
        if (height + cairo_image_surface_get_height(s) > 1000) { from += column + 10; column = height = 0; }
        at.push_back({ from, height });
        height += cairo_image_surface_get_height(s) + 6;
        column = std::max(column, cairo_image_surface_get_width(s));
        width = std::max(width, from + column);
    }
    cairo_surface_t* sheet = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, 1010);
    cairo_t* c = cairo_create(sheet);
    cairo_set_source_rgb(c, 1, 1, 1);
    cairo_paint(c);
    for (size_t i = 0; i < all.size(); ++i) { cairo_set_source_surface(c, all[i], at[i].first, at[i].second); cairo_paint(c); cairo_surface_destroy(all[i]); }
    cairo_destroy(c);
    p.keep(sheet, name);
}
int run_pages(MainWindow& w, const std::string& file, const std::string& settings)
{
    Pages p;
    p.folder = std::getenv("GAPS_PAGES") ? std::getenv("GAPS_PAGES") : "";
    if (access((p.folder + "/").c_str(), W_OK) != 0) return not_run("no folder GAPS_PAGES");
    w.controller_->set_force_large_file_checks_for_tests(true, true);
    look_at_box(p, "large-file", GTK_RESPONSE_OK, {}, 1500);
    w.controller_->open_file(file);
    w.after_action();
    for (int i = 0; i < 50 && (w.controller_->view().duration_us == 0 || p.made + static_cast<int>(p.missing.size()) == 0); ++i) turn(100);
    look_at_box(p, "allowance", GTK_RESPONSE_CANCEL);
    w.custom_output_paced_allowance();
    look_at_box(p, "speed-window", GTK_RESPONSE_CANCEL);
    w.custom_speed_window();
    w.open_channels();
    turn(500);
    if (!w.channels_window_) return not_run("no Channels window");
    GtkWidget *window = w.channels_window_->widget(), *button = button_with(window, "resets ");
    w.controller_->engine().set_channel_override(0, ChannelAttribute::Volume, 77);
    w.after_action();
    look_at_box(p, "manage-empty", GTK_RESPONSE_CLOSE);
    choose(button, "Manage");
    look_at_box(p, "name", GTK_RESPONSE_OK, [](GtkWidget* d) { walk(d, [](GtkWidget* x) { if (GTK_IS_ENTRY(x)) gtk_entry_set_text(GTK_ENTRY(x), "Quiet piano"); }); });
    choose(button, "Save current as");
    look_at_box(p, "name-long", GTK_RESPONSE_OK, [](GtkWidget* d) { walk(d, [](GtkWidget* x) { if (GTK_IS_ENTRY(x)) gtk_entry_set_text(GTK_ENTRY(x), "A preset with quite a long name for the left hand of the piano"); }); });
    choose(button, "Save current as");
    look_at_box(p, "name-again", GTK_RESPONSE_OK, [&p](GtkWidget* d) {
        walk(d, [](GtkWidget* x) { if (GTK_IS_ENTRY(x)) gtk_entry_set_text(GTK_ENTRY(x), "Quiet piano"); });
        look_at_box(p, "replace", GTK_RESPONSE_CANCEL, {}, 700);
    });
    choose(button, "Save current as");
    turn(600);
    const std::string first = app::builtin_channel_presets().front().name;
    look_at_box(p, "name-builtin", GTK_RESPONSE_OK, [&p, first](GtkWidget* d) {
        walk(d, [&](GtkWidget* x) { if (GTK_IS_ENTRY(x)) gtk_entry_set_text(GTK_ENTRY(x), first.c_str()); });
        look_at_box(p, "refused", GTK_RESPONSE_OK, {}, 700);
    });
    choose(button, "Save current as");
    turn(600);
    menu_line(button, "Manage");
    for (GList* m = gtk_menu_get_for_attach_widget(button); m; m = m->next) {
        p.take(GTK_WIDGET(m->data), "presets-menu");
        gtk_menu_shell_deactivate(GTK_MENU_SHELL(m->data));
        break;
    }
    turn(200);
    look_at_box(p, "manage", GTK_RESPONSE_CLOSE, [&](GtkWidget* d) {
        look_at_box(p, "rename", GTK_RESPONSE_CANCEL);
        gtk_button_clicked(GTK_BUTTON(button_with(d, "ename")));
        look_at_box(p, "delete", GTK_RESPONSE_CANCEL);
        gtk_button_clicked(GTK_BUTTON(button_with(d, "elete")));
        look_at_box(p, "export", GTK_RESPONSE_CANCEL, {}, 1500);
        gtk_button_clicked(GTK_BUTTON(button_with(d, "xport")));
        const std::string to = settings + ".presets.txt";
        std::vector<app::ChannelPreset> one(1);
        one[0].name = "Imported";
        presets::export_to(to, one);
        look_at_box(p, "import", GTK_RESPONSE_ACCEPT, [&p, to](GtkWidget* c) {
            gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(c), to.c_str());
            turn(900);
            look_at_box(p, "import-told", GTK_RESPONSE_OK, {}, 700);
        }, 1500);
        gtk_button_clicked(GTK_BUTTON(button_with(d, "mport")));
    });
    choose(button, "Manage");
    turn(300);
    std::string touching;
    tooltips(p, window, "tips-channels", touching);
    w.close_companions();
    w.open_midi_in();
    turn(300);
    tooltips(p, w.midi_in_window_->widget(), "tips-midi-in", touching);
    w.close_companions();
    turn(200);
    p.take(w.window_, "main");
    tooltips(p, w.window_, "tips-main", touching);
    const bool ok = p.missing.empty() && touching.empty();
    return verdict(ok, std::to_string(p.made) + " pictures" + (p.missing.empty() ? "" : ", missing:" + p.missing) + (touching.empty() ? "" : ", tooltip lines touch:" + touching));
}
// Every window that can stay open: as opened at a scale, and as it is when the scale changes while it is open.
int run_rescale(MainWindow& w, const std::string& file)
{
    Pages p;
    p.folder = std::getenv("GAPS_PAGES") ? std::getenv("GAPS_PAGES") : "";
    w.controller_->open_file(file);
    w.after_action();
    for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
    struct Page { const char* name; std::function<GtkWidget*()> open; std::function<void()> close; };
    const std::vector<Page> pages = {
        { "channels", [&] { w.open_channels(); return w.channels_window_ ? w.channels_window_->widget() : nullptr; }, [&] { w.close_companions(); } },
        { "midi-in", [&] { w.open_midi_in(); return w.midi_in_window_ ? w.midi_in_window_->widget() : nullptr; }, [&] { w.close_companions(); } },
        { "help", [&] { w.show_help(0); return w.help_window_ ? w.help_window_->widget() : nullptr; }, [&] { w.close_companions(); } },
        { "analysis", [&] { w.open_analysis(); return w.analysis_windows_.empty() ? nullptr : w.analysis_windows_.back()->widget(); }, [&] { w.close_companions(); } },
        { "fm", [&] { SynthUi::get().show_fm_page(w.window_); return fm_page_window(); }, [&] { SynthUi::get().close_page(); } },
        { "sonivox", [&] { SynthUi::get().show_page(w.window_); return SynthUi::get().page_window(); }, [&] { SynthUi::get().close_page(); } },
    };
    std::string wrong;
    int seen = 0;
    for (const Page& page : pages) for (int to : { 50, 75, 100, 150, 200 }) {
        const int from = to == 100 ? 50 : 100;
        auto size = [](GtkWidget* x) { int a = 0, b = 0; gtk_window_get_size(GTK_WINDOW(x), &a, &b); return std::make_pair(a, b); };
        w.apply_scale(to, true);
        turn(200);
        GtkWidget* x = page.open();
        turn(700);
        if (!x) { wrong += std::string(" no ") + page.name + ";"; break; }
        const auto fresh = size(x);
        if (!p.folder.empty() && to != 150) p.take(x, std::string("fresh-") + page.name + "-" + std::to_string(to));
        page.close();
        turn(200);
        w.apply_scale(from, true);
        turn(200);
        x = page.open();
        turn(700);
        w.apply_scale(to, true);
        turn(700);
        const auto after = size(x);
        if (!p.folder.empty() && to != 150) p.take(x, std::string("changed-") + page.name + "-" + std::to_string(to));
        page.close();
        turn(200);
        ++seen;
        std::printf("%s at %d %%: opened there %d x %d, changed from %d %% %d x %d\n", page.name, to, fresh.first, fresh.second, from, after.first, after.second);
        if (std::abs(fresh.first - after.first) > 8 || std::abs(fresh.second - after.second) > 8) wrong += std::string(" ") + page.name + " " + std::to_string(to) + ";";
    }
    return verdict(wrong.empty(), std::to_string(seen) + " changes of scale with a window open" + (wrong.empty() ? ", all as when opened at that scale" : ", other size:" + wrong));
}
// The number boxes with - and + (GTK's spin buttons) at every scale: as high as the scale asks, the number whole. Pictures side by side: spin-boxes.png.
int run_boxes(MainWindow& w, const std::string& file)
{
    Pages p;
    p.folder = std::getenv("GAPS_PAGES") ? std::getenv("GAPS_PAGES") : "";
    w.controller_->open_file(file);
    w.after_action();
    for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
    cairo_surface_t* sheet = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1250, 620);
    cairo_t* c = cairo_create(sheet);
    cairo_set_source_rgb(c, 1, 1, 1);
    cairo_paint(c);
    std::string wrong;
    int row = 0, seen = 0;
    const std::vector<int> scales = { 50, 75, 100, 150, 200 };
    const int across = 5;
    auto look = [&](GtkWidget* window, const char* name) {
        GtkWidget* spin = nullptr;
        if (window) walk(window, [&](GtkWidget* x) { if (GTK_IS_SPIN_BUTTON(x) && gtk_widget_get_mapped(x)) spin = x; });
        const int percent = scales[row];
        const std::string at = std::string(" ") + name + " " + std::to_string(percent);
        if (!spin) { wrong += at + " no box;"; return; }
        const int height = gtk_widget_get_allocated_height(spin), most = std::max(20, 34 * percent / 100 + 2);
        int text = 0, x = 0, y = 0;
        pango_layout_get_pixel_size(gtk_entry_get_layout(GTK_ENTRY(spin)), nullptr, &text);
        std::printf("%s at %d %%: number box %d x %d, its text %d high\n", name, percent, gtk_widget_get_allocated_width(spin), height, text);
        if (height > most || height < text + 2) wrong += at + ": " + std::to_string(height) + ";";
        cairo_surface_t* all = Pages::drawn(window);
        gtk_widget_translate_coordinates(spin, window, 0, 0, &x, &y);
        const int column = seen++ % across;
        cairo_rectangle(c, column * 250, row * 124, 246, 120);
        cairo_set_source_surface(c, all, column * 250 - std::max(0, x - 60), row * 124 - std::max(0, y - 40));
        cairo_fill(c);
        cairo_surface_destroy(all);
    };
    auto box = [&](const char* name, std::function<void()> open) {
        later(600, [&look, name] { GtkWidget* d = tracked_modal_dialog(); look(d, name); if (d) gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL); });
        open();
        turn(100);
    };
    for (; row < static_cast<int>(scales.size()); ++row) {
        w.apply_scale(scales[row], true);
        turn(400);
        SynthUi::get().show_fm_page(w.window_);
        turn(300);
        if (GtkWidget* fm = fm_page_window()) walk(fm, [](GtkWidget* x) { if (GTK_IS_NOTEBOOK(x)) gtk_notebook_set_current_page(GTK_NOTEBOOK(x), 2); });
        turn(400);
        look(fm_page_window(), "fm");
        SynthUi::get().close_page();
        box("allowance", [&] { w.custom_output_paced_allowance(); });
        box("speed-window", [&] { w.custom_speed_window(); });
        box("routing", [&] { w.open_routing(); });
        w.open_analysis();   // LINTIPS: the box for a length of one's own
        turn(500);
        GtkWidget *analysis = w.analysis_windows_.empty() ? nullptr : w.analysis_windows_.back()->widget(), *lengths = nullptr;
        int custom = -1;
        if (analysis) walk(analysis, [&](GtkWidget* x) {
            if (!GTK_IS_COMBO_BOX(x)) return;
            GtkTreeModel* m = gtk_combo_box_get_model(GTK_COMBO_BOX(x));
            GtkTreeIter it;
            int i = 0;
            if (!m || gtk_tree_model_get_column_type(m, 0) != G_TYPE_STRING) return;
            for (gboolean more = gtk_tree_model_get_iter_first(m, &it); more; more = gtk_tree_model_iter_next(m, &it), ++i) {
                gchar* t = nullptr;
                gtk_tree_model_get(m, &it, 0, &t, -1);
                if (t && std::strstr(t, "ustom")) { lengths = x; custom = i; }
                g_free(t);
            }
        });
        if (lengths) box("analysis", [&] { gtk_combo_box_set_active(GTK_COMBO_BOX(lengths), custom); turn(1200); }); else wrong += " no list of lengths;";
        w.close_companions();
        turn(200);
    }
    cairo_destroy(c);
    if (!p.folder.empty()) p.keep(sheet, "spin-boxes"); else cairo_surface_destroy(sheet);
    return verdict(wrong.empty() && seen == across * 5, std::to_string(seen) + " number boxes" + (wrong.empty() ? ", all as high as the scale asks" : ", wrong:" + wrong));
}
// The LIMIT/CLIP light without a mouse: Tab can reach it, Space and Shift+F10 do what the two clicks do (the page says something each time).
int run_light(MainWindow& w)
{
    const std::vector<std::string> items = w.controller_->view().output_items;   // the page is grey while another output is chosen
    const auto it = std::find(items.begin(), items.end(), std::string(SynthUi::output_name()));
    if (it == items.end()) return not_run("the synth is not in the output list");
    w.controller_->select_output(static_cast<int>(it - items.begin()));
    w.after_action();
    turn(500);
    SynthUi::get().show_page(w.window_);
    turn(700);
    GtkWidget *window = SynthUi::get().page_window(), *light = nullptr;
    if (!window) return not_run("no synth page");
    walk(window, [&](GtkWidget* x) { gchar* t = gtk_widget_get_tooltip_text(x); if (GTK_IS_EVENT_BOX(x) && t && (std::strstr(t, "Click LIMIT") || std::strstr(t, "Click CLIP"))) light = x; g_free(t); });
    if (!light) return not_run("no light");
    gtk_window_present(GTK_WINDOW(window));
    gtk_window_set_focus(GTK_WINDOW(window), nullptr);
    bool reached = false;
    for (int i = 0; i < 200 && !reached; ++i) { g_signal_emit_by_name(window, "move-focus", GTK_DIR_TAB_FORWARD); reached = gtk_window_get_focus(GTK_WINDOW(window)) == light; }
    auto words = [&] { std::string s; walk(window, [&](GtkWidget* x) { if (GTK_IS_LABEL(x) && gtk_label_get_lines(GTK_LABEL(x)) == 2) s += gtk_label_get_text(GTK_LABEL(x)); }); return s; };
    auto press = [&](guint key, guint state) {
        GdkEvent* e = gdk_event_new(GDK_KEY_PRESS);
        e->key.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(light)));
        e->key.keyval = key;
        e->key.state = state;
        gdk_event_set_device(e, gdk_seat_get_keyboard(gdk_display_get_default_seat(gtk_widget_get_display(light))));
        gtk_widget_event(light, e);
        gdk_event_free(e);
        turn(200);
        return words();
    };
    // the hidden display has no window manager, so the window is told by hand that it has the keyboard: only then is the frame drawn
    GdkEvent* in = gdk_event_new(GDK_FOCUS_CHANGE);
    in->focus_change.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(window)));
    in->focus_change.in = TRUE;
    gtk_widget_event(window, in);
    gdk_event_free(in);
    gtk_window_set_focus_visible(GTK_WINDOW(window), TRUE);
    turn(300);
    auto frame_differs = [&] {   // the light with and without the frame
        cairo_surface_t* a = Pages::drawn(light);
        gtk_window_set_focus_visible(GTK_WINDOW(window), FALSE);
        cairo_surface_t* b = Pages::drawn(light);
        gtk_window_set_focus_visible(GTK_WINDOW(window), TRUE);
        const size_t bytes = static_cast<size_t>(cairo_image_surface_get_stride(a)) * static_cast<size_t>(cairo_image_surface_get_height(a));
        const bool differs = std::memcmp(cairo_image_surface_get_data(a), cairo_image_surface_get_data(b), bytes) != 0;
        cairo_surface_destroy(a);
        cairo_surface_destroy(b);
        return differs;
    };
    const bool frame = reached && frame_differs();
    picture(window);
    const std::string before = words(), other = press(GDK_KEY_a, 0), menu = press(GDK_KEY_F10, GDK_SHIFT_MASK), space = press(GDK_KEY_space, 0);   // (a click with nothing to lower clears the line)
    const std::string menu_key = press(GDK_KEY_Menu, 0), enter = press(GDK_KEY_Return, 0);
    const bool both = menu_key == menu && enter == space;
    std::printf("the frame is %s; the Menu key \"%s\", Enter \"%s\"\n", frame ? "drawn" : "not drawn", menu_key.c_str(), enter.c_str());
    std::printf("before \"%s\", a letter \"%s\", Space \"%s\", Shift+F10 \"%s\"\n", before.c_str(), other.c_str(), space.c_str(), menu.c_str());
    SynthUi::get().close_page();
    return verdict(reached && frame && both && other == before && menu != before && space != menu, std::string("the light: ") + (reached ? "Tab reaches it" : "Tab never reaches it") + (space != menu ? ", Space works" : ", Space does nothing") + (both ? ", Enter and the Menu key too" : ", Enter or the Menu key does something else") + (frame ? ", its frame is drawn" : ", no frame"));
}
// LINTIPS: the tooltips of Track routing (every cell of its table), Analysis (its graph) and the synth page (both views, everything unfolded):
// all drawn whole, and none with the words of the program's insides. GAPS_TEXTS prints them all.
int run_tips(MainWindow& w, const std::string& file)
{
    Pages p;
    p.folder = std::getenv("GAPS_PAGES") ? std::getenv("GAPS_PAGES") : "";
    if (access((p.folder + "/").c_str(), W_OK) != 0) return not_run("no folder GAPS_PAGES");
    std::string touching, unclear;
    w.controller_->open_file(file);
    w.after_action();
    for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
    std::vector<std::string> texts;
    auto look = [&](GtkWidget* window, const std::string& name) {
        if (!window) { p.missing += " " + name; return; }
        for (const auto& t : tips_of(window)) texts.push_back(t.second);
        tooltips(p, window, name, touching);
        p.take(window, "window-" + name);
    };
    later(1500, [&] {
        GtkWidget* d = tracked_modal_dialog();
        look(d, "tips-routing");
        if (!d) return;
        int a = 0, b = 0, c = 0, e = 0;   // the scale changed under it (a person cannot: the box holds the main window's menu)
        const int now = ScaleStyle::instance().percent();
        gtk_window_get_size(GTK_WINDOW(d), &a, &b);
        w.apply_scale(now == 100 ? 50 : 100, true);
        turn(700);
        gtk_window_get_size(GTK_WINDOW(d), &c, &e);
        std::printf("routing: %d x %d, after a change of scale %d x %d\n", a, b, c, e);
        p.take(d, "window-routing-changed");
        w.apply_scale(now, true);
        turn(300);
        gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    });
    w.open_routing();
    turn(200);
    w.open_analysis();
    turn(1500);
    look(w.analysis_windows_.empty() ? nullptr : w.analysis_windows_.back()->widget(), "tips-analysis");
    w.close_companions();
    const std::vector<std::string> items = w.controller_->view().output_items;
    const auto it = std::find(items.begin(), items.end(), std::string(SynthUi::output_name()));
    if (it == items.end()) return not_run("the synth is not in the output list");
    w.controller_->select_output(static_cast<int>(it - items.begin()));
    w.after_action();
    turn(500);
    SynthUi::get().show_page(w.window_);
    turn(700);
    GtkWidget* page = SynthUi::get().page_window();
    if (page) {
        std::vector<GtkWidget*> folds;
        walk(page, [&](GtkWidget* x) { gchar* t = gtk_widget_get_tooltip_text(x); if (GTK_IS_BUTTON(x) && t && std::strncmp(t, "Show or hide", 12) == 0) folds.push_back(x); g_free(t); });
        for (GtkWidget* x : folds) { gtk_button_clicked(GTK_BUTTON(x)); turn(300); }
        std::printf("the synth page: %zu parts unfolded\n", folds.size());
        turn(500);
    }
    look(page, "tips-synth");
    SynthUi::get().close_page();
    for (const std::string& t : texts) for (const char* word : { "lane", "Program Change", "?/?", "pan.", "pin.", "seek", "386", "for the right-click" })
        if (t.find(word) != std::string::npos) unclear += "\n  \"" + std::string(word) + "\" in: " + t.substr(0, 160);
    const bool ok = p.missing.empty() && touching.empty() && unclear.empty();
    return verdict(ok, std::to_string(texts.size()) + " tooltips" + (p.missing.empty() ? "" : ", missing:" + p.missing) + (touching.empty() ? "" : ", lines touch:" + touching) + (unclear.empty() ? "" : ", unclear words:" + unclear));
}
// LINTIPS: where a tooltip opens with the pointer of the hidden display: every one whole on the screen and not under the pointer.
int run_pointer(MainWindow& w)
{
    std::string wrong;
    int seen = 0, none = 0;
    GdkDisplay* display = gtk_widget_get_display(w.window_);
    GdkDevice* mouse_device = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
    GdkRectangle screen;
    gdk_monitor_get_geometry(gdk_display_get_monitor(display, 0), &screen);
    int ww = 0, wh = 0;
    gtk_window_get_size(GTK_WINDOW(w.window_), &ww, &wh);
    for (int corner = 0; corner < 2; ++corner) {
        gtk_window_move(GTK_WINDOW(w.window_), corner ? screen.width - ww : 0, corner ? screen.height - wh : 0);
        turn(400);
        std::vector<GtkWidget*> with;
        for (const auto& t : tips_of(w.window_)) with.push_back(t.first);
        for (GtkWidget* x : with) {
            int ox = 0, oy = 0, tx = 0, ty = 0;
            gdk_window_get_origin(gtk_widget_get_window(w.window_), &ox, &oy);
            gtk_widget_translate_coordinates(x, w.window_, gtk_widget_get_allocated_width(x) / 2, gtk_widget_get_allocated_height(x) / 2, &tx, &ty);
            const int px = ox + tx, py = oy + ty;
            if (px >= screen.width || py >= screen.height) continue;
            gdk_device_warp(mouse_device, gdk_display_get_default_screen(display), screen.width / 2, corner ? 5 : screen.height - 5);
            turn(700);
            gdk_device_warp(mouse_device, gdk_display_get_default_screen(display), px - 3, py);
            turn(60);
            gdk_device_warp(mouse_device, gdk_display_get_default_screen(display), px, py);
            turn(900);
            GtkWidget* tip = tooltip_window();
            if (!tip || !gtk_widget_get_mapped(tip)) { ++none; continue; }
            ++seen;
            int x0 = 0, y0 = 0;
            gdk_window_get_origin(gtk_widget_get_window(tip), &x0, &y0);
            const int w0 = gtk_widget_get_allocated_width(tip), h0 = gtk_widget_get_allocated_height(tip);
            gchar* t = gtk_widget_get_tooltip_text(x);
            const std::string text = t ? std::string(t).substr(0, 30) : "";
            g_free(t);
            const bool out = x0 < 0 || y0 < 0 || x0 + w0 > screen.width || y0 + h0 > screen.height, under = px >= x0 && px < x0 + w0 && py >= y0 && py < y0 + h0;
            std::printf("pointer %d,%d: tooltip %d x %d at %d,%d%s%s \"%s\"\n", px, py, w0, h0, x0, y0, out ? " OFF THE SCREEN" : "", under ? " UNDER THE POINTER" : "", text.c_str());
            if (out || under) wrong += " " + text + ";";
        }
    }
    if (seen == 0) return not_run("the pointer of the hidden display opens no tooltip");
    return verdict(wrong.empty(), std::to_string(seen) + " tooltips opened by the pointer, " + std::to_string(none) + " did not" + (wrong.empty() ? "" : ", wrong place:" + wrong));
}
// LINTIPS: the synth window as it opens with the size an earlier run left in the synth settings file; then closed, for what is kept. GAPS_WANT: its size.
int run_saved(MainWindow& w)
{
    int ww = 0, wh = 0, a = 0, b = 0;
    const char* want = std::getenv("GAPS_WANT");
    if (!want || std::sscanf(want, "%dx%d", &a, &b) != 2) return not_run("no size GAPS_WANT");
    SynthUi::get().show_page(w.window_);
    turn(900);
    GtkWidget* page = SynthUi::get().page_window();
    if (!page) return not_run("no synth page");
    gtk_window_get_size(GTK_WINDOW(page), &ww, &wh);
    SynthUi::get().close_page();
    turn(200);
    return verdict(std::abs(ww - a) <= 2 && std::abs(wh - b) <= 2, "at " + std::to_string(ScaleStyle::instance().percent()) + " % the synth window opens " + std::to_string(ww) + " x " + std::to_string(wh) + ", wanted " + want);
}
#endif

// DROPLIN: files dropped on the synth window, given to its drop handler as GTK gives them.
int run_soundfont(MainWindow& w, const std::string& song)
{
    const char* font = std::getenv("GAPS_FONT");
    const char* ini = std::getenv("MIDIBN_SYNTHS_INI");
    if (!font || !ini || access(font, R_OK) != 0 || access(song.c_str(), R_OK) != 0) return not_run("no song, GAPS_FONT or MIDIBN_SYNTHS_INI");
    char folder[] = "/tmp/gaps-drop-XXXXXX";
    if (!mkdtemp(folder)) return not_run("no folder");
    const std::string here = std::string(folder) + "/", end = std::string(font).substr(std::string(font).find_last_of('.'));
    const std::string good = here + "good" + end, odd = here + "a b 100% \xC3\xB1 \xD0\x96 \xE9\x9F\xB3 #1" + end, broken = here + "broken.sf2";
    for (const std::string& to : { good, odd }) { std::ifstream in(font, std::ios::binary); std::ofstream(to, std::ios::binary) << in.rdbuf(); }
    std::ofstream(broken, std::ios::binary) << "this is no soundfont";
    const std::vector<std::string> items = w.controller_->view().output_items;
    const auto it = std::find(items.begin(), items.end(), std::string(SynthUi::output_name()));
    if (it == items.end()) return not_run("the synth is not in the output list");
    w.controller_->select_output(static_cast<int>(it - items.begin()));
    w.after_action();
    SynthUi::get().show_page(w.window_);
    turn(700);
    GtkWidget* page = SynthUi::get().page_window();
    if (!page) return not_run("no synth window");
    auto contents = [&](const std::vector<std::string>& paths) {   // our own selection gives a GtkSelectionData, as a drag does
        static std::vector<std::string> now;
        now.clear();
        for (const std::string& f : paths) { gchar* u = g_filename_to_uri(f.c_str(), nullptr, nullptr); now.push_back(u ? u : ""); g_free(u); }
        static const GtkTargetEntry target[] = { { const_cast<char*>("text/uri-list"), 0, 0 } };
        GtkClipboard* c = gtk_clipboard_get(gdk_atom_intern("MIDIBN_GAPS_DROP", FALSE));
        gtk_clipboard_set_with_data(c, target, 1, +[](GtkClipboard*, GtkSelectionData* d, guint, gpointer) {
            std::vector<gchar*> v;
            for (std::string& u : now) v.push_back(&u[0]);
            v.push_back(nullptr);
            gtk_selection_data_set_uris(d, v.data());
        }, +[](GtkClipboard*, gpointer) {}, nullptr);
        return gtk_clipboard_wait_for_contents(c, gdk_atom_intern("text/uri-list", FALSE));
    };
    auto give = [&](GtkSelectionData* d) { g_signal_emit_by_name(page, "drag-data-received", nullptr, 5, 5, d, 0u, 0u); };
    auto says = [&](const std::string& text) { bool r = false; walk(page, [&](GtkWidget* l) { if (GTK_IS_LABEL(l) && std::string(gtk_label_get_text(GTK_LABEL(l))).find(text) != std::string::npos) r = true; }); return r; };
    auto saved = [&] { std::ifstream in(ini, std::ios::binary); std::ostringstream s; s << in.rdbuf(); return s.str(); };
    std::string wrong;
    auto expect = [&](const char* what, bool ok) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) wrong += std::string(" ") + what + ";"; };
    GtkWidget* builtin = button_with(page, "uilt-in sounds");
    if (!builtin) return not_run("no button Built-in sounds");
    auto drop = [&](const std::vector<std::string>& paths) {
        gtk_button_clicked(GTK_BUTTON(builtin));
        turn(100);
        GtkSelectionData* d = contents(paths);
        if (!d) { expect("the made drop", false); return; }
        give(d);
        gtk_selection_data_free(d);
        turn(1500);
    };
    drop({ good });
    expect("a good soundfont is loaded", says("Sound bank loaded."));
    expect("... and kept in the settings", saved().find(good) != std::string::npos);
    drop({ odd });
    expect("a name with a space, %, # and several scripts", says("Sound bank loaded.") && saved().find(odd) != std::string::npos);
    drop({ broken });
    expect("a damaged one: the button's message", says("Could not load that file."));
    drop({ song, good, broken });
    expect("several files: the first soundfont", says("Sound bank loaded."));
    gtk_button_clicked(GTK_BUTTON(builtin));
    turn(100);
    GtkSelectionData* second = contents({ broken });
    GtkSelectionData* one = second ? gtk_selection_data_copy(second) : nullptr;
    if (second) gtk_selection_data_free(second);
    GtkSelectionData* first = contents({ good });
    if (first && one) { give(first); give(one); }
    turn(1500);
    expect("a second drop while the first loads does nothing", says("Sound bank loaded."));
    if (first) gtk_selection_data_free(first);
    if (one) gtk_selection_data_free(one);
    drop({ song });
    for (int i = 0; i < 50 && w.controller_->view().duration_us == 0; ++i) turn(100);
    expect("a MIDI file is opened by the main window", w.controller_->view().duration_us != 0);
    for (const std::string& f : { good, odd, broken }) unlink(f.c_str());
    rmdir(folder);
    return verdict(wrong.empty(), "soundfonts dropped:" + (wrong.empty() ? std::string(" all as with the button") : wrong));
}

int run(const std::string& check, const std::string& file, const std::string& settings)
{
    Options o;
    o.no_settings = settings.empty();
    o.settings_path = settings;
    o.fake_midi_in = check == "midiin" || check == "pages" || check == "rescale";
    if ((check == "lost" || check == "pages" || check == "tips" || check == "pointer" || check == "saved" || check == "light") && std::getenv("GAPS_SCALE")) { o.scale_percent = std::atoi(std::getenv("GAPS_SCALE")); o.scale_given = true; }
    if (check == "light" || check == "tips" || check == "soundfont") o.synth_test = true;
    if (check == "lost" && std::getenv("GAPS_MIDI_IN")) o.fake_midi_in = true;
    g_ports = { { 20, "Synth A", false } };
    MainWindow& w = *new MainWindow();   // never freed: the process ends with _Exit
    if (!w.create(o)) return not_run("no window");
    turn(400);
#ifdef GAPS_PRESETS
    if (check == "pages") return run_pages(w, file, settings);
    if (check == "rescale") return run_rescale(w, file);
    if (check == "boxes") return run_boxes(w, file);
    if (check == "light") return run_light(w);
    if (check == "tips") return run_tips(w, file);
    if (check == "pointer") return run_pointer(w);
    if (check == "saved") return run_saved(w);
#endif
    if (check == "presets" || check == "presets-start" || check == "songvalues") return run_channels(w, check, file, settings);
    if (check == "folder" || check == "folder-start") {
        gchar* dir = g_path_get_dirname(file.c_str());
        const std::string want = dir;
        g_free(dir);
        if (check == "folder") { folder_offered(w, file); turn(300); }
        const std::string got = folder_offered(w, "");
        return verdict(got == want, "Open MIDI starts in " + got + ", the last folder is " + want);
    }
    if (check == "plug") {
#ifndef GAPS_BEFORE
        w.open_midi_in();
        turn(200);
#endif
        const std::string before = outputs(w);
        g_ports.push_back({ 24, "Keyboard B", false });
        announce();
        turn(700);
        const std::string with = outputs(w);
        bool seen = true, gone = true;
#ifndef GAPS_BEFORE
        seen = box_starting(w.midi_in_window_->widget(), "Keyboard B") != nullptr;
#endif
        g_ports.pop_back();
        announce();
        turn(700);
#ifndef GAPS_BEFORE
        gone = box_starting(w.midi_in_window_->widget(), "Keyboard B") == nullptr;
#endif
        return verdict(before.find("Keyboard B") == std::string::npos && with.find("Keyboard B") != std::string::npos && outputs(w) == before && seen && gone,
            "before " + before + " plugged in " + with + " pulled out " + outputs(w) + (seen && gone ? "" : " MIDI In window wrong"));
    }
    if (check == "lost") {
        const std::string line = "Sound output stopped, retrying", why = "The synth's sound output stopped because the playback device was removed or changed";
        auto shown = [&] {   // the label that says it, when it can be seen
            GtkWidget* r = nullptr;
            walk(w.window_, [&](GtkWidget* x) { if (!r && GTK_IS_LABEL(x) && gtk_widget_get_mapped(x) && std::string(gtk_label_get_text(GTK_LABEL(x))).compare(0, line.size(), line) == 0) r = x; });
            return r;
        };
        auto within = [&](int ms, const std::function<bool()>& f) { const gint64 t = g_get_monotonic_time(); while (!f() && g_get_monotonic_time() - t < ms * 1000ll) turn(50); return f(); };
        auto choose_output = [&](const std::string& name) {
            const std::vector<std::string>& l = w.last_view_.output_items;
            for (size_t i = 0; i < l.size(); ++i) if (l[i].compare(0, name.size(), name) == 0) { w.controller_->select_output(static_cast<int>(i)); w.after_action(); turn(300); return true; }
            return false;
        };
        w.controller_->open_file(file);
        w.after_action();
        for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
        std::string wrong, said;
        for (const std::string& synth : { std::string("Built-in synth (Sonivox)"), std::string("Built-in synth (FM)") }) {
            const std::string at = " " + synth + ": ";
            const int opens = g_card_opens;   // with MIDI In on, choosing the output opens it already
            if (!choose_output(synth)) return not_run("no output " + synth);
            w.controller_->play_clicked();
            w.after_action();
            if (!within(8000, [&] { return g_card_opens > opens && w.controller_->engine().state() == engine::PlaybackState::Playing; })) return not_run(synth + " does not play");
            turn(700);
            if (shown()) wrong += at + "said while the sound plays;";
            const std::string live = w.last_view_.live_input_text;
            g_unplugged = true;
            if (!within(5000, [&] { return shown() != nullptr; })) wrong += at + "not said;";
            else {
                gchar* tip = gtk_widget_get_tooltip_text(shown());
                if (!tip || std::string(tip).compare(0, why.size(), why) != 0) wrong += at + "no explanation;";
                g_free(tip);
                said = gtk_label_get_text(GTK_LABEL(shown()));
                if (!live.empty() && said.find("    ", line.size()) != line.size()) wrong += at + "the MIDI In figures are gone;";
                picture(w.window_);
                if (synth.find("Sonivox") != std::string::npos && std::getenv("GAPS_SYNTH_PICTURE")) {   // the synth's own page while the card is away, with everything open
                    SynthUi::get().show_page(w.window_);
                    turn(600);
                    GtkWidget* page = SynthUi::get().page_window();
                    if (GtkWidget* compact = box_starting(page, "Compact view")) if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(compact))) { gtk_button_clicked(GTK_BUTTON(compact)); turn(600); }
                    page = SynthUi::get().page_window();
                    if (GtkWidget* details = button_with(page, "how details")) { gtk_button_clicked(GTK_BUTTON(details)); turn(400); }
                    gtk_window_resize(GTK_WINDOW(page), gtk_widget_get_allocated_width(page), 1000);
                    turn(1500);
                    picture(page, "GAPS_SYNTH_PICTURE");
                    gtk_window_close(GTK_WINDOW(page));
                    turn(300);
                }
            }
            const int refused = g_card_refused;
            if (!within(5000, [&] { return g_card_refused > refused; })) wrong += at + "not tried again;";
            if (!wrong.empty()) {} else if (!shown()) wrong += at + "gone while the card is away;";
            const int back = g_card_opens;
            g_unplugged = false;
            if (!within(6000, [&] { return g_card_opens > back && !shown(); })) wrong += at + (shown() ? "stays when the card is back;" : "the sound does not come back;");
            g_unplugged = true;   // a second time, and now another output is chosen while the card is away
            if (!within(5000, [&] { return shown() != nullptr; })) wrong += at + "not said the second time;";
            choose_output("None");
            if (!within(3000, [&] { return !shown(); })) wrong += at + "stays after another output was chosen;";
            g_unplugged = false;
            w.controller_->stop_clicked();
            w.after_action();
            turn(300);
        }
        return verdict(wrong.empty(), "the card goes away, comes back, goes away again:" + (wrong.empty() ? " \"" + said + "\"" : wrong));
    }
    if (check == "quiet") {
        turn(500);
        g_ports.push_back({ 130, "MIDIBottleneck own", true });
        announce();
        turn(200);
        const int lists = g_lists;   // the watch itself looked once
        turn(900);
        return verdict(g_lists == lists && lists > 0, "looks at the ports after an own port appeared: " + std::to_string(g_lists - lists));
    }
    if (check == "soundfont") return run_soundfont(w, file);
    if (check == "drop") {
        w.controller_->open_file(file);
        w.after_action();
        for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
        GtkWidget* line = named(w.window_, "File name", GTK_TYPE_LABEL);
        if (!line || w.controller_->view().duration_us == 0) return not_run("no song or no file name line");
        auto text = [&] { return std::string(gtk_label_get_text(GTK_LABEL(line))); };
        const std::string song = text(), here = file.substr(0, file.find_last_of('/')), uri = "file://" + file;
        struct Case { const char* what; std::string uris, want; };
        const Case cases[] = { { "two files", uri + "\n" + uri + "\n", "Please drop one file at a time. 2 were dropped, none was opened." },
            { "a folder", "file://" + here + "\n", "A folder cannot be opened. Please drop one MIDI file." },
            { "another kind", "file:///etc/passwd\n", "This is not a MIDI file: passwd" },
            { "a web address", "https://example.com/a.mid\n", "What was dropped is not a file. Please drop one MIDI file." },
            { "a file that is gone", "file:///nowhere/a.mid\n", "This file was not found. It may have been moved, renamed or deleted, or its drive may not be connected." } };
        std::string wrong;
        for (const Case& c : cases) {
            w.open_dropped(c.uris);
            turn(60);
            if (text() != c.want) wrong += std::string(" ") + c.what + " shows \"" + text() + "\";";
            if (w.controller_->view().file_text != song) wrong += std::string(" ") + c.what + ": the song changed;";
        }
        picture(w.window_);
        turn(8600);
        if (text() != song) wrong += " still there after 8.6 s: \"" + text() + "\";";
        w.open_dropped(uri + "\n");
        turn(600);
        if (text() != song) wrong += " a good file shows \"" + text() + "\";";
        return verdict(wrong.empty(), "drops:" + (wrong.empty() ? std::string(" all said, then the song's name again") : wrong));
    }
    if (check == "damaged") {
        GtkWidget* line = named(w.window_, "File name", GTK_TYPE_LABEL);
        if (!line) return not_run("no file name line");
        const std::string held = contents(settings), copy = settings.substr(0, settings.size() - 4) + " (damaged copy).ini";
        w.controller_->toggle_state_chase();   // a remembered option: the file is written now
        w.after_action();
        turn(100);
        const std::string now = contents(settings), text = gtk_label_get_text(GTK_LABEL(line));
        const bool replaced = now != held && now.find("format=1") != std::string::npos, kept = !held.empty() && contents(copy) == held;
        return verdict(replaced && kept && text.find("damaged") != std::string::npos,
            std::string(replaced ? "replaced" : "not replaced") + (kept ? ", the copy holds what it held" : ", no copy") + ", the window says \"" + text + "\"");
    }
    if (check == "slider" || check == "number") {
        w.controller_->open_file(file);
        w.after_action();
        for (int i = 0; i < 100 && w.controller_->view().duration_us == 0; ++i) turn(100);
        w.controller_->select_output(0);
        w.controller_->select_rate_choice(app::RateModelChoice::PerNoteIntervalGate);
        w.controller_->set_processing_value(2000);
        w.after_action();
        w.controller_->play_clicked();
        w.after_action();
        turn(200);
        auto in_force = [&] { return static_cast<long long>(w.controller_->engine().processing_microseconds()); };
        auto shown = [&] { return static_cast<long long>(w.controller_->view().processing_value.value); };
        const bool slider = check == "slider";
        GtkWidget* x = slider ? named(w.window_, "Rate", GTK_TYPE_SCALE) : named(w.window_, "Processing time per event", GTK_TYPE_ENTRY);
        if (!x || in_force() != 2000 || w.controller_->engine().state() != engine::PlaybackState::Playing) return not_run("not playing with the note gate at 2000");
        const double start = slider ? gtk_widget_get_allocated_width(x) / 2.0 : 10;
        if (!mouse(x, GDK_BUTTON_PRESS, start)) return not_run("the control has no window");
        int restarts = 0;
        long long last = in_force();
        for (int step = 1; step <= 4; ++step) {   // well under the half second after which a still drag counts
            mouse(x, GDK_MOTION_NOTIFY, start + 12 * step);
            turn(30);
            if (in_force() != last) { ++restarts; last = in_force(); }
        }
        const long long moved = shown();
        mouse(x, GDK_BUTTON_RELEASE, start + 48);
        turn(60);
        const bool playing = w.controller_->engine().state() == engine::PlaybackState::Playing;
        w.controller_->select_rate_choice(app::RateModelChoice::PerNoteIntervalGate);
        return verdict(restarts == 0 && moved != 2000 && in_force() == moved && playing, "changes in force during the drag: " + std::to_string(restarts) + ", shown at its end " +
            std::to_string(moved) + ", in force after it " + std::to_string(in_force()) + (playing ? ", still playing" : ", not playing"));
    }
    if (check == "capacity") {
        w.controller_->open_file(file);
        w.after_action();
        for (int i = 0; i < 100 && !w.controller_->track_routing_available(); ++i) turn(100);
        if (!w.controller_->track_routing_available()) return not_run("the song has no Track routing");
        std::string found = "no box";
        bool ok = false;
        later(1500, [&] {
            GtkWidget* spin = nullptr;
            walk(w.routing_window_, [&](GtkWidget* x) { if (!spin && GTK_IS_SPIN_BUTTON(x)) spin = x; });
            if (!spin) { gtk_dialog_response(GTK_DIALOG(w.routing_window_), GTK_RESPONSE_CANCEL); return; }
            gtk_widget_grab_focus(spin);
            auto type = [&](const char* t) { gtk_editable_delete_text(GTK_EDITABLE(spin), 0, -1); int at = 0; if (*t) gtk_editable_insert_text(GTK_EDITABLE(spin), t, -1, &at); turn(800); };
            type("5");
            const int typed = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin));
            type("");
            const std::string back = gtk_entry_get_text(GTK_ENTRY(spin));
            ok = typed == 5 && back == "5" && gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin)) == 5;
            found = "typed 5: " + std::to_string(typed) + ", emptied: \"" + back + "\"";
            gtk_dialog_response(GTK_DIALOG(w.routing_window_), GTK_RESPONSE_CANCEL);
        });
        w.open_routing();
        return verdict(ok, found);
    }
#ifndef GAPS_BEFORE
    if (check == "midiin") {
        w.open_midi_in();
        turn(300);
        GtkWidget* window = w.midi_in_window_->widget();
        GtkWidget *use = box_starting(window, "Use MIDI In"), *key = box_starting(window, "Fake keyboard"), *skip = box_starting(window, "Live notes skip");
        if (!use || !key || !skip) return not_run("a box is missing");
        auto on = [](GtkWidget* b) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) != FALSE; };
        std::string wrong;
        if (!on(use) || !on(key)) wrong += " start";
        gtk_button_clicked(GTK_BUTTON(key)); turn(300);
        if (w.controller_->live_input_device_ticked(0) || box_starting(window, "Fake keyboard") != key || on(key)) wrong += " untick";
        gtk_button_clicked(GTK_BUTTON(key)); turn(300);
        if (!w.controller_->live_input_device_ticked(0)) wrong += " tick";
        const bool skipped = w.controller_->live_skips_queue();
        gtk_button_clicked(GTK_BUTTON(skip)); turn(100);
        if (w.controller_->live_skips_queue() == skipped) wrong += " skip";
        gtk_button_clicked(GTK_BUTTON(use)); turn(300);
        if (w.controller_->live_input_on() || on(use)) wrong += " off";
        if (!w.midi_in_window_ || !w.midi_in_window_->alive() || !gtk_widget_get_visible(window)) wrong += " closed";
        else { w.midi_in_window_->close(); w.open_midi_in(); turn(200); if (!w.midi_in_window_->alive()) wrong += " again"; w.close_companions(); }
        return verdict(wrong.empty(), "ticks, switch, skip and opening again;" + (wrong.empty() ? std::string(" all right") : " wrong:" + wrong));
    }
#endif
    return not_run("no such check: " + check);
}
}   // namespace

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) return not_run("no display");
    numbers_with_a_point();
    g_event = eventfd(0, EFD_NONBLOCK);
    const std::string check = argc > 1 ? argv[1] : "", file = argc > 2 && check != "damaged" ? argv[2] : "", settings = check == "damaged" ? (argc > 2 ? argv[2] : "") : argc > 3 ? argv[3] : "";
    const bool needs = check == "folder" || check == "folder-start" || check == "capacity" || check == "lost" || check == "pages" || check == "rescale" || check == "boxes" || check == "light" || check == "tips" || check == "pointer" || check == "saved" || check == "drop" || check == "slider" || check == "number" || check == "songvalues" || check == "presets" || check == "presets-start";
    if (check == "damaged" && access(settings.c_str(), R_OK) != 0) { const int rc = not_run("no settings file"); std::_Exit(rc); }
    if (needs && access(file.c_str(), R_OK) != 0) { const int rc = not_run("no song file"); std::_Exit(rc); }
    const int rc = run(check, file, settings);
    std::fflush(stdout);
    std::_Exit(rc);
}
