// Windows 98 SE fork: replaces platform/win32/win32_platform.cpp (same header, same names). Differences:
//  - UTF-8 <-> UTF-16 is done here (no dependence on code page 65001, which Windows 98 may lack);
//  - files are opened through the ANSI API (CreateFileA via the w98_wapi.h shim) and read with SetFilePointer, not
//    SetFilePointerEx / GetFileSizeEx (not in Windows 98);
//  - memory figures come from GlobalMemoryStatus / the process is not asked for PSAPI counters (psapi.dll is absent);
//  - the Windows version comes from GetVersionExA.
#include "win32_platform.h"

#include <windows.h>

#include <memory>

namespace midibn {
namespace win32 {
namespace {

class Win98File : public platform::ByteSource {
public:
    Win98File(HANDLE handle, int64_t size) : handle_(handle), size_(size) {}
    ~Win98File() override { CloseHandle(handle_); }
    int64_t size() const override { return size_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset >= size_ || count == 0) return 0;
        if (offset != position_) {
            LONG high = static_cast<LONG>(offset >> 32);
            DWORD low = SetFilePointer(handle_, static_cast<LONG>(offset & 0xFFFFFFFF), &high, FILE_BEGIN);
            if (low == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return 0;
            position_ = offset;
        }
        size_t total = 0;
        while (total < count) {
            DWORD chunk = static_cast<DWORD>(count - total > 0x1000000u ? 0x1000000u : count - total);
            DWORD read = 0;
            if (!ReadFile(handle_, buffer + total, chunk, &read, nullptr) || read == 0) break;
            total += read;
            position_ += read;
        }
        return total;
    }

private:
    HANDLE handle_;
    int64_t size_;
    int64_t position_ = 0;
};

} // namespace

std::wstring utf8_to_wide(const std::string& text)
{
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        uint32_t cp = c;
        int extra = 0;
        if (c >= 0xF0 && c < 0xF8) { cp = c & 0x07; extra = 3; }
        else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; }
        else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
        if (c >= 0x80 && extra == 0) { out.push_back(L'?'); ++i; continue; }
        size_t j = i + 1;
        for (int k = 0; k < extra; ++k, ++j) {
            if (j >= text.size() || (static_cast<unsigned char>(text[j]) & 0xC0) != 0x80) { cp = 0xFFFD; break; }
            cp = (cp << 6) | (static_cast<unsigned char>(text[j]) & 0x3F);
        }
        i = j;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        } else out.push_back(static_cast<wchar_t>(cp));
    }
    return out;
}

std::string wide_to_utf8(const std::wstring& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t cp = static_cast<uint16_t>(text[i]);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < text.size() && static_cast<uint16_t>(text[i + 1]) >= 0xDC00 &&
            static_cast<uint16_t>(text[i + 1]) < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<uint16_t>(text[i + 1]) - 0xDC00);
            ++i;
        }
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) { out.push_back(static_cast<char>(0xC0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// Windows 95 and 98 know no long form of a path (win32_platform.cpp), and this program opens files by the older functions: as it is.
std::wstring openable_path(const std::wstring& path) { return path; }

std::unique_ptr<platform::ByteSource> Win32FileSystem::open_read(const std::string& path_utf8, std::string& error)
{
    HANDLE handle = CreateFileW(utf8_to_wide(path_utf8).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = "Could not open " + path_utf8 + " (Windows error " + std::to_string(GetLastError()) + ").";
        return nullptr;
    }
    DWORD high = 0;
    DWORD low = GetFileSize(handle, &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) {
        error = "Could not read the size of " + path_utf8 + ".";
        CloseHandle(handle);
        return nullptr;
    }
    int64_t size = (static_cast<int64_t>(high) << 32) | low;
    return std::unique_ptr<platform::ByteSource>(new Win98File(handle, size));
}

// no temporary file in the 9x player (no new imports); a ZIP file's MIDI file is unpacked to memory.
std::unique_ptr<platform::ScratchFile> Win32FileSystem::create_scratch(std::string& error)
{
    (void)error;
    return nullptr;
}

ProcessMemory process_memory()
{
    // No PSAPI on Windows 98: report the system-wide figure for the page file in use as an upper estimate.
    ProcessMemory result;
    MEMORYSTATUS status;
    status.dwLength = sizeof(status);
    GlobalMemoryStatus(&status);
    result.current_private = static_cast<uint64_t>(status.dwTotalPageFile - status.dwAvailPageFile);
    result.peak_private = result.current_private;
    result.peak_working_set = result.current_private;
    return result;
}

std::string describe_os()
{
    OSVERSIONINFOA info;
    std::memset(&info, 0, sizeof(info));
    info.dwOSVersionInfoSize = sizeof(info);
    GetVersionExA(&info);
    std::string text = "Windows " + std::to_string(info.dwMajorVersion) + "." + std::to_string(info.dwMinorVersion) + " build " +
        std::to_string(info.dwBuildNumber & 0xFFFF);
    if (info.szCSDVersion[0] != 0) text += std::string(" ") + info.szCSDVersion;
    return text + " (x86 process)";
}

int64_t performance_counter()
{
    LARGE_INTEGER value;
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

double milliseconds_since(int64_t start_counter)
{
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(performance_counter() - start_counter) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

} // namespace win32
} // namespace midibn
