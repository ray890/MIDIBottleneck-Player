#include "gtk_util.h"

#include "midibn/app/ui_mappings.h"
#include "midibn/app/ui_words.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include <fontconfig/fontconfig.h>
#include <pango/pangofc-fontmap.h>
#include <pango/pangocairo.h>

namespace midibn {
namespace gtkui {

// The pixel font at 50 % (a default for the application, no setting; Windows: ui_common.cpp load_pixel_font).
// The two font files (made by v2/tools/make-pixel-font-ttf.py) are added to this program only (fontconfig "application
// font"): nothing is installed on the computer. Looked for in <program folder>/../fonts (the package), <program folder>/fonts,
// and the source tree (MIDIBN_PIXEL_FONT_DIR, set by CMake: builds run from their build folder). Not found: 50 % keeps the
// normal desktop font at 5.5 points.
namespace {
bool g_pixel_font_ready = false;

bool load_pixel_fonts()
{
    if (std::getenv("MIDIBN_NO_PIXEL_FONT")) return false;   // test aid: the "before" pictures at 50 %
    char buffer[4096];
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    std::string folder;
    if (length > 0) {
        folder.assign(buffer, static_cast<size_t>(length));
        const size_t slash = folder.find_last_of('/');
        folder = slash == std::string::npos ? std::string() : folder.substr(0, slash);
    }
    std::string candidates[3] = { folder + "/../fonts", folder + "/fonts", std::string() };
#ifdef MIDIBN_PIXEL_FONT_DIR
    candidates[2] = MIDIBN_PIXEL_FONT_DIR;
#endif
    for (const std::string& dir : candidates) {
        const std::string prop = dir + "/midibn-pixel.ttf", mono = dir + "/midibn-pixel-mono.ttf";
        if (dir.empty() || access(prop.c_str(), R_OK) != 0 || access(mono.c_str(), R_OK) != 0) continue;
        // pixel-exact drawing: no smoothing, no hinting for these two families (the shapes are whole pixels at 8 and 16 pixels)
        static const char kRules[] =
            "<?xml version=\"1.0\"?><fontconfig>"
            "<match target=\"font\"><test name=\"family\" compare=\"contains\"><string>MIDIBottleneck Pixel</string></test>"
            "<edit name=\"antialias\" mode=\"assign\"><bool>false</bool></edit>"
            "<edit name=\"hinting\" mode=\"assign\"><bool>false</bool></edit>"
            "<edit name=\"autohint\" mode=\"assign\"><bool>false</bool></edit></match></fontconfig>";
        FcConfigParseAndLoadFromMemory(FcConfigGetCurrent(), reinterpret_cast<const FcChar8*>(kRules), FcFalse);
        const bool ok = FcConfigAppFontAddFile(nullptr, reinterpret_cast<const FcChar8*>(prop.c_str()))
                     && FcConfigAppFontAddFile(nullptr, reinterpret_cast<const FcChar8*>(mono.c_str()));
        if (PangoFontMap* map = pango_cairo_font_map_get_default())
            if (PANGO_IS_FC_FONT_MAP(map)) pango_fc_font_map_config_changed(PANGO_FC_FONT_MAP(map));
        return ok;
    }
    return false;
}
}   // namespace

bool pixel_font_available() { return g_pixel_font_ready; }

namespace {
int g_dark = -1;   // -1: to be read from the theme

double luminance(unsigned rgb)
{
    double sum = 0;
    const double part[3] = { 0.2126, 0.7152, 0.0722 };
    for (int i = 0; i < 3; ++i) {
        const double v = ((rgb >> (16 - 8 * i)) & 0xFF) / 255.0;
        sum += part[i] * (v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
    }
    return sum;
}
}   // namespace

bool dark_theme()
{
    if (g_dark < 0) {
        GtkWidgetPath* path = gtk_widget_path_new();
        gtk_widget_path_append_type(path, GTK_TYPE_WINDOW);
        gtk_widget_path_iter_set_object_name(path, -1, "window");
        gtk_widget_path_iter_add_class(path, -1, GTK_STYLE_CLASS_BACKGROUND);
        GtkStyleContext* sc = gtk_style_context_new();
        gtk_style_context_set_path(sc, path);
        GdkRGBA c;
        gtk_style_context_get_color(sc, GTK_STATE_FLAG_NORMAL, &c);
        g_dark = c.red * 0.3 + c.green * 0.6 + c.blue * 0.1 > 0.5 ? 1 : 0;
        g_object_unref(sc);
        gtk_widget_path_unref(path);
    }
    return g_dark == 1;
}

std::string text_colour(unsigned rgb)
{
    if (dark_theme()) {
        if (rgb == 0x9C4400) rgb = 0xFFA040;
        else if (rgb == 0xC81E1E || rgb == 0xC00000) rgb = 0xFF9A92;   // a red that still looks red
        const unsigned from = rgb;
        for (int i = 1; i <= 20 && (luminance(rgb) + 0.05) / (luminance(0x484848) + 0.05) < 4.5; ++i) {
            rgb = 0;
            for (int s = 16; s >= 0; s -= 8) {
                const unsigned v = (from >> s) & 0xFF;
                rgb |= (v + (255 - v) * static_cast<unsigned>(i) / 20) << s;
            }
        }
    }
    char b[8];
    std::snprintf(b, sizeof(b), "#%06x", rgb & 0xFFFFFFu);
    return b;
}

GdkRectangle work_area_of(GtkWidget* near)
{
    GdkRectangle work = {};
    GdkDisplay* display = near ? gtk_widget_get_display(near) : gdk_display_get_default();
    GdkMonitor* monitor = near && gtk_widget_get_window(near) ? gdk_display_get_monitor_at_window(display, gtk_widget_get_window(near)) : nullptr;
    if (!monitor) monitor = gdk_display_get_primary_monitor(display);
    if (!monitor && gdk_display_get_n_monitors(display) > 0) monitor = gdk_display_get_monitor(display, 0);
    if (monitor) gdk_monitor_get_workarea(monitor, &work);
    return work;
}

namespace {
void space_texts_in(GtkWidget* w, gpointer)
{
    if (GTK_IS_LABEL(w)) space_lines(w);
    else if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), space_texts_in, nullptr);
}
}   // namespace

ScaleStyle& ScaleStyle::instance()
{
    static ScaleStyle style;
    return style;
}

ScaleStyle::ScaleStyle()
{
    g_pixel_font_ready = load_pixel_fonts();
    provider_ = gtk_css_provider_new();
    GdkScreen* screen = gdk_screen_get_default();
    if (screen) gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(provider_), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    set_percent(100);
    // LINPICS: the lines of a tooltip touched at 50 %. GTK makes the tooltip's window and its text by itself, so they are met when it is shown.
    g_type_class_ref(GTK_TYPE_WIDGET);
    g_signal_add_emission_hook(g_signal_lookup("show", GTK_TYPE_WIDGET), 0, [](GSignalInvocationHint*, guint, const GValue* values, gpointer) -> gboolean {
        GObject* shown = G_OBJECT(g_value_get_object(&values[0]));
        if (std::strcmp(G_OBJECT_TYPE_NAME(shown), "GtkTooltipWindow") == 0) space_texts_in(GTK_WIDGET(shown), nullptr);
        return TRUE;
    }, nullptr, nullptr);
    if (GtkSettings* settings = gtk_settings_get_default()) {   // another theme: its colours are read again
        auto changed = +[](GObject*, GParamSpec*, gpointer data) { g_dark = -1; ScaleStyle* s = static_cast<ScaleStyle*>(data); s->set_percent(s->percent()); };
        g_signal_connect_after(settings, "notify::gtk-theme-name", G_CALLBACK(changed), this);
        g_signal_connect_after(settings, "notify::gtk-application-prefer-dark-theme", G_CALLBACK(changed), this);
    }
}

namespace { const char kDesignWidth[] = "midibn-design-width", kDesignGap[] = "midibn-design-gap"; }

void set_design_width(GtkWidget* w, int design_w)
{
    g_object_set_data(G_OBJECT(w), kDesignWidth, GINT_TO_POINTER(design_w));
    int height = -1;
    gtk_widget_get_size_request(w, nullptr, &height);
    gtk_widget_set_size_request(w, ScaleStyle::instance().px(design_w), height);
}

void set_design_gap(GtkWidget* box, int design_gap)
{
    g_object_set_data(G_OBJECT(box), kDesignGap, GINT_TO_POINTER(design_gap));
    gtk_box_set_spacing(GTK_BOX(box), ScaleStyle::instance().px(design_gap));
}

void rescale_design_sizes(GtkWidget* root)
{
    if (const int w = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(root), kDesignWidth))) set_design_width(root, w);
    if (const int gap = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(root), kDesignGap))) set_design_gap(root, gap);
    if (GTK_IS_CELL_VIEW(root)) {   // a list's own words are measured once: measured again at the new letters (as the Analysis window does)
        const gboolean fit = gtk_cell_view_get_fit_model(GTK_CELL_VIEW(root));
        gtk_cell_view_set_fit_model(GTK_CELL_VIEW(root), !fit);
        gtk_cell_view_set_fit_model(GTK_CELL_VIEW(root), fit);
    }
    if (GTK_IS_CONTAINER(root)) gtk_container_forall(GTK_CONTAINER(root), [](GtkWidget* c, gpointer) { rescale_design_sizes(c); }, nullptr);
}

int ScaleStyle::px(int canonical) const { return app::scale_metric(canonical, percent_); }

void ScaleStyle::set_percent(int percent)
{
    percent_ = app::clamp_ui_scale_percent(percent);
    const app::UiFontChoice choice = app::ui_font_choice(10.0f, percent_);
    const bool pixel = percent_ == 50 && g_pixel_font_ready;
    char head[512];
    if (pixel)   // 8 pixels: the font's own size (one font pixel = one screen pixel)
        std::snprintf(head, sizeof(head), "* { font-family: \"MIDIBottleneck Pixel\"; font-size: 8px; }\nlabel { min-height: 10px; }\n.mono, .mono-bold { font-family: \"MIDIBottleneck Pixel Mono\"; font-weight: normal; }\n");
    else {
        // CSS wants a point; with a desktop language that writes 1,5 snprintf gave "10,00pt", the rule was dropped and the Application scale changed no text
        char points[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(points, sizeof(points), "%.2f", static_cast<double>(choice.points));
        std::snprintf(head, sizeof(head), "* { font-size: %spt; }\n.mono { font-family: monospace; }\n.mono-bold { font-family: monospace; font-weight: bold; }\n", points);
    }
    char css[3072];
    std::snprintf(css, sizeof(css),
        "%s"
        "button { padding: %dpx %dpx; min-height: 0; min-width: 0; }\n"
        "buttonbox { -GtkButtonBox-child-min-width: %d; -GtkButtonBox-child-min-height: %d; }\n"   // GTK's own 85 x 27; at 50 % a dialog's buttons stayed that tall, their words at the top
        "entry { padding: %dpx %dpx; min-height: 0; }\n"
        // LINREST: GTK's own 32 (34 with its edge) at 100 %; it stayed 34 pixels at every scale, beside boxes of 12 at 50 %
        "spinbutton:not(.vertical) { min-height: %dpx; }\n"
        "spinbutton:not(.vertical) button { padding: 0px %dpx; }\n"
        "combobox button.combo { padding: %dpx %dpx; }\n"
        "frame > label { font-weight: normal; }\n"
        "frame > border { padding: %dpx; }\n"
        "scale trough { min-height: %dpx; }\n"
        "progressbar trough, progressbar progress { min-height: %dpx; }\n"
        ".help-view { padding: %dpx; }\n"
        "entry.extreme-value, spinbutton.midibn-fm-extreme { color: %s; }\n",   // a typed value set to something extreme (extreme_values.h). GTK 3 draws a spin button's number with the colour of the spinbutton itself; "spinbutton entry" matched nothing, so the FM page's number stayed black
        head, px(3), px(10), px(85), px(27), px(2), px(4), px(32), px(10), px(2), px(4), px(3), px(5), px(8), px(10), text_colour(0x9C4400).c_str());
    gtk_css_provider_load_from_data(provider_, css, -1, nullptr);
}

// ------------------------------------------------------------------ list of common values

namespace {

struct CommonHook {
    std::function<CommonList()> list;
    std::function<void(const app::CommonEntry&)> pick;
    CommonList shown;   // the list the open menu was built from
};

const char* const kCommonKey = "midibn-common-values";

CommonHook* hook_of(GtkWidget* entry) { return static_cast<CommonHook*>(g_object_get_data(G_OBJECT(entry), kCommonKey)); }

struct ItemData {
    GtkWidget* entry;
    int index;   // -1 = Custom...
};

void on_item(GtkMenuItem*, gpointer data)
{
    ItemData* item = static_cast<ItemData*>(data);
    CommonHook* hook = hook_of(item->entry);
    if (!hook) return;
    if (item->index >= 0 && item->index < static_cast<int>(hook->shown.entries.size())) hook->pick(hook->shown.entries[static_cast<size_t>(item->index)]);
    gtk_widget_grab_focus(item->entry);   // both a pick and "Custom..." leave the caret in the box, its text selected, ready to type over
    gtk_editable_select_region(GTK_EDITABLE(item->entry), 0, -1);
}

gboolean destroy_menu_later(gpointer menu)
{
    gtk_widget_destroy(GTK_WIDGET(menu));
    return G_SOURCE_REMOVE;
}

void show_arrow(GtkWidget* entry, bool on);

void on_selection_done(GtkMenuShell* menu, gpointer entry_ptr)
{
    GtkWidget* entry = GTK_WIDGET(entry_ptr);
    g_object_set_data(G_OBJECT(entry), "midibn-menu-open", nullptr);
    if (!gtk_widget_has_focus(entry)) show_arrow(entry, false);
    g_idle_add(destroy_menu_later, menu);   // after the item's "activate" has run
}

// DD-562): while the box has the keyboard focus (typing mode) a drop-down arrow sits inside its right edge.
void show_arrow(GtkWidget* entry, bool on)
{
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(entry), GTK_ENTRY_ICON_SECONDARY, on ? "pan-down-symbolic" : nullptr);
    if (on) {
        gtk_entry_set_icon_activatable(GTK_ENTRY(entry), GTK_ENTRY_ICON_SECONDARY, TRUE);
        gtk_entry_set_icon_tooltip_text(GTK_ENTRY(entry), GTK_ENTRY_ICON_SECONDARY, "Show the list of common values");
    }
}

void open_menu(GtkWidget* entry)
{
    GtkWidget* menu = build_common_menu(entry);
    if (!menu) return;
    g_object_set_data(G_OBJECT(entry), "midibn-menu-open", GINT_TO_POINTER(1));
    g_signal_connect(menu, "selection-done", G_CALLBACK(on_selection_done), entry);
    gtk_menu_popup_at_widget(GTK_MENU(menu), entry, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, nullptr);
}

gboolean on_button_press(GtkWidget* entry, GdkEventButton* ev, gpointer)
{
    if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) { open_menu(entry); return TRUE; }
    return FALSE;
}

gboolean on_key_press(GtkWidget* entry, GdkEventKey* ev, gpointer)
{
    if (ev->keyval == GDK_KEY_F4 || (plain_key(ev->keyval) == GDK_KEY_Down && (ev->state & GDK_MOD1_MASK))) { open_menu(entry); return TRUE; }   // as on a drop-down
    return FALSE;
}

}   // namespace

void attach_common_values(GtkWidget* entry, std::function<CommonList()> list, std::function<void(const app::CommonEntry&)> pick)
{
    CommonHook* hook = new CommonHook();
    hook->list = std::move(list);
    hook->pick = std::move(pick);
    g_object_set_data_full(G_OBJECT(entry), kCommonKey, hook, [](gpointer p) { delete static_cast<CommonHook*>(p); });
    g_signal_connect(entry, "button-press-event", G_CALLBACK(on_button_press), nullptr);
    g_signal_connect(entry, "key-press-event", G_CALLBACK(on_key_press), nullptr);
    g_signal_connect(entry, "focus-in-event", G_CALLBACK(+[](GtkWidget* e, GdkEvent*, gpointer) -> gboolean { show_arrow(e, true); return FALSE; }), nullptr);
    g_signal_connect(entry, "focus-out-event", G_CALLBACK(+[](GtkWidget* e, GdkEvent*, gpointer) -> gboolean {
        if (!g_object_get_data(G_OBJECT(e), "midibn-menu-open")) show_arrow(e, false);   // the open list keeps the arrow until it closes
        return FALSE;
    }), nullptr);
    g_signal_connect(entry, "icon-press", G_CALLBACK(+[](GtkWidget* e, GtkEntryIconPosition pos, GdkEvent*, gpointer) {
        if (pos == GTK_ENTRY_ICON_SECONDARY) open_menu(e);
    }), nullptr);
    if (gtk_widget_has_focus(entry)) show_arrow(entry, true);
}

GtkWidget* build_common_menu(GtkWidget* entry)
{
    CommonHook* hook = hook_of(entry);
    if (!hook || !hook->list || !gtk_widget_get_sensitive(entry)) return nullptr;
    hook->shown = hook->list();
    if (hook->shown.entries.empty()) return nullptr;
    GtkWidget* menu = gtk_menu_new();
    for (size_t i = 0; i < hook->shown.entries.size(); ++i) {
        GtkWidget* item = gtk_check_menu_item_new_with_label(hook->shown.entries[i].label.c_str());
        gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(item), TRUE);
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), static_cast<int>(i) == hook->shown.selected);
        g_signal_connect_data(item, "activate", G_CALLBACK(on_item), new ItemData{ entry, static_cast<int>(i) }, [](gpointer d, GClosure*) { delete static_cast<ItemData*>(d); }, G_CONNECT_AFTER);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget* custom = gtk_menu_item_new_with_label("Custom...");
    g_signal_connect_data(custom, "activate", G_CALLBACK(on_item), new ItemData{ entry, -1 }, [](gpointer d, GClosure*) { delete static_cast<ItemData*>(d); }, G_CONNECT_AFTER);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), custom);
    gtk_widget_show_all(menu);
    return menu;
}

// ---------------------------------------------------------------- closed drop-down boxes without "(default)"
namespace {

// The closed button and the open list share the combo's cells; the cell data function tells them apart by whether the button's own
// cell view is drawing (set just before its draw handler, cleared just after; drawing is on the main thread and does not nest).
int g_closed_box_drawing = 0;

GtkWidget* find_cell_view(GtkWidget* w)
{
    if (GTK_IS_CELL_VIEW(w)) return w;
    if (!GTK_IS_CONTAINER(w)) return nullptr;
    GtkWidget* found = nullptr;
    struct Find { GtkWidget** out; };
    Find f{ &found };
    gtk_container_forall(GTK_CONTAINER(w), [](GtkWidget* c, gpointer data) {
        Find* fd = static_cast<Find*>(data);
        if (!*fd->out) *fd->out = find_cell_view(c);
    }, &f);
    return found;
}

}   // namespace

void hide_default_mark_when_closed(GtkWidget* combo)
{
    if (!GTK_IS_COMBO_BOX(combo)) return;
    GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(combo));
    GtkCellRenderer* text = cells && GTK_IS_CELL_RENDERER_TEXT(cells->data) ? GTK_CELL_RENDERER(cells->data) : nullptr;
    g_list_free(cells);
    GtkWidget* view = gtk_bin_get_child(GTK_BIN(combo));
    if (!view || !GTK_IS_CELL_VIEW(view)) view = find_cell_view(combo);
    if (!text || !view) return;
    gtk_cell_layout_set_cell_data_func(GTK_CELL_LAYOUT(combo), text, [](GtkCellLayout*, GtkCellRenderer* cell, GtkTreeModel*, GtkTreeIter*, gpointer) {
        if (!g_closed_box_drawing) return;
        gchar* t = nullptr;
        g_object_get(cell, "text", &t, nullptr);
        if (t) {
            const std::string shown = app::ui_without_default_mark(t);
            if (shown != t) g_object_set(cell, "text", shown.c_str(), nullptr);
            g_free(t);
        }
    }, nullptr, nullptr);
    g_signal_connect(view, "draw", G_CALLBACK(+[](GtkWidget*, cairo_t*, gpointer) -> gboolean { ++g_closed_box_drawing; return FALSE; }), nullptr);
    g_signal_connect_after(view, "draw", G_CALLBACK(+[](GtkWidget*, cairo_t*, gpointer) -> gboolean {
        if (g_closed_box_drawing > 0) --g_closed_box_drawing;
        return FALSE;
    }), nullptr);
}

int type_ahead_target(const std::vector<std::string>& items, const std::vector<bool>& enabled, int active, gunichar letter)
{
    const int n = static_cast<int>(items.size());
    const gunichar want = g_unichar_tolower(letter);
    for (int step = 1; step <= n; ++step) {
        const int i = ((active < 0 ? -1 : active) + step) % n;
        if (!enabled[static_cast<size_t>(i)] || items[static_cast<size_t>(i)].empty()) continue;
        if (g_unichar_tolower(g_utf8_get_char(items[static_cast<size_t>(i)].c_str())) == want) return i;
    }
    return -1;
}

void attach_type_ahead(GtkWidget* combo)
{
    if (!GTK_IS_COMBO_BOX(combo)) return;
    g_signal_connect(combo, "key-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventKey* e, gpointer) -> gboolean {
        if ((e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) != 0) return FALSE;
        const gunichar letter = gdk_keyval_to_unicode(e->keyval);
        if (letter == 0 || !g_unichar_isgraph(letter) || !gtk_widget_is_sensitive(w)) return FALSE;
        GtkComboBox* box = GTK_COMBO_BOX(w);
        GtkTreeModel* model = gtk_combo_box_get_model(box);
        if (!model || gtk_tree_model_get_column_type(model, 0) != G_TYPE_STRING) return FALSE;
        const bool has_enabled_column = gtk_tree_model_get_n_columns(model) > 1 && gtk_tree_model_get_column_type(model, 1) == G_TYPE_BOOLEAN;
        std::vector<std::string> items;
        std::vector<bool> enabled;
        GtkTreeIter it;
        for (gboolean ok = gtk_tree_model_get_iter_first(model, &it); ok; ok = gtk_tree_model_iter_next(model, &it)) {
            gchar* t = nullptr;
            gboolean sens = TRUE;
            if (has_enabled_column) gtk_tree_model_get(model, &it, 0, &t, 1, &sens, -1);
            else gtk_tree_model_get(model, &it, 0, &t, -1);
            items.push_back(t ? t : "");
            enabled.push_back(sens != FALSE);
            g_free(t);
        }
        if (items.empty()) return FALSE;
        const int target = type_ahead_target(items, enabled, gtk_combo_box_get_active(box), letter);
        if (target >= 0) gtk_combo_box_set_active(box, target);
        return TRUE;
    }), nullptr);
}

}   // namespace gtkui
}   // namespace midibn
