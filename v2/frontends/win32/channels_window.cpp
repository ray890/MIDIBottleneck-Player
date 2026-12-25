// The Channels window (v1 ChannelMonitorForm). See channels_window.h.
//
// Presentation differences from v1 (all deliberate improvements; listed in the milestone report):
//  * columns also widen to fit their values (v1 sized them to their headings only and cut "123,456" to "123...");
//  * no cell-selection highlight (the editor shows which cell is being edited);
//  * right-click "Auto" failures show a tip under the cell (v1 dropped the error); a stale error is cleared
//    from the editor's tooltip after a later success;
//  * minimizing does not switch auto-fit off (only a user resize or maximize does).
#include "channels_window.h"
#include "channel_editor_window.h"
#include "controls.h"   // attach_scaled_button
#include "win32_platform.h"   // openable_path
#include "stay_in_back.h"   //

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>

namespace midibn {
namespace ui {

int g_channels_window_show_command = SW_SHOW;

namespace {

const wchar_t kChannelsClass[] = L"MIDIBottleneckV2Channels";
const UINT kCmdAlwaysOnTop = 0x1F30;   // v1 SystemMenuAlwaysOnTop
const UINT_PTR kFollowUpTimer = 0x7201;

std::string file_name_of(const std::string& path)
{
    size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::unique_ptr<app::ChannelSession> make_session(CompanionHost& host, app::ChannelEngineAccess* access,
    const std::shared_ptr<std::atomic<HWND> >& target)
{
    app::ChannelSession::Host sh;
    sh.engine = access;
    sh.culture = host.controller->culture();
    sh.wake = [target] {
        HWND h = target->load();
        if (h) PostMessageW(h, WM_MIDIBN_CHANNELS_WAKE, 0, 0);
    };
    app::PlayerController* controller = host.controller;
    sh.overrides_changed = [controller, target] {
        controller->notify_overrides_changed();
        HWND h = target->load();
        if (h) PostMessageW(h, WM_MIDIBN_CHANNELS_REFRESH, 0, 0);
    };
    return std::unique_ptr<app::ChannelSession>(new app::ChannelSession(sh));
}


// ---------------------------------------------------------------- presets: small modal windows (item 2)

const wchar_t kPresetDialogClass[] = L"MIDIBottleneckV2PresetDialog";
enum { kIdOk = 1, kIdCancel = 2, kIdEdit = 5, kIdList = 6, kIdRename = 10, kIdDelete = 11, kIdImport = 12, kIdExport = 13 };

struct PresetDialog {
    bool manage = false;
    HWND hwnd = nullptr, owner = nullptr, edit = nullptr, list = nullptr;
    UiContext* ctx = nullptr;
    bool done = false, accepted = false;
    std::wstring text;                                    // the name field (text mode)
    std::vector<app::ChannelPreset>* presets = nullptr;   // manage mode: the user's presets, edited in place
    std::function<void()> changed;                        // manage mode: called after every change (the caller saves)
};

HWND add_control(PresetDialog& d, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(cls[0] == L'E' ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style, d.ctx->px(x), d.ctx->px(y), d.ctx->px(w),
        d.ctx->px(h), d.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(d.ctx->ui_font()), TRUE);
    return c;
}

std::wstring read_edit(HWND edit)
{
    int n = GetWindowTextLengthW(edit);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(edit, &s[0], n + 1);
    s.resize(static_cast<size_t>(n));
    return s;
}

std::string utf8_of(const std::wstring& w)
{
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

void fill_preset_list(PresetDialog& d)
{
    SendMessageW(d.list, LB_RESETCONTENT, 0, 0);
    int widest = 0;   // a name longer than the list was cut; now the list can be moved sideways
    for (size_t i = 0; i < d.presets->size(); ++i) {
        const std::wstring name = W((*d.presets)[i].name);
        SendMessageW(d.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        widest = std::max(widest, d.ctx->text_width(name) + d.ctx->px(10));
    }
    SendMessageW(d.list, LB_SETHORIZONTALEXTENT, static_cast<WPARAM>(widest), 0);
}

bool run_text_dialog(HWND owner, UiContext& ctx, const std::wstring& title, const std::wstring& prompt, std::wstring& text);
bool pick_file(HWND owner, bool save, std::wstring& path);

// Rename and Delete act on the chosen preset; with none chosen they did nothing, without a word. Now one is always
// chosen (the one after a deleted one), and with an empty list both are grey.
void choose_preset(PresetDialog& d, int index)
{
    const int count = static_cast<int>(d.presets->size());
    if (count > 0) SendMessageW(d.list, LB_SETCURSEL, std::max(0, std::min(index, count - 1)), 0);
    ui::turn_control(GetDlgItem(d.hwnd, kIdRename), count > 0);
    ui::turn_control(GetDlgItem(d.hwnd, kIdDelete), count > 0);
}

void manage_command(PresetDialog& d, int id)
{
    int sel = static_cast<int>(SendMessageW(d.list, LB_GETCURSEL, 0, 0));
    std::vector<app::ChannelPreset>& list = *d.presets;
    if (id == kIdRename && sel >= 0 && sel < static_cast<int>(list.size())) {
        std::wstring name = W(list[static_cast<size_t>(sel)].name);
        if (run_text_dialog(d.hwnd, *d.ctx, L"Rename preset", L"New name:", name)) {
            std::string clean = app::clean_preset_name(utf8_of(name));
            bool clash = clean.empty();
            for (size_t i = 0; i < list.size(); ++i) if (static_cast<int>(i) != sel && list[i].name == clean) clash = true;
            std::vector<app::ChannelPreset> builtin = app::builtin_channel_presets();
            for (size_t i = 0; i < builtin.size(); ++i) if (builtin[i].name == clean) clash = true;
            if (clash) MessageBoxW(d.hwnd, L"That name is empty or already used by another preset.", L"Rename preset", MB_OK | MB_ICONINFORMATION);
            else {
                list[static_cast<size_t>(sel)].name = clean;
                fill_preset_list(d);
                choose_preset(d, sel);
                d.changed();
            }
        }
    }
    else if (id == kIdDelete && sel >= 0 && sel < static_cast<int>(list.size())) {
        std::wstring q = L"Delete the preset \"" + W(list[static_cast<size_t>(sel)].name) + L"\"? This cannot be undone.";
        if (MessageBoxW(d.hwnd, q.c_str(), L"Delete preset", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
            list.erase(list.begin() + sel);
            fill_preset_list(d);
            choose_preset(d, sel);
            d.changed();
        }
    }
    else if (id == kIdExport) {
        std::wstring path;
        if (list.empty()) MessageBoxW(d.hwnd, L"There are no saved presets to export.", L"Export presets", MB_OK | MB_ICONINFORMATION);
        else if (pick_file(d.hwnd, true, path)) {
            std::string text = app::export_channel_presets(list);
            FILE* f = _wfopen(win32::openable_path(path).c_str(), L"wb");
            bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
            if (f) fclose(f);
            if (!ok) MessageBoxW(d.hwnd, L"The file could not be written.", L"Export presets", MB_OK | MB_ICONWARNING);
        }
    }
    else if (id == kIdImport) {
        std::wstring path;
        if (!pick_file(d.hwnd, false, path)) return;
        FILE* f = _wfopen(win32::openable_path(path).c_str(), L"rb");
        if (!f) {
            MessageBoxW(d.hwnd, L"The file could not be opened.", L"Import presets", MB_OK | MB_ICONWARNING);
            return;
        }
        std::string text;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0 && text.size() < (1u << 20)) text.append(buf, n);
        fclose(f);
        int bad = 0, added = 0, replaced = 0, left_out = 0;
        // line by line, because the reader stops at a full list and called the presets after it lines it could not read
        std::vector<app::ChannelPreset> got;
        for (size_t at = 0; at < text.size();) {
            size_t end = text.find_first_of("\r\n", at);
            if (end == std::string::npos) end = text.size();
            int unread = 0;
            const std::vector<app::ChannelPreset> one = app::import_channel_presets(text.substr(at, end - at), unread);
            got.insert(got.end(), one.begin(), one.end());
            bad += unread;
            at = end + 1;
        }
        for (size_t i = 0; i < got.size(); ++i) {
            bool found = false;
            for (size_t j = 0; j < list.size(); ++j)
                if (list[j].name == got[i].name) {
                    list[j] = got[i];
                    found = true;
                    ++replaced;
                    break;
                }
            if (!found && list.size() < app::kMaximumChannelPresets) {
                list.push_back(got[i]);
                ++added;
            } else if (!found) {
                ++left_out;
            }
        }
        fill_preset_list(d);
        choose_preset(d, std::max(sel, 0));
        if (added + replaced > 0) d.changed();
        std::wstring m = std::to_wstring(added) + (added == 1 ? L" preset added" : L" presets added");
        if (replaced > 0) m += L", " + std::to_wstring(replaced) + L" with the same name replaced";
        if (left_out > 0) m += L"; " + std::to_wstring(left_out) + L" did not fit (the list is full)";
        if (bad > 0) m += L"; " + std::to_wstring(bad) + (bad == 1 ? L" line could not be read" : L" lines could not be read");
        m += L".";
        MessageBoxW(d.hwnd, m.c_str(), L"Import presets", MB_OK | MB_ICONINFORMATION);
    }
}

LRESULT CALLBACK preset_dialog_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    PresetDialog* d = reinterpret_cast<PresetDialog*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        d = static_cast<PresetDialog*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
        d->hwnd = window;
    }
    if (!d) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == kIdOk && !d->manage) {
            d->text = read_edit(d->edit);
            d->accepted = true;
            d->done = true;
        }
        else if (id == kIdCancel || (id == kIdOk && d->manage)) d->done = true;
        else if (d->manage && id == kIdList) {
            if (HIWORD(wParam) == LBN_DBLCLK) manage_command(*d, kIdRename);
        }
        else if (d->manage) manage_command(*d, id);
        return 0;
    }
    case WM_CLOSE:
        d->done = true;
        return 0;
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(window, &r);
        FillRect(reinterpret_cast<HDC>(wParam), &r, GetSysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void run_modal(PresetDialog& d)
{
    HWND top = d.owner;
    EnableWindow(top, FALSE);
    ::midibn::back::show(d.hwnd, SW_SHOW);   // (stay_in_back.h)
    ::midibn::back::bring_to_front(d.hwnd);
    MSG m;
    while (!d.done && IsWindow(d.hwnd)) {   // R12FIX: the owner closing destroys the dialog
        BOOL r = GetMessageW(&m, nullptr, 0, 0);
        if (r == 0) {
            PostQuitMessage(static_cast<int>(m.wParam));
            break;
        }
        if (r < 0) break;
        if (!IsDialogMessageW(d.hwnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    EnableWindow(top, TRUE);
    DestroyWindow(d.hwnd);
    ::midibn::back::bring_to_front(top);
}

bool create_preset_dialog(PresetDialog& d, const wchar_t* title, int widthPx, int heightPx)
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW existing = {};
    existing.cbSize = sizeof(existing);
    if (!GetClassInfoExW(instance, kPresetDialogClass, &existing)) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &preset_dialog_proc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPresetDialogClass;
        if (!RegisterClassExW(&wc)) return false;
    }
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r = { 0, 0, d.ctx->px(widthPx), d.ctx->px(heightPx) };
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT o;
    GetWindowRect(d.owner, &o);
    int w = r.right - r.left, h = r.bottom - r.top;
    int x = o.left + ((o.right - o.left) - w) / 2, y = o.top + ((o.bottom - o.top) - h) / 2;
    CreateWindowExW(WS_EX_DLGMODALFRAME, kPresetDialogClass, title, style, x, y, w, h, d.owner, nullptr, instance, &d);
    return d.hwnd != nullptr;
}

bool run_text_dialog(HWND owner, UiContext& ctx, const std::wstring& title, const std::wstring& prompt, std::wstring& text)
{
    PresetDialog d;
    d.owner = owner;
    d.ctx = &ctx;
    if (!create_preset_dialog(d, title.c_str(), 340, 110)) return false;
    add_control(d, L"STATIC", prompt.c_str(), SS_LEFT, 10, 10, 320, 16, 3);
    d.edit = add_control(d, L"EDIT", text.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 10, 30, 320, 22, kIdEdit);
    SendMessageW(d.edit, EM_LIMITTEXT, app::kMaximumPresetNameLength, 0);
    const bool tight = ui::pixel_font_on(ctx.scale_percent());   // at 50 % the letters touched the buttons' edges
    const int bw = tight ? 100 : 76, by = tight ? 66 : 68, bh = tight ? 34 : 26;
    add_control(d, L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 322 - 2 * bw, by, bw, bh, kIdOk);
    add_control(d, L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 330 - bw, by, bw, bh, kIdCancel);
    SetFocus(d.edit);
    SendMessageW(d.edit, EM_SETSEL, 0, -1);
    run_modal(d);
    if (d.accepted) text = d.text;
    return d.accepted;
}

bool pick_file(HWND owner, bool save, std::wstring& path)
{
    std::vector<wchar_t> buffer(32768, L'\0');   // (the longest path Windows has; w98_wapi_ui.cpp gives Windows 95 and 98 the size they take)
    static const wchar_t kName[] = L"channel-presets.txt";
    if (save) std::copy(std::begin(kName), std::end(kName), buffer.begin());   // (no wcscpy_s: the Windows 95/98 player cannot be linked with it)
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Text files (*.txt)\0*.txt\0All files\0*.*\0";
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_EXPLORER | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | (save ? (OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST) : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST));
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return false;
    path = buffer.data();
    return true;
}

void run_manage_dialog(HWND owner, UiContext& ctx, std::vector<app::ChannelPreset>& presets, const std::function<void()>& changed)
{
    PresetDialog d;
    d.manage = true;
    d.owner = owner;
    d.ctx = &ctx;
    d.presets = &presets;
    d.changed = changed;
    const bool tight = ui::pixel_font_on(ctx.scale_percent());   // at 50 % "Rename..." and "Export..." lost their first letters' edges
    const int bw = tight ? 130 : 100, bh = tight ? 34 : 26, step = tight ? 40 : 32;
    if (!create_preset_dialog(d, L"Manage presets", 280 + bw, 250)) return;
    add_control(d, L"STATIC", L"Saved presets", SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0, 3);   // never seen: the list's name for screen readers
    d.list = add_control(d, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_BORDER, 10, 10, 250, 190, kIdList);
    fill_preset_list(d);
    add_control(d, L"BUTTON", L"Rename...", WS_TABSTOP | BS_PUSHBUTTON, 270, 10, bw, bh, kIdRename);
    add_control(d, L"BUTTON", L"Delete...", WS_TABSTOP | BS_PUSHBUTTON, 270, 10 + step, bw, bh, kIdDelete);
    add_control(d, L"BUTTON", L"Import...", WS_TABSTOP | BS_PUSHBUTTON, 270, 20 + 2 * step, bw, bh, kIdImport);
    add_control(d, L"BUTTON", L"Export...", WS_TABSTOP | BS_PUSHBUTTON, 270, 20 + 3 * step, bw, bh, kIdExport);
    add_control(d, L"BUTTON", L"Close", WS_TABSTOP | BS_DEFPUSHBUTTON, 270, 240 - bh, bw, bh, kIdOk);
    choose_preset(d, 0);
    SetFocus(d.list);
    run_modal(d);
}
} // namespace

ChannelsWindow::ChannelsWindow(CompanionHost& host)
    : host_(host),
      wake_target_(std::make_shared<std::atomic<HWND> >(static_cast<HWND>(nullptr))),
      access_(new app::PlaybackEngineChannels(host.controller->engine())),
      session_(make_session(host, access_.get(), wake_target_)),
      grid_(host.ctx, session_.get())
{
}

ChannelsWindow::~ChannelsWindow()
{
    *alive_ = false;
    wake_target_->store(nullptr);
    if (window_ && IsWindow(window_)) DestroyWindow(window_);
}

std::unique_ptr<ChannelsWindow> ChannelsWindow::create(CompanionHost& host)
{
    if (!host.controller || !host.ctx || !host.controller->has_song()) return nullptr;
    std::unique_ptr<ChannelsWindow> window(new ChannelsWindow(host));
    if (!window->initialize()) return nullptr;
    return window;
}

double ChannelsWindow::scale_factor() const
{
    return (host_.ctx->dpi() / 96.0) * (host_.ctx->scale_percent() / 100.0);
}

RECT ChannelsWindow::work_area() const
{
    return monitor_work_area(window_);   // v1 Screen.FromControl(this)
}

bool ChannelsWindow::initialize()
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW existing = {};
    existing.cbSize = sizeof(existing);
    if (!GetClassInfoExW(instance, kChannelsClass, &existing)) {
        INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES };
        InitCommonControlsEx(&controls);
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &ChannelsWindow::window_proc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kChannelsClass;
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        wc.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(1));
        RegisterClassExW(&wc);
    }
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    UiContext* ctx = host_.ctx;
    RECT rect = { 0, 0, ctx->px(1240), ctx->px(430) };
    AdjustWindowRectEx(&rect, style, FALSE, 0);
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    // v1: 28 pixels right of and below the main window's corner, kept inside the working area of its screen
    // (Screen.FromControl). DD-097: that is the main window's monitor, not always the primary one (the window used to
    // be pulled onto the primary monitor when the main window was on another one).
    RECT work = monitor_work_area(host_.main_window);   // the primary monitor's when there is no main window
    RECT main = {};
    int x = work.left + 28, y = work.top + 28;
    if (host_.main_window && IsWindow(host_.main_window) && GetWindowRect(host_.main_window, &main)) {
        x = std::max<int>(work.left, main.left + 28);
        y = std::max<int>(work.top, main.top + 28);
    }
    x = std::min<int>(x, work.right - width);
    y = std::min<int>(y, work.bottom - height);
    CreateWindowExW(0, kChannelsClass, L"", style, std::max<int>(work.left, x), std::max<int>(work.top, y), width, height, nullptr, nullptr,
        instance, this);
    if (!window_) return false;
    wake_target_->store(window_);
    // A failure reported before this window existed is not its business.
    host_.controller->take_channel_control_failures();
    if (host_.get_channel_presets) {
        std::vector<std::string> lines;
        host_.get_channel_presets(preset_mode_, lines);
        for (size_t i = 0; i < lines.size(); ++i) {
            app::ChannelPreset p;
            if (app::parse_channel_preset(lines[i], p)) user_presets_.push_back(p);
        }
    }
    session_->start(build_info());
    grid_.apply_header_preferred_widths();
    process_session_output();
    layout();
    fit_window_to_grid(true);
    ::midibn::back::show(window_, g_channels_window_show_command);   // (stay_in_back.h)
    UpdateWindow(window_);
    settled_ = true;
    return true;
}

app::ChannelSongInfo ChannelsWindow::build_info()
{
    app::PlayerController* controller = host_.controller;
    app::ChannelSongInfo info;
    info.loading = controller->loading();
    info.has_song = controller->has_song();
    info.file_name = file_name_of(controller->song_path());
    info.song_revision = controller->song_revision();
    info.absent_message = controller->no_song_message();
    info.chase_enabled = controller->chase_enabled();
    info.position_us = controller->playback_position_for_readouts();
    info.source = controller->effective_song().get();
    return info;
}

// ---------------------------------------------------------------- following the player

void ChannelsWindow::on_refresh()
{
    if (!window_ || closing_) return;
    std::vector<app::ChannelControlFailure> failures = host_.controller->take_channel_control_failures();
    for (size_t i = 0; i < failures.size(); ++i)
        session_->control_failed(failures[i].channel, failures[i].attribute, failures[i].message, failures[i].is_mute);
    session_->sync(build_info());
    session_->pump();
    process_session_output();
    update_routing_button();
}

// Shown only while routing can be changed (the same rule as the system menu item: a file loaded, not loading, not playing).
void ChannelsWindow::update_routing_button()
{
    if (!routing_button_ || !host_.controller) return;
    const bool wanted = host_.controller->track_routing_available();
    if (wanted == (IsWindowVisible(routing_button_) != FALSE)) return;
    if (!wanted && GetFocus() == routing_button_ && grid_.hwnd()) SetFocus(grid_.hwnd());
    ShowWindow(routing_button_, wanted ? SW_SHOWNA : SW_HIDE);
}

void ChannelsWindow::process_session_output()
{
    if (!window_) return;
    if (session_->view_revision() != seen_view_revision_) {
        seen_view_revision_ = session_->view_revision();
        const app::ChannelGridModel& model = session_->model();
        SetWindowTextW(window_, W(model.title()).c_str());
        grid_.set_detached(model.detached(), model.detached_message());
        EnableWindow(explanation_, model.detached() ? FALSE : TRUE);
    }
    if (!session_->editor().is_open() && grid_.editor_visible()) grid_.hide_editor(false);
    grid_.apply_changes(session_->take_changes());
    std::vector<app::ChannelFeedback> feedback = session_->take_feedback();
    for (size_t i = 0; i < feedback.size(); ++i) grid_.show_feedback(feedback[i]);
    update_timers();
    if (editor_) editor_->refresh();
}

// The page's selected channels, or the current row's when nothing is selected.
void ChannelsWindow::open_editor()
{
    if (editor_ && editor_->hwnd()) {
        editor_->bring_forward();
        return;
    }
    const uint16_t selected = session_->selection().mask();
    editor_.reset(new ChannelEditorWindow(window_, host_.ctx, session_.get(), [this] { process_session_output(); }));
    editor_->open(selected != 0 ? selected : static_cast<uint16_t>(1u << std::max(0, std::min(15, grid_.current_row()))), -1, editor_button_, g_channels_window_show_command);
}

// The window on this cell's channel and value. A column that is not in its list (Program, Peak polyphony, Ch): the channel only; the
// list stays where it is, Velocity at first.
void ChannelsWindow::adjust_cell(int row, int column)
{
    if (row < 0 || row > 15) return;
    const uint16_t channel = static_cast<uint16_t>(1u << row);
    const int value = app::channel_adjust_value_for_column(column);
    if (editor_ && editor_->hwnd()) {
        editor_->move_to(channel, value);
        return;
    }
    editor_.reset(new ChannelEditorWindow(window_, host_.ctx, session_.get(), [this] { process_session_output(); }));
    editor_->open(channel, value, editor_button_, g_channels_window_show_command);
}

void ChannelsWindow::update_timers()
{
    bool want = session_->follow_up_active();
    if (want && !follow_up_timer_) {
        SetTimer(window_, kFollowUpTimer, 25, nullptr);
        follow_up_timer_ = true;
    }
    else if (!want && follow_up_timer_) {
        KillTimer(window_, kFollowUpTimer);
        follow_up_timer_ = false;
    }
}

void ChannelsWindow::close()
{
    closing_ = true;
    if (window_ && IsWindow(window_)) DestroyWindow(window_);
}

// ---------------------------------------------------------------- layout

int ChannelsWindow::label_height(int width)
{
    HDC dc = GetDC(window_);
    HGDIOBJ old = SelectObject(dc, host_.ctx->ui_font());
    RECT r = { 0, 0, std::max(1, width), 0 };
    midibn::ui::draw_text(dc, W(app::ChannelGridModel::explanation()).c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(window_, dc);
    return r.bottom;
}

// with the pixel font the top-row buttons are tall enough for its 8-pixel letters plus the button frame
static int channels_button_height(const UiContext* ctx)
{
    return ui::pixel_font_on(ctx->scale_percent()) ? std::max(ctx->px(24), ctx->font_height() + ctx->px(12)) : ctx->px(24);
}

int ChannelsWindow::top_row_height() const
{
    return channels_button_height(host_.ctx) + host_.ctx->px(4);
}

namespace {
enum { kMenuBuiltin = 100, kMenuUser = 200, kMenuSaveAs = 300, kMenuManage = 301, kMenuModeRelease = 310, kMenuModeAdd = 311 };
const int kPresetsButtonId = 0x7301;
const int kSongValuesBoxId = 0x7302;
const int kRoutingButtonId = 0x7303;
const int kEditorButtonId = 0x7304;
}

void ChannelsWindow::save_presets()
{
    if (!host_.set_channel_presets) return;
    std::vector<std::string> lines;
    for (size_t i = 0; i < user_presets_.size(); ++i) lines.push_back(app::serialize_channel_preset(user_presets_[i]));
    host_.set_channel_presets(preset_mode_, lines);
}

void ChannelsWindow::apply_preset_at(const app::ChannelPreset& preset)
{
    session_->apply_preset(preset, preset_mode_ == 1 ? app::PresetMode::AddOnTop : app::PresetMode::ReleaseOthersFirst);
    process_session_output();
}

void ChannelsWindow::save_current_as()
{
    if (user_presets_.size() >= app::kMaximumChannelPresets) {
        MessageBoxW(window_, L"The list of presets is full. Delete one in Manage first.", L"Save current as", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring name;
    std::shared_ptr<bool> alive = alive_;   // R12FIX: this window can be closed while the dialog is open
    const bool named = run_text_dialog(window_, *host_.ctx, session_->presets_cover_selection() ? L"Save the selected channels as a preset" : L"Save current as a preset",
            L"Name of the preset:", name);
    if (!*alive || !named) return;
    std::string clean = app::clean_preset_name(utf8_of(name));
    if (clean.empty()) return;
    std::vector<app::ChannelPreset> builtin = app::builtin_channel_presets();
    for (size_t i = 0; i < builtin.size(); ++i)
        if (builtin[i].name == clean) {
            MessageBoxW(window_, L"That name belongs to a built-in preset. Choose another name.", L"Save current as", MB_OK | MB_ICONINFORMATION);
            return;
        }
    app::ChannelPreset preset = session_->capture_preset(clean);
    for (size_t i = 0; i < user_presets_.size(); ++i)
        if (user_presets_[i].name == clean) {
            if (MessageBoxW(window_, L"A preset with this name exists. Replace it?", L"Save current as", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
            user_presets_[i] = preset;
            save_presets();
            return;
        }
    user_presets_.push_back(preset);
    save_presets();
}

void ChannelsWindow::show_presets_menu()
{
    std::vector<app::ChannelPreset> builtin = app::builtin_channel_presets();
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < builtin.size(); ++i) AppendMenuW(menu, MF_STRING, kMenuBuiltin + i, W(builtin[i].name).c_str());
    if (!user_presets_.empty()) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < user_presets_.size(); ++i) AppendMenuW(menu, MF_STRING, kMenuUser + i, W(user_presets_[i].name).c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSaveAs, session_->presets_cover_selection() ? L"Save selected channels as..." : L"Save current as...");
    AppendMenuW(menu, MF_STRING, kMenuManage, L"Manage...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (preset_mode_ == 0 ? MF_CHECKED : 0), kMenuModeRelease, L"Applying a preset releases other forced values first");
    AppendMenuW(menu, MF_STRING | (preset_mode_ == 1 ? MF_CHECKED : 0), kMenuModeAdd, L"Applying a preset adds to the forced values already set");
    RECT r;
    GetWindowRect(presets_button_, &r);
    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, r.left, r.bottom, 0, window_, nullptr);
    DestroyMenu(menu);
    preset_command(cmd);
}

void ChannelsWindow::preset_command(int cmd)
{
    const std::vector<app::ChannelPreset> builtin = app::builtin_channel_presets();
    std::shared_ptr<bool> alive = alive_;   // R12FIX: a modal dialog below can outlive this window
    if (cmd >= kMenuBuiltin && cmd < kMenuBuiltin + static_cast<int>(builtin.size())) apply_preset_at(builtin[static_cast<size_t>(cmd - kMenuBuiltin)]);
    else if (cmd >= kMenuUser && cmd < kMenuUser + static_cast<int>(user_presets_.size())) apply_preset_at(user_presets_[static_cast<size_t>(cmd - kMenuUser)]);
    else if (cmd == kMenuSaveAs) { save_current_as(); if (!*alive) return; }
    else if (cmd == kMenuManage) {
        run_manage_dialog(window_, *host_.ctx, user_presets_, [this] { save_presets(); });
        if (!*alive) return;
    }
    else if (cmd == kMenuModeRelease || cmd == kMenuModeAdd) {
        preset_mode_ = cmd == kMenuModeAdd ? 1 : 0;
        save_presets();
    }
    if (grid_.hwnd()) SetFocus(grid_.hwnd());
}

void ChannelsWindow::layout()
{
    if (!window_ || !explanation_) return;
    UiContext* ctx = host_.ctx;
    RECT client;
    GetClientRect(window_, &client);
    int pad = ctx->px(6), marginSide = ctx->px(1), marginTop = ctx->px(5), marginBottom = ui::pixel_font_on(ctx->scale_percent()) ? ctx->px(6) : ctx->px(1);   // the last line keeps clear of the window edge
    int labelWidth = std::max(1, static_cast<int>(client.right) - 2 * pad - 2 * marginSide);
    int labelH = label_height(labelWidth);
    int labelY = client.bottom - pad - marginBottom - labelH;
    int gridH = std::max(1, labelY - marginTop - pad);
    const int top = top_row_height();
    // with the pixel font at 50 % the three top-row controls take their measured text width
    // (the canonical widths were made for the narrower normal font); other scales keep the canonical widths.
    const bool pixelFont = ui::pixel_font_on(ctx->scale_percent());
    auto measured = [&](HWND h, int canonical, int extra) {
        if (!pixelFont || !h) return ctx->px(canonical);
        wchar_t text[96] = {};
        GetWindowTextW(h, text, 95);
        return std::max(ctx->px(canonical), ctx->text_width(text) + extra);
    };
    const int presetsW = measured(presets_button_, 90, 2 * ctx->button_padding() + ctx->px(4));
    const int songW = measured(song_values_box_, 150, ctx->check_box_space() + ctx->px(12));   // this box is drawn by Windows: its square and gap are wider than 22 canonical px at 50 %
    const int routingW = measured(routing_button_, 110, 2 * ctx->button_padding() + ctx->px(4));
    const int editorX = pad + std::max(ctx->px(100), presetsW + ctx->px(10));
    const int editorW = std::max(measured(editor_button_, 100, 2 * ctx->button_padding() + ctx->px(4)), ctx->text_width(L"Adjust channels") + 14);
    const int songX = editorX + editorW + ctx->px(10);
    if (editor_button_) MoveWindow(editor_button_, editorX, pad, editorW, channels_button_height(ctx), TRUE);
    if (presets_button_) MoveWindow(presets_button_, pad, pad, presetsW, channels_button_height(ctx), TRUE);
    if (song_values_box_) MoveWindow(song_values_box_, songX, pad, songW, channels_button_height(ctx), TRUE);
    if (routing_button_)   // right end of the top row, never over "Show song values"
        MoveWindow(routing_button_, std::max(std::max(pad + ctx->px(260), songX + songW + ctx->px(10)), static_cast<int>(client.right) - pad - routingW), pad, routingW, channels_button_height(ctx), TRUE);
    gridH = std::max(1, gridH - top);
    MoveWindow(grid_.hwnd(), pad, pad + top, std::max(1, static_cast<int>(client.right) - 2 * pad), gridH, TRUE);
    RECT before = {};
    GetClientRect(explanation_, &before);
    MoveWindow(explanation_, pad + marginSide, labelY, labelWidth, labelH, TRUE);
    // DD-099: the whole explanation is repainted after a size change. The STATIC keeps its old pixels and repaints only
    // the newly uncovered strip, so when the window grew to fit the grid the line wrapped for the earlier, narrower
    // width stayed on the screen: at 50 % its last word ("historical") was missing and only the "." showed.
    if (before.right != labelWidth || before.bottom != labelH) InvalidateRect(explanation_, nullptr, TRUE);
}

int ChannelsWindow::outer_width_for_client(int clientWidth) const
{
    RECT wr, cr;
    GetWindowRect(window_, &wr);
    GetClientRect(window_, &cr);
    return clientWidth + (wr.right - wr.left) - cr.right;
}

void ChannelsWindow::fit_window_to_grid(bool includeHeight)
{
    if (!auto_fit_ || !window_ || IsIconic(window_) || IsZoomed(window_)) return;
    UiContext* ctx = host_.ctx;
    int gridWidth = grid_.content_width() + ctx->px(3);
    int rowsHeight = grid_.content_height() + ctx->px(3);
    RECT work = work_area();
    RECT wr, cr;
    GetWindowRect(window_, &wr);
    GetClientRect(window_, &cr);
    int ncW = (wr.right - wr.left) - cr.right, ncH = (wr.bottom - wr.top) - cr.bottom;
    int maxClientW = std::max<int>(1, (work.right - work.left) - ncW);
    int maxClientH = std::max<int>(1, (work.bottom - work.top) - ncH);
    // DD-097: the margins are the ones layout() uses (two pads of px(6)), not px(12): at 75 % and
    // 125 % px(12) is one pixel less than 2 * px(6), the grid came out one pixel narrower than its columns, a
    // horizontal scroll bar appeared, and with it a vertical one (the Position column and channel 16 were cut off).
    const int pads = 2 * ctx->px(6);
    int clientW = std::min<int>(std::max(ctx->px(420), gridWidth + pads), maxClientW);
    int labelW = std::max(1, clientW - ctx->px(14) - ctx->px(2));
    int horizontalScroll = clientW < gridWidth + pads ? GetSystemMetrics(SM_CYHSCROLL) : 0;
    int desiredH = top_row_height() + rowsHeight + horizontalScroll + label_height(labelW) + ctx->px(5) + (ui::pixel_font_on(ctx->scale_percent()) ? ctx->px(6) : ctx->px(1)) + pads + (ctx->scale_percent() == 100 ? 0 : 4);
    int clientH = includeHeight ? std::min<int>(std::max(ctx->px(300), desiredH), maxClientH) : cr.bottom;
    int outerW = clientW + ncW, outerH = clientH + ncH;
    int x = std::max<int>(work.left, std::min<int>(wr.left, work.right - outerW));
    int y = std::max<int>(work.top, std::min<int>(wr.top, work.bottom - outerH));
    fitting_ = true;
    SetWindowPos(window_, nullptr, x, y, outerW, outerH, SWP_NOZORDER | SWP_NOACTIVATE);
    layout();
    fitting_ = false;
}

void ChannelsWindow::clamp_to_work_area()
{
    if (!window_ || IsIconic(window_) || IsZoomed(window_)) return;
    RECT work = work_area(), wr;
    GetWindowRect(window_, &wr);
    int x = std::max<int>(work.left, std::min<int>(wr.left, work.right - (wr.right - wr.left)));
    int y = std::max<int>(work.top, std::min<int>(wr.top, work.bottom - (wr.bottom - wr.top)));
    if (x != wr.left || y != wr.top) SetWindowPos(window_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void ChannelsWindow::on_scale_changed()
{
    if (!window_) return;
    UiContext* ctx = host_.ctx;
    bool wasAutoFit = auto_fit_;
    fitting_ = true;
    for (HWND c : { presets_button_, editor_button_, song_values_box_, routing_button_ })   // the old font is gone with the old scale
        if (c) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    SendMessageW(explanation_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    grid_.on_scale_changed();
    if (!wasAutoFit && !IsIconic(window_) && !IsZoomed(window_)) {
        RECT work = work_area(), wr, cr;
        GetWindowRect(window_, &wr);
        GetClientRect(window_, &cr);
        int ncW = (wr.right - wr.left) - cr.right, ncH = (wr.bottom - wr.top) - cr.bottom;
        int clientW = std::min<int>(std::max<int>(1, (work.right - work.left) - ncW),
            std::max(1, static_cast<int>(std::lround(canonical_client_width_ * scale_factor()))));
        int clientH = std::min<int>(std::max<int>(1, (work.bottom - work.top) - ncH),
            std::max(1, static_cast<int>(std::lround(canonical_client_height_ * scale_factor()))));
        SetWindowPos(window_, nullptr, 0, 0, clientW + ncW, clientH + ncH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    layout();
    fitting_ = false;
    if (wasAutoFit) fit_window_to_grid(true);
    session_->rebuild();
    process_session_output();
    clamp_to_work_area();
    if (editor_) editor_->on_scale_changed();
}

void ChannelsWindow::note_manual_resize()
{
    auto_fit_ = false;
    RECT cr;
    GetClientRect(window_, &cr);
    double f = scale_factor();
    canonical_client_width_ = cr.right / f;
    canonical_client_height_ = cr.bottom / f;
}

void ChannelsWindow::set_always_on_top(bool on)
{
    always_on_top_ = on;
    SetWindowPos(window_, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    HMENU menu = GetSystemMenu(window_, FALSE);
    if (menu) CheckMenuItem(menu, kCmdAlwaysOnTop, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
}

std::wstring ChannelsWindow::explanation_text() const
{
    int length = GetWindowTextLengthW(explanation_);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(explanation_, &text[0], length + 1);
    text.resize(static_cast<size_t>(length));
    return text;
}

// ---------------------------------------------------------------- screenshot

namespace {

// Prints `parent`'s visible children (and theirs) into `dc`, bottom of the z-order first. `root` is the window
// whose client area the DC represents.
void print_children(HWND root, HWND parent, HDC dc)
{
    for (HWND child = GetWindow(GetWindow(parent, GW_CHILD), GW_HWNDLAST); child; child = GetWindow(child, GW_HWNDPREV)) {
        if ((GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE) == 0) continue;
        RECT cr;
        GetWindowRect(child, &cr);
        POINT origin = { cr.left, cr.top };
        ScreenToClient(root, &origin);
        SetViewportOrgEx(dc, origin.x, origin.y, nullptr);
        SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
        SetViewportOrgEx(dc, 0, 0, nullptr);
        print_children(root, child, dc);
    }
}

} // namespace

bool ChannelsWindow::write_bitmap(const std::wstring& path)
{
    RECT r;
    GetClientRect(window_, &r);
    int w = r.right, h = r.bottom;
    if (w <= 0 || h <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
    print_children(window_, window_, dc);
    BITMAPFILEHEADER header = {};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(w) * static_cast<DWORD>(h) * 4;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = file != INVALID_HANDLE_VALUE;
    if (ok) {
        DWORD written;
        WriteFile(file, &header, sizeof(header), &written, nullptr);
        WriteFile(file, &info.bmiHeader, sizeof(BITMAPINFOHEADER), &written, nullptr);
        WriteFile(file, bits, static_cast<DWORD>(w) * static_cast<DWORD>(h) * 4, &written, nullptr);
        CloseHandle(file);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

// ---------------------------------------------------------------- window procedure

LRESULT CALLBACK ChannelsWindow::window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    ChannelsWindow* self = reinterpret_cast<ChannelsWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<ChannelsWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    LRESULT result = self->handle(message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        self->window_ = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }
    return result;
}

void ChannelsWindow::build_children()
{
    UiContext* ctx = host_.ctx;
    grid_.create(window_);
    presets_button_ = CreateWindowExW(0, L"BUTTON", (std::wstring(L"Presets ") + ui::label_triangle_down(ctx->scale_percent())).c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, ctx->px(90), ctx->px(24), window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPresetsButtonId)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(presets_button_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    editor_button_ = CreateWindowExW(0, L"BUTTON", L"Adjust channels", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, ctx->px(100), ctx->px(24), window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditorButtonId)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(editor_button_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    song_values_box_ = CreateWindowExW(0, L"BUTTON", L"Show song values", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, ctx->px(150), ctx->px(24), window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSongValuesBoxId)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(song_values_box_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    ui::attach_scaled_button(song_values_box_, ctx);   // its square stayed at the 100 % size at 200 %
    if (session_) session_->set_show_song_values(true);   // on at start; not remembered (mock-up answer 11-03)
    SendMessageW(song_values_box_, BM_SETCHECK, BST_CHECKED, 0);
    routing_button_ = CreateWindowExW(0, L"BUTTON", L"Track routing\x2026", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, ctx->px(110), ctx->px(24),
        window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kRoutingButtonId)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(routing_button_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    update_routing_button();
    explanation_ = CreateWindowExW(0, L"STATIC", W(app::ChannelGridModel::explanation()).c_str(), WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0,
        100, 20, window_, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(explanation_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), TRUE);
    HMENU menu = GetSystemMenu(window_, FALSE);
    if (menu) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdAlwaysOnTop, L"Always on top");
    }
}

LRESULT ChannelsWindow::handle(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE:
        build_children();
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        layout();
        if (settled_ && !fitting_ && wParam == SIZE_MAXIMIZED) auto_fit_ = false;
        return 0;
    case WM_ENTERSIZEMOVE: {
        in_size_move_ = true;
        RECT wr;
        GetWindowRect(window_, &wr);
        size_at_enter_.cx = wr.right - wr.left;
        size_at_enter_.cy = wr.bottom - wr.top;
        return 0;
    }
    case WM_EXITSIZEMOVE: {
        in_size_move_ = false;
        RECT wr;
        GetWindowRect(window_, &wr);
        if (settled_ && !fitting_ && ((wr.right - wr.left) != size_at_enter_.cx || (wr.bottom - wr.top) != size_at_enter_.cy)) note_manual_resize();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT work = work_area();
        info->ptMinTrackSize.x = std::min<int>(host_.ctx->px(780), work.right - work.left);
        info->ptMinTrackSize.y = std::min<int>(host_.ctx->px(400), work.bottom - work.top);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) grid_.hide_editor(true);   // v1 Deactivate
        break;
    case WM_SETFOCUS:
        // The grid is the only control that takes the keyboard (arrow keys, Enter, F2, Space; DD-031).
        if (grid_.hwnd() && IsWindowVisible(grid_.hwnd())) SetFocus(grid_.hwnd());
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == kSongValuesBoxId && HIWORD(wParam) == BN_CLICKED) {
            if (session_) session_->set_show_song_values(SendMessageW(song_values_box_, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (grid_.hwnd()) grid_.invalidate_all();
            return 0;
        }
        if (LOWORD(wParam) == kRoutingButtonId && HIWORD(wParam) == BN_CLICKED) {
            if (host_.open_routing) {
                std::shared_ptr<bool> alive = alive_;   // R12FIX: open_routing can delete this window
                host_.open_routing();
                if (!*alive) return 0;
            }
            return 0;
        }
        if (LOWORD(wParam) == kEditorButtonId && HIWORD(wParam) == BN_CLICKED) {
            open_editor();
            return 0;
        }
        if (lParam == 0 && (wParam == kMenuSaveAs || wParam == kMenuManage)) {   // the window tests open these two without the menu
            preset_command(static_cast<int>(wParam));
            return 0;
        }
        if (LOWORD(wParam) == kPresetsButtonId && HIWORD(wParam) == BN_CLICKED) {
            show_presets_menu();
            return 0;
        }
        break;
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == kCmdAlwaysOnTop) {
            set_always_on_top(!always_on_top_);
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        break;
    case WM_PRINTCLIENT: {
        RECT r;
        GetClientRect(window_, &r);
        FillRect(reinterpret_cast<HDC>(wParam), &r, GetSysColorBrush(COLOR_BTNFACE));
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        if (reinterpret_cast<HWND>(lParam) == explanation_) {
            SetTextColor(dc, IsWindowEnabled(explanation_) ? RGB(105, 105, 105) : host_.ctx->disabled_text_color());
            SetBkMode(dc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        break;
    }
    case WM_MIDIBN_GRIDLAYOUT:
        if (auto_fit_) fit_window_to_grid(true);
        return 0;
    case WM_MIDIBN_GRIDACTION:
        process_session_output();
        return 0;
    case WM_MIDIBN_GRIDADJUST:
        adjust_cell(static_cast<int>(wParam), static_cast<int>(lParam));
        return 0;
    case WM_MIDIBN_CHANNELS_WAKE:
        session_->pump();
        process_session_output();
        return 0;
    case WM_MIDIBN_CHANNELS_REFRESH:
        if (host_.request_refresh) host_.request_refresh();
        return 0;
    case WM_TIMER:
        if (wParam == kFollowUpTimer) {
            on_refresh();
            session_->follow_up_tick();
            update_timers();
            return 0;
        }
        break;
    case WM_CLOSE:
        closing_ = true;
        DestroyWindow(window_);
        return 0;
    case WM_DESTROY:
        editor_.reset();   // before the session ends
        wake_target_->store(nullptr);
        if (follow_up_timer_) KillTimer(window_, kFollowUpTimer);
        follow_up_timer_ = false;
        session_->stop();   // v1 FormClosed: monitoring off
        break;
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

std::unique_ptr<CompanionWindow> create_channels_window(CompanionHost& host)
{
    return std::unique_ptr<CompanionWindow>(ChannelsWindow::create(host).release());
}

} // namespace ui
} // namespace midibn
