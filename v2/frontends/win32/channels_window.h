// The Channels window (v1 ChannelMonitorForm): a top-level window with the 16-channel grid, the explanation
// line, the system-menu "Always on top" item, and auto-fit of the window to the grid. companion.h describes how
// the main window hosts it; create_channels_window() is the factory. This header adds what tests need.
#pragma once

#include "channel_grid.h"
#include "companion.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace ui {

// Posted by the session when an engine completion arrived (any thread).
const UINT WM_MIDIBN_CHANNELS_WAKE = WM_APP + 32;
// Posted after a forced value changed: the Analysis windows must refresh (v1 ScheduleAnalysisRefresh).
const UINT WM_MIDIBN_CHANNELS_REFRESH = WM_APP + 33;

// The show command used when the window opens (tests use SW_SHOWNOACTIVATE or SW_SHOWMINNOACTIVE).
extern int g_channels_window_show_command;

class ChannelEditorWindow;

class ChannelsWindow : public CompanionWindow {
public:
    ~ChannelsWindow() override;
    // Null when no song is loaded (v1 ShowChannelMonitor does nothing then).
    static std::unique_ptr<ChannelsWindow> create(CompanionHost& host);

    HWND hwnd() const override { return window_; }
    void on_refresh() override;
    void on_scale_changed() override;
    void close() override;

    // ---- for tests and tools
    app::ChannelSession& session() { return *session_; }
    ChannelGrid& grid() { return grid_; }
    bool routing_button_visible() const { return routing_button_ && IsWindowVisible(routing_button_); }
    HWND routing_button() const { return routing_button_; }
    HWND editor_button() const { return editor_button_; }
    ChannelEditorWindow* editor() const { return editor_.get(); }
    bool auto_fit_enabled() const { return auto_fit_; }
    bool always_on_top() const { return always_on_top_; }
    void fit_window_to_grid(bool includeHeight);
    // Writes the window's client area (drawn by its own paint code, never from the screen) as a 32-bit BMP.
    bool write_bitmap(const std::wstring& path);
    std::wstring explanation_text() const;
    void set_always_on_top(bool on);

private:
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);   // R12FIX: false once destroyed
    ChannelsWindow(CompanionHost& host);
    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);
    bool initialize();
    void build_children();
    app::ChannelSongInfo build_info();
    void process_session_output();
    void update_timers();
    void layout();
    int top_row_height() const;
    void update_routing_button();
    void show_presets_menu();
    void open_editor();   // "Adjust channels", or forward with it
    void adjust_cell(int row, int column);   // a middle click on the grid
    void preset_command(int cmd);   // what a line of that menu does
    void save_presets();
    void save_current_as();
    void apply_preset_at(const app::ChannelPreset& preset);
    int label_height(int width);
    RECT work_area() const;
    void clamp_to_work_area();
    int outer_width_for_client(int clientWidth) const;
    void note_manual_resize();
    double scale_factor() const;

    CompanionHost host_;
    std::shared_ptr<std::atomic<HWND> > wake_target_;
    std::unique_ptr<app::PlaybackEngineChannels> access_;
    std::unique_ptr<app::ChannelSession> session_;
    ChannelGrid grid_;
    HWND window_ = nullptr;
    HWND routing_button_ = nullptr;          // "Track routing..." at the right end of the top row; hidden unless routing is available
    HWND explanation_ = nullptr;
    HWND presets_button_ = nullptr;          // top row (item 2); item 3 adds "Show song values" beside it
    HWND editor_button_ = nullptr;           // "Adjust channels", beside Presets
    std::unique_ptr<ChannelEditorWindow> editor_;
    HWND song_values_box_ = nullptr;         // "Show song values" (item 3): on at start, never remembered
    std::vector<app::ChannelPreset> user_presets_;   // what the user saved (Save current as, Import)
    int preset_mode_ = 0;                    // app::PresetMode: 0 release other forced values first, 1 add on top
    uint64_t seen_view_revision_ = ~0ull;
    bool auto_fit_ = true;
    bool fitting_ = false;
    bool in_size_move_ = false;
    bool settled_ = false;
    SIZE size_at_enter_ = { 0, 0 };
    double canonical_client_width_ = 1240;
    double canonical_client_height_ = 430;
    bool always_on_top_ = false;
    bool follow_up_timer_ = false;
    bool closing_ = false;
};

} // namespace ui
} // namespace midibn
