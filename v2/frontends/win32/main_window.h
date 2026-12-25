// The main window of MIDIBottleneck Player v2 (plain Win32).
#pragma once


#include "companion.h"
#include "controls.h"
#include "kdmapi_midi_output.h"
#include "midi_in_window.h"
#include "output_paced_window.h"
#include "timer_mode_window.h"
#include "ui_common.h"

#include <commctrl.h>
#include <shellapi.h>

#include "midibn/app/display_adapter.h"
#include "midibn/app/display_tier.h"
#include "midibn/app/player_controller.h"
#include "minimised_speed.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace ui {

// RetroTitleBar (value 3) and BevelledStrip (value 4) are appended; the first three keep their values.
enum class BorderlessStyle { ClassicStrip, IntegratedHeader, AutoHideOverlay, RetroTitleBar, BevelledStrip, SystemSizeStrip };   // 5 = the Classic strip at the system title-bar size on every system
const int kBorderlessStyleCount = 6;

// a right-click on the custom title bar opens the system menu when it lands on the drag zone (HTCAPTION). The
// minimize/maximize/close buttons are child windows (never HTCAPTION) and resize edges are other hit codes, so they are left alone.
inline bool title_bar_right_click_opens_system_menu(WPARAM hitTestCode) { return hitTestCode == HTCAPTION; }

// Test-only switches (never needed in normal use).
struct TestOptions {
    std::wstring open_file;
    int auto_close_ms = 0;
    int close_when_done_ms = 0;    // >0 = close this many ms after Playback becomes Completed (--close-when-done [MS], default 2500)
    bool play = false;             // start playback on output None once the file is loaded
    bool play_sonivox = false;     // with play: on the built-in synth (Sonivox) instead (98 trial 13, RUN-7; no device or driver)
    bool play_kdmapi = false;       // --play-kdmapi: --play is allowed while KDMAPI is ticked (test only)
    int start_ms = -1;             // with --play, start at this song time (ms) as a seek after the load, like the user's own seek
    std::wstring play_builtin_synth;   // test: with --play, play on this built-in synth (name starts "Built-in synth (") instead of None
    std::wstring midiout_match;        // test: with --play, play on the first MIDI Out device whose name contains this (case-insensitive); none: the run is refused and says so (the 9x build also closes)
    int select_rate = -1;          // Rate model index to select before playing
    int scale_percent = 0;
    int borderless_style = -1;     // 0 classic, 1 integrated, 2 overlay, 3 retro title bar, 4 bevelled strip (borderless on)
    std::wstring screenshot_file;  // write the window to a BMP after the settle time, then close
    int screenshot_delay_ms = 1500;
    int stats_sample = 0;          // --stats-sample (1) / --stats-sample-wide (2): the Statistics box shows fixed figures in the --screenshot picture
    int client_width = 0;
    int sim_work_width = 0;        // test: --work-width W pretends the monitor's work area is W pixels wide (the 75 % start width)
    bool show_menu_hit = false;    // test: --show-hit-rects draws the window-menu button's click area (pictures)
    bool old_caption_band = false; // test: --hit-rects-old gives the caption buttons the edge band again (the behaviour before an earlier change, for before/after pictures)
    bool force_large_risk = false;      // test: --force-large-warning-32 adds the 32-bit warning line to that warning (pictures only)
    bool force_large_warning = false;   // test: --force-large-warning shows the large-MIDI memory warning for any file
    bool has_position = false;     // test: --position X,Y puts the window's top-left corner there (screen pixels), so a
    int position_x = 0;            // measurement window opens directly on a chosen monitor
    int position_y = 0;
    int refresh_ms = 0;           // test: use the old Windows timer at this interval instead of display pacing
    int pace_mode = 0;             // test: 0 auto (display, else timer), 1 display, 2 timer
    int pace_max_hz = 0;           // test: cap of the display mode (0 = none)
    int pace_hz = 0;               // test: rate of the timer mode (0 = 60)
    bool record_refresh = false;   // test: time every live update for the report
    // Adaptive display rate (Step 4); on by default, the rest are test switches.
    bool adaptive_display = true;      // --adaptive-display off: never lower the display cost
    int display_fixed_tier = -1;       // --display-tier N: hold tier N and do not adapt (cost measurements)
    int display_cost_us = 0;           // --display-cost-us N[,S]: pretend every update costs N us (busy-wait), plus S us
    int display_stats_cost_us = 0;     //   when all the statistics are drawn (scaled by the share drawn)
    int display_budget_permille = 0;   // --display-budget-pct P: another budget (0 = the default)
    int display_behind_after_ms = -1;  // --display-pretend-behind MS: playback counts as behind from MS after it starts
    int display_cost_for_ms = 0;       // --display-cost-for-ms MS: the pretended cost ends MS after playback starts (shows release)
    int display_behind_until_ms = -1;  // --display-pretend-behind START,END: ... until END ms after it starts
    bool display_paint_all = false;    // --display-paint-all: the statistics block paints every cell on every paint (as before)
    std::wstring popup_file;       // test: write the opened Rate model popup to a BMP
    std::wstring sysmenu_shot_file;   // test: open the window menu (as Alt+Space would) and write the window and menu to a BMP
    bool sysmenu_shot_maximized = false;   // ... with the window maximized first
    std::wstring sysmenu_shot_keys;   // ... after these keys (D down, R right, U up), one every 250 ms, to open sub-menus
    bool overlay_shown = false;   // test pictures: the Auto-hide overlay's buttons stay shown (as with the pointer over the window)
    std::wstring channels_shot_file;  // test: open the MIDI Channel Monitor and write it to a BMP
    std::wstring shot_kind;          // test (--window-shot KIND FILE): analysis | routing | paced | about | speed, written to FILE
    bool shot_sonivox_hold = false;  // test (--sonivox-hold): after the Sonivox picture the window stays open (--auto-close-ms ends the run), for the accessibility read-out
    int shot_sonivox_scroll = 0;     // test (--sonivox-shot-scroll N): the Sonivox picture after scrolling the page down N pixels
    bool shot_sonivox = false;       // test (--sonivox-shot FILE): the same picture of the Sonivox window instead
    std::wstring thread_report_file;   // test: --thread-report FILE writes the per-thread table (priority, start module)
    int thread_report_delay_ms = 4000; // test: ... this long after playback starts (after the window opens without --play)
    int affinity_mask = 0;             // test: --affinity HEX limits this process to those logical processors (0 = unchanged)
    int few_cpu_normal = 0;            // test: --few-cpu normal  (v2 threads at Normal on a PC with at most 2 processors)
    int few_cpu_yield_ms = 0;          // test: --few-cpu yield=MS  (playback yields while behind)
    int timer_mode = -1;               // --timer-mode steady|light|precise|original for this run (not saved); -1 none
    int direct_check_standin = 0;      // test: --direct-check own-driver|usable  (see MainWindow::direct_probe_standin)
    std::wstring settings_path;        // --settings FILE: remember the settings in this file (tests and portable use)
    bool no_settings = false;          // --no-settings: defaults, nothing read, nothing saved
    bool settings_change = false;      // test: with --selftest and --settings, change some options and report the saved state
    bool settings_default = false;     // test: --settings-default uses the real default location even in an automated launch (APPDATA is redirected by the test)
    bool selftest = false;
    std::wstring selftest_file;    // result lines
    std::wstring result_file;
    std::wstring selftest_marks;   // P21-386FRZ: --selftest-marks, progress marks of long self-test steps (VM batches: A:\AUTO.TXT)
};

class MainWindow {
public:
    MainWindow();
    ~MainWindow();
    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    static bool register_class(HINSTANCE instance);
    bool create(HINSTANCE instance, int show, const TestOptions& options);
    HWND hwnd() const { return window_; }
    // Message-loop hook: F1, Alt+Space in borderless mode. Returns true when consumed.
    bool pre_translate(MSG* message);
    // Message-loop hook: the time one dispatched message took (performance-counter ticks); painting is metered by window.
    void note_dispatch(const MSG& message, int64_t ticks);
    app::PlayerController* controller() { return controller_.get(); }

    // Test hooks
    int run_selftest();
    const std::string& open_failure() const { return open_failure_; }   // set when an automated run could not open its --open file
    std::string open_failure_;
    int run_settings_selftest();   // --selftest with --settings: the remembered-settings round trip only
    // The self-test's stand-in for the Direct WinMM check (R1): 0 = the real check; 1 = every device is "Windows' own
    // driver" (not usable); 2 = every device has a usable driver; 3 = like 1, answering 1.5 s late. Never set outside the self-test.
    static std::atomic<int> direct_probe_standin;

private:
    enum Id {
        IdGroupFile = 100, IdGroupProcessing, IdGroupPlayback, IdGroupStatistics,
        IdOpen, IdFileLabel, IdInfoLabel, IdLoadStatus, IdProgressOverall, IdProgressStage,
        IdOutputLabel, IdOutput, IdKdmapi, IdState,
        IdQueueCheck, IdQueueValue, IdEventsLabel, IdOverflowLabel, IdOverflow,
        IdRateLabel, IdRate, IdServiceLabel, IdProcessingValue, IdUnitLabel, IdDin, IdSlider,
        IdTimeline, IdPlay, IdStop, IdBack5, IdForward5, IdAnalysis, IdReset, IdStats,
        // New controls go here, after the existing ones: test tools (visual gate, player-e2e, watch-passages)
        // address controls by these numbers (IdOutput = 111 ... IdStats = 133).
        IdDirect,   // the "Direct WinMM" checkbox (134; the output-path status text, which had this number, is gone)
        IdTempoLabel, IdTempoValue, IdTempoReadout,   // the tempo scale line of the Playback frame (layout A; after 2.0)
        IdLiveState,   // the MIDI In figures label; last, so the numbers above stay the ones the test tools use
        IdKdmapiProvider,   // the "Provider..." button beside the KDMAPI tick (shown when more than one KDMAPI provider is found)
        IdCaptionBase = 200   // + style * 10 + {0 menu, 1 minimize, 2 maximize, 3 close}
    };
    // The test tools address controls by these numbers (see the comment in the enum); a control inserted in the middle shifts them.
    static_assert(IdOutput == 111 && IdKdmapi == 112 && IdState == 113 && IdQueueCheck == 114 && IdOverflow == 118 && IdRate == 120 &&
        IdTimeline == 126 && IdPlay == 127 && IdStop == 128 && IdAnalysis == 131 && IdStats == 133 && IdDirect == 134,
        "control ids used by player-e2e, watch-passages and window-throughput must not move");
    enum SystemCommand {
        CmdAbout = 0x1F20, CmdAlwaysOnTop = 0x1F30, CmdApplyQueueLimit = 0x1F50, CmdChase = 0x1F60,
        CmdShowProcessing = 0x1F70, CmdShowStatistics = 0x1F80, CmdHelp = 0x1F90, CmdQueueAge = 0x1FA0,
        CmdScale50 = 0x1FB0, CmdScale75 = 0x1FC0, CmdScale100 = 0x1FD0, CmdScale125 = 0x1FE0,
        CmdScale150 = 0x1FF0, CmdScale200 = 0x2000, CmdPreserve = 0x2010, CmdScaleInterval = 0x2020,
        CmdTrackRouting = 0x2030, CmdBorderless = 0x2040, CmdOutputPaced = 0x2050, CmdFewCpuYield = 0x20A0,
        CmdStyleClassic = 0x2060, CmdStyleIntegrated = 0x2070, CmdStyleOverlay = 0x2080,
        CmdStyleRetro = 0x20C0, CmdStyleBevelled = 0x20D0,   //
        CmdStyleSystemSize = 0x20E0,   // Classic strip > Modern title bar (was "System title-bar size")
        CmdTimerMode = 0x20F0,   // Playback > Timer mode... (opens the Timer mode window)
        CmdMidiIn = 0x20B0,   // opens the MIDI In window (it was a sub-menu of the input devices)
        // "Songs in this zip" / "Songs in this file": song i is CmdSongFirst + 16 * i (WM_SYSCOMMAND keeps only the upper 12 bits)
        CmdSongFirst = 0x3000
    };
    static const int kSongMenuMax = 1000;   // 0x3000 + 16 * 1000 stays far below the system's own commands (0xF000)

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);

    // construction
    void build_controls();
    HWND make_button(int id, const wchar_t* text, DWORD style = BS_PUSHBUTTON);
    HWND make_combo(int id);
    HWND make_static_label(int id, int style);
    void set_all_fonts();
    void build_system_menu();
    void install_child_hooks();
    std::wstring tooltip_for(HWND control);

    // layout
    bool compute_compact(int clientWidth);   // measures both views' needs with the pixel font
    int layout(int clientWidth, bool apply);
    void relayout();
    void apply_window_constraints();
    int non_client_height() const;
    int frame_width() const;   //
    int required_outer_height() const { return required_outer_height_; }
    int px_(int canonical) const;
    bool IsOverGroupControl(HWND focus, bool processing) const;
    void open_routing();

    // presentation
    void apply_view(bool force);
    void update_rate_combo_labels();
    void update_system_menu_states();
    void update_refresh_timer();
    void after_action();
    void show_pending_messages();
    void handle_wake();
    void choose_file();
    void open_dropped(HDROP drop);

    // window chrome
    void set_borderless(bool enabled);
    void set_borderless_style(BorderlessStyle style);
    void apply_chrome_visibility();
    void update_caption_glyphs();
    void show_system_menu_for_chrome(HWND fromButton = nullptr, const POINT* atScreenPoint = nullptr);   // a title-bar right-click opens it at the cursor;   // a click on that button; a double-click closes
    void toggle_maximize();
    LRESULT hit_test(LPARAM lParam);
    int resize_hit(POINT clientPoint) const;
    void update_overlay_visibility();
    void set_scale(int percent);
    void set_section_visible(bool processing, bool visible);
    void toggle_always_on_top();
    void show_speed_menu(POINT screenPoint);
    void show_help(int topic);
    int help_topic_for_focus();
    void show_about();
    void custom_speed_window();
    void open_analysis();
    void take_screenshot(const std::wstring& path);

    // state
    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    // (REVIEW14 5): what wake_ui posts to; nulled at WM_NCDESTROY. Threads that outlive this object (a cancelled
    // loader, an abandoned open, the Direct check) hold this, never the window object.
    std::shared_ptr<std::atomic<HWND> > wake_target_ = std::make_shared<std::atomic<HWND> >(nullptr);
    TestOptions options_;
    UiContext ctx_;
    TooltipHost tooltips_;
    std::shared_ptr<win32::Win32FileSystem> files_;   // shared with a loader that outlives the window
    std::unique_ptr<app::PlayerController> controller_;

    // controls
    HWND group_[4] = {};
    HWND open_ = nullptr, file_label_ = nullptr, info_label_ = nullptr, load_status_ = nullptr;
    HWND progress_overall_ = nullptr, progress_stage_ = nullptr;
    HWND output_label_ = nullptr, output_ = nullptr, kdmapi_ = nullptr, state_ = nullptr, live_state_ = nullptr;
    HWND direct_ = nullptr;   // the "Direct WinMM" checkbox, left of KDMAPI
    HWND queue_check_ = nullptr, queue_value_ = nullptr, events_label_ = nullptr, overflow_label_ = nullptr, overflow_ = nullptr;
    HWND rate_label_ = nullptr, rate_ = nullptr, service_label_ = nullptr, processing_value_ = nullptr, unit_label_ = nullptr;
    HWND din_ = nullptr, slider_ = nullptr;
    HWND timeline_ = nullptr, play_ = nullptr, stop_ = nullptr, back5_ = nullptr, forward5_ = nullptr, analysis_ = nullptr, reset_ = nullptr;
    HWND stats_ = nullptr;
    HWND tempo_label_ = nullptr, tempo_value_ = nullptr, tempo_readout_ = nullptr;   // tempo scale line (Playback frame heading area)
    HWND caption_[3][4] = {};

    // presentation state
    app::PlayerView last_view_;
    bool view_valid_ = false;
    bool compact_ = false;
    bool in_layout_ = false;
    bool relayout_again_ = false;   // a size change arrived during the layout (DD-090)
    bool applying_view_ = false;
    bool info_in_file_tooltip_ = false;   // DD-103: the file information is hidden (too tight) and shown in the file name's tooltip
    int required_client_height_ = 0;
    int min_client_width_ = 0;   // the pixel font's measured minimum client width at 50 % (0 otherwise)
    // (project decision of 12-17): the pixel font's minimum of each view, kept apart (0 = not measured yet), so the switch point and the
    // smallest drag size follow them instead of the fixed 640-unit point the pixel font's wider views no longer fit.
    int standard_min_width_ = 0, compact_min_width_ = 0;
    int last_pixel_need_ = 0;   // the need the last layout pass measured (applied or not; 0 outside the pixel font)
    int required_outer_height_ = 0;
    int refresh_interval_ms_ = 16;   // only for the old-timer test mode (--refresh-ms)
    int refresh_token_ = 0;          // DisplayPacer subscription while live updates run
    void refresh_tick();
    std::vector<int32_t> refresh_intervals_us_;   // test report: time between live updates
    std::vector<std::string> output_rows_;   // the rows the output list holds (older than the view's while it is dropped down)
    bool output_list_deferred_ = false;   // the output list changed while it was dropped down
    bool combo_apply_deferred_ = false;   // the view left an open list alone; it is applied when the list closes
    int device_list_round_ = 0;           // 0 = idle, 1 = first look done, second pending
    int64_t refresh_last_qpc_ = 0, refresh_busy_qpc_ = 0, refresh_count_ = 0;

    // ---- adaptive display rate (display_tier.h) ----
    struct DisplayMeter {   // performance-counter ticks, summed
        int64_t tick = 0;        // the update itself (controller, bar, time, statistics values, companions)
        int64_t stats_set = 0;   // part of the tick spent setting the statistics values
        int64_t paint_timeline = 0, paint_stats = 0, paint_other = 0;
        int64_t paint_companions = 0;   // the windows the update refreshes (Synth page, Channels, Analysis)
        int64_t updates = 0;
        // P21-386DRAW: the update's parts (controller: the figures read and formatted; view: the main window's controls set, with the
        // statistics values (stats_set) and the timeline (timeline_set); companions: the Synth page, FM window, Channels, Analysis)
        // and paint_other's split: the main window's own background and frames, and its other controls (with their count).
        int64_t controller = 0, view = 0, timeline_set = 0, companions = 0;
        int64_t view_compare = 0, view_texts = 0;   // only with --report: comparing the view with the last one; the other texts and the copies
        int64_t paint_main_self = 0, paint_controls = 0, paints_main_self = 0, paints_controls = 0;
    };
    bool is_live_companion(HWND root) const;
    DisplayMeter meter_total_;           // the whole run, for the report (the half-second window is the adapter's)
    // (project decision of 12-07): the window, the cost buckets, the ladder,
    // the processor rule and the tier are the shared feeder's (display_adapter.h), in performance-counter ticks.
    app::DisplayAdapter display_adapter_;
    int64_t qpc_frequency_ = 1;
    unsigned stats_phase_ = 0;           // alternates 0/1 in the half-statistics tier
    unsigned stats_cells_drawn_ = 0xFF;
    std::string tier_log_;               // test report: "t=1.5s 0->1 (over budget 12.3%)" lines
    void adapt_display(int64_t nowQpc);
    void note_tier_change(int changesBefore);
    void busy_wait_us(int us);
    bool pretend_cost_active() const;
    void set_statistics_metered(const app::StatisticsText& text);
    bool timer_running_ = false;
    bool show_processing_ = true, show_statistics_ = true;
    int few_cpu_applied_ = -1;     // last applied (bit 0 yield on, bit 1 in-process synth output); -1 = never applied
    void apply_few_cpu_option(bool force);   // the option in the form the current output needs
    bool few_cpu_yield_ = false;   // system menu "Let other programs run while playback is behind" (one-core PCs only, Hyper-Threaded ones too; remembered; on by default where offered)
    // Remembered settings (app/settings_store.h): null when nothing is read or saved (tests, --no-settings).
    std::unique_ptr<app::SettingsStore> settings_store_;
    int few_cpu_stored_ = -1;              // -1 not chosen yet, 0 / 1 the user's choice (kept as read while the option is not offered)
    std::string kdmapi_choice_;           // KDMAPI provider chosen among several (UTF-8 path; empty = usual search)
    std::string kdmapi_seen_;             // fingerprint of the providers found at that choice
    int channel_preset_mode_ = 0;                  // item 2: remembered Channels presets (what the user saved) and their mode
    std::vector<std::string> channel_presets_;
    bool confirm_kdmapi_provider();       // several providers: ask which one (false = cancelled)
    // switching the KDMAPI provider during a session: the "Provider..." button beside the KDMAPI tick opens a list; the choice
    // takes effect at once (clean reopen of the output and the usual state chase).
    HWND kdmapi_provider_ = nullptr;
    std::vector<win32::KdmApiProvider> kdmapi_found_;   // read at start, when KDMAPI is ticked, when the window is activated and when the list opens
    void refresh_kdmapi_providers();
    void update_kdmapi_enabled();
    void show_kdmapi_provider_menu();
    std::wstring kdmapi_provider_tooltip() const;
    void show_notice(const std::string& text, const std::string& detail);   // the controller's, with the timer that ends it
    win32::MinimisedSpeed minimised_speed_;   //
    std::string settings_copy_told_;          // the copy of a damaged settings file the user was told about
    bool settings_failure_noted_ = false;
    bool settings_load_note_ = false;     // the note on screen came from reading the file (cleared once a save repairs it)
    app::RememberedSettings current_settings() const;
    void save_settings_if_changed();
    bool synth_save_failed_ = false;   // the synths' own settings file could not be written
    void note_synth_settings_saved(bool saved);
    bool borderless_ = false;
    BorderlessStyle style_ = BorderlessStyle::SystemSizeStrip;   // ClassicStrip (0, "Modern size") is retired and loads as this one
    // the strip styles (Classic strip, Retro title bar, Bevelled strip) share the strip and its buttons.
    bool strip_style() const
    {
        return style_ == BorderlessStyle::ClassicStrip || style_ == BorderlessStyle::RetroTitleBar || style_ == BorderlessStyle::BevelledStrip ||
            style_ == BorderlessStyle::SystemSizeStrip;
    }
    bool caption_active_ = true;   // the window is active (the Retro title bar's caption colours)
    bool retro_windows2000_ = false;   // the Retro title bar draws Windows 2000's look (a visual style is on)
    static LRESULT CALLBACK menu_double_click_hook(int code, WPARAM wParam, LPARAM lParam);
    static bool menu_double_click_test(HWND button, DWORD secondPressTime, POINT screen);
    RECT strip_title_rect_ = {};   // where the strip's title text goes (between the window-menu button and the others)
    void paint_strip(HDC dc);
    void apply_chrome_visibility_colours();
    bool overlay_visible_ = false;
    bool always_on_top_ = false;
    // the program was started with a no-activate show command (SW_SHOWNOACTIVATE, SW_SHOWMINNOACTIVE, SW_SHOWNA, SW_SHOWMINIMIZED:
    // a test tool's launch). Windows the program opens by itself while this window is not the foreground one then do not take the focus.
    // A user double-click passes SW_SHOWNORMAL or SW_SHOWDEFAULT, so this stays false and nothing changes for users.
    bool launched_inactive_ = false;
    bool stay_inactive() const;
    int scale_percent_ = 100;
    HMENU style_menu_ = nullptr, scale_menu_ = nullptr;
    // one Maximize item that becomes Restore while maximized (Windows' own Restore item is removed);
    // the two items' texts and pictures are taken from the menu Windows made, so their language follows Windows.
    struct SysItem { std::wstring text; HBITMAP bitmap = nullptr; bool has_bitmap = false; };
    SysItem sys_restore_item_, sys_maximize_item_;
    void update_window_menu_items(HMENU menu);   // Move, Size, Minimize, Maximize/Restore, Close: text, command and state
    void update_track_routing_item(HMENU menu);   // the Track routing item is in the menu only while routing is available
    // "Songs in this zip" or "Songs in this file" (a submenu of the songs, the loaded one ticked) is in
    // the menu only while the loaded file offers a choice; it sits under Playback, above Track routing.
    void update_song_list_item(HMENU menu);
    HMENU song_menu_ = nullptr;
    std::string song_menu_title_;                // what song_menu_ shows now
    std::vector<std::string> song_menu_labels_;
    int song_menu_checked_ = -1;
    void song_menu_selected(WPARAM wParam, HMENU menu);   // the tooltip with a shortened name's whole name
    void show_song_tip();
    static bool song_tip_possible();
    TOOLINFOW song_tip_tool() const;
    HWND song_tip_ = nullptr;
    int song_tip_index_ = -1;
    RECT sys_button_rect_[3] = {};   // each chrome's window-menu button (client coordinates), where its menu opens
    RECT system_menu_anchor() const;   // the current chrome's window-menu button in screen coordinates
    std::unique_ptr<win32::MidiInWindow> midi_in_window_;   // the MIDI In window (title-bar menu entry "MIDI In...")
    void show_live_input_text(const std::string& text);   // the MIDI In figures label (empty while MIDI In is off)
    bool sound_lost_shown_ = false;   // the "Sound output stopped, retrying" line is shown
    void toggle_midi_in();
    void toggle_midi_in_device(const std::string& name, bool ticked);
    void open_midi_in_window();
    // the Output-paced timeline window; opened only when a click on the menu item turns the option on
    std::unique_ptr<win32::OutputPacedWindow> output_paced_window_;
    std::unique_ptr<win32::TimerModeWindow> timer_mode_window_;   //
    int timer_mode_stored_ = -1;     // the remembered choice (-1 not chosen yet: app::kDefaultTimerMode)
    int timer_mode_override_ = -1;   // --timer-mode for this run only (never saved); a choice in the window replaces it
    int timer_mode_in_force() const;
    void open_timer_mode_window();
    void set_timer_mode(int mode);
    void menu_toggle_output_paced();
    void open_output_paced_window();
    RECT file_row_rect_ = {};   // header row (drag zone) in client coordinates
    RECT strip_rect_ = {};
    std::wstring last_rate_labels_[8];
    int last_rate_width_ = -1;
    int rate_names_width_ = -1;   // the box's width the Rate model names were last fitted to
    HWND help_window_ = nullptr;
    FocusKeeper focus_keeper_;
    HWND routing_window_ = nullptr;
    CompanionHost host_;
    std::vector<std::unique_ptr<CompanionWindow>> analysis_windows_;
    std::unique_ptr<CompanionWindow> channels_window_;
    void open_channels();
    void refresh_companions(int synth_half = -1);   // synth_half: see SynthUi::live_refresh
    void reap_companions();
    void close_companions();
    // (project decision of 12-11): a close that waits for a slow synthesizer keeps the window visible, grays out its controls
    // and says what it waits for; the outputs close on the controller's shutdown thread while this window keeps answering.
    bool closing_ = false;                   // from WM_CLOSE until the window is gone (or the close is refused)
    bool closing_shown_ = false;             // the grayed state and the closing text are showing
    std::vector<HWND> closing_disabled_;     // windows disabled for the close, enabled again if the close is refused
    std::wstring closing_text_;
    void begin_close();
    void show_closing_state();
    void finish_close(bool closed);
    bool closing_filter(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result);
    std::wstring closing_synth_name() const;
    format::NumberCulture controller_culture_;
    int combo_closed_h_ = 0;
    bool place_hidden_[3][4] = {};
    std::wstring layout_signature_;
    DWORD play_started_tick_ = 0, play_completed_tick_ = 0;
    DWORD play_open_ms_ = 0;         // how long an output that opened beside the window took after --play (0: open when Play returned)
    bool play_waits_open_ = false;   // it is still opening
    // P21-9XLOOK (--close-when-done only): the built-in synth still had messages to play when the close was due
    bool synth_still_playing();
    uint64_t done_close_least_ = UINT64_MAX;   // fewest messages waiting so far
    DWORD done_close_moved_tick_ = 0;          // when that number last fell
    bool done_close_waited_ = false;
    // (test switch --fm-lag-trace only): a sampler thread, every 250 ms from Play to Completed, of the engine's lag and the
    // FM synth's counters; its lines go into --report. Started with --play, stopped at Completed or when the report is written.
    struct LagTrace* lag_trace_ = nullptr;
    std::string lag_trace_text_;
    void lag_trace_start();
    void lag_trace_stop();
    bool thread_report_armed_ = false;   // --thread-report: the delay timer has been started (by --play or by the first Play)
    std::string synth_report_done_;      // --report: the synth figures taken when playback completed (the synth is closed again by the time the report is written)
    std::string synth_report();         // --report: the built-in synth's dropouts, late messages and the engine's behind figures
    const char* close_reason_ = nullptr;   // what ended an automated run (nullptr = the user closed it)
    std::string report_text_;
    int test_dialog_answer_ = 0;       // self-test: 1 Continue, 2 Cancel
    size_t sysmenu_key_index_ = 0;     // test pictures: the next key of --sysmenu-shot-keys
    bool test_dialog_seen_ = false;
    std::string compute_report();
    void set_close_reason(const char* reason);   //
    int64_t completed_events_ = 0;

public:
    std::string run_report() { return test_play_refusal_ + (report_text_.empty() ? compute_report() : report_text_); }

private:
    bool test_play_pending_ = false;
    std::string test_play_refusal_;   // set when the --play test switch refused to play (output not None)
    bool large_dialog_open_ = false;
};

} // namespace ui
} // namespace midibn
