// the per-control remembered Windows 95/98 form of label text (platform/win9x/w98_text_cache.h) against the old conversion.
// Runs on x64/x86 (the header's code is plain Win32). The reference below is a copy of the old A() from w98_wapi_ui.cpp.
// Run: midibn-w98-text-cache-tests            all checks, exit 0 = pass, 1 = a difference, 2 = could not run
//      midibn-w98-text-cache-tests --must-fail  checks against a deliberately wrong reference: must report a difference (exit 1)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN   // the XP toolset's older SDK header objbase.h does not compile as C++ without it
#endif
#include "../platform/win9x/w98_text_cache.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static bool g_broken = false;   // --must-fail: the reference leaves the minus sign unreplaced

static std::string ref_A(const wchar_t* w)
{
    if (!w) return std::string();
    std::wstring plain;
    for (int i = 0; w[i] != 0; ++i) {
        wchar_t c = w[i];
        if (c > 0x2000) {
            if (c == 0x25B8 || c == 0x25B6 || c == 0x25BA) { plain += L'>'; continue; }
            if (c == 0x25BE || c == 0x25BC) { plain += L'v'; continue; }
            if (c == 0x25C2 || c == 0x25C0 || c == 0x25C4) { plain += L'<'; continue; }
            if (c == 0x25B4 || c == 0x25B2) { plain += L'^'; continue; }
            if (c == 0x2212) { plain += g_broken ? L'~' : L'-'; continue; }
            if (c == 0x2009 || c == 0x200A || c == 0x202F) { plain += L' '; continue; }
            if (c == 0x221E) { plain += L"inf"; continue; }
            if (c == 0x2713 || c == 0x2714) { plain += L'x'; continue; }
        }
        plain += c;
    }
    const int n = static_cast<int>(plain.size());
    int len = WideCharToMultiByte(CP_ACP, 0, plain.c_str(), n, nullptr, 0, nullptr, nullptr);
    std::string s(len > 0 ? len : 0, '\0');
    if (len > 0) WideCharToMultiByte(CP_ACP, 0, plain.c_str(), n, &s[0], len, nullptr, nullptr);
    return s;
}

static unsigned long long g_seed = 12345;
static unsigned rnd() { g_seed = g_seed * 6364136223846793005ULL + 1442695040888963407ULL; return static_cast<unsigned>(g_seed >> 33); }

int main(int argc, char** argv)
{
    g_broken = argc > 1 && std::strcmp(argv[1], "--must-fail") == 0;
    if (argc > 1 && !g_broken) { std::fprintf(stderr, "ERROR: unknown option %s\n", argv[1]); return 2; }
    const wchar_t alphabet[] = { L'a', L'Z', L'0', L'9', L' ', L'%', L'.', L'/', 0x00E9, 0x00B5, 0x00B0, 0x2212, 0x2009, 0x25B8, 0x25BE, 0x25C2,
                                 0x25B4, 0x221E, 0x2713, 0x4E2D, 0x20AC, 0x2026 };
    const int na = static_cast<int>(sizeof alphabet / sizeof alphabet[0]);
    long long checked = 0, diffs = 0;
    wchar_t texts[40][160];
    int lens[40];
    for (int t = 0; t < 40; ++t) {   // a pool of texts (some empty, some long enough to be too long to remember) reused many times
        lens[t] = t < 2 ? 0 : (t < 30 ? 1 + static_cast<int>(rnd() % 40) : 100 + static_cast<int>(rnd() % 60));
        for (int i = 0; i < lens[t]; ++i) texts[t][i] = alphabet[rnd() % na];
        texts[t][lens[t]] = 0;
    }
    for (int step = 0; step < 400000; ++step) {
        // odd steps: few controls, each mostly the same text (the live-label pattern, many hits); even steps: more handles than
        // memory slots and random texts (many misses, replacements and collisions)
        const unsigned hv = (step & 1) ? rnd() % 20 : rnd() % 300;
        HWND h = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(0x100 + hv));
        const bool nullText = (rnd() % 97) == 0;
        const wchar_t* w = nullText ? nullptr : texts[(step & 1) ? (hv + (rnd() % 16 == 0 ? 1 : 0)) % 40 : rnd() % 40];
        if ((rnd() % 5) == 0 && !nullText) {   // a changed text: one character differs
            static wchar_t tmp[160];
            std::wcscpy(tmp, w);
            const int L = static_cast<int>(std::wcslen(tmp));
            if (L > 0) tmp[rnd() % L] = alphabet[rnd() % na];
            w = tmp;
        }
        char out[520];
        out[0] = 'X';
        const bool ok = w98tc::convert_cached(h, w, out, static_cast<int>(sizeof out), true);
        ++checked;
        const std::string want = ref_A(w);
        // too long for the stack form: the program's caller then uses the old A() itself, so only the converted case is compared
        if (ok && want != out) ++diffs;
        if (!ok && w && std::wcslen(w) <= 50 && want.size() > 0 && want.size() < 250) ++diffs;   // a short text must always convert
    }
    w98tc::State& st = w98tc::state();
    std::printf("checked %lld updates, hits %ld, misses %ld, cache-vs-fresh mismatches %ld, differences from the old conversion %lld\n",
                checked, static_cast<long>(st.hits), static_cast<long>(st.misses), static_cast<long>(st.mismatches), diffs);
    if (st.hits < 1000 || st.misses < 1000) { std::printf("ERROR: the run did not exercise both hits and misses\n"); return 2; }
    if (diffs != 0 || st.mismatches != 0) { std::printf(g_broken ? "difference found, as this mode must\n" : "FAIL: a difference\n"); return 1; }
    std::printf("PASS: every update identical\n");
    return 0;
}
