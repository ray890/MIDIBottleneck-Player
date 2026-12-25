// Test of the number typed in the "Effective playback speed window" dialog.      exit 0 = pass, 1 = fail
#include "window_ms_entry.h"
#include <cstdio>

using namespace midibn::ui;
namespace {
int g_failures = 0, g_checks = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); } }
bool taken(const wchar_t* text, wchar_t decimal, double& v)
{
    bool whole = false;
    return read_ms_entry(text, decimal, v, &whole) && whole && window_ms_allowed(v);
}
}
int main()
{
    double v = 0;
    check(taken(L"250.000", L'.', v) && v == 250.0, "250.000 is taken");
    check(taken(L"300,5", L',', v) && v == 300.5, "300,5 is taken where the comma is the decimal sign");
    check(taken(L"25", L'.', v) && taken(L"10000", L'.', v), "the limits are taken");
    check(!taken(L"24.9", L'.', v) && !taken(L"10001", L'.', v), "outside the limits is refused");
    check(!taken(L"", L'.', v) && !taken(L"abc", L'.', v) && !taken(L"250 x", L'.', v), "text is refused");
    check(!taken(L"inf", L'.', v), "inf is refused");
    check(!taken(L"nan", L'.', v), "nan is refused");
    // the number shown
    check(format_ms_entry(300.5, L',') == L"300,500" && format_ms_entry(300.5, L'.') == L"300.500", "the number shows Windows' decimal sign");
    check(format_ms_entry(10000.0, L',') == L"10000,000" && format_ms_entry(25.0, 0) == L"25.000", "the limits are shown");
    check(taken(format_ms_entry(300.5, L',').c_str(), L',', v) && v == 300.5 && taken(L"300.5", L',', v) && v == 300.5, "what is shown, and a full stop, are taken where the comma is the sign");
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
