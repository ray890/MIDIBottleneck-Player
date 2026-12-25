// the soundfonts' report in the BASSMIDI window is written into its label once, however long it is (from 1,023 characters
// on it was written again at every refresh, so it flickered). No sound and no BASS: the report's text is set directly.
#include REVIEW_PRIVATE
#include <cstdio>
using namespace midibn;

// the report is a private member; this reaches it without changing the class
template <class Tag, typename Tag::type Member> struct Reach { friend typename Tag::type reach(Tag) { return Member; } };
struct ReportTag { typedef std::string synths::BassMidiWinOutput::*type; friend type reach(ReportTag); };
template struct Reach<ReportTag, &synths::BassMidiWinOutput::font_report_>;

static int g_writes = 0;
static WNDPROC g_label = nullptr;
static LRESULT CALLBACK counting(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if (m == WM_SETTEXT) ++g_writes;
    return CallWindowProcW(g_label, w, m, a, b);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    HWND top = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 400, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND label = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 400, 100, top, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!top || !label) { std::puts("ERROR: no window"); return 2; }
    g_label = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(label, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&counting)));
    win32::BassFigures figures;
    figures.report = label;
    std::vector<win32::PanelFigureRow> rows(static_cast<size_t>(figures.count()));
    int failed = 0;
    const size_t lengths[] = { 0, 200, 1022, 1023, 1024, 5000 };
    for (size_t n : lengths) {
        std::string text;
        while (text.size() < n) text += "D:\\Soundfonts\\A piano.sf2: loaded\n";
        text.resize(n);
        win32::bass().*reach(ReportTag()) = text;
        g_writes = 0;
        for (int i = 0; i < 20; ++i) figures.read(rows, 0);
        const int shown = GetWindowTextLengthW(label);
        const bool ok = g_writes == 1 && (n == 0 ? shown > 0 : shown == static_cast<int>(n));
        std::printf("%s a report of %u characters: written %d times in 20 refreshes, %d characters shown\n", ok ? "ok  " : "FAIL", static_cast<unsigned>(n), g_writes, shown);
        if (!ok) ++failed;
    }
    DestroyWindow(top);
    std::printf("%d of 6 failed\n", failed);
    return failed ? 1 : 0;
}
