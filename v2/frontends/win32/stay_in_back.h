// stay_in_back.h (12-10, 12-10): a test run of the player never takes the keyboard from the person at the PC.
//
// Source: project decision of 12-10 The self-test was already started without activation, but Windows lets
// a newly started program come to the front the first time it activates one of its windows, and the self-test opens windows and dialogs
// that are shown activated and call SetForegroundWindow (measured 12-10: the Sonivox synth window was the system's foreground window
// 270 ms after the start, and the player kept the foreground for 1.2 s).
//
// While this is on (--selftest, the screen-copy modes, or the test option --stay-in-back) and another program has the foreground, the
// program never ASKS Windows for an activation, so the other program keeps the foreground and its keyboard focus the whole time:
//   - our own code shows its top-level windows through show() (SW_SHOWNA / SW_SHOWNOACTIVATE instead of SW_SHOW / SW_SHOWNORMAL /
//     SW_RESTORE), creates them without WS_VISIBLE (visible_style()) and resizes them with SWP_NOACTIVATE (swp());
//   - SetFocus to a control whose window is not this thread's active window is refused (HCBT_SETFOCUS);
//   - bring_to_front() does nothing (use it wherever the program would call SetForegroundWindow);
//   - any activation that still gets asked for is refused (HCBT_ACTIVATE), as before.
// NOT covered: windows that Windows shows for us. A message box (MessageBoxW) still empties the foreground for as long as it is open
// (measured 12-10 by an earlier change: its activation is asked inside Windows right after the refused SetFocus, and the foreground was
// already empty when HCBT_ACTIVATE was called). The common file dialogs were not measured. show_message() only logs in
// --auto-close-ms runs, and neither the self-test nor the screen-copy modes open a message box; a run that would open one belongs
// on the hidden desktop.
// A window procedure in front of every top-level window that added SWP_NOACTIVATE in WM_WINDOWPOSCHANGING was tried and removed: a
// dialog watched that way still emptied the foreground (12-10: ShowWindow(SW_SHOW), 174 of 503 samples, the
// message box above, which was watched).
// Windows are still created, shown and painted, and still get the messages tests send.
//
// Why asking must be prevented and refusing is not enough (measured 12-10 with the first version, which only refused
// HCBT_ACTIVATE): a just-started program may take the foreground, and Windows moves the foreground to the asking thread BEFORE it
// calls HCBT_ACTIVATE. The refusal then left the system with no foreground window at all until the program ended (the About dialog of
// --window-shot about: its SetFocus to the Close button emptied the foreground, 178 of 510 samples at 10 ms, about 2.9 s; the person's
// typing goes nowhere meanwhile). ShowWindow(SW_SHOW), SetWindowPos without SWP_NOACTIVATE and SetForegroundWindow take the same path.
//
// A mouse click by the person on one of the windows still activates it, and once the program is in front everything behaves as usual.
// Off by default: an ordinary start is not changed in any way (no hook; show(), visible_style() and swp() pass everything through unchanged). Header-only so every target that builds
// these files has it.
#pragma once

#include <windows.h>

namespace midibn {
namespace back {

struct State { bool on; HHOOK hook; };
inline State& state() { static State s = { false, nullptr }; return s; }

inline bool foreground_is_ours()
{
    HWND front = GetForegroundWindow();
    DWORD pid = 0;
    if (front) GetWindowThreadProcessId(front, &pid);
    return front != nullptr && pid == GetCurrentProcessId();
}

// True while the program must not activate or raise anything by itself.
inline bool stay_in_back() { return state().on && !foreground_is_ours(); }

inline LRESULT CALLBACK hook_proc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_SETFOCUS) {
        // SetFocus activates the control's top-level window first, and that activation can move the foreground before HCBT_ACTIVATE is
        // asked. The focus could not be given anyway (the activation was refused), so the result for the program is the same.
        const HWND to = reinterpret_cast<HWND>(wParam);
        const HWND top = to ? GetAncestor(to, GA_ROOT) : nullptr;
        if (top && top != GetActiveWindow() && stay_in_back()) return 1;
    }
    else if (code == HCBT_ACTIVATE) {
        const CBTACTIVATESTRUCT* how = reinterpret_cast<const CBTACTIVATESTRUCT*>(lParam);
        if (!(how && how->fMouse) && stay_in_back()) return 1;   // refused: the window stays inactive
    }
    return CallNextHookEx(state().hook, code, wParam, lParam);
}

// False on a hidden desktop (the test tools' run-hidden.ps1): nothing there can take the keyboard from the person, so nothing is refused
// and every check runs in full. True when it cannot be told.
inline bool on_input_desktop()
{
#ifdef MIDIBN_WIN98_BUILD
    // Windows 9x has no OpenInputDesktop / GetUserObjectInformationW and no hidden desktop: always the input desktop.
    return true;
#else
    wchar_t inputName[128] = L"", ownName[128] = L"";
    DWORD needed = 0;
    // the person's desktop is always named "Default". Windows does not open the input desktop while a lock screen or an
    // administrator prompt has the input; a hidden desktop was then taken for the person's, and no control on it got the keyboard.
    if (GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, ownName, sizeof(ownName), &needed) && ownName[0] != 0
        && lstrcmpiW(ownName, L"Default") != 0) return false;
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return true;
    const bool gotInput = GetUserObjectInformationW(input, UOI_NAME, inputName, sizeof(inputName), &needed) != FALSE;
    const bool gotOwn = GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, ownName, sizeof(ownName), &needed) != FALSE;
    CloseDesktop(input);
    return !(gotInput && gotOwn) || lstrcmpiW(inputName, ownName) == 0;
#endif
}

// Call on the thread that owns the windows, before it creates them.
inline void set_stay_in_back(bool on)
{
    State& s = state();
    s.on = on && on_input_desktop();
    on = s.on;
    if (on && !s.hook) s.hook = SetWindowsHookExW(WH_CBT, hook_proc, nullptr, GetCurrentThreadId());
    if (!on && s.hook) { UnhookWindowsHookEx(s.hook); s.hook = nullptr; }
}

// SetForegroundWindow, except while the program must stay in the back.
inline BOOL bring_to_front(HWND window) { return stay_in_back() ? FALSE : SetForegroundWindow(window); }

// ShowWindow for a top-level window, except that while the program must stay in the back a show that would ask for activation becomes
// its no-activate twin. Hiding, minimizing and maximizing are passed on unchanged (maximizing has no such twin).
inline BOOL show(HWND window, int command)
{
    if (stay_in_back()) {
        if (command == SW_SHOW) command = SW_SHOWNA;
        else if (command == SW_SHOWNORMAL || command == SW_RESTORE) command = SW_SHOWNOACTIVATE;
    }
    return ShowWindow(window, command);
}

// WS_VISIBLE for a top-level window's creation (a window created visible is activated), except while the program must stay in the
// back: then the caller shows the new window with SW_SHOWNA right after creating it.
inline DWORD visible_style() { return stay_in_back() ? 0 : WS_VISIBLE; }

// SetWindowPos flags for a top-level window: SWP_NOACTIVATE is added while the program must stay in the back.
inline UINT swp(UINT flags) { return stay_in_back() ? (flags | SWP_NOACTIVATE) : flags; }

} // namespace back
} // namespace midibn
