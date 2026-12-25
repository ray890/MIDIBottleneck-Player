// Android's "Adjust channels" (../core/src/main/cpp/channels_adjust.h, what player_jni.cpp hands to the page) on the real engine:
// a note goes on ending where it began when the setting changes, also over Pause and Resume and over a jump; numbers outside the
// limits; channels that differ. The output, the songs and the comparison are those of the shared channel tests.
#define main channels_app_tests_main
#include "../../tests/channels_app_tests.cpp"
#undef main
#include "../core/src/main/cpp/channels_adjust.h"

namespace {
using namespace midibn;
using android::adjust_set;
using android::adjust_state;
using android::adjust_type;

// The page over a running engine, as player_jni.cpp builds it.
struct Page {
    RuleRig rig;
    app::PlaybackEngineChannels access{ rig.engine };
    std::unique_ptr<app::ChannelSession> session;
    std::shared_ptr<engine::PlaybackSong> song;
    explicit Page(std::shared_ptr<engine::PlaybackSong> s) : song(std::move(s))
    {
        app::ChannelSession::Host host;
        host.engine = &access;
        host.wake = [] {};
        session.reset(new app::ChannelSession(host));
        app::ChannelSongInfo info;
        info.has_song = true;
        info.file_name = "generated.mid";
        info.song_revision = 1;
        info.source = song.get();
        session->start(info);
    }
    void transpose(int n) { eq("page", "transpose " + std::to_string(n), "", adjust_set(*session, 1, app::AdjustVelocity, app::AdjustTranspose, n)); }
    void until(uint32_t sent) { for (int i = 0; i < 3000 && rig.count(sent) == 0; ++i) nap(1); check("page", rig.count(sent) != 0, "the note is heard"); }
    std::string number(uint16_t channels, int value, int which)
    {
        const android::AdjustState s = adjust_state(session->model(), channels, value);
        return !s.ready ? "off" : s.numbers[static_cast<size_t>(which * android::ADJ_FIELDS + android::ADJ_MIXED)] ? "differ" : s.texts[static_cast<size_t>(which)];
    }
};

void test_playing()
{
    for (int how = 0; how < 3; ++how) {   // 0: the setting changes while a note sounds; 1: with Pause and Resume; 2: with a jump
        const std::string name = how == 0 ? "a change while a note sounds" : how == 1 ? "a change during Pause" : "a change after a jump";
        Page page(rule_song({ { 0, { 0x90, 60, 100 } }, { 900, { 0x80, 60, 1 } }, { 1000, { 0x90, 60, 100 } }, { 1100, { 0x80, 60, 2 } } }));
        page.transpose(2);
        page.rig.start(page.song);
        page.until(word(0x90, 62, 100));
        if (how == 1) { check(name, page.rig.engine.pause().ok(), "pause"); nap(80); }
        if (how == 2) { check(name, page.rig.engine.seek(950000).ok(), "jump"); nap(20); }
        page.transpose(5);
        if (how == 1) { page.rig.engine.resume(); }
        page.rig.finish();
        if (how < 2) eq(name, "no note hangs and none is released twice", "", held(notes_of(page.rig)));
        // The jump goes past the first note's own end: the output's reset silences it, which this output does not write down.
        else eq(name, "each release goes where its note was started", words({ word(0x90, 62, 100), word(0x90, 65, 100), word(0x80, 65, 2) }), words(notes_of(page.rig)));
        check(name, page.rig.count(word(0x90, 65, 100)) == 1 && page.rig.count(word(0x90, 62, 100)) == 1, "the next note has the new key: " + words(notes_of(page.rig)));
    }
}

void test_numbers()
{
    const char* s = "numbers";
    Page page(rule_song({ { 0, { 0x90, 60, 100 } }, { 10, { 0x80, 60, 1 } } }));
    app::ChannelSession& session = *page.session;
    const int volume = app::AdjustVolume;
    eq(s, "nothing chosen", "off", page.number(0, volume, app::AdjustScale));
    eq(s, "at first", "100%", page.number(1, volume, app::AdjustScale));
    eq(s, "typed over the most", "Type a whole number from 0% to 200%.", adjust_type(session, 1, volume, app::AdjustScale, "201"));
    eq(s, "typed under the least", "Type a whole number from -48 to +48.", adjust_type(session, 1, volume, app::AdjustTranspose, "-49"));
    eq(s, "no number", "Type a whole number from 0% to 200%.", adjust_type(session, 1, volume, app::AdjustScale, "loud"));
    eq(s, "left empty", "", adjust_type(session, 1, volume, app::AdjustScale, " "));
    eq(s, "nothing was changed", "100% 0", page.number(1, volume, app::AdjustScale) + " " + page.number(1, volume, app::AdjustTranspose));
    eq(s, "typed", "", adjust_type(session, 1, volume, app::AdjustScale, "80 %"));
    eq(s, "typed with the real minus sign", "", adjust_type(session, 1, volume, app::AdjustTranspose, "\xE2\x88\x92" "12"));
    eq(s, "both are kept", "80% -12", page.number(1, volume, app::AdjustScale) + " " + page.number(1, volume, app::AdjustTranspose));
    eq(s, "the slider past the most", "", adjust_set(session, 1, volume, app::AdjustScale, 900));
    eq(s, "stays at the most", "200%", page.number(1, volume, app::AdjustScale));
    eq(s, "channels that differ", "differ", page.number(3, volume, app::AdjustScale));
    eq(s, "one number for both", "", adjust_set(session, 3, volume, app::AdjustScale, 60));
    eq(s, "both have it", "60%", page.number(3, volume, app::AdjustScale));
    eq(s, "Maximum", "", adjust_set(session, 1, volume, app::AdjustMaximum, 90));
    eq(s, "Minimum does not pass Maximum", "Type a whole number from 0 to 90.", adjust_type(session, 1, volume, app::AdjustMinimum, "91"));
    eq(s, "nor with the slider", "", adjust_set(session, 1, volume, app::AdjustMinimum, 127));
    eq(s, "it stops there", "90", page.number(1, volume, app::AdjustMinimum));
    const std::vector<std::string> list = android::adjust_common(session.model(), 1, volume, app::AdjustScale);
    bool def = false;
    for (size_t i = 0; i + 1 < list.size(); i += 2) def = def || (list[i] == "100" && list[i + 1] == "100% (default)");
    check(s, def && list.size() % 2 == 0, "the list has the entry that undoes the number");
    eq(s, "back to the song", "", adjust_set(session, 3, volume, app::AdjustScale, 100));
    check(s, page.rig.engine.channel_snapshot() != nullptr, "the engine answers");
    eq(s, "names", "Velocity Aftertouch Transpose Maximum", android::adjust_names()[0] + " " + android::adjust_names()[5] + " " + android::adjust_names()[6] + " " + android::adjust_names()[10]);
}
} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test_numbers();
    test_playing();
    std::printf("%d checks, %d failures\nADJUST CHANNELS (ANDROID) TEST: %s\n", g_checks, g_failures, g_failures ? "FAIL" : "PASS");
    return g_failures ? 1 : 0;
}
