// UTF-8 to UTF-16 for the strings the JNI files hand to Java.
//
// JNI's NewStringUTF expects "modified UTF-8": it reads a 4-byte sequence (an emoji, a character outside the Basic
// Multilingual Plane) as two broken 3-byte ones, so a file name with an emoji came out garbled. The strings of the core are
// plain UTF-8, so every JNI file converts them here and builds the Java string with NewString (UTF-16). No JNI types are used,
// so a plain C++ test can run it (tests/utf8_text_test.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace midibn {
namespace android {

// Invalid or cut-off sequences become U+FFFD (one per bad lead byte); a code point above U+FFFF becomes a surrogate pair;
// overlong forms, surrogates encoded in UTF-8 and values above U+10FFFF are invalid.
inline std::u16string utf8_to_utf16(const std::string& text)
{
    std::u16string out;
    out.reserve(text.size());
    const unsigned char* p = reinterpret_cast<const unsigned char*>(text.data());
    const size_t n = text.size();
    for (size_t i = 0; i < n;) {
        uint32_t c = p[i];
        int extra = 0;
        uint32_t least = 0;
        if (c < 0x80) { extra = 0; }
        else if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; least = 0x80; }
        else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; least = 0x800; }
        else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; least = 0x10000; }
        else { out.push_back(0xFFFD); ++i; continue; }
        if (extra > 0 && i + static_cast<size_t>(extra) >= n) { out.push_back(0xFFFD); break; }
        bool ok = true;
        for (int k = 1; k <= extra; ++k) {
            if ((p[i + k] & 0xC0) != 0x80) { ok = false; break; }
            c = (c << 6) | (p[i + k] & 0x3F);
        }
        if (!ok || c < least || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) { out.push_back(0xFFFD); ++i; continue; }
        i += static_cast<size_t>(extra) + 1;
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(c));
        }
    }
    return out;
}

} // namespace android
} // namespace midibn
