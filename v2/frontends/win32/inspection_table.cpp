#include "inspection_table.h"

#include <algorithm>
#include <cmath>

namespace midibn {
namespace ui {

namespace {

struct TableState {
    UiContext* ctx = nullptr;
    app::InspectionTable table;
    std::string placeholder;
    HFONT bold = nullptr;
    bool bold_for_scale = false;
};

TableState* state_of(HWND window) { return reinterpret_cast<TableState*>(GetWindowLongPtrW(window, GWLP_USERDATA)); }

HFONT regular_font(HWND window, TableState* s)
{
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    return font ? font : s->ctx->ui_font();
}

void make_bold(HWND window, TableState* s)
{
    if (s->bold) DeleteObject(s->bold);
    LOGFONTW logfont = {};
    GetObjectW(regular_font(window, s), sizeof(logfont), &logfont);
    logfont.lfWeight = FW_BOLD;
    s->bold = CreateFontIndirectW(&logfont);
}

COLORREF blend(COLORREF a, COLORREF b, int percentB)
{
    int r = GetRValue(a) + (GetRValue(b) - GetRValue(a)) * percentB / 100;
    int g = GetGValue(a) + (GetGValue(b) - GetGValue(a)) * percentB / 100;
    int bl = GetBValue(a) + (GetBValue(b) - GetBValue(a)) * percentB / 100;
    return RGB(r, g, bl);
}

int text_width(HDC dc, HFONT font, const std::wstring& text)
{
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {};
    if (!text.empty()) midibn::ui::text_extent(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    return size.cx;
}

void fill(HDC dc, const RECT& r, COLORREF c)
{
    HBRUSH brush = CreateSolidBrush(c);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

void draw_text(HDC dc, HFONT font, const std::wstring& text, RECT r, COLORREF colour, UINT flags)
{
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, colour);
    midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &r, flags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
}

void paint(HWND window, TableState* s, HDC dc, int width, int height)
{
    bool enabled = IsWindowEnabled(window) != FALSE;
    COLORREF back = GetSysColor(COLOR_WINDOW);
    COLORREF text = enabled ? GetSysColor(COLOR_WINDOWTEXT) : s->ctx->disabled_text_color();
    COLORREF grid = blend(back, GetSysColor(COLOR_BTNSHADOW), 55);
    COLORREF shade = blend(back, GetSysColor(COLOR_BTNFACE), 55);
    RECT all = { 0, 0, width, height };
    fill(dc, all, back);
    HFONT regular = regular_font(window, s);
    if (!s->bold) make_bold(window, s);
    int pad = s->ctx->px(6);

    if (s->table.empty()) {
        RECT r = { pad, s->ctx->px(3), width - pad, height - s->ctx->px(3) };
        HGDIOBJ old = SelectObject(dc, regular);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, text);
        std::wstring placeholder = W(s->placeholder);
        midibn::ui::draw_text(dc, placeholder.c_str(), static_cast<int>(placeholder.size()), &r, DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
    } else {
        const std::vector<app::InspectionCell>& cells = s->table.cells;
        int rows = inspection_table_rows(cells.size());
        // Row height from the font; the box is sized for five rows (four cell rows and one note).
        TEXTMETRICW tm = {};
        HGDIOBJ old = SelectObject(dc, regular);
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        int rowH = tm.tmHeight + s->ctx->px(5);
        // Label columns: as wide as their longest label needs, but never so wide that a value column gets under 40 %.
        int label1 = 0, label2 = 0;
        for (size_t i = 0; i < cells.size(); ++i) {
            int w = text_width(dc, regular, W(cells[i].label)) + 2 * pad;
            if (i % 2 == 0) label1 = std::max(label1, w); else label2 = std::max(label2, w);
        }
        int inner = width - 1;
        int labelMax = inner * 30 / 100;
        label1 = std::min(label1, labelMax);
        label2 = std::min(label2, labelMax);
        int value1 = (inner - label1 - label2) / 2;
        int x0 = 0, x1 = label1, x2 = label1 + value1, x3 = label1 + value1 + label2;
        int xs[5] = { x0, x1, x2, x3, inner };
        for (int row = 0; row < rows; ++row) {
            RECT band = { 0, row * rowH, inner, std::min(height, (row + 1) * rowH) };
            if (row % 2 == 1) fill(dc, band, shade);
            for (int col = 0; col < 2; ++col) {
                size_t index = static_cast<size_t>(row) * 2 + static_cast<size_t>(col);
                if (index >= cells.size()) break;
                RECT labelRect = { xs[col * 2] + pad, band.top, xs[col * 2 + 1] - pad / 2, band.bottom };
                RECT valueRect = { xs[col * 2 + 1] + pad, band.top, xs[col * 2 + 2] - pad / 2, band.bottom };
                draw_text(dc, regular, W(cells[index].label), labelRect, text, DT_LEFT);
                draw_text(dc, s->bold, W(cells[index].value), valueRect, text, DT_LEFT);
            }
        }
        int notesTop = rows * rowH;
        for (size_t i = 0; i < s->table.notes.size(); ++i) {
            RECT band = { 0, notesTop + static_cast<int>(i) * rowH, inner, std::min(height, notesTop + static_cast<int>(i + 1) * rowH) };
            if ((rows + static_cast<int>(i)) % 2 == 1) fill(dc, band, shade);
            RECT r = { pad, band.top, inner - pad, band.bottom };
            draw_text(dc, regular, W(s->table.notes[i]), r, text, DT_LEFT);
        }
        // Grid: horizontal lines between the rows (and under the notes), vertical lines between the four columns.
        int total = rows + static_cast<int>(s->table.notes.size());
        HPEN pen = CreatePen(PS_SOLID, 1, grid);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        for (int row = 1; row <= total && row * rowH < height; ++row) {
            MoveToEx(dc, 0, row * rowH - 1, nullptr);
            LineTo(dc, inner, row * rowH - 1);
        }
        int gridBottom = std::min(height, total * rowH);
        for (int c = 1; c < 4; ++c) {
            MoveToEx(dc, xs[c], 0, nullptr);
            LineTo(dc, xs[c], std::min(gridBottom, rows * rowH));
        }
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }
    // The outer border.
    HPEN border = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_BTNSHADOW));
    HGDIOBJ oldPen = SelectObject(dc, border);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, 0, 0, width, height);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(border);
}

void paint_buffered(HWND window, TableState* s, HDC target)
{
    RECT client;
    GetClientRect(window, &client);
    int w = client.right, h = client.bottom;
    if (w <= 0 || h <= 0) return;
    HDC memory = CreateCompatibleDC(target);
    HBITMAP bitmap = memory ? CreateCompatibleBitmap(target, w, h) : nullptr;
    if (!bitmap) {   // no memory for the picture (Windows 9x): drawn straight onto the window
        if (memory) DeleteDC(memory);
        const int saved = SaveDC(target);
        paint(window, s, target, w, h);
        if (saved) RestoreDC(target, saved);
        return;
    }
    HGDIOBJ old = SelectObject(memory, bitmap);
    paint(window, s, memory, w, h);
    BitBlt(target, 0, 0, w, h, memory, 0, 0, SRCCOPY);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

LRESULT CALLBACK table_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    TableState* s = state_of(window);
    switch (message) {
    case WM_NCCREATE:
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        return TRUE;
    case WM_NCDESTROY:
        if (s) {
            if (s->bold) DeleteObject(s->bold);
            delete s;
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        if (s) paint_buffered(window, s, dc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (s) paint_buffered(window, s, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_SETFONT:
        if (s && s->bold) { DeleteObject(s->bold); s->bold = nullptr; }
        break;   // DefWindowProc keeps the font handle for WM_GETFONT
    case WM_ENABLE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_SIZE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_STATIC;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

void register_inspection_table_class(HINSTANCE instance)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = table_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kInspectionTableClass;
    RegisterClassExW(&wc);
}

HWND create_inspection_table(HWND parent, int id, UiContext* ctx)
{
    TableState* s = new TableState();
    s->ctx = ctx;
    HWND window = CreateWindowExW(0, kInspectionTableClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), s);
    if (!window) delete s;
    return window;
}

void inspection_table_set(HWND window, const app::InspectionTable& table, const std::string& placeholder, const std::string& text)
{
    TableState* s = state_of(window);
    if (!s) return;
    s->table = table;
    s->placeholder = placeholder;
    SetWindowTextW(window, W(text).c_str());
    InvalidateRect(window, nullptr, FALSE);
}

void inspection_table_scale_changed(HWND window)
{
    TableState* s = state_of(window);
    if (!s) return;
    if (s->bold) { DeleteObject(s->bold); s->bold = nullptr; }
    InvalidateRect(window, nullptr, FALSE);
}

} // namespace ui
} // namespace midibn
