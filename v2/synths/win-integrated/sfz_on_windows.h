// desktop-common/src/sfz_for_bassmidi.h with Windows' files. path: exactly what BASSMIDI will be given.
#pragma once
#include "openable_path.h"
#include "sfz_for_bassmidi.h"

namespace midibn {
namespace synths {

inline std::wstring wide_text(const std::string& s, UINT page, DWORD flags)
{
    const int n = s.empty() ? 0 : MultiByteToWideChar(page, flags, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n > 0 ? static_cast<size_t>(n) : 0, L'\0');
    if (n > 0) MultiByteToWideChar(page, flags, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

inline dsynth::SfzForBassmidi look_at_sfz_file(const std::wstring& path)
{
#ifdef _M_IX86   // the reader is compiled for SSE2 (ownsynth_lib.cmake); a processor without it leaves the file to BASSMIDI, as before
    if (!IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE)) return dsynth::SfzForBassmidi();
#endif
    std::string name;
    const int n = path.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0, nullptr, nullptr);
    if (n > 0) { name.resize(static_cast<size_t>(n)); WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), &name[0], n, nullptr, nullptr); }
    const auto open = [](const std::wstring& w) { return CreateFileW(openable_path(w).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); };
    const auto read = [&](const std::string& p, std::vector<uint8_t>& out) -> bool {
        HANDLE h = open(wide_text(p, CP_UTF8, 0));
        if (h == INVALID_HANDLE_VALUE) return false;
        const DWORD size = GetFileSize(h, nullptr);
        bool ok = size <= 16u * 1024 * 1024;   // the reader's own limit for a text
        if (ok) { out.resize(size); DWORD got = 0; ok = size == 0 || (ReadFile(h, out.data(), size, &got, nullptr) && got == size); }
        CloseHandle(h);
        return ok;
    };
    // A name with letters outside ASCII may be written in UTF-8 or in the PC's own letters: found either way counts as found.
    const auto there = [&](const std::string& p) -> int {
        int found = 0;
        for (const UINT page : { static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP) }) {
            HANDLE h = open(wide_text(p, page, 0));
            if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); return 1; }
            const DWORD why = GetLastError();
            if (why == ERROR_ACCESS_DENIED || why == ERROR_SHARING_VIOLATION) found = 2;   // there, and cannot be opened
        }
        return found;
    };
    // BASSMIDI joins the .sfz's folder and the name in 260 BYTES of UTF-8, where an accented letter takes two and a Japanese one
    // three. Measured (every length around the ends, folders of 60 to 200 characters, sample, default_path and #include, BASSMIDI 2.4): the
    // 32-bit one ends the program from exactly 260 bytes, the 64-bit one from 280, and there 260 to 279 bytes still play while the path has
    // fewer than 260 characters. So no length from 260 on is safe everywhere.
#ifdef _M_IX86
    const size_t spare = 0;
#else
    const size_t spare = 20;
#endif
    const auto length = [spare](const std::string& p) { return std::max(wide_text(p, CP_UTF8, 0).size(), p.size() - std::min(p.size(), spare)); };
    try {
        return dsynth::look_at_sfz(name, read, there, length, MAX_PATH, true);
    } catch (const std::exception&) { return dsynth::SfzForBassmidi(); }   // no memory: BASSMIDI decides
}

} // namespace synths
} // namespace midibn
