#pragma once
// a drop-down list of file paths that opens as wide as its longest path, within the screen. In the box's own width a long
// path was cut off before the file's name, the part that tells the lines apart. Call wide_list_open(combo) at its CBN_DROPDOWN.
// Windows opens a list at its box's left edge even when it is wider than what is left of the screen there: it is then moved to the left.

#include <windows.h>

#include <string>

namespace midibn {
namespace ui {
namespace wide_list {

inline RECT work_area(HWND h)
{
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    return mi.rcWork;
}
inline const wchar_t* prop_name() { return L"MidibnWideList"; }

// The list's own window: every new place it is given is kept on the screen its box is on (the property holds the box).
inline LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const HWND combo = static_cast<HWND>(GetPropW(h, prop_name()));
    const WNDPROC old = reinterpret_cast<WNDPROC>(GetPropW(h, L"MidibnWideListOld"));
    if (!old) return DefWindowProcW(h, m, w, l);
    if (m == WM_WINDOWPOSCHANGING) {
        WINDOWPOS& p = *reinterpret_cast<WINDOWPOS*>(l);
        RECT now = {};
        GetWindowRect(h, &now);
        const RECT area = work_area(combo);
        const int x = (p.flags & SWP_NOMOVE) ? now.left : p.x, cx = (p.flags & SWP_NOSIZE) ? now.right - now.left : p.cx;
        int to = x;
        if (to + cx > area.right) to = area.right - cx;
        if (to < area.left) to = area.left;
        if (to != x) {
            if (p.flags & SWP_NOMOVE) p.y = now.top;
            p.x = to;
            p.flags &= ~static_cast<UINT>(SWP_NOMOVE);
        }
    } else if (m == WM_NCDESTROY) {
        RemovePropW(h, prop_name());
        RemovePropW(h, L"MidibnWideListOld");
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
    }
    return CallWindowProcW(old, h, m, w, l);
}

} // namespace wide_list

inline void wide_list_open(HWND combo)
{
    HDC dc = GetDC(combo);
    if (!dc) return;
    const HGDIOBJ font = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(combo, WM_GETFONT, 0, 0)));
    int widest = 0;
    const int lines = static_cast<int>(SendMessageW(combo, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < lines; ++i) {
        const LRESULT n = SendMessageW(combo, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0);
        if (n <= 0) continue;
        std::wstring t(static_cast<size_t>(n) + 1, L'\0');
        if (SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&t[0])) <= 0) continue;
        SIZE z = {};
        GetTextExtentPoint32W(dc, t.c_str(), static_cast<int>(n), &z);
        if (z.cx > widest) widest = z.cx;
    }
    SelectObject(dc, font);
    ReleaseDC(combo, dc);
    const RECT area = wide_list::work_area(combo);
    RECT box = {};
    GetWindowRect(combo, &box);
    int width = widest + GetSystemMetrics(SM_CXVSCROLL) + 2 * GetSystemMetrics(SM_CXEDGE) + 8;
    if (width > area.right - area.left) width = area.right - area.left;
    if (width < box.right - box.left) width = box.right - box.left;
    SendMessageW(combo, CB_SETDROPPEDWIDTH, static_cast<WPARAM>(width), 0);
    COMBOBOXINFO ci = { sizeof(ci) };
    typedef BOOL(WINAPI * InfoFn)(HWND, COMBOBOXINFO*);   // looked up, not linked: Windows 95 has not got it, and there the list only stays where it opens
    const InfoFn info = reinterpret_cast<InfoFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetComboBoxInfo")));
    if (!info || !info(combo, &ci) || !ci.hwndList || GetPropW(ci.hwndList, wide_list::prop_name())) return;
    const LONG_PTR old = GetWindowLongPtrW(ci.hwndList, GWLP_WNDPROC);
    if (!old || !SetPropW(ci.hwndList, L"MidibnWideListOld", reinterpret_cast<HANDLE>(old))) return;
    if (!SetPropW(ci.hwndList, wide_list::prop_name(), combo)) { RemovePropW(ci.hwndList, L"MidibnWideListOld"); return; }
    SetWindowLongPtrW(ci.hwndList, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&wide_list::proc));
}

} // namespace ui
} // namespace midibn
