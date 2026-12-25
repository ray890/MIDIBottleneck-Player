// the Windows 95/98 form of a label's text, kept per control.
// The live updates set well over a hundred labels per refresh and most of them do not change between refreshes. Before, each set
// converted the program's own text (UTF-16) to the Windows 98 code page again (replacement of a few symbols, then
// WideCharToMultiByte). Now the last text set on a control and its converted form are remembered; the same text on the same control
// is answered from the memory, a different text is converted as before and replaces the entry.
//
// Why the result cannot differ: the converted form is a pure function of the text (the symbol replacements are fixed, the code page
// is CP_ACP, which cannot change while a Windows 95/98 program runs, since a change needs a restart). An entry is used only when
// the stored source text equals the new text exactly (length and every character), so a changed text, a destroyed and reused window
// handle, or any other change always misses and converts afresh. The window handle only chooses where to look.
// Texts longer than 127 characters are not remembered (converted as before). No waiting: when another thread holds the memory the
// call converts without it.
//
// Header only so the same code runs in a test on x64 (v2/tests/w98_text_cache_tests.cpp), where it is compared with the old conversion.
#pragma once
#include <windows.h>
#include <string.h>

namespace w98tc {

// Symbols of our labels that a Western code page lacks and that would come out as "?": plain characters instead. A page that
// has the symbol (Japanese: triangles, circles, arrows) keeps it, since a file's name may contain it. nullptr = nothing to replace.
inline const wchar_t* plain_symbol(wchar_t c)
{
    if (c <= 0x2000) return nullptr;
    const wchar_t* r = nullptr;
    switch (c) {
    case 0x25B8: case 0x25B6: case 0x25BA: r = L">"; break;
    case 0x25BE: case 0x25BC: r = L"v"; break;
    case 0x25C2: case 0x25C0: case 0x25C4: r = L"<"; break;
    case 0x25B4: case 0x25B2: r = L"^"; break;
    case 0x2212: r = L"-"; break;
    case 0x2009: case 0x200A: case 0x202F: r = L" "; break;
    case 0x221E: r = L"inf"; break;
    case 0x2713: case 0x2714: r = L"x"; break;
    case 0x2715: r = L"x"; break;     // "refused" on the Channels page
    case 0x25CB: r = L"o"; break;     // "waiting" there
    case 0x2261: r = L"="; break;
    case 0x2264: r = L"<="; break;
    case 0x2265: r = L">="; break;    // (Windows' own nearest character was "=", another meaning)
    case 0x2192: r = L"->"; break;
    case 0x2190: r = L"<-"; break;
    case 0x25C6: r = L"*"; break;
    default: return nullptr;
    }
    char a[4];
    wchar_t back = 0;
    const int n = WideCharToMultiByte(CP_ACP, 0, &c, 1, a, 4, nullptr, nullptr);
    return n > 0 && MultiByteToWideChar(CP_ACP, 0, a, n, &back, 1) == 1 && back == c ? nullptr : r;
}

// Converts as w98_wapi_ui.cpp's A() does into `out` (size `cap`); false when the text does not fit (the caller then uses A()).
inline bool convert_small(const wchar_t* w, char* out, int cap)
{
    if (!w) { out[0] = 0; return true; }
    wchar_t plain[256];
    int k = 0;
    for (int i = 0; w[i] != 0; ++i) {
        wchar_t c = w[i];
        if (k >= 250) return false;
        if (const wchar_t* r = plain_symbol(c)) { while (*r) plain[k++] = *r++; continue; }
        plain[k++] = c;
    }
    if (k == 0) { out[0] = 0; return true; }
    const int len = WideCharToMultiByte(CP_ACP, 0, plain, k, out, cap - 1, nullptr, nullptr);
    if (len <= 0) return false;
    out[len] = 0;
    return true;
}

enum { kSlots = 128, kMaxWide = 127, kMaxAnsi = 2 * kMaxWide + 1 };   // an ANSI character is at most 2 bytes

struct Slot {
    HWND h;
    int wn;                 // characters in w (0 = empty slot)
    int an;                 // bytes in a
    wchar_t w[kMaxWide + 1];
    char a[kMaxAnsi + 1];
};

struct State {
    Slot slot[kSlots];
    volatile LONG busy;
    long hits, misses, mismatches;   // counters (the test reads them); plain, not atomic: no lock-prefixed instruction, since the 386 build must not contain one, and only the test needs exact counts
};

inline State& state() { static State s; return s; }   // zero-initialised (static storage)

inline unsigned slot_of(HWND h)
{
    const unsigned long v = static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(h));
    return static_cast<unsigned>((v ^ (v >> 7) ^ (v >> 14)) % kSlots);
}

// Same result as convert_small(w, out, cap), answered from the memory when the control `h` last got exactly this text.
// `check`: also converts afresh on every hit and counts a difference in state().mismatches (the test and debug builds).
inline bool convert_cached(HWND h, const wchar_t* w, char* out, int cap, bool check = false)
{
    if (!w || cap <= kMaxAnsi + 1) return convert_small(w, out, cap);
    int wn = 0;
    while (wn <= kMaxWide && w[wn] != 0) ++wn;
    if (wn > kMaxWide || wn == 0) return convert_small(w, out, cap);   // long or empty: no point remembering
    State& st = state();
    Slot& s = st.slot[slot_of(h)];
    if (InterlockedExchange(const_cast<LONG*>(&st.busy), 1) != 0) return convert_small(w, out, cap);   // taken by another thread: no waiting
    if (s.h == h && s.wn == wn && memcmp(s.w, w, static_cast<size_t>(wn) * sizeof(wchar_t)) == 0) {
        memcpy(out, s.a, static_cast<size_t>(s.an) + 1);
        const int an = s.an;
        InterlockedExchange(const_cast<LONG*>(&st.busy), 0);
        ++st.hits;
        if (check) {
            char fresh[kMaxAnsi + 2];
            if (!convert_small(w, fresh, static_cast<int>(sizeof fresh)) || strcmp(fresh, out) != 0 || static_cast<int>(strlen(out)) != an)
                ++st.mismatches;
        }
        return true;
    }
    InterlockedExchange(const_cast<LONG*>(&st.busy), 0);
    ++st.misses;
    if (!convert_small(w, out, cap)) return false;
    if (InterlockedExchange(const_cast<LONG*>(&st.busy), 1) == 0) {
        const int an = static_cast<int>(strlen(out));
        if (an <= kMaxAnsi) {
            s.h = h; s.wn = wn; s.an = an;
            memcpy(s.w, w, static_cast<size_t>(wn) * sizeof(wchar_t));
            memcpy(s.a, out, static_cast<size_t>(an) + 1);
        }
        InterlockedExchange(const_cast<LONG*>(&st.busy), 0);
    }
    return true;
}

} // namespace w98tc
