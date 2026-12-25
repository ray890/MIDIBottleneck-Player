// the in-app values of the test switches (the "Test switches (experimental)" screen of the debug builds), read by
// the synth's render thread next to the adb properties debug.midibn.wait_limit, debug.midibn.render_wait* and
// debug.midibn.wait_floor (the Drop modes' debug.midibn.drop_mixlimit of an earlier change is retired).
//
// Precedence, per switch: a value the user has set in the app wins; until then the adb property applies; with neither, the
// switch keeps its default (or whatever a measurement program set). -1 means "not set in the app". The values live in the process;
// the player saves them and sends them again at every start (Java: TestSwitches).
#pragma once

#include <atomic>

namespace midibn {
namespace android {

struct TestSwitchOverride {
    // 0 off, 1 on. the third choice of an earlier change (2, counting the mixing time) is retired: it is the real setting
    // "Keep each audio block on time" now (SynthSettings::keep_block_on_time), which wins while it is on. A 2 counts as off.
    std::atomic<int> wait_limit{-1};
    std::atomic<int> render_wait{-1};    // 0 off, 1 on
    std::atomic<int> offs{-1};           // sub-toggle A: 1 = only note starts can make the song wait (default), 0 = any message
    std::atomic<int> stuck{-1};          // sub-toggle B: 2 = wait while it helps (default), 1 = keep waiting, 0 = let the song continue
    std::atomic<int> target{-1};         // percent of an audio block, 30 to 95 (default 70)
    // messages every audio block always lets through before the time budget that counts the mixing
    // time is first looked at: 1, 2, 4 or 8 (the default). adb property debug.midibn.wait_floor.
    std::atomic<int> wait_floor{-1};
};

inline TestSwitchOverride& test_switch_override()
{
    static TestSwitchOverride instance;
    return instance;
}

// The value a switch has now: the app's when set (>= 0), else the adb property's (prop_value; prop_set false when the property is
// unset or empty), else -1 (nothing says anything: the switch stays as it is).
inline int resolve_test_switch(int app_value, bool prop_set, int prop_value)
{
    if (app_value >= 0) return app_value;
    return prop_set ? prop_value : -1;
}

} // namespace android
} // namespace midibn
