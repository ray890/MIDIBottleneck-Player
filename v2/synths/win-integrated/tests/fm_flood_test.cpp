// the engine's own flood self-test (FmCore::test_flood) on the Windows build, full and as the 386's shorter run (lighter 16).
// No sound device needed. Before this only the Linux, Android and 98 test programs ran it.
#include "fm_win_output.h"
#include <cstdio>
#include <string>
int main()
{
    int bad = 0;
    for (unsigned lighter : {1u, 16u}) {
        midibn::synths::FmWinOutput fm;
        const std::string r = fm.test_flood(lighter);
        std::printf("test_flood(%u): %s\n", lighter, r.empty() ? "PASS" : ("FAIL " + r).c_str());
        if (!r.empty()) ++bad;
    }
    return bad ? 1 : 0;
}
