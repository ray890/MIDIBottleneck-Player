// the GTK number box's list of common values (frontends/gtk/gtk_util.cpp), checked on a real GtkEntry under Xvfb:
// the menu has one item per listed value with the default marked, then a separator and "Custom...", choosing an item puts the value
// into the box through its own "changed" signal (as typing it does), "Custom..." changes nothing, a greyed box shows no menu.
// Exit code 0 when every check passes (also 0, "skipped", when there is no display).
#include "gtk_util.h"

#include <cstdio>
#include <string>

using namespace midibn;

namespace {

int g_checks = 0, g_failures = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

void changed(GtkEditable*, gpointer count) { ++*static_cast<int*>(count); }

std::string item_label(GtkWidget* item) { return gtk_menu_item_get_label(GTK_MENU_ITEM(item)); }

}   // namespace

int main(int argc, char** argv)
{
    if (!gtk_init_check(&argc, &argv)) { std::printf("gtk common values: skipped (no display)\n"); return 0; }

    GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget* entry = gtk_entry_new();
    gtk_container_add(GTK_CONTAINER(window), entry);
    gtk_entry_set_text(GTK_ENTRY(entry), "4096");
    int changes = 0, picks = 0;
    g_signal_connect(entry, "changed", G_CALLBACK(changed), &changes);
    changes = 0;

    {   // typing a letter in a closed drop-down selects the next item starting with it
        const std::vector<std::string> items = { "None", "Built-in synth", "Bravo", "Alpha", "greyed" };
        const std::vector<bool> on = { true, true, true, true, false };
        check(gtkui::type_ahead_target(items, on, 0, 'b') == 1, "type-ahead: b from the first item goes to Built-in synth");
        check(gtkui::type_ahead_target(items, on, 1, 'B') == 2, "type-ahead: the same letter again goes to the next one");
        check(gtkui::type_ahead_target(items, on, 2, 'b') == 1, "type-ahead: wraps around");
        check(gtkui::type_ahead_target(items, on, 0, 'g') == -1, "type-ahead: a greyed item is skipped");
        check(gtkui::type_ahead_target(items, on, 0, 'z') == -1, "type-ahead: no match changes nothing");
        check(gtkui::type_ahead_target(items, on, -1, 'n') == 0, "type-ahead: nothing chosen yet starts from the top");
    }
    check(gtkui::build_common_menu(entry) == nullptr, "a box with no list shows no menu");
    gtkui::attach_common_values(entry, [] {
        gtkui::CommonList l;
        l.entries = app::common_values(app::CommonBox::EventBufferSize, 1, 1000000, 4096, 4096);
        l.selected = app::common_index_of(l.entries, 4096);
        return l;
    }, [&](const app::CommonEntry& e) {
        ++picks;
        gtk_entry_set_text(GTK_ENTRY(entry), app::common_value_box_text(app::CommonBox::EventBufferSize, e.value).c_str());
    });

    GtkWidget* menu = gtkui::build_common_menu(entry);
    check(menu != nullptr, "the box shows a menu");
    if (menu) {
        GList* items = gtk_container_get_children(GTK_CONTAINER(menu));
        const guint n = g_list_length(items);
        check(n == 8, "six sizes, a separator and Custom...: " + std::to_string(n));   // 512 1,024 4,096 16,384 65,536 262,144
        GtkWidget* big = static_cast<GtkWidget*>(g_list_nth_data(items, 5));
        GtkWidget* usual = static_cast<GtkWidget*>(g_list_nth_data(items, 2));
        GtkWidget* custom = static_cast<GtkWidget*>(g_list_nth_data(items, 7));
        check(big && item_label(big) == "262,144", "the sixth entry is 262,144");
        check(usual && item_label(usual) == "4,096 (default)" && gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(usual)), "the default is marked and checked as the one in use");
        check(custom && item_label(custom) == "Custom...", "Custom... is last");
        if (big && custom) {
            gtk_menu_item_activate(GTK_MENU_ITEM(big));
            check(picks == 1 && std::string(gtk_entry_get_text(GTK_ENTRY(entry))) == "262144", "choosing an entry fills the box");
            check(changes >= 1, "the box's own changed signal ran, as for typed text");
            gtk_menu_item_activate(GTK_MENU_ITEM(custom));
            check(picks == 1 && std::string(gtk_entry_get_text(GTK_ENTRY(entry))) == "262144", "Custom... changes nothing");
        }
        g_list_free(items);
        gtk_widget_destroy(menu);
    }
    gtk_widget_set_sensitive(entry, FALSE);
    check(gtkui::build_common_menu(entry) == nullptr, "a greyed box shows no menu");

    // a drop-down's closed button draws the chosen line without " (default)"; the open list's cells keep it
    {
        GtkWidget* win2 = gtk_offscreen_window_new();
        GtkWidget* combo = gtk_combo_box_text_new();
        gtkui::hide_default_mark_when_closed(combo);
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "1 s");
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "2 s (default)");
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 1);
        gtk_container_add(GTK_CONTAINER(win2), combo);
        gtk_widget_show_all(win2);
        while (gtk_events_pending()) gtk_main_iteration();
        GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(combo));
        GObject* cell = cells ? G_OBJECT(cells->data) : nullptr;
        g_list_free(cells);
        GtkWidget* view = gtk_bin_get_child(GTK_BIN(combo));
        auto cell_text = [cell] {
            gchar* t = nullptr;
            if (cell) g_object_get(cell, "text", &t, nullptr);
            std::string s = t ? t : "";
            g_free(t);
            return s;
        };
        check(view && GTK_IS_CELL_VIEW(view), "the closed button's cell view is found");
        if (view && GTK_IS_CELL_VIEW(view)) {
            cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 300, 60);
            cairo_t* cr = cairo_create(surface);
            gtk_widget_draw(view, cr);
            check(cell_text() == "2 s", "the closed box shows \"2 s\": " + cell_text());
            cairo_destroy(cr);
            cairo_surface_destroy(surface);
            GtkTreeIter it;
            GtkCellArea* area = gtk_cell_layout_get_area(GTK_CELL_LAYOUT(combo));
            if (area && gtk_combo_box_get_active_iter(GTK_COMBO_BOX(combo), &it)) {
                gtk_cell_area_apply_attributes(area, gtk_combo_box_get_model(GTK_COMBO_BOX(combo)), &it, FALSE, FALSE);
                check(cell_text() == "2 s (default)", "the open list's line keeps the mark: " + cell_text());
            }
        }
        gchar* active = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));
        check(active && std::string(active) == "2 s (default)", "the chosen line itself is unchanged");
        g_free(active);
        gtk_widget_destroy(win2);
    }

    gtk_widget_destroy(window);
    std::printf("gtk common values: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
