// "Adjust channels": a small tool window beside the Channels page (project decision "Channel overrides"). On top the
// channels it changes, then Transpose, then a list that picks the value (Velocity, Volume and so on) for the four boxes below it:
// Scale, Shift, Minimum, Maximum. The boxes are scrub-or-type boxes with their lists of common values. A change is heard at once on
// every chosen channel; there is no OK or Cancel. The page, the main window and playing stay usable while it is open.
//
// It keeps its own choice of channels (taken from the page when it opens): the page's selection also decides what a click, a
// right-click and a preset on the page act on, and choosing a channel here must not change that.
//
// Included by channels_window.cpp only.
#pragma once

#include "controls.h"
#include "stay_in_back.h"
#include "ui_common.h"

#include "midibn/app/channel_session.h"

#include <algorithm>
#include <functional>
#include <string>

namespace midibn {
namespace ui {

class ChannelEditorWindow {
public:
    enum { kFirstChannel = 100, kAll = 120, kGroup = 122, kValueLabel = 123, kValue = 124, kFirstLabel = 130, kFirstField = 140 };

    // `changed`: the session has something new to show (the page processes it, which calls refresh()).
    ChannelEditorWindow(HWND page, UiContext* ctx, app::ChannelSession* session, std::function<void()> changed)
        : page_(page), ctx_(ctx), session_(session), changed_(std::move(changed)) {}
    ~ChannelEditorWindow() { close(); }

    HWND hwnd() const { return window_; }
    uint16_t channels() const { return channels_; }
    int value() const { return value_; }   // app::ChannelAdjustValue

    bool open(uint16_t channels, int value, HWND beside, int showCommand)
    {
        channels_ = channels;
        if (value >= 0) value_ = value;
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        const wchar_t* const name = L"MIDIBottleneckV2AdjustChannels";
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        if (!GetClassInfoExW(instance, name, &wc)) {
            wc = WNDCLASSEXW();
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &ChannelEditorWindow::window_proc;
            wc.hInstance = instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
            wc.lpszClassName = name;
            RegisterClassExW(&wc);
        }
        // (no WS_CLIPCHILDREN: a group box does not clear its inside, the window behind it must)
        CreateWindowExW(WS_EX_TOOLWINDOW, name, L"Adjust channels", WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, 10, 10, page_, nullptr, instance, this);
        if (!window_) return false;
        build();
        layout();
        place(beside);
        refresh();
        keyboard(true);
        ::midibn::back::show(window_, showCommand);
        if (showCommand == SW_SHOW) SetFocus(focus_);
        return true;
    }

    void bring_forward()
    {
        if (window_) ::midibn::back::bring_to_front(window_);
    }

    // A middle click on the page: the window goes to that channel and value (-1: keeps the value it has).
    void move_to(uint16_t channels, int value)
    {
        if (!window_) return;
        finish_fields();   // a number still being typed belongs to the channels and the value chosen until now
        channels_ = channels;
        if (value >= 0) value_ = value;
        refresh();
        bring_forward();
    }

    void close()
    {
        if (window_) DestroyWindow(window_);
    }

    void on_scale_changed()
    {
        if (!window_) return;
        finish_fields();
        for (HWND c = GetWindow(window_, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->ui_font()), TRUE);
        layout();
        keep_on_screen();
        forget_shown();
        refresh();
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
    }

    // Shows what the chosen channels have now; touches only what changed (called at the display rate while a song plays).
    void refresh()
    {
        if (!window_ || closing_) return;
        const app::ChannelGridModel& model = session_->model();
        const bool ready = model.has_snapshot() && !model.detached();
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
            if (scrub_field_active(fields_[i])) continue;   // the user is in this box; it is shown again when that ends
            Shown now;
            now.known = true;
            now.enabled = ready && channels_ != 0;
            now.view = model.adjustment(channels_, value_, i);
            Shown& s = shown_[i];
            now.boxValue = value_;
            if (s.known && s.boxValue == now.boxValue && !s.moved && s.enabled == now.enabled && s.view.mixed == now.view.mixed && s.view.value == now.view.value &&
                s.view.minimum == now.view.minimum && s.view.maximum == now.view.maximum) continue;
            s = now;
            const bool blank = now.view.mixed || !now.enabled;
            app::NumericFieldView v;
            v.value = blank ? now.view.value + kBlank : now.view.value;
            v.minimum = now.view.minimum;
            v.maximum = blank ? 2 * kBlank : now.view.maximum;
            v.increment = 1;
            const bool bend = value_ == app::AdjustPitchBend && i >= app::AdjustShift;   // 16,384 steps
            v.coarse_units = bend ? 64 : 1;
            v.coarse_pixels = i == app::AdjustTranspose ? 6 : 2;
            v.fine_units = 1;
            v.fine_pixels = 8;
            v.enabled = now.enabled;
            scrub_field_apply(fields_[i], v);
        }
        for (int c = 0; c < 16; ++c) check(kFirstChannel + c, ((channels_ >> c) & 1) != 0);
        check(kAll, channels_ == 0xFFFF);
        if (SendMessageW(combo_, CB_GETCURSEL, 0, 0) != value_) SendMessageW(combo_, CB_SETCURSEL, static_cast<WPARAM>(value_), 0);
    }

private:
    // While the channels differ a box is empty. Its number is then the first channel's plus kBlank, so that dragging, Up and Down
    // move from the first channel's number, and typing or picking any number, that one too, is a change.
    enum { kBlank = 1000000, kRefreshMessage = WM_APP + 60 };

    struct Shown {
        bool known = false, enabled = false;
        bool moved = false;   // a drag began in the empty box: it shows numbers now
        int boxValue = -1;    // which value of the list it was shown for
        app::ChannelAdjustView view;
    };

    static int real_value(const Shown& s, int64_t v)
    {
        const int64_t value = v > kBlank / 2 ? v - kBlank : v;
        return static_cast<int>(std::max<int64_t>(s.view.minimum, std::min<int64_t>(s.view.maximum, value)));
    }

    HWND item(int id) const { return GetDlgItem(window_, id); }

    void forget_shown() { for (Shown& s : shown_) s.known = false; }

    void check(int id, bool on)
    {
        const HWND c = item(id);
        if ((SendMessageW(c, BM_GETCHECK, 0, 0) == BST_CHECKED) != on) SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    HWND add(const wchar_t* cls, const std::wstring& text, DWORD style, int id)
    {
        const HWND c = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->ui_font()), FALSE);
        return c;
    }

    void build()
    {
        // The order here is the order of the Tab key, and what a screen reader takes a control's name from: the group for the
        // channels (arrow keys move inside it), the label before each box.
        add(L"BUTTON", L"Channels", BS_GROUPBOX | WS_GROUP, kGroup);
        for (int c = 0; c < 16; ++c)
            add(L"BUTTON", std::to_wstring(c + 1), BS_AUTOCHECKBOX | BS_PUSHLIKE | (c == 0 ? WS_GROUP | WS_TABSTOP : 0), kFirstChannel + c);
        focus_ = item(kFirstChannel);
        add(L"BUTTON", L"&All", BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP, kAll);
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
            if (i == app::AdjustScale) {   // the list above the four boxes it belongs to
                add(L"STATIC", L"&Value", SS_LEFT | WS_GROUP, kValueLabel);
                combo_ = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kValue);
                for (int v = 0; v < app::kChannelAdjustValueCount; ++v) SendMessageW(combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(app::channel_adjust_value_name(v)).c_str()));
                SendMessageW(combo_, CB_SETCURSEL, static_cast<WPARAM>(value_), 0);
            }
            const app::ChannelAdjustInfo& info = app::channel_adjust_info(value_, i);
            add(L"STATIC", W(app::with_access_key(info.label, info.key, '&')), SS_LEFT | WS_GROUP, kFirstLabel + i);
            fields_[i] = create_scrub_field(window_, kFirstField + i, ctx_, &culture_, nullptr);
            scrub_field_set_text(fields_[i],
                [this, i](int64_t v) {
                    const Shown& s = shown_[i];
                    if (!s.known || (v == s.view.value + kBlank && !s.moved)) return std::wstring();
                    return W(app::channel_adjust_text(i, real_value(s, v)));
                },
                [this, i](const std::wstring& text, int64_t& value) {
                    const Shown& s = shown_[i];
                    std::string plain;
                    for (wchar_t ch : text) {
                        if (ch == 0x2212) plain += '-';
                        else if (ch != L' ') plain += ch < 128 ? static_cast<char>(ch) : '?';
                    }
                    if (plain.empty() && s.view.mixed) { value = s.view.value + kBlank; return true; }   // left empty: nothing changes
                    int number = 0;
                    if (!app::read_channel_adjust(i, plain, number) || number < s.view.minimum || number > s.view.maximum) return false;
                    value = number;
                    return true;
                });
            scrub_field_set_common(fields_[i], [this, i] {
                const app::ChannelAdjustView& v = shown_[i].view;
                CommonList list;
                list.entries = app::channel_adjust_common_values(value_, i, v.minimum, v.maximum, v.mixed, v.value);
                if (!v.mixed) list.selected = app::common_index_of(list.entries, v.value);
                return list;
            });
            scrub_field_set_drag_end(fields_[i], [this] { if (!closing_) refresh(); });
        }
    }

    void layout()
    {
        const int pad = ctx_->px(10), gap = ctx_->px(3), inner = ctx_->px(8);
        const int buttonH = pixel_font_on(ctx_->scale_percent()) ? std::max(ctx_->px(24), ctx_->font_height() + ctx_->px(12)) : std::max(ctx_->px(24), ctx_->font_height() + 6);
        const int channelW = std::max(ctx_->px(30), ctx_->text_width(L"16") + 14), allW = std::max(ctx_->px(42), ctx_->text_width(L"All") + 14);
        const int groupTop = ctx_->font_height() + ctx_->px(5), groupW = 2 * inner + 8 * (channelW + gap) + inner - gap + allW;
        const int groupH = groupTop + 2 * buttonH + gap + inner;
        int labelW = ctx_->text_width(L"Value"), nameW = 0;
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) labelW = std::max(labelW, ctx_->text_width(W(app::channel_adjust_info(value_, i).label)));
        for (int v = 0; v < app::kChannelAdjustValueCount; ++v) nameW = std::max(nameW, ctx_->text_width(W(app::channel_adjust_value_name(v))));
        labelW += ctx_->px(12);
        RECT closed = {};
        GetWindowRect(combo_, &closed);   // the closed list has the height of its font; the boxes take the same
        const int fieldH = std::max<int>(closed.bottom - closed.top, ctx_->font_height() + 4), arrowW = fieldH, rowH = fieldH + ctx_->px(6);
        const int fieldW = std::max(ctx_->px(110), nameW + arrowW + ctx_->px(12));
        const int width = std::max(groupW, labelW + fieldW + arrowW);
        int y = pad;
        MoveWindow(item(kGroup), pad, y, width, groupH, TRUE);
        for (int c = 0; c < 16; ++c)
            MoveWindow(item(kFirstChannel + c), pad + inner + (c % 8) * (channelW + gap), y + groupTop + (c / 8) * (buttonH + gap), channelW, buttonH, TRUE);
        MoveWindow(item(kAll), pad + width - inner - allW, y + groupTop, allW, buttonH, TRUE);
        y += groupH + pad;
        const int textH = ctx_->font_height() + 1;
        for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
            if (i == app::AdjustScale) {
                y += ctx_->px(8);
                MoveWindow(item(kValueLabel), pad, y + (fieldH - ctx_->font_height()) / 2, labelW, textH, TRUE);
                MoveWindow(combo_, pad + labelW, y, fieldW, ctx_->px(260), TRUE);
                y += rowH;
            }
            MoveWindow(item(kFirstLabel + i), pad, y + (fieldH - ctx_->font_height()) / 2, labelW, textH, TRUE);
            MoveWindow(fields_[i], pad + labelW, y - scrub_field_lift(fields_[i], fieldH), fieldW, fieldH, TRUE);
            y += rowH;
        }
        RECT r = { 0, 0, width + 2 * pad, y - ctx_->px(6) + pad };
        AdjustWindowRectEx(&r, static_cast<DWORD>(GetWindowLongW(window_, GWL_STYLE)), FALSE, static_cast<DWORD>(GetWindowLongW(window_, GWL_EXSTYLE)));
        SetWindowPos(window_, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // Beside the page where there is room, else over it under the button.
    void place(HWND beside)
    {
        RECT page, own, button;
        GetWindowRect(page_, &page);
        GetWindowRect(window_, &own);
        GetWindowRect(beside, &button);
        const RECT work = monitor_work_area(page_);
        const int w = own.right - own.left;
        int x = button.left, y = button.bottom + ctx_->px(4);
        if (page.right + w <= work.right) { x = page.right; y = page.top; }
        else if (page.left - w >= work.left) { x = page.left - w; y = page.top; }
        SetWindowPos(window_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        keep_on_screen();
    }

    void keep_on_screen()
    {
        RECT r;
        GetWindowRect(window_, &r);
        const RECT work = monitor_work_area(window_);
        const int x = std::max<int>(work.left, std::min<int>(r.left, work.right - (r.right - r.left)));
        const int y = std::max<int>(work.top, std::min<int>(r.top, work.bottom - (r.bottom - r.top)));
        if (x != r.left || y != r.top) SetWindowPos(window_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void finish_fields()
    {
        for (HWND f : fields_) if (f) scrub_field_finish(f, true);
    }

    void field_changed(int which, int64_t raw)
    {
        if (closing_) return;
        Shown& s = shown_[which];
        if (!s.enabled) return;
        const int value = real_value(s, raw);
        if (raw > kBlank / 2) s.moved = true;
        const std::string error = session_->request_adjustment(channels_, value_, which, value);
        if (!error.empty()) show_transient_tip(fields_[which], W(error), 4000);
        s.moved = true;   // the box is shown again from what the channels have now
        changed_();
        if (window_) PostMessageW(window_, kRefreshMessage, 0, 0);   // typing ends only after this message
    }

    void command(int id, int notification)
    {
        if (id == IDCANCEL) { SendMessageW(window_, WM_CLOSE, 0, 0); return; }
        if (id == kValue) {
            const int picked = static_cast<int>(SendMessageW(combo_, CB_GETCURSEL, 0, 0));
            if (notification != CBN_SELCHANGE || picked < 0 || picked == value_) return;
            finish_fields();
            value_ = picked;
            refresh();
            return;
        }
        if (notification != BN_CLICKED) return;
        if (id >= kFirstChannel && id < kFirstChannel + 16) choose(static_cast<uint16_t>(channels_ ^ (1u << (id - kFirstChannel))));
        else if (id == kAll) choose(channels_ == 0xFFFF ? 0 : 0xFFFF);
    }

    void choose(uint16_t channels)
    {
        finish_fields();   // a number still being typed belongs to the channels chosen until now
        channels_ = channels;
        refresh();
    }

    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case WM_COMMAND:
            command(LOWORD(wParam), HIWORD(wParam));
            return 0;
        case WM_MIDIBN_FIELD:
            field_changed(static_cast<int>(wParam) - kFirstField, *reinterpret_cast<int64_t*>(lParam));
            return 0;
        case kRefreshMessage:
            refresh();
            return 0;
        case WM_NEXTDLGCTL: {   // a box passes Tab on after typing
            const HWND next = lParam ? reinterpret_cast<HWND>(wParam) : GetNextDlgTabItem(window_, GetFocus(), wParam != 0);
            if (next) SetFocus(next);
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) { if (IsChild(window_, GetFocus())) focus_ = GetFocus(); }
            else SetFocus(focus_);
            return 0;
        case WM_SETFOCUS:
            SetFocus(focus_);
            return 0;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT: {
            const HDC dc = reinterpret_cast<HDC>(wParam);
            const HWND c = reinterpret_cast<HWND>(lParam);
            if (std::find(fields_, fields_ + app::kChannelAdjustNumberCount, c) != fields_ + app::kChannelAdjustNumberCount) {
                const bool enabled = IsWindowEnabled(c) != FALSE;
                SetBkColor(dc, scrub_field_back_color(enabled));
                SetTextColor(dc, enabled ? GetSysColor(COLOR_WINDOWTEXT) : ctx_->disabled_text_color());
                return reinterpret_cast<LRESULT>(scrub_field_back_brush(enabled));
            }
            SetBkMode(dc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE:
            finish_fields();
            if (GetActiveWindow() == window_) SetActiveWindow(page_);   // so that no other program's window comes forward
            DestroyWindow(window_);
            return 0;
        case WM_DESTROY:
            closing_ = true;
            keyboard(false);
            break;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        ChannelEditorWindow* self = reinterpret_cast<ChannelEditorWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<ChannelEditorWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        const LRESULT result = self->handle(message, wParam, lParam);
        if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            self->window_ = nullptr;
        }
        return result;
    }

    // Tab, arrows, access keys and Esc: the program's message loop knows only the main window, so the window's own keys are taken
    // from the thread's queue here (as the MIDI In window does, synth_page.cpp). F1 is left to the page, whose help it opens.
    static ChannelEditorWindow*& with_keys() { static ChannelEditorWindow* one = nullptr; return one; }

    static LRESULT CALLBACK key_hook(int code, WPARAM wParam, LPARAM lParam)
    {
        MSG* m = reinterpret_cast<MSG*>(lParam);
        ChannelEditorWindow* self = with_keys();
        if (code >= 0 && wParam == PM_REMOVE && self && m->message >= WM_KEYFIRST && m->message <= WM_KEYLAST &&
            (m->hwnd == self->window_ || IsChild(self->window_, m->hwnd))) {
            if (m->message == WM_KEYDOWN && m->wParam == VK_F1) m->hwnd = self->page_;
            else if (IsDialogMessageW(self->window_, m)) m->message = WM_NULL;
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    void keyboard(bool on)
    {
        if (on && !hook_) { with_keys() = this; hook_ = SetWindowsHookExW(WH_GETMESSAGE, key_hook, nullptr, GetCurrentThreadId()); }
        if (!on && hook_) { UnhookWindowsHookEx(hook_); hook_ = nullptr; with_keys() = nullptr; }
    }

    HWND page_;
    UiContext* ctx_;
    app::ChannelSession* session_;
    std::function<void()> changed_;
    format::NumberCulture culture_;
    HWND window_ = nullptr, combo_ = nullptr, focus_ = nullptr;
    HWND fields_[app::kChannelAdjustNumberCount] = {};
    Shown shown_[app::kChannelAdjustNumberCount];
    uint16_t channels_ = 0;
    int value_ = app::AdjustVelocity;
    bool closing_ = false;
    HHOOK hook_ = nullptr;
};

} // namespace ui
} // namespace midibn
