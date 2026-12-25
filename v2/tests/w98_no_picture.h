// put before each file by the build line of w98_no_picture_tests.cpp (/FI): the test decides whether a picture can be made
#pragma once
#include <windows.h>
HBITMAP WINAPI test_bitmap(HDC dc, int w, int h);
#define CreateCompatibleBitmap test_bitmap
