#include "midi_in_window.h"
#include "stay_in_back.h"   //
#include "live_pages.h"
#include "controls.h"   // attach_scaled_button

#include <commctrl.h>

#include <algorithm>

namespace midibn {
namespace win32 {

struct MidiInWindow::Impl {
    SynthForm form;
    HWND on_check = nullptr, list = nullptr, status = nullptr, hint = nullptr, skip_check = nullptr, skip_hint = nullptr;
    std::vector<std::string> names;      // the device name of each list line
    std::string signature;               // what the list shows now (names, ticks, connected)
    bool listed = false;                 // the list was filled once (an empty device list has an empty signature too)
    bool filling = false;                // the list is being filled by the program: item changes are not clicks
    HWND owner = nullptr;
    ui::UiContext* ctx = nullptr;
    DWORD list_tick = 0;                 // GetTickCount of the last look at the device list
    DWORD last_active = 0;               // LivePages::recent: when something shown last changed
};

namespace {

bool set_text_if_changed(HWND h, const std::wstring& text)
{
    wchar_t current[2400] = {};
    GetWindowTextW(h, current, 2399);
    if (text == current) return false;
    SetWindowTextW(h, text.c_str());
    return true;
}

} // namespace

MidiInWindow::MidiInWindow(app::PlayerController* controller) : impl_(new Impl()), controller_(controller) {}

MidiInWindow::~MidiInWindow() { destroy(); }

void MidiInWindow::destroy()
{
    if (impl_->form.hwnd) {
        tool_form_keyboard(impl_->form.hwnd, false);
        LivePages::instance().remove(impl_->form.hwnd);
        KillTimer(impl_->form.hwnd, 1);
        if (IsWindow(impl_->form.hwnd)) DestroyWindow(impl_->form.hwnd);
    }
    HWND owner = impl_->owner;
    ui::UiContext* ctx = impl_->ctx;
    impl_.reset(new Impl());   // a fresh form (its maps hold the old controls' callbacks)
    impl_->owner = owner;
    impl_->ctx = ctx;
}

// the window kept its old size and the old scale's fonts, which no longer exist, also when it was closed and opened again.
void MidiInWindow::scale_changed()
{
    if (!hwnd()) return;
    const bool wasVisible = visible();
    RECT r;
    GetWindowRect(impl_->form.hwnd, &r);
    HWND owner = impl_->owner;
    ui::UiContext* ctx = impl_->ctx;
    destroy();
    if (!wasVisible) return;
    show(owner, ctx);
    if (hwnd()) {   // keep its place (inside the same monitor's work area)
        RECT w;
        GetWindowRect(impl_->form.hwnd, &w);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
        const int ww = w.right - w.left, wh = w.bottom - w.top;
        const int x = std::max<int>(mi.rcWork.left, std::min<int>(r.left, mi.rcWork.right - ww));
        const int y = std::max<int>(mi.rcWork.top, std::min<int>(r.top, mi.rcWork.bottom - wh));
        SetWindowPos(impl_->form.hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

HWND MidiInWindow::hwnd() const { return impl_->form.hwnd && IsWindow(impl_->form.hwnd) ? impl_->form.hwnd : nullptr; }

bool MidiInWindow::visible() const { return hwnd() != nullptr && IsWindowVisible(impl_->form.hwnd) != FALSE; }

void MidiInWindow::show(HWND owner, ui::UiContext* ctx)
{
    Impl& m = *impl_;
    if (hwnd()) {
        ::midibn::back::show(m.form.hwnd, SW_SHOWNORMAL);   // (stay_in_back.h)
        ::midibn::back::bring_to_front(m.form.hwnd);
        refresh();
        return;
    }
    m.owner = owner;
    m.ctx = ctx;
    SynthForm& f = m.form;
    f.on_close = [this] { ui::hide_and_go_back(impl_->form.hwnd); };   // closing only hides it; the program ends it with the main window
    // with the pixel font (50 %) the text is wider and its rows taller: the window grows so nothing is cut
    // off, and each paragraph's height comes from a measure of the wrapped text
    const bool pixelFont = ui::pixel_font_on(ctx->scale_percent());
    const wchar_t* checkText = L"Use MIDI In (play live from the devices ticked below)";
    const wchar_t* hintText = L"Input devices. Tick the ones you want to play from. A ticked device that is unplugged stays in the list, and MIDI In "
                              L"listens to it again as soon as it is back.";
    const wchar_t* skipText = L"On: the keys you play sound at once, without the song's fixed delay. This works with the built-in synths; other outputs have one queue, which the keys join.\n\n"
                              L"Off: while a song plays, the keys go through the song's queue, with its slowdown, Channels settings and Statistics. While it is stopped or paused, they sound at once, still with the Channels settings and Statistics.\n\n"
                              L"Track routing never changes the keys you play. A change counts for the song's queue at the next Play, Seek or Pause, and at once for keys that sound on their own.";
    const int unit = std::max(1, ctx->px(100));
    int formW = 480;
    if (pixelFont) formW = std::max(formW, (ctx->text_width(checkText) + ctx->check_box_space() + ctx->px(12)) * 100 / unit + 28);
    const int textW = formW - 28;
    const int fh = std::max(13, ctx->font_height() * 100 / unit);   // the font height in design units (the layout scales it again)
    auto paragraphH = [&](const wchar_t* text) {
        if (!pixelFont && text != skipText) return 3 * fh;   // the longer skip text is always measured, so it is never cut off
        HDC dc = GetDC(nullptr);
        HGDIOBJ old = SelectObject(dc, ctx->ui_font());
        RECT mr = { 0, 0, ctx->px(textW), 0 };
        ui::draw_text(dc, text, -1, &mr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
        return std::max(3 * fh, static_cast<int>(mr.bottom) * 100 / unit + 6);
    };
    const int hintH = paragraphH(hintText), skipH = paragraphH(skipText), statusH = pixelFont ? 8 * fh : 6 * fh;
    // (the list is 128 design units; the rest as laid out below)
    const int formH = 12 + 30 + hintH + 6 + 128 + 28 + skipH + 8 + statusH + 10 + 28 + 12 + (pixelFont ? 24 : 0);
    if (!tool_form_create(owner, ctx, L"MIDI In", formW, pixelFont ? formH : std::max(formH, 440 + (skipH - 3 * fh)), &f)) return;

    int y = 12;
    m.on_check = f.check(checkText, 14, y, textW, controller_->live_input_on(), [this](bool) {
        if (toggle_on) toggle_on();
        refresh();
    });
    ui::attach_scaled_button(m.on_check, ctx);   // its square stayed at the 100 % size above 100 %
    y += 30;
    m.hint = f.label(hintText, 14, y, textW, hintH);
    y += hintH + 6;
    int listId = 0;
    // the name for screen readers: they take the text before the list, which was the whole explanation
    CreateWindowExW(0, L"STATIC", L"MIDI input devices", WS_CHILD, 0, 0, 0, 0, m.form.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    m.list = f.make(L"SysListView32", L"", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
        14, y, textW, 120, &listId);
    ListView_SetExtendedListViewStyle(m.list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    LVCOLUMNW column = {};
    column.mask = LVCF_WIDTH;
    column.cx = ctx->px(textW) - GetSystemMetrics(SM_CXVSCROLL) - 6;
    ListView_InsertColumn(m.list, 0, &column);
    SetWindowTextW(m.list, L"MIDI input devices");
    f.on_notify = [this](NMHDR* header) {
        Impl& m2 = *impl_;
        if (header->hwndFrom != m2.list || header->code != LVN_ITEMCHANGED || m2.filling) return;
        const NMLISTVIEW* nm = reinterpret_cast<const NMLISTVIEW*>(header);
        if ((nm->uChanged & LVIF_STATE) == 0) return;
        const UINT before = (nm->uOldState & LVIS_STATEIMAGEMASK) >> 12, after = (nm->uNewState & LVIS_STATEIMAGEMASK) >> 12;
        if (before == 0 || after == 0 || before == after) return;   // not a click on a tick
        if (nm->iItem < 0 || nm->iItem >= static_cast<int>(m2.names.size())) return;
        const std::string name = m2.names[static_cast<size_t>(nm->iItem)];
        if (set_device) set_device(name, after == 2);
        refresh();
    };
    y += 128;
    // (Step 2.4): the same switch, name and default as on Android (on at first; remembered; applies to the built-in synth).
    m.skip_check = f.check(L"Live notes skip the song's queue", 14, y, textW, controller_->live_skips_queue(), [this](bool on) {
        controller_->set_live_skips_queue(on);
        if (skip_changed) skip_changed();
        refresh();
    });
    ui::attach_scaled_button(m.skip_check, ctx);   // its square stayed at the 100 % size above 100 %
    y += 28;
    m.skip_hint = f.label(skipText, 14, y, textW, skipH);
    y += skipH + 8;
    m.status =f.label(L"", 14, y, textW, statusH);
    y += statusH + 10;
    const int lookW = pixelFont ? std::max(170, (ctx->text_width(L"Look for devices again") + 2 * ctx->button_padding() + ctx->px(4)) * 100 / unit + 2) : 170;   // wide enough, so Close is not pushed off the window
    f.button(L"Look for devices again", 14, y, lookW, [this] { refresh(); });
    f.button(L"Close", formW - 14 - 108, y, 108, [this] { ui::hide_and_go_back(impl_->form.hwnd); });

    // (project decision of 12-07): the
    // status text and the two tick boxes are refreshed once per screen refresh under the shared drawing rule (live_pages.h) while
    // they change, and by the main window's live update while a song plays. The 500 ms timer stays as the slow look that starts
    // this, and the look for devices (it asks Windows for its MIDI inputs) keeps its 500 ms, by the clock.
    LivePages::instance().add(f.hwnd, [this](int) { return LivePages::recent(impl_->last_active, refresh_parts(false)); }, true);
    f.on_pace = [this](WPARAM token) { if (hwnd()) LivePages::instance().on_pace(impl_->form.hwnd, token); };
    f.on_timer = [this] {
        if (!LivePages::shown(hwnd())) return;   // hidden or minimised: nothing is drawn
        LivePages& live = LivePages::instance();
        if (live.main_update_running() || live.following(impl_->form.hwnd)) return;
        live.follow(impl_->form.hwnd, LivePages::recent(impl_->last_active, refresh_parts(true)));
    };
    SetTimer(f.hwnd, 1, 500, nullptr);
    tool_form_keyboard(f.hwnd, true);
    refresh();
    SetFocus(m.on_check);
}

void MidiInWindow::refresh() { refresh_parts(true); }

// `devices`: look for the devices now; otherwise only when 500 ms have passed since the last look. True when something shown changed.
bool MidiInWindow::refresh_parts(bool devices)
{
    Impl& m = *impl_;
    if (!hwnd() || !controller_) return false;
    bool changed = false;
    const DWORD tick = GetTickCount();
    if (devices || tick - m.list_tick >= 500) {
    m.list_tick = tick;
    const std::vector<app::PlayerController::LiveInputListItem> list = controller_->live_input_list();
    std::string signature;
    for (const app::PlayerController::LiveInputListItem& item : list)
        signature += item.name + (item.ticked ? "|1" : "|0") + (item.connected ? "|c\n" : "|a\n");
    if (signature != m.signature || !m.listed) {
        changed = true;
        m.listed = true;
        m.signature = signature;
        m.filling = true;
        // the same devices with another tick or connection are changed in place. Emptying and refilling the list on
        // every tick took the keyboard's place in it away (the next Space or arrow key began at the top again) and scrolled it up.
        bool same = !list.empty() && m.names.size() == list.size();
        for (size_t i = 0; same && i < list.size(); ++i) same = m.names[i] == list[i].name;
        const auto shown = [](const app::PlayerController::LiveInputListItem& item) {
            return synth_widen(item.name) + (item.connected ? L"" : L"   (not connected)");
        };
        if (same) {
            for (size_t i = 0; i < list.size(); ++i) {
                const std::wstring text = shown(list[i]);
                ListView_SetItemText(m.list, static_cast<int>(i), 0, const_cast<wchar_t*>(text.c_str()));
                ListView_SetCheckState(m.list, static_cast<int>(i), list[i].ticked ? TRUE : FALSE);
            }
        }
        else {
        const auto name_at = [&m](int index) { return index >= 0 && index < static_cast<int>(m.names.size()) ? m.names[static_cast<size_t>(index)] : std::string(); };
        const int wasFocused = ListView_GetNextItem(m.list, -1, LVNI_FOCUSED);
        const bool wasSelected = wasFocused >= 0 && (ListView_GetItemState(m.list, wasFocused, LVIS_SELECTED) & LVIS_SELECTED) != 0;
        const std::string focusedName = name_at(wasFocused);
        ListView_DeleteAllItems(m.list);
        m.names.clear();
        for (size_t i = 0; i < list.size(); ++i) {
            const std::wstring text = shown(list[i]);
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = static_cast<int>(i);
            item.pszText = const_cast<wchar_t*>(text.c_str());
            ListView_InsertItem(m.list, &item);
            ListView_SetCheckState(m.list, static_cast<int>(i), list[i].ticked ? TRUE : FALSE);
            m.names.push_back(list[i].name);
        }
        if (list.empty()) {   // nothing to tick: say why in the list itself
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.pszText = const_cast<wchar_t*>(L"(no MIDI input devices found)");
            ListView_InsertItem(m.list, &item);
            ListView_SetItemState(m.list, 0, 0, LVIS_STATEIMAGEMASK);   // no tick box: this line is no device
        }
        for (size_t i = 0; i < m.names.size(); ++i)
            if (wasFocused >= 0 && m.names[i] == focusedName) {   // a device came or went: the keyboard stays on its line
                const UINT state = LVIS_FOCUSED | (wasSelected ? LVIS_SELECTED : 0u);
                ListView_SetItemState(m.list, static_cast<int>(i), state, LVIS_FOCUSED | LVIS_SELECTED);
                ListView_EnsureVisible(m.list, static_cast<int>(i), FALSE);
                break;
            }
        }
        m.filling = false;
    }
    }
    const bool on = controller_->live_input_on();
    if ((SendMessageW(m.on_check, BM_GETCHECK, 0, 0) == BST_CHECKED) != on) { SendMessageW(m.on_check, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); changed = true; }
    const bool skip = controller_->live_skips_queue();
    if ((SendMessageW(m.skip_check, BM_GETCHECK, 0, 0) == BST_CHECKED) != skip) { SendMessageW(m.skip_check, BM_SETCHECK, skip ? BST_CHECKED : BST_UNCHECKED, 0); changed = true; }
    if (set_text_if_changed(m.status,synth_widen(controller_->live_input_status_text()))) changed = true;
    return changed;
}

} // namespace win32
} // namespace midibn
