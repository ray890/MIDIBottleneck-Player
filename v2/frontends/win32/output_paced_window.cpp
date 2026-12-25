#include "output_paced_window.h"
#include "stay_in_back.h"   //

#include "controls.h"
#include "midibn/app/common_values.h"
#include "midibn/engine/playback_engine.h"

#include <algorithm>
#include <cwctype>
#include <string>

namespace midibn {
namespace win32 {

struct OutputPacedWindow::Impl {
    SynthForm form;
    HWND on_check = nullptr, box_label = nullptr, box = nullptr, unit = nullptr, hint = nullptr;
    HWND owner = nullptr;
    ui::UiContext* ctx = nullptr;
};

namespace {

const int64_t kMaxUs = engine::EngineCore::kMaximumOutputPacedAllowanceMicroseconds;   // 1,000 ms

std::wstring allowance_text(int64_t us)
{
    const std::string t = app::common_value_step_ms_text(us);
    return std::wstring(t.begin(), t.end());
}

// Typed text in milliseconds ("20", "2.5", "20 ms", "None") to microseconds; false outside 0 .. 1,000 ms.
bool allowance_parse(const std::wstring& text, int64_t& us)
{
    std::wstring t;
    for (wchar_t c : text) if (!std::iswspace(c)) t += static_cast<wchar_t>(std::towlower(c));
    if (t == L"none") { us = 0; return true; }
    std::string narrow;
    for (wchar_t c : t) { if (c > 127) return false; narrow += static_cast<char>(c); }
    int64_t v = 0;
    if (!app::common_value_ms_text_to_us(narrow, v) || v < 0 || v > kMaxUs) return false;
    us = v;
    return true;
}

// Beside the owner on the owner's monitor: to its right when that fits the work area, else to its left, else over it (kept inside).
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

} // namespace

OutputPacedWindow::OutputPacedWindow(app::PlayerController* controller) : impl_(new Impl()), controller_(controller) {}

OutputPacedWindow::~OutputPacedWindow() { destroy(); }

void OutputPacedWindow::destroy()
{
    if (impl_->form.hwnd) {
        tool_form_keyboard(impl_->form.hwnd, false);
        if (IsWindow(impl_->form.hwnd)) DestroyWindow(impl_->form.hwnd);
    }
    Impl* m = impl_.get();
    HWND owner = m->owner;
    ui::UiContext* ctx = m->ctx;
    impl_.reset(new Impl());   // a fresh form (its maps hold the old controls' callbacks)
    impl_->owner = owner;
    impl_->ctx = ctx;
}

HWND OutputPacedWindow::hwnd() const { return impl_->form.hwnd && IsWindow(impl_->form.hwnd) ? impl_->form.hwnd : nullptr; }
HWND OutputPacedWindow::check_hwnd() const { return hwnd() ? impl_->on_check : nullptr; }
HWND OutputPacedWindow::box_hwnd() const { return hwnd() ? impl_->box : nullptr; }
bool OutputPacedWindow::visible() const { return hwnd() != nullptr && IsWindowVisible(impl_->form.hwnd) != FALSE; }
void OutputPacedWindow::close() { if (hwnd()) ui::hide_and_go_back(impl_->form.hwnd); }

void OutputPacedWindow::show(HWND owner, ui::UiContext* ctx)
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
    // with the pixel font (50 %) the text is wider: the window grows so nothing is cut off, and the
    // sentence's height comes from a measure of the wrapped text
    const bool pixelFont = ui::pixel_font_on(ctx->scale_percent());
    // (project decision of 12-17Timer mode" and "Output-paced timeline" ui verbosity hasn't been fixed yet"):
    // one short line; how to reach the common values is in the box's tooltip, the full description in Help.
    const wchar_t* hintText = L"How late notes may get before the song waits.";
    // the window is as wide as that line needs (at 50 % the fixed 500 left "waits." alone on a
    // second line), at most 860 design units (as the Timer mode window)
    const int formW = std::max(pixelFont ? 500 : 400,
                               std::min(860, ctx->text_width(hintText) * 100 / std::max(1, ctx->px(100)) + 8 + 28));
    const int textW = formW - 28;
    const int fh = ctx->font_height();
    const int designFh = std::max(13, fh * 100 / std::max(1, ctx->px(100)));   // the font height in design units
    int hintH = designFh + 4;
    {   // the explanation's height is measured at every scale (it was a fixed three lines)
        HDC dc = GetDC(nullptr);
        HGDIOBJ old = SelectObject(dc, ctx->ui_font());
        RECT mr = { 0, 0, ctx->px(textW), 0 };
        ui::draw_text(dc, hintText, -1, &mr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
        hintH = std::max(hintH, static_cast<int>(mr.bottom) * 100 / std::max(1, ctx->px(100)) + 6);
    }
    if (!tool_form_create(owner, ctx, L"Output-paced timeline", formW, 176 + (hintH - (3 * designFh + 4)), &f)) return;
    place_beside(f.hwnd, owner);

    int y = 12;
    m.on_check = f.check(L"Output-paced timeline", 14, y, textW, controller_->output_paced_timeline(), [this](bool) {
        if (toggle_on) toggle_on();
        refresh();
    });
    ui::attach_scaled_button(m.on_check, ctx);   // its square stayed at the 100 % size above 100 %
    f.tip(m.on_check, L"The song waits while the output is busy, so notes keep their spacing.");
    y += 32;
    m.box_label = f.label(L"Allowance:", 14, y + 3, 220);
    m.box = f.scrub(controller_->output_paced_allowance_us(), 0, kMaxUs, 238, y, 76, 22, true, [this](int64_t us) {
        if (set_allowance) set_allowance(us);
        refresh();
    }, [this] {
        ui::CommonList l;
        const int64_t now = controller_->output_paced_allowance_us();
        l.entries = app::common_values(app::CommonBox::OutputPacedAllowanceUs, 0, kMaxUs, app::kDefaultOutputPacedAllowanceUs, now);
        l.selected = app::common_index_of(l.entries, now);
        return l;
    }, allowance_text, allowance_parse);
    m.unit = f.label(L"ms", 320, y + 3, 40);
    const wchar_t* boxTip = L"From 0 to 1,000 ms. None: the song waits every time something is sent. Double-click or press F4 for common values.";
    f.tip(m.box, boxTip, m.box_label);
    y += 32;
    m.hint = f.label(hintText, 14, y, textW, hintH);
    y += hintH + 8;
    f.button(L"Close", formW - 14 - 108, y, 108, [this] { close(); });

    tool_form_keyboard(f.hwnd, true);
    refresh();
    SetFocus(m.on_check);
}

void OutputPacedWindow::refresh()
{
    Impl& m = *impl_;
    if (!hwnd() || !controller_) return;
    const bool on = controller_->output_paced_timeline();
    if ((SendMessageW(m.on_check, BM_GETCHECK, 0, 0) == BST_CHECKED) != on) SendMessageW(m.on_check, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    if ((IsWindowEnabled(m.box) != FALSE) != on) {
        EnableWindow(m.box, on ? TRUE : FALSE);
        EnableWindow(m.box_label, on ? TRUE : FALSE);
        EnableWindow(m.unit, on ? TRUE : FALSE);
        InvalidateRect(m.box, nullptr, TRUE);
    }
    const int64_t us = controller_->output_paced_allowance_us();
    if (!ui::scrub_field_active(m.box) && ui::scrub_field_value(m.box) != us) ui::scrub_field_set_value(m.box, us);
}

void OutputPacedWindow::scale_changed()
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
