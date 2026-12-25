// Wording of the failures that playback reports to the user when the system, not the song, is the cause.
// v1 showed the raw text of the .NET exception ("Exception of type 'System.OutOfMemoryException' was thrown.",
// "Arithmetic operation resulted in an overflow.", "Thread has not been started."); v2 says what failed and what
// the user can do (register entry DD-003, v2/docs/DIFFERENCES_FROM_V1.md).
#pragma once

#include <cstdint>
#include <string>

namespace midibn {
namespace messages {

// wording from PARTLOAD.md): a 32-bit player ran out of memory and loaded the song's first
// part. Times as m:ss (h:mm:ss from an hour), the loaded part rounded down; `x64_alternative` false (Windows 98, no
// 64-bit player exists) leaves out the advice.
inline std::string clock_text(int64_t microseconds)
{
    int64_t s = microseconds < 0 ? 0 : microseconds / 1000000;
    const int64_t h = s / 3600, m = (s / 60) % 60;
    s %= 60;
    std::string out = h > 0 ? std::to_string(h) + ":" + (m < 10 ? "0" : "") + std::to_string(m) : std::to_string(m);
    return out + ":" + (s < 10 ? "0" : "") + std::to_string(s);
}
inline const char* partial_load_title() { return "MIDI file partly loaded"; }
inline std::string partial_load(int64_t loaded_us, int64_t full_us, bool x64_alternative)
{
    std::string text = "Only the first " + clock_text(loaded_us) +
        (full_us > loaded_us ? " of " + clock_text(full_us) : std::string(" of the song")) +
        " was loaded, because this 32-bit player ran out of memory.";
    if (x64_alternative) text += " The 64-bit player can load the whole song.";
    return text;
}

// An allocation failed somewhere in playback or loading.
inline const char* out_of_memory()
{
    return "There is not enough memory to complete this operation. Close other programs and try again.";
}

// The system refused to create the playback thread. Windows keeps its exact wording; other systems do not name Windows.
inline const char* playback_thread_not_started()
{
#ifdef _WIN32
    return "Windows could not start the playback thread (not enough memory or system resources). "
           "Close other programs and try again.";
#else
    return "The system could not start the playback thread (not enough memory or system resources). "
           "Close other programs and try again.";
#endif
}

// The file ends before its MIDI header is complete.
inline const char* header_ends_early()
{
    return "The file ended before its MIDI header was complete. It is damaged or not a complete MIDI file.";
}

// An event time (a tick position or its conversion to microseconds) is beyond what can be represented.
inline const char* event_time_too_large()
{
    return "An event time in this file is too large for the player to represent, so the file cannot be played. "
           "The file may be damaged.";
}

// The time until the next event is so large that the timer cannot be armed for it.
inline const char* wait_too_long()
{
    return "The time until the next MIDI event is too long to schedule, so playback stopped. "
           "Check the song's tempo and the playback timing settings.";
}

} // namespace messages
} // namespace midibn
