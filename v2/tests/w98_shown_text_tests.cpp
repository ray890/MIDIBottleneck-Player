// plain characters for what an old font lacks (platform/win9x/w98_shown_text.h), with real fonts of this PC.
// Run: midibn-w98-shown-text-tests             exit 0 = pass, 1 = a fault, 2 = could not run
//      midibn-w98-shown-text-tests --must-fail expects the bar to stay: must report a fault (exit 1)
#include "../platform/win9x/w98_shown_text.h"
#include "../platform/win9x/w98_text_cache.h"
#include <cstdio>
#include <cstring>
#include <vector>

static int g_bad = 0, g_checks = 0;
static void check(const std::string& got, const std::string& want, const char* what)
{
    ++g_checks;
    if (got == want) return;
    ++g_bad;
    std::printf("FAIL %s: got \"%s\", expected \"%s\"\n", what, got.c_str(), want.c_str());
}

// Windows' own count of this program's drawing objects (Windows 95/98 has few for all programs together).
static int objects() { GdiFlush(); return static_cast<int>(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)); }
static void check_objects(int before, const char* what)
{
    ++g_checks;
    const int now = objects();
    if (now == before && before > 0) return;
    ++g_bad;
    std::printf("FAIL %s: %d drawing objects before, %d after\n", what, before, now);
}

int main(int argc, char** argv)
{
    const bool mustFail = argc > 1 && std::strcmp(argv[1], "--must-fail") == 0;
    if (argc > 1 && !mustFail) { std::printf("ERROR: unknown option %s\n", argv[1]); return 2; }
    if (GetACP() != 1252) { std::printf("ERROR: needs code page 1252, this PC has %u\n", GetACP()); return 2; }
    const auto none = [](unsigned char) { return true; };
    const auto all = [](unsigned char) { return false; };
    using w98shown::replaced;
    check(replaced("2 events  \x95  1 track", none), mustFail ? "2 events  \x95  1 track" : "2 events  |  1 track", "separator");
    check(replaced("16 \x95", none), "16 *", "mark after a channel's number");
    check(replaced("\x95 a line", none), "* a line", "mark before a line");
    check(replaced("\x97", none), "-", "an empty value");
    check(replaced("Track routing\x85", none), "Track routing...", "three dots");
    check(replaced("\x93" "a\x94 \x91" "b\x92 1\x96" "2 \x99", none), "\"a\" 'b' 1-2 (TM)", "quotes, a range, a trade mark");
    check(replaced("caf\xE9 \xB5s \xB7 \xD7", none), "caf\xE9 \xB5s \xB7 \xD7", "letters and signs are never touched");
    check(replaced("a \x95 b\x97" "c\x85", all), "a \x95 b\x97" "c\x85", "a font that has them keeps them");
    check(replaced("", none), "", "nothing");
    check(replaced("\x95\ta \x97 b\x85", none, true), "*\ta - b\x85", "rich text: only one character for one");
    ++g_checks;
    if (w98shown::may_need(L"caf\x00E9 1/2") || !w98shown::may_need(L"a\x2026") || w98shown::may_need(L"a\x2026", 1) || w98shown::may_need(nullptr)) { ++g_bad; std::printf("FAIL the quick look\n"); }
    // symbols no Western page has (both conversions use this table)
    char out[64];
    w98tc::convert_small(L"\x25CB song 5 \x2715 \x2265 1 \x2192 2 \x25B8", out, sizeof out);
    check(out, "o song 5 x >= 1 -> 2 >", "symbols of the Channels page and the analysis");
    // real fonts: Arial has the characters; a font made for another code page's place has not (System: Windows' oldest)
    const auto make = [](const char* face, int height) { return CreateFontA(height, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, 0, 0, 0, 0, face); };
    HFONT arial = make("Arial", -13), arialBig = make("Arial", -40);
    int lacksSystem = 0;
    HFONT system = static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
    for (const char c : { '\x85', '\x95', '\x96', '\x97' }) {
        check(w98shown::shown(std::string(1, c), arial), std::string(1, c), "Arial");
        check(w98shown::shown(std::string(1, c), arialBig), std::string(1, c), "Arial, large");
        lacksSystem += w98shown::font_lacks(system, static_cast<unsigned char>(c));
    }
    ++g_checks;
    if (!w98shown::font_lacks(arial, 0x81)) { ++g_bad; std::printf("FAIL Arial: an undefined place counts as a character\n"); }
    // looking at a font leaves no drawing object behind: 40 fonts (more than are remembered), four characters each, twice
    {
        const int before = objects();
        for (int i = 0; i < 80; ++i) {
            HFONT f = make("Arial", -60 - i % 40);
            for (const char c : { '\x81', '\x85', '\x95', '\x97' }) w98shown::font_lacks(f, static_cast<unsigned char>(c));
            DeleteObject(f);
        }
        check_objects(before, "after looking at 80 fonts");
    }
    // Windows' drawing memory is used up for a moment: no wrong answer, and none that stays. (Arial's place 0x81 is a
    // character it lacks, 0x97 one it has; new sizes, so nothing is remembered yet. Without a free place no drawing can begin: the code
    // before kept "has it" for 0x81 then. The other way round, 0x97 kept as missing, never showed on Windows 10, before or after.)
    // Taking every object a program may have (10,000) is what makes Windows write "GDIObjectLeak" (Windows Error Reporting) into its event
    // log at each run of this test: that is this block, not the code under test, whose objects are counted here too.
    const int beforeFull = objects();
    {
        HFONT none1 = make("Arial", -17), some[6];
        for (int i = 0; i < 6; ++i) some[i] = make("Arial", -19 - i);
        std::vector<HGDIOBJ> full;   // small bitmaps: of deleted brushes Windows keeps ten, so giving back the first ten frees no place
        while (full.size() < 70000) { HGDIOBJ b = CreateBitmap(1, 1, 1, 1, nullptr); if (!b) break; full.push_back(b); }
        HDC room = CreateCompatibleDC(nullptr);
        if (room) DeleteDC(room);
        const bool usedUp = room == nullptr && !full.empty();
        w98shown::font_lacks(none1, 0x81);
        int during = 0, after = 0;
        for (int i = 0; i < 6; ++i) {   // one more free place each time: how many a drawing takes is Windows' own matter
            if (!full.empty()) { DeleteObject(full.back()); full.pop_back(); }
            during += w98shown::font_lacks(some[i], 0x97);
        }
        for (size_t i = 0; i < full.size(); ++i) DeleteObject(full[i]);
        if (!usedUp) { std::printf("ERROR the drawing memory could not be used up here\n"); return 2; }
        g_checks += 3;
        for (int i = 0; i < 6; ++i) { after += w98shown::font_lacks(some[i], 0x97); DeleteObject(some[i]); }
        if (during) { ++g_bad; std::printf("FAIL a character Arial has counts as missing while nothing can be drawn\n"); }
        if (after) { ++g_bad; std::printf("FAIL ... and still does afterwards\n"); }
        if (!w98shown::font_lacks(none1, 0x81)) { ++g_bad; std::printf("FAIL a missing character counts as there after a drawing that could not begin\n"); }
        DeleteObject(none1);
    }
    check_objects(beforeFull, "after the drawing memory was used up");
    DeleteObject(arial);
    DeleteObject(arialBig);
    std::printf("System font here lacks %d of 4 (told, not judged: it depends on the Windows)\n", lacksSystem);
    std::printf("%d checks, %d faults\n%s\n", g_checks, g_bad, g_bad ? "FAIL" : "PASS");
    return g_bad ? 1 : 0;
}
