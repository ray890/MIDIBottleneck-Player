// a name out of a sound file or an .sfz as UTF-8, which is what the programs show.
#pragma once
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <string>

namespace midibn {

#if defined(_WIN32)
// A DLS file's own name is in the letters of the PC that made it (the format gives no code page); a program shows UTF-8. What is no UTF-8 is read in this PC's letters.
inline std::string utf8_name(const std::string& s)
{
    const int n = static_cast<int>(s.size()); if (n == 0 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), n, nullptr, 0) > 0) return s;
    std::wstring w(s.size(), L'\0'); w.resize(static_cast<size_t>(std::max(0, MultiByteToWideChar(CP_ACP, 0, s.data(), n, &w[0], n)))); if (w.empty()) return s;
    std::string u(w.size() * 3, '\0'); u.resize(static_cast<size_t>(std::max(0, WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &u[0], static_cast<int>(u.size()), nullptr, nullptr)))); return u.empty() ? s : u;
}
#else   // a name that is no UTF-8 is read in Windows' western letters, as most of these files were made with
inline std::string utf8_name(const std::string& s)
{
    bool good = true;
    for (size_t i = 0; good && i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]); const size_t more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
        good = more != 9 && i + more < s.size(); for (size_t k = 1; good && k <= more; ++k) good = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80; i += more + 1;
    }
    if (good) return s;
    std::string u; for (const char ch : s) { const unsigned char c = static_cast<unsigned char>(ch); if (c < 0x80) u += ch; else if (c >= 0xA0) { u += static_cast<char>(0xC0 | (c >> 6)); u += static_cast<char>(0x80 | (c & 63)); } else u += '?'; }
    return u;
}
#endif

} // namespace midibn
