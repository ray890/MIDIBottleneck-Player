// Host test of the plain sentences for AMidi error codes: the user saw only a number such as -10000
// (AMEDIA_ERROR_UNKNOWN). Now the sentence comes first and the number is a detail.
// Build and run (any C++11 compiler, no Android needed; the include folders are relative to this file):
//   g++ -std=c++11 -Wall -Wextra -I ../../platform/android/route -I ../../core/include amidi_error_text_test.cpp -o amidi_error_text_test && ./amidi_error_text_test
#include "amidi_error_text.h"
#include "midibn/app/error_text.h"

#include <cstdio>
#include <string>

using midibn::android::amidi_error_meaning;
using midibn::android::amidi_error_text;

static int g_checks = 0, g_failures = 0;

static void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); }
}

int main()
{
    // every known code has its own sentence, none shows a number or a constant name
    const long codes[] = { -10000, -10001, -10002, -10003, -10004, -10005, -10006, -10007, -10008, -2, -5, -9, -11, -12, -13, -16, -19, -22, -32 };
    for (long code : codes) {
        const std::string m = amidi_error_meaning(code);
        check(!m.empty() && m[m.size() - 1] == '.', "a sentence that ends with a full stop");
        check(m.find("AMEDIA") == std::string::npos && m.find("errno") == std::string::npos && m.find("0x") == std::string::npos &&
              m.find(std::to_string(code)) == std::string::npos, "no code or constant name inside the sentence");
    }
    check(amidi_error_meaning(-10000).find("gave no reason") != std::string::npos, "-10000 (AMEDIA_ERROR_UNKNOWN) is explained as an unexplained failure");
    check(amidi_error_meaning(-32).find("unplugged") != std::string::npos, "a closed pipe says the device may have been unplugged");
    check(amidi_error_meaning(-12345).find("no plain reason") != std::string::npos, "an unknown code still gets an honest sentence");

    // the text: sentence first, the number last
    const std::string t = amidi_error_text("The MIDI device could not be opened.", -10000);
    check(t.compare(0, 36, "The MIDI device could not be opened.") == 0, "the context sentence comes first");
    check(t.size() > 21 && t.find("(native error -10000)") == t.size() - 21, "the number is last, as (native error N)");

    // the message box: plain sentences above, the number under Details
    const midibn::app::ErrorText e = midibn::app::explain_error(t, "The MIDI output could not be used.");
    check(e.plain.find("The MIDI device could not be opened.") == 0, "plain part starts with the context sentence");
    check(e.plain.find("-10000") == std::string::npos && e.plain.find("native error") == std::string::npos, "no number in the plain part");
    check(e.details == "native error -10000", "the number is the detail");
    const std::string joined = midibn::app::join_error_text(e);
    check(joined.find("\n\nDetails:\nnative error -10000") != std::string::npos, "joined: Details heading, then the number");

    // a text that only mentions a native error elsewhere is still treated as technical (the fallback sentence first)
    const midibn::app::ErrorText f = midibn::app::explain_error("Failed with native error 7 in the middle", "Fallback sentence.");
    check(f.plain == "Fallback sentence." && f.details.find("native error 7") != std::string::npos, "native error anywhere counts as technical");
    // an ordinary sentence is unchanged
    check(midibn::app::explain_error("The file is empty.", "x").plain == "The file is empty." && midibn::app::explain_error("The file is empty.", "x").details.empty(), "plain text unchanged");

    std::printf("amidi_error_text_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
