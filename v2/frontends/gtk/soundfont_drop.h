// project decision of 12-23): what a Linux synth window does with dropped files; the same choice as on Windows (win32/soundfont_drop.h).
// Used by the player's synth page and by the Linux MIDIBottleneck Synth: only GTK in here.
#pragma once
#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {

struct Drop {
    std::vector<std::string> files;   // names as the file box gives them (bytes, not always UTF-8)
    std::string uri_list;             // the addresses as they came, one per line (MainWindow::open_dropped takes them)
};

inline Drop dropped_files(GtkSelectionData* data)
{
    Drop drop;
    gchar** uris = gtk_selection_data_get_uris(data);
    for (int i = 0; uris && uris[i]; ++i) {
        drop.uri_list += std::string(uris[i]) + "\n";
        GFile* file = g_file_new_for_uri(uris[i]);
        if (char* path = g_file_get_path(file)) { if (*path) drop.files.push_back(path); g_free(path); }
        g_object_unref(file);
    }
    g_strfreev(uris);
    return drop;
}

// Whether the file's ending is one of `types` (small letters, a space before and after each: " dls sf2 sfz ").
inline bool file_type_in(const std::string& path, const std::string& types)
{
    const size_t dot = path.find_last_of("./");
    if (dot == std::string::npos || path[dot] != '.' || dot + 1 >= path.size()) return false;
    std::string end = " ";
    for (size_t i = dot + 1; i < path.size(); ++i) end += g_ascii_tolower(path[i]);
    return end.find(' ', 1) == std::string::npos && types.find(end + " ") != std::string::npos;
}

// Which of the dropped files a synth window opens: the first of its own `types`; else the first soundfont of any type (the synth says why
// it cannot open it); else, with nothing the main window plays among them, the first file (the same message as when it is chosen with the
// button). kDropToPlayer: a MIDI file and no soundfont, for the main window (only when there is one). -1: no file was dropped.
const int kDropToPlayer = -2;
inline int soundfont_of_drop(const std::vector<std::string>& files, const std::string& types, bool player)
{
    for (size_t i = 0; i < files.size(); ++i) if (file_type_in(files[i], types)) return static_cast<int>(i);
    for (size_t i = 0; i < files.size(); ++i) if (file_type_in(files[i], " sf2 sf3 sfz dls sf2pack sfpack ")) return static_cast<int>(i);
    if (player) for (const std::string& f : files) if (file_type_in(f, " mid midi kar rmi zip ")) return kDropToPlayer;   // as drop_text.h
    return files.empty() ? -1 : 0;
}

// A file box or a question is open: the windows under it take no input, so no drop either.
inline bool question_open()
{
    bool open = false;
    GList* windows = gtk_window_list_toplevels();
    for (GList* l = windows; l; l = l->next)
        if (GTK_IS_DIALOG(l->data) && gtk_widget_get_visible(GTK_WIDGET(l->data)) && gtk_window_get_modal(GTK_WINDOW(l->data))) open = true;
    g_list_free(windows);
    return open;
}

// GTK's boxes for typing take text themselves and refuse everything else, so a file over one of them would never reach the window: they pass
// files on to `window`, which takes them (gtk_drag_dest_set). Call it when the window has all its controls.
inline void pass_on_from_typing_boxes(GtkWidget* window)
{
    struct Boxes {
        static gboolean over(GtkWidget*, GdkDragContext* context, gint, gint, guint time, gpointer w)
        {
            if (gtk_drag_dest_find_target(GTK_WIDGET(w), context, nullptr) == GDK_NONE) return FALSE;
            gdk_drag_status(context, GDK_ACTION_COPY, time);
            return TRUE;
        }
        static gboolean let_go(GtkWidget*, GdkDragContext* context, gint, gint, guint time, gpointer w)
        {
            const GdkAtom target = gtk_drag_dest_find_target(GTK_WIDGET(w), context, nullptr);
            if (target == GDK_NONE) return FALSE;
            gtk_drag_get_data(GTK_WIDGET(w), context, target, time);
            return TRUE;
        }
        static void look(GtkWidget* w, gpointer window)
        {
            if (GTK_IS_ENTRY(w) || GTK_IS_TEXT_VIEW(w)) {
                g_signal_connect(w, "drag-motion", G_CALLBACK(over), window);
                g_signal_connect(w, "drag-drop", G_CALLBACK(let_go), window);
            }
            if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), look, window);
        }
    };
    Boxes::look(window, window);
}

// Files may be dropped anywhere on `window`. Call it when the window has all its controls.
inline void take_dropped_files(GtkWidget* window, std::function<void(const Drop&)> action)
{
    static const GtkTargetEntry targets[] = { { const_cast<char*>("text/uri-list"), 0, 0 } };
    gtk_drag_dest_set(window, GTK_DEST_DEFAULT_ALL, targets, 1, GDK_ACTION_COPY);
    typedef std::function<void(const Drop&)> Action;
    g_signal_connect_data(window, "drag-data-received", G_CALLBACK(+[](GtkWidget*, GdkDragContext*, gint, gint, GtkSelectionData* data,
        guint, guint, gpointer f) {   // (GTK_DEST_DEFAULT_ALL ends the drag itself)
        const Drop drop = dropped_files(data);
        if (!question_open()) (*static_cast<Action*>(f))(drop);
    }), new Action(std::move(action)), +[](gpointer f, GClosure*) { delete static_cast<Action*>(f); }, static_cast<GConnectFlags>(0));
    pass_on_from_typing_boxes(window);
}

}   // namespace gtkui
}   // namespace midibn
