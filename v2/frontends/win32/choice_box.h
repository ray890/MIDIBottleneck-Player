#pragma once
// (project decision "Default marking", 11-20): ""(default)" shows only in the open choice lists (menus, drop-down lists, choice
// dialogs), not in the closed box on Windows and Linux". One shared way for every Windows drop-down list whose lines can carry the mark
// (the player's synth pages and the synth app; header-only so the synth app can use it too). The combo stays a plain, themed
// CBS_DROPDOWNLIST (no owner-draw), so the closed box keeps its normal look:
//   - call choice_box_install(combo) right after creating it; it subclasses the combo so that CB_ADDSTRING / CB_INSERTSTRING keep the plain
//     label in the item and remember the full line (with the mark), and CB_DELETESTRING / CB_RESETCONTENT forget it;
//   - call choice_box_notify(combo, code) from the parent for every WM_COMMAND of that combo: on CBN_DROPDOWN the marked lines get their full
//     text (delete + insert at the same index, item data and selection kept, dropped list widened to fit); on CBN_CLOSEUP the plain labels
//     return. Index, item data and keyboard selection are untouched.

#include <windows.h>

#include <string>
#include <vector>

#include "midibn/app/ui_words.h"

namespace midibn {
namespace ui {

inline std::wstring without_default_mark(const std::wstring& shown)
{
    const char* m = app::ui_word(app::UiWord::DefaultMark);
    const std::wstring mark(m, m + std::char_traits<char>::length(m));   // the mark is plain ASCII
    const size_t at = mark.empty() ? std::wstring::npos : shown.find(mark);
    if (at == std::wstring::npos) return shown;
    return shown.substr(0, at) + shown.substr(at + mark.size());
}

namespace choice_detail {

struct State {
    WNDPROC old = nullptr;
    std::vector<std::wstring> full;   // per item: the full line when it carries the mark, else empty
};

inline const wchar_t* prop_name() { return L"MidibnChoiceBox"; }

// (look check: the Windows 98 program's closed boxes showed "(default)"): in the Windows 98 build every window is an ANSI
// window (its layer, w98_wapi_ui.cpp, sends CB_ADDSTRING as SendMessageA with the text converted, and CallWindowProcW is
// CallWindowProcA), so this subclass receives and must pass item text as ANSI there. Elsewhere the text is wide, as before.
#ifdef MIDIBN_WIN98_BUILD
inline std::wstring item_text_in(LPARAM l)
{
    const char* a = reinterpret_cast<const char*>(l);
    const int n = MultiByteToWideChar(CP_ACP, 0, a, -1, nullptr, 0);
    std::wstring t(n > 0 ? static_cast<size_t>(n) : 1u, L'\0');
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, a, -1, &t[0], n);
    t.resize(n > 0 ? static_cast<size_t>(n - 1) : 0u);
    return t;
}
inline LRESULT call_with_text(WNDPROC old, HWND h, UINT m, WPARAM w, const std::wstring& t)
{
    const int n = WideCharToMultiByte(CP_ACP, 0, t.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string a(n > 0 ? static_cast<size_t>(n) : 1u, '\0');
    if (n > 0) WideCharToMultiByte(CP_ACP, 0, t.c_str(), -1, &a[0], n, nullptr, nullptr);
    return CallWindowProcW(old, h, m, w, reinterpret_cast<LPARAM>(a.c_str()));
}
#else
inline std::wstring item_text_in(LPARAM l) { return reinterpret_cast<const wchar_t*>(l); }
inline LRESULT call_with_text(WNDPROC old, HWND h, UINT m, WPARAM w, const std::wstring& t)
{
    return CallWindowProcW(old, h, m, w, reinterpret_cast<LPARAM>(t.c_str()));
}
#endif

inline LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    State* s = static_cast<State*>(GetPropW(h, prop_name()));
    if (!s) return DefWindowProcW(h, m, w, l);
    const WNDPROC old = s->old;
    switch (m) {
    case CB_ADDSTRING:
    case CB_INSERTSTRING: {
        if (!l) break;
        const std::wstring full = item_text_in(l);
        const std::wstring plain = without_default_mark(full);
        const LRESULT r = call_with_text(old, h, m, w, plain);
        if (r >= 0) {
            const size_t at = static_cast<size_t>(r);
            if (s->full.size() < at) s->full.resize(at);
            s->full.insert(s->full.begin() + static_cast<std::ptrdiff_t>(at), plain == full ? std::wstring() : full);
        }
        return r;
    }
    case CB_DELETESTRING: {
        const LRESULT r = CallWindowProcW(old, h, m, w, l);
        if (r >= 0 && static_cast<size_t>(w) < s->full.size()) s->full.erase(s->full.begin() + static_cast<std::ptrdiff_t>(w));
        return r;
    }
    case CB_RESETCONTENT: s->full.clear(); break;
    case WM_NCDESTROY: {
        RemovePropW(h, prop_name());
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
        delete s;
        return CallWindowProcW(old, h, m, w, l);
    }
    default: break;
    }
    return CallWindowProcW(old, h, m, w, l);
}

// Puts each marked item's text to its full line (open = true) or its plain label (open = false), keeping data and selection.
inline void set_texts(HWND h, State* s, bool open)
{
    const WNDPROC old = s->old;
    const LRESULT sel = CallWindowProcW(old, h, CB_GETCURSEL, 0, 0);
    int widest = 0;
    HDC dc = open ? GetDC(h) : nullptr;
    HGDIOBJ oldf = dc ? SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0))) : nullptr;
    for (size_t i = 0; i < s->full.size(); ++i) {
        if (s->full[i].empty()) continue;
        const std::wstring text = open ? s->full[i] : without_default_mark(s->full[i]);
        if (open && dc) {
            SIZE sz = {};
            GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
            if (sz.cx > widest) widest = sz.cx;
        }
        const LRESULT data = CallWindowProcW(old, h, CB_GETITEMDATA, static_cast<WPARAM>(i), 0);
        CallWindowProcW(old, h, CB_DELETESTRING, static_cast<WPARAM>(i), 0);
        call_with_text(old, h, CB_INSERTSTRING, static_cast<WPARAM>(i), text);
        CallWindowProcW(old, h, CB_SETITEMDATA, static_cast<WPARAM>(i), static_cast<LPARAM>(data));
    }
    CallWindowProcW(old, h, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
    if (dc) {
        SelectObject(dc, oldf);
        ReleaseDC(h, dc);
        RECT r = {};
        GetWindowRect(h, &r);
        const int need = widest + GetSystemMetrics(SM_CXVSCROLL) + 2 * GetSystemMetrics(SM_CXEDGE) + 8;
        if (need > r.right - r.left) SendMessageW(h, CB_SETDROPPEDWIDTH, static_cast<WPARAM>(need), 0);
    }
    InvalidateRect(h, nullptr, TRUE);
}

} // namespace choice_detail

inline void choice_box_install(HWND combo)
{
    if (!combo || GetPropW(combo, choice_detail::prop_name())) return;
    choice_detail::State* s = new choice_detail::State;
    s->old = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(combo, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&choice_detail::proc)));
    SetPropW(combo, choice_detail::prop_name(), s);
}

// Call from the parent's WM_COMMAND for this combo (any code; others are ignored).
inline void choice_box_notify(HWND combo, int code)
{
    choice_detail::State* s = combo ? static_cast<choice_detail::State*>(GetPropW(combo, choice_detail::prop_name())) : nullptr;
    if (!s) return;
    if (code == CBN_DROPDOWN) choice_detail::set_texts(combo, s, true);
    else if (code == CBN_CLOSEUP) choice_detail::set_texts(combo, s, false);
}

// Windows 95 and 98 send CBN_SELCHANGE also when a list is closed WITHOUT a choice (Escape, a click elsewhere):
// CBN_SELENDCANCEL, CBN_SELENDOK, CBN_CLOSEUP, CBN_SELCHANGE, with the line the box showed before (measured on both, comboprobe_9x.c; Windows 10
// sends only CBN_SELENDCANCEL and CBN_CLOSEUP). Taken as a choice, that wrote the old line over a setting that had changed while the list was
// open. Every handler of a list asks here, for every code of that list: true = the user chose a line. A line picked with the arrow keys in
// the open list has already been taken, so the notification after its Escape counts (the box and the setting stay the same).
inline bool& combo_old_windows()   // (a self-test sets it to replay the old order of notifications)
{
#ifdef MIDIBN_WIN98_BUILD
    static bool old = (GetVersion() & 0x80000000u) != 0;   // Windows 95, 98 and ME; the same program on a newer Windows does not need this
#else
    static bool old = false;
#endif
    return old;
}

inline bool combo_is_choice(HWND combo, int code)
{
    const bool choice = code == CBN_SELCHANGE;
    if (!combo || !combo_old_windows()) return choice;
    const wchar_t* const name = L"MidibnComboCancel";
    enum : UINT_PTR { kCancelled = 1, kChanged = 2 };
    const UINT_PTR was = reinterpret_cast<UINT_PTR>(GetPropW(combo, name));
    UINT_PTR now = was;
    if (code == CBN_DROPDOWN) now = 0;
    else if (code == CBN_SELENDCANCEL) now = was | kCancelled;
    else if (choice && (was & kCancelled)) now = 0;
    else if (choice && SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) now = was | kChanged;
    if (now != was) {
        if (now) SetPropW(combo, name, reinterpret_cast<HANDLE>(now));
        else RemovePropW(combo, name);
    }
    return choice && !((was & kCancelled) && !(was & kChanged));
}

// (project decision of 12-22current" option get selected/highlighted if the
// cursor movement stops"): while a list is open, CB_GETCURSEL is the line under the pointer, so a refresh that compared it with the
// setting put the highlight back. Every refresh that shows a value in a list goes through here: an open list is left alone. False:
// nothing was done because the list is open (a caller that does not come round again shows the value when the list closes).
inline bool combo_show_selection(HWND combo, int index)
{
    if (SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return false;
    if (static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)) != index) SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
    return true;
}

} // namespace ui
} // namespace midibn
