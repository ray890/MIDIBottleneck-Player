// self-test helpers: open a drop-down list, move the pointer over a line of it (the message the real pointer sends), close it
// with Escape (nothing is chosen). The list is moved off the screen at once; the real pointer and keyboard are not touched.
#pragma once
#include <windows.h>

#include <string>

#include "choice_box.h"

namespace midibn {
namespace ui {

// the open list's window without GetComboBoxInfo, which Windows 95 does not have: this program's visible "ComboLBox"
// window with as many lines as the box (one list is open at a time).
inline HWND test_combo_list_by_class(HWND combo)
{
    HWND h = nullptr;
    for (int k = 0; k < 1000 && (h = FindWindowExW(nullptr, h, L"ComboLBox", nullptr)) != nullptr; ++k) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId() && IsWindowVisible(h) && SendMessageW(h, LB_GETCOUNT, 0, 0) == SendMessageW(combo, CB_GETCOUNT, 0, 0)) return h;
    }
    return nullptr;
}

// Returns the highlighted line after the move (-1: the list did not open; -2: its window was not found; -3: the two ways to find it
// disagree, so the way Windows 95 depends on is tested on every Windows).
inline int test_combo_open_and_hover(HWND combo, int line)
{
    SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
    if (!SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return -1;
    const HWND list = test_combo_list_by_class(combo);
    if (!list) return -2;
    COMBOBOXINFO ci = {};
    ci.cbSize = sizeof ci;
    if (GetComboBoxInfo(combo, &ci) && ci.hwndList != list) return -3;
    SetWindowPos(list, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT r = {};
    SendMessageW(list, LB_GETITEMRECT, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(&r));
    SendMessageW(list, WM_MOUSEMOVE, 0, MAKELPARAM(r.left + 4, (r.top + r.bottom) / 2));
    return static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
}

// Windows 95 and 98 also send CBN_SELCHANGE after the cancelled list closed; elsewhere it is sent here, so that every Windows
// tests that the program does not take it for a choice.
inline void test_combo_cancel(HWND combo)
{
    const bool old = combo_old_windows();
    combo_old_windows() = true;
    SendMessageW(combo, WM_KEYDOWN, VK_ESCAPE, 0);
    if (!old) SendMessageW(GetParent(combo), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
    combo_old_windows() = old;
}

// for a failure's text: whether the list is open, and its line
inline std::string test_combo_state(HWND combo)
{
    return std::string(SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) ? "open" : "closed") + ", line " +
           std::to_string(static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)));
}

} // namespace ui
} // namespace midibn
