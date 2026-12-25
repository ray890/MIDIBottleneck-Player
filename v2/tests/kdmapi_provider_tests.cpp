// the player's KDMAPI provider detection (kdmapi_providers_from, kdmapi_file_is_bridge, kdmapi_provider_set_key, the choice).
// Works only on files in a folder of its own beside this program: copies of OUR bridge DLL (built beside it) and of this program (a
// stand-in "other provider" with the right architecture). Nothing is loaded; no real OmniMIDI is opened.
#include <windows.h>

#include "kdmapi_midi_output.h"
#include "win32_platform.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace midibn;

namespace {
int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// a small hand-made PE file with an export table naming `names` (no code; never loaded). Two sections: the export directory and
// its name list at RVA 0x1000 (file 0x400), and a second one at RVA 0x2000 (file 0x600) that holds the name texts for NamesInOtherSection.
enum class FakeKind { Good, NamesInOtherSection, ExeFlag, NamesOutOfFile, HugeNameCount, Truncated };
bool write_fake_dll(const std::wstring& path, uint16_t machine, const std::vector<std::string>& names, FakeKind kind)
{
    const bool pe64 = machine == 0x8664;
    const uint16_t optionalSize = pe64 ? 240 : 224;
    const uint32_t peAt = 0x80, sectionsAt = peAt + 24 + optionalSize;
    std::vector<unsigned char> img(0x800, 0);
    auto put16 = [&](size_t at, uint16_t v) { std::memcpy(&img[at], &v, 2); };
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(&img[at], &v, 4); };
    img[0] = 'M'; img[1] = 'Z';
    put32(0x3C, peAt);
    put32(peAt, 0x00004550);
    put16(peAt + 4, machine);
    put16(peAt + 6, 2);
    put16(peAt + 20, optionalSize);
    put16(peAt + 22, kind == FakeKind::ExeFlag ? 0x0022 : 0x2022);
    const size_t optional = peAt + 24;
    put16(optional, pe64 ? 0x20B : 0x10B);
    put32(optional + (pe64 ? 108 : 92), 16);
    const size_t directories = optional + (pe64 ? 112 : 96);
    put32(directories, 0x1000);
    put32(directories + 4, 0x200);
    for (uint32_t s = 0; s < 2; ++s) {
        const size_t at = sectionsAt + s * 40;
        std::memcpy(&img[at], s == 0 ? ".edata" : ".rdata", 6);
        put32(at + 8, 0x200);
        put32(at + 12, 0x1000 + s * 0x1000);
        put32(at + 16, 0x200);
        put32(at + 20, 0x400 + s * 0x200);
    }
    put32(0x400 + 24, kind == FakeKind::HugeNameCount ? 0x7FFFFFFFu : static_cast<uint32_t>(names.size()));
    put32(0x400 + 32, 0x1028);
    uint32_t textRva = kind == FakeKind::NamesInOtherSection ? 0x2000 : 0x1028 + 4 * static_cast<uint32_t>(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        put32(0x428 + 4 * i, kind == FakeKind::NamesOutOfFile ? 0x9000 : textRva);
        const size_t file = textRva >= 0x2000 ? 0x600 + (textRva - 0x2000) : 0x400 + (textRva - 0x1000);
        std::memcpy(&img[file], names[i].c_str(), names[i].size() + 1);
        textRva += static_cast<uint32_t>(names[i].size() + 1);
    }
    if (kind == FakeKind::Truncated) img.resize(0x410);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, img.data(), static_cast<DWORD>(img.size()), &written, nullptr) && written == img.size();
    CloseHandle(f);
    return ok;
}
}

int main()
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring exe = self, dir = exe.substr(0, exe.find_last_of(L'\\'));
    const std::wstring bridge = dir + (sizeof(void*) == 8 ? L"\\MBSynthBridge64.dll" : L"\\MBSynthBridge32.dll");
    const std::wstring t = dir + L"\\kdmapi-provider-test";
    CreateDirectoryW(t.c_str(), nullptr);
    CreateDirectoryW((t + L"\\a").c_str(), nullptr);
    CreateDirectoryW((t + L"\\b").c_str(), nullptr);
    CHECK(CopyFileW(bridge.c_str(), (t + L"\\a\\OmniMIDI.dll").c_str(), FALSE));          // the bridge copied as OmniMIDI.dll
    CHECK(CopyFileW(exe.c_str(), (t + L"\\b\\OmniMIDI.dll").c_str(), FALSE));             // stands in for a real OmniMIDI
    CHECK(win32::kdmapi_file_is_bridge(t + L"\\a\\OmniMIDI.dll"));
    CHECK(!win32::kdmapi_file_is_bridge(t + L"\\b\\OmniMIDI.dll"));
    CHECK(!win32::kdmapi_file_is_bridge(exe));   // this program checks for the marker but never contains it whole

    std::vector<std::pair<std::wstring, std::string> > c;
    c.push_back(std::make_pair(t + L"\\a\\OmniMIDI.dll", std::string("beside the player")));
    c.push_back(std::make_pair(t + L"\\missing\\OmniMIDI.dll", std::string("nowhere")));
    c.push_back(std::make_pair(t + L"\\b\\OmniMIDI.dll", std::string("installed on this PC (system folder)")));
    c.push_back(std::make_pair(t + L"\\A\\omnimidi.dll", std::string("the same file again")));
    const std::vector<win32::KdmApiProvider> found = win32::kdmapi_providers_from(c);
    CHECK(found.size() == 2);
    if (found.size() == 2) {
        CHECK(found[0].is_bridge && found[0].description == "MIDIBottleneck Synth (its bridge), beside the player");
        CHECK(!found[1].is_bridge && found[1].description == "OmniMIDI, installed on this PC (system folder)");
    }
    // The set fingerprint changes when the set changes and not otherwise (case of the path does not matter).
    std::vector<win32::KdmApiProvider> one(found.begin(), found.begin() + (found.empty() ? 0 : 1));
    CHECK(win32::kdmapi_provider_set_key(found) == win32::kdmapi_provider_set_key(win32::kdmapi_providers_from(c)));
    CHECK(win32::kdmapi_provider_set_key(found) != win32::kdmapi_provider_set_key(one));

    // A file of the other architecture is not offered.
    const std::wstring other = dir + (sizeof(void*) == 8 ? L"\\..\\..\\build-x86\\Release\\MBSynthBridge32.dll" : L"\\..\\..\\build-x64\\Release\\MBSynthBridge64.dll");
    if (GetFileAttributesW(other.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::vector<std::pair<std::wstring, std::string> > o(1, std::make_pair(other, std::string("x")));
        CHECK(win32::kdmapi_providers_from(o).empty());
    } else std::printf("  (other-architecture bridge not built: that check skipped)\n");

    // an installed but closed synth (fake install folder "a" holds the bridge as OmniMIDI.dll is not used here; the bridge is
    // copied under its own name) is offered as "installed on this PC (<folder>)"; the same folder running is one "running now" entry.
    CHECK(CopyFileW(bridge.c_str(), (t + L"\\a\\" + bridge.substr(bridge.find_last_of(L'\\') + 1)).c_str(), FALSE));
    const std::vector<std::wstring> none;
    std::vector<std::wstring> inst(1, t + L"\\a");
    std::vector<win32::KdmApiProvider> f1 = win32::kdmapi_providers_from(
        win32::kdmapi_provider_search_list(t + L"\\nowhere", none, t + L"\\nowhere", std::wstring(), inst));
    CHECK(f1.size() == 1);
    if (f1.size() == 1)
        CHECK(f1[0].is_bridge && f1[0].description == "MIDIBottleneck Synth (its bridge), installed on this PC (" + win32::wide_to_utf8(t + L"\\a") + ")");
    std::vector<win32::KdmApiProvider> f2 = win32::kdmapi_providers_from(
        win32::kdmapi_provider_search_list(t + L"\\nowhere", none, t + L"\\nowhere", t + L"\\a", inst));
    CHECK(f2.size() == 1);
    if (f2.size() == 1) CHECK(f2[0].description == "MIDIBottleneck Synth (its bridge), running now (" + win32::wide_to_utf8(t + L"\\a") + ")");
    CHECK(win32::kdmapi_provider_set_key(f1) == win32::kdmapi_provider_set_key(f2));   // starting the synth no longer changes the set
    CHECK(win32::kdmapi_providers_from(win32::kdmapi_provider_search_list(t + L"\\nowhere", none, t + L"\\nowhere", std::wstring(), none)).empty());
    // The message when the bridge says "unavailable" (synth closed, auto-start off); another provider keeps the old sentence.
    {   // (F2): with the box already ticked the message must not ask to tick it; it suggests starting the synth by hand once.
        const std::wstring ini = t + L"\\a\\MIDIBottleneckSynth.ini";
        const std::string bridgeInA = win32::wide_to_utf8(t + L"\\a\\" + bridge.substr(bridge.find_last_of(L'\\') + 1));
        const char* texts[2] = { "start_when_asked=1\n", "start_when_asked=0\n" };
        for (int k = 0; k < 2; ++k) {
            HANDLE f = CreateFileW(ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            DWORD n = 0;
            if (f != INVALID_HANDLE_VALUE) { WriteFile(f, texts[k], 19, &n, nullptr); CloseHandle(f); }
            const std::string m = win32::kdmapi_unavailable_message(bridgeInA);
            if (k == 0) CHECK(m.find("did not start when asked") != std::string::npos && m.find("once by hand") != std::string::npos && m.find("tick") == std::string::npos);
            else CHECK(m.find("or tick \"Start this synth by itself") != std::string::npos);
        }
        DeleteFileW(ini.c_str());
    }
    CHECK(win32::kdmapi_unavailable_message("C:\\fake\\OmniMIDI.dll") == "The KDMAPI provider reported that direct output is unavailable: C:\\fake\\OmniMIDI.dll");
    DeleteFileW((t + L"\\a\\" + bridge.substr(bridge.find_last_of(L'\\') + 1)).c_str());
    for (size_t i = 0; i < win32::kdmapi_installed_synth_folders().size(); ++i) {}   // the real registry is only read (may be empty)

    // The choice: a chosen file that has gone is reported by name, never replaced silently by another provider.
    win32::set_kdmapi_provider_choice(t + L"\\gone\\OmniMIDI.dll");
    platform::OutputStatus st;
    std::unique_ptr<win32::DynamicKdmApiNative> native = win32::DynamicKdmApiNative::load(L"", st);
    CHECK(!native && !st.ok() && st.message.find("you chose earlier was not found") != std::string::npos);
    win32::set_kdmapi_provider_choice(std::wstring());

    // The running synth app's folder: none is running in this test.
    std::printf("  running synth folder: '%s'\n", win32::wide_to_utf8(win32::kdmapi_running_synth_folder()).c_str());

    // (project decision of 12-11): any *.dll beside the player that exports KDMAPI is a provider; any other DLL is left out.
    {
        const std::wstring s = t + L"\\scan";
        CreateDirectoryW(s.c_str(), nullptr);
        const uint16_t mine = sizeof(void*) == 8 ? 0x8664 : 0x014C, theirs = sizeof(void*) == 8 ? 0x014C : 0x8664;
        const char* all[] = { "ReturnKDMAPIVer", "IsKDMAPIAvailable", "InitializeKDMAPIStream", "TerminateKDMAPIStream",
                              "ResetKDMAPIStream", "SendDirectData", "SendDirectLongData" };
        const std::vector<std::string> full(all, all + 7), missing(all, all + 5);   // `missing` lacks SendDirectData
        CHECK(write_fake_dll(s + L"\\synth-a.dll", mine, full, FakeKind::Good));
        CHECK(write_fake_dll(s + L"\\Synth-B.DLL", mine, full, FakeKind::Good));
        CHECK(write_fake_dll(s + L"\\far-names.dll", mine, full, FakeKind::NamesInOtherSection));
        CHECK(write_fake_dll(s + L"\\partial.dll", mine, missing, FakeKind::Good));
        CHECK(write_fake_dll(s + L"\\other-arch.dll", theirs, full, FakeKind::Good));
        CHECK(write_fake_dll(s + L"\\not-a-dll.dll", mine, full, FakeKind::ExeFlag));
        CHECK(write_fake_dll(s + L"\\bad-names.dll", mine, full, FakeKind::NamesOutOfFile));
        CHECK(write_fake_dll(s + L"\\huge-count.dll", mine, full, FakeKind::HugeNameCount));
        CHECK(write_fake_dll(s + L"\\cut.dll", mine, full, FakeKind::Truncated));
        CHECK(write_fake_dll(s + L"\\winmm.dll", mine, std::vector<std::string>(1, "midiOutOpen"), FakeKind::Good));
        CHECK(CopyFileW(exe.c_str(), (s + L"\\program-copy.dll").c_str(), FALSE));     // a real PE without KDMAPI exports
        CHECK(CopyFileW(bridge.c_str(), (s + L"\\renamed-bridge.dll").c_str(), FALSE)); // our real bridge under another name
        {
            HANDLE f = CreateFileW((s + L"\\text.dll").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            DWORD n = 0;
            if (f != INVALID_HANDLE_VALUE) { WriteFile(f, "this is not a program, only text that is long enough to be read as one.", 70, &n, nullptr); CloseHandle(f); }
        }
        CHECK(write_fake_dll(s + L"\\OmniMIDI.dll", mine, full, FakeKind::Good));         // searched by name, not by the scan
        CreateDirectoryW((s + L"\\folder.dll").c_str(), nullptr);

        CHECK(win32::kdmapi_file_exports_kdmapi(s + L"\\synth-a.dll"));
        CHECK(win32::kdmapi_file_exports_kdmapi(s + L"\\far-names.dll"));
        CHECK(win32::kdmapi_file_exports_kdmapi(s + L"\\renamed-bridge.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\partial.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\other-arch.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\not-a-dll.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\bad-names.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\huge-count.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\cut.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\winmm.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\program-copy.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\text.dll"));
        CHECK(!win32::kdmapi_file_exports_kdmapi(s + L"\\nothing-here.dll"));

        const std::vector<std::wstring> others = win32::kdmapi_other_dlls_in(s);
        CHECK(others.size() == 13);   // every *.dll file except OmniMIDI.dll (the folder named folder.dll is not a file)
        bool omniListed = false;
        for (size_t i = 0; i < others.size(); ++i) if (_wcsicmp(others[i].c_str(), (s + L"\\OmniMIDI.dll").c_str()) == 0) omniListed = true;
        CHECK(!omniListed);
        CHECK(!others.empty() && _wcsicmp(others[0].c_str(), (s + L"\\bad-names.dll").c_str()) == 0);   // sorted by name

        LARGE_INTEGER t0, t1, fq;
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&t0);
        const std::vector<win32::KdmApiProvider> scanned = win32::kdmapi_providers_from(
            win32::kdmapi_provider_search_list(s, none, t + L"\\nowhere", std::wstring(), none, others));
        QueryPerformanceCounter(&t1);
        std::printf("  scan of %u DLLs: %.2f ms\n", static_cast<unsigned>(others.size()), 1000.0 * (t1.QuadPart - t0.QuadPart) / fq.QuadPart);
        // OmniMIDI.dll (by name) first, then the KDMAPI DLLs in name order; fake ones have no product name, so their file name shows.
        CHECK(scanned.size() == 5);
        if (scanned.size() == 5) {
            CHECK(scanned[0].description == "OmniMIDI, beside the player");
            CHECK(scanned[1].description == "far-names.dll, beside the player");
            CHECK(scanned[2].is_bridge && scanned[2].description == "MIDIBottleneck Synth (its bridge), beside the player");
            CHECK(scanned[2].path == win32::wide_to_utf8(s + L"\\renamed-bridge.dll"));
            CHECK(scanned[3].description == "synth-a.dll, beside the player");
            CHECK(scanned[4].description == "Synth-B.DLL, beside the player");
        }
        // Two providers that would read the same get their file names added.
        std::vector<std::pair<std::wstring, std::string> > twins;
        twins.push_back(std::make_pair(s + L"\\OmniMIDI.dll", std::string("beside the player")));
        twins.push_back(std::make_pair(t + L"\\b\\OmniMIDI.dll", std::string("beside the player")));
        const std::vector<win32::KdmApiProvider> named = win32::kdmapi_providers_from(twins);
        CHECK(named.size() == 2 && named[0].description == "OmniMIDI (OmniMIDI.dll), beside the player");
        // The scan stops after kKdmApiScanMaxFiles names.
        const std::wstring many = t + L"\\many";
        CreateDirectoryW(many.c_str(), nullptr);
        for (size_t i = 0; i < win32::kKdmApiScanMaxFiles + 10; ++i) {
            wchar_t name[32];
            swprintf_s(name, L"\\x%03u.dll", static_cast<unsigned>(i));
            write_fake_dll(many + name, mine, missing, FakeKind::Good);
        }
        CHECK(win32::kdmapi_other_dlls_in(many).size() == win32::kKdmApiScanMaxFiles);
        for (size_t i = 0; i < win32::kKdmApiScanMaxFiles + 10; ++i) {
            wchar_t name[32];
            swprintf_s(name, L"\\x%03u.dll", static_cast<unsigned>(i));
            DeleteFileW((many + name).c_str());
        }
        RemoveDirectoryW(many.c_str());
        for (size_t i = 0; i < others.size(); ++i) DeleteFileW(others[i].c_str());
        DeleteFileW((s + L"\\OmniMIDI.dll").c_str());
        RemoveDirectoryW((s + L"\\folder.dll").c_str());
        CHECK(RemoveDirectoryW(s.c_str()));
    }

    DeleteFileW((t + L"\\a\\OmniMIDI.dll").c_str());
    DeleteFileW((t + L"\\b\\OmniMIDI.dll").c_str());
    RemoveDirectoryW((t + L"\\a").c_str());
    RemoveDirectoryW((t + L"\\b").c_str());
    RemoveDirectoryW(t.c_str());
    std::printf("%d checks, %d failed\n%s\n", g_checks, g_fail, g_fail ? "KDMAPI-PROVIDER-TESTS: FAILED" : "KDMAPI-PROVIDER-TESTS: PASSED");
    return g_fail ? 1 : 0;
}
