// The Analysis window (v1 DiagnosticsForm) in GTK 3 around app::AnalysisWindowModel. Layout, wording and behaviour follow
// the Windows window; the graph is workload_graph.cpp.
#include "companion.h"
#include "workload_graph.h"

#include "midibn/app/analysis_summary.h"
#include "midibn/app/help_text.h"
#include "midibn/app/analysis_window_model.h"
#include "midibn/app/ui_mappings.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {

namespace {

const int kDefaultClientWidth = 1080, kDefaultClientHeight = 660;
const int kMinimumClientWidth = 820, kMinimumClientHeight = 520;   // the least size of the Windows window (win32/analysis_window.cpp:50)
const int kSplitterDistance = 390, kPanel1Minimum = 330, kPanel2Minimum = 360;
const int kTitleBar = 40;     // room left for the title bar on a small screen
const int kValueColumn = 26;   // where the values of the report begin, in characters (kLabelWidth in core/src/app/analysis_summary.cpp)
const int kPixelReportColumns = 62;   // the report's width at 50 %, in characters: its usual longest line ("Simulate slowdown ... Off (accepted output is immediate)") on one line

bool pixel_scale() { return ScaleStyle::instance().percent() == 50 && pixel_font_available(); }

// the controls at the top, in rows: each at its own width, going on in a further row when the window is too narrow for all,
// as the Windows header does. (A GtkFlowBox sets them in columns of one width, which gave rows with holes in them.) Built on GtkFixed,
// which keeps the children and draws nothing of its own.
struct WrapRow { GtkFixed parent; };
struct WrapRowClass { GtkFixedClass parent; };
G_DEFINE_TYPE(WrapRow, wrap_row, GTK_TYPE_FIXED)

// The height for `width`; places the children when `at` is given.
int wrap_row_layout(GtkWidget* self, int width, const GtkAllocation* at)
{
    const int gap = ScaleStyle::instance().px(12), row_gap = ScaleStyle::instance().px(4);
    struct Item { GtkWidget* widget; int w, h; };
    std::vector<Item> row;
    int x = 0, y = 0, row_height = 0;
    auto end_row = [&] {
        int left = 0;
        for (const Item& item : row) {
            if (at) {
                GtkAllocation a = { at->x + left, at->y + y + (row_height - item.h) / 2, item.w, item.h };
                if (gtk_widget_get_direction(self) == GTK_TEXT_DIR_RTL) a.x = at->x + at->width - left - item.w;
                gtk_widget_size_allocate(item.widget, &a);
            }
            left += item.w + gap;
        }
        y += row_height;
        row.clear();
        x = row_height = 0;
    };
    GList* children = gtk_container_get_children(GTK_CONTAINER(self));
    for (GList* c = children; c; c = c->next) {
        GtkWidget* child = GTK_WIDGET(c->data);
        if (!gtk_widget_get_visible(child)) continue;
        GtkRequisition size;
        gtk_widget_get_preferred_size(child, nullptr, &size);
        if (!row.empty() && x + size.width > width) { end_row(); y += row_gap; }
        row.push_back({ child, size.width, size.height });
        x += size.width + gap;
        row_height = std::max(row_height, size.height);
    }
    g_list_free(children);
    end_row();
    return y;
}

void wrap_row_init(WrapRow*) {}
void wrap_row_class_init(WrapRowClass* klass)
{
    GtkWidgetClass* w = GTK_WIDGET_CLASS(klass);
    w->get_request_mode = [](GtkWidget*) { return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH; };
    w->get_preferred_width = [](GtkWidget* self, gint* least, gint* natural) {
        *least = *natural = 0;
        GList* children = gtk_container_get_children(GTK_CONTAINER(self));
        for (GList* c = children; c; c = c->next) {
            if (!gtk_widget_get_visible(GTK_WIDGET(c->data))) continue;
            GtkRequisition size;
            gtk_widget_get_preferred_size(GTK_WIDGET(c->data), nullptr, &size);
            *least = std::max(*least, size.width);
            *natural += (*natural ? ScaleStyle::instance().px(12) : 0) + size.width;
        }
        g_list_free(children);
    };
    w->get_preferred_height_for_width = [](GtkWidget* self, gint width, gint* least, gint* natural) { *least = *natural = wrap_row_layout(self, width, nullptr); };
    w->get_preferred_height = [](GtkWidget* self, gint* least, gint* natural) {
        int narrow = 0, wide = 0;
        gtk_widget_get_preferred_width(self, &narrow, &wide);
        *least = *natural = wrap_row_layout(self, wide, nullptr);
    };
    w->size_allocate = [](GtkWidget* self, GtkAllocation* a) {
        gtk_widget_set_allocation(self, a);
        wrap_row_layout(self, a->width, a);
    };
}

// The summary text keeps v1's "\r\n"; the text view needs "\n". Offsets from find_summary_headings count UTF-16 units of
// the original text; this maps one to a character offset of the cleaned text.
std::string strip_cr(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (char ch : s) if (ch != '\r') out += ch;
    return out;
}

long char_offset_for_utf16(const std::string& original, size_t utf16_offset)
{
    size_t units = 0;
    long chars = 0;
    for (size_t i = 0; i < original.size() && units < utf16_offset;) {
        const unsigned char c = static_cast<unsigned char>(original[i]);
        if (c == '\r' && i + 1 < original.size() && original[i + 1] == '\n') {   // an edit control counts "\r\n" as one character
            ++units;
            ++chars;
            i += 2;
            continue;
        }
        const size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        units += len == 4 ? 2 : 1;
        ++chars;
        i += len;
    }
    return chars;
}

class AnalysisWindow : public CompanionWindow {
public:
    explicit AnalysisWindow(CompanionHost& host) : host_(host)
    {
        wake_target_ = std::make_shared<std::atomic<AnalysisWindow*>>(this);
        app::AnalysisWindowHost model_host;
        CompanionHost copy = host;
        model_host.seek = [copy](int64_t t) { if (copy.analysis_seek) copy.analysis_seek(t); };
        std::shared_ptr<std::atomic<AnalysisWindow*>> target = wake_target_;
        model_host.wake = [target] {   // worker thread: hand the poll to the UI thread
            struct Call { std::shared_ptr<std::atomic<AnalysisWindow*>> target; };
            g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
                Call* call = static_cast<Call*>(data);
                if (AnalysisWindow* w = call->target->load()) { w->model_->poll(); w->sync(); }
                delete call;
                return G_SOURCE_REMOVE;
            }, new Call{ target }, nullptr);
        };
        model_.reset(new app::AnalysisWindowModel(*host.controller, model_host));
    }

    ~AnalysisWindow() override
    {
        wake_target_->store(nullptr);
        close();
        graph_.reset();
        model_.reset();
    }

    bool create()
    {
        const int percent = ScaleStyle::instance().percent();
        window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window_), "MIDIBottleneck Player \xE2\x80\x94 Analysis");
        build_controls();
        gtk_widget_show_all(outer_);   // measured below
        size_controls();
        const GdkRectangle room = work_area_of(host_.main_window);
        set_w_ = design_width();
        if (room.width > 0) set_w_ = std::min(set_w_, room.width);
        set_h_ = app::scale_metric(kDefaultClientHeight, percent);
        if (room.height > 0) set_h_ = std::min(set_h_, tight_ ? room.height - kTitleBar : room.height);   // LINREST: at 200 % it opened 1320 pixels high on a screen of 1080
        gtk_window_set_default_size(GTK_WINDOW(window_), set_w_, set_h_);
        sized_percent_ = percent;
        if (host_.main_window) {   // v1: beside the main window (right edge + 12)
            gint mx = 0, my = 0, mw = 0, mh = 0;
            gtk_window_get_position(GTK_WINDOW(host_.main_window), &mx, &my);
            gtk_window_get_size(GTK_WINDOW(host_.main_window), &mw, &mh);
            const GdkRectangle work = work_area_of(host_.main_window);   // the monitor the main window is on; it was the primary one's width, so on a second monitor the window opened over the main window
            const int win_w = set_w_;
            int x = mx + mw + 12;
            if (x + win_w > work.x + work.width) x = std::max(0, mx + 36);
            int y = std::max(0, my);
            if (tight_) { x = work.x; y = work.y; }
            gtk_window_move(GTK_WINDOW(window_), x, y);
        }
        gtk_widget_show_all(window_);
        update_busy_visibility();
        model_->start();
        sync();
        return true;
    }

    GtkWidget* widget() const override { return window_; }
    bool alive() const override { return alive_; }
    void on_refresh() override
    {
        if (!alive_) return;
        model_->on_refresh();
        sync();
    }
    void on_scale_changed() override
    {
        if (!alive_) return;
        graph_->scale_changed();
        // a size and a divider the user chose stay so in proportion (as on Windows); untouched ones take the new scale's own.
        // The least sizes follow too: going from 100 % to 50 % they kept the window and the report twice as large as they should be.
        int w = 0, h = 0;
        gtk_window_get_size(GTK_WINDOW(window_), &w, &h);
        const int split = gtk_paned_get_position(GTK_PANED(paned_)), old_split = set_split_;
        if (std::abs(w - set_w_) > 2) wide_ = static_cast<double>(w) / design_w_;
        if (std::abs(h - set_h_) > 2) high_ = static_cast<double>(h) / app::scale_metric(kDefaultClientHeight, sized_percent_);
        if (std::abs(split - old_split) > 2) split_part_ = static_cast<double>(split) / design_split_;
        resize_pending_ = true;   // settle() does the rest once the new font is there: measured now, the texts still have their old size
        gtk_widget_queue_resize(window_);
    }
    void settle()
    {
        if (!alive_) return;
        const int percent = ScaleStyle::instance().percent();
        if (!resize_pending_) {   // another desktop font only
            const int split = gtk_paned_get_position(GTK_PANED(paned_));
            if (std::abs(split - set_split_) > 2) split_part_ = static_cast<double>(split) / design_split_;
            size_controls();
            return;
        }
        resize_pending_ = false;
        size_controls();
        for (GtkWidget* combo : { follow_, resolution_ }) {   // the text part of a list box remembers its width of the old font; this makes it measure again
            GtkWidget* cell = gtk_bin_get_child(GTK_BIN(combo));
            if (!GTK_IS_CELL_VIEW(cell)) continue;
            const gboolean fit = gtk_cell_view_get_fit_model(GTK_CELL_VIEW(cell));
            gtk_cell_view_set_fit_model(GTK_CELL_VIEW(cell), !fit);
            gtk_cell_view_set_fit_model(GTK_CELL_VIEW(cell), fit);
        }
        split_waits_width_ = gtk_widget_get_allocated_width(paned_);
        const GdkRectangle room = work_area_of(window_);
        set_w_ = static_cast<int>(std::lround(design_width() * wide_));
        set_h_ = static_cast<int>(std::lround(app::scale_metric(kDefaultClientHeight, percent) * high_));
        if (room.width > 0 && room.height > 0) { set_w_ = std::min(set_w_, room.width); set_h_ = std::min(set_h_, tight_ ? room.height - kTitleBar : room.height); }
        sized_percent_ = percent;
        gtk_window_resize(GTK_WINDOW(window_), set_w_, set_h_);
        apply_summary(true);
    }
    void close() override
    {
        if (!alive_) return;
        alive_ = false;
        if (timer_) { g_source_remove(timer_); timer_ = 0; }
        if (settle_idle_) { g_source_remove(settle_idle_); settle_idle_ = 0; }
        if (split_idle_) { g_source_remove(split_idle_); split_idle_ = 0; }
        if (model_) model_->close();
        if (graph_) graph_->detach();
        GtkWidget* w = window_;
        window_ = nullptr;
        if (w) gtk_widget_destroy(w);
    }

    app::AnalysisWindowModel& model() { return *model_; }

private:
    // ---- sizes that follow the Application scale
    int mono_width(int characters)
    {
        PangoLayout* layout = gtk_widget_create_pango_layout(summary_view_, std::string(static_cast<size_t>(characters), '0').c_str());
        int width = 0;
        pango_layout_get_pixel_size(layout, &width, nullptr);
        g_object_unref(layout);
        return width;
    }
    // At 50 % the pixel font is wider than half of the 100 % font: the report gets the room its lines need and the window grows by as much,
    // so the graph keeps its own width (as fit_summary_width does on Windows).
    int design_split() { return pixel_scale() ? mono_width(kPixelReportColumns) + 24 : app::scale_metric(kSplitterDistance, ScaleStyle::instance().percent()); }
    int design_width()
    {
        const int percent = ScaleStyle::instance().percent();
        design_w_ = app::scale_metric(kDefaultClientWidth, percent) + design_split() - app::scale_metric(kSplitterDistance, percent) + (pixel_scale() ? 24 : 0);   // (24: the top bar in one row)
        return design_w_;
    }
    // on a screen too narrow for the report beside the graph (640x480; 800x600 at 150 %) the two are tabs, each with the whole
    // width; before, the graph and the Resolution list went off the right edge with no way to reach them. Other screens keep the divider.
    void use_tabs(bool tabs)
    {
        if (tabs == (book_ != nullptr)) return;
        for (GtkWidget* w : { summary_scroll_, right_ }) {
            g_object_ref(w);
            gtk_container_remove(GTK_CONTAINER(gtk_widget_get_parent(w)), w);
        }
        if (tabs) {
            book_ = gtk_notebook_new();
            GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);   // for a screen too low even for the lowest graph (640x480 at 150 %)
            gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
            gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroller), FALSE);
            gtk_container_add(GTK_CONTAINER(scroller), right_);
            gtk_viewport_set_shadow_type(GTK_VIEWPORT(gtk_bin_get_child(GTK_BIN(scroller))), GTK_SHADOW_NONE);
            gtk_notebook_append_page(GTK_NOTEBOOK(book_), scroller, gtk_label_new("Graph"));
            gtk_notebook_append_page(GTK_NOTEBOOK(book_), summary_scroll_, gtk_label_new("Report"));
            gtk_box_pack_start(GTK_BOX(outer_), book_, TRUE, TRUE, 0);
            gtk_widget_show_all(book_);
            gtk_notebook_set_current_page(GTK_NOTEBOOK(book_), 0);   // it opened on the report, whose page was visible first
        } else {
            gtk_widget_destroy(book_);
            book_ = nullptr;
            gtk_paned_pack1(GTK_PANED(paned_), summary_scroll_, FALSE, FALSE);
            gtk_paned_pack2(GTK_PANED(paned_), right_, TRUE, FALSE);
        }
        gtk_widget_set_no_show_all(paned_, tabs);
        gtk_widget_set_visible(paned_, !tabs);
        g_object_unref(summary_scroll_);
        g_object_unref(right_);
    }
    void size_controls()
    {
        const GdkRectangle room = work_area_of(gtk_widget_get_mapped(window_) ? window_ : host_.main_window);
        const int report_least = pixel_scale() ? mono_width(40) + 24 : app::scale_metric(kPanel1Minimum, ScaleStyle::instance().percent());
        const int graph_least = pixel_scale() ? 300 : app::scale_metric(kPanel2Minimum, ScaleStyle::instance().percent());
        const bool tabs = room.width > 0 && room.width < report_least + graph_least + 12;   // (the divider and the window's edges)
        use_tabs(tabs);
        const int percent = ScaleStyle::instance().percent();
        GdkGeometry geo = {};
        // at 50 % more than half: the pixel font is wider than half of the 100 % font (the graph's key, a value of the report, the table)
        geo.min_width = pixel_scale() ? 580 : app::scale_metric(kMinimumClientWidth, percent);
        geo.min_height = pixel_scale() ? 310 : app::scale_metric(kMinimumClientHeight, percent);
        tight_ = tabs || (room.height > 0 && room.height - kTitleBar < geo.min_height);
        if (tabs) geo.min_width = std::min(geo.min_width, room.width);
        if (tight_) geo.min_height = std::min(geo.min_height, room.height - kTitleBar);
        gtk_window_set_geometry_hints(GTK_WINDOW(window_), nullptr, &geo, GDK_HINT_MIN_SIZE);
        gtk_widget_set_size_request(progress_, app::scale_metric(105, percent), -1);
        gtk_widget_set_size_request(summary_scroll_, tabs ? -1 : report_least, -1);
        gtk_widget_set_size_request(graph_->widget(), -1, pixel_scale() ? 135 : app::scale_metric(215, percent));   // below this the graph's key ran into itself
        gtk_widget_set_size_request(right_, tabs ? -1 : graph_least, -1);
        design_split_ = design_split();
        set_split_ = static_cast<int>(std::lround(design_split_ * split_part_));
        gtk_paned_set_position(GTK_PANED(paned_), set_split_);
        GtkTextView* view = GTK_TEXT_VIEW(summary_view_);
        gtk_text_view_set_left_margin(view, app::scale_metric(6, percent));
        gtk_text_view_set_right_margin(view, app::scale_metric(4, percent));
        gtk_text_view_set_top_margin(view, app::scale_metric(4, percent));
        // the pixel font's lines are 8 pixels apart: a letter's tail touched the line below (space_lines does the same for labels)
        gtk_text_view_set_pixels_below_lines(view, pixel_scale() ? 2 : 0);
        gtk_text_view_set_pixels_inside_wrap(view, pixel_scale() ? 2 : 0);
        g_object_set(value_tag_, "indent", -mono_width(kValueColumn), nullptr);
        g_object_set(note_tag_, "indent", -mono_width(2), nullptr);
        // five rows of the table (four of cells and a note), so that the graph keeps its height when the table comes
        int row = 0;
        gtk_widget_get_preferred_height(inspection_cells_[0][0], nullptr, &row);
        gtk_widget_set_size_request(inspection_scroll_, -1, row * 5 + 2);
        if (tight_) {   // a low screen: a lower graph (in the tab never so low that its key is cut: the tab scrolls instead), so that the table under it stays on the screen (room for the header's second or third row while it recalculates)
            int least = 0;
            gtk_widget_get_preferred_height_for_width(outer_, std::min(design_width(), room.width), &least, nullptr);
            if (tabs) {   // the scroller asks for little height: count what is in it
                int scroller = 0, inside = 0;
                gtk_widget_get_preferred_height(gtk_notebook_get_nth_page(GTK_NOTEBOOK(book_), 0), &scroller, nullptr);
                gtk_widget_get_preferred_height(right_, &inside, nullptr);
                least += inside - scroller;
            }
            const int over = least + (tabs ? 0 : app::scale_metric(34, percent)) - (room.height - kTitleBar), graph = app::scale_metric(215, percent);
            if (over > 0) gtk_widget_set_size_request(graph_->widget(), -1, std::max(app::scale_metric(tabs ? 180 : 120, percent), graph - over));
        }
    }

    // ---- construction
    void build_controls()
    {
        GtkWidget* outer = outer_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_container_set_border_width(GTK_CONTAINER(outer), 4);
        gtk_container_add(GTK_CONTAINER(window_), outer);
        GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(outer), header, FALSE, FALSE, 0);
        // The controls wrap onto a second row in a narrow window (as the Windows header does), so the window stays usable on
        // a small screen; a label stays on the row of its list, and the three zoom buttons stay together.
        GtkWidget* flow = GTK_WIDGET(g_object_new(wrap_row_get_type(), nullptr));
        gtk_widget_set_valign(flow, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(header), flow, TRUE, TRUE, 0);
        GtkWidget* group = nullptr;
        auto in_flow = [&](GtkWidget* w) { gtk_container_add(GTK_CONTAINER(flow), w); };   // one wrapping unit
        auto begin_group = [&] { group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); in_flow(group); };
        auto add = [&](GtkWidget* w) {   // into the current group, or on its own (a control that hides itself must be on its own)
            if (group) gtk_box_pack_start(GTK_BOX(group), w, FALSE, FALSE, 0);
            else in_flow(w);
            return w;
        };
        auto end_group = [&] { group = nullptr; };

        // Zoom in, Zoom out, Reset zoom: the order of the Android version's zoom bar, so a two-button mouse without a
        // scroll wheel can zoom too; the wheel keeps working as before.
        begin_group();
        zoom_in_ = add(gtk_button_new_with_label("Zoom in"));
        zoom_out_ = add(gtk_button_new_with_label("Zoom out"));
        reset_ = add(gtk_button_new_with_label("Reset zoom"));
        begin_group();
        follow_label_ = add(make_label("Follow:"));
        follow_ = add(gtk_combo_box_text_new());
        attach_type_ahead(follow_);
        for (const char* s : { "Off", "Playback timeline", "MIDI output" }) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(follow_), s);
        gtk_combo_box_set_active(GTK_COMBO_BOX(follow_), 0);
        begin_group();
        resolution_label_ = add(make_label("Resolution:"));
        resolution_ = add(gtk_combo_box_text_new());
        attach_type_ahead(resolution_);
        end_group();
        stats_check_ = add(gtk_check_button_new_with_label("Playback statistics"));
        channels_ = add(gtk_button_new_with_label("Channels\xE2\x80\xA6"));
        status_ = add(make_label("Recalculating analysis\xE2\x80\xA6"));
        progress_ = add(gtk_progress_bar_new());
        gtk_widget_set_valign(progress_, GTK_ALIGN_CENTER);
        cancel_ = add(gtk_button_new_with_label("Cancel"));
        menu_button_ = gtk_button_new_with_label("\xE2\x89\xA1");
        set_tooltip(menu_button_, "More choices for this window");
        gtk_widget_set_valign(menu_button_, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(header), menu_button_, FALSE, FALSE, 0);
        gtk_widget_set_no_show_all(status_, TRUE);
        gtk_widget_set_no_show_all(progress_, TRUE);
        gtk_widget_set_no_show_all(cancel_, TRUE);
        if (!host_.open_channels) gtk_widget_set_no_show_all(channels_, TRUE);

        paned_ = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_box_pack_start(GTK_BOX(outer), paned_, TRUE, TRUE, 0);
        // the report
        summary_view_ = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(summary_view_), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(summary_view_), FALSE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(summary_view_), GTK_WRAP_WORD_CHAR);
        add_class(summary_view_, "mono");
        summary_buffer_ = gtk_text_view_get_buffer(GTK_TEXT_VIEW(summary_view_));
        gtk_text_buffer_create_tag(summary_buffer_, "heading", "weight", PANGO_WEIGHT_BOLD, "foreground", text_colour(0x2A5C96).c_str(), nullptr);
        // a value (or a note) too long for its line goes on under its own beginning, not under the names at the left (as on Windows)
        value_tag_ = gtk_text_buffer_create_tag(summary_buffer_, "value", nullptr);
        note_tag_ = gtk_text_buffer_create_tag(summary_buffer_, "note", nullptr);
        gtk_text_buffer_create_tag(summary_buffer_, "long-word", "wrap-mode", GTK_WRAP_CHAR, nullptr);
        summary_scroll_ = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(summary_scroll_), GTK_SHADOW_IN);
        gtk_container_add(GTK_CONTAINER(summary_scroll_), summary_view_);
        gtk_paned_pack1(GTK_PANED(paned_), summary_scroll_, FALSE, FALSE);
        // the graph, the inspection box and Seek to pin
        GtkWidget* right = right_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
        graph_.reset(new WorkloadGraphWidget(model_.get(), [this] { if (alive_) sync(); }));
        gtk_box_pack_start(GTK_BOX(right), graph_->widget(), TRUE, TRUE, 0);
        GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
        build_inspection_table();
        gtk_box_pack_start(GTK_BOX(bottom), inspection_scroll_, TRUE, TRUE, 0);
        seek_ = gtk_button_new_with_label("Seek to pin");
        gtk_widget_set_valign(seek_, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(bottom), seek_, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(right), bottom, FALSE, FALSE, 0);
        gtk_paned_pack2(GTK_PANED(paned_), right, TRUE, FALSE);
        show_inspection(app::InspectionTable());
        inspection_applied_ = app::kInspectionPlaceholder;

        // menu
        menu_ = gtk_menu_new();
        mi_counts_ = gtk_check_menu_item_new_with_label("Show event counts");
        mi_overrides_ = gtk_check_menu_item_new_with_label("Include values set in Channels");
        mi_top_ = gtk_check_menu_item_new_with_label("Always on top");
        for (GtkWidget* mi : { mi_counts_, mi_overrides_, mi_top_ }) gtk_menu_shell_append(GTK_MENU_SHELL(menu_), mi);
        gtk_widget_show_all(menu_);
        connect(mi_counts_, "toggled", [this] { if (!applying_) { model_->set_show_event_counts(!model_->show_event_counts()); sync(); } });
        connect(mi_overrides_, "toggled", [this] { if (!applying_) { model_->set_project_forced_overrides(!model_->project_forced_overrides()); sync(); } });
        connect(mi_top_, "toggled", [this] {
            if (applying_) return;
            topmost_ = !topmost_;
            gtk_window_set_keep_above(GTK_WINDOW(window_), topmost_);
        });
        connect(menu_button_, "clicked", [this] {
            applying_ = true;
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi_counts_), model_->show_event_counts());
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi_overrides_), model_->project_forced_overrides());
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi_top_), topmost_);
            applying_ = false;
            gtk_menu_popup_at_widget(GTK_MENU(menu_), menu_button_, GDK_GRAVITY_SOUTH_EAST, GDK_GRAVITY_NORTH_EAST, nullptr);
        });

        // signals
        // The divider's place for a new scale is given before the window has its new size, and GTK pushes it back when the old size has no room
        // for it: it is given once more when the new size is there.
        g_signal_connect(paned_, "size-allocate", G_CALLBACK(+[](GtkWidget*, GdkRectangle* a, gpointer data) {
            AnalysisWindow* self = static_cast<AnalysisWindow*>(data);
            if (!self->alive_ || self->split_waits_width_ < 0 || a->width == self->split_waits_width_) return;
            self->split_waits_width_ = -1;
            if (!self->split_idle_)
                self->split_idle_ = g_idle_add([](gpointer d) -> gboolean {
                    AnalysisWindow* w = static_cast<AnalysisWindow*>(d);
                    w->split_idle_ = 0;
                    if (w->alive_) gtk_paned_set_position(GTK_PANED(w->paned_), w->set_split_);
                    return G_SOURCE_REMOVE;
                }, self);
        }), this);
        connect(summary_view_, "style-updated", [this] {
            if (alive_ && !settle_idle_)
                settle_idle_ = g_idle_add([](gpointer data) -> gboolean {
                    AnalysisWindow* self = static_cast<AnalysisWindow*>(data);
                    self->settle_idle_ = 0;
                    self->settle();
                    return G_SOURCE_REMOVE;
                }, this);
        });
        connect(reset_, "clicked", [this] { model_->reset_zoom(); graph_->invalidate(); sync(); });
        connect(zoom_in_, "clicked", [this] { model_->zoom_step(1); graph_->invalidate(); sync(); });
        connect(zoom_out_, "clicked", [this] { model_->zoom_step(-1); graph_->invalidate(); sync(); });
        connect(follow_, "changed", [this] {
            if (applying_) return;
            model_->set_follow(static_cast<app::FollowTarget>(gtk_combo_box_get_active(GTK_COMBO_BOX(follow_))));
            graph_->invalidate();
            sync();
        });
        connect(resolution_, "changed", [this] {
            if (applying_) return;
            model_->select_resolution(gtk_combo_box_get_active(GTK_COMBO_BOX(resolution_)));
            if (model_->custom_prompt_pending()) {
                sync();
                if (!run_custom_prompt()) model_->cancel_custom_resolution();
            }
            sync();
        });
        // GTK says "changed" only for another line than the chosen one, so after the first calculation was cancelled nothing
        // happened when the same line was picked again (Windows says it for every line picked). The open list itself says every pick.
        g_signal_connect(resolution_, "notify::popup-shown", G_CALLBACK(+[](GObject* box, GParamSpec*, gpointer data) {
            AtkObject* a = gtk_combo_box_get_popup_accessible(GTK_COMBO_BOX(box));
            GtkWidget* menu = a && GTK_IS_ACCESSIBLE(a) ? gtk_accessible_get_widget(GTK_ACCESSIBLE(a)) : nullptr;
            if (!menu || g_object_get_data(G_OBJECT(menu), "midibn-picks") || !g_signal_lookup("menu-activate", G_OBJECT_TYPE(menu))) return;
            g_object_set_data(G_OBJECT(menu), "midibn-picks", GINT_TO_POINTER(1));
            g_signal_connect(menu, "menu-activate", G_CALLBACK(+[](GtkWidget*, const gchar* path, gpointer self) {
                static_cast<AnalysisWindow*>(self)->picked(path ? static_cast<int>(g_ascii_strtoll(path, nullptr, 10)) : -1);
            }), data);
        }), this);
        connect(stats_check_, "toggled", [this] {
            if (applying_) return;
            model_->set_playback_statistics_visible(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(stats_check_)));
            graph_->invalidate();
            gtk_widget_queue_draw(graph_->widget());
            sync();
        });
        connect(channels_, "clicked", [this] { if (host_.open_channels) host_.open_channels(); });
        connect(cancel_, "clicked", [this] { model_->cancel_calculation(); sync(); });
        connect(seek_, "clicked", [this] { model_->seek_to_pin(); sync(); });
        connect_delete(window_, [this] { close(); return true; });
        connect_event(window_, "key-press-event", [this](GdkEvent* e) {
            GdkEventKey* k = reinterpret_cast<GdkEventKey*>(e);
            if (k->keyval == GDK_KEY_F1 && host_.show_help) { host_.show_help(static_cast<int>(app::HelpTopic::Analysis)); return true; }
            if (k->keyval == GDK_KEY_space && (k->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) == 0) {
                GtkWidget* focus = gtk_window_get_focus(GTK_WINDOW(window_));
                if (focus && (GTK_IS_COMBO_BOX(focus) || GTK_IS_BUTTON(focus))) return false;
                if (host_.toggle_transport) host_.toggle_transport();
                return true;
            }
            return false;
        });
    }

    // ---- the custom-resolution prompt (v1 PromptForCustomResolution)
    bool run_custom_prompt()
    {
        GtkWidget* dialog = gtk_dialog_new_with_buttons(app::kCustomResolutionTitle, GTK_WINDOW(window_), GTK_DIALOG_MODAL, "_OK", GTK_RESPONSE_OK,
            "Cancel", GTK_RESPONSE_CANCEL, nullptr);
        gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
        GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
        gtk_container_set_border_width(GTK_CONTAINER(area), 12);
        gtk_box_set_spacing(GTK_BOX(area), 8);
        const int64_t initial = model_->resolution().custom_microseconds() > 0 ? model_->resolution().custom_microseconds() : app::kCustomResolutionDefaultMicroseconds;
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* spin = gtk_spin_button_new_with_range(0.001, 86400000.0, 1.0);
        gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), 3);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), initial / 1000.0);
        gtk_entry_set_activates_default(GTK_ENTRY(spin), TRUE);
        // words, 0 and negative numbers stay in the box, so that OK can say what is wrong. GTK's own box puts the last number
        // back without a word, and OK then took that one.
        struct Typed {
            static bool number(GtkEntry* e, double& value)
            {
                const char* text = gtk_entry_get_text(e);
                char* end = nullptr;
                value = g_strtod(text, &end);
                return end != text && *end == 0 && value > 0;   // (not true for "nan")
            }
        };
        static bool keep_text;   // the box is modal: one at a time
        keep_text = false;
        g_signal_connect(spin, "input", G_CALLBACK(+[](GtkSpinButton* b, gdouble* value, gpointer) -> gint {
            keep_text = !Typed::number(GTK_ENTRY(b), *value);
            *value = std::max(0.001, std::min(86400000.0, *value));   // the least and the most the box takes
            return keep_text ? GTK_INPUT_ERROR : TRUE;
        }), nullptr);
        g_signal_connect(spin, "output", G_CALLBACK(+[](GtkSpinButton*, gpointer) -> gboolean {
            const bool keep = keep_text;
            keep_text = false;
            return keep;
        }), nullptr);
        gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_IF_VALID);
        gtk_box_pack_start(GTK_BOX(row), make_label(app::kCustomResolutionLabel), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), spin, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), make_label("ms"), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(area), row, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(area), make_label(app::kCustomResolutionNote), FALSE, FALSE, 0);
        gtk_widget_show_all(dialog);
        bool accepted = false;
        while (gtkui::run_tracked_dialog(dialog) == GTK_RESPONSE_OK) {
            gtk_spin_button_update(GTK_SPIN_BUTTON(spin));
            char text[64];
            double typed = 0;
            const bool number = Typed::number(GTK_ENTRY(spin), typed);
            g_ascii_formatd(text, sizeof(text), "%.3f", number ? gtk_spin_button_get_value(GTK_SPIN_BUTTON(spin)) : 0.0);   // 0 is refused in words
            std::string error;
            if (model_->apply_custom_resolution(text, error)) { accepted = true; break; }
            GtkWidget* box = gtk_message_dialog_new(GTK_WINDOW(dialog), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK, "%s", error.c_str());
            space_message(box);
            gtk_window_set_title(GTK_WINDOW(box), app::kCustomResolutionInvalidTitle);
            gtkui::run_tracked_dialog(box);
            gtk_widget_destroy(box);
        }
        gtk_widget_destroy(dialog);
        return accepted;
    }

    // ---- model -> controls
    void apply_summary(bool force)
    {
        const std::string& text = model_->summary_text();
        if (!force && text == summary_applied_) return;
        summary_applied_ = text;
        GtkAdjustment* v = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(summary_view_));
        const double scroll = gtk_adjustment_get_value(v);
        const std::string clean = strip_cr(text);
        gtk_text_buffer_set_text(summary_buffer_, clean.c_str(), -1);
        for (const app::SummaryHeadingSpan& span : app::find_summary_headings(text)) {
            GtkTextIter a, b;
            const long start = char_offset_for_utf16(text, span.start);
            const long end = char_offset_for_utf16(text, span.start + span.length);
            gtk_text_buffer_get_iter_at_offset(summary_buffer_, &a, static_cast<gint>(start));
            gtk_text_buffer_get_iter_at_offset(summary_buffer_, &b, static_cast<gint>(end));
            gtk_text_buffer_apply_tag_by_name(summary_buffer_, "heading", &a, &b);
        }
        indent_wrapped_values(clean);
        gtk_adjustment_set_value(v, scroll);
    }

    // the rows whose value may need more than one line. A row is a name padded to the value column; headings and tables are
    // left as they are. A file name without spaces would leave its first line empty, so it is cut where the line ends.
    void indent_wrapped_values(const std::string& text)
    {
        int line = 0;
        for (size_t start = 0; start < text.size(); ++line) {
            size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            const std::string row = text.substr(start, end - start);
            const char* tag = nullptr;
            if (row.compare(0, 2, "- ") == 0) tag = "note";
            else if (row.size() > kValueColumn && row[kValueColumn - 1] == ' ' && row[kValueColumn] != ' ') tag = "value";
            if (tag) {
                GtkTextIter a, b;
                gtk_text_buffer_get_iter_at_line(summary_buffer_, &a, line);
                b = a;
                gtk_text_iter_forward_line(&b);
                gtk_text_buffer_apply_tag_by_name(summary_buffer_, tag, &a, &b);
                size_t longest = 0;
                for (size_t from = kValueColumn; tag == std::string("value") && from < row.size();) {
                    const size_t to = std::min(row.find(' ', from), row.size());
                    longest = std::max(longest, to - from);
                    from = to + 1;
                }
                if (longest > 20) gtk_text_buffer_apply_tag_by_name(summary_buffer_, "long-word", &a, &b);
            }
            start = end + 1;
        }
    }

    // A line picked in the open Resolution list. Another line than the chosen one has been taken by "changed" already.
    void picked(int row)
    {
        if (!alive_ || applying_ || model_->has_completed_analysis() || model_->analysis_busy()) return;
        if (row != gtk_combo_box_get_active(GTK_COMBO_BOX(resolution_))) return;
        model_->select_resolution(row);
        sync();
    }

    void apply_resolution()
    {
        const app::ResolutionSelector& r = model_->resolution();
        bool keys = false;   // GTK takes the keyboard from a list while it is empty
        if (r.items() != resolution_items_) {
            resolution_items_ = r.items();
            keys = gtk_container_get_focus_child(GTK_CONTAINER(resolution_)) != nullptr;
            gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(resolution_));
            for (const std::string& s : resolution_items_) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(resolution_), s.c_str());
        }
        if (gtk_combo_box_get_active(GTK_COMBO_BOX(resolution_)) != r.selected_index()) gtk_combo_box_set_active(GTK_COMBO_BOX(resolution_), r.selected_index());
        if (keys) gtk_widget_grab_focus(resolution_);
        set_tooltip(resolution_, r.tooltip());
    }

    void update_busy_visibility()
    {
        const app::AnalysisBusyView& b = model_->busy_view();
        gtk_widget_set_visible(status_, b.status_visible);
        gtk_widget_set_visible(progress_, b.progress_visible);
        const bool keys = !b.cancel_visible && gtk_widget_is_focus(cancel_);   // a hidden button loses the keyboard, and Tab began at the top again
        gtk_widget_set_visible(cancel_, b.cancel_visible);
        if (keys) gtk_widget_grab_focus(resolution_);
    }

    void apply_busy()
    {
        const app::AnalysisBusyView& b = model_->busy_view();
        set_text(GTK_LABEL(status_), b.status_text);
        update_busy_visibility();
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_), b.progress_permille / 1000.0);
    }

    // Applies everything the model changed since the last call and re-arms the model timer.
    void sync()
    {
        if (!alive_) return;
        if (syncing_) { resync_ = true; return; }
        syncing_ = true;
        applying_ = true;
        do {
            resync_ = false;
            // Test hook for pictures taken under Xvfb, where nothing can click: MIDIBN_TEST_PIN_ANALYSIS=pin (or =counts,
            // with the event-count view) pins the middle of the graph once the first analysis is shown.
            if (!test_pin_done_ && model_->has_completed_analysis() && model_->graph().graph_area().width > 0) {
                test_pin_done_ = true;
                const char* mode = std::getenv("MIDIBN_TEST_PIN_ANALYSIS");
                if (mode && *mode) {
                    if (std::string(mode) == "counts") model_->set_show_event_counts(true);
                    const app::GraphRect plot = model_->graph().graph_area();
                    model_->graph_mouse_down(plot.x + plot.width / 3, plot.y + plot.height / 2);
                    model_->graph_mouse_up(plot.x + plot.width / 3, plot.y + plot.height / 2);
                }
            }
            if (model_->title_revision() != title_rev_) {
                title_rev_ = model_->title_revision();
                gtk_window_set_title(GTK_WINDOW(window_), shown_text(model_->title()).c_str());
            }
            if (model_->attach_revision() != attach_rev_) {
                attach_rev_ = model_->attach_revision();
                const bool on = model_->attached();
                for (GtkWidget* w : { zoom_in_, zoom_out_, reset_, follow_label_, follow_, resolution_label_, resolution_, stats_check_, channels_, status_, cancel_, summary_view_, inspection_scroll_, graph_->widget() })
                    gtk_widget_set_sensitive(w, on);
                graph_->invalidate();
            }
            if (model_->summary_revision() != summary_rev_) {
                summary_rev_ = model_->summary_revision();
                apply_summary(false);
            }
            if (model_->inspection_revision() != inspection_rev_) {
                inspection_rev_ = model_->inspection_revision();
                const std::string text = strip_cr(model_->inspection_text());
                if (text != inspection_applied_) {
                    inspection_applied_ = text;
                    show_inspection(model_->inspection_table());
                }
            }
            gtk_widget_set_sensitive(seek_, model_->attached() && model_->seek_to_pin_enabled());
            if (model_->resolution_revision() != resolution_rev_) {
                resolution_rev_ = model_->resolution_revision();
                apply_resolution();
            }
            if (model_->busy_revision() != busy_rev_) {
                busy_rev_ = model_->busy_revision();
                apply_busy();
            }
            graph_->invalidate();
        } while (resync_);
        applying_ = false;
        syncing_ = false;
        if (timer_) { g_source_remove(timer_); timer_ = 0; }
        const int wait = model_->next_wake_milliseconds();
        if (wait >= 0)
            timer_ = g_timeout_add(static_cast<guint>(std::max(wait, 1)), [](gpointer data) -> gboolean {
                AnalysisWindow* self = static_cast<AnalysisWindow*>(data);
                self->timer_ = 0;
                if (self->alive_) { self->model_->poll(); self->sync(); }
                return G_SOURCE_REMOVE;
            }, this);
    }

    // The inspection box as a table (prompt 016 step 8): a stack of the placeholder text and a grid of labels, two
    // label/value pairs per row, values bold, a thin grid and every second row shaded; the notes span the whole row.
    // The labels are created once (kTableRows rows) and only get new text.
    static const int kTableRows = 6;   // up to four rows of cells and two notes
    void build_inspection_table()
    {
        static bool cssLoaded = false;
        if (!cssLoaded) {
            cssLoaded = true;
            GtkCssProvider* css = gtk_css_provider_new();
            gtk_css_provider_load_from_data(css,
                ".inspect-cell { padding: 1px 6px; border-right: 1px solid rgba(128,128,128,0.45); border-bottom: 1px solid rgba(128,128,128,0.45); }"
                ".inspect-shade { background-color: rgba(128,128,128,0.13); }"
                ".inspect-value { font-weight: bold; }", -1, nullptr);
            gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            g_object_unref(css);
        }
        inspection_scroll_ = gtk_frame_new(nullptr);
        gtk_frame_set_shadow_type(GTK_FRAME(inspection_scroll_), GTK_SHADOW_IN);
        inspection_stack_ = gtk_stack_new();
        gtk_container_add(GTK_CONTAINER(inspection_scroll_), inspection_stack_);
        inspection_placeholder_ = gtk_label_new("");
        gtk_label_set_line_wrap(GTK_LABEL(inspection_placeholder_), TRUE);
        space_lines(inspection_placeholder_);
        gtk_label_set_xalign(GTK_LABEL(inspection_placeholder_), 0.0f);
        gtk_widget_set_valign(inspection_placeholder_, GTK_ALIGN_START);
        gtk_widget_set_margin_start(inspection_placeholder_, 6);
        gtk_widget_set_margin_end(inspection_placeholder_, 6);
        gtk_widget_set_margin_top(inspection_placeholder_, 3);
        gtk_stack_add_named(GTK_STACK(inspection_stack_), inspection_placeholder_, "placeholder");
        inspection_grid_ = gtk_grid_new();
        gtk_widget_set_valign(inspection_grid_, GTK_ALIGN_START);
        gtk_grid_set_column_homogeneous(GTK_GRID(inspection_grid_), FALSE);
        for (int row = 0; row < kTableRows; ++row) {
            for (int col = 0; col < 4; ++col) {
                GtkWidget* label = gtk_label_new("");
                gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
                gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);   // "Most simultaneous events" was cut to "Most si..." in a narrow window
                space_lines(label);
                gtk_widget_set_hexpand(label, col == 1 || col == 3);
                add_class(label, "inspect-cell");
                if (col == 1 || col == 3) add_class(label, "inspect-value");
                inspection_cells_[row][col] = label;
            }
            for (int col = 0; col < 4; ++col) gtk_grid_attach(GTK_GRID(inspection_grid_), inspection_cells_[row][col], col, row, 1, 1);
        }
        gtk_stack_add_named(GTK_STACK(inspection_stack_), inspection_grid_, "table");
        gtk_widget_show_all(inspection_stack_);
    }
    void show_inspection(const app::InspectionTable& table)
    {
        if (table.empty()) {
            gtk_label_set_text(GTK_LABEL(inspection_placeholder_), app::kInspectionPlaceholder);
            gtk_stack_set_visible_child_name(GTK_STACK(inspection_stack_), "placeholder");
            return;
        }
        const int rows = static_cast<int>((table.cells.size() + 1) / 2);
        const int notes = static_cast<int>(table.notes.size());
        for (int row = 0; row < kTableRows; ++row) {
            const bool shaded = row % 2 == 1;
            const bool isNote = row >= rows && row < rows + notes;
            const bool used = row < rows || isNote;
            for (int col = 0; col < 4; ++col) {
                GtkWidget* label = inspection_cells_[row][col];
                if (!used || (isNote && col > 0)) { gtk_widget_set_visible(label, FALSE); continue; }
                gtk_widget_set_visible(label, TRUE);
                std::string text;
                if (isNote) {
                    text = table.notes[static_cast<size_t>(row - rows)];
                } else {
                    const size_t index = static_cast<size_t>(row) * 2 + static_cast<size_t>(col / 2);
                    if (index < table.cells.size()) text = (col % 2 == 0) ? table.cells[index].label : table.cells[index].value;
                }
                gtk_label_set_text(GTK_LABEL(label), text.c_str());
                GtkStyleContext* context = gtk_widget_get_style_context(label);
                if (shaded) gtk_style_context_add_class(context, "inspect-shade"); else gtk_style_context_remove_class(context, "inspect-shade");
            }
            // a note label takes the whole row
            GtkWidget* first = inspection_cells_[row][0];
            gtk_container_child_set(GTK_CONTAINER(inspection_grid_), first, "width", isNote ? 4 : 1, nullptr);
            gtk_widget_set_hexpand(first, isNote);
        }
        gtk_stack_set_visible_child_name(GTK_STACK(inspection_stack_), "table");
    }

    CompanionHost host_;
    std::unique_ptr<app::AnalysisWindowModel> model_;
    std::unique_ptr<WorkloadGraphWidget> graph_;
    std::shared_ptr<std::atomic<AnalysisWindow*>> wake_target_;
    GtkWidget* window_ = nullptr;
    GtkWidget *zoom_in_ = nullptr, *zoom_out_ = nullptr, *reset_ = nullptr, *follow_label_ = nullptr, *follow_ = nullptr, *resolution_label_ = nullptr, *resolution_ = nullptr;
    GtkWidget *stats_check_ = nullptr, *channels_ = nullptr, *status_ = nullptr, *progress_ = nullptr, *cancel_ = nullptr, *menu_button_ = nullptr;
    GtkWidget *summary_scroll_ = nullptr, *right_ = nullptr, *outer_ = nullptr;
    GtkWidget* book_ = nullptr;   // the two tabs of a narrow screen, else none
    bool tight_ = false;          // the screen is smaller than the window's usual least size
    GtkTextTag *value_tag_ = nullptr, *note_tag_ = nullptr;
    GtkWidget *paned_ = nullptr, *summary_view_ = nullptr, *inspection_scroll_ = nullptr, *seek_ = nullptr;
    GtkWidget *inspection_stack_ = nullptr, *inspection_placeholder_ = nullptr, *inspection_grid_ = nullptr;
    GtkWidget* inspection_cells_[kTableRows][4] = {};
    GtkTextBuffer* summary_buffer_ = nullptr;
    GtkWidget *menu_ = nullptr, *mi_counts_ = nullptr, *mi_overrides_ = nullptr, *mi_top_ = nullptr;
    bool test_pin_done_ = false;
    bool alive_ = true, applying_ = false, syncing_ = false, resync_ = false, topmost_ = false;
    guint timer_ = 0, settle_idle_ = 0, split_idle_ = 0;
    int split_waits_width_ = -1;   // the width the divider's pane had when a new scale began, or -1
    bool resize_pending_ = false;
    int set_w_ = 0, set_h_ = 0, set_split_ = 0;   // what the program last gave the window and the divider
    int design_w_ = kDefaultClientWidth, design_split_ = kSplitterDistance, sized_percent_ = 100;   // the sizes of the scale they were given for
    double wide_ = 1.0, high_ = 1.0, split_part_ = 1.0;   // the user's own size, as a part of those
    uint64_t title_rev_ = 0, attach_rev_ = 0, summary_rev_ = 0, inspection_rev_ = 0, resolution_rev_ = 0, busy_rev_ = 0;
    std::string summary_applied_, inspection_applied_;
    std::vector<std::string> resolution_items_;
};

}   // namespace

std::unique_ptr<CompanionWindow> create_analysis_window(CompanionHost& host)
{
    std::unique_ptr<AnalysisWindow> window(new AnalysisWindow(host));
    if (!window->create()) return nullptr;
    return std::unique_ptr<CompanionWindow>(window.release());
}

}   // namespace gtkui
}   // namespace midibn
