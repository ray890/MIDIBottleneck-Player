// Put before controls.cpp and ui_common.cpp of the program under test (compiler option /FI): their painting goes into a picture that
// stays between paints, as the screen does, only inside the region Windows wants repainted; colours come from a chosen scheme; texts are counted.
#pragma once
#include <windows.h>
HDC probe_begin_paint(HWND window, PAINTSTRUCT* ps);
BOOL probe_end_paint(HWND window, const PAINTSTRUCT* ps);
BOOL probe_rect_visible(HDC dc, const RECT* rect);
DWORD probe_sys_color(int index);
int probe_draw_text(HDC dc, const wchar_t* text, int count, RECT* rect, UINT format);
BOOL probe_text_extent(HDC dc, const wchar_t* text, int count, SIZE* size);
#ifndef PROBE_IMPLEMENTATION
#undef DrawTextW
#undef GetTextExtentPoint32W
#define BeginPaint probe_begin_paint
#define EndPaint probe_end_paint
#define RectVisible probe_rect_visible
#define GetSysColor probe_sys_color
// two programs of a test would take these from each other; the test sends the focus messages itself
#define SetFocus(window) ((void)(window))
#define SetCapture(window) ((void)(window))
#define ReleaseCapture() ((void)0)
#define DrawTextW probe_draw_text
#define GetTextExtentPoint32W probe_text_extent
#endif
