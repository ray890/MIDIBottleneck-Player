// The Channels window's preset dialogs, as on Windows (win32/channels_window.cpp): naming a preset, and Manage presets
// (rename, delete, import, export). What a preset holds and its text form are shared (app/channel_presets.h).
#pragma once

#include "gtk_util.h"

#include "midibn/app/channel_presets.h"

#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {
namespace presets {

inline void tell(GtkWidget* parent, const char* title, const std::string& text, GtkMessageType type = GTK_MESSAGE_INFO)
{
    GtkWidget* box = new_message_dialog(GTK_WINDOW(parent), type, text);
    gtk_window_set_title(GTK_WINDOW(box), title);
    run_tracked_dialog(box);
    gtk_widget_destroy(box);
}

// Cancel is what Enter presses: the other button replaces or deletes something for good.
inline bool ask(GtkWidget* parent, const char* title, const std::string& text, const char* yes)
{
    GtkWidget* box = gtk_message_dialog_new(GTK_WINDOW(parent), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", text.c_str());
    space_message(box);
    gtk_window_set_title(GTK_WINDOW(box), title);
    gtk_dialog_add_buttons(GTK_DIALOG(box), "_Cancel", GTK_RESPONSE_CANCEL, yes, GTK_RESPONSE_YES, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(box), GTK_RESPONSE_CANCEL);
    const bool sure = run_tracked_dialog(box) == GTK_RESPONSE_YES;
    gtk_widget_destroy(box);
    return sure;
}

// Asks for a name; `name` holds the one shown first and comes back cleaned. False: cancelled.
inline bool ask_name(GtkWidget* parent, const char* title, const char* prompt, const char* button, std::string& name)
{
    GtkWidget* dialog = gtk_dialog_new_with_buttons(title, GTK_WINDOW(parent), GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, button, GTK_RESPONSE_OK, nullptr);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), 10);   // around the buttons too: they end where the name's box ends
    gtk_widget_set_margin_bottom(box, 8);
    GtkWidget* label = gtk_label_new_with_mnemonic(prompt);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(entry), static_cast<gint>(app::kMaximumPresetNameLength));
    gtk_entry_set_width_chars(GTK_ENTRY(entry), 40);
    gtk_entry_set_text(GTK_ENTRY(entry), shown_text(name).c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), entry);
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), box);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    auto follow = [dialog, entry] {   // an empty name cannot be saved
        gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_OK, !app::clean_preset_name(gtk_entry_get_text(GTK_ENTRY(entry))).empty());
    };
    connect(entry, "changed", follow);
    follow();
    gtk_widget_show_all(box);
    gtk_widget_grab_focus(entry);
    const bool accepted = run_tracked_dialog(dialog) == GTK_RESPONSE_OK;
    if (accepted) name = app::clean_preset_name(gtk_entry_get_text(GTK_ENTRY(entry)));
    gtk_widget_destroy(dialog);
    return accepted && !name.empty();
}

inline bool pick_file(GtkWidget* parent, bool save, std::string& path)
{
    GtkWidget* dialog = gtk_file_chooser_dialog_new(save ? "Export presets" : "Import presets", GTK_WINDOW(parent),
        save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, save ? "_Save" : "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    if (save) {
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "channel-presets.txt");
    }
    const char* const kinds[2][2] = { { "Text files (*.txt)", "*.txt" }, { "All files (*)", "*" } };
    for (const auto& kind : kinds) {
        GtkFileFilter* filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, kind[0]);
        gtk_file_filter_add_pattern(filter, kind[1]);
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
    }
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    bool chosen = false;
    if (run_tracked_dialog(dialog) == GTK_RESPONSE_ACCEPT) {
        if (gchar* name = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog))) {
            path = name;
            chosen = true;
            g_free(name);
        }
    }
    gtk_widget_destroy(dialog);
    return chosen;
}

inline bool is_builtin_name(const std::string& name)
{
    for (const app::ChannelPreset& p : app::builtin_channel_presets()) if (p.name == name) return true;
    return false;
}

inline bool export_to(const std::string& path, const std::vector<app::ChannelPreset>& list)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << app::export_channel_presets(list);
    out.close();
    return static_cast<bool>(out);
}

// Reads the file into `list`: a preset of the same name is replaced. `told` says what happened; true when the list changed.
inline bool import_from(const std::string& path, std::vector<app::ChannelPreset>& list, std::string& told, bool& opened)
{
    std::ifstream in(path, std::ios::binary);
    opened = static_cast<bool>(in) && !g_file_test(path.c_str(), G_FILE_TEST_IS_DIR);
    if (!opened) { told = "The file could not be opened."; return false; }
    std::string text;
    char buffer[4096];
    while (text.size() < (1u << 20) && (in.read(buffer, sizeof buffer), in.gcount() > 0)) text.append(buffer, static_cast<size_t>(in.gcount()));
    int bad = 0, added = 0, replaced = 0, left_out = 0;
    for (const app::ChannelPreset& got : app::import_channel_presets(text, bad)) {
        bool found = false;
        for (app::ChannelPreset& own : list) if (own.name == got.name) { own = got; found = true; ++replaced; break; }
        if (found) continue;
        if (list.size() < app::kMaximumChannelPresets) { list.push_back(got); ++added; }
        else ++left_out;
    }
    told = std::to_string(added) + (added == 1 ? " preset added, " : " presets added, ") + std::to_string(replaced) + " with the same name replaced";
    if (left_out > 0) told += "; " + std::to_string(left_out) + " did not fit (the list is full)";
    if (bad > 0) told += "; " + std::to_string(bad) + (bad == 1 ? " line could not be read" : " lines could not be read");
    told += ".";
    return added + replaced > 0;
}

// Manage presets: `list` is edited in place, `changed` runs after every change (the caller saves).
class ManageDialog {
public:
    ManageDialog(GtkWidget* parent, std::vector<app::ChannelPreset>& list, std::function<void()> changed) : list_(list), changed_(std::move(changed))
    {
        const ScaleStyle& scale = ScaleStyle::instance();
        dialog_ = gtk_dialog_new_with_buttons("Manage presets", GTK_WINDOW(parent), GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
        gtk_window_set_default_size(GTK_WINDOW(dialog_), std::max(340, scale.px(500)), scale.px(280));   // LINPICS: at 50 % a name of usual length was cut
        gtk_container_set_border_width(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog_))), 10);
        gtk_box_set_spacing(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog_))), 8);
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_IN);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
        rows_ = gtk_list_box_new();
        gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(rows_), FALSE);
        atk_object_set_name(gtk_widget_get_accessible(rows_), "Saved presets");
        GtkWidget* none = gtk_label_new("There are no saved presets yet. To make one, choose \"Save current as\xE2\x80\xA6\" in the Presets menu, or import a file.");
        wrap_text(none, 30);
        gtk_widget_set_margin_start(none, 8);
        gtk_widget_set_margin_end(none, 8);
        gtk_widget_show(none);
        gtk_list_box_set_placeholder(GTK_LIST_BOX(rows_), none);
        gtk_container_add(GTK_CONTAINER(scroll), rows_);
        gtk_box_pack_start(GTK_BOX(row), scroll, TRUE, TRUE, 0);
        GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        rename_ = button(buttons, "_Rename\xE2\x80\xA6", 0, [this] { rename(); });
        delete_ = button(buttons, "_Delete\xE2\x80\xA6", 0, [this] { remove(); });
        button(buttons, "_Import\xE2\x80\xA6", 10, [this] { import(); });
        export_ = button(buttons, "_Export\xE2\x80\xA6", 0, [this] { export_all(); });
        gtk_box_pack_start(GTK_BOX(row), buttons, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog_))), row, TRUE, TRUE, 0);
        connect_arg(rows_, "row-selected", [this] { follow(); });
        connect_arg(rows_, "row-activated", [this] { rename(); });
        gtk_dialog_set_default_response(GTK_DIALOG(dialog_), GTK_RESPONSE_CLOSE);
        gtk_widget_show_all(row);
        fill(0);
    }

    void run()
    {
        run_tracked_dialog(dialog_);
        gtk_widget_destroy(dialog_);
    }

private:
    GtkWidget* button(GtkWidget* box, const char* text, int above, std::function<void()> act)
    {
        GtkWidget* b = gtk_button_new_with_mnemonic(text);
        gtk_widget_set_margin_top(b, above);
        gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
        connect(b, "clicked", std::move(act));
        return b;
    }
    int selected() const
    {
        GtkListBoxRow* r = gtk_list_box_get_selected_row(GTK_LIST_BOX(rows_));
        const int i = r ? gtk_list_box_row_get_index(r) : -1;
        return i < static_cast<int>(list_.size()) ? i : -1;
    }
    void follow()
    {
        gtk_widget_set_sensitive(rename_, selected() >= 0);
        gtk_widget_set_sensitive(delete_, selected() >= 0);
        gtk_widget_set_sensitive(export_, !list_.empty());
    }
    void fill(int select)
    {
        GList* old = gtk_container_get_children(GTK_CONTAINER(rows_));
        for (GList* i = old; i; i = i->next) gtk_widget_destroy(GTK_WIDGET(i->data));
        g_list_free(old);
        for (const app::ChannelPreset& p : list_) {
            GtkWidget* label = make_label(shown_text(p.name).c_str());
            gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
            gtk_widget_set_margin_start(label, 6);
            gtk_widget_set_margin_top(label, 2);
            gtk_widget_set_margin_bottom(label, 2);
            gtk_list_box_insert(GTK_LIST_BOX(rows_), label, -1);
        }
        gtk_widget_show_all(rows_);
        if (GtkListBoxRow* r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(rows_), std::min(select, static_cast<int>(list_.size()) - 1))) gtk_list_box_select_row(GTK_LIST_BOX(rows_), r);
        follow();
    }
    void rename()
    {
        const int at = selected();
        if (at < 0) return;
        std::string name = list_[static_cast<size_t>(at)].name;
        if (!ask_name(dialog_, "Rename preset", "_New name:", "_Rename", name)) return;
        bool clash = is_builtin_name(name);
        for (size_t i = 0; i < list_.size(); ++i) if (static_cast<int>(i) != at && list_[i].name == name) clash = true;
        if (clash) { tell(dialog_, "Rename preset", "Another preset already has that name. Choose a different one."); return; }
        list_[static_cast<size_t>(at)].name = name;
        fill(at);
        changed_();
    }
    void remove()
    {
        const int at = selected();
        if (at < 0) return;
        if (!ask(dialog_, "Delete preset", "Delete the preset \"" + shown_text(list_[static_cast<size_t>(at)].name) + "\"? This cannot be undone.", "_Delete")) return;
        list_.erase(list_.begin() + at);
        fill(at);
        changed_();
    }
    void import()
    {
        std::string path, told;
        bool opened = false;
        if (!pick_file(dialog_, false, path)) return;
        const bool any = import_from(path, list_, told, opened);
        if (any) { fill(std::max(0, selected())); changed_(); }
        tell(dialog_, "Import presets", told, opened ? GTK_MESSAGE_INFO : GTK_MESSAGE_WARNING);
    }
    void export_all()
    {
        std::string path;
        if (pick_file(dialog_, true, path) && !export_to(path, list_)) tell(dialog_, "Export presets", "The file could not be written.", GTK_MESSAGE_WARNING);
    }

    std::vector<app::ChannelPreset>& list_;
    std::function<void()> changed_;
    GtkWidget *dialog_ = nullptr, *rows_ = nullptr, *rename_ = nullptr, *delete_ = nullptr, *export_ = nullptr;
};

}   // namespace presets
}   // namespace gtkui
}   // namespace midibn
