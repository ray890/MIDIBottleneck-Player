// Chooses the audio sink for the "Sound output" setting (Android only).
#ifdef __ANDROID__

#include "audio_sink.h"

namespace midibn {
namespace android {

// What "Automatic" means. Measured on the Sony XQ-DQ72 (Android 15, two full runs, --stress-live at voice limits 64 to 4096): with the Normal
// buffer OpenSL ES delivered as much audio on time as AAudio or more in 9 of 10 load cases, and clearly more with many sounding voices
// (limit 4096 at 100,000 events/s: 77 % against 44 % of the audio); AAudio was better only in one case. So Automatic = OpenSL ES, on every
// version of Android; AAudio is the user's choice (it is the one that gives equalizer apps an audio session id). See DD-181.
bool automatic_prefers_aaudio() { return false; }

std::unique_ptr<AudioSink> make_audio_sink(int choice, int* resolved)
{
    int which = choice;
    if (which != kSoundAAudio && which != kSoundOpenSles) which = (automatic_prefers_aaudio() && aaudio_usable()) ? kSoundAAudio : kSoundOpenSles;
    if (which == kSoundAAudio && !aaudio_usable()) which = kSoundOpenSles;   // an explicit AAudio choice on a phone without it: the caller tells the user
    if (resolved) *resolved = which;
    return which == kSoundAAudio ? make_aaudio_audio_sink() : make_opensles_audio_sink();
}

} // namespace android
} // namespace midibn

#endif // __ANDROID__
