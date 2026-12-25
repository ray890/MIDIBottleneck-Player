// midibn-fm-port-wav-test: FmCore::offline_render of fm_port_cases.h (a generated 4.3 s song; 44,100 and 48,000 Hz
// x every sound set), SHA-256 of all PCM per case, printed as "<case> <sha256> <bytes>". The same cases and the same render as
// synths/win-integrated/tests/fm_port_wav_probe.cpp (Windows' output itself), so every platform and ABI must print Windows' lines
// ("WAV-identical", fmport-plan-1205.md). The shell here is headless: no sound output, a steady clock, nothing platform-specific.
#include "fm_core.h"
#include "fm_port_cases.h"
#include "midibn/sha256.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace midibn::synths;

class FmHeadless : public FmCore {
protected:
    double now_frames() const override
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() * kClockHz;
    }
    bool load_ticks(int64_t& t) const override { t = static_cast<int64_t>(std::chrono::steady_clock::now().time_since_epoch().count()); return true; }
    int64_t load_ticks_per_s() const override
    {
        return static_cast<int64_t>(std::chrono::steady_clock::period::den / std::chrono::steady_clock::period::num);
    }
    uint32_t thread_tag() const override
    {
        const uint32_t h = static_cast<uint32_t>(std::hash<std::thread::id>()(std::this_thread::get_id()));
        return h != 0 ? h : 1u;
    }
    void sleep_ms(unsigned ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    bool start_sink(std::string& error, std::string&) override { error = "no sound output (offline test)"; return false; }
    void stop_sink() override {}
    double sink_queued_frames() override { return 0; }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t n) override { dropped_ += n; }
    uint64_t dropped_count() const override { return dropped_; }
    void reset_output_counters() override { dropped_ = 0; }
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override {}
private:
    uint64_t dropped_ = 0;
};
}

// on the PC and on Linux nobody compared the lines, so a changed sound passed; now they are compared with the file the
// phones' run uses (v2/android/fm-port-wav-expected.txt): the first argument, or the path the build gives (MIDIBN_FM_PORT_EXPECTED).
// Second argument "nolimiter": the limiter box off; the file to compare with is then one made that way.
// Without either (a phone, Windows XP) the lines are only printed and whoever runs the test compares them.
int main(int argc, char** argv)
{
#ifdef MIDIBN_FM_PORT_EXPECTED
    const char* expected = argc > 1 ? argv[1] : MIDIBN_FM_PORT_EXPECTED;
#else
    const char* expected = argc > 1 ? argv[1] : nullptr;
#endif
    const bool limiter = !(argc > 2 && std::string(argv[2]) == "nolimiter");
    if (argc > 2 && limiter) { std::printf("ERROR: unknown argument %s\n", argv[2]); return 2; }
    std::map<std::string, std::string> want;   // case -> "HASH bytes"
    if (expected) {
        std::FILE* f = std::fopen(expected, "r");
        char name[80], hash[80], bytes[24];
        while (f && std::fscanf(f, "%79s %79s %23s", name, hash, bytes) == 3) want[name] = std::string(hash) + " " + bytes;
        if (f) std::fclose(f);
        if (want.empty()) { std::printf("ERROR: no expected lines in %s\n", expected); return 2; }
    }
    using namespace midibn::synths;
    const std::vector<fmport::Case> cases = fmport::cases();
    int bad = 0;
    std::map<std::string, std::string> heard;   // rate and sum -> the listed case that has it
    if (cases.empty()) { std::printf("FAIL no cases: the settings table has no sound sets\n"); return 1; }
    for (size_t i = 0; i < cases.size(); ++i) {
        const fmport::Case& c = cases[i];
        FmHeadless fm;
        for (size_t s = 0; s < c.settings.size(); ++s) fm.put_setting(c.settings[s].first, c.settings[s].second);
        if (!limiter) fm.put_setting(0x0804, 0);
        const std::vector<fmport::Event> song = fmport::song();
        std::vector<FmTimedMessage> ev;
        for (size_t k = 0; k < song.size(); ++k) {
            FmTimedMessage m;
            m.frame = fmport::frame_of(song[k], c.rate);
            m.bytes.assign(song[k].bytes, song[k].bytes + song[k].len);
            ev.push_back(m);
        }
        const std::vector<int16_t> pcm = fm.offline_render(ev, fmport::total_frames(c.rate), fmport::kChunk);
        if (pcm.empty()) { std::printf("%s open failed 0\n", c.name.c_str()); ++bad; continue; }
        midibn::Sha256 h;
        h.update(pcm.data(), pcm.size() * sizeof(int16_t));
        const std::string digest = h.hex_digest();
        std::printf("%s %s %zu\n", c.name.c_str(), digest.c_str(), pcm.size() * 2u);
        if (std::all_of(pcm.begin(), pcm.end(), [](int16_t v) { return v == 0; })) { std::printf("FAIL %s: silence\n", c.name.c_str()); ++bad; }
        const auto w = want.find(c.name);
        if (w != want.end()) {
            // every listed bank has its own sound. The list once held the factory voices' sum for four other banks: the pick
            // was lost with General MIDI mode off, and the list had been brought up to date without anybody noticing.
            const auto twin = heard.emplace(std::to_string(c.rate) + digest, c.name);
            if (!twin.second) { std::printf("FAIL %s: sounds exactly like %s\n", c.name.c_str(), twin.first->second.c_str()); ++bad; }
            std::string got = digest;
            for (char& ch : got) if (ch >= 'a' && ch <= 'f') ch = static_cast<char>(ch - 32);
            if (got + " " + std::to_string(pcm.size() * 2u) != w->second) { std::printf("FAIL %s: the sound differs from the expected one (%s)\n", c.name.c_str(), w->second.c_str()); ++bad; }
            want.erase(w);
        }
    }
    for (const auto& w : want) { std::printf("FAIL %s: expected, but this build has no such case\n", w.first.c_str()); ++bad; }
    // with the automatic voice limit box on, an offline render takes no measured step (the PC's speed would change
    // the sound); printed only when it fails, so the lines above stay the ones every platform compares.
    if (!cases.empty()) {
        const fmport::Case& c = cases[0];
        FmHeadless fm;
        for (size_t s = 0; s < c.settings.size(); ++s) fm.put_setting(c.settings[s].first, c.settings[s].second);
        fm.put_setting(0x0401, 1);
        if (fm.setting(0x0401) != 1) { std::printf("FAIL automatic voice limit: the box could not be ticked\n"); ++bad; }
        const std::vector<fmport::Event> song = fmport::song();
        std::vector<FmTimedMessage> ev;
        for (size_t k = 0; k < song.size(); ++k) {
            FmTimedMessage m;
            m.frame = fmport::frame_of(song[k], c.rate);
            m.bytes.assign(song[k].bytes, song[k].bytes + song[k].len);
            ev.push_back(m);
        }
        const std::vector<int16_t> pcm = fm.offline_render(ev, fmport::total_frames(c.rate), fmport::kChunk);
        const FmCore::AutoVoiceReading r = fm.auto_voice_reading();
        if (pcm.empty() || r.steps != 0) {
            std::printf("FAIL automatic voice limit on: the offline render took %llu measured steps (rendered %zu bytes)\n",
                static_cast<unsigned long long>(r.steps), pcm.size() * 2u);
            ++bad;
        }
    }
    return bad == 0 ? 0 : 1;
}
