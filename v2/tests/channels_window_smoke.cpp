// Smoke test of the Win32 Channels window: a PlayerController with a recording output (no device,
// no provider) plays a small generated file, and the real window is opened on it (hidden unless
// --show is given): cells update, a forced value reaches the output, a channel is muted, mouse
// messages open and commit the editor, a song replacement detaches the window, scale changes work,
// and the window closes cleanly. Screenshots are drawn by the window's own paint code (never taken
// from the screen) into BMP files.
//
// Usage: midibn-channels-window-smoke [output-directory] [--show]
#include "channels_window.h"
#include "channel_editor_window.h"

#include "midibn/app/player_controller.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include <commctrl.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

// ---- a small Standard MIDI File (division 480, 120 bpm: 480 ticks = 0.5 s), about 2.5 s long ----

void put_vlq(std::vector<uint8_t>& out, uint32_t value)
{
    uint8_t buffer[5];
    int n = 0;
    buffer[n++] = static_cast<uint8_t>(value & 0x7F);
    while ((value >>= 7) != 0) buffer[n++] = static_cast<uint8_t>((value & 0x7F) | 0x80);
    while (n > 0) out.push_back(buffer[--n]);
}

struct TrackWriter {
    std::vector<uint8_t> data;
    uint32_t last_tick = 0;
    void event(uint32_t tick, std::initializer_list<uint8_t> bytes)
    {
        put_vlq(data, tick - last_tick);
        last_tick = tick;
        data.insert(data.end(), bytes.begin(), bytes.end());
    }
    void finish()
    {
        put_vlq(data, 0);
        data.push_back(0xFF);
        data.push_back(0x2F);
        data.push_back(0x00);
    }
};

std::vector<uint8_t> build_midi()
{
    TrackWriter t;
    t.event(0, { 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20 });                 // tempo 500,000 us/quarter
    t.event(0, { 0xB0, 0x00, 0x00 });                                   // channel 1: bank MSB 0, LSB 0
    t.event(0, { 0xB0, 0x20, 0x00 });
    t.event(0, { 0xC0, 0x04 });                                         // program 5 (Electric Piano 1)
    t.event(0, { 0xB0, 0x07, 100 });                                    // volume
    t.event(0, { 0xB0, 0x0A, 64 });                                     // pan
    t.event(0, { 0xE0, 0x00, 0x50 });                                   // pitch bend +2048... (lsb 0, msb 0x50)
    t.event(0, { 0xB9, 0x00, 120 });                                    // channel 10: GM2 rhythm bank
    t.event(0, { 0xB9, 0x20, 0x00 });
    t.event(0, { 0xC9, 0x08 });                                         // room set
    t.event(0, { 0xB2, 0x07, 90 });                                     // channel 3 volume
    for (uint32_t beat = 0; beat < 5; ++beat) {
        uint32_t tick = beat * 480;
        t.event(tick + 1, { 0x90, static_cast<uint8_t>(60 + beat), 100 });
        t.event(tick + 2, { 0x99, 36, 100 });
        t.event(tick + 3, { 0x92, static_cast<uint8_t>(48 + beat), 90 });
        t.event(tick + 240, { 0x80, static_cast<uint8_t>(60 + beat), 0 });
        t.event(tick + 241, { 0x82, static_cast<uint8_t>(48 + beat), 0 });
        t.event(tick + 242, { 0x89, 36, 0 });
    }
    t.finish();
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0, 'M', 'T', 'r', 'k' };
    uint32_t length = static_cast<uint32_t>(t.data.size());
    file.push_back(static_cast<uint8_t>(length >> 24));
    file.push_back(static_cast<uint8_t>(length >> 16));
    file.push_back(static_cast<uint8_t>(length >> 8));
    file.push_back(static_cast<uint8_t>(length));
    file.insert(file.end(), t.data.begin(), t.data.end());
    return file;
}

std::string temp_file(const char* name)
{
    char dir[MAX_PATH];
    GetTempPathA(MAX_PATH, dir);
    return std::string(dir) + name;
}

struct Rig {
    win32::Win32FileSystem files;
    std::shared_ptr<platform::RecordingMidiOutput> winmm = std::make_shared<platform::RecordingMidiOutput>();
    std::shared_ptr<platform::RecordingMidiOutput> kdmapi = std::make_shared<platform::RecordingMidiOutput>();
    std::unique_ptr<app::PlayerController> controller;
    ui::UiContext ctx;
    ui::CompanionHost host;
    int refreshes = 0;
    HWND wake_window = nullptr;

    Rig()
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [] {
            std::vector<platform::OutputDeviceInfo> devices(1);
            devices[0].device_id = 0;
            devices[0].name = "Recording device";
            return devices;
        };
        env.create_winmm = [this] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        env.create_kdmapi = [this] { return std::shared_ptr<platform::MidiOutput>(kdmapi); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [] {};
        controller.reset(new app::PlayerController(env));
        host.controller = controller.get();
        host.ctx = &ctx;
        // An invisible stand-in main window on Internal Display ('MIDIBN_SMOKE_HOST_AT=X,Y' overrides): without one the window
        // would open on the primary (4K) monitor. Default 3900,1150.
        int hostX = 3900, hostY = 1150;
        char at[64] = {};
        if (GetEnvironmentVariableA("MIDIBN_SMOKE_HOST_AT", at, sizeof at) > 0) {
            char* rest = nullptr;
            hostX = static_cast<int>(std::strtol(at, &rest, 10));
            if (rest && *rest == ',') hostY = static_cast<int>(std::strtol(rest + 1, nullptr, 10));
        }
        host.main_window = CreateWindowExW(0, L"STATIC", L"owner", WS_POPUP, hostX, hostY, 700, 500, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        host.request_refresh = [this] { ++refreshes; };
    }
};

// One slice of the application's life: messages, the controller's events, the window's refresh.
void pump(Rig& rig, ui::ChannelsWindow* window)
{
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    rig.controller->pump();
    rig.controller->refresh();
    if (window) window->on_refresh();
}

template <typename Condition>
bool wait_until(Rig& rig, ui::ChannelsWindow* window, int milliseconds, Condition condition)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (std::chrono::steady_clock::now() < end) {
        pump(rig, window);
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    pump(rig, window);
    return condition();
}

bool load(Rig& rig, const std::string& path)
{
    rig.controller->open_file(path);
    return wait_until(rig, nullptr, 10000, [&] { return rig.controller->has_song() || !rig.controller->loading(); }) && rig.controller->has_song();
}

const app::ChannelCell& cell(ui::ChannelsWindow* w, int row, int column) { return w->session().model().cell(row, column); }

// ---- a screen smaller than the whole page (640x480 and 800x600 on Windows 95 and 98; --screen 640x452 does the same here)
SIZE g_screen = {};           // --screen: the Channels window never gets larger than this
WNDPROC g_screen_under = nullptr;
int g_hold_ms = 0;            // --hold: a window whose picture is taken stays on the screen this long, for a picture from outside

LRESULT CALLBACK small_screen_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    const LRESULT result = CallWindowProcW(g_screen_under, window, message, wParam, lParam);
    if (message == WM_WINDOWPOSCHANGING) {
        WINDOWPOS* p = reinterpret_cast<WINDOWPOS*>(lParam);
        if (!(p->flags & SWP_NOSIZE)) { p->cx = std::min<int>(p->cx, g_screen.cx); p->cy = std::min<int>(p->cy, g_screen.cy); }
    }
    return result;
}

// Nothing is cut off: the grid shows its whole width or height, or the window fills the screen in that direction and has the scroll bar.
bool fitted(ui::ChannelsWindow* w, bool height, bool room)
{
    const int have = height ? w->grid().client_height() : w->grid().client_width();
    const int need = height ? w->grid().content_height() : w->grid().content_width();
    if (have >= need + (room ? 1 : 0)) return true;
    RECT work = {}, outer = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    GetWindowRect(w->hwnd(), &outer);
    const int full = g_screen.cx > 0 ? static_cast<int>(height ? g_screen.cy : g_screen.cx) : static_cast<int>(height ? work.bottom - work.top : work.right - work.left);
    const int size = height ? outer.bottom - outer.top : outer.right - outer.left;
    return size >= full && (GetWindowLongW(w->grid().hwnd(), GWL_STYLE) & (height ? WS_VSCROLL : WS_HSCROLL)) != 0;
}

// The middle of a cell. One that is out of sight is scrolled into view first, as with the mouse.
LPARAM point_in_cell(ui::ChannelsWindow* w, int row, int column)
{
    const HWND grid = w->grid().hwnd();
    for (int i = 0; row >= 0 && i < 64; ++i) {
        const RECT c = w->grid().cell_rect(row, column);
        const int top = w->grid().cell_rect(-1, 0).bottom;
        if (c.top < top) SendMessageW(grid, WM_VSCROLL, SB_LINEUP, 0);
        else if (c.bottom > w->grid().client_height()) SendMessageW(grid, WM_VSCROLL, SB_LINEDOWN, 0);
        else break;
        if (w->grid().cell_rect(row, column).top == c.top) break;
    }
    for (int i = 0; i < 256; ++i) {
        const RECT c = w->grid().cell_rect(row, column);
        const int middle = (c.left + c.right) / 2;
        if (middle < 0) SendMessageW(grid, WM_HSCROLL, SB_LINELEFT, 0);
        else if (middle >= w->grid().client_width()) SendMessageW(grid, WM_HSCROLL, SB_LINERIGHT, 0);
        else break;
        if (w->grid().cell_rect(row, column).left == c.left) break;
    }
    RECT r = w->grid().cell_rect(row, column);
    return MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2);
}

// ---- key presses as the keyboard sends them, and the beeps Windows makes for them. Windows' own
// beep function is replaced inside this program: every beep is counted and none is heard
std::vector<int> g_keys;         // the key last pressed at each sound
int g_last_key = 0;
bool g_script_keys = false;     // --script-keys: a character without its key press, other keys without their scan code

BOOL WINAPI counted_beep(UINT) { g_keys.push_back(g_last_key); return TRUE; }

// Windows 95 and 98 keep their functions in memory all programs share: none can be replaced there. The characters that Windows answers
// with a beep are counted instead, where the program hands them on to Windows: below every control the program makes and
// works on (a control character that reaches a box or a button). --own-count does the same on this Windows, to compare the two.
bool g_own_count = false;
HHOOK g_create_hook = nullptr;
std::vector<std::pair<HWND, WNDPROC>> g_under;

LRESULT CALLBACK under_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    WNDPROC next = nullptr;
    size_t at = 0;
    for (; at < g_under.size(); ++at) if (g_under[at].first == window) { next = g_under[at].second; break; }
    if (!next) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_CHAR && (wParam == VK_TAB || wParam == VK_RETURN || wParam == VK_ESCAPE)) { counted_beep(0); return 0; }
    if (message == WM_NCDESTROY) g_under.erase(g_under.begin() + static_cast<std::ptrdiff_t>(at));
    return CallWindowProcW(next, window, message, wParam, lParam);
}

LRESULT CALLBACK created_proc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_CREATEWND) {
        const HWND window = reinterpret_cast<HWND>(wParam);
        wchar_t kind[32] = L"";
        GetClassNameW(window, kind, 32);
        if (lstrcmpiW(kind, L"Edit") == 0) {
            const WNDPROC before = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&under_proc)));
            if (before) g_under.push_back(std::make_pair(window, before));
        }
    }
    return CallNextHookEx(g_create_hook, code, wParam, lParam);
}

bool count_beeps()
{
    if (g_own_count) return g_create_hook != nullptr && !g_under.empty();
    unsigned char* place = reinterpret_cast<unsigned char*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "MessageBeep"));
#if defined(_M_X64)
    unsigned char jump[12] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0 };   // mov rax, address; jmp rax
    const size_t at = 2;
#elif defined(_M_IX86)
    unsigned char jump[7] = { 0xB8, 0, 0, 0, 0, 0xFF, 0xE0 };
    const size_t at = 1;
#else
    return false;
#endif
#if defined(_M_X64) || defined(_M_IX86)
    BOOL (WINAPI *target)(UINT) = &counted_beep;
    memcpy(jump + at, &target, sizeof target);
    DWORD before = 0;
    if (!place || !VirtualProtect(place, sizeof jump, PAGE_EXECUTE_READWRITE, &before)) return false;
    memcpy(place, jump, sizeof jump);
    VirtualProtect(place, sizeof jump, before, &before);
    FlushInstructionCache(GetCurrentProcess(), place, sizeof jump);
    return true;
#endif
}

void press(HWND window, int key)
{
    g_last_key = key;
    if (g_script_keys) {
        if (key >= '0' && key <= '9') { PostMessageW(window, WM_CHAR, static_cast<WPARAM>(key), 1); return; }
        PostMessageW(window, WM_KEYDOWN, static_cast<WPARAM>(key), 0);
        PostMessageW(window, WM_KEYUP, static_cast<WPARAM>(key), 0);
        return;
    }
    const bool extended = (key >= VK_PRIOR && key <= VK_DOWN) || key == VK_INSERT || key == VK_DELETE || key == VK_APPS;
    const LPARAM scan = static_cast<LPARAM>(MapVirtualKeyW(static_cast<UINT>(key), 0)) << 16 | (extended ? 0x01000000 : 0);
    PostMessageW(window, WM_KEYDOWN, static_cast<WPARAM>(key), scan | 1);
    PostMessageW(window, WM_KEYUP, static_cast<WPARAM>(key), scan | 1 | static_cast<LPARAM>(0xC0000000u));
}

std::string sounds()
{
    std::string text;
    for (int key : g_keys) text += (text.empty() ? "" : ",") + std::to_string(key);
    g_keys.clear();
    return text;
}

// Adds the texts of `dialog` that need more room than their control has, measured in the control's own font.
void measure_texts(HWND dialog, std::string& cut)
{
    for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        wchar_t text[256] = L"";
        GetWindowTextW(child, text, 256);
        RECT have = {};
        GetClientRect(child, &have);
        HDC dc = GetDC(child);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(child, WM_GETFONT, 0, 0)));
        wchar_t kind[16] = L"";
        GetClassNameW(child, kind, 16);
        const bool box = lstrcmpiW(kind, L"Edit") == 0;   // a box: its own text area, and numbers, which have nothing below the line
        RECT need = { 0, 0, have.right, 0 };
        DrawTextW(dc, text, -1, &need, DT_CALCRECT | DT_SINGLELINE);
        if (box) {
            TEXTMETRICW font = {};
            GetTextMetricsW(dc, &font);
            need.bottom = font.tmAscent;
            RECT area = {};
            SendMessageW(child, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&area));
            have.right = area.right - area.left;
        }
        SelectObject(dc, old);
        ReleaseDC(child, dc);
        if (need.right > have.right || need.bottom > have.bottom) {
            for (const wchar_t* c = text; *c; ++c) cut += static_cast<char>(*c < 128 ? *c : '?');
            cut += " (" + std::to_string(need.right) + "x" + std::to_string(need.bottom) + " in " + std::to_string(have.right) + "x" + std::to_string(have.bottom) + "); ";
        }
    }
}

// The whole window, title bar included, as a picture file.
bool save_window(HWND window, const std::wstring& path)
{
    RECT r = {};
    GetWindowRect(window, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    bool ok = false;
    const bool from_screen = GetProcAddress(GetModuleHandleW(L"user32.dll"), "PrintWindow") == nullptr;
    if (g_hold_ms > 0 || from_screen) {
        // Windows 95 and 98 have no PrintWindow, and a window that draws itself into a picture there comes out wrong: from the screen
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        const DWORD start = GetTickCount();
        do {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
            UpdateWindow(window);
            Sleep(20);
        } while (GetTickCount() - start < static_cast<DWORD>(g_hold_ms));
        if (from_screen) ok = BitBlt(dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY) != 0;
        SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (!from_screen) ok = PrintWindow(window, dc, 0) != 0;
    GdiFlush();
    BITMAPFILEHEADER header = {};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(w * h * 4);
    FILE* file = _wfopen(path.c_str(), L"wb");
    ok = ok && file && fwrite(&header, sizeof header, 1, file) == 1 && fwrite(&info.bmiHeader, sizeof(BITMAPINFOHEADER), 1, file) == 1 &&
        fwrite(bits, 4, static_cast<size_t>(w * h), file) == static_cast<size_t>(w * h);
    if (file && fclose(file) != 0) ok = false;
    if (!ok) {
        DWORD sectors = 0, bytes = 0, free = 0, all = 0;
        if (GetDiskFreeSpaceA(nullptr, &sectors, &bytes, &free, &all)) std::printf("a picture was not written: %lu KB free on the disk\n", free * (sectors * bytes / 512) / 2);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

std::wstring text_of(HWND window)
{
    wchar_t text[256] = L"";
    GetWindowTextW(window, text, 256);
    return text;
}

// Every value of the list reaches the engine; a middle click on the page moves the open window.
void values_and_middle_click(Rig& rig, ui::ChannelsWindow* w, engine::PlaybackEngine& engine)
{
    typedef ui::ChannelEditorWindow Editor;
    const auto settle = [&] { for (int i = 0; i < 3; ++i) { pump(rig, w); std::this_thread::sleep_for(std::chrono::milliseconds(20)); } };
    const HWND grid = w->grid().hwnd(), e = w->editor()->hwnd();
    const auto field = [&](int which) { return GetDlgItem(e, Editor::kFirstField + which); };
    const auto type = [&](int which, const wchar_t* text, bool enter) {
        SendMessageW(field(which), WM_KEYDOWN, VK_F2, 0);
        SetWindowTextW(field(which), text);
        if (enter) SendMessageW(field(which), WM_KEYDOWN, VK_RETURN, 0);
        settle();
    };
    const auto middle = [&](int row, int column) { SendMessageW(grid, WM_MBUTTONDOWN, MK_MBUTTON, point_in_cell(w, row, column)); SendMessageW(grid, WM_MBUTTONUP, 0, point_in_cell(w, row, column)); settle(); };
    const auto at = [&](int row, int value) { return w->editor() && w->editor()->hwnd() == e && w->editor()->channels() == 1u << row && w->editor()->value() == value &&
        SendMessageW(GetDlgItem(e, Editor::kValue), CB_GETCURSEL, 0, 0) == value; };
    struct Column { int column, value; ChannelAttribute attribute; };
    const Column columns[] = { { app::ColVolume, app::AdjustVolume, ChannelAttribute::Volume }, { app::ColExpression, app::AdjustExpression, ChannelAttribute::Expression },
        { app::ColPan, app::AdjustPan, ChannelAttribute::Pan }, { app::ColBend, app::AdjustPitchBend, ChannelAttribute::PitchBend },
        { app::ColAftertouch, app::AdjustAftertouch, ChannelAttribute::Aftertouch } };
    // by the middle button on the page
    int row = 6;
    for (const Column& c : columns) {
        middle(row, c.column);
        const std::string name = app::channel_adjust_value_name(c.value);
        check(at(row, c.value), "a middle click on a " + name + " cell moves the open window to that channel and value");
        check(w->grid().current_row() == row && w->grid().current_column() == c.column && w->session().selection().empty() && !w->grid().editor_visible(), name + ": the click opens no box and selects nothing");
        type(app::AdjustScale, L"80", true);
        type(app::AdjustShift, L"-5", true);
        type(app::AdjustMinimum, L"10", true);
        type(app::AdjustMaximum, L"100", true);
        const engine::ChannelRule r = engine.channel_rule(row, c.attribute);
        check(r.percent == 80 && r.shift == -5 && r.low == 10 && r.high == 100, name + ": the four numbers reach the engine");
        type(app::AdjustMaximum, L"9", true);
        check(engine.channel_rule(row, c.attribute).high == 100 && text_of(field(app::AdjustMaximum)) == L"100", name + ": Maximum below Minimum is refused");
        check(cell(w, row, c.column).tooltip.find("changed by a rule") != std::string::npos, name + ": the page shows it");
        check(!engine.channel_note_rule(row).active(), name + ": the notes are left alone");
        ++row;
    }
    middle(6, app::ColVolume);
    check(at(6, app::AdjustVolume) && text_of(field(app::AdjustScale)) == L"80%", "back on the first cell its numbers are shown");
    middle(3, app::ColKeysDown);
    check(at(3, app::AdjustVelocity), "Polyphony, where changed notes are shown: Velocity");
    middle(8, app::ColPan);
    middle(2, app::ColProgram);
    check(at(2, app::AdjustPan), "Program is not in the list: the channel only, the value stays");
    // a number still being typed belongs to the cell the window was on
    type(app::AdjustShift, L"33", false);
    middle(5, app::ColVolume);
    check(engine.channel_rule(2, ChannelAttribute::Pan).shift == 33 && at(5, app::AdjustVolume) && !engine.channel_rule(5, ChannelAttribute::Volume).active(), "typed, then a middle click elsewhere");
    // by the list: the number being typed belongs to the value chosen until now
    type(app::AdjustShift, L"-7", false);
    SendMessageW(GetDlgItem(e, Editor::kValue), CB_SETCURSEL, app::AdjustExpression, 0);
    SendMessageW(e, WM_COMMAND, MAKEWPARAM(Editor::kValue, CBN_SELCHANGE), reinterpret_cast<LPARAM>(GetDlgItem(e, Editor::kValue)));
    settle();
    check(engine.channel_rule(5, ChannelAttribute::Volume).shift == -7 && at(5, app::AdjustExpression) && text_of(field(app::AdjustShift)) == L"0", "typed, then another value chosen in the list: Volume shift " +
        std::to_string(engine.channel_rule(5, ChannelAttribute::Volume).shift) + ", channels " + std::to_string(w->editor()->channels()) + ", value " + std::to_string(w->editor()->value()) + ", box " +
        std::to_string(_wtoi(text_of(field(app::AdjustShift)).c_str())) + ", focus on " + std::to_string(GetFocus() ? GetDlgCtrlID(GetFocus()) : -1));
    // typing that begins while another window of the program is the active one: the box activates its window first, whose own
    // handling of the focus must not end the typing
    for (int kept : { static_cast<int>(app::AdjustShift), static_cast<int>(app::AdjustMinimum) }) {
        SetFocus(field(kept));   // the box the window gives the focus back to
        SetActiveWindow(GetAncestor(grid, GA_ROOT));
        check(GetActiveWindow() != e, "the page's window is the active one");
        SendMessageW(field(app::AdjustShift), WM_KEYDOWN, VK_F2, 0);
        check(ui::scrub_field_active(field(app::AdjustShift)) && GetFocus() == field(app::AdjustShift), "typing begun in a window that was not active goes on (focus kept on box " + std::to_string(kept) + ")");
        SendMessageW(field(app::AdjustShift), WM_KEYDOWN, VK_ESCAPE, 0);
        settle();
        check(ui::scrub_field_arrow(field(app::AdjustShift)) == nullptr, "and its arrow goes with it");
    }
    // what a mouse user causes: a click on a box while the page's window is active (the click makes the window active before the box
    // gets it), a number typed, then a click on the list (it takes the focus before its choice changes)
    const HWND list = GetDlgItem(e, Editor::kValue);
    const auto choose = [&](int value) {
        SetFocus(list);
        SendMessageW(list, CB_SETCURSEL, value, 0);
        SendMessageW(e, WM_COMMAND, MAKEWPARAM(Editor::kValue, CBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
        settle();
    };
    SetFocus(field(app::AdjustShift));
    SetActiveWindow(GetAncestor(grid, GA_ROOT));
    if (SendMessageW(field(app::AdjustShift), WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(e), MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN)) == MA_ACTIVATE) SetActiveWindow(e);
    SendMessageW(field(app::AdjustShift), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(3, 3));
    SendMessageW(field(app::AdjustShift), WM_LBUTTONUP, 0, MAKELPARAM(3, 3));
    check(ui::scrub_field_active(field(app::AdjustShift)), "a click on a box of the window behind begins typing");
    SetWindowTextW(field(app::AdjustShift), L"-8");
    settle();
    choose(app::AdjustPan);
    check(engine.channel_rule(5, ChannelAttribute::Expression).shift == -8 && at(5, app::AdjustPan) && text_of(field(app::AdjustShift)) == L"0" &&
        ui::scrub_field_arrow(field(app::AdjustShift)) == nullptr, "clicked, typed, then the list clicked: the number is kept");
    // what a keyboard user causes: Enter, digits, Tab, then Alt+V and Up in the list
    SetFocus(field(app::AdjustShift));
    for (int k : { static_cast<int>(VK_RETURN), static_cast<int>('9'), static_cast<int>(VK_TAB) }) { press(GetFocus(), k); settle(); }
    PostMessageW(GetFocus(), WM_SYSKEYDOWN, 'V', 0x202F0001);
    PostMessageW(GetFocus(), WM_SYSCHAR, 'v', 0x202F0001);
    settle();
    check(GetFocus() == list, "Alt+V goes to the list");
    press(list, VK_UP);
    settle();
    check(engine.channel_rule(5, ChannelAttribute::Pan).shift == 9 && at(5, app::AdjustExpression) && text_of(field(app::AdjustShift)) == L"-8", "typed with keys, then another value chosen with keys: the number is kept");
    g_last_key = 0;
    engine.set_channel_rule(5, ChannelAttribute::Pan, engine::ChannelRule());
    engine.set_channel_rule(5, ChannelAttribute::Expression, engine::ChannelRule());
    settle();
    // several channels, a value other than Velocity
    SendMessageW(GetDlgItem(e, Editor::kFirstChannel + 11), BM_CLICK, 0, 0);
    type(app::AdjustScale, L"60", true);
    check(engine.channel_rule(5, ChannelAttribute::Expression).percent == 60 && engine.channel_rule(11, ChannelAttribute::Expression).percent == 60, "Expression on two channels at once");
    // a middle click over the page's own open box, and on the heading
    SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, point_in_cell(w, 9, app::ColVolume));
    SendMessageW(grid, WM_LBUTTONUP, 0, point_in_cell(w, 9, app::ColVolume));
    settle();
    check(w->grid().editor_visible(), "a left click still opens the page's box");
    SendMessageW(w->grid().editor_window(), WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(3, 3));
    settle();
    check(at(9, app::AdjustVolume) && !w->grid().editor_visible(), "a middle click on that box: the window goes to its cell");
    SendMessageW(grid, WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(60, 4));
    settle();
    check(at(9, app::AdjustVolume), "a middle click on the headings does nothing");
    // right-click takes a rule away at once, as before
    SendMessageW(grid, WM_RBUTTONDOWN, MK_RBUTTON, point_in_cell(w, 6, app::ColVolume));
    settle();
    check(!engine.channel_rule(6, ChannelAttribute::Volume).active(), "right-click gives the value back to the song");
    for (int c = 0; c < 16; ++c) for (const Column& k : columns) engine.set_channel_rule(c, k.attribute, engine::ChannelRule());
    middle(4, app::ColKeysDown);
}

// "Adjust channels": opened by its button, worked on through its own controls.
void editor_window(Rig& rig, ui::ChannelsWindow* w, engine::PlaybackEngine& engine, const std::string& outDir)
{
    typedef ui::ChannelEditorWindow Editor;
    const auto settle = [&] { for (int i = 0; i < 3; ++i) { pump(rig, w); std::this_thread::sleep_for(std::chrono::milliseconds(20)); } };
    const auto notes = [&](int c) { return engine.channel_note_rule(c); };
    HWND grid = w->grid().hwnd();
    const auto select = [&](int c) { w->session().cell_mouse_down(c, app::ColChannel, app::ChannelSession::Button::Left, 0, 0, "", true); pump(rig, w); };
    // shown (this program has a desktop of its own, main()): a hidden window has no picture, no arrow and no keyboard focus
    const bool hidden = !IsWindowVisible(w->hwnd());
    const int before = ui::g_channels_window_show_command;
    ShowWindow(w->hwnd(), SW_SHOWNOACTIVATE);
    ui::g_channels_window_show_command = SW_SHOW;
    const HWND button = w->editor_button();
    check(button && IsWindowVisible(button) && text_of(button) == L"Adjust channels", "the button Adjust channels is there");
    if (g_own_count) g_create_hook = SetWindowsHookExW(WH_CBT, created_proc, nullptr, GetCurrentThreadId());
    // opens on the page's current row; pressing again brings the same window forward
    w->grid().set_current_cell(4, app::ColVolume);
    SendMessageW(button, BM_CLICK, 0, 0);
    settle();
    if (!w->editor() || !w->editor()->hwnd()) { check(false, "the Adjust channels opens"); return; }
    HWND e = w->editor()->hwnd();
    check(w->editor()->channels() == 1u << 4, "it opens with the page's current channel");
    SendMessageW(button, BM_CLICK, 0, 0);
    check(w->editor()->hwnd() == e, "pressing the button again keeps the window");
    check(IsWindowEnabled(w->hwnd()) && IsWindowEnabled(grid) && GetWindow(e, GW_OWNER) == w->hwnd(), "the page stays usable");
    check((GetWindowLongW(e, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0 && text_of(e) == L"Adjust channels", "a tool window with that name");
    const auto field = [&](int which) { return GetDlgItem(e, Editor::kFirstField + which); };
    const auto click = [&](int id) { SendMessageW(GetDlgItem(e, id), BM_CLICK, 0, 0); settle(); };
    const auto type = [&](int which, const wchar_t* text, int key) {
        SendMessageW(field(which), WM_KEYDOWN, VK_F2, 0);
        SetWindowTextW(field(which), text);
        SendMessageW(field(which), WM_KEYDOWN, static_cast<WPARAM>(key), 0);
        settle();
    };
    const auto shown = [&] { std::wstring all; for (int i = 0; i < 5; ++i) all += text_of(field(i)) + L"|"; return all; };
    check(shown() == L"0|100%|0|1|127|" && w->editor()->value() == app::AdjustVelocity && text_of(GetDlgItem(e, Editor::kValue)) == L"Velocity", "an unchanged channel; the list stands at Velocity");
    // typing
    type(0, L"+12", VK_RETURN);
    check(notes(4).key_shift == 12 && !notes(3).active(), "a typed number is set at once on the chosen channel");
    check(shown() == L"+12|100%|0|1|127|", "and shown");
    type(0, L"49", VK_RETURN);
    check(notes(4).key_shift == 12 && text_of(field(0)) == L"+12", "a number outside the range is refused");
    type(0, L"x", VK_RETURN);
    type(0, L"5", VK_ESCAPE);
    check(notes(4).key_shift == 12 && text_of(field(0)) == L"+12" && w->editor() && w->editor()->hwnd() == e, "other text is refused, Esc leaves the box only");
    check(cell(w, 4, app::ColKeysDown).color == app::CellColor::Forced && cell(w, 4, app::ColKeysDown).song_line.find("transpose +12") == 0, "Keys down on the page shows the changed notes");
    // the list of common values, its arrow, and the keys Up and Down
    ui::scrub_field_test_pick(field(1), 1);
    settle();
    check(notes(4).velocity.percent == 50 && text_of(field(1)) == L"50%", "a common value is set");
    SendMessageW(field(1), WM_KEYDOWN, VK_F2, 0);
    check(ui::scrub_field_arrow(field(1)) != nullptr, "the drop-down arrow shows while typing");
    { RECT a = {}, c = {}; GetWindowRect(ui::scrub_field_arrow(field(1)), &a); GetClientRect(e, &c); MapWindowPoints(e, nullptr, reinterpret_cast<POINT*>(&c), 2); check(a.right <= c.right, "the arrow is inside the window"); }
    SendMessageW(field(1), WM_KEYDOWN, VK_ESCAPE, 0);
    SendMessageW(field(2), WM_KEYDOWN, VK_DOWN, 0);
    settle();
    check(notes(4).velocity.shift == -1, "the Down key takes one off");
    // several channels
    click(Editor::kFirstChannel + 9);
    check(w->editor()->channels() == (1u << 4 | 1u << 9) && w->session().selection().empty(), "a second channel; the page's selection is its own");
    check(shown() == L"|||1|127|", "numbers that differ are left empty");
    type(0, L"", VK_TAB);
    type(0, L"", VK_RETURN);
    check(notes(4).key_shift == 12 && notes(9).key_shift == 0, "an empty box changes nothing");
    SendMessageW(field(0), WM_KEYDOWN, VK_UP, 0);
    settle();
    check(notes(4).key_shift == 13 && notes(9).key_shift == 13 && notes(4).velocity.percent == 50 && !notes(9).velocity.active(), "a changed number goes to both, the others stay");
    ui::scrub_field_test_drag(field(2), { 1000001, 1000003 }, [&] { pump(rig, w); });   // from the empty box: the first channel's -1, then on
    settle();
    check(notes(4).velocity.shift == 3 && notes(9).velocity.shift == 3 && text_of(field(2)) == L"+3", "dragging in an empty box goes on from the first channel's number");
    type(1, L"50", VK_RETURN);
    check(notes(4).velocity.percent == 50 && notes(9).velocity.percent == 50 && text_of(field(1)) == L"50%", "the first channel's number, typed, is set on both");
    type(4, L"60", VK_RETURN);
    type(3, L"61", VK_RETURN);
    check(notes(9).velocity.high == 60 && notes(9).velocity.low == engine::ChannelRule::kNoLow, "at least cannot pass at most");
    // a number still being typed goes to the channels chosen until now
    SendMessageW(field(3), WM_KEYDOWN, VK_F2, 0);
    SetWindowTextW(field(3), L"20");
    click(Editor::kFirstChannel + 0);
    check(notes(9).velocity.low == 20 && !notes(0).active() && (w->editor()->channels() & 1) != 0, "typed, then another channel chosen");
    click(Editor::kAll);
    check(w->editor()->channels() == 0xFFFF && SendMessageW(GetDlgItem(e, Editor::kFirstChannel + 15), BM_GETCHECK, 0, 0) == BST_CHECKED, "All");
    type(0, L"-1", VK_RETURN);
    bool every = true;
    for (int c = 0; c < 16; ++c) every = every && notes(c).key_shift == -1;
    check(every, "a number for all channels");
    type(0, L"0", VK_RETURN);
    ui::scrub_field_test_pick(field(1), 4);
    type(2, L"0", VK_RETURN);
    ui::scrub_field_test_pick(field(3), 0);
    type(4, L"127", VK_RETURN);
    every = true;
    for (int c = 0; c < 16; ++c) every = every && !notes(c).active();
    check(every && shown() == L"0|100%|0|1|127|", "every number at its default: no change on every channel");
    values_and_middle_click(rig, w, engine);
    click(Editor::kAll);
    if (w->editor()->channels() != 0xFFFF) click(Editor::kAll);
    click(Editor::kAll);
    check(w->editor()->channels() == 0 && !IsWindowEnabled(field(1)) && shown() == L"|||||", "All again: none, and the boxes are grey");
    // the page's own actions beside the open window
    LPARAM at = point_in_cell(w, 5, app::ColVolume);
    engine.set_channel_override(5, ChannelAttribute::Volume, 33);
    pump(rig, w); pump(rig, w);
    SendMessageW(grid, WM_RBUTTONDOWN, MK_RBUTTON, at);
    pump(rig, w);
    check(engine.channel_override(5, ChannelAttribute::Volume) == engine::ChannelOverrideState::kAutoValue, "right-click on the page works while the window is open");
    // keys: Tab, arrows, access keys and Esc through the window's own handling, without a beep
    check(count_beeps(), "Windows' beeps are counted");
    if (g_own_count) {   // the keys above count into the same list; one character of its own, to a box made as the window's are
        g_keys.clear();
        const HWND box = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 10, 10, e, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(box, WM_CHAR, VK_TAB, 1);
        DestroyWindow(box);
    }
    else MessageBeep(MB_OK);
    check(sounds() == "0", "a beep is counted");
    SetActiveWindow(e);
    SetFocus(GetDlgItem(e, Editor::kFirstChannel));
    std::string order;
    const auto key = [&](int k) { press(GetFocus(), k); settle(); order += std::to_string(GetFocus() ? GetDlgCtrlID(GetFocus()) : 0) + " "; };
    key(VK_SPACE);
    check(w->editor()->channels() == 1, "Space chooses a channel");
    for (int k : { VK_RIGHT, VK_LEFT, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB }) key(k);
    check(order == "100 101 100 120 140 124 141 142 143 144 100 ", "the order of the Tab key: " + order);
    SetFocus(field(1));
    for (int k : { static_cast<int>(VK_RETURN), static_cast<int>('8'), static_cast<int>('0'), static_cast<int>(VK_TAB) }) key(k);
    check(notes(0).velocity.percent == 80 && GetFocus() == field(2), "typed with keys; Tab goes on to the next box");
    PostMessageW(GetFocus(), WM_SYSKEYDOWN, 'X', 0x202D0001);
    PostMessageW(GetFocus(), WM_SYSCHAR, 'x', 0x202D0001);
    settle();
    check(GetFocus() == field(4), "Alt+X goes to Maximum (focus on " + std::to_string(GetFocus() ? GetDlgCtrlID(GetFocus()) : 0) + ")");
    std::string heard = sounds();
    check(heard.empty(), "key presses in the window are silent (sounds at keys " + heard + ")");
    // the Application scales
    click(Editor::kFirstChannel + 9);
    for (int scale : { 50, 75, 100, 125, 150 }) {
        rig.ctx.set_scale(scale);
        w->on_scale_changed();
        settle();
        check(reinterpret_cast<HFONT>(SendMessageW(button, WM_GETFONT, 0, 0)) == rig.ctx.ui_font(), "the page's buttons have the font of the new scale");
        std::string cut;
        measure_texts(e, cut);
        check(cut.empty(), "Adjust channels at " + std::to_string(scale) + " %, cut off: " + cut);
        cut.clear();
        wchar_t title[64] = L"";
        RECT client = {};
        GetClientRect(e, &client);
        for (HWND c = GetWindow(e, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            if ((GetWindowLongW(c, GWL_STYLE) & WS_VISIBLE) == 0) continue;   // a drop-down arrow not in use
            RECT r;
            GetWindowRect(c, &r);
            MapWindowPoints(nullptr, e, reinterpret_cast<POINT*>(&r), 2);
            if (r.left < 0 || r.top < 0 || r.right > client.right || r.bottom > client.bottom) cut += std::to_string(GetDlgCtrlID(c)) + " ";
        }
        check(cut.empty() && GetWindowTextW(e, title, 64) != 0, "every control is inside the window at " + std::to_string(scale) + " %: " + cut);
        check(save_window(e, widen(outDir) + L"editor-" + std::to_wstring(scale) + L".bmp"), "picture of the window");
        check(w->write_bitmap(widen(outDir) + L"editor-page-" + std::to_wstring(scale) + L".bmp"), "picture of the page");
    }
    // the classic look (no visual style, as on Windows 2000), last of all scales
    typedef void (WINAPI* SetProperties)(DWORD);
    const SetProperties set = reinterpret_cast<SetProperties>(GetProcAddress(LoadLibraryW(L"uxtheme.dll"), "SetThemeAppProperties"));
    const auto look = [&](DWORD properties) {
        set(properties);
        SendMessageW(e, WM_THEMECHANGED, 0, 0);
        for (HWND c = GetWindow(e, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) SendMessageW(c, WM_THEMECHANGED, 0, 0);
        settle();
    };
    if (set) {
        look(0);
        for (int scale : { 50, 100, 150 }) {
            rig.ctx.set_scale(scale);
            w->on_scale_changed();
            settle();
            std::string cut;
            measure_texts(e, cut);
            check(cut.empty(), "classic look at " + std::to_string(scale) + " %, cut off: " + cut);
            check(save_window(e, widen(outDir) + L"editor-classic-" + std::to_wstring(scale) + L".bmp"), "picture in the classic look");
        }
        look(7);
    }
    rig.ctx.set_scale(100);
    w->on_scale_changed();
    settle();
    // Esc closes it; it opens with the page's selection
    SetActiveWindow(e);
    SetFocus(field(0));
    press(field(0), VK_ESCAPE);
    settle();
    check(!IsWindow(e) && IsWindow(w->hwnd()), "Esc closes the window, the page stays");
    check(notes(0).velocity.percent == 80, "what was set stays");
    select(2);
    select(6);
    SendMessageW(button, BM_CLICK, 0, 0);
    settle();
    e = w->editor() ? w->editor()->hwnd() : nullptr;
    check(e && w->editor()->channels() == (1u << 2 | 1u << 6), "it opens with the page's selected channels");
    if (e) SendMessageW(e, WM_CLOSE, 0, 0);
    select(2);
    select(6);
    for (int c = 0; c < 16; ++c) engine.set_channel_note_rule(c, engine::ChannelNoteRule());
    pump(rig, w);
    ui::g_channels_window_show_command = before;
    if (hidden) ShowWindow(w->hwnd(), SW_HIDE);
    SetFocus(grid);
}

} // namespace

int main(int argc, char** argv)
{
    std::string outDir = temp_file("");
    bool show = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--show") show = true;
        else if (a == "--own-count") g_own_count = true;
        else if (a == "--hold" && i + 1 < argc) g_hold_ms = 1000 * std::atoi(argv[++i]);
        else if (a == "--screen" && i + 1 < argc) {
            int x = 0, y = 0;
            if (std::sscanf(argv[++i], "%dx%d", &x, &y) != 2 || x < 320 || y < 240) { std::printf("CHANNELS WINDOW SMOKE: NOT RUN (--screen %s)\n", argv[i]); return 2; }
            g_screen.cx = x;
            g_screen.cy = y;
        }
        else if (a == "--script-keys") g_script_keys = true;
        else if (a == "--controls6" && i + 1 < argc) {   // the player's manifest: common controls 6, as in the player
            const std::string manifest = argv[++i];
            ACTCTXA context = {};
            context.cbSize = sizeof context;
            context.lpSource = manifest.c_str();
            HANDLE made = CreateActCtxA(&context);
            ULONG_PTR cookie = 0;
            LoadLibraryW(L"comctl32.dll");
            const bool active = made != INVALID_HANDLE_VALUE && ActivateActCtx(made, &cookie) != 0;
            wchar_t where[MAX_PATH] = L"";
            GetModuleFileNameW(active ? LoadLibraryW(L"comctl32.dll") : nullptr, where, MAX_PATH);
            if (std::wstring(where).find(L"_6.0.") == std::wstring::npos) {
                std::printf("CHANNELS WINDOW SMOKE: NOT RUN (common controls 6 not loaded from %s)\n", manifest.c_str());
                return 2;
            }
        }
        else outDir = a;
    }
    if (GetVersion() & 0x80000000u) g_own_count = true;   // Windows 95 and 98
    if (!outDir.empty() && outDir.back() != '\\' && outDir.back() != '/') outDir += "\\";
    if (!show) {
        // The modal windows are shown even when the Channels window is hidden: a desktop of its own keeps them away from
        // whoever works at the PC. Without it nothing is opened.
        HDESK desktop = CreateDesktopW(L"midibn-channels-smoke", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (!desktop || !SetThreadDesktop(desktop)) {
            std::printf("CHANNELS WINDOW SMOKE: NOT RUN (no desktop of its own, error %lu)\n", GetLastError());
            return 2;
        }
    }
    ui::g_channels_window_show_command = show ? SW_SHOWNOACTIVATE : SW_HIDE;

    std::string path = temp_file("midibn-channels-smoke.mid");
    {
        std::vector<uint8_t> bytes = build_midi();
        std::ofstream out(path.c_str(), std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    Rig rig;
    check(load(rig, path), "the generated file loads");
    app::PlayerController& controller = *rig.controller;

    // A window needs a song (v1 ShowChannelMonitor does nothing without one).
    {
        Rig empty;
        check(ui::ChannelsWindow::create(empty.host) == nullptr, "no window without a loaded song");
    }

    std::unique_ptr<ui::ChannelsWindow> window = ui::ChannelsWindow::create(rig.host);
    check(window != nullptr, "the window opens on a loaded song");
    if (!window) {
        std::printf("CHANNELS WINDOW SMOKE: FAIL\n");
        return 1;
    }
    ui::ChannelsWindow* w = window.get();
    if (g_screen.cx > 0) {
        g_screen_under = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(w->hwnd(), GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&small_screen_proc)));
        w->fit_window_to_grid(true);
    }
    wchar_t title[256] = L"";
    GetWindowTextW(w->hwnd(), title, 256);
    check(std::wstring(title) == L"MIDIBottleneck Player \x2014 MIDI Channel Monitor \x2014 midibn-channels-smoke.mid", "the title names the file");
    check(controller.engine().channel_snapshot() != nullptr, "monitoring is on while the window is open");
    check(w->auto_fit_enabled(), "the window starts auto-fitted");
    check(!w->grid().focus_cue_visible(), "no focus rectangle before the first key press (DD-087)");
    RECT client;
    GetClientRect(w->hwnd(), &client);
    check(client.right >= rig.ctx.px(420) && client.bottom >= rig.ctx.px(300), "the fitted window is a sensible size");
    check(w->grid().content_width() > 0 && w->grid().content_height() == rig.ctx.px(23) + 16 * rig.ctx.px(22), "grid metrics at 100%");
    {
        std::string widths;
        for (int c = 0; c < app::kChannelColumnCount; ++c) widths += (c ? "," : "") + std::to_string(w->grid().column_width(c));
        RECT outer;
        GetWindowRect(w->hwnd(), &outer);
        std::printf("fitted: client %ldx%ld, window %ldx%ld, columns %s\n", client.right, client.bottom, outer.right - outer.left,
            outer.bottom - outer.top, widths.c_str());
    }
    check(w->explanation_text() == L"The table shows what was last sent to each channel. Click a Ch cell to mute or unmute the channel. Click a value to type it, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again. Blue and bold: set by you. Gray and italic: from earlier, perhaps not what you hear now.",
        "the explanation line");
    check(cell(w, 0, app::ColProgram).text == "\xE2\x80\x94", "unknown values show a dash before playback");

    // ---- play on the recording output
    controller.select_output(1);
    controller.play_clicked();
    bool updated = wait_until(rig, w, 4000, [&] { return cell(w, 0, app::ColSent).text != "0" && cell(w, 9, app::ColSent).text != "0"; });
    check(updated, "playing updates the Sent counts");
    check(cell(w, 0, app::ColProgram).text == "5 \xE2\x80\x94 Electric Piano 1", "channel 1 shows its Program with the General MIDI name");
    check(cell(w, 9, app::ColProgram).text == "9 \xE2\x80\x94 Room Set (GM2)", "channel 10 names the GM2 drum kit");
    check(cell(w, 0, app::ColVolume).text == "100" && cell(w, 0, app::ColPan).text == "64", "channel 1 volume and pan");
    check(cell(w, 0, app::ColPosition).text != "\xE2\x80\x94", "the Position column shows a time");
    check(cell(w, 0, app::ColKeysDown).text != "", "polyphony is shown");

    // ---- force a value (the override reaches the output)
    check(w->session().request_override(0, ChannelAttribute::Volume, 80).empty(), "a forced Volume is accepted");
    wait_until(rig, w, 1500, [&] { return cell(w, 0, app::ColVolume).text == "80"; });
    check(cell(w, 0, app::ColVolume).text == "80" && cell(w, 0, app::ColVolume).color == app::CellColor::Forced &&
        cell(w, 0, app::ColVolume).font == app::CellFont::Bold, "the forced value shows blue and bold");
    check(controller.engine().channel_override(0, ChannelAttribute::Volume) == 80, "the engine holds the forced Volume");
    // follow-up (item 2): with "Show song values" on, a forced row is taller, and the fitted window includes it
    // (no vertical scroll bar, last row not cut off).
    if (w->session().model().show_song_values() && w->session().model().row_has_song_line(0)) {
        wait_until(rig, w, 1500, [&] { return w->grid().client_height() >= w->grid().content_height(); });
        check(w->grid().content_height() > rig.ctx.px(23) + 16 * rig.ctx.px(22), "a forced row with song values is taller");
        check(fitted(w, true, false), "the fitted window shows every row including the taller ones (client " +
            std::to_string(w->grid().client_height()) + " of " + std::to_string(w->grid().content_height()) + ")");
    }

    // ---- mute a channel
    check(w->session().request_enabled(1, false).empty(), "muting channel 2 is accepted");
    wait_until(rig, w, 1500, [&] { return !w->session().model().row_enabled(1); });
    check(cell(w, 1, app::ColChannel).text == "2 off" && !w->session().model().row_enabled(1), "the muted channel shows off");
    // 40 timer ticks of 25 ms are 1 to 1.3 seconds on an idle PC: the wait leaves room for a busy one
    check(wait_until(rig, w, 10000, [&] { return !w->session().follow_up_active(); }), "the follow-up polling ends by itself");

    // ---- real mouse messages
    HWND grid = w->grid().hwnd();
    {
        // click the Expression cell of channel 3 (unknown -> seed 127), release without moving: typing starts
        LPARAM p = point_in_cell(w, 2, app::ColExpression);
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, p);
        check(w->grid().editor_visible() && w->session().editor().is_open(), "a click on an attribute cell opens the editor");
        SendMessageW(grid, WM_LBUTTONUP, 0, p);
        check(w->session().editor().typing(), "releasing without moving starts typing");
        HWND editor = w->grid().editor_window();
        SetWindowTextW(editor, L"90");
        SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
        check(controller.engine().channel_override(2, ChannelAttribute::Expression) == 90, "typing 90 and pressing Enter forces Expression");
        pump(rig, w);
        check(cell(w, 2, app::ColExpression).text == "90" && cell(w, 2, app::ColExpression).color == app::CellColor::Forced, "the cell shows the forced value");
        // an invalid entry is refused with the range
        SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        SendMessageW(editor, WM_LBUTTONUP, 0, 0);
        SendMessageW(grid, WM_LBUTTONUP, 0, 0);
        check(w->session().editor().typing(), "a click on the editor starts typing again");
        SetWindowTextW(editor, L"500");
        SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
        check(w->session().editor().last_error() == "Enter a value from 0 through 127.", "an out-of-range entry is refused with v1's message");
        {   // the message stands in a tooltip under the box
            HWND tip = nullptr;
            RECT at = {}, box = {};
            for (HWND h = FindWindowExW(nullptr, nullptr, TOOLTIPS_CLASSW, nullptr); h && !tip; h = FindWindowExW(nullptr, h, TOOLTIPS_CLASSW, nullptr))
                if (IsWindowVisible(h) && GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId()) tip = h;
            GetWindowRect(editor, &box);
            if (tip) GetWindowRect(tip, &at);
            MONITORINFO screen = {};
            screen.cbSize = sizeof screen;
            GetMonitorInfoW(MonitorFromWindow(editor, MONITOR_DEFAULTTONEAREST), &screen);
            const bool under = std::abs(at.left - box.left) < 12 || (at.left < box.left && screen.rcMonitor.right - at.right < 12);   // at the right edge it goes left
            check(tip && at.right <= screen.rcMonitor.right && at.bottom <= screen.rcMonitor.bottom, "that tooltip is wholly on the screen (ends at " + std::to_string(at.right) + "," + std::to_string(at.bottom) + " of " +
                std::to_string(screen.rcMonitor.right) + "," + std::to_string(screen.rcMonitor.bottom) + ")");
            check(tip && at.right - at.left > 100 && under && std::abs(at.top - box.bottom) < 12, "that message is shown in a tooltip under the box (tooltip " +
                (tip ? std::to_string(at.left) + "," + std::to_string(at.top) + " " + std::to_string(at.right - at.left) + "x" + std::to_string(at.bottom - at.top) : std::string("none")) +
                ", box " + std::to_string(box.left) + "," + std::to_string(box.bottom) + ")");
            const int hold = g_hold_ms;
            g_hold_ms = 0;   // it goes by itself after 2.5 seconds
            if (tip) check(save_window(tip, widen(outDir) + L"channels-tip.bmp"), "picture of the tooltip");
            g_hold_ms = hold;
        }
        check(controller.engine().channel_override(2, ChannelAttribute::Expression) == 90, "and changes nothing");
        // right-click on the forced cell releases it to Auto at once: no menu, no window
        w->grid().hide_editor(true);
        p = point_in_cell(w, 2, app::ColExpression);
        SendMessageW(grid, WM_RBUTTONDOWN, MK_RBUTTON, p);
        SendMessageW(grid, WM_RBUTTONUP, 0, p);
        pump(rig, w);
        check(controller.engine().channel_override(2, ChannelAttribute::Expression) == engine::ChannelOverrideState::kAutoValue,
            "right-click on a forced value releases it to Auto");
        check(!w->grid().editor_visible(), "and the editor is hidden");
        editor_window(rig, w, controller.engine(), outDir);
        // click on the Ch column toggles the channel
        LPARAM ch = point_in_cell(w, 1, app::ColChannel);
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, ch);
        SendMessageW(grid, WM_LBUTTONUP, 0, ch);
        wait_until(rig, w, 1500, [&] { return w->session().model().row_enabled(1); });
        check(w->session().model().row_enabled(1) && cell(w, 1, app::ColChannel).text == "2", "a click on Ch unmutes the channel again");
    }

    // ---- a scrub that creates the forced value (and so the song line and a taller row) must keep going
    {
        w->session().set_show_song_values(true);
        pump(rig, w);
        w->grid().hide_editor(true);
        pump(rig, w);
        const int row = 1;
        const bool hadLine = w->session().model().row_has_song_line(row);
        RECT cr = w->grid().cell_rect(row, app::ColVolume);
        const int x0 = (cr.left + cr.right) / 2, y0 = (cr.top + cr.bottom) / 2;
        SetMessageExtraInfo(static_cast<LPARAM>(0xFF515780u));
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x0, y0));
        SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 10, y0));
        for (int i = 2; i <= 6; ++i) SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 10 * i, y0));
        const bool gotLine = w->session().model().row_has_song_line(row);
        check(w->session().editor().scrubbing(), "the scrub is still running after the song line appeared (row had line before: " + std::to_string(hadLine) + ", now: " + std::to_string(gotLine) + ")");
        check(GetCapture() == grid, "the grid still holds the pointer capture");
        const int before = controller.engine().channel_override(row, ChannelAttribute::Volume);
        SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 100, y0));
        check(controller.engine().channel_override(row, ChannelAttribute::Volume) != before, "the value keeps following the drag after the re-layout");
        SendMessageW(grid, WM_LBUTTONUP, 0, MAKELPARAM(x0 + 100, y0));
        SetMessageExtraInfo(0);
        check(GetCapture() != grid, "the capture is released with the button");
        pump(rig, w);
        w->grid().hide_editor(true);
        w->session().set_show_song_values(false);
        pump(rig, w);
    }

    // ---- a finger drag: the same mouse messages, marked as touch in the extra information (SetMessageExtraInfo)
    // and without any real pointer: the value follows the distance the finger moved, and a finger that rests changes nothing.
    {
        w->session().set_show_song_values(false);   // the finger test works on plain rows
        pump(rig, w);
        const LPARAM touchSignature = static_cast<LPARAM>(0xFF515780u);
        w->grid().hide_editor(true);
        pump(rig, w);
        check(controller.engine().channel_override(0, ChannelAttribute::Volume) == 80, "finger test: Volume of channel 1 starts forced at 80");
        RECT cellRect = w->grid().cell_rect(0, app::ColVolume);
        const int x0 = (cellRect.left + cellRect.right) / 2, y0 = (cellRect.top + cellRect.bottom) / 2;
        SetMessageExtraInfo(touchSignature);
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x0, y0));
        check(w->session().editor().armed(), "finger test: touching an attribute cell arms the editor");
        SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 10, y0));   // more than the click threshold: scrubbing starts
        check(w->session().editor().scrubbing(), "finger test: a drag of ten pixels starts scrubbing");
        for (int i = 2; i <= 8; ++i) SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 10 * i, y0));   // 70 more pixels
        for (int i = 0; i < 60; ++i) SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 80, y0));      // the finger rests
        int forced = controller.engine().channel_override(0, ChannelAttribute::Volume);
        check(forced == 88, "finger test: 70 pixels right of where the scrub began is +8 (eight pixels per step), and resting changes nothing (got " + std::to_string(forced) + ")");
        // back to where the scrub began (the value is back at 80), then 40 pixels to the left of it: -5, and it stays there
        for (int i = 7; i >= 1; --i) SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 10 * i, y0));
        forced = controller.engine().channel_override(0, ChannelAttribute::Volume);
        check(forced == 80, "finger test: back at the place where the scrub began the value is the starting value again (got " + std::to_string(forced) + ")");
        for (int i = 0; i >= -3; --i) SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 10 * i, y0));
        for (int i = 0; i < 60; ++i) SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 - 30, y0));
        forced = controller.engine().channel_override(0, ChannelAttribute::Volume);
        check(forced == 75, "finger test: 40 pixels left of where the scrub began is -5 (not a rush to zero), and resting changes nothing (got " + std::to_string(forced) + ")");
        SendMessageW(grid, WM_LBUTTONUP, 0, MAKELPARAM(x0 - 30, y0));
        SetMessageExtraInfo(0);
        check(!w->session().editor().armed() && !w->session().editor().typing(), "finger test: lifting the finger after a drag does not start typing");
        pump(rig, w);
        w->grid().hide_editor(true);
        w->grid().set_current_cell(1, app::ColChannel);   // the touch moved the current cell; the keyboard part below expects this one
    }

    // ---- a finger through WM_POINTER messages (prompt 016 step 3.4): the grid reads the finger from the pointer message and gives
    // its scrub the touch-marked mouse messages; the system's pointer functions are replaced by a script (no touch hardware).
    {
        struct Script {
            static POINT& pos() { static POINT p; return p; }
            static bool& contact() { static bool c; return c; }
            static bool type_of(UINT id, UINT* t) { if (id != 1 && id != 2) return false; *t = ui::touch::kPtTouch; return true; }
            static bool position_of(UINT id, POINT* p, bool* c) { if (id != 1 && id != 2) return false; *p = pos(); *c = contact(); return true; }
        };
        ui::touch::PointerApi saved = ui::touch::pointer_api();
        ui::touch::pointer_api().type_of = Script::type_of;
        ui::touch::pointer_api().position_of = Script::position_of;
        w->grid().hide_editor(true);
        pump(rig, w);
        const int start = controller.engine().channel_override(0, ChannelAttribute::Volume);
        RECT cellRect = w->grid().cell_rect(0, app::ColVolume);
        const int x0 = (cellRect.left + cellRect.right) / 2, y0 = (cellRect.top + cellRect.bottom) / 2;
        auto send = [&](UINT message, UINT id, int x, int y, bool inContact) {
            POINT p = { x, y };
            ClientToScreen(grid, &p);
            Script::pos() = p;
            Script::contact() = inContact;
            // Straight to the page: Windows may refuse to send a pointer message for a finger it does not know (error 87).
            return CallWindowProcW(reinterpret_cast<WNDPROC>(GetWindowLongPtrW(grid, GWLP_WNDPROC)), grid, message, MAKEWPARAM(id, 0), 0);
        };
        send(ui::touch::kWmPointerDown, 1, x0, y0, true);
        check(w->session().editor().armed(), "pointer finger: touching an attribute cell arms the editor");
        send(ui::touch::kWmPointerDown, 2, x0 + 200, y0, true);   // a second finger is ignored
        for (int i = 1; i <= 7; ++i) send(ui::touch::kWmPointerUpdate, 1, x0 + 10 * i, y0, true);   // 70 pixels
        for (int i = 0; i < 60; ++i) send(ui::touch::kWmPointerUpdate, 1, x0 + 70, y0, true);       // the finger rests
        int forced = controller.engine().channel_override(0, ChannelAttribute::Volume);
        check(forced == start + 7, "pointer finger: 60 pixels right of where the scrub began (the first 10 start it) is +7 and resting changes nothing (got " + std::to_string(forced) + " from " + std::to_string(start) + ")");
        for (int i = 6; i >= 1; --i) send(ui::touch::kWmPointerUpdate, 1, x0 + 10 * i, y0, true);
        check(controller.engine().channel_override(0, ChannelAttribute::Volume) == start, "pointer finger: back at the touch point the value is the start value again");
        send(ui::touch::kWmPointerUp, 1, x0, y0, false);
        check(!w->session().editor().armed() && !w->session().editor().typing(), "pointer finger: lifting after a drag starts no typing");
        // a tap (no movement) starts typing, as a click does
        if (!std::getenv("MIDIBN_SMOKE_TOUCH_SCRUB")) send(ui::touch::kWmPointerDown, 1, x0, y0, true);
        if (!std::getenv("MIDIBN_SMOKE_TOUCH_SCRUB")) send(ui::touch::kWmPointerUp, 1, x0, y0, false);
        if (!std::getenv("MIDIBN_SMOKE_TOUCH_SCRUB")) check(w->session().editor().typing(), "pointer finger: a tap on a value starts typing");
        w->grid().hide_editor(true);
        ui::touch::pointer_api() = saved;
        pump(rig, w);
        w->grid().set_current_cell(1, app::ColChannel);
    }

    // ---- optional (MIDIBN_SMOKE_TOUCH_SCRUB=1, for a hand-run injector that sends ONE real touch point through the system, on
    // Internal Display only): prints READY with the centre of the Volume cell of channel 1 in screen pixels and its forced value, waits
    // for a drag on it and prints the value after the drag. Windows turns the touch into mouse messages here (the grid does not read
    // pointer messages), so this checks the system's conversion together with the scrub code.
    if (std::getenv("MIDIBN_SMOKE_TOUCH_SCRUB")) {
        w->grid().hide_editor(true);
        pump(rig, w);
        SetWindowPos(w->hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        RECT cellRect = w->grid().cell_rect(0, app::ColVolume);
        POINT centre = { (cellRect.left + cellRect.right) / 2, (cellRect.top + cellRect.bottom) / 2 };
        ClientToScreen(grid, &centre);
        int before = controller.engine().channel_override(0, ChannelAttribute::Volume);
        std::printf("READY %ld %ld value %d\n", centre.x, centre.y, before);
        std::fflush(stdout);
        wait_until(rig, w, 12000, [&] { return controller.engine().channel_override(0, ChannelAttribute::Volume) != before; });
        wait_until(rig, w, 2500, [&] { return false; });   // the rest of the drag, and the finger resting at the end
        SetWindowPos(w->hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        int after = controller.engine().channel_override(0, ChannelAttribute::Volume);
        std::printf("SCRUB value %d -> %d\n", before, after);
        check(after != before && after > before && after < 127, "a real finger drag to the right raises the value, and it stops where the finger stops");
        w->grid().hide_editor(true);
        w->grid().set_current_cell(1, app::ColChannel);
    }

    // ---- keyboard (DD-031): the keys reach the grid as ordinary WM_KEYDOWN messages
    {
        ui::ChannelGrid& g = w->grid();
        wchar_t name[64] = L"";
        GetWindowTextW(grid, name, 64);
        check(std::wstring(name) == L"MIDI channel grid", "the grid has an accessible name");
        check(g.current_row() == 1 && g.current_column() == app::ColChannel, "the current cell follows the last click (the Ch cell of channel 2)");
        SendMessageW(grid, WM_KEYDOWN, VK_HOME, 0);
        check(g.focus_cue_visible() == g.has_keyboard_focus(), "after a key press the focus rectangle follows the keyboard focus (DD-087)");
        SendMessageW(grid, WM_KEYDOWN, VK_UP, 0);
        SendMessageW(grid, WM_KEYDOWN, VK_UP, 0);
        SendMessageW(grid, WM_KEYDOWN, VK_UP, 0);
        check(g.current_row() == 0 && g.current_column() == 0, "Home and Up reach the first cell and stop there");
        SendMessageW(grid, WM_KEYDOWN, VK_DOWN, 0);
        SendMessageW(grid, WM_KEYDOWN, VK_DOWN, 0);
        SendMessageW(grid, WM_KEYDOWN, VK_DOWN, 0);
        for (int i = 0; i < app::ColVolume; ++i) SendMessageW(grid, WM_KEYDOWN, VK_RIGHT, 0);
        check(g.current_row() == 3 && g.current_column() == app::ColVolume, "arrow keys move the current cell");
        check(!g.key_down(VK_TAB, false) && !g.key_down('A', false), "Tab and letters are not used by the grid");
        // Enter starts typing in the Volume cell of channel 4; Enter in the edit control commits
        SendMessageW(grid, WM_KEYDOWN, VK_RETURN, 0);
        check(g.editor_visible() && w->session().editor().is_open() && w->session().editor().typing(), "Enter starts editing the current cell");
        HWND editor = g.editor_window();
        SetWindowTextW(editor, L"70");
        SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
        check(controller.engine().channel_override(3, ChannelAttribute::Volume) == 70, "typing 70 and Enter forces Volume of channel 4");
        pump(rig, w);
        // moving away closes the editor
        SendMessageW(grid, WM_KEYDOWN, VK_RIGHT, 0);
        check(!g.editor_visible() && g.current_column() == app::ColExpression, "an arrow key closes the editor and moves");
        // F2 then Escape cancels the edit and changes nothing
        SendMessageW(grid, WM_KEYDOWN, VK_F2, 0);
        check(w->session().editor().typing(), "F2 starts editing");
        SetWindowTextW(editor, L"55");
        SendMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!w->session().editor().typing() && controller.engine().channel_override(3, ChannelAttribute::Expression) !=55, "Escape cancels the edit");
        check(g.key_down(VK_ESCAPE, false), "Escape closes the still open editor");
        check(!g.editor_visible() && !g.key_down(VK_ESCAPE, false), "with nothing to cancel Escape is left to the window");
        // Delete releases a forced value, like right-click
        SendMessageW(grid, WM_KEYDOWN, VK_LEFT, 0);
        check(g.current_column() == app::ColVolume, "Left moves back");
        SendMessageW(grid, WM_KEYDOWN, VK_DELETE, 0);
        check(controller.engine().channel_override(3, ChannelAttribute::Volume) == engine::ChannelOverrideState::kAutoValue, "Delete releases a forced value to Auto");
        // Space mutes and unmutes the row's channel from any cell
        SendMessageW(grid, WM_KEYDOWN, VK_DOWN, 0);
        check(g.current_row() == 4, "Down");
        SendMessageW(grid, WM_KEYDOWN, VK_SPACE, 0);
        wait_until(rig, w, 1500, [&] { return !w->session().model().row_enabled(4); });
        check(!w->session().model().row_enabled(4) && cell(w, 4, app::ColChannel).text == "5 off", "Space mutes the current row's channel");
        SendMessageW(grid, WM_KEYDOWN, VK_SPACE, 0);
        wait_until(rig, w, 1500, [&] { return w->session().model().row_enabled(4); });
        check(w->session().model().row_enabled(4), "Space unmutes it again");
        // Enter on the Ch cell is a click on it
        SendMessageW(grid, WM_KEYDOWN, VK_HOME, 0);
        SendMessageW(grid, WM_KEYDOWN, VK_RETURN, 0);
        wait_until(rig, w, 1500, [&] { return !w->session().model().row_enabled(4); });
        check(!w->session().model().row_enabled(4) && !g.editor_visible(), "Enter on the Ch cell mutes the channel");
        SendMessageW(grid, WM_KEYDOWN, VK_SPACE, 0);
        wait_until(rig, w, 1500, [&] { return w->session().model().row_enabled(4); });
        check(w->session().model().row_enabled(4), "and Space unmutes it");
        // Enter on a cell that cannot be edited does nothing
        SendMessageW(grid, WM_KEYDOWN, VK_RIGHT, 0);
        SendMessageW(grid, WM_KEYDOWN, VK_RETURN, 0);
        check(!g.editor_visible(), "Enter on a read-only cell opens nothing");
        // a click makes its cell the current one
        LPARAM p = point_in_cell(w, 7, app::ColPan);
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, p);
        SendMessageW(grid, WM_LBUTTONUP, 0, p);
        check(g.current_row() == 7 && g.current_column() == app::ColPan, "a click makes its cell current");
        w->grid().hide_editor(false);
        check(g.key_down(VK_END, true) && g.current_row() == 15 && g.current_column() == app::kChannelColumnCount - 1, "Ctrl+End goes to the last cell");
        check(g.key_down(VK_HOME, true) && g.current_row() == 0 && g.current_column() == 0, "Ctrl+Home goes to the first cell");
        // one press moves by the rows in sight (one more or less where a row is taller), to the last row when all are in sight
        for (int down = 1; down >= 0; --down) {
            std::string way;
            bool good = true;
            for (int i = 0; good && i < 16 && g.current_row() != (down ? 15 : 0); ++i) {
                const int from = g.current_row(), top = g.cell_rect(-1, 0).bottom, left = down ? 15 - from : from;
                int whole = 0;
                for (int r = 0; r < 16; ++r) if (g.cell_rect(r, 0).top >= top && g.cell_rect(r, 0).bottom <= g.client_height()) ++whole;
                good = g.key_down(down ? VK_NEXT : VK_PRIOR, false);
                const int moved = down ? g.current_row() - from : from - g.current_row();
                good = good && moved >= std::min(left, std::max(1, whole - 1)) && moved <= (g.client_height() - top) / rig.ctx.px(22);
                way += std::to_string(from) + ">" + std::to_string(g.current_row()) + " (" + std::to_string(whole) + " in sight) ";
            }
            check(good && g.current_row() == (down ? 15 : 0), std::string(down ? "Page Down: " : "Page Up: ") + way);
        }
        check(g.key_down(VK_END, false) && g.current_column() == app::kChannelColumnCount - 1 && g.key_down(VK_HOME, false) && g.current_column() == 0, "End / Home");
    }

    // ---- nothing is repainted when nothing changed (the player is stopped here; no timer runs when idle)
    controller.stop_clicked();
    wait_until(rig, w, 1500, [&] { return !w->session().follow_up_active(); });
    pump(rig, w);
    UpdateWindow(grid);
    pump(rig, w);
    pump(rig, w);
    check(GetUpdateRect(grid, nullptr, FALSE) == FALSE, "an idle refresh repaints nothing");

    // ---- a column the user resized keeps its width, and the window re-fits
    {
        int before = w->grid().column_width(app::ColVolume);
        RECT volume = w->grid().cell_rect(-1, app::ColVolume);
        int borderX = volume.right - 1;
        int oldContent = w->grid().content_width();
        SendMessageW(grid, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(borderX, 5));
        SendMessageW(grid, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(borderX + 30, 5));
        SendMessageW(grid, WM_LBUTTONUP, 0, MAKELPARAM(borderX + 30, 5));
        pump(rig, w);
        check(w->grid().column_width(app::ColVolume) == before + 30, "dragging a heading border resizes the column");
        check(w->grid().content_width() == oldContent + 30, "the content grows with it");
        RECT c2;
        GetClientRect(w->hwnd(), &c2);
        check(fitted(w, false, false) && (c2.right >= w->grid().content_width() || g_screen.cx > 0 || GetSystemMetrics(SM_CXSCREEN) < w->grid().content_width()), "the auto-fitted window follows the new width");
    }

    w->session().set_show_song_values(true);   // as at start: forced cells get their second line (item 3)
    pump(rig, w);
    check(w->session().model().row_has_song_line(0), "Show song values: the row of a forced value is taller");
    pump(rig, w);   // the refit is posted by the grid and dispatched by the next pump
    check(fitted(w, true, true), "item 2 at 100%: the fitted window includes the taller rows (grid " + std::to_string(w->grid().client_height()) + " for " + std::to_string(w->grid().content_height()) + ")");
    // ---- screenshot at 100% and at 150%, with two rules in it
    {
        engine::ChannelRule scaled, shifted;
        scaled.percent = 80;
        shifted.shift = -10;
        shifted.high = 90;
        controller.engine().set_channel_rule(2, ChannelAttribute::Volume, scaled);
        controller.engine().set_channel_rule(3, ChannelAttribute::Expression, shifted);
        pump(rig, w);
        pump(rig, w);
    }
    check(w->write_bitmap(widen(outDir) + L"channels-100.bmp"), "the 100% screenshot is written");
    rig.ctx.set_scale(150);
    w->on_scale_changed();
    pump(rig, w);
    pump(rig, w);   // the refit is posted
    check(fitted(w, true, true), "item 2 at 150%: the fitted window includes the taller rows (grid " + std::to_string(w->grid().client_height()) + " for " + std::to_string(w->grid().content_height()) + ")");
    check(w->write_bitmap(widen(outDir) + L"channels-150.bmp"), "the 150% screenshot is written");
    w->session().set_show_song_values(false);   // these two checks count plain rows; the second lines of "Show song values" are tested above
    pump(rig, w);
    check(w->grid().content_height() == rig.ctx.px(23) + 16 * rig.ctx.px(22), "grid metrics follow the Application scale");
    rig.ctx.set_scale(100);
    w->on_scale_changed();
    pump(rig, w);

    // ---- a manual resize ends auto-fit; a narrow window scrolls
    {
        RECT wr;
        GetWindowRect(w->hwnd(), &wr);
        SendMessageW(w->hwnd(), WM_ENTERSIZEMOVE, 0, 0);
        SetWindowPos(w->hwnd(), nullptr, wr.left, wr.top, rig.ctx.px(900), rig.ctx.px(300), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(w->hwnd(), WM_EXITSIZEMOVE, 0, 0);
        pump(rig, w);
        check(!w->auto_fit_enabled(), "a manual resize ends auto-fit");
        check((GetWindowLongW(grid, GWL_STYLE) & WS_HSCROLL) != 0, "a narrow window shows the horizontal scroll bar");
        check((GetWindowLongW(grid, GWL_STYLE) & WS_VSCROLL) != 0, "a short window shows the vertical scroll bar");
        check(w->write_bitmap(widen(outDir) + L"channels-narrow.bmp"), "the narrow screenshot is written");
        SendMessageW(grid, WM_HSCROLL, SB_BOTTOM, 0);
        SendMessageW(grid, WM_VSCROLL, SB_BOTTOM, 0);
        RECT last = w->grid().cell_rect(15, app::ColPosition);
        RECT gc;
        GetClientRect(grid, &gc);
        check(last.right <= gc.right && last.bottom <= gc.bottom, "scrolling to the end brings the last cell into view");
        check(w->write_bitmap(widen(outDir) + L"channels-scrolled.bmp"), "the scrolled screenshot is written");
        SendMessageW(grid, WM_HSCROLL, SB_TOP, 0);
        SendMessageW(grid, WM_VSCROLL, SB_TOP, 0);
        // the keyboard scrolls the current cell into view
        {
            ui::ChannelGrid& g = w->grid();
            g.key_down(VK_END, true);
            RECT lastCell = g.cell_rect(15, app::ColPosition), view;
            GetClientRect(grid, &view);
            check(lastCell.right <= view.right && lastCell.bottom <= view.bottom && lastCell.left >= 0 && lastCell.top >= 0, "Ctrl+End scrolls the last cell into view");
            g.key_down(VK_HOME, true);
            RECT firstCell = g.cell_rect(0, 0);
            check(firstCell.left >= 0 && firstCell.top >= rig.ctx.px(23), "Ctrl+Home scrolls the first cell into view");
            g.key_down(VK_DOWN, false);
            g.key_down(VK_PRIOR, false);
        }
        // restore the fitted size for the rest of the run
        w->fit_window_to_grid(true);
    }

    // ---- Always on top and manual resize
    w->set_always_on_top(true);
    check((GetWindowLongW(w->hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, "Always on top");
    w->set_always_on_top(false);
    check((GetWindowLongW(w->hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) == 0, "Always on top off");
    SendMessageW(w->hwnd(), WM_SYSCOMMAND, 0x1F30, 0);
    check(w->always_on_top(), "the system menu item toggles it");
    SendMessageW(w->hwnd(), WM_SYSCOMMAND, 0x1F30, 0);

    // ---- a new file replaces the song: the window detaches, then attaches
    controller.stop_clicked();
    controller.open_file(path);
    w->on_refresh();   // the main window refreshes its companions right after the action
    check(w->session().model().detached() && w->session().model().detached_message() == "Loading new MIDI\xE2\x80\xA6", "loading detaches with v1's message");
    // "Adjust channels" while there is no song: the button opens it with grey, empty boxes; a middle click on the empty page does nothing
    SendMessageW(w->editor_button(), BM_CLICK, 0, 0);
    ui::ChannelEditorWindow* adjust = w->editor();
    const HWND box = adjust && adjust->hwnd() ? GetDlgItem(adjust->hwnd(), ui::ChannelEditorWindow::kFirstField) : nullptr;
    check(box && !IsWindowEnabled(box) && text_of(box).empty(), "no song: the boxes are grey and empty");
    const uint16_t chosen = adjust ? adjust->channels() : 0;
    SendMessageW(w->grid().hwnd(), WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(300, 60));
    for (int i = 0; i < 5; ++i) { MSG m; while (PeekMessageW(&m, w->hwnd(), 0, 0, PM_REMOVE)) DispatchMessageW(&m); }
    check(adjust && adjust->channels() == chosen, "no song: a middle click on the page does nothing");
    check(controller.engine().channel_snapshot() == nullptr, "monitoring is off while loading");
    bool attached = wait_until(rig, w, 10000, [&] { return !w->session().model().detached(); });
    check(attached, "the window attaches to the new song");
    check(controller.engine().channel_snapshot() != nullptr, "monitoring is back on");
    controller.open_file(temp_file("midibn-no-such-file.mid"));
    w->on_refresh();
    bool failed = wait_until(rig, w, 10000, [&] { return !controller.loading() && w->session().model().detached(); });
    check(failed && w->session().model().detached_message() == "MIDI loading failed. No MIDI file is loaded.", "a failed load leaves v1's message");
    controller.take_messages();
    check(load(rig, path), "the file loads again");
    pump(rig, w);
    check(!w->session().model().detached(), "and the window attaches again");
    pump(rig, w);
    check(box && IsWindow(box) && IsWindowEnabled(box) && text_of(box) == L"0", "with a song again the boxes can be used");
    if (adjust) adjust->close();

    // ---- close
    rig.controller->stop_clicked();
    pump(rig, w);
    check(controller.engine().channel_snapshot() != nullptr, "monitoring still on before close");
    window->close();
    check(!IsWindow(w->hwnd()) || w->hwnd() == nullptr, "the window is gone");
    check(controller.engine().channel_snapshot() == nullptr, "closing turns monitoring off");
    window.reset();
    // a second window can open afterwards
    window = ui::ChannelsWindow::create(rig.host);
    check(window != nullptr && controller.engine().channel_snapshot() != nullptr, "a new window opens and monitors again");
    window.reset();
    check(controller.engine().channel_snapshot() == nullptr, "destroying the window turns monitoring off");

    // The recording output saw the forced Volume (channel 1, controller 7, value 80).
    bool sawForced = false;
    for (size_t i = 0; i < rig.winmm->messages.size(); ++i) {
        const platform::RecordedMessage& m = rig.winmm->messages[i];
        if (m.kind == platform::RecordedMessage::Short && (m.packed & 0xFFFFFF) == (0xB0u | (7u << 8) | (80u << 16))) sawForced = true;
    }
    check(sawForced, "the output received the forced Volume");

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf(g_failures == 0 ? "CHANNELS WINDOW SMOKE: PASS\n" : "CHANNELS WINDOW SMOKE: FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
