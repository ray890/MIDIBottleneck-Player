// the real BASSMIDI behind the Synth app's ring reader, offline and silent (no sound device, no window):
//   bass_release_test.exe <folder with bass.dll and bassmidi.dll>        exit 0 = pass, 1 = fail, 2 = not run
// 1. a program ends with a key struck twice and let go once, with "A note-off ends only the oldest of the same notes" on: nothing sounds on
// 2. a program ends with a note held by the sostenuto pedal: nothing sounds on
// 3. a setting that makes a new stream while the list names many files that cannot be loaded: notes sound all the time
// 4. a GS reset sent in two buffers reaches BASSMIDI as one message (its "system" becomes GS)
// Build: in_v2.cmake beside this file.
#include "bass_synth.h"
#include "ring_host.h"
#include "mbsynth_client.h"
#include "test_soundfont.h"

#include <cmath>
#include <cstdio>

using namespace mbsynth;

namespace {
int g_failures = 0;
void check(bool ok, const char* what) { std::printf("%s: %s\n", ok ? "pass" : "FAIL", what); if (!ok) ++g_failures; }

struct Out : Delivery {   // as the app's BassDelivery
    BassSynth& s; bool k = false;
    explicit Out(BassSynth& x) : s(x) {}
    static uint64_t us(uint64_t q) { const uint64_t f = qpc_freq(); return q / f * 1000000 + q % f * 1000000 / f; }
    bool can_take(size_t n) override { return s.can_take(n); }
    bool can_take_exact(size_t n) override { return s.can_take_exact(n); }
    bool deliver(const uint8_t* b, size_t n, uint64_t ts) override { return s.push(b, n, us(ts), k); }
    bool deliver_release(const uint8_t* b, size_t n, uint64_t ts) override { return s.push_release(b, n, us(ts)); }
    bool kept() override { return k; }
};

// Renders `blocks` blocks of 10 ms and returns the loudest sample of the last one.
float render(BassSynth& s, int blocks)
{
    Sleep(60);   // the event thread hands the messages on
    std::vector<float> b(960);
    int64_t t = BassSynth::clock_us() + 100000;   // everything sent so far is due
    float p = 0;
    for (int i = 0; i < blocks; ++i, t += 10000) {
        s.render_block(b.data(), 480, t);
        p = 0;
        for (const float x : b) p = std::fmax(p, std::fabs(x));
    }
    return p;
}

std::wstring prefix(int n) { return L"Local\\MBSynthBassRel-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(n); }

bool begin(BassSynth& s, const std::wstring& folder, const std::vector<std::wstring>& fonts, bool oldestOnly)
{
    std::string error, detail;
    dsynth::AdvancedValues a = s.advanced();
    a.set("noteoff1", oldestOnly ? 1 : 0);
    s.set_advanced(a);
    s.set_fonts(fonts);
    if (!s.start(folder, error, detail, false)) { std::printf("NOT RUN: %s (%s)\n", error.c_str(), detail.c_str()); return false; }
    return s.wait_settings_applied(60000) && s.stats().fontsLoaded == 1;
}

int leftover(const std::wstring& folder, const std::wstring& font, bool sostenuto, int n)
{
    BassSynth s;
    if (!begin(s, folder, { font }, !sostenuto)) return 2;
    Out out(s);
    RingHost host(prefix(n).c_str());
    std::string error;
    if (!host.create(L"C:\\test", error)) { std::printf("NOT RUN: %s\n", error.c_str()); return 2; }
    host.set_delivery(&out);
    Connection c(prefix(n).c_str());
    if (!c.connect()) { std::printf("NOT RUN: not connected\n"); return 2; }
    c.producer.send_short(0x643C90, qpc_now(), false);
    c.producer.send_short(sostenuto ? 0x7F42B0u : 0x643C90u, qpc_now(), false);
    c.producer.send_short(0x003C80, qpc_now(), false);
    host.pump_once(qpc_now());
    const float held = render(s, 100);
    check(held > 0.001f, sostenuto ? "the pedal holds the note while the program runs" : "the second of the two notes sounds while the program runs");
    host.end_client_for_test(0);
    const float after = render(s, 300);
    std::printf("  level %.4f while it runs, %.4f three seconds after its end\n", held, after);
    check(after < 0.0005f, sostenuto ? "program ended with the sostenuto pedal down: silent" : "program ended with a key struck twice, let go once: silent");
    c.disconnect(); host.destroy(); s.stop();
    return 0;
}

int rebuild_keeps_sound(const std::wstring& folder, const std::wstring& font)
{
    BassSynth s;
    std::vector<std::wstring> fonts(1, font);
    for (int i = 0; i < 20000; ++i) fonts.push_back(L"C:\\no-such-folder\\missing " + std::to_wstring(i) + L".sf2");
    if (!begin(s, folder, fonts, false)) return 2;
    s.set_effects(!s.effects());
    int silent = 0, rounds = 0;
    while (!s.wait_settings_applied(0) && rounds < 200) {
        const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 };
        s.push(on, 3, static_cast<uint64_t>(BassSynth::clock_us()));
        const bool quiet = render(s, 10) < 0.001f;
        s.push(off, 3, static_cast<uint64_t>(BassSynth::clock_us()));
        if (s.wait_settings_applied(0)) break;
        ++rounds; silent += quiet;
    }
    s.stop();
    std::printf("  %d notes while the list was gone through, %d of them silent\n", rounds, silent);
    if (rounds < 3) { std::printf("NOT RUN: the list was gone through too fast\n"); return 2; }
    check(silent == 0, "a new stream sounds while the soundfont list is gone through");
    return 0;
}

int joined_reset(const std::wstring& folder, const std::wstring& font)
{
    BassSynth s;
    if (!begin(s, folder, { font }, false)) return 2;
    std::vector<std::vector<uint8_t>> got;
    s.set_handover_tap_for_tests([&](const uint8_t* b, size_t n) { got.push_back(std::vector<uint8_t>(b, b + n)); });
    Out out(s);
    RingHost host(prefix(9).c_str());
    std::string error;
    if (!host.create(L"C:\\test", error)) { std::printf("NOT RUN: %s\n", error.c_str()); return 2; }
    host.set_delivery(&out);
    Connection c(prefix(9).c_str());
    if (!c.connect()) { std::printf("NOT RUN: not connected\n"); return 2; }
    const std::vector<uint8_t> gs = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    c.producer.send_sysex(gs.data(), 6, qpc_now(), false);
    host.pump_once(qpc_now());
    c.producer.send_sysex(gs.data() + 6, 5, qpc_now(), false);
    host.pump_once(qpc_now());
    render(s, 5);
    check(got.size() == 1 && got[0] == gs, "a GS reset in two buffers is handed to BASSMIDI as one whole message");
    c.disconnect(); host.destroy(); s.stop();
    return 0;
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) { std::printf("NOT RUN: name the folder with bass.dll and bassmidi.dll\n"); return 2; }
    char tmp[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tmp);
    const std::string sf = std::string(tmp) + "mbsynth-release-test-" + std::to_string(GetCurrentProcessId()) + ".sf2";
    std::string error;
    if (!bsynth::write_test_soundfont(sf, error)) { std::printf("NOT RUN: %s\n", error.c_str()); return 2; }
    const std::wstring font(sf.begin(), sf.end()), folder = argv[1];
    int rc = leftover(folder, font, false, 1);
    if (!rc) rc = leftover(folder, font, true, 2);
    if (!rc) rc = rebuild_keeps_sound(folder, font);
    if (!rc) rc = joined_reset(folder, font);
    DeleteFileA(sf.c_str());
    if (rc) { std::printf("NOT RUN\n"); return rc; }
    std::printf("%s\n", g_failures ? "FAILED" : "ALL PASS");
    return g_failures ? 1 : 0;
}
