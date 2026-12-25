// The main window's behaviour, without any presentation (Milestone 6).
//
// A port of the non-UI logic of v1's MainForm.cs: load orchestration with the
// large-file decision, output selection, the Rate-model state machine, queue
// and overflow settings, play preconditions, transport, statistics, and the
// state of every control. A frontend (Win32 today) feeds user actions in and
// draws `PlayerView`. Nothing here calls the operating system: the platform
// is reached through `PlayerEnvironment`.
//
// Threading: every method runs on the frontend's UI thread. The load runs on a
// worker thread and the engine reports from its own worker thread; both only
// record a flag and call `PlayerEnvironment::wake_ui` (thread-safe), after
// which the UI thread calls `pump()`.
#pragma once

#include "midibn/app/effective_speed.h"
#include "midibn/app/live_input.h"
#include "midibn/midi_input.h"
#include "midibn/app/error_text.h"
#include "midibn/app/rate_model.h"
#include "midibn/app/settings_store.h"
#include "midibn/analysis/workload_analysis.h"
#include "midibn/engine/playback_engine.h"
#include "midibn/overrides/override_snapshot.h"
#include "midibn/routing/track_routing.h"
#include "midibn/format/net_format.h"
#include "midibn/midi_loader.h"
#include "midibn/midi_output.h"
#include "midibn/platform.h"
#include "midibn/zip_archive.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace app {

// The answer of the Direct WinMM check for one output device (R1): can the notes be sent straight to its driver?
// `reason` (plain language, first letter lower case) says why not.
struct DirectProbeResult {
    bool usable = false;
    std::string reason;
};

struct PlayerEnvironment {
    std::shared_ptr<platform::EngineServices> services;
    platform::FileSystem* files = nullptr;
    // (REVIEW14 5): optional owner of `files`; a loader still running after a cancel (or after the window is
    // gone) keeps it alive through this. Without it, `files` must outlive every loader thread.
    std::shared_ptr<platform::FileSystem> files_owner;
    // WinMM device list (item 0 of the output list is always "None").
    std::function<std::vector<platform::OutputDeviceInfo>()> list_devices;
    // DD-057: when true the controller calls list_devices() at the first moment it needs the list (the first refresh()
    // after construction, the output selection, starting playback) instead of in its constructor, and until then its
    // view shows only "None". The Windows frontend starts the listing on another thread first and builds its window
    // meanwhile. Off by default: the controller then lists the devices in its constructor, as before.
    bool defer_device_listing = false;
    // When true, reading the output list again after the selected device has vanished (unplugged) makes the output None
    // without a warning dialog: the front end shows a short line instead (Android). Off: the warning is shown.
    bool quiet_output_removal = false;
    // Android: asked on the UI thread, in pump(), when playback stopped with an output failure while a device was
    // selected. True = the device was unplugged (not a failing cable): no "Playback error"; playback goes on from the frozen
    // position on None. Empty (Windows, Linux): every output failure is reported as before. With quiet_output_removal set, the
    // output list can also be read while playing or paused on None (a device returning in the same play session is found).
    std::function<bool()> output_unplugged;
    // (Windows): when true, a selected device that was unplugged stays in the view as a last entry "<name> (unplugged)",
    // selected, acting as None (no sound), until another output is picked; the saved output setting keeps the device's name.
    // Off on Android (its Java screen draws its own placeholder) and Linux.
    bool show_unplugged_placeholder = false;
    std::function<std::shared_ptr<platform::MidiOutput>()> create_winmm;
    std::function<std::shared_ptr<platform::MidiOutput>()> create_kdmapi;
    // Direct WinMM driver access (DD-085): the WinMM device played through the driver's own modMessage entry point.
    std::function<std::shared_ptr<platform::MidiOutput>()> create_winmm_direct;
    // Optional: a plain operating-system event for the large-file question handshake (the Windows 98 fork sets it; when empty the
    // loader waits on a std::condition_variable, as before).
    std::function<std::unique_ptr<platform::WakeEvent>()> create_answer_event;
    // R1: decides whether Direct mode can be used for a WinMM device id without opening the device. The controller runs it
    // on its own worker thread (it may block on a driver), once per device per session, when the output selection
    // changes; the box stays enabled until the answer arrives. Empty: nothing is known before the first Play.
    std::function<DirectProbeResult(uint32_t winmm_device_id)> probe_direct;
    // MIDI In (DD-231): the input device list and a factory for one opened-input object. Both empty = the platform
    // has no MIDI In (the menu entry is not offered).
    std::function<std::vector<platform::InputDeviceInfo>()> list_inputs;
    std::function<std::unique_ptr<platform::MidiInput>()> create_input;
    int pointer_size = 8;                          // CLR-style pointer size for v1's warning projection
    int64_t memory_warning_bytes = 0;              // large-MIDI memory warning threshold; 0 = built-in for the pointer size (32-bit: half the real address space, DD-114 draft)
    // 32-bit address-space limit used for the "too large for the x86 version" judgement when a front end lowers
    // memory_warning_bytes for another reason (for example the PC's RAM). 0 = judged against memory_warning_bytes, as before.
    int64_t architecture_limit_bytes = 0;
    bool x64_alternative = true;                   // false: the warning must not advise "Use the x64 version" (no x64 exists, Windows 98)
    std::function<int64_t()> private_bytes;       // process private commit, for the loading telemetry
    std::function<void()> wake_ui;                 // thread-safe: ask the UI thread to call pump()
    format::NumberCulture culture;
    // Remembered settings (Step 4): applied inside the constructor, before the first view. The output is matched by name
    // when the device list is read (an unknown name leaves the normal default). Off: everything starts from its default.
    bool has_initial_settings = false;
    RememberedSettings initial_settings;
};

// A message the frontend shows in a message box (v1 MessageBox.Show).
struct UiMessage {
    enum Kind { Information, Warning, Error };
    Kind kind = Information;
    std::string title;
    std::string text;
};

enum class ScrubKind { None, Queue, QueueAge, Rate };

// The engine could not apply a channel control (v1 PlaybackEngine.ChannelControlFailed); the Channels window shows it.
struct ChannelControlFailure {
    int channel = -1;
    ChannelAttribute attribute = ChannelAttribute::BankMsb;
    bool is_mute = false;       // the failed request was a mute / unmute: `attribute` is then only a placeholder (DD-033)
    std::string message;
};

struct NumericFieldView {
    int64_t value = 0;
    int64_t minimum = 0;
    int64_t maximum = 0;
    int64_t increment = 1;
    // 3 = the box shows the value divided by 1,000 with three decimals (microseconds as milliseconds, "0.100"); typing
    // accepts a decimal. The value, range and steps stay in the stored unit. 0 = a plain whole number.
    int decimals = 0;
    bool enabled = true;
    bool visible = true;
    // Pointer-gesture arithmetic when `scrub` is None (v1 ConfigureNumeric):
    int coarse_units = 1, coarse_pixels = 1, fine_units = 1, fine_pixels = 1;
    ScrubKind scrub = ScrubKind::None;
    std::string name;      // accessible name
    std::string tooltip;
    // the list of common values this box offers right now (a midibn::app::CommonBox as an int; -1 = none) and the
    // value marked "(default)" in it (-1 = none). It follows the chosen model: the queue box is a length, a waiting time or an
    // interval limit, and the processing box a bitrate, a rate or a time.
    int common_box = -1;
    int64_t common_default = -1;
    bool operator==(const NumericFieldView& o) const
    {
        return value == o.value && minimum == o.minimum && maximum == o.maximum && increment == o.increment && decimals == o.decimals &&
            enabled == o.enabled && visible == o.visible && coarse_units == o.coarse_units &&
            coarse_pixels == o.coarse_pixels && fine_units == o.fine_units && fine_pixels == o.fine_pixels &&
            scrub == o.scrub && name == o.name && tooltip == o.tooltip && common_box == o.common_box && common_default == o.common_default;
    }
};

struct StatisticsText {
    // Timeline / output, Queue now / maximum, Maximum rate, Output rate,
    // Events sent / dropped, Effective speed, Maximum lag, Current lag.
    std::string values[8];
    bool queue_limited = false;
    bool virtual_queue = false;
    bool age_pressure = false;
    int64_t occupied = 0;
    int64_t limit = 1;
    bool overflow_pulse = false;
    bool per_note_gate = false;   // wording of the speed/rate tooltips
    std::string speed_window_description = "250 ms";
    bool operator==(const StatisticsText& o) const
    {
        for (int i = 0; i < 8; ++i)
            if (values[i] != o.values[i]) return false;
        return queue_limited == o.queue_limited && virtual_queue == o.virtual_queue && age_pressure == o.age_pressure &&
            occupied == o.occupied && limit == o.limit && overflow_pulse == o.overflow_pulse &&
            per_note_gate == o.per_note_gate && speed_window_description == o.speed_window_description;
    }
};

struct SystemMenuState {
    bool apply_queue_limit_checked = false, apply_queue_limit_enabled = true;
    bool queue_age_checked = false, queue_age_enabled = true;
    bool chase_checked = true, chase_enabled = true;
    bool preserve_checked = false, preserve_enabled = true;
    bool output_paced_checked = false, output_paced_enabled = true;
    bool scale_interval_checked = false, scale_interval_enabled = true;
    bool track_routing_checked = false, track_routing_enabled = false;
    bool operator==(const SystemMenuState& o) const
    {
        return apply_queue_limit_checked == o.apply_queue_limit_checked && apply_queue_limit_enabled == o.apply_queue_limit_enabled &&
            queue_age_checked == o.queue_age_checked && queue_age_enabled == o.queue_age_enabled &&
            chase_checked == o.chase_checked && chase_enabled == o.chase_enabled &&
            preserve_checked == o.preserve_checked && preserve_enabled == o.preserve_enabled &&
            output_paced_checked == o.output_paced_checked && output_paced_enabled == o.output_paced_enabled &&
            scale_interval_checked == o.scale_interval_checked && scale_interval_enabled == o.scale_interval_enabled &&
            track_routing_checked == o.track_routing_checked && track_routing_enabled == o.track_routing_enabled;
    }
};

struct PlayerView {
    // File and output
    std::string open_button_text = "Open MIDI...";
    bool loading = false;
    std::string file_text = "No file loaded";
    std::string file_tooltip;
    std::string file_info;          // "\r\n" separated lines when compact
    std::string file_info_tooltip;
    std::string notice;             // a short line to show in place of file_text and file_info (show_notice); usually empty
    std::string notice_tooltip;
    int load_overall_permille = 0;
    int load_stage_permille = 0;
    std::string load_status;        // two lines
    std::string load_tooltip;
    std::string state_text = "Stopped";
    bool kdmapi_checked = false;
    // The "Direct WinMM" checkbox (it replaces the status text and the system-menu item). The tick is
    // session-only and off at the start. `direct_enabled` is false (greyed out, the tick kept) when Direct mode cannot be
    // used for the selected output: output None, KDMAPI ticked, no direct output on this system, or the selected device
    // was found unusable when playback last started. `direct_tooltip` says in plain sentences whether Direct mode is in
    // use, or why not, and what the user can do.
    bool direct_checked = false, direct_enabled = false;
    std::string direct_tooltip;
    // Unused since an earlier change (always empty); the Linux window still reads them.
    std::string output_path_text;
    std::string output_path_tooltip;
    std::string output_path_short;
    // MIDI In statistics line, empty while MIDI In is off: "Live in: 120 received, 118 played, 2 dropped".
    std::string live_input_text;
    std::string live_input_tooltip;
    std::vector<std::string> output_items;     // [0] = "None"
    int output_selected = 0;
    bool output_enabled = true;

    // Processing model
    bool queue_check_checked = false;
    bool queue_check_enabled = true;
    std::string queue_check_text = "Queue length limit:";
    std::string queue_check_tooltip;
    NumericFieldView queue_value;
    std::string events_label = "events";
    std::string overflow_label = "Overflow:";
    std::vector<std::string> overflow_items;
    int overflow_selected = 0;
    bool overflow_enabled = true;
    std::string overflow_tooltip;
    std::string rate_label = "Rate model:";
    RateModelChoice rate_choice = RateModelChoice::None;
    bool rate_forward_heading = false;
    std::string rate_tooltip;
    std::string service_value_label;
    NumericFieldView processing_value;
    std::string service_unit;
    bool service_unit_visible = false;
    bool din_visible = false;
    bool din_enabled = false;
    int slider_value = 0;
    bool slider_enabled = false;
    std::string slider_tooltip;

    // Tempo scale (layout A: one line in the Playback group heading on the desktop, a row above the play buttons on the phone)
    std::string tempo_label = "Tempo:";
    NumericFieldView tempo_value;   // percent; value 100 at every start
    std::string tempo_readout;      // e.g. "120 BPM -> 180 BPM (150 %)"

    // Playback
    std::string play_text = "Play";
    bool play_enabled = false;
    std::string play_tooltip;
    bool stop_enabled = false;
    bool seek_enabled = false;     // timeline, +-5 s, Analysis
    int64_t position_us = 0;
    int64_t duration_us = 0;

    // Statistics
    StatisticsText statistics;

    SystemMenuState menu;

    // True when everything except the changing readouts (statistics, position, state) is equal:
    // a frontend then only refreshes those readouts (display refresh while playing stays cheap).
    bool same_controls(const PlayerView& o) const
    {
        return open_button_text == o.open_button_text && loading == o.loading && file_text == o.file_text &&
            file_tooltip == o.file_tooltip && file_info == o.file_info && file_info_tooltip == o.file_info_tooltip && notice == o.notice && notice_tooltip == o.notice_tooltip &&
            load_overall_permille == o.load_overall_permille && load_stage_permille == o.load_stage_permille &&
            load_status == o.load_status && load_tooltip == o.load_tooltip && kdmapi_checked == o.kdmapi_checked &&
            output_path_text == o.output_path_text && output_path_tooltip == o.output_path_tooltip &&
            output_path_short == o.output_path_short && direct_checked == o.direct_checked &&
            direct_enabled == o.direct_enabled && direct_tooltip == o.direct_tooltip &&
            output_items == o.output_items && output_selected == o.output_selected && output_enabled == o.output_enabled &&
            queue_check_checked == o.queue_check_checked && queue_check_enabled == o.queue_check_enabled &&
            queue_check_text == o.queue_check_text && queue_check_tooltip == o.queue_check_tooltip &&
            queue_value == o.queue_value && events_label == o.events_label && overflow_label == o.overflow_label &&
            overflow_items == o.overflow_items && overflow_selected == o.overflow_selected &&
            overflow_enabled == o.overflow_enabled && overflow_tooltip == o.overflow_tooltip && rate_label == o.rate_label &&
            rate_choice == o.rate_choice && rate_forward_heading == o.rate_forward_heading && rate_tooltip == o.rate_tooltip &&
            service_value_label == o.service_value_label && processing_value == o.processing_value &&
            service_unit == o.service_unit && service_unit_visible == o.service_unit_visible && din_visible == o.din_visible &&
            din_enabled == o.din_enabled && slider_value == o.slider_value && slider_enabled == o.slider_enabled &&
            slider_tooltip == o.slider_tooltip && play_text == o.play_text && play_enabled == o.play_enabled &&
            play_tooltip == o.play_tooltip && stop_enabled == o.stop_enabled && seek_enabled == o.seek_enabled &&
            duration_us == o.duration_us && menu == o.menu && tempo_label == o.tempo_label && tempo_value == o.tempo_value;   // tempo_readout follows the position: a changing readout
    }
};

// the names of a list of songs, each for one line of a menu: at most 80 characters, without control characters.
// A longer one is shortened in the middle; where that would make different names look the same, the part in which they differ
// is kept too, and where even that does not tell them apart, "(song 3)", the place in the list, follows.
std::vector<std::string> song_menu_names(const std::vector<std::string>& labels);

class PlayerController {
public:
    explicit PlayerController(const PlayerEnvironment& environment);
    ~PlayerController();
    PlayerController(const PlayerController&) = delete;
    PlayerController& operator=(const PlayerController&) = delete;

    // ---- layout input from the frontend
    void set_compact(bool compact);
    bool compact() const { return compact_; }
    void set_timeline_dragging(bool dragging) { timeline_dragging_ = dragging; }

    // ---- state for drawing
    const PlayerView& view();
    std::vector<UiMessage> take_messages();
    // True while the window must refresh at display rate (playing or loading).
    bool needs_periodic_refresh();

    // ---- events (UI thread)
    // Completes a finished load and handles the engine's events; call after wake_ui.
    void pump();
    // A pending large-file decision to show; the frontend then calls answer_large_file().
    bool large_file_decision_pending(std::string& title, std::string& heading, std::string& text);
    void answer_large_file(bool accepted);

    // ---- file
    void open_file(const std::string& pathUtf8);
    // while the loaded file is a ZIP file holding more than one MIDI file, its MIDI files in archive order
    // (empty otherwise) and the index of the one loaded; open_zip_song loads another of them from the same ZIP file.
    const std::vector<zip::MidiMember>& zip_songs() const { return zip_songs_; }
    int zip_song_index() const { return zip_song_index_; }
    void open_zip_song(int index);
    std::string zip_song_label(int index) const;   // "folder/song.mid  (1,234 KB)" for the list
    // the one list the frontends' song menu shows, for a ZIP file holding more than one MIDI file and for a
    // format 2 file holding more than one song: empty when there is nothing to choose. In a ZIP file with several MIDI files
    // where the loaded one holds several songs, those songs take that file's place in the list.
    struct ListedSong {
        int zip_index = -1;   // the MIDI file in zip_songs(), or -1
        int sequence = -1;    // the song in a format 2 file, or -1
        std::string label;
        std::string menu_name;   // the label for one line of a menu (song_menu_names)
    };
    const std::vector<ListedSong>& listed_songs() const { return listed_songs_; }
    int listed_song_index() const { return listed_song_index_; }   // the one loaded, or -1
    std::string listed_songs_title() const;                        // "Songs in this zip" or "Songs in this file"
    void open_listed_song(int index);                              // loads it from the same file; an index outside does nothing
    // Test-only (v1 ForceLargeFilePreflightForTests / ForceLargeFileWarningForTests).
    void set_force_large_file_checks_for_tests(bool preflight, bool warning)
    {
        force_preflight_for_tests_ = preflight;
        force_warning_for_tests_ = warning;
    }
    // Cancel while loading (wantsDialog stays false); otherwise asks for the file dialog.
    void open_button_clicked(bool& wantsDialog);
    void cancel_load();
    bool loading() const { return loading_; }
    bool output_opening() const { return open_job_ != nullptr; }   // an output is being opened off the window thread
    bool has_song() const { return song_ != nullptr; }
    // (REVIEW7 2): the last load ended with "Unable to load MIDI file" (cleared when a new load starts). An
    // automated --open run fails on this, not on any other error message shown meanwhile.
    bool last_load_failed() const { return load_failed_; }
    const std::string& song_path() const { return file_path_; }
    std::shared_ptr<const Song> song() const { return song_; }

    // ---- output
    void set_kdmapi(bool checked);
    // DD-085: play WinMM devices through the driver's own entry point instead of midiOutShortMsg. Off by default,
    // session-only. A device that cannot be driven that way plays through standard WinMM, and the status says so.
    void toggle_direct_winmm();
    bool direct_winmm() const { return direct_checked_; }
    // R1 (self-test and unit tests): drop the session's cached Direct mode checks and ask again for the selected output;
    // whether a check for the selected output is still running.
    void forget_direct_checks();
    bool direct_check_pending() const;
    void select_output(int index);
    // the user picked row `row` of a list that showed `shown`. A list that is dropped down keeps its rows while devices
    // come and go, so the row's number alone could mean another device by now: the device is found by its name and its place among
    // that name. One that is gone changes nothing and is said, except the unplugged device that is waited for already.
    void select_output_shown(int row, const std::vector<std::string>& shown);
    // Reads the output device list again while stopped (devices come and go). The loaded file and all options stay; the selection
    // stays on the same device (by name), or becomes None with a warning when that device is gone. While playing or paused it only
    // gives an information message.
    void refresh_devices();
    // MIDI devices came or went (Windows: WM_DEVICECHANGE). Reads the output list again in every state; the selection
    // stays on the same device (name + place among devices of that name); the open output is never closed or opened again.
    void devices_changed();
    // (Windows hook for env.output_unplugged): true when the selected device is not in the output list any more: a relist
    // after it was opened already saw it missing (kept), or a fresh list read now lacks it (read every 50 ms for up to 400 ms).
    bool selected_output_is_gone();
    // How long the listings of devices_changed() took (milliseconds), for the test report.
    int device_listing_count() const { return listing_count_; }
    double device_listing_last_ms() const { return last_listing_ms_; }
    double device_listing_max_ms() const { return max_listing_ms_; }
    int output_selection() const { ensure_devices(); return output_index_; }
    // The KDMAPI tick, read directly (the same value as view().kdmapi_checked, without rebuilding the whole view; row 5).
    bool kdmapi_checked() const { return kdmapi_checked_; }

    // ---- MIDI In (DD-231; default off, not remembered as on; the ticked devices are remembered by name)
    bool live_input_available() const { return static_cast<bool>(env_.list_inputs) && static_cast<bool>(env_.create_input); }
    // Reads the input device list again (call when the menu opens); the ticked names stay ticked even while absent.
    void refresh_live_inputs();
    const std::vector<std::string>& live_input_items() const { return live_items_; }
    bool live_input_device_ticked(size_t index) const;
    void toggle_live_input_device(size_t index);
    bool live_input_on() const { return live_ && live_->running(); }
    // True (with the text for the Yes/No question) when a ticked input has the same name as the selected output: the
    // notes would go round in a circle if that device sends what it receives. The caller asks, then calls set_live_input_on.
    bool live_input_feedback_risk(std::string& question) const;
    void set_live_input_on(bool on);
    // "Live notes skip the song's queue" (on by default; remembered). Changes only how the built-in synth takes played keys.
    bool live_skips_queue() const { return live_skips_queue_; }
    void set_live_skips_queue(bool skip);
    // (step 4.7): the front end changed which KDMAPI provider is used. A KDMAPI stream that is open with the old provider is
    // closed (it would otherwise be kept open and reused), and when KDMAPI is the output it is opened again with the new one at once:
    // playing goes on from the same position with the usual state chase, MIDI In follows.
    void kdmapi_provider_changed();
    // the MIDI In window. MIDI In may be on with no input device chosen (it waits); a chosen device that is absent, closed by
    // its driver or stopped is reopened by itself (backoff, found again by name).
    struct LiveInputListItem {
        std::string name;
        bool ticked = false;
        bool connected = true;   // false: ticked earlier (remembered by name) but not in the system's list now
    };
    // Reads the list again; the connected devices first, then the remembered ones that are absent.
    std::vector<LiveInputListItem> live_input_list();
    void set_live_input_device(const std::string& name, bool ticked);
    // The system reported that MIDI devices came or went (Windows: WM_DEVICECHANGE): the running session looks at once.
    void live_input_devices_changed() { if (live_) live_->devices_changed(); }
    // Plain sentences for the MIDI In window: "MIDI In is off.", "On. Listening to X.", "On. Waiting for ..." plus one line per device.
    std::string live_input_status_text() const;

    // ---- remembered settings (the controller's part; the frontend adds its own window options)
    // The values to save now. The output name is the user's last choice, kept even while that device is absent.
    RememberedSettings remembered_settings() const;
    // The one-time note about the settings file (plain sentence, details below it): shown in the file-information
    // area while no file is loaded, and in its tooltip.
    void set_settings_note(const std::string& text, const std::string& detail);
    // a short line shown in place of the file name for kNoticeMicroseconds, with or without a song (view().notice; its
    // tooltip is the line and the detail). A file that begins to load takes it away. refresh() ends it, so a front end that does not
    // refresh by itself while nothing plays calls refresh() once after that time.
    void show_notice(const std::string& text, const std::string& detail);
    static const int64_t kNoticeMicroseconds = 8000000;

    // ---- transport
    void play_clicked();
    void stop_clicked();
    void seek_by(int64_t deltaUs);
    void seek_to(int64_t targetUs);
    // v1 PerformAnalysisSeek: seek; a paused player resumes after the seek.
    void analysis_seek(int64_t targetUs);
    void reset_statistics_clicked();
    int64_t selected_position() const { return selected_position_us_; }

    // ---- processing model
    void select_rate_choice(RateModelChoice choice);
    void set_queue_limit_checked(bool checked);
    void set_queue_value(int64_t value);
    // a sideways drag of the queue number gives each step here instead. Where a change restarts playback (the
    // interval polyphony limit or the forward-only queue's length while playing or paused, see set_queue_value), the box
    // shows the step and playback restarts once, with the last value, at end_queue_value_drag(); refresh() gives it over
    // itself after kQueueDragSettleMicroseconds without a step (an end the window never reported). Elsewhere a step
    // applies at once, as set_queue_value does. Typing, the list of common values and Up/Down keep using set_queue_value.
    void drag_queue_value(int64_t value);
    void end_queue_value_drag();
    static const int64_t kQueueDragSettleMicroseconds = 500000;
    void set_overflow_selection(int index);
    void set_processing_value(int64_t value);
    // a drag of the rate slider or of the rate's number gives each step here, as drag_queue_value does for the queue number:
    // where a change restarts playback (the note gate, Note start rate gate and Output rate gate while playing or paused) the slider and the
    // number show the step, and playback restarts once, with the last value, at end_rate_drag() (or after half a second without a step).
    // Elsewhere a step applies at once.
    void drag_slider(int sliderValue);
    void drag_processing_value(int64_t value);
    void end_rate_drag();
    // ---- tempo scale (10..400 %, 100 = off; session-only). Playing changes take effect at the current position.
    int tempo_percent() const { return tempo_box_; }   // the number shown in the box (the value that is, or is about to be, playing)
    // While a song plays, a new value is applied at most once every 50 ms (a long drag would otherwise add a map segment
    // for every mouse step); the latest one is applied by the next refresh() once 50 ms have passed, so the final number
    // is always the one playing. A value set when playback is not running, or after a pause of 50 ms, applies at once.
    void set_tempo_percent(int percent);
    int64_t tempo_changes_applied() const { return tempo_changes_applied_; }   // how many changes went to the engine (tests)
    // The Analysis shows the scaled song: its times are the file's times divided by the scale. These convert the
    // positions the player reports (file time) to the Analysis' time and back.
    int64_t analysis_time_from_song(int64_t songUs) const { return tempo_percent_ == 100 ? songUs : tempo_map_.to_timeline(songUs); }
    int64_t song_time_from_analysis(int64_t analysisUs) const { return tempo_percent_ == 100 ? analysisUs : tempo_map_.to_song(analysisUs); }
    void set_slider(int sliderValue);
    void din_preset();
    // Scrub arithmetic of a mapped numeric field: start value and signed pixel travel.
    int64_t scrub_value(bool processingField, int64_t start, int64_t pixels);

    // ---- system-menu toggles
    void toggle_apply_queue_limit_without_slowdown();
    void toggle_queue_age_limit();
    void toggle_state_chase();
    void toggle_preserve_pause_seek();
    void toggle_output_paced_timeline();
    // the Output-paced timeline allowance, 0 (None, the literal pause) .. 1,000,000 microseconds; 5,000 at first.
    int64_t output_paced_allowance_us() const { return output_paced_allowance_us_; }
    bool output_paced_timeline() const { return output_paced_; }   // the tool windows' tick
    void set_output_paced_allowance_us(int64_t microseconds);
    void toggle_scale_note_interval_by_traffic();

    // ---- statistics
    void set_effective_speed_window(int64_t microseconds);
    int64_t effective_speed_window() const { return effective_speed_.window_microseconds(); }
    // Samples the engine and rebuilds the statistics strings; call from the UI timer and after changes.
    void refresh();

    // ---- shutdown
    // Returns false (with a message queued) when the engine could not stop safely.
    bool shutdown();
    // (project decision of 12-11): shutdown() on a
    // thread of its own, so the window stays responsive while a slow synthesizer finishes its final reset and close (SnappySynth
    // 6-9 s). `done` runs on that thread once shutdown() has returned; the front end then calls finish_shutdown() on its own
    // thread. Between the two calls the front end calls nothing else on this controller (closing_output_name() excepted).
    // False: no thread could be started; nothing was done, call shutdown() instead. A second call while one runs returns true
    // and does nothing.
    bool begin_shutdown(std::function<void()> done);
    bool shutdown_running() const { return static_cast<bool>(shutdown_thread_); }
    // Waits for the shutdown thread and returns what shutdown() returned (false: a message is queued, the window stays).
    bool finish_shutdown();
    // The output a close waits for, in plain words ("KDMAPI", the WinMM device's name, ...): the front end's closing text.
    std::string closing_output_name() const { return opening_output_name(); }

    // ---- Track routing (v1 ApplyTrackRoute): stopped-only, session-only
    routing::RoutingSong routing_song() const;     // the loaded song as the planner reads it
    std::shared_ptr<const routing::CompiledTrackRoute> track_route() const { return track_route_; }
    routing::TrackRoutingSettings track_routing_settings() const { return track_routing_settings_; }
    bool track_routing_available();                // a file is loaded and playback is stopped
    // route == null restores the original routing. False with `error` set (v1 InvalidOperationException text).
    bool apply_track_route(std::shared_ptr<const routing::CompiledTrackRoute> route, bool explicitlyConfirmed,
        const routing::TrackRoutingSettings* settings, std::string& error);

    // ---- for the Analysis, Channels and Track routing windows
    // The loaded song as playback and Analysis see it (the routed view when a route is active).
    // At a tempo scale other than 100 % this is a copy whose times are the scaled ones (cached per scale).
    std::shared_ptr<engine::PlaybackSong> effective_song() const;
    // v1 CurrentAnalysisConfiguration (without the override projection).
    analysis::AnalysisConfiguration analysis_configuration();
    // v1 CaptureAnalysisOverrideSnapshot: the live forced values, 16 channels x 9 attributes.
    std::shared_ptr<const overrides::AnalysisOverrideSnapshot> capture_override_snapshot();
    // Counters the windows compare to learn that something changed (no events, no polling of the engine).
    uint64_t analysis_revision() const { return analysis_revision_; }   // a setting that Analysis shows changed
    uint64_t song_revision() const { return song_revision_; }           // loaded, unloaded or re-routed
    // v1 UpdateChannelSourceReadouts: the source value of each channel attribute at a position.
    bool chase_enabled() const { return chase_midi_state_; }
    // (DD-280): the front end calls this when the selected output reports that it is ready to take
    // notes (the BASSMIDI companion has loaded its soundfont): the new device gets the neutral baseline and the chase of
    // the current position now (playing), on resume (paused) or at the next Play (stopped), whatever the option says.
    void output_became_ready();
    int64_t playback_position_for_readouts();      // intended timeline while active, else the selected position
    engine::PlaybackEngine& engine() { return engine_; }
    // Platform services (threads, clock) for the windows' own worker tasks; the UI culture.
    const std::shared_ptr<platform::EngineServices>& services() const { return env_.services; }
    const format::NumberCulture& culture() const { return env_.culture; }
    std::function<void()> wake_ui() const { return env_.wake_ui; }
    // The Output rate readout in its long form ("12,345.6 events/sec"; the statistics cell shows a short
    // form in the compact layout), as the Analysis window's playback overlay shows it.
    const std::string& output_rate_text() const { return output_rate_text_; }
    const std::string& effective_speed_text() const { return effective_speed_text_; }
    // Channels window (Milestone 6): v1 MainForm.EngineChannelControlFailed queued for the window (at most 64 are
    // kept; the engine thread adds them and calls wake_ui); v1 ScheduleAnalysisRefresh after a forced channel
    // value changed; v1's text for windows that lost their song ("Loading new MIDI…", "MIDI loading cancelled.
    // No MIDI file is loaded.", "MIDI loading failed. No MIDI file is loaded." or "No MIDI file is loaded.").
    std::vector<ChannelControlFailure> take_channel_control_failures();
    void notify_overrides_changed() { schedule_analysis_refresh(); }
    std::string no_song_message() const;

private:
    void ensure_devices() const;
    // MIDI In
    std::shared_ptr<platform::MidiOutput> engine_output(const std::shared_ptr<platform::MidiOutput>& real);
    void update_live_input_view();
    std::unique_ptr<LiveInputSession> live_;
    std::vector<std::string> live_items_;              // input device names (from the last listing)
    std::vector<uint32_t> live_item_ids_;
    std::vector<std::string> live_ticked_names_;       // remembered by name
    bool live_skips_queue_ = true;                      // remembered; also kept in app::live_skips_queue()
    std::string live_problem_text_;
    struct Field {
        int64_t value = 0, minimum = 0, maximum = 0, increment = 1;
        void set_range(int64_t lo, int64_t hi)
        {
            minimum = lo;
            maximum = hi;
            if (value < lo) value = lo;
            if (value > hi) value = hi;
        }
        void set_value(int64_t v) { value = v < minimum ? minimum : v > maximum ? maximum : v; }
    };
    struct OverflowItem {
        engine::OverflowPolicy policy;
        const char* text;
    };
    struct LoadJob;
    struct Failure {
        std::string title;
        std::string message;
        bool worker_timeout = false;
    };

    // messages
    // A failure text of a lower layer: the plain sentence first, technical detail below it (error_text.h).
    void message(UiMessage::Kind kind, const std::string& title, const std::string& text);
    void message_explained(UiMessage::Kind kind, const std::string& title, const ErrorText& text);
    bool engine_failed(const engine::EngineError& error, const char* title);

    // processing model (MainForm.cs counterparts)
    engine::OverflowPolicy selected_overflow_policy() const;
    void populate_overflow_policies(bool ageMode, engine::OverflowPolicy requested);
    void overflow_policy_changed();
    void configure_queue_limit_controls();
    void set_queue_age_limit_enabled(bool enabled);
    void apply_rate_choice(RateModelChoice choice);
    void synchronize_rate_processing();
    void configure_service_controls();
    void apply_processing_microseconds(int64_t microseconds, bool fromNumeric);
    void apply_midi_bitrate(int64_t bitrate, bool fromNumeric);
    void apply_events_per_second(int64_t rate, bool fromNumeric);
    void update_processing_summary(int64_t microseconds);
    void update_bitrate_summary();
    void update_event_rate_summary(int64_t rate);
    bool is_unsupported_forward_queue_selection();
    bool forward_only_queue();                 //
    bool refuse_forward_only_change(bool limitingModel, bool queueCheck, bool applyWithoutSlowdown,
        engine::OverflowPolicy policy);        //
    void apply_queue_value(int64_t value);     // set_queue_value's change itself
    bool start_pending() const;                // playback starts by itself when the output is open
    bool output_changing() const;              // a playing song goes on when its new output is open
    bool queue_value_restarts();               // set_queue_value's restart condition
    int queue_value_meaning() const;           // 0 interval polyphony, 1 waiting time, 2 length
    bool rate_value_restarts();                //
    void hold_rate_step(int64_t value, int sliderValue);
    void commit_rate_drag();
    bool rate_drag_pending_ = false;           // a rate shown in the slider and the number, not yet given over
    int64_t rate_drag_value_ = 0;
    int64_t rate_drag_at_us_ = 0;              // clock_microseconds() of the last drag step
    std::string notice_, notice_detail_;
    int64_t notice_at_us_ = 0;
    void commit_queue_drag();                  // gives a waiting drag value over (one restart)
    bool queue_drag_pending_ = false;          // a drag value shown in the box but not yet given over
    int64_t queue_drag_value_ = 0;
    int queue_drag_meaning_ = 0;
    int64_t queue_drag_at_us_ = 0;             // clock_microseconds() of the last drag step
    bool engine_active();
    engine::ProcessingMode selected_processing_mode() const;
    bool restart_for_processing_mode_change(engine::PlaybackState previousState, const std::function<void()>& configureAfterStop);
    void apply_menu_toggle(const std::function<void()>& change);   // now, or with a restart at the same place while playing
    bool try_restart_for_processing_mode_change(engine::PlaybackState previousState,
        const std::function<void()>& configureAfterStop = std::function<void()>());
    void schedule_analysis_refresh();

    // output
    // opening an output has two parts. The plan (window thread) maps the selection to an output object and a
    // device number and closes the previous output; the open itself can take seconds (a KDMAPI provider loading its
    // SoundFont: SVMS with a big SFZ 6-9 s, SnappySynth 3.6-5.6 s) and runs on its own thread when the output says so
    // (MidiOutput::open_may_block). The window shows "Opening..."; pump() finishes what the open was for.
    struct OutputOpenPlan {
        std::shared_ptr<platform::MidiOutput> output;     // opened first
        std::shared_ptr<platform::MidiOutput> fallback;   // standard WinMM when the direct attempt fails (DD-085)
        uint32_t device_id = 0;
        bool close_first_on_fallback = false;              // the failed direct output was the active one: closed before WinMM opens
    };
    struct OpenJob;
    enum class OpenPurpose { Play, ChangeOutput, LiveFollow };
    std::shared_ptr<platform::MidiOutput> open_selected_output(Failure& failure);
    bool plan_output_open(OutputOpenPlan& plan, Failure& failure);
    std::shared_ptr<platform::MidiOutput> finish_output_open(const OpenJob& job, Failure& failure);
    void begin_output_open(OpenPurpose purpose);
    void keep_closes_not_done(OpenJob& job);
    void output_open_finished();
    void complete_output_open(OpenPurpose purpose, const std::shared_ptr<platform::MidiOutput>& selected, Failure failure, bool cancelled);
    void change_output_failed(const Failure& failure);
    void abandon_output_open();   // shutdown: the open thread is left to finish by itself
    std::string opening_output_name() const;
    void close_output(const std::shared_ptr<platform::MidiOutput>& output);
    void release_active_unless(const std::shared_ptr<platform::MidiOutput>& keep);
    void direct_status(bool& enabled, std::string& tooltip) const;
    // R1: the cached answer of the check for the selected output (false: unknown or pending).
    bool direct_known_unusable(std::string& reason) const;
    void start_direct_probe() const;   // starts the check for the selected output when it has not been asked yet
    void output_setting_changed();
    bool continue_on_none_after_unplug();   // the output failed because the device was unplugged: carry on on None

    // song and load
    // zipMember: zipIndex: its place in zip_songs(), for a ZIP file with two files of one name; sequence: LoadFlowOptions::sequence; shownName: that song's name while loading
    void begin_load(const std::string& path, const std::string& zipMember = std::string(), int sequence = -1,
        const std::string& shownName = std::string(), int zipIndex = -1);
    void list_songs();   // fills listed_songs_ from the loaded song and its ZIP file
    void unload_current_song();
    void finish_load(std::shared_ptr<LoadJob> job);
    void update_load_status();
    void update_loading_file_telemetry(bool force);
    void reset_loading_telemetry_state();
    void begin_loading_decision_pause();
    void end_loading_decision_pause();
    void load_cleared_presentation();
    int64_t clock_microseconds();
    void reset_live_measurements();
    void restart_live_measurement_windows();
    void perform_seek(int64_t targetMicroseconds);

    PlayerEnvironment env_;
    std::shared_ptr<platform::MidiOutput> winmm_;
    std::shared_ptr<platform::MidiOutput> kdmapi_;
    std::shared_ptr<platform::MidiOutput> direct_;
    std::shared_ptr<platform::MidiOutput> null_;
    std::shared_ptr<platform::MidiOutput> active_output_;
    // The device list is filled by ensure_devices() (mutable: a const reader may be the first to need it).
    mutable std::vector<platform::OutputDeviceInfo> devices_;
    mutable std::vector<std::string> output_items_;
    bool gone_seen_ = false;       // a relist saw the selected device missing while it was in use
    std::string awaited_device_;   // non-empty = the placeholder "<name> (unplugged)" is shown and selected (output None)
    int awaited_ordinal_ = 0;      // its place among listed devices of that name
    mutable int output_index_ = 0;
    mutable std::string pending_output_name_;   // remembered output, matched when the device list is read
    std::string remembered_output_name_;        // the user's last output choice (saved)
    std::string settings_note_, settings_note_detail_;
    bool constructed_ = false;
    mutable bool devices_ready_ = true;   // false only while PlayerEnvironment::defer_device_listing has not been honoured yet
    bool kdmapi_checked_ = false;
    bool direct_checked_ = false;
    bool switching_output_ = false;
    bool play_after_stop_pending_ = false;   // Play waits for the last Stop's background reset (pump())
    bool final_reset_hung_reported_ = false;
    bool load_failed_ = false;   // (REVIEW7 2)
    // (REVIEW14 4): the engine's handlers (called on its threads, possibly from a copy taken just before this
    // object clears them) run under this guard and do nothing once the destructor has marked it dead.
    struct CallbackGuard { std::mutex mutex; bool alive = true; };
    std::shared_ptr<CallbackGuard> callback_guard_ = std::make_shared<CallbackGuard>();
    // an output being opened on its own thread (null: none). While it runs nothing else touches that output.
    std::shared_ptr<OpenJob> open_job_;
    OpenPurpose open_purpose_ = OpenPurpose::Play;
    bool open_cancelled_ = false;      // Stop pressed (or another song) meanwhile: the output stays open, nothing starts
    bool open_again_ = false;          // the output choice changed meanwhile: close what was opened and open the new choice
    bool open_start_paused_ = false;   // ChangeOutput: playback was paused when the output changed
    // (DD-417): ChangeOutput in Wait mode: the first message the old output had not taken (-1: none), and the
    // position it belongs to (a seek while the new output opens makes it stale).
    int32_t open_resume_event_index_ = -1;
    int64_t open_resume_position_us_ = 0;
    std::shared_ptr<engine::PlaybackSong> open_song_;
    // outputs to close once no final reset runs (closing one while the engine's background reset is inside it
    // crashed the player: KDMAPI off while playing with SnappySynth, exit 0xC0000005). Closed by the next open job before it
    // opens, else by pump() when the reset has finished.
    std::vector<std::shared_ptr<platform::MidiOutput> > deferred_closes_;
    void close_deferred_outputs();
    // the device may not have seen this song's state. True after an output change while stopped; Play then asks
    // the engine for a clean start (also when the output object differs from the last start's, or the song is new).
    bool output_changed_since_start_ = false;
    std::shared_ptr<engine::PlaybackSong> last_started_song_;
    const platform::MidiOutput* last_started_output_ = nullptr;
    // Result of the last attempt to open the selected device on the direct path (for the status line).
    enum class DirectOutcome { NotTried, InUse, Unavailable };
    DirectOutcome direct_outcome_ = DirectOutcome::NotTried;
    struct DirectProbeState;                    // R1: answers of the check per device id (shared with the worker threads)
    std::shared_ptr<DirectProbeState> probe_;
    int direct_outcome_device_ = -1;            // output list index the outcome belongs to
    int listing_count_ = 0;                     // listings made by devices_changed()
    double last_listing_ms_ = 0, max_listing_ms_ = 0;
    std::string direct_outcome_text_;           // InUse: the output's own description; Unavailable: the reason

    std::shared_ptr<Song> song_;
    std::string file_path_;
    std::vector<zip::MidiMember> zip_songs_;    // the loaded ZIP file's MIDI files when it holds more than one
    int zip_song_index_ = -1;
    std::string zip_song_name_;                 // the MIDI file loaded from a ZIP file (also when it holds only one)
    std::vector<ListedSong> listed_songs_;      //
    int listed_song_index_ = -1;
    std::vector<std::string> sequence_names_;   // the names of a format 2 file's songs when it holds more than one
    std::shared_ptr<engine::PlaybackSong> playback_song_;
    std::shared_ptr<engine::PlaybackSong> engine_song_;
    std::shared_ptr<const routing::CompiledTrackRoute> track_route_;
    routing::TrackRoutingSettings track_routing_settings_;
    uint64_t analysis_revision_ = 0;
    uint64_t song_revision_ = 0;
    int64_t selected_position_us_ = 0;
    // Tempo scale (DD-180): percent, 100 at every start, never saved.
    int tempo_percent_ = 100;                        // the scale applied to the engine (and shown by the Analysis)
    int tempo_box_ = 100;                            // the number in the box; ahead of tempo_percent_ only while a change waits for its 50 ms
    int64_t tempo_applied_at_us_ = 0;                // clock_microseconds() of the last change given to the engine
    bool tempo_applied_once_ = false;
    int64_t tempo_changes_applied_ = 0;
    void apply_tempo_if_due(bool force);             // gives a waiting change to the engine (throttle, see set_tempo_percent)
    models::TimeMap tempo_map_;                     // the Analysis' view of the scale (song time <-> scaled time)
    mutable std::shared_ptr<engine::PlaybackSong> scaled_source_;   // the song the scaled copy below was made from
    mutable std::shared_ptr<engine::PlaybackSong> scaled_song_;
    mutable int scaled_percent_ = 100;

    EffectivePlaybackSpeed effective_speed_;
    RollingOutputRate output_rate_;
    int64_t last_dropped_events_ = 0;
    // MIDI In's shared-mode own-engine figures at the song's last statistics reset (see add_shared_live_counts)
    uint64_t shared_live_epoch_ = ~uint64_t(0);
    SharedLiveCounts shared_live_base_;
    void add_shared_live_counts(engine::PlaybackSnapshot& snapshot);
    int64_t overflow_visible_until_us_ = 0;
    std::string output_error_;
    engine::PlaybackState last_statistics_state_ = engine::PlaybackState::Stopped;
    StatisticsText statistics_;
    // row 2: a figure's text is made again only when what it is made from changed. Each memo keeps the inputs of the text
    // it holds (whole numbers; a decimal figure by its bit pattern); all of them are dropped when the compact form or the number
    // culture (decimal and group separators) is not the one they were made with.
    template <size_t N> struct Memo { bool has = false; std::array<int64_t, N> key{}; std::string text; };
    struct StatMemo {
        bool valid = false;
        bool compact = false;
        format::NumberCulture culture;
        Memo<2> time, event_counts;   // timeline/output times; processed + dropped events
        Memo<3> queue;
        Memo<2> output_rate_cell, output_rate_plain, speed;
        Memo<1> max_lag, cur_lag, speed_window;
    };
    StatMemo stat_memo_;
    std::string output_rate_text_ = "\xE2\x80\x94";
    std::string effective_speed_text_ = "\xE2\x80\x94";

    bool compact_ = false;
    bool timeline_dragging_ = false;

    // the state MainForm keeps in fields
    bool per_note_gate_ = false;
    bool delayed_note_off_ = false;
    bool note_attack_limit_ = false;
    bool output_rate_limit_ = false;
    bool apply_queue_limit_without_slowdown_ = false;
    bool chase_midi_state_ = true;
    bool preserve_queue_ = false;
    bool output_paced_ = false;
    int64_t output_paced_allowance_us_ = kDefaultOutputPacedAllowanceUs;   // 125 ms at first (the constructor gives it to the engine)
    bool scale_note_interval_ = false;
    bool queue_age_limit_enabled_ = false;
    bool interval_polyphony_limit_enabled_ = false;
    bool remembered_ordinary_queue_limit_enabled_ = false;
    int remembered_event_count_limit_ = engine::EngineCore::kDefaultQueueLengthLimit;
    int remembered_interval_polyphony_limit_ = engine::EngineCore::kDefaultIntervalPolyphonyLimit;
    int64_t remembered_queue_age_limit_ = engine::EngineCore::kDefaultQueueAgeLimitMicroseconds;
    engine::OverflowPolicy remembered_event_overflow_policy_ = engine::OverflowPolicy::DropNewest;
    engine::OverflowPolicy remembered_age_overflow_policy_ = engine::OverflowPolicy::ClearBufferAndCatchUp;
    RateModelChoice selected_rate_choice_ = RateModelChoice::None;
    models::ServiceDurationMode last_ordinary_service_mode_ = models::ServiceDurationMode::ProcessingTime;
    int64_t remembered_processing_us_ = 100;
    int64_t remembered_gate_us_ = 100;
    int64_t remembered_delayed_note_off_us_ = 100;
    int64_t remembered_ordinary_event_rate_ = 10000;
    int64_t remembered_attack_rate_ = 100;
    int64_t remembered_output_rate_ = 10000;

    // the controls' own values
    bool queue_check_ = false;
    Field queue_value_;
    std::vector<OverflowItem> overflow_items_;
    int overflow_selected_ = 0;
    Field processing_value_;
    int slider_value_ = 0;
    std::string queue_check_tooltip_;
    std::string queue_value_tooltip_;
    std::string queue_value_name_;
    std::string events_label_;
    std::string overflow_tooltip_;
    std::string processing_tooltip_;
    std::string slider_tooltip_;
    std::string processing_name_;

    // load
    std::shared_ptr<LoadJob> load_job_;
    bool loading_ = false;
    int load_generation_ = 0;
    std::string loading_file_name_;
    int64_t load_started_ticks_ = 0;
    int64_t load_pause_started_ticks_ = 0;
    int64_t load_paused_ticks_ = 0;
    int64_t last_telemetry_second_ = -1;
    std::string last_telemetry_text_;
    std::string last_load_status_;
    std::string last_tooltip_stage_;
    std::string loading_file_text_;
    int load_overall_permille_ = 0;
    int load_stage_permille_ = 0;
    std::string load_status_text_;
    std::string load_tooltip_text_;
    bool decision_shown_ = false;
    bool force_preflight_for_tests_ = false;
    bool force_warning_for_tests_ = false;

    std::vector<UiMessage> messages_;
    int no_song_reason_ = 0;    // 0 none, 1 loading cancelled, 2 loading failed
    std::mutex channel_failure_mutex_;
    std::vector<ChannelControlFailure> channel_failures_;
    std::atomic<int> ended_flag_{ 0 };
    std::mutex event_mutex_;
    std::vector<engine::EngineError> failures_;
    PlayerView view_;
    engine::PlaybackEngine engine_;   // last: destroyed first, so its worker cannot call a dead member
    // begin_shutdown()'s thread (null: none). After engine_, so it is joined before the engine goes.
    std::atomic<bool> shutdown_result_{ false };
    std::unique_ptr<platform::Thread> shutdown_thread_;
};

} // namespace app
} // namespace midibn
