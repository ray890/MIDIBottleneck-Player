#include "settings_file.h"
#include "../../synths/win-integrated/openable_path.h"   //
#include "../../synths/win-integrated/settings_file_lock.h"

#include <windows.h>
#include <shlobj.h>

#include <cstdio>

namespace midibn {
namespace win32 {
namespace {

const wchar_t kPortableName[] = L"MIDIBottleneck Player.ini";
const wchar_t kFolderName[] = L"MIDIBottleneck Player";
const wchar_t kFileName[] = L"settings.ini";

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring wide(const std::string& s)
{
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string error_detail(const char* what, DWORD code, const std::wstring& path)
{
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "Windows error %lu while %s ", static_cast<unsigned long>(code), what);
    return std::string(buffer) + narrow(path);
}

// a virus scanner or a backup program holds a file that was just written for some milliseconds. `action` is tried again
// for up to 100 ms while another program is in the way; `file` marked read-only is no such case.
template <class Action>
bool past_a_short_hold(const std::wstring& file, DWORD& code, Action action)
{
    for (int attempt = 0;; ++attempt) {
        if (action()) return true;
        code = GetLastError();
        if (attempt == 5 || (code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION && code != ERROR_ACCESS_DENIED)) return false;
        const DWORD attributes = GetFileAttributesW(file.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) != 0) return false;
        Sleep(20);
    }
}

class Win32SettingsIo : public app::SettingsIo {
public:
    explicit Win32SettingsIo(const std::wstring& path) : path_(synths::openable_path(path)) {}   // also in a folder with a very long name

    ReadResult read(std::string& bytes, std::string& detail) override
    {
        bytes.clear();
        if (path_.empty()) return ReadResult::Missing;
        HANDLE file = INVALID_HANDLE_VALUE;
        DWORD code = 0;
        if (!past_a_short_hold(path_, code, [&] {
                file = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                return file != INVALID_HANDLE_VALUE;
            })) {
            if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return ReadResult::Missing;
            detail = error_detail("opening", code, path_);
            return ReadResult::Failed;
        }
        // Up to the parser's limit plus one byte: a bigger file is not ours and the parser calls it damaged.
        const DWORD limit = static_cast<DWORD>(midibn::app::kMaximumSettingsFileBytes + 1);
        bytes.resize(limit);
        DWORD got = 0;
        BOOL ok = ReadFile(file, &bytes[0], limit, &got, nullptr);
        code = GetLastError();
        CloseHandle(file);
        if (!ok) {
            bytes.clear();
            detail = error_detail("reading", code, path_);
            return ReadResult::Failed;
        }
        bytes.resize(got);
        return ReadResult::Ok;
    }

    bool write_atomic(const std::string& bytes, std::string& detail) override
    {
        if (path_.empty()) { detail = "No folder for the settings file was found."; return false; }
        const size_t slash = path_.find_last_of(L"\\/");
        if (slash != std::wstring::npos) CreateDirectoryW(path_.substr(0, slash).c_str(), nullptr);   // one level; fails harmlessly when it exists
        const std::wstring temp = path_ + L".tmp";
        HANDLE file = INVALID_HANDLE_VALUE;
        DWORD code = 0;
        if (!past_a_short_hold(temp, code, [&] {
                file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                return file != INVALID_HANDLE_VALUE;
            })) { detail = error_detail("creating", code, temp); return false; }
        DWORD written = 0;
        BOOL ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        code = GetLastError();
        if (ok && written == bytes.size()) ok = FlushFileBuffers(file), code = GetLastError();
        else ok = FALSE;
        CloseHandle(file);
        if (!ok) {
            DeleteFileW(temp.c_str());
            detail = error_detail("writing", code, temp);
            return false;
        }
        if (!past_a_short_hold(path_, code, [&] { return MoveFileExW(temp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0; })) {
            DeleteFileW(temp.c_str());
            detail = error_detail("replacing", code, path_);
            return false;
        }
        return true;
    }

    // the whole damaged file, copied beside it under a name that is still free. Read and written piece by piece (Windows 98
    // has no CopyFileW).
    bool keeps_copies() const override { return !path_.empty(); }
    bool keep_copy(std::string& where, std::string& detail) override
    {
        HANDLE from = INVALID_HANDLE_VALUE, to = INVALID_HANDLE_VALUE;
        DWORD code = 0;
        if (!past_a_short_hold(path_, code, [&] {
                from = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                return from != INVALID_HANDLE_VALUE;
            })) { detail = error_detail("opening", code, path_); return false; }
        std::wstring copy;
        for (int number = 1; number <= 99 && to == INVALID_HANDLE_VALUE; ++number) {
            copy = wide(app::damaged_settings_copy_name(narrow(path_), number));
            to = CreateFileW(copy.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            code = GetLastError();
            if (to == INVALID_HANDLE_VALUE && code != ERROR_FILE_EXISTS && code != ERROR_ALREADY_EXISTS && GetFileAttributesW(copy.c_str()) == INVALID_FILE_ATTRIBUTES) break;
        }
        if (to == INVALID_HANDLE_VALUE) { CloseHandle(from); detail = error_detail("creating", code, copy); return false; }
        std::string piece(64 * 1024, '\0');
        DWORD got = 0, put = 0;
        BOOL ok = TRUE;
        while ((ok = ReadFile(from, &piece[0], static_cast<DWORD>(piece.size()), &got, nullptr)) != FALSE && got > 0)
            if (!WriteFile(to, piece.data(), got, &put, nullptr) || put != got) { ok = FALSE; break; }
        if (ok) ok = FlushFileBuffers(to);
        code = GetLastError();
        CloseHandle(from);
        CloseHandle(to);
        if (!ok) { DeleteFileW(copy.c_str()); detail = error_detail("copying", code, path_); return false; }
        where = narrow(copy);   // shown to the user: without the mark for very long paths
        if (where.compare(0, 8, "\\\\?\\UNC\\") == 0) where = "\\\\" + where.substr(8);
        else if (where.compare(0, 4, "\\\\?\\") == 0) where.erase(0, 4);
        return true;
    }

    void lock() override { if (!path_.empty()) lock_.reset(new synths::SettingsFileLock(path_)); }
    void unlock() override { lock_.reset(); }

private:
    std::unique_ptr<synths::SettingsFileLock> lock_;
    std::wstring path_;
};

} // namespace

static std::wstring g_appDataOverride;

std::wstring default_settings_path(bool& portable)
{
    portable = false;
    std::wstring exe(4096, L'\0');   // a program in a folder with a very long name did not find the settings file beside it
    const DWORD length = GetModuleFileNameW(nullptr, &exe[0], static_cast<DWORD>(exe.size()));
    if (length > 0 && length < exe.size()) {
        std::wstring folder = exe.substr(0, length);
        const size_t slash = folder.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            const std::wstring candidate = folder.substr(0, slash + 1) + kPortableName;
            const DWORD attributes = GetFileAttributesW(synths::openable_path(candidate).c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                portable = true;
                return candidate;
            }
        }
    }
    if (!g_appDataOverride.empty()) return g_appDataOverride + L"\\" + kFolderName + L"\\" + kFileName;
    wchar_t appData[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData))) return std::wstring();
    return std::wstring(appData) + L"\\" + kFolderName + L"\\" + kFileName;
}

void set_appdata_override_for_tests(const std::wstring& folder) { g_appDataOverride = folder; }

std::wstring default_synth_settings_path()
{
    bool portable = false;
    const std::wstring base = default_settings_path(portable);
    if (base.empty()) return std::wstring();
    const size_t slash = base.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return std::wstring();
    return base.substr(0, slash + 1) + (portable ? L"MIDIBottleneck Player synth.ini" : L"synth.ini");
}

std::unique_ptr<app::SettingsIo> make_settings_io(const std::wstring& explicitPath)
{
    std::wstring path = explicitPath;
    if (path.empty()) {
        bool portable = false;
        path = default_settings_path(portable);
    }
    return std::unique_ptr<app::SettingsIo>(new Win32SettingsIo(path));
}

} // namespace win32
} // namespace midibn
