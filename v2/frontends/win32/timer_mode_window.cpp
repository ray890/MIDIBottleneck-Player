#include "timer_mode_window.h"
#include "stay_in_back.h"

#include "controls.h"
#include "win32_timing.h"

#include <algorithm>
#include <string>
#include <vector>

namespace midibn {
namespace win32 {

// The figures come from the measurements (quiet PC, Balanced power plan, 6 rounds, notes sent to no device):
// half of the notes late by about 2 us with option A against about 60-200 us with B and capped A; capped A about a fifth of
// B's processor time on dense songs; A up to about 27 s of processor time for a 33 s song; all four equally fast flat out.
const wchar_t* timer_mode_label(int mode)
{
    switch (mode) {
    case 1: return L"Light on processor (default)";
    case 2: return L"Most precise (heavy on processor)";
    case 3: return L"Original";
    default: return L"Steady";
    }
}

// (project decision of 12-17Timer mode" and "Output-paced timeline" ui verbosity hasn't been fixed yet"):
// one short line per mode, what it gains and what it costs, as a settings window would say it; the measured figures
// (0.002 ms, 0.06 to 0.2 ms, 27 s of 33 s, one PC with no device) are kept in Help ("Timer mode").
const wchar_t* timer_mode_caption(int mode)
{
    switch (mode) {
    case 1: return L"As exact as Steady, with about a fifth of its processor time on dense songs.";
    case 2: return L"The most exact timing. Can keep a processor core busy.";
    case 3: return L"The earlier timer. For comparison, or if another mode gives trouble.";
    default: return L"Exact in busy passages, using at most a tenth of a processor core.";
    }
}

namespace {

const wchar_t* kHint = L"With an outside synth that times the notes itself (through KDMAPI), every mode works like Original.";
const wchar_t* kOneProcessor = L" On this PC the player may use only one processor, so every mode works like Original.";

// Beside the owner on the owner's monitor: to its right when that fits the work area, else to its left, else over it.
void place_beside(HWND window, HWND owner)
{
    RECT o, w;
    if (!owner || !GetWindowRect(owner, &o) || !GetWindowRect(window, &w)) return;
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT a = mi.rcWork;
    const int ww = w.right - w.left, wh = w.bottom - w.top, gap = 8;
    int x = o.right + gap;
    if (x + ww > a.right) x = o.left - gap - ww;
    if (x < a.left) x = o.left + 40;
    x = std::max<int>(a.left, std::min<int>(x, a.right - ww));
    const int y = std::max<int>(a.top, std::min<int>(o.top, a.bottom - wh));
    SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// The height in design units that `text` needs when wrapped at `widthDesign` design units in the window's font.
int wrapped_height(ui::UiContext* ctx, const std::wstring& text, int widthDesign)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ctx->ui_font());
    RECT r = { 0, 0, ctx->px(widthDesign), 0 };
    ui::draw_text(dc, text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return static_cast<int>(r.bottom) * 100 / std::max(1, ctx->px(100)) + 4;
}

} // namespace

struct TimerModeWindow::Impl {
    SynthForm form;
    HWND box = nullptr, caption = nullptr;
    HWND owner = nullptr;
    ui::UiContext* ctx = nullptr;
    int shown = -1;
};

TimerModeWindow::TimerModeWindow() : impl_(new Impl()) {}

TimerModeWindow::~TimerModeWindow() { destroy(); }

void TimerModeWindow::destroy()
{
    if (impl_->form.hwnd) {
        tool_form_keyboard(impl_->form.hwnd, false);
        if (IsWindow(impl_->form.hwnd)) DestroyWindow(impl_->form.hwnd);
    }
    HWND owner = impl_->owner;
    ui::UiContext* ctx = impl_->ctx;
    impl_.reset(new Impl());   // a fresh form (its maps hold the old controls' callbacks)
    impl_->owner = owner;
    impl_->ctx = ctx;
}

HWND TimerModeWindow::hwnd() const { return impl_->form.hwnd && IsWindow(impl_->form.hwnd) ? impl_->form.hwnd : nullptr; }
HWND TimerModeWindow::box_hwnd() const { return hwnd() ? impl_->box : nullptr; }
HWND TimerModeWindow::caption_hwnd() const { return hwnd() ? impl_->caption : nullptr; }
bool TimerModeWindow::visible() const { return hwnd() != nullptr && IsWindowVisible(impl_->form.hwnd) != FALSE; }
void TimerModeWindow::close() { if (hwnd()) ui::hide_and_go_back(impl_->form.hwnd); }

void TimerModeWindow::show(HWND owner, ui::UiContext* ctx)
{
    if (hwnd()) {
        if (!visible()) place_beside(impl_->form.hwnd, owner);
        ::midibn::back::show(impl_->form.hwnd, SW_SHOWNORMAL);   // (stay_in_back.h)
        ::midibn::back::bring_to_front(impl_->form.hwnd);
        refresh();
        return;
    }
    Impl& m = *impl_;
    m.owner = owner;
    m.ctx = ctx;
    SynthForm& f = m.form;
    f.on_close = [this] { close(); };   // closing only hides it; the program ends it with the main window
    // (project decision of 12-17Timer mode" and "Output-paced timeline" ui verbosity hasn't been
    // fixed yet"): each sentence stays on one line where it fits (at 50 % the fixed 560 broke them at unnatural
    // points, "like / Original."): the text width is the widest one-line caption or hint, at least the old width and
    // at most 860 design units (a guess at what still sits comfortably beside the main window; 760 still broke the
    // 50 % caption before "songs.").
    const bool pixelFont = ui::pixel_font_on(ctx->scale_percent());
    const int unit = std::max(1, ctx->px(100));
    int textW = (pixelFont ? 560 : 460) - 28;
    for (int i = 0; i < 5; ++i) {
        const int one = ctx->text_width(i < 4 ? timer_mode_caption(i) : kHint) * 100 / unit + 8;
        textW = std::max(textW, std::min(one, 860 - 28));
    }
    const int formW = textW + 28;
    // The caption area fits the longest caption, so the window keeps its size whichever mode is chosen.
    int captionH = 0;
    for (int i = 0; i < 4; ++i) captionH = std::max(captionH, wrapped_height(ctx, timer_mode_caption(i), textW));
    std::wstring hint = kHint;
    if (!midibn::win32::timer_modes_apply_here()) { hint += L"\n"; hint += kOneProcessor + 1; }   // its own line
    const int hintH = wrapped_height(ctx, hint, textW);
    int formH = 12 + 32 + captionH + 8 + hintH + 8 + 26 + 14;
    if (!tool_form_create(owner, ctx, L"Timer mode", formW, formH, &f)) return;
    place_beside(f.hwnd, owner);

    int y = 12;
    HWND label = f.label(L"Timer mode:", 14, y + 3, 90);
    std::vector<std::wstring> items;
    for (int i = 0; i < 4; ++i) items.push_back(timer_mode_label(i));
    const int now = current ? current() : 0;
    m.box = f.combo(items, now, 108, y, 260, [this](int index) {
        if (index >= 0 && index < 4 && choose) choose(index);
        refresh();
    });
    f.tip(m.box, L"More exact timing takes more processor time. A change counts at once.", label);
    {   // the caption starts below the box's real height (at 50 % the closed box is taller than 32 design units
        // less a gap, and the caption's first line touched its bottom edge); the window grows by the difference
        RECT br;
        GetWindowRect(m.box, &br);
        const int step = std::max(32, static_cast<int>(br.bottom - br.top) * 100 / unit + 8);
        if (step > 32) {
            RECT wr;
            GetWindowRect(f.hwnd, &wr);
            SetWindowPos(f.hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top + ctx->px(step - 32),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            formH += step - 32;
        }
        y += step;
    }
    m.caption = f.label(timer_mode_caption(now), 14, y, textW, captionH);
    m.shown = now;
    y += captionH + 8;
    f.label(hint.c_str(), 14, y, textW, hintH);
    y += hintH + 8;
    f.button(L"Close", formW - 14 - 108, y, 108, [this] { close(); });

    tool_form_keyboard(f.hwnd, true);
    refresh();
    SetFocus(m.box);
}

void TimerModeWindow::refresh()
{
    Impl& m = *impl_;
    if (!hwnd() || !current) return;
    const int now = current();
    if (SendMessageW(m.box, CB_GETCURSEL, 0, 0) != now) SendMessageW(m.box, CB_SETCURSEL, static_cast<WPARAM>(now), 0);
    if (m.shown != now) {
        SetWindowTextW(m.caption, timer_mode_caption(now));
        m.shown = now;
    }
}

void TimerModeWindow::scale_changed()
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

} // namespace win32
} // namespace midibn
