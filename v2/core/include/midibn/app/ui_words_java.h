// Writes the text of the Android side of the shared word table (UiWords.java) from ui_words.def (prompt 019, W1).
// Used by the tool midibn-ui-words-java (which writes the checked-in file) and by the test "ui-words-java" (which fails
// when the checked-in file differs). Header-only, no Android and no Java needed to run it.
#pragma once

#include "ui_words.h"

#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace midibn {
namespace app {

namespace ui_words_java_detail {
inline std::string constant_name(const char* camel) {
    std::string s;
    for (const char* p = camel; *p; ++p) {
        if (p != camel && std::isupper(static_cast<unsigned char>(*p)) && !std::isupper(static_cast<unsigned char>(p[-1]))) s += '_';
        s += static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
    }
    return s;
}
/** A Java string literal of a UTF-8 text: quotes and backslashes escaped, line break, carriage return, tab, backspace and
 *  form feed as \\n \\r \\t \\b \\f, every other non-ASCII or control character as \\uXXXX. */
inline std::string literal(const std::string& u) {
    std::string out = "\"";
    for (size_t i = 0; i < u.size();) {
        unsigned char c = static_cast<unsigned char>(u[i]);
        unsigned cp = c;
        size_t len = 1;
        if (c >= 0xF0) { cp = c & 0x07; len = 4; }
        else if (c >= 0xE0) { cp = c & 0x0F; len = 3; }
        else if (c >= 0xC0) { cp = c & 0x1F; len = 2; }
        for (size_t k = 1; k < len && i + k < u.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(u[i + k]) & 0x3F);
        i += len;
        if (cp == '"') out += "\\\"";
        else if (cp == '\\') out += "\\\\";
        else if (cp >= 0x20 && cp < 0x7F) out += static_cast<char>(cp);
        // (review F8): Java turns \u000a and \u000d into real line breaks before it reads the string (a compile
        // error), so the control characters with a short escape are written with it.
        else if (cp == '\n') out += "\\n";
        else if (cp == '\r') out += "\\r";
        else if (cp == '\t') out += "\\t";
        else if (cp == '\b') out += "\\b";
        else if (cp == '\f') out += "\\f";
        else if (cp < 0x10000) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", cp); out += b; }
        else { char b[16]; cp -= 0x10000; std::snprintf(b, sizeof b, "\\u%04x\\u%04x", 0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF)); out += b; }
    }
    return out + "\"";
}
inline const char* id_text(int i) { return ui_words_detail::texts()[i]; }
inline const char* id_name(int i) {
    static const char* const n[] = {
#define UIW_NAME(id, text) #id,
#define UIW_TEXT(id, text) #id,
#define UIW_CHOICES(id, list, def)
#define UIW_UNIT(id, text)
#define UIW_FLAG(id, flag)
#include "ui_words.def"
#undef UIW_NAME
#undef UIW_TEXT
#undef UIW_CHOICES
#undef UIW_UNIT
#undef UIW_FLAG
    };
    return n[i];
}
/** Android-only short wording: the LG G6 layout needs shorter texts than the desktop pages, which keep the
 *  wording in ui_words.def. A text listed here replaces the .def text in UiWords.java only; a choice list replaces the
 *  whole list of that id (choices separated by '|', same number and order as in the .def). */
struct AndroidOverride { const char* id; const char* text; };
inline const AndroidOverride* android_text_overrides(size_t* n) {
    static const AndroidOverride t[] = {
        { "FixedDelayOneBlock", "1 block, ~%dms" },
        { "FixedDelayBlocks", "%d blocks, ~%dms" },
    };
    *n = sizeof t / sizeof t[0];
    return t;
}
inline const AndroidOverride* android_choices_overrides(size_t* n) {
    static const AndroidOverride t[] = {
        { "TakeEvents", "Immediately|Per audio block|Steadily" },
    };
    *n = sizeof t / sizeof t[0];
    return t;
}
inline std::string android_text(int i) {
    size_t n = 0;
    const AndroidOverride* o = android_text_overrides(&n);
    for (size_t k = 0; k < n; ++k) if (std::string(o[k].id) == id_name(i)) return o[k].text;
    return id_text(i);
}
inline std::vector<std::string> android_choices(int id, const std::vector<std::string>& desktop) {
    size_t n = 0;
    const AndroidOverride* o = android_choices_overrides(&n);
    for (size_t k = 0; k < n; ++k) {
        if (std::string(o[k].id) != id_name(id)) continue;
        std::vector<std::string> v;
        std::string cur;
        for (const char* p = o[k].text;; ++p) {
            if (*p == '|' || *p == 0) { v.push_back(cur); cur.clear(); if (!*p) break; }
            else cur += *p;
        }
        return v;
    }
    return desktop;
}
} // namespace ui_words_java_detail

/** The whole text of UiWords.java (LF line ends). */
inline std::string ui_words_java_text() {
    using namespace ui_words_java_detail;
    std::string o;
    o += "// GENERATED from v2/core/include/midibn/app/ui_words.def by the tool midibn-ui-words-java. DO NOT EDIT BY HAND.\n";
    o += "// Change the .def, rebuild the tool, and write this file again: midibn-ui-words-java <this file's path>\n";
    o += "// (the core test \"ui-words-java\" fails when this file and the table differ).\n";
    o += "// Licence: GPLv3 core file; the author extends the BASS permission of the companion to it.\n";
    o += "package org.midibottleneck.words;\n\n";
    o += "/** The shared word table: names, choice order, units and fixed words of the Android pages and the desktop pages. */\n";
    o += "public final class UiWords {\n";
    o += "    private UiWords() {}\n\n";
    o += "    /** Bits of the {@code *_FLAGS} constants. */\n";
    o += "    public static final int FLAG_RESTARTS = 1, FLAG_WAIT_ONLY = 2, FLAG_DROP_ONLY = 4;\n\n";
    o += "    // names and fixed texts\n";
    const int count = static_cast<int>(UiWord::Count_);
    for (int i = 0; i < count; ++i)
        o += "    public static final String " + constant_name(id_name(i)) + " = " + literal(android_text(i)) + ";\n";
    size_t n = 0;
    const UiChoicesEntry* ch = ui_words_detail::choices(&n);
    o += "\n    // choice texts in their shown order, and the index of the default (-1 = none)\n";
    for (size_t i = 0; i < n; ++i) {
        const std::string c = constant_name(id_name(static_cast<int>(ch[i].id)));
        o += "    public static final String[] " + c + "_CHOICES = {";
        std::vector<std::string> v = android_choices(static_cast<int>(ch[i].id), ui_choices(ch[i].id));
        for (size_t k = 0; k < v.size(); ++k) o += (k ? ", " : " ") + literal(v[k]);
        o += " };\n";
        o += "    public static final int " + c + "_DEFAULT = " + std::to_string(ch[i].def) + ";\n";
    }
    const UiUnitEntry* un = ui_words_detail::units(&n);
    o += "\n    // units\n";
    for (size_t i = 0; i < n; ++i)
        o += "    public static final String " + constant_name(id_name(static_cast<int>(un[i].id))) + "_UNIT = " + literal(un[i].text) + ";\n";
    const UiFlagEntry* fl = ui_words_detail::flags(&n);
    o += "\n    // flags (restarts the sound; applies only in Wait; applies only in the Drop choices)\n";
    std::vector<int> seen;
    for (size_t i = 0; i < n; ++i) {
        const int id = static_cast<int>(fl[i].id);
        bool done = false;
        for (size_t k = 0; k < seen.size(); ++k) if (seen[k] == id) done = true;
        if (done) continue;
        seen.push_back(id);
        o += "    public static final int " + constant_name(id_name(id)) + "_FLAGS = " + std::to_string(ui_flags(fl[i].id)) + ";\n";
    }
    o += "}\n";
    return o;
}

} // namespace app
} // namespace midibn
