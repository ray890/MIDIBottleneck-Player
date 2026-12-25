// The Track routing window in GTK 3 (the redesign of project decision "Track routing redesign", 11-20;
// internal design notes section 3): a modal, resizable dialog that edits a session-only route
// and hands the result to the controller. Top to bottom: the intro line, the two questions side by side ("How many channels
// can your output use?" left, "When parts don't fit, what may change?" right), the coloured result banner with its fix
// buttons, the filter buttons and the parts list (with an in-row "Plays on" choice), "Full plan details" folded, and the
// bottom bar (the tick box naming what is accepted, or the note, above Apply, Cancel and "Turn routing off").
// All decisions live in app::RoutingDialogModel and every text comes from the shared app::routing_plain_view layer; this
// file is widgets, layout and the planner's worker thread (one job at a time; a result for an older generation is
// discarded by the model).
#include "companion.h"

#include "midibn/app/help_text.h"
#include "midibn/app/routing_dialog_model.h"
#include "midibn/app/routing_plain_view.h"
#include "midibn/app/ui_mappings.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {

namespace {

std::string utf8(const std::u16string& text)
{
    gchar* s = g_utf16_to_utf8(reinterpret_cast<const guint16*>(text.data()), static_cast<glong>(text.size()), nullptr, nullptr, nullptr);
    std::string out = s ? s : "";
    g_free(s);
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return out;
}

std::string utf8(const char16_t* text) { return utf8(std::u16string(text ? text : u"")); }

// The planner thread's hand-off to the window.
struct Mailbox {
    std::mutex mutex;
    bool has = false;
    bool closed = false;
    uint64_t generation = 0;
    std::shared_ptr<const routing::CompiledTrackRoute> route;
    bool failed = false;
    std::string message;
};

// Parts list store columns.
enum Column { ColPart, ColInstrument, ColNotes, ColPlaysOn, ColWhat, ColTint, ColInstrumentTip, ColNotesTip, ColWhatTip, ColRow, ColCount };

struct Dialog {
    CompanionHost* host = nullptr;
    std::shared_ptr<const Song> song;
    std::unique_ptr<app::RoutingDialogModel> model;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    bool running = false;
    bool syncing = false;
    gint64 pending_since = 0;   // monotonic time the current plan became pending (0 = not pending)
    guint timer = 0, capacity_timer = 0;

    std::vector<app::RoutingPartRow> rows;   // built once per plan
    app::RoutingFilter filter = app::RoutingFilter::All;
    std::string banner_key;                  // state + headline + text last shown (fix buttons are rebuilt only when it changes)

    GtkWidget* window = nullptr;
    GtkWidget *intro = nullptr, *capacity = nullptr, *keep_drums = nullptr, *summary = nullptr, *more = nullptr, *usable[16] = {};
    GtkWidget* fit[3] = {};
    GtkWidget *banner = nullptr, *banner_headline = nullptr, *banner_text = nullptr, *banner_bar = nullptr, *banner_fixes = nullptr;
    GtkWidget* filters[4] = {};
    GtkTreeViewColumn* plays_on_column = nullptr;
    GtkWidget *tree = nullptr, *details = nullptr, *preview = nullptr;
    GtkWidget *confirm = nullptr, *note = nullptr, *apply = nullptr, *original = nullptr;
    GtkListStore* store = nullptr;
};

const char* row_color(routing::RouteRowStyle style)
{
    switch (style) {
    case routing::RouteRowStyle::Unresolved: return "#FFE4E1";   // MistyRose
    case routing::RouteRowStyle::Omitted: return "#F08080";      // LightCoral
    case routing::RouteRowStyle::Warning: return "#FFFACD";      // LemonChiffon
    default: return nullptr;
    }
}

const char* banner_class(app::RoutingBannerState state)
{
    switch (state) {
    case app::RoutingBannerState::FitsExact: return "mb-route-green";
    case app::RoutingBannerState::FitsChanged: return "mb-route-yellow";
    case app::RoutingBannerState::FitsLossy: return "mb-route-orange";
    case app::RoutingBannerState::CannotFit:
    case app::RoutingBannerState::Failed: return "mb-route-red";
    default: return "mb-route-grey";
    }
}

// the desktop's theme is a dark one (its text is light)
bool light_text(GtkWidget* w)
{
    GdkRGBA c;
    gtk_style_context_get_color(gtk_widget_get_style_context(w), GTK_STATE_FLAG_NORMAL, &c);
    return c.red * 0.3 + c.green * 0.6 + c.blue * 0.1 > 0.5;
}

void install_css()
{
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        ".mb-route-banner { border-radius: 4px; border: 1px solid #A0A0A0; }\n"
        ".mb-route-banner label { color: #1A1A1A; }\n"
        ".mb-route-banner.mb-route-dark button label { color: inherit; }\n"   // a dark theme's buttons are dark, so their text stays the theme's light one
        ".mb-route-grey { background-color: #E8E8E8; }\n"
        ".mb-route-green { background-color: #D6F0D6; }\n"
        ".mb-route-yellow { background-color: #FFF3BF; }\n"
        ".mb-route-orange { background-color: #FFDDB5; }\n"
        ".mb-route-red { background-color: #F8CFCF; }\n",
        -1, nullptr);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

void set_markup_bold(GtkWidget* label, const std::string& text)
{
    gchar* e = g_markup_escape_text(text.c_str(), -1);
    gchar* m = g_strdup_printf("<b>%s</b>", e);
    gtk_label_set_markup(GTK_LABEL(label), m);
    g_free(e);
    g_free(m);
}

// ---- view updates -------------------------------------------------------------------------------

void do_fix(Dialog& d, const app::RoutingFixButton& fix);

void refresh_banner(Dialog& d)
{
    const app::RoutingDialogModel& m = *d.model;
    const int64_t elapsed = d.pending_since ? (g_get_monotonic_time() - d.pending_since) / G_USEC_PER_SEC : 0;
    const app::RoutingBanner banner = app::routing_banner(m, elapsed);
    const std::string headline = utf8(banner.headline), text = utf8(banner.text);
    const std::string key = std::to_string(static_cast<int>(banner.state)) + "\n" + headline + "\n" + text;
    if (key == d.banner_key) return;
    d.banner_key = key;
    GtkStyleContext* style = gtk_widget_get_style_context(d.banner);
    for (const char* c : { "mb-route-grey", "mb-route-green", "mb-route-yellow", "mb-route-orange", "mb-route-red" }) gtk_style_context_remove_class(style, c);
    gtk_style_context_add_class(style, banner_class(banner.state));
    set_markup_bold(d.banner_headline, headline);
    gtk_label_set_text(GTK_LABEL(d.banner_text), text.c_str());
    gtk_widget_set_visible(d.banner_text, !text.empty());
    gtk_widget_set_visible(d.banner_bar, banner.state == app::RoutingBannerState::Calculating);
    // the fix buttons
    GList* old = gtk_container_get_children(GTK_CONTAINER(d.banner_fixes));
    for (GList* i = old; i; i = i->next) gtk_widget_destroy(GTK_WIDGET(i->data));
    g_list_free(old);
    Dialog* dp = &d;
    for (const app::RoutingFixButton& fix : banner.fixes) {
        GtkWidget* button = gtk_button_new_with_label(utf8(fix.label).c_str());
        const app::RoutingFixButton copy = fix;
        connect(button, "clicked", [dp, copy] {
            // carried out from an idle callback: the fix rebuilds these buttons
            struct Job { Dialog* d; std::shared_ptr<Mailbox> box; app::RoutingFixButton fix; };
            g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
                Job* job = static_cast<Job*>(data);
                bool closed;
                { std::lock_guard<std::mutex> lock(job->box->mutex); closed = job->box->closed; }
                if (!closed) do_fix(*job->d, job->fix);
                delete job;
                return G_SOURCE_REMOVE;
            }, new Job{ dp, dp->mailbox, copy }, nullptr);
        });
        gtk_box_pack_start(GTK_BOX(d.banner_fixes), button, FALSE, FALSE, 0);
        gtk_widget_show(button);
    }
    gtk_widget_set_visible(d.banner_fixes, !banner.fixes.empty());
}

void refresh_state(Dialog& d)
{
    const app::RoutingDialogModel& m = *d.model;
    const bool was = d.syncing;
    d.syncing = true;
    if (m.plan_pending()) { if (!d.pending_since) d.pending_since = g_get_monotonic_time(); }
    else d.pending_since = 0;
    gtk_label_set_text(GTK_LABEL(d.intro), utf8(app::routing_intro(m)).c_str());
    gtk_label_set_text(GTK_LABEL(d.summary), utf8(app::routing_channels_summary(m)).c_str());
    refresh_banner(d);
    const bool visible = m.lossy_confirmation_visible();
    if (visible) gtk_button_set_label(GTK_BUTTON(d.confirm), utf8(app::routing_confirmation_text(m)).c_str());
    GtkWidget* confirm_label = gtk_bin_get_child(GTK_BIN(d.confirm));
    if (GTK_IS_LABEL(confirm_label)) wrap_text(confirm_label, 120);
    gtk_widget_set_visible(d.confirm, visible);
    gtk_widget_set_sensitive(d.confirm, visible);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d.confirm), m.lossy_confirmation_checked());
    const std::string note = utf8(app::routing_apply_note(m));
    gtk_label_set_text(GTK_LABEL(d.note), note.c_str());
    gtk_widget_set_visible(d.note, !visible && !note.empty());
    gtk_widget_set_sensitive(d.apply, m.apply_enabled());
    gtk_widget_set_sensitive(d.original, m.original_enabled());
    set_tooltip(d.original, m.original_enabled() ? std::string() : utf8(app::RoutingWords::turn_off_disabled_tip()));
    d.syncing = was;
}

void refresh_option_controls(Dialog& d)
{
    const app::RoutingDialogModel& m = *d.model;
    const bool was = d.syncing;
    d.syncing = true;
    const int tier = m.tier_index();
    if (tier >= 0 && tier < 3) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d.fit[tier]), TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d.keep_drums), m.percussion_index() == 0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(d.capacity), m.capacity());
    for (int c = 0; c < 16; ++c) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d.usable[c]), m.usable()[static_cast<size_t>(c)]);
    d.syncing = was;
}

// The parts list under the current filter (row i of the model is kept in ColRow).
void fill_store(Dialog& d)
{
    const bool was = d.syncing;
    d.syncing = true;
    gtk_list_store_clear(d.store);
    const int selected = d.model->selected_row();
    GtkTreePath* select = nullptr;
    int shown = 0;
    for (size_t i = 0; i < d.rows.size(); ++i) {
        const app::RoutingPartRow& r = d.rows[i];
        if (!app::routing_row_matches(r, d.filter)) continue;
        GtkTreeIter it;
        gtk_list_store_append(d.store, &it);
        gtk_list_store_set(d.store, &it, ColPart, utf8(r.part).c_str(), ColInstrument, utf8(r.instrument).c_str(), ColNotes, utf8(r.notes).c_str(),
            ColPlaysOn, utf8(r.plays_on).c_str(), ColWhat, utf8(r.what_happens).c_str(), ColTint, row_color(r.style),
            ColInstrumentTip, utf8(r.instrument_tip).c_str(), ColNotesTip, utf8(r.notes_tip).c_str(), ColWhatTip, utf8(r.what_happens_tip).c_str(),
            ColRow, static_cast<gint>(i), -1);
        if (static_cast<int>(i) == selected) select = gtk_tree_path_new_from_indices(shown, -1);
        ++shown;
    }
    if (select) {
        gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(d.tree)), select);
        gtk_tree_path_free(select);
    }
    d.syncing = was;
}

// A new plan (or failure) arrived: rows, filter counts, details, the bold "used" channel boxes.
void refresh_plan(Dialog& d)
{
    const app::RoutingDialogModel& m = *d.model;
    d.syncing = true;
    d.rows = app::routing_part_rows(m);
    const std::array<int32_t, 4> counts = app::routing_filter_counts(d.rows);
    for (int f = 0; f < 4; ++f)
        gtk_button_set_label(GTK_BUTTON(d.filters[f]), utf8(app::routing_filter_label(static_cast<app::RoutingFilter>(f), counts[static_cast<size_t>(f)])).c_str());
    fill_store(d);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(d.preview)), utf8(m.preview()).c_str(), -1);
    for (int c = 0; c < 16; ++c) {
        GtkWidget* label = gtk_bin_get_child(GTK_BIN(d.usable[c]));
        if (!GTK_IS_LABEL(label)) continue;
        char text[40];
        std::snprintf(text, sizeof(text), m.used()[static_cast<size_t>(c)] ? "<b>%d \xE2\x80\xA2</b>" : "%d", c + 1);   // used: bold and a small dot
        gtk_label_set_markup(GTK_LABEL(label), text);
    }
    d.syncing = false;
    refresh_state(d);
}

// ---- planner thread -----------------------------------------------------------------------------

void handle_plan_done(Dialog& d);

void post_wake(const std::shared_ptr<Mailbox>& box, Dialog* dialog)
{
    struct Wake { std::shared_ptr<Mailbox> box; Dialog* dialog; };
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
        Wake* w = static_cast<Wake*>(data);
        bool closed;
        { std::lock_guard<std::mutex> lock(w->box->mutex); closed = w->box->closed; }
        if (!closed) handle_plan_done(*w->dialog);   // the dialog sets `closed` before it goes away (UI thread)
        delete w;
        return G_SOURCE_REMOVE;
    }, new Wake{ box, dialog }, nullptr);
}

void deliver(const std::shared_ptr<Mailbox>& box, Dialog* dialog, uint64_t generation, std::shared_ptr<const routing::CompiledTrackRoute> route,
    bool failed, const std::string& message)
{
    {
        std::lock_guard<std::mutex> lock(box->mutex);
        box->generation = generation;
        box->route = std::move(route);
        box->failed = failed;
        box->message = message;
        box->has = true;
        if (box->closed) return;
    }
    post_wake(box, dialog);
}

void plan_job(const std::shared_ptr<Mailbox>& box, Dialog* dialog, const routing::RoutingSong& song, const routing::TrackRoutingSettings& settings,
    uint64_t generation)
{
    try {
        deliver(box, dialog, generation, routing::compile_route(song, settings), false, std::string());
    }
    catch (const models::ModelException& exception) {
        deliver(box, dialog, generation, nullptr, true, exception.message);
    }
    catch (const std::bad_alloc&) {
        deliver(box, dialog, generation, nullptr, true, "There is not enough memory to calculate the routing plan.");
    }
    catch (...) {
        deliver(box, dialog, generation, nullptr, true, "The routing plan could not be calculated.");
    }
}

void start_job(Dialog& d)
{
    if (d.running || !d.model->plan_pending()) return;
    const uint64_t generation = d.model->generation();
    routing::RoutingSong song = d.model->song();
    routing::TrackRoutingSettings settings = d.model->settings();
    std::shared_ptr<Mailbox> box = d.mailbox;
    std::shared_ptr<const Song> keep = d.song;   // the planner reads this song's store
    Dialog* dialog = &d;
    auto body = [box, keep, song, settings, generation, dialog]() { plan_job(box, dialog, song, settings, generation); };
    platform::PlatformError error;
    std::unique_ptr<platform::Thread> thread;
    if (d.host->controller->services())
        thread = d.host->controller->services()->start_thread(body, platform::ThreadPriority::Normal, "Track routing planner", error);
    if (thread) {
        d.running = true;
        thread->detach();   // the job owns what it uses; closing the dialog never waits for it
        return;
    }
    d.running = true;   // no worker thread available: compute here
    body();
}

void handle_plan_done(Dialog& d)
{
    uint64_t generation = 0;
    std::shared_ptr<const routing::CompiledTrackRoute> route;
    bool failed = false, has = false;
    std::string message;
    {
        std::lock_guard<std::mutex> lock(d.mailbox->mutex);
        has = d.mailbox->has;
        if (has) {
            generation = d.mailbox->generation;
            route = std::move(d.mailbox->route);
            failed = d.mailbox->failed;
            message = d.mailbox->message;
            d.mailbox->has = false;
        }
    }
    if (!has) return;
    d.running = false;
    const bool changed = failed ? d.model->plan_failed(generation, message) : d.model->plan_ready(generation, route);
    if (changed) refresh_plan(d);
    if (d.model->plan_pending()) start_job(d);   // the settings changed again while this one ran
}

// A setting changed: show the pending state and plan again.
void after_change(Dialog& d)
{
    refresh_state(d);
    start_job(d);
}

void set_filter(Dialog& d, app::RoutingFilter filter)
{
    d.filter = filter;
    const int index = static_cast<int>(filter);
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d.filters[index]))) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(d.filters[index]), TRUE);   // its handler refills the list
        return;
    }
    fill_store(d);
}

void do_fix(Dialog& d, const app::RoutingFixButton& fix)
{
    if (fix.fix == app::RoutingFix::OpenMoreChoices) {
        gtk_expander_set_expanded(GTK_EXPANDER(d.more), TRUE);
        gtk_widget_grab_focus(d.usable[0]);
        return;
    }
    if (fix.fix == app::RoutingFix::ShowProblems) {
        set_filter(d, app::RoutingFilter::Problems);
        gtk_widget_grab_focus(d.tree);
        return;
    }
    if (app::apply_routing_fix(*d.model, fix)) {
        refresh_option_controls(d);
        after_change(d);
    }
}

GtkWidget* label_for(const std::u16string& text, bool bold = false)
{
    GtkWidget* l = make_label(utf8(text).c_str());
    if (bold) set_markup_bold(l, utf8(text));
    return l;
}

GtkWidget* wrapped(GtkWidget* label, int chars)
{
    wrap_text(label, chars);
    return label;
}

// The in-row "Plays on" choice was made (the cell's drop-down lists RoutingWords::plays_on_item 0..16).
void plays_on_edited(GtkCellRendererText*, gchar* path_string, gchar* new_text, gpointer data)
{
    Dialog& d = *static_cast<Dialog*>(data);
    if (d.syncing || !new_text) return;
    GtkTreeIter it;
    if (!gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(d.store), &it, path_string)) return;
    gint row = -1;
    gtk_tree_model_get(GTK_TREE_MODEL(d.store), &it, ColRow, &row, -1);
    int index = -1;
    for (int i = 0; i <= 16; ++i)
        if (utf8(app::RoutingWords::plays_on_item(i)) == new_text) { index = i; break; }
    if (row < 0 || index < 0) return;
    if (row < static_cast<int>(d.rows.size()) && index == d.rows[static_cast<size_t>(row)].plays_on_index) return;   // unchanged
    d.model->select_row(row);
    d.model->set_row_destination(row, index);
    after_change(d);
}

void build(Dialog& d)
{
    namespace W = app;
    install_css();
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(d.window));
    gtk_container_set_border_width(GTK_CONTAINER(area), 10);
    gtk_box_set_spacing(GTK_BOX(area), 8);

    d.intro = wrapped(make_label(""), 160);
    gtk_box_pack_start(GTK_BOX(area), d.intro, FALSE, FALSE, 0);

    // the two questions side by side
    GtkWidget* questions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
    gtk_box_set_homogeneous(GTK_BOX(questions), TRUE);
    GtkWidget* q1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_pack_start(GTK_BOX(q1), label_for(W::RoutingWords::channels_question(), true), FALSE, FALSE, 0);
    GtkWidget* number_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* number_label = make_label(utf8(W::RoutingWords::channels_label()).c_str());
    d.capacity = gtk_spin_button_new_with_range(1, 16, 1);   // the spin button's own - and + buttons
    gtk_label_set_mnemonic_widget(GTK_LABEL(number_label), d.capacity);
    gtk_box_pack_start(GTK_BOX(number_row), number_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(number_row), d.capacity, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(q1), number_row, FALSE, FALSE, 0);
    d.keep_drums = gtk_check_button_new_with_label(utf8(W::RoutingWords::keep_drums()).c_str());
    gtk_box_pack_start(GTK_BOX(q1), d.keep_drums, FALSE, FALSE, 0);
    d.summary = wrapped(make_label(""), 70);
    gtk_box_pack_start(GTK_BOX(q1), d.summary, FALSE, FALSE, 0);
    d.more = gtk_expander_new(utf8(W::RoutingWords::more_choices()).c_str());
    GtkWidget* more_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_pack_start(GTK_BOX(more_box), make_label(utf8(W::RoutingWords::usable_label()).c_str()), FALSE, FALSE, 0);
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
    for (int c = 0; c < 16; ++c) {
        char text[8];
        std::snprintf(text, sizeof(text), "%d", c + 1);
        d.usable[c] = gtk_check_button_new_with_label(text);
        gtk_grid_attach(GTK_GRID(grid), d.usable[c], c % 8, c / 8, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(more_box), grid, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(d.more), more_box);
    gtk_expander_set_expanded(GTK_EXPANDER(d.more), FALSE);
    gtk_box_pack_start(GTK_BOX(q1), d.more, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(questions), q1, TRUE, TRUE, 0);

    GtkWidget* q2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_pack_start(GTK_BOX(q2), label_for(W::RoutingWords::fit_question(), true), FALSE, FALSE, 2);
    GSList* group = nullptr;
    for (int i = 0; i < 3; ++i) {
        d.fit[i] = gtk_radio_button_new_with_label(group, utf8(W::RoutingWords::fit_choice(i)).c_str());
        group = gtk_radio_button_get_group(GTK_RADIO_BUTTON(d.fit[i]));
        gtk_box_pack_start(GTK_BOX(q2), d.fit[i], FALSE, FALSE, 0);
        GtkWidget* explanation = wrapped(make_label(utf8(W::RoutingWords::fit_explanation(i)).c_str()), 70);
        gtk_widget_set_margin_start(explanation, 26);
        add_class(explanation, "dim-label");
        gtk_box_pack_start(GTK_BOX(q2), explanation, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(questions), q2, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(area), questions, FALSE, FALSE, 0);

    // the result banner, full width
    d.banner = gtk_event_box_new();
    add_class(d.banner, "mb-route-banner");
    add_class(d.banner, "mb-route-grey");
    if (light_text(d.window)) add_class(d.banner, "mb-route-dark");
    GtkWidget* banner_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(banner_box), 8);
    GtkWidget* head_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    d.banner_headline = make_label("");
    gtk_box_pack_start(GTK_BOX(head_row), d.banner_headline, FALSE, FALSE, 0);
    d.banner_bar = gtk_progress_bar_new();
    gtk_widget_set_valign(d.banner_bar, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(d.banner_bar, 160, -1);
    gtk_widget_set_no_show_all(d.banner_bar, TRUE);
    gtk_box_pack_start(GTK_BOX(head_row), d.banner_bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(banner_box), head_row, FALSE, FALSE, 0);
    d.banner_text = wrapped(make_label(""), 160);
    gtk_label_set_selectable(GTK_LABEL(d.banner_text), FALSE);
    gtk_widget_set_no_show_all(d.banner_text, TRUE);
    gtk_box_pack_start(GTK_BOX(banner_box), d.banner_text, FALSE, FALSE, 0);
    d.banner_fixes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_no_show_all(d.banner_fixes, TRUE);
    gtk_box_pack_start(GTK_BOX(banner_box), d.banner_fixes, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(d.banner), banner_box);
    gtk_box_pack_start(GTK_BOX(area), d.banner, FALSE, FALSE, 0);

    // the parts list: heading, filters, the table (full width)
    GtkWidget* list_head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(list_head), label_for(W::RoutingWords::parts_heading(), true), FALSE, FALSE, 0);
    GSList* fgroup = nullptr;
    for (int f = 0; f < 4; ++f) {
        d.filters[f] = gtk_radio_button_new_with_label(fgroup, utf8(W::RoutingWords::filter_name(f)).c_str());
        fgroup = gtk_radio_button_get_group(GTK_RADIO_BUTTON(d.filters[f]));
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(d.filters[f]), FALSE);   // shown as toggle buttons
        gtk_box_pack_start(GTK_BOX(list_head), d.filters[f], FALSE, FALSE, f == 0 ? 12 : 0);
    }
    gtk_box_pack_start(GTK_BOX(area), list_head, FALSE, FALSE, 0);

    d.store = gtk_list_store_new(ColCount, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT);
    d.tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(d.store));
    g_object_unref(d.store);   // the view keeps it
    gtk_tree_view_set_grid_lines(GTK_TREE_VIEW(d.tree), GTK_TREE_VIEW_GRID_LINES_BOTH);
    gtk_widget_set_has_tooltip(d.tree, TRUE);
    GtkListStore* choices = gtk_list_store_new(1, G_TYPE_STRING);
    for (int i = 0; i <= 16; ++i) {
        GtkTreeIter it;
        gtk_list_store_append(choices, &it);
        gtk_list_store_set(choices, &it, 0, utf8(W::RoutingWords::plays_on_item(i)).c_str(), -1);
    }
    static const int kText[5] = { ColPart, ColInstrument, ColNotes, ColPlaysOn, ColWhat };
    static const int kWidths[5] = { 190, 170, 80, 170, 220 };
    const int percent = ScaleStyle::instance().percent();
    for (int i = 0; i < 5; ++i) {
        GtkCellRenderer* r;
        if (i == 3) {
            r = gtk_cell_renderer_combo_new();
            g_object_set(r, "model", choices, "text-column", 0, "has-entry", FALSE, "editable", TRUE, nullptr);
            g_signal_connect(r, "edited", G_CALLBACK(plays_on_edited), &d);
        }
        else r = gtk_cell_renderer_text_new();
        if (i == 2) g_object_set(r, "xalign", 1.0f, nullptr);
        GtkTreeViewColumn* col = gtk_tree_view_column_new_with_attributes(utf8(W::RoutingWords::column(i)).c_str(), r, "text", kText[i],
            "cell-background", ColTint, nullptr);
        // a tinted row is always light; a dark theme's white text could not be read on it, so there its text is dark. Light themes keep their own text
        gtk_tree_view_column_set_cell_data_func(col, r, [](GtkTreeViewColumn* column, GtkCellRenderer* cell, GtkTreeModel* model, GtkTreeIter* row, gpointer) {
            gchar* tint = nullptr;
            gtk_tree_model_get(model, row, ColTint, &tint, -1);
            GtkWidget* list = gtk_tree_view_column_get_tree_view(column);
            g_object_set(cell, "foreground", tint && list && light_text(list) ? "#1A1A1A" : nullptr, nullptr);
            g_free(tint);
        }, nullptr, nullptr);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_min_width(col, app::scale_metric(kWidths[i], percent));
        if (i == 4) gtk_tree_view_column_set_expand(col, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(d.tree), col);
        if (i == 3) d.plays_on_column = col;
    }
    g_object_unref(choices);
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(scroll), d.tree);
    gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 0);

    // Full plan details, folded
    d.details = gtk_expander_new(utf8(W::RoutingWords::details_heading()).c_str());
    d.preview = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(d.preview), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(d.preview), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(d.preview), GTK_WRAP_NONE);
    add_class(d.preview, "mono");
    GtkWidget* pscroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(pscroll), GTK_SHADOW_IN);
    gtk_widget_set_size_request(pscroll, -1, app::scale_metric(180, percent));
    gtk_container_add(GTK_CONTAINER(pscroll), d.preview);
    gtk_container_add(GTK_CONTAINER(d.details), pscroll);
    gtk_box_pack_start(GTK_BOX(area), d.details, FALSE, FALSE, 0);

    // bottom bar: the tick box (or the note) above the buttons
    d.confirm = gtk_check_button_new_with_label("");
    gtk_widget_set_no_show_all(d.confirm, TRUE);
    gtk_box_pack_start(GTK_BOX(area), d.confirm, FALSE, FALSE, 0);
    d.note = make_label("");
    gtk_widget_set_no_show_all(d.note, TRUE);
    gtk_box_pack_start(GTK_BOX(area), d.note, FALSE, FALSE, 0);
    d.original = gtk_dialog_add_button(GTK_DIALOG(d.window), utf8(W::RoutingWords::turn_off()).c_str(), 1);
    d.apply = gtk_dialog_add_button(GTK_DIALOG(d.window), utf8(W::RoutingWords::apply()).c_str(), GTK_RESPONSE_OK);
    gtk_dialog_add_button(GTK_DIALOG(d.window), utf8(W::RoutingWords::cancel()).c_str(), GTK_RESPONSE_CANCEL);
    gtk_dialog_set_default_response(GTK_DIALOG(d.window), GTK_RESPONSE_OK);

    // signals
    Dialog* dp = &d;
    for (int i = 0; i < 3; ++i)
        connect(d.fit[i], "toggled", [dp, i] {
            if (dp->syncing || !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dp->fit[i]))) return;
            dp->model->set_tier(i);
            after_change(*dp);
        });
    connect(d.keep_drums, "toggled", [dp] {
        if (dp->syncing) return;
        dp->model->set_percussion(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dp->keep_drums)) ? 0 : 1);
        after_change(*dp);
    });
    connect(d.capacity, "changed", [dp] {   // a typed number counts 0.4 s after the last key, as on Windows
        if (dp->syncing) return;
        if (dp->capacity_timer) g_source_remove(dp->capacity_timer);
        dp->capacity_timer = g_timeout_add(400, [](gpointer data) -> gboolean {
            Dialog* dialog = static_cast<Dialog*>(data);
            dialog->capacity_timer = 0;
            GtkSpinButton* box = GTK_SPIN_BUTTON(dialog->capacity);
            if (gtk_entry_get_text_length(GTK_ENTRY(box)) == 0) {   // emptied: the number in force comes back (GTK itself would make it 1)
                gtk_entry_set_text(GTK_ENTRY(box), std::to_string(gtk_spin_button_get_value_as_int(box)).c_str());
                gtk_editable_set_position(GTK_EDITABLE(box), -1);
            }
            else gtk_spin_button_update(box);
            return G_SOURCE_REMOVE;
        }, dp);
    });
    connect(d.capacity, "value-changed", [dp] {   // typed values arrive on Enter, when the box loses focus or from the timer above
        if (dp->syncing) return;
        const int before = dp->model->capacity();
        dp->model->set_capacity(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dp->capacity)));
        if (dp->model->capacity() != before) after_change(*dp);
    });
    for (int c = 0; c < 16; ++c)
        connect(d.usable[c], "toggled", [dp, c] {
            if (dp->syncing) return;
            dp->model->set_usable(c, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dp->usable[c])));
            after_change(*dp);
        });
    for (int f = 0; f < 4; ++f)
        connect(d.filters[f], "toggled", [dp, f] {
            if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dp->filters[f]))) return;
            dp->filter = static_cast<app::RoutingFilter>(f);
            fill_store(*dp);
        });
    connect(d.confirm, "toggled", [dp] {
        if (dp->syncing) return;
        dp->model->set_lossy_confirmed(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dp->confirm)));
        refresh_state(*dp);
    });
    connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(d.tree)), "changed", [dp] {
        if (dp->syncing) return;
        GtkTreeModel* model = nullptr;
        GtkTreeIter it;
        gint row = -1;
        if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(dp->tree)), &model, &it))
            gtk_tree_model_get(model, &it, ColRow, &row, -1);
        dp->model->select_row(row);
    });
    // Enter or a double click on a row opens its "Plays on" choice (keyboard access to the in-row drop-down).
    g_signal_connect(d.tree, "row-activated", G_CALLBACK(+[](GtkTreeView* tree, GtkTreePath* path, GtkTreeViewColumn*, gpointer data) {
        Dialog* dialog = static_cast<Dialog*>(data);
        gtk_tree_view_set_cursor(tree, path, dialog->plays_on_column, TRUE);
    }), &d);
    auto tooltip_callback = +[](GtkWidget* tree, gint x, gint y, gboolean keyboard, GtkTooltip* tooltip, gpointer) -> gboolean {
        if (keyboard) return FALSE;
        gint bx = 0, by = 0;
        gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(tree), x, y, &bx, &by);
        GtkTreePath* path = nullptr;
        GtkTreeViewColumn* column = nullptr;
        if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tree), bx, by, &path, &column, nullptr, nullptr)) return FALSE;
        GtkTreeModel* model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
        GtkTreeIter it;
        gboolean shown = FALSE;
        if (gtk_tree_model_get_iter(model, &it, path)) {
            GList* cols = gtk_tree_view_get_columns(GTK_TREE_VIEW(tree));
            const int index = g_list_index(cols, column);
            g_list_free(cols);
            const int tip = index == 1 ? ColInstrumentTip : index == 2 ? ColNotesTip : index == 4 ? ColWhatTip : -1;
            if (tip >= 0) {
                gchar* text = nullptr;
                gtk_tree_model_get(model, &it, tip, &text, -1);
                if (text && *text) { gtk_tooltip_set_text(tooltip, text); shown = TRUE; }
                g_free(text);
            }
        }
        gtk_tree_path_free(path);
        return shown;
    };
    g_signal_connect(d.tree, "query-tooltip", G_CALLBACK(tooltip_callback), nullptr);

    // while a plan is calculating: the moving bar, and the banner's seconds once a second
    d.timer = g_timeout_add(200, [](gpointer data) -> gboolean {
        Dialog* dialog = static_cast<Dialog*>(data);
        if (dialog->model->plan_pending()) {
            gtk_progress_bar_pulse(GTK_PROGRESS_BAR(dialog->banner_bar));
            refresh_banner(*dialog);   // shows a change only when the seconds changed
        }
        return G_SOURCE_CONTINUE;
    }, &d);
}

}   // namespace

void show_track_routing_dialog(CompanionHost& host, GtkWidget** window_out)
{
    app::PlayerController& controller = *host.controller;
    std::shared_ptr<const Song> song = controller.song();
    if (!song || !controller.track_routing_available()) return;

    Dialog d;
    d.host = &host;
    d.song = song;
    d.model.reset(new app::RoutingDialogModel(controller.routing_song(), controller.track_routing_settings(), controller.track_route() != nullptr,
        controller.culture()));
    d.window = gtk_dialog_new();
    gtk_window_set_title(GTK_WINDOW(d.window), utf8(app::RoutingDialogTexts::title()).c_str());
    gtk_window_set_modal(GTK_WINDOW(d.window), TRUE);
    if (host.main_window) gtk_window_set_transient_for(GTK_WINDOW(d.window), GTK_WINDOW(host.main_window));
    const int percent = ScaleStyle::instance().percent();
    gtk_window_set_default_size(GTK_WINDOW(d.window), app::scale_metric(1100, percent), app::scale_metric(760, percent));
    build(d);
    // F1: Help on the topic that covers Track routing ("File and output"), as in the Windows dialog. Help is a separate window that the
    // modal dialog does not block; it is put above the dialog while the dialog is open.
    g_signal_connect(d.window, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEvent* e, gpointer data) -> gboolean {
        Dialog* dialog = static_cast<Dialog*>(data);
        if (reinterpret_cast<GdkEventKey*>(e)->keyval != GDK_KEY_F1 || !dialog->host->show_help) return FALSE;
        dialog->host->show_help(static_cast<int>(app::HelpTopic::FileAndOutput));
        if (dialog->host->set_help_parent) dialog->host->set_help_parent(dialog->window);
        return TRUE;
    }), &d);
    refresh_option_controls(d);
    refresh_plan(d);   // the empty list and filter labels before the first plan
    gtk_widget_show_all(d.window);
    refresh_state(d);
    if (window_out) *window_out = d.window;
    start_job(d);

    // The dialog's loop: Apply closes only when the model allows it (a plan may still be pending).
    for (;;) {
        const int response = gtkui::run_tracked_dialog(d.window);
        if (response == GTK_RESPONSE_OK) {
            if (d.model->apply()) break;
            continue;
        }
        if (response == 1) {
            if (d.model->use_original()) break;
            continue;
        }
        break;
    }
    { std::lock_guard<std::mutex> lock(d.mailbox->mutex); d.mailbox->closed = true; }
    if (d.timer) g_source_remove(d.timer);
    d.timer = 0;
    if (d.capacity_timer) g_source_remove(d.capacity_timer);
    d.capacity_timer = 0;
    app::RoutingDialogOutcome outcome = d.model->outcome();
    if (window_out) *window_out = nullptr;
    if (host.set_help_parent) host.set_help_parent(nullptr);   // Help goes back above the main window
    gtk_widget_destroy(d.window);
    d.window = nullptr;

    // Hand the result to the controller (v1 ShowTrackRoutingDialog / ApplyTrackRoute).
    if (outcome.kind == app::RoutingDialogOutcome::None) return;
    std::string error;
    const bool ok = outcome.kind == app::RoutingDialogOutcome::UseOriginal
        ? controller.apply_track_route(nullptr, false, nullptr, error)
        : controller.apply_track_route(outcome.route, outcome.explicitly_confirmed, &outcome.settings, error);
    if (!ok) {
        GtkWidget* box = new_message_dialog(host.main_window ? GTK_WINDOW(host.main_window) : nullptr, GTK_MESSAGE_ERROR,
            app::join_error_text(app::explain_error(error, "The track routing could not be applied.")));
        gtk_window_set_title(GTK_WINDOW(box), "Track routing");
        gtkui::run_tracked_dialog(box);
        gtk_widget_destroy(box);
    }
}

}   // namespace gtkui
}   // namespace midibn
