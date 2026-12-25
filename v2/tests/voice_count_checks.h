// Sonivox's count of the voices in use was an 8-bit number, so with exactly 256 (or 512, 768 ...) voices sounding it read 0
// and the next note skipped the "at most two voices of one key" rule (the oldest voice of the key is cut). The count is 16 bits wide now.
// Included by the two desktop synth test programs after CHECK / CHECK_MSG are defined; templated on the output (SonivoxWinOutput,
// SonivoxLinuxOutput). Offline: nothing is played, no window.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace voice_count_checks {

template <class Out>
uint32_t third_voice_of_a_key(int total, int voices_per_key, uint32_t* before)
{
    Out out;
    out.settings().set_voice_limit(2000);
    out.settings().set_same_key_limit(voices_per_key);
    auto& s = out.synth();
    std::string err;
    s.set_timed_events(false);   // render faster than real time: a message takes effect at the start of the next buffer
    if (!s.init(err)) { std::printf("voice count: init failed: %s\n", err.c_str()); return 0; }
    std::vector<int16_t> pcm(2 * 2048);
    s.render(pcm.data(), 2048);   // the synth applies the voice limit
    for (int ch = 0; ch < 16; ++ch) {   // a sustaining sound (strings) on every channel, so no note ends by itself
        const uint8_t pc[2] = { static_cast<uint8_t>(0xC0 | ch), 48 };
        s.push(pc, 2);
    }
    s.render(pcm.data(), 128);
    auto note_on = [&](int ch, int note, int vel) {
        const uint8_t on[3] = { static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(note), static_cast<uint8_t>(vel) };
        while (!s.push(on, 3)) s.render(pcm.data(), 128);
    };
    for (int i = 0; i < total - 2; ++i) {   // distinct keys: notes 24..103 on channels 0 to 8, 10, 11 (9 is the drum channel)
        int ch = i / 80;
        if (ch >= 9) ++ch;
        note_on(ch, 24 + i % 80, 90);
    }
    note_on(15, 60, 90);
    note_on(15, 60, 91);
    for (int k = 0; k < 40; ++k) s.render(pcm.data(), 128);
    *before = s.stats().voices;
    note_on(15, 60, 92);   // the third voice of that key: the oldest of the two must be cut
    for (int k = 0; k < 40; ++k) s.render(pcm.data(), 128);
    const uint32_t after = s.stats().voices;
    out.close();
    return after;
}

template <class Out>
void run()
{
    const int totals[] = { 255, 256, 257, 512, 768 };
    for (int total : totals) {
        uint32_t before = 0;
        const uint32_t after = third_voice_of_a_key<Out>(total, 2, &before);
        std::printf("  %3d voices sounding, then a third voice of one key: %u before, %u after\n", total, before, after);
        CHECK_MSG(before == static_cast<uint32_t>(total), "%d voices expected before, got %u", total, before);
        CHECK_MSG(after == static_cast<uint32_t>(total), "%d voices expected after, got %u", total, after);
    }
    // The same with no limit per key: one voice more, so the third note does sound and the count above shows a voice that was cut.
    uint32_t before = 0;
    const uint32_t after = third_voice_of_a_key<Out>(256, 0, &before);
    CHECK_MSG(before == 256 && after == 257, "no limit per key: 256 voices before and 257 after expected, got %u and %u", before, after);
}

} // namespace voice_count_checks
