// BASS's error numbers against our sentences (bass.h: BASS_ERROR_MEM 1, BASS_ERROR_TIMEOUT 40). Until then 40 read "out of
// memory" and a real lack of memory only "BASS error 1". No BASS file is needed. Built by hand with bass_api.cpp; with
// -DWITH_SYNTH_APP and win-synth/src/bass_loader.cpp the Synth app's own copy of the table is checked too.
#include "../bass_api.h"
#ifdef WITH_SYNTH_APP
#include "../../win-synth/src/bass_loader.h"
#endif
#include <cstdio>
#include <string>

static int failed = 0, checks = 0;
static void check(const char* who, int code, const std::string& got, const char* want, const char* not_want)
{
    ++checks;
    const bool ok = got.find(want) != std::string::npos && (!not_want || got.find(not_want) == std::string::npos);
    if (!ok) ++failed;
    std::printf("%s %s, error %d: %s\n", ok ? "PASS" : "FAIL", who, code, got.c_str());
}
static void table(const char* who, std::string (*text)(int))
{
    check(who, 1, text(1), "memory", "BASS error");
    check(who, 40, text(40), "in time", "memory");
    check(who, 2, text(2), "could not be opened", nullptr);
    check(who, 46, text(46), "BASS error 46", nullptr);   // a number without a sentence still names itself
}
int main()
{
    table("private player", midibn::synths::bass_error_text);
#ifdef WITH_SYNTH_APP
    table("Synth app", mbsynth::bass_error_text);
#else
    std::printf("NOT CHECKED: the Synth app's own table (built without WITH_SYNTH_APP)\n");   //
#endif
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
