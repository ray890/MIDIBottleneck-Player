// Small helpers shared by the GTK windows: signal connection with C++ callables, the Application scale (a CSS provider),
// and a few text conversions.
#pragma once

#include <gtk/gtk.h>

#include "midibn/app/common_values.h"
#include "midibn/app/error_text.h"

#include <functional>
#include <clocale>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {

inline const char* const kProductName = "MIDIBottleneck Player";

// (review of an earlier change): from the moment the main window starts closing (the controller's shutdown()
// runs on its own thread) until that close fails or ends, no click, key or edit reaches a handler connected with connect,
// connect_arg or connect_event below: the controller's "between the two calls the front end calls nothing else", in every
// window of the player (main window, synth and FM pages, companions), at once and not only once the window is grayed.
// Only user-input signals are held back; destroy, focus, drawing, layout and tooltips run as usual.
inline bool& input_frozen_flag() { static bool frozen = false; return frozen; }
inline void set_input_frozen(bool frozen) { input_frozen_flag() = frozen; }
inline bool input_frozen() { return input_frozen_flag(); }

namespace detail {
inline bool is_user_input_signal(const char* signal)
{
    static const char* const kInput[] = { "clicked", "toggled", "changed", "value-changed", "activate", "popup", "row-selected",
        "row-activated", "icon-press", "edited", "scale-changed", "key-press-event", "key-release-event", "button-press-event",
        "button-release-event", "motion-notify-event", "scroll-event" };
    for (const char* s : kInput) if (g_strcmp0(s, signal) == 0) return true;
    return false;
}
template <class F>
struct Holder {
    F fn;
};
template <class F>
void destroy_holder(gpointer data, GClosure*)
{
    delete static_cast<Holder<F>*>(data);
}
}   // namespace detail

// connect(widget, "clicked", [=] { ... });          signals with no arguments besides the instance
template <class F>
gulong connect(gpointer instance, const char* signal, F fn)
{
    auto* holder = new detail::Holder<F>{ std::move(fn) };
    auto trampoline = +[](gpointer, gpointer data) { static_cast<detail::Holder<F>*>(data)->fn(); };
    auto guarded = +[](gpointer, gpointer data) { if (!input_frozen()) static_cast<detail::Holder<F>*>(data)->fn(); };
    return g_signal_connect_data(instance, signal, detail::is_user_input_signal(signal) ? G_CALLBACK(guarded) : G_CALLBACK(trampoline), holder, detail::destroy_holder<F>, static_cast<GConnectFlags>(0));
}

// Signals with one pointer argument (for example "row-selected"): fn() is called, the argument is ignored.
template <class F>
gulong connect_arg(gpointer instance, const char* signal, F fn)
{
    auto* holder = new detail::Holder<F>{ std::move(fn) };
    auto trampoline = +[](gpointer, gpointer, gpointer data) { static_cast<detail::Holder<F>*>(data)->fn(); };
    auto guarded = +[](gpointer, gpointer, gpointer data) { if (!input_frozen()) static_cast<detail::Holder<F>*>(data)->fn(); };
    return g_signal_connect_data(instance, signal, detail::is_user_input_signal(signal) ? G_CALLBACK(guarded) : G_CALLBACK(trampoline), holder, detail::destroy_holder<F>, static_cast<GConnectFlags>(0));
}

// Signals whose handler takes an event and returns gboolean: fn(GdkEvent*) -> bool (true = handled).
template <class F>
gulong connect_event(gpointer instance, const char* signal, F fn)
{
    auto* holder = new detail::Holder<F>{ std::move(fn) };
    auto trampoline = +[](GtkWidget*, GdkEvent* event, gpointer data) -> gboolean {
        return static_cast<detail::Holder<F>*>(data)->fn(event) ? TRUE : FALSE;
    };
    auto guarded = +[](GtkWidget*, GdkEvent* event, gpointer data) -> gboolean {
        if (input_frozen()) return TRUE;   // held back (handled): the widget's own handling does not run either
        return static_cast<detail::Holder<F>*>(data)->fn(event) ? TRUE : FALSE;
    };
    return g_signal_connect_data(instance, signal, detail::is_user_input_signal(signal) ? G_CALLBACK(guarded) : G_CALLBACK(trampoline), holder, detail::destroy_holder<F>, static_cast<GConnectFlags>(0));
}

// "delete-event": fn() -> bool (true = keep the window open).
template <class F>
gulong connect_delete(gpointer instance, F fn)
{
    auto* holder = new detail::Holder<F>{ std::move(fn) };
    auto trampoline = +[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
        return static_cast<detail::Holder<F>*>(data)->fn() ? TRUE : FALSE;
    };
    return g_signal_connect_data(instance, "delete-event", G_CALLBACK(trampoline), holder, detail::destroy_holder<F>, static_cast<GConnectFlags>(0));
}

// "draw": fn(cairo_t*, GtkWidget*) -> void; the widget gets the default draw handler afterwards only if it is not a
// drawing area (this helper is for drawing areas).
template <class F>
gulong connect_draw(gpointer instance, F fn)
{
    auto* holder = new detail::Holder<F>{ std::move(fn) };
    auto trampoline = +[](GtkWidget* widget, cairo_t* cr, gpointer data) -> gboolean {
        static_cast<detail::Holder<F>*>(data)->fn(cr, widget);
        return FALSE;
    };
    return g_signal_connect_data(instance, "draw", G_CALLBACK(trampoline), holder, detail::destroy_holder<F>, static_cast<GConnectFlags>(0));
}

// Text for a label, title, tooltip or menu: GTK needs UTF-8, but a Linux file name or port name may hold any bytes. Bytes that are not
// UTF-8 become the replacement character; correct text is unchanged. For showing only, never for opening a file.
inline std::string shown_text(const std::string& text)
{
    if (g_utf8_validate(text.c_str(), -1, nullptr)) return text;
    gchar* valid = g_utf8_make_valid(text.c_str(), -1);
    std::string result = valid;
    g_free(valid);
    return result;
}
// The key without its number pad: with Num Lock off the pad's arrows, Home, End, Page Up and Down and Delete have key values of their own
// in GTK; on Windows they are the ordinary keys. The pad's Enter keeps its own value.
inline guint plain_key(guint keyval)
{
    switch (keyval) {
    case GDK_KEY_KP_Left: return GDK_KEY_Left;
    case GDK_KEY_KP_Right: return GDK_KEY_Right;
    case GDK_KEY_KP_Up: return GDK_KEY_Up;
    case GDK_KEY_KP_Down: return GDK_KEY_Down;
    case GDK_KEY_KP_Home: return GDK_KEY_Home;
    case GDK_KEY_KP_End: return GDK_KEY_End;
    case GDK_KEY_KP_Page_Up: return GDK_KEY_Page_Up;
    case GDK_KEY_KP_Page_Down: return GDK_KEY_Page_Down;
    case GDK_KEY_KP_Delete: return GDK_KEY_Delete;
    default: return keyval;
    }
}
// Call once, right after gtk_init: GTK takes over the desktop's language, and in many of them printf then writes 1,5. The program writes
// every number with a point, as on Windows (half of its numbers did already, whatever the language).
inline void numbers_with_a_point() { std::setlocale(LC_NUMERIC, "C"); }

inline void set_text(GtkLabel* label, const std::string& text)
{
    const std::string shown = shown_text(text);
    if (shown != gtk_label_get_text(label)) gtk_label_set_text(label, shown.c_str());
}

inline GtkWidget* make_label(const char* text, float xalign = 0.0f)
{
    GtkWidget* label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), xalign);
    return label;
}

// the desktop's theme is a dark one (its text is light). Follows a change of the theme.
bool dark_theme();
// A text colour chosen for light windows (0xRRGGBB), as "#rrggbb": unchanged on a light theme; on a dark one a lighter shade of it, at
// least 4.5 to 1 against backgrounds up to #484848 (the orange #9c4400 becomes #ffa040, as on Android's dark theme).
std::string text_colour(unsigned rgb);
// The work area of the monitor `near` is on; without one, of the primary or the first monitor. Zero size when there is none.
GdkRectangle work_area_of(GtkWidget* near);

inline void add_class(GtkWidget* widget, const char* name) { gtk_style_context_add_class(gtk_widget_get_style_context(widget), name); }

// True when the pixel font files were found and added for this program (used at 50 %).
bool pixel_font_available();

// The Application scale: one CSS provider for the whole program (all windows). Percent 50..200.
// LINREST: a width or a box's gap in design units: set for the Application scale now, and set again by rescale_design_sizes() for everything
// in a window that stays open while the scale changes (the synth windows kept the sizes of the old scale).
void set_design_width(GtkWidget* w, int design_w);
void set_design_gap(GtkWidget* box, int design_gap);
void rescale_design_sizes(GtkWidget* root);

class ScaleStyle {
public:
    static ScaleStyle& instance();
    void set_percent(int percent);
    int percent() const { return percent_; }
    // Canonical pixels (96 dpi design) scaled by the Application scale, never 0 for non-zero input.
    int px(int canonical) const;

private:
    ScaleStyle();
    int percent_ = 100;
    GtkCssProvider* provider_ = nullptr;
};

// a list of common values for a number box (a GtkEntry). Double-click (or Alt+Down, F4) opens a menu under the
// box with the values (the default marked), then "Custom...", which only puts the caret in the box. A pick is handed to `pick`, which
// puts the value into the box the way typing it would (gtk_entry_set_text, so the box's own "changed" handling, validation and
// Apply rules apply). A box that is not sensitive opens nothing.
struct CommonList {
    std::vector<app::CommonEntry> entries;
    int selected = -1;   // the entry equal to the value in use (checked), or -1
};
void attach_common_values(GtkWidget* entry, std::function<CommonList()> list, std::function<void(const app::CommonEntry&)> pick);
// The menu the box would show (nullptr when the box has no list, is greyed or the list is empty); the caller shows or destroys it.
// Items are activated like a click: the last one is "Custom...". Exposed for the self-check.
GtkWidget* build_common_menu(GtkWidget* entry);

// (project decision "Default marking", 11-20): "(default)" shows only in the open list, not in the closed box. For a text drop-down
// (GtkComboBoxText, or a GtkComboBox whose first cell is a text cell): the closed button shows the chosen line without " (default)";
// the open list and gtk_combo_box_text_get_active_text keep the full line.
void hide_default_mark_when_closed(GtkWidget* combo);

// (platform parity, project decision): typing a letter in a closed drop-down box (GtkComboBox whose text is model column 0)
// selects the next item that starts with that letter (case-insensitive, wrapping; greyed rows skipped), as a Windows list box does.
// Item names are not changed.
void attach_type_ahead(GtkWidget* combo);
// The item that typing `letter` in a box whose chosen item is `active` selects, or -1 (pure, for the self-check).
int type_ahead_target(const std::vector<std::string>& items, const std::vector<bool>& enabled, int active, gunichar letter);

// Sets the tooltip text of a widget (an empty text removes it).
inline void set_tooltip(GtkWidget* widget, const std::string& text)
{
    if (text.empty()) gtk_widget_set_tooltip_text(widget, nullptr);
    else gtk_widget_set_tooltip_text(widget, shown_text(text).c_str());
}

// the line distance of a text with several lines. At 50 % the pixel font's lines are 8 pixels apart, so a
// letter's tail touched the line below: 10 there. Follows a later change of the Application scale.
inline void space_lines(GtkWidget* label)
{
#if PANGO_VERSION_CHECK(1, 50, 0)
    static const char* const key = "midibn-spaced-lines";
    auto apply = +[](GtkWidget* l, gpointer) {
        const bool now = ScaleStyle::instance().percent() == 50, was = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l), key)) == 2;
        if (now == was) return;
        g_object_set_data(G_OBJECT(l), key, GINT_TO_POINTER(now ? 2 : 1));
        PangoAttrList* attrs = now ? pango_attr_list_new() : nullptr;
        if (attrs) pango_attr_list_insert(attrs, pango_attr_line_height_new_absolute(10 * PANGO_SCALE));
        gtk_label_set_attributes(GTK_LABEL(l), attrs);
        if (attrs) pango_attr_list_unref(attrs);
    };
    if (!g_object_get_data(G_OBJECT(label), key)) {
        g_object_set_data(G_OBJECT(label), key, GINT_TO_POINTER(1));
        g_signal_connect(label, "style-updated", G_CALLBACK(apply), nullptr);
    }
    apply(label, nullptr);
#else
    (void)label;
#endif
}

// A text that wraps. `chars` is its natural width: small, so that it wraps to its column instead of widening it, or the width it asks for.
inline void wrap_text(GtkWidget* label, int chars = 8)
{
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), chars);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    space_lines(label);
}

// The same for the texts of a message box.
inline void space_message(GtkWidget* dialog)
{
    GList* texts = gtk_container_get_children(GTK_CONTAINER(gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(dialog))));
    for (GList* t = texts; t; t = t->next) if (GTK_IS_LABEL(t->data)) space_lines(GTK_WIDGET(t->data));
    g_list_free(texts);
}

// A message dialog for a failure text laid out as in the Windows player (error_text.h): the plain sentence is the
// dialog's main text, the technical details (if any) are its secondary text under the heading "Details:".
// (REVIEW11): the innermost dialog of the player's windows now inside gtk_dialog_run (main thread only). An
// automated close (--auto-close) answers it first and closes in a later turn, so no nested run returns into a freed window.
inline GtkWidget*& tracked_modal_dialog() { static GtkWidget* current = nullptr; return current; }
inline int run_tracked_dialog(GtkWidget* dialog)
{
    GtkWidget* previous = tracked_modal_dialog();
    tracked_modal_dialog() = dialog;
    const int response = gtk_dialog_run(GTK_DIALOG(dialog));
    tracked_modal_dialog() = previous;
    return response;
}

inline GtkWidget* new_message_dialog(GtkWindow* parent, GtkMessageType type, const std::string& text)
{
    std::string plain, details;
    app::split_error_text(shown_text(text), plain, details);
    GtkWidget* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, type, GTK_BUTTONS_OK, "%s", plain.c_str());
    if (!details.empty())
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s\n%s", app::error_details_heading(), details.c_str());
    space_message(dialog);
    return dialog;
}

}   // namespace gtkui
}   // namespace midibn
