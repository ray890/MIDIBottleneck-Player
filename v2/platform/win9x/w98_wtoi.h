// (Trial 21, 12-20): the Windows 95/98 players' own _wtoi and _wtol (w98_kernel32_stubs.cpp puts them in place of the
// C runtime's).
//
// Why: CRTDLL's _wtoi and _wtol (and MSVCRT 6's, the same code) do not read the wide text themselves. They call
// WideCharToMultiByte(CP_ACP, 0, text, -1, buffer, 20, ...) and then atol (read in SysWOW64\crtdll.dll: push 0x14, push -1, call
// WideCharToMultiByte, call atol). Windows 98 SE's WideCharToMultiByte then read past the end of a short text: the Pentium's
// Trial 21 run 1 crashed in KERNEL32 at start-up converting "--close-when-done 2500" (main.cpp, _wtoi(argv[++i])), with
// EAX = 20 (the buffer size) and the read refused at 00F01000, the first byte of a page that was not there
// (midibn9x-crash.txt; vm9x/CRASH9X.md). Which texts sit next to such a page depends on the memory layout, so the
// same build ran on some machines and not on others.
//
// This version reads only up to the end marker (the terminating 0). Results for the texts the program passes (digits with an
// optional sign, leading blanks) are the same as the C runtime's: blanks (space, tab, CR, LF, VT, FF) skipped, one '+' or '-',
// decimal digits until the first other character, wrapping on overflow as the C runtime's atol does. One difference, in no
// text the program passes: a text of 20 or more characters, which the C runtime's buffer of 20 cut short.
#pragma once

namespace w98 {

inline long wide_to_long(const wchar_t* text)
{
    if (!text) return 0;
    while (*text == L' ' || (*text >= L'\t' && *text <= L'\r')) ++text;
    bool negative = false;
    if (*text == L'-') { negative = true; ++text; }
    else if (*text == L'+') ++text;
    unsigned long value = 0;
    while (*text >= L'0' && *text <= L'9') { value = value * 10u + static_cast<unsigned long>(*text - L'0'); ++text; }
    return static_cast<long>(negative ? 0ul - value : value);
}

} // namespace w98
