// lets the Windows group test (v2/synths/win-integrated/tests/fm_group_test.cpp) be built unchanged against
// the Linux output, so the one test proves the group path on both (target midibn-fm-group-tests in ../../fm.cmake; this folder is on
// that target's include path only). The test names the Windows class; here that name is the Linux one.
#pragma once
#include "fm_linux_output.h"

namespace midibn {
namespace synths {
typedef FmLinuxOutput FmWinOutput;
} // namespace synths
} // namespace midibn
