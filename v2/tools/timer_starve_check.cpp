// stand-alone model of the player's message loop. Build: cl /EHsc timer_starve_check.cpp user32.lib   Run: timer_starve_check 0 (plain loop: expect "NOT delivered", exit 1)
// and timer_starve_check 1 (the loop of main.cpp with the WM_TIMER-only request: expect the timer delivered after about 1000 ms, exit 0). Opens one small window; ends itself within 6 s.
#include <windows.h>
#include <stdio.h>
// Models the player: a pacer thread posts a message every 16 ms once the last was handled; the handler invalidates; paint takes paintMs.
static HWND g; static volatile LONG pending; static int paintMs = 40; static DWORD timerAt = 0; static volatile LONG done = 0;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_APP + 1) { InvalidateRect(h, 0, FALSE); InterlockedExchange(&pending, 0); return 0; }
    if (m == WM_PAINT) { PAINTSTRUCT ps; BeginPaint(h, &ps); Sleep(paintMs); EndPaint(h, &ps); return 0; }
    if (m == WM_TIMER) { timerAt = GetTickCount(); KillTimer(h, 1); PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static DWORD WINAPI pacer(void*) { while (!done) { Sleep(16); if (!InterlockedCompareExchange(&pending, 1, 0)) PostMessageW(g, WM_APP + 1, 0, 0); } return 0; }
int main(int argc, char** argv) {
    bool fix = argc > 1 && argv[1][0] == '1';
    WNDCLASSW wc = {}; wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(0); wc.lpszClassName = L"S"; RegisterClassW(&wc);
    g = CreateWindowW(L"S", L"s", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, 0, 0, wc.hInstance, 0);
    ShowWindow(g, SW_SHOWNOACTIVATE);
    DWORD start = GetTickCount(); SetTimer(g, 1, 1000, 0); CreateThread(0, 0, pacer, 0, 0, 0);
    DWORD last = start; MSG m;
    for (;;) {
        if (GetTickCount() - start > 6000) { printf("fix=%d: timer NOT delivered in 6 s\n", fix); return 1; }
        bool have = false;
        if (fix && GetTickCount() - last >= 50) have = PeekMessageW(&m, 0, WM_TIMER, WM_TIMER, PM_REMOVE) != 0;
        if (!have && GetMessageW(&m, 0, 0, 0) <= 0) break;
        if (m.message == WM_TIMER) last = GetTickCount();
        DispatchMessageW(&m);
    }
    done = 1;
    printf("fix=%d: timer (1000 ms) delivered after %lu ms\n", fix, timerAt - start); return 0;
}
