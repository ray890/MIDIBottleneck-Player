// the 9x player's timing log of the built-in synth (platform/win9x/w98_sonivox_timing.cpp), always on there: a stop after
// a long song writes 20,000 note lines while the user waits, so they must not each be written to the disk; nothing may be cut off.
//   cl /nologo /std:c++17 /EHsc /MT /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Icore\include tests\w98_sonivox_log_tests.cpp
// Writes sonivox-timing.txt next to the test program. Exit 0 pass, 1 a check failed, 2 ERROR (no log file).
#include <cstdio>
#include <string>
static int g_flushes = 0;
namespace std { static int counted_flush(FILE* f) { ++g_flushes; return ::fflush(f); } }
#define fflush counted_flush
#include "../platform/win9x/w98_sonivox_timing.cpp"
#undef fflush

static int g_failed = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++g_failed; }

int main()
{
    w98timing::open_session(10000, 1000, 1, 1, "Sonivox", "sonivox-timing.txt", 22050, "When full: x");
    if (!w98timing::g_file) { std::puts("ERROR: no log file"); return 2; }
    for (int i = 0; i < 25000; ++i) w98timing::note_on(1000000000000LL + i * 5805, 1000000000000LL + i * 5000, 60);
    const int before = g_flushes;
    w98timing::close_session();
    std::printf("     %d disk writes asked for at the stop\n", g_flushes - before);
    check(g_flushes - before < 50, "the stop asks for few disk writes");
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string file(path);
    file = file.substr(0, file.find_last_of('\\') + 1) + "sonivox-timing.txt";
    std::string text;
    if (FILE* f = std::fopen(file.c_str(), "rb")) { char b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) text.append(b, n); std::fclose(f); }
    if (text.empty()) { std::puts("ERROR: the log cannot be read"); return 2; }
    int notes = 0;
    for (size_t p = 0; (p = text.find("\nN ", p)) != std::string::npos; ++p) ++notes;
    check(notes == 20000, "all 20,000 kept notes are in the log");
    check(text.find("Keep each audio block on time on\r\n") != std::string::npos, "the longest header is not cut off");
    check(text.find("=== stopped ===") > text.rfind("\nN ") && text.find("\nEND: ") != std::string::npos, "the closing lines come after the notes");
    std::printf("RESULT: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
