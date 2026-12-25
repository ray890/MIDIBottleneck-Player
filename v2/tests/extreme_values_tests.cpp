// the four "extreme value" rules (midibn/app/extreme_values.h): a value in the extreme range turns the colour
// on, a value just outside it turns it off, a default is never extreme, and the Android copy (argv[1] =
// android/words/src/main/java/org/midibottleneck/words/ExtremeValues.java; skipped when not given) has the same numbers and colours.
// Exit code 0 when every check passes.
#include "midibn/app/extreme_values.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace midibn::app;

namespace {

int g_checks = 0, g_failures = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

// "public static final int NAME = 4096;" -> 4096 (-1 when the name is not found).
long long java_int(const std::string& source, const std::string& name)
{
    const size_t at = source.find(" " + name + " = ");
    if (at == std::string::npos) return -1;
    return std::stoll(source.substr(at + name.size() + 4), nullptr, 0);
}

// "LIGHT = 0xFF9C4400, DARK = 0xFFFFA040;" style: the value after "NAME = ", read as hex.
long long java_hex(const std::string& source, const std::string& name)
{
    const size_t at = source.find(name + " = 0x");
    if (at == std::string::npos) return -1;
    return std::stoll(source.substr(at + name.size() + 3, 10), nullptr, 16);
}

} // namespace

int main(int argc, char** argv)
{
    // Phone voices: above 16,384 since an earlier change (so 16,384 itself is not extreme, 16,385 and the 32,768 and 65,535 list entries are).
    check(!is_extreme(ExtremeBox::PhoneVoiceLimit, 1), "phone: 1 voice is not extreme");
    check(!is_extreme(ExtremeBox::PhoneVoiceLimit, 64), "phone: the default 64 is not extreme");
    check(!is_extreme(ExtremeBox::PhoneVoiceLimit, 8192), "phone: 8192 is not extreme any more");
    check(!is_extreme(ExtremeBox::PhoneVoiceLimit, 16384), "phone: 16384 is the top of the normal range");
    check(is_extreme(ExtremeBox::PhoneVoiceLimit, 16385), "phone: 16385 is extreme");
    check(is_extreme(ExtremeBox::PhoneVoiceLimit, 32768), "phone: 32768 is extreme");
    check(is_extreme(ExtremeBox::PhoneVoiceLimit, 65535), "phone: 65535 is extreme");
    // PC voices: the same mark (above 16,384).
    check(!is_extreme(ExtremeBox::PcVoiceLimit, 8193), "PC: 8193 is not extreme any more");
    check(!is_extreme(ExtremeBox::PcVoiceLimit, 16384), "PC: 16384 is not extreme");
    check(is_extreme(ExtremeBox::PcVoiceLimit, 16385), "PC: 16385 is extreme");
    check(is_extreme(ExtremeBox::PcVoiceLimit, 65535), "PC: 65535 is extreme");
    check(kExtremePhoneVoicesAbove == kExtremePcVoicesAbove, "one voice mark on every platform");
    // Companion voices: above the measured mark; its default 256 is never extreme.
    check(!is_extreme(ExtremeBox::CompanionVoiceLimit, 256), "companion: the default 256 voices are not extreme");
    check(!is_extreme(ExtremeBox::CompanionVoiceLimit, kExtremeCompanionVoicesAbove), "companion: the mark itself is not extreme");
    check(is_extreme(ExtremeBox::CompanionVoiceLimit, kExtremeCompanionVoicesAbove + 1), "companion: one above the mark is extreme");
    // PC FM engine: above 2,048 (measured: 80 % of real time at 2,048, 155 % at 4,096).
    check(!is_extreme(ExtremeBox::PcFmVoiceLimit, 64), "FM: the default 64 is not extreme");
    check(!is_extreme(ExtremeBox::PcFmVoiceLimit, 2048), "FM: 2048 is not extreme");
    check(is_extreme(ExtremeBox::PcFmVoiceLimit, 2049), "FM: 2049 is extreme");
    check(is_extreme(ExtremeBox::PcFmVoiceLimit, 65535), "FM: 65535 is extreme");
    // Incoming message buffer: 1 and 2.
    check(is_extreme(ExtremeBox::EventBufferSize, 1), "buffer: size 1 is extreme");
    check(is_extreme(ExtremeBox::EventBufferSize, 2), "buffer: size 2 is extreme");
    check(!is_extreme(ExtremeBox::EventBufferSize, 3), "buffer: size 3 is not extreme");
    check(!is_extreme(ExtremeBox::EventBufferSize, 4096), "buffer: the default 4096 is not extreme");
    // Companion sound buffer: under 20 ms (its range is 10 to 200, the default 40).
    check(is_extreme(ExtremeBox::CompanionSoundBufferMs, 10), "companion: 10 ms is extreme");
    check(is_extreme(ExtremeBox::CompanionSoundBufferMs, 19), "companion: 19 ms is extreme");
    check(!is_extreme(ExtremeBox::CompanionSoundBufferMs, 20), "companion: 20 ms is not extreme");
    check(!is_extreme(ExtremeBox::CompanionSoundBufferMs, 40), "companion: the default 40 ms is not extreme");
    check(!is_extreme(ExtremeBox::CompanionSoundBufferMs, 200), "companion: 200 ms is not extreme");
    check(kExtremeRgbLight == 0x9C4400 && kExtremeRgbDark == 0xFFA040, "the two orange colours");

    if (argc > 1) {
        std::ifstream in(argv[1]);
        std::ostringstream all;
        all << in.rdbuf();
        const std::string java = all.str();
        check(!java.empty(), "the Android ExtremeValues.java was read");
        check(java_int(java, "PHONE_VOICES_ABOVE") == kExtremePhoneVoicesAbove, "Android phone voice threshold matches");
        check(java_int(java, "EVENT_BUFFER_AT_MOST") == kExtremeEventBufferAtMost, "Android event buffer threshold matches");
        check(java_int(java, "COMPANION_BUFFER_BELOW_MS") == kExtremeCompanionBufferBelowMs, "Android companion buffer threshold matches");
        check(java_int(java, "COMPANION_VOICES_ABOVE") == kExtremeCompanionVoicesAbove, "Android companion voice threshold matches");
        check(java_hex(java, "LIGHT") == static_cast<long long>(0xFF000000u | kExtremeRgbLight), "Android light orange matches");
        check(java_hex(java, "DARK") == static_cast<long long>(0xFF000000u | kExtremeRgbDark), "Android dark orange matches");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
