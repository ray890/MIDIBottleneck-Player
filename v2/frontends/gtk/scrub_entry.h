// The main window's scrub-or-type number field (Linux): type a value, or press button 1 on the box and drag sideways to
// change it. Moved out of main_window.cpp so tests/gtk_scrub_entry_check.cpp can drive it under Xvfb.
#pragma once

#include "gtk_util.h"

#include "midibn/app/player_controller.h"
#include "midibn/app/common_values.h"
#include "midibn/app/ui_mappings.h"
#include "midibn/format/net_format.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>

namespace midibn {
namespace gtkui {

struct ScrubEntry {
    GtkWidget* entry = nullptr;
    app::NumericFieldView view;
    bool typing = false, armed = false, scrubbing = false, applying = false;
    double press_x = 0;
    int64_t start_value = 0, pixels = 0;
    format::NumberCulture culture;
    std::function<void(int64_t)> commit;   // `scrubbing` is true while a drag gives the value
    std::function<void()> drag_end;        // once when a drag that moved ends
    std::function<int64_t(int64_t, int64_t)> mapper;   // pointer travel -> value for the mapped fields
    // the box's own text, as Windows' scrub_field_set_text (the Sonivox page's boxes: digits only, "No limit", the
    // step in milliseconds); when set, they are used whether or not the box has the focus. Unset (the main window): as before.
    std::function<std::string(int64_t)> to_text;
    std::function<bool(const std::string&, int64_t&)> from_text;

    // a box with decimals == 3 shows the value (microseconds) as milliseconds with three decimals ("0.100").
    std::string plain_text(int64_t value) const
    {
        if (to_text) return to_text(value);
        return view.decimals == 3 ? app::common_value_us_as_ms3_text(value) : std::to_string(value);
    }
    bool parse_text(const std::string& text, int64_t& value) const
    {
        if (from_text) return from_text(text, value);
        if (view.decimals == 3) return app::common_value_ms_text_to_us(text, value);
        int32_t parsed = 0;
        if (!app::try_parse_int32(text, true, parsed, culture)) return false;
        value = parsed;
        return true;
    }

    void init(int width_chars)
    {
        entry = gtk_entry_new();
        gtk_entry_set_alignment(GTK_ENTRY(entry), 1.0f);
        gtk_entry_set_width_chars(GTK_ENTRY(entry), width_chars);
        gtk_entry_set_max_width_chars(GTK_ENTRY(entry), width_chars);
        gtk_widget_add_events(entry, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK);
        g_object_set_data(G_OBJECT(entry), "midibn-scrub", this);   // a window asks whether this box is being typed in (Escape then undoes, as on Windows)
        connect(entry, "changed", [this] { if (!applying) typing = true; });
        connect(entry, "activate", [this] { commit_text(); });
        connect_event(entry, "focus-in-event", [this](GdkEvent*) {
            applying = true;
            gtk_entry_set_text(GTK_ENTRY(entry), plain_text(view.value).c_str());
            applying = false;
            return false;
        });
        connect_event(entry, "focus-out-event", [this](GdkEvent*) {
            if (typing) commit_text();
            typing = false;
            show_value();
            return false;
        });
        connect_event(entry, "button-press-event", [this](GdkEvent* e) {
            GdkEventButton* b = reinterpret_cast<GdkEventButton*>(e);
            if (b->type == GDK_2BUTTON_PRESS || b->type == GDK_3BUTTON_PRESS) {
                // a double-click opens the list of common values (gtk_util.cpp), whose menu takes the pointer, so
                // the button release never reaches the box; the press before it must not leave the box ready to drag.
                armed = false;
                scrubbing = false;
            }
            else if (b->button == 1 && b->type == GDK_BUTTON_PRESS && gtk_widget_get_sensitive(entry)) {
                armed = true;
                scrubbing = false;
                press_x = b->x_root;
                start_value = view.value;
                pixels = 0;
            }
            return false;
        });
        connect_event(entry, "motion-notify-event", [this](GdkEvent* e) {
            GdkEventMotion* m = reinterpret_cast<GdkEventMotion*>(e);
            if (!armed) return false;
            if ((m->state & GDK_BUTTON1_MASK) == 0) {   // the button is up (its release went elsewhere): no drag
                const bool was = scrubbing;
                armed = false;
                scrubbing = false;
                if (was && drag_end) drag_end();   //
                return false;
            }
            const double dx = m->x_root - press_x;
            if (!scrubbing && std::fabs(dx) > app::ScrubField::kDragThreshold) {
                scrubbing = true;
                typing = false;
                gtk_widget_grab_focus(gtk_widget_get_toplevel(entry));
            }
            if (!scrubbing) return false;
            const bool fine = (m->state & GDK_SHIFT_MASK) != 0;
            pixels = static_cast<int64_t>(dx);
            int64_t value;
            if (view.scrub != app::ScrubKind::None && mapper && !fine) value = mapper(start_value, pixels);
            else if (fine) value = start_value + pixels / std::max(1, view.fine_pixels) * view.fine_units;
            else value = start_value + pixels / std::max(1, view.coarse_pixels) * view.coarse_units;
            value = std::max(view.minimum, std::min(view.maximum, value));
            if (value != view.value && commit) commit(value);
            return true;
        });
        connect_event(entry, "button-release-event", [this](GdkEvent*) {
            const bool was = scrubbing;
            armed = false;
            scrubbing = false;
            if (was && drag_end) drag_end();   //
            return was;
        });
        connect_event(entry, "key-press-event", [this](GdkEvent* e) {
            GdkEventKey* k = reinterpret_cast<GdkEventKey*>(e);
            if (k->keyval == GDK_KEY_Escape) { typing = false; show_value(); return true; }
            const guint key = plain_key(k->keyval);   // the number pad too
            if ((key == GDK_KEY_Up || key == GDK_KEY_Down) && !(k->state & GDK_MOD1_MASK)) {   // Alt+Down opens the list (gtk_util.cpp), it is not a step
                int64_t base = view.value;
                if (typing) {
                    int64_t parsed = 0;
                    if (parse_text(gtk_entry_get_text(GTK_ENTRY(entry)), parsed)) base = parsed;
                }
                int64_t value = base + (key == GDK_KEY_Up ? 1 : -1) * std::max<int64_t>(1, view.increment);
                value = std::max(view.minimum, std::min(view.maximum, value));
                typing = false;
                if (commit && value != view.value) commit(value);
                else show_value();   // the step came back to the value in force (60 typed over 61, then Up; or a refused text at the limit): the typed text stayed in the box
                return true;
            }
            return false;
        });
    }

    void show_value()
    {
        applying = true;
        std::string text = (to_text || gtk_widget_has_focus(entry) || view.decimals == 3) ? plain_text(view.value) : format::format_n0(view.value, culture);
        if (text != gtk_entry_get_text(GTK_ENTRY(entry))) gtk_entry_set_text(GTK_ENTRY(entry), text.c_str());
        applying = false;
    }

    void apply(const app::NumericFieldView& v)
    {
        view = v;
        gtk_widget_set_visible(entry, v.visible);
        gtk_widget_set_sensitive(entry, v.enabled);
        set_tooltip(entry, v.tooltip);
        if (!typing) show_value();
    }

    void commit_text()
    {
        int64_t parsed = 0;
        const std::string text = gtk_entry_get_text(GTK_ENTRY(entry));
        typing = false;
        if (parse_text(text, parsed) && parsed >= view.minimum && parsed <= view.maximum) {
            if (commit && parsed != view.value) commit(parsed);
        }
        show_value();
    }
};

}   // namespace gtkui
}   // namespace midibn
