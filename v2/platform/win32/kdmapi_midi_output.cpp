// KDMAPI MIDI output: port of v1 src/KdmApiMidiOutput.cs (line references are
// to that file). The provider DLL is only loaded by DynamicKdmApiNative::load,
// which KdmApiMidiOutput::open (and create_with_provider) call; no other code
// in this file touches the provider.
#include "kdmapi_midi_output.h"

#include "win32_error_text.h"
#include "midi_long_buffer.h"
#include "midi_path_util.h"
#include "win32_platform.h"
#include "winmm_midi_output.h"
#include "win32_timing.h"   // note_stamped_output_open
#include "loader_error_mode.h"   // (c)
#include "../../synths/kdmapi-bridge/mbsynth_protocol.h"   // the synth app's status block layout (no code of the app); in every build since MIDIBottleneck Synth is public
#include "../../synths/kdmapi-bridge/bridge_autostart.h"   // is the synth's "start by itself" box ticked (same lookup as the bridge)

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <cstring>
#include <cwchar>
#include <vector>

namespace midibn {
namespace win32 {

using platform::OutputErrorKind;
using platform::OutputStatus;

namespace {

const wchar_t kProviderFileName[] = L"OmniMIDI.dll";

const char* architecture_name() { return sizeof(void*) == 8 ? "x64" : "x86"; }

std::wstring lower_text(std::wstring text)
{
    for (size_t i = 0; i < text.size(); ++i) text[i] = static_cast<wchar_t>(std::towlower(text[i]));
    return text;
}

// v1 GetLoadedModulePath(module, fallback) (lines 178-183).
std::wstring loaded_module_path(HMODULE module, const std::wstring& fallback)
{
    wchar_t buffer[1024];
    DWORD length = GetModuleFileNameW(module, buffer, 1024);
    if (length > 4 && std::wcsncmp(buffer, L"\\\\?\\", 4) == 0) return fallback;   // loaded by its long form; the usual path is shown
    return length == 0 ? fallback : std::wstring(buffer, length);
}

// a provider in a folder with a very long name (260 characters or more in all) was "not found" although it is there.
bool provider_there(const std::wstring& path) { return file_exists(openable_path(path)); }

// Reads `count` bytes at `offset`; false on any short read.
bool read_exact(HANDLE file, int64_t offset, void* buffer, DWORD count)
{
    LARGE_INTEGER target;
    target.QuadPart = offset;
    if (!SetFilePointerEx(file, target, nullptr, FILE_BEGIN)) return false;
    DWORD read = 0;
    return ReadFile(file, buffer, count, &read, nullptr) && read == count;
}

} // namespace

// ---------------------------------------------------------------- provider search

std::vector<std::wstring> kdmapi_registered_driver_folders(const std::vector<DriverEntry>& entries, const std::wstring& systemDirectory)
{
    std::vector<std::wstring> folders;
    std::wstring system = lower_text(full_path(systemDirectory));
    while (!system.empty() && system[system.size() - 1] == L'\\') system.erase(system.size() - 1);
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].kind != DriverEntryKind::UserModeDriver) continue;
        std::wstring folder = directory_name(entries[i].path);
        while (!folder.empty() && folder[folder.size() - 1] == L'\\') folder.erase(folder.size() - 1);
        if (folder.empty()) continue;
        std::wstring key = lower_text(folder);
        if (key == system) continue;   // the system directory is searched last anyway
        bool seen = false;
        for (size_t k = 0; k < folders.size(); ++k)
            if (lower_text(folders[k]) == key) { seen = true; break; }
        if (!seen) folders.push_back(folder);
    }
    return folders;
}

std::vector<std::wstring> kdmapi_installed_driver_folders()
{
    std::string error;
    SystemFolders folders = system_folders();   // SysWOW64 / registry view of a 32-bit process on 64-bit Windows, as Direct mode
    std::vector<DriverEntry> entries = read_driver_entries(folders, error);
    return kdmapi_registered_driver_folders(entries, folders.directory);
}

// v1 ResolveProviderPath's search order (lines 143-146), existence only; v2 adds the registered driver folders.
std::vector<KdmApiProviderCandidate> kdmapi_provider_candidates()
{
    std::vector<KdmApiProviderCandidate> candidates;
    KdmApiProviderCandidate local;
    local.description = "application directory";
    std::wstring localPath = full_path(combine_path(application_directory(), kProviderFileName));
    local.path = wide_to_utf8(localPath);
    local.exists = provider_there(localPath);
    candidates.push_back(local);
    std::vector<std::wstring> folders = kdmapi_installed_driver_folders();
    for (size_t i = 0; i < folders.size(); ++i) {
        KdmApiProviderCandidate registered;
        registered.description = "registered driver folder (Drivers32)";
        std::wstring registeredPath = full_path(combine_path(folders[i], kProviderFileName));
        registered.path = wide_to_utf8(registeredPath);
        registered.exists = provider_there(registeredPath);
        candidates.push_back(registered);
    }
    KdmApiProviderCandidate installed;
    installed.description = "system directory";
    std::wstring installedPath = full_path(combine_path(system_directory(), kProviderFileName));
    installed.path = wide_to_utf8(installedPath);
    installed.exists = provider_there(installedPath);
    candidates.push_back(installed);
    return candidates;
}

// ---------------------------------------------------------------- providers and the choice

namespace {
std::wstring g_providerChoice;   // set by the window (UI thread) before any output opens
const wchar_t* const kBridgeFileName = sizeof(void*) == 8 ? L"MBSynthBridge64.dll" : L"MBSynthBridge32.dll";
}

void set_kdmapi_provider_choice(const std::wstring& path) { g_providerChoice = path; }
std::wstring kdmapi_provider_choice() { return g_providerChoice; }

bool kdmapi_file_is_bridge(const std::wstring& path)
{
    HANDLE file = CreateFileW(openable_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    size.QuadPart = 0;
    GetFileSizeEx(file, &size);
    std::vector<char> data;
    bool ok = size.QuadPart > 0 && size.QuadPart <= (4 << 20);
    if (ok) {
        data.resize(static_cast<size_t>(size.QuadPart));
        ok = read_exact(file, 0, data.data(), static_cast<DWORD>(data.size()));
    }
    CloseHandle(file);
    if (!ok) return false;
    char marker[] = "#" MBSYNTH_BRIDGE_MARKER_TAIL;   // completed at run time, so this program never contains the whole text
    volatile char first = 'M';
    marker[0] = first;
    const size_t n = sizeof marker - 1;
    for (size_t i = 0; i + n <= data.size(); ++i)
        if (data[i] == 'M' && std::memcmp(&data[i], marker, n) == 0) return true;
    return false;
}

std::wstring kdmapi_running_synth_folder()
{
    wchar_t name[160];
    mbsynth::control_name(mbsynth::kDefaultPrefix, name, 160);
    HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);   // the synth app's own status block (not a driver)
    if (!map) return std::wstring();
    std::wstring folder;
    const mbsynth::Control* c = static_cast<const mbsynth::Control*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(mbsynth::Control)));
    if (c) {
        if (c->magic == mbsynth::kMagic && c->instance != 0) {
            wchar_t copy[260];
            std::memcpy(copy, c->appFolder, sizeof copy);
            copy[259] = 0;
            folder = copy;
        }
        UnmapViewOfFile(c);
    }
    CloseHandle(map);
    return folder;
}

// the loaded bridge's MBSynth_GetStats (set while a bridge is loaded by this process, cleared when it is freed).
namespace {
struct BridgeStatsHook {
    CRITICAL_SECTION cs;
    void* module = nullptr;
    void* fn = nullptr;
    BridgeStatsHook() { InitializeCriticalSection(&cs); }
};
BridgeStatsHook& bridge_hook() { static BridgeStatsHook* h = new BridgeStatsHook(); return *h; }   // never destroyed (threads may still ask at exit)
struct BridgeStatsRecord {   // the layout of MBSynthBridgeStats (bridge_dll.cpp)
    uint32_t size, connected;
    uint64_t attempts, droppedNoteOn, droppedFull, refused, droppedSysEx, skippedNoteOff, deferredNoteOff, lostNoApp, lostLock;
};
typedef BOOL(WINAPI* BridgeStatsCall)(BridgeStatsRecord*);
}

bool kdmapi_companion_live(KdmApiCompanionLive& out)
{
    out = KdmApiCompanionLive();
    BridgeStatsHook& h = bridge_hook();
    EnterCriticalSection(&h.cs);
    bool have = h.fn != nullptr;
    if (have) {
        BridgeStatsRecord r;
        std::memset(&r, 0, sizeof r);
        r.size = sizeof r;
        if (reinterpret_cast<BridgeStatsCall>(h.fn)(&r)) out.lost_in_programs = r.droppedNoteOn + r.droppedFull + r.droppedSysEx;
        else have = false;
    }
    LeaveCriticalSection(&h.cs);
    if (!have) return false;
    wchar_t name[160];
    mbsynth::control_name(mbsynth::kDefaultPrefix, name, 160);
    HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (!map) return true;
    const mbsynth::Control* c = static_cast<const mbsynth::Control*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(mbsynth::Control)));
    if (c) {
        // a killed or crashed app leaves instance set and the mapping alive (the bridge in this process holds it), so the
        // heartbeat decides: no beat for a second = the app is gone and the rows show "-" (a graceful close sets instance to 0).
        if (c->magic == mbsynth::kMagic && c->instance != 0 && static_cast<LONG>(GetTickCount() - c->beatTick) < 1000) {
            out.app_running = true;
            out.render_percent = c->status.renderPermille / 10.0;
            out.voices = c->status.voices;
        }
        UnmapViewOfFile(c);
    }
    CloseHandle(map);
    return true;
}

// the provider's own name from its version resource (ProductName, else FileDescription), read as data
// (GetFileVersionInfo runs none of the DLL's code). Empty when it has none.
std::string kdmapi_provider_product_name(const std::wstring& path)
{
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(openable_path(path).c_str(), &ignored);
    if (size == 0 || size > (1u << 20)) return std::string();
    std::vector<char> data(size);
    if (!GetFileVersionInfoW(openable_path(path).c_str(), 0, size, data.data())) return std::string();
    std::vector<DWORD> blocks;
    struct Translation { WORD language; WORD codePage; };
    void* table = nullptr;
    UINT tableLength = 0;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &table, &tableLength) && tableLength >= sizeof(Translation)) {
        const Translation* first = static_cast<const Translation*>(table);
        blocks.push_back((static_cast<DWORD>(first->language) << 16) | first->codePage);
    }
    blocks.push_back(0x040904B0);
    blocks.push_back(0x040904E4);
    blocks.push_back(0x04090000);
    const wchar_t* const fields[2] = { L"ProductName", L"FileDescription" };
    for (int f = 0; f < 2; ++f)
        for (size_t i = 0; i < blocks.size(); ++i) {
            wchar_t query[96];
            swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\%ls", blocks[i] >> 16, blocks[i] & 0xFFFF, fields[f]);
            void* text = nullptr;
            UINT length = 0;
            if (!VerQueryValueW(data.data(), query, &text, &length) || text == nullptr || length == 0) continue;
            std::wstring value(static_cast<const wchar_t*>(text));
            while (!value.empty() && (value[value.size() - 1] == L' ' || value[value.size() - 1] == L'\t')) value.erase(value.size() - 1);
            size_t start = 0;
            while (start < value.size() && (value[start] == L' ' || value[start] == L'\t')) ++start;
            if (start < value.size()) return wide_to_utf8(value.substr(start, 80));
        }
    return std::string();
}

namespace {

std::wstring file_name_of(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// The names searched for by name (OmniMIDI.dll, both bridges): the folder scan leaves them out, and kdmapi_providers_from does not ask
// them for the export table (v1 and earlier v2 listed them by name; a missing entry point is reported by name when it is loaded).
bool kdmapi_named_provider_file(const std::wstring& name)
{
    const std::wstring n = lower_text(name);
    return n == L"omnimidi.dll" || n == L"mbsynthbridge64.dll" || n == L"mbsynthbridge32.dll";
}

struct PeSection { uint32_t va, size, raw, rawSize; };

// The KDMAPI entry points DynamicKdmApiNative::load requires (keep the two lists the same).
const char* const kRequiredKdmApiExports[5] = {
    "IsKDMAPIAvailable", "InitializeKDMAPIStream", "TerminateKDMAPIStream", "ResetKDMAPIStream", "SendDirectData"
};

bool exports_kdmapi_from(HANDLE file)
{
    LARGE_INTEGER size;
    size.QuadPart = 0;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 64 || static_cast<uint64_t>(size.QuadPart) > kKdmApiScanMaxBytes) return false;
    const int64_t fileSize = size.QuadPart;
    uint16_t dosMagic = 0;
    uint32_t peOffset = 0;
    if (!read_exact(file, 0, &dosMagic, 2) || dosMagic != 0x5A4D || !read_exact(file, 0x3C, &peOffset, 4)) return false;
    if (static_cast<int64_t>(peOffset) + 24 > fileSize) return false;
    unsigned char header[24];
    if (!read_exact(file, peOffset, header, 24)) return false;
    uint32_t signature;
    uint16_t machine, sectionCount, optionalSize, characteristics;
    std::memcpy(&signature, header, 4);
    std::memcpy(&machine, header + 4, 2);
    std::memcpy(&sectionCount, header + 6, 2);
    std::memcpy(&optionalSize, header + 20, 2);
    std::memcpy(&characteristics, header + 22, 2);
    const uint16_t expected = sizeof(void*) == 8 ? 0x8664 : 0x014C;
    if (signature != 0x00004550 || machine != expected || (characteristics & 0x2000) == 0) return false;   // IMAGE_FILE_DLL
    if (sectionCount == 0 || sectionCount > 96 || optionalSize < 96 || optionalSize > 1024) return false;
    std::vector<unsigned char> optional(optionalSize);
    if (!read_exact(file, static_cast<int64_t>(peOffset) + 24, optional.data(), optionalSize)) return false;
    uint16_t magic;
    std::memcpy(&magic, optional.data(), 2);
    size_t countAt, directoriesAt;
    if (magic == 0x10B) { countAt = 92; directoriesAt = 96; }          // PE32
    else if (magic == 0x20B) { countAt = 108; directoriesAt = 112; }   // PE32+
    else return false;
    if (directoriesAt + 8 > optionalSize) return false;
    uint32_t directoryCount, exportRva, exportSize;
    std::memcpy(&directoryCount, optional.data() + countAt, 4);
    std::memcpy(&exportRva, optional.data() + directoriesAt, 4);
    std::memcpy(&exportSize, optional.data() + directoriesAt + 4, 4);
    if (directoryCount < 1 || exportRva == 0 || exportSize < 40) return false;
    std::vector<unsigned char> table(static_cast<size_t>(sectionCount) * 40);
    if (!read_exact(file, static_cast<int64_t>(peOffset) + 24 + optionalSize, table.data(), static_cast<DWORD>(table.size()))) return false;
    std::vector<PeSection> sections(sectionCount);
    for (size_t i = 0; i < sectionCount; ++i) {
        std::memcpy(&sections[i].size, &table[i * 40 + 8], 4);
        std::memcpy(&sections[i].va, &table[i * 40 + 12], 4);
        std::memcpy(&sections[i].rawSize, &table[i * 40 + 16], 4);
        std::memcpy(&sections[i].raw, &table[i * 40 + 20], 4);
    }
    // The section that holds the export directory is read once (at most 16 MB); names elsewhere are read one by one.
    const PeSection* home = nullptr;
    for (size_t i = 0; i < sections.size(); ++i) {
        const uint64_t span = (std::max)(sections[i].size, sections[i].rawSize);
        if (exportRva >= sections[i].va && exportRva < static_cast<uint64_t>(sections[i].va) + span) { home = &sections[i]; break; }
    }
    if (!home || home->raw == 0 || static_cast<int64_t>(home->raw) >= fileSize) return false;
    const uint32_t homeLength = static_cast<uint32_t>((std::min)(static_cast<int64_t>((std::min)(home->rawSize, 16u << 20)),
                                                                 fileSize - static_cast<int64_t>(home->raw)));
    std::vector<unsigned char> block(homeLength);
    if (homeLength == 0 || !read_exact(file, home->raw, block.data(), homeLength)) return false;
    const PeSection homeSection = *home;
    // `length` bytes at `rva`: from the section read above, else from the file; false when outside every section's file data.
    std::vector<unsigned char> scratch;
    auto at = [&](uint32_t rva, uint32_t length, bool clampToFile) -> const unsigned char* {
        if (rva >= homeSection.va && static_cast<uint64_t>(rva) - homeSection.va + length <= homeLength) return &block[rva - homeSection.va];
        for (size_t i = 0; i < sections.size(); ++i) {
            const PeSection& s = sections[i];
            if (rva < s.va || static_cast<uint64_t>(rva) >= static_cast<uint64_t>(s.va) + s.rawSize) continue;
            const int64_t offset = static_cast<int64_t>(s.raw) + (rva - s.va);
            uint32_t n = length;
            if (offset + n > fileSize) {
                if (!clampToFile || offset >= fileSize) return nullptr;
                n = static_cast<uint32_t>(fileSize - offset);
            }
            scratch.assign(length, 0);
            return read_exact(file, offset, scratch.data(), n) ? scratch.data() : nullptr;
        }
        return nullptr;
    };
    const unsigned char* directory = at(exportRva, 40, false);
    if (!directory) return false;
    uint32_t nameCount, namesRva;
    std::memcpy(&nameCount, directory + 24, 4);
    std::memcpy(&namesRva, directory + 32, 4);
    if (nameCount == 0 || nameCount > 65536) return false;
    const unsigned char* namesData = at(namesRva, nameCount * 4, false);
    if (!namesData) return false;
    std::vector<uint32_t> names(nameCount);
    std::memcpy(names.data(), namesData, nameCount * 4);
    bool found[5] = { false, false, false, false, false };
    int foundCount = 0;
    for (size_t i = 0; i < names.size() && foundCount < 5; ++i) {
        const unsigned char* text = at(names[i], 32, true);   // the five names are at most 22 characters
        if (!text) continue;
        char name[33];
        std::memcpy(name, text, 32);
        name[32] = 0;
        for (int k = 0; k < 5; ++k)
            if (!found[k] && std::strcmp(name, kRequiredKdmApiExports[k]) == 0) { found[k] = true; ++foundCount; }
    }
    return foundCount == 5;
}

} // namespace

bool kdmapi_file_exports_kdmapi(const std::wstring& path)
{
    HANDLE file = CreateFileW(openable_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool result = exports_kdmapi_from(file);
    CloseHandle(file);
    return result;
}

std::vector<std::wstring> kdmapi_other_dlls_in(const std::wstring& folder)
{
    std::vector<std::wstring> files;
    if (folder.empty()) return files;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(openable_path(combine_path(folder, L"*.dll")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return files;
    size_t looked = 0;
    do {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring name = data.cFileName;
        // "*.dll" also matches through 8.3 short names ("a.dll_old"); only names that really end in .dll count.
        if (name.size() < 5 || lower_text(name.substr(name.size() - 4)) != L".dll") continue;
        if (kdmapi_named_provider_file(name)) continue;
        if (++looked > kKdmApiScanMaxFiles) break;
        const uint64_t bytes = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        if (bytes < 64 || bytes > kKdmApiScanMaxBytes) continue;
        files.push_back(combine_path(folder, name));
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) { return lower_text(a) < lower_text(b); });
    return files;
}

std::vector<KdmApiProvider> kdmapi_providers_from(const std::vector<std::pair<std::wstring, std::string> >& candidates)
{
    std::vector<KdmApiProvider> found;
    std::vector<std::string> products, places;
    std::vector<std::wstring> seen;
    const uint16_t expected = sizeof(void*) == 8 ? 0x8664 : 0x014C;
    for (size_t i = 0; i < candidates.size(); ++i) {
        const std::wstring path = full_path(candidates[i].first);
        const std::wstring key = lower_text(path);
        bool dup = false;
        for (size_t k = 0; k < seen.size(); ++k) if (seen[k] == key) dup = true;
        if (dup || !provider_there(path)) continue;
        uint16_t machine = 0;
        if (!DynamicKdmApiNative::read_pe_machine(path, machine).ok() || machine != expected) continue;
        // any other file name (a DLL found by the folder scan) must name the KDMAPI entry points in its export table;
        // one that does not (BASS, winmm.dll, ...) is left out without a word.
        const std::wstring fileName = file_name_of(path);
        if (!kdmapi_named_provider_file(fileName) && !kdmapi_file_exports_kdmapi(path)) continue;
        seen.push_back(key);
        KdmApiProvider p;
        p.path = wide_to_utf8(path);
        p.is_bridge = kdmapi_file_is_bridge(path);
        // a KDMAPI DLL that is not our bridge is named by its own product name (SVMS, SnappySynth, ...);
        // without one, "OmniMIDI" for OmniMIDI.dll and the file name for any other.
        std::string product = p.is_bridge ? std::string("MIDIBottleneck Synth (its bridge)") : kdmapi_provider_product_name(path);
        if (product.empty()) product = lower_text(fileName) == L"omnimidi.dll" ? std::string("OmniMIDI") : wide_to_utf8(fileName);
        products.push_back(product);
        places.push_back(candidates[i].second);
        p.description = product + ", " + candidates[i].second;
        found.push_back(p);
    }
    // Two entries that would read the same (two "OmniMIDI" DLLs beside the player) are told apart by their file names.
    for (size_t i = 0; i < found.size(); ++i) {
        bool same = false;
        for (size_t k = 0; k < found.size(); ++k)
            if (k != i && products[k] == products[i] && places[k] == places[i]) same = true;
        if (same) found[i].description = products[i] + " (" + wide_to_utf8(file_name_of(utf8_to_wide(found[i].path))) + "), " + places[i];
    }
    return found;
}

std::vector<std::wstring> kdmapi_installed_synth_folders()
{
    // where the synth app's installer put it (its "Uninstall" entry, value InstallLocation). Read only; both registry
    // views, because a 32-bit player on 64-bit Windows would otherwise see only the 32-bit view.
    std::vector<std::wstring> folders;
    const REGSAM views[2] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    for (int v = 0; v < 2; ++v) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MIDIBottleneck Synth", 0,
                KEY_QUERY_VALUE | views[v], &key) != ERROR_SUCCESS) continue;
        wchar_t value[520];
        DWORD type = 0, bytes = sizeof(value) - sizeof(wchar_t);
        if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, reinterpret_cast<BYTE*>(value), &bytes) == ERROR_SUCCESS && type == REG_SZ) {
            value[bytes / sizeof(wchar_t)] = 0;
            std::wstring folder = value;
            while (!folder.empty() && folder[folder.size() - 1] == L'\\') folder.erase(folder.size() - 1);
            if (!folder.empty()) folders.push_back(folder);
        }
        RegCloseKey(key);
    }
    return folders;
}

std::vector<std::pair<std::wstring, std::string> > kdmapi_provider_search_list(const std::wstring& app,
    const std::vector<std::wstring>& driverFolders, const std::wstring& systemDir, const std::wstring& runningSynth,
    const std::vector<std::wstring>& installedSynthFolders, const std::vector<std::wstring>& otherBesidePlayer)
{
    std::vector<std::pair<std::wstring, std::string> > c;
    c.push_back(std::make_pair(combine_path(app, kProviderFileName), std::string("beside the player")));
    c.push_back(std::make_pair(combine_path(app, kBridgeFileName), std::string("beside the player")));
    for (size_t i = 0; i < otherBesidePlayer.size(); ++i) c.push_back(std::make_pair(otherBesidePlayer[i], std::string("beside the player")));
    for (size_t i = 0; i < driverFolders.size(); ++i)
        c.push_back(std::make_pair(combine_path(driverFolders[i], kProviderFileName), "installed on this PC (" + wide_to_utf8(driverFolders[i]) + ")"));
    c.push_back(std::make_pair(combine_path(systemDir, kProviderFileName), std::string("installed on this PC (system folder)")));
    if (!runningSynth.empty()) c.push_back(std::make_pair(combine_path(runningSynth, kBridgeFileName), "running now (" + wide_to_utf8(runningSynth) + ")"));
    // The installed copy last: when it is the running one, the path check in kdmapi_providers_from keeps the single "running now" entry.
    for (size_t i = 0; i < installedSynthFolders.size(); ++i)
        c.push_back(std::make_pair(combine_path(installedSynthFolders[i], kBridgeFileName), "installed on this PC (" + wide_to_utf8(installedSynthFolders[i]) + ")"));
    return c;
}

std::vector<KdmApiProvider> kdmapi_found_providers()
{
    const std::wstring app = application_directory();
    return kdmapi_providers_from(kdmapi_provider_search_list(app, kdmapi_installed_driver_folders(), system_directory(),
        kdmapi_running_synth_folder(), kdmapi_installed_synth_folders(), kdmapi_other_dlls_in(app)));
}

std::string kdmapi_unavailable_message(const std::string& providerPath)
{
    // the synth's bridge says "unavailable" when the synth app is not running and its "Start this synth by itself when a
    // program asks for it" box is off (with the box on, the bridge starts the app and this is not reached).
    if (!providerPath.empty() && kdmapi_file_is_bridge(utf8_to_wide(providerPath))) {
        // (F2): when the box is already ticked the synth was asked to start and did not come up in time; telling the user
        // to tick it would be wrong.
        const std::wstring provider = utf8_to_wide(providerPath);
        std::vector<wchar_t> folder(provider.c_str(), provider.c_str() + provider.size() + 1);
        wchar_t app[MAX_PATH];
        mbbridge::folder_of(folder.data());
        mbbridge::app_path_for(folder.data(), app, MAX_PATH);
        // the app's path is longer than the bridge can start (260 characters or more): the tick box does nothing there
        if (!app[0])
            return "MIDIBottleneck Synth is not running, and it cannot start by itself because its folder has too long a path. Start "
                   "MIDIBottleneck Synth, or move its folder to a shorter path, and try again: " + providerPath;
        if (mbbridge::start_when_asked(app))
            return "MIDIBottleneck Synth is not running, and it did not start when asked. Start MIDIBottleneck Synth once by hand to see "
                   "why, then try again: " + providerPath;
        return "MIDIBottleneck Synth is not running. Start MIDIBottleneck Synth, or tick \"Start this synth by itself when a program asks "
               "for it\" in it, and try again: " + providerPath;
    }
    return "The KDMAPI provider reported that direct output is unavailable: " + providerPath;
}

std::string kdmapi_provider_set_key(const std::vector<KdmApiProvider>& providers)
{
    uint64_t h = 1469598103934665603ull;   // FNV-1a over the lower-case paths
    for (size_t i = 0; i < providers.size(); ++i) {
        const std::wstring p = lower_text(utf8_to_wide(providers[i].path)) + L"|";
        for (size_t k = 0; k < p.size(); ++k) { h ^= static_cast<uint16_t>(p[k]); h *= 1099511628211ull; }
    }
    char text[24];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(h));
    return text;
}

// ---------------------------------------------------------------- DynamicKdmApiNative

// v1 ResolveProviderPath (lines 132-148).
OutputStatus DynamicKdmApiNative::resolve_provider_path(const std::wstring& explicitPath,
    const std::wstring& applicationDirectory, const std::wstring& systemDirectory, std::wstring& resolved)
{
    return resolve_provider_path(explicitPath, applicationDirectory, std::vector<std::wstring>(), systemDirectory, resolved);
}

OutputStatus DynamicKdmApiNative::resolve_provider_path(const std::wstring& explicitPath,
    const std::wstring& applicationDirectory, const std::vector<std::wstring>& registeredFolders,
    const std::wstring& systemDirectory, std::wstring& resolved)
{
    bool blank = true;   // String.IsNullOrWhiteSpace
    for (size_t i = 0; i < explicitPath.size(); ++i)
        if (!iswspace(explicitPath[i])) { blank = false; break; }
    if (!blank) {
        std::wstring requested = full_path(explicitPath);
        if (!provider_there(requested))
            return OutputStatus::failure(OutputErrorKind::FileNotFound, "The selected KDMAPI provider was not found.");
        resolved = requested;
        return OutputStatus::success();
    }
    std::wstring local = combine_path(applicationDirectory, kProviderFileName);
    if (provider_there(local)) { resolved = full_path(local); return OutputStatus::success(); }
    // Where the installed driver is registered (Drivers32), e.g. System32\OmniMIDI on Windows XP.
    for (size_t i = 0; i < registeredFolders.size(); ++i) {
        std::wstring registered = combine_path(registeredFolders[i], kProviderFileName);
        if (provider_there(registered)) { resolved = full_path(registered); return OutputStatus::success(); }
    }
    std::wstring installed = combine_path(systemDirectory, kProviderFileName);
    if (provider_there(installed)) { resolved = full_path(installed); return OutputStatus::success(); }
    return OutputStatus::failure(OutputErrorKind::FileNotFound,
        "No KDMAPI provider was found. Place a matching OmniMIDI.dll beside the application, install OmniMIDI, or turn off KDMAPI.");
}

// v1 ReadPeMachine (lines 150-166).
OutputStatus DynamicKdmApiNative::read_pe_machine(const std::wstring& path, uint16_t& machine)
{
    const std::string shown = wide_to_utf8(path);
    HANDLE file = CreateFileW(openable_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        // v1 showed the raw .NET text here; v2 names the file and says what to do
        // (win32_error_text.h, register entry DD-003).
        return provider_file_open_error(GetLastError(), wide_to_utf8(full_path(path)));
    }
    LARGE_INTEGER size;
    size.QuadPart = 0;
    GetFileSizeEx(file, &size);
    OutputStatus status;
    // A read that comes up short (v1 showed the raw end-of-stream text;
    // unreachable in practice: both hold the file with read-only sharing).
    const OutputStatus endOfStream = OutputStatus::failure(OutputErrorKind::IoError,
        provider_file_truncated_message(wide_to_utf8(full_path(path))));
    uint16_t dosMagic = 0;
    if (size.QuadPart < 64) {
        status = OutputStatus::failure(OutputErrorKind::BadImageFormat,
            "The KDMAPI provider is not a valid Windows PE image: " + shown);
    } else if (!read_exact(file, 0, &dosMagic, 2)) {
        status = endOfStream;
    } else if (dosMagic != 0x5A4D) {
        status = OutputStatus::failure(OutputErrorKind::BadImageFormat,
            "The KDMAPI provider is not a valid Windows PE image: " + shown);
    } else {
        int32_t peOffset = 0;
        if (!read_exact(file, 0x3C, &peOffset, 4)) {
            status = endOfStream;
        } else if (peOffset < 0 || static_cast<int64_t>(peOffset) + 6 > size.QuadPart) {
            status = OutputStatus::failure(OutputErrorKind::BadImageFormat,
                "The KDMAPI provider has an invalid PE header: " + shown);
        } else {
            uint32_t signature = 0;
            if (!read_exact(file, peOffset, &signature, 4)) {
                status = endOfStream;
            } else if (signature != 0x00004550) {
                status = OutputStatus::failure(OutputErrorKind::BadImageFormat,
                    "The KDMAPI provider has an invalid PE signature: " + shown);
            } else if (!read_exact(file, static_cast<int64_t>(peOffset) + 4, &machine, 2)) {
                status = endOfStream;
            }
        }
    }
    CloseHandle(file);
    return status;
}

// v1 ValidateProviderArchitecture (lines 168-176).
OutputStatus DynamicKdmApiNative::validate_provider_architecture(const std::wstring& path)
{
    uint16_t actual = 0;
    OutputStatus status = read_pe_machine(path, actual);
    if (!status.ok()) return status;
    const uint16_t expected = sizeof(void*) == 8 ? 0x8664 : 0x014C;
    if (actual != expected) {
        char machine[16];
        std::snprintf(machine, sizeof machine, "%04X", static_cast<unsigned>(actual));
        return OutputStatus::failure(OutputErrorKind::BadImageFormat,
            std::string("The KDMAPI provider architecture does not match this ") + architecture_name() +
            " application: " + wide_to_utf8(path) + " (PE machine 0x" + machine + ").");
    }
    return OutputStatus::success();
}

// v1 DynamicKdmApiNative constructor (lines 58-115).
std::unique_ptr<DynamicKdmApiNative> DynamicKdmApiNative::load(const std::wstring& explicitPath, OutputStatus& status)
{
    // A deliberately colocated provider wins over the installed system
    // provider. Once selected, failure is reported for that exact file;
    // silently falling through to a different synthesizer would make the
    // user's selection misleading. No WinMM device is opened or used as a
    // brand/registration gate for this direct API.
    std::wstring modulePath;
    // the provider the user chose among several (remembered by the window) is that exact file; a missing one is reported.
    bool blank = true;
    for (size_t i = 0; i < explicitPath.size(); ++i)
        if (!iswspace(explicitPath[i])) { blank = false; break; }
    const std::wstring requested = blank && !g_providerChoice.empty() ? g_providerChoice : explicitPath;
    status = resolve_provider_path(requested, application_directory(), kdmapi_installed_driver_folders(), system_directory(), modulePath);
    if (!status.ok() && blank && g_providerChoice.empty()) {
        // No OmniMIDI.dll anywhere: the MIDIBottleneck Synth bridge (beside the player, or beside the running synth app) is used.
        const std::vector<KdmApiProvider> found = kdmapi_found_providers();
        if (!found.empty()) status = resolve_provider_path(utf8_to_wide(found[0].path), application_directory(), system_directory(), modulePath);
    }
    if (!status.ok() && blank && !g_providerChoice.empty())
        status.message = "The KDMAPI provider you chose earlier was not found: " + wide_to_utf8(g_providerChoice) +
            ". Untick KDMAPI and tick it again to choose another one.";
    if (!status.ok()) return nullptr;
    status = validate_provider_architecture(modulePath);
    if (!status.ok()) return nullptr;
    HMODULE module = nullptr;
    {
        platform::LoaderErrorBoxOff noBox;   // (c): a provider that needs a missing runtime (OmniMIDI: msvcr120.dll) fails quietly, our own message follows
        module = LoadLibraryW(openable_path(modulePath).c_str());
    }
    if (module == nullptr) {
        DWORD error = GetLastError();
        status = OutputStatus::failure(OutputErrorKind::Win32, std::string("The selected ") + architecture_name() +
            " KDMAPI provider could not be loaded: " + wide_to_utf8(modulePath), static_cast<int32_t>(error));
        return nullptr;
    }
    std::unique_ptr<DynamicKdmApiNative> native(new DynamicKdmApiNative());
    native->module_ = module;   // the destructor frees it on any failure below
    native->providerPath_ = wide_to_utf8(loaded_module_path(module, modulePath));

    struct Required { const char* name; FARPROC* slot; };
    FARPROC isAvailable = nullptr, initialize = nullptr, terminate = nullptr, reset = nullptr, sendShort = nullptr;
    const Required required[] = {
        { "IsKDMAPIAvailable", &isAvailable }, { "InitializeKDMAPIStream", &initialize },
        { "TerminateKDMAPIStream", &terminate }, { "ResetKDMAPIStream", &reset }, { "SendDirectData", &sendShort }
    };
    for (size_t i = 0; i < sizeof required / sizeof required[0]; ++i) {
        *required[i].slot = GetProcAddress(module, required[i].name);
        if (*required[i].slot == nullptr) {
            status = OutputStatus::failure(OutputErrorKind::EntryPointNotFound,
                std::string("The KDMAPI provider does not export the required function ") + required[i].name + ": " +
                native->providerPath_);
            return nullptr;
        }
    }
    native->isAvailable_ = reinterpret_cast<BoolCall>(isAvailable);
    native->initialize_ = reinterpret_cast<BoolCall>(initialize);
    native->terminate_ = reinterpret_cast<BoolCall>(terminate);
    native->reset_ = reinterpret_cast<VoidCall>(reset);
    native->sendShort_ = reinterpret_cast<ShortMessageCall>(sendShort);
    native->prepareLong_ = reinterpret_cast<LongMessageCall>(GetProcAddress(module, "PrepareLongData"));
    native->sendLong_ = reinterpret_cast<LongMessageCall>(GetProcAddress(module, "SendDirectLongData"));
    native->unprepareLong_ = reinterpret_cast<LongMessageCall>(GetProcAddress(module, "UnprepareLongData"));
    int longExportCount = (native->prepareLong_ ? 1 : 0) + (native->sendLong_ ? 1 : 0) + (native->unprepareLong_ ? 1 : 0);
    if (longExportCount == 3) native->longMessageStatus_ = "prepared long-message exports available";
    else {
        std::string missing;
        const char* separator = "";
        if (!native->prepareLong_) { missing += "PrepareLongData"; separator = ", "; }
        if (!native->sendLong_) { missing += separator; missing += "SendDirectLongData"; separator = ", "; }
        if (!native->unprepareLong_) { missing += separator; missing += "UnprepareLongData"; }
        native->longMessageStatus_ = "prepared long-message contract incomplete; missing " + missing;
    }
    // optional; only the MIDIBottleneck Synth bridge (from this version on) has it. Without it every message goes one by one.
    native->sendShortGroup_ = reinterpret_cast<ShortGroupCall>(GetProcAddress(module, "MBSynth_SendDirectDataGroup"));
    native->svmsGetInterface_ = reinterpret_cast<SvmsGetInterfaceCall>(GetProcAddress(module, "SVMS_GetInterface"));   // only SVMS
    if (void* statsFn = reinterpret_cast<void*>(GetProcAddress(module, "MBSynth_GetStats"))) {   // only our bridge exports it
        BridgeStatsHook& h = bridge_hook();
        EnterCriticalSection(&h.cs);
        h.module = module; h.fn = statsFn;
        LeaveCriticalSection(&h.cs);
    }
    native->returnVersion_ = reinterpret_cast<VersionCall>(GetProcAddress(module, "ReturnKDMAPIVer"));
    if (native->returnVersion_ == nullptr) native->version_ = "not reported";
    else {
        unsigned long major = 0, minor = 0, build = 0, revision = 0;
        if (!native->returnVersion_(&major, &minor, &build, &revision)) {
            status = OutputStatus::failure(OutputErrorKind::InvalidOperation,
                "The KDMAPI provider rejected its version query: " + native->providerPath_);
            return nullptr;
        }
        native->version_ = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(build) + "." +
            std::to_string(revision);
    }
    status = OutputStatus::success();
    return native;
}

// v1 Dispose (lines 198-217).
DynamicKdmApiNative::~DynamicKdmApiNative()
{
    close_timed_session();   // before the module goes
    if (module_ != nullptr) {
        BridgeStatsHook& h = bridge_hook();   // nobody may call into the module after this
        EnterCriticalSection(&h.cs);
        if (h.module == module_) { h.module = nullptr; h.fn = nullptr; }
        LeaveCriticalSection(&h.cs);
        FreeLibrary(static_cast<HMODULE>(module_));
    }
}

bool DynamicKdmApiNative::is_available() { return isAvailable_() != 0; }
bool DynamicKdmApiNative::initialize_stream() { return initialize_() != 0; }
bool DynamicKdmApiNative::terminate_stream() { return terminate_() != 0; }
void DynamicKdmApiNative::reset_stream() { reset_(); }
void DynamicKdmApiNative::send_short(uint32_t message) { sendShort_(message); }
void DynamicKdmApiNative::send_short_group(const uint32_t* messages, uint32_t count)
{
    static_assert(sizeof(unsigned long) == sizeof(uint32_t), "a short message is 32 bits");
    if (sendShortGroup_) sendShortGroup_(reinterpret_cast<const unsigned long*>(messages), count);
    else KdmApiNative::send_short_group(messages, count);
}
namespace {
// svmsapi.h's SVMS_Interface (ABI 1) up to get_runtime_clock. "The runtime writes at most caller_table_size bytes and
// reports its complete table size in struct_size", so asking for this prefix is enough. Entries are __cdecl.
struct SvmsInterfacePrefix {
    uint32_t struct_size, struct_version, abi_version, reserved0;
    uint64_t capabilities;
    uint32_t product_major, product_minor, product_patch, build_number;
    void* create_session;
    void* destroy_session;
    void* send_short;
    void* send_short_at_qpc;
    void* send_short_batch;
    void* send_system_exclusive;
    void* reset;
    void* get_telemetry;
    void* get_runtime_clock;
};
const uint64_t kSvmsCapExactQpcTimestamps = 1ull << 0;   // SVMS_CAP_EXACT_QPC_TIMESTAMPS
} // namespace

// as Kimrashi opens it (src/svms.rs: SVMS_GetInterface(1, size, &api), create_session(null, &session)), when the
// provider has exact QPC time stamps and the entries used here.
bool DynamicKdmApiNative::open_timed_session()
{
    if (svmsOpen_) return true;
    if (svmsGetInterface_ == nullptr) return false;
    SvmsInterfacePrefix api;
    std::memset(&api, 0, sizeof api);
    if (svmsGetInterface_(1u, static_cast<uint32_t>(sizeof api), &api) != 0) return false;
    if ((api.capabilities & kSvmsCapExactQpcTimestamps) == 0 || api.struct_size < sizeof api || api.create_session == nullptr ||
        api.destroy_session == nullptr || api.send_short_at_qpc == nullptr || api.get_runtime_clock == nullptr) return false;
    typedef int(__cdecl* CreateCall)(const void* config, uint64_t* session);
    uint64_t session = 0;
    if (reinterpret_cast<CreateCall>(api.create_session)(nullptr, &session) != 0) return false;
    svmsDestroy_ = reinterpret_cast<SvmsSessionCall>(api.destroy_session);
    svmsSendAt_ = reinterpret_cast<SvmsSendAtCall>(api.send_short_at_qpc);
    svmsClock_ = reinterpret_cast<SvmsClockCall>(api.get_runtime_clock);
    svmsSession_ = session;
    svmsOpen_ = true;
    return true;
}

void DynamicKdmApiNative::close_timed_session()
{
    if (!svmsOpen_) return;
    svmsOpen_ = false;
    svmsDestroy_(svmsSession_);
    svmsSession_ = 0;
}

bool DynamicKdmApiNative::send_short_at(uint32_t message, uint64_t stamp)
{
    // svmsapi.h: send_short_at_qpc returns SVMS_Result; SVMS_RESULT_OK (0) = taken, anything else (BUSY "try again shortly",
    // NO_RESOURCES, NOT_INITIALIZED ...) = not queued.
    if (svmsOpen_) return svmsSendAt_(svmsSession_, message, stamp) == 0;
    sendShort_(message);
    return true;
}

bool DynamicKdmApiNative::timed_clock(uint64_t& now, uint64_t& frequency)
{
    return svmsOpen_ && svmsClock_(&now, &frequency) == 0;
}

uint32_t DynamicKdmApiNative::prepare_long(void* header, uint32_t headerSize) { return prepareLong_(header, headerSize); }
uint32_t DynamicKdmApiNative::send_long(void* header, uint32_t headerSize) { return sendLong_(header, headerSize); }
uint32_t DynamicKdmApiNative::unprepare_long(void* header, uint32_t headerSize) { return unprepareLong_(header, headerSize); }

// ---------------------------------------------------------------- KdmApiMidiOutput

KdmApiMidiOutput::KdmApiMidiOutput() {}                                       // v1 lines 249-252
KdmApiMidiOutput::KdmApiMidiOutput(KdmApiNative* borrowed) : native_(borrowed) {}   // v1 lines 260-270, ownsNative false
KdmApiMidiOutput::KdmApiMidiOutput(std::unique_ptr<KdmApiNative> owned) : native_(owned.get()), owned_(std::move(owned)) {}

// v1 lines 254-258.
std::unique_ptr<KdmApiMidiOutput> KdmApiMidiOutput::create_with_provider(const std::wstring& providerPath, OutputStatus& status)
{
    std::unique_ptr<DynamicKdmApiNative> native = DynamicKdmApiNative::load(providerPath, status);
    if (!native) return nullptr;
    return std::unique_ptr<KdmApiMidiOutput>(new KdmApiMidiOutput(std::unique_ptr<KdmApiNative>(std::move(native))));
}

KdmApiMidiOutput::~KdmApiMidiOutput()   // v1 Dispose (lines 467-472)
{
    close_stream(false);
    release_owned_native();
}

// v1 ReleaseOwnedNative (lines 474-481).
void KdmApiMidiOutput::release_owned_native()
{
    if (owned_) {
        owned_.reset();
        native_ = nullptr;
    }
}

// v1 Open (lines 272-294). `deviceId` is ignored: KDMAPI has a single stream.
OutputStatus KdmApiMidiOutput::open(uint32_t)
{
    // (as DD-111 for Direct WinMM): the stream is still open from the last playback and nothing failed on
    // it: keep it. Stop has already reset it; a new playback needs only a clean SysEx state. Terminating and
    // initialising the stream on every Play is the step where OmniMIDI can deadlock while it unloads its synthesizer.
    if (open_ && native_ != nullptr && !failedSinceOpen_) {
        assembler_.reset();
        reclaim_completed_long_messages();
        ++keptOpenCount_;
        return OutputStatus::success();
    }
    if (WinMmMidiOutput::driver_close_stuck())
        return OutputStatus::failure(OutputErrorKind::InvalidOperation,
            "A MIDI driver stopped answering. Close this program and start it again to use "
            "KDMAPI.\n\nDetails: an earlier reset or close of a MIDI device or KDMAPI stream did not return in time; until the "
            "program is restarted KDMAPI is not started again.");
    OutputStatus status = close_stream(true);
    if (!status.ok()) return status;
    if (native_ == nullptr) {
        std::unique_ptr<DynamicKdmApiNative> loaded = DynamicKdmApiNative::load(std::wstring(), status);
        if (!loaded) return status;
        owned_ = std::unique_ptr<KdmApiNative>(std::move(loaded));
        native_ = owned_.get();
    }
    if (!native_->is_available())
        status = OutputStatus::failure(OutputErrorKind::InvalidOperation, kdmapi_unavailable_message(native_->provider_path()));
    else if (!native_->initialize_stream())
        status = OutputStatus::failure(OutputErrorKind::InvalidOperation,
            "The KDMAPI provider rejected stream initialization (KDMAPI " + native_->version() + "): " +
            native_->provider_path());
    if (!status.ok()) {
        release_owned_native();
        return status;
    }
    pin_.pin_new();   // what the provider loaded to start the stream is never unloaded by its termination
    // the provider itself too, by its path. pin_new() compares base addresses only, and WinMM loads and unloads an
    // OmniMIDI.dll beside the player (its registered driver "OmniMIDI.dll" is a bare name, so the program's folder comes first) at
    // the very address the provider gets later (shown with SnappySynth's copy): a module seen there before is not pinned again.
    // A provider whose stream has started keeps threads and a window of its own (SnappySynth's VoiceDebugWindowClass, its window
    // procedure at OmniMIDI+0x29f0, the offset of the "OmniMIDI.dll_unloaded" crashes), so it is never unloaded.
    if (!native_->provider_path().empty()) {
        HMODULE kept = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, utf8_to_wide(native_->provider_path()).c_str(), &kept);
    }
    open_ = true;
    // (option 1): SVMS's timed session, whenever the provider offers it (no setting).
    timed_ = native_->open_timed_session();
    if (timed_) {
        uint64_t now = 0, frequency = 0;
        if (!native_->timed_clock(now, frequency) || frequency == 0) {
            timed_ = false;
            KdmApiNative* native = native_;
            if (!call_driver_with_time_limit([native] { native->close_timed_session(); return 1u; }, closeWaitMilliseconds_, nullptr))
                return give_provider_up("SVMS's destroy_session", closeWaitMilliseconds_);
        }
        else {
            maxEarlyTicks_ = frequency * static_cast<uint64_t>(kMaxEarlyUs) / 1000000u;
            lastStamp_ = now;
            note_stamped_output_open(true);   // the waiter keeps today's 200 us lead meanwhile (option 2's lead off)
        }
    }
    groupCapable_ = !timed_ && native_->supports_short_group();   // decided once per open (OmniMIDI: false)
    if (groupCapable_ && !group_) {   // only for a provider that uses it
        group_.reset(new (std::nothrow) uint32_t[kGroupMax]);
        if (!group_) groupCapable_ = false;   // no memory: the messages go one by one
    }
    directShort_ = native_->short_message_entry();   // the provider's SendDirectData, called without the virtual call
    sendMode_ = open_mode();
    return OutputStatus::success();
}

// a call into the provider did not return: the provider is given up until the program ends. It stays loaded, with the
// SysEx buffers it may still use, because a helper thread is still inside it.
OutputStatus KdmApiMidiOutput::give_provider_up(const char* call, int limitMilliseconds)
{
    sendMode_ = kSendClosed;
    groupCapable_ = false;
    directShort_ = nullptr;
    if (timed_) { timed_ = false; note_stamped_output_open(false); }
    longBuffers_.clear();
    assembler_.reset();
    open_ = false;
    failedSinceOpen_ = false;
    WinMmMidiOutput::mark_driver_close_stuck();
    owned_.release();
    native_ = nullptr;
    givenUp_ = "The KDMAPI synthesizer stopped answering. Close this program and start it again to use KDMAPI.\n\nDetails: " +
        std::string(call) + " did not return within " + std::to_string(limitMilliseconds) +
        " ms (seen with OmniMIDI, which can deadlock while it unloads its synthesizer).";
    return OutputStatus::failure(OutputErrorKind::InvalidOperation, givenUp_);
}

// v1 CloseStream (lines 424-449). v1 also catches exceptions thrown by the
// native reset; native calls cannot throw here, so that branch has no equivalent.
OutputStatus KdmApiMidiOutput::close_stream(bool reportFailure)
{
    flush_group();   // nothing collected is left behind (a closed output drops it)
    sendMode_ = kSendClosed;
    groupCapable_ = false;
    directShort_ = nullptr;
    if (!open_) return OutputStatus::success();
    pin_.pin_new();
    // the termination runs with a time limit (OmniMIDI can deadlock in it while it unloads its synthesizer).
    // the reset before it too, as WinMM's close does: a provider that hung in it hung the program's closing for good.
    // and the end of the timed session (SVMS). A call that does not return gives the provider up.
    KdmApiNative* native = native_;
    uint32_t answer = 0;
    if (timed_) {   // the session ends before the stream it sits next to
        timed_ = false;
        note_stamped_output_open(false);
        if (!call_driver_with_time_limit([native] { native->close_timed_session(); return 1u; }, closeWaitMilliseconds_, nullptr))
            return give_provider_up("SVMS's destroy_session", closeWaitMilliseconds_);
    }
    const char* step = "ResetKDMAPIStream";
    bool returned = call_driver_with_time_limit([native] { native->reset_stream(); return 1u; }, closeWaitMilliseconds_, nullptr);
    if (returned) {
        reclaim_all_long_messages();
        for (int attempt = 0; !longBuffers_.empty() && attempt < 50; ++attempt) {   // up to about half a second to let go
            Sleep(10);
            reclaim_all_long_messages();
        }
        step = "TerminateKDMAPIStream";
        returned = call_driver_with_time_limit([native] { return native->terminate_stream() ? 1u : 0u; }, closeWaitMilliseconds_, &answer);
    }
    if (!returned) return give_provider_up(step, closeWaitMilliseconds_);
    longBuffers_.clear();   // what the provider never gave back stays allocated on purpose
    bool terminated = answer != 0;
    assembler_.reset();
    open_ = false;
    failedSinceOpen_ = false;
    if (reportFailure && !terminated)
        return OutputStatus::failure(OutputErrorKind::InvalidOperation,
            "The KDMAPI provider rejected stream termination: " + native_->provider_path());
    return OutputStatus::success();
}

// v1 Close (lines 451-463): a rejected termination must not leave the module
// loaded for the next output transition.
OutputStatus KdmApiMidiOutput::close()
{
    OutputStatus status = close_stream(true);
    release_owned_native();
    return status;
}

// v1 Send, non-SysEx branch (lines 296-308).
OutputStatus KdmApiMidiOutput::send_short(uint32_t packed)
{
    OutputStatus failure;
    try_send_short(packed, failure);
    return failure;
}

bool KdmApiMidiOutput::try_send_short(uint32_t packed, OutputStatus& failure)
{
    // the common case (open and not collecting: OmniMIDI always, our bridge outside a send group) tests one byte, as
    // the `open_` test did before an earlier change; nothing collected can be waiting here (see sendMode_).
    // straight to the provider's entry point (no virtual call), and the SysEx buffer check is a test of the list here.
    if (sendMode_ != kSendDirect) return try_send_short_slow(packed, failure);
    if (!longBuffers_.empty()) reclaim_completed_long_messages();
    directShort_(packed);
    return true;
}

bool KdmApiMidiOutput::try_send_short_slow(uint32_t packed, OutputStatus& failure)
{
    if (sendMode_ == kSendClosed) {
        failure = OutputStatus::failure(OutputErrorKind::InvalidOperation, givenUp_.empty() ? "The KDMAPI output is not open." : givenUp_);
        return false;
    }
    reclaim_completed_long_messages();
    if (sendMode_ == kSendThroughNative) {   // a provider object without an entry point (test fakes)
        native_->send_short(packed);
        return true;
    }
    if (sendMode_ == kSendTimed) {   // no due time (live input, a song's forced values): stamped now, in order
        send_stamped(packed, 0, false);
        return true;
    }
    // inside a send group with our bridge, collected (handed over when 64 are collected).
    group_[groupCount_++] = packed;
    if (groupCount_ == kGroupMax) flush_group();
    return true;
}

// the player's send group into the collection, as try_send_short_slow stores each (64 at a time go to the bridge at
// the same places). Finished SysEx buffers are looked for once per group instead of before every message. Outside collecting
// (never asked for by the player then) every message goes through try_send_short.
bool KdmApiMidiOutput::try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, OutputStatus& failure)
{
    if (sendMode_ != kSendCollect) return MidiOutput::try_send_short_group(packed, count, processed, failure);
    reclaim_completed_long_messages();
    for (uint32_t i = 0; i < count; ++i) {
        group_[groupCount_++] = packed[i];
        if (groupCount_ == kGroupMax) flush_group();
        processed = i + 1;
    }
    return true;
}

// the collected short messages in one call to the bridge. A closed output takes nothing (as one by one).
void KdmApiMidiOutput::flush_group()
{
    const uint32_t count = groupCount_;
    if (count == 0) return;
    groupCount_ = 0;
    if (!open_ || native_ == nullptr) return;
    native_->send_short_group(group_.get(), count);
}

// v1 Send, SysEx branch (lines 296-306).
OutputStatus KdmApiMidiOutput::send_long(const output::SystemExclusiveEvent& fragment)
{
    flush_group();   // the short messages sent before it come first
    if (!open_) return OutputStatus::failure(OutputErrorKind::InvalidOperation, givenUp_.empty() ? "The KDMAPI output is not open." : givenUp_);
    if (fragment.length == 0) return OutputStatus::success();
    reclaim_completed_long_messages();
    output::SystemExclusivePacket packet;
    if (assembler_.accept(fragment, packet)) {
        OutputStatus status = send_long_packet(packet, fragment);
        mark_untimed_send();   // later stamps not before this SysEx (it is stamped on arrival)
        return status;
    }
    return OutputStatus::success();
}

// (option 1): the channel message with its due time (the engine clock, QPC: the same clock as SVMS's on Windows).
bool KdmApiMidiOutput::try_send_short_due(uint32_t packed, int64_t dueClockTicks, OutputStatus& failure)
{
    if (sendMode_ != kSendTimed) return try_send_short(packed, failure);
    if (!longBuffers_.empty()) reclaim_completed_long_messages();
    send_stamped(packed, dueClockTicks, true);
    return true;
}

void KdmApiMidiOutput::send_stamped(uint32_t packed, int64_t dueClockTicks, bool hasDue)
{
    uint64_t now = 0, frequency = 0;
    if (!native_->timed_clock(now, frequency)) {   // (not seen; the message then goes as before, on arrival)
        native_->send_short(packed);
        return;
    }
    uint64_t stamp = now;
    if (hasDue && dueClockTicks > 0) dueClockTicks += slept_ticks();   // the engine clock leaves out sleep, this one does not
    if (hasDue && dueClockTicks > 0 && static_cast<uint64_t>(dueClockTicks) < now) {
        stamp = static_cast<uint64_t>(dueClockTicks);
        if (now - stamp > maxEarlyTicks_) stamp = now - maxEarlyTicks_;
    }
    if (stamp < lastStamp_) stamp = lastStamp_;
    lastStamp_ = stamp;
    if (!native_->send_short_at(packed, stamp)) {   // refused by the provider: sent untimed (on arrival), counted
        ++untimedFallbacks_;
        native_->send_short(packed);
        mark_untimed_send();
    }
}

void KdmApiMidiOutput::mark_untimed_send()
{
    uint64_t now = 0, frequency = 0;
    if (timed_ && native_ != nullptr && native_->timed_clock(now, frequency) && now > lastStamp_) lastStamp_ = now;
}

// v1 Panic (lines 319-329); order from panic_message().
OutputStatus KdmApiMidiOutput::panic()
{
    flush_group();   // the notes sent before the panic come before it, so it releases them
    if (!open_) return OutputStatus::success();
    for (int i = 0; i < platform::kPanicMessageCount; ++i) native_->send_short(platform::panic_message(i).packed);
    mark_untimed_send();   //
    return OutputStatus::success();
}

// v1 Reset (lines 331-337).
OutputStatus KdmApiMidiOutput::reset()
{
    flush_group();   // handed over first, then reset like every message before it (the order one by one had)
    assembler_.reset();
    if (!open_) return OutputStatus::success();
    KdmApiNative* native = native_;
    if (!reset_driver_with_time_limit([native] { native->reset_stream(); return 1u; }))   //
        return give_provider_up("ResetKDMAPIStream", kResetLimitMilliseconds);
    reclaim_all_long_messages();
    mark_untimed_send();   //
    return OutputStatus::success();
}

// v1 SendLongPacket's NotSupportedException text (lines 341-344).
std::string KdmApiMidiOutput::unsupported_long_message() const
{
    return "The selected KDMAPI provider can send short MIDI messages but does not export "
        "PrepareLongData, SendDirectLongData, and UnprepareLongData. System Exclusive playback requires that prepared "
        "long-message contract (" + native_->long_message_status() + "). Provider: " + native_->provider_path();
}

std::string KdmApiMidiOutput::sysex_disabled_reason() const
{
    return (native_ != nullptr && !native_->supports_long_messages()) ? unsupported_long_message() : std::string();
}

// v1 ThrowLongIfError (lines 415-422): no native error text for KDMAPI.
OutputStatus KdmApiMidiOutput::long_error(uint32_t code, const char* operation,
    const output::SystemExclusivePacket& packet, const output::SystemExclusiveEvent& finalEvent,
    const void* headerCopy) const
{
    if (code == 0) return OutputStatus::success();
    const MIDIHDR& header = *static_cast<const MIDIHDR*>(headerCopy);
    std::string detail = output::describe_sysex_failure(operation, code, std::string(), sourceFile_, &packet, finalEvent,
        static_cast<int32_t>(sizeof(MIDIHDR)), header.dwBufferLength, header.dwBytesRecorded, header.dwFlags,
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(header.lpData)), static_cast<int>(sizeof(void*)));
    return OutputStatus::failure(OutputErrorKind::Win32, detail, static_cast<int32_t>(code));
}

// v1 SendLongPacket (lines 339-371).
OutputStatus KdmApiMidiOutput::send_long_packet(const output::SystemExclusivePacket& packet,
    const output::SystemExclusiveEvent& finalEvent)
{
    if (!native_->supports_long_messages())
        return OutputStatus::failure(OutputErrorKind::NotSupported, unsupported_long_message());
    LongBuffer* buffer = allocate_long_buffer(packet.bytes.data(), packet.bytes.size());
    if (buffer == nullptr)
        return OutputStatus::failure(OutputErrorKind::OutOfMemory, out_of_memory_for_sysex_message());
    if (!room_for_one_more(longBuffers_)) {   // before the driver gets the buffer, not after
        free_long_buffer(buffer);
        return OutputStatus::failure(OutputErrorKind::OutOfMemory, out_of_memory_for_sysex_message());
    }
    const uint32_t headerSize = static_cast<uint32_t>(sizeof(MIDIHDR));
    MIDIHDR headerCopy = *buffer->header;
    OutputStatus status = long_error(native_->prepare_long(buffer->header, headerSize), "PrepareLongData", packet,
        finalEvent, &headerCopy);
    if (!status.ok()) {
        failedSinceOpen_ = true;
        free_long_buffer(buffer);
        return status;
    }
    buffer->prepared = true;
    uint32_t result = native_->send_long(buffer->header, headerSize);
    if (result != 0) {
        failedSinceOpen_ = true;
        native_->unprepare_long(buffer->header, headerSize);
        buffer->prepared = false;
        status = long_error(result, "SendDirectLongData", packet, finalEvent, &headerCopy);
        free_long_buffer(buffer);
        return status;
    }
    longBuffers_.push_back(buffer);
    return OutputStatus::success();
}

// v1 ReclaimCompletedLongMessages (lines 373-386).
void KdmApiMidiOutput::reclaim_completed_long_messages()
{
    if (longBuffers_.empty()) return;
    const uint32_t headerSize = static_cast<uint32_t>(sizeof(MIDIHDR));
    for (size_t i = longBuffers_.size(); i-- > 0;) {
        if (!long_buffer_done(*longBuffers_[i])) continue;
        native_->unprepare_long(longBuffers_[i]->header, headerSize);
        longBuffers_[i]->prepared = false;
        free_long_buffer(longBuffers_[i]);
        longBuffers_.erase(longBuffers_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

// v1 ReclaimAllLongMessages (lines 388-399). as in winmm_midi_output.cpp, a buffer the provider still holds after the reset
// (MIDIERR_STILLPLAYING) stays valid; freed, the provider would later read and write memory used for other things.
void KdmApiMidiOutput::reclaim_all_long_messages()
{
    if (longBuffers_.empty()) return;
    const uint32_t headerSize = static_cast<uint32_t>(sizeof(MIDIHDR));
    for (size_t i = longBuffers_.size(); i-- > 0;) {
        if (longBuffers_[i]->prepared && native_->unprepare_long(longBuffers_[i]->header, headerSize) == MIDIERR_STILLPLAYING) continue;
        free_long_buffer(longBuffers_[i]);
        longBuffers_.erase(longBuffers_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

} // namespace win32
} // namespace midibn
