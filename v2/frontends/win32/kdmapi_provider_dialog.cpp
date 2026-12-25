#include "kdmapi_provider_dialog.h"
#include "stay_in_back.h"   //

#include "win32_platform.h"
#include "ui_common.h"

#include <algorithm>

namespace midibn {
namespace win32ui {

namespace {

const wchar_t kClass[] = L"MidibnKdmapiProviderChoice";
enum { IdList = 10, IdUse = IDOK, IdCancel = IDCANCEL };

struct State {
    HWND list = nullptr;
    int result = -1;
    bool done = false;
    HFONT font = nullptr;
};

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    State* s = reinterpret_cast<State*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_COMMAND:
        if (!s) break;
        if (LOWORD(w) == IdUse || (LOWORD(w) == IdList && HIWORD(w) == LBN_DBLCLK)) {
            s->result = static_cast<int>(SendMessageW(s->list, LB_GETCURSEL, 0, 0));
            s->done = true;
            return 0;
        }
        if (LOWORD(w) == IdCancel) { s->result = -1; s->done = true; return 0; }
        break;
    case WM_CLOSE:
        if (s) { s->result = -1; s->done = true; }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

} // namespace

int show_kdmapi_provider_dialog(HWND owner, const std::vector<ProviderChoiceItem>& items, int preselect, int scalePercent)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof wc);
    if (!GetClassInfoW(inst, kClass, &wc)) {
        wc.lpfnWndProc = proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kClass;
        RegisterClassW(&wc);
    }
    State s;
    const int sc = scalePercent > 0 ? scalePercent : 100;
    auto px = [sc](int v) { return v * sc / 100; };
    NONCLIENTMETRICSW ncm;
    ZeroMemory(&ncm, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    ncm.lfMessageFont.lfHeight = ncm.lfMessageFont.lfHeight * sc / 100;
    s.font = CreateFontIndirectW(&ncm.lfMessageFont);

    const int width = px(620), height = px(250);
    RECT r = { 0, 0, width, height };
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    const POINT at = ui::centre_on_owner(owner, r.right - r.left, r.bottom - r.top);   // on the owner's (else the main window's) monitor
    const int x = at.x, y = at.y;
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, kClass, L"Choose the KDMAPI provider", style, x, y, r.right - r.left, r.bottom - r.top, owner,
                             nullptr, inst, nullptr);
    if (!h) { DeleteObject(s.font); return preselect; }
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&s));
    auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int cx, int cy, int cw, int ch, int id) {
        HWND c = CreateWindowExW(cls == std::wstring(L"LISTBOX") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | st, px(cx), px(cy), px(cw),
                                 px(ch), h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(s.font), TRUE);
        return c;
    };
    child(L"STATIC", L"More than one KDMAPI provider (a synthesizer that KDMAPI can play through) was found on this PC. Choose the one to use. "
                     L"The choice is remembered; you are asked again only when other providers are found.",
          SS_LEFT, 12, 10, 596, 48, 0);
    ShowWindow(child(L"STATIC", L"KDMAPI providers", SS_LEFT, 0, 0, 1, 1, 0), SW_HIDE);   // the list's name for screen readers (it was the whole text above)
    s.list = child(L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, 12, 62, 596, 136, IdList);
    int widest = 0;   // the sideways scroll bar shows only when a line does not fit
    HDC dc = GetDC(s.list);
    const HGDIOBJ oldFont = SelectObject(dc, s.font);
    for (size_t i = 0; i < items.size(); ++i) {
        const std::wstring line = win32::utf8_to_wide(items[i].description + "  -  " + items[i].path);
        SendMessageW(s.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
        SIZE size = { 0, 0 };
        GetTextExtentPoint32W(dc, line.c_str(), static_cast<int>(line.size()), &size);
        widest = std::max(widest, static_cast<int>(size.cx));
    }
    SelectObject(dc, oldFont);
    ReleaseDC(s.list, dc);
    SendMessageW(s.list, LB_SETHORIZONTALEXTENT, widest + px(8), 0);
    SendMessageW(s.list, LB_SETCURSEL, preselect >= 0 && preselect < static_cast<int>(items.size()) ? preselect : 0, 0);
    child(L"BUTTON", L"Use this one", BS_DEFPUSHBUTTON | WS_TABSTOP, 392, 208, 104, 28, IdUse);
    child(L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 504, 208, 104, 28, IdCancel);
    if (owner) EnableWindow(owner, FALSE);
    ::midibn::back::show(h, SW_SHOW);   // (stay_in_back.h)
    SetFocus(s.list);
    MSG msg;
    while (!s.done) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) { if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam)); break; }
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (owner) EnableWindow(owner, TRUE);
    DestroyWindow(h);
    DeleteObject(s.font);
    if (owner) ::midibn::back::bring_to_front(owner);
    return s.result;
}

} // namespace win32ui
} // namespace midibn
