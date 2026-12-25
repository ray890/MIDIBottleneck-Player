// (prototype): text labels that the window draws itself instead of one STATIC control each.
// A "window label" has a fake window handle (0x7D000000 + its number: no real window handle is that large) so the code that moves,
// greys, hides, recolours and re-words a label by its handle keeps working: the Win32 calls that can meet such a handle are
// redirected through the functions below (a macro list at the top of synth_form.cpp and sonivox_panel.cpp). Every other handle goes
// straight to Windows. The parent window paints the labels in its WM_PAINT (vl::paint).
#pragma once
#include <windows.h>
#include <ole2.h>
#include <oleacc.h>   // the interface declarations only; oleacc.dll is loaded at run time (acc::api)
// UI Automation (Narrator) declarations only; uiautomationcore.dll is loaded at run time (acc::uia), so Windows 95/98
// and an XP without UI Automation still run. A compiler without the header builds without this part (MSAA only, as before).
#if defined(__has_include)
#if __has_include(<uiautomation.h>)
#include <uiautomation.h>
#define MIDIBN_VL_UIA 1
#endif
#endif
#ifndef MIDIBN_VL_UIA
#define MIDIBN_VL_UIA 0
#endif

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "ui_common.h"

namespace midibn {
namespace win32 {
namespace vl {

struct Label {
    HWND parent = nullptr;
    RECT r = { 0, 0, 0, 0 };   // in the parent's client pixels
    std::wstring text;
    DWORD style = 0;           // the SS_ style it would have as a STATIC
    bool visible = true, enabled = true;
    HFONT font = nullptr;
    int real_before = 0;       // how many real children the parent had when this label was made (creation order for kids())
    // the real child this label follows in the parent's order (nullptr: it comes first). A count alone went wrong on the FM
    // window, which moves its tab control (and Restore, Close) to the end of the order after a tab's controls are made: a separate label keeps
    // its place, but every count then pointed one (or three) windows too late, so screen readers met each box before its label. The place is
    // kept up to date when a real window changes its place in the order or is destroyed (z_moving, DestroyWindow); real_before stays as the
    // fallback when the window it follows has gone some other way.
    HWND after = nullptr;
    HWND named = nullptr;      // the control that takes its accessible name from this label (acc::name_controls)
    // whether it can be painted by the wide stamp (stamp_wide), kept with the text, font, style and width it was measured for
    std::wstring fit_text;
    HFONT fit_font = nullptr;
    DWORD fit_style = 0;
    int fit_w = -1;
    bool fits = false;
};
namespace acc {
inline void label_text_changed(HWND label, const std::wstring& was);
inline void label_text_same(HWND label);   // its text was set to the words it already had
inline void visibility_changed(HWND control);
inline void label_shown(HWND label);   // a drawn label was shown or hidden
inline void label_gone(HWND view);     // a drawn label of `view` was destroyed
}

// the fake handles. A real window handle is a 32-bit value (sign-extended on 64-bit Windows), so on x64 a value above
// 4 GB can never be one. A 32-bit build (XP, 95/98) has no such room: there make() skips any value that is a live window at that moment.
#ifdef _WIN64
constexpr INT_PTR kBase = static_cast<INT_PTR>(0x7D00000000LL);
#else
constexpr INT_PTR kBase = 0x7D000000;
#endif
inline std::vector<Label>& all() { static std::vector<Label> v; return v; }
inline Label* get(HWND h)
{
    const INT_PTR v = reinterpret_cast<INT_PTR>(h);
    if (v < kBase || v >= kBase + static_cast<INT_PTR>(all().size())) return nullptr;
    Label* l = &all()[static_cast<size_t>(v - kBase)];
    return l->parent ? l : nullptr;   // a released label (its window closed) is no label any more
}
inline bool is(HWND h) { return get(h) != nullptr; }
// the plain text types only (frames and lines stay real controls)
inline bool text_style(DWORD style) { const DWORD t = style & SS_TYPEMASK; return t == SS_LEFT || t == SS_CENTER || t == SS_RIGHT || t == SS_LEFTNOWORDWRAP; }

inline int real_children(HWND parent)
{
    int n = 0;
    for (HWND c = ::GetWindow(parent, GW_CHILD); c; c = ::GetWindow(c, GW_HWNDNEXT)) n++;
    return n;
}

inline HWND make(HWND parent, const wchar_t* text, DWORD style, int x, int y, int w, int h, HFONT font)
{
    Label l;
    l.parent = parent;
    l.r = { x, y, x + w, y + h };
    l.text = text ? text : L"";
    l.style = style;
    l.font = font;
    l.real_before = real_children(parent);
    if (const HWND first = ::GetWindow(parent, GW_CHILD)) l.after = ::GetWindow(first, GW_HWNDLAST);   // (a new window goes last)
#ifndef _WIN64
    while (::IsWindow(reinterpret_cast<HWND>(kBase + static_cast<INT_PTR>(all().size())))) all().push_back(Label());   // (an unused slot)
#endif
    all().push_back(l);
    return reinterpret_cast<HWND>(kBase + static_cast<INT_PTR>(all().size()) - 1);
}

// a window whose labels another window paints: the FM window's tab-page labels belong to the form (their places, the
// colour question, screen readers and tooltips are the form's, as with separate labels), but the tab control lies over the form and
// paints over whatever the form paints, so the tab control paints them after its own painting. A label's repaint goes to that window.
// declared before release(), which uses it.)
inline std::map<HWND, HWND>& painters() { static std::map<HWND, HWND> m; return m; }

// the window that held labels is being destroyed: its labels go too, so a later window that is given the same handle
// value (95/98 reuse handles often) never inherits them. Their numbers are never given out again (a handle kept after the window closed
// stays dead, as a real window's would); each released entry keeps about 80 bytes.
inline void release(HWND parent)
{
    for (Label& l : all())
        if (l.parent == parent) { l.parent = nullptr; l.visible = false; std::wstring().swap(l.text); }
    painters().erase(parent);   //
}

// Every child of `parent` in creation order (real windows and labels), as GetWindow(GW_CHILD / GW_HWNDNEXT) gave them.
inline std::vector<HWND> kids(HWND parent)
{
    std::vector<HWND> real;
    for (HWND c = ::GetWindow(parent, GW_CHILD); c; c = ::GetWindow(c, GW_HWNDNEXT)) real.push_back(c);
    // each label goes right after the real child it follows (Label::after), labels with the same one in creation order.
    // slot k: after real[k - 1] (slot 0: before every real child).
    std::vector<std::vector<size_t>> slots(real.size() + 1);
    std::map<HWND, size_t> pos;   // (built only when a label's window is not where its count says: nothing moved is the usual case)
    for (size_t i = 0; i < all().size(); i++) {
        const Label& l = all()[i];
        if (l.parent != parent) continue;
        size_t slot = std::min(real.size(), static_cast<size_t>(l.real_before));   // (the fallback)
        if (!l.after) slot = 0;
        else if (slot > 0 && real[slot - 1] == l.after) {}   // (where the count says)
        else {
            if (pos.empty()) for (size_t k = 0; k < real.size(); k++) pos[real[k]] = k;
            const std::map<HWND, size_t>::const_iterator it = pos.find(l.after);
            if (it != pos.end()) slot = it->second + 1;
        }
        slots[slot].push_back(i);
    }
    std::vector<HWND> out;
    out.reserve(real.size() + all().size());
    for (size_t k = 0; k <= real.size(); k++) {
        if (k > 0) out.push_back(real[k - 1]);
        for (size_t i : slots[k]) out.push_back(reinterpret_cast<HWND>(kBase + static_cast<INT_PTR>(i)));
    }
    return out;
}

// a real window `h` is about to change its place in its parent's order (SetWindowPos without SWP_NOZORDER) or, with
// `going`, to be destroyed. The drawn labels keep the place a separate label would keep: those that followed `h` now follow the window
// before it; and `h`, put after window `after` (or first, HWND_TOP), lands before the labels that followed that window (or came first),
// as it would land before separate labels there. HWND_BOTTOM needs only the first part. (Children are never topmost: those two values
// change nothing here.)
inline void z_moving(HWND h, HWND after, bool going)
{
    if (all().empty() || after == h || (!going && (after == HWND_TOPMOST || after == HWND_NOTOPMOST))) return;
    const HWND parent = ::GetParent(h);
    if (!parent || (::GetWindowLongW(h, GWL_STYLE) & WS_CHILD) == 0) return;
    bool any = false;
    for (const Label& l : all()) if (l.parent == parent) { any = true; break; }
    if (!any) return;
    const HWND prev = ::GetWindow(h, GW_HWNDPREV);
    for (Label& l : all()) if (l.parent == parent && l.after == h) l.after = prev;
    if (going || after == HWND_BOTTOM) return;
    const HWND was = (after == HWND_TOP) ? nullptr : after;
    for (Label& l : all()) if (l.parent == parent && l.after == was) l.after = h;
}

inline void set_painter(HWND parent, HWND painter) { if (painter) painters()[parent] = painter; else painters().erase(parent); }
inline void invalidate_in(HWND parent, const RECT& r)
{
    RECT a = r;
    const std::map<HWND, HWND>::const_iterator it = painters().find(parent);
    if (it == painters().end()) { ::InvalidateRect(parent, &a, TRUE); return; }
    // the label's place on its window and on every child over it. Invalidating only the painter (the tab control, clipped
    // under its siblings) left a label inside a group box unrepainted when its text changed: the group box (above the tab control) is
    // where that label shows, painted from the form's background (themed: the group box asks its parent; classic: the form's erase).
    ::RedrawWindow(parent, &a, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}
inline void repaint(const Label& l)
{
    if (!l.parent) return;
    invalidate_in(l.parent, l.r);
}

// ---- the redirected calls (the real call for any other handle)
inline BOOL SetWindowTextW(HWND h, const wchar_t* t)
{
    if (Label* l = get(h)) {
        const std::wstring nt = t ? t : L"";
        // Windows raises EVENT_OBJECT_NAMECHANGE for every SetWindowText of a STATIC, also with the same text (measured with
        // acc-dump -Change: the page's refresh sets three unchanged texts and the separate version sends 3 NAMECHANGE), so a drawn label does too
        if (nt == l->text) { acc::label_text_same(h); return TRUE; }
        std::wstring was = nt;
        was.swap(l->text);
        if (l->visible) repaint(*l);
        acc::label_text_changed(h, was);   // screen readers hear the new text, and the control named by it is renamed
        return TRUE;
    }
    return ::SetWindowTextW(h, t);
}
inline int GetWindowTextW(HWND h, wchar_t* buf, int n)
{
    if (Label* l = get(h)) {
        if (n <= 0) return 0;
        const int c = static_cast<int>(std::min<size_t>(l->text.size(), static_cast<size_t>(n - 1)));
        wmemcpy(buf, l->text.c_str(), static_cast<size_t>(c));
        buf[c] = 0;
        return c;
    }
    return ::GetWindowTextW(h, buf, n);
}
inline int GetWindowTextLengthW(HWND h)
{
    if (Label* l = get(h)) return static_cast<int>(l->text.size());
    return ::GetWindowTextLengthW(h);
}
inline BOOL EnableWindow(HWND h, BOOL on)
{
    if (Label* l = get(h)) { const bool was = !l->enabled; l->enabled = on != FALSE; if (l->visible && l->enabled == was) repaint(*l); return was ? TRUE : FALSE; }
    return ::EnableWindow(h, on);
}
inline BOOL IsWindowEnabled(HWND h) { if (Label* l = get(h)) return l->enabled; return ::IsWindowEnabled(h); }
inline BOOL ShowWindow(HWND h, int cmd)
{
    if (Label* l = get(h)) {
        const bool was = l->visible;
        l->visible = cmd != SW_HIDE;
        if (was != l->visible) { repaint(*l); acc::label_shown(h); }   // as Windows tells screen readers about a STATIC
        return was ? TRUE : FALSE;
    }
    const bool was = (::GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0;
    const BOOL r = ::ShowWindow(h, cmd);
    if (was != ((::GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0)) acc::visibility_changed(h);   // names depend on what is hidden
    return r;
}
inline BOOL IsWindowVisible(HWND h)
{
    if (Label* l = get(h)) return l->visible && l->parent && ::IsWindowVisible(l->parent);
    return ::IsWindowVisible(h);
}
inline BOOL IsWindow(HWND h) { if (Label* l = get(h)) return l->parent != nullptr; return ::IsWindow(h); }
inline HWND GetParent(HWND h) { if (Label* l = get(h)) return l->parent; return ::GetParent(h); }
inline BOOL IsChild(HWND parent, HWND h) { if (Label* l = get(h)) return l->parent == parent; return ::IsChild(parent, h); }
inline int GetDlgCtrlID(HWND h) { if (get(h)) return 0; return ::GetDlgCtrlID(h); }
inline int GetClassNameW(HWND h, wchar_t* buf, int n)   // own copy, not lstrcpynW (not proven on Windows 95)
{
    if (get(h)) { int i = 0; if (n > 0) { for (const wchar_t* s = L"Static"; i < n - 1 && s[i]; i++) buf[i] = s[i]; buf[i] = 0; } return i; }
    return ::GetClassNameW(h, buf, n);
}
inline BOOL GetWindowRect(HWND h, RECT* r)
{
    if (Label* l = get(h)) {   // screen pixels, as a real window's
        *r = l->r;
        ::MapWindowPoints(l->parent, nullptr, reinterpret_cast<POINT*>(r), 2);
        return TRUE;
    }
    return ::GetWindowRect(h, r);
}
inline BOOL GetClientRect(HWND h, RECT* r)
{
    if (Label* l = get(h)) { *r = { 0, 0, l->r.right - l->r.left, l->r.bottom - l->r.top }; return TRUE; }
    return ::GetClientRect(h, r);
}
inline BOOL SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    if (Label* l = get(h)) {
        const RECT old = l->r;
        const bool was_visible = l->visible;
        const int w = (flags & SWP_NOSIZE) ? l->r.right - l->r.left : cx, hh = (flags & SWP_NOSIZE) ? l->r.bottom - l->r.top : cy;
        const int nx = (flags & SWP_NOMOVE) ? l->r.left : x, ny = (flags & SWP_NOMOVE) ? l->r.top : y;
        l->r = { nx, ny, nx + w, ny + hh };
        if (flags & SWP_HIDEWINDOW) l->visible = false;
        if (flags & SWP_SHOWWINDOW) l->visible = true;
        if (l->parent && (l->r.left != old.left || l->r.top != old.top || l->r.right != old.right || l->r.bottom != old.bottom)) {
            invalidate_in(l->parent, old);   // to its painter, if any (the FM window's statistics lines kept their old place's words)
            invalidate_in(l->parent, l->r);
        }
        if (was_visible != l->visible) { if (l->parent) repaint(*l); acc::label_shown(h); }   // (as ShowWindow)
        return TRUE;
    }
    if (!(flags & SWP_NOZORDER)) z_moving(h, after, false);   // drawn labels keep their place in the order
    if (!(flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW))) return ::SetWindowPos(h, after, x, y, cx, cy, flags);
    const bool was = (::GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0;
    const BOOL r = ::SetWindowPos(h, after, x, y, cx, cy, flags);
    if (was != ((::GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0)) acc::visibility_changed(h);   // (as ShowWindow)
    return r;
}
inline BOOL MoveWindow(HWND h, int x, int y, int w, int hh, BOOL repaint_now)
{
    if (get(h)) return vl::SetWindowPos(h, nullptr, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    return ::MoveWindow(h, x, y, w, hh, repaint_now);
}
inline LONG GetWindowLongW(HWND h, int index)
{
    if (Label* l = get(h)) {
        if (index == GWL_STYLE) return static_cast<LONG>(l->style | WS_CHILD | (l->visible ? WS_VISIBLE : 0) | (l->enabled ? 0 : WS_DISABLED));
        return 0;
    }
    return ::GetWindowLongW(h, index);
}
inline LONG SetWindowLongW(HWND h, int index, LONG v)
{
    if (Label* l = get(h)) {
        if (index != GWL_STYLE) return 0;
        const LONG old = vl::GetWindowLongW(h, index);
        l->style = static_cast<DWORD>(v) & ~static_cast<DWORD>(WS_CHILD | WS_VISIBLE | WS_DISABLED);
        repaint(*l);
        return old;
    }
    return ::SetWindowLongW(h, index, v);
}
inline BOOL InvalidateRect(HWND h, const RECT* r, BOOL erase)
{
    if (Label* l = get(h)) { if (l->parent) invalidate_in(l->parent, l->r); return TRUE; }   // to its painter, if any)
    return ::InvalidateRect(h, r, erase);
}
inline BOOL DestroyWindow(HWND h)
{
    if (Label* l = get(h)) { const HWND v = l->parent; if (v) repaint(*l); l->parent = nullptr; l->visible = false; if (v) acc::label_gone(v); return TRUE; }
    z_moving(h, nullptr, true);   // the labels that followed it keep their place
    return ::DestroyWindow(h);
}
inline LRESULT SendMessageW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (Label* lb = get(h)) {
        switch (m) {
        case WM_SETFONT: lb->font = reinterpret_cast<HFONT>(w); if (lb->visible) repaint(*lb); return 0;
        case WM_GETFONT: return reinterpret_cast<LRESULT>(lb->font);
        case WM_SETTEXT: vl::SetWindowTextW(h, reinterpret_cast<const wchar_t*>(l)); return TRUE;
        case WM_GETTEXTLENGTH: return static_cast<LRESULT>(lb->text.size());
        case WM_GETTEXT: return vl::GetWindowTextW(h, reinterpret_cast<wchar_t*>(l), static_cast<int>(w));
        }
        return 0;
    }
    return ::SendMessageW(h, m, w, l);
}

// Moves every label of `parent` down by dy (the scrolling part scrolled; real children move with ScrollWindowEx).
inline void scroll(HWND parent, int dy)
{
    for (Label& l : all()) if (l.parent == parent) { l.r.top += dy; l.r.bottom += dy; }
    // no screen-reader notice here, as Windows sends none when ScrollWindowEx moves child windows (measured with the
    // separate labels: no EVENT_OBJECT_LOCATIONCHANGE and no UI Automation BoundingRectangle change while scrolling by scroll-bar messages)
}

// A copy of `font` with plain grey-scale anti-aliasing (a greyed STATIC is drawn by DrawState, which has no ClearType colours)
inline HFONT grey_font(HFONT font)
{
    // kept with the font it was made from: after another Application scale Windows may give the new font an old one's handle,
    // and greyed labels were then drawn in the old size
    struct Copy { LOGFONTW of; HFONT made; };
    static std::map<HFONT, Copy> cache;
    LOGFONTW lf;
    std::memset(&lf, 0, sizeof lf);
    if (!font || !::GetObjectW(font, sizeof lf, &lf)) return font;
    const std::map<HFONT, Copy>::iterator it = cache.find(font);
    if (it != cache.end()) {
        // (the name as text: what stands after its end is not the font's)
        if (std::memcmp(&it->second.of, &lf, offsetof(LOGFONTW, lfFaceName)) == 0 && ::lstrcmpW(it->second.of.lfFaceName, lf.lfFaceName) == 0) return it->second.made ? it->second.made : font;
        if (it->second.made) ::DeleteObject(it->second.made);
        cache.erase(it);
    }
    Copy c = { lf, nullptr };
    LOGFONTW grey = lf;
    grey.lfQuality = ANTIALIASED_QUALITY;
    c.made = ::CreateFontIndirectW(&grey);
    cache[font] = c;
    return c.made ? c.made : font;
}

// the stamp. One hidden real STATIC control per thread paints each label into the window's own paint (WM_PRINTCLIENT),
// so the pixels are the separate control's: Windows' own text routine, alignment, ClearType, greyed look and colours. Its colour
// question (WM_CTLCOLORSTATIC) goes to the label's window as the separate control's did: with the label's handle when the page has a
// colour for it (the page's colour list answers it), otherwise with the stamp's own handle (Windows' default colours, as before).
// painting never changes a stamp's size or window text while the window scrolls. Each such change made Windows tell
// screen readers about the hidden stamp (EVENT_OBJECT_LOCATIONCHANGE for every resize; EVENT_OBJECT_NAMECHANGE for every new text, from
// the version 6 STATIC the player's manifest gives) and cost about 0.3 ms each (measured with a stand-alone copy of the stamp), which made
// scrolling slower than with separate labels. Now:
// - text: where the STATIC paints the text its WM_GETTEXT returns (version 6 does; tried at start-up), the stamp answers WM_GETTEXT with
//   the label's text and its own window text never changes; elsewhere (plain STATIC, Windows 95/98) SetWindowText as before;
// - size: a left-aligned label whose text fits on one line in its width looks the same painted from a wider stamp (the text starts at
//   the left; the rest is clipped to the label), so those labels share one wide stamp (index 0); any other label (right, centred,
//   wrapped, vertically centred) has a stamp of its exact size. stamp_prepare makes or grows them for all of a view's labels before any
//   painting, so after the first paint a scroll finds every stamp ready.
struct StampWin {
    HWND hwnd = nullptr;
    DWORD style = 0;
    HFONT font = nullptr;
    int w = 0, h = 0;
    std::wstring text;                              // its window text (used only where `answer` is false)
    LRESULT ui_state = -1;
};
struct Stamp {
    HWND host = nullptr;
    std::vector<StampWin> wins;                     // [0] the wide stamp; then one per exact label size
    HWND ask_parent = nullptr, ask_as = nullptr;    // where the colour question goes while a label is painted, and as which handle
    const std::wstring* say = nullptr;              // the text the stamps' WM_GETTEXT returns while a label is painted (answer mode)
    bool answer = false;                            // true: the STATIC paints the text WM_GETTEXT returns
    WNDPROC static_proc = nullptr;                  // the STATIC's own window procedure (the stamps are subclassed by stamp_proc)
    HDC measure = nullptr;                          // for measuring a label's text (stamp_wide)
    int works = -1;                                 // -1 not tried; 1 WM_PRINTCLIENT draws; 0 it draws nothing (then paint_own)
    RECT cur = { 0, 0, 0, 0 };                      // the label being printed, in its window's client pixels
};
constexpr size_t kMaxStamps = 48;                   // beyond this many sizes the last stamp is resized per label, as before (not seen)
inline Stamp& stamp_of_thread()
{
    static std::map<DWORD, Stamp> per_thread;
    return per_thread[::GetCurrentThreadId()];
}
inline LRESULT CALLBACK stamp_host_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CTLCOLORSTATIC) {
        Stamp& s = stamp_of_thread();
        if (s.ask_parent) return ::SendMessageW(s.ask_parent, m, w, reinterpret_cast<LPARAM>(s.ask_as));
    }
    return ::DefWindowProcW(h, m, w, l);
}
// while a label is printed, its rectangle in its window's client pixels, for a colour answer that paints the background
// at the label's own place (the FM window paints the tab page's themed background behind each label). True only when `c` is the handle
// the colour question came with.
inline bool painting(HWND c, RECT* r)
{
    const Stamp& s = stamp_of_thread();
    if (!s.ask_parent || !c || c != s.ask_as) return false;
    *r = s.cur;
    return true;
}
inline LRESULT CALLBACK stamp_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    Stamp& s = stamp_of_thread();
    if (s.answer && s.say && (m == WM_GETTEXT || m == WM_GETTEXTLENGTH)) {
        if (m == WM_GETTEXTLENGTH) return static_cast<LRESULT>(s.say->size());
        if (!w || !l) return 0;
        const size_t n = std::min(s.say->size(), static_cast<size_t>(w) - 1);
        wchar_t* out = reinterpret_cast<wchar_t*>(l);
        std::copy(s.say->c_str(), s.say->c_str() + n, out);
        out[n] = 0;
        return static_cast<LRESULT>(n);
    }
    return ::CallWindowProcW(s.static_proc, h, m, w, l);
}
// A new stamp of size w x h; its index in s.wins, or -1.
inline int stamp_make(Stamp& s, int w, int h)
{
    StampWin t;
    t.hwnd = ::CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, w, h, s.host, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!t.hwnd) return -1;
    const WNDPROC was = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(t.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(stamp_proc)));
    if (!s.static_proc) s.static_proc = was;
    t.style = WS_CHILD | WS_VISIBLE | SS_LEFT;
    t.w = w;
    t.h = h;
    s.wins.push_back(t);
    return static_cast<int>(s.wins.size()) - 1;
}
// Puts stamp t in the label's state; only what changed is sent. In answer mode the text is only pointed to (s.say), so `text` must
// live until the label is printed.
inline void stamp_set(Stamp& s, StampWin& t, const std::wstring& text, DWORD style, HFONT font)
{
    if (style != t.style) { ::SetWindowLongW(t.hwnd, GWL_STYLE, static_cast<LONG>(style)); t.style = style; }
    if (font != t.font) { ::SendMessageW(t.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE); t.font = font; }
    if (s.answer) s.say = &text;
    else if (text != t.text) { ::SetWindowTextW(t.hwnd, text.c_str()); t.text = text; }
}
// Prints stamp t onto an odd colour and returns its 24 x 24 pixels; *other counts those that are neither the odd colour nor the
// face colour (the old ink test's count, kept for the --open-timing note).
inline std::vector<COLORREF> stamp_print24(HWND t, int* other)
{
    HDC screen = ::GetDC(nullptr);
    HDC mem = ::CreateCompatibleDC(screen);
    HBITMAP bmp = ::CreateCompatibleBitmap(screen, 24, 24);
    ::ReleaseDC(nullptr, screen);
    HGDIOBJ old = ::SelectObject(mem, bmp);
    const COLORREF odd = RGB(1, 2, 3);
    RECT all24 = { 0, 0, 24, 24 };
    HBRUSH br = ::CreateSolidBrush(odd);
    ::FillRect(mem, &all24, br);
    ::DeleteObject(br);
    ::SendMessageW(t, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(mem), PRF_CLIENT | PRF_ERASEBKGND);
    std::vector<COLORREF> px(24 * 24);
    int n = 0;
    for (int y = 0; y < 24; y++)
        for (int x = 0; x < 24; x++) {
            const COLORREF c = ::GetPixel(mem, x, y);
            px[static_cast<size_t>(y * 24 + x)] = c;
            if (c != odd && c != ::GetSysColor(COLOR_BTNFACE) && c != CLR_INVALID) n++;
        }
    ::SelectObject(mem, old);
    ::DeleteObject(bmp);
    ::DeleteDC(mem);
    if (other) *other = n;
    return px;
}
// the stamp test's raw counts, for the --open-timing note (stamp_note)
// (diff: pixels that differ between the two prints; ink_w / ink_none: the old test's count for the print with "W" / with no text)
struct StampTest { int answer_diff = -1, answer_ink_w = -1, answer_ink_none = -1, set_diff = -1, set_ink_w = -1, set_ink_none = -1; };
inline StampTest& stamp_test() { static StampTest t; return t; }
// Does the STATIC print its text? stamp 0 is printed with the text "W" and with no text, in the given text mode
// (answer: the text its WM_GETTEXT returns; otherwise its window text), and the text prints when the two pictures differ. The old
// test (anything neither the odd colour nor the face colour after one print with "W") took a background alone for text: on Windows
// 95 the labels then printed with no text (lead's VM run chain11, 12-18: every drawn label's text missing on the 486 and 386).
inline bool stamp_prints(Stamp& s, bool answer, HFONT font)
{
    const std::wstring w = L"W", none;
    StampWin& t = s.wins[0];
    s.answer = answer;
    if (!answer) t.text = L"?";   // (so stamp_set sends the text)
    int other_w = 0, other_none = 0;
    stamp_set(s, t, w, t.style, font);
    const std::vector<COLORREF> with = stamp_print24(t.hwnd, &other_w);
    stamp_set(s, t, none, t.style, font);
    const std::vector<COLORREF> without = stamp_print24(t.hwnd, &other_none);
    s.say = nullptr;
    int diff = 0;
    for (size_t i = 0; i < with.size(); i++) if (with[i] != without[i]) diff++;
    StampTest& r = stamp_test();
    (answer ? r.answer_diff : r.set_diff) = diff;
    (answer ? r.answer_ink_w : r.set_ink_w) = other_w;
    (answer ? r.answer_ink_none : r.set_ink_none) = other_none;
    return diff > 0;
}
inline Stamp* stamp_ready(HFONT font)
{
    Stamp& s = stamp_of_thread();
    if (s.works == 0) return nullptr;
    if (s.wins.empty() || !::IsWindow(s.wins[0].hwnd)) {
        const HINSTANCE inst = ::GetModuleHandleW(nullptr);
        WNDCLASSW wc = {};
        wc.lpfnWndProc = stamp_host_proc;
        wc.hInstance = inst;
        wc.lpszClassName = L"MidibnLabelStampHost";
        ::RegisterClassW(&wc);   // (a second time fails harmlessly: the class is there)
        if (s.measure) ::DeleteDC(s.measure);
        s = Stamp();
        s.host = ::CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);   // never shown
        if (!s.host || stamp_make(s, 24, 24) != 0) { s.works = 0; return nullptr; }
        s.measure = ::CreateCompatibleDC(nullptr);
        // Does this Windows' STATIC answer WM_PRINTCLIENT (95 may not)? And does it paint the text its WM_GETTEXT returns (answer mode)?
        // the Windows 9x player never uses answer mode: there the stamp is an ANSI window (the 9x layer makes every window
        // with the A calls), whose WM_GETTEXT wants single-byte text, not stamp_proc's wide answer. (Windows 98's STATIC failed the
        // answer test anyway, so 98 is unchanged: the text is set, as before.)
#ifdef MIDIBN_WIN98_BUILD
        s.works = 0;
#else
        s.works = stamp_prints(s, true, font) ? 1 : 0;
#endif
        if (!s.works) s.works = stamp_prints(s, false, font) ? 1 : 0;
        if (!s.works) { s.answer = false; return nullptr; }
    }
    return &s;
}
// Can label l be painted by the wide stamp? (left-aligned, not vertically centred, no ellipsis, and every line of its text fits its
// width with 2 pixels to spare, so the STATIC wraps it nowhere). Measured once per text, font, style and width.
inline bool stamp_wide(Stamp& s, Label& l, HFONT font)
{
    const DWORD type = l.style & SS_TYPEMASK;
    const DWORD centre_image_ellipsis_edit = 0x0200 | 0xC000 | 0x2000;   // SS_CENTERIMAGE, SS_ELLIPSISMASK, SS_EDITCONTROL (old headers lack some)
    if ((type != SS_LEFT && type != SS_LEFTNOWORDWRAP) || (l.style & centre_image_ellipsis_edit)) return false;
    const int w = l.r.right - l.r.left;
    if (l.fit_w == w && l.fit_font == font && l.fit_style == l.style && l.fit_text == l.text) return l.fits;
    RECT rc = { 0, 0, 0, 0 };
    const HGDIOBJ old = ::SelectObject(s.measure, font);
    ::DrawTextW(s.measure, l.text.c_str(), -1, &rc, DT_CALCRECT | DT_EXPANDTABS | ((l.style & SS_NOPREFIX) ? DT_NOPREFIX : 0));
    ::SelectObject(s.measure, old);
    l.fits = type == SS_LEFTNOWORDWRAP || rc.right - rc.left + 2 <= w;
    l.fit_w = w;
    l.fit_font = font;
    l.fit_style = l.style;
    l.fit_text = l.text;
    return l.fits;
}
// The exact-size stamp for w x h: found, else made (make), else -1.
inline int stamp_exact(Stamp& s, int w, int h, bool make)
{
    for (size_t i = 1; i < s.wins.size(); i++) if (s.wins[i].w == w && s.wins[i].h == h) return static_cast<int>(i);
    if (!make || s.wins.size() >= kMaxStamps) return -1;
    return stamp_make(s, w, h);
}
// Makes or grows the stamps every label of `parent` needs (shown or hidden), so painting changes no stamp's size.
inline void stamp_prepare(Stamp& s, HWND parent, HFONT default_font)
{
    int need_w = s.wins[0].w, need_h = s.wins[0].h;
    for (Label& l : all()) {
        if (l.parent != parent) continue;
        const int w = l.r.right - l.r.left, h = l.r.bottom - l.r.top;
        if (w <= 0 || h <= 0) continue;
        if (stamp_wide(s, l, l.font ? l.font : default_font)) { need_w = std::max(need_w, w); need_h = std::max(need_h, h); }
        else stamp_exact(s, w, h, true);
    }
    StampWin& wide = s.wins[0];
    if (need_w != wide.w || need_h != wide.h) {
        ::SetWindowPos(wide.hwnd, nullptr, 0, 0, need_w, need_h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        wide.w = need_w;
        wide.h = need_h;
    }
}

inline void paint_own(HDC dc, HWND parent, const RECT& clip, HFONT default_font, const std::map<HWND, COLORREF>& colours);

// Paints the visible labels of `parent` that meet the clip rectangle. `colours`: label text colours set by the page (warnings).
inline void paint(HDC dc, HWND parent, const RECT& clip, HFONT default_font, const std::map<HWND, COLORREF>& colours)
{
    Stamp* s = stamp_ready(default_font);
    if (!s) { paint_own(dc, parent, clip, default_font, colours); return; }
    stamp_prepare(*s, parent, default_font);
    // the keyboard-cue state (underlined key letters shown or not) as the label's window has it
    const LRESULT ui = ::SendMessageW(parent, WM_QUERYUISTATE, 0, 0);
    POINT org = { 0, 0 };   // the origin read by setting it (it returns the old one) and put back, not GetViewportOrgEx (not proven on Windows 95)
    if (::SetViewportOrgEx(dc, 0, 0, &org)) ::SetViewportOrgEx(dc, org.x, org.y, nullptr);
    for (size_t i = 0; i < all().size(); i++) {
        Label& l = all()[i];
        if (l.parent != parent || !l.visible) continue;
        RECT inter;
        if (!::IntersectRect(&inter, &l.r, &clip)) continue;
        const HWND h = reinterpret_cast<HWND>(kBase + static_cast<INT_PTR>(i));
        const HFONT font = l.font ? l.font : default_font;
        const int w = l.r.right - l.r.left, hh = l.r.bottom - l.r.top;
        int k = stamp_wide(*s, l, font) ? 0 : stamp_exact(*s, w, hh, false);
        if (k < 0) k = static_cast<int>(s->wins.size()) - 1;   // (more sizes than kMaxStamps: the last stamp is resized for it)
        StampWin& t = s->wins[static_cast<size_t>(k)];
        if (k != 0 && (t.w != w || t.h != hh)) {
            ::SetWindowPos(t.hwnd, nullptr, 0, 0, w, hh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            t.w = w;
            t.h = hh;
        }
        if (ui != t.ui_state) {
            ::SendMessageW(t.hwnd, WM_CHANGEUISTATE, MAKEWPARAM((ui & UISF_HIDEACCEL) ? UIS_SET : UIS_CLEAR, UISF_HIDEACCEL), 0);
            ::SendMessageW(t.hwnd, WM_UPDATEUISTATE, MAKEWPARAM((ui & UISF_HIDEACCEL) ? UIS_SET : UIS_CLEAR, UISF_HIDEACCEL), 0);
            t.ui_state = ui;
        }
        stamp_set(*s, t, l.text, WS_CHILD | WS_VISIBLE | l.style | (l.enabled ? 0 : WS_DISABLED), font);
        s->ask_parent = parent;
        s->ask_as = colours.count(h) ? h : t.hwnd;
        s->cur = l.r;   // (vl::painting)
        const int saved = ::SaveDC(dc);
        ::IntersectClipRect(dc, inter.left, inter.top, inter.right, inter.bottom);
        ::SetViewportOrgEx(dc, org.x + l.r.left, org.y + l.r.top, nullptr);
        ::SendMessageW(t.hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
        ::RestoreDC(dc, saved);
        s->ask_parent = nullptr;
        s->say = nullptr;
    }
}

// how this thread's labels are painted (for the --open-timing file only): 1 printed by the hidden labels (stamps),
// 0 own drawing (paint_own), -1 not painted yet
inline int stamp_works() { return stamp_of_thread().works; }
#ifdef MIDIBN_WIN98_BUILD
inline COLORREF grey_text_colour();   // (below)
#endif
// how the stamp test went, one line for the --open-timing file (-1: that part was not tried)
inline std::string stamp_note()
{
    const StampTest& r = stamp_test();
    char line[256];
    std::snprintf(line, sizeof line, "label stamp test: text by WM_GETTEXT %s (pixels differing %d; old ink count with W %d, with no text %d); "
                  "text set %s (pixels differing %d; old ink count with W %d, with no text %d)",
                  stamp_of_thread().answer ? "used" : "not used", r.answer_diff, r.answer_ink_w, r.answer_ink_none,
                  stamp_works() == 1 && !stamp_of_thread().answer ? "used" : "not used", r.set_diff, r.set_ink_w, r.set_ink_none);
#ifdef MIDIBN_WIN98_BUILD
    // how own drawing greys labels, with both candidate colours, so a picture difference can be read against them
    const COLORREF g = ::GetSysColor(COLOR_GRAYTEXT), s = ::GetSysColor(COLOR_3DSHADOW), u = grey_text_colour();
    char grey[160];
    std::snprintf(grey, sizeof grey, "; greyed labels: flat text in %06lX (COLOR_GRAYTEXT %06lX, COLOR_3DSHADOW %06lX, as RGB)",
                  static_cast<unsigned long>(RGB(GetBValue(u), GetGValue(u), GetRValue(u))),
                  static_cast<unsigned long>(RGB(GetBValue(g), GetGValue(g), GetRValue(g))),
                  static_cast<unsigned long>(RGB(GetBValue(s), GetGValue(s), GetRValue(s))));
    return std::string(line) + grey;
#else
    return line;
#endif
}

#ifdef MIDIBN_WIN98_BUILD
// a greyed label on Windows 95 is flat grey text with no light edge, as Windows 95's own greyed STATIC draws it.
// Shown from the Sonivox pictures (lab-sonivox, chain12 and chain13, 486 and 386): the pictures are 32-bit and the rebuilt separate
// picture takes from the guest's sampled difference list only the bytes at offsets divisible by 4, which is each pixel's red byte, so
// its "RGB(191,255,255)" was the red of the face colour with green and blue copied from our white edge. With the separate labels the
// same in both runs: the letters' pixels were equal to our shadow colour (chain12) and the pixels of our light edge were equal to the
// face colour once DrawStateA's drawing left them face-coloured (chain13). The colour is COLOR_GRAYTEXT, as a disabled STATIC uses
// (from Wine's static control, not shown on Windows 95; the matching letters were drawn in COLOR_3DSHADOW, expected to be the same grey
// in the standard scheme, and stamp_note prints both); when that colour is 0 (no solid grey) the shadow colour is used. The DrawStateA drawing of an earlier change is removed: it drew 2,873 differing pixels.
inline COLORREF grey_text_colour()
{
    const COLORREF g = ::GetSysColor(COLOR_GRAYTEXT);
    return g ? g : ::GetSysColor(COLOR_3DSHADOW);
}
#endif

// The prototype's own drawing: used only where the stamp cannot print (see stamp_ready).
inline void paint_own(HDC dc, HWND parent, const RECT& clip, HFONT default_font, const std::map<HWND, COLORREF>& colours)
{
    const int saved = ::SaveDC(dc);
    ::SetBkMode(dc, TRANSPARENT);
    for (size_t i = 0; i < all().size(); i++) {
        const Label& l = all()[i];
        if (l.parent != parent || !l.visible || l.text.empty()) continue;
        RECT inter;
        if (!::IntersectRect(&inter, &l.r, &clip)) continue;
        const HWND h = reinterpret_cast<HWND>(kBase + static_cast<INT_PTR>(i));
        ::SelectObject(dc, l.font ? l.font : default_font);
        auto c = colours.find(h);
        // a STATIC fills its rectangle with the face colour and draws its text opaque (so the text is anti-aliased as there)
        { RECT fr = l.r; ::FillRect(dc, &fr, ::GetSysColorBrush(COLOR_BTNFACE)); }
        ::SetBkMode(dc, OPAQUE);
        ::SetBkColor(dc, ::GetSysColor(COLOR_BTNFACE));
        ::SetTextColor(dc, c != colours.end() ? c->second : ::GetSysColor(COLOR_WINDOWTEXT));
        UINT f = DT_EXPANDTABS;
        const DWORD t = l.style & SS_TYPEMASK;
        f |= t == SS_CENTER ? DT_CENTER : t == SS_RIGHT ? DT_RIGHT : DT_LEFT;
        if (t != SS_LEFTNOWORDWRAP) f |= DT_WORDBREAK;
        if (l.style & SS_NOPREFIX) f |= DT_NOPREFIX; else f |= DT_HIDEPREFIX;
        if (l.style & SS_ENDELLIPSIS) f |= DT_END_ELLIPSIS;
        const int label_saved = ::SaveDC(dc);   // the label's clip undone by RestoreDC, not SelectClipRgn (not proven on Windows 95)
        ::IntersectClipRect(dc, l.r.left, l.r.top, l.r.right, l.r.bottom);
        RECT r = l.r;
#ifdef MIDIBN_WIN98_BUILD
        if (!l.enabled) {   // flat grey text, no light edge (see grey_text_colour)
            ::SelectObject(dc, grey_font(l.font ? l.font : default_font));
            ::SetBkMode(dc, TRANSPARENT);
            ::SetTextColor(dc, grey_text_colour());
        }
#else
        if (!l.enabled) {   // a greyed STATIC is embossed (grey-scale text): the highlight colour one pixel down and right, then the shadow colour
            ::SelectObject(dc, grey_font(l.font ? l.font : default_font));
            RECT s = l.r;
            OffsetRect(&s, 1, 1);
            ::SetBkMode(dc, TRANSPARENT);
            ::SetTextColor(dc, ::GetSysColor(COLOR_3DHILIGHT));
            ui::draw_text(dc, l.text.c_str(), static_cast<int>(l.text.size()), &s, f);
            ::SetTextColor(dc, ::GetSysColor(COLOR_3DSHADOW));
        }
#endif
        ui::draw_text(dc, l.text.c_str(), static_cast<int>(l.text.size()), &r, f);
        ::RestoreDC(dc, label_saved);
        if (clip.right > clip.left) ::IntersectClipRect(dc, clip.left, clip.top, clip.right, clip.bottom);
    }
    ::RestoreDC(dc, saved);
}

// ---- the OLE Automation calls the screen-reader answers need (strings, variants, the runtime-id array) are looked up in
// oleaut32.dll at run time, not imported: the Windows 9x player must import only calls proven to load on Windows 95 (the package check),
// and is one program with every fallback chosen at run time (project decision of 12-14). usable() is false when one is missing (or oleacc.dll,
// which answers screen readers, is absent); the page then makes separate labels for that window, as before, so screen readers keep names.
namespace oa {
struct Api {
    BSTR(WINAPI* alloc)(const OLECHAR*) = nullptr;
    HRESULT(WINAPI* clear)(VARIANTARG*) = nullptr;
    SAFEARRAY*(WINAPI* vector)(VARTYPE, LONG, ULONG) = nullptr;
    HRESULT(WINAPI* put)(SAFEARRAY*, LONG*, void*) = nullptr;
};
template <class F> inline void proc(F& f, HMODULE m, const char* n) { f = m ? reinterpret_cast<F>(reinterpret_cast<void*>(::GetProcAddress(m, n))) : nullptr; }
inline const Api& api()
{
    static Api a;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        const HMODULE m = ::LoadLibraryW(L"oleaut32.dll");   // (kept loaded for the program's life, as the import was)
        proc(a.alloc, m, "SysAllocString");
        proc(a.clear, m, "VariantClear");
        proc(a.vector, m, "SafeArrayCreateVector");
        proc(a.put, m, "SafeArrayPutElement");
    }
    return a;
}
inline bool usable()
{
    static int ok = -1;
    if (ok < 0) {
        const Api& a = api();
        const HMODULE acc = ::LoadLibraryW(L"oleacc.dll");   // (the same handle acc::api loads later; only whether it is there is read here)
        ok = a.alloc && a.clear && a.vector && a.put && acc && ::GetProcAddress(acc, "LresultFromObject") ? 1 : 0;
    }
    return ok == 1;
}
// which of the calls usable() needs are missing (for the --open-timing file only; empty when none is)
inline std::string missing()
{
    const Api& a = api();
    std::string m;
    if (!a.alloc) m += " oleaut32!SysAllocString";
    if (!a.clear) m += " oleaut32!VariantClear";
    if (!a.vector) m += " oleaut32!SafeArrayCreateVector";
    if (!a.put) m += " oleaut32!SafeArrayPutElement";
    const HMODULE acc = ::LoadLibraryW(L"oleacc.dll");
    if (!acc) m += " oleacc.dll";
    else if (!::GetProcAddress(acc, "LresultFromObject")) m += " oleacc!LresultFromObject";
    return m;
}
inline void vinit(VARIANT* v) { v->vt = VT_EMPTY; }   // what VariantInit does (it sets the type to empty and nothing else)
inline BSTR bstr(const wchar_t* s) { return api().alloc ? api().alloc(s) : nullptr; }
inline void vclear(VARIANT* v) { if (api().clear) api().clear(v); }
}   // namespace oa

// ---- what screen readers get (no real cost to the user). With separate STATIC controls Windows' accessibility
// (oleacc) lists each label as a text item and names a box, list or line after the label just before it. Drawn labels keep both:
// name_controls() gives those controls the same name directly (Direct Annotation, IAccPropServices), and the view answers WM_GETOBJECT
// with View, which lists the labels as text items among the real controls in the same order. oleacc and the newer user32 calls are
// looked up at run time, so a Windows 95 without them still runs (there is no screen-reader support to keep there).
namespace acc {
const GUID kClsidProps = { 0xb5f8350b, 0x0548, 0x48b1, { 0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7 } };
const GUID kIidProps = { 0x6e26e776, 0x04f0, 0x495d, { 0x80, 0xe4, 0x33, 0x30, 0x35, 0x2e, 0x31, 0x69 } };
const GUID kIidAcc = { 0x618736e0, 0x3c3d, 0x11cf, { 0x81, 0x0c, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
const GUID kIidDispatch = { 0x00020400, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
const GUID kIidUnknown = { 0, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
const GUID kIidOleWindow = { 0x00000114, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
const GUID kPropName = { 0x608d3df8, 0x8128, 0x4aa7, { 0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91 } };   // PROPID_ACC_NAME

struct Api {
    LRESULT(WINAPI* lresult)(REFIID, WPARAM, LPUNKNOWN) = nullptr;
    HRESULT(WINAPI* std_object)(HWND, LONG, REFIID, void**) = nullptr;
    HRESULT(WINAPI* from_window)(HWND, DWORD, REFIID, void**) = nullptr;
    void(WINAPI* notify)(DWORD, HWND, LONG, LONG) = nullptr;
    BOOL(WINAPI* combo_info)(HWND, PCOMBOBOXINFO) = nullptr;
    IAccPropServices* props = nullptr;
    bool loaded = false;
};
template <class F> inline void proc(F& f, HMODULE m, const char* n) { f = m ? reinterpret_cast<F>(reinterpret_cast<void*>(::GetProcAddress(m, n))) : nullptr; }
inline Api& api(bool load_oleacc)
{
    static Api a;
    static bool user = false;
    if (!user) { user = true; const HMODULE u = ::GetModuleHandleW(L"user32.dll"); proc(a.notify, u, "NotifyWinEvent"); proc(a.combo_info, u, "GetComboBoxInfo"); }
    if (load_oleacc && !a.loaded) {
        a.loaded = true;
        const HMODULE o = ::LoadLibraryW(L"oleacc.dll");
        proc(a.lresult, o, "LresultFromObject");
        proc(a.std_object, o, "CreateStdAccessibleObject");
        proc(a.from_window, o, "AccessibleObjectFromWindow");
        if (o) {
            // This thread's COM first, for the window's life. Without it the object could still be made while another thread (the sound
            // output) had COM running, but as that thread's kind; once this thread got its own COM, every later name was refused
            // (RPC_E_WRONG_THREAD, seen in the Synth app). A thread already set up otherwise stays as it is.
            (void)::CoInitialize(nullptr);
            const HRESULT hr = ::CoCreateInstance(kClsidProps, nullptr, CLSCTX_INPROC_SERVER, kIidProps, reinterpret_cast<void**>(&a.props));
            if (FAILED(hr)) a.props = nullptr;
        }
    }
    return a;
}
// a STATIC's accessible name: its text with the key-letter marks taken out ("&&" stays one "&"), as oleacc gives it
inline std::wstring strip(const std::wstring& t, DWORD style)
{
    if (style & SS_NOPREFIX) return t;
    std::wstring o;
    for (size_t i = 0; i < t.size(); i++) { if (t[i] == L'&' && i + 1 < t.size()) i++; else if (t[i] == L'&') continue; o += t[i]; }
    return o;
}
inline int child_id(HWND label)   // its place among the view's children (1 = first), as View numbers them
{
    const Label* l = get(label);
    if (!l) return 0;
    const std::vector<HWND> ks = kids(l->parent);
    for (size_t i = 0; i < ks.size(); i++) if (ks[i] == label) return static_cast<int>(i) + 1;
    return 0;
}
// the names given, per view: control -> name (kept so a later pass only touches names that change)
inline std::map<HWND, std::map<HWND, std::wstring>>& named_of_view() { static std::map<HWND, std::map<HWND, std::wstring>> m; return m; }
inline bool is_combo(HWND c) { wchar_t cls[16] = {}; ::GetClassNameW(c, cls, 16); return ::lstrcmpiW(cls, L"ComboBox") == 0; }
inline void set_name(Api& a, HWND c, const std::wstring& name)
{
    a.props->SetHwndPropStr(c, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, kPropName, name.c_str());
    COMBOBOXINFO ci = { sizeof ci };
    if (is_combo(c) && a.combo_info && a.combo_info(c, &ci)) {   // its text part and its list are named after it too
        a.props->SetHwndPropStr(c, static_cast<DWORD>(OBJID_CLIENT), 1, kPropName, name.c_str());
        if (ci.hwndList) a.props->SetHwndPropStr(ci.hwndList, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, kPropName, name.c_str());
    }
}
inline void clear_name(Api& a, HWND c)
{
    if (!::IsWindow(c)) return;
    MSAAPROPID p = kPropName;
    a.props->ClearHwndProps(c, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, &p, 1);
    COMBOBOXINFO ci = { sizeof ci };
    if (is_combo(c) && a.combo_info && a.combo_info(c, &ci)) {
        a.props->ClearHwndProps(c, static_cast<DWORD>(OBJID_CLIENT), 1, &p, 1);
        if (ci.hwndList) a.props->ClearHwndProps(ci.hwndList, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, &p, 1);
    }
}
inline bool answers_static(HWND c) { return (::SendMessageW(c, WM_GETDLGCODE, 0, 0) & DLGC_STATIC) != 0; }
// Windows' own label rule (oleacc), measured on the separate-label page (all 173 windows agree, the two hidden
// "Wait limit" controls included): a control other than a button or a text (a picture static such as a separator line counts; an
// empty text does not) gets its name from a label found by going back through
// the earlier windows in order: the first text (static) one is the label even when hidden; other hidden windows are passed over; a
// visible one that is a tab stop or starts a group ends the search (no name). Drawn labels are texts in that order, so a control
// whose search ends at a drawn label is named after it here; one whose search ends at a real text is named by Windows itself, as
// before. The result depends on what is hidden, so it runs again whenever a control of the view is shown or hidden.
inline void name_controls(HWND view)
{
    Api& a = api(true);
    if (!a.props) return;
    const std::vector<HWND> ks = kids(view);
    std::map<HWND, std::wstring> now;
    for (size_t i = 0; i < ks.size(); i++) {
        if (get(ks[i])) continue;
        wchar_t cls[16] = {};
        ::GetClassNameW(ks[i], cls, 16);
        const DWORD type = static_cast<DWORD>(::GetWindowLongW(ks[i], GWL_STYLE)) & SS_TYPEMASK;
        const bool text_kind = type == SS_LEFT || type == SS_CENTER || type == SS_RIGHT || type == SS_SIMPLE || type == SS_LEFTNOWORDWRAP;
        if (::lstrcmpiW(cls, L"Button") == 0 || (answers_static(ks[i]) && text_kind)) continue;   // named by their own words (even when empty)
        for (size_t j = i; j-- > 0;) {
            if (Label* l = get(ks[j])) { l->named = ks[i]; now[ks[i]] = strip(l->text, l->style); break; }
            if (answers_static(ks[j])) break;
            const LONG s = ::GetWindowLongW(ks[j], GWL_STYLE);
            if (!(s & WS_VISIBLE)) continue;
            if (s & (WS_TABSTOP | WS_GROUP)) break;
        }
    }
    std::map<HWND, std::wstring>& had = named_of_view()[view];
    for (std::map<HWND, std::wstring>::const_iterator it = had.begin(); it != had.end(); ++it)
        if (!now.count(it->first)) clear_name(a, it->first);
    for (std::map<HWND, std::wstring>::const_iterator it = now.begin(); it != now.end(); ++it) {
        std::map<HWND, std::wstring>::const_iterator h = had.find(it->first);
        if (h == had.end() || h->second != it->second) set_name(a, it->first, it->second);
    }
    had.swap(now);
}
// UI Automation notices (defined after namespace uia; nothing happens for a view no UI Automation client has asked)
inline void uia_children(HWND view);
inline void uia_name(HWND label, const std::wstring& was, const std::wstring& now);
inline void uia_added(HWND label);
// a real control's own window raises its UI Automation notices itself (ChildAdded when shown, measured), so nothing is
// added here; raised ChildrenInvalidated on the view as well, which Windows does not, and which reached MSAA screen
// readers as an extra EVENT_OBJECT_REORDER of an object they could not read
inline void visibility_changed(HWND control)   // a real control was shown or hidden: names of its view are worked out again
{
    const HWND v = ::GetParent(control);
    if (named_of_view().count(v)) name_controls(v);
}
inline void clear_names(HWND view)   // the view is closing: the names given are taken off (they are kept as window properties)
{
    auto it = named_of_view().find(view);
    if (it == named_of_view().end()) return;
    Api& a = api(false);
    if (a.props)
        for (std::map<HWND, std::wstring>::const_iterator c = it->second.begin(); c != it->second.end(); ++c) clear_name(a, c->first);
    named_of_view().erase(it);
}
inline void label_text_changed(HWND label, const std::wstring& was)
{
    Label* l = get(label);
    if (!l) return;
    Api& a = api(false);
    if (a.notify) { const int id = child_id(label); if (id) a.notify(EVENT_OBJECT_NAMECHANGE, l->parent, OBJID_CLIENT, id); }
    uia_name(label, strip(was, l->style), strip(l->text, l->style));   // Narrator
    if (l->named && a.props) name_controls(l->parent);   // every control named after this label gets the new words
}
// the same words set again: MSAA's NAMECHANGE only, as a STATIC window sends (UI Automation sends no Name change then,
// measured on the separate version, and no control's name changes)
inline void label_text_same(HWND label)
{
    Label* l = get(label);
    if (!l) return;
    Api& a = api(false);
    if (a.notify) { const int id = child_id(label); if (id) a.notify(EVENT_OBJECT_NAMECHANGE, l->parent, OBJID_CLIENT, id); }
}
// a drawn label was shown or hidden: the notices Windows raises when a STATIC window is (EVENT_OBJECT_SHOW / HIDE, here
// for the label's item of the view), and UI Automation's children of the view change (they are its visible children)
inline void label_shown(HWND label)
{
    Label* l = get(label);
    if (!l) return;
    Api& a = api(false);
    if (a.notify) { const int id = child_id(label); if (id) a.notify(l->visible ? EVENT_OBJECT_SHOW : EVENT_OBJECT_HIDE, l->parent, OBJID_CLIENT, id); }
    // UI Automation as for a separate label's window (measured: ChildAdded for the shown one, nothing when hidden)
    if (l->visible) uia_added(label);
}
inline void label_gone(HWND view)   // (its item is out of the list already, so the view's children are announced as reordered)
{
    Api& a = api(false);
    if (a.notify) a.notify(EVENT_OBJECT_REORDER, view, OBJID_CLIENT, CHILDID_SELF);
    uia_children(view);
}

// The view's accessible object: oleacc's own for the view itself; children are the view's kids() in order, a label as a text item
// (child number), a real control as its own window object.
class View : public IAccessible, public IOleWindow {
    LONG refs_ = 1;
    HWND view_;
    IAccessible* std_ = nullptr;
    int id(const VARIANT& v) const { return v.vt == VT_I4 ? v.lVal : v.vt == VT_EMPTY ? 0 : -1; }
    Label* label(const VARIANT& v, std::vector<HWND>* ks_out = nullptr) const
    {
        const int i = id(v);
        if (i < 1 || !::IsWindow(view_)) return nullptr;
        std::vector<HWND> ks = kids(view_);
        if (static_cast<size_t>(i) > ks.size()) return nullptr;
        if (ks_out) ks_out->swap(ks);
        return get(ks_out ? (*ks_out)[i - 1] : ks[i - 1]);
    }
    static HRESULT str(BSTR* out, const std::wstring& s) { *out = oa::bstr(s.c_str()); return *out ? S_OK : E_OUTOFMEMORY; }
    HRESULT child_var(const std::vector<HWND>& ks, size_t i, VARIANT* out) const
    {
        oa::vinit(out);
        if (get(ks[i])) { out->vt = VT_I4; out->lVal = static_cast<LONG>(i) + 1; return S_OK; }
        IDispatch* d = nullptr;
        if (api(false).from_window && SUCCEEDED(api(false).from_window(ks[i], static_cast<DWORD>(OBJID_WINDOW), kIidDispatch, reinterpret_cast<void**>(&d))) && d) { out->vt = VT_DISPATCH; out->pdispVal = d; return S_OK; }
        return S_FALSE;
    }
public:
    explicit View(HWND v) : view_(v) { if (api(true).std_object) api(true).std_object(v, OBJID_CLIENT, kIidAcc, reinterpret_cast<void**>(&std_)); }
    ~View() { if (std_) std_->Release(); }
    bool ok() const { return std_ != nullptr; }
    STDMETHODIMP QueryInterface(REFIID r, void** o) override
    {
        if (::IsEqualIID(r, kIidUnknown) || ::IsEqualIID(r, kIidDispatch) || ::IsEqualIID(r, kIidAcc)) *o = static_cast<IAccessible*>(this);
        else if (::IsEqualIID(r, kIidOleWindow)) *o = static_cast<IOleWindow*>(this);
        else { *o = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(::InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override { const LONG n = ::InterlockedDecrement(&refs_); if (!n) delete this; return static_cast<ULONG>(n); }
    STDMETHODIMP GetWindow(HWND* h) override { *h = view_; return S_OK; }
    STDMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
    STDMETHODIMP GetTypeInfoCount(UINT* n) override { *n = 0; return S_OK; }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }
    STDMETHODIMP get_accParent(IDispatch** p) override { return std_->get_accParent(p); }
    STDMETHODIMP get_accChildCount(long* n) override { *n = ::IsWindow(view_) ? static_cast<long>(kids(view_).size()) : 0; return S_OK; }
    STDMETHODIMP get_accChild(VARIANT v, IDispatch** p) override
    {
        *p = nullptr;
        const int i = id(v);
        if (!::IsWindow(view_)) return E_FAIL;
        const std::vector<HWND> ks = kids(view_);
        if (i < 1 || static_cast<size_t>(i) > ks.size()) return E_INVALIDARG;
        if (get(ks[i - 1])) return S_FALSE;   // a label: a simple item of this object
        return api(false).from_window ? api(false).from_window(ks[i - 1], static_cast<DWORD>(OBJID_WINDOW), kIidDispatch, reinterpret_cast<void**>(p)) : E_FAIL;
    }
    STDMETHODIMP get_accName(VARIANT v, BSTR* s) override { *s = nullptr; if (id(v) == 0) return std_->get_accName(v, s); Label* l = label(v); return l ? str(s, strip(l->text, l->style)) : E_INVALIDARG; }
    STDMETHODIMP get_accValue(VARIANT v, BSTR* s) override { *s = nullptr; if (id(v) == 0) return std_->get_accValue(v, s); return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP get_accDescription(VARIANT v, BSTR* s) override { *s = nullptr; if (id(v) == 0) return std_->get_accDescription(v, s); return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP get_accRole(VARIANT v, VARIANT* r) override
    {
        if (id(v) == 0) return std_->get_accRole(v, r);
        oa::vinit(r);
        if (!label(v)) return E_INVALIDARG;
        r->vt = VT_I4; r->lVal = ROLE_SYSTEM_STATICTEXT;
        return S_OK;
    }
    STDMETHODIMP get_accState(VARIANT v, VARIANT* r) override   // as oleacc gives a STATIC: read-only, and invisible while hidden
    {
        if (id(v) == 0) return std_->get_accState(v, r);
        oa::vinit(r);
        Label* l = label(v);
        if (!l) return E_INVALIDARG;
        r->vt = VT_I4; r->lVal = STATE_SYSTEM_READONLY | (l->visible && ::IsWindowVisible(view_) ? 0 : STATE_SYSTEM_INVISIBLE);
        return S_OK;
    }
    STDMETHODIMP get_accHelp(VARIANT v, BSTR* s) override { *s = nullptr; if (id(v) == 0) return std_->get_accHelp(v, s); return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP get_accHelpTopic(BSTR* f, VARIANT v, long* t) override { if (id(v) == 0) return std_->get_accHelpTopic(f, v, t); *f = nullptr; *t = 0; return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP get_accKeyboardShortcut(VARIANT v, BSTR* s) override { *s = nullptr; if (id(v) == 0) return std_->get_accKeyboardShortcut(v, s); return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP get_accFocus(VARIANT* r) override { return std_->get_accFocus(r); }
    STDMETHODIMP get_accSelection(VARIANT* r) override { return std_->get_accSelection(r); }
    STDMETHODIMP get_accDefaultAction(VARIANT v, BSTR* s) override { *s = nullptr; if (id(v) == 0) return std_->get_accDefaultAction(v, s); return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP accSelect(long f, VARIANT v) override { if (id(v) == 0) return std_->accSelect(f, v); return label(v) ? S_FALSE : E_INVALIDARG; }
    STDMETHODIMP accLocation(long* x, long* y, long* w, long* h, VARIANT v) override
    {
        if (id(v) == 0) return std_->accLocation(x, y, w, h, v);
        Label* l = label(v);
        if (!l) return E_INVALIDARG;
        RECT r = l->r;
        ::MapWindowPoints(l->parent, nullptr, reinterpret_cast<POINT*>(&r), 2);
        *x = r.left; *y = r.top; *w = r.right - r.left; *h = r.bottom - r.top;
        return S_OK;
    }
    STDMETHODIMP accNavigate(long dir, VARIANT start, VARIANT* end) override
    {
        oa::vinit(end);
        if (!::IsWindow(view_)) return E_FAIL;
        const std::vector<HWND> ks = kids(view_);
        const int i = id(start);
        if (i == 0) {
            if (dir == NAVDIR_FIRSTCHILD) return ks.empty() ? S_FALSE : child_var(ks, 0, end);
            if (dir == NAVDIR_LASTCHILD) return ks.empty() ? S_FALSE : child_var(ks, ks.size() - 1, end);
            return std_->accNavigate(dir, start, end);
        }
        if (i < 1 || static_cast<size_t>(i) > ks.size()) return E_INVALIDARG;
        if (dir == NAVDIR_NEXT || dir == NAVDIR_DOWN) return static_cast<size_t>(i) < ks.size() ? child_var(ks, static_cast<size_t>(i), end) : S_FALSE;
        if (dir == NAVDIR_PREVIOUS || dir == NAVDIR_UP) return i > 1 ? child_var(ks, static_cast<size_t>(i) - 2, end) : S_FALSE;
        return S_FALSE;
    }
    STDMETHODIMP accHitTest(long x, long y, VARIANT* r) override
    {
        if (::IsWindow(view_)) {
            POINT pt = { x, y };
            ::ScreenToClient(view_, &pt);
            const std::vector<HWND> ks = kids(view_);
            for (size_t i = 0; i < ks.size(); i++)
                if (Label* l = get(ks[i]))
                    if (l->visible && ::PtInRect(&l->r, pt)) { oa::vinit(r); r->vt = VT_I4; r->lVal = static_cast<LONG>(i) + 1; return S_OK; }
        }
        return std_->accHitTest(x, y, r);
    }
    STDMETHODIMP accDoDefaultAction(VARIANT v) override { if (id(v) == 0) return std_->accDoDefaultAction(v); return label(v) ? DISP_E_MEMBERNOTFOUND : E_INVALIDARG; }
    STDMETHODIMP put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
    STDMETHODIMP put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }
};
// WM_GETOBJECT for the view's client part (0: let Windows answer)
inline LRESULT answer(HWND view, WPARAM w)
{
    Api& a = api(true);
    if (!a.lresult) return 0;
    View* v = new View(view);
    const LRESULT r = v->ok() ? a.lresult(kIidAcc, w, static_cast<IAccessible*>(v)) : 0;
    v->Release();
    return r;
}

// ---- UI Automation (Narrator, and programs that use UI Automation). Without this, Windows' UI Automation built the
// view's children from its real child windows first and put the labels it got from View (MSAA) after them all, so Narrator read the
// labels out of place. The view now answers UI Automation itself: a fragment root whose children are the view's visible children in
// creation order (kids(), as Windows lists separate windows): a drawn label as a Text element, a real control as an override element
// for its window (IRawElementProviderHwndOverride, ProviderOptions_OverrideProvider, named by NativeWindowHandle; no host provider,
// which looped and closed the player when tried), so Windows gives that control everything it gave before (name, type, children)
// and only its place comes from here. Measured (acc-dump, native): the same 183 items in the separate version's order, except that
// the view's own scroll bar comes first among its children instead of last (Windows puts a window's frame parts before a provider's
// children); .NET UI Automation lists the labels too, as Text where it calls a separate label Pane.
#if MIDIBN_VL_UIA
namespace uia {
struct Api {
    LRESULT(WINAPI* ret)(HWND, WPARAM, LPARAM, IRawElementProviderSimple*) = nullptr;
    HRESULT(WINAPI* host)(HWND, IRawElementProviderSimple**) = nullptr;
    HRESULT(WINAPI* prop_event)(IRawElementProviderSimple*, PROPERTYID, VARIANT, VARIANT) = nullptr;
    HRESULT(WINAPI* struct_event)(IRawElementProviderSimple*, StructureChangeType, int*, int) = nullptr;
    BOOL(WINAPI* listening)() = nullptr;
    bool loaded = false;
};
// load: only when a UI Automation client has asked (WM_GETOBJECT with UiaRootObjectId); until then nothing is loaded
inline Api& api(bool load)
{
    static Api a;
    if (load && !a.loaded) {
        a.loaded = true;
        (void)::CoInitialize(nullptr);   // this thread's COM, for kOwnThread (as acc::api; a thread already set up stays as it is)
        const HMODULE m = ::LoadLibraryW(L"uiautomationcore.dll");
        proc(a.ret, m, "UiaReturnRawElementProvider");
        proc(a.host, m, "UiaHostProviderFromHwnd");
        proc(a.prop_event, m, "UiaRaiseAutomationPropertyChangedEvent");
        proc(a.struct_event, m, "UiaRaiseStructureChangedEvent");
        proc(a.listening, m, "UiaClientsAreListening");
    }
    return a;
}
// the children UI Automation lists: visible ones only (Windows leaves hidden child windows out), in creation order
inline std::vector<HWND> shown(HWND view)
{
    std::vector<HWND> o;
    if (!::IsWindow(view)) return o;
    for (HWND k : kids(view)) {
        if (Label* l = get(k)) { if (l->visible) o.push_back(k); }
        else if (::GetWindowLongW(k, GWL_STYLE) & WS_VISIBLE) o.push_back(k);
    }
    return o;
}
// ProviderOptions_UseComThreading (older headers have no name for it): Windows calls the elements below on the window's own
// thread. Without it the questions came on another thread, which read the list of labels while the window could be changing it.
constexpr int kOwnThread = 0x20;
// one element: the view itself (h == nullptr, the fragment root), a drawn label, or a real control (stands for its window)
class Node : public IRawElementProviderSimple, public IRawElementProviderFragment, public IRawElementProviderFragmentRoot, public IRawElementProviderHwndOverride {
    LONG refs_ = 1;
    HWND view_, h_;
    Label* label() const { Label* l = h_ ? get(h_) : nullptr; return l && l->parent == view_ ? l : nullptr; }
    static HRESULT out(Node* n, IRawElementProviderFragment** p) { *p = n; return S_OK; }
public:
    Node(HWND view, HWND h) : view_(view), h_(h) {}
    STDMETHODIMP QueryInterface(REFIID r, void** o) override
    {
        if (::IsEqualIID(r, __uuidof(IUnknown)) || ::IsEqualIID(r, __uuidof(IRawElementProviderSimple))) *o = static_cast<IRawElementProviderSimple*>(this);
        else if (::IsEqualIID(r, __uuidof(IRawElementProviderFragment))) *o = static_cast<IRawElementProviderFragment*>(this);
        else if (!h_ && ::IsEqualIID(r, __uuidof(IRawElementProviderFragmentRoot))) *o = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (!h_ && ::IsEqualIID(r, __uuidof(IRawElementProviderHwndOverride))) *o = static_cast<IRawElementProviderHwndOverride*>(this);
        else { *o = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(::InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override { const LONG n = ::InterlockedDecrement(&refs_); if (!n) delete this; return static_cast<ULONG>(n); }
    // IRawElementProviderSimple
    bool window() const { return h_ && !get(h_); }   // stands for a real child window
    STDMETHODIMP get_ProviderOptions(ProviderOptions* o) override { *o = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | kOwnThread | (window() ? ProviderOptions_OverrideProvider : 0)); return S_OK; }
    STDMETHODIMP GetPatternProvider(PATTERNID, IUnknown** p) override { *p = nullptr; return S_OK; }
    STDMETHODIMP GetPropertyValue(PROPERTYID id, VARIANT* v) override   // a label as Windows gives a separate text (STATIC) window
    {
        oa::vinit(v);
        if (!h_) return S_OK;   // the view: its window's own
        if (window()) {   // a real control: only which window it is; everything else is the window's own
            if (!::IsWindow(h_)) return UIA_E_ELEMENTNOTAVAILABLE;
            if (id == UIA_NativeWindowHandlePropertyId) { v->vt = VT_I4; v->lVal = static_cast<LONG>(reinterpret_cast<INT_PTR>(h_)); }
            return S_OK;
        }
        const Label* l = label();
        if (!l) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (id) {
        case UIA_ControlTypePropertyId: v->vt = VT_I4; v->lVal = UIA_TextControlTypeId; break;
        case UIA_NamePropertyId: v->vt = VT_BSTR; v->bstrVal = oa::bstr(strip(l->text, l->style).c_str()); break;
        // as Narrator's own reading of a separate label: enabled even when greyed (measured: a greyed separate label's window is
        // "unavailable" in MSAA, but native UI Automation reports its text enabled, so Narrator never said "unavailable" for it)
        case UIA_IsEnabledPropertyId: v->vt = VT_BOOL; v->boolVal = VARIANT_TRUE; break;
        case UIA_IsKeyboardFocusablePropertyId: case UIA_HasKeyboardFocusPropertyId: v->vt = VT_BOOL; v->boolVal = VARIANT_FALSE; break;
        case UIA_IsControlElementPropertyId: case UIA_IsContentElementPropertyId: v->vt = VT_BOOL; v->boolVal = VARIANT_TRUE; break;
        case UIA_IsOffscreenPropertyId: {
            RECT c = {}, x = {};
            ::GetClientRect(view_, &c);
            v->vt = VT_BOOL; v->boolVal = l->visible && ::IsWindowVisible(view_) && ::IntersectRect(&x, &c, &l->r) ? VARIANT_FALSE : VARIANT_TRUE;
            break;
        }
        case UIA_ClassNamePropertyId: v->vt = VT_BSTR; v->bstrVal = oa::bstr(L"Static"); break;
        case UIA_FrameworkIdPropertyId: v->vt = VT_BSTR; v->bstrVal = oa::bstr(L"Win32"); break;
        case UIA_ProcessIdPropertyId: v->vt = VT_I4; v->lVal = static_cast<LONG>(::GetCurrentProcessId()); break;
        default: break;
        }
        return S_OK;
    }
    STDMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** p) override
    {
        *p = nullptr;
        if (h_) return S_OK;   // a drawn label has no window; a real control's window is named by NativeWindowHandle (override)
        Api& a = api(false);
        return a.host ? a.host(h_ ? h_ : view_, p) : S_OK;
    }
    // IRawElementProviderFragment
    STDMETHODIMP Navigate(NavigateDirection d, IRawElementProviderFragment** p) override
    {
        *p = nullptr;
        if (!h_) {   // the view: its first and last children (its parent and siblings come from its window)
            if (d != NavigateDirection_FirstChild && d != NavigateDirection_LastChild) return S_OK;
            const std::vector<HWND> ks = shown(view_);
            if (ks.empty()) return S_OK;
            return out(new Node(view_, d == NavigateDirection_FirstChild ? ks.front() : ks.back()), p);
        }
        if (d == NavigateDirection_Parent) return out(new Node(view_, nullptr), p);
        if (d != NavigateDirection_NextSibling && d != NavigateDirection_PreviousSibling) return S_OK;   // (a label has no children; a control's come from its window)
        const std::vector<HWND> ks = shown(view_);
        for (size_t i = 0; i < ks.size(); i++)
            if (ks[i] == h_) {
                if (d == NavigateDirection_NextSibling && i + 1 < ks.size()) return out(new Node(view_, ks[i + 1]), p);
                if (d == NavigateDirection_PreviousSibling && i > 0) return out(new Node(view_, ks[i - 1]), p);
                return S_OK;
            }
        return S_OK;
    }
    STDMETHODIMP GetRuntimeId(SAFEARRAY** r) override
    {
        *r = nullptr;
        if (!h_ || !get(h_)) return S_OK;   // a window's element: Windows makes its id from the window
        const oa::Api& o = oa::api();   // looked up at run time (see oa)
        SAFEARRAY* s = o.vector && o.put ? o.vector(VT_I4, 0, 2) : nullptr;
        if (!s) return E_OUTOFMEMORY;
        LONG i = 0, v = UiaAppendRuntimeId;
        o.put(s, &i, &v);
        i = 1; v = static_cast<LONG>(reinterpret_cast<INT_PTR>(h_) - kBase);
        o.put(s, &i, &v);
        *r = s;
        return S_OK;
    }
    STDMETHODIMP get_BoundingRectangle(UiaRect* r) override
    {
        *r = UiaRect();
        const Label* l = label();
        if (!l || !l->visible) return S_OK;   // a window's element: its window gives the place
        RECT x = l->r;
        ::MapWindowPoints(view_, nullptr, reinterpret_cast<POINT*>(&x), 2);
        r->left = x.left; r->top = x.top; r->width = x.right - x.left; r->height = x.bottom - x.top;
        return S_OK;
    }
    STDMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    STDMETHODIMP SetFocus() override { return S_OK; }
    STDMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** p) override { *p = new Node(view_, nullptr); return S_OK; }
    // IRawElementProviderFragmentRoot (the view): a point on a drawn label is that label; anything else is the view (real controls
    // are found by their windows before the view is asked)
    STDMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** p) override
    {
        *p = nullptr;
        POINT pt = { static_cast<LONG>(x), static_cast<LONG>(y) };
        ::ScreenToClient(view_, &pt);
        for (HWND k : shown(view_))
            if (const Label* l = get(k))
                if (::PtInRect(&l->r, pt)) return out(new Node(view_, k), p);
        return S_OK;
    }
    STDMETHODIMP GetFocus(IRawElementProviderFragment** p) override { *p = nullptr; return S_OK; }   // (focus is always on a real window)
    // IRawElementProviderHwndOverride (the view): Windows asks for each child window of the view; the answer places it among the
    // labels (its parent and siblings come from this fragment) instead of listing all child windows before them
    STDMETHODIMP GetOverrideProviderForHwnd(HWND child, IRawElementProviderSimple** p) override
    {
        *p = nullptr;
        if (h_ || ::GetParent(child) != view_) return S_OK;
        *p = static_cast<IRawElementProviderSimple*>(new Node(view_, child));
        return S_OK;
    }
};
// the views that answered a UI Automation client (WM_GETOBJECT with UiaRootObjectId) and are still open; only these
// raise UI Automation notices (a view no client asked about has no provider a notice could come from)
inline std::vector<HWND>& served() { static std::vector<HWND> v; return v; }
inline bool is_served(HWND view) { for (HWND v : served()) if (v == view) return true; return false; }
// the view's children changed (a label or control shown or hidden): clients that listen re-read them
inline void children_changed(HWND view)
{
    Api& a = api(false);
    if (!is_served(view) || !a.struct_event || !a.listening || !a.listening()) return;
    Node* n = new Node(view, nullptr);
    int id[2] = { UiaAppendRuntimeId, 0 };
    a.struct_event(n, StructureChangeType_ChildrenInvalidated, id, 0);
    n->Release();
}
inline void name_changed(HWND label, const std::wstring& was, const std::wstring& now)
{
    Api& a = api(false);
    const Label* l = get(label);
    if (!l || was == now || !is_served(l->parent) || !a.prop_event || !a.listening || !a.listening()) return;
    Node* n = new Node(l->parent, label);
    VARIANT o, w;
    o.vt = VT_BSTR; o.bstrVal = oa::bstr(was.c_str());
    w.vt = VT_BSTR; w.bstrVal = oa::bstr(now.c_str());
    a.prop_event(n, UIA_NamePropertyId, o, w);
    oa::vclear(&o); oa::vclear(&w);
    n->Release();
}
// a drawn label was shown: ChildAdded from the label itself, with its runtime id (as Windows raises for a window shown).
// Windows also hands this notice to MSAA clients, as EVENT_OBJECT_SHOW of the view with object id 1 and child 0 (shown by a
// test build whose view passed WM_GETOBJECT with a positive id on to UiaReturnRawElementProvider: it then read as this label). The view
// does not answer that id, so MSAA clients cannot read it and the notices they can read match the separate version's one for one;
// answered, they would get a second SHOW of the label.
inline void added(HWND label)
{
    Api& a = api(false);
    const Label* l = get(label);
    if (!l || !is_served(l->parent) || !a.struct_event || !a.listening || !a.listening()) return;
    Node* n = new Node(l->parent, label);
    int id[2] = { UiaAppendRuntimeId, static_cast<int>(reinterpret_cast<INT_PTR>(label) - kBase) };
    a.struct_event(n, StructureChangeType_ChildAdded, id, 2);
    n->Release();
}
} // namespace uia
#endif
inline void uia_children(HWND view)
{
#if MIDIBN_VL_UIA
    uia::children_changed(view);
#else
    (void)view;
#endif
}
inline void uia_name(HWND label, const std::wstring& was, const std::wstring& now)
{
#if MIDIBN_VL_UIA
    uia::name_changed(label, was, now);
#else
    (void)label; (void)was; (void)now;
#endif
}
inline void uia_added(HWND label)
{
#if MIDIBN_VL_UIA
    uia::added(label);
#else
    (void)label;
#endif
}
// WM_GETOBJECT with UiaRootObjectId (0: let Windows answer); WM_DESTROY: answer_uia(view, 0, 0) lets go of what clients still hold
inline LRESULT answer_uia(HWND view, WPARAM w, LPARAM l)
{
#if MIDIBN_VL_UIA
    if (!l) { std::vector<HWND>& s = uia::served(); for (size_t i = s.size(); i-- > 0;) if (s[i] == view) s.erase(s.begin() + static_cast<std::ptrdiff_t>(i)); }
    uia::Api& a = uia::api(l != 0);
    if (!a.ret) return 0;
    if (!l) { a.ret(view, 0, 0, nullptr); return 0; }
    if (!uia::is_served(view)) uia::served().push_back(view);
    uia::Node* n = new uia::Node(view, nullptr);
    const LRESULT r = a.ret(view, w, l, n);
    n->Release();
    return r;
#else
    (void)view; (void)w; (void)l;
    return 0;
#endif
}
} // namespace acc

} // namespace vl

// The macro list: every file that makes or moves window labels redirects these calls (a real handle goes straight to Windows).

} // namespace win32
} // namespace midibn

// (the macros themselves; included after windows.h and every header that declares these names)
#define SetWindowTextW ::midibn::win32::vl::SetWindowTextW
#define GetWindowTextW ::midibn::win32::vl::GetWindowTextW
#define GetWindowTextLengthW ::midibn::win32::vl::GetWindowTextLengthW
#define EnableWindow ::midibn::win32::vl::EnableWindow
#define IsWindowEnabled ::midibn::win32::vl::IsWindowEnabled
#define ShowWindow ::midibn::win32::vl::ShowWindow
#define IsWindowVisible ::midibn::win32::vl::IsWindowVisible
#define IsWindow ::midibn::win32::vl::IsWindow
#define GetParent ::midibn::win32::vl::GetParent
#define IsChild ::midibn::win32::vl::IsChild
#define GetDlgCtrlID ::midibn::win32::vl::GetDlgCtrlID
#define GetClassNameW ::midibn::win32::vl::GetClassNameW
#define GetWindowRect ::midibn::win32::vl::GetWindowRect
#define GetClientRect ::midibn::win32::vl::GetClientRect
#define SetWindowPos ::midibn::win32::vl::SetWindowPos
#define MoveWindow ::midibn::win32::vl::MoveWindow
#define GetWindowLongW ::midibn::win32::vl::GetWindowLongW
#define SetWindowLongW ::midibn::win32::vl::SetWindowLongW
#define InvalidateRect ::midibn::win32::vl::InvalidateRect
#define DestroyWindow ::midibn::win32::vl::DestroyWindow
#define SendMessageW ::midibn::win32::vl::SendMessageW
// commctrl.h's control macros (TabCtrl_AdjustRect and the like, used by the FM page) send through SNDMSG, which is
// "::SendMessage"; with the line above that became "::::midibn::..." and did not compile. The same call without the leading "::" (the
// redirect hands every real window to the real SendMessageW).
#undef SNDMSG
#define SNDMSG SendMessage
