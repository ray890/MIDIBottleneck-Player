// Host test of the UTF-8 to UTF-16 conversion the JNI files use for every string they give to Java.
// A file name with an emoji (a 4-byte UTF-8 sequence) came out garbled with NewStringUTF.
// Build and run (any C++11 compiler, no Android needed):
//   g++ -std=c++11 -Wall -Wextra -I ../core/src/main/cpp utf8_text_test.cpp -o utf8_text_test && ./utf8_text_test
#include "utf8_text.h"

#include <cstdio>
#include <string>

using midibn::android::utf8_to_utf16;

static int g_checks = 0, g_failures = 0;

static void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); }
}

int main()
{
    check(utf8_to_utf16("") == std::u16string(), "empty");
    check(utf8_to_utf16("plain ASCII") == u"plain ASCII", "ASCII");
    check(utf8_to_utf16("caf\xC3\xA9") == u"café", "two-byte letter");
    check(utf8_to_utf16("\xE2\x82\xAC") == u"€", "three-byte euro sign");
    check(utf8_to_utf16("\xE6\x97\xA5\xE6\x9C\xAC") == u"日本", "three-byte CJK");
    // U+1F3B9 MUSICAL KEYBOARD: F0 9F 8E B9 -> D83C DFB9 (what NewStringUTF could not do)
    check(utf8_to_utf16("\xF0\x9F\x8E\xB9") == std::u16string({ 0xD83C, 0xDFB9 }), "emoji becomes a surrogate pair");
    check(utf8_to_utf16("a\xF0\x9F\x8E\xB9.mid") == std::u16string({ 'a', 0xD83C, 0xDFB9, '.', 'm', 'i', 'd' }), "emoji inside a file name");
    check(utf8_to_utf16("\xF0\x90\x80\x80") == std::u16string({ 0xD800, 0xDC00 }), "U+10000, the first code point outside the BMP");
    check(utf8_to_utf16("\xF4\x8F\xBF\xBF") == std::u16string({ 0xDBFF, 0xDFFF }), "U+10FFFF, the last one");
    // bad input never drops text silently and never reads past the end
    check(utf8_to_utf16("\xF0\x9F\x8E") == std::u16string({ 0xFFFD }), "cut-off 4-byte sequence at the end");
    check(utf8_to_utf16("ab\xE2\x82") == std::u16string({ 'a', 'b', 0xFFFD }), "cut-off 3-byte sequence at the end");
    check(utf8_to_utf16("\x80x") == std::u16string({ 0xFFFD, 'x' }), "stray continuation byte");
    check(utf8_to_utf16("\xC0\x80") == std::u16string({ 0xFFFD, 0xFFFD }), "overlong NUL is not accepted");
    check(utf8_to_utf16("\xED\xA0\x80") == std::u16string({ 0xFFFD, 0xFFFD, 0xFFFD }), "an encoded surrogate is not accepted");
    check(utf8_to_utf16("\xF4\x90\x80\x80") == std::u16string({ 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD }), "above U+10FFFF is not accepted");
    check(utf8_to_utf16(std::string("a\0b", 3)) == std::u16string({ 'a', 0, 'b' }), "an embedded NUL is kept");
    std::printf("utf8_text_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
