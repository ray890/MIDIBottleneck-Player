// The shared word table, C++ side (prompt 019, W1). Header-only on purpose: the synth apps do not link midibn_core.
// The words themselves are in ui_words.def; the Android apps read the same file through the checked-in UiWords.java
// (ui_words_java.h writes it; the test "ui-words-java" in tests/ui_tests.cpp fails when the two differ).
// Licence: GPLv3 core file; the author extends the BASS permission of the companion and the synth apps to it.
// Plain arrays only: nothing here needs SSE2 or anything newer than Windows XP.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace midibn {
namespace app {

enum class UiWord : int {
#define UIW_NAME(id, text) id,
#define UIW_TEXT(id, text) id,
#define UIW_CHOICES(id, list, def)
#define UIW_UNIT(id, text)
#define UIW_FLAG(id, flag)
#include "ui_words.def"
#undef UIW_NAME
#undef UIW_TEXT
#undef UIW_CHOICES
#undef UIW_UNIT
#undef UIW_FLAG
    Count_
};

/** Bits of ui_flags(). */
enum UiWordFlag : unsigned {
    kUiRESTARTS = 1,   // changing it restarts the sound ("restarts sound")
    kUiWAIT_ONLY = 2,   // applies only while "When full" is Wait
    kUiDROP_ONLY = 4    // applies only while "When full" is one of the Drop choices
};

struct UiChoicesEntry { UiWord id; const char* list; int def; };
struct UiUnitEntry { UiWord id; const char* text; };
struct UiFlagEntry { UiWord id; unsigned flag; };

namespace ui_words_detail {
inline const char* const* texts() {
    static const char* const t[] = {
#define UIW_NAME(id, text) text,
#define UIW_TEXT(id, text) text,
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
    return t;
}
inline const UiChoicesEntry* choices(size_t* n) {
    static const UiChoicesEntry t[] = {
#define UIW_NAME(id, text)
#define UIW_TEXT(id, text)
#define UIW_CHOICES(id, list, def) { UiWord::id, list, def },
#define UIW_UNIT(id, text)
#define UIW_FLAG(id, flag)
#include "ui_words.def"
#undef UIW_NAME
#undef UIW_TEXT
#undef UIW_CHOICES
#undef UIW_UNIT
#undef UIW_FLAG
    };
    *n = sizeof(t) / sizeof(t[0]);
    return t;
}
inline const UiUnitEntry* units(size_t* n) {
    static const UiUnitEntry t[] = {
#define UIW_NAME(id, text)
#define UIW_TEXT(id, text)
#define UIW_CHOICES(id, list, def)
#define UIW_UNIT(id, text) { UiWord::id, text },
#define UIW_FLAG(id, flag)
#include "ui_words.def"
#undef UIW_NAME
#undef UIW_TEXT
#undef UIW_CHOICES
#undef UIW_UNIT
#undef UIW_FLAG
    };
    *n = sizeof(t) / sizeof(t[0]);
    return t;
}
inline const UiFlagEntry* flags(size_t* n) {
    static const UiFlagEntry t[] = {
#define UIW_NAME(id, text)
#define UIW_TEXT(id, text)
#define UIW_CHOICES(id, list, def)
#define UIW_UNIT(id, text)
#define UIW_FLAG(id, flag) { UiWord::id, kUi##flag },
#include "ui_words.def"
#undef UIW_NAME
#undef UIW_TEXT
#undef UIW_CHOICES
#undef UIW_UNIT
#undef UIW_FLAG
    };
    *n = sizeof(t) / sizeof(t[0]);
    return t;
}
} // namespace ui_words_detail

/** The name or fixed text of an id (UTF-8). */
inline const char* ui_word(UiWord id) { return ui_words_detail::texts()[static_cast<int>(id)]; }

/** The choice texts of an id in their shown order (empty when it has none). */
inline std::vector<std::string> ui_choices(UiWord id) {
    std::vector<std::string> out;
    size_t n = 0;
    const UiChoicesEntry* t = ui_words_detail::choices(&n);
    for (size_t i = 0; i < n; ++i) {
        if (t[i].id != id) continue;
        std::string cur;
        for (const char* p = t[i].list;; ++p) {
            if (*p == '|' || *p == '\0') { out.push_back(cur); cur.clear(); if (*p == '\0') break; }
            else cur += *p;
        }
    }
    return out;
}

/** Index of the default choice of an id; -1 when none is marked or the id has no choices. */
inline int ui_default_index(UiWord id) {
    size_t n = 0;
    const UiChoicesEntry* t = ui_words_detail::choices(&n);
    for (size_t i = 0; i < n; ++i) if (t[i].id == id) return t[i].def;
    return -1;
}

/** The unit text of an id ("" when none). */
inline const char* ui_unit(UiWord id) {
    size_t n = 0;
    const UiUnitEntry* t = ui_words_detail::units(&n);
    for (size_t i = 0; i < n; ++i) if (t[i].id == id) return t[i].text;
    return "";
}

/** The UiWordFlag bits of an id (0 when none). */
inline unsigned ui_flags(UiWord id) {
    size_t n = 0;
    const UiFlagEntry* t = ui_words_detail::flags(&n);
    unsigned f = 0;
    for (size_t i = 0; i < n; ++i) if (t[i].id == id) f |= t[i].flag;
    return f;
}

/** Choice text number index with the default mark appended when it is the default (what the lists show). */
inline std::string ui_choice_shown(UiWord id, size_t index) {
    std::vector<std::string> c = ui_choices(id);
    if (index >= c.size()) return std::string();
    if (static_cast<int>(index) == ui_default_index(id)) return c[index] + ui_word(UiWord::DefaultMark);
    return c[index];
}

/** (project decision "Default marking", 11-20): "(default)" shows only in the open list, not in the closed box. The text a closed
 *  drop-down box shows for a list line: the line without its default mark (the first " (default)", wherever it is); other lines unchanged. */
inline std::string ui_without_default_mark(const std::string& shown) {
    const std::string mark = ui_word(UiWord::DefaultMark);
    const size_t at = mark.empty() ? std::string::npos : shown.find(mark);
    if (at == std::string::npos) return shown;
    return shown.substr(0, at) + shown.substr(at + mark.size());
}

} // namespace app
} // namespace midibn
