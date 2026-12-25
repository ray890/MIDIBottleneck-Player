#include "main_window.h"
#include "../../synths/linux-integrated/settings_file_lock.h"
#include "settings_file.h"
#include "scrub_entry.h"   // the scrub-or-type number field

#include "midibn/app/common_values.h"   // the allowance list
#include "midibn/app/drop_text.h"   // LINUXGAPS2
#include "midibn/app/error_text.h"
#include "midibn/app/help_text.h"
#include "midibn/app/rate_model.h"
#include "midibn/app/statistics.h"
#include "midibn/app/statistics_tips.h"
#include "midibn/app/ui_mappings.h"
#include "midibn/app/ui_words.h"   // (review F3): button, menu and option names from the shared word table
#include "midibn/format/display_format.h"
#include "midibn/format/net_format.h"

#if defined(MIDIBN_HAVE_ALSA)
#include "alsa_midi_input.h"
#include "alsa_midi_output.h"
#include "alsa_seq.h"
#include <glib-unix.h>
#endif

#if defined(MIDIBN_HAVE_SONIVOX)
#include "soundfont_drop.h"   // files dropped on a number box
#include "synth_page.h"   // the built-in synth (Sonivox) output, its Synth... button and page
#if defined(MIDIBN_HAVE_FM)
#include "fm_page.h"   // "Built-in synth (FM)" window
#endif
#endif

#include <sched.h>
#include <sys/stat.h>
#include <cerrno>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

namespace midibn {
namespace gtkui {

namespace {
constexpr int kPixelFontMinWidth = 560;   // the main window's least width at 50 % with the pixel font

int64_t now_us() { return g_get_monotonic_time(); }

bool has_midi_extension(const std::string& path)
{
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot);
    for (char& ch : ext) ch = static_cast<char>(g_ascii_tolower(ch));
    return ext == ".mid" || ext == ".midi" || ext == ".rmi" || ext == ".kar" || ext == ".zip";   // a ZIP file with a MIDI file inside
}

// One physical processor core only (DD-112): count the distinct (physical id, core id) pairs of /proc/cpuinfo.
// Unknown (no file): exactly one logical processor.
bool one_physical_core()
{
    std::ifstream in("/proc/cpuinfo");
    std::set<std::string> cores;
    std::string line, physical = "0";
    int logical = 0;
    bool any = false;
    while (std::getline(in, line)) {
        if (line.compare(0, 9, "processor") == 0) ++logical;
        else if (line.compare(0, 11, "physical id") == 0) physical = line.substr(line.find(':') + 1);
        else if (line.compare(0, 7, "core id") == 0) { cores.insert(physical + "/" + line.substr(line.find(':') + 1)); any = true; }
    }
    if (any) return cores.size() == 1;
    return logical == 1;
}

int usable_processors()
{
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) return std::max(1, CPU_COUNT(&set));
    return 1;
}

std::string pressure_markup(const std::string& text, format::Rgb c)
{
    const std::string head = "<span foreground=\"" + text_colour(static_cast<unsigned>(c.r) << 16 | static_cast<unsigned>(c.g) << 8 | static_cast<unsigned>(c.b)) + "\" weight=\"bold\">";
    gchar* escaped = g_markup_escape_text(text.c_str(), -1);
    std::string out = head + escaped + "</span>";
    g_free(escaped);
    return out;
}

const int kScales[6] = { 50, 75, 100, 125, 150, 200 };

// A tree view draws its column headings into a window of its own, which gtk_widget_draw (the picture path) skips: draw the
// heading buttons of every tree view below `widget` by hand.
void draw_tree_headers(GtkWidget* root, GtkWidget* widget, cairo_t* cr)
{
    if (GTK_IS_TREE_VIEW(widget)) {
        GList* columns = gtk_tree_view_get_columns(GTK_TREE_VIEW(widget));
        gint tx = 0, ty = 0;
        gtk_widget_translate_coordinates(widget, root, 0, 0, &tx, &ty);
        cairo_save(cr);
        cairo_rectangle(cr, tx, ty, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
        cairo_clip(cr);
        for (GList* it = columns; it; it = it->next) {
            GtkWidget* button = gtk_tree_view_column_get_button(GTK_TREE_VIEW_COLUMN(it->data));
            gint x = 0, y = 0;
            if (button && gtk_widget_translate_coordinates(button, root, 0, 0, &x, &y)) {
                cairo_save(cr);
                cairo_translate(cr, x, y);
                gtk_widget_draw(button, cr);
                cairo_restore(cr);
            }
        }
        cairo_restore(cr);
        g_list_free(columns);
        return;
    }
    if (GTK_IS_CONTAINER(widget)) {
        gtk_container_forall(GTK_CONTAINER(widget), [](GtkWidget* child, gpointer data) {
            void** args = static_cast<void**>(data);
            draw_tree_headers(static_cast<GtkWidget*>(args[0]), child, static_cast<cairo_t*>(args[1]));
        }, std::array<void*, 2>{ { root, cr } }.data());
    }
}

// True when `widget` or one of its descendants is a button labelled `label` (the smoke check of the Analysis zoom buttons).
bool has_button_labelled(GtkWidget* widget, const char* label)
{
    if (GTK_IS_BUTTON(widget)) {
        const char* text = gtk_button_get_label(GTK_BUTTON(widget));
        if (text && std::strcmp(text, label) == 0) return true;
    }
    if (!GTK_IS_CONTAINER(widget)) return false;
    std::pair<const char*, bool> state(label, false);
    gtk_container_forall(GTK_CONTAINER(widget), [](GtkWidget* child, gpointer data) {
        auto* s = static_cast<std::pair<const char*, bool>*>(data);
        if (!s->second && has_button_labelled(child, s->first)) s->second = true;
    }, &state);
    return state.second;
}

// The button labelled `label` at or below `widget`, or null (the smoke check of the Channels window's Track routing button).
GtkWidget* find_button_labelled(GtkWidget* widget, const char* label)
{
    if (GTK_IS_BUTTON(widget)) {
        const char* text = gtk_button_get_label(GTK_BUTTON(widget));
        if (text && std::strcmp(text, label) == 0) return widget;
    }
    if (!GTK_IS_CONTAINER(widget)) return nullptr;
    std::pair<const char*, GtkWidget*> state(label, nullptr);
    gtk_container_forall(GTK_CONTAINER(widget), [](GtkWidget* child, gpointer data) {
        auto* s = static_cast<std::pair<const char*, GtkWidget*>*>(data);
        if (!s->second) s->second = find_button_labelled(child, s->first);
    }, &state);
    return state.second;
}

}   // namespace


// ------------------------------------------------------------------ the controls

struct MainWindow::Controls {
    GtkWidget* group[4] = {};
    GtkWidget* menu_button = nullptr;
    GtkWidget *open = nullptr, *file_label = nullptr, *info_label = nullptr, *load_status = nullptr;
    GtkWidget *progress_overall = nullptr, *progress_stage = nullptr, *load_box = nullptr;
    GtkWidget *output = nullptr, *state = nullptr, *path_status = nullptr;
    GtkWidget *queue_check = nullptr, *events_label = nullptr, *overflow_label = nullptr, *overflow = nullptr;
    GtkWidget *rate_label = nullptr, *rate = nullptr, *service_label = nullptr, *unit_label = nullptr, *din = nullptr, *slider = nullptr;
    GtkListStore* rate_store = nullptr;
    GtkWidget *timeline = nullptr, *time_label = nullptr, *play = nullptr, *stop = nullptr, *back5 = nullptr, *forward5 = nullptr;
    GtkWidget *analysis = nullptr, *reset = nullptr;
    ScrubEntry queue_value, processing_value, tempo_value;
    GtkWidget *tempo_label = nullptr, *tempo_readout = nullptr;   // tempo scale line (layout A)
    // statistics
    GtkWidget *stat_caption[8] = {}, *stat_value[8] = {}, *pressure_box = nullptr, *pressure_bar = nullptr, *pressure_label = nullptr;
    GtkWidget *synth_box = nullptr, *synth_cap[4] = {}, *synth_val[4] = {};   // black line and 2 x 2 synth rows under the playback rows
    app::SynthBrief synth_shown;
    app::StatisticsText stats;
    // menu
    GtkWidget* menu = nullptr;
    GtkWidget *mi_always_on_top = nullptr, *mi_show_processing = nullptr, *mi_show_statistics = nullptr, *mi_chase = nullptr,
              *mi_preserve = nullptr, *mi_output_paced = nullptr, *mi_few_cpu = nullptr, *mi_apply_queue = nullptr, *mi_queue_age = nullptr,
              *mi_scale_interval = nullptr, *mi_routing = nullptr;
    GtkWidget *mi_songs = nullptr, *songs_menu = nullptr;   //
    GtkWidget* live_state = nullptr;   // MIDI In (DD-233): the figures line under the output row
    GtkWidget* mi_scale[6] = {};
    bool timeline_dragging = false, slider_dragging = false;
};

namespace {
// Rows of the Rate model list: 0 None, 1 heading, 2..4 the three slowdown models, 5 heading, 6..9 the gate models.
int rate_row_for_choice(int choice) { return choice == 0 ? 0 : choice <= 3 ? choice + 1 : choice + 2; }
int rate_choice_for_row(int row)
{
    if (row == 0) return 0;
    if (row >= 2 && row <= 4) return row - 1;
    if (row >= 6 && row <= 9) return row - 2;
    return -1;
}
}   // namespace

MainWindow::MainWindow() {}

MainWindow::~MainWindow()
{
    wake_link_->window = nullptr;   // a wake still queued does nothing now
    if (smoke_timer_) g_source_remove(smoke_timer_);
    if (close_retry_id_ != 0) g_source_remove(close_retry_id_);
    if (port_watch_id_ != 0) g_source_remove(port_watch_id_);
    if (device_news_id_ != 0) g_source_remove(device_news_id_);
    if (notice_id_ != 0) g_source_remove(notice_id_);
    if (sound_lost_id_ != 0) g_source_remove(sound_lost_id_);
    controller_.reset();
}

void MainWindow::set_window_icon()
{
    // The icon name the menu entry installs (install-desktop-entry.sh). Without the menu entry the theme does not know it;
    // then the picture in the package's icons folder (next to bin/) is used, and if that is missing too GTK shows its
    // generic icon. Nothing here warns or fails.
    const char* const name = "midibottleneck-player";
    gtk_window_set_icon_name(GTK_WINDOW(window_), name);
    GtkIconTheme* theme = gtk_icon_theme_get_default();
    if (theme && gtk_icon_theme_has_icon(theme, name)) return;
    const std::string folder = program_folder();
    if (folder.empty()) return;
    const std::string picture = folder + "/../icons/midibottleneck-player-128.png";
    GError* error = nullptr;
    gtk_window_set_icon_from_file(GTK_WINDOW(window_), picture.c_str(), &error);
    if (error) g_error_free(error);
}

void MainWindow::setup_environment()
{
    files_.reset(new posix::PosixFileSystem());
    app::PlayerEnvironment env;
    env.services = std::make_shared<posix::PosixEngineServices>();
    env.files = files_.get();
    env.files_owner = files_;
#if defined(MIDIBN_HAVE_ALSA)
    // The ALSA sequencer ports of other clients take the place of the WinMM device list; the same output slot is used.
    env.list_devices = [] { return posix::AlsaMidiOutput::enumerate_devices(); };
    env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(new posix::AlsaMidiOutput()); };
#else
    env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
#endif
    // test aid (screenshots under Xvfb, where there are no MIDI ports): MIDIBN_TEST_FAKE_OUTPUTS="A;B" adds
    // output names to the list (choosing one fails to open, like an unplugged port)
    if (const char* fake = std::getenv("MIDIBN_TEST_FAKE_OUTPUTS")) {
        const std::string names = fake;
        auto listReal = env.list_devices;
        env.list_devices = [listReal, names] {
            std::vector<platform::OutputDeviceInfo> d = listReal ? listReal() : std::vector<platform::OutputDeviceInfo>();
            size_t start = 0;
            while (start <= names.size()) {
                size_t end = names.find(';', start);
                if (end == std::string::npos) end = names.size();
                if (end > start) {
                    platform::OutputDeviceInfo info;
                    info.device_id = 0x7F000000u + static_cast<uint32_t>(d.size());
                    info.name = names.substr(start, end - start);
                    d.push_back(info);
                }
                start = end + 1;
            }
            return d;
        };
    }
#if defined(MIDIBN_HAVE_SONIVOX)
    // The output "Built-in synth (Sonivox)" (integrated Sonivox, played through ALSA's sound output) joins the list; its settings are
    // remembered in synth.ini beside the settings file, and not at all when the settings are not (automated launches).
    if (options_.synth_test) SynthUi::get().use_simulated_card();
    SynthUi::get().install(env, settings_store_ != nullptr, options_.settings_path);
#endif
#if defined(MIDIBN_HAVE_ALSA)
    env.list_inputs = [] { return posix::AlsaMidiInput::enumerate_devices(); };   // MIDI In (default off, not remembered as on)
    env.create_input = [] { return std::unique_ptr<platform::MidiInput>(new posix::AlsaMidiInput()); };
#endif
    if (options_.fake_midi_in) {   // test only (--fake-midi-in): one fake keyboard that plays a note on and off every 200 ms
        struct FakeKeyboard : platform::MidiInput {
            std::atomic<int> stop{ 0 };
            std::thread thread;
            bool opened = false;
            ~FakeKeyboard() override { close(); }
            const char* backend_name() const override { return "Fake"; }
            std::vector<platform::InputDeviceInfo> enumerate() const override { return {}; }
            platform::OutputStatus open(uint32_t, platform::MidiInputSink* sink, int source) override {
                opened = true; stop = 0;
                thread = std::thread([this, sink, source] {
                    for (int n = 0; !stop.load(); ++n) {
                        sink->on_short_message(source, 0x90u | (uint32_t(60 + n % 12) << 8) | (100u << 16));
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        sink->on_short_message(source, 0x80u | (uint32_t(60 + n % 12) << 8));
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                });
                return platform::OutputStatus::success();
            }
            platform::OutputStatus close() override { stop = 1; if (thread.joinable()) thread.join(); opened = false; return platform::OutputStatus::success(); }
            bool is_open() const override { return opened; }
        };
        env.list_inputs = [] { platform::InputDeviceInfo d; d.device_id = 1; d.name = "Fake keyboard (test)"; return std::vector<platform::InputDeviceInfo>(1, d); };
        env.create_input = [] { return std::unique_ptr<platform::MidiInput>(new FakeKeyboard()); };
    }
    env.defer_device_listing = false;
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.private_bytes = [] { return static_cast<int64_t>(posix::process_memory().current_private); };
    // (REVIEW14 5): the wake holds wake_link_, never this object: a thread that outlives the window (a cancelled
    // loader, an abandoned open) finds it empty; the idle call reads it on the main thread, where the destructor empties it.
    std::shared_ptr<WakeLink> link = wake_link_;
    link->window = this;
    env.wake_ui = [link] {
        if (!link->pending.exchange(true)) {
            g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
                WakeLink* l = static_cast<std::shared_ptr<WakeLink>*>(data)->get();
                l->pending = false;
                if (l->window) l->window->handle_wake();
                return G_SOURCE_REMOVE;
            }, new std::shared_ptr<WakeLink>(link), [](gpointer data) { delete static_cast<std::shared_ptr<WakeLink>*>(data); });
        }
    };
    env.has_initial_settings = settings_store_ != nullptr;
    env.initial_settings = remembered_.settings;
    controller_.reset(new app::PlayerController(env));
    if (options_.force_large_warning) controller_->set_force_large_file_checks_for_tests(true, true);
    if (settings_store_ && !settings_store_->note().empty())
        controller_->set_settings_note(settings_store_->note().text, settings_store_->note().detail);
}

// The values to remember now: the controller's part plus the window options of the menu.
app::RememberedSettings MainWindow::current_settings() const
{
    app::RememberedSettings s = controller_->remembered_settings();
    s.always_on_top = c_ && c_->mi_always_on_top && gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(c_->mi_always_on_top));
    s.show_processing = show_processing_;
    s.show_statistics = show_statistics_;
    s.scale_percent = scale_percent_;
    s.few_cpu_yield = few_cpu_stored_;
    s.channel_preset_mode = channel_preset_mode_;
    s.channel_presets = channel_presets_;
    return s;
}

// Writes the settings file when a remembered option changed (cheap compare; nothing is written at start). A failure never
// shows a box: the first one is noted once in the file-information area and its tooltip.
void MainWindow::save_settings_if_changed()
{
    if (!settings_store_ || !controller_ || !c_) return;
    const std::string before = settings_store_->note().text;
    const bool wrote = settings_store_->save_if_changed(current_settings());
    const app::SettingsNote& copied = settings_store_->copy_note();
    if (wrote && copied.detail != settings_copy_told_) {   // LINUXGAPS2, as on Windows: a damaged file was replaced; its copy is named
        settings_copy_told_ = copied.detail;
        settings_load_note_ = settings_failure_noted_ = false;
        controller_->set_settings_note(copied.text, copied.detail);   // stays in the tooltip (and on screen while no file is loaded)
        show_notice(copied.text, copied.detail);
    }
    else if (wrote && (settings_load_note_ || settings_failure_noted_)) {   // a fresh file replaced the unreadable one, or saving works again
        settings_load_note_ = settings_failure_noted_ = false;
        controller_->set_settings_note(std::string(), std::string());
        controller_->refresh();
        apply_view(false);
    }
    else if (!wrote && !settings_failure_noted_ && !settings_store_->note().empty() && settings_store_->note().text != before) {   // as on Windows, also after a note that the file was damaged
        settings_failure_noted_ = true;
        controller_->set_settings_note(settings_store_->note().text, settings_store_->note().detail);
        controller_->refresh();
        apply_view(false);
    }
}

bool MainWindow::create(const Options& options)
{
    options_ = options;
    // Remembered settings: read once, before anything is built. Automated launches (capture, smoke, auto-close) never read
    // or write the user's file unless they name one with --settings; --no-settings turns them off for any launch.
    const bool automated = options.smoke || options.songs_check || options.auto_close_ms > 0 || !options.capture_file.empty();
    automated_run_ = automated;
    if (!options.no_settings && (!options.settings_path.empty() || !automated)) {
        settings_store_.reset(new app::SettingsStore(make_settings_io(options.settings_path)));
        remembered_ = settings_store_->load();
        settings_load_note_ = !settings_store_->note().empty();
    }
    few_cpu_stored_ = remembered_.settings.few_cpu_yield;
    channel_preset_mode_ = remembered_.settings.channel_preset_mode;
    channel_presets_ = remembered_.settings.channel_presets;
    scale_percent_ = app::clamp_ui_scale_percent(options.scale_given || !settings_store_ ? options.scale_percent : remembered_.settings.scale_percent);
    ScaleStyle::instance().set_percent(scale_percent_);
    one_core_ = options.force_one_core || one_physical_core();
    setup_environment();

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), kProductName);
    set_window_icon();
    int start_width = options.client_width > 0 ? options.client_width : app::scale_metric(790, scale_percent_);
    // with the 50 % pixel font the statistics figures need about 530 px (the normal-font width, 395 px, cut their left ends)
    if (options.client_width <= 0 && scale_percent_ == 50 && (ScaleStyle::instance(), pixel_font_available())) start_width = std::max(start_width, kPixelFontMinWidth);
    if (options.client_width <= 0 || options.sim_work_width > 0) {
        // (project decision): the work area of the monitor it opens on (the --position point's, else the primary, else the first).
        int work_width = options.sim_work_width;
        GdkDisplay* display = gdk_display_get_default();
        if (work_width <= 0 && display) {
            GdkMonitor* monitor = options.has_position ? gdk_display_get_monitor_at_point(display, options.position_x, options.position_y) : nullptr;
            if (!monitor) monitor = gdk_display_get_primary_monitor(display);
            if (!monitor && gdk_display_get_n_monitors(display) > 0) monitor = gdk_display_get_monitor(display, 0);
            GdkRectangle work = {};
            if (monitor) { gdk_monitor_get_workarea(monitor, &work); work_width = work.width; }
        }
        if (work_width > 0 && start_width > work_width * 3 / 4) start_width = work_width * 3 / 4;
    }
    start_width_ = start_width;
    gtk_window_set_default_size(GTK_WINDOW(window_), start_width, 1);
    if (options.has_position) gtk_window_move(GTK_WINDOW(window_), options.position_x, options.position_y);
    c_.reset(new Controls());
    build_controls();
    // the lists may be narrower than their longest entry (the text ends in an ellipsis), so a window can start at 75 % of a small screen.
    for (GtkWidget* combo : { c_->output, c_->overflow, c_->rate }) {
        GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(combo));
        for (GList* it = cells; it; it = it->next)
            if (GTK_IS_CELL_RENDERER_TEXT(it->data)) g_object_set(it->data, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
        if (combo == c_->output)   // at the least window width the output name showed only "..." or "B..."; keep room for about nine characters
            for (GList* it = cells; it; it = it->next)
                if (GTK_IS_CELL_RENDERER_TEXT(it->data)) g_object_set(it->data, "width-chars", 9, nullptr);
        g_list_free(cells);
    }
    build_menu();
    install_events();

    host_.controller = controller_.get();
    host_.main_window = window_;
    host_.analysis_seek = [this](int64_t us) { controller_->analysis_seek(us); after_action(); };
    host_.toggle_transport = [this] { controller_->play_clicked(); after_action(); };
    host_.open_channels = [this] { open_channels(); };
    host_.request_refresh = [this] { after_action(); };
    host_.open_routing = [this] { open_routing(); };
    host_.get_channel_presets = [this](int& mode, std::vector<std::string>& lines) { mode = channel_preset_mode_; lines = channel_presets_; };
    host_.set_channel_presets = [this](int mode, const std::vector<std::string>& lines) {
        channel_preset_mode_ = mode;
        channel_presets_ = lines;
        save_settings_if_changed();
    };
    host_.show_help = [this](int topic) { show_help(topic); };
    host_.set_help_parent = [this](GtkWidget* parent) {
        if (help_window_ && help_window_->alive()) help_window_set_parent(help_window_.get(), parent ? parent : host_.main_window);
    };

    watch_devices();
#if defined(MIDIBN_HAVE_SONIVOX)
    sound_lost_id_ = g_timeout_add(500, [](gpointer data) -> gboolean {   // also while nothing plays
        MainWindow* w = static_cast<MainWindow*>(data);
        if (!w->closing_ && !w->shutting_down_ && w->view_valid_ && w->sound_lost_shown_ != SynthUi::get().sound_lost()) w->show_live_input_text(w->last_view_);
        return G_SOURCE_CONTINUE;
    }, this);
#endif
    controller_->refresh();
    apply_view(true);
    gtk_widget_show_all(window_);
    apply_view(true);   // visibility of the conditional rows
    if (settings_store_) {   // remembered window options
        if (!remembered_.settings.show_processing) set_section_visible(true, false);
        if (!remembered_.settings.show_statistics) set_section_visible(false, false);
        if (remembered_.settings.always_on_top) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(c_->mi_always_on_top), TRUE);
    }
    // The few-processor option: offered only on a one-core PC (a Hyper-Threaded single core included) and on by default wherever it is offered (decided 2026-10-30, as on Windows);
    // a remembered choice wins.
    if (one_core_) {
        few_cpu_yield_ = app::few_cpu_effective(few_cpu_stored_, static_cast<uint32_t>(usable_processors()), true);
        controller_->engine().set_behind_yield_microseconds(few_cpu_yield_ ? 2000 : 0);
        update_menu_states();
    }
    if (options.fake_midi_in) {   // test: MIDI In on with the fake keyboard, output None (no device is opened)
        controller_->select_output(0);
        controller_->refresh_live_inputs();
        controller_->toggle_live_input_device(0);
        controller_->set_live_input_on(true);
        after_action();
    }
    if (options.settings_change) {   // test: make some changes so the saved file can be checked
        apply_scale(150, true);
        controller_->toggle_state_chase();
        after_action();
    }
    if (!options.open_file.empty()) {
        controller_->open_file(options.open_file);
        test_play_pending_ = options.play;
        after_action();
    }
    if (options.show == "help") show_help(options.help_topic);
    else if (options.show == "midi-in") open_midi_in();
#if defined(MIDIBN_HAVE_SONIVOX)
    else if (options.show == "synth") g_idle_add([](gpointer d) -> gboolean { SynthUi::get().show_page(static_cast<MainWindow*>(d)->widget()); return G_SOURCE_REMOVE; }, this);
#endif
#if defined(MIDIBN_HAVE_SONIVOX) && defined(MIDIBN_HAVE_FM)
    else if (options.show == "fm") g_idle_add([](gpointer d) -> gboolean {   // the FM window; with MIDIBN_FM_PAGE_CHECK=<folder> the scripted check runs (and quits)
        MainWindow* w = static_cast<MainWindow*>(d);
        const char* folder = std::getenv("MIDIBN_FM_PAGE_CHECK");
        if (folder && *folder) { const int rc = SynthUi::get().fm_page_check(w->widget(), folder); std::fflush(stdout); std::exit(rc); }
        SynthUi::get().show_fm_page(w->widget());
        return G_SOURCE_REMOVE; }, this);
#endif
    else if (options.show == "about") g_idle_add([](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->show_about(); return G_SOURCE_REMOVE; }, this);
    else if (!options.show.empty()) show_pending_ = options.show;   // the song-dependent windows open once the file is loaded
    if (options.auto_close_ms > 0)
        g_timeout_add(static_cast<guint>(options.auto_close_ms), [](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->quit_now(); return G_SOURCE_REMOVE; }, this);
    if (!options.capture_file.empty())
        g_timeout_add(static_cast<guint>(options.capture_after_ms), [](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->capture(); return G_SOURCE_REMOVE; }, this);
    if (options.songs_check)
        smoke_timer_ = g_timeout_add(50, [](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->songs_check_step(); return G_SOURCE_CONTINUE; }, this);
    if (options.smoke) {
        smoke_stage_since_us_ = now_us();
        smoke_timer_ = g_timeout_add(40, [](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->smoke_step(); return G_SOURCE_CONTINUE; }, this);
    }
    return true;
}

// ------------------------------------------------------------------ building

void MainWindow::build_controls()
{
    Controls& c = *c_;
    const char* titles[4] = { "File and output", "Processing model", "Playback", "Statistics" };
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(root), 6);
    gtk_container_add(GTK_CONTAINER(window_), root);
    for (int i = 0; i < 4; ++i) {
        c.group[i] = gtk_frame_new(titles[i]);
        gtk_box_pack_start(GTK_BOX(root), c.group[i], FALSE, FALSE, 0);
    }
    auto grid = [](GtkWidget* frame) {
        GtkWidget* g = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(g), 5);
        gtk_grid_set_column_spacing(GTK_GRID(g), 6);
        gtk_container_set_border_width(GTK_CONTAINER(g), 6);
        gtk_container_add(GTK_CONTAINER(frame), g);
        return g;
    };

    // ---- File and output
    GtkWidget* g1 = grid(c.group[0]);
    c.open = gtk_button_new_with_label("Open MIDI...");
    c.file_label = make_label("No file loaded");
    gtk_label_set_ellipsize(GTK_LABEL(c.file_label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(c.file_label, TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(c.file_label), 10);
    c.info_label = make_label("", 1.0f);
    gtk_label_set_justify(GTK_LABEL(c.info_label), GTK_JUSTIFY_RIGHT);
    c.menu_button = gtk_button_new_with_label("\xE2\x89\xA1");
    set_tooltip(c.menu_button, "Menu: About, Help, Application scale, and the playback options");
    gtk_grid_attach(GTK_GRID(g1), c.open, 0, 0, 1, 1);
    // one row of its own: in the grid's columns a notice got only a part of the free room and was cut
    GtkWidget* file_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(file_row), c.file_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(file_row), c.info_label, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g1), file_row, 1, 0, 3, 1);
    gtk_grid_attach(GTK_GRID(g1), c.menu_button, 4, 0, 1, 1);
    // the loading status (visible while a file loads)
    c.load_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    c.load_status = make_label("");
    gtk_label_set_ellipsize(GTK_LABEL(c.load_status), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(c.load_status, TRUE);
    GtkWidget* bars = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    c.progress_overall = gtk_progress_bar_new();
    c.progress_stage = gtk_progress_bar_new();
    gtk_box_pack_start(GTK_BOX(bars), c.progress_overall, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bars), c.progress_stage, FALSE, FALSE, 0);
    gtk_widget_set_size_request(bars, app::scale_metric(180, 100), -1);
    gtk_box_pack_start(GTK_BOX(c.load_box), c.load_status, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(c.load_box), bars, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g1), c.load_box, 0, 1, 5, 1);
    GtkWidget* output_label = make_label("MIDI output:", 1.0f);
    c.output = gtk_combo_box_text_new();
    attach_type_ahead(c.output);
    if (std::getenv("MIDIBN_TEST_POPUP_OUTPUT"))   // test aid: opens the output list after 2 s (Xvfb screenshots)
        g_timeout_add(2000, +[](gpointer w) -> gboolean { gtk_combo_box_popup(GTK_COMBO_BOX(w)); return G_SOURCE_REMOVE; }, c.output);
    gtk_widget_set_hexpand(c.output, TRUE);
    c.path_status = make_label("", 0.5f);
    gtk_label_set_ellipsize(GTK_LABEL(c.path_status), PANGO_ELLIPSIZE_END);
    c.state = make_label("Stopped", 1.0f);
    gtk_grid_attach(GTK_GRID(g1), output_label, 0, 2, 1, 1);
    // one row up to the playback state, so the list takes the free room (it ended under the file's name and cut "Built-in synth (So...")
    GtkWidget* output_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(output_row), c.output, TRUE, TRUE, 0);
#if defined(MIDIBN_HAVE_SONIVOX)
    gtk_box_pack_start(GTK_BOX(output_row), SynthUi::get().make_button(window_), FALSE, FALSE, 0);   // "Synth...", shown only while the built-in synth is the output
#endif
    gtk_box_pack_start(GTK_BOX(output_row), c.path_status, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g1), output_row, 1, 2, 3, 1);
    gtk_grid_attach(GTK_GRID(g1), c.state, 4, 2, 1, 1);
    // MIDI In figures: its own line under the output row, shown only while MIDI In is on
    c.live_state = make_label("", 1.0f);
    gtk_widget_set_no_show_all(c.live_state, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(c.live_state), PANGO_ELLIPSIZE_START);
    gtk_grid_attach(GTK_GRID(g1), c.live_state, 0, 3, 5, 1);

    // ---- Processing model
    GtkWidget* g2 = grid(c.group[1]);
    c.queue_check = gtk_check_button_new_with_label("Queue length limit:");
    c.queue_value.init(9);
    c.events_label = make_label("events");
    c.overflow_label = make_label((std::string(app::ui_word(app::UiWord::Overflow)) + ":").c_str(), 1.0f);
    c.overflow = gtk_combo_box_text_new();
    attach_type_ahead(c.overflow);
    gtk_widget_set_hexpand(c.overflow, TRUE);
    GtkWidget* queue_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(queue_row), c.queue_check, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(queue_row), c.queue_value.entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(queue_row), c.events_label, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g2), queue_row, 0, 0, 1, 1);
    GtkWidget* overflow_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(overflow_row), c.overflow_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(overflow_row), c.overflow, TRUE, TRUE, 0);
    gtk_grid_attach(GTK_GRID(g2), overflow_row, 1, 0, 1, 1);
    gtk_widget_set_hexpand(overflow_row, TRUE);

    c.rate_label = make_label("Rate model:");
    // The Rate model list: None, then the two headed groups (the headings cannot be chosen).
    c.rate_store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_BOOLEAN);
    auto add_row = [&](const char* text, bool selectable) {
        GtkTreeIter it;
        gtk_list_store_append(c.rate_store, &it);
        gtk_list_store_set(c.rate_store, &it, 0, text, 1, selectable, -1);
    };
    add_row(app::rate_choice_full_label(app::RateModelChoice::None), true);
    add_row(app::rate_slowdown_heading(false), false);
    for (int i = 1; i <= 3; ++i) add_row(app::rate_choice_full_label(static_cast<app::RateModelChoice>(i)), true);
    add_row(app::rate_gate_heading(), false);
    for (int i = 4; i <= 7; ++i) add_row(app::rate_choice_full_label(static_cast<app::RateModelChoice>(i)), true);
    c.rate = gtk_combo_box_new_with_model(GTK_TREE_MODEL(c.rate_store));
    GtkCellRenderer* renderer = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(c.rate), renderer, TRUE);
    gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(c.rate), renderer, "text", 0, "sensitive", 1, nullptr);
    gtk_combo_box_set_active(GTK_COMBO_BOX(c.rate), 0);
    attach_type_ahead(c.rate);
    c.service_label = make_label("");
    c.processing_value.init(10);
    c.unit_label = make_label("");
    c.din = gtk_button_new_with_label("5-pin DIN");
    GtkWidget* rate_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(rate_row), c.rate_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rate_row), c.rate, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rate_row), c.service_label, FALSE, FALSE, 12);
    gtk_box_pack_start(GTK_BOX(rate_row), c.processing_value.entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rate_row), c.unit_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rate_row), c.din, FALSE, FALSE, 6);
    gtk_grid_attach(GTK_GRID(g2), rate_row, 0, 1, 2, 1);
    c.slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, app::kSliderScaleMaximum, 1);
    gtk_scale_set_draw_value(GTK_SCALE(c.slider), FALSE);
    for (int m = 0; m <= app::kSliderScaleMaximum; m += 1000) gtk_scale_add_mark(GTK_SCALE(c.slider), m, GTK_POS_BOTTOM, nullptr);
    gtk_widget_set_hexpand(c.slider, TRUE);
    gtk_grid_attach(GTK_GRID(g2), c.slider, 0, 2, 2, 1);

    // ---- Playback
    GtkWidget* g3 = grid(c.group[2]);
    c.timeline = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 1);
    gtk_scale_set_draw_value(GTK_SCALE(c.timeline), FALSE);
    gtk_range_set_round_digits(GTK_RANGE(c.timeline), 0);
    gtk_range_set_increments(GTK_RANGE(c.timeline), 1, 5000000);   // where a click beside the marker steps (Shift+click, or a desktop set so) it is 5 seconds, as Page Up and Page Down; it was 10 microseconds
    gtk_widget_set_hexpand(c.timeline, TRUE);
    c.time_label = make_label("00:00.000 / 00:00.000", 1.0f);
    add_class(c.time_label, "mono");
    GtkWidget* tl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(tl), c.timeline, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(tl), c.time_label, FALSE, FALSE, 0);
    // The tempo scale line (layout A): the first line of the Playback frame.
    c.tempo_label = make_label("Tempo:");
    c.tempo_value.init(5);
    c.tempo_readout = make_label("");
    GtkWidget* tempo_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(tempo_row), c.tempo_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tempo_row), c.tempo_value.entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tempo_row), c.tempo_readout, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g3), tempo_row, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g3), tl, 0, 1, 1, 1);
    gtk_widget_set_hexpand(tl, TRUE);
    c.play = gtk_button_new_with_label("Play");
    c.stop = gtk_button_new_with_label("Stop");
    c.back5 = gtk_button_new_with_label("\xE2\x88\x92" "5 sec");
    c.forward5 = gtk_button_new_with_label("+5 sec");
    c.analysis = gtk_button_new_with_label("Analysis...");
    c.reset = gtk_button_new_with_label(app::ui_word(app::UiWord::ResetStatistics));
    set_tooltip(c.reset, "Starts the counts and highest values of the statistics again. The song plays on undisturbed.");   // as on Windows
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    for (GtkWidget* b : { c.play, c.stop, c.back5, c.forward5, c.analysis }) gtk_box_pack_start(GTK_BOX(buttons), b, FALSE, FALSE, 0);
    GtkWidget* spacer = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(buttons), spacer, TRUE, TRUE, 0);
    gtk_grid_attach(GTK_GRID(g3), buttons, 0, 2, 1, 1);
    // on a window that starts narrower than the six buttons side by side (a small screen: 75 % of its width), Reset
    // statistics gets its own line under the others (right-aligned) instead of setting the window's minimum width. Wide windows: one line.
    if (start_width_ < app::scale_metric(520, scale_percent_)) {
        gtk_widget_set_halign(c.reset, GTK_ALIGN_END);
        gtk_grid_attach(GTK_GRID(g3), c.reset, 0, 3, 1, 1);
    } else {
        gtk_box_pack_start(GTK_BOX(buttons), c.reset, FALSE, FALSE, 0);
    }

    // ---- Statistics
    GtkWidget* g4 = grid(c.group[3]);
    static const char* const kCaptions[8] = { "Timeline / output:", "Queue now / maximum:", "Maximum rate:", "Output rate:",
        "Events sent / dropped:", "Effective speed:", "Maximum lag:", "Current lag:" };
    GtkWidget* halves = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    // equal halves on normal widths; on a small screen the left half (the long timeline figure) takes what it needs.
    gtk_box_set_homogeneous(GTK_BOX(halves), start_width_ >= app::scale_metric(660, scale_percent_));
    GtkWidget* half[2];
    for (int h = 0; h < 2; ++h) {
        half[h] = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(half[h]), 4);
        gtk_grid_set_column_spacing(GTK_GRID(half[h]), 8);
        gtk_box_pack_start(GTK_BOX(halves), half[h], TRUE, TRUE, 0);
    }
    for (int i = 0; i < 8; ++i) {
        c.stat_caption[i] = make_label(kCaptions[i]);
        c.stat_value[i] = make_label("", 1.0f);
        add_class(c.stat_value[i], "mono");
        gtk_widget_set_hexpand(c.stat_value[i], TRUE);
        // no fixed minimum width (it kept the window from starting at 75 % of a small screen's width); the value keeps
        // its natural width when there is room and loses its left end (shows an ellipsis) only when the window is narrower.
        gtk_label_set_ellipsize(GTK_LABEL(c.stat_value[i]), PANGO_ELLIPSIZE_START);
        gtk_label_set_width_chars(GTK_LABEL(c.stat_value[i]), 1);
        GtkWidget* cap_box = gtk_event_box_new();
        GtkWidget* val_box = gtk_event_box_new();
        gtk_container_add(GTK_CONTAINER(cap_box), c.stat_caption[i]);
        gtk_container_add(GTK_CONTAINER(val_box), c.stat_value[i]);
        gtk_widget_set_hexpand(val_box, TRUE);
        const int row = i / 2, col = i % 2;
        gtk_grid_attach(GTK_GRID(half[col]), cap_box, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(half[col]), val_box, 1, row, 1, 1);
        if (i == 5) {   // right-click: the measurement window of the effective speed
            for (GtkWidget* box : { cap_box, val_box }) {
                gtk_widget_add_events(box, GDK_BUTTON_PRESS_MASK);
                connect_event(box, "button-press-event", [this](GdkEvent* e) {
                    GdkEventButton* b = reinterpret_cast<GdkEventButton*>(e);
                    if (b->button == 3) { show_speed_menu(e); return true; }
                    return false;
                });
            }
        }
    }
    gtk_grid_attach(GTK_GRID(g4), halves, 0, 0, 1, 1);
    gtk_widget_set_hexpand(halves, TRUE);
    // (project decision of 12-13): under the fourth playback row a 1 px black line, then 2 rows x 2 columns of synth figures in the
    // same two columns (same homogeneous halves, same caption/value layout), no heading, minimal row spacing. Hidden unless the built-in
    // Sonivox is the output.
    c.synth_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    {
        GtkWidget* black = gtk_drawing_area_new();
        gtk_widget_set_size_request(black, -1, 1);
        connect_draw(black, [](cairo_t* cr, GtkWidget* widget) {
            cairo_set_source_rgb(cr, 220.0 / 255, 220.0 / 255, 220.0 / 255);   // light grey like the Windows group frame (project decision of 12-13)
            cairo_rectangle(cr, 0, 0, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
            cairo_fill(cr);
        });
        gtk_box_pack_start(GTK_BOX(c.synth_box), black, FALSE, FALSE, 0);
        GtkWidget* halves2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_box_set_homogeneous(GTK_BOX(halves2), TRUE);
        GtkWidget* half2[2];
        for (int h = 0; h < 2; ++h) {
            half2[h] = gtk_grid_new();
            gtk_grid_set_row_spacing(GTK_GRID(half2[h]), 0);
            gtk_grid_set_column_spacing(GTK_GRID(half2[h]), 8);
            gtk_box_pack_start(GTK_BOX(halves2), half2[h], TRUE, TRUE, 0);
        }
        for (int i = 0; i < 4; ++i) {
            c.synth_cap[i] = make_label("");
            c.synth_val[i] = make_label("", 1.0f);
            add_class(c.synth_val[i], "mono");
            gtk_widget_set_hexpand(c.synth_val[i], TRUE);
            gtk_grid_attach(GTK_GRID(half2[i % 2]), c.synth_cap[i], 0, i / 2, 1, 1);
            gtk_grid_attach(GTK_GRID(half2[i % 2]), c.synth_val[i], 1, i / 2, 1, 1);
        }
        gtk_box_pack_start(GTK_BOX(c.synth_box), halves2, FALSE, FALSE, 0);
    }
    gtk_widget_set_no_show_all(c.synth_box, TRUE);
    gtk_grid_attach(GTK_GRID(g4), c.synth_box, 0, 1, 1, 1);
    c.pressure_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    c.pressure_bar = gtk_drawing_area_new();
    gtk_widget_set_size_request(c.pressure_bar, app::scale_metric(220, 100), app::scale_metric(10, 100));
    gtk_widget_set_valign(c.pressure_bar, GTK_ALIGN_CENTER);
    connect_draw(c.pressure_bar, [this](cairo_t* cr, GtkWidget* widget) {
        const app::StatisticsText& t = c_->stats;
        const int w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
        const double ratio = format::queue_pressure_ratio(t.occupied, t.limit);
        const format::Rgb bg = format::kPressureBackgroundRgb, ol = format::kPressureOutlineRgb;
        const format::Rgb fg = format::pressure_color_rgb(format::choose_pressure_color(ratio, t.overflow_pulse));
        cairo_set_source_rgb(cr, bg.r / 255.0, bg.g / 255.0, bg.b / 255.0);
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, fg.r / 255.0, fg.g / 255.0, fg.b / 255.0);
        cairo_rectangle(cr, 0, 0, std::nearbyint(w * std::min(1.0, ratio)), h);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, ol.r / 255.0, ol.g / 255.0, ol.b / 255.0);
        cairo_set_line_width(cr, 1.0);
        cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
        cairo_stroke(cr);
    });
    c.pressure_label = make_label("");
    add_class(c.pressure_label, "mono");
    gtk_box_pack_start(GTK_BOX(c.pressure_box), c.pressure_bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c.pressure_box), c.pressure_label, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g4), c.pressure_box, 0, 2, 1, 1);
    for (GtkWidget* row : { c.pressure_box, c.load_box }) {   // show_all skips such a row with all it holds, and later only the row itself is shown: its bars and text never came on the screen
        gtk_widget_show_all(row);
        gtk_widget_hide(row);
        gtk_widget_set_no_show_all(row, TRUE);
    }

    // ---- signals
    connect(c.open, "clicked", [this] {
        bool wants_dialog = false;
        controller_->open_button_clicked(wants_dialog);
        after_action();
        if (wants_dialog) choose_file();
    });
    connect(c.play, "clicked", [this] { controller_->play_clicked(); after_action(); });
    connect(c.stop, "clicked", [this] { controller_->stop_clicked(); after_action(); });
    connect(c.back5, "clicked", [this] { controller_->seek_by(-5000000); after_action(); });
    connect(c.forward5, "clicked", [this] { controller_->seek_by(5000000); after_action(); });
    connect(c.analysis, "clicked", [this] { open_analysis(); });
    connect(c.reset, "clicked", [this] { controller_->reset_statistics_clicked(); SynthUi::get().reset_peak(); after_action(); });
    connect(c.din, "clicked", [this] { controller_->din_preset(); after_action(); });
    connect(c.queue_check, "toggled", [this] {
        if (applying_view_) return;
        controller_->set_queue_limit_checked(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c_->queue_check)));
        after_action();
    });
    connect(c.output, "changed", [this] {
        if (applying_view_) return;
        controller_->select_output(gtk_combo_box_get_active(GTK_COMBO_BOX(c_->output)));
        after_action();
    });
    // the output list is read again when the user opens it (the ALSA ports of a synth started after the player show up);
    // the choice stays (devices_changed keeps the selection by name, as the Windows player does when devices come and go).
    // with GTK 3.24 a mouse click opens the list without a "button-press-event" on it or on the button inside, so the
    // press is watched by a gesture that sees it before the button does.
    GtkGesture* opening = gtk_gesture_multi_press_new(c.output);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(opening), GTK_PHASE_CAPTURE);
    g_signal_connect(opening, "pressed", G_CALLBACK(+[](GtkGestureMultiPress* g, gint, gdouble, gdouble, gpointer self) {
        if (input_frozen()) { gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED); return; }   // closing (gtk_util.h)
        static_cast<MainWindow*>(self)->reread_outputs();   // the list then opens as usual
    }), this);
    g_object_set_data_full(G_OBJECT(c.output), "midibn-opening", opening, g_object_unref);
    connect(c.output, "popup", [this] { reread_outputs(); });   // opened by the keyboard (Alt+Down)
    connect(c.overflow, "changed", [this] {
        if (applying_view_) return;
        controller_->set_overflow_selection(gtk_combo_box_get_active(GTK_COMBO_BOX(c_->overflow)));
        after_action();
    });
    connect(c.rate, "changed", [this] {
        if (applying_view_) return;
        const int choice = rate_choice_for_row(gtk_combo_box_get_active(GTK_COMBO_BOX(c_->rate)));
        if (choice >= 0) controller_->select_rate_choice(static_cast<app::RateModelChoice>(choice));
        after_action();
    });
    connect(c.slider, "value-changed", [this] {
        if (applying_view_) return;
        const int at = static_cast<int>(std::lround(gtk_range_get_value(GTK_RANGE(c_->slider))));
        if (c_->slider_dragging) controller_->drag_slider(at);   // LINUXGAPS2, as on Windows: one restart, when the drag ends
        else controller_->set_slider(at);
        after_action();
    });
    gtk_widget_add_events(c.slider, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    connect_event(c.slider, "button-press-event", [this](GdkEvent*) {
        if (gtk_widget_get_sensitive(c_->slider)) c_->slider_dragging = true;
        return false;
    });
    g_signal_connect_after(c.slider, "button-release-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
        static_cast<MainWindow*>(data)->end_slider_drag();
        return FALSE;
    }), this);
    g_signal_connect(c.slider, "grab-notify", G_CALLBACK(+[](GtkWidget*, gboolean was_grabbed, gpointer data) {   // a message took the mouse: the drag ends there
        if (!was_grabbed) static_cast<MainWindow*>(data)->end_slider_drag();
    }), this);
    // double-click (F4, Alt+Down) on a number box opens a list of common values for what it means now; a pick goes
    // through the same commit as typing the value and pressing Enter, and "Custom..." puts the caret in the box
    for (ScrubEntry* se : { &c.queue_value, &c.processing_value, &c.tempo_value }) {
        gtkui::attach_common_values(se->entry, [se] {
            gtkui::CommonList l;
            const app::NumericFieldView& v = se->view;
            if (v.common_box < 0) return l;
            l.entries = app::common_values(static_cast<app::CommonBox>(v.common_box), v.minimum, v.maximum, v.common_default, v.value);
            l.selected = app::common_index_of(l.entries, v.value);
            return l;
        }, [se](const app::CommonEntry& e) { if (se->commit) se->commit(e.value); });
    }
    // drag steps go to drag_queue_value; a drag that would restart playback does it once, at its end
    c.queue_value.commit = [this](int64_t v) {
        if (c_->queue_value.scrubbing) controller_->drag_queue_value(v);
        else controller_->set_queue_value(v);
        after_action();
    };
    c.queue_value.drag_end = [this] { controller_->end_queue_value_drag(); after_action(); };
    c.queue_value.mapper = [this](int64_t start, int64_t px) { return controller_->scrub_value(false, start, px); };
    c.processing_value.commit = [this](int64_t v) {
        if (c_->processing_value.scrubbing) controller_->drag_processing_value(v);
        else controller_->set_processing_value(v);
        after_action();
    };
    c.processing_value.drag_end = [this] { controller_->end_rate_drag(); after_action(); };
    c.tempo_value.commit = [this](int64_t v) { controller_->set_tempo_percent(static_cast<int>(v)); after_action(); };
    c.processing_value.mapper = [this](int64_t start, int64_t px) { return controller_->scrub_value(true, start, px); };

    // the timeline: a click or drag seeks when the button is released; the arrow keys, Page keys, Home and End seek at once
    gtk_widget_add_events(c.timeline, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    connect_event(c.timeline, "button-press-event", [this](GdkEvent*) {
        if (gtk_widget_get_sensitive(c_->timeline)) { c_->timeline_dragging = true; controller_->set_timeline_dragging(true); }
        return false;
    });
    g_signal_connect_after(c.timeline, "button-release-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
        MainWindow* self = static_cast<MainWindow*>(data);
        if (input_frozen()) return FALSE;   // closing (gtk_util.h); the drag's end is not sent to the controller
        if (self->c_->timeline_dragging) {
            self->c_->timeline_dragging = false;
            self->controller_->set_timeline_dragging(false);
            self->controller_->seek_to(static_cast<int64_t>(gtk_range_get_value(GTK_RANGE(self->c_->timeline))));
            self->after_action();
        }
        return FALSE;
    }), this);
    // a message that comes up during a drag takes the mouse, so the button's release never reaches the timeline: the drag ends there,
    // without a seek (the marker stood still for the rest of the song)
    g_signal_connect(c.timeline, "grab-notify", G_CALLBACK(+[](GtkWidget*, gboolean was_grabbed, gpointer data) {
        MainWindow* self = static_cast<MainWindow*>(data);
        if (was_grabbed || !self->c_ || !self->c_->timeline_dragging) return;
        self->c_->timeline_dragging = false;
        if (!input_frozen()) self->controller_->set_timeline_dragging(false);
    }), this);
    connect(c.timeline, "value-changed", [this] {
        if (c_->timeline_dragging)
            set_text(GTK_LABEL(c_->time_label), format::format_time(static_cast<int64_t>(gtk_range_get_value(GTK_RANGE(c_->timeline)))) +
                " / " + format::format_time(last_view_.duration_us));
    });
    connect_event(c.timeline, "scroll-event", [](GdkEvent*) { return true; });   // the wheel does nothing here, as before (GTK would move the marker by half a page step, with no seek)
    connect_event(c.timeline, "key-press-event", [this](GdkEvent* e) {
        GdkEventKey* k = reinterpret_cast<GdkEventKey*>(e);
        app::TimelineKey key;
        switch (plain_key(k->keyval)) {   // the number pad too
        case GDK_KEY_Home: key = app::TimelineKey::Home; break;
        case GDK_KEY_End: key = app::TimelineKey::End; break;
        case GDK_KEY_Left: key = app::TimelineKey::Left; break;
        case GDK_KEY_Right: key = app::TimelineKey::Right; break;
        case GDK_KEY_Page_Up: key = app::TimelineKey::PageUp; break;
        case GDK_KEY_Page_Down: key = app::TimelineKey::PageDown; break;
        default: return false;
        }
        const app::PlayerView& v = controller_->view();
        controller_->seek_to(app::timeline_key_target(key, v.position_us, v.duration_us));
        after_action();
        return true;
    });

    // accessible names
    struct Named { GtkWidget* w; const char* name; };
    for (const Named& n : { Named{ c.output, "MIDI output" }, Named{ c.rate, "Rate model" }, Named{ c.overflow, "Overflow policy" },
             Named{ c.slider, "Rate" }, Named{ c.timeline, "Playback position" }, Named{ c.queue_value.entry, "Queue length limit" },
             Named{ c.processing_value.entry, "Processing time per event" }, Named{ c.tempo_value.entry, "Tempo scale in percent" }, Named{ c.tempo_readout, "Tempo readout" }, Named{ c.file_label, "File name" },
             Named{ c.info_label, "File information" }, Named{ c.state, "Playback state" }, Named{ c.path_status, "Output path status" } })
        atk_object_set_name(gtk_widget_get_accessible(n.w), n.name);
}

void MainWindow::build_menu()
{
    Controls& c = *c_;
    c.menu = gtk_menu_new();
    GtkWidget* target = c.menu;   // where add() puts items: the main menu, then the "Window" and "Playback" submenus
    auto add = [&](GtkWidget* item) { gtk_menu_shell_append(GTK_MENU_SHELL(target), item); return item; };
    auto sep = [&] { add(gtk_separator_menu_item_new()); };
    auto plain = [&](const char* text, std::function<void()> fn) {
        GtkWidget* item = add(gtk_menu_item_new_with_mnemonic(text));
        connect(item, "activate", std::move(fn));
        return item;
    };
    auto check = [&](const char* text, std::function<void()> fn) {
        GtkWidget* item = add(gtk_check_menu_item_new_with_mnemonic(text));
        connect(item, "toggled", [this, fn] { if (!applying_view_) fn(); });
        return item;
    };
    plain("About MIDIBottleneck Player\xE2\x80\xA6", [this] { show_about(); });
    plain("_Help (F1)\xE2\x80\xA6", [this] { show_help(help_topic_for_focus()); });
    sep();
    c.mi_songs = add(gtk_menu_item_new_with_mnemonic(""));   // above Track routing, as on Windows; shown only while there is a choice
    c.songs_menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(c.mi_songs), c.songs_menu);
    c.mi_routing = plain("Track _routing\xE2\x80\xA6", [this] { open_routing(); });
    sep();
    GtkWidget* window_item = add(gtk_menu_item_new_with_mnemonic(("_" + std::string(app::ui_word(app::UiWord::MenuWindow))).c_str()));   // the options form two groups (the user's answer, item 6)
    GtkWidget* window_menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(window_item), window_menu);
    target = window_menu;
    c.mi_always_on_top = check("Always on top", [this] {
        gtk_window_set_keep_above(GTK_WINDOW(window_), gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(c_->mi_always_on_top)));
        save_settings_if_changed();
    });
    c.mi_show_processing = check("Show _Processing model", [this] { set_section_visible(true, !show_processing_); });
    c.mi_show_statistics = check("Show _Statistics", [this] { set_section_visible(false, !show_statistics_); });
    GtkWidget* scale_item = add(gtk_menu_item_new_with_mnemonic("Application _scale"));
    GtkWidget* scale_menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(scale_item), scale_menu);
    GSList* group = nullptr;
    for (int i = 0; i < 6; ++i) {
        char text[16];
        std::snprintf(text, sizeof(text), "%d%%", kScales[i]);
        c.mi_scale[i] = gtk_radio_menu_item_new_with_label(group, text);
        group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(c.mi_scale[i]));
        gtk_menu_shell_append(GTK_MENU_SHELL(scale_menu), c.mi_scale[i]);
        const int percent = kScales[i];
        connect(c.mi_scale[i], "toggled", [this, i, percent] {
            if (applying_view_) return;
            if (gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(c_->mi_scale[i]))) apply_scale(percent, true);
        });
    }
    target = c.menu;
    GtkWidget* playback_item = add(gtk_menu_item_new_with_mnemonic(("_" + std::string(app::ui_word(app::UiWord::MenuPlayback))).c_str()));
    GtkWidget* playback_menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(playback_item), playback_menu);
    target = playback_menu;
    if (controller_->live_input_available()) plain("MIDI _In\xE2\x80\xA6", [this] { open_midi_in(); });   // a window that stays open, as on Windows
    c.mi_chase = check(app::ui_word(app::UiWord::ChaseMidiState), [this] { controller_->toggle_state_chase(); after_action(); });
    c.mi_preserve = check(app::ui_word(app::UiWord::PreservePlaybackQueue), [this] { controller_->toggle_preserve_pause_seek(); after_action(); });
    c.mi_output_paced = check("Output-paced timeline", [this] { controller_->toggle_output_paced_timeline(); after_action(); });
    plain("Output-paced timeline allowance\xE2\x80\xA6", [this] { custom_output_paced_allowance(); });   //
    if (one_core_)   // only a PC with one physical processor core (DD-112)
        c.mi_few_cpu = check("Let other programs run while playback is behind", [this] {
            few_cpu_yield_ = !few_cpu_yield_;
            few_cpu_stored_ = few_cpu_yield_ ? 1 : 0;   // from now on the user's choice wins over the automatic default
            controller_->engine().set_behind_yield_microseconds(few_cpu_yield_ ? 2000 : 0);
            after_action();
        });
    sep();
    c.mi_apply_queue = check("Apply queue limit without slowdown", [this] { controller_->toggle_apply_queue_limit_without_slowdown(); after_action(); });
    c.mi_queue_age = check(app::ui_word(app::UiWord::QueueAgeLimitOption), [this] { controller_->toggle_queue_age_limit(); after_action(); });
    c.mi_scale_interval = check(app::ui_word(app::UiWord::ScaleNoteInterval), [this] { controller_->toggle_scale_note_interval_by_traffic(); after_action(); });
    gtk_widget_show_all(c.menu);
    rebuild_songs_menu();
    connect(c.menu_button, "clicked", [this] {
        rebuild_songs_menu();
        update_menu_states();
        gtk_menu_popup_at_widget(GTK_MENU(c_->menu), c_->menu_button, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, nullptr);
    });
}

// the songs of a ZIP file that holds several MIDI files, or of a MIDI file that holds several songs, with the
// loaded one ticked; choosing one loads it like opening a file. The list and its title are the core's (as on Windows).
void MainWindow::rebuild_songs_menu()
{
    constexpr size_t kMost = 1000;           // as many as the Windows menu lists
    Controls& c = *c_;
    GList* children = gtk_container_get_children(GTK_CONTAINER(c.songs_menu));
    for (GList* it = children; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
    g_list_free(children);
    const auto& songs = controller_->listed_songs();
    gtk_widget_set_visible(c.mi_songs, !songs.empty());
    if (songs.empty()) return;
    std::string title = controller_->listed_songs_title();
    title.insert(title.rfind(' ') + 1, "_");   // the shortcut: Z for zip, F for file
    gtk_menu_item_set_label(GTK_MENU_ITEM(c.mi_songs), title.c_str());
    for (size_t i = 0; i < songs.size() && i < kMost; ++i) {
        GtkWidget* item = gtk_check_menu_item_new_with_label(shown_text(songs[i].menu_name).c_str());
        if (songs[i].menu_name != songs[i].label) gtk_widget_set_tooltip_text(item, shown_text(songs[i].label).c_str());
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), static_cast<int>(i) == controller_->listed_song_index());
        connect(item, "activate", [this, i] { controller_->open_listed_song(static_cast<int>(i)); after_action(); });
        gtk_menu_shell_append(GTK_MENU_SHELL(c.songs_menu), item);
    }
    gtk_widget_show_all(c.songs_menu);
}

// ---- MIDI In (DD-233)

// drawn with every live update (the same adaptive display rate as the playback figures); only a changed text is set.
void MainWindow::update_synth_rows()
{
    Controls& c = *c_;
    const app::SynthBrief b = SynthUi::get().brief();
    if (b == c.synth_shown) return;
    const bool wasShown = c.synth_shown.shown;
    c.synth_shown = b;
    if (b.shown != wasShown) {   // (a no-show-all box skips show_all: lift that for the box, then show it with its children)
        if (b.shown) { gtk_widget_set_no_show_all(c.synth_box, FALSE); gtk_widget_show_all(c.synth_box); }
        else gtk_widget_hide(c.synth_box);
    }
    if (!b.shown) return;
    for (int i = 0; i < 4; ++i) {
        set_text(GTK_LABEL(c.synth_cap[i]), b.caption[i] + ":");
        gchar* esc = g_markup_escape_text(b.value[i].c_str(), -1);
        std::string markup = b.problem[i] ? "<span foreground=\"" + text_colour(0xC00000) + "\">" + esc + "</span>" : std::string(esc);
        g_free(esc);
        gtk_label_set_markup(GTK_LABEL(c.synth_val[i]), markup.c_str());
    }
}

void MainWindow::show_live_input_text(const app::PlayerView& v)
{
    if (!c_ || !c_->live_state) return;
    std::string text = v.live_input_text, tip = v.live_input_tooltip;
#if defined(MIDIBN_HAVE_SONIVOX)
    sound_lost_shown_ = SynthUi::get().sound_lost();   // as on Windows: this line says so until the sound is back
    if (sound_lost_shown_) {
        text = "Sound output stopped, retrying" + (text.empty() ? std::string() : "    " + text);
        tip = "The synth's sound output stopped because the playback device was removed or changed, so nothing can be heard. It is opened again on the "
              "current playback device about once a second; the sound comes back by itself." + (tip.empty() ? std::string() : "\n\n" + tip);
    }
    gtk_label_set_ellipsize(GTK_LABEL(c_->live_state), sound_lost_shown_ ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_START);   // too little room: the message stays
#endif
    set_text(GTK_LABEL(c_->live_state), text);
    set_tooltip(c_->live_state, tip);
    gtk_widget_set_visible(c_->live_state, !text.empty());
}

// The same device chosen as input and output: ask, default No, never refuse (Yes/No, as on Windows).
bool MainWindow::confirm_midi_in_feedback(const std::string& question)
{
    GtkWidget* dialog = gtk_message_dialog_new(GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "%s", question.c_str());
    space_message(dialog);
    gtk_window_set_title(GTK_WINDOW(dialog), "MIDI In");
    gtk_dialog_add_button(GTK_DIALOG(dialog), "_Yes", GTK_RESPONSE_YES);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "_No", GTK_RESPONSE_NO);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_NO);
    const int response = run_dialog(dialog);
    gtk_widget_destroy(dialog);
    return response == GTK_RESPONSE_YES;
}

void MainWindow::toggle_midi_in()
{
    if (controller_->live_input_on()) {
        controller_->set_live_input_on(false);
    }
    else {
        std::string question;
        if (!controller_->live_input_feedback_risk(question) || confirm_midi_in_feedback(question)) controller_->set_live_input_on(true);
    }
    after_action();
}

void MainWindow::set_midi_in_device(const std::string& name, bool ticked)
{
    controller_->set_live_input_device(name, ticked);
    std::string question;
    if (controller_->live_input_on() && controller_->live_input_feedback_risk(question) && !confirm_midi_in_feedback(question))
        controller_->set_live_input_on(false);
    save_settings_if_changed();
    after_action();
}

void MainWindow::install_events()
{
    connect_delete(window_, [this] { return on_delete(); });
    connect(window_, "destroy", [] { gtk_main_quit(); });
    connect_event(window_, "key-press-event", [this](GdkEvent* e) { return on_key(reinterpret_cast<GdkEventKey*>(e)); });
    // Drag and drop of a file
    static const GtkTargetEntry targets[] = { { const_cast<char*>("text/uri-list"), 0, 0 } };
    gtk_drag_dest_set(window_, GTK_DEST_DEFAULT_ALL, targets, 1, GDK_ACTION_COPY);
    g_signal_connect(window_, "drag-data-received", G_CALLBACK(+[](GtkWidget*, GdkDragContext* context, gint, gint, GtkSelectionData* data,
        guint, guint time, gpointer self) {
        gchar** uris = gtk_selection_data_get_uris(data);
        std::string list;
        if (uris) {
            for (int i = 0; uris[i]; ++i) list += std::string(uris[i]) + "\n";
            g_strfreev(uris);
        }
        if (!static_cast<MainWindow*>(self)->shutting_down_) static_cast<MainWindow*>(self)->open_dropped(list);   //
        gtk_drag_finish(context, TRUE, FALSE, time);
    }), this);
    gtkui::pass_on_from_typing_boxes(window_);   // a file dropped on a number box was refused
#if defined(MIDIBN_HAVE_SONIVOX)
    SynthUi::get().on_song_dropped([this](const std::string& uri_list) { if (!shutting_down_) open_dropped(uri_list); });   //
#endif
}

// ------------------------------------------------------------------ keyboard

bool MainWindow::on_key(GdkEventKey* event)
{
    if (shutting_down_) return true;   // no key reaches the player while it closes
    if (event->keyval == GDK_KEY_F1) {
        show_help(help_topic_for_focus());
        return true;
    }
    if (event->keyval == GDK_KEY_space && (event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) == 0) {
        GtkWidget* focus = gtk_window_get_focus(GTK_WINDOW(window_));
        if (focus && (GTK_IS_ENTRY(focus) || GTK_IS_BUTTON(focus) || GTK_IS_COMBO_BOX(focus))) return false;   // the focused control keeps the key
        if (controller_->view().play_enabled) {
            controller_->play_clicked();
            after_action();
        }
        return true;
    }
    return false;
}

int MainWindow::help_topic_for_focus()
{
    GtkWidget* focus = gtk_window_get_focus(GTK_WINDOW(window_));
    Controls& c = *c_;
    auto among = [&](std::initializer_list<GtkWidget*> list) {
        for (GtkWidget* w : list) if (w == focus) return true;
        return false;
    };
    if (focus == c.analysis) return static_cast<int>(app::HelpTopic::Analysis);
    if (among({ c.queue_check, c.queue_value.entry, c.overflow })) return static_cast<int>(app::HelpTopic::QueueAndOverflow);
    if (among({ c.open, c.output })) return static_cast<int>(app::HelpTopic::FileAndOutput);
    if (among({ c.rate, c.processing_value.entry, c.din, c.slider })) return static_cast<int>(app::HelpTopic::RateModel);
    if (among({ c.timeline, c.play, c.stop, c.back5, c.forward5, c.reset, c.tempo_value.entry })) return static_cast<int>(app::HelpTopic::Playback);
    return static_cast<int>(app::HelpTopic::Overview);
}

// "add the thin line"): a thin grey line in the output list's popup between the MIDI output
// devices and the built-in synth. The popup's rows keep their look and size (an inset shadow draws the line on the top
// row of pixels of the row below, inside it), and no row is added: the controller's indexes stay the same.
namespace {

const char kDividerKey[] = "midibn-divider-above";

void apply_list_dividers(GtkWidget* combo)
{
    AtkObject* acc = gtk_combo_box_get_popup_accessible(GTK_COMBO_BOX(combo));
    GtkWidget* popup = acc && GTK_IS_ACCESSIBLE(acc) ? gtk_accessible_get_widget(GTK_ACCESSIBLE(acc)) : nullptr;
    if (!popup || !GTK_IS_MENU(popup)) return;   // the list form of the popup (some themes) keeps its plain look
    const std::vector<int>* above = static_cast<const std::vector<int>*>(g_object_get_data(G_OBJECT(combo), kDividerKey));
    GList* items = gtk_container_get_children(GTK_CONTAINER(popup));
    int i = 0;
    for (GList* l = items; l; l = l->next, ++i) {
        GtkStyleContext* sc = gtk_widget_get_style_context(GTK_WIDGET(l->data));
        const bool on = above && std::find(above->begin(), above->end(), i) != above->end();
        if (on) gtk_style_context_add_class(sc, kDividerKey);
        else if (gtk_style_context_has_class(sc, kDividerKey)) gtk_style_context_remove_class(sc, kDividerKey);
    }
    g_list_free(items);
}

void set_list_dividers(GtkWidget* combo, const std::vector<int>& above)
{
    static bool cssLoaded = false;
    if (!cssLoaded) {
        cssLoaded = true;
        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css, "menuitem.midibn-divider-above { box-shadow: inset 0 1px rgba(128,128,128,0.55); }", -1, nullptr);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
    }
    g_object_set_data_full(G_OBJECT(combo), kDividerKey, new std::vector<int>(above), [](gpointer p) { delete static_cast<std::vector<int>*>(p); });
    if (!g_object_get_data(G_OBJECT(combo), "midibn-divider-hooked")) {
        g_object_set_data(G_OBJECT(combo), "midibn-divider-hooked", GINT_TO_POINTER(1));
        g_signal_connect(combo, "notify::popup-shown", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer) { apply_list_dividers(GTK_WIDGET(o)); }), nullptr);
    }
    apply_list_dividers(combo);
}

bool is_builtin_output(const std::string& name)
{
#if defined(MIDIBN_HAVE_SONIVOX)
    return name == SynthUi::output_name()
#if defined(MIDIBN_HAVE_FM)
        || name == SynthUi::fm_output_name()   // both built-in synths sit below the divider
#endif
        ;
#else
    (void)name;
    return false;
#endif
}

} // namespace

// ------------------------------------------------------------------ presentation

void MainWindow::apply_view(bool force)
{
    Controls& c = *c_;
    applying_view_ = true;
    const app::PlayerView& v = controller_->view();
    const bool first = !view_valid_ || force;
    const app::PlayerView& o = last_view_;
    auto set_time = [&] {
        if (!c.timeline_dragging) {
            gtk_range_set_range(GTK_RANGE(c.timeline), 0, static_cast<double>(std::max<int64_t>(1, v.duration_us)));
            gtk_range_set_value(GTK_RANGE(c.timeline), static_cast<double>(v.position_us));
            set_text(GTK_LABEL(c.time_label), format::format_time(v.position_us) + " / " + format::format_time(v.duration_us));
        }
    };
    auto set_pressure = [&] {   // also on the fast path; the bar moved while playing, but the text beside it kept the figures of the last full update
        const app::StatisticsText& s = v.statistics;
        if (!s.queue_limited) return;
        const format::Rgb color = format::pressure_color_rgb(format::choose_pressure_color(format::queue_pressure_ratio(s.occupied, s.limit), s.overflow_pulse));
        const std::string markup = pressure_markup(format::format_queue_pressure_text(s.virtual_queue, s.age_pressure, s.occupied, s.limit, false), color);
        if (markup != gtk_label_get_label(GTK_LABEL(c.pressure_label))) gtk_label_set_markup(GTK_LABEL(c.pressure_label), markup.c_str());
        set_tooltip(c.pressure_box, format::queue_pressure_tooltip(s.virtual_queue, s.age_pressure, s.occupied, s.limit));
    };
    // Fast path (every live update while playing): only the readouts changed.
    if (!first && v.same_controls(o)) {
        set_time();
        const int64_t t0 = now_us();
        unsigned mask = 0xFF;
        if (live_display().adapter.half_statistics() && tick_id_ != 0) mask = stats_phase_ ? 0xF0u : 0x0Fu;
        c_->stats = v.statistics;
        for (int i = 0; i < 8; ++i)
            if (mask & (1u << i)) set_text(GTK_LABEL(c.stat_value[i]), v.statistics.values[i]);
        if (mask & 0x0Fu) set_pressure();
        update_synth_rows();
        live_display().adapter.add_cost(app::DisplayCost::StatisticsInUpdate, now_us() - t0);
        if (v.state_text != o.state_text) set_text(GTK_LABEL(c.state), v.state_text);
        if (v.live_input_text != o.live_input_text) show_live_input_text(v);
        if (v.tempo_readout != o.tempo_readout) set_text(GTK_LABEL(c.tempo_readout), v.tempo_readout);
        gtk_widget_queue_draw(c.pressure_bar);
        last_view_.statistics = v.statistics;
        last_view_.position_us = v.position_us;
        last_view_.state_text = v.state_text;
        last_view_.live_input_text = v.live_input_text;
        last_view_.tempo_readout = v.tempo_readout;   // as on Windows: a return to an earlier tempo was taken as no change
        applying_view_ = false;
        return;
    }

    gtk_button_set_label(GTK_BUTTON(c.open), v.open_button_text.c_str());
    set_text(GTK_LABEL(c.file_label), v.notice.empty() ? v.file_text : v.notice);   // LINUXGAPS2: a short line has the whole width
    set_tooltip(c.file_label, v.notice.empty() ? v.file_tooltip : v.notice_tooltip);
    gtk_label_set_ellipsize(GTK_LABEL(c.file_label), v.notice.empty() ? PANGO_ELLIPSIZE_MIDDLE : PANGO_ELLIPSIZE_END);   // a sentence is cut at its end
    gtk_label_set_line_wrap(GTK_LABEL(c.file_label), !v.notice.empty());   // ... and only after two lines
    gtk_label_set_lines(GTK_LABEL(c.file_label), v.notice.empty() ? -1 : 2);
    gtk_widget_set_visible(c.info_label, v.notice.empty());
    std::string info = v.file_info;
    for (size_t p; (p = info.find('\r')) != std::string::npos;) info.erase(p, 1);
    // a note about the settings file or a list of repairs made the window wider (past the screen's edge with a long list) and left
    // only "..." of the song's name: it takes up to three lines instead. The tooltip has all of it. The usual figures stay on their line.
    const bool wraps = info.size() > 60 && (info.find(" events ") == std::string::npos || info.find("Loaded with ") != std::string::npos);
    gtk_label_set_line_wrap(GTK_LABEL(c.info_label), wraps);
    gtk_label_set_ellipsize(GTK_LABEL(c.info_label), wraps ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_NONE);
    gtk_label_set_lines(GTK_LABEL(c.info_label), wraps ? 3 : -1);
    gtk_label_set_width_chars(GTK_LABEL(c.info_label), wraps ? 30 : -1);
    gtk_label_set_max_width_chars(GTK_LABEL(c.info_label), wraps ? 56 : -1);
    set_text(GTK_LABEL(c.info_label), info);
    set_tooltip(c.info_label, v.file_info_tooltip);
    set_text(GTK_LABEL(c.load_status), v.load_status);
    set_tooltip(c.load_status, v.load_tooltip);
    set_text(GTK_LABEL(c.state), v.state_text);
    show_live_input_text(v);
    update_synth_rows();
    last_view_.live_input_text = v.live_input_text;
    set_text(GTK_LABEL(c.path_status), v.output_path_short);
    set_tooltip(c.path_status, v.output_path_tooltip.empty() ? v.output_path_text : v.output_path_tooltip);
    gtk_widget_set_visible(c.load_box, v.loading);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(c.progress_overall), v.load_overall_permille / 1000.0);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(c.progress_stage), v.load_stage_permille / 1000.0);

    if (first || v.output_items != o.output_items) {
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c.output));
        for (const std::string& item : v.output_items) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c.output), shown_text(item).c_str());
        std::vector<int> above;   // "None" (item 0) is neither a device nor a built-in synth
        for (size_t i = 2; i < v.output_items.size(); ++i)
            if (is_builtin_output(v.output_items[i]) != is_builtin_output(v.output_items[i - 1])) above.push_back(static_cast<int>(i));
        set_list_dividers(c.output, above);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(c.output), v.output_selected);
    gtk_widget_set_sensitive(c.output, v.output_enabled);
#if defined(MIDIBN_HAVE_SONIVOX)
    SynthUi::get().set_selected_output(v.output_selected >= 0 && v.output_selected < static_cast<int>(v.output_items.size()) ? v.output_items[static_cast<size_t>(v.output_selected)] : std::string());
#endif
    set_tooltip(c.output,   // it called every entry but None a port of another program or device, the built-in synths too
#if defined(MIDIBN_HAVE_SONIVOX) && defined(MIDIBN_HAVE_FM)
        "Chooses where the music is played: a MIDI port of another program or device, a built-in synth (Sonivox or FM) or None.\n"
#elif defined(MIDIBN_HAVE_SONIVOX)
        "Chooses where the music is played: a MIDI port of another program or device, the built-in synth (Sonivox) or None.\n"
#else
        "Chooses where the music is played: a MIDI port of another program or device, or None.\n"
#endif
        "None plays no sound, but the queue, the rate model and the statistics work as usual. A new choice while a song plays goes on from the same place; what was waiting is dropped and the statistics start again.");

    gtk_button_set_label(GTK_BUTTON(c.queue_check), v.queue_check_text.c_str());
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c.queue_check), v.queue_check_checked);
    gtk_widget_set_sensitive(c.queue_check, v.queue_check_enabled);
    set_tooltip(c.queue_check, v.queue_check_tooltip);
    c.queue_value.apply(v.queue_value);
    set_text(GTK_LABEL(c.events_label), v.events_label);
    set_text(GTK_LABEL(c.overflow_label), v.overflow_label);
    if (first || v.overflow_items != o.overflow_items) {
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c.overflow));
        for (const std::string& item : v.overflow_items) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c.overflow), item.c_str());
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(c.overflow), v.overflow_selected);
    gtk_widget_set_sensitive(c.overflow, v.overflow_enabled);
    set_tooltip(c.overflow, v.overflow_tooltip);

    set_text(GTK_LABEL(c.rate_label), v.rate_label);
    {
        GtkTreeIter it;
        if (gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(c.rate_store), &it, nullptr, 1))
            gtk_list_store_set(c.rate_store, &it, 0, app::rate_slowdown_heading(v.rate_forward_heading), -1);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(c.rate), rate_row_for_choice(static_cast<int>(v.rate_choice)));
    set_tooltip(c.rate, v.rate_tooltip);
    set_text(GTK_LABEL(c.service_label), v.service_value_label);
    gtk_widget_set_visible(c.service_label, !v.service_value_label.empty());
    c.processing_value.apply(v.processing_value);
    c.tempo_value.apply(v.tempo_value);
    set_text(GTK_LABEL(c.tempo_label), v.tempo_label);
    set_text(GTK_LABEL(c.tempo_readout), v.tempo_readout);
    set_tooltip(c.tempo_readout, v.tempo_value.tooltip);
    set_text(GTK_LABEL(c.unit_label), v.service_unit);
    gtk_widget_set_visible(c.unit_label, v.service_unit_visible);
    gtk_widget_set_visible(c.din, v.din_visible);
    gtk_widget_set_sensitive(c.din, v.din_enabled);
    set_tooltip(c.din, "Sets the rate to the speed of a 5-pin DIN MIDI cable (31,250 bits per second).");
    if (static_cast<int>(std::lround(gtk_range_get_value(GTK_RANGE(c.slider)))) != v.slider_value) gtk_range_set_value(GTK_RANGE(c.slider), v.slider_value);
    gtk_widget_set_sensitive(c.slider, v.slider_enabled);
    set_tooltip(c.slider, v.slider_tooltip);

    gtk_button_set_label(GTK_BUTTON(c.play), v.play_text.c_str());
    gtk_widget_set_sensitive(c.play, v.play_enabled);
    set_tooltip(c.play, v.play_tooltip);
    gtk_widget_set_sensitive(c.stop, v.stop_enabled);
    for (GtkWidget* w : { c.back5, c.forward5, c.analysis, c.timeline }) gtk_widget_set_sensitive(w, v.seek_enabled);
    set_tooltip(c.back5, "Seek back 5 seconds");
    set_tooltip(c.forward5, "Seek forward 5 seconds");
    set_time();

    c_->stats = v.statistics;
    for (int i = 0; i < 8; ++i) {
        set_text(GTK_LABEL(c.stat_value[i]), v.statistics.values[i]);
        const std::string tip = app::statistics_cell_tooltip(v.statistics, i);
        set_tooltip(c.stat_caption[i], tip);
        set_tooltip(c.stat_value[i], tip);
    }
    gtk_widget_set_visible(c.pressure_box, v.statistics.queue_limited && show_statistics_);
    if (v.statistics.queue_limited) {
        set_pressure();
        gtk_widget_queue_draw(c.pressure_bar);
    }

    last_view_ = v;
    view_valid_ = true;
    applying_view_ = false;
    update_menu_states();
}

void MainWindow::update_menu_states()
{
    if (!c_ || !c_->menu) return;
    Controls& c = *c_;
    const app::PlayerView& v = controller_->view();
    const bool was = applying_view_;
    applying_view_ = true;
    auto check = [&](GtkWidget* item, bool on, bool enabled) {
        if (!item) return;
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), on);
        gtk_widget_set_sensitive(item, enabled);
    };
    check(c.mi_show_processing, show_processing_, true);
    check(c.mi_show_statistics, show_statistics_, true);
    check(c.mi_chase, v.menu.chase_checked, v.menu.chase_enabled);
    check(c.mi_preserve, v.menu.preserve_checked, v.menu.preserve_enabled);
    check(c.mi_output_paced, v.menu.output_paced_checked, v.menu.output_paced_enabled);
    check(c.mi_few_cpu, few_cpu_yield_, true);
    check(c.mi_apply_queue, v.menu.apply_queue_limit_checked, v.menu.apply_queue_limit_enabled);
    check(c.mi_queue_age, v.menu.queue_age_checked, v.menu.queue_age_enabled);
    check(c.mi_scale_interval, v.menu.scale_interval_checked, v.menu.scale_interval_enabled);
    gtk_widget_set_sensitive(c.mi_routing, v.menu.track_routing_enabled || controller_->track_routing_available());
    for (int i = 0; i < 6; ++i) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(c.mi_scale[i]), kScales[i] == scale_percent_);
    applying_view_ = was;
}

void MainWindow::set_section_visible(bool processing, bool visible)
{
    bool& flag = processing ? show_processing_ : show_statistics_;
    if (flag == visible) return;
    flag = visible;
    GtkWidget* group = processing ? c_->group[1] : c_->group[3];
    if (!visible) {
        GtkWidget* focus = gtk_window_get_focus(GTK_WINDOW(window_));
        if (focus && gtk_widget_is_ancestor(focus, group)) gtk_widget_grab_focus(c_->open);
    }
    gtk_widget_set_visible(group, visible);
    int width = 0, height = 0;   // the size gtk_window_resize takes; the allocated width includes the shadows GTK draws itself (Wayland), so the window grew at every show or hide
    gtk_window_get_size(GTK_WINDOW(window_), &width, &height);
    gtk_window_resize(GTK_WINDOW(window_), width, 1);
    if (visible) after_action();
    else save_settings_if_changed();
}

void MainWindow::apply_scale(int percent, bool resize)
{
    percent = app::clamp_ui_scale_percent(percent);
    if (percent == scale_percent_ && !resize) return;
    int w = 0, h = 0;
    gtk_window_get_size(GTK_WINDOW(window_), &w, &h);
    const double canonical_width = w * 100.0 / std::max(1, scale_percent_);
#if defined(MIDIBN_HAVE_SONIVOX)
    gtkui::SynthUi::get().scale_changed();
#endif
    scale_percent_ = percent;
    ScaleStyle::instance().set_percent(percent);
    gtk_widget_set_size_request(gtk_widget_get_parent(c_->progress_overall), app::scale_metric(180, percent), -1);
    gtk_widget_set_size_request(c_->pressure_bar, app::scale_metric(220, percent), app::scale_metric(10, percent));
    int new_width = std::max(1, static_cast<int>(std::lround(canonical_width * percent / 100.0)));
    if (percent == 50 && (ScaleStyle::instance(), pixel_font_available())) new_width = std::max(new_width, kPixelFontMinWidth);
    if (resize) gtk_window_resize(GTK_WINDOW(window_), new_width, 1);
    update_menu_states();
    if (help_window_) help_window_->on_scale_changed();
    for (auto& w2 : analysis_windows_) w2->on_scale_changed();
    if (channels_window_) channels_window_->on_scale_changed();
    if (midi_in_window_) midi_in_window_->on_scale_changed();
    after_action();
}

void MainWindow::reread_outputs()
{
    if (closing_ || shutting_down_ || !controller_ || !c_ || applying_view_) return;
    controller_->devices_changed();
    apply_view(false);
    show_pending_messages();
}

// A MIDI device or another program's port came or went: every list is read again. As on Windows a little later, because one plug
// brings several notices; the output list waits while the user has it open (its lines would move under the pointer).
void MainWindow::device_news(guint after_ms)
{
    if (device_news_id_ != 0) g_source_remove(device_news_id_);
    device_news_id_ = g_timeout_add(after_ms, [](gpointer data) -> gboolean {
        MainWindow* w = static_cast<MainWindow*>(data);
        w->device_news_id_ = 0;
        if (w->closing_ || w->shutting_down_ || !w->controller_ || !w->c_) return G_SOURCE_REMOVE;
        gboolean open = FALSE;
        g_object_get(w->c_->output, "popup-shown", &open, nullptr);
        if (open) { w->device_news(300); return G_SOURCE_REMOVE; }
        w->controller_->live_input_devices_changed();
        w->reread_outputs();
        if (w->midi_in_window_) midi_in_window_look(w->midi_in_window_.get());
        return G_SOURCE_REMOVE;
    }, this);
}

void MainWindow::watch_devices()
{
#if defined(MIDIBN_HAVE_ALSA)
    port_watch_.reset(new posix::AlsaPortWatch());
    if (!port_watch_->open()) { port_watch_.reset(); return; }
    port_watch_id_ = g_unix_fd_add(port_watch_->fd(), static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP), [](gint, GIOCondition condition, gpointer data) -> gboolean {
        MainWindow* w = static_cast<MainWindow*>(data);
        if (w->port_watch_->changed()) w->device_news(200);
        if (condition & G_IO_IN) return G_SOURCE_CONTINUE;
        w->port_watch_id_ = 0;   // the sequencer itself is gone
        return G_SOURCE_REMOVE;
    }, this);
#endif
}

void MainWindow::after_action()
{
    if (closing_ || shutting_down_) return;
    controller_->refresh();
    apply_view(false);
    update_refresh();
    show_pending_messages();
    refresh_companions();
    save_settings_if_changed();
}

void MainWindow::show_pending_messages()
{
    std::vector<app::UiMessage> messages = controller_->take_messages();
    for (const app::UiMessage& m : messages)
        message_box(m.title, m.text, m.kind == app::UiMessage::Error ? 2 : m.kind == app::UiMessage::Warning ? 1 : 0);
}

int MainWindow::run_dialog(GtkWidget* dialog)
{
    GtkWidget* previous = modal_;
    modal_ = dialog;
    const int response = gtkui::run_tracked_dialog(dialog);
    modal_ = previous;
    return response;
}

void MainWindow::message_box(const std::string& title, const std::string& text, int kind)
{
    if (automated_run_) {   // nobody can click a box in an automated run
        ++messages_logged_;
        std::fprintf(stderr, "MIDIBottleneck message (%s): %s\n", title.c_str(), text.c_str());
        if (kind == 2 && !options_.open_file.empty() && controller_->last_load_failed() && !controller_->has_song() && exit_code_ == 0) {   // the --open file did not open (REVIEW7 2: only its load error counts): fail now
            std::fprintf(stderr, "FAIL open_file: %s did not open (%s)\n", options_.open_file.c_str(), text.c_str());
            if (options_.smoke) std::printf("SMOKE FAIL (%s did not open)\n", options_.open_file.c_str());
            exit_code_ = 1;
            g_idle_add([](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->quit_now(); return G_SOURCE_REMOVE; }, this);
        }
        return;
    }
    GtkWidget* dialog = new_message_dialog(GTK_WINDOW(window_),
        kind == 2 ? GTK_MESSAGE_ERROR : kind == 1 ? GTK_MESSAGE_WARNING : GTK_MESSAGE_INFO, text);
    gtk_window_set_title(GTK_WINDOW(dialog), title.c_str());
    run_dialog(dialog);
    gtk_widget_destroy(dialog);
}

void MainWindow::handle_wake()
{
    if (closing_ || shutting_down_) return;   // the controller is closing on its own thread
    controller_->pump();
    std::string title, heading, text;
    if (!large_dialog_open_ && controller_->large_file_decision_pending(title, heading, text)) {
        apply_view(false);
        large_dialog_open_ = true;
        const bool accepted = large_file_dialog(title, heading, text);
        large_dialog_open_ = false;
        controller_->answer_large_file(accepted);
    }
    if (test_play_pending_ && controller_->has_song() && !controller_->loading()) {
        test_play_pending_ = false;
        if (options_.select_rate >= 0) controller_->select_rate_choice(static_cast<app::RateModelChoice>(options_.select_rate));
#if defined(MIDIBN_HAVE_SONIVOX)
        if (options_.synth_test) {   // test: the built-in synth, into a simulated sound card (no sound device and no MIDI port is opened)
            const std::vector<std::string>& items = controller_->view().output_items;
            const auto it = std::find(items.begin(), items.end(), std::string(SynthUi::output_name()));
            if (it == items.end()) std::fprintf(stderr, "midibn-gtk: --output sonivox-simulated: the built-in synth is not in the output list\n");
            else {
                controller_->select_output(static_cast<int>(it - items.begin()));
                controller_->play_clicked();
            }
        } else
#endif
        {
            controller_->select_output(0);   // output None: tests never open a device
            if (controller_->output_selection() != 0) std::fprintf(stderr, "midibn-gtk: --play refused: the active output is not None\n");
            else controller_->play_clicked();
        }
    }
    if (!show_pending_.empty() && controller_->has_song() && !controller_->loading()) {
        const std::string which = show_pending_;
        show_pending_.clear();
        if (which == "analysis") open_analysis();
        else if (which == "channels") open_channels();
        else if (which == "routing") {
            if (options_.routing_f1_check)
                g_timeout_add(1200, [](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->check_routing_f1(); return G_SOURCE_REMOVE; }, this);
            g_idle_add([](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->open_routing(); return G_SOURCE_REMOVE; }, this);
        }
    }
    after_action();
}

// --songs-check: what the song menu shows, read from its own items: "title|*ticked|other", or "" while it is hidden.
std::string MainWindow::songs_menu_text() const
{
    if (!gtk_widget_get_visible(c_->mi_songs)) return std::string();
    std::string s = gtk_label_get_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(c_->mi_songs))));   // without the shortcut's underscore
    GList* items = gtk_container_get_children(GTK_CONTAINER(c_->songs_menu));
    for (GList* it = items; it; it = it->next)
        s += std::string("|") + (gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(it->data)) ? "*" : "") + gtk_menu_item_get_label(GTK_MENU_ITEM(it->data));
    g_list_free(items);
    return s;
}

void MainWindow::songs_check_step()
{
    if (controller_->loading() || !controller_->has_song()) {
        if (++songs_waited_ < 200) return;   // 10 s
        smoke_check(false, "the song did not load within 10 s");
    }
    else {
        const std::string& want = songs_stage_ == 0 ? options_.songs_expect : options_.songs_then;
        rebuild_songs_menu();
        const std::string got = songs_menu_text();
        smoke_check(got == want, "song menu: \"" + got + "\", expected \"" + want + "\"");
        if (songs_stage_ == 0 && options_.songs_choose >= 0) {
            GList* items = gtk_container_get_children(GTK_CONTAINER(c_->songs_menu));
            gpointer chosen = g_list_nth_data(items, static_cast<guint>(options_.songs_choose));
            g_list_free(items);
            smoke_check(chosen != nullptr, "the entry to choose is in the menu");
            if (chosen) {
                controller_->select_output(0);
                controller_->play_clicked();   // chosen while a song plays: it must stop and the other load
                songs_stage_ = 1;
                songs_waited_ = 0;
                gtk_menu_item_activate(GTK_MENU_ITEM(chosen));
                smoke_check(controller_->loading(), "choosing an entry starts loading");
                return;
            }
        }
        if (songs_stage_ == 1) smoke_check(controller_->view().state_text == "Stopped", "the chosen song is loaded and stopped");
    }
    std::printf("SMOKE %s\n", smoke_failures_ == 0 ? "PASS" : "FAIL");
    exit_code_ = smoke_failures_ == 0 ? 0 : 1;
    g_source_remove(smoke_timer_);
    smoke_timer_ = 0;
    quit_now();
}

// --routing-f1-check: F1 pressed in the open Track routing window must open Help above it, in a window group that the modal dialog does not block.
void MainWindow::check_routing_f1()
{
    int failures = 0;
    auto check = [&](bool ok, const char* what) { std::printf("ROUTING-F1 %s: %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++failures; };
    check(routing_window_ != nullptr, "the Track routing window is open");
    if (routing_window_) {
        GdkEvent* event = gdk_event_new(GDK_KEY_PRESS);
        event->key.window = gtk_widget_get_window(routing_window_);
        g_object_ref(event->key.window);
        event->key.keyval = GDK_KEY_F1;
        event->key.send_event = TRUE;
        event->key.time = GDK_CURRENT_TIME;
        gboolean handled = FALSE;
        g_signal_emit_by_name(routing_window_, "key-press-event", event, &handled);
        gdk_event_free(event);
        check(handled == TRUE, "F1 is handled by the routing window");
        check(help_window_ && help_window_->alive(), "Help window opened");
        if (help_window_ && help_window_->alive()) {
            GtkWidget* help = help_window_->widget();
            check(gtk_window_get_transient_for(GTK_WINDOW(help)) == GTK_WINDOW(routing_window_), "Help sits above the routing window");
            check(gtk_window_get_group(GTK_WINDOW(help)) != gtk_window_get_group(GTK_WINDOW(routing_window_)), "Help is in its own window group (not blocked by the modal window)");
            check(!gtk_window_get_modal(GTK_WINDOW(help)) && gtk_widget_get_visible(help), "Help is visible and not itself modal");
        }
    }
    std::printf("ROUTING-F1 %s\n", failures == 0 ? "PASS" : "FAIL");
    if (failures != 0) exit_code_ = 1;
    quit_now();
}

void MainWindow::choose_file()
{
    GtkWidget* dialog = gtk_file_chooser_dialog_new("Open Standard MIDI File", GTK_WINDOW(window_), GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    GtkFileFilter* midi = gtk_file_filter_new();
    gtk_file_filter_set_name(midi, "MIDI files (*.mid;*.midi;*.kar;*.rmi;*.zip)");
    // by the name's ending in any spelling, as Windows lists them (patterns know only the spellings given: "Song.Mid" was not listed)
    gtk_file_filter_add_custom(midi, GTK_FILE_FILTER_DISPLAY_NAME, +[](const GtkFileFilterInfo* info, gpointer) -> gboolean {
        return info->display_name && has_midi_extension(info->display_name);
    }, nullptr, nullptr);
    GtkFileFilter* all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files (*)");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), midi);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);
    // The folder used last, as Windows' own dialog; kept between starts beside the settings.
    if (last_folder_.empty() && settings_store_) last_folder_ = read_last_folder(options_.settings_path);
    if (!last_folder_.empty() && g_file_test(last_folder_.c_str(), G_FILE_TEST_IS_DIR))
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), last_folder_.c_str());
    if (run_dialog(dialog) == GTK_RESPONSE_ACCEPT) {
        gchar* name = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (name) {
            gchar* folder = g_path_get_dirname(name);
            if (last_folder_ != folder) {
                last_folder_ = folder;
                if (settings_store_) write_last_folder(options_.settings_path, last_folder_);
            }
            g_free(folder);
            controller_->open_file(name);
            g_free(name);
        }
    }
    gtk_widget_destroy(dialog);
    after_action();
}

void MainWindow::end_slider_drag()
{
    if (!c_ || !c_->slider_dragging) return;
    c_->slider_dragging = false;
    if (input_frozen()) return;   // closing (gtk_util.h)
    controller_->end_rate_drag();
    after_action();
}

// LINUXGAPS2, as on Windows: a short line in place of the file name, for PlayerController::kNoticeMicroseconds.
void MainWindow::show_notice(const std::string& text, const std::string& detail)
{
    controller_->show_notice(text, detail);
    controller_->refresh();
    apply_view(false);
    if (notice_id_ != 0) g_source_remove(notice_id_);
    notice_id_ = g_timeout_add(static_cast<guint>(app::PlayerController::kNoticeMicroseconds / 1000 + 100), [](gpointer data) -> gboolean {
        MainWindow* self = static_cast<MainWindow*>(data);
        self->notice_id_ = 0;
        self->after_action();
        return G_SOURCE_REMOVE;
    }, this);
}

void MainWindow::open_dropped(const std::string& uri_list)
{
    if (modal_ || routing_window_ || gtkui::tracked_modal_dialog()) return;   // a question or the Track routing window is open and belongs to the present song
    std::vector<std::string> uris;
    std::istringstream in(uri_list);
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) uris.push_back(line);
    }
    gchar* path = uris.size() == 1 ? g_filename_from_uri(uris[0].c_str(), nullptr, nullptr) : nullptr;
    const std::string file = path ? path : "";
    g_free(path);
    // LINUXGAPS2, as on Windows: what cannot be opened is said, where before nothing happened; the song that is loaded stays
    struct stat info;
    const int code = file.empty() || ::stat(file.c_str(), &info) == 0 ? 0 : errno;
    const bool there = !file.empty() && code == 0;
    const app::DropNotice notice = app::drop_notice(uris.size() > 1 ? uris.size() : file.empty() ? 0 : 1, file, there && S_ISDIR(info.st_mode));
    if (!notice.text.empty()) show_notice(notice.text, notice.detail);
    else if (!there) show_notice(app::open_problem_text(app::open_problem_of_code(false, static_cast<unsigned long>(code))),
        file + "\nError " + std::to_string(code) + " (" + std::strerror(code) + ")");
    else if (!S_ISREG(info.st_mode)) show_notice(app::open_problem_text(app::OpenProblem::Other), file);   // a pipe or a device: opening it could wait for ever
    else {
        controller_->open_file(file);
        after_action();
    }
}

// ------------------------------------------------------------------ dialogs

bool MainWindow::large_file_dialog(const std::string& title, const std::string& heading, const std::string& text)
{
    GtkWidget* dialog = gtk_dialog_new_with_buttons(title.c_str(), GTK_WINDOW(window_), GTK_DIALOG_MODAL, "_Continue", GTK_RESPONSE_OK,
        "Cancel", GTK_RESPONSE_CANCEL, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 14);
    gtk_box_set_spacing(GTK_BOX(area), 6);
    // LINPICS: every line asks for the same width. A wrapped text without one makes GTK keep room for its narrowest form: half the box was empty.
    int chars = 40;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) chars = std::max(chars, static_cast<int>(std::min<size_t>(80, line.size())));
    auto add_label = [&](const std::string& s, bool bold) {
        GtkWidget* l = make_label("");
        wrap_text(l, chars);
        gtk_label_set_width_chars(GTK_LABEL(l), chars);
        gtk_label_set_selectable(GTK_LABEL(l), FALSE);
        if (bold) {
            gchar* e = g_markup_escape_text(s.c_str(), -1);
            gchar* m = g_strdup_printf("<b>%s</b>", e);
            gtk_label_set_markup(GTK_LABEL(l), m);
            g_free(e);
            g_free(m);
        }
        else gtk_label_set_text(GTK_LABEL(l), s.c_str());
        gtk_box_pack_start(GTK_BOX(area), l, FALSE, FALSE, 0);
    };
    add_label(heading, true);
    // The message line by line: the estimated memory goes on its own bold line and the 32-bit warning is bold (DD-105).
    const std::string memory_label = "Estimated memory while the MIDI is open: ";
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, memory_label.size(), memory_label) == 0) {
            add_label(memory_label.substr(0, memory_label.size() - 1), false);
            add_label(line.substr(memory_label.size()), true);
        }
        else if (line.empty()) add_label(" ", false);
        else add_label(line, line.compare(0, 11, "32-bit warn") == 0);
    }
    gtk_widget_show_all(dialog);
    const bool accepted = run_dialog(dialog) == GTK_RESPONSE_OK;
    gtk_widget_destroy(dialog);
    return accepted;
}

void MainWindow::show_speed_menu(GdkEvent* event)
{
    GtkWidget* menu = gtk_menu_new();
    const int64_t current = controller_->effective_speed_window();
    for (const app::SpeedWindowPreset& preset : app::speed_window_presets()) {
        // single items drawn as radio marks, not a radio group: marking the window in use un-marked the group's first item, whose
        // "activate" handler then set the measurement to "Instantaneous" when the menu was only opened
        GtkWidget* item = gtk_check_menu_item_new_with_label(preset.caption);
        gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(item), TRUE);
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), preset.microseconds == current);
        const int64_t us = preset.microseconds;
        connect(item, "activate", [this, us] { controller_->set_effective_speed_window(us); after_action(); });
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    bool is_custom = true;   // a window that is not one of the presets is marked as the custom one
    for (const app::SpeedWindowPreset& preset : app::speed_window_presets()) if (preset.microseconds == current) is_custom = false;
    GtkWidget* custom = nullptr;
    if (is_custom) {
        custom = gtk_check_menu_item_new_with_label(("Custom (" + last_view_.statistics.speed_window_description + ")...").c_str());
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(custom), TRUE);
    }
    else custom = gtk_menu_item_new_with_label("Custom...");
    connect(custom, "activate", [this] { custom_speed_window(); });
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), custom);
    gtk_widget_show_all(menu);
    g_signal_connect(menu, "selection-done", G_CALLBACK(+[](GtkMenuShell* m, gpointer) { g_idle_add([](gpointer w) -> gboolean { gtk_widget_destroy(GTK_WIDGET(w)); return G_SOURCE_REMOVE; }, m); }), nullptr);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), event);
}

void MainWindow::custom_speed_window()
{
    GtkWidget* dialog = gtk_dialog_new_with_buttons("Effective playback speed window", GTK_WINDOW(window_), GTK_DIALOG_MODAL, "_OK", GTK_RESPONSE_OK,
        "Cancel", GTK_RESPONSE_CANCEL, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    gtk_box_set_spacing(GTK_BOX(area), 12);   // the buttons touched the number box
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* spin = gtk_spin_button_new_with_range(app::kSpeedWindowDialogMinimumMs, app::kSpeedWindowDialogMaximumMs, app::kSpeedWindowDialogIncrementMs);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), 3);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), app::speed_window_dialog_initial_ms(controller_->effective_speed_window()));
    gtk_entry_set_activates_default(GTK_ENTRY(spin), TRUE);
    gtk_box_pack_start(GTK_BOX(row), make_label("Measurement window:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), make_label("ms"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), row, FALSE, FALSE, 0);
    gtk_widget_show_all(dialog);
    if (run_dialog(dialog) == GTK_RESPONSE_OK) {
        gtk_spin_button_update(GTK_SPIN_BUTTON(spin));
        controller_->set_effective_speed_window(app::speed_window_from_dialog_ms(gtk_spin_button_get_value(GTK_SPIN_BUTTON(spin))));
        after_action();
    }
    gtk_widget_destroy(dialog);
}

// the Output-paced timeline allowance, a plain dialog (the Windows player has a tool window): a number box in
// milliseconds (type or use the arrows, 0 to 1,000 ms, one decimal) and the common values 0 (None), 5, 10, 20, 50 and 100 ms.
void MainWindow::custom_output_paced_allowance()
{
    GtkWidget* dialog = gtk_dialog_new_with_buttons("Output-paced timeline allowance", GTK_WINDOW(window_), GTK_DIALOG_MODAL, "_OK", GTK_RESPONSE_OK,
        "Cancel", GTK_RESPONSE_CANCEL, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    gtk_box_set_spacing(GTK_BOX(area), 8);
    const double maxMs = engine::EngineCore::kMaximumOutputPacedAllowanceMicroseconds / 1000.0;
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* spin = gtk_spin_button_new_with_range(0.0, maxMs, 1.0);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), controller_->output_paced_allowance_us() / 1000.0);
    gtk_entry_set_activates_default(GTK_ENTRY(spin), TRUE);
    GtkWidget* common = gtk_combo_box_text_new();
    const std::vector<app::CommonEntry> entries = app::common_values(app::CommonBox::OutputPacedAllowanceUs, 0,
        engine::EngineCore::kMaximumOutputPacedAllowanceMicroseconds, app::kDefaultOutputPacedAllowanceUs, controller_->output_paced_allowance_us());
    for (const app::CommonEntry& e : entries) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(common), e.label.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(common), app::common_index_of(entries, controller_->output_paced_allowance_us()));
    connect(common, "changed", [common, spin, entries] {
        const int i = gtk_combo_box_get_active(GTK_COMBO_BOX(common));
        if (i >= 0 && i < static_cast<int>(entries.size())) gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), entries[static_cast<size_t>(i)].value / 1000.0);
    });
    gtk_box_pack_start(GTK_BOX(row), make_label("Allowance:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), make_label("ms"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), make_label("Common values:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), common, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), row, FALSE, FALSE, 0);
    // (project decision of 12-17: the "Output-paced timeline" UI is still verbose): the same short line as Windows
    GtkWidget* hint = make_label("How late notes may get before the song waits. None: the song waits every time something is sent.");
    wrap_text(hint, 60);
    gtk_box_pack_start(GTK_BOX(area), hint, FALSE, FALSE, 0);
    gtk_widget_show_all(dialog);
    if (run_dialog(dialog) == GTK_RESPONSE_OK) {
        gtk_spin_button_update(GTK_SPIN_BUTTON(spin));
        controller_->set_output_paced_allowance_us(static_cast<int64_t>(gtk_spin_button_get_value(GTK_SPIN_BUTTON(spin)) * 1000.0 + 0.5));
        after_action();
    }
    gtk_widget_destroy(dialog);
}

void MainWindow::show_about()
{
    GtkWidget* dialog = gtk_dialog_new_with_buttons("About MIDIBottleneck Player", GTK_WINDOW(window_), GTK_DIALOG_MODAL, "_OK", GTK_RESPONSE_OK, nullptr);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 18);
    gtk_box_set_spacing(GTK_BOX(area), 8);
    GtkWidget* name = make_label("");
    gtk_label_set_markup(GTK_LABEL(name), "<b>MIDIBottleneck Player</b>");
    gtk_box_pack_start(GTK_BOX(area), name, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), make_label("Release 3.0.0  \xE2\x80\xA2  version 3.0.0.0"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), make_label("A MIDI workload, queue, timing, and bottleneck laboratory."), FALSE, FALSE, 0);
    // (project decision of 11-20): a link to the GitHub repository
    GtkWidget* source = gtk_link_button_new_with_label("https://github.com/ray890/MIDIBottleneck-Player", "Source code: https://github.com/ray890/MIDIBottleneck-Player");
    gtk_widget_set_halign(source, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(area), source, FALSE, FALSE, 0);
#if defined(MIDIBN_HAVE_SONIVOX)
    gtk_box_pack_start(GTK_BOX(area), make_label("Includes the Sonivox synthesizer (Apache License 2.0) and an FM synthesizer (GPL version 3)."), FALSE, FALSE, 0);
    GtkWidget* licences = gtk_button_new_with_label("Licences\xE2\x80\xA6");
    gtk_widget_set_halign(licences, GTK_ALIGN_START);
    connect(licences, "clicked", [this, dialog] { SynthUi::show_licences(dialog); });
    gtk_box_pack_start(GTK_BOX(area), licences, FALSE, FALSE, 0);

#endif
    gtk_widget_show_all(dialog);
    run_dialog(dialog);
    gtk_widget_destroy(dialog);
}

// ------------------------------------------------------------------ Help and the companion windows

void MainWindow::show_help(int topic)
{
    if (help_window_ && help_window_->alive()) {
        help_window_select(help_window_.get(), topic);
        return;
    }
    help_window_ = create_help_window(host_, topic);
}

void MainWindow::refresh_companions()
{
    for (size_t i = analysis_windows_.size(); i > 0; --i)
        if (!analysis_windows_[i - 1]->alive()) analysis_windows_.erase(analysis_windows_.begin() + static_cast<long>(i - 1));
    if (channels_window_ && !channels_window_->alive()) channels_window_.reset();
    for (auto& w : analysis_windows_) w->on_refresh();
    if (channels_window_) channels_window_->on_refresh();
    if (midi_in_window_ && !midi_in_window_->alive()) midi_in_window_.reset();
    if (midi_in_window_) midi_in_window_->on_refresh();
}

void MainWindow::close_companions()
{
    for (auto& w : analysis_windows_) w->close();
    if (channels_window_) channels_window_->close();
    if (help_window_) help_window_->close();
    if (midi_in_window_) midi_in_window_->close();
    midi_in_window_.reset();
    analysis_windows_.clear();
    channels_window_.reset();
    help_window_.reset();
#if defined(MIDIBN_HAVE_SONIVOX)
    SynthUi::get().close_page();
#endif
}

// ------------------------------------------------------------------ live updates paced by GTK's frame clock

void MainWindow::update_refresh()
{
    const bool need = controller_->needs_periodic_refresh();
    if (need && tick_id_ == 0) {
        tick_id_ = gtk_widget_add_tick_callback(window_, [](GtkWidget*, GdkFrameClock* clock, gpointer data) -> gboolean {
            return static_cast<MainWindow*>(data)->on_tick(clock) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        }, this, nullptr);
        // the shared feeder (midibn/app/display_adapter.h) holds the measuring window, the screen's rate, the ladder
        // and the tier; the options name what the Linux player did by hand before, so that nothing changed with the switch.
        LiveDisplay& live = live_display();
        if (!display_configured_) {
            display_configured_ = true;
            app::DisplayAdapterOptions o;
            o.ticks_per_second = 1000000;
            o.processors = usable_processors();   // the same rule as Windows (018 design A, C)
            o.fixed_tier = options_.display_fixed_tier;
            o.adaptive = options_.adaptive_display;
            o.count_screen_rate = true;      // the frame-clock ticks counted over the window (every tick counts, also the skipped ones)
            o.clamp_update_cost = true;
            o.cap_from_last_update = true;
            o.keep_tier_on_new_run = true;
            live.adapter.configure(o);
        }
        live.adapter.begin_run(now_us());
        live.running = true;
        GdkFrameClock* clock = gtk_widget_get_frame_clock(window_);
        if (clock && !paint_hooked_) {
            paint_hooked_ = true;
            g_signal_connect(clock, "layout", G_CALLBACK(+[](GdkFrameClock*, gpointer d) { static_cast<MainWindow*>(d)->layout_mark_us_ = now_us(); }), this);
            g_signal_connect(clock, "after-paint", G_CALLBACK(+[](GdkFrameClock*, gpointer d) {
                MainWindow* self = static_cast<MainWindow*>(d);
                if (self->layout_mark_us_ != 0 && self->tick_id_ != 0)
                    live_display().adapter.add_cost(app::DisplayCost::Moving, now_us() - self->layout_mark_us_);
                self->layout_mark_us_ = 0;
            }), this);
        }
    }
}

bool MainWindow::on_tick(GdkFrameClock* clock)
{
    if (shutting_down_) { tick_id_ = 0; return false; }   // (the callback ends)
    LiveDisplay& live = live_display();
    if (!controller_->needs_periodic_refresh()) {
        tick_id_ = 0;
        live.running = false;
        controller_->refresh();   // final sample
        apply_view(false);
        refresh_companions();
        return false;
    }
    const int64_t frame_us = clock ? gdk_frame_clock_get_frame_time(clock) : now_us();
    // The tier's update rate is a cap on the frame rate: frames that come too soon are skipped (the adapter decides).
    const int before = live.adapter.tier_changes();
    const bool draw = live.adapter.frame(frame_us);
    note_tier_change(before);
    if (!fixed_tier_noted_ && options_.display_fixed_tier >= 0) {
        // As before the adapter: the test switch's tier is logged once, also when it is tier 0 (no change for the adapter).
        fixed_tier_noted_ = true;
        if (live.adapter.tier_changes() == before) {
            app::DisplayTierChange c;
            c.from = c.to = live.adapter.tier();
            c.rate = live.adapter.rate_hz();
            c.half_statistics = live.adapter.half_statistics();
            std::snprintf(c.why, sizeof(c.why), "%s", "fixed by test switch");
            log_tier_change(c);
        }
    }
    if (!draw) {
        adapt_display(now_us(), false);
        return tick_id_ != 0;
    }
    refresh_tick();
    return tick_id_ != 0;
}

void MainWindow::refresh_tick()
{
    const int64_t start = now_us();
    stats_phase_ ^= 1u;
    controller_->refresh();
    apply_view(false);
    show_pending_messages();
    refresh_companions();
    live_display().update_pages(start);   // (project decision of 12-07): the synth pages, on the same frames, inside the same measured update
    const int64_t end = now_us();
    live_display().adapter.add_cost(app::DisplayCost::Update, end - start);
    if (!controller_->needs_periodic_refresh()) {
        tick_id_ = 0;   // the next tick call has nothing to do; remove it now
        live_display().running = false;
        return;         // (this last update is not counted: the next run starts a new measuring window)
    }
    adapt_display(end, true);
}

void MainWindow::log_tier_change(const app::DisplayTierChange& change)
{
    char line[160];
    app::format_display_tier_line(line, sizeof(line), change, false);
    tier_log_ += line;
    ++tier_changes_;
}

void MainWindow::note_tier_change(int changes_before)
{
    const app::DisplayAdapter& a = live_display().adapter;
    if (a.tier_changes() != changes_before) log_tier_change(a.last_change());
}

// After each live update (updated) and on each frame the rate cap skipped: the adapter closes its measuring window once per
// half second and turns what the interface thread spent drawing into a tier (display_tier.h).
void MainWindow::adapt_display(int64_t now, bool updated)
{
    app::DisplayAdapter& a = live_display().adapter;
    // Playback behind: the engine's state is read once per window, only where the rule backs off for it (1 or 2 processors).
    const int64_t lag = a.lag_wanted(now) ? controller_->engine().snapshot().current_lag_microseconds : 0;
    const int before = a.tier_changes();
    if (updated) a.end_update(now, lag); else a.idle(now, lag);
    note_tier_change(before);
}

// ------------------------------------------------------------------ closing and pictures

// (REVIEW11): one close retry at a time, removed when a close starts or ends; it does nothing once the window goes.
void MainWindow::schedule_close_retry()
{
    if (close_retry_id_ != 0) g_source_remove(close_retry_id_);
    close_retry_id_ = g_timeout_add(200, [](gpointer d) -> gboolean {
        MainWindow* self = static_cast<MainWindow*>(d);
        self->close_retry_id_ = 0;
        if (!self->closing_ && self->on_delete() == FALSE) gtk_widget_destroy(self->window_);
        return G_SOURCE_REMOVE;
    }, this);
}

bool MainWindow::on_delete()
{
    if (closing_) return FALSE;
    if (shutting_down_) return TRUE;   // a second close while the first waits: nothing more
    if (close_retry_id_ != 0) { g_source_remove(close_retry_id_); close_retry_id_ = 0; }   // this close replaces it
    synths::SettingsFileLock::window_closing(true);   //
    close_companions();
    if (tick_id_ != 0) { gtk_widget_remove_tick_callback(window_, tick_id_); tick_id_ = 0; }
    // (project decision of 12-11): shutdown() runs on
    // the controller's own thread; the window stays and answers, grays after 150 ms and goes when the thread is done.
    const std::string output = controller_->closing_output_name();
    closing_text_ = "Closing: waiting for " + (output.empty() ? std::string("the synthesizer") : output) + " to finish\xE2\x80\xA6";
    shutting_down_ = true;
    set_input_frozen(true);   // no input reaches the controller from now on, in any of the player's windows
    if (!controller_->begin_shutdown([this] {
            g_idle_add([](gpointer d) -> gboolean {
                MainWindow* self = static_cast<MainWindow*>(d);
                if (self->shutting_down_ && self->controller_->shutdown_running()) self->finish_close(self->controller_->finish_shutdown());
                return G_SOURCE_REMOVE;
            }, this);
        })) {
        shutting_down_ = false;   // no thread could be started: the close waits here, as it did before
        set_input_frozen(false);
        if (!controller_->shutdown()) {
            synths::SettingsFileLock::window_closing(false);
            show_pending_messages();
            schedule_close_retry();
            return TRUE;   // the output is still stopping; try again soon
        }
        closing_ = true;
        live_display().running = false;
        return FALSE;
    }
    closing_show_id_ = g_timeout_add(150, [](gpointer d) -> gboolean {
        MainWindow* self = static_cast<MainWindow*>(d);
        self->closing_show_id_ = 0;
        self->show_closing_state();
        return G_SOURCE_REMOVE;
    }, this);
    return TRUE;   // the window goes in finish_close
}

namespace {
// Every widget below `w` becomes insensitive except `keep` and the containers that hold it (a container's insensitivity would gray it).
void closing_gray(GtkWidget* w, const std::vector<GtkWidget*>& keep, std::vector<GtkWidget*>& grayed)
{
    for (size_t i = 0; i < keep.size(); ++i) if (w == keep[i]) return;
    bool holds = false;
    for (size_t i = 0; i < keep.size(); ++i) if (keep[i] && gtk_widget_is_ancestor(keep[i], w)) holds = true;
    if (holds && GTK_IS_CONTAINER(w)) {
        GList* children = gtk_container_get_children(GTK_CONTAINER(w));
        for (GList* l = children; l; l = l->next) closing_gray(GTK_WIDGET(l->data), keep, grayed);
        g_list_free(children);
        return;
    }
    if (gtk_widget_get_sensitive(w)) { gtk_widget_set_sensitive(w, FALSE); grayed.push_back(w); }
}
} // namespace

void MainWindow::show_closing_state()
{
    if (!shutting_down_ || !c_) return;
    std::vector<GtkWidget*> keep;
    keep.push_back(c_->file_label);
    keep.push_back(c_->state);
    GtkWidget* top = gtk_bin_get_child(GTK_BIN(window_));
    if (top) closing_gray(top, keep, closing_insensitive_);
    // the player's other windows (synth pages, the FM window, ...): grayed too
    GList* windows = gtk_window_list_toplevels();
    for (GList* l = windows; l; l = l->next) {
        GtkWidget* w = GTK_WIDGET(l->data);
        if (w != window_ && gtk_widget_get_visible(w) && gtk_widget_get_sensitive(w)) { gtk_widget_set_sensitive(w, FALSE); closing_insensitive_.push_back(w); g_object_ref(w); }
    }
    g_list_free(windows);
    if (c_->file_label) gtk_label_set_text(GTK_LABEL(c_->file_label), closing_text_.c_str());
    if (c_->state) gtk_label_set_text(GTK_LABEL(c_->state), "Closing");
}

void MainWindow::finish_close(bool closed)
{
    if (closing_show_id_ != 0) { g_source_remove(closing_show_id_); closing_show_id_ = 0; }
    if (close_retry_id_ != 0) { g_source_remove(close_retry_id_); close_retry_id_ = 0; }   // (REVIEW11)
    shutting_down_ = false;
    set_input_frozen(false);   // on success too, so the windows' own teardown runs as usual
    if (!closed) synths::SettingsFileLock::window_closing(false);   // it stays open
    if (!closed) {   // the output is still stopping (a message says so): the window works again and the close is tried again soon
        for (size_t i = 0; i < closing_insensitive_.size(); ++i) {
            GtkWidget* w = closing_insensitive_[i];
            if (GTK_IS_WINDOW(w)) { gtk_widget_set_sensitive(w, TRUE); g_object_unref(w); }
            else gtk_widget_set_sensitive(w, TRUE);
        }
        closing_insensitive_.clear();
        after_action();
        schedule_close_retry();
        return;
    }
    for (size_t i = 0; i < closing_insensitive_.size(); ++i) if (GTK_IS_WINDOW(closing_insensitive_[i])) g_object_unref(closing_insensitive_[i]);
    closing_insensitive_.clear();
    closing_ = true;
    live_display().running = false;
    gtk_widget_destroy(window_);
}

void MainWindow::quit_now()
{
    // (REVIEW11): any dialog run by a player window (the analysis window's prompt, a synth page's Open DLS ...) is
    // answered too, innermost first.
    GtkWidget* nested = gtkui::tracked_modal_dialog();
    if (nested || modal_ || routing_window_) {   // leave the dialog first; the window goes in a later turn of the main loop
        gtk_dialog_response(GTK_DIALOG(nested ? nested : modal_ ? modal_ : routing_window_), GTK_RESPONSE_CANCEL);
        g_idle_add([](gpointer d) -> gboolean { static_cast<MainWindow*>(d)->quit_now(); return G_SOURCE_REMOVE; }, this);
        return;
    }
    if (on_delete() == FALSE) gtk_widget_destroy(window_);
}

void MainWindow::capture()
{
    GtkWidget* target = window_;
    const std::string& want = options_.capture_window;
    if (want == "dialog" || (want == "auto" && modal_)) { if (modal_) target = modal_; }
    else if (want == "help" && help_window_) target = help_window_->widget();
    else if (want == "analysis" && !analysis_windows_.empty()) target = analysis_windows_[0]->widget();
    else if (want == "channels" && channels_window_) target = channels_window_->widget();
    else if (want == "midi-in" && midi_in_window_) target = midi_in_window_->widget();
    else if (want == "routing" && routing_window_) target = routing_window_;
#if defined(MIDIBN_HAVE_SONIVOX)
    else if (want == "synth" && SynthUi::get().page_window()) target = SynthUi::get().page_window();
#if defined(MIDIBN_HAVE_FM)
    else if (want == "fm" && fm_page_window()) target = fm_page_window();   //
#endif
#endif
    const int w = gtk_widget_get_allocated_width(target), h = gtk_widget_get_allocated_height(target);
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t* cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    gtk_widget_draw(target, cr);
    draw_tree_headers(target, target, cr);
    cairo_destroy(cr);
    GdkPixbuf* pixbuf = gdk_pixbuf_get_from_surface(surface, 0, 0, w, h);
    GError* error = nullptr;
    if (!pixbuf || !gdk_pixbuf_save(pixbuf, options_.capture_file.c_str(), "png", &error, nullptr)) {
        std::fprintf(stderr, "midibn-gtk: capture failed: %s\n", error ? error->message : "no pixels");
        exit_code_ = 1;
        if (error) g_error_free(error);
    }
    else std::printf("captured %s (%dx%d)\n", options_.capture_file.c_str(), w, h);
    if (pixbuf) g_object_unref(pixbuf);
    cairo_surface_destroy(surface);
    quit_now();
}

// ------------------------------------------------------------------ the scripted check (output None only)

void MainWindow::smoke_check(bool ok, const std::string& what)
{
    std::printf("SMOKE %s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++smoke_failures_;
}

void MainWindow::smoke_step()
{
    if (closing_ || shutting_down_) return;   // the controller is closing on its own thread
    const int64_t elapsed = now_us() - smoke_stage_since_us_;
    auto next = [&] { ++smoke_stage_; smoke_stage_since_us_ = now_us(); };
    const app::PlayerView& v = controller_->view();
    switch (smoke_stage_) {
    case 0:   // wait for the load
        if (controller_->has_song() && !controller_->loading()) {
            smoke_check(true, "file loaded: " + v.file_text);
            controller_->select_output(0);
            smoke_check(controller_->output_selection() == 0 && v.output_items.size() >= 1 && v.output_items[0] == "None", "output is None");
            smoke_events_before_ = controller_->engine().snapshot().processed_events;
            smoke_stats_before_ = v.statistics.values[4];
            if (controller_->output_selection() == 0) { controller_->play_clicked(); after_action(); next(); }
            else smoke_stage_ = 99;
        }
        else if (elapsed > 15000000) { smoke_check(false, "file did not load in 15 s"); smoke_stage_ = 99; }
        break;
    case 1:   // playing: the statistics must move
        if (elapsed > 900000) {
            controller_->refresh();
            const int64_t events = controller_->engine().snapshot().processed_events;
            smoke_check(v.state_text == "Playing" || v.state_text == "Completed", "state is " + v.state_text);
            smoke_check(events > smoke_events_before_, "events were processed while playing");
            smoke_check(controller_->view().statistics.values[4] != smoke_stats_before_, "the statistics block changed (" + controller_->view().statistics.values[4] + ")");
            smoke_check(controller_->view().position_us > 0, "the position moved");
            controller_->play_clicked();   // Pause
            after_action();
            next();
        }
        break;
    case 2:
        if (elapsed > 150000) {
            smoke_check(controller_->view().state_text == "Paused" || controller_->view().state_text == "Completed", "state after Pause is " + controller_->view().state_text);
            const int64_t before = controller_->view().position_us;
            controller_->seek_by(-5000000);
            controller_->seek_to(std::max<int64_t>(0, std::min<int64_t>(controller_->view().duration_us, 1000000)));
            after_action();
            smoke_check(controller_->view().position_us != before || before == 1000000, "Seek moved the position");
            controller_->select_rate_choice(app::RateModelChoice::ProcessingTime);
            after_action();
            smoke_check(controller_->view().rate_choice == app::RateModelChoice::ProcessingTime, "Rate model changed to Processing time per event");
            controller_->play_clicked();
            after_action();
            next();
        }
        break;
    case 3:
        if (elapsed > 500000) {
            apply_scale(150, true);
            smoke_check(scale_percent_ == 150, "scale 150%");
            apply_scale(75, true);
            apply_scale(100, true);
            smoke_check(scale_percent_ == 100, "scale back to 100%");
            show_help(2);
            smoke_check(help_window_ && help_window_->alive(), "Help window opened at topic 2");
            show_help(5);   // an open Help window is reused and jumps to the topic
            open_analysis();
            open_channels();
            smoke_check(analysis_windows_.size() == 1 && analysis_windows_[0]->alive(), "Analysis window opened");
            smoke_check(!analysis_windows_.empty() && has_button_labelled(analysis_windows_[0]->widget(), "Zoom in") &&
                            has_button_labelled(analysis_windows_[0]->widget(), "Zoom out"), "Analysis has Zoom in and Zoom out buttons");
            smoke_check(channels_window_ && channels_window_->alive(), "Channels window opened");
            {   // Track routing button: shown exactly while routing can be changed (a song loaded and playback stopped), as on Windows
                GtkWidget* routing = channels_window_ ? find_button_labelled(channels_window_->widget(), "Track routing\xE2\x80\xA6") : nullptr;
                smoke_check(routing != nullptr, "Channels window has a Track routing button");
                if (routing) {
                    channels_window_->on_refresh();
                    smoke_check(!controller_->track_routing_available() && !gtk_widget_get_visible(routing), "Track routing button hidden while playing or paused");
                    controller_->stop_clicked();
                    after_action();
                    smoke_check(controller_->track_routing_available() && gtk_widget_get_visible(routing), "Track routing button shown once stopped with a song loaded");
                }
            }
            controller_->stop_clicked();
            after_action();
            smoke_check(controller_->view().state_text == "Stopped", "state after Stop is " + controller_->view().state_text);
            smoke_check(controller_->view().position_us == 0, "position back at 0 after Stop");
            next();
        }
        break;
    case 4:
        if (elapsed > 900000) {
            apply_scale(150, true);   // the companion windows follow the scale
            apply_scale(100, true);
            close_companions();
            smoke_check(analysis_windows_.empty() && !channels_window_ && !help_window_, "companion windows closed");
            smoke_check(logged_problems() == 0, "no GLib/GTK warnings or criticals (" + std::to_string(logged_problems()) + ")");
            std::printf("SMOKE tier changes: %d%s%s\n", tier_changes_, tier_log_.empty() ? "" : " ", tier_log_.c_str());
            smoke_stage_ = 99;
        }
        break;
    default:
        std::printf("SMOKE %s\n", smoke_failures_ == 0 ? "PASS" : "FAIL");
        exit_code_ = smoke_failures_ == 0 ? 0 : 1;
        g_source_remove(smoke_timer_);
        smoke_timer_ = 0;
        quit_now();
        break;
    }
}

// ------------------------------------------------------------------ GLib message counter

namespace {
int g_problems = 0;
}

void install_log_counter()
{
    g_log_set_writer_func([](GLogLevelFlags level, const GLogField* fields, gsize n, gpointer) -> GLogWriterOutput {
        if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR)) ++g_problems;
        return g_log_writer_default(level, fields, n, nullptr);   // as GLib does by itself: debug lines only when G_MESSAGES_DEBUG asks for them (two stood in the terminal at every start)
    }, nullptr, nullptr);
}

int logged_problems() { return g_problems; }

}   // namespace gtkui
}   // namespace midibn
