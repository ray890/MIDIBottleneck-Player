// "Adjust channels" (Linux): a small tool window beside the Channels page (project decision "Channel overrides"), the
// same as the Windows one (win32/channel_editor_window.h). On top the channels it changes, then Transpose, then a list that picks
// the value (Velocity, Volume and so on) for the four boxes below it: Scale, Shift, Minimum, Maximum. The boxes are scrub-or-type
// boxes with their lists of common values. A change is heard at once on every chosen channel; there is no OK or Cancel. The page,
// the main window and playing stay usable while it is open.
//
// It keeps its own choice of channels (taken from the page when it opens): the page's selection also decides what a click and a
// right-click on the page act on, and choosing a channel here must not change that.
//
// Included by channels_window.cpp only.
#pragma once

#include "gtk_util.h"
#include "scrub_entry.h"

#include "midibn/app/channel_session.h"

#include <algorithm>
#include <functional>
#include <string>

namespace midibn {
namespace gtkui {

class ChannelEditorWindow {
public:
    // `changed`: the session has something new to show (the page processes it, which calls refresh()). `help`: F1 was pressed.
    ChannelEditorWindow(GtkWidget* page, app::ChannelSession* session, std::function<void()> changed, std::function<void()> help)
        : page_(page), session_(session), changed_(std::move(changed)), help_(std::move(help)) {}
    ~ChannelEditorWindow() { close(); }
    ChannelEditorWindow(const ChannelEditorWindow&) = delete;
    ChannelEditorWindow& operator=(const ChannelEditorWindow&) = delete;

    GtkWidget* widget() const { return window_; }
    uint16_t channels() const { return channels_; }
    int value() const { return value_; }   // app::ChannelAdjustValue

    void open(uint16_t channels, int value, GtkWidget* beside)
    {
        channels_ = channels;
        if (value >= 0) value_ = value;
        window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window_), "Adjust channels");
        gtk_window_set_type_hint(GTK_WINDOW(window_), GDK_WINDOW_TYPE_HINT_UTILITY);
        gtk_window_set_transient_for(GTK_WINDOW(window_), GTK_WINDOW(page_));   // above the page, not blocking it
        gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window_), TRUE);
        gtk_window_set_resizable(GTK_WINDOW(window_), FALSE);
        build();
        layout();
        refresh();
        gtk_widget_show_all(outer_);
        place(beside);
        gtk_window_set_focus(GTK_WINDOW(window_), channel_[0]);
        gtk_widget_show(window_);
    }

    void bring_forward()
    {
        if (window_) gtk_window_present(GTK_WINDOW(window_));
    }

    // A middle click on the page: the window goes to that channel and value (-1: keeps the value it has).
    void move_to(uint16_t channels, int value)
    {
        if (!window_) return;
        finish_fields();   // a number still being typed belongs to the channels and the value chosen until now
        channels_ = channels;
        if (value >= 0) value_ = value;
        refresh();
        bring_forward();
    }

    void close()
    {
        if (!window_) return;
        finish_fields();
        closing_ = true;
        if (tip_timer_) { g_source_remove(tip_timer_); tip_timer_ = 0; }
        GtkWidget* const w = window_;
        window_ = nullptr;
        gtk_widget_destroy(w);
    }

    void on_scale_changed()
    {
        if (!window_) return;
        finish_fields();
        layout();
        int x = 0, y = 0;
        gtk_window_get_position(GTK_WINDOW(window_), &x, &y);
        move_on_screen(x, y);
    }

    // a moment after a scale change, once the new letters are in force: the list measures its words again (GTK does it once)
    void letters_changed()
    {
        if (!window_) return;
        rescale_design_sizes(outer_);
        int x = 0, y = 0;
        gtk_window_get_position(GTK_WINDOW(window_), &x, &y);
        move_on_screen(x, y);
    }

    // Shows what the chosen channels have now; touches only what changed (called at the display rate while a song plays).
    void refresh()
    {
        if (!window_) return;
        const app::ChannelGridModel& model = session_->model();
        const bool ready = model.has_snapshot() && !model.detached();
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
            ScrubEntry& f = fields_[i];
            if (f.typing || f.scrubbing) continue;   // the user is in this box; it is shown again when that ends
            Shown now;
            now.known = true;
            now.enabled = ready && channels_ != 0;
            now.view = model.adjustment(channels_, value_, i);
            now.box_value = value_;
            Shown& s = shown_[i];
            if (s.known && s.box_value == now.box_value && !s.moved && s.enabled == now.enabled && s.view.mixed == now.view.mixed && s.view.value == now.view.value &&
                s.view.minimum == now.view.minimum && s.view.maximum == now.view.maximum) continue;
            s = now;
            const bool blank = now.view.mixed || !now.enabled;
            app::NumericFieldView v;
            v.value = blank ? now.view.value + kBlank : now.view.value;
            v.minimum = now.view.minimum;
            v.maximum = blank ? 2 * kBlank : now.view.maximum;
            v.increment = 1;
            v.coarse_units = value_ == app::AdjustPitchBend && i >= app::AdjustShift ? 64 : 1;   // 16,384 steps
            v.coarse_pixels = i == app::AdjustTranspose ? 6 : 2;
            v.fine_units = 1;
            v.fine_pixels = 8;
            v.enabled = now.enabled;
            f.apply(v);
        }
        for (int c = 0; c < 16; ++c) check(channel_[c], ((channels_ >> c) & 1) != 0);
        check(all_, channels_ == 0xFFFF);
        if (gtk_combo_box_get_active(GTK_COMBO_BOX(list_)) != value_) {
            showing_ = true;
            gtk_combo_box_set_active(GTK_COMBO_BOX(list_), value_);
            showing_ = false;
        }
    }

private:
    // While the channels differ a box is empty. Its number is then the first channel's plus kBlank, so that dragging, Up and Down
    // move from the first channel's number, and typing or picking any number, that one too, is a change.
    enum { kBlank = 1000000 };

    struct Shown {
        bool known = false, enabled = false;
        bool moved = false;   // a drag began in the empty box: it shows numbers now
        int box_value = -1;   // which value of the list it was shown for
        app::ChannelAdjustView view;
    };

    static int real_value(const Shown& s, int64_t v)
    {
        const int64_t value = v > kBlank / 2 ? v - kBlank : v;
        return static_cast<int>(std::max<int64_t>(s.view.minimum, std::min<int64_t>(s.view.maximum, value)));
    }

    void check(GtkWidget* button, bool on)
    {
        if ((gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)) != FALSE) == on) return;
        showing_ = true;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), on ? TRUE : FALSE);
        showing_ = false;
    }

    void build()
    {
        outer_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_container_add(GTK_CONTAINER(window_), outer_);
        frame_ = gtk_frame_new("Channels");
        gtk_box_pack_start(GTK_BOX(outer_), frame_, FALSE, FALSE, 0);
        choice_ = gtk_grid_new();
        gtk_container_add(GTK_CONTAINER(frame_), choice_);
        for (int c = 0; c < 16; ++c) {
            channel_[c] = gtk_toggle_button_new_with_label(std::to_string(c + 1).c_str());
            gtk_widget_set_hexpand(channel_[c], TRUE);
            gtk_grid_attach(GTK_GRID(choice_), channel_[c], c % 8, c / 8, 1, 1);
            connect(channel_[c], "toggled", [this, c] { if (!showing_) choose(static_cast<uint16_t>(channels_ ^ (1u << c))); });
        }
        all_ = gtk_toggle_button_new_with_mnemonic("_All");
        gtk_grid_attach(GTK_GRID(choice_), all_, 8, 0, 1, 1);
        connect(all_, "toggled", [this] { if (!showing_) choose(channels_ == 0xFFFF ? 0 : 0xFFFF); });
        numbers_ = gtk_grid_new();
        gtk_box_pack_start(GTK_BOX(outer_), numbers_, FALSE, FALSE, 0);
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
            if (i == app::AdjustScale) {   // the list above the four boxes it belongs to
                list_label_ = gtk_label_new_with_mnemonic("_Value");
                gtk_label_set_xalign(GTK_LABEL(list_label_), 0.0f);
                list_ = gtk_combo_box_text_new();
                for (int v = 0; v < app::kChannelAdjustValueCount; ++v) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(list_), app::channel_adjust_value_name(v));
                gtk_combo_box_set_active(GTK_COMBO_BOX(list_), value_);
                attach_type_ahead(list_);
                gtk_label_set_mnemonic_widget(GTK_LABEL(list_label_), list_);
                gtk_grid_attach(GTK_GRID(numbers_), list_label_, 0, i, 1, 1);
                gtk_grid_attach(GTK_GRID(numbers_), list_, 1, i, 1, 1);
                connect(list_, "changed", [this] {
                    const int picked = gtk_combo_box_get_active(GTK_COMBO_BOX(list_));
                    if (showing_ || closing_ || picked < 0 || picked == value_) return;
                    finish_fields();   // a number still being typed belongs to the value chosen until now
                    value_ = picked;
                    refresh();
                });
            }
            const int row = i < app::AdjustScale ? i : i + 1;
            const app::ChannelAdjustInfo& info = app::channel_adjust_info(value_, i);
            GtkWidget* label = gtk_label_new_with_mnemonic(app::with_access_key(info.label, info.key, '_').c_str());
            gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
            ScrubEntry& f = fields_[i];
            f.init(6);
            gtk_label_set_mnemonic_widget(GTK_LABEL(label), f.entry);   // also the box's name for a screen reader
            gtk_grid_attach(GTK_GRID(numbers_), label, 0, row, 1, 1);
            gtk_grid_attach(GTK_GRID(numbers_), f.entry, 1, row, 1, 1);
            f.to_text = [this, i](int64_t v) {
                const Shown& s = shown_[i];
                if (!s.known || (v == s.view.value + kBlank && !s.moved)) return std::string();
                return app::channel_adjust_text(i, real_value(s, v));
            };
            f.from_text = [this, i](const std::string& text, int64_t& value) {
                const Shown& s = shown_[i];
                std::string plain;
                for (size_t k = 0; k < text.size(); ++k) {
                    if (text.compare(k, 3, "\xE2\x88\x92") == 0) { plain += '-'; k += 2; }   // the typographic minus sign
                    else if (text[k] != ' ') plain += text[k];
                }
                if (plain.empty() && s.view.mixed) { value = s.view.value + kBlank; return true; }   // left empty: nothing changes
                int number = 0;
                if (!app::read_channel_adjust(i, plain, number) || number < s.view.minimum || number > s.view.maximum) return false;
                value = number;
                return true;
            };
            f.commit = [this, i](int64_t v) { field_changed(i, v); };
            f.drag_end = [this] { refresh(); };
            attach_common_values(f.entry, [this, i] {
                const app::ChannelAdjustView& v = shown_[i].view;
                CommonList list;
                list.entries = app::channel_adjust_common_values(value_, i, v.minimum, v.maximum, v.mixed, v.value);
                if (!v.mixed) list.selected = app::common_index_of(list.entries, v.value);
                return list;
            }, [this, i](const app::CommonEntry& e) {
                fields_[i].typing = false;
                field_changed(i, e.value);
            });
        }
        connect_event(window_, "key-press-event", [this](GdkEvent* e) { return on_key(reinterpret_cast<GdkEventKey*>(e)); });
        connect_delete(window_, [this] { leave(); return true; });
    }

    void layout()
    {
        const ScaleStyle& scale = ScaleStyle::instance();
        const int gap = scale.px(3), inner = scale.px(8);
        gtk_container_set_border_width(GTK_CONTAINER(outer_), static_cast<guint>(scale.px(10)));
        gtk_box_set_spacing(GTK_BOX(outer_), scale.px(10));
        gtk_container_set_border_width(GTK_CONTAINER(choice_), static_cast<guint>(inner));
        gtk_grid_set_row_spacing(GTK_GRID(choice_), static_cast<guint>(gap));
        gtk_grid_set_column_spacing(GTK_GRID(choice_), static_cast<guint>(gap));
        for (GtkWidget* c : channel_) gtk_widget_set_size_request(c, scale.px(32), scale.px(24));
        gtk_widget_set_size_request(all_, scale.px(42), scale.px(24));
        gtk_widget_set_margin_start(all_, inner);
        gtk_grid_set_row_spacing(GTK_GRID(numbers_), static_cast<guint>(scale.px(6)));
        gtk_grid_set_column_spacing(GTK_GRID(numbers_), static_cast<guint>(scale.px(12)));
        for (ScrubEntry& f : fields_) gtk_widget_set_size_request(f.entry, scale.px(130), scale.px(23));
        gtk_widget_set_size_request(list_, scale.px(130), scale.px(23));
        gtk_widget_set_margin_top(list_label_, scale.px(8));
        gtk_widget_set_margin_top(list_, scale.px(8));
    }

    // Beside the page where there is room, else over it under the button.
    void place(GtkWidget* beside)
    {
        GtkRequisition own = {};
        gtk_widget_get_preferred_size(outer_, nullptr, &own);
        GdkWindow* const page = gtk_widget_get_window(page_);
        if (!page) return;
        GdkRectangle p = {}, work = {};
        gdk_window_get_frame_extents(page, &p);
        gdk_monitor_get_workarea(gdk_display_get_monitor_at_window(gdk_window_get_display(page), page), &work);
        const int frame = kFrame;
        int x = p.x + p.width, y = p.y;
        if (x + own.width + frame > work.x + work.width) {
            x = p.x - own.width - frame;
            if (x < work.x) {
                int bx = 0, by = 0, ox = 0, oy = 0;
                gdk_window_get_origin(page, &ox, &oy);
                gtk_widget_translate_coordinates(beside, page_, 0, gtk_widget_get_allocated_height(beside), &bx, &by);
                x = ox + bx;
                y = oy + by + ScaleStyle::instance().px(4);
            }
        }
        move_on_screen(x, y);
    }

    enum { kFrame = 12 };   // room for the window's own frame

    void move_on_screen(int x, int y)
    {
        GtkRequisition own = {};
        gtk_widget_get_preferred_size(outer_, nullptr, &own);
        GdkWindow* const at = gtk_widget_get_window(gtk_widget_get_realized(window_) ? window_ : page_);
        if (!at) return;
        GdkRectangle work = {};
        gdk_monitor_get_workarea(gdk_display_get_monitor_at_window(gdk_window_get_display(at), at), &work);
        x = std::max(work.x, std::min(x, work.x + work.width - own.width - kFrame));
        y = std::max(work.y, std::min(y, work.y + work.height - own.height - 3 * kFrame));
        gtk_window_move(GTK_WINDOW(window_), x, y);
    }

    void finish_fields()
    {
        for (ScrubEntry& f : fields_) {
            if (f.entry && f.typing) f.commit_text();
            f.armed = f.scrubbing = false;
        }
    }

    void field_changed(int which, int64_t raw)
    {
        if (closing_ || !window_) return;
        Shown& s = shown_[which];
        if (!s.enabled) return;
        if (raw == s.view.value + kBlank && !s.moved) return;   // left empty
        const std::string error = session_->request_adjustment(channels_, value_, which, real_value(s, raw));
        s.moved = true;   // the box is shown again from what the channels have now
        fields_[which].view.value = raw;
        fields_[which].show_value();
        changed_();
        refresh();
        if (!error.empty() && window_) show_tip(fields_[which].entry, error);
    }

    void choose(uint16_t channels)
    {
        finish_fields();   // a number still being typed belongs to the channels chosen until now
        channels_ = channels;
        refresh();
    }

    void leave()
    {
        const bool active = window_ && gtk_window_is_active(GTK_WINDOW(window_));
        close();
        if (active) gtk_window_present(GTK_WINDOW(page_));   // so that no other program's window comes forward
    }

    // The channels are one stop of the Tab key, as on Windows; the arrow keys move between them (GTK does that by itself).
    bool on_key(GdkEventKey* k)
    {
        if (k->keyval == GDK_KEY_F1) { help_(); return true; }
        GtkWidget* const focus = gtk_window_get_focus(GTK_WINDOW(window_));
        if (k->keyval == GDK_KEY_Escape) {
            for (const ScrubEntry& f : fields_) if (f.entry == focus && f.typing) return false;   // Escape undoes the typing first
            leave();
            return true;
        }
        const bool back = k->keyval == GDK_KEY_ISO_Left_Tab || (k->keyval == GDK_KEY_Tab && (k->state & GDK_SHIFT_MASK) != 0);
        if ((!back && k->keyval != GDK_KEY_Tab) || (k->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) != 0) return false;
        for (int c = 0; c < 16; ++c) if (channel_[c] == focus) last_channel_ = c;
        const int stops = 3 + app::kChannelAdjustNumberCount;
        GtkWidget* stop[stops];
        int n = 0;
        stop[n++] = channel_[last_channel_];
        stop[n++] = all_;
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
            if (i == app::AdjustScale) stop[n++] = list_;
            stop[n++] = fields_[i].entry;
        }
        int at = back ? 0 : stops - 1;   // nothing has the keyboard (after a drag): Tab goes to the first, Shift+Tab to the last
        for (int i = 0; i < stops; ++i) if (focus && (stop[i] == focus || gtk_widget_is_ancestor(focus, stop[i]))) at = i;   // (the list's focus is on a button inside it)
        for (int i = 0; i < stops; ++i) {
            at = (at + (back ? stops - 1 : 1)) % stops;
            if (gtk_widget_get_sensitive(stop[at])) { gtk_widget_grab_focus(stop[at]); break; }
        }
        gtk_window_set_focus_visible(GTK_WINDOW(window_), TRUE);
        return true;
    }

    void show_tip(GtkWidget* at, const std::string& text)
    {
        if (!tip_) {
            tip_ = gtk_popover_new(at);
            gtk_popover_set_modal(GTK_POPOVER(tip_), FALSE);
            tip_text_ = gtk_label_new("");
            gtk_container_add(GTK_CONTAINER(tip_), tip_text_);
            gtk_container_set_border_width(GTK_CONTAINER(tip_), 8);
            gtk_widget_show(tip_text_);
        }
        gtk_label_set_text(GTK_LABEL(tip_text_), text.c_str());
        gtk_popover_set_relative_to(GTK_POPOVER(tip_), at);
        gtk_popover_popup(GTK_POPOVER(tip_));
        if (tip_timer_) g_source_remove(tip_timer_);
        tip_timer_ = g_timeout_add(4000, [](gpointer data) -> gboolean {
            ChannelEditorWindow* self = static_cast<ChannelEditorWindow*>(data);
            self->tip_timer_ = 0;
            if (self->tip_) gtk_popover_popdown(GTK_POPOVER(self->tip_));
            return G_SOURCE_REMOVE;
        }, this);
    }

    GtkWidget* page_;
    app::ChannelSession* session_;
    std::function<void()> changed_, help_;
    GtkWidget *window_ = nullptr, *outer_ = nullptr, *frame_ = nullptr, *choice_ = nullptr, *numbers_ = nullptr;
    GtkWidget *all_ = nullptr, *list_ = nullptr, *list_label_ = nullptr, *tip_ = nullptr, *tip_text_ = nullptr;
    GtkWidget* channel_[16] = {};
    ScrubEntry fields_[app::kChannelAdjustNumberCount];
    Shown shown_[app::kChannelAdjustNumberCount];
    uint16_t channels_ = 0;
    int value_ = app::AdjustVelocity;
    int last_channel_ = 0;
    bool closing_ = false, showing_ = false;
    guint tip_timer_ = 0;
};

}   // namespace gtkui
}   // namespace midibn
