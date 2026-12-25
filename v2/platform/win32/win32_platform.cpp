#include "win32_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

#include <memory>

namespace midibn {
namespace win32 {
namespace {

class Win32File : public platform::ByteSource {
public:
    Win32File(HANDLE handle, int64_t size) : handle_(handle), size_(size) {}
    ~Win32File() override { CloseHandle(handle_); }
    int64_t size() const override { return size_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset >= size_ || count == 0) return 0;
        if (offset != position_) {
            LARGE_INTEGER target;
            target.QuadPart = offset;
            if (!SetFilePointerEx(handle_, target, nullptr, FILE_BEGIN)) return 0;
            position_ = offset;
        }
        size_t total = 0;
        while (total < count) {
            DWORD chunk = static_cast<DWORD>(count - total > 0x40000000u ? 0x40000000u : count - total);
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

// a temporary file in the user's temporary folder that Windows deletes when the handle closes (also if the program ends).
class Win32Scratch : public platform::ScratchFile {
public:
    explicit Win32Scratch(HANDLE handle) : handle_(handle) {}
    ~Win32Scratch() override { CloseHandle(handle_); }
    int64_t size() const override { return size_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size_ || count == 0) return 0;
        if (static_cast<int64_t>(count) > size_ - offset) count = static_cast<size_t>(size_ - offset);
        if (!seek(offset)) return 0;
        size_t total = 0;
        while (total < count) {
            DWORD chunk = static_cast<DWORD>(count - total > 0x40000000u ? 0x40000000u : count - total);
            DWORD read = 0;
            if (!ReadFile(handle_, buffer + total, chunk, &read, nullptr) || read == 0) break;
            total += read;
            position_ += read;
        }
        return total;
    }
    bool append(const uint8_t* data, size_t count, std::string& error) override
    {
        if (!seek(size_)) { error = "The temporary file for the unpacked MIDI file could not be written."; return false; }
        size_t done = 0;
        while (done < count) {
            DWORD chunk = static_cast<DWORD>(count - done > 0x40000000u ? 0x40000000u : count - done);
            DWORD written = 0;
            if (!WriteFile(handle_, data + done, chunk, &written, nullptr) || written == 0) {
                error = "The temporary file for the unpacked MIDI file could not be written (the disk may be full).";
                return false;
            }
            done += written;
            position_ += written;
            size_ += written;
        }
        return true;
    }

private:
    bool seek(int64_t offset)
    {
        if (offset == position_) return true;
        LARGE_INTEGER target;
        target.QuadPart = offset;
        if (!SetFilePointerEx(handle_, target, nullptr, FILE_BEGIN)) return false;
        position_ = offset;
        return true;
    }
    HANDLE handle_;
    int64_t size_ = 0;
    int64_t position_ = 0;
};

} // namespace

// Windows opens a path of 260 characters or more only in its long form ("\\\\?\\C:\\..."; a network path "\\\\?\\UNC\\...").
std::wstring openable_path(const std::wstring& path)
{
    if (path.compare(0, 4, L"\\\\?\\") == 0) return path;
    const DWORD room = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (room < 248) return path;
    std::wstring full(room, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), room, &full[0], nullptr);
    if (length == 0 || length >= room) return path;
    full.resize(length);
    if (full.compare(0, 4, L"\\\\?\\") == 0) return full;
    return full.compare(0, 2, L"\\\\") == 0 ? L"\\\\?\\UNC" + full.substr(1) : L"\\\\?\\" + full;
}

std::unique_ptr<platform::ScratchFile> Win32FileSystem::create_scratch(std::string& error)
{
    wchar_t folder[MAX_PATH + 1], name[MAX_PATH + 1];
    if (GetTempPathW(MAX_PATH, folder) == 0 || GetTempFileNameW(folder, L"mbz", 0, name) == 0) {
        error = "No temporary file could be created.";
        return nullptr;
    }
    HANDLE handle = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        DeleteFileW(name);
        error = "No temporary file could be opened.";
        return nullptr;
    }
    return std::unique_ptr<platform::ScratchFile>(new Win32Scratch(handle));
}

std::wstring utf8_to_wide(const std::string& text)
{
    if (text.empty()) return std::wstring();
    int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], length);
    return result;
}

std::string wide_to_utf8(const std::wstring& text)
{
    if (text.empty()) return std::string();
    int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], length, nullptr, nullptr);
    return result;
}

std::unique_ptr<platform::ByteSource> Win32FileSystem::open_read(const std::string& path_utf8, std::string& error)
{
    HANDLE handle = CreateFileW(openable_path(utf8_to_wide(path_utf8)).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = "Could not open " + path_utf8 + " (Windows error " + std::to_string(GetLastError()) + ").";
        return nullptr;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(handle, &size)) {
        error = "Could not read the size of " + path_utf8 + ".";
        CloseHandle(handle);
        return nullptr;
    }
    return std::unique_ptr<platform::ByteSource>(new Win32File(handle, size.QuadPart));
}

ProcessMemory process_memory()
{
    ProcessMemory result;
    PROCESS_MEMORY_COUNTERS counters;
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
        result.peak_working_set = counters.PeakWorkingSetSize;
        result.peak_private = counters.PeakPagefileUsage;
        result.current_private = counters.PagefileUsage;
    }
    return result;
}

std::string describe_os()
{
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW info;
    ZeroMemory(&info, sizeof(info));
    info.dwOSVersionInfoSize = sizeof(info);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn getVersion = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    if (!getVersion || getVersion(&info) != 0) {
        info.dwOSVersionInfoSize = sizeof(OSVERSIONINFOW);
#pragma warning(suppress : 4996)  // fallback only; RtlGetVersion exists on XP and later
        GetVersionExW(reinterpret_cast<OSVERSIONINFOW*>(&info));
    }
    std::string text = "Windows " + std::to_string(info.dwMajorVersion) + "." + std::to_string(info.dwMinorVersion) +
        " build " + std::to_string(info.dwBuildNumber);
    std::string servicePack = wide_to_utf8(info.szCSDVersion);
    if (!servicePack.empty()) text += " " + servicePack;
    text += sizeof(void*) == 8 ? " (x64 process" : " (x86 process";
    typedef BOOL(WINAPI * IsWow64ProcessFn)(HANDLE, PBOOL);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    IsWow64ProcessFn isWow64 = kernel ? reinterpret_cast<IsWow64ProcessFn>(GetProcAddress(kernel, "IsWow64Process")) : nullptr;
    BOOL wow64 = FALSE;
    if (isWow64 && isWow64(GetCurrentProcess(), &wow64) && wow64) text += ", WOW64";
    return text + ")";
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
