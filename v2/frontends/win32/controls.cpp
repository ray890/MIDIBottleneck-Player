#include "controls.h"

#include "midibn/app/ui_mappings.h"
#include "midibn/app/statistics_tips.h"
#include "midibn/format/display_format.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>

namespace midibn {
namespace ui {

namespace {

// ------------------------------------------------------------------ helpers

RECT client_rect(HWND window)
{
    RECT rect;
    GetClientRect(window, &rect);
    return rect;
}

COLORREF sys(int index) { return GetSysColor(index); }

void fill(HDC dc, const RECT& rect, COLORREF color)
{
    HBRUSH brush = paint_brush(color);
    FillRect(dc, &rect, brush);
    paint_brush_release(brush);
}

class DoubleBuffer {
public:
    DoubleBuffer(HDC target, const RECT& area) : target_(target), area_(area), surface_(target, area.right - area.left, area.bottom - area.top)
    {
        if (!surface_.ready()) {   // no memory for the picture (Windows 9x): drawn straight onto the window
            dc_ = target;
            saved_ = SaveDC(target);
            return;
        }
        dc_ = surface_.dc();
        SetViewportOrgEx(dc_, -area.left, -area.top, nullptr);
    }
    ~DoubleBuffer()
    {
        if (!surface_.ready()) {
            if (saved_) RestoreDC(target_, saved_);
            return;
        }
        SetViewportOrgEx(dc_, 0, 0, nullptr);
        BitBlt(target_, area_.left, area_.top, area_.right - area_.left, area_.bottom - area_.top, dc_, 0, 0, SRCCOPY);
    }
    HDC dc() const { return dc_; }

private:
    HDC target_;
    RECT area_;
    PaintSurface surface_;
    HDC dc_ = nullptr;
    int saved_ = 0;
};

template <class T>
T* self_of(HWND window)
{
    return reinterpret_cast<T*>(GetWindowLongPtrW(window, GWLP_USERDATA));
}

int text_extent(HDC dc, const std::wstring& text)
{
    if (text.empty()) return 0;
    SIZE size = {};
    midibn::ui::text_extent(dc, text.c_str(), static_cast<int>(text.size()), &size);
    return size.cx;
}

} // namespace

// ------------------------------------------------------------------ label

namespace {

struct LabelData {
    UiContext* ctx = nullptr;
    int style = 0;
    HWND window = nullptr;
};

LRESULT CALLBACK label_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    LabelData* data = self_of<LabelData>(window);
    switch (message) {
    case WM_NCCREATE: {
        CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        data = new LabelData();
        data->window = window;
        data->ctx = static_cast<UiContext*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
        break;
    }
    case WM_NCDESTROY:
        delete data;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    case WM_NCHITTEST: {
        // DD-089: a label with a tooltip must receive the mouse, or the tooltip never appears; where the parent
        // would answer something other than client area (a borderless window's drag zone), the label stays transparent.
        if (data == nullptr || !(data->style & LabelTooltip)) return HTTRANSPARENT;
        HWND parent = GetParent(window);
        LRESULT parentHit = parent ? SendMessageW(parent, WM_NCHITTEST, 0, lParam) : HTCLIENT;
        return parentHit == HTCLIENT ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_SIZE:
        // DD-090: the text is aligned (right, centre) or shortened with an ellipsis to the label's width, so a
        // new width needs a full repaint; without it a resize left the old text where it was (garbage on resize).
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SETTEXT: {
        LRESULT result = DefWindowProcW(window, message, wParam, lParam);
        InvalidateRect(window, nullptr, FALSE);
        return result;
    }
    case WM_ENABLE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_SETFONT:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps;
        HDC target = message == WM_PAINT ? BeginPaint(window, &ps) : reinterpret_cast<HDC>(wParam);
        RECT rect = client_rect(window);
        {
            DoubleBuffer buffer(target, message == WM_PAINT ? ps.rcPaint : rect);
            HDC dc = buffer.dc();
            fill(dc, rect, sys(COLOR_BTNFACE));
            int length = GetWindowTextLengthW(window);
            std::wstring text(static_cast<size_t>(length) + 1, L'\0');
            GetWindowTextW(window, &text[0], length + 1);
            text.resize(static_cast<size_t>(length));
            HFONT font = data && data->ctx ? data->ctx->ui_font() : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            HGDIOBJ old = SelectObject(dc, font);
            SetBkMode(dc, TRANSPARENT);
            bool enabled = IsWindowEnabled(window) != FALSE;
            SetTextColor(dc, enabled && !(data->style & LabelDim) ? sys(COLOR_WINDOWTEXT) : (data->ctx ? data->ctx->disabled_text_color() : sys(COLOR_GRAYTEXT)));
            UINT flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
            if (data->style & LabelEllipsis) flags |= DT_END_ELLIPSIS;
            int align = data->style & 3;
            flags |= align == LabelRight ? DT_RIGHT : align == LabelCenter ? DT_CENTER : DT_LEFT;
            size_t lineBreak = text.find_first_of(L"\r\n");
            if (lineBreak != std::wstring::npos) {
                std::wstring first = text.substr(0, lineBreak);
                size_t second = lineBreak;
                while (second < text.size() && (text[second] == L'\r' || text[second] == L'\n')) ++second;
                std::wstring last = text.substr(second);
                int half = (rect.bottom - rect.top) / 2;
                RECT upper = { rect.left, rect.top, rect.right, rect.top + half };
                RECT lower = { rect.left, rect.top + half, rect.right, rect.bottom };
                midibn::ui::draw_text(dc, first.c_str(), static_cast<int>(first.size()), &upper, flags);
                midibn::ui::draw_text(dc, last.c_str(), static_cast<int>(last.size()), &lower, flags);
            }
            else midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &rect, flags);
            SelectObject(dc, old);
        }
        if (message == WM_PAINT) EndPaint(window, &ps);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

HWND create_label(HWND parent, int id, int style, UiContext* ctx)
{
    HWND window = CreateWindowExW(0, kLabelClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), ctx);
    LabelData* data = self_of<LabelData>(window);
    if (data) data->style = style;
    return window;
}

// ------------------------------------------------------------------ timeline

namespace {

struct TimelineData {
    UiContext* ctx = nullptr;
    HWND window = nullptr;
    int64_t position = 0, duration = 0, drag_position = 0;
    bool dragging = false;
    bool has_focus = false;
    int last_fill = -1;
    RECT last_track = {}, last_time = {};
    size_t last_text_length = 0;
    bool layout_valid = false;
};

std::string time_text(int64_t position, int64_t duration)
{
    return format::format_time(position) + " / " + format::format_time(duration);
}

struct TimelineLayout {
    RECT track;
    RECT time;
    std::wstring text;
};

TimelineLayout timeline_layout(TimelineData* d, int64_t position, HDC dc = nullptr)
{
    TimelineLayout layout;
    layout.text = W(time_text(position, d->duration));
    RECT client = client_rect(d->window);
    int width = client.right, height = client.bottom;
    int measured = 0;
    if (dc) {
        HGDIOBJ old = SelectObject(dc, d->ctx->mono_font());
        measured = text_extent(dc, layout.text);
        SelectObject(dc, old);
    }
    else measured = d->ctx->text_width(d->ctx->mono_font(), layout.text);
    int trackLeft = d->ctx->px_min1(8), rightInset = d->ctx->px_min1(4), separation = d->ctx->px_min1(8),
        minimumTrack = d->ctx->px_min1(20);
    int maximumTimeWidth = std::max(1, width - trackLeft - minimumTrack - separation - rightInset);
    int timeWidth = std::min(measured, maximumTimeWidth);
    int timeLeft = std::max(trackLeft + minimumTrack + separation, width - rightInset - timeWidth);
    layout.time = { timeLeft, 0, timeLeft + timeWidth, height };
    int trackWidth = std::max(minimumTrack, timeLeft - separation - trackLeft);
    int trackHeight = d->ctx->px_min1(8);
    int y = (height - trackHeight) / 2;
    layout.track = { trackLeft, y, trackLeft + trackWidth, y + trackHeight };
    return layout;
}

// Where the marker stands, in whole pixels from the track's left end. One function for the drawing and for the question whether the
// marker moved, so that both always give the same pixel.
int timeline_fill(int trackWidth, int64_t position, int64_t duration)
{
    const double fraction = duration <= 0 ? 0.0 : std::max(0.0, std::min(1.0, static_cast<double>(position) / static_cast<double>(duration)));
    return static_cast<int>(std::nearbyint(trackWidth * fraction));
}

int64_t timeline_position(TimelineData* d, int x)
{
    TimelineLayout layout = timeline_layout(d, d->dragging ? d->drag_position : d->position);
    return app::timeline_position_from_x(x, layout.track.left, layout.track.right - layout.track.left, d->duration);
}

void timeline_raise(TimelineData* d)
{
    int64_t position = d->position;
    SendMessageW(GetParent(d->window), WM_MIDIBN_SEEK, GetDlgCtrlID(d->window), reinterpret_cast<LPARAM>(&position));
}

LRESULT CALLBACK timeline_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    TimelineData* d = self_of<TimelineData>(window);
    switch (message) {
    case WM_NCCREATE: {
        CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        d = new TimelineData();
        d->window = window;
        d->ctx = static_cast<UiContext*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
        break;
    }
    case WM_NCDESTROY:
        delete d;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SIZE:
        d->layout_valid = false;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        d->has_focus = message == WM_SETFOCUS;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_ENABLE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (!IsWindowEnabled(window)) return 0;
        SetFocus(window);
        SetCapture(window);
        d->dragging = true;
        d->drag_position = timeline_position(d, GET_X_LPARAM(lParam));
        SendMessageW(GetParent(window), WM_MIDIBN_DRAGGING, 1, 0);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE:
        if (d->dragging) {
            int64_t position = timeline_position(d, GET_X_LPARAM(lParam));
            if (position != d->drag_position) {
                d->drag_position = position;
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (d->dragging) {
            d->drag_position = timeline_position(d, GET_X_LPARAM(lParam));
            d->position = d->drag_position;
            d->dragging = false;
            ReleaseCapture();
            SendMessageW(GetParent(window), WM_MIDIBN_DRAGGING, 0, 0);
            InvalidateRect(window, nullptr, FALSE);
            timeline_raise(d);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (d->dragging && reinterpret_cast<HWND>(lParam) != window) {
            d->dragging = false;
            SendMessageW(GetParent(window), WM_MIDIBN_DRAGGING, 0, 0);
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN: {
        if (!IsWindowEnabled(window)) return 0;
        int64_t position = d->position;
        switch (wParam) {
        case VK_HOME: position = 0; break;
        case VK_END: position = d->duration; break;
        case VK_LEFT: position -= 1000000; break;
        case VK_RIGHT: position += 1000000; break;
        case VK_NEXT: position -= 5000000; break;     // PageDown
        case VK_PRIOR: position += 5000000; break;    // PageUp
        default: return DefWindowProcW(window, message, wParam, lParam);
        }
        d->position = std::max<int64_t>(0, std::min<int64_t>(d->duration, position));
        d->drag_position = d->position;
        InvalidateRect(window, nullptr, FALSE);
        timeline_raise(d);
        return 0;
    }
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps;
        HDC target = message == WM_PAINT ? BeginPaint(window, &ps) : reinterpret_cast<HDC>(wParam);
        RECT rect = client_rect(window);
        {
            DoubleBuffer buffer(target, message == WM_PAINT ? ps.rcPaint : rect);
            HDC dc = buffer.dc();
            fill(dc, rect, sys(COLOR_BTNFACE));
            bool enabled = IsWindowEnabled(window) != FALSE;
            int64_t shown = d->dragging ? d->drag_position : d->position;
            TimelineLayout layout = timeline_layout(d, shown, dc);
            d->last_track = layout.track;
            d->last_time = layout.time;
            d->last_text_length = layout.text.size();
            d->layout_valid = true;
            const int fillWidth = timeline_fill(layout.track.right - layout.track.left, shown, d->duration);
            d->last_fill = fillWidth;
            int thumbWidth = d->ctx->px_min1(12), thumbHeight = d->ctx->px_min1(16);
            // the track and its marker are left out when only the clock text is repainted
            const RECT bar = { layout.track.left - thumbWidth, 0, layout.track.right + thumbWidth, rect.bottom };
            if (message != WM_PAINT || RectVisible(target, &bar)) {
            COLORREF backgroundColor = enabled ? RGB(205, 209, 214) : RGB(225, 225, 225);
            COLORREF fillColor = enabled ? RGB(52, 120, 214) : RGB(160, 170, 180);
            fill(dc, layout.track, backgroundColor);
            if (fillWidth > 0) {
                RECT filled = { layout.track.left, layout.track.top, layout.track.left + fillWidth, layout.track.bottom };
                fill(dc, filled, fillColor);
            }
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(125, 130, 138));
            HGDIOBJ oldPen = SelectObject(dc, pen);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, layout.track.left, layout.track.top, layout.track.right + 1, layout.track.bottom + 1);
            int thumbX = layout.track.left + fillWidth;
            HBRUSH fillBrush = CreateSolidBrush(fillColor);
            HPEN fillPen = CreatePen(PS_SOLID, 1, fillColor);
            SelectObject(dc, fillBrush);
            SelectObject(dc, fillPen);
            int thumbTop = layout.track.top + ((layout.track.bottom - layout.track.top) - thumbHeight) / 2;
            Ellipse(dc, thumbX - thumbWidth / 2, thumbTop, thumbX - thumbWidth / 2 + thumbWidth, thumbTop + thumbHeight);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            DeleteObject(fillPen);
            DeleteObject(fillBrush);
            }
            HGDIOBJ oldFont = SelectObject(dc, d->ctx->mono_font());
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, enabled ? sys(COLOR_WINDOWTEXT) : d->ctx->disabled_text_color());
            RECT timeRect = layout.time;
            midibn::ui::draw_text(dc, layout.text.c_str(), static_cast<int>(layout.text.size()), &timeRect,
                DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, oldFont);
            if (d->has_focus && (SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0) {
                RECT focus = { 1, 1, rect.right - 2, rect.bottom - 2 };
                DrawFocusRect(dc, &focus);
            }
        }
        if (message == WM_PAINT) EndPaint(window, &ps);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

HWND create_timeline(HWND parent, int id, UiContext* ctx)
{
    return CreateWindowExW(0, kTimelineClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), ctx);
}

void TimelineApi::set_timeline(HWND window, int64_t position, int64_t duration)
{
    TimelineData* d = self_of<TimelineData>(window);
    if (!d) return;
    duration = std::max<int64_t>(0, duration);
    position = std::max<int64_t>(0, std::min(duration, position));
    if (d->position == position && d->duration == duration) return;
    bool positionOnly = d->duration == duration && !d->dragging && duration > 0 && d->layout_valid;
    d->position = position;
    d->duration = duration;
    if (!d->dragging) d->drag_position = position;
    if (positionOnly && time_text(position, duration).size() != d->last_text_length) positionOnly = false;
    if (!positionOnly) {
        d->layout_valid = false;
        InvalidateRect(window, nullptr, FALSE);
        return;
    }
    // Repaint only the clock text and the strip of the track the thumb crossed (digits are
    // fixed-width in the clock's monospaced font, so the layout of the last paint still holds).
    RECT clientRect = client_rect(window);
    InvalidateRect(window, &d->last_time, FALSE);
    int newFill = timeline_fill(d->last_track.right - d->last_track.left, position, d->duration);
    if (newFill == d->last_fill) return;   // the marker has not moved a whole pixel since it was drawn: only the clock text changes
    int oldFill = d->last_fill >= 0 ? d->last_fill : newFill;
    int thumb = d->ctx->px_min1(16);
    RECT band = { d->last_track.left + std::min(oldFill, newFill) - thumb, 0, d->last_track.left + std::max(oldFill, newFill) + thumb,
        clientRect.bottom };
    InvalidateRect(window, &band, FALSE);
}

bool TimelineApi::dragging(HWND window)
{
    TimelineData* d = self_of<TimelineData>(window);
    return d && d->dragging;
}

void TimelineApi::scale_changed(HWND window) { InvalidateRect(window, nullptr, FALSE); }

// ------------------------------------------------------------------ statistics grid

namespace {

const wchar_t* const kCaptions[8] = {
    L"Timeline / output:", L"Queue now / maximum:", L"Maximum rate:", L"Output rate:",
    L"Events sent / dropped:", L"Effective speed:", L"Maximum lag:", L"Current lag:"
};
const wchar_t* const kCompactCaptions[8][3] = {
    { L"Timeline/output:", L"Timeline:", L"Time:" },
    { L"Queue now/max:", L"Queue:", nullptr },
    { L"Max rate:", L"Rate:", nullptr },
    { L"Output rate:", L"Output:", nullptr },
    { L"Sent/dropped:", L"Events:", nullptr },
    { L"Effective speed:", L"Speed:", nullptr },
    { L"Max lag:", nullptr, nullptr },
    { L"Current lag:", nullptr, nullptr }
};
const wchar_t kCompactSlash[] = L"\x2009/\x2009";

bool g_paint_all_cells = false;

// the widths of texts that stay the same while a song plays (-1 = not measured yet). They hold for one Application scale
// (the fonts are made from it) and are forgotten at every repaint that our own new values did not ask for (stats_proc, WM_PAINT):
// when Windows' own font settings change, Windows repaints the window.
struct FixedWidths {
    int scale = 0;
    int caption[8], compact[8][3], zeros, slash;
    std::wstring synthText[app::SynthBrief::kCount];
    int synth[app::SynthBrief::kCount];
    FixedWidths() { forget(); }
    void forget()
    {
        for (int i = 0; i < 8; ++i) { caption[i] = -1; for (int k = 0; k < 3; ++k) compact[i][k] = -1; }
        for (int i = 0; i < app::SynthBrief::kCount; ++i) synth[i] = -1;
        zeros = slash = -1;
    }
};
int remembered_extent(int& width, HDC dc, const wchar_t* text)
{
    if (width < 0) width = text_extent(dc, text);
    return width;
}

struct StatisticsData {
    FixedWidths widths;
    unsigned changed = 0;   // cells given a new text since the last paint (bits 0-7 the figures, from 8 the synth rows)
    UiContext* ctx = nullptr;
    HWND window = nullptr;
    HWND tip = nullptr;
    bool compact = false;
    app::StatisticsText text;
    bool captionTruncated[8] = {};
    bool valueTruncated[8] = {};
    std::wstring tipText;
    int lastLayoutWidth = -1, lastLayoutHeight = -1, lastLayoutQueue = -1;
    app::SynthBrief synth;   // the 2 x 2 synth rows under the playback rows (shown only while a built-in synth is the output)
};

// (project decision of 12-13): one text row is the
// taller of the two fonts plus 1 px; the block is a 1 px black line and two such rows.
int synth_row_height(StatisticsData* d)
{
    return std::max(d->ctx->font_height_of(d->ctx->caption_font()), d->ctx->font_height_of(d->ctx->mono_bold_font())) + 1;
}
int synth_block_height(StatisticsData* d) { return d->synth.shown ? 1 + 2 * synth_row_height(d) : 0; }
int queue_reserve(StatisticsData* d) { return d->text.queue_limited ? d->ctx->px(18) : 0; }

// The height of the four playback rows (what the client holds above the synth rows and the queue-pressure bar).
int stats_content_height(StatisticsData* d)
{
    RECT client = client_rect(d->window);
    return std::max(1, static_cast<int>(client.bottom) - queue_reserve(d) - synth_block_height(d));
}

int cell_at(StatisticsData* d, POINT point)
{
    RECT client = client_rect(d->window);
    int contentHeight = stats_content_height(d);
    if (point.y < 0 || point.y >= contentHeight || point.x < 0 || point.x >= client.right) return -1;
    int column = point.x < client.right / 2 ? 0 : 1;
    int row = std::min(3, static_cast<int>(point.y) * 4 / std::max(1, contentHeight));
    return row * 2 + column;
}

int measure_value(StatisticsData* d, HDC dc, const std::wstring& text)
{
    if (!d->compact || text.find(kCompactSlash) == std::wstring::npos) return text_extent(dc, text);
    int width = 0;
    size_t start = 0;
    size_t slash = text.find(kCompactSlash, start);
    while (slash != std::wstring::npos) {
        if (slash > start) width += text_extent(dc, text.substr(start, slash - start));
        width += remembered_extent(d->widths.slash, dc, L"/") + 4;
        start = slash + 3;
        slash = text.find(kCompactSlash, start);
    }
    if (start < text.size()) width += text_extent(dc, text.substr(start));
    return width;
}

// (project decision of 12-17: the screenshot "shows the clipping of the left of statistic readout text ... the two
// leftmost "0" characters and the leftmost "9" character"): `bounds` is exactly the text's advance width, but a bold glyph's
// ink (and ClearType's coloured fringe) can start a pixel left of its advance box, and DrawText clipped at bounds.left. The text
// keeps its place (right-aligned at bounds.right); only the clip reaches left to `clipLeft` (the end of the caption's gap).
void draw_value(StatisticsData* d, HDC dc, const std::wstring& text, RECT bounds, int measured, int clipLeft)
{
    UINT flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    if (!d->compact || text.find(kCompactSlash) == std::wstring::npos || measured > bounds.right - bounds.left) {
        RECT r = bounds;
        if (measured <= bounds.right - bounds.left) r.left = std::min<LONG>(bounds.left, clipLeft);   // a value that fits: same place, wider clip
        midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &r, flags | DT_RIGHT);
        return;
    }
    flags |= DT_NOCLIP;   // the pieces below sit at measured places inside `bounds`; each glyph's ink is drawn whole
    int x = bounds.right - measured;
    size_t start = 0;
    size_t slash = text.find(kCompactSlash, start);
    while (slash != std::wstring::npos) {
        if (slash > start) {
            std::wstring part = text.substr(start, slash - start);
            int width = text_extent(dc, part);
            RECT r = { x, bounds.top, x + width, bounds.bottom };
            midibn::ui::draw_text(dc, part.c_str(), static_cast<int>(part.size()), &r, flags | DT_LEFT);
            x += width;
        }
        x += 2;
        int slashWidth = remembered_extent(d->widths.slash, dc, L"/");
        RECT r = { x, bounds.top, x + slashWidth, bounds.bottom };
        midibn::ui::draw_text(dc, L"/", 1, &r, flags | DT_LEFT);
        x += slashWidth + 2;
        start = slash + 3;
        slash = text.find(kCompactSlash, start);
    }
    if (start < text.size()) {
        std::wstring rest = text.substr(start);
        RECT r = { x, bounds.top, bounds.right, bounds.bottom };
        midibn::ui::draw_text(dc, rest.c_str(), static_cast<int>(rest.size()), &r, flags | DT_LEFT);
    }
}

void draw_cell(StatisticsData* d, HDC dc, int left, int index, int row, int width, int rowHeight, int top = 0, const std::wstring* synthCaption = nullptr, const std::wstring* synthValue = nullptr, bool synthProblem = false)
{
    // the compact gap was px_min1(2), 1 px at 50 %, where "Timeline:" touched "00:28.489" (after4 pictures);
    // at least 3 px now, as the standard view's gap at 50 %. A caption that no longer fits takes its shorter form.
    int gap = d->compact ? std::max(3, d->ctx->px_min1(3)) : d->ctx->px_min1(6);
    std::wstring value = synthValue ? *synthValue : W(d->text.values[index]);
    if (synthCaption && d->widths.synthText[index] != *synthCaption) { d->widths.synthText[index] = *synthCaption; d->widths.synth[index] = -1; }
    HGDIOBJ oldFont = SelectObject(dc, d->ctx->mono_bold_font());
    int measuredValue = measure_value(d, dc, value);
    // "Fixing those must not create new overlap"): a left-column value ended 2 px before its column's
    // edge and the right column's caption began 2 px after it, a fixed 4 px at every scale; at 150 and 200 % in the narrow
    // window "0/0" and "00:00.000/00:00.000" ran into "Effective speed:" and "Queue now/max:". The left column now keeps the
    // standard caption-to-value spacing (px_min1(6)) as the gap to the next column (never less than the old 4 px), in both views.
    int columnGutter = left == 0 ? std::max(0, d->ctx->px_min1(6) - 4) : 0;
    if (left == 0) {
        // a wider gap where there is room for it. Decided from the longest caption and a 30-character figure,
        // not from the figures of the moment, so the column does not move while a song plays. A longer figure keeps the small gap.
        SelectObject(dc, d->ctx->caption_font());
        int longest = synthCaption ? remembered_extent(d->widths.synth[index], dc, synthCaption->c_str()) : 0;
        for (int i = 0; i < 8; i += 2) longest = std::max(longest, remembered_extent(d->widths.caption[i], dc, kCaptions[i]));
        SelectObject(dc, d->ctx->mono_bold_font());
        const int figure = std::max(measuredValue, remembered_extent(d->widths.zeros, dc, L"000000000000000000000000000000"));
        const int wide = d->ctx->px(24);
        if (longest + gap + figure <= width - 4 - wide) columnGutter = std::max(columnGutter, wide);
    }
    int innerWidth = std::max(1, width - 4 - columnGutter);
    int valueWidth = std::min(measuredValue, innerWidth);
    int captionAllowance = std::max(0, innerWidth - valueWidth);
    SelectObject(dc, d->ctx->caption_font());
    const wchar_t* choices[5];
    int* choiceWidths[5];
    int choiceCount = 0;
    if (synthCaption) { choices[choiceCount] = synthCaption->c_str(); choiceWidths[choiceCount++] = &d->widths.synth[index]; }   // the synth rows have one caption
    else if (!d->compact) { choices[choiceCount] = kCaptions[index]; choiceWidths[choiceCount++] = &d->widths.caption[index]; }
    for (int i = 0; !synthCaption && i < 3 && kCompactCaptions[index][i] != nullptr; ++i) { choices[choiceCount] = kCompactCaptions[index][i]; choiceWidths[choiceCount++] = &d->widths.compact[index][i]; }
    std::wstring captionText;
    int captionWidth = 0;
    for (int i = 0; i < choiceCount; ++i) {
        int measured = remembered_extent(*choiceWidths[i], dc, choices[i]);
        if (measured + gap <= captionAllowance) {
            captionText = choices[i];
            captionWidth = measured;
            break;
        }
    }
    int realizedGap = captionText.empty() ? 0 : gap;
    RECT caption = { left + 2, top + row * rowHeight, left + 2 + captionWidth, top + row * rowHeight + rowHeight };
    RECT valueRect = { left + 2 + innerWidth - valueWidth, top + row * rowHeight, left + 2 + innerWidth, top + row * rowHeight + rowHeight };
    if (!synthCaption) d->captionTruncated[index] = captionText != kCaptions[index];
    if (!synthCaption) d->valueTruncated[index] = measuredValue > valueRect.right - valueRect.left;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, sys(COLOR_WINDOWTEXT));
    if (!captionText.empty()) {
        RECT r = caption;
        r.right = std::min<LONG>(caption.right, std::max<LONG>(caption.left, valueRect.left - realizedGap));
        midibn::ui::draw_text(dc, captionText.c_str(), static_cast<int>(captionText.size()), &r,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(dc, d->ctx->mono_bold_font());
    if (synthProblem) SetTextColor(dc, RGB(192, 0, 0));   // a figure with a problem reads red on the value only (as on Android and in the synth window)
    draw_value(d, dc, value, valueRect, measuredValue, captionText.empty() ? left + 2 : caption.left + captionWidth + 1);
    SelectObject(dc, oldFont);
}

COLORREF pressure_color(double ratio, bool overflowPulse)
{
    if (ratio > 1.0) return RGB(155, 75, 190);
    if (overflowPulse || ratio >= 0.9) return RGB(210, 70, 70);
    return ratio >= 0.65 ? RGB(215, 155, 35) : RGB(65, 165, 90);
}

std::wstring compact_pressure_text(StatisticsData* d, bool compact)
{
    return W(format::format_queue_pressure_text(d->text.virtual_queue, d->text.age_pressure, d->text.occupied,
        d->text.limit, compact));
}

// All that draw_queue_pressure draws on (its text may begin a pixel above queue_reserve at some scales).
RECT queue_pressure_area(StatisticsData* d, const RECT& client)
{
    const int top = std::min<int>(client.bottom - queue_reserve(d), client.bottom - d->ctx->px_min1(14) - d->ctx->px_min1(4));
    return { 0, std::max(0, top), client.right, client.bottom };
}

void draw_queue_pressure(StatisticsData* d, HDC dc, const RECT& client)
{
    double ratio = d->text.limit <= 0 ? 0.0 : static_cast<double>(d->text.occupied) / static_cast<double>(std::max<int64_t>(1, d->text.limit));
    COLORREF color = pressure_color(ratio, d->text.overflow_pulse);
    std::wstring text = compact_pressure_text(d, false);
    HGDIOBJ oldFont = SelectObject(dc, d->ctx->mono_bold_font());
    int available = std::max(1, static_cast<int>(client.right) - 6);
    int gap = d->ctx->px_min1(7), minimumBar = d->ctx->px_min1(24);
    int measured = text_extent(dc, text);
    if (measured + minimumBar + gap > available) {
        std::wstring compact = compact_pressure_text(d, true);
        int compactMeasured = text_extent(dc, compact);
        if (compactMeasured < measured) { text = compact; measured = compactMeasured; }
    }
    int textWidth = std::min(measured, std::max(1, available - minimumBar - gap));
    int barWidth = std::max(minimumBar, available - textWidth - gap);
    int barHeight = d->ctx->px_min1(9);
    RECT bar = { 3, client.bottom - d->ctx->px_min1(14), 3 + barWidth, client.bottom - d->ctx->px_min1(14) + barHeight };
    fill(dc, bar, RGB(225, 228, 232));
    RECT filled = { bar.left, bar.top, bar.left + static_cast<int>(std::nearbyint((bar.right - bar.left) * std::min(1.0, ratio))), bar.bottom };
    fill(dc, filled, color);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(155, 160, 166));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, bar.left, bar.top, bar.right + 1, bar.bottom + 1);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    RECT textBounds = { bar.right + gap, bar.top - d->ctx->px_min1(4), client.right - 3, bar.top - d->ctx->px_min1(4) + d->ctx->px_min1(18) };
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &textBounds,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
}

// The eight cells and the synth rows' cells exactly as they are drawn; what is repainted and what is invalidated both come from here.
int stats_row_height(StatisticsData* d)
{
    return std::max(std::max(d->ctx->font_height_of(d->ctx->caption_font()), d->ctx->font_height_of(d->ctx->mono_bold_font())), stats_content_height(d) / 4);
}
RECT stats_cell_rect(int index, int columnWidth, int rowHeight, int top)
{
    const int left = (index % 2) * columnWidth, y = top + (index / 2) * rowHeight;
    return { left, y, left + columnWidth, y + rowHeight };
}

void stats_update_tools(StatisticsData* d)
{
    if (!d->tip) return;
    RECT client = client_rect(d->window);
    int contentHeight = stats_content_height(d);
    const int layoutKey = (d->text.queue_limited ? 1 : 0) + (d->synth.shown ? 2 : 0);
    if (client.right == d->lastLayoutWidth && client.bottom == d->lastLayoutHeight && layoutKey == d->lastLayoutQueue) return;
    d->lastLayoutWidth = client.right;
    d->lastLayoutHeight = client.bottom;
    d->lastLayoutQueue = layoutKey;
    for (int i = 0; i < 9; ++i) {
        TOOLINFOW info = {};
        info.cbSize = sizeof(info);
        info.hwnd = d->window;
        info.uId = static_cast<UINT_PTR>(i);
        RECT r;
        if (i < 8) {
            int column = i % 2, row = i / 2;
            int rowTop = row * contentHeight / 4, rowBottom = (row + 1) * contentHeight / 4;
            r = { column * (client.right / 2), rowTop, column == 0 ? client.right / 2 : client.right, rowBottom };
        }
        else r = { 0, client.bottom - queue_reserve(d), client.right, client.bottom };   // the queue-pressure bar
        info.rect = r;
        SendMessageW(d->tip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&info));
    }
}

std::wstring stats_tip_for(StatisticsData* d, int cell)
{
    const app::StatisticsText& t = d->text;
    std::string text;
    if (cell == 8) {
        std::string explanation = t.virtual_queue
            ? "It shows how full the queue of a synthesizer with the chosen rate would be. New events that fit are sent at once; the others are dropped. The events really waiting are shown above. Delays inside the real synthesizer are not included."
            : t.age_pressure
                ? "It shows how long the oldest event has waited, compared with the limit. The event being sent now cannot be dropped. With Drop oldest complete note, needed note ends may wait longer than the limit."
                : "Queue fill counts the event being sent now. To keep a needed Note Off or other non-note message, the overflow setting may briefly go over the limit.";
        return W(format::format_queue_pressure_text(t.virtual_queue, t.age_pressure, t.occupied, t.limit, false)) +
            L"\r\n" + W(explanation) + L"\r\nPurple: note ends and other needed messages have gone over the limit.";
    }
    if (cell != 8) text = app::statistics_cell_tooltip(t, cell);
    std::wstring result = W(text);
    if (cell >= 0 && cell < 8 && (d->captionTruncated[cell] || d->valueTruncated[cell])) {
        std::wstring full = std::wstring(kCaptions[cell]) + L" " + W(t.values[cell]);
        result = result.empty() ? full : full + L"\r\n" + result;
    }
    return result;
}

LRESULT CALLBACK stats_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    StatisticsData* d = self_of<StatisticsData>(window);
    switch (message) {
    case WM_NCCREATE: {
        CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        d = new StatisticsData();
        d->window = window;
        d->ctx = static_cast<UiContext*>(create->lpCreateParams);
        for (int i = 0; i < 8; ++i) d->text.values[i] = "\xE2\x80\x94";
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
        break;
    }
    case WM_CREATE: {
        d->tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0,
            window, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(d->tip, TTM_SETMAXTIPWIDTH, 0, 420);
        set_hover_tip_delays(d->tip);
        for (int i = 0; i < 9; ++i) {
            TOOLINFOW info = {};
            info.cbSize = sizeof(info);
            info.uFlags = TTF_SUBCLASS | TTF_TRANSPARENT;
            info.hwnd = window;
            info.uId = static_cast<UINT_PTR>(i);
            info.lpszText = LPSTR_TEXTCALLBACKW;
            info.rect = { 0, 0, 1, 1 };
            SendMessageW(d->tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        }
        return 0;
    }
    case WM_NCDESTROY:
        delete d;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    case WM_SIZE:
        stats_update_tools(d);
        // DD-090: the columns split the width in half and the values are right-aligned, so every cell moves when
        // the width changes: repaint everything (a resize used to keep the old cells beside the new ones).
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_NOTIFY: {
        NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW* info = reinterpret_cast<NMTTDISPINFOW*>(lParam);
            d->tipText = stats_tip_for(d, static_cast<int>(header->idFrom));
            info->lpszText = const_cast<wchar_t*>(d->tipText.c_str());
            return 0;
        }
        break;
    }
    case WM_RBUTTONUP: {
        POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (cell_at(d, point) == 5) {
            ClientToScreen(window, &point);
            SendMessageW(GetParent(window), WM_MIDIBN_SPEEDMENU, 0, MAKELPARAM(point.x, point.y));
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps;
        HDC target = message == WM_PAINT ? BeginPaint(window, &ps) : reinterpret_cast<HDC>(wParam);
        RECT rect = client_rect(window);
        {
            DoubleBuffer buffer(target, message == WM_PAINT ? ps.rcPaint : rect);
            HDC dc = buffer.dc();
            fill(dc, rect, sys(COLOR_BTNFACE));
            int columnWidth = std::max(1, static_cast<int>(rect.right) / 2);
            int contentHeight = stats_content_height(d);
            int rowHeight = stats_row_height(d);
            const int synthRow = d->synth.shown ? synth_row_height(d) : 0;
            // Only the cells that need painting (live updates invalidate just the cells whose value changed). asked of the
            // window's own clip region, not of the box around it: a change in the first and in the last cell drew all eight.
            unsigned visible = 0xFFFu;
            if (message == WM_PAINT && !g_paint_all_cells) {
                visible = 0;
                for (int i = 0; i < 8 + (d->synth.shown ? app::SynthBrief::kCount : 0); ++i) {
                    const RECT cell = i < 8 ? stats_cell_rect(i, columnWidth, rowHeight, 0) : stats_cell_rect(i - 8, columnWidth, synthRow, contentHeight + 1);
                    if (RectVisible(target, &cell)) visible |= 1u << i;
                }
            }
            if (d->widths.scale != d->ctx->scale_percent() || (visible & ~d->changed)) d->widths.forget();
            d->widths.scale = d->ctx->scale_percent();
            if (message == WM_PAINT) d->changed = 0;
            for (int index = 0; index < 8; ++index) {
                if (!(visible & (1u << index))) continue;
                draw_cell(d, dc, (index % 2) * columnWidth, index, index / 2, columnWidth, rowHeight);
            }
            if (d->synth.shown) {   // a 1 px light grey line (project decision of 12-13: the colour of the group frame, 220,220,220 on Windows 10), then 2 rows x 2 columns under the playback columns, no heading
                const int lineY = contentHeight, srow = synthRow;
                RECT blackLine = { 0, lineY, rect.right, lineY + 1 };
                fill(dc, blackLine, RGB(220, 220, 220));
                for (int i = 0; i < app::SynthBrief::kCount; ++i) {
                    if (!(visible & (1u << (8 + i)))) continue;
                    const std::wstring cap = d->synth.caption[i].empty() ? std::wstring() : W(d->synth.caption[i]) + L":", val = W(d->synth.value[i]);
                    draw_cell(d, dc, (i % 2) * columnWidth, i, i / 2, columnWidth, srow, lineY + 1, &cap, &val, d->synth.problem[i]);
                }
            }
            if (d->text.queue_limited) {
                const RECT area = queue_pressure_area(d, rect);
                if (message != WM_PAINT || g_paint_all_cells || RectVisible(target, &area)) draw_queue_pressure(d, dc, rect);
            }
        }
        if (message == WM_PAINT) EndPaint(window, &ps);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

HWND create_statistics(HWND parent, int id, UiContext* ctx)
{
    return CreateWindowExW(0, kStatsClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), ctx);
}

void StatisticsApi::set_values(HWND window, const app::StatisticsText& newText, unsigned cellMask)
{
    StatisticsData* d = self_of<StatisticsData>(window);
    if (!d) return;
    app::StatisticsText& text = d->text;
    unsigned changed = 0;
    for (int i = 0; i < 8; ++i)
        if ((cellMask & (1u << i)) && text.values[i] != newText.values[i]) { text.values[i] = newText.values[i]; changed |= 1u << i; }
    // The queue-pressure bar (drawn only while the queue is limited; without a limit its figures change too, and nothing shows them).
    const bool layout = text.queue_limited != newText.queue_limited;
    const bool pressure = text.virtual_queue != newText.virtual_queue || text.age_pressure != newText.age_pressure ||
        text.occupied != newText.occupied || text.limit != newText.limit || text.overflow_pulse != newText.overflow_pulse;
    text.queue_limited = newText.queue_limited;
    text.virtual_queue = newText.virtual_queue;
    text.age_pressure = newText.age_pressure;
    text.occupied = newText.occupied;
    text.limit = newText.limit;
    text.overflow_pulse = newText.overflow_pulse;
    text.per_note_gate = newText.per_note_gate;   // (this one and the next: only in the tooltips, which ask when they show)
    if (text.speed_window_description != newText.speed_window_description) text.speed_window_description = newText.speed_window_description;
    if (!changed && !layout && !pressure) return;
    stats_update_tools(d);
    if (layout) {
        InvalidateRect(window, nullptr, FALSE);
        return;
    }
    // Only the cells whose text changed are repainted, and the bar when its figures did.
    const RECT client = client_rect(window);
    if (pressure && text.queue_limited) {
        const RECT area = queue_pressure_area(d, client);
        InvalidateRect(window, &area, FALSE);
    }
    if (!changed) return;
    d->changed |= changed;
    const int columnWidth = std::max(1, static_cast<int>(client.right) / 2), rowHeight = stats_row_height(d);
    for (int i = 0; i < 8; ++i) {
        if (!(changed & (1u << i))) continue;
        const RECT cell = stats_cell_rect(i, columnWidth, rowHeight, 0);
        InvalidateRect(window, &cell, FALSE);
    }
}


// the synth rows. Returns true when the rows appeared or disappeared (the group's height changed: the caller lays out again).
bool StatisticsApi::set_synth(HWND window, const app::SynthBrief& brief)
{
    StatisticsData* d = self_of<StatisticsData>(window);
    if (!d || d->synth == brief) return false;
    const app::SynthBrief previous = d->synth;
    d->synth = brief;
    if (previous.shown != brief.shown) { stats_update_tools(d); InvalidateRect(window, nullptr, FALSE); return true; }
    RECT client = client_rect(window);
    const int lineY = stats_content_height(d), srow = synth_row_height(d), columnWidth = std::max(1, static_cast<int>(client.right) / 2);
    for (int i = 0; i < app::SynthBrief::kCount; ++i) {
        if (previous.value[i] == brief.value[i] && previous.problem[i] == brief.problem[i] && previous.caption[i] == brief.caption[i]) continue;
        const RECT cell = stats_cell_rect(i, columnWidth, srow, lineY + 1);
        d->changed |= 1u << (8 + i);
        InvalidateRect(window, &cell, FALSE);
    }
    return false;
}
void StatisticsApi::set_paint_all(bool all) { g_paint_all_cells = all; }

void StatisticsApi::set_compact(HWND window, bool compact)
{
    StatisticsData* d = self_of<StatisticsData>(window);
    if (!d || d->compact == compact) return;
    d->compact = compact;
    InvalidateRect(window, nullptr, FALSE);
}

int StatisticsApi::preferred_height(HWND window)
{
    StatisticsData* d = self_of<StatisticsData>(window);
    if (!d) return 0;
    int line = std::max(d->ctx->font_height_of(d->ctx->caption_font()), d->ctx->font_height_of(d->ctx->mono_bold_font()));
    return std::max(d->ctx->px_min1(d->compact ? 84 : 104), 4 * (line + 1) + d->ctx->px_min1(18)) + synth_block_height(d);   // the synth rows add only their own height)
}

void StatisticsApi::scale_changed(HWND window)
{
    StatisticsData* d = self_of<StatisticsData>(window);
    if (d) { d->lastLayoutWidth = -1; InvalidateRect(window, nullptr, FALSE); }
}

// ------------------------------------------------------------------ caption button

namespace {

struct CaptionData {
    UiContext* ctx = nullptr;
    CaptionGlyph glyph = GlyphMenu;
    bool hover = false, pressed = false, tracking = false, focused = false;
    COLORREF background = 0;
    bool close_style = false;
    CaptionLook look = CaptionLookModern;
    DWORD press_time = 0;
};

// Windows' own classic caption button (DrawFrameControl) recoloured into Windows 2000's standard scheme,
// so the glyphs and bevels are exactly Windows' while the colours do not follow Windows 10's paler 3D colours.
void draw_windows2000_caption_button(HDC dc, RECT rect, UINT kind, bool pushed)
{
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    if (w <= 0 || h <= 0) return;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (mem == nullptr || bitmap == nullptr || bits == nullptr) {
        if (bitmap) DeleteObject(bitmap);
        if (mem) DeleteDC(mem);
        DrawFrameControl(dc, &rect, DFC_CAPTION, kind | (pushed ? DFCS_PUSHED : 0));
        return;
    }
    HGDIOBJ old = SelectObject(mem, bitmap);
    RECT face = { 0, 0, w, h };
    DrawFrameControl(mem, &face, DFC_CAPTION, kind | (pushed ? DFCS_PUSHED : 0));
    GdiFlush();
    // The system colours DrawFrameControl uses, and Windows 2000's standard scheme for each.
    const COLORREF from[6] = { GetSysColor(COLOR_BTNFACE), GetSysColor(COLOR_3DLIGHT), GetSysColor(COLOR_BTNHIGHLIGHT),
        GetSysColor(COLOR_BTNSHADOW), GetSysColor(COLOR_3DDKSHADOW), GetSysColor(COLOR_BTNTEXT) };
    const COLORREF to[6] = { RGB(212, 208, 200), RGB(212, 208, 200), RGB(255, 255, 255), RGB(128, 128, 128), RGB(64, 64, 64), RGB(0, 0, 0) };
    DWORD* p = static_cast<DWORD*>(bits);
    for (int i = 0; i < w * h; ++i) {
        const int r = (p[i] >> 16) & 0xFF, g = (p[i] >> 8) & 0xFF, b = p[i] & 0xFF;
        int best = 0, bestD = 1 << 30;
        for (int k = 0; k < 6; ++k) {
            const int dr = r - GetRValue(from[k]), dg = g - GetGValue(from[k]), db = b - GetBValue(from[k]);
            const int dist = dr * dr + dg * dg + db * db;
            if (dist < bestD) { bestD = dist; best = k; }
        }
        p[i] = (static_cast<DWORD>(GetRValue(to[best])) << 16) | (static_cast<DWORD>(GetGValue(to[best])) << 8) | GetBValue(to[best]);
    }
    BitBlt(dc, rect.left, rect.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
}

LRESULT CALLBACK caption_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    CaptionData* d = self_of<CaptionData>(window);
    switch (message) {
    case WM_NCCREATE: {
        CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        d = new CaptionData();
        d->ctx = static_cast<UiContext*>(create->lpCreateParams);
        d->background = GetSysColor(COLOR_BTNFACE);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
        break;
    }
    case WM_NCDESTROY:
        delete d;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    case WM_USER + 1:   // set background colour
        d->background = static_cast<COLORREF>(wParam);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETDLGCODE:
        return DLGC_BUTTON;
    case WM_MOUSEMOVE: {
        // (project decision): while pressed the button holds the capture and its
        // look follows whether the pointer is over it, as Windows' own buttons do.
        POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT r = client_rect(window);
        const bool inside = PtInRect(&r, p) != FALSE;
        if (!d->tracking && inside) {
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, window, 0 };
            TrackMouseEvent(&track);
            d->tracking = true;
        }
        if (d->hover != inside) { d->hover = inside; InvalidateRect(window, nullptr, FALSE); }
        return 0;
    }
    case WM_MOUSELEAVE:
        d->tracking = false;
        if (d->pressed && GetCapture() == window) return 0;   // still held: WM_MOUSEMOVE follows the pointer
        d->hover = false;
        d->pressed = false;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:   // a quick second press is a press too (the window-menu button's double-click closes)
        // (project decision): a click does not
        // move the keyboard focus to the button, as on Windows' own title bar; Tab still reaches it and shows the cue.
        SetCapture(window);
        d->pressed = true;
        d->hover = true;
        d->press_time = static_cast<DWORD>(GetMessageTime());
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (d->pressed) {
            d->pressed = false;
            POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            RECT r = client_rect(window);
            const bool inside = PtInRect(&r, p) != FALSE;
            d->hover = inside;
            if (GetCapture() == window) ReleaseCapture();
            InvalidateRect(window, nullptr, FALSE);
            if (inside)   // the action only on release over the button
                SendMessageW(GetParent(window), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(window), BN_CLICKED), reinterpret_cast<LPARAM>(window));
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (d->pressed && reinterpret_cast<HWND>(lParam) != window) {   // capture taken away (Alt+Tab, a menu): no click
            d->pressed = false;
            d->hover = false;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_SPACE || wParam == VK_RETURN) {
            SendMessageW(GetParent(window), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(window), BN_CLICKED), reinterpret_cast<LPARAM>(window));
            return 0;
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        d->focused = message == WM_SETFOCUS;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_GETOBJECT:
        break;
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps;
        HDC target = message == WM_PAINT ? BeginPaint(window, &ps) : reinterpret_cast<HDC>(wParam);
        RECT rect = client_rect(window);
        {
            DoubleBuffer buffer(target, message == WM_PAINT ? ps.rcPaint : rect);
            HDC dc = buffer.dc();
            const bool classicLook = d->look == CaptionLookClassic || d->look == CaptionLookWindows2000;
            const bool down = d->pressed && d->hover, hot = d->hover && !d->pressed;   // held off the button = normal look
            bool closeHot = d->glyph == GlyphClose && (hot || down) && !classicLook;
            COLORREF bg = d->background;
            if (closeHot) bg = d->pressed ? RGB(241, 112, 122) : RGB(232, 17, 35);
            else if (down) bg = RGB(std::max(0, GetRValue(bg) - 40), std::max(0, GetGValue(bg) - 40), std::max(0, GetBValue(bg) - 40));
            else if (hot) bg = RGB(std::max(0, GetRValue(bg) - 22), std::max(0, GetGValue(bg) - 22), std::max(0, GetBValue(bg) - 22));
            if (classicLook) bg = d->background;   // Windows 98-7 classic caption buttons have no hover colour
            fill(dc, rect, bg);
            if (classicLook) {
                if (d->glyph == GlyphMenu) {
                    // The program icon, as the classic title bar shows it (a click opens the window menu there too).
                    HWND root = GetAncestor(window, GA_ROOT);
                    HICON icon = reinterpret_cast<HICON>(SendMessageW(root, WM_GETICON, ICON_SMALL, 0));
                    if (icon == nullptr) icon = reinterpret_cast<HICON>(GetClassLongPtrW(root, GCLP_HICONSM));
                    if (icon == nullptr) icon = reinterpret_cast<HICON>(GetClassLongPtrW(root, GCLP_HICON));
                    int side = std::min(static_cast<int>(std::min(rect.right - rect.left, rect.bottom - rect.top)), std::max(8, d->ctx->px(16)));
                    if (icon != nullptr)
                        DrawIconEx(dc, (rect.left + rect.right - side) / 2, (rect.top + rect.bottom - side) / 2, icon, side, side, 0, nullptr, DI_NORMAL);
                }
                else {
                    UINT kind = d->glyph == GlyphMinimize ? DFCS_CAPTIONMIN : d->glyph == GlyphMaximize ? DFCS_CAPTIONMAX
                        : d->glyph == GlyphRestore ? DFCS_CAPTIONRESTORE : DFCS_CAPTIONCLOSE;
                    RECT face = rect;
                    if (d->look == CaptionLookWindows2000) draw_windows2000_caption_button(dc, face, kind, down);
                    else DrawFrameControl(dc, &face, DFC_CAPTION, kind | (down ? DFCS_PUSHED : 0));
                }
                if (d->focused && (SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0) {
                    RECT focus = { rect.left + 2, rect.top + 2, rect.right - 2, rect.bottom - 2 };
                    DrawFocusRect(dc, &focus);
                }
            }
            if (d->look == CaptionLookBevelled) {
                // A raised two-line bevel in the strip's own colour (sunken while pressed), as a classic push button.
                auto mix = [](COLORREF a, COLORREF b, int percentB) {
                    return RGB((GetRValue(a) * (100 - percentB) + GetRValue(b) * percentB) / 100,
                        (GetGValue(a) * (100 - percentB) + GetGValue(b) * percentB) / 100,
                        (GetBValue(a) * (100 - percentB) + GetBValue(b) * percentB) / 100);
                };
                COLORREF outerLight = mix(bg, RGB(255, 255, 255), 75), innerLight = mix(bg, RGB(255, 255, 255), 35);
                COLORREF innerDark = mix(bg, RGB(0, 0, 0), 30), outerDark = mix(bg, RGB(0, 0, 0), 70);
                bool sunken = d->pressed && d->hover;
                int t = std::max(1, d->ctx->px(1));
                auto edge = [&](RECT r, COLORREF topLeft, COLORREF bottomRight) {
                    fill(dc, { r.left, r.top, r.right, r.top + t }, topLeft);
                    fill(dc, { r.left, r.top, r.left + t, r.bottom }, topLeft);
                    fill(dc, { r.left, r.bottom - t, r.right, r.bottom }, bottomRight);
                    fill(dc, { r.right - t, r.top, r.right, r.bottom }, bottomRight);
                };
                RECT inner = { rect.left + t, rect.top + t, rect.right - t, rect.bottom - t };
                if (sunken) { edge(rect, outerDark, outerLight); edge(inner, innerDark, bg); }
                else { edge(rect, outerLight, outerDark); edge(inner, innerLight, innerDark); }
            }
            COLORREF ink = closeHot ? RGB(255, 255, 255) : sys(COLOR_WINDOWTEXT);
            HPEN pen = CreatePen(PS_SOLID, std::max(1, d->ctx->px(1)), ink);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            int cx = (rect.left + rect.right) / 2, cy = (rect.top + rect.bottom) / 2;
            if (d->look == CaptionLookBevelled && d->pressed && d->hover) { ++cx; ++cy; }   // a pressed classic button's face moves
            // Half extent. v1 draws these glyphs as text ("≡", "□", "×") in the window's UI font, so they are about
            // as large as a capital letter; follow the font height (clamped to the button) rather than the button size.
            int box = static_cast<int>(std::min(rect.right - rect.left, rect.bottom - rect.top));
            // (user "yes", about 3:05 PM 11-26): the modern look matches Windows 10/11: glyphs one pixel smaller
            // (10 x 10 at 100 %) and the minimize line centred. The bevelled look keeps its classic proportions.
            const bool modern = d->look == CaptionLookModern;
            const int e = modern ? 0 : 1;
            int s = std::max(3, std::min(box * 3 / 10, (d->ctx->font_height() * 3 + 5) / 10));
            if (!classicLook) switch (d->glyph) {
            case GlyphMenu:
                for (int i = -1; i <= 1; ++i) { MoveToEx(dc, cx - s, cy + i * s * 2 / 3, nullptr); LineTo(dc, cx + s + 1, cy + i * s * 2 / 3); }
                break;
            case GlyphMinimize:
                MoveToEx(dc, cx - s, modern ? cy : cy + s / 2, nullptr);
                LineTo(dc, cx + s + e, modern ? cy : cy + s / 2);
                break;
            case GlyphMaximize:
                Rectangle(dc, cx - s, cy - s, cx + s + e, cy + s + e);
                break;
            case GlyphRestore: {
                int o = std::max(2, s / 3);
                Rectangle(dc, cx - s, cy - s + o, cx + s - o + e, cy + s + e);
                MoveToEx(dc, cx - s + o, cy - s + o, nullptr);
                LineTo(dc, cx - s + o, cy - s);
                LineTo(dc, cx + s + e - (1 - e), cy - s);
                LineTo(dc, cx + s + e - (1 - e), cy + s - o + e);
                LineTo(dc, cx + s - o + e, cy + s - o + e);
                break;
            }
            case GlyphClose:
                MoveToEx(dc, cx - s, cy - s, nullptr);
                LineTo(dc, cx + s + e, cy + s + e);
                MoveToEx(dc, cx - s, cy + s - (1 - e), nullptr);
                LineTo(dc, cx + s + e, cy - s - 1);
                break;
            }
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            if (!classicLook && d->focused && (SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0) {
                RECT focus = { rect.left + 2, rect.top + 2, rect.right - 2, rect.bottom - 2 };
                DrawFocusRect(dc, &focus);
            }
        }
        if (message == WM_PAINT) EndPaint(window, &ps);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

HWND create_caption_button(HWND parent, int id, CaptionGlyph glyph, UiContext* ctx, const wchar_t* accessibleName)
{
    HWND window = CreateWindowExW(0, kCaptionButtonClass, accessibleName, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), ctx);
    CaptionData* d = self_of<CaptionData>(window);
    if (d) d->glyph = glyph;
    return window;
}

void set_caption_glyph(HWND button, CaptionGlyph glyph)
{
    CaptionData* d = self_of<CaptionData>(button);
    if (d && d->glyph != glyph) { d->glyph = glyph; InvalidateRect(button, nullptr, FALSE); }
}

void set_caption_look(HWND button, CaptionLook look)
{
    CaptionData* d = self_of<CaptionData>(button);
    if (d && d->look != look) { d->look = look; InvalidateRect(button, nullptr, FALSE); }
}

bool caption_button_shows_pressed(HWND button)
{
    CaptionData* d = self_of<CaptionData>(button);
    return d != nullptr && d->pressed && d->hover;
}

DWORD caption_button_last_press_time(HWND button)
{
    CaptionData* d = self_of<CaptionData>(button);
    return d != nullptr ? d->press_time : 0;
}

SystemCaptionMetrics themed_title_bar_metrics(int scalePercent)
{
    auto scaled = [scalePercent](int v) { return std::max(1, (v * scalePercent + 50) / 100); };
    RECT r = { 0, 0, 100, 100 };
    int top = 0;
    if (AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0)) top = -r.top;
    if (top <= 0) top = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYSIZEFRAME);
    if (top <= 0) top = 31;
    SystemCaptionMetrics m;
    m.height = scaled(top);
    m.button_w = scaled(46);
    m.button_h = m.height;
    m.gap = 0;
    return m;
}

SystemCaptionMetrics windows2000_caption_metrics(int scalePercent)
{
    auto scaled = [scalePercent](int v) { return std::max(1, (v * scalePercent + 50) / 100); };
    SystemCaptionMetrics m;
    m.height = scaled(19);
    m.button_w = scaled(18);
    m.button_h = scaled(18);
    m.gap = scaled(2);
    return m;
}

HFONT create_windows2000_caption_font(int scalePercent)
{
    LOGFONTW font = {};
    wcsncpy_s(font.lfFaceName, L"Tahoma", _TRUNCATE);
    font.lfHeight = -std::max(1, (11 * scalePercent + 50) / 100);   // 8 points at 96 dpi
    font.lfWeight = FW_BOLD;
    font.lfCharSet = DEFAULT_CHARSET;
    if (apply_pixel_font(font, scalePercent, 96)) return CreateFontIndirectW(&font);   // 50 %: the pixel font
    HFONT tahoma = CreateFontIndirectW(&font);
    if (tahoma != nullptr) {
        wchar_t face[LF_FACESIZE] = {};
        HDC dc = GetDC(nullptr);
        HGDIOBJ old = SelectObject(dc, tahoma);
        GetTextFaceW(dc, LF_FACESIZE, face);
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
        if (_wcsicmp(face, L"Tahoma") == 0) return tahoma;
        DeleteObject(tahoma);
    }
    HFONT system = create_system_caption_font(scalePercent);
    LOGFONTW fallback = {};
    if (system != nullptr && GetObjectW(system, sizeof(fallback), &fallback) == sizeof(fallback)) {
        DeleteObject(system);
        fallback.lfWeight = FW_BOLD;
        return CreateFontIndirectW(&fallback);
    }
    return system;
}

namespace {
int g_visual_styles_override = -1;
}

void set_caption_visual_styles_override(int value) { g_visual_styles_override = value; }

bool caption_visual_styles_active()
{
    if (g_visual_styles_override >= 0) return g_visual_styles_override != 0;
    typedef BOOL (WINAPI* ThemedFn)();
    static ThemedFn isAppThemed = nullptr, isThemeActive = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        HMODULE module = LoadLibraryW(L"uxtheme.dll");   // absent on Windows 98 and 2000: classic
        if (module != nullptr) {
            isAppThemed = reinterpret_cast<ThemedFn>(GetProcAddress(module, "IsAppThemed"));
            isThemeActive = reinterpret_cast<ThemedFn>(GetProcAddress(module, "IsThemeActive"));
        }
    }
    if (isAppThemed == nullptr || isThemeActive == nullptr) return false;
    return isThemeActive() != FALSE && isAppThemed() != FALSE;
}

SystemCaptionMetrics system_caption_metrics(int scalePercent)
{
    auto scaled = [scalePercent](int v) { return std::max(1, (v * scalePercent + 50) / 100); };
    int cyCaption = GetSystemMetrics(SM_CYCAPTION), cxSize = GetSystemMetrics(SM_CXSIZE), cySize = GetSystemMetrics(SM_CYSIZE);
    if (cyCaption <= 0) cyCaption = 19;
    if (cySize <= 0) cySize = 18;
    if (cxSize <= 0) cxSize = cySize;
    // With a visual style Windows reports the wide modern button cell (36 x 22 at 96 dpi); the classic button there is
    // as wide as it is high.
    if (caption_visual_styles_active()) cxSize = cySize;
    SystemCaptionMetrics m;
    m.height = scaled(cyCaption);
    m.button_w = scaled(cxSize);
    m.button_h = scaled(cySize);
    m.gap = scaled(2);
    return m;
}

HFONT create_system_caption_font(int scalePercent)
{
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    BOOL got = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0);
    if (!got) {   // Windows XP and older know the structure without its last field (iPaddedBorderWidth)
        metrics.cbSize = sizeof(metrics) - sizeof(int);
        got = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0);
    }
    LOGFONTW font = {};
    if (got) font = metrics.lfCaptionFont;
    else {
        wcsncpy_s(font.lfFaceName, L"MS Sans Serif", _TRUNCATE);
        font.lfHeight = -11;
        font.lfWeight = FW_BOLD;
    }
    font.lfHeight = static_cast<LONG>((static_cast<long long>(font.lfHeight) * scalePercent + (font.lfHeight < 0 ? -50 : 50)) / 100);
    if (font.lfHeight == 0) font.lfHeight = -1;
    apply_pixel_font(font, scalePercent, 96);   // 50 %: the pixel font
    return CreateFontIndirectW(&font);
}

// ------------------------------------------------------------------ tooltips

TooltipHost::~TooltipHost()
{
    if (tip_ && IsWindow(tip_)) DestroyWindow(tip_);
}

void TooltipHost::create(HWND owner)
{
    owner_ = owner;
    tip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0,
        owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(tip_, TTM_SETMAXTIPWIDTH, 0, 420);
    set_hover_tip_delays(tip_);
}

void TooltipHost::set_maximum_width(int pixels) { SendMessageW(tip_, TTM_SETMAXTIPWIDTH, 0, pixels); }

void TooltipHost::add_control(HWND control)
{
    TOOLINFOW info = {};
    info.cbSize = sizeof(info);
    info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    info.hwnd = owner_;
    info.uId = reinterpret_cast<UINT_PTR>(control);
    info.lpszText = LPSTR_TEXTCALLBACKW;
    SendMessageW(tip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

void TooltipHost::remove_control(HWND control)
{
    TOOLINFOW info = {};
    info.cbSize = sizeof(info);
    info.hwnd = owner_;
    info.uId = reinterpret_cast<UINT_PTR>(control);
    SendMessageW(tip_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

bool TooltipHost::handle_notify(NMHDR* header, const std::function<std::wstring(HWND)>& provider)
{
    if (header->code != TTN_GETDISPINFOW || header->hwndFrom != tip_) return false;
    NMTTDISPINFOW* info = reinterpret_cast<NMTTDISPINFOW*>(header);
    HWND control = (info->uFlags & TTF_IDISHWND) ? reinterpret_cast<HWND>(header->idFrom) : nullptr;
    text_ = control ? provider(control) : std::wstring();
    info->lpszText = const_cast<wchar_t*>(text_.c_str());
    return true;
}

namespace {

HWND g_transient_tip = nullptr;
UINT_PTR g_transient_timer = 0;   // Windows gives a timer without a window its own number

void CALLBACK transient_tip_timer(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    if (id != g_transient_timer) return;   // (an earlier tip's: the tip shown now keeps its own time)
    g_transient_timer = 0;
    if (g_transient_tip) {
        DestroyWindow(g_transient_tip);
        g_transient_tip = nullptr;
    }
}

} // namespace

// IAccPropServices, or null where Windows has none
static void* screen_reader_services()
{
    // As main_window.cpp's set_accessible_name: IAccPropServices found at run time and called by its place in the table (slot 7
    // SetHwndPropStr, slot 9 ClearHwndProps); the property id goes by value.
    static const GUID clsid = { 0xb5f8350b, 0x0548, 0x48b1, { 0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7 } };
    static const GUID iid = { 0x6e26e776, 0x04f0, 0x495d, { 0x80, 0xe4, 0x33, 0x30, 0x35, 0x2e, 0x31, 0x69 } };
    static void* services = nullptr;
    static bool tried = GetEnvironmentVariableW(L"MIDIBN_NO_ACC", nullptr, 0) != 0;
    if (!tried) {
        tried = true;
        CoInitialize(nullptr);
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, iid, &services))) services = nullptr;
    }
    return services;
}

// Slot 6, SetHwndProp: the role (PROPID_ACC_ROLE) as a number.
void set_screen_reader_push_button(HWND control)
{
    typedef HRESULT(WINAPI * SetPropFn)(void*, HWND, DWORD, DWORD, GUID, VARIANT);
    static const GUID roleId = { 0xcb905ff2, 0x7bd1, 0x4c05, { 0xb3, 0xc8, 0xe6, 0xc2, 0x41, 0x36, 0x4d, 0x70 } };
    void* services = screen_reader_services();
    if (!services || !IsWindow(control)) return;
    VARIANT role = {};
    role.vt = VT_I4;
    role.lVal = 0x2B;   // ROLE_SYSTEM_PUSHBUTTON
    reinterpret_cast<SetPropFn>((*reinterpret_cast<void***>(services))[6])(services, control, static_cast<DWORD>(OBJID_CLIENT), static_cast<DWORD>(CHILDID_SELF), roleId, role);
}

void set_screen_reader_name(HWND control, const std::wstring& name)
{
    typedef HRESULT(WINAPI * SetNameFn)(void*, HWND, DWORD, DWORD, GUID, LPCWSTR);
    typedef HRESULT(WINAPI * ClearFn)(void*, HWND, DWORD, DWORD, const GUID*, int);
    static const GUID nameId = { 0x608d3df8, 0x8128, 0x4aa7, { 0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91 } };
    void* services = screen_reader_services();
    if (!services || !IsWindow(control)) return;
    void** table = *reinterpret_cast<void***>(services);
    const DWORD client = static_cast<DWORD>(OBJID_CLIENT), self = static_cast<DWORD>(CHILDID_SELF);
    if (name.empty()) reinterpret_cast<ClearFn>(table[9])(services, control, client, self, &nameId, 1);
    else reinterpret_cast<SetNameFn>(table[7])(services, control, client, self, nameId, name.c_str());
}

void set_hover_tip_delays(HWND tooltip)
{
    if (!tooltip) return;
    SendMessageW(tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 500);
    SendMessageW(tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
}

void keep_tip_on_screen(HWND tooltip, LONG above)
{
    RECT at;
    if (!tooltip || !IsWindowVisible(tooltip) || !GetWindowRect(tooltip, &at)) return;
    MONITORINFO screen = {};
    screen.cbSize = sizeof(screen);
    if (!GetMonitorInfoW(MonitorFromPoint(POINT{ at.left, above }, MONITOR_DEFAULTTONEAREST), &screen)) return;
    const RECT& area = screen.rcMonitor;
    const LONG x = std::max(area.left, std::min(at.left, area.right - (at.right - at.left)));
    const LONG y = at.bottom > area.bottom ? std::max(area.top, above - (at.bottom - at.top)) : at.top;
    if (x != at.left || y != at.top) SendMessageW(tooltip, TTM_TRACKPOSITION, 0, MAKELPARAM(x, y));
}

// A tip shown after a click as feedback (tracking tip): it appears at once on purpose, it is not a hover tip.
void show_transient_tip(HWND control, const std::wstring& text, int milliseconds)
{
    if (g_transient_tip) { DestroyWindow(g_transient_tip); g_transient_tip = nullptr; }
    g_transient_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0,
        GetAncestor(control, GA_ROOT), nullptr, GetModuleHandleW(nullptr), nullptr);
    TOOLINFOW info = {};
    info.cbSize = sizeof(info);
    info.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    info.hwnd = control;
    info.uId = 1;
    info.lpszText = const_cast<wchar_t*>(text.c_str());
    SendMessageW(g_transient_tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    RECT rect;
    GetWindowRect(control, &rect);
    SendMessageW(g_transient_tip, TTM_TRACKPOSITION, 0, MAKELPARAM(rect.left, rect.bottom));
    SendMessageW(g_transient_tip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&info));
    keep_tip_on_screen(g_transient_tip, rect.top);
    if (g_transient_timer) KillTimer(nullptr, g_transient_timer);
    g_transient_timer = SetTimer(nullptr, 0, static_cast<UINT>(milliseconds), transient_tip_timer);
}

// ------------------------------------------------------------------ registration

void register_control_classes(HINSTANCE instance)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // DD-090: every one of these controls draws from its full size (aligned text, half-width columns, a centred
    // glyph), so a size change invalidates the whole control (CS_HREDRAW | CS_VREDRAW), as the standard controls do.
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = label_proc;
    wc.lpszClassName = kLabelClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = timeline_proc;
    wc.lpszClassName = kTimelineClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = stats_proc;
    wc.lpszClassName = kStatsClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = caption_proc;
    wc.lpszClassName = kCaptionButtonClass;
    RegisterClassExW(&wc);
}

// ------------------------------------------------------------------ check boxes and radio buttons

namespace {

// uxtheme.dll is resolved at run time: Windows XP has it, but a visual style may be switched off, and the program
// must also start where the library or the functions are missing (classic look then).
struct ThemeApi {
    typedef HANDLE (WINAPI* OpenFn)(HWND, LPCWSTR);
    typedef HRESULT (WINAPI* CloseFn)(HANDLE);
    typedef HRESULT (WINAPI* DrawFn)(HANDLE, HDC, int, int, const RECT*, const RECT*);
    typedef HRESULT (WINAPI* SizeFn)(HANDLE, HDC, int, int, const RECT*, int, SIZE*);
    OpenFn open = nullptr;
    CloseFn close = nullptr;
    DrawFn draw = nullptr;
    SizeFn size = nullptr;
    ThemeApi()
    {
        HMODULE module = LoadLibraryW(L"uxtheme.dll");
        if (module == nullptr) return;
        open = reinterpret_cast<OpenFn>(GetProcAddress(module, "OpenThemeData"));
        close = reinterpret_cast<CloseFn>(GetProcAddress(module, "CloseThemeData"));
        draw = reinterpret_cast<DrawFn>(GetProcAddress(module, "DrawThemeBackground"));
        size = reinterpret_cast<SizeFn>(GetProcAddress(module, "GetThemePartSize"));
        if (!open || !close || !draw || !size) open = nullptr;
    }
    bool available() const { return open != nullptr; }
};

const ThemeApi& theme_api()
{
    static ThemeApi api;
    return api;
}

const wchar_t kScaledButtonProp[] = L"MidiBnScaledButton";
const int kThemeCheckboxPart = 3, kThemeRadioPart = 2;   // BP_CHECKBOX, BP_RADIOBUTTON
const int kThemeNativeBoxPixels = 13;                    // the canonical box: the classic and the Windows 7-10 size at 96 dpi

struct ScaledButtonData {
    UiContext* ctx = nullptr;
    WNDPROC original = nullptr;
    HANDLE theme = nullptr;
    bool theme_tried = false;
    bool hot = false;
};

void close_button_theme(ScaledButtonData* data)
{
    if (data->theme != nullptr) theme_api().close(data->theme);
    data->theme = nullptr;
    data->theme_tried = false;
}

HANDLE button_theme(HWND window, ScaledButtonData* data)
{
    if (!data->theme_tried) {
        data->theme_tried = true;
        if (theme_api().available()) data->theme = theme_api().open(window, L"BUTTON");
    }
    return data->theme;
}

// Draws the box (or circle) of a check box / radio button into `box` of `dc`: the theme's picture at its own size,
// stretched to the scaled size when that differs, or the classic frame control (which scales its own glyph).
// (`back`: what is behind it)
void draw_scaled_glyph(HWND window, ScaledButtonData* data, HDC dc, HBRUSH back, const RECT& box, bool radio, bool checked, bool enabled, bool pressed, bool hot)
{
    int width = box.right - box.left, height = box.bottom - box.top;
    HANDLE theme = button_theme(window, data);
    if (theme != nullptr) {
        // CBS_/RBS_ states: unchecked normal, hot, pressed, disabled = 1..4; checked = 5..8.
        int state = (enabled ? (pressed ? 3 : hot ? 2 : 1) : 4) + (checked ? 4 : 0);
        int part = radio ? kThemeRadioPart : kThemeCheckboxPart;
        SIZE native = { kThemeNativeBoxPixels, kThemeNativeBoxPixels };
        theme_api().size(theme, dc, part, state, nullptr, 1 /* TS_DRAW */, &native);
        if (native.cx < 1 || native.cy < 1) native.cx = native.cy = kThemeNativeBoxPixels;
        if (native.cx == width && native.cy == height) {
            RECT at = box;
            theme_api().draw(theme, dc, part, state, &at, nullptr);
            return;
        }
        HDC memory = CreateCompatibleDC(dc);
        HBITMAP bitmap = memory ? CreateCompatibleBitmap(dc, native.cx, native.cy) : nullptr;
        if (!bitmap) {   // no memory for the picture: the theme draws into the box itself
            if (memory) DeleteDC(memory);
            RECT at = box;
            theme_api().draw(theme, dc, part, state, &at, nullptr);
            return;
        }
        HGDIOBJ old = SelectObject(memory, bitmap);
        RECT whole = { 0, 0, native.cx, native.cy };
        FillRect(memory, &whole, back);
        theme_api().draw(theme, memory, part, state, &whole, nullptr);
        int oldMode = SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, box.left, box.top, width, height, memory, 0, 0, native.cx, native.cy, SRCCOPY);
        SetStretchBltMode(dc, oldMode);
        SelectObject(memory, old);
        DeleteObject(bitmap);
        DeleteDC(memory);
        return;
    }
    RECT at = box;
    UINT kind = (radio ? DFCS_BUTTONRADIO : DFCS_BUTTONCHECK) | (checked ? DFCS_CHECKED : 0) | (enabled ? 0 : DFCS_INACTIVE) | (pressed ? DFCS_PUSHED : 0);
    DrawFrameControl(dc, &at, DFC_BUTTON, kind);
}

void paint_scaled_button(HWND window, ScaledButtonData* data, HDC target, const RECT& area)
{
    RECT rect = client_rect(window);
    UiContext* ctx = data->ctx;
    LONG style = GetWindowLongW(window, GWL_STYLE);
    int type = style & BS_TYPEMASK;
    bool radio = type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON;
    bool enabled = IsWindowEnabled(window) != FALSE;
    LRESULT buttonState = SendMessageW(window, BM_GETSTATE, 0, 0);
    bool pressed = (buttonState & BST_PUSHED) != 0;
    bool checked = SendMessageW(window, BM_GETCHECK, 0, 0) != BST_UNCHECKED;
    bool focused = GetFocus() == window;
    bool multiline = (style & BS_MULTILINE) != 0;
    bool centreBox = !multiline || (style & BS_VCENTER) == BS_VCENTER;
    DoubleBuffer buffer(target, area);
    HDC dc = buffer.dc();
    // the window around it is asked for its colour, as Windows' own tick box asks (the FM page's tabs are white: grey strips there)
    HBRUSH back = reinterpret_cast<HBRUSH>(SendMessageW(GetParent(window), WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(window)));
    if (back == nullptr || back == GetStockObject(NULL_BRUSH)) back = GetSysColorBrush(COLOR_BTNFACE);
    FillRect(dc, &rect, back);

    int boxSize = ctx ? ctx->px_min1(kThemeNativeBoxPixels) : kThemeNativeBoxPixels;
    int gap = ctx ? std::max(3, ctx->px(4)) : 4;
    int clientHeight = rect.bottom - rect.top;
    int boxTop = centreBox ? rect.top + (clientHeight - boxSize) / 2 : rect.top + 1;
    RECT box = { rect.left, boxTop, rect.left + boxSize, boxTop + boxSize };

    HFONT font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    if (font == nullptr) font = ctx ? ctx->ui_font() : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, enabled ? sys(COLOR_BTNTEXT) : (ctx ? ctx->disabled_text_color() : sys(COLOR_GRAYTEXT)));

    int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(window, &text[0], length + 1);
    text.resize(static_cast<size_t>(length));
    RECT textBox = { box.right + gap, rect.top, rect.right, rect.bottom };
    UINT flags = DT_LEFT | DT_NOPREFIX | (multiline ? DT_WORDBREAK : DT_SINGLELINE | DT_VCENTER);
    RECT used = textBox;
    if (!text.empty()) {
        midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &used, flags | DT_CALCRECT);
        int textHeight = used.bottom - used.top;
        if (multiline) {
            int top = (style & BS_VCENTER) == BS_VCENTER ? rect.top + (clientHeight - textHeight) / 2 : rect.top;
            OffsetRect(&used, 0, top - used.top);
        }
        else {
            used.top = rect.top + (clientHeight - textHeight) / 2;
            used.bottom = used.top + textHeight;
        }
        used.right = std::min<LONG>(used.right, textBox.right);
        midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &used, DT_LEFT | DT_NOPREFIX | (multiline ? DT_WORDBREAK : DT_SINGLELINE) | DT_NOCLIP);
    }
    SelectObject(dc, oldFont);

    draw_scaled_glyph(window, data, dc, back, box, radio, checked, enabled, pressed, data->hot && !pressed);

    if (focused && enabled) {
        // Keyboard focus cue: shown unless Windows is hiding focus cues (before the first keyboard use).
        LRESULT uiState = SendMessageW(window, 0x0129 /* WM_QUERYUISTATE */, 0, 0);
        if ((uiState & 1 /* UISF_HIDEFOCUS */) == 0) {
            RECT focus = used;
            if (text.empty()) focus = box;
            InflateRect(&focus, 2, 1);
            focus.left = std::max<LONG>(focus.left, rect.left);
            focus.right = std::min<LONG>(focus.right, rect.right);
            focus.top = std::max<LONG>(focus.top, rect.top);
            focus.bottom = std::min<LONG>(focus.bottom, rect.bottom);
            SetTextColor(dc, sys(COLOR_BTNTEXT));
            SetBkColor(dc, sys(COLOR_BTNFACE));
            DrawFocusRect(dc, &focus);
        }
    }
}

LRESULT CALLBACK scaled_button_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    ScaledButtonData* data = reinterpret_cast<ScaledButtonData*>(GetPropW(window, kScaledButtonProp));
    if (data == nullptr) return DefWindowProcW(window, message, wParam, lParam);
    WNDPROC original = data->original;
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps = {};
        HDC target = message == WM_PAINT ? BeginPaint(window, &ps) : reinterpret_cast<HDC>(wParam);
        RECT area = message == WM_PAINT ? ps.rcPaint : client_rect(window);
        if (area.right > area.left && area.bottom > area.top) paint_scaled_button(window, data, target, area);
        if (message == WM_PAINT) EndPaint(window, &ps);
        return 0;
    }
    case WM_NCDESTROY: {
        close_button_theme(data);
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
        RemovePropW(window, kScaledButtonProp);
        delete data;
        return CallWindowProcW(original, window, message, wParam, lParam);
    }
    case WM_THEMECHANGED:
        close_button_theme(data);
        break;
    case WM_MOUSEMOVE:
        if (!data->hot) {
            data->hot = true;
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, window, 0 };
            TrackMouseEvent(&track);
            InvalidateRect(window, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        data->hot = false;
        InvalidateRect(window, nullptr, FALSE);
        break;
    default:
        break;
    }
    LRESULT result = CallWindowProcW(original, window, message, wParam, lParam);
    switch (message) {
    case BM_SETCHECK: case BM_SETSTATE: case BM_CLICK: case WM_ENABLE: case WM_SETTEXT: case WM_SETFONT:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_KEYDOWN: case WM_KEYUP:
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_CAPTURECHANGED: case WM_CANCELMODE: case WM_SHOWWINDOW:
    case WM_THEMECHANGED: case 0x0128 /* WM_UPDATEUISTATE */:
        // The system control may have drawn its own (system-size) version for the change; draw ours over it at once.
        if (IsWindowVisible(window)) {
            InvalidateRect(window, nullptr, FALSE);
            UpdateWindow(window);
        }
        break;
    default:
        break;
    }
    return result;
}

} // namespace

void attach_scaled_button(HWND button, UiContext* ctx)
{
    if (button == nullptr || GetPropW(button, kScaledButtonProp) != nullptr) return;
    wchar_t className[16] = {};
    GetClassNameW(button, className, 16);
    if (_wcsicmp(className, L"Button") != 0) return;   // the style bits mean something else in a combo box, an edit box...
    int type = GetWindowLongW(button, GWL_STYLE) & BS_TYPEMASK;
    if (type != BS_CHECKBOX && type != BS_AUTOCHECKBOX && type != BS_RADIOBUTTON && type != BS_AUTORADIOBUTTON) return;
    ScaledButtonData* data = new ScaledButtonData();
    data->ctx = ctx;
    data->original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(button, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(scaled_button_proc)));
    SetPropW(button, kScaledButtonProp, data);
    InvalidateRect(button, nullptr, TRUE);
}

} // namespace ui
} // namespace midibn
