// see chosen_sink.h.
#include "chosen_sink.h"

#include <windows.h>

namespace midibn {
namespace synths {

bool wasapi_usable_here()
{
    if (GetEnvironmentVariableW(L"MIDIBN_TEST_XP_PATHS", nullptr, 0) != 0) return false;
    unsigned major = 0, minor = 0;
    windows_version(major, minor);
    return major > 6 || (major == 6 && minor >= 1);
}

} // namespace synths
} // namespace midibn
