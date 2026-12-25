// desktop-common/src/sf2_for_bassmidi.h with Windows' files. path: exactly what BASSMIDI will be given.
#pragma once
#include "openable_path.h"
#include "sf2_for_bassmidi.h"

namespace midibn {
namespace synths {

// A file that cannot be read is left to BASSMIDI's own words.
inline dsynth::Sf2ForBassmidi look_at_sf2_file(const std::wstring& path)
{
    const HANDLE f = CreateFileW(openable_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return dsynth::Sf2ForBassmidi();
    DWORD high = 0;
    const DWORD low = GetFileSize(f, &high);
    const uint64_t size = (static_cast<uint64_t>(high) << 32) | low;
    const bool packed = path.size() >= 4 && _wcsicmp(path.c_str() + path.size() - 4, L"pack") == 0;
    const dsynth::Sf2ForBassmidi r = dsynth::look_at_sf2(size, [f](uint64_t at, void* to, size_t bytes) {
        LONG up = static_cast<LONG>(at >> 32);
        DWORD got = 0;
        if (SetFilePointer(f, static_cast<LONG>(at & 0xFFFFFFFFu), &up, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return false;
        return ReadFile(f, to, static_cast<DWORD>(bytes), &got, nullptr) && got == bytes;
    }, packed);
    CloseHandle(f);
    return r;
}

} // namespace synths
} // namespace midibn
