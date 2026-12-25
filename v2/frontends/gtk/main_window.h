// The main window of MIDIBottleneck Player v2 (GTK 3). Same features and behaviour as the Windows window, driven by the
// same portable PlayerController; only the presentation is GTK.
#pragma once

#include "companion.h"
#include "gtk_util.h"

#include "live_display.h"   // the player's one shared display adapter
#include "midibn/app/display_tier.h"
#include "midibn/app/player_controller.h"
#include "linux_platform.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace posix { class AlsaPortWatch; }
namespace gtkui {

// Switches for tests and pictures (never needed in normal use).
struct Options {
    std::string open_file;
    int auto_close_ms = 0;
    bool play = false;                // start playback on output None once the file is loaded
    bool synth_test = false;          // test: --output sonivox-simulated: play on the built-in synth into a SIMULATED sound card (no device, no MIDI port)
    bool fake_midi_in = false;        // test: a fake input device that plays a note every 200 ms; MIDI In is turned on at start (output None)
    int select_rate = -1;             // Rate model index to select before playing
    int scale_percent = 100;
    bool scale_given = false;         // --scale was given (a remembered scale does not override it)
    int client_width = 0;
    int sim_work_width = 0;           // test: --work-width W pretends the monitor's work area is W pixels wide (the 75 % start width)
    bool has_position = false;
    int position_x = 0, position_y = 0;
    std::string capture_file;         // write a PNG of a window after the delay, then close
    int capture_after_ms = 1500;
    std::string capture_window = "auto";   // auto | main | dialog | help | about | analysis | channels | routing
    std::string show;                 // open one more window at start: help | about | analysis | channels | routing
    int help_topic = 0;
    bool force_large_warning = false;
    bool songs_check = false;         // test: check the song menu against songs_expect, then choose entry songs_choose (from 0) and check songs_then
    std::string songs_expect, songs_then;   // "title|*ticked|other"; empty: no menu
    int songs_choose = -1;
    bool routing_f1_check = false;    // test: with --show routing, press F1 in the dialog and check where Help opens
    bool smoke = false;               // scripted end-to-end check on output None (prints SMOKE lines, exit code)
    bool force_one_core = false;      // test: act as a one-physical-core PC (shows the few-processor menu item)
    std::string settings_path;        // --settings FILE: remember the settings in this file (tests)
    bool no_settings = false;         // --no-settings: defaults, nothing read, nothing saved
    bool settings_change = false;     // test: change some options at start so the saved file can be checked
    bool adaptive_display = true;
    int display_fixed_tier = -1;
};

class MainWindow {
public:
    MainWindow();
    ~MainWindow();
    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    bool create(const Options& options);
    GtkWidget* widget() const { return window_; }
    void quit_from_signal() { quit_now(); }   // Ctrl+C, terminate, the terminal closed (main.cpp)
    int exit_code() const { return exit_code_; }

private:
    struct Controls;
    friend struct Controls;

    // construction
    void build_controls();
    void build_menu();
    void setup_environment();
    void set_window_icon();
    void install_events();

    // presentation
    void apply_view(bool force);
    void apply_scale(int percent, bool resize);
    void update_menu_states();
    // MIDI In (post-2.0)
    void show_live_input_text(const app::PlayerView& v);
    void update_synth_rows();   // the 2 x 2 synth figures under the playback statistics
    void open_midi_in();             // the MIDI In window (companion_windows.cpp)
    void watch_devices();            // LINUXGAPS: the lists follow plugging and unplugging
    void device_news(guint after_ms);
    void rebuild_songs_menu();   // "Songs in this zip" / "Songs in this file"
    void songs_check_step();     // --songs-check
    std::string songs_menu_text() const;
    int songs_stage_ = 0, songs_waited_ = 0;
    bool confirm_midi_in_feedback(const std::string& question);
    void toggle_midi_in();
    void set_midi_in_device(const std::string& name, bool ticked);
    void set_section_visible(bool processing, bool visible);
    void after_action();
    void reread_outputs();   // the output list is read again when the user opens it
    void show_pending_messages();
    void handle_wake();
    void choose_file();
    void open_dropped(const std::string& uri_list);
    bool on_key(GdkEventKey* event);
    int help_topic_for_focus();
    void show_speed_menu(GdkEvent* event);
    void custom_speed_window();
    void custom_output_paced_allowance();   // the allowance dialog (title-bar menu, Playback)
    bool large_file_dialog(const std::string& title, const std::string& heading, const std::string& text);
    void message_box(const std::string& title, const std::string& text, int kind);
    int run_dialog(GtkWidget* dialog);

    // live updates paced by the frame clock
    void update_refresh();
    bool on_tick(GdkFrameClock* clock);
    void refresh_tick();
    void adapt_display(int64_t now_us, bool updated);
    void note_tier_change(int changes_before);
    void log_tier_change(const app::DisplayTierChange& change);

    // windows
    void show_help(int topic);
    void show_about();
    void open_analysis();
    void open_channels();
    void open_routing();
    void check_routing_f1();
    void refresh_companions();
    void close_companions();

    // closing, capture and the scripted check
    bool on_delete();
    void quit_now();
    void capture();
    void smoke_step();
    void smoke_check(bool ok, const std::string& what);

    GtkWidget* window_ = nullptr;
    Options options_;
    std::shared_ptr<posix::PosixFileSystem> files_;   // shared with a loader that outlives the window
    std::unique_ptr<app::PlayerController> controller_;
    std::unique_ptr<Controls> c_;
    CompanionHost host_;
    std::unique_ptr<CompanionWindow> help_window_;
    std::vector<std::unique_ptr<CompanionWindow>> analysis_windows_;
    std::unique_ptr<CompanionWindow> channels_window_, midi_in_window_;
    std::shared_ptr<posix::AlsaPortWatch> port_watch_;   // empty: no sequencer
    guint port_watch_id_ = 0, device_news_id_ = 0, sound_lost_id_ = 0;
    bool sound_lost_shown_ = false;
    std::string last_folder_;                            // Open MIDI starts here
    GtkWidget* routing_window_ = nullptr;   // the Track routing editor while it is open
    bool paint_hooked_ = false;
    app::PlayerView last_view_;
    bool view_valid_ = false;
    bool applying_view_ = false;
    int scale_percent_ = 100;
    int start_width_ = 0;   // the width the window was asked to start at (decides whether Reset statistics gets its own line)
    bool show_processing_ = true, show_statistics_ = true;
    bool few_cpu_yield_ = false;
    std::unique_ptr<app::SettingsStore> settings_store_;   // null: nothing read or saved (tests, --no-settings)
    app::SettingsLoad remembered_;
    int channel_preset_mode_ = 0;      // the Channels window's presets, as remembered (companion.h)
    std::vector<std::string> channel_presets_;
    int few_cpu_stored_ = -1;          // -1 not chosen yet, 0 / 1 the user's choice
    bool settings_load_note_ = false, settings_failure_noted_ = false;
    std::string settings_copy_told_;   // LINUXGAPS2: the copy of a damaged settings file the user was told about
    guint notice_id_ = 0;              // takes a short line (show_notice) away again
    void show_notice(const std::string& text, const std::string& detail);
    void end_slider_drag();
    app::RememberedSettings current_settings() const;
    void save_settings_if_changed();
    bool one_core_ = false;
    struct WakeLink {   // see the constructor's wake_ui
        std::atomic<bool> pending{ false };
        MainWindow* window = nullptr;   // main thread only; null once the window object is going
    };
    std::shared_ptr<WakeLink> wake_link_ = std::make_shared<WakeLink>();
    bool large_dialog_open_ = false;
    GtkWidget* modal_ = nullptr;
    bool closing_ = false;
    // (project decision of 12-11): while the controller's shutdown thread waits for a slow synthesizer the window stays,
    // its controls are insensitive (grayed) and the file line says what the close waits for; nothing here calls the controller.
    bool shutting_down_ = false;
    guint closing_show_id_ = 0;
    guint close_retry_id_ = 0;   // (REVIEW11): the 200 ms close retry, removed when a close starts or ends
    void schedule_close_retry();
    std::vector<GtkWidget*> closing_insensitive_;
    std::string closing_text_;
    void show_closing_state();
    void finish_close(bool closed);
    int exit_code_ = 0;
    bool automated_run_ = false;   // smoke, capture or auto-close: messages go to stderr, no box waits for a click
    int messages_logged_ = 0;
    bool test_play_pending_ = false;
    std::string show_pending_;
    std::string layout_signature_;

    // live updates
    guint tick_id_ = 0;
    unsigned stats_phase_ = 0;
    int64_t layout_mark_us_ = 0;
    // the measuring window, the screen's rate, the ladder and the tier are the shared adapter's (live_display.h);
    // here only the log of its tier changes for the self-test.
    bool display_configured_ = false, fixed_tier_noted_ = false;
    int tier_changes_ = 0;
    std::string tier_log_;

    // scripted check
    int smoke_stage_ = 0;
    int64_t smoke_stage_since_us_ = 0;
    int smoke_failures_ = 0;
    int64_t smoke_events_before_ = 0;
    std::string smoke_stats_before_;
    guint smoke_timer_ = 0;
};

// Counts GLib warnings and criticals (the scripted check fails on any); installed by the scripted check.
void install_log_counter();
int logged_problems();

}   // namespace gtkui
}   // namespace midibn
