// Test of the MIDI In window's device list: the "no devices" line is there at the first opening, and a tick or a device that
// comes or goes leaves the keyboard on its line.      exit 0 = pass, 1 = fail, 2 = could not run.
// No MIDI device is asked for or opened: the controller's few functions the window uses and the form it sits on are stand-ins below.
// Opens one window: run it on the hidden desktop (run-hidden.ps1).
#include "midi_in_window.h"
#include "controls.h"
#include <commctrl.h>
#include <cstdio>
#include <new>

using midibn::app::PlayerController;
namespace {
std::vector<PlayerController::LiveInputListItem> g_devices;
int g_failures = 0, g_checks = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); } }
midibn::win32::SynthForm* g_form = nullptr;
LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NOTIFY && g_form && g_form->on_notify) g_form->on_notify(reinterpret_cast<NMHDR*>(l));
    return DefWindowProcW(h, m, w, l);
}
PlayerController::LiveInputListItem device(const char* name)
{
    PlayerController::LiveInputListItem d;
    d.name = name;
    return d;
}
}

// ---- stand-ins
namespace midibn {
namespace app {
std::vector<PlayerController::LiveInputListItem> PlayerController::live_input_list() { return g_devices; }
std::string PlayerController::live_input_status_text() const { return "status"; }
void PlayerController::set_live_skips_queue(bool) {}
}
namespace win32 {
std::wstring synth_widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
HWND SynthForm::make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int*, DWORD ex)
{
    return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
}
HWND SynthForm::button(const wchar_t* text, int x, int y, int w, std::function<void()>, int h) { return make(L"BUTTON", text, WS_TABSTOP, x, y, w, h); }
HWND SynthForm::check(const wchar_t* text, int x, int y, int w, bool, std::function<void(bool)>) { return make(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 20); }
HWND tool_form_create(HWND, ui::UiContext* ctx, const wchar_t* title, int width, int height, SynthForm* form, bool)
{
    form->ctx = ctx;
    form->hwnd = CreateWindowW(L"ReviewForm", title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    g_form = form;
    return form->hwnd;
}
void tool_form_keyboard(HWND, bool) {}
}
}

int main()
{
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&cc);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ReviewForm";
    RegisterClassW(&wc);
    midibn::ui::UiContext ctx;
    // never constructed: the window only reads two switches of it (off here) and calls the stand-ins above
    std::vector<unsigned char> raw(sizeof(PlayerController) + 64);
    PlayerController* controller = reinterpret_cast<PlayerController*>((reinterpret_cast<uintptr_t>(raw.data()) + 63) & ~static_cast<uintptr_t>(63));
    {
        midibn::win32::MidiInWindow window(controller);
        window.set_device = [](const std::string& name, bool ticked) { for (auto& d : g_devices) if (d.name == name) d.ticked = ticked; };
        window.show(nullptr, &ctx);
        HWND list = window.hwnd() ? FindWindowExW(window.hwnd(), nullptr, WC_LISTVIEWW, nullptr) : nullptr;
        if (!list) { std::printf("ERROR: the window or its list was not made\n"); return 2; }
        wchar_t text[128] = {};
        if (ListView_GetItemCount(list) > 0) ListView_GetItemText(list, 0, 0, text, 128);
        check(std::wstring(text) == L"(no MIDI input devices found)", "no devices: the list says so at the first opening");

        g_devices = { device("Alpha"), device("Bravo"), device("Charlie"), device("Delta") };
        window.refresh();
        check(ListView_GetItemCount(list) == 4, "four devices are listed");
        const UINT both = LVIS_FOCUSED | LVIS_SELECTED;
        ListView_SetItemState(list, 2, both, both);
        ListView_SetCheckState(list, 2, TRUE);   // what Space does
        check(g_devices[2].ticked, "the tick reaches the device");
        check(ListView_GetCheckState(list, 2) != 0, "the tick is shown");
        check(ListView_GetNextItem(list, -1, LVNI_FOCUSED) == 2 && ListView_GetNextItem(list, -1, LVNI_SELECTED) == 2, "after a tick the keyboard is still on its line");
        g_devices[1].connected = false;
        window.refresh();
        ListView_GetItemText(list, 1, 0, text, 128);
        check(std::wstring(text) == L"Bravo   (not connected)", "an unplugged device is marked");
        check(ListView_GetNextItem(list, -1, LVNI_FOCUSED) == 2, "after an unplugging the keyboard is still on its line");
        g_devices.erase(g_devices.begin());
        window.refresh();
        check(ListView_GetItemCount(list) == 3 && ListView_GetNextItem(list, -1, LVNI_FOCUSED) == 1, "a device before it left the list: the keyboard went along with its line");
        check(ListView_GetCheckState(list, 1) != 0 && ListView_GetCheckState(list, 0) == 0, "the ticks went along too");
        g_devices.clear();
        window.refresh();
        check(ListView_GetItemCount(list) == 1, "all devices gone: the one line that says so");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
