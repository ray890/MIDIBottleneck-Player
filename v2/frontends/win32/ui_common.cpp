#include "ui_common.h"

#include "win32_platform.h"
#include "winmm_midi_output.h"

#include <commctrl.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>

namespace midibn {
namespace ui {

void FocusKeeper::leaving(HWND window)
{
    const HWND focus = GetFocus();
    if (focus && IsChild(window, focus)) last = focus;
    else if (focus == window) last = nullptr;
}

bool FocusKeeper::back(HWND window)
{
    if (!last || !IsWindow(last) || !IsChild(window, last) || !IsWindowVisible(last)) return false;
    HWND to = last;
    if (!IsWindowEnabled(to)) to = GetNextDlgTabItem(window, to, TRUE);   // turned off meanwhile
    if (!to || !IsWindowEnabled(to) || !IsWindowVisible(to)) return false;
    SetFocus(to);
    return true;
}

static HWND g_focus_taken_from = nullptr, g_focus_moved_to = nullptr;

void turn_control(HWND control, bool on)
{
    if (!control) return;
    if (!on && GetFocus() == control) {
        const HWND root = GetAncestor(control, GA_ROOT);
        const HWND to = GetNextDlgTabItem(root, control, TRUE);
        SetFocus(to && to != control ? to : root);
        g_focus_taken_from = control;
        g_focus_moved_to = GetFocus();
    }
    EnableWindow(control, on ? TRUE : FALSE);
    if (on && control == g_focus_taken_from) {
        g_focus_taken_from = nullptr;
        if (g_focus_moved_to && GetFocus() == g_focus_moved_to && IsWindowVisible(control)) SetFocus(control);
    }
}

void focus_was_used() { g_focus_taken_from = nullptr; }

static LRESULT CALLBACK tab_leaves_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, tab_leaves_proc, id);
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    const MSG* key = message == WM_GETDLGCODE ? reinterpret_cast<const MSG*>(lParam) : nullptr;
    if (key && key->message == WM_KEYDOWN && (key->wParam == VK_TAB || key->wParam == VK_ESCAPE)) return result & ~(DLGC_WANTTAB | DLGC_WANTALLKEYS);
    return result;
}

void let_tab_leave(HWND richEdit) { SetWindowSubclass(richEdit, tab_leaves_proc, 0x5441, 0); }

void hide_and_go_back(HWND window)
{
    const HWND owner = GetWindow(window, GW_OWNER);
    if (GetActiveWindow() == window && owner && IsWindowVisible(owner) && IsWindowEnabled(owner)) SetActiveWindow(owner);
    ShowWindow(window, SW_HIDE);
}

std::wstring W(const std::string& utf8) { return win32::utf8_to_wide(utf8); }
std::string U(const std::wstring& wide) { return win32::wide_to_utf8(wide); }

namespace {

const int kMaxMarks = 48;
struct Mark { const char* name; LONGLONG counter; };
Mark g_marks[kMaxMarks];
int g_mark_count = 0;

int g_edge_band = 0;

int CALLBACK font_probe(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found)
{
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}

} // namespace

void startup_mark(const char* name)
{
    if (g_mark_count >= kMaxMarks) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_marks[g_mark_count].name = name;
    g_marks[g_mark_count].counter = now.QuadPart;
    ++g_mark_count;
}

namespace {

HANDLE g_device_thread = nullptr;
std::vector<platform::OutputDeviceInfo> g_prefetched_devices;

DWORD WINAPI list_devices_thread(LPVOID)
{
    g_prefetched_devices = win32::WinMmMidiOutput::enumerate_devices();
    return 0;
}

} // namespace

void prefetch_output_devices()
{
    if (!g_device_thread) g_device_thread = CreateThread(nullptr, 0, &list_devices_thread, nullptr, 0, nullptr);
}

std::vector<platform::OutputDeviceInfo> take_output_devices()
{
    if (!g_device_thread) return win32::WinMmMidiOutput::enumerate_devices();
    WaitForSingleObject(g_device_thread, INFINITE);
    CloseHandle(g_device_thread);
    g_device_thread = nullptr;
    std::vector<platform::OutputDeviceInfo> devices;
    devices.swap(g_prefetched_devices);
    return devices;
}

std::string startup_marks_text()
{
    std::string text;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    for (int i = 0; i < g_mark_count; ++i) {
        char line[96];
        std::snprintf(line, sizeof line, "mark_%s_ms=%.2f\n", g_marks[i].name,
            (g_marks[i].counter - g_marks[0].counter) * 1000.0 / static_cast<double>(f.QuadPart));
        text += line;
    }
    return text;
}

bool UiContext::font_exists(const wchar_t* face)
{
    HDC dc = GetDC(nullptr);
    LOGFONTW logfont = {};
    logfont.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(logfont.lfFaceName, face, _TRUNCATE);
    bool found = false;
    EnumFontFamiliesExW(dc, &logfont, font_probe, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

UiContext::UiContext()
{
    HDC dc = GetDC(nullptr);
    dpi_ = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    if (dpi_ < 96) dpi_ = 96;
    rebuild();
}

UiContext::~UiContext() { release(); }

void UiContext::release()
{
    paint_cache_release();   // the paint cache's DC, bitmap and brushes go before the fonts (exit, scale change)
    HFONT* fonts[] = { &ui_, &ui_bold_, &caption_, &mono_, &mono_bold_ };
    for (size_t i = 0; i < 5; ++i)
        if (*fonts[i]) { DeleteObject(*fonts[i]); *fonts[i] = nullptr; }
}

void UiContext::set_scale(int percent)
{
    percent = std::max(50, std::min(200, percent));
    if (percent == scale_percent_) return;
    scale_percent_ = percent;
    rebuild();
}

int UiContext::px(int canonical) const
{
    if (canonical == 0) return 0;
    long long scaled = (static_cast<long long>(canonical) * scale_percent_ * dpi_ + 4800) / 9600;
    int value = static_cast<int>(scaled);
    return canonical > 0 ? std::max(1, value) : std::min(-1, value);
}

int UiContext::px_min1(int canonical) const
{
    long long scaled = (static_cast<long long>(canonical) * scale_percent_ * dpi_ + 4800) / 9600;
    return static_cast<int>(std::max<long long>(1, scaled));
}

COLORREF UiContext::disabled_text_color() const
{
    COLORREF grey = GetSysColor(COLOR_GRAYTEXT);
    if (scale_percent_ >= 100) return grey;
    int percent = scale_percent_ <= 50 ? 62 : 78;   // 75 %: a little darker; 50 %: darker still
    return RGB(GetRValue(grey) * percent / 100, GetGValue(grey) * percent / 100, GetBValue(grey) * percent / 100);
}

HFONT UiContext::make(const wchar_t* canonicalFace, const wchar_t* smallFace, double points, bool bold)
{
    // v1 UiScaleFont: geometry follows the canonical scale; below 100% the small-size faces are crisper.
    double scaled = points * scale_percent_ / 100.0;
    if (scale_percent_ == 50) scaled = std::max(scaled, 6.0);
    else if (scale_percent_ == 75) scaled = std::max(scaled, 7.0);
    const wchar_t* face = scale_percent_ < 100 ? smallFace : canonicalFace;
    if (!font_exists(face)) face = font_exists(canonicalFace) ? canonicalFace : nullptr;
    LOGFONTW logfont = {};
    if (face == nullptr) {
        // Windows XP has no Segoe UI / Consolas: use the system message font face.
        NONCLIENTMETRICSW metrics = {};
        metrics.cbSize = sizeof(metrics);
        if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
            metrics.cbSize = sizeof(metrics) - sizeof(int);   // Windows XP: the structure without iPaddedBorderWidth
            SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0);
        }
        wcsncpy_s(logfont.lfFaceName, metrics.lfMessageFont.lfFaceName, _TRUNCATE);
        if (wcsstr(canonicalFace, L"Consolas") != nullptr) wcsncpy_s(logfont.lfFaceName, L"Courier New", _TRUNCATE);
    }
    else wcsncpy_s(logfont.lfFaceName, face, _TRUNCATE);
    logfont.lfHeight = -static_cast<LONG>(scaled * dpi_ / 72.0 + 0.5);
    logfont.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    logfont.lfCharSet = DEFAULT_CHARSET;
    logfont.lfQuality = CLEARTYPE_QUALITY;
    apply_pixel_font(logfont, scale_percent_, dpi_);
    return CreateFontIndirectW(&logfont);
}

namespace {
bool g_pixel_font_disabled = false;   // test switch --no-pixel-font (comparison pictures)
int g_pixel_font_loaded = -1;         // -1 not tried, 0 failed, 1 loaded (the UI thread only)
const wchar_t kPixelFace[] = L"MIDIBottleneck Pixel";   // the proportional face; the fixed one adds " Mono"
const wchar_t kPixelProp[] = L"MidibnPixelFont";        // window property: the pixel font a control had before its fallback
bool g_hook_busy = false;
HHOOK g_hook = nullptr;

bool is_pixel_face(const LOGFONTW& lf) { return wcsncmp(lf.lfFaceName, kPixelFace, wcslen(kPixelFace)) == 0; }

bool is_pixel_font(HFONT font)
{
    if (font == nullptr || g_pixel_font_loaded != 1) return false;
    LOGFONTW lf = {};
    return GetObjectW(font, sizeof(lf), &lf) == sizeof(lf) && is_pixel_face(lf);
}

// whether every item of a combo box or list box has a glyph in the pixel font
bool items_drawable(HWND window, bool combo)
{
    LONG style = GetWindowLongW(window, GWL_STYLE);
    if (combo && (style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) && !(style & CBS_HASSTRINGS)) return true;
    if (!combo && (style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) && !(style & LBS_HASSTRINGS)) return true;
    LRESULT count = SendMessageW(window, combo ? CB_GETCOUNT : LB_GETCOUNT, 0, 0);
    std::wstring item;
    for (LRESULT i = 0; i < count && i < 4096; ++i) {
        LRESULT length = SendMessageW(window, combo ? CB_GETLBTEXTLEN : LB_GETTEXTLEN, static_cast<WPARAM>(i), 0);
        if (length <= 0) continue;
        item.assign(static_cast<size_t>(length) + 1, L'\0');
        SendMessageW(window, combo ? CB_GETLBTEXT : LB_GETTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item[0]));
        if (!pixel_font_can_draw(item.c_str(), static_cast<int>(wcslen(item.c_str())))) return false;
    }
    return true;
}

// After a control's text, items or font changed: the pixel font when it can draw everything, otherwise its fallback.
void reconsider_control(HWND window)
{
    HFONT current = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    HFONT pixel = static_cast<HFONT>(GetPropW(window, kPixelProp));
    if (pixel != nullptr && current != pixel && current != pixel_fallback_font(pixel)) {
        RemovePropW(window, kPixelProp);   // the program gave the control another font (a scale change, a bold label)
        pixel = nullptr;
    }
    if (pixel == nullptr) {
        if (!is_pixel_font(current)) return;
        pixel = current;
    }
    wchar_t cls[16] = {};
    GetClassNameW(window, cls, 16);
    const bool combo = _wcsicmp(cls, L"ComboBox") == 0, list = _wcsicmp(cls, L"ListBox") == 0;
    bool drawable = true;
    if (combo || list) drawable = items_drawable(window, combo);
    if (drawable) {
        int length = GetWindowTextLengthW(window);
        if (length > 0) {
            std::wstring text(static_cast<size_t>(length) + 1, L'\0');
            int got = GetWindowTextW(window, &text[0], length + 1);
            drawable = pixel_font_can_draw(text.c_str(), got);
        }
    }
    HFONT wanted = drawable ? pixel : pixel_fallback_font(pixel);
    if (wanted != nullptr && wanted != current) {
        g_hook_busy = true;
        SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(wanted), TRUE);
        g_hook_busy = false;
    }
    if (drawable) RemovePropW(window, kPixelProp);
    else SetPropW(window, kPixelProp, pixel);
}

LRESULT CALLBACK pixel_font_hook(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && !g_hook_busy) {
        const CWPRETSTRUCT* m = reinterpret_cast<const CWPRETSTRUCT*>(lParam);
        switch (m->message) {
        case WM_SETTEXT: case WM_SETFONT:
        case CB_ADDSTRING: case CB_INSERTSTRING: case CB_DELETESTRING: case CB_RESETCONTENT:
        case LB_ADDSTRING: case LB_INSERTSTRING: case LB_DELETESTRING: case LB_RESETCONTENT:
            reconsider_control(m->hwnd);
            break;
        case WM_NCDESTROY:
            RemovePropW(m->hwnd, kPixelProp);
            break;
        default: break;
        }
    }
    return CallNextHookEx(g_hook, code, wParam, lParam);
}

bool load_pixel_font()
{
    if (g_pixel_font_loaded < 0) {
        g_pixel_font_loaded = 0;
        // AddFontMemResourceEx: Windows 2000 and later (XP included); the font stays private to this process and is
        // released when it exits. Looked up at run time so that a missing function only means "no pixel font".
        typedef HANDLE (WINAPI* AddMemFn)(PVOID, DWORD, PVOID, DWORD*);
        AddMemFn addMem = reinterpret_cast<AddMemFn>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "AddFontMemResourceEx"));
#ifdef MIDIBN_WIN98_BUILD
        HRSRC info = FindResourceA(nullptr, "MIDIBN_PIXEL_FONT", MAKEINTRESOURCEA(10));   // Windows 9x has no FindResourceW
#else
        HRSRC info = FindResourceW(nullptr, L"MIDIBN_PIXEL_FONT", reinterpret_cast<LPCWSTR>(RT_RCDATA));
#endif
        HGLOBAL res = info ? LoadResource(nullptr, info) : nullptr;
        void* data = res ? LockResource(res) : nullptr;
        DWORD size = info ? SizeofResource(nullptr, info) : 0;
        DWORD count = 0;
        if (addMem != nullptr && data != nullptr && size > 0 && addMem(data, size, nullptr, &count) != nullptr && count > 0) {
            g_pixel_font_loaded = 1;
            // standard controls change to the fallback font by themselves (this thread: the one that makes the fonts)
            g_hook = SetWindowsHookExW(WH_CALLWNDPROCRET, pixel_font_hook, nullptr, GetCurrentThreadId());
        }
    }
    return g_pixel_font_loaded == 1;
}
}

void set_pixel_font_disabled(bool off) { g_pixel_font_disabled = off; }

bool pixel_font_on(int scalePercent) { return scalePercent == 50 && !g_pixel_font_disabled && load_pixel_font(); }

bool apply_pixel_font(LOGFONTW& logfont, int scalePercent, int dpi)
{
    if (!pixel_font_on(scalePercent)) return false;
    // fixed-pitch requests (Consolas, Lucida Console, Courier New: times and statistics values) get the FM1 original's
    // fixed 6-pixel cell; everything else the proportional face (same glyphs, each as wide as its ink plus a gap)
    const bool mono = wcsstr(logfont.lfFaceName, L"Consolas") != nullptr || wcsstr(logfont.lfFaceName, L"Lucida Console") != nullptr
                   || wcsstr(logfont.lfFaceName, L"Courier") != nullptr;
    wcsncpy_s(logfont.lfFaceName, mono ? L"MIDIBottleneck Pixel Mono" : kPixelFace, _TRUNCATE);
    logfont.lfHeight = dpi >= 168 ? 16 : 8;   // the cell height (positive): the two sizes in the font file
    logfont.lfWidth = 0;
    logfont.lfCharSet = ANSI_CHARSET;
    logfont.lfOutPrecision = OUT_RASTER_PRECIS;
    logfont.lfQuality = NONANTIALIASED_QUALITY;
    logfont.lfPitchAndFamily = mono ? FIXED_PITCH | FF_MODERN : VARIABLE_PITCH | FF_SWISS;
    logfont.lfItalic = 0;
    return true;
}

bool pixel_font_can_draw(const wchar_t* text, int count)
{
    if (text == nullptr) return true;
    if (count < 0) count = static_cast<int>(wcslen(text));
    for (int i = 0; i < count; ++i) {
        const wchar_t c = text[i];
        if (c >= 0x20 && c <= 0x7E) continue;
        switch (c) {
        case L'\r': case L'\n': case L'\t':
        case 0x2026: case 0x2022: case 0x2013: case 0x2014: case 0x00A0: case 0x00A7: case 0x00B0: case 0x00B1:
        case 0x00B5: case 0x00B7: case 0x00D7:   // drawn for MIDIBottleneck (v2/tools/make-pixel-font.py, EXTRA)
            continue;
        default:
            return false;
        }
    }
    return true;
}

HFONT pixel_fallback_font(HFONT font)
{
    if (font == nullptr || g_pixel_font_loaded != 1) return nullptr;
    LOGFONTW lf = {};
    if (GetObjectW(font, sizeof(lf), &lf) != sizeof(lf) || !is_pixel_face(lf)) return nullptr;
    // the normal 50 % font of the same kind (UiContext::make at 50 %: Tahoma or Lucida Console, 6 points), made once
    // per kind and kept for the life of the program (a handful of fonts)
    const bool mono = wcsstr(lf.lfFaceName, L"Mono") != nullptr;
    struct Entry { LONG height, weight; BYTE italic, underline, mono; HFONT font; };
    static Entry cache[16];
    static int used = 0;
    for (int i = 0; i < used; ++i)
        if (cache[i].height == lf.lfHeight && cache[i].weight == lf.lfWeight && cache[i].italic == lf.lfItalic
            && cache[i].underline == lf.lfUnderline && cache[i].mono == static_cast<BYTE>(mono)) return cache[i].font;
    LOGFONTW normal = lf;
    const wchar_t* face = mono ? L"Lucida Console" : L"Tahoma";
    if (!UiContext::font_exists(face)) {
        NONCLIENTMETRICSW metrics = {};
        metrics.cbSize = sizeof(metrics);
        if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
            metrics.cbSize = sizeof(metrics) - sizeof(int);   // Windows XP: the structure without iPaddedBorderWidth
            SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0);
        }
        wcsncpy_s(normal.lfFaceName, metrics.lfMessageFont.lfFaceName[0] != 0 ? metrics.lfMessageFont.lfFaceName : L"MS Shell Dlg", _TRUNCATE);
    }
    else wcsncpy_s(normal.lfFaceName, face, _TRUNCATE);
    normal.lfHeight = -lf.lfHeight;   // 8 pixels (6 points at 96 dpi) or 16
    normal.lfCharSet = DEFAULT_CHARSET;
    normal.lfOutPrecision = OUT_DEFAULT_PRECIS;
    normal.lfQuality = CLEARTYPE_QUALITY;
    normal.lfPitchAndFamily = DEFAULT_PITCH;
    HFONT made = CreateFontIndirectW(&normal);
    if (made != nullptr && used < 16) cache[used++] = { lf.lfHeight, lf.lfWeight, lf.lfItalic, lf.lfUnderline, static_cast<BYTE>(mono), made };
    return made;
}

int draw_text(HDC dc, const wchar_t* text, int count, RECT* rect, UINT format)
{
    HGDIOBJ old = nullptr;
    if (!pixel_font_can_draw(text, count))
        if (HFONT fallback = pixel_fallback_font(static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT)))) old = SelectObject(dc, fallback);
    int result = DrawTextW(dc, text, count, rect, format);
    if (old != nullptr) SelectObject(dc, old);
    return result;
}

BOOL text_extent(HDC dc, const wchar_t* text, int count, SIZE* size)
{
    HGDIOBJ old = nullptr;
    if (!pixel_font_can_draw(text, count))
        if (HFONT fallback = pixel_fallback_font(static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT)))) old = SelectObject(dc, fallback);
    BOOL result = GetTextExtentPoint32W(dc, text, count, size);
    if (old != nullptr) SelectObject(dc, old);
    return result;
}

// below 100 % the small triangles shrink to a dot, so the larger ones are used there
const wchar_t* label_triangle_right(int scalePercent) { return pixel_font_on(scalePercent) ? L">" : scalePercent < 100 ? L"\x25BA" : L"\x25B8"; }
const wchar_t* label_triangle_down(int scalePercent) { return pixel_font_on(scalePercent) ? L"v" : scalePercent < 100 ? L"\x25BC" : L"\x25BE"; }
const wchar_t* label_minus(int scalePercent) { return pixel_font_on(scalePercent) ? L"-" : L"\x2212"; }

void UiContext::rebuild()
{
    release();
    for (int i = 0; i < 5; ++i) height_cache_font_[i] = nullptr;
    ui_ = make(L"Segoe UI", L"Tahoma", 9.0, false);
    ui_bold_ = make(L"Segoe UI", L"Tahoma", 9.0, true);
    caption_ = make(L"Segoe UI", L"Tahoma", 8.5, false);
    mono_ = make(L"Consolas", L"Lucida Console", 9.0, false);
    mono_bold_ = make(L"Consolas", L"Lucida Console", 9.0, true);
    font_height_ = font_height_of(ui_);
}

int UiContext::font_height_of(HFONT font) const
{
    for (int i = 0; i < 5; ++i)
        if (height_cache_font_[i] == font && font != nullptr) return height_cache_[i];
    int h = measure_font_height(font);
    for (int i = 0; i < 5; ++i)
        if (height_cache_font_[i] == nullptr) { height_cache_font_[i] = font; height_cache_[i] = h; break; }
    return h;
}

int UiContext::measure_font_height(HFONT font) const
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return tm.tmHeight;
}

int UiContext::text_width(HFONT font, const std::wstring& text) const
{
    if (text.empty()) return 0;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {};
    text_extent(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return size.cx;
}

static bool g_messages_logged_only = false;
static int g_messages_logged = 0;
void set_messages_logged_only(bool on) { g_messages_logged_only = on; }
int messages_logged_count() { return g_messages_logged; }
static std::string g_last_logged;
std::string messages_last_logged() { return g_last_logged; }

void show_message(HWND owner, const std::string& title, const std::string& text, int kind)
{
    if (g_messages_logged_only) {
        ++g_messages_logged;
        g_last_logged = title + ": " + text;
        const std::string line = "MIDIBottleneck message (" + title + "): " + text + "\n";
        OutputDebugStringA(line.c_str());
        std::fputs(line.c_str(), stderr);
        return;
    }
    UINT icon = kind == 2 ? MB_ICONERROR : kind == 1 ? MB_ICONWARNING : MB_ICONINFORMATION;
    if (!owner || !IsWindow(owner)) owner = process_main_window();   // a box with no owner would open on the primary screen
    MessageBoxW(owner, W(text).c_str(), W(title).c_str(), MB_OK | icon);
}

// ---------------------------------------------------------------- placement (DD-098)

static BOOL CALLBACK find_main_proc(HWND h, LPARAM l)
{
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    *reinterpret_cast<HWND*>(l) = h;
    return FALSE;
}

HWND process_main_window()
{
    HWND found = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), find_main_proc, reinterpret_cast<LPARAM>(&found));
    return found;
}

HMONITOR placement_monitor(HWND owner)
{
    if (owner && IsWindow(owner)) return MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    if (HWND m = process_main_window()) return MonitorFromWindow(m, MONITOR_DEFAULTTONEAREST);
    POINT pt = { 0, 0 };
    GetCursorPos(&pt);
    return MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
}

RECT monitor_work_area(HWND window)
{
    RECT work = {};
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    HMONITOR monitor = placement_monitor(window);
    if (monitor && GetMonitorInfoW(monitor, &info)) return info.rcWork;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    return work;
}

POINT keep_in_work_area(int x, int y, int width, int height, const RECT& work)
{
    // Right and bottom first, then left and top, so a window larger than the work area keeps its caption visible.
    POINT p = { x, y };
    if (p.x + width > work.right) p.x = work.right - width;
    if (p.y + height > work.bottom) p.y = work.bottom - height;
    if (p.x < work.left) p.x = work.left;
    if (p.y < work.top) p.y = work.top;
    return p;
}

POINT centre_in_work_area(const RECT& owner, const RECT& work, int width, int height)
{
    int x = owner.left + ((owner.right - owner.left) - width) / 2;
    int y = owner.top + ((owner.bottom - owner.top) - height) / 2;
    return keep_in_work_area(x, y, width, height, work);
}

RECT startup_window_rect(const RECT* monitors, const RECT* works, int count, POINT mouse, int width, int height)
{
    RECT out = { 0, 0, width, height };
    if (count <= 0) return out;
    int best = 0;
    double bestDistance = -1.0;
    for (int i = 0; i < count; ++i) {
        const RECT& m = monitors[i];
        double dx = mouse.x < m.left ? m.left - mouse.x : mouse.x >= m.right ? mouse.x - m.right + 1 : 0;
        double dy = mouse.y < m.top ? m.top - mouse.y : mouse.y >= m.bottom ? mouse.y - m.bottom + 1 : 0;
        double distance = dx * dx + dy * dy;   // 0 when the point is inside
        if (bestDistance < 0 || distance < bestDistance) { best = i; bestDistance = distance; }
    }
    POINT p = centre_in_work_area(works[best], works[best], width, height);
    out.left = p.x;
    out.top = p.y;
    out.right = p.x + width;
    out.bottom = p.y + height;
    return out;
}

namespace {

struct MonitorList { RECT monitors[16]; RECT works[16]; int count = 0; };

BOOL CALLBACK collect_monitor(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
    MonitorList* list = reinterpret_cast<MonitorList*>(data);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (list->count < 16 && GetMonitorInfoW(monitor, &info)) {
        list->monitors[list->count] = info.rcMonitor;
        list->works[list->count] = info.rcWork;
        ++list->count;
    }
    return TRUE;
}

} // namespace

int limit_start_width(int width, int workWidth)
{
    if (workWidth <= 0) return width;
    const int limit = static_cast<int>(static_cast<long long>(workWidth) * 75 / 100);
    return width > limit ? limit : width;
}

int startup_work_width()
{
    MonitorList list;
    POINT mouse = {};
    GetCursorPos(&mouse);
    EnumDisplayMonitors(nullptr, nullptr, collect_monitor, reinterpret_cast<LPARAM>(&list));
    if (list.count == 0) {
        RECT work = {};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return work.right - work.left;
        return 0;
    }
    int best = 0;
    double bestDistance = -1.0;
    for (int i = 0; i < list.count; ++i) {   // the same monitor choice as startup_window_rect
        const RECT& m = list.monitors[i];
        double dx = mouse.x < m.left ? m.left - mouse.x : mouse.x >= m.right ? mouse.x - m.right + 1 : 0;
        double dy = mouse.y < m.top ? m.top - mouse.y : mouse.y >= m.bottom ? mouse.y - m.bottom + 1 : 0;
        double distance = dx * dx + dy * dy;
        if (bestDistance < 0 || distance < bestDistance) { best = i; bestDistance = distance; }
    }
    return list.works[best].right - list.works[best].left;
}

POINT startup_window_origin(int width, int height)
{
    MonitorList list;
    POINT mouse = {};
    GetCursorPos(&mouse);
    EnumDisplayMonitors(nullptr, nullptr, collect_monitor, reinterpret_cast<LPARAM>(&list));
    if (list.count == 0) {
        RECT work;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        list.monitors[0] = list.works[0] = work;
        list.count = 1;
    }
    RECT r = startup_window_rect(list.monitors, list.works, list.count, mouse, width, height);
    POINT p = { r.left, r.top };
    return p;
}

int caption_fit_client_width(const std::wstring& title, DWORD style, DWORD exStyle)
{
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    BOOL got = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0);
    if (!got) {   // Windows XP knows the structure without its last field (iPaddedBorderWidth)
        metrics.cbSize = sizeof(metrics) - sizeof(int);
        got = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0);
    }
    if (!got) return 0;
    HFONT font = CreateFontIndirectW(&metrics.lfCaptionFont);
    if (!font) return 0;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {};
    GetTextExtentPoint32W(dc, title.c_str(), static_cast<int>(title.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    DeleteObject(font);
    // the window's whole width: the small icon and the gaps around it, the title, the close button (on Windows 10 it
    // is wider than SM_CXSIZE says: allow 1.5 times) and a margin before it
    int outer = GetSystemMetrics(SM_CXSMICON) + 16 + size.cx + GetSystemMetrics(SM_CXSIZE) * 3 / 2 + 16;
    RECT frame = { 0, 0, 100, 100 };
    AdjustWindowRectEx(&frame, style, FALSE, exStyle);
    return outer - ((frame.right - frame.left) - 100);
}

POINT centre_on_owner(HWND owner, int width, int height)
{
    RECT work = monitor_work_area(owner);
    RECT own = work;
    if (!owner || !IsWindow(owner)) owner = process_main_window();   //
    if (!owner || !GetWindowRect(owner, &own)) own = work;
    return centre_in_work_area(own, work, width, height);
}

// ---------------------------------------------------------------- edge pass-through

void set_edge_band(int pixels) { g_edge_band = pixels; }
int edge_band() { return g_edge_band; }

namespace {

LRESULT CALLBACK passthrough_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR keepWholeArea)
{
    // a caption button (keepWholeArea) answers for its whole drawn area. The edge band used to take its
    // outer 4-6 pixels, which at 50 % scale is a quarter of the 23 x 16 pixel menu button at the window's top left corner.
    if (message == WM_NCHITTEST && g_edge_band > 0 && keepWholeArea == 0) {
        HWND root = GetAncestor(window, GA_ROOT);
        if (root != nullptr && !IsZoomed(root)) {
            POINT point = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            RECT rect;
            GetWindowRect(root, &rect);
            if (point.x < rect.left + g_edge_band || point.x >= rect.right - g_edge_band ||
                point.y < rect.top + g_edge_band || point.y >= rect.bottom - g_edge_band)
                return HTTRANSPARENT;
        }
    }
    if (message == WM_DROPFILES) {
        // Every control accepts a dropped MIDI file: hand it to the main window.
        HWND root = GetAncestor(window, GA_ROOT);
        if (root != nullptr && root != window) return SendMessageW(root, WM_DROPFILES, wParam, lParam);
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, passthrough_proc, 1);
    return DefSubclassProc(window, message, wParam, lParam);
}

} // namespace

bool install_edge_passthrough(HWND child, int keepWholeArea)
{
    return SetWindowSubclass(child, passthrough_proc, 1, keepWholeArea != 0 ? 1 : 0) != FALSE;
}

namespace {

const UINT_PTR kDividerSubclass = 0x4D44;   // "MD"

struct ListDividers { std::vector<int> above; };

void draw_list_dividers(HWND list, HDC given, const ListDividers& d)
{
    if (d.above.empty()) return;
    HDC dc = given ? given : GetDC(list);
    if (!dc) return;
    RECT client = {};
    GetClientRect(list, &client);
    const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
    const int sel = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
    for (size_t k = 0; k < d.above.size(); ++k) {
        const int i = d.above[k];
        if (i < 1 || i >= count) continue;
        RECT before = {}, item = {};
        if (SendMessageW(list, LB_GETITEMRECT, static_cast<WPARAM>(i - 1), reinterpret_cast<LPARAM>(&before)) == LB_ERR) continue;
        if (SendMessageW(list, LB_GETITEMRECT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item)) == LB_ERR) continue;
        // the top row of the item below, or the bottom row of the item above while the item below is highlighted
        const int y = sel == i ? before.bottom - 1 : item.top;
        if (y < client.top || y >= client.bottom) continue;
        RECT line = { client.left + 2, y, client.right - 2, y + 1 };
        if (line.right > line.left) FillRect(dc, &line, GetSysColorBrush(COLOR_BTNSHADOW));
    }
    if (!given) ReleaseDC(list, dc);
}

LRESULT CALLBACK list_divider_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR ref)
{
    ListDividers* d = reinterpret_cast<ListDividers*>(ref);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, list_divider_proc, id);
        delete d;
        return DefSubclassProc(window, message, wParam, lParam);
    }
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    switch (message) {
    case WM_PRINTCLIENT:   // the opening animation's picture
        if (lParam & PRF_CLIENT) draw_list_dividers(window, reinterpret_cast<HDC>(wParam), *d);
        break;
    case WM_PAINT: case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_KEYDOWN: case WM_CHAR:
    case WM_VSCROLL: case WM_MOUSEWHEEL: case WM_TIMER: case WM_CAPTURECHANGED: case LB_SETCURSEL: case LB_SETTOPINDEX:
        // the list draws a newly highlighted row straight away (not in WM_PAINT), so the line is drawn again after it
        if (IsWindowVisible(window)) draw_list_dividers(window, nullptr, *d);
        break;
    default: break;
    }
    return result;
}

} // namespace

void set_list_dividers(HWND combo, const std::vector<int>& above)
{
    COMBOBOXINFO info = {};
    info.cbSize = sizeof(info);
    if (!combo || !GetComboBoxInfo(combo, &info) || !info.hwndList) return;
    DWORD_PTR ref = 0;
    ListDividers* d = nullptr;
    if (GetWindowSubclass(info.hwndList, list_divider_proc, kDividerSubclass, &ref)) d = reinterpret_cast<ListDividers*>(ref);
    if (!d) {
        if (above.empty()) return;
        d = new ListDividers();
        if (!SetWindowSubclass(info.hwndList, list_divider_proc, kDividerSubclass, reinterpret_cast<DWORD_PTR>(d))) { delete d; return; }
    }
    if (d->above == above) return;
    d->above = above;
    if (IsWindowVisible(info.hwndList)) InvalidateRect(info.hwndList, nullptr, TRUE);
}


// ---- test switches ------------------------------------------------------------------------------
namespace {
bool g_paint_priority_low = false;
bool g_paint_cache = false;
struct BrushSlot { COLORREF color; HBRUSH brush; };
BrushSlot g_brushes[256];
int g_brush_next = 0;
HDC g_cache_dc = nullptr;
HBITMAP g_cache_bitmap = nullptr;
int g_cache_w = 0, g_cache_h = 0, g_cache_bits = 0;
bool g_cache_busy = false;
HGDIOBJ g_cache_old_bitmap = nullptr;   // the DC's own 1x1 bitmap, selected back before the DC is deleted
} // namespace

void set_paint_priority_low(bool on) { g_paint_priority_low = on; }
bool paint_priority_low() { return g_paint_priority_low; }
void set_paint_cache(bool on) { g_paint_cache = on; }
bool paint_cache() { return g_paint_cache; }

PaintPriorityScope::PaintPriorityScope(bool active)
{
    if (!g_paint_priority_low || !active) return;
    thread_ = GetCurrentThread();
    old_ = GetThreadPriority(thread_);
    if (old_ > THREAD_PRIORITY_BELOW_NORMAL) SetThreadPriority(thread_, THREAD_PRIORITY_BELOW_NORMAL);
    else thread_ = nullptr;
}
PaintPriorityScope::~PaintPriorityScope()
{
    if (thread_) SetThreadPriority(thread_, old_);
}

HBRUSH paint_brush(COLORREF color)
{
    if (!g_paint_cache) return CreateSolidBrush(color);
    for (const BrushSlot& slot : g_brushes)
        if (slot.brush && slot.color == color) return slot.brush;
    BrushSlot& slot = g_brushes[g_brush_next];
    g_brush_next = (g_brush_next + 1) % 256;
    if (slot.brush) DeleteObject(slot.brush);   // replaced round-robin
    slot.color = color;
    slot.brush = CreateSolidBrush(color);
    return slot.brush;
}
void paint_brush_release(HBRUSH brush)
{
    if (!g_paint_cache) DeleteObject(brush);
}

namespace {
// after every paint the cached DC is put back to a fixed state by selecting the stock objects and resetting
// the attributes the paint code changes, instead of SaveDC/RestoreDC. So none of our fonts, pens or brushes stays selected
// into the long-lived DC (on Windows 95, deleting an object that is still selected - our fonts at exit or on a scale
// change - leaves the DC pointing at freed GDI heap memory), and no saved DC copies sit in Windows 95's shared GDI heap.
void reset_cache_dc(HDC dc)
{
    SelectObject(dc, GetStockObject(SYSTEM_FONT));
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    SetWindowOrgEx(dc, 0, 0, nullptr);
    SetViewportOrgEx(dc, 0, 0, nullptr);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    SetBkMode(dc, OPAQUE);
    SetBkColor(dc, RGB(255, 255, 255));
    SetTextColor(dc, RGB(0, 0, 0));
    SetStretchBltMode(dc, BLACKONWHITE);   // (the paint code changes only these; clip, map mode, text align and ROP are never set)
}

void free_cache_surface()
{
    if (g_cache_dc) {
        if (g_cache_old_bitmap) SelectObject(g_cache_dc, g_cache_old_bitmap);   // never delete a bitmap while it is selected
        DeleteDC(g_cache_dc);
    }
    if (g_cache_bitmap) DeleteObject(g_cache_bitmap);
    g_cache_dc = nullptr;
    g_cache_bitmap = nullptr;
    g_cache_old_bitmap = nullptr;
    g_cache_w = g_cache_h = g_cache_bits = 0;
}
} // namespace

void paint_cache_release()
{
    if (g_cache_busy) return;   // (never in the middle of a paint)
    free_cache_surface();
    for (BrushSlot& slot : g_brushes) {
        if (slot.brush) DeleteObject(slot.brush);
        slot.brush = nullptr;
    }
    g_brush_next = 0;
}

PaintSurface::PaintSurface(HDC target, int w, int h)
{
    w = std::max(1, w);
    h = std::max(1, h);
    if (g_paint_cache && !g_cache_busy) {
        const int bits = GetDeviceCaps(target, BITSPIXEL) * GetDeviceCaps(target, PLANES);
        if (!g_cache_dc || g_cache_w < w || g_cache_h < h || g_cache_bits != bits) {
            const int cw = std::max(w, g_cache_w), ch = std::max(h, g_cache_h);
            free_cache_surface();
            g_cache_dc = CreateCompatibleDC(target);
            g_cache_bitmap = g_cache_dc ? CreateCompatibleBitmap(target, cw, ch) : nullptr;
            if (g_cache_bitmap) g_cache_old_bitmap = SelectObject(g_cache_dc, g_cache_bitmap);
            if (!g_cache_bitmap || !g_cache_old_bitmap) free_cache_surface();   // out of GDI memory: this paint is uncached
            else { g_cache_w = cw; g_cache_h = ch; g_cache_bits = bits; }
        }
        if (g_cache_dc) {
            g_cache_busy = true;
            cached_ = true;
            dc_ = g_cache_dc;
            return;
        }
    }
    dc_ = CreateCompatibleDC(target);
    bitmap_ = dc_ ? CreateCompatibleBitmap(target, w, h) : nullptr;
    old_ = bitmap_ ? SelectObject(dc_, bitmap_) : nullptr;   // null: ready() is false
}
PaintSurface::~PaintSurface()
{
    if (cached_) {
        reset_cache_dc(dc_);   // the next paint starts from the default state; none of our objects stays selected
        g_cache_busy = false;
        return;
    }
    if (old_) SelectObject(dc_, old_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
}

} // namespace ui
} // namespace midibn
