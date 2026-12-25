// the BASSMIDI window: a sound buffer under 20 ms typed before and after ADVANCED, a sound device that refuses while ADVANCED
// is ticked, and an "&" in a line of text (a file name may hold one). No sound, no BASS, no device: a made-up device that always refuses
// takes the real one's place. Run it on the hidden desktop.
//   synth_private_page_test            exit 0 = pass, 1 = fail, 2 = could not run
#include REVIEW_PRIVATE
#include "vlabels.h"
#include <cstdio>
using namespace midibn;
using namespace midibn::win32;

// two private members; this reaches them without changing the class
template <class Tag, typename Tag::type Member> struct Reach { friend typename Tag::type reach(Tag) { return Member; } };
struct OpenTag { typedef std::atomic<bool> synths::BassMidiWinOutput::*type; friend type reach(OpenTag); };
template struct Reach<OpenTag, &synths::BassMidiWinOutput::open_>;

namespace {
int g_checks = 0, g_failed = 0, g_tried = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); }

class Refusing : public synths::WasapiStream {
public:
    bool open(int, bool, int, Opened&, std::string& error, std::string&) override { ++g_tried; error = "The made-up device refuses."; return false; }
    bool wait(uint32_t) override { return false; }
    long padding(uint32_t&) override { return -1; }
    long get_buffer(uint32_t, uint8_t*&) override { return -1; }
    long release_buffer(uint32_t) override { return -1; }
    long start() override { return -1; }
    void stop() override {}
};
std::vector<unsigned char> picture(HWND w)
{
    RECT r;
    GetClientRect(w, &r);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = r.right; bi.bmiHeader.biHeight = -r.bottom; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC s = GetDC(nullptr), m = CreateCompatibleDC(s);
    HBITMAP b = CreateDIBSection(s, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<unsigned char> out;
    if (b) {
        HGDIOBJ old = SelectObject(m, b);
        if (PrintWindow(w, m, PW_CLIENTONLY)) { GdiFlush(); out.assign(static_cast<unsigned char*>(bits), static_cast<unsigned char*>(bits) + static_cast<size_t>(r.right) * r.bottom * 4); }
        SelectObject(m, old);
        DeleteObject(b);
    }
    DeleteDC(m); ReleaseDC(nullptr, s);
    return out;
}
} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&cc);
    ui::UiContext ctx;
    BassHost host;
    SonivoxPanel panel(host, &ctx);
    BassHost::g_panel_for_status = &panel;
    std::string err;
    bass().set_advanced(false);
    bass().set_buffer_ms(40, err);
    panel.open(nullptr);
    const HWND box = host.buffer_box(), tick = host.advanced_box();
    if (!box || !tick) { std::printf("ERROR: the Sound buffer box or the ADVANCED box is missing\n"); return 2; }
    const auto type = [box](const wchar_t* text) {
        SendMessageW(box, WM_KEYDOWN, VK_RETURN, 0);
        SetWindowTextW(box, text);
        SendMessageW(box, WM_KEYDOWN, VK_RETURN, 0);
        return bass().buffer_ms();
    };
    const auto click = [tick](bool on) {
        SendMessageW(tick, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(GetParent(tick), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(tick), BN_CLICKED), reinterpret_cast<LPARAM>(tick));
        return bass().buffer_ms();
    };
    const auto refresh = [&panel] { for (int half = 0; half < 2; ++half) panel.refresh(half); panel.refresh(); };
    for (int round = 0; round < 2; ++round) {   // without and with the window's refreshes between the steps
        const auto between = [&] { if (round) refresh(); };
        check(type(L"5") == 20, "5 ms typed without ADVANCED: 20 ms is used");
        between();
        check(ui::scrub_field_value(box) == 5, "the box keeps the 5");
        check(click(true) == 5, "ADVANCED ticked: the 5 ms in the box are used");
        between();
        check(type(L"5") == 5 && ui::scrub_field_value(box) == 5, "5 ms typed again: still 5 ms");
        between();
        check(click(false) == 20, "ADVANCED unticked: 20 ms again");
        between();
        check(type(L"5") == 20, "5 ms typed again without ADVANCED: 20 ms");
        check(click(true) == 5, "ticked again: 5 ms");
        click(false);
        type(L"40");
        between();
    }
    // the device refuses at the moment ADVANCED is ticked
    type(L"5");
    synths::BassMidiWinOutput& out = bass();
    out.sink_for_tests().set_stream_factory([] { return std::unique_ptr<synths::WasapiStream>(new Refusing()); });
    out.*reach(OpenTag()) = true;
    host.last_status_.clear();
    click(true);
    out.*reach(OpenTag()) = false;
    if (!g_tried) { std::printf("ERROR: the made-up device was not asked\n"); return 2; }
    std::printf("     the line at the bottom: \"%ls\"\n", host.last_status_.c_str());
    check(host.last_status_.find(L"refuses") != std::wstring::npos, "a sound that does not start again after ADVANCED is ticked: the window says so");
    // "&" in a line of text: "R&B" is wider than "RB" when the "&" is drawn. The line at the bottom, by its picture
    RECT r;
    GetClientRect(panel.window(), &r);
    {
        const auto show = [&](const char* text) {
            panel.set_status(widen(text));
            return picture(panel.window());
        };
        const auto width = [&](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {   // the last column in which they differ, less the first
            int lo = r.right, hi = -1;
            for (size_t k = 0; k < a.size() && k < b.size(); ++k) if (a[k] != b[k]) { const int x = static_cast<int>(k / 4 % static_cast<size_t>(r.right)); lo = std::min(lo, x); hi = std::max(hi, x); }
            return hi - lo + 1;
        };
        const std::vector<unsigned char> dot = show("."), dot2 = show("."), plain = show("RB"), with = show("R&B");
        if (dot.empty() || dot != dot2 || plain == dot || dot.size() != with.size()) { std::printf("ERROR: no picture, two of the same window differ, or the line is not in it\n"); return 2; }
        const int a = width(dot, plain), b = width(dot, with);
        std::printf("     \"RB\" is %d pixels wide, \"R&B\" %d\n", a, b);
        check(b >= a + 5, "the line at the bottom: the \"&\" of a file name is drawn");
    }
    // a line inside the page is drawn by the page itself or by Windows, with the "&" only when the label says so
    const HWND line = panel.form().label(L"R&B.sf2", 0, 0, 100);
    if (!line) { std::printf("ERROR: the line was not made\n"); return 2; }
    check((GetWindowLongW(line, GWL_STYLE) & SS_NOPREFIX) != 0, "a line inside the page: the \"&\" is drawn");
    panel.close();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
