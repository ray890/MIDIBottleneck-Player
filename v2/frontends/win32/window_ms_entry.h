// The number typed in the "Effective playback speed window" dialog (apart from the window, so it can be tested).
#pragma once
#include <cstdio>
#include <cwchar>
#include <string>

namespace midibn {
namespace ui {

// The number in `text`, with `decimal` (Windows' decimal sign, often a comma) or a full stop before the decimals. False when there is
// none. `whole` (optional) tells whether the whole text was the number.
inline bool read_ms_entry(std::wstring text, wchar_t decimal, double& value, bool* whole = nullptr)
{
    for (size_t i = 0; i < text.size(); ++i)
        if (decimal != L'.' && text[i] == decimal) text[i] = L'.';
    wchar_t* end = nullptr;
    value = std::wcstod(text.c_str(), &end);
    if (whole) *whole = *end == L'\0';
    return end != text.c_str();
}

// The number as the box shows it: three decimals after Windows' decimal sign, as the rest of the Player shows numbers.
inline std::wstring format_ms_entry(double value, wchar_t decimal)
{
    char digits[64];
    std::snprintf(digits, sizeof digits, "%.3f", value);
    std::wstring text;
    for (const char* c = digits; *c; ++c) text += *c == '.' && decimal != L'\0' ? decimal : static_cast<wchar_t>(*c);
    return text;
}

// True for a window length the player takes: 25 to 10,000 ms.
inline bool window_ms_allowed(double value) { return value >= 25.0 && value <= 10000.0; }   // this way round "nan" is refused too

} // namespace ui
} // namespace midibn
