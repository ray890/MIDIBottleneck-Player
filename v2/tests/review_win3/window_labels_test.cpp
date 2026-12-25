// labels the window draws itself (vlabels.h):
//   1. a label painted by another window (the FM window's statistics lines, painted by the tab control) that is moved: that window repaints
//      the old and the new place;
//   2. the grey copy of a font: a new font given an old font's handle gets a copy of its own size;
//   3. a screen reader's questions about a label are answered by the window's own thread (they read the list that thread changes).
// Run it on the hidden desktop.   window_labels_test            exit 0 = pass, 1 = fail, 2 = could not run
//   window_labels_test ask <window> <event 1> <event 2>  (started by the test itself: the asking program)
#include REVIEW_LABELS
// (here a call without "vl::" is Windows' own)
#undef SetWindowTextW
#undef SetWindowPos
#undef ShowWindow
#undef DestroyWindow
#undef InvalidateRect
#include <cstdlib>
#include <cwchar>
using namespace midibn::win32;

namespace {
int g_checks = 0, g_failed = 0;
bool g_error = false;
void check(bool ok, const char* what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); }
void cannot(const char* what) { g_error = true; std::printf("ERROR %s\n", what); }
const DWORD kBusyMs = 2000;

LRESULT CALLBACK view_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_GETOBJECT && static_cast<LONG>(l) == -25) { if (const LRESULT r = vl::acc::answer_uia(h, w, l)) return r; }   // as synth_form.cpp
    if (m == WM_DESTROY) vl::acc::answer_uia(h, 0, 0);
    return ::DefWindowProcW(h, m, w, l);
}
HWND make_view(HWND parent)
{
    WNDCLASSW c = {};
    c.lpfnWndProc = view_proc; c.hInstance = ::GetModuleHandleW(nullptr); c.lpszClassName = L"RevLabels"; c.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    ::RegisterClassW(&c);
    return ::CreateWindowExW(0, L"RevLabels", L"labels", (parent ? WS_CHILD : WS_OVERLAPPEDWINDOW) | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 400, 300, parent, nullptr, c.hInstance, nullptr);
}
bool waits_for_paint(HWND h, const RECT& r)   // the whole of r is to be painted again
{
    HRGN u = ::CreateRectRgn(0, 0, 0, 0), want = ::CreateRectRgnIndirect(&r), left = ::CreateRectRgn(0, 0, 0, 0);
    ::GetUpdateRgn(h, u, FALSE);
    const bool all = ::CombineRgn(left, want, u, RGN_DIFF) == NULLREGION;
    ::DeleteObject(u); ::DeleteObject(want); ::DeleteObject(left);
    return all;
}
void validate(HWND a, HWND b) { ::ValidateRect(a, nullptr); ::ValidateRect(b, nullptr); }

void moved_label()
{
    HWND form = make_view(nullptr), tab = form ? make_view(form) : nullptr;
    if (!tab) { cannot("no window"); return; }
    ::ShowWindow(form, SW_SHOWNOACTIVATE);
    vl::set_painter(form, tab);
    const RECT was = { 20, 20, 220, 40 }, now = { 20, 80, 220, 100 }, far_away = { 20, 180, 220, 200 };
    HWND l = vl::make(form, L"Sound gaps: 0", SS_LEFT, was.left, was.top, 200, 20, nullptr);
    validate(form, tab);
    vl::SetWindowTextW(l, L"Sound gaps: 1");
    if (!waits_for_paint(tab, was)) { cannot("a changed text is not repainted either: the check itself is wrong"); }
    validate(form, tab);
    if (waits_for_paint(tab, was)) { cannot("the window still waits for paint after it was told not to"); }
    vl::SetWindowPos(l, nullptr, now.left, now.top, 200, 20, SWP_NOZORDER | SWP_NOACTIVATE);
    check(waits_for_paint(tab, was), "a moved label: the window that paints it clears the old place");
    check(waits_for_paint(tab, now), "a moved label: the window that paints it draws the new place");
    check(!waits_for_paint(tab, far_away), "a moved label: the rest is left alone");
    vl::set_painter(form, nullptr);
    validate(form, tab);
    vl::SetWindowPos(l, nullptr, was.left, was.top, 200, 20, SWP_NOZORDER | SWP_NOACTIVATE);
    ::DestroyWindow(tab);
    check(waits_for_paint(form, now) && waits_for_paint(form, was), "a label its own window paints: both places");
    vl::release(form);
    ::DestroyWindow(form);
}

HFONT font_of(int height) { return ::CreateFontW(-height, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Tahoma"); }
long height_of(HFONT f) { LOGFONTW lf = {}; return ::GetObjectW(f, sizeof lf, &lf) ? lf.lfHeight : 0; }
void grey_copy()
{
    int again = 0, wrong = 0, before = 0;
    for (int i = 0; i < 400; i++) {
        HFONT a = font_of(11);
        if (height_of(vl::grey_font(a)) != -11) before++;
        ::DeleteObject(a);
        HFONT b = font_of(22);
        if (b == a) { again++; if (height_of(vl::grey_font(b)) != -22) wrong++; }
        ::DeleteObject(b);
    }
    std::printf("     the same handle came back %d times of 400, wrong size %d times\n", again, wrong);
    if (!again) {   // Windows numbers its handles anew each time; only its counter's round trip (256 uses) brings one back
        std::map<HFONT, int> seen;
        for (int i = 0; i < 200000 && again < 50; i++) {
            const int h = 9 + i % 24;
            HFONT f = font_of(h);
            const std::map<HFONT, int>::iterator s = seen.find(f);
            if (s != seen.end() && s->second != h) { again++; }
            seen[f] = h;
            if (height_of(vl::grey_font(f)) != -h) wrong++;
            ::DeleteObject(f);
        }
        std::printf("     over more fonts: a handle came back with another size %d times, wrong size %d times\n", again, wrong);
    }
    if (!again) { cannot("Windows never gave a handle twice"); return; }
    check(wrong == 0 && before == 0, "the grey copy of a font has that font's size, also when its handle was another font's");
    HFONT keep = font_of(15);
    check(vl::grey_font(keep) == vl::grey_font(keep) && vl::grey_font(keep) != keep, "the copy is kept, not made for every painting");
    ::DeleteObject(keep);
}

void pump(HANDLE until, DWORD ms)
{
    const DWORD end = ::GetTickCount() + ms;
    for (;;) {
        const LONG left = static_cast<LONG>(end - ::GetTickCount());
        if (left <= 0) return;
        if (::MsgWaitForMultipleObjects(1, &until, FALSE, static_cast<DWORD>(left), QS_ALLINPUT) == WAIT_OBJECT_0) return;
        MSG m;
        while (::PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { ::TranslateMessage(&m); ::DispatchMessageW(&m); }
    }
}
const wchar_t kWords[] = L"Voices playing: 12";
#if MIDIBN_VL_UIA
int ask(wchar_t** a)   // the screen reader's part: exit 0 waited for the window's thread, 1 answered while that thread was busy, 2 could not run
{
    const HWND w = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(a[2])));
    const HANDLE found = reinterpret_cast<HANDLE>(static_cast<INT_PTR>(_wtoi64(a[3]))), busy = reinterpret_cast<HANDLE>(static_cast<INT_PTR>(_wtoi64(a[4])));
    ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* u = nullptr;
    IUIAutomationElement *e = nullptr, *l = nullptr;
    IUIAutomationCondition* c = nullptr;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), reinterpret_cast<void**>(&u))) || !u) return 2;
    if (FAILED(u->ElementFromHandle(w, &e)) || !e) return 3;
    VARIANT v;
    v.vt = VT_BSTR; v.bstrVal = ::SysAllocString(kWords);
    if (FAILED(u->CreatePropertyCondition(UIA_NamePropertyId, v, &c)) || !c) return 4;
    if (FAILED(e->FindFirst(TreeScope_Children, c, &l)) || !l) return 5;
    ::SetEvent(found);
    if (::WaitForSingleObject(busy, 20000) != WAIT_OBJECT_0) return 6;
    const DWORD t = ::GetTickCount();
    BSTR n = nullptr;
    const HRESULT hr = l->get_CurrentName(&n);
    const DWORD took = ::GetTickCount() - t;
    std::printf("     the name came after %lu ms, the window's thread was busy for %lu ms\n", took, kBusyMs);
    if (FAILED(hr) || !n || std::wcscmp(n, kWords) != 0) return 7;
    return took >= kBusyMs / 2 ? 0 : 1;
}
void own_thread()
{
    HWND view = make_view(nullptr);
    if (!view) { cannot("no window"); return; }
    vl::make(view, L"First line", SS_LEFT, 10, 10, 200, 20, nullptr);
    vl::make(view, kWords, SS_LEFT, 10, 40, 200, 20, nullptr);
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    HANDLE found = ::CreateEventW(&sa, TRUE, FALSE, nullptr), busy = ::CreateEventW(&sa, TRUE, FALSE, nullptr);
    wchar_t me[MAX_PATH] = {}, line[MAX_PATH + 100];
    ::GetModuleFileNameW(nullptr, me, MAX_PATH);
    std::swprintf(line, MAX_PATH + 100, L"\"%ls\" ask %lld %lld %lld", me, static_cast<long long>(reinterpret_cast<INT_PTR>(view)), static_cast<long long>(reinterpret_cast<INT_PTR>(found)), static_cast<long long>(reinterpret_cast<INT_PTR>(busy)));
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    std::fflush(stdout);
    if (!::CreateProcessW(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) { cannot("the asking program did not start"); return; }
    pump(found, 30000);
    DWORD code = 99;
    if (::WaitForSingleObject(found, 0) == WAIT_OBJECT_0) {
        ::SetEvent(busy);
        ::Sleep(kBusyMs);   // the window's thread is busy: whoever answers now is another thread
    }
    pump(pi.hProcess, 30000);
    ::GetExitCodeProcess(pi.hProcess, &code);
    if (code == STILL_ACTIVE) { ::TerminateProcess(pi.hProcess, 9); cannot("the asking program did not end"); }
    else if (code > 1) { std::printf("ERROR the asking program could not ask (step %lu)\n", code); g_error = true; }
    else check(code == 0, "a screen reader's question is answered by the window's own thread");
    ::CloseHandle(pi.hProcess); ::CloseHandle(pi.hThread);
    ::DestroyWindow(view);
}
#endif
} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if MIDIBN_VL_UIA
    if (argc == 5 && std::wcscmp(argv[1], L"ask") == 0) return ask(argv);
#endif
    if (argc != 1) { std::printf("ERROR: no arguments\n"); return 2; }
    moved_label();
    grey_copy();
#if MIDIBN_VL_UIA
    own_thread();
#else
    cannot("built without UI Automation");
#endif
    std::printf("%d checks, %d failed%s\n", g_checks, g_failed, g_error ? ", could not run all" : "");
    return g_error ? 2 : g_failed ? 1 : 0;
}
