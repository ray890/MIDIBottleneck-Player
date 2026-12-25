#include "synth_status_widget.h"

#include "synth_page.h"

#include <algorithm>

namespace midibn {
namespace win32 {

namespace {

const wchar_t kBandClass[] = L"MidiBnSynthStatusBand";

COLORREF mix(COLORREF a, COLORREF b, double share)   // `share` of a over b
{
    return RGB(static_cast<int>(GetRValue(a) * share + GetRValue(b) * (1 - share) + 0.5),
               static_cast<int>(GetGValue(a) * share + GetGValue(b) * (1 - share) + 0.5),
               static_cast<int>(GetBValue(a) * share + GetBValue(b) * (1 - share) + 0.5));
}

// Android's MeterColors (light theme): the fill and the text shade of each level (OK, WATCH, HIGH).
const COLORREF kFill[3] = { RGB(0x41, 0xA5, 0x5A), RGB(0xD7, 0x9B, 0x23), RGB(0xD2, 0x46, 0x46) };
const COLORREF kText[3] = { RGB(0x1F, 0x6B, 0x34), RGB(0x7A, 0x52, 0x00), RGB(0xA5, 0x2A, 0x2A) };

int level(app::SynthStatusState s)
{
    return s == app::SynthStatusState::Normal ? 0 : (s == app::SynthStatusState::TooSlow || s == app::SynthStatusState::Gaps ? 2 : 1);
}

void register_band_class(WNDPROC proc)
{
    static bool registered = false;
    if (registered) return;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kBandClass;
    RegisterClassW(&wc);
    registered = true;
}

} // namespace

// "Stopped" is neutral grey (Android: #4A5159 on a faint grey; the grey of its pressure-bar outline #9BA0A6 as the fill)
COLORREF SynthStatusBand::text_colour(app::SynthStatusState s) { return s == app::SynthStatusState::Stopped ? RGB(0x4A, 0x51, 0x59) : kText[level(s)]; }
COLORREF SynthStatusBand::fill_colour(app::SynthStatusState s) { return mix(s == app::SynthStatusState::Stopped ? RGB(0x9B, 0xA0, 0xA6) : kFill[level(s)], GetSysColor(COLOR_BTNFACE), 0.14); }   // (Android: 14 % in light mode)
COLORREF SynthStatusBand::ring_colour(app::SynthStatusOutline o) { return kText[o == app::SynthStatusOutline::Danger ? 2 : 1]; }

LRESULT CALLBACK SynthStatusBand::band_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SynthStatusBand* b = reinterpret_cast<SynthStatusBand*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        const bool on = b && b->shown_;
        HBRUSH bg = CreateSolidBrush(on ? fill_colour(b->state_) : GetSysColor(COLOR_BTNFACE));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        if (on) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, text_colour(b->state_));
            HGDIOBJ old = SelectObject(dc, b->form_->ctx->ui_bold_font());
            RECT t = rc;
            t.left += b->form_->px(6);
            const std::wstring words = synth_widen(b->text_);
            midibn::ui::draw_text(dc, words.c_str(), -1, &t, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(dc, old);
        }
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

void SynthStatusBand::create(SynthForm& f, int x, int y, int w, int h)
{
    register_band_class(band_proc);
    form_ = &f;
    hwnd_ = CreateWindowExW(0, kBandClass, L"", WS_CHILD | WS_VISIBLE, f.px(x), f.px(y), f.px(w), f.px(h), f.host(), nullptr, GetModuleHandleW(nullptr), this);
}

int64_t SynthStatusBand::now_ms()
{
    const DWORD t = GetTickCount();
    if (!clock_started_) { clock_started_ = true; last_tick_ = t; clock_ms_ = 1000000; }
    clock_ms_ += static_cast<DWORD>(t - last_tick_);   // (unsigned difference: right across the 49.7-day wrap)
    last_tick_ = t;
    return clock_ms_;
}

bool SynthStatusBand::ring_rect(int box, RECT& r, int& t) const
{
    HWND label = boxes_[box];
    if (!form_ || !label || !IsWindow(label) || !IsWindowVisible(label)) return false;
    GetWindowRect(label, &r);
    if (boxes_end_[box] && IsWindow(boxes_end_[box])) {   // a figure of several labels (name, number, unit): the ring holds them all
        RECT e, u;
        GetWindowRect(boxes_end_[box], &e);
        UnionRect(&u, &r, &e);
        r = u;
    }
    MapWindowPoints(nullptr, GetParent(label), reinterpret_cast<POINT*>(&r), 2);   // the figures may sit in the form's scrolling part)
    t = std::max(1, form_->px(1));   // (the figures' rows are one design unit apart: the ring sits in that gap, outside the label)
    InflateRect(&r, t, t);
    return true;
}

void SynthStatusBand::invalidate_ring(int box) const
{
    RECT r;
    int t = 0;
    if (!ring_rect(box, r, t)) return;
    // only the ring's four strips (erasing the whole rectangle would paint the window's background over the label)
    const RECT strips[4] = { { r.left, r.top, r.right, r.top + t }, { r.left, r.bottom - t, r.right, r.bottom },
                             { r.left, r.top, r.left + t, r.bottom }, { r.right - t, r.top, r.right, r.bottom } };
    for (const RECT& s : strips) InvalidateRect(GetParent(boxes_[box]), &s, TRUE);
}

void SynthStatusBand::paint_rings(HDC dc) const
{
    const HWND painted = WindowFromDC(dc);   // only the rings of figures inside the window being painted
    for (int i = 0; i < app::kSynthStatusBoxCount; ++i) {
        if (drawn_[i] == app::SynthStatusOutline::None) continue;
        if (painted && boxes_[i] && GetParent(boxes_[i]) != painted) continue;
        RECT r;
        int t = 0;
        if (!ring_rect(i, r, t)) continue;
        HBRUSH b = CreateSolidBrush(ring_colour(drawn_[i]));
        const RECT strips[4] = { { r.left, r.top, r.right, r.top + t }, { r.left, r.bottom - t, r.right, r.bottom },
                                 { r.left, r.top, r.left + t, r.bottom }, { r.right - t, r.top, r.right, r.bottom } };
        for (const RECT& s : strips) FillRect(dc, &s, b);
        DeleteObject(b);
    }
}

void SynthStatusBand::update(const app::SynthStatusReading& r, bool playing)
{
    if (!hwnd_) return;
    const app::SynthStatusShown* s = line_.update(r, playing, now_ms());
    if (!s) {
        if (!shown_) return;
        shown_ = false;
        text_.clear();
        changes_ = static_cast<uint64_t>(-1);
        for (int i = 0; i < app::kSynthStatusBoxCount; ++i) if (drawn_[i] != app::SynthStatusOutline::None) { drawn_[i] = app::SynthStatusOutline::None; invalidate_ring(i); }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (shown_ && line_.changes() == changes_) return;   // nothing changed: nothing to redraw
    changes_ = line_.changes();
    if (!shown_ || s->state != state_ || s->text != text_) {
        shown_ = true;
        state_ = s->state;
        text_ = s->text;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    for (int i = 0; i < app::kSynthStatusBoxCount; ++i) {
        if (s->outline[i] == drawn_[i]) continue;
        invalidate_ring(i);
        drawn_[i] = s->outline[i];
    }
}

} // namespace win32
} // namespace midibn
