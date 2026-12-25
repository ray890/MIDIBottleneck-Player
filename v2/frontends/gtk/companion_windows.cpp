// Opens the companion windows from the main window; the MIDI In window itself is here too.
#include "main_window.h"

#include "midibn/app/ui_mappings.h"

#include <algorithm>

namespace midibn {
namespace gtkui {

namespace {

// The MIDI In window: the switch, the input devices with a tick each, "Live notes skip the song's queue" and the real state in words
// (the same words as Windows' midi_in_window.cpp).
class MidiInWindow : public CompanionWindow {
public:
    MidiInWindow(CompanionHost& host, const MidiInActions& actions) : controller_(host.controller), actions_(actions)
    {
        window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window_), "MIDI In");
        gtk_window_set_transient_for(GTK_WINDOW(window_), GTK_WINDOW(host.main_window));
        gtk_window_set_type_hint(GTK_WINDOW(window_), GDK_WINDOW_TYPE_HINT_DIALOG);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_container_set_border_width(GTK_CONTAINER(box), 12);
        gtk_container_add(GTK_CONTAINER(window_), box);
        auto add = [&](GtkWidget* w, bool grows = false) { gtk_box_pack_start(GTK_BOX(box), w, grows, TRUE, 0); return w; };
        auto paragraph = [&](const char* text) {
            GtkWidget* l = make_label(text);
            wrap_text(l, 70);
            return add(l);
        };
        on_ = add(gtk_check_button_new_with_label("Use MIDI In (play live from the devices ticked below)"));
        connect(on_, "toggled", [this] { if (!filling_) { actions_.toggle_on(); refresh_texts(); } });
        paragraph("Input devices. Tick the ones you want to play from. A ticked device that is unplugged stays in the list, and MIDI In "
                  "listens to it again as soon as it is back.");
        GtkWidget* scroller = add(gtk_scrolled_window_new(nullptr, nullptr), true);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroller), GTK_SHADOW_IN);
        scroller_ = scroller;
        list_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_container_set_border_width(GTK_CONTAINER(list_), 4);
        atk_object_set_name(gtk_widget_get_accessible(list_), "MIDI input devices");
        gtk_container_add(GTK_CONTAINER(scroller), list_);
        skip_ = add(gtk_check_button_new_with_label("Live notes skip the song's queue"));
        connect(skip_, "toggled", [this] {
            if (filling_) return;
            controller_->set_live_skips_queue(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(skip_)) != FALSE);
            actions_.skip_changed();
        });
        paragraph("On: the keys you play sound at once, without the song's fixed delay. This works with the built-in synths; other outputs have one queue, which the keys join.\n\n"
                  "Off: while a song plays, the keys go through the song's queue, with its slowdown, Channels settings and Statistics. While it is stopped or paused, they sound at once, still with the Channels settings and Statistics.\n\n"
                  "Track routing never changes the keys you play. A change counts for the song's queue at the next Play, Seek or Pause, and at once for keys that sound on their own.");   // as on Windows (win32/midi_in_window.cpp)
        status_ = paragraph("");
        GtkWidget* buttons = add(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8));
        GtkWidget* again = gtk_button_new_with_label("Look for devices again");
        gtk_box_pack_start(GTK_BOX(buttons), again, FALSE, FALSE, 0);
        connect(again, "clicked", [this] { look(); });
        GtkWidget* close_button = gtk_button_new_with_label("Close");
        gtk_box_pack_end(GTK_BOX(buttons), close_button, FALSE, FALSE, 0);
        connect(close_button, "clicked", [this] { close(); });
        connect(window_, "destroy", [this] { forget(); });
        connect_event(window_, "key-press-event", [this](GdkEvent* e) {
            if (reinterpret_cast<GdkEventKey*>(e)->keyval != GDK_KEY_Escape) return false;
            close();
            return true;
        });
        look();
        size_for_scale();
        gtk_widget_show_all(window_);
        timer_ = g_timeout_add(500, [](gpointer d) -> gboolean {
            MidiInWindow* w = static_cast<MidiInWindow*>(d);
            if (w->actions_.look_often) w->look(); else w->refresh_texts();
            return G_SOURCE_CONTINUE;
        }, this);
    }
    ~MidiInWindow() override { close(); }

    GtkWidget* widget() const override { return window_; }
    void on_refresh() override { refresh_texts(); }
    void on_scale_changed() override { if (window_) size_for_scale(); }
    bool alive() const override { return window_ != nullptr; }
    void close() override
    {
        GtkWidget* w = window_;
        forget();
        if (w) gtk_widget_destroy(w);
    }

    // Reads the devices again. The same devices with another tick or connection are changed in place, so the keyboard keeps its place.
    void look()
    {
        if (!window_) return;
        const std::vector<app::PlayerController::LiveInputListItem> list = controller_->live_input_list();
        filling_ = true;
        bool same = listed_ && !list.empty() && list.size() == names_.size();
        for (size_t i = 0; same && i < list.size(); ++i) same = list[i].name == names_[i];
        if (!same && !(listed_ && list.empty() && names_.empty())) {
            std::string focused;
            for (size_t i = 0; i < ticks_.size(); ++i) if (gtk_window_get_focus(GTK_WINDOW(window_)) == ticks_[i]) focused = names_[i];
            GList* old = gtk_container_get_children(GTK_CONTAINER(list_));
            for (GList* it = old; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
            g_list_free(old);
            names_.clear();
            ticks_.clear();
            for (const app::PlayerController::LiveInputListItem& item : list) {
                GtkWidget* tick = gtk_check_button_new_with_label("");
                const std::string name = item.name;
                connect(tick, "toggled", [this, tick, name] {
                    if (filling_) return;
                    actions_.set_device(name, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tick)) != FALSE);
                    look_soon();   // not here: the list may lose this very tick box (a device that is not connected, unticked)
                });
                gtk_box_pack_start(GTK_BOX(list_), tick, FALSE, FALSE, 0);
                names_.push_back(name);
                ticks_.push_back(tick);
                if (name == focused && !focused.empty()) gtk_widget_grab_focus(tick);
            }
            if (list.empty()) gtk_box_pack_start(GTK_BOX(list_), make_label("(no MIDI input devices found)"), FALSE, FALSE, 0);
            gtk_widget_show_all(list_);
            listed_ = true;
        }
        for (size_t i = 0; i < ticks_.size(); ++i) {
            const std::string text = shown_text(list[i].name) + (list[i].connected ? "" : "   (not connected)");
            const gchar* before = gtk_button_get_label(GTK_BUTTON(ticks_[i]));
            if (!before || text != before) gtk_button_set_label(GTK_BUTTON(ticks_[i]), text.c_str());
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ticks_[i]), list[i].ticked);
        }
        filling_ = false;
        refresh_texts();
    }

private:
    void look_soon()
    {
        if (!window_ || look_id_ != 0) return;
        look_id_ = g_idle_add([](gpointer d) -> gboolean {
            MidiInWindow* w = static_cast<MidiInWindow*>(d);
            w->look_id_ = 0;
            w->look();
            return G_SOURCE_REMOVE;
        }, this);
    }
    void refresh_texts()
    {
        if (!window_) return;
        const bool was = filling_;
        filling_ = true;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(on_), controller_->live_input_on());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(skip_), controller_->live_skips_queue());
        std::string text = controller_->live_input_status_text();
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        set_text(GTK_LABEL(status_), shown_text(text));
        filling_ = was;
    }
    void size_for_scale()
    {
        const int percent = ScaleStyle::instance().percent();
        gtk_widget_set_size_request(scroller_, -1, app::scale_metric(120, percent));
        gtk_window_resize(GTK_WINDOW(window_), app::scale_metric(480, percent), 1);
    }
    void forget()   // the window is gone or going
    {
        if (timer_ != 0) g_source_remove(timer_);
        if (look_id_ != 0) g_source_remove(look_id_);
        timer_ = look_id_ = 0;
        window_ = nullptr;
    }

    app::PlayerController* controller_;
    MidiInActions actions_;
    GtkWidget *window_ = nullptr, *on_ = nullptr, *scroller_ = nullptr, *list_ = nullptr, *skip_ = nullptr, *status_ = nullptr;
    std::vector<std::string> names_;   // the device of each tick box
    std::vector<GtkWidget*> ticks_;
    bool filling_ = false, listed_ = false;
    guint timer_ = 0, look_id_ = 0;
};

}   // namespace

std::unique_ptr<CompanionWindow> create_midi_in_window(CompanionHost& host, const MidiInActions& actions)
{
    return std::unique_ptr<CompanionWindow>(new MidiInWindow(host, actions));
}

void midi_in_window_look(CompanionWindow* window) { static_cast<MidiInWindow*>(window)->look(); }

void MainWindow::open_analysis()
{
    if (!controller_->has_song()) return;
    std::unique_ptr<CompanionWindow> window = create_analysis_window(host_);
    if (window) analysis_windows_.push_back(std::move(window));
    after_action();
}

void MainWindow::open_channels()
{
    if (channels_window_ && channels_window_->alive()) {
        gtk_window_present(GTK_WINDOW(channels_window_->widget()));
        return;
    }
    channels_window_ = create_channels_window(host_);
    after_action();
}
void MainWindow::open_midi_in()
{
    if (!controller_->live_input_available()) return;
    if (midi_in_window_ && midi_in_window_->alive()) {
        midi_in_window_look(midi_in_window_.get());
        gtk_window_present(GTK_WINDOW(midi_in_window_->widget()));
        return;
    }
    MidiInActions actions;
    actions.toggle_on = [this] { toggle_midi_in(); };
    actions.set_device = [this](const std::string& name, bool ticked) { set_midi_in_device(name, ticked); };
    actions.skip_changed = [this] { after_action(); };   // saves it too
    actions.look_often = port_watch_ == nullptr;
    midi_in_window_ = create_midi_in_window(host_, actions);
}
void MainWindow::open_routing()
{
    if (!controller_->track_routing_available() || routing_window_) return;
    show_track_routing_dialog(host_, &routing_window_);
    routing_window_ = nullptr;
    after_action();
}

}   // namespace gtkui
}   // namespace midibn
