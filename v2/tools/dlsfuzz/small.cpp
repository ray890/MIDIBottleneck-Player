// two small readers with damaged input. "dll": the reader of a DLL's list of functions (exports_kdmapi_from in
// v2/platform/win32/kdmapi_midi_output.cpp, taken out of it by prep.js). "start": v2/synths/kdmapi-bridge/bridge_autostart.h, which
// finds the synth and its "start by itself" box. No DLL is loaded, the registry is not read and no program is started. See README.md.
#include "guard.h"
#include "damage.h"
#include "dll_reader.h"          // made by prep.js: namespace dllreader
#include "bridge_autostart.h"
#include <crtdbg.h>

void rf_undefined(const char* kind, void* where)
{
    std::printf("UNDEFINED case=%lld step=%s kind=%s at %s\n", (long long)g_case.load(), g_step, kind, place((char*)where - 1).c_str());
    std::fflush(stdout);
}
static void on_bad_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) { say_end("sig=the-C-library-ends-the-program"); _exit(1); }
static int done(bool bad) { std::printf("RESULT: %s\n", bad ? "FAIL" : "PASS"); std::fflush(stdout); g_exiting = true; return bad ? 1 : 0; }
static int error(const char* what, const std::string& name) { std::printf("RESULT: ERROR %s %s\n", what, name.c_str()); std::fflush(stdout); g_exiting = true; return 2; }

// ---- "dll"
static const char* const kNames[] = { "IsKDMAPIAvailable", "InitializeKDMAPIStream", "TerminateKDMAPIStream", "ResetKDMAPIStream", "SendDirectData", "Other" };
// A small valid DLL of this program's own kind (32- or 64-bit): `names` names, the five wanted ones last. apart: the names in a second section.
static Bytes make_dll(uint32_t names, bool apart, bool wanted = true)
{
    const bool wide = sizeof(void*) == 8;
    const uint32_t optional = wide ? 240 : 224, first = 0x400, room = (40 + names * 4 + names * 24 + 511) & ~511u;
    Bytes d(first + room * (apart ? 2 : 1));
    d[0] = 'M'; d[1] = 'Z'; put_number(d, 0x3C, 4, 0x80, false);
    size_t h = 0x80; std::memcpy(&d[h], "PE\0\0", 4); put_number(d, h + 4, 2, wide ? 0x8664 : 0x14C, false); put_number(d, h + 6, 2, apart ? 2 : 1, false);
    put_number(d, h + 20, 2, optional, false); put_number(d, h + 22, 2, 0x2002, false);
    h += 24; put_number(d, h, 2, wide ? 0x20B : 0x10B, false); put_number(d, h + (wide ? 108 : 92), 4, 16, false);
    put_number(d, h + (wide ? 112 : 96), 4, 0x1000, false); put_number(d, h + (wide ? 116 : 100), 4, room, false);
    h += optional;
    const uint32_t second = 0x1000 + ((room + 4095) & ~4095u);
    for (uint32_t s = 0; s < (apart ? 2u : 1u); ++s, h += 40) {
        std::memcpy(&d[h], s ? ".data" : ".rdata", 5); put_number(d, h + 8, 4, room, false); put_number(d, h + 12, 4, s ? second : 0x1000, false);
        put_number(d, h + 16, 4, room, false); put_number(d, h + 20, 4, first + s * room, false);
    }
    put_number(d, first + 24, 4, names, false); put_number(d, first + 32, 4, 0x1000 + 40, false);
    for (uint32_t i = 0; i < names; ++i) {
        const uint32_t at = apart ? i * 24 : 40 + names * 4 + i * 24;
        put_number(d, first + 40 + i * 4, 4, (apart ? second : 0x1000) + at, false);
        const char* n = kNames[wanted && i + 5 >= names ? i + 5 - names : 5];
        std::memcpy(&d[first + (apart ? room : 0) + at], n, std::strlen(n));
    }
    return d;
}
static HANDLE g_file = INVALID_HANDLE_VALUE;
static bool ask_dll(const Bytes& d)
{
    DWORD n = 0;
    SetFilePointer(g_file, 0, nullptr, FILE_BEGIN);
    if ((!d.empty() && !WriteFile(g_file, d.data(), (DWORD)d.size(), &n, nullptr)) || !SetEndOfFile(g_file)) { error("cannot write the work file", ""); _exit(2); }
    return dllreader::exports_kdmapi_from(g_file);
}
static Bytes damaged_dll(uint64_t seed, uint64_t number)
{
    seed_case(seed, number);
    Bytes d = make_dll(5 + rnd(20), rnd(2) != 0);
    if (rnd(2)) {                                          // the numbers the reader uses
        const bool wide = sizeof(void*) == 8; const uint32_t sections = 0x80 + 24 + (wide ? 240 : 224), directory = 0x80 + 24 + (wide ? 112 : 96);
        const uint32_t at[] = { 0x3C, 0x80 + 6, 0x80 + 20, directory - 4, directory, directory + 4, sections + 8, sections + 12, sections + 16, sections + 20, sections + 48, sections + 52,
            sections + 56, sections + 60, 0x400 + 24, 0x400 + 32, 0x400 + 40 + rnd(5) * 4 };
        for (int k = 1 + (int)rnd(3); k > 0; --k) {
            const uint32_t p = at[rnd(sizeof at / sizeof at[0])], w = p == 0x86 || p == 0x94 ? 2 : 4;
            uint32_t old = 0; if (p + 4 <= d.size()) std::memcpy(&old, &d[p], w);
            put_number(d, p, w, rnd(2) ? extreme(d.size()) : old + rnd(64) - 32, false);
        }
    }
    if (!rnd(3)) damage(d, 0, false);
    return d;
}

// ---- "start"
static std::wstring g_folder;                              // the work folder of this process
static bool put_file(const std::wstring& name, const std::string& text)
{
    HANDLE f = CreateFileW((g_folder + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, text.data(), (DWORD)text.size(), &n, nullptr);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    return ok;
}
struct Answer { std::wstring app; bool start; };
static Answer ask_start(const std::wstring& folder, const std::wstring& setting)   // as the bridge and the player do; the path in a block of its own
{
    wchar_t* app = (wchar_t*)take_block(MAX_PATH * sizeof(wchar_t));
    std::memset(app, 0x7F, MAX_PATH * sizeof(wchar_t));
    g_step = "find"; mbbridge::app_path_for(folder.c_str(), app, MAX_PATH);
    Answer a; a.app = app;                                 // runs into the block's end when the text has none
    g_step = "ask"; a.start = mbbridge::start_when_asked(app, setting.c_str());
    give_block(app);
    return a;
}
static bool wrong(const char* what, bool ok) { if (!ok) std::printf("WRONG case=%lld sig=%s\n", (long long)g_case.load(), what); return !ok; }
static bool known_start()
{
    bool bad = false;
    const std::wstring yes = g_folder + L"\\yes.ini", no = g_folder + L"\\no.ini", fill(400, L'x');
    put_file(L"yes.ini", "start_when_asked=1\n"); put_file(L"no.ini", "start_when_asked=0\n");
    const std::wstring app = g_folder + L"\\MIDIBottleneckSynth.exe";
    Answer a;
    g_case = 0; a = ask_start(g_folder, yes); bad |= wrong("the usual place, installed box ticked", a.start && a.app == app);
    g_case = 1; put_file(L"MIDIBottleneckSynth.ini", "start_when_asked=0\n"); a = ask_start(g_folder, yes); bad |= wrong("the file beside the synth comes first", !a.start);
    g_case = 2; put_file(L"MIDIBottleneckSynth.ini", "a=2\r\nstart_when_asked=1\r\n"); a = ask_start(g_folder, no); bad |= wrong("ticked beside the synth", a.start);
    // folders of every length. Windows opens paths of up to 259 characters
    for (int n = 1; n <= 300; ++n) {
        g_case = 1000 + n; const std::wstring f = (L"C:\\" + fill).substr(0, (size_t)n); a = ask_start(f, yes);
        const bool fits = n + 24 < MAX_PATH;
        bad |= wrong("a long folder", fits ? a.app == f + L"\\MIDIBottleneckSynth.exe" && a.start : a.app.empty() && !a.start);
    }
    // "app=" lines of every length
    for (int n = 5; n <= 300; ++n) {
        g_case = 2000 + n; const std::wstring p = (L"C:\\" + fill).substr(0, (size_t)n - 2) + L"\\a";
        put_file(L"MBSynthBridge.ini", "app=" + std::string(p.begin(), p.end()) + "\n"); a = ask_start(g_folder, yes);
        bad |= wrong("a long app= line", n < MAX_PATH ? a.app == p && a.start : a.app.empty() && !a.start);
    }
    for (int n = 0; n <= 400; ++n) { g_case = 3000 + n; a = ask_start(L"C:\\nothing-here", fill.substr(0, (size_t)n)); if (n > 0) bad |= wrong("a long SettingsPath", !a.start); }
    return bad;
}
static void one_start(uint64_t seed, uint64_t number)
{
    seed_case(seed, number);
    std::string text[2] = { "start_when_asked=1\r\nvoices=500\r\nname=a\r\n", "app=C:\\x\\MIDIBottleneckSynth.exe\r\nother=1\r\n" };
    for (int k = 0; k < 2; ++k) {
        Bytes b(text[k].begin(), text[k].end());
        if (!rnd(3)) { const Bytes junk(rnd(rnd(4) ? 700 : 9000), (uint8_t)(rnd(3) ? 'y' : rnd(256))); b.insert(b.begin() + rnd((uint32_t)b.size() + 1), junk.begin(), junk.end()); }
        if (rnd(3)) damage(b, 0, false);
        put_file(k ? L"MBSynthBridge.ini" : L"MIDIBottleneckSynth.ini", std::string(b.begin(), b.end()));
    }
    std::wstring folder = g_folder, setting;
    if (!rnd(3)) { folder.clear(); for (uint32_t n = rnd(420); n > 0; --n) folder += (wchar_t)(rnd(12) ? L'a' + rnd(26) : rnd(3) ? L'\\' : 1 + rnd(0xFFFE)); }
    for (uint32_t n = 1 + rnd(rnd(4) ? 60 : 420); n > 0; --n) setting += (wchar_t)(rnd(12) ? L'a' + rnd(26) : rnd(3) ? L'%' : 1 + rnd(0xFFFE));
    if (rnd(2)) setting = L"%APPDATA%\\" + setting;
    ask_start(folder, setting);
}

int main(int argc, char** argv)
{
    std::vector<std::string> a(argv + 1, argv + argc);
    if (!set_limits()) return error("the limits could not be set", "");
    _set_invalid_parameter_handler(on_bad_parameter);
    if (a.size() == 1 && a[0] == "plant") { g_case = 0; g_step = "plant"; wchar_t t[4]; wcscpy_s(t, L"too long"); return done(false); }
    if (a.size() < 3 || (a[0] != "dll" && a[0] != "start") || (a[1] != "known" && !(a[1] == "run" && a.size() == 6))) return error("usage: plant | dll|start known <work folder> | dll|start run <work folder> <seed> <count> <first case>", "");
    const bool dll = a[0] == "dll", known = a[1] == "known";
    if (GetFileAttributesA(a[2].c_str()) == INVALID_FILE_ATTRIBUTES) return error("no such folder:", a[2]);
    char own[60]; std::snprintf(own, sizeof own, "\\small-%lu", GetCurrentProcessId());
    const std::string folder = a[2] + own;
    CreateDirectoryA(folder.c_str(), nullptr);
    g_folder.assign(folder.begin(), folder.end());
    if (dll) {
        g_file = CreateFileA((folder + "\\work.bin").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (g_file == INVALID_HANDLE_VALUE) return error("cannot make the work file in", folder);
    }
    bool bad = false;
    uint64_t yes = 0, count = 0;
    if (dll) {                                             // the undamaged ones first, also before a run
        g_step = "known";
        g_case = 0; bad |= wrong("a good DLL", ask_dll(make_dll(5, false)));
        g_case = 1; bad |= wrong("a good DLL, names apart", ask_dll(make_dll(9, true)));
        g_case = 2; bad |= wrong("a DLL without the functions", !ask_dll(make_dll(9, true, false)));
        g_case = 3; const double from = cpu_seconds(); bad |= wrong("65,536 names, each read by itself", ask_dll(make_dll(65536, true)));
        std::printf("65,536 names: %.2f s\n", cpu_seconds() - from);
        Bytes empty; g_case = 4; bad |= wrong("an empty file", !ask_dll(empty));
    } else bad |= known_start();
    if (!known) {
        const uint64_t seed = std::strtoull(a[3].c_str(), nullptr, 10), first = std::strtoull(a[5].c_str(), nullptr, 10);
        count = std::strtoull(a[4].c_str(), nullptr, 10);
        for (uint64_t n = first; n < first + count; ++n) {
            g_case = (int64_t)n; g_case_start = now_ms();
            if (dll) { const Bytes d = damaged_dll(seed, n); g_step = "read"; yes += ask_dll(d); } else one_start(seed, n);
            g_case_start = 0;
        }
    }
    if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
    for (const wchar_t* n : { L"yes.ini", L"no.ini", L"MIDIBottleneckSynth.ini", L"MBSynthBridge.ini" }) DeleteFileW((g_folder + L"\\" + n).c_str());
    RemoveDirectoryA(folder.c_str());
    if (!known) std::printf("DONE cases=%llu loaded=%llu slowest=0\n", (unsigned long long)count, (unsigned long long)yes);
    return done(bad);
}
