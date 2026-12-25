// the BASSMIDI window's soundfont list. 70 soundfonts come back whole and in order after save, load, save, load through a real
// settings file; the end of a long path can be reached; a press on a button keeps the list where it was scrolled to; after "Add soundfont..."
// the highlight stays on the same soundfont. No sound, no BASS and no soundfont is opened (the paths are made up); the Open dialog is replaced.
// Run it on the hidden desktop.   exit 0 = pass, 1 = fail, 2 = could not run
#include "sonivox_panel.h"
#include <string>
namespace midibn { namespace win32 {
static std::wstring test_pick_soundfont(HWND, const wchar_t*, const wchar_t*) { return L"C:\\none\\new.sf2"; }
} }
#define synth_open_file_dialog test_pick_soundfont
#include REVIEW_PRIVATE
#include <cstdio>
using namespace midibn;
using namespace midibn::win32;
namespace {
int g_failed = 0;
void check(bool ok, const char* what) { if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); }
struct Find { const wchar_t* cls; const wchar_t* text; HWND found; };
BOOL CALLBACK look(HWND w, LPARAM p)
{
    Find* f = reinterpret_cast<Find*>(p);
    wchar_t cls[64] = {}, text[128] = {};
    GetClassNameW(w, cls, 64);
    GetWindowTextW(w, text, 128);
    if (_wcsicmp(cls, f->cls) == 0 && (!f->text || wcscmp(text, f->text) == 0)) { f->found = w; return FALSE; }
    return TRUE;
}
HWND find(HWND top, const wchar_t* cls, const wchar_t* text) { Find f = { cls, text, nullptr }; EnumChildWindows(top, look, reinterpret_cast<LPARAM>(&f)); return f.found; }
std::wstring line(HWND list, int i)
{
    const LRESULT n = SendMessageW(list, LB_GETTEXTLEN, i, 0);
    if (n == LB_ERR) return L"";
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    SendMessageW(list, LB_GETTEXT, i, reinterpret_cast<LPARAM>(&s[0]));
    s.resize(static_cast<size_t>(n));
    return s;
}
bool same(const std::vector<BassMidiWinOutput::FontEntry>& a, const std::vector<BassMidiWinOutput::FontEntry>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (a[i].path != b[i].path || a[i].enabled != b[i].enabled) return false;
    return true;
}
} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&cc);
    std::vector<BassMidiWinOutput::FontEntry> fonts;
    for (int i = 0; i < 70; ++i) {
        BassMidiWinOutput::FontEntry e;
        e.path = L"C:\\none\\A folder with a rather long name\\Another folder with a rather long name\\Soundfont number " + std::to_wstring(i) + L" \x00e9\x4e2d.sf2";
        e.enabled = i % 3 != 0;
        fonts.push_back(e);
    }
    // ---- save, load, save, load
    wchar_t temp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp)) return 2;
    const std::wstring file = std::wstring(temp) + L"mb-soundfont-list-" + std::to_wstring(GetCurrentProcessId()) + L".ini";
    std::vector<BassMidiWinOutput::FontEntry> now = fonts;
    for (int round = 0; round < 2; ++round) {
        BassMidiWinOutput writer, reader;
        writer.set_fonts(now);
        synths::IniFile out, in;
        writer.save_settings(out);
        if (!out.save(file) || !in.load(file)) { std::printf("ERROR: the settings file could not be written or read\n"); DeleteFileW(file.c_str()); return 2; }
        reader.load_settings(in);
        now = reader.fonts();
        std::printf("     round %d: %zu of 70 soundfonts\n", round + 1, now.size());
    }
    DeleteFileW(file.c_str());
    check(same(now, fonts), "70 soundfonts are the same after save, load, save, load");
    // ---- the window
    bass().set_fonts(fonts);
    ui::UiContext ctx;
    BassHost host;
    SonivoxPanel panel(host, &ctx);
    BassHost::g_panel_for_status = &panel;
    panel.open(nullptr);
    if (!host.buffer_box()) { std::printf("ERROR: the window did not open\n"); return 2; }
    const HWND top = GetAncestor(host.buffer_box(), GA_ROOT), list = find(top, L"LISTBOX", nullptr);
    const HWND use = find(top, L"BUTTON", L"Use / don't use selected"), add = find(top, L"BUTTON", L"Add soundfont..."), del = find(top, L"BUTTON", L"Remove");
    if (!list || !use || !add || !del) { std::printf("ERROR: the list or a button is missing\n"); panel.close(); return 2; }
    const auto press = [](HWND b) { SendMessageW(GetParent(b), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(b), BN_CLICKED), reinterpret_cast<LPARAM>(b)); };
    check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 70, "the list shows all 70");
    HDC dc = GetDC(list);
    const HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
    const std::wstring longest = line(list, 69);
    SIZE size = {};
    GetTextExtentPoint32W(dc, longest.c_str(), static_cast<int>(longest.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(list, dc);
    RECT r;
    GetClientRect(list, &r);
    const int extent = static_cast<int>(SendMessageW(list, LB_GETHORIZONTALEXTENT, 0, 0));
    std::printf("     a path of %ld pixels in a list of %ld; it can be scrolled to %d\n", size.cx, r.right, extent);
    if (size.cx <= r.right) { std::printf("ERROR: the path is not too wide here, so nothing is tested\n"); panel.close(); return 2; }
    check(extent >= size.cx && (GetWindowLongW(list, GWL_STYLE) & WS_HSCROLL) != 0, "the end of a long path can be reached");
    SendMessageW(list, LB_SETCURSEL, 40, 0);
    SendMessageW(list, LB_SETTOPINDEX, 39, 0);
    const LRESULT before = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
    press(use);
    const LRESULT after = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
    std::printf("     first line shown: %ld, after the button %ld\n", static_cast<long>(before), static_cast<long>(after));
    check(bass().fonts()[40].enabled != fonts[40].enabled && SendMessageW(list, LB_GETCURSEL, 0, 0) == 40, "the chosen soundfont is switched and stays chosen");
    check(before == after, "the list stays where it was scrolled to");
    const std::wstring chosen = line(list, 40);
    press(add);
    check(bass().fonts().size() == 71 && bass().fonts()[0].path == L"C:\\none\\new.sf2", "an added soundfont comes first");
    check(line(list, static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0))) == chosen, "the same soundfont is still highlighted after adding one");
    press(del);
    bool gone = true;
    for (const auto& e : bass().fonts()) if (chosen.find(e.path) != std::wstring::npos) gone = false;
    check(gone && bass().fonts().size() == 70, "Remove takes the soundfont that was highlighted before adding");
    SendMessageW(list, LB_SETCURSEL, 69, 0);
    const std::wstring last = line(list, 69);
    press(add);
    check(line(list, static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0))) == last, "the same with the last one highlighted");
    SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    press(add);
    check(SendMessageW(list, LB_GETCURSEL, 0, 0) == LB_ERR && SendMessageW(list, LB_GETTOPINDEX, 0, 0) == 0, "nothing highlighted stays so, and the new one is in view");
    panel.close();
    std::printf("%d failed\n", g_failed);
    return g_failed ? 1 : 0;
}
