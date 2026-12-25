// 2026-11-18): the settings that are "extreme": a value that works but has a known real cost. The value's own
// text is drawn in orange (#9C4400 on a light background, #FFA040 on a dark one); no word is added under the box; the
// meaning is in the box's help text and in the list of common values ("(extreme)").
//
// Four rules only, the same numbers on every platform (the Android copy is android/words/.../ExtremeValues.java; a host test checks
// that the two agree). A default is never extreme. Greyed boxes stay grey, and red (a figure to check) wins over orange.
#pragma once
#include <cstdint>

namespace midibn {
namespace app {

enum class ExtremeBox {
    PhoneVoiceLimit,        // Android player, Sonivox tab: voices
    PcVoiceLimit,           // Windows and Linux, Sonivox page: voices
    EventBufferSize,        // every platform: the incoming message buffer, in messages
    CompanionSoundBufferMs, // BASSMIDI Companion (Android): the sound buffer, in milliseconds
    CompanionVoiceLimit,    // BASSMIDI Companion (Android): voices
    PcFmVoiceLimit          // Windows: the FM engine's voice box
};

// decided 2026-11-19): the built-in synth allows 65,535 voices everywhere and values above 16,384 are
// extreme on every platform (was above 4,096 on the phone and above 8,192 on the PC). The two names stay so each platform's code
// keeps saying which box it means.
constexpr int64_t kExtremePhoneVoicesAbove = 16384;    // the phone may fall behind: crackles, late notes
constexpr int64_t kExtremePcVoicesAbove = 16384;       // the same mark as the phone since an earlier change
// the BASSMIDI Companion's voice limit (Android) is extreme above this: measured on the Sony, where the companion
// starts falling behind with a dense song (sound gaps, blocks slower than real time).
constexpr int64_t kExtremeCompanionVoicesAbove = 3000;
// (project decision "orange warning threshold set from measurements on the user's PC and phone, as for Sonivox and BASSMIDI"):
// the FM engine on the PC, quiet PC 8:18 AM 12-01 (vstep.csv): render time per sound block 80 % at 2,048 voices, 155 % at 4,096 (sound
// gaps start there); the 100 % edge is about 2,600. Marked a little below the edge, as 10,000 against about 11,500 for Sonivox.
constexpr int64_t kExtremePcFmVoicesAbove = 2048;
constexpr int64_t kExtremeEventBufferAtMost = 2;       // sizes 1 and 2 hold a single waiting message
constexpr int64_t kExtremeCompanionBufferBelowMs = 20; // most phones crackle

// The colour of an extreme value's text, 0xRRGGBB. Contrast: light 5.3 to 1 on the light box fill; dark 7.0 to 1 on the dark box fill.
constexpr uint32_t kExtremeRgbLight = 0x9C4400;
constexpr uint32_t kExtremeRgbDark = 0xFFA040;

inline bool is_extreme(ExtremeBox box, int64_t value)
{
    switch (box) {
    case ExtremeBox::PhoneVoiceLimit: return value > kExtremePhoneVoicesAbove;
    case ExtremeBox::PcVoiceLimit: return value > kExtremePcVoicesAbove;
    case ExtremeBox::EventBufferSize: return value <= kExtremeEventBufferAtMost;
    case ExtremeBox::CompanionSoundBufferMs: return value < kExtremeCompanionBufferBelowMs;
    case ExtremeBox::CompanionVoiceLimit: return value > kExtremeCompanionVoicesAbove;
    case ExtremeBox::PcFmVoiceLimit: return value > kExtremePcFmVoicesAbove;
    }
    return false;
}

} // namespace app
} // namespace midibn
