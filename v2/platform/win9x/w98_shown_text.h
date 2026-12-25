// texts that are only SHOWN on Windows 95/98, for fonts that lack a character.
// The old bitmap fonts there (MS Sans Serif, System) have no dash, no three dots and no bullet at 0x80 to 0x9F: Windows draws a thick
// bar. A text on its way to the screen gets plain characters instead ("-", "...", "|"), but only where the font used there lacks the
// character, found by drawing it once. File names, and everything typed or read back, keep the real character (w98_wapi_ui.cpp).
// Header only, so the same code runs in a test on a PC (v2/tests/w98_shown_text_tests.cpp).
#pragma once
#include <windows.h>
#include <string.h>
#include <string>

namespace w98shown {

// What stands for a character the font lacks; nullptr = left as it is. (The bullet depends on its place: replaced() below.)
inline const char* stand_in(wchar_t c)
{
    switch (c) {
    case 0x2013: case 0x2014: return "-";
    case 0x2018: case 0x2019: case 0x201A: return "'";
    case 0x201C: case 0x201D: case 0x201E: return "\"";
    case 0x2039: return "<";
    case 0x203A: return ">";
    case 0x2026: return "...";
    case 0x2022: return "*";
    case 0x2122: return "(TM)";
    case 0x20AC: return "EUR";
    case 0x0152: return "OE";
    case 0x0153: return "oe";
    case 0x0160: return "S";
    case 0x0161: return "s";
    case 0x0178: return "Y";
    case 0x017D: return "Z";
    case 0x017E: return "z";
    default: return nullptr;
    }
}

inline bool single_byte_page()
{
    static int one = -1;
    if (one < 0) { CPINFO info; one = GetCPInfo(CP_ACP, &info) && info.MaxCharSize == 1 ? 1 : 0; }
    return one == 1;
}

inline bool may_need(const wchar_t* w, int n = -1)   // a quick look: nearly every text ends here
{
    if (w) for (int i = 0; n < 0 ? w[i] != 0 : i < n; ++i) if (w[i] > 0xFF && stand_in(w[i])) return true;
    return false;
}

// `text` (ANSI) with its stand-ins. `lacks(byte)` says whether the font has no such character. `one_for_one`: only stand-ins of one
// character (rich text, whose bold parts are found by position).
template <class Lacks> std::string replaced(const std::string& text, Lacks lacks, bool one_for_one = false)
{
    size_t first = 0;
    while (first < text.size() && static_cast<unsigned char>(text[first]) < 0x80) ++first;
    if (first == text.size() || !single_byte_page()) return text;
    std::string out(text, 0, first);
    for (size_t i = first; i < text.size(); ++i) {
        const unsigned char b = static_cast<unsigned char>(text[i]);
        wchar_t c = 0;
        const char* r = b >= 0x80 && MultiByteToWideChar(CP_ACP, 0, &text[i], 1, &c, 1) == 1 ? stand_in(c) : nullptr;
        if (!r || (one_for_one && r[1] != 0) || !lacks(b)) { out += text[i]; continue; }
        // a bullet between two spaced parts ("2 events  *  1 track") is a separator; before a line or after a number it is a mark
        if (c == 0x2022 && i >= 2 && text[i - 1] == ' ' && text[i - 2] == ' ' && i + 1 < text.size() && text[i + 1] == ' ') r = "|";
        out += r;
    }
    return out;
}

// Draws one character with the font selected in `dc`; its picture as bits, and its width.
struct Picture { BYTE bits[96 * 96 / 8]; int width; };
// False when Windows could not draw it (its drawing memory is used up): the picture then says nothing about the font.
inline bool draw(HDC dc, unsigned char b, Picture& p)
{
    memset(&p, 0, sizeof p);
    HBITMAP bmp = CreateBitmap(96, 96, 1, 1, nullptr);
    if (!bmp) return false;
    HGDIOBJ old = SelectObject(dc, bmp);
    SIZE s = {};
    bool done = old != nullptr;
    done = done && PatBlt(dc, 0, 0, 96, 96, WHITENESS);
    done = done && TextOutA(dc, 4, 4, reinterpret_cast<const char*>(&b), 1);
    done = done && GetTextExtentPoint32A(dc, reinterpret_cast<const char*>(&b), 1, &s);
    p.width = s.cx;
    if (old) SelectObject(dc, old);
    done = done && GetBitmapBits(bmp, sizeof p.bits, p.bits) == static_cast<LONG>(sizeof p.bits);
    DeleteObject(bmp);
    return done;
}

// A character is missing when it is drawn exactly like one the code page does not define (0x81, 0x90 in 1252; 0x98 in 1250 and 1251).
// `drawn`: false when it could not be drawn; the answer is then "not missing" and must not be remembered.
inline bool probe(HFONT font, unsigned char b, bool& drawn)
{
    drawn = false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HGDIOBJ old = SelectObject(dc, font);
    bool lacks = false;
    if (old) {
        Picture* p = new Picture[2];
        drawn = draw(dc, b, p[0]);
        const unsigned char undefined[] = { 0x81, 0x90, 0x98 };
        for (int i = 0; i < 3 && !lacks && drawn; ++i) {
            if (undefined[i] == b) continue;
            drawn = draw(dc, undefined[i], p[1]);
            lacks = drawn && memcmp(&p[0], &p[1], sizeof(Picture)) == 0;
        }
        delete[] p;
        SelectObject(dc, old);
    }
    DeleteDC(dc);
    return lacks;
}

struct Lock {   // several threads set texts
    static CRITICAL_SECTION& cs() { static CRITICAL_SECTION s; static bool made = (InitializeCriticalSection(&s), true); (void)made; return s; }
    Lock() { EnterCriticalSection(&cs()); }
    ~Lock() { LeaveCriticalSection(&cs()); }
};

// The answer of probe(), remembered by what the font is (a font's handle is used again for another font).
inline bool font_lacks(HFONT font, unsigned char b)
{
    struct Known { LOGFONTA font; BYTE asked[16], lacks[16]; };
    static Known known[12];
    static int count = 0, next = 0;
    LOGFONTA a;
    memset(&a, 0, sizeof a);
    if (b < 0x80 || !font || GetObjectA(font, sizeof a, &a) != static_cast<int>(sizeof a)) return false;
    const size_t end = strnlen(a.lfFaceName, LF_FACESIZE);
    memset(a.lfFaceName + end, 0, LF_FACESIZE - end);
    const int at = (b - 0x80) / 8, bit = 1 << (b % 8);
    Lock lock;
    int k = 0;
    while (k < count && memcmp(&known[k].font, &a, sizeof a) != 0) ++k;
    if (k == count) {
        k = next;
        next = (next + 1) % 12;
        if (count < 12) ++count;
        memset(&known[k], 0, sizeof known[k]);
        known[k].font = a;
    }
    if (!(known[k].asked[at] & bit)) {
        bool drawn = false;
        const bool lacks = probe(font, b, drawn);
        if (!drawn) return false;   // asked again next time
        known[k].asked[at] = static_cast<BYTE>(known[k].asked[at] | bit);
        if (lacks) known[k].lacks[at] = static_cast<BYTE>(known[k].lacks[at] | bit);
    }
    return (known[k].lacks[at] & bit) != 0;
}

inline std::string shown(const std::string& text, HFONT font, bool one_for_one = false)
{
    return replaced(text, [font](unsigned char b) { return font_lacks(font, b); }, one_for_one);
}

} // namespace w98shown
