// Input controls: the scrub-or-type numeric field, the slider with v1's
// click-to-position rule, and the Rate model popup.
#include "controls.h"
#include "touch_input.h"

#include "midibn/app/ui_mappings.h"
#include "midibn/app/common_values.h"
#include "midibn/format/net_format.h"

#include <commctrl.h>
#include <oleacc.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace midibn {
namespace ui {

namespace {

COLORREF sys(int index) { return GetSysColor(index); }

// ------------------------------------------------------------------ scrub field palette

struct FieldPalette {
    bool initialized = false;
    bool classic = false;     // no visual style: white with a sunken edge, in the system's colours of the moment
    COLORREF color[2] = {};   // [0] disabled, [1] enabled
    HBRUSH brush[2] = {};
    int edge = 1;                  // a drop-down list's edge with a visual style: its width in pixels
    COLORREF edge_color[3] = {};   // and its colour: [0] disabled, [1] at rest and focused, [2] under the mouse
};
FieldPalette g_field_palette;

struct ArrowTheme {
    typedef HANDLE (WINAPI* OpenFn)(HWND, LPCWSTR);
    typedef HRESULT (WINAPI* CloseFn)(HANDLE);
    typedef HRESULT (WINAPI* DrawFn)(HANDLE, HDC, int, int, const RECT*, const RECT*);
    typedef HRESULT (WINAPI* SizeFn)(HANDLE, HDC, int, int, const RECT*, int, SIZE*);
    OpenFn open = nullptr;
    CloseFn close = nullptr;
    DrawFn draw = nullptr;
    SizeFn size = nullptr;
    typedef BOOL (WINAPI* DefinedFn)(HANDLE, int, int);
    DefinedFn defined = nullptr;
    ArrowTheme()
    {
        HMODULE module = LoadLibraryW(L"uxtheme.dll");
        if (!module) return;
        open = reinterpret_cast<OpenFn>(GetProcAddress(module, "OpenThemeData"));
        close = reinterpret_cast<CloseFn>(GetProcAddress(module, "CloseThemeData"));
        draw = reinterpret_cast<DrawFn>(GetProcAddress(module, "DrawThemeBackground"));
        size = reinterpret_cast<SizeFn>(GetProcAddress(module, "GetThemePartSize"));
        defined = reinterpret_cast<DefinedFn>(GetProcAddress(module, "IsThemePartDefined"));
        if (!open || !close || !draw) open = nullptr;
    }
};

const ArrowTheme& theme_api()
{
    static const ArrowTheme api;
    return api;
}

// (user, "C."): are drop-down lists drawn without a visual style now? So it is on Windows 95, 98 and 2000 (no uxtheme.dll), with
// the classic theme or none, in a program without the version 6 common controls, and with a high-contrast scheme.
bool classic_drop_downs()
{
    const ArrowTheme& api = theme_api();
    if (!api.open) return true;
    typedef HRESULT (CALLBACK* VersionFn)(DLLVERSIONINFO*);
    HMODULE controls = GetModuleHandleW(L"comctl32.dll");
    VersionFn version = controls ? reinterpret_cast<VersionFn>(GetProcAddress(controls, "DllGetVersion")) : nullptr;
    DLLVERSIONINFO info = {};
    info.cbSize = sizeof(info);
    if (!version || FAILED(version(&info)) || info.dwMajorVersion < 6) return true;
    HIGHCONTRASTA contrast = {};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoA(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON)) return true;
    HANDLE theme = api.open(nullptr, L"COMBOBOX");
    if (!theme) return true;
    api.close(theme);
    return false;
}

// v1 TryMeasureComboBoxField: paint a blank drop-down list into a bitmap and take the dominant interior colour
// (away from the border, the arrow and any text); and the colour and width of its edge, read inwards from the middle of its left side.
bool measure_combo_field(bool enabled, COLORREF& color, COLORREF& edge_color, int& edge)
{
    const int w = 140, h = 22;
    HWND combo = CreateWindowExW(0, L"COMBOBOX", L"", WS_POPUP | CBS_DROPDOWNLIST, 0, 0, w, 200, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!combo) return false;
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
    turn_control(combo, enabled);
    RECT r;
    GetWindowRect(combo, &r);
    int cw = std::max<LONG>(w, r.right - r.left), ch = std::max<LONG>(h, r.bottom - r.top);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = cw;
    info.bmiHeader.biHeight = -ch;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        RECT all = { 0, 0, cw, ch };
        FillRect(dc, &all, GetSysColorBrush(COLOR_BTNFACE));
        SendMessageW(combo, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
        GdiFlush();
        const uint32_t* px = static_cast<const uint32_t*>(bits);
        std::vector<std::pair<uint32_t, int>> counts;
        int right = std::max(5, cw - 28), bottom = std::max(5, ch - 4);
        for (int y = 4; y < bottom; ++y)
            for (int x = 4; x < right; ++x) {
                uint32_t v = px[y * cw + x] & 0x00FFFFFFu;
                bool found = false;
                for (size_t i = 0; i < counts.size(); ++i)
                    if (counts[i].first == v) { ++counts[i].second; found = true; break; }
                if (!found && counts.size() < 64) counts.push_back(std::make_pair(v, 1));
            }
        int best = 0;
        for (size_t i = 0; i < counts.size(); ++i)
            if (counts[i].second > best) { best = counts[i].second; color = RGB((counts[i].first >> 16) & 0xFF, (counts[i].first >> 8) & 0xFF, counts[i].first & 0xFF); }
        ok = best > 0;
        auto rgb = [](uint32_t v) { return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF); };
        const uint32_t* row = px + (ch / 2) * cw;
        const COLORREF outer = rgb(row[0]);
        int wide = 0;
        while (wide < 5 && rgb(row[wide]) == outer) ++wide;
        if (ok && outer != color && outer != sys(COLOR_BTNFACE) && wide < 5) { edge_color = outer; edge = wide; }   // else: no edge found
        SelectObject(dc, old);
        DeleteObject(bitmap);
    }
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    DestroyWindow(combo);
    return ok;
}

// The edge colour of a drop-down list under the mouse (it can be measured only from the theme's own picture: CP_READONLY, Windows Vista
// and later; on Windows XP the edge does not change under the mouse).
COLORREF hot_edge_color(COLORREF rest)
{
    const ArrowTheme& api = theme_api();
    HANDLE theme = api.open && api.defined ? api.open(nullptr, L"COMBOBOX") : nullptr;
    if (!theme) return rest;
    COLORREF color = rest;
    if (api.defined(theme, 5 /* CP_READONLY */, 0)) {
        HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, 60, 24);
        if (dc && bitmap) {
            HGDIOBJ old = SelectObject(dc, bitmap);
            RECT all = { 0, 0, 60, 24 };
            FillRect(dc, &all, GetSysColorBrush(COLOR_BTNFACE));
            if (SUCCEEDED(api.draw(theme, dc, 5, 2 /* CBRO_HOT */, &all, nullptr))) {
                const COLORREF c = GetPixel(dc, 0, 12);
                if (c != CLR_INVALID && c != sys(COLOR_BTNFACE)) color = c;
            }
            SelectObject(dc, old);
        }
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        ReleaseDC(nullptr, screen);
    }
    api.close(theme);
    return color;
}

void ensure_field_palette()
{
    if (g_field_palette.initialized) return;
    // In the classic look a hidden drop-down paints only its edge and arrow, so there is nothing to measure.
    g_field_palette.classic = classic_drop_downs();
    for (int e = 0; e < 2 && !g_field_palette.classic; ++e) {
        COLORREF c = sys(e ? COLOR_WINDOW : COLOR_BTNFACE);
        COLORREF line = sys(COLOR_BTNSHADOW);   // (when no edge can be measured)
        int edge = 1;
        if (!measure_combo_field(e == 1, c, line, edge)) c = sys(e ? COLOR_WINDOW : COLOR_BTNFACE);
        g_field_palette.color[e] = c;
        g_field_palette.edge_color[e] = line;
        g_field_palette.edge = edge;
        if (g_field_palette.brush[e]) DeleteObject(g_field_palette.brush[e]);
        g_field_palette.brush[e] = CreateSolidBrush(c);
    }
    if (!g_field_palette.classic) g_field_palette.edge_color[2] = hot_edge_color(g_field_palette.edge_color[1]);
    g_field_palette.initialized = true;
}

bool classic_fields()
{
    ensure_field_palette();
    return g_field_palette.classic;
}

// ------------------------------------------------------------------ drop-down arrow beside a box (DD-563)
// While a number box that has a list of common values is in typing mode, a combo-box style arrow button overlays the parent just
// right of the box (the box's height); clicking it opens the list. It never takes the keyboard focus (the box keeps it and the caret).

const wchar_t kArrowClass[] = L"MidiBnFieldArrow";

struct ArrowData {
    std::function<void()> open;
    bool hot = false, down = false;
};

void paint_arrow(HWND window, ArrowData* a, HDC dc)
{
    RECT rc;
    GetClientRect(window, &rc);
    {   // the theme's button is partly transparent: an opaque face first, as the box's
        HBRUSH face = CreateSolidBrush(scrub_field_back_color(IsWindowEnabled(window) != FALSE));
        FillRect(dc, &rc, face);
        DeleteObject(face);
    }
    const ArrowTheme& api = theme_api();
    HANDLE theme = api.open && !classic_fields() ? api.open(window, L"COMBOBOX") : nullptr;   // the same look as the box beside it
    if (theme) {
        const int state = !IsWindowEnabled(window) ? 4 : a->down ? 3 : a->hot ? 2 : 1;   // CBXS_NORMAL/HOT/PRESSED/DISABLED
        // (project decision): on Windows 8 and later the right-hand drop-down part has no edge at rest (a real
        // combo box gets its edge from CP_BORDER around the whole box), so the combo box's own edge is drawn round the arrow first
        // (CBB_NORMAL/HOT/FOCUSED/DISABLED = 1-4; pressed shows the hot edge) and the button sits inside it, as in a combo box.
        api.draw(theme, dc, 4 /* CP_BORDER */, state == 4 ? 4 : state == 1 ? 1 : 2, &rc, nullptr);
        RECT inner = rc;
        InflateRect(&inner, -1, -1);
        // when the button is lower than the theme's own picture of it, the theme keeps the arrow a fixed distance from the top
        // (Windows 10: rows 9-12, picture 23 high), so a low button (the player's 50 % scale: 9 pixels) got no arrow at all. Such a button is
        // drawn at the picture's own height, centred on the box, and only the part inside the box is shown.
        RECT part = inner;
        SIZE own = { 0, 0 };
        const LONG high = inner.bottom - inner.top;
        if (api.size && SUCCEEDED(api.size(theme, dc, 6, state, nullptr, 1 /* TS_TRUE */, &own)) && high < own.cy * 3 / 5 + 1) {
            part.top = inner.top - (own.cy - high) / 2;
            part.bottom = part.top + own.cy;
        }
        api.draw(theme, dc, 6 /* CP_DROPDOWNBUTTONRIGHT */, state, &part, &inner);
        api.close(theme);
    }
    else DrawFrameControl(dc, &rc, DFC_SCROLL, DFCS_SCROLLCOMBOBOX | (a->down ? DFCS_PUSHED : 0));
}

LRESULT CALLBACK arrow_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    ArrowData* a = reinterpret_cast<ArrowData*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        if (a) paint_arrow(window, a, dc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:   // (picture taking and the self-test)
        if (a) paint_arrow(window, a, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    case WM_LBUTTONDOWN:
        if (a) { a->down = true; SetCapture(window); InvalidateRect(window, nullptr, FALSE); }
        return 0;
    case WM_MOUSEMOVE:
        if (a && !a->hot) {
            a->hot = true;
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, window, 0 };
            TrackMouseEvent(&t);
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (a) { a->hot = false; InvalidateRect(window, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONUP:
        if (a && a->down) {
            a->down = false;
            ReleaseCapture();
            RECT rc;
            GetClientRect(window, &rc);
            POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            InvalidateRect(window, nullptr, FALSE);
            if (PtInRect(&rc, p) && a->open) { std::function<void()> open = a->open; open(); }   // may hide this window
        }
        return 0;
    case WM_CAPTURECHANGED:   // the press was taken away (Alt+Tab): the button is up again
        if (a && a->down) { a->down = false; InvalidateRect(window, nullptr, FALSE); }
        return 0;
    case WM_NCDESTROY:
        delete a;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void arrow_place(HWND field, HWND arrow)
{
    HWND parent = GetParent(field);
    if (!parent) return;
    RECT r;
    GetWindowRect(field, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
    int w = GetSystemMetrics(SM_CXVSCROLL);
    if (w < 14) w = 14;
    // A neighbour under the arrow (a label) would paint over it when it repaints: let those neighbours clip against their siblings.
    const RECT mine = { r.right, r.top, r.right + w, r.bottom };
    for (HWND s = GetWindow(parent, GW_CHILD); s; s = GetWindow(s, GW_HWNDNEXT)) {
        if (s == arrow || s == field) continue;
        RECT sr, hit;
        GetWindowRect(s, &sr);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&sr), 2);
        const LONG style = GetWindowLongW(s, GWL_STYLE);
        if (IntersectRect(&hit, &sr, &mine) && !(style & WS_CLIPSIBLINGS)) SetWindowLongW(s, GWL_STYLE, style | WS_CLIPSIBLINGS);
    }
    SetWindowPos(arrow, HWND_TOP, r.right, r.top, w, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(arrow, nullptr, FALSE);
}

// Shows the arrow right of `field` (made on first use); `open` runs when it is clicked.
void arrow_show(HWND field, HWND& arrow, const std::function<void()>& open)
{
    HWND parent = GetParent(field);
    if (!parent) return;
    if (!arrow || !IsWindow(arrow)) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSW wc = {};
            wc.lpfnWndProc = arrow_proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kArrowClass;
            RegisterClassW(&wc);
            registered = true;
        }
        arrow = CreateWindowExW(0, kArrowClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!arrow) return;
        ArrowData* a = new ArrowData();
        a->open = open;
        SetWindowLongPtrW(arrow, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(a));
    }
    arrow_place(field, arrow);
}

void arrow_hide(HWND arrow)
{
    if (arrow && IsWindow(arrow)) ShowWindow(arrow, SW_HIDE);
}

void arrow_destroy(HWND& arrow)
{
    if (arrow && IsWindow(arrow)) DestroyWindow(arrow);
    arrow = nullptr;
}

bool arrow_visible(HWND arrow) { return arrow && IsWindow(arrow) && IsWindowVisible(arrow); }

// ------------------------------------------------------------------ scrub field

struct FieldData {
    UiContext* ctx = nullptr;
    const format::NumberCulture* culture = nullptr;
    int decimals = 0;   // 3 = the value (microseconds) is shown and typed as milliseconds with three decimals
    HWND window = nullptr;
    int lift = 0;       // 1 = the box stands 1 pixel higher than its row asks and the number 1 lower in it (scrub_field_lift)
    bool hot = false;   // the mouse is over the box (its edge takes a drop-down list's colour for that)
    std::function<int64_t(int64_t, int64_t)> mapper;
    bool use_mapper = false;

    int64_t value = 0, minimum = 0, maximum = 0, increment = 1;
    int coarse_units = 1, coarse_pixels = 1, fine_units = 1, fine_pixels = 1;

    bool typing = false, armed = false, scrubbing = false, cursor_hidden = false, ignore_warp = false;
    POINT start_screen = {}, anchor_screen = {};
    touch::ScrubPointer touch_scrub;   // a finger scrub (it cannot be set back): the movement since the previous report
    int64_t typing_start_value = 0;
    int pixel_remainder = 0;
    bool remainder_fine = false;
    int64_t scrub_start = 0, scrub_pixels = 0;
    bool scrub_init = false;
    std::wstring last_error;
    std::function<CommonList()> common;   // the list of common values (empty = none)
    HWND arrow = nullptr;                 // the drop-down arrow beside the box while typing (made on first use)
    std::function<void()> drag_end;       // told when a drag ends (scrub_field_set_drag_end)
    std::function<std::wstring(int64_t)> to_text;   // own text for the value (plain digits, milliseconds); empty = grouped number
    std::function<bool(const std::wstring&, int64_t&)> from_text;   // and its parse
};

const int kDragThreshold = 3;
const UINT_PTR kFieldSubclass = 0x5C2B;

int64_t clamp64(FieldData* d, int64_t v) { return v < d->minimum ? d->minimum : v > d->maximum ? d->maximum : v; }

std::wstring display_text(FieldData* d)
{
    if (d->to_text) return d->to_text(d->value);
    if (d->decimals == 3) return W(app::common_value_us_as_ms3_text(d->value));
    return W(format::format_n0(d->value, d->culture ? *d->culture : format::NumberCulture()));
}

void set_text(FieldData* d, const std::wstring& text)
{
    int length = GetWindowTextLengthW(d->window);
    std::wstring current(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(d->window, &current[0], length + 1);
    current.resize(static_cast<size_t>(length));
    if (current != text) SetWindowTextW(d->window, text.c_str());
}

// The edge of a box, as wide as a drop-down list's: sunken and 2 pixels in the classic look, a thin line with a visual style
// when at least one free pixel stays between it and the number; else 1 pixel (small Application scales); 0 when the box has
// no free row at all.
int wanted_edge(FieldData* d, int width, int height)
{
    const int full = classic_fields() ? 2 : g_field_palette.edge;
    const int pad = (height - d->ctx->font_height()) / 2;
    const int room = width - std::max(d->ctx->text_width(L"999"), d->ctx->text_width(display_text(d)));   // (as scrub_field_preferred_width)
    return pad >= full && room >= 2 * full + 2 ? full : pad >= 1 ? 1 : 0;
}

// At the smallest scales one row is free above the text line, and digits fill the line from its first row (the pixel font): the edge
// would touch them. The box then stands one pixel higher with the number where it was: a free row above, and the line's last row, empty
// under digits, on the bottom edge. 0 whenever the font leaves a free row itself.
int wanted_lift(FieldData* d, int height)
{
    if ((height - d->ctx->font_height()) / 2 != 1) return 0;
    HDC dc = GetDC(d->window);
    HGDIOBJ old = SelectObject(dc, d->ctx->ui_font());
    TEXTMETRICW metrics = {};
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, old);
    ReleaseDC(d->window, dc);
    return metrics.tmInternalLeading == 0 ? 1 : 0;
}

// The edge the box has now (its client area was made narrower by it, WM_NCCALCSIZE).
int present_edge(HWND window, const RECT& box)
{
    POINT origin = { 0, 0 };
    ClientToScreen(window, &origin);
    return std::max<int>(0, origin.x - box.left);
}

// An edit control that gets a font while it is wide enough takes inner margins from it (3 + 3 pixels at the 100 % scale). Beside the edge
// the number would no longer fit between them and would be cut off at the right, so the box has none; the edge keeps the distance.
void drop_margins(FieldData* d)
{
    if (SendMessageW(d->window, EM_GETMARGINS, 0, 0) == 0) return;
    SendMessageW(d->window, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
}

// Takes the frame's new widths into use, `dy` pixels lower.
void reframe(HWND window, int dy)
{
    RECT box;
    GetWindowRect(window, &box);
    MapWindowPoints(nullptr, GetParent(window), reinterpret_cast<POINT*>(&box), 2);
    SetWindowPos(window, nullptr, box.left, box.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(window, nullptr, TRUE);
}

// Gives the box the edge that fits its text now; the number stays where it is, because it is centred.
void refresh_edge(FieldData* d)
{
    RECT box;
    GetWindowRect(d->window, &box);
    if (present_edge(d->window, box) != wanted_edge(d, box.right - box.left, box.bottom - box.top))
        reframe(d->window, 0);
}

// The strips above and below the text line in the box colour, and the edge: sunken in the classic look, else a drop-down list's line.
void paint_field_frame(FieldData* d, HDC dc)
{
    RECT box;
    GetWindowRect(d->window, &box);
    const int w = box.right - box.left, h = box.bottom - box.top;
    const int pad = (h - d->ctx->font_height()) / 2;
    if (pad <= 0) return;
    const int e = present_edge(d->window, box), lift = pad == 1 ? d->lift : 0;
    HBRUSH brush = scrub_field_back_brush(IsWindowEnabled(d->window) != FALSE);
    RECT top = { e, e, w - e, pad + lift }, bottom = { e, h - pad, w - e, h - e };
    FillRect(dc, &top, brush);
    if (lift == 0) FillRect(dc, &bottom, brush);
    if (e > 0 && !classic_fields()) {
        const COLORREF color = g_field_palette.edge_color[!IsWindowEnabled(d->window) ? 0 : d->hot ? 2 : 1], fill = GetPixel(dc, e, e);
        HBRUSH line = CreateSolidBrush(color);
        const RECT sides[4] = { { 0, 0, w, e }, { 0, e, e, h }, { w - e, e, w, h }, { e, h - e, w - e, h } };
        for (int i = 0; i < (lift == 0 ? 4 : 3); ++i) FillRect(dc, &sides[i], line);
        DeleteObject(line);
        for (int x = e; lift != 0 && x < w - e; ++x)   // (the bottom edge behind the comma, as below)
            if (GetPixel(dc, x, h - 1) == fill) SetPixel(dc, x, h - 1, color);
    }
    else if (e > 0) {
        RECT edge = { 0, 0, w, h };
        DrawEdge(dc, &edge, e >= 2 ? EDGE_SUNKEN : BDR_SUNKENOUTER, lift == 0 ? BF_RECT : BF_LEFT | BF_TOP | BF_RIGHT);
        if (lift != 0) {   // the bottom edge goes behind what reaches down to it (the comma of "2,000"); the free top row has the fill
            const COLORREF fill = GetPixel(dc, e, e), light = sys(COLOR_BTNHIGHLIGHT);
            for (int x = 0; x < w; ++x)
                if (x < e || x >= w - e || GetPixel(dc, x, h - 1) == fill) SetPixel(dc, x, h - 1, light);
        }
    }
}

// The mouse came over the box or left it: the edge changes its colour, as a drop-down list's does. Not in the classic look.
void set_hot(FieldData* d, bool hot)
{
    if (d->hot == hot || (hot && (classic_fields() || !IsWindowEnabled(d->window)))) return;
    d->hot = hot;
    if (hot) {
        TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, d->window, 0 };
        TrackMouseEvent(&t);
    }
    if (d->lift != 0) { InvalidateRect(d->window, nullptr, TRUE); return; }   // the text line reaches into the bottom edge: drawn again too
    if (HDC dc = GetWindowDC(d->window)) {
        paint_field_frame(d, dc);
        ReleaseDC(d->window, dc);
    }
}

void show_flat_text(FieldData* d)
{
    if (d->typing) return;
    set_text(d, display_text(d));
    refresh_edge(d);
}

std::wstring editable_text(FieldData* d, int64_t value)
{
    if (d->to_text) return d->to_text(value);
    if (d->decimals == 3) return W(app::common_value_us_as_ms3_text(value));
    return std::to_wstring(value);
}

bool parse_editable(FieldData* d, const std::wstring& raw, int64_t& value)
{
    if (d->from_text) return d->from_text(raw, value);
    if (d->decimals == 3) {
        std::string narrow;
        for (wchar_t ch : raw) narrow.push_back(ch < 128 ? static_cast<char>(ch) : '?');
        return app::common_value_ms_text_to_us(narrow, value);
    }
    std::wstring text;
    // trim
    size_t b = 0, e = raw.size();
    while (b < e && iswspace(raw[b])) ++b;
    while (e > b && iswspace(raw[e - 1])) --e;
    std::wstring group = d->culture ? W(d->culture->group_separator) : L",";
    for (size_t i = b; i < e;) {
        if (!group.empty() && raw.compare(i, group.size(), group) == 0) { i += group.size(); continue; }
        text.push_back(raw[i++]);
    }
    if (text.empty()) return false;
    size_t i = 0;
    bool negative = false;
    if (text[0] == L'-' || text[0] == L'+') { negative = text[0] == L'-'; i = 1; }
    if (i >= text.size()) return false;
    int64_t result = 0;
    for (; i < text.size(); ++i) {
        if (text[i] < L'0' || text[i] > L'9') return false;
        result = result * 10 + (text[i] - L'0');
        if (result > 4000000000LL) return false;
    }
    value = negative ? -result : result;
    return true;
}

void notify_value(FieldData* d, int64_t value)
{
    SendMessageW(GetParent(d->window), WM_MIDIBN_FIELD, GetDlgCtrlID(d->window), reinterpret_cast<LPARAM>(&value));
}

void request_value(FieldData* d, int64_t value)
{
    value = clamp64(d, value);
    if (value == d->value) return;
    d->value = value;
    if (!d->typing) show_flat_text(d);
    notify_value(d, value);
}

void end_gesture(FieldData* d)
{
    d->armed = false;
    bool wasScrubbing = d->scrubbing;
    d->scrubbing = false;
    d->ignore_warp = false;
    d->pixel_remainder = 0;
    d->scrub_init = false;
    if (wasScrubbing && GetCapture() == d->window) ReleaseCapture();
    if (d->cursor_hidden) {
        ShowCursor(TRUE);
        d->cursor_hidden = false;
    }
    if (!d->typing) show_flat_text(d);
    if (wasScrubbing && d->drag_end) d->drag_end();   // last, with the field's state settled
}

void apply_scrub_delta(FieldData* d, int pixels, bool fine)
{
    if (d->use_mapper && d->mapper) {
        if (!d->scrub_init || d->remainder_fine != fine) {
            d->scrub_start = d->value;
            d->scrub_pixels = 0;
            d->scrub_init = true;
            d->remainder_fine = fine;
        }
        d->scrub_pixels = std::max<int64_t>(-1000000, std::min<int64_t>(1000000, d->scrub_pixels + pixels));
        int64_t mapped = fine ? clamp64(d, d->scrub_start + d->scrub_pixels / std::max(1, d->fine_pixels))
                              : d->mapper(d->scrub_start, d->scrub_pixels);
        request_value(d, mapped);
        return;
    }
    if (d->remainder_fine != fine) { d->pixel_remainder = 0; d->remainder_fine = fine; }
    int divisor = std::max(1, fine ? d->fine_pixels : d->coarse_pixels);
    int units = fine ? d->fine_units : d->coarse_units;
    int accumulated = d->pixel_remainder + pixels;
    int steps = accumulated / divisor;
    d->pixel_remainder = accumulated - steps * divisor;
    if (steps == 0) return;
    request_value(d, d->value + static_cast<int64_t>(steps) * units);
}

void open_field_common(FieldData* d);

void enter_typing(FieldData* d)
{
    end_gesture(d);
    // The focus first: when the box's window is not the active one yet, this activates it, and a window that then gives the focus back to
    // this box makes it lose and get it once more, which would end the typing just begun and leave the arrow standing.
    SetFocus(d->window);
    d->typing = true;
    d->typing_start_value = d->value;
    SendMessageW(d->window, EM_SETREADONLY, FALSE, 0);
    set_text(d, editable_text(d, d->value));
    ShowCaret(d->window);
    SendMessageW(d->window, EM_SETSEL, 0, -1);
    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
    if (d->common && IsWindowEnabled(d->window) && !d->common().entries.empty()) arrow_show(d->window, d->arrow, [d] { open_field_common(d); });
}

void exit_typing(FieldData* d)
{
    d->typing = false;
    arrow_hide(d->arrow);
    SendMessageW(d->window, EM_SETREADONLY, TRUE, 0);
    HideCaret(d->window);
    SendMessageW(d->window, EM_SETSEL, 0, 0);
    show_flat_text(d);
    if (!d->last_error.empty()) show_transient_tip(d->window, d->last_error, 2500);
}

bool commit_typed(FieldData* d, bool explicitCommit)
{
    if (!d->typing) return true;
    int length = GetWindowTextLengthW(d->window);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(d->window, &text[0], length + 1);
    text.resize(static_cast<size_t>(length));
    int64_t parsed = 0;
    d->last_error.clear();
    if (!parse_editable(d, text, parsed) || parsed < d->minimum || parsed > d->maximum) {
        d->last_error = L"Enter a value from " + editable_text(d, d->minimum) + L" through " + editable_text(d, d->maximum) + L".";
        exit_typing(d);
        return false;
    }
    if (explicitCommit || parsed != d->typing_start_value) request_value(d, parsed);
    exit_typing(d);
    return true;
}

void abandon_typing(FieldData* d)
{
    if (d->typing) {
        d->last_error.clear();
        exit_typing(d);
    }
    end_gesture(d);
}

void adjust_typed(FieldData* d, int direction)
{
    if (!d->typing) return;
    int length = GetWindowTextLengthW(d->window);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(d->window, &text[0], length + 1);
    text.resize(static_cast<size_t>(length));
    int64_t parsed = d->value;
    if (!parse_editable(d, text, parsed)) parsed = d->value;
    parsed = clamp64(d, parsed + direction);
    set_text(d, editable_text(d, parsed));
    SendMessageW(d->window, EM_SETSEL, 0, -1);
    d->last_error.clear();
}

// the list of common values under the field. A pick is applied as typing the value and pressing Enter is
// (request_value -> the owner's message); "Custom..." starts typing.
void open_field_common(FieldData* d)
{
    if (!d->common || !IsWindowEnabled(d->window)) return;
    const CommonList list = d->common();
    if (list.entries.empty()) return;
    abandon_typing(d);   // what was typed so far (nothing, after a double-click) is left behind
    const HWND window = d->window;
    const int chosen = common_menu_choose(window, list);
    if (chosen == -2 || !IsWindow(window)) return;   // the window can be closed while its menu is open
    if (chosen == -1) { enter_typing(d); return; }
    request_value(d, list.entries[static_cast<size_t>(chosen)].value);
}

LRESULT CALLBACK field_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR ref)
{
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    if (touch::is_pointer_message(message) && !d->typing && touch::forward_pointer_as_mouse(window, message, wParam)) return 0;   // see touch_input.h
    if (touch::ignore_stray_mouse(window, message)) return 0;   // the real mouse while a finger is down
    switch (message) {
    case WM_GETDLGCODE:
        if (d->typing) return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
        // Return starts typing (WM_KEYDOWN below), so the dialog loop must hand that key to the field
        // instead of treating it as "press the default button"; other keys (Tab) stay with the dialog manager.
        if (lParam && reinterpret_cast<const MSG*>(lParam)->message == WM_KEYDOWN && reinterpret_cast<const MSG*>(lParam)->wParam == VK_RETURN)
            return DLGC_WANTARROWS | DLGC_WANTMESSAGE;
        return DLGC_WANTARROWS;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && IsWindowEnabled(window)) {
            SetCursor(LoadCursorW(nullptr, d->typing ? IDC_IBEAM : IDC_SIZEWE));
            return TRUE;
        }
        break;
    case WM_CONTEXTMENU:
        return 0;
    case WM_SETFOCUS: {
        LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        if (!d->typing) HideCaret(window);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return result;
    }
    case WM_KILLFOCUS:
        if (d->typing) commit_typed(d, false);
        if (d->scrubbing || d->armed) end_gesture(d);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        break;
    case WM_CAPTURECHANGED:
        if (d->scrubbing && reinterpret_cast<HWND>(lParam) != window) end_gesture(d);
        break;
    case WM_LBUTTONDBLCLK:
        // the first click of a double-click has started typing; the second opens the list of common values instead
        if (d->common && IsWindowEnabled(window) && !touch::message_from_touch_or_pen()) { open_field_common(d); return 0; }
        // fall through
    case WM_LBUTTONDOWN:
        if (d->typing) break;
        if (!IsWindowEnabled(window)) return 0;
        SetFocus(window);
        d->armed = true;
        if (touch::message_from_touch_or_pen()) {
            d->start_screen.x = GET_X_LPARAM(lParam);   // a finger: the position of the message itself
            d->start_screen.y = GET_Y_LPARAM(lParam);
            ClientToScreen(window, &d->start_screen);
        }
        else GetCursorPos(&d->start_screen);
        d->anchor_screen = d->start_screen;
        d->last_error.clear();
        return 0;
    case WM_NCHITTEST: {   // the edge and the strips belong to the box for the mouse, as on a drop-down list
        const LRESULT hit = DefSubclassProc(window, message, wParam, lParam);
        return (hit == HTNOWHERE || hit == HTBORDER) && !classic_fields() ? HTCLIENT : hit;
    }
    case WM_MOUSELEAVE:
        set_hot(d, false);
        break;
    case WM_MOUSEMOVE: {
        if (!touch::message_from_touch_or_pen()) set_hot(d, true);
        if (d->typing) break;
        if (!d->armed) return 0;
        bool fromFinger = touch::message_from_touch_or_pen();
        if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0 && !(fromFinger && (wParam & MK_LBUTTON))) { end_gesture(d); return 0; }
        POINT screen;
        if (fromFinger) {
            screen.x = GET_X_LPARAM(lParam);   // a finger: the position of the message itself
            screen.y = GET_Y_LPARAM(lParam);
            ClientToScreen(window, &screen);
        }
        else GetCursorPos(&screen);
        int total = screen.x - d->start_screen.x;
        if (!d->scrubbing && std::abs(total) > kDragThreshold) {
            d->scrubbing = true;
            d->anchor_screen = screen;
            d->touch_scrub.start(screen);
            d->pixel_remainder = 0;
            d->remainder_fine = false;
            d->scrub_init = false;
            SetCapture(window);
            if (!d->cursor_hidden && !fromFinger) { ShowCursor(FALSE); d->cursor_hidden = true; }
        }
        if (!d->scrubbing) return 0;
        if (fromFinger) {
            // A finger cannot be set back to the anchor: apply only the movement since the previous report (the
            // distance a set-back mouse reports), so the same distance gives the same change.
            int step = d->touch_scrub.step(screen).x;
            if (step != 0) apply_scrub_delta(d, step, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        }
        if (d->ignore_warp && screen.x == d->anchor_screen.x && screen.y == d->anchor_screen.y) {
            d->ignore_warp = false;
            return 0;
        }
        int delta = screen.x - d->anchor_screen.x;
        if (delta == 0) return 0;
        apply_scrub_delta(d, delta, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        d->ignore_warp = true;
        SetCursorPos(d->anchor_screen.x, d->anchor_screen.y);
        return 0;
    }
    case WM_LBUTTONUP:
        if (d->typing) break;
        if (d->armed) {
            if (d->scrubbing) end_gesture(d);
            else {
                d->armed = false;
                enter_typing(d);
            }
        }
        return 0;
    case WM_SYSKEYDOWN:
        if (wParam == VK_DOWN && d->common) { open_field_common(d); return 0; }   // Alt+Down, as on every drop-down list
        break;
    case WM_KEYDOWN:
        if (wParam == VK_F4 && d->common) { open_field_common(d); return 0; }
        if (!d->typing) {
            if (wParam == VK_F2 || wParam == VK_RETURN) { enter_typing(d); return 0; }
            if (wParam == VK_UP || wParam == VK_DOWN) {
                request_value(d, clamp64(d, d->value + (wParam == VK_UP ? d->increment : -d->increment)));
                return 0;
            }
            break;
        }
        if (wParam == VK_RETURN) { commit_typed(d, true); return 0; }
        if (wParam == VK_ESCAPE) { abandon_typing(d); return 0; }
        if (wParam == VK_UP || wParam == VK_DOWN) { adjust_typed(d, wParam == VK_UP ? 1 : -1); return 0; }
        if (wParam == VK_TAB) {
            commit_typed(d, false);
            // WM_NEXTDLGCTL is answered only by dialog boxes, which none of our windows is: Tab left the focus in the box
            const HWND next = GetNextDlgTabItem(GetAncestor(window, GA_ROOT), window, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            if (next && next != window) SetFocus(next);
            return 0;
        }
        break;
    case WM_CHAR:
        if (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB) return 0;
        if (!d->typing) return 0;
        break;
    case WM_WINDOWPOSCHANGED:
        if (d->typing && arrow_visible(d->arrow)) arrow_place(window, d->arrow);
        break;
    case WM_SETFONT: {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        drop_margins(d);
        return result;
    }
    // (project decision: the tempo text is not vertically aligned with the labels beside it): an edit control draws its
    // one line at the top of its client area (EM_SETRECT does nothing for a single line), so the client area is made as high as the
    // text, centred in the box, and the strips above and below are painted in the box colour.
    case WM_NCCALCSIZE: {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        if (wParam) {
            RECT& client = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0];
            const int pad = ((client.bottom - client.top) - d->ctx->font_height()) / 2;
            const int edge = wanted_edge(d, client.right - client.left, client.bottom - client.top);
            client.left += edge;
            client.right -= edge;
            const int lift = pad == 1 ? d->lift : 0;
            if (pad > 0) { client.top += pad + lift; client.bottom -= pad - lift; }
        }
        return result;
    }
    case WM_PRINT: {   // (picture taking: the strips are drawn into the given device context)
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        if (lParam & PRF_NONCLIENT) paint_field_frame(d, reinterpret_cast<HDC>(wParam));
        return result;
    }
    case WM_NCPAINT:
    case WM_PAINT: {
        const LRESULT result = message == WM_PAINT ? DefSubclassProc(window, message, wParam, lParam) : 0;   // (the edit paints its client area itself)
        if (HDC dc = GetWindowDC(window)) {
            paint_field_frame(d, dc);
            // reached with Tab the box looked as before (no cursor until typing starts); hidden while the mouse is used, as on buttons
            if (!d->typing && GetFocus() == window && (SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0) {
                RECT f;
                GetWindowRect(window, &f);
                OffsetRect(&f, -f.left, -f.top);
                InflateRect(&f, -2, -2);
                DrawFocusRect(dc, &f);
            }
            ReleaseDC(window, dc);
        }
        return result;
    }
    case 0x031A /* WM_THEMECHANGED */: {   // the look changed while the program runs: measured again, and the edge changes
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        g_field_palette.initialized = false;
        RECT box;
        GetWindowRect(window, &box);
        const int before = d->lift;
        d->hot = false;
        drop_margins(d);
        d->lift = wanted_lift(d, box.bottom - box.top);
        reframe(window, before - d->lift);
        return result;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, field_proc, kFieldSubclass);
        arrow_destroy(d->arrow);
        if (d->cursor_hidden) ShowCursor(TRUE);   // closed in the middle of a drag
        delete d;
        break;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

} // namespace

COLORREF scrub_field_back_color(bool enabled)
{
    if (classic_fields()) return sys(enabled ? COLOR_WINDOW : COLOR_BTNFACE);
    return g_field_palette.color[enabled ? 1 : 0];
}

HBRUSH scrub_field_back_brush(bool enabled)
{
    if (classic_fields()) return GetSysColorBrush(enabled ? COLOR_WINDOW : COLOR_BTNFACE);
    return g_field_palette.brush[enabled ? 1 : 0];
}

bool number_boxes_classic() { return classic_fields(); }

int scrub_field_lift(HWND field, int height)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return 0;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    return d->lift = wanted_lift(d, height);
}

HWND create_scrub_field(HWND parent, int id, UiContext* ctx, const format::NumberCulture* culture,
    std::function<int64_t(int64_t, int64_t)> mapper)
{
    HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | ES_CENTER | ES_READONLY | ES_AUTOHSCROLL,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    FieldData* d = new FieldData();
    d->ctx = ctx;
    d->culture = culture;
    d->window = edit;
    d->mapper = std::move(mapper);
    d->use_mapper = static_cast<bool>(d->mapper);
    SetWindowSubclass(edit, field_proc, kFieldSubclass, reinterpret_cast<DWORD_PTR>(d));
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), FALSE);
    return edit;
}

void scrub_field_set_mapper(HWND field, std::function<int64_t(int64_t, int64_t)> mapper)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    d->mapper = std::move(mapper);
    d->use_mapper = static_cast<bool>(d->mapper);
    d->scrub_init = false;
}

bool scrub_field_scrubbing(HWND field)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return false;
    return reinterpret_cast<FieldData*>(ref)->scrubbing;
}

void scrub_field_set_drag_end(HWND field, std::function<void()> ended)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    reinterpret_cast<FieldData*>(ref)->drag_end = std::move(ended);
}

void scrub_field_test_drag(HWND field, const std::vector<int64_t>& values, const std::function<void()>& each)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    d->scrubbing = true;
    for (int64_t v : values) {
        request_value(d, v);
        if (each) each();
    }
    end_gesture(d);
}

bool scrub_field_test_pick(HWND field, int index)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return false;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    if (!d->common) return false;
    const CommonList list = d->common();
    if (index < 0 || static_cast<size_t>(index) >= list.entries.size()) return false;
    request_value(d, list.entries[static_cast<size_t>(index)].value);
    return true;
}

void scrub_field_apply(HWND field, const app::NumericFieldView& view)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    d->minimum = view.minimum;
    d->maximum = view.maximum;
    d->increment = view.increment;
    d->decimals = view.decimals;
    d->coarse_units = view.coarse_units;
    d->coarse_pixels = view.coarse_pixels;
    d->fine_units = view.fine_units;
    d->fine_pixels = view.fine_pixels;
    d->use_mapper = view.scrub != app::ScrubKind::None && static_cast<bool>(d->mapper);
    if (!d->typing) {
        if (d->value != view.value) d->scrub_init = d->scrub_init && d->scrubbing;
        d->value = clamp64(d, view.value);
        show_flat_text(d);
    }
    bool enabled = view.enabled;
    if ((IsWindowEnabled(field) != FALSE) != enabled) {
        if (!enabled && (d->typing || d->scrubbing || d->armed)) { abandon_typing(d); }
        turn_control(field, enabled);
    }
}

bool scrub_field_active(HWND field)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return false;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    return d->typing || d->scrubbing || d->armed;
}

void scrub_field_finish(HWND field, bool commit)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    if (d->typing && commit) commit_typed(d, false);
    else if (d->typing) abandon_typing(d);
    end_gesture(d);
}

int scrub_field_preferred_width(HWND field)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return 40;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    int minimum = d->ctx->text_width(L"999");
    std::wstring text = d->typing ? std::wstring() : display_text(d);
    int actual = d->ctx->text_width(text);
    return std::max(minimum, actual) + d->ctx->px(6);
}

// ------------------------------------------------------------------ list of common values

namespace {

const UINT_PTR kCommonSubclass = 0x5C2D;
const int kCommonCustomId = 1000;

struct CommonData {
    std::function<CommonList()> list;
    std::function<void(const app::CommonEntry&)> pick;
    CommonList shown;   // the list the menu was built from (what an index means)
    HWND arrow = nullptr;   // the drop-down arrow beside the focused box
};

LRESULT CALLBACK common_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR ref);

CommonData* common_data(HWND edit)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(edit, common_proc, kCommonSubclass, &ref)) return nullptr;
    return reinterpret_cast<CommonData*>(ref);
}

LRESULT CALLBACK common_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR ref)
{
    CommonData* d = reinterpret_cast<CommonData*>(ref);
    switch (message) {
    case WM_SETFOCUS:
        DefSubclassProc(window, message, wParam, lParam);
        if (IsWindowEnabled(window) && d->list && !d->list().entries.empty()) arrow_show(window, d->arrow, [window] { common_values_open(window); });
        return 0;
    case WM_KILLFOCUS:
        arrow_hide(d->arrow);
        break;
    case WM_WINDOWPOSCHANGED:
        if (arrow_visible(d->arrow)) arrow_place(window, d->arrow);
        break;
    case WM_LBUTTONDBLCLK:
        if (IsWindowEnabled(window)) { common_values_open(window); return 0; }
        break;
    case WM_KEYDOWN:
        if (wParam == VK_F4) { common_values_open(window); return 0; }
        break;
    case WM_SYSKEYDOWN:
        if (wParam == VK_DOWN) { common_values_open(window); return 0; }   // Alt+Down, as on every drop-down list
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, common_proc, kCommonSubclass);
        arrow_destroy(d->arrow);
        delete d;
        break;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

} // namespace

void attach_common_values(HWND edit, std::function<CommonList()> list, std::function<void(const app::CommonEntry&)> pick)
{
    CommonData* d = new CommonData();
    d->list = std::move(list);
    d->pick = std::move(pick);
    SetWindowSubclass(edit, common_proc, kCommonSubclass, reinterpret_cast<DWORD_PTR>(d));
}

std::vector<app::CommonEntry> common_values_entries(HWND edit)
{
    CommonData* d = common_data(edit);
    if (!d || !d->list) return std::vector<app::CommonEntry>();
    d->shown = d->list();   // an index passed to common_values_pick afterwards means an entry of this list
    return d->shown.entries;
}

bool common_values_pick(HWND edit, int index)
{
    CommonData* d = common_data(edit);
    if (!d || !d->pick) return false;
    if (index == -1) {   // "Custom...": type it
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return true;
    }
    if (index < 0 || index >= static_cast<int>(d->shown.entries.size())) return false;
    d->pick(d->shown.entries[static_cast<size_t>(index)]);
    SetFocus(edit);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    return true;
}

bool common_values_open(HWND edit)
{
    CommonData* d = common_data(edit);
    if (!d || !d->list || !IsWindowEnabled(edit)) return false;
    d->shown = d->list();
    if (d->shown.entries.empty()) return false;
    const int chosen = common_menu_choose(edit, d->shown);
    if (chosen == -2) return false;
    return common_values_pick(edit, chosen);
}

int common_menu_choose(HWND owner, const CommonList& list)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return -2;
    for (size_t i = 0; i < list.entries.size(); ++i) {
        std::wstring label = W(list.entries[i].label);
        UINT flags = MF_STRING | (static_cast<int>(i) == list.selected ? MF_CHECKED : 0);
        AppendMenuW(menu, flags, static_cast<UINT_PTR>(i + 1), label.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCommonCustomId, L"Custom...");
    RECT r = {};
    GetWindowRect(owner, &r);
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, r.left, r.bottom, 0, owner, nullptr);
    DestroyMenu(menu);
    if (chosen == 0) return -2;
    return chosen == kCommonCustomId ? -1 : chosen - 1;
}

CommonList common_list_for(const app::NumericFieldView& view)
{
    CommonList l;
    if (view.common_box < 0) return l;
    l.entries = app::common_values(static_cast<app::CommonBox>(view.common_box), view.minimum, view.maximum, view.common_default, view.value);
    l.selected = app::common_index_of(l.entries, view.value);
    return l;
}

void scrub_field_set_common(HWND field, std::function<CommonList()> list)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    reinterpret_cast<FieldData*>(ref)->common = std::move(list);
}

HWND scrub_field_arrow(HWND field)
{
    DWORD_PTR ref = 0;
    if (GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) {
        HWND a = reinterpret_cast<FieldData*>(ref)->arrow;
        return arrow_visible(a) ? a : nullptr;
    }
    if (GetWindowSubclass(field, common_proc, kCommonSubclass, &ref)) {
        HWND a = reinterpret_cast<CommonData*>(ref)->arrow;
        return arrow_visible(a) ? a : nullptr;
    }
    return nullptr;
}

void scrub_field_set_text(HWND field, std::function<std::wstring(int64_t)> to_text, std::function<bool(const std::wstring&, int64_t&)> from_text)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    d->to_text = std::move(to_text);
    d->from_text = std::move(from_text);
    if (!d->typing) show_flat_text(d);
}

int64_t scrub_field_value(HWND field)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return 0;
    return reinterpret_cast<FieldData*>(ref)->value;
}

void scrub_field_set_value(HWND field, int64_t value)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    d->value = clamp64(d, value);
    if (d->typing) { d->typing = false; SendMessageW(d->window, EM_SETREADONLY, TRUE, 0); HideCaret(d->window); arrow_hide(d->arrow); }
    set_text(d, display_text(d));
}

void scrub_field_set_range(HWND field, int64_t minimum, int64_t maximum)
{
    DWORD_PTR ref = 0;
    if (!GetWindowSubclass(field, field_proc, kFieldSubclass, &ref)) return;
    FieldData* d = reinterpret_cast<FieldData*>(ref);
    d->minimum = minimum;
    d->maximum = maximum;
    d->value = clamp64(d, d->value);
    if (!d->typing) set_text(d, display_text(d));
}

// ------------------------------------------------------------------ slider

namespace {

const UINT_PTR kSliderSubclass = 0x5C2C;

LRESULT CALLBACK slider_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR)
{
    // the click used to set the position and then pass the press on to the stock trackbar,
    // which only starts a drag when the press lands on its thumb. v1's click mapping (8 px edge) and the stock
    // thumb's own travel differ by a few pixels near the ends, so a press at 90 %+ often missed the thumb (the stock
    // control took it as a page step) and the marker would not follow. The press now always grabs: this code
    // positions the marker under the pointer, captures the mouse and follows it until release.
    auto set_from_x = [&](LPARAM point) {
        RECT client;
        GetClientRect(window, &client);
        int minimum = static_cast<int>(SendMessageW(window, TBM_GETRANGEMIN, 0, 0));
        int maximum = static_cast<int>(SendMessageW(window, TBM_GETRANGEMAX, 0, 0));
        int value = app::value_from_track_point(GET_X_LPARAM(point), client.right, minimum, maximum);
        if (value != static_cast<int>(SendMessageW(window, TBM_GETPOS, 0, 0))) {
            SendMessageW(window, TBM_SETPOS, TRUE, value);
            SendMessageW(GetParent(window), WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, value), reinterpret_cast<LPARAM>(window));
        }
    };
    if (message == WM_LBUTTONDOWN && IsWindowEnabled(window)) {
        SetFocus(window);
        SetCapture(window);
        SetPropW(window, L"MidiBnDragging", reinterpret_cast<HANDLE>(1));
        // always notify on the press, even when the value is unchanged (v1 did)
        RECT client;
        GetClientRect(window, &client);
        int minimum = static_cast<int>(SendMessageW(window, TBM_GETRANGEMIN, 0, 0));
        int maximum = static_cast<int>(SendMessageW(window, TBM_GETRANGEMAX, 0, 0));
        int value = app::value_from_track_point(GET_X_LPARAM(lParam), client.right, minimum, maximum);
        SendMessageW(window, TBM_SETPOS, TRUE, value);
        SendMessageW(GetParent(window), WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, value), reinterpret_cast<LPARAM>(window));
        return 0;
    }
    if (message == WM_MOUSEMOVE && GetPropW(window, L"MidiBnDragging")) {
        set_from_x(lParam);
        return 0;
    }
    if ((message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_CAPTURECHANGED) && GetPropW(window, L"MidiBnDragging")) {
        RemovePropW(window, L"MidiBnDragging");
        if (message == WM_LBUTTONUP) {
            set_from_x(lParam);
            if (GetCapture() == window) ReleaseCapture();
        }
        else if (message == WM_CANCELMODE && GetCapture() == window) ReleaseCapture();
        SendMessageW(GetParent(window), WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 0), reinterpret_cast<LPARAM>(window));
        return 0;
    }
    if (message == WM_NCDESTROY) RemovePropW(window, L"MidiBnDragging");
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, slider_proc, kSliderSubclass);
    return DefSubclassProc(window, message, wParam, lParam);
}

} // namespace

HWND create_slider(HWND parent, int id, UiContext* ctx)
{
    HWND slider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | TBS_HORZ | TBS_AUTOTICKS,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    (void)ctx;
    SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, app::kSliderScaleMaximum));
    SendMessageW(slider, TBM_SETTICFREQ, 1000, 0);
    SendMessageW(slider, TBM_SETLINESIZE, 0, 1);
    SendMessageW(slider, TBM_SETPAGESIZE, 0, 5);
    SetWindowSubclass(slider, slider_proc, kSliderSubclass, 0);
    return slider;
}

// ------------------------------------------------------------------ Rate model popup

struct RatePopupItem {
    RatePopupItem(bool isHeading, app::RateModelChoice c, std::wstring t) : spoken(), heading(isHeading), choice(c), text(std::move(t)) {}
    MSAAMENUINFO spoken;   // first, and with its mark: a screen reader finds the text of a line the program draws itself here
    bool heading;
    app::RateModelChoice choice;
    std::wstring text;
};

namespace {

const UINT_PTR kRateSubclass = 0x5C2D;

struct RatePopupData {
    UiContext* ctx = nullptr;
    bool forward = false;
    bool open = false;
};

const app::RateModelChoice kIndexChoices[app::kRateModelChoiceCount] = {
    app::RateModelChoice::None, app::RateModelChoice::ProcessingTime, app::RateModelChoice::MidiBitrate,
    app::RateModelChoice::EventsPerSecond, app::RateModelChoice::PerNoteIntervalGate, app::RateModelChoice::DelayedNoteOff,
    app::RateModelChoice::NoteAttackLimit, app::RateModelChoice::OutputRateLimit
};

std::vector<RatePopupItem> g_popup_items;

void show_rate_popup(HWND combo, RatePopupData* d)
{
    if (d->open) return;
    d->open = true;
    g_popup_items.clear();
    g_popup_items.push_back({ false, app::RateModelChoice::None, L"None" });
    g_popup_items.push_back({ true, app::RateModelChoice::None, W(app::rate_slowdown_heading(d->forward)) });
    g_popup_items.push_back({ false, app::RateModelChoice::ProcessingTime, L"Processing time per event" });
    g_popup_items.push_back({ false, app::RateModelChoice::MidiBitrate, L"MIDI serial bitrate" });
    g_popup_items.push_back({ false, app::RateModelChoice::EventsPerSecond, L"Events per second" });
    g_popup_items.push_back({ true, app::RateModelChoice::None, W(app::rate_gate_heading()) });
    g_popup_items.push_back({ false, app::RateModelChoice::PerNoteIntervalGate, L"Per-note interval gate" });
    g_popup_items.push_back({ false, app::RateModelChoice::DelayedNoteOff, L"Delayed NoteOff" });
    g_popup_items.push_back({ false, app::RateModelChoice::NoteAttackLimit, L"Note start rate gate" });
    g_popup_items.push_back({ false, app::RateModelChoice::OutputRateLimit, L"Output rate gate" });
    for (RatePopupItem& item : g_popup_items)
        item.spoken = { static_cast<DWORD>(MSAA_MENU_SIG), static_cast<DWORD>(item.text.size()), const_cast<LPWSTR>(item.text.c_str()) };
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < g_popup_items.size(); ++i) {
        UINT flags = MF_OWNERDRAW | (g_popup_items[i].heading ? MF_DISABLED : 0);
        AppendMenuW(menu, flags, 1000 + i, reinterpret_cast<LPCWSTR>(&g_popup_items[i]));
    }
    RECT rect;
    GetWindowRect(combo, &rect);
    HWND owner = GetAncestor(combo, GA_ROOT);
    SetFocus(combo);
    int command = TrackPopupMenuEx(menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, rect.left, rect.bottom,
        owner, nullptr);
    DestroyMenu(menu);
    if (!IsWindow(combo)) return;   // closed while the menu was open
    d->open = false;
    if (command >= 1000 && command < 1000 + static_cast<int>(g_popup_items.size())) {
        app::RateModelChoice choice = g_popup_items[static_cast<size_t>(command - 1000)].choice;
        int index = rate_choice_to_index(choice);
        if (SendMessageW(combo, CB_GETCURSEL, 0, 0) != index) {
            SendMessageW(combo, CB_SETCURSEL, index, 0);
            SendMessageW(GetParent(combo), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
        }
    }
}

LRESULT CALLBACK rate_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR ref)
{
    RatePopupData* d = reinterpret_cast<RatePopupData*>(ref);
    switch (message) {
    case CB_SHOWDROPDOWN:
        if (wParam) show_rate_popup(window, d);
        return 0;
    case WM_LBUTTONDOWN:
        if (!IsWindowEnabled(window)) break;
        show_rate_popup(window, d);
        return 0;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        return 0;
    case WM_SYSKEYDOWN:   // Alt+Down and Alt+Up arrive here; Windows' own list opened, without the headings
        if ((wParam == VK_DOWN || wParam == VK_UP) && (lParam & (1 << 29))) { show_rate_popup(window, d); return 0; }
        break;
    case WM_KEYDOWN:
        if (wParam == VK_F4 || (wParam == VK_DOWN && (GetKeyState(VK_MENU) & 0x8000)) ||
            (wParam == VK_UP && (GetKeyState(VK_MENU) & 0x8000))) {
            show_rate_popup(window, d);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, rate_proc, kRateSubclass);
        delete d;
        break;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

} // namespace

int rate_choice_to_index(app::RateModelChoice choice)
{
    for (int i = 0; i < app::kRateModelChoiceCount; ++i)
        if (kIndexChoices[i] == choice) return i;
    return 0;
}

app::RateModelChoice rate_index_to_choice(int index)
{
    return index >= 0 && index < app::kRateModelChoiceCount ? kIndexChoices[index] : app::RateModelChoice::None;
}

void install_rate_popup(HWND combo, UiContext* ctx)
{
    RatePopupData* d = new RatePopupData();
    d->ctx = ctx;
    SetWindowSubclass(combo, rate_proc, kRateSubclass, reinterpret_cast<DWORD_PTR>(d));
}

void rate_popup_set_forward_only(HWND combo, bool forward)
{
    DWORD_PTR ref = 0;
    if (GetWindowSubclass(combo, rate_proc, kRateSubclass, &ref)) reinterpret_cast<RatePopupData*>(ref)->forward = forward;
}

bool rate_popup_measure(MEASUREITEMSTRUCT* item, UiContext* ctx)
{
    if (item->CtlType != ODT_MENU) return false;
    const RatePopupItem* data = reinterpret_cast<const RatePopupItem*>(item->itemData);
    if (!data) return false;
    HFONT font = data->heading ? ctx->ui_bold_font() : ctx->ui_font();
    int textWidth = ctx->text_width(font, data->text);
    item->itemWidth = textWidth + ctx->px_min1(data->heading ? 12 : 24) + ctx->px_min1(4);
    int height = std::max(ctx->px_min1(20), ctx->font_height() + ctx->px_min1(8));
    item->itemHeight = height + (data->heading ? ctx->px_min1(5) : 0);
    return true;
}

bool rate_popup_draw(DRAWITEMSTRUCT* item, UiContext* ctx)
{
    if (item->CtlType != ODT_MENU) return false;
    const RatePopupItem* data = reinterpret_cast<const RatePopupItem*>(item->itemData);
    if (!data) return false;
    HDC dc = item->hDC;
    RECT rect = item->rcItem;
    bool selected = (item->itemState & ODS_SELECTED) != 0 && !data->heading;
    HBRUSH back = CreateSolidBrush(selected ? sys(COLOR_HIGHLIGHT) : data->heading ? sys(COLOR_3DHIGHLIGHT) : sys(COLOR_MENU));
    FillRect(dc, &rect, back);
    DeleteObject(back);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, selected ? sys(COLOR_HIGHLIGHTTEXT) : sys(COLOR_MENUTEXT));
    HGDIOBJ old = SelectObject(dc, data->heading ? ctx->ui_bold_font() : ctx->ui_font());
    RECT text = rect;
    text.left += ctx->px_min1(data->heading ? 9 : 20);
    if (data->heading) text.top += ctx->px_min1(5);
    midibn::ui::draw_text(dc, data->text.c_str(), static_cast<int>(data->text.size()), &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    if (data->heading) {
        HPEN pen = CreatePen(PS_SOLID, 1, sys(COLOR_3DSHADOW));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        MoveToEx(dc, rect.left, rect.bottom - 1, nullptr);
        LineTo(dc, rect.right, rect.bottom - 1);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }
    return true;
}

} // namespace ui
} // namespace midibn
