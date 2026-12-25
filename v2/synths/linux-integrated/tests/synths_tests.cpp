// Offline tests of the built-in synth (Sonivox) of the public Linux player. No window and no real sound card needed.
//   midibn-synths-tests               all checks
//   midibn-synths-tests --memory      memory and speed with the voice limit at its maximum
//   midibn-synths-tests --song [s]    plays a generated song (chords, bass, drums; default 20 s, real time) through the synth and the
//                                     sound-output loop into a SIMULATED sound card and prints Dropped / Late / Underruns
//   midibn-synths-tests --song-check <n>   plays the 8 s song of the checks n times and judges it as they do
//   midibn-synths-tests --smoke       plays a short phrase through the real default ALSA device (audible; for a PC with a sound card)
//
// What is checked: every MIDI message of a simulated session is placed at the same distance from its arrival (constant delay,
// whatever the callback size) and none is lost or hidden: counts of received, played, late, dropped match what was sent.
#include "sonivox_linux_output.h"
#include "ini_file_checks.h"
#include "two_players_checks.h"
#include <functional>
#include <stdlib.h>

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <thread>

using namespace midibn;
using namespace midibn::synths;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)
#define CHECK_MSG(cond, ...) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL line %d: %s -- ", __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static int64_t g_now = 0;   // the simulated clock, microseconds

static int g_not_run = 0;          // checks the busy PC made impossible: exit 2
static std::string g_absent;       // parts this PC has nothing for; the last line names them, so a pass never hides them
static void absent(const char* part) { if (!g_absent.empty()) g_absent += "; "; g_absent += part; }

#include "../../../tests/synth_event_stage_checks.h"   // needs CHECK / CHECK_MSG above
#include "../../../tests/live_skip_checks.h"          // needs CHECK / CHECK_MSG above
#include "../../../tests/synth_group_checks.h"        // needs CHECK above
#include "../../../tests/voice_count_checks.h"        // needs CHECK / CHECK_MSG above

namespace {

double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A SynthMidiOutput that only records what reaches deliver(): tests the shared message conversion.
class Recorder : public SynthMidiOutput {
public:
    const char* backend_name() const override { return "recorder"; }
    platform::OutputStatus open(uint32_t) override { open_ = true; return platform::OutputStatus::success(); }
    platform::OutputStatus close() override { open_ = false; return platform::OutputStatus::success(); }
    bool is_open() const override { return open_; }
    std::string display_name() const override { return "recorder"; }
    SynthTextStats statistics() const override { return SynthTextStats(); }
    void save_settings(IniFile&) const override {}
    void load_settings(const IniFile&) override {}
    std::vector<std::vector<uint8_t>> got;
    bool accept = true;
    bool released = false;   // refuse as a sender released by Stop/Pause would be (as the Windows test's Recorder)
    bool open_ = false;
protected:
    bool deliver(const uint8_t* b, size_t n) override
    {
        if (released) { note_refused_on_release(); return false; }
        if (!accept) return false;
        got.emplace_back(b, b + n);
        return true;
    }
    void discard_queued() override { got.clear(); }
};

void test_message_conversion()
{
    Recorder r;
    r.open(0);
    r.send_short(0x007F3C90);   // note on ch0 key 60 vel 127
    r.send_short(0x00004BC1);   // program change (2 bytes)
    r.send_short(0x000040B0 | (64 << 8));
    r.send_short(0x00000000);   // not a message: ignored
    CHECK(r.got.size() == 3);
    CHECK(r.got.size() >= 2 && r.got[1].size() == 2 && r.got[1][0] == 0xC1);
    CHECK(r.got.size() >= 1 && r.got[0].size() == 3 && r.got[0][1] == 60 && r.got[0][2] == 127);
    const uint8_t a[] = { 0xF0, 0x7E, 0x7F, 0x09 }, b2[] = { 0x01, 0xF7 };   // SysEx in two fragments becomes one message
    output::SystemExclusiveEvent e1, e2;
    e1.status = 0xF0; e1.data = a; e1.length = 4;
    e2.status = 0xF7; e2.data = b2; e2.length = 2;
    r.send_long(e1);
    CHECK(r.got.size() == 3);
    r.send_long(e2);
    CHECK(r.got.size() == 4 && r.got.back().size() == 6 && r.got.back().front() == 0xF0 && r.got.back().back() == 0xF7);
    r.accept = false;   // a refused message is counted, not hidden
    const uint64_t before = r.messages_dropped();
    r.send_short(0x007F3C90);
    CHECK(r.messages_dropped() == before + 1);
    CHECK(r.messages_in() == 5);
    r.accept = true;
    r.got.clear();
    r.panic();
    CHECK(r.got.size() == 48);
    r.reset();
    CHECK(r.got.empty());
    // the cheap send form (no status object on success) gives exactly the slow form's results: taken,
    // dropped on a full queue, refused on release, an undefined status ignored, and the same failure on a closed synth.
    {
        platform::OutputStatus f;
        const uint64_t in0 = r.messages_in(), dr0 = r.messages_dropped();
        const size_t got0 = r.got.size();
        CHECK(r.try_send_short(0x007F3C90, f) && f.ok() && !r.take_refused_on_release());
        CHECK(r.messages_in() == in0 + 1 && r.messages_dropped() == dr0 && r.got.size() == got0 + 1 && r.got.back().size() == 3);
        r.accept = false;
        CHECK(r.try_send_short(0x007F3C90, f) && f.ok());   // full queue: counted as dropped, not an error (as send_short)
        CHECK(r.messages_in() == in0 + 2 && r.messages_dropped() == dr0 + 1);
        r.accept = true;
        r.released = true;
        CHECK(r.try_send_short(0x007F3C90, f) && f.ok() && r.take_refused_on_release());
        CHECK(r.messages_in() == in0 + 2 && r.messages_dropped() == dr0 + 1);
        r.released = false;
        CHECK(r.try_send_short(0x000000F4, f) && f.ok() && r.messages_in() == in0 + 2);   // undefined status: ignored, as send_short
    }
    r.close();
    CHECK(r.send_short(0x007F3C90).ok() == false);   // closed: a plain error, not silence
    {
        const platform::OutputStatus slow = r.send_short(0x007F3C90);
        platform::OutputStatus f;
        const uint64_t in0 = r.messages_in(), dr0 = r.messages_dropped();
        CHECK(!r.try_send_short(0x007F3C90, f));
        CHECK(!f.ok() && f.kind == slow.kind && f.message == slow.message && f.inner == slow.inner && f.native_code == slow.native_code);
        CHECK(r.messages_in() == in0 && r.messages_dropped() == dr0 && !r.take_refused_on_release());
    }
}

void test_ini()
{
    const std::string path = "/tmp/midibn-synths-test-" + std::to_string(::getpid()) + "/sub/synth.ini";
    IniFile ini;
    ini.set("a", "1"); ini.set_int("b", 22); ini.set("c", "x=y z \xC3\xA4");
    CHECK(ini.save(path));   // the folders are made
    IniFile back;
    CHECK(back.load(path));
    CHECK(back.get("a") == "1" && back.get_int("b", 0, 0, 100) == 22 && back.get("c") == "x=y z \xC3\xA4");
    CHECK(back.get_int("missing", 7, 0, 9) == 7 && back.get_int("b", 0, 0, 5) == 5);
    IniFile none;
    CHECK(!none.load("/tmp/midibn-no-such-file/synth.ini"));
    std::remove(path.c_str());
    std::remove(("/tmp/midibn-synths-test-" + std::to_string(::getpid()) + "/sub").c_str());
    std::remove(("/tmp/midibn-synths-test-" + std::to_string(::getpid())).c_str());
}

// synth.ini that cannot be read, is half written, or whose save breaks off.
void test_ini_kept()
{
    char folder[] = "/tmp/midibn-ini-XXXXXX";
    if (!::mkdtemp(folder)) { CHECK_MSG(false, "no folder for the test"); return; }
    ::chmod(folder, 0777);
    ini_file_checks(folder, [](bool ok, const char* what) { CHECK_MSG(ok, "synth.ini, %s", what); });
    two_players_checks(folder, [](bool ok, const char* what) { CHECK_MSG(ok, "synth.ini, %s", what); });
    ::rmdir(folder);
}

// First frame (index into `left`) at or after `from` where |sample| > threshold, or -1.
long first_sound(const std::vector<float>& left, size_t from, size_t to, float threshold)
{
    for (size_t i = from; i < to && i < left.size(); ++i) if (std::fabs(left[i]) > threshold) return static_cast<long>(i);
    return -1;
}

struct Spread { double min_ms = 1e9, max_ms = -1e9, mean_ms = 0; int n = 0; double spread() const { return max_ms - min_ms; } };

// ---------------------------------------------------------------- Sonivox (the phone player's synth code, on Linux)
void test_sonivox_sim()
{
    SonivoxLinuxOutput out;
    android::SonivoxSynth& s = out.synth();
    s.set_time_source([] { return static_cast<uint64_t>(g_now); });
    std::string err;
    CHECK(s.init(err));
    if (!s.is_ready()) { std::printf("Sonivox did not start: %s\n", err.c_str()); return; }
    const int rate = android::SonivoxSynth::kSampleRate;
    const int cb = 441;                    // 20 ms callbacks
    const int notes = 24, spacing_cb = 12; // one note every 240 ms
    const int total_cb = (notes + 2) * spacing_cb;
    std::vector<int16_t> pcm(static_cast<size_t>(total_cb) * cb * 2);
    std::vector<float> left(static_cast<size_t>(total_cb) * cb);
    std::mt19937 rng(7);
    std::vector<int64_t> arrival_us;
    uint64_t pushed_bytes = 0;
    for (int k = 0; k < total_cb; ++k) {
        const int64_t t_prev = static_cast<int64_t>(k) * 20000;
        if (k > 0 && k % spacing_cb == 1 && static_cast<int>(arrival_us.size()) < notes) {
            const int64_t a = t_prev + static_cast<int64_t>(rng() % 19000);   // anywhere inside the 20 ms
            g_now = a;
            const uint8_t on[3] = { 0x90, 60, 100 };
            CHECK(s.push(on, 3));
            pushed_bytes += 3;
            arrival_us.push_back(a);
        } else if (k > 0 && (k % spacing_cb == 7)) {
            g_now = t_prev + 500;
            const uint8_t off[3] = { 0xB0, 120, 0 };   // all sound off: silence before the next note, so the next onset is clean
            CHECK(s.push(off, 3));
            pushed_bytes += 3;
        }
        g_now = static_cast<int64_t>(k) * 20000;
        s.render(&pcm[static_cast<size_t>(k) * cb * 2], cb);
    }
    for (size_t i = 0; i < left.size(); ++i) left[i] = pcm[2 * i] / 32768.0f;
    Spread sp;
    int heard = 0;
    for (size_t n = 0; n < arrival_us.size(); ++n) {
        const size_t from = static_cast<size_t>(arrival_us[n] * rate / 1000000);
        const long f = first_sound(left, from, from + rate / 4, 0.002f);
        if (f < 0) continue;
        ++heard;
        const double ms = (static_cast<double>(f) - static_cast<double>(arrival_us[n]) * rate / 1e6) * 1000.0 / rate;
        sp.min_ms = std::min(sp.min_ms, ms); sp.max_ms = std::max(sp.max_ms, ms); sp.mean_ms += ms; ++sp.n;
    }
    if (sp.n) sp.mean_ms /= sp.n;
    const android::SynthStats st = s.stats();
    std::printf("Sonivox offline: %d notes sent, %d heard, delay mean %.2f ms, spread (max-min) %.2f ms (one Sonivox block = 5.80 ms), late %llu, overflow %llu, bytes in %llu of %llu\n",
        notes, heard, sp.mean_ms, sp.spread(), (unsigned long long)st.late_events, (unsigned long long)st.overflow_writes, (unsigned long long)st.bytes_in, (unsigned long long)pushed_bytes);
    CHECK(heard == notes);
    CHECK_MSG(sp.spread() <= 6.5, "spread %.2f ms", sp.spread());
    CHECK(st.late_events == 0);
    CHECK(st.overflow_writes == 0 && st.not_running_writes == 0);
    CHECK(st.bytes_in == pushed_bytes && st.bytes_rendered == pushed_bytes);   // nothing lost between the queue and Sonivox
    s.shutdown();
}

// Messages that cannot be queued are counted (not hidden): a tiny ring and a flood.
void test_sonivox_overflow()
{
    // put an event buffer in front of the synth's timed queue: a flood is refused (and counted) there first,
    // and what the timed queue behind it cannot take is counted as overflow. Both are checked.
    android::SonivoxSynth s(1024);
    s.settings().set_evbuf_size(16);
    s.settings().set_evbuf_same_thread(true);   // emptied by render(): no event thread, the test decides when
    s.settings().set_evbuf_when_full(0);   // the default is now Drop oldest events; this check is about Drop newest events (refusal)
    std::string err;
    CHECK(s.init(err));
    int refused = 0;
    const uint8_t on[3] = { 0x90, 60, 100 };
    for (int i = 0; i < 1000; ++i) if (!s.push(on, 3)) ++refused;
    android::SynthStats st = s.stats();
    CHECK(refused == 1000 - 15);   // OmniMIDI numbering: size 16 holds 15
    CHECK(st.evbuf.dropped == static_cast<uint64_t>(refused));
    CHECK(st.bytes_in == 15 * 3);
    s.settings().set_evbuf_size(4096);
    // in the Drop modes a full internal queue now drops by the rule (test_sonivox_queue_rules); Wait holds and loses nothing,
    // which is what this test checks.
    s.settings().set_evbuf_when_full(1);
    for (int i = 0; i < 1000; ++i) s.push(on, 3);   // all accepted by the event buffer
    std::vector<int16_t> pcm(2 * 128);
    s.render(pcm.data(), 128);                       // the 1,015 waiting messages meet a timed queue of 1 KB: most do not fit yet
    st = s.stats();
    // Since an earlier change the shared event stage holds back what the timed queue cannot take (counted as a hold, nothing lost)
    // instead of throwing it away as overflow; later blocks deliver the rest.
    CHECK(st.overflow_writes == 0 && st.overflow_bytes == 0);
    CHECK(st.ev_synth_holds > 0 && st.evbuf.delivered < 1015);
    for (int i = 0; i < 3000 && s.stats().evbuf.delivered < 1015; ++i) { s.render(pcm.data(), 128); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    st = s.stats();
    CHECK(st.evbuf.delivered == 1015 && st.overflow_writes == 0);
    s.shutdown();
}

// the built-in synth's "Drop newest notes", "Drop oldest notes" and Wait never leave a key sounding, however hard the
// flood: 945 note-ons per block (the most the 15 melodic channels and 63 keys hold) on a sustaining organ sound, each block's note-offs sent after its note-ons (as a song does), the
// event buffer small (4,096) so it is full for most of the run. After the last release plus 1 s of silence no voice may still sound.
// Counted by the synth's own sounding voices. `box`: "Keep each audio block on time" on or off.
unsigned sonivox_flood_voices_left(int whenFull, bool box, android::SynthStats& st)
{
    android::SonivoxSynth s;
    s.settings().set_evbuf_size(4096);
    s.settings().set_evbuf_when_full(whenFull);
    s.settings().set_evbuf_same_thread(true);
    s.settings().set_keep_block_on_time(box);
    std::string err;
    if (!s.init(err)) { std::printf("init failed: %s\n", err.c_str()); return 99999; }
    std::vector<int16_t> pcm(2 * 128);
    for (int ch = 0; ch < 16; ++ch) { if (ch == 9) continue; const uint8_t pc[2] = { static_cast<uint8_t>(0xC0 | ch), 19 }; s.push(pc, 2); }
    for (int i = 0; i < 4; ++i) s.render(pcm.data(), 128);
    {   // (as on Windows): a sound that fades by itself would leave 0 voices whatever the rule does
        const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 };
        s.push(on, 3);
        for (int i = 0; i < 20000 && (s.stats().evbuf.fill != 0 || s.pending_bytes() != 0); ++i) s.render(pcm.data(), 128);   // until it has started
        for (int i = 0; i < 1000; ++i) s.render(pcm.data(), 128);
        CHECK_MSG(s.stats().voices >= 1, "a held organ note still sounds after 5.8 s");
        s.push(off, 3);
    }
    std::atomic<bool> done{false};
    std::thread sender([&] {
        const int kBlocks = 20, kPer = 945;   // (15 channels x 63 keys: no key is struck twice before its end)
        auto key = [](int b, int i) { return static_cast<uint8_t>(2 + (i / 15) % 63 + 63 * (b % 2)); };
        auto chan = [](int i) { const int c = i % 15; return c >= 9 ? c + 1 : c; };
        for (int b = 0; b <= kBlocks; ++b) {
            if (b < kBlocks) for (int i = 0; i < kPer; ++i) { const uint8_t m[3] = { static_cast<uint8_t>(0x90 | chan(i)), key(b, i), 100 }; s.push(m, 3); }
            if (b > 0) for (int i = 0; i < kPer; ++i) { const uint8_t m[3] = { static_cast<uint8_t>(0x80 | chan(i)), key(b - 1, i), 0 }; s.push(m, 3); }
        }
        done = true;
    });
    // the first block is played only when the buffer is full, so the rule is used however fast the PC runs the two threads
    for (int ms = 0; ms < 30000 && !done.load() && (whenFull == 1 ? s.stats().evbuf.fill < 4095 : s.stats().evbuf.refused() == 0); ++ms) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (whenFull == 1) std::this_thread::sleep_for(std::chrono::milliseconds(100));   // the sender reaches the wait
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (!done.load() && std::chrono::steady_clock::now() < until) s.render(pcm.data(), 128);
    if (!done.load()) {   // nothing would let the sender go: say so instead of hanging
        std::printf("FAIL: the flood was not taken within 120 s (when full %d, box %d)\n", whenFull, box ? 1 : 0);
        std::fflush(stdout); std::_Exit(1);
    }
    sender.join();
    for (int i = 0; i < 20000 && (s.stats().evbuf.fill != 0 || s.pending_bytes() != 0); ++i) s.render(pcm.data(), 128);
    for (int i = 0; i < 600; ++i) s.render(pcm.data(), 128);   // the releases, plus more than 1 s of silence (128 frames last about 5.8 ms)
    st = s.stats();
    const unsigned left = st.voices;
    CHECK_MSG(st.evbuf.fill == 0 && s.pending_bytes() == 0, "the flood was played to its end (%llu messages still wait)", (unsigned long long)st.evbuf.fill);
    s.shutdown();
    return left;
}

void test_sonivox_notes_never_stuck()
{
    const struct { int code; const char* name; } rules[] = { { 3, "Drop newest notes" }, { 4, "Drop oldest notes" }, { 1, "Wait" } };
    for (const auto& r : rules) {
        for (const bool box : { true, false }) {
            android::SynthStats st;
            const unsigned left = sonivox_flood_voices_left(r.code, box, st);
            const unsigned long long dropped = st.evbuf.refused() + st.queue_dropped();
            std::printf("  Sonivox flood, %-17s box %s: %u voices still sounding after the releases (most at once %u, dropped %llu, waited %llu)\n", r.name, box ? "on " : "off", left,
                st.peak_voices, dropped, (unsigned long long)st.evbuf.waited);
            CHECK_MSG(st.peak_voices > 1, "%s: the flood's notes sounded (most at once %u)", r.name, st.peak_voices);   //
            CHECK_MSG(r.code == 1 ? dropped == 0 && st.evbuf.waited > 0 : dropped > 0, "%s: the event buffer was full (dropped %llu, waited %llu)", r.name, dropped, (unsigned long long)st.evbuf.waited);
            CHECK_MSG(left == 0, "%s (box %s): %u voices stuck", r.name, box ? "on" : "off", left);
        }
    }
}

// The settings: the 65535 voice maximum, the saved keys, the recent banks, the defaults, the file round trip.
void test_sonivox_settings()
{
    CHECK(SonivoxLinuxOutput::max_voices() == 65535);   //
    SonivoxLinuxOutput a;
    CHECK(a.keep_up() && a.delay_ms() == 0 && a.ahead_ms() == 40 && a.settings().voice_limit.load() == 1024);   // defaults (DD-648)
    CHECK(a.settings().stop_cut.load());   // Cut at once by default
    a.settings().set_stop_cut(false);
    CHECK(a.bank_name() == "Built-in sounds" && a.recent_banks().empty());
    CHECK(a.settings().same_key_limit.load() == 0);   // DD-648: no limit by default
    a.settings().set_same_key_limit(0);               // no limit: saved, read back
    a.settings().set_voice_limit(16384);
    a.settings().set_volume_percent(63);
    a.settings().set_reverb_on(true);
    a.settings().set_reverb_preset(2);
    a.settings().set_limiter_on(false);   // on is the default, so "saved on" proved nothing
    std::string err;
    CHECK(!a.auto_buffer());   // off by default
    a.set_auto_buffer(true);
    CHECK(a.set_ahead_ms(60, err));
    CHECK(a.set_delay_ms(30, err));
    CHECK(a.set_keep_up(false, err));
    {   // "Keep each audio block on time" (default kKeepBlockOnTimeDefault) reaches the synth itself and is saved
        CHECK(a.settings().keep_block_on_time == output::kKeepBlockOnTimeDefault && a.event_buffer().keep_block_on_time == output::kKeepBlockOnTimeDefault);
        auto kb = a.event_buffer();
        kb.keep_block_on_time = !output::kKeepBlockOnTimeDefault;   // the default proved nothing
        a.set_event_buffer(kb);
        CHECK(a.settings().keep_block_on_time == !output::kKeepBlockOnTimeDefault);
    }
    // a DLS bank: a minimal file that is not a DLS is refused with a plain sentence and is not remembered
    const std::string junk = "/tmp/midibn-junk-" + std::to_string(::getpid()) + ".dls";
    FILE* f = std::fopen(junk.c_str(), "wb");
    CHECK(f != nullptr);
    if (f) { std::fputs("this is not a sound bank", f); std::fclose(f); }
    CHECK(!a.select_dls_file(junk, err) && !err.empty());
    CHECK(a.recent_banks().empty() && a.bank_mode() == SonivoxLinuxOutput::kBuiltIn);
    {   // an .sfz with SOME of its sound files missing loads and names the first and how many more (a file named by two regions counts once)
        SonivoxLinuxOutput a;   // its own, so its banks do not end up in the recent list checked below
        std::string wav("RIFF....WAVEfmt ", 16);
        const auto num = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) wav.push_back(static_cast<char>(v >> (8 * i))); };
        num(16, 4); num(1, 2); num(1, 2); num(22050, 4); num(44100, 4); num(2, 2); num(16, 2); wav += "data"; num(44100, 4);
        for (int i = 0; i < 22050; ++i) num(static_cast<uint32_t>((i % 100) * 200 - 10000), 2);
        const uint32_t riff = static_cast<uint32_t>(wav.size() - 8);
        for (int i = 0; i < 4; ++i) wav[4 + i] = static_cast<char>(riff >> (8 * i));
        const auto put = [](const std::string& p, const std::string& t) { std::FILE* f = std::fopen(p.c_str(), "wb"); const bool ok = f && std::fwrite(t.data(), 1, t.size(), f) == t.size(); if (f) std::fclose(f); CHECK(ok); };
        const std::string dir = "/tmp/midibn-revfm8s-" + std::to_string(getpid());
        CHECK(mkdir(dir.c_str(), 0700) == 0);
        put(dir + "/a.wav", wav);
        put(dir + "/t.sfz", "<control> default_path=./\n<region> sample=a.wav key=60\n<region> sample=no1.wav key=61\n<region> sample=no1.wav key=62\n<region> sample=no2.wav key=63\n");
        put(dir + "/whole.sfz", "<region> sample=a.wav key=60\n");
        std::string err;
        CHECK(a.select_dls_file(dir + "/t.sfz", err));
        std::string says = a.live().note;
        CHECK_MSG(says == "This SFZ names \"no1.wav\" and 1 more sound file, which were not found; their sounds are silent.", "a part missing: '%s' %s", says.c_str(), err.c_str());
        // OGG sounds are left out and said too, alone and beside missing ones
        const std::string ogg_says = "1 of the sound files this SFZ names is an OGG file, which the built-in synthesizer cannot read yet; its sounds are silent.", gone_says = says;
        put(dir + "/o.ogg", std::string("OggS\0\2\0\0\0\0\0\0\0\0", 14));
        put(dir + "/ogg.sfz", "<region> sample=a.wav key=60\n<region> sample=o.ogg key=61\n<region> sample=o.ogg key=62\n");
        CHECK(a.select_dls_file(dir + "/ogg.sfz", err));
        CHECK_MSG(a.live().note == ogg_says, "an OGG sound: '%s'", a.live().note.c_str());
        put(dir + "/both.sfz", "<region> sample=a.wav key=60\n<region> sample=no1.wav key=61\n<region> sample=no2.wav key=62\n<region> sample=o.ogg key=63\n");
        CHECK(a.select_dls_file(dir + "/both.sfz", err));
        CHECK_MSG(a.live().note == gone_says + " " + ogg_says, "missing and OGG: '%s'", a.live().note.c_str());
        {   // files that open and hold no sound we can read: a WAV that ends early, a text file named .wav, a damaged FLAC
            put(dir + "/bad.wav", std::string("RIFF\x24\0\0\0WAVEfmt ", 16));
            put(dir + "/text.wav", "this is no sound file");
            put(dir + "/bad.flac", std::string("fLaC\0\0\0\0\0\0\0\0", 12));
            put(dir + "/none.wav", wav.substr(0, 40) + std::string(4, '\0'));   // its header, 0 bytes of sound
            const auto note_of = [&](const std::string& more) {
                put(dir + "/some.sfz", "<region> sample=a.wav key=60\n" + more);
                CHECK(a.select_dls_file(dir + "/some.sfz", err)); return a.live().note; };
            const auto same = [&](const char* what, const std::string& regions, const std::string& want) { const std::string got = note_of(regions); CHECK_MSG(got == want, "%s: '%s'", what, got.c_str()); };
            const std::string bad_alone = "This SFZ names the sound file \"bad.wav\", which could not be read; its sounds are silent.", bad_twice = "<region> sample=bad.wav key=61\n<region> sample=bad.wav key=62\n";
            same("a damaged WAV that two regions name", bad_twice, bad_alone);
            same("a text file named .wav", "<region> sample=text.wav key=61\n", "This SFZ names the sound file \"text.wav\", which could not be read; its sounds are silent.");
            same("a damaged FLAC", "<region> sample=bad.flac key=61\n", "This SFZ names the sound file \"bad.flac\", which could not be read; its sounds are silent.");
            same("missing, damaged and text", "<region> sample=no1.wav key=63\n" + bad_twice + "<region> sample=text.wav key=64\n", "This SFZ names \"no1.wav\" and 2 more sound files, which could not be read; their sounds are silent.");
            same("damaged, then missing", bad_twice + "<region> sample=no1.wav key=63\n", "This SFZ names \"bad.wav\" and 1 more sound file, which could not be read; their sounds are silent.");
            same("damaged and OGG", bad_twice + "<region> sample=o.ogg key=63\n", bad_alone + " " + ogg_says);
            same("a sound of no length", "<region> sample=none.wav key=61\n", "");
            for (const char* n : { "/bad.wav", "/text.wav", "/bad.flac", "/none.wav", "/some.sfz" }) std::remove((dir + n).c_str());
        }
        CHECK(a.select_dls_file(dir + "/whole.sfz", err));
        says = a.live().note;
        CHECK_MSG(says.empty(), "nothing missing: '%s'", says.c_str());
        for (const char* n : { "/a.wav", "/t.sfz", "/whole.sfz", "/ogg.sfz", "/both.sfz", "/o.ogg" }) std::remove((dir + n).c_str());
        rmdir(dir.c_str());
        a.select_builtin();
    }
    std::string missing_err;
    CHECK(!a.select_dls_file("/tmp/midibn-no-such-bank.dls", missing_err) && missing_err.find("could not be opened") != std::string::npos);
    std::remove(junk.c_str());
    IniFile ini;
    a.save_settings(ini);
    // the recent list and the chosen bank round-trip through the file (paths as text)
    ini.set_int("sonivox.bank_mode", 1);
    ini.set("sonivox.bank_path", "/music/banks/my bank.dls");
    ini.set("sonivox.recent.0", "/music/banks/my bank.dls");
    ini.set("sonivox.recent.1", "/music/banks/other.dls");
    SonivoxLinuxOutput b;
    b.load_settings(ini);
    CHECK(b.settings().voice_limit.load() == 16384 && b.settings().volume_percent.load() == 63);
    CHECK(b.settings().reverb_on.load() && b.settings().reverb_preset.load() == 2 && !b.settings().limiter_on.load());
    CHECK(b.ahead_ms() == 60 && b.delay_ms() == 30 && !b.keep_up() && b.auto_buffer());
    { IniFile none; b.load_settings(none); CHECK(!b.auto_buffer() && b.ahead_ms() == 40); b.load_settings(ini); }   // as "Reset all settings"
    CHECK(!b.settings().stop_cut.load() && ini.get("sonivox.stopfade") == "1");   // saved and read back
    {   // "Catch up evenly when behind": off by default (no key = off), the box sets 25 % per second, saved as
        // sonivox.smooth_catchup and read back; the Trial 20 test values (10 %, 500 ms) still load through the same keys; Reset (or an empty file) turns it off
        IniFile none; SonivoxLinuxOutput d; d.load_settings(none);
        CHECK(!d.settings().smooth_catchup_on() && d.settings().smooth_catchup_pct.load() == 0 && d.settings().smooth_max_ms.load() == 1000);
        IniFile z; d.save_settings(z); CHECK(z.get("sonivox.smooth_catchup") == "0" && z.get("sonivox.smooth_max_ms") == "1000");
        SonivoxLinuxOutput o; o.settings().set_smooth_catchup_on(true); CHECK(o.settings().smooth_catchup_pct.load() == 25);
        IniFile t; o.save_settings(t); CHECK(t.get("sonivox.smooth_catchup") == "25");
        SonivoxLinuxOutput r; r.load_settings(t); CHECK(r.settings().smooth_catchup_on() && r.settings().smooth_catchup_pct.load() == 25 && r.settings().smooth_max_ms.load() == 1000);
        IniFile old; old.set("sonivox.smooth_catchup", "10"); old.set("sonivox.smooth_max_ms", "500");
        SonivoxLinuxOutput q; q.load_settings(old); CHECK(q.settings().smooth_catchup_pct.load() == 10 && q.settings().smooth_max_ms.load() == 500 && q.settings().smooth_catchup_on());
        IniFile big; big.set("sonivox.smooth_catchup", "400"); big.set("sonivox.smooth_max_ms", "99999");
        SonivoxLinuxOutput g; g.load_settings(big); CHECK(g.settings().smooth_catchup_pct.load() == 100 && g.settings().smooth_max_ms.load() == 5000);   // out of range: held at the limits
        IniFile empty; r.load_settings(empty); CHECK(!r.settings().smooth_catchup_on());   // the settings file's starting values
        r.settings().set_smooth_catchup_on(false); CHECK(r.settings().smooth_catchup_pct.load() == 0);
        {   // the hand-written sonivox.smooth_catchup_on_pct key is the percentage the box applies; default 25, held at 1..100, never written unless it was there
            IniFile k; k.set("sonivox.smooth_catchup_on_pct", "40");
            SonivoxLinuxOutput c; c.load_settings(k); c.settings().set_smooth_catchup_on(true); CHECK(c.settings().smooth_on_pct.load() == 40 && c.settings().smooth_catchup_pct.load() == 40 && c.settings().smooth_catchup_on());
            IniFile sv; c.save_settings(sv); CHECK(sv.get("sonivox.smooth_catchup_on_pct") == "40" && sv.get("sonivox.smooth_catchup") == "40");
            c.settings().set_smooth_catchup_on(false); CHECK(c.settings().smooth_catchup_pct.load() == 0);
            k.set("sonivox.smooth_catchup_on_pct", "500"); c.load_settings(k); CHECK(c.settings().smooth_on_pct.load() == 100);
            k.set("sonivox.smooth_catchup_on_pct", "0"); c.load_settings(k); CHECK(c.settings().smooth_on_pct.load() == 1);
            k.set("sonivox.smooth_catchup_on_pct", "abc"); c.load_settings(k); CHECK(c.settings().smooth_on_pct.load() == 25 && !c.settings().smooth_on_pct_from_file.load());
            IniFile none2; c.load_settings(none2); c.settings().set_smooth_catchup_on(true); CHECK(c.settings().smooth_catchup_pct.load() == 25);
            IniFile s2; c.save_settings(s2); CHECK(s2.get("sonivox.smooth_catchup_on_pct").empty());   // not written when it was not there
            IniFile on; on.set("sonivox.smooth_catchup", "25"); on.set("sonivox.smooth_catchup_on_pct", "60"); c.load_settings(on); CHECK(c.settings().smooth_catchup_pct.load() == 60);   // a box already on follows the key
        }
    }
    CHECK(b.settings().same_key_limit.load() == 0 && ini.get("sonivox.samekey") == "0");   //
    for (int v : { 1, 2, 4, 65535 }) { a.settings().set_same_key_limit(v); IniFile t; a.save_settings(t); SonivoxLinuxOutput w; w.load_settings(t); CHECK(w.settings().same_key_limit.load() == v); }
    { IniFile none; SonivoxLinuxOutput w; w.load_settings(none); CHECK(w.settings().same_key_limit.load() == 0 && w.settings().voice_limit.load() == 1024); }   // nothing stored = 2
    {   // "Cheaper voice cutting when behind": on with no key, an off is saved as 0 and read back, on as 1
        IniFile none; SonivoxLinuxOutput w; w.load_settings(none); CHECK(w.settings().cheap_steal_when_behind.load());
        a.settings().set_cheap_steal_when_behind(false); IniFile t; a.save_settings(t); CHECK(t.get("sonivox.burst_cheap_steal") == "0");
        SonivoxLinuxOutput x; x.load_settings(t); CHECK(!x.settings().cheap_steal_when_behind.load());
        a.settings().set_cheap_steal_when_behind(true); IniFile u; a.save_settings(u); CHECK(u.get("sonivox.burst_cheap_steal") == "1");
        SonivoxLinuxOutput y; y.load_settings(t); y.load_settings(u); CHECK(y.settings().cheap_steal_when_behind.load());
    }
    {   // "Voice cutting": 0 (Least audible) with no key; each choice is saved as its number and read back; Reset puts back 0
        IniFile none; SonivoxLinuxOutput n; n.load_settings(none); CHECK(n.settings().steal_rule.load() == 0);
        IniFile t0; n.save_settings(t0); CHECK(t0.get("sonivox.steal_rule") == "0");
        for (int rule = 1; rule <= 3; ++rule) {
            SonivoxLinuxOutput o; o.settings().set_steal_rule(rule); IniFile t; o.save_settings(t); CHECK(t.get("sonivox.steal_rule") == std::to_string(rule));
            SonivoxLinuxOutput r; r.load_settings(t); CHECK(r.settings().steal_rule.load() == rule);
        }
        IniFile bad; bad.set_int("sonivox.steal_rule", 9); SonivoxLinuxOutput bb; bb.load_settings(bad); CHECK(bb.settings().steal_rule.load() == 3);
    }
    CHECK(ini.get("sonivox.event_buffer_keep_block") == (output::kKeepBlockOnTimeDefault ? "0" : "1") && b.event_buffer().keep_block_on_time == !output::kKeepBlockOnTimeDefault && b.settings().keep_block_on_time == !output::kKeepBlockOnTimeDefault);   //
    CHECK(b.recent_banks().size() == 2 && b.recent_banks()[0] == "/music/banks/my bank.dls" && b.bank_mode() == SonivoxLinuxOutput::kDlsFile);
    CHECK(b.bank_name() == "my bank.dls");
    IniFile again;
    b.save_settings(again);
    CHECK(again.get("sonivox.recent.1") == "/music/banks/other.dls" && again.get_int("sonivox.bank_mode", 0, 0, 9) == 1);
    // Above the maximum is clamped, never trusted.
    IniFile bad;
    bad.set_int("sonivox.voices", 99999);
    bad.set_int("sonivox.delay_ms", 9999);
    bad.set_int("sonivox.samekey", 99999999);
    SonivoxLinuxOutput c;
    c.load_settings(bad);
    CHECK(c.settings().voice_limit.load() == SonivoxLinuxOutput::max_voices() && c.delay_ms() == 500);   // held AT the maximum
    CHECK(c.settings().same_key_limit.load() == 65535);   
    // A chosen bank that is gone is reported and the built-in sounds are used (the synth page shows the sentence).
    SonivoxLinuxOutput d;
    d.sink().set_device_factory([] { return std::unique_ptr<PcmDevice>(new SimulatedPcmDevice()); });
    // the choice stays saved (not erased); the built-in sounds are shown as in use for now.
    d.load_settings(ini);
    CHECK(d.open(0).ok());
    CHECK(d.bank_mode() == SonivoxLinuxOutput::kDlsFile);   // the saved choice is kept, only the display falls back
    CHECK(d.bank_name() == "Built-in sounds (the chosen bank could not be loaded)");
    CHECK(d.live().note.find("could not be loaded") != std::string::npos);
    d.close();
    {   // a bank chosen on the page loads on a job thread; the Mono / 16,000 Hz restart too
        SonivoxLinuxOutput j;
        j.sink().set_device_factory([] { return std::unique_ptr<PcmDevice>(new SimulatedPcmDevice()); });
        std::atomic<int> ended{ 0 };
        const auto done = [&ended] { ++ended; };
        const std::string notbank = "/tmp/midibn-junk2-" + std::to_string(::getpid()) + ".dls";
        FILE* nf = std::fopen(notbank.c_str(), "wb");
        CHECK(nf != nullptr);
        if (nf) { std::fputs("this is not a sound bank", nf); std::fclose(nf); }
        CHECK(j.begin_bank_load(notbank, done));   // a file that is not a bank: the job ends with the plain sentence, nothing chosen
        j.wait_for_job();
        {
            const auto r = j.bank_load_result();
            CHECK(ended.load() == 1 && !j.bank_loading());
            CHECK(!r.ok && r.path == notbank && r.error.find("neither a DLS") != std::string::npos && r.error.find("nor an SF2") != std::string::npos);
            CHECK(j.bank_mode() == SonivoxLinuxOutput::kBuiltIn && j.bank_name() == "Built-in sounds" && j.recent_banks().empty() && !j.open_may_block());
        }
        std::remove(notbank.c_str());
        CHECK(j.begin_bank_load("/tmp/midibn-no-such-bank2.sf2", done));   // a missing file
        j.wait_for_job();
        {
            const auto r = j.bank_load_result();
            CHECK(ended.load() == 2 && !r.ok && r.error.find("could not be opened") != std::string::npos);
            CHECK(j.bank_mode() == SonivoxLinuxOutput::kBuiltIn && !j.open_may_block());
        }
        // a restart is not needed while the synth is closed: the boxes' values are kept
        CHECK(j.begin_speed_change(1, 1, done) == SonivoxLinuxOutput::kRestartNotNeeded && !j.bank_loading() && ended.load() == 2);
        CHECK(j.settings().mono_on() && j.settings().rate16k_on());
        std::string oerr;
        CHECK(j.open_offline(oerr));
        // open: a different build than the one playing starts the restart on the job thread (some pair of boxes differs from the current build)
        const auto playing = j.synth().library();
        int mono = -1, rate = -1;
        for (int m = 0; m <= 1 && mono < 0; ++m)
            for (int r16 = 0; r16 <= 1; ++r16)
                if (android::SonivoxSynth::library_for(m != 0, r16 != 0) != playing) { mono = m; rate = r16; break; }
        CHECK(mono >= 0);
        if (mono >= 0) {
            CHECK(j.begin_speed_change(mono, rate, done) == SonivoxLinuxOutput::kRestartStarted);
            j.wait_for_job();
            const auto r = j.bank_load_result();
            CHECK(ended.load() == 3 && !j.bank_loading() && r.job == SonivoxLinuxOutput::kSpeedJob && r.ok);
            CHECK(j.synth().library() == android::SonivoxSynth::library_for(mono != 0, rate != 0));
        }
        j.close();
        // SGM or another real soundfont, read in place (MIDIBN_TEST_BANK=<path>; the file is only read)
        const char* bank = std::getenv("MIDIBN_TEST_BANK");
        if (bank && *bank) {
            SonivoxLinuxOutput k;
            k.sink().set_device_factory([] { return std::unique_ptr<PcmDevice>(new SimulatedPcmDevice()); });
            std::atomic<int> kended{ 0 };
            std::string sp = bank;
            CHECK(k.begin_bank_load(sp, [&kended] { ++kended; }));
            CHECK(k.bank_loading() || kended.load() == 1);
            if (k.bank_loading()) {   // the load is still running: a restart is refused and changes nothing
                CHECK(k.open_may_block());
                const bool m0 = k.settings().mono_on(), r0 = k.settings().rate16k_on();
                CHECK(k.begin_speed_change(m0 ? 0 : 1, r0 ? 0 : 1, nullptr) == SonivoxLinuxOutput::kRestartBusy);   // the opposite of both boxes
                CHECK(k.settings().mono_on() == m0 && k.settings().rate16k_on() == r0);
                CHECK(!k.begin_bank_load(sp, nullptr));   // and so is a second load
            } else { std::printf("note: the bank loaded before the in-load checks could run\n"); absent("the refusals while a soundfont loads (it loaded too fast)"); }
            k.wait_for_job();
            const auto r = k.bank_load_result();
            CHECK_MSG(r.ok, "bank load: %s", r.error.c_str());
            CHECK(kended.load() == 1 && !k.bank_loading());
            CHECK(k.recent_banks().size() == 1 && k.recent_banks()[0] == sp && k.bank_mode() == SonivoxLinuxOutput::kDlsFile);
            CHECK(k.open_may_block());
            CHECK(k.select_builtin() && k.bank_name() == "Built-in sounds" && !k.open_may_block());
        } else absent("the load of a real soundfont (MIDIBN_TEST_BANK not set)");
    }
    // No sound has played: CLIP has nothing to act on and says so plainly.
    CHECK(a.clip_tap().empty());
    CHECK(a.clip_normalize().find("Play something first") != std::string::npos);
    CHECK(!a.live().open);
}

// the Linux port of an earlier change): "Mono" chosen while the player opens Sonivox on a thread of its own
// (open_may_block). The fake sound device's factory runs inside open(), after the synth has started with the build chosen at that moment
// and before the open ends: the window's choice made there must be the build that plays when the open ends (before the fix it was only
// stored, and the synth kept the old build while the box showed the new choice).
void test_sonivox_speed_during_open()
{
    CHECK_MSG(android::SonivoxSynth::library_for(true, false) != android::SonivoxSynth::library_for(false, false),
              "speed during open: this build has a separate mono Sonivox build (else the checks below prove nothing)");
    {
        SonivoxLinuxOutput out;
        std::atomic<int> opens{0};
        std::atomic<bool> inOpen{false}, release{false};
        out.sink().set_device_factory([&] {
            if (opens++ == 0) {   // the first start only: wait here, inside open()
                inOpen = true;
                for (int i = 0; i < 5000 && !release.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return std::unique_ptr<PcmDevice>(new SimulatedPcmDevice());
        });
        const int flip = out.settings().mono_on() ? 0 : 1;
        platform::OutputStatus st;
        std::thread opener([&] { st = out.open(0); });   // the player's open thread
        for (int i = 0; i < 5000 && !inOpen.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK_MSG(inOpen.load(), "speed during open: the open reached the sound device");
        const SonivoxLinuxOutput::RestartStart r = out.begin_speed_change(flip, -1, nullptr);
        release = true;
        opener.join();
        out.wait_for_job();
        CHECK_MSG(st.ok() && out.is_open(), "speed during open: the open worked (%s)", st.message.c_str());
        CHECK(out.settings().mono.load() == flip);
        CHECK_MSG(out.synth().library() == android::SonivoxSynth::library_for(out.settings().mono_on(), out.settings().rate16k_on()),
                  "speed during open: the build that plays is the newest choice (Mono %s now; start result %d)",
                  out.settings().mono_on() ? "on" : "off", static_cast<int>(r));
        out.close();
    }
    {   // stress: the box ticked at varied moments of opens on another thread
        SonivoxLinuxOutput out;
        out.sink().set_device_factory([] { return std::unique_ptr<PcmDevice>(new SimulatedPcmDevice()); });
        int wrong = 0, busy = 0;
        for (int i = 0; i < 40; ++i) {
            const int want = (i & 1) ? 1 : 0;
            std::thread opener([&] { out.open(0); });
            if (i % 4) std::this_thread::sleep_for(std::chrono::milliseconds(i % 4 - 1));
            if (out.begin_speed_change(want, -1, nullptr) == SonivoxLinuxOutput::kRestartBusy) ++busy;
            opener.join();
            out.wait_for_job();
            if (out.synth().library() != android::SonivoxSynth::library_for(out.settings().mono_on(), out.settings().rate16k_on())) ++wrong;
            out.close();
        }
        CHECK_MSG(wrong == 0 && busy == 0, "speed during open, stress: %d of 40 opens kept a build other than the newest choice (%d refused as busy)", wrong, busy);
    }
}

void test_clip_math()
{
    CHECK(SonivoxLinuxOutput::normalized_volume(100, 16384) == 189);    // peak -6 dB: 100 * 0.944 * 2 = 188.8
    CHECK(SonivoxLinuxOutput::normalized_volume(100, 32768) == 100);    // 0.944 would lower it: never lower than now
    CHECK(SonivoxLinuxOutput::normalized_volume(100, 2000) == 200);     // never above 200 %
    CHECK(SonivoxLinuxOutput::normalized_volume(50, 30000) == 52);      // 50 * 0.944 * 32768 / 30000 = 51.6
}

// ---------------------------------------------------------------- the sound-output loop
// how long the system itself kept this test waiting, so that a sound gap of a busy PC is told from one of the program.
// Two sources: Linux's own count of the time the sound thread was ready to run but not running (/proc/thread-self/schedstat; time spent
// waiting for a lock or asleep in the program is not in it), and a thread that sleeps 2 ms again and again (the whole program held up).
struct SystemDelay {
    std::atomic<double> thread_ms{0}, all_ms{0};
    std::atomic<bool> known{false}, stop{false};
    std::thread watch;
    double last_ = -1;   // the sound thread only
    void sound_thread_step()
    {
        double ran = 0, waited = 0;
        FILE* p = std::fopen("/proc/thread-self/schedstat", "r");
        if (!p) return;
        const bool ok = std::fscanf(p, "%lf %lf", &ran, &waited) == 2;
        std::fclose(p);
        if (!ok) return;
        known = true;
        if (last_ >= 0 && (waited - last_) / 1e6 > thread_ms) thread_ms = (waited - last_) / 1e6;
        last_ = waited;
    }
    void begin()
    {
        watch = std::thread([this] {
            double before = seconds_now();
            while (!stop) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                const double now = seconds_now(), over = (now - before) * 1000.0 - 2.0;
                if (over > all_ms) all_ms = over;
                before = now;
            }
        });
    }
    ~SystemDelay() { stop = true; if (watch.joinable()) watch.join(); }
};

struct SharedSim : PcmDevice {   // the test keeps a handle on the simulated card, which the sink owns
    explicit SharedSim(std::shared_ptr<SimulatedPcmDevice> d, std::shared_ptr<SystemDelay> delay = nullptr) : d_(std::move(d)), delay_(std::move(delay)) {}
    bool open(int r, uint32_t b, uint32_t p, Params& o, std::string& e, std::string& dt) override { return d_->open(r, b, p, o, e, dt); }
    long writable() override { return d_->writable(); }
    long write(const int16_t* f, uint32_t c) override { return d_->write(f, c); }
    bool wait(int t) override { const bool r = d_->wait(t); if (delay_) delay_->sound_thread_step(); return r; }
    void set_wake_level(uint32_t w) override { d_->set_wake_level(w); }
    bool start() override { return d_->start(); }
    bool recover(long e) override { return d_->recover(e); }
    void close() override {}
    std::shared_ptr<SimulatedPcmDevice> d_;
    std::shared_ptr<SystemDelay> delay_;
};

// the "Automatic" box beside Sound buffer: a sound card that runs dry every two seconds, with the box off, then on.
void test_automatic_buffer()
{
    auto dry = std::make_shared<std::atomic<bool>>(false), refuse = std::make_shared<std::atomic<bool>>(false);
    auto opens = std::make_shared<std::atomic<int>>(0);
    struct Dry : SimulatedPcmDevice {
        std::shared_ptr<std::atomic<bool>> dry, refuse; std::shared_ptr<std::atomic<int>> opens;
        bool open(int r, uint32_t b, uint32_t p, Params& o, std::string& e, std::string& d) override
        {
            ++*opens;
            if (refuse->load()) { e = "No device."; return false; }
            return SimulatedPcmDevice::open(r, b, p, o, e, d);
        }
        long writable() override { return dry->exchange(false) ? -EPIPE : SimulatedPcmDevice::writable(); }
    };
    SonivoxLinuxOutput out;
    std::atomic<int> changes{0}, raised{0};
    out.set_change_callback([&] { ++changes; });
    out.set_buffer_raised_callback([&] { ++raised; });
    out.sink().set_device_factory([=] { std::unique_ptr<Dry> d(new Dry); d->dry = dry; d->refuse = refuse; d->opens = opens; return std::unique_ptr<PcmDevice>(std::move(d)); });
    const auto rest = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    const auto gaps = [&](int n) { for (int i = 0; i < n; ++i) { rest(2000); *dry = true; } rest(2000); };
    CHECK(out.open(0).ok());
    out.send_short(0x000013C0u);   // an organ: the note goes on until its release
    out.send_short(0x00643C90u);
    rest(500);
    gaps(4);
    CHECK_MSG(out.live().underruns >= 4 && out.live().s.voices > 0, "gaps while a note sounds: %llu", (unsigned long long)out.live().underruns);
    CHECK_MSG(out.ahead_ms() == 40 && opens->load() == 1 && changes.load() == 0 && raised.load() == 0, "box off: %d ms, %d openings, %d changes", out.ahead_ms(), opens->load(), changes.load());
    out.set_auto_buffer(true);
    rest(500);
    gaps(5);
    CHECK_MSG(out.ahead_ms() == 60 && opens->load() == 2, "box on: %d ms, %d openings", out.ahead_ms(), opens->load());
    CHECK_MSG(raised.load() == 1 && changes.load() == 1, "told %d, changes %d", raised.load(), changes.load());   // the box itself is the one change
    CHECK(out.live().s.voices > 0 && !out.live().ended && out.delay_ms() == 0);
    IniFile ini;
    out.save_settings(ini);
    CHECK(ini.get("sonivox.buffer_ms") == "60" && ini.get("sonivox.auto_buffer") == "1");
    // the next step finds no sound device: tried again until there is one, with the raised value
    *refuse = true;
    gaps(6);
    CHECK_MSG(out.ahead_ms() == 90 && out.live().ended && opens->load() > 3, "no device: %d ms, %d openings", out.ahead_ms(), opens->load());
    *refuse = false;
    rest(1500);
    CHECK(!out.live().ended && out.is_open() && out.ahead_ms() == 90);
    out.send_short(0x00644090u);   // (the notes held at the loss were let go, as after every lost device)
    rest(500);
    CHECK_MSG(out.live().s.voices > 0, "a new note after the device is back: %d voices", (int)out.live().s.voices);
    out.close();
}

void test_sink_loop()
{
    // A render that is fast enough: no underruns over 1.5 s, the device never dry, the sound arrives in order.
    // a gap while the system held the program up for 20 ms or more is not judged (as the song); the written sound is held against
    // the time that really passed, not against 1.5 s.
    for (int attempt = 1; ; ++attempt) {
        auto sim = std::make_shared<SimulatedPcmDevice>();
        sim->keep_capture = true;
        auto delay = std::make_shared<SystemDelay>();
        delay->begin();
        AlsaPcmSink sink;
        sink.set_device_factory([sim, delay] { return std::unique_ptr<PcmDevice>(new SharedSim(sim, delay)); });
        const double t0 = seconds_now();
        std::string err, detail;
        std::atomic<long> counter{0};
        CHECK(sink.start(22050, false, 40, [&counter](void* out, uint32_t frames) {
            int16_t* p = static_cast<int16_t*>(out);
            for (uint32_t i = 0; i < frames; ++i) { const long n = counter.fetch_add(1); p[2 * i] = static_cast<int16_t>(n % 30000); p[2 * i + 1] = static_cast<int16_t>(-(n % 30000)); }
        }, err, detail));
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const AlsaPcmSink::Info info = sink.info();
        CHECK(info.rate == 22050 && info.ahead_frames >= 800 && info.ahead_frames <= 900 && info.device == "Simulated sound card");   // 40 ms at 22,050 Hz = 882 frames
        CHECK(sink.running() && !sink.ended_unexpectedly());
        const uint64_t gaps = sink.underruns();
        const double waited_s = seconds_now() - t0, held_ms = std::max(delay->thread_ms.load(), delay->all_ms.load());
        CHECK_MSG(sink.wakeups() > 20, "wakeups %llu", (unsigned long long)sink.wakeups());
        sink.stop();
        CHECK(!sink.running());
        // everything written is the counter, in order, nothing skipped or repeated
        bool in_order = sim->captured.size() > 20000;
        for (size_t i = 0; i < sim->captured.size() / 2 && in_order; ++i) if (sim->captured[2 * i] != static_cast<int16_t>(static_cast<long>(i) % 30000)) in_order = false;
        CHECK(in_order);
        const double played_s = static_cast<double>(sim->written_frames()) / 22050.0;
        const double stopped_s = seconds_now() - t0;
        if ((gaps != 0 || played_s <= waited_s) && held_ms >= 20.0) {
            std::printf("  sound loop not judged: the system held the program up for %.1f ms (%llu gaps)\n", held_ms, (unsigned long long)gaps);
            if (attempt < 3) continue;
            ++g_not_run;
            std::printf("NOT RUN: the sound loop without gaps: the system held the program up three times\n");
            break;
        }
        CHECK_MSG(gaps == 0, "%llu gaps", (unsigned long long)gaps);
        CHECK_MSG(played_s > waited_s && played_s < stopped_s + 0.4, "sound written %.3f s for %.3f s of waiting", played_s, waited_s);   // kept about `ahead` in front, not more
        break;
    }
    // A render that is too slow runs the device dry: counted as underruns, not hidden; the sound goes on afterwards.
    {
        auto sim = std::make_shared<SimulatedPcmDevice>();
        AlsaPcmSink sink;
        sink.set_device_factory([sim] { return std::unique_ptr<PcmDevice>(new SharedSim(sim)); });
        std::string err, detail;
        CHECK(sink.start(22050, false, 40, [](void* out, uint32_t frames) {
            std::memset(out, 0, static_cast<size_t>(frames) * 4);
            std::this_thread::sleep_for(std::chrono::milliseconds(frames * 3000 / 22050));   // takes 3 times as long as the sound lasts
        }, err, detail));
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        CHECK_MSG(sink.underruns() >= 2, "underruns %llu", (unsigned long long)sink.underruns());
        CHECK(sink.running());
        sink.stop();
    }
    // A device that cannot be opened: one plain sentence and the technical detail separately.
    {
        struct Broken : PcmDevice {
            bool open(int, uint32_t, uint32_t, Params&, std::string& e, std::string& d) override { e = "The computer's sound output could not be opened, so the built-in synth cannot be heard."; d = "test: no such device"; return false; }
            long writable() override { return -ENODEV; }
            long write(const int16_t*, uint32_t) override { return -ENODEV; }
            bool wait(int) override { return false; }
            bool recover(long) override { return false; }
            void close() override {}
        };
        SonivoxLinuxOutput out;
        out.sink().set_device_factory([] { return std::unique_ptr<PcmDevice>(new Broken()); });
        const platform::OutputStatus st = out.open(0);
        CHECK(!st.ok() && !out.is_open());
        CHECK(st.message.find("could not be opened") != std::string::npos && st.inner.find("no such device") != std::string::npos);
    }
    // the playback device goes away while the synth is open: the next open() (Play) starts the sound output again.
    {
        struct Unplugged : SimulatedPcmDevice {
            explicit Unplugged(std::shared_ptr<std::atomic<bool>> gone) : gone_(std::move(gone)) {}
            long writable() override { return gone_->load() ? -ENODEV : SimulatedPcmDevice::writable(); }
            std::shared_ptr<std::atomic<bool>> gone_;
        };
        struct NoDevice : SimulatedPcmDevice {   // nothing to open while it is gone
            bool open(int, uint32_t, uint32_t, Params&, std::string& error, std::string&) override { error = "The sound output could not be opened."; return false; }
        };
        auto gone = std::make_shared<std::atomic<bool>>(false);
        auto opens = std::make_shared<std::atomic<int>>(0);
        SonivoxLinuxOutput out;
        out.sink().set_device_factory([gone, opens] { ++*opens; return gone->load() ? std::unique_ptr<PcmDevice>(new NoDevice()) : std::unique_ptr<PcmDevice>(new Unplugged(gone)); });
        CHECK(out.open(0).ok() && out.sink().running());
        gone->store(true);
        for (int i = 0; i < 200 && !out.sink().ended_unexpectedly(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(out.sink().ended_unexpectedly() && out.is_open());
        gone->store(false);   // plugged in again
        CHECK(out.open(0).ok());
        CHECK(out.is_open() && out.sink().running() && !out.sink().ended_unexpectedly());
        // gone and back with nobody pressing Play (Sonivox used only by MIDI In): the sound comes back by itself.
        auto wait_for = [&out](bool lost, int ms) { for (int i = 0; i < ms / 10 && out.sink().ended_unexpectedly() != lost; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10)); return out.sink().ended_unexpectedly() == lost; };
        opens->store(0);
        gone->store(true);
        CHECK(wait_for(true, 2000));
        std::this_thread::sleep_for(std::chrono::milliseconds(2400));
        const int tried = opens->load();
        CHECK(out.sink().ended_unexpectedly() && out.is_open());
        std::printf("Lost playback device: %d attempts to open it while gone\n", tried);
        CHECK(tried >= 1 && tried <= 4);                         // about one a second
        gone->store(false);
        CHECK(wait_for(false, 4000) && out.sink().running());
        const uint64_t before = out.sink().frames_written();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(out.sink().frames_written() > before);
        gone->store(true);
        CHECK(wait_for(true, 2000));
        std::string failed;
        CHECK(!out.set_ahead_ms(60, failed) && out.is_open());   // a setting changed while the device is gone does not close the synth
        CHECK(!out.open(0).ok() && out.is_open());               // nor does Play
        gone->store(false);
        CHECK(wait_for(false, 4000) && out.sink().running());
        gone->store(true);
        CHECK(wait_for(true, 2000));
        out.close();   // closing while it is lost ends the helper
        CHECK(!out.is_open());
        const int closed = opens->load();
        std::this_thread::sleep_for(std::chrono::milliseconds(1300));
        CHECK(opens->load() == closed);
    }
    // The real ALSA calls against ALSA's own "null" device (no sound card needed; the null device takes sound at once, so only the calls are tested).
    {
        ::setenv("MIDIBN_ALSA_PCM", "null", 1);
        AlsaPcmSink sink;
        std::string err, detail;
        std::atomic<uint64_t> rendered{0};
        const bool ok = sink.start(22050, false, 40, [&rendered](void* out, uint32_t frames) { std::memset(out, 0, static_cast<size_t>(frames) * 4); rendered += frames; }, err, detail);
        if (!ok) std::printf("ALSA null device not available here (%s: %s): real ALSA call test skipped\n", err.c_str(), detail.c_str()), absent("the real ALSA calls (no null device)");
        else {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            const AlsaPcmSink::Info info = sink.info();
            std::printf("ALSA null device: opened (%s), rate %d, buffer %u frames, ahead %u frames; %llu frames rendered in 0.3 s\n", info.device.c_str(), info.rate,
                info.device_buffer_frames, info.ahead_frames, (unsigned long long)rendered.load());
            CHECK(rendered.load() > 0 && info.rate == 22050);
            sink.stop();
        }
        ::unsetenv("MIDIBN_ALSA_PCM");
        AlsaPcmSink bad;
        ::setenv("MIDIBN_ALSA_PCM", "no_such_device_xyz", 1);
        std::string e2, d2;
        CHECK(!bad.start(22050, false, 40, [](void*, uint32_t) {}, e2, d2));
        CHECK(e2.find("could not be opened") != std::string::npos && d2.find("no_such_device_xyz") != std::string::npos);
        ::unsetenv("MIDIBN_ALSA_PCM");
    }
}

// ---------------------------------------------------------------- a generated song, played in real time
struct Note { double t; uint8_t status, d1, d2; };

std::vector<Note> make_song(double seconds)
{
    // 120 bpm, 4/4. Chords C - Am - F - G on a piano (channel 0), a bass line (channel 1), drums (channel 9). Deliberately loud.
    std::vector<Note> ev;
    const double beat = 0.5;
    ev.push_back({0, 0xC0, 0, 0});
    ev.push_back({0, 0xC1, 33, 0});
    const int chords[4][4] = { { 48, 52, 55, 60 }, { 45, 52, 57, 60 }, { 53, 57, 60, 65 }, { 55, 59, 62, 67 } };
    const int bass[4] = { 36, 33, 41, 43 };
    const int bars = static_cast<int>(seconds / (4 * beat));
    for (int bar = 0; bar < bars; ++bar) {
        const double t0 = bar * 4 * beat;
        for (int k = 0; k < 4; ++k) {   // the chord, struck on beats 1 and 3
            for (int half = 0; half < 2; ++half) {
                const double t = t0 + half * 2 * beat;
                ev.push_back({t, 0x90, static_cast<uint8_t>(chords[bar % 4][k]), 120});
                ev.push_back({t + 1.8 * beat, 0x80, static_cast<uint8_t>(chords[bar % 4][k]), 0});
            }
        }
        for (int b = 0; b < 4; ++b) {   // bass on every beat
            ev.push_back({t0 + b * beat, 0x91, static_cast<uint8_t>(bass[bar % 4] + (b % 2 ? 12 : 0)), 127});
            ev.push_back({t0 + b * beat + 0.9 * beat, 0x81, static_cast<uint8_t>(bass[bar % 4] + (b % 2 ? 12 : 0)), 0});
        }
        for (int e = 0; e < 8; ++e) {   // drums: kick on 1 and 3, snare on 2 and 4, hat on every eighth
            const double t = t0 + e * beat / 2;
            ev.push_back({t, 0x99, 42, 100});
            if (e % 4 == 0) ev.push_back({t, 0x99, 36, 127});
            if (e % 4 == 2) ev.push_back({t, 0x99, 38, 127});
        }
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Note& a, const Note& b) { return a.t < b.t; });
    return ev;
}

struct SongResult { uint64_t dropped = 0, late = 0, underruns = 0, sent = 0, received = 0; double worst_late_ms = 0, render_now = 0, render_worst = 0; uint32_t clipped = 0; double heard_peak = 0, heard_rms = 0; double seconds = 0; bool opened = false; uint32_t max_voices = 0; double thread_delay_ms = 0, all_delay_ms = 0; bool delay_known = false; };

// Sends the song's messages at their times (real time); returns how many were sent.
uint64_t send_song(SonivoxLinuxOutput& out, const std::vector<Note>& song)
{
    const double t0 = seconds_now();
    uint64_t sent = 0;
    for (const Note& n : song) {
        const double wait_s = n.t - (seconds_now() - t0);
        if (wait_s > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait_s));
        out.send_short(n.status | (static_cast<uint32_t>(n.d1) << 8) | (static_cast<uint32_t>(n.d2) << 16));
        ++sent;
    }
    return sent;
}

SongResult play_song(double seconds, bool verbose)
{
    SongResult r;
    auto sim = std::make_shared<SimulatedPcmDevice>();
    sim->keep_capture = true;
    auto delay = std::make_shared<SystemDelay>();
    delay->begin();
    SonivoxLinuxOutput out;
    out.sink().set_device_factory([sim, delay] { return std::unique_ptr<PcmDevice>(new SharedSim(sim, delay)); });
    r.opened = out.open(0).ok();
    if (!r.opened) return r;
    const double t0 = seconds_now();
    r.sent = send_song(out, make_song(seconds));
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));   // let the last notes ring out
    const SonivoxLinuxOutput::Live l = out.live();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const SonivoxLinuxOutput::Live l2 = out.live();
    r.dropped = l2.dropped;
    r.late = l2.s.late_events;
    r.worst_late_ms = l2.s.late_max_us / 1000.0;
    r.underruns = l2.underruns;
    r.received = out.messages_in();
    r.render_now = l2.render_now_percent;
    r.render_worst = l2.render_worst_percent;
    r.clipped = static_cast<uint32_t>(l2.s.clipped_buffers);
    r.max_voices = l2.s.peak_voices;
    r.thread_delay_ms = delay->thread_ms; r.all_delay_ms = delay->all_ms; r.delay_known = delay->known;
    (void)l;
    r.seconds = seconds_now() - t0;
    if (verbose) for (const std::string& line : out.statistics().lines) std::printf("  %s\n", line.c_str());
    out.close();
    double peak = 0, sum = 0;
    for (int16_t v : sim->captured) { peak = std::max(peak, std::fabs(v / 32768.0)); sum += (v / 32768.0) * (v / 32768.0); }
    r.heard_peak = peak;
    r.heard_rms = sim->captured.empty() ? 0 : std::sqrt(sum / static_cast<double>(sim->captured.size()));
    return r;
}

// this check failed now and then while the PC was busy. The song runs in real time with 40 ms of sound ahead, so a system that
// holds the program up for longer makes a gap that the program cannot prevent (shown by stopping the program for 120 ms while it played);
// delays of up to 16 ms did no harm (16 songs, 23 December). So a song with a gap, a late or a dropped message fails at once unless the
// system held it up for 20 ms or more; then it is played again, and after three such songs the check says NOT RUN (exit 2), never PASS.
// the sound device is lost while notes are held, their note-offs come while there is no sound, and it comes back by itself: no note may
// hang. An organ sound, which does not fade by itself. more: messages sent beside them while there is no sound, more than the event buffer holds.
// stop: the player's Stop comes instead of the note-offs. Returns the voices still sounding 2 s after everything was taken, -1 not judged.
// end: 0 the note-offs, 1 Stop, 2 nothing (the control). again: the voices of one new note played afterwards.
int voices_after_lost_device(output::WhenFull rule, int more, int end, unsigned& held, unsigned& again, unsigned long long& refused)
{
    struct Unplugged : SimulatedPcmDevice {
        explicit Unplugged(std::shared_ptr<std::atomic<bool>> gone) : gone_(std::move(gone)) {}
        bool open(int rate, uint32_t b, uint32_t p, Params& out, std::string& error, std::string& detail) override
        {
            if (gone_->load()) { error = "The sound output could not be opened."; return false; }
            return SimulatedPcmDevice::open(rate, b, p, out, error, detail);
        }
        long writable() override { return gone_->load() ? -ENODEV : SimulatedPcmDevice::writable(); }
        std::shared_ptr<std::atomic<bool>> gone_;
    };
    auto gone = std::make_shared<std::atomic<bool>>(false);
    SonivoxLinuxOutput out;
    output::EventBufferSettings e = out.event_buffer();
    e.size = 1024; e.when_full = rule; e.wait_limit_ms = 50;
    out.set_event_buffer(e);
    out.sink().set_device_factory([gone] { return std::unique_ptr<PcmDevice>(new Unplugged(gone)); });
    if (!out.open(0).ok()) return -1;
    auto until = [](int ms, const std::function<bool()>& yes) { for (int i = 0; i < ms / 10 && !yes(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10)); return yes(); };
    platform::OutputStatus failure = platform::OutputStatus::success();
    out.try_send_short(0x10C0, failure);
    for (int k = 48; k < 56; ++k) out.try_send_short(0x640090u | static_cast<uint32_t>(k) << 8, failure);
    if (!until(3000, [&] { return out.live().s.voices >= 8; })) return -1;
    held = out.live().s.voices;
    gone->store(true);
    if (!until(3000, [&] { return out.sink().ended_unexpectedly(); })) return -1;
    for (int i = 0; i < more; ++i) out.try_send_short((i & 1 ? 0x000081u : 0x640091u) | static_cast<uint32_t>(30 + i / 2 % 60) << 8, failure);
    {   // read here: Stop and the reopening start these counts again
        const SonivoxLinuxOutput::Live l = out.live();
        refused = l.event_buffer.refused();
        std::printf("  (after %d messages without sound: %llu wait in the event buffer, it refused %llu, the synth's queue refused %llu)\n", more, (unsigned long long)l.event_buffer.fill, (unsigned long long)l.event_buffer.refused(), (unsigned long long)l.dropped_queue);
    }
    if (end == 1) { out.reset(); out.panic(); }
    if (end == 0) for (int k = 48; k < 56; ++k) out.try_send_short(0x000080u | static_cast<uint32_t>(k) << 8, failure);
    gone->store(false);
    if (!until(6000, [&] { return !out.sink().ended_unexpectedly() && out.sink().running(); })) return -1;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    until(3000, [&] { return out.live().event_buffer.fill == 0; });
    until(2000, [&] { return out.live().s.voices == 0; });
    const int left = static_cast<int>(out.live().s.voices);
    out.try_send_short(0x643C90u, failure);
    until(2000, [&] { return static_cast<int>(out.live().s.voices) > left; });
    again = out.live().s.voices;
    out.close();
    return left;
}
void test_lost_device_notes()
{
    const struct { output::WhenFull rule; const char* name; bool may_lose; } rules[] = { { output::WhenFull::Drop, "Drop newest", true }, { output::WhenFull::DropOldest, "Drop oldest", true },
        { output::WhenFull::KeepNoteOffs, "Drop newest notes", false }, { output::WhenFull::DropOldestNotes, "Drop oldest notes", false }, { output::WhenFull::Wait, "Wait", false } };
    for (const auto& r : rules) {
        for (const int kind : { 0, 1, 2, 3 }) {   // the note-offs alone; with more than the buffer holds; Stop; nothing
            unsigned held = 0, again = 0;
            unsigned long long refused = 0;
            const int more = kind == 0 || kind == 3 ? 0 : r.rule == output::WhenFull::Wait ? 61100 : 70000;   // without sound 60,000 pass through into the synth first (kPassThroughMessages), then the event buffer fills; with Wait every further one waits 50 ms and is given up
            const int left = voices_after_lost_device(r.rule, more, kind == 2 ? 1 : kind == 3 ? 2 : 0, held, again, refused);
            const char* what = kind == 0 ? "the note-offs while there is no sound" : kind == 1 ? "a full buffer and the note-offs" : kind == 2 ? "a full buffer and Stop" : "nothing (the control)";
            std::printf("  lost device, %-17s %-38s %u voices held, %d still sounding, a new note then makes it %u; %llu messages found no room\n", r.name, what, held, left, again, refused);
            if (left < 0) { CHECK_MSG(false, "%s, %s: the test did not get that far", r.name, what); continue; }
            CHECK_MSG(static_cast<int>(again) > left, "%s, %s: a new note is not counted", r.name, what);
            if (kind == 1 || kind == 2) CHECK_MSG(refused > 0, "%s, %s: the event buffer was not full", r.name, what);
            if (kind == 3) continue;                // told: what a note without its note-off does here
            if (r.may_lose && kind == 1) continue;   // these two choices may leave out any message, a note-off too: told, not judged
            CHECK_MSG(left == 0, "%s, %s: %d voices hang", r.name, what, left);
        }
    }
}

void test_song(int attempt = 1)
{
    const SongResult r = play_song(8.0, false);
    CHECK(r.opened);
    std::printf("Song (8 s, simulated sound card): sent %llu, received %llu, Dropped %llu, Late messages %llu (worst %.1f ms), Sound gaps %llu, render time now %.1f %% worst %.1f %%, peak %.2f, rms %.3f\n",
        (unsigned long long)r.sent, (unsigned long long)r.received, (unsigned long long)r.dropped, (unsigned long long)r.late, r.worst_late_ms, (unsigned long long)r.underruns, r.render_now, r.render_worst, r.heard_peak, r.heard_rms);
    std::printf("  the system held up the sound thread %.1f ms and the whole test %.1f ms at worst%s\n", r.thread_delay_ms, r.all_delay_ms, r.delay_known ? "" : " (the first not known here)");
    CHECK(r.received == r.sent);
    if ((r.dropped != 0 || r.late != 0 || r.underruns != 0) && std::max(r.thread_delay_ms, r.all_delay_ms) >= 20.0) {
        if (attempt < 3) { std::printf("  not judged: the system held the program up; the song is played again\n"); test_song(attempt + 1); return; }
        ++g_not_run;
        std::printf("NOT RUN: song without gaps, late or dropped messages: the system held the program up in three songs one after the other\n");
        return;
    }
    CHECK(r.dropped == 0 && r.late == 0 && r.underruns == 0);
    CHECK(r.heard_rms > 0.01);    // it made sound
}

// with the limiter on (the default) the box is LIMIT: the loud song is limited, never clipped; a tap and a right-click lower the volume.
void test_limit_flow()
{
    for (const bool right : { false, true }) {
        auto sim = std::make_shared<SimulatedPcmDevice>();
        auto delay = std::make_shared<SystemDelay>();
        delay->begin();
        SonivoxLinuxOutput out;
        out.sink().set_device_factory([sim, delay] { return std::unique_ptr<PcmDevice>(new SharedSim(sim, delay)); });
        CHECK(out.open(0).ok());
        CHECK(out.settings().limiter_on.load());
        send_song(out, make_song(4.0));
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        const SonivoxLinuxOutput::Live l = out.live();
        CHECK(l.s.limited_blocks > 0 && l.s.clipped_buffers == 0);
        CHECK(l.limiter_on && l.limit_peak_db > 0.0);
        const std::string say = right ? out.clip_normalize() : out.clip_tap();
        const int lowered = out.settings().volume_percent.load();
        std::printf("LIMIT %s: %s\n", right ? "right-click" : "tap", say.c_str());
        CHECK(say.find("limiter had to turn the sound down") != std::string::npos && lowered < 100 && lowered >= 1);
        CHECK(out.live().s.limited_blocks == 0);
        out.close();
    }
}

// CLIP end to end: the loud song clips; a tap lowers the volume and clears the counters; the second play clips less or not at all;
// a hold then raises the volume (never lowers it); changing the buffer while open restarts the sound output and keeps playing.
void test_clip_flow(int attempt = 1)
{
    auto sim = std::make_shared<SimulatedPcmDevice>();
    auto delay = std::make_shared<SystemDelay>();   // gaps are judged as in the song
    delay->begin();
    uint64_t gaps = 0;   // over the whole flow: a volume change and "Reset statistics" start the program's own counter again, so the old check at the end saw the last moment only
    SonivoxLinuxOutput out;
    out.settings().set_limiter_on(false);   // this is the CLIP flow (limiter off); the limiter is on by default now
    out.sink().set_device_factory([sim, delay] { return std::unique_ptr<PcmDevice>(new SharedSim(sim, delay)); });
    CHECK(out.open(0).ok());
    send_song(out, make_song(4.0));
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    const SonivoxLinuxOutput::Live first = out.live();
    gaps += first.underruns;
    CHECK(first.s.clipped_buffers > 0);
    CHECK(first.peak_db > 0.0);                       // the clipped height is estimated: above 0 dB
    const std::string tap = out.clip_tap();
    const int lowered = out.settings().volume_percent.load();
    CHECK(tap.find("Volume lowered to") != std::string::npos && lowered < 100 && lowered >= 1);
    CHECK(out.live().s.clipped_buffers == 0);          // the counters started again
    std::string err;
    gaps += out.live().underruns;
    CHECK(out.set_ahead_ms(80, err));                  // the sound output restarts, the synth keeps its settings
    CHECK(out.sink().running() && out.sink().info().ahead_frames > 1500);
    for (int round = 0; round < 3; ++round) {          // tap until it no longer clips (each tap lowers it by the measured amount)
        send_song(out, make_song(4.0));
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        if (out.live().s.clipped_buffers == 0) break;
        gaps += out.live().underruns;
        out.clip_tap();
    }
    send_song(out, make_song(4.0));
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    CHECK(out.live().peak_db > -60.0);                 // a level has been measured
    gaps += out.live().underruns;
    out.set_volume(out.settings().volume_percent.load());   // the slider's path; any volume change clears every meter statistic
    CHECK(out.live().peak_db < -60.0 && out.live().s.clipped_buffers == 0 && out.live().s.limit_level_milli == 0);
    send_song(out, make_song(4.0));                    // play again so the CLIP hold below has a level to work from
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    const SonivoxLinuxOutput::Live later = out.live();
    gaps += later.underruns;
    CHECK_MSG(later.s.clipped_buffers == 0, "still clipping after taps: %llu, volume %d", (unsigned long long)later.s.clipped_buffers, later.volume_percent);
    const int before = out.settings().volume_percent.load();
    const std::string hold = out.clip_normalize();
    const int after = out.settings().volume_percent.load();
    CHECK(after >= before && after <= 200);
    CHECK(hold.find("Volume raised to") != std::string::npos || hold.find("already near") != std::string::npos);
    // the worst render time starts again with "Reset statistics" and a seek; at 200 % the hold does not promise 0 dB
    CHECK(first.render_worst_percent > 0);
    out.set_volume(200);
    out.send_short(0x001E3C90u);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    bool lower = false;   // the sound goes on, so a block may be measured between the two readings: a few tries (without the reset the figure never falls)
    for (int i = 0; i < 20 && !lower; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const double worst_before = out.live().render_worst_percent;
        gaps += out.live().underruns;
        out.restart_statistics();
        lower = out.live().render_worst_percent < worst_before;
    }
    CHECK(lower);
    out.send_short(0x001E3C90u);   // the highest level started again too, so the note is played once more
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const double one_note = out.live().peak_db;
    const std::string top = out.clip_normalize();
    CHECK_MSG(one_note < -1.0 && top.find("the highest there is") != std::string::npos && out.settings().volume_percent.load() == 200, "one note at 200 %%: %.1f dB, \"%s\"", one_note, top.c_str());
    std::printf("CLIP flow: first play clipped %llu buffers (peak %.1f dB); tap -> volume %d %%; later play clipped %llu; hold -> volume %d %% (%s)\n",
        (unsigned long long)first.s.clipped_buffers, first.peak_db, lowered, (unsigned long long)later.s.clipped_buffers, after, hold.c_str());
    gaps += out.live().underruns;
    out.close();
    const double held_ms = std::max(delay->thread_ms.load(), delay->all_ms.load());
    if (gaps != 0 && held_ms >= 20.0) {
        std::printf("  CLIP flow: %llu sound gaps not judged: the system held the program up for %.1f ms\n", (unsigned long long)gaps, held_ms);
        if (attempt < 3) { test_clip_flow(attempt + 1); return; }
        ++g_not_run;
        std::printf("NOT RUN: the CLIP flow without sound gaps: the system held the program up three times\n");
        return;
    }
    CHECK_MSG(gaps == 0, "CLIP flow: %llu sound gaps", (unsigned long long)gaps);
}

// What the voice maximum costs in memory, and that the voices can sound. Prints numbers (run with --memory).
long rss_kib()
{
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (!f) return 0;
    long total = 0, res = 0;
    if (std::fscanf(f, "%ld %ld", &total, &res) != 2) res = 0;
    std::fclose(f);
    return res * (sysconf(_SC_PAGESIZE) / 1024);
}

int memory_report()
{
    const long before = rss_kib();
    SonivoxLinuxOutput out;
    out.settings().set_voice_limit(SonivoxLinuxOutput::max_voices());
    out.settings().set_same_key_limit(0);      // its default (2 of one key) and the default Drop oldest events kept the voices far below the maximum
    out.settings().set_evbuf_when_full(0);     // a full buffer refuses, so the loop below renders and sends the note again
    out.settings().set_keep_block_on_time(false);   // all waiting notes start as soon as they can
    android::SonivoxSynth& s = out.synth();
    std::string err;
    s.set_timed_events(false);   // render faster than real time: apply each message at the start of the next buffer
    if (!s.init(err)) { std::printf("init failed: %s\n", err.c_str()); return 1; }
    const long after_init = rss_kib();
    std::vector<int16_t> pcm(2 * 2048);
    s.render(pcm.data(), 2048);   // lets the synth apply the voice limit
    const int total = SonivoxLinuxOutput::max_voices();
    for (int ch = 0; ch < 16; ++ch) {   // a sustaining sound (church organ) on every melodic channel, so no note ends by itself
        const uint8_t pc[2] = { static_cast<uint8_t>(0xC0 | ch), 19 };
        s.push(pc, 2);
    }
    s.render(pcm.data(), 128);
    // the keys this sound has: a key outside its ranges starts no voice (11 of the 96 keys used before had
    // none, so 7,425 of 65,535 notes could never sound and the synth looked unable to reach its own maximum)
    std::vector<uint8_t> keys;
    for (int key = 0; key < 128; ++key) {
        const uint8_t on[3] = { 0x90, static_cast<uint8_t>(key), 100 }, quiet[3] = { 0xB0, 120, 0 };
        s.push(on, 3); s.render(pcm.data(), 128); s.render(pcm.data(), 128);
        if (s.stats().voices == 1) keys.push_back(static_cast<uint8_t>(key));
        s.push(quiet, 3);
        for (int k = 0; k < 2000 && (k < 2 || s.stats().voices != 0); ++k) s.render(pcm.data(), 128);
        if (s.stats().voices != 0) { std::printf("NOT MEASURED: key %d goes on sounding\n", key); s.shutdown(); return 2; }
    }
    if (keys.empty()) { std::printf("NOT MEASURED: no key sounds\n"); s.shutdown(); return 2; }
    std::printf("MEMORY keys with a sound: %d, from %d to %d\n", static_cast<int>(keys.size()), keys.front(), keys.back());
    for (int i = 0; i < total; ++i) {
        const int ch = (i % 15 >= 9) ? (i % 15) + 1 : (i % 15);   // channels 0-8 and 10-15 (9 is the drum channel)
        const uint8_t on[3] = { static_cast<uint8_t>(0x90 | ch), keys[static_cast<size_t>(i / 15) % keys.size()], static_cast<uint8_t>(40 + (i % 60)) };
        while (!s.push(on, 3)) s.render(pcm.data(), 128);   // the queue is 64 KiB: drain it while filling
    }
    for (int k = 0; k < 100000 && (s.stats().evbuf.fill != 0 || s.pending_bytes() != 0); ++k) s.render(pcm.data(), 128);   // until every note has started; most still waited here
    for (int k = 0; k < 40; ++k) s.render(pcm.data(), 128);
    const android::SynthStats st = s.stats();
    {   // the cost of keeping that many voices sounding: render time of 128-frame blocks against the 5.8 ms they last
        const double t0 = seconds_now();
        const int blocks = 100;
        double b0 = t0, fastest = 1e30;   // the fastest block too: a busy PC raises the mean, hardly this one
        for (int k = 0; k < blocks; ++k) { s.render(pcm.data(), 128); const double b1 = seconds_now(); fastest = std::min(fastest, b1 - b0); b0 = b1; }
        std::printf("MEMORY fastest block: %.2f ms\n", 1000.0 * fastest);
        const double ms = 1000.0 * (seconds_now() - t0) / blocks;
        std::printf("MEMORY render time with %u voices sounding: %.2f ms per 5.80 ms block (%.0f %% of real time, one core)\n", s.stats().voices, ms, 100.0 * ms / 5.805);
    }
    const long after_notes = rss_kib();
    std::printf("MEMORY max_voices=%d pointer_bytes=%d\n", total, static_cast<int>(sizeof(void*)));
    std::printf("MEMORY after init: %.2f MiB resident (%.0f bytes per allowed voice)\n", (after_init - before) / 1024.0, 1024.0 * (after_init - before) / total);
    std::printf("MEMORY after %d note-ons and 40 blocks: voices sounding %u (limit %u, most %u, stolen %llu, not started %llu); further %.2f MiB resident\n",
        total, st.voices, st.voice_limit, st.peak_voices, (unsigned long long)st.notes_stolen, (unsigned long long)st.notes_dropped, (after_notes - after_init) / 1024.0);
    s.shutdown();
    if (st.voices != static_cast<unsigned>(total)) { std::printf("NOT MEASURED: only %u of %d voices sounded\n", st.voices, total); return 2; }   //
    return 0;
}

// A short phrase through the real default ALSA device (audible).
int smoke()
{
    SonivoxLinuxOutput out;
    const platform::OutputStatus st = out.open(0);
    if (!st.ok()) { std::printf("Could not open the sound output: %s %s\n", st.message.c_str(), st.inner.c_str()); return 1; }
    out.send_short(0x000000C0);
    const int notes[] = { 60, 64, 67, 72, 67, 64, 60 };
    for (int n : notes) {
        out.send_short(0x90 | (n << 8) | (90 << 16));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        out.send_short(0x80 | (n << 8));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    for (const std::string& line : out.statistics().lines) std::printf("%s\n", line.c_str());
    out.close();
    return 0;
}

} // namespace

// Writes the generated song as a standard MIDI file (format 0, 480 ticks per beat, 120 bpm) so the player can be tested with it.
int write_song_file(const char* path, double seconds)
{
    const std::vector<Note> song = make_song(seconds);
    std::vector<uint8_t> track = { 0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20 };   // tempo 500000 us per beat
    long last = 0;
    for (const Note& n : song) {
        const long tick = std::lround(n.t * 960.0);
        long delta = tick - last;
        last = tick;
        uint8_t groups[5];
        int count = 0;
        groups[count++] = delta & 0x7F;
        while ((delta >>= 7) > 0) groups[count++] = static_cast<uint8_t>((delta & 0x7F) | 0x80);
        while (count > 0) track.push_back(groups[--count]);
        track.push_back(n.status);
        track.push_back(n.d1);
        if ((n.status & 0xF0) != 0xC0) track.push_back(n.d2);
    }
    track.insert(track.end(), { 0x00, 0xFF, 0x2F, 0x00 });
    FILE* f = std::fopen(path, "wb");
    if (!f) { std::printf("cannot write %s\n", path); return 1; }
    const uint8_t header[14] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0 };
    bool ok = std::fwrite(header, 1, 14, f) == 14;
    const uint8_t th[8] = { 'M', 'T', 'r', 'k', static_cast<uint8_t>(track.size() >> 24), static_cast<uint8_t>(track.size() >> 16), static_cast<uint8_t>(track.size() >> 8), static_cast<uint8_t>(track.size()) };
    ok = std::fwrite(th, 1, 8, f) == 8 && ok;
    ok = std::fwrite(track.data(), 1, track.size(), f) == track.size() && ok;
    ok = std::fclose(f) == 0 && ok;
    if (!ok) { std::printf("NOT WRITTEN: %s (disk full?)\n", path); return 1; }   //
    std::printf("wrote %s (%zu events, %.0f s)\n", path, song.size(), seconds);
    return 0;
}

// "Mono (faster)" and "16,000 Hz (faster, duller)": the saved keys (-1 automatic = no key, 0, 1), and the synth's
// output in each build (the output is always stereo; a mono build's two channels are equal; sample_rate() follows the build).
template <class Out>
static void svlite_render_checks()
{
    struct Case { int mono, rate; int want_rate; bool want_equal; };
    const Case cases[] = { { 0, 0, android::SonivoxSynth::kSampleRate, false }, { 1, 0, android::SonivoxSynth::kSampleRate, true }, { 0, 1, 16000, false }, { 1, 1, 16000, true } };
    for (const Case& c : cases) {
        Out out;
        out.settings().set_mono(c.mono);
        out.settings().set_rate16k(c.rate);
        android::SonivoxSynth& s = out.synth();
        s.set_time_source([] { return static_cast<uint64_t>(g_now); });
        std::string err;
        CHECK(s.init(err));
        if (!s.is_ready()) { std::printf("Sonivox did not start: %s\n", err.c_str()); return; }
        CHECK_MSG(s.sample_rate() == c.want_rate, "mono %d rate16k %d: sample_rate %d", c.mono, c.rate, s.sample_rate());
        const uint8_t on1[3] = { 0x90, 60, 100 }, on2[3] = { 0x90, 67, 100 }, pan[3] = { 0xB0, 10, 0 };   // pan hard left: a stereo build makes L and R differ
        g_now = 0;
        CHECK(s.push(pan, 3)); CHECK(s.push(on1, 3)); CHECK(s.push(on2, 3));
        const int frames = s.sample_rate() / 50;
        std::vector<int16_t> pcm(static_cast<size_t>(frames) * 2);
        bool differ = false; double energy = 0;
        for (int k = 0; k < 25; ++k) {
            g_now = static_cast<int64_t>(k) * 20000;
            s.render(pcm.data(), frames);
            for (int i = 0; i < frames; ++i) { if (pcm[2 * i] != pcm[2 * i + 1]) differ = true; energy += std::fabs(pcm[2 * i] / 32768.0); }
        }
        CHECK_MSG(energy > 1.0, "mono %d rate16k %d: nothing heard (%.3f)", c.mono, c.rate, energy);
        CHECK_MSG(differ != c.want_equal, "mono %d rate16k %d: channels %s", c.mono, c.rate, differ ? "differ" : "equal");
        const uint8_t off[3] = { 0xB0, 123, 0 };
        s.push(off, 3);
    }
}

template <class Out>
static void svlite_settings_checks()
{
    const int vals[] = { -1, 0, 1 };
    for (int m : vals) for (int r : vals) {
        Out a; a.settings().set_mono(m); a.settings().set_rate16k(r);
        IniFile t; a.save_settings(t);
        Out b; b.load_settings(t);
        CHECK_MSG(b.settings().mono.load() == m && b.settings().rate16k.load() == r, "round trip %d/%d gave %d/%d", m, r, b.settings().mono.load(), b.settings().rate16k.load());
        CHECK(t.get("sonivox.mono") == std::to_string(m));
        CHECK(t.get("sonivox.rate16k") == std::to_string(r));
    }
    IniFile none; Out n; n.settings().set_mono(1); n.settings().set_rate16k(1); n.load_settings(none);
    CHECK(n.settings().mono.load() == -1 && n.settings().rate16k.load() == -1);   // a missing key = automatic
}

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--write-song") return write_song_file(argv[2], argc >= 4 ? std::atof(argv[3]) : 20.0);
    if (argc >= 3 && std::string(argv[1]) == "--song-check") {   // only the song in real time, again and again
        for (int i = 0, n = std::atoi(argv[2]); i < n; ++i) test_song();   // it was called --song and hid the --song [seconds] below
        std::printf("%d checks, %d failures, %d not run\n", g_checks, g_fail, g_not_run);
        return g_fail ? 1 : g_checks == 0 || g_not_run ? 2 : 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--autobuf") { test_automatic_buffer(); std::printf("%d checks, %d failures\n", g_checks, g_fail); return g_fail ? 1 : 0; }   // with made-up gaps
    if (argc >= 2 && std::string(argv[1]) == "--memory") return memory_report();
    if (argc >= 2 && std::string(argv[1]) == "--smoke") return smoke();
    // the slowdown of the event buffer on the real synth; the sound goes to a simulated sound card that takes it
    // at the real rate (MIDIBN_ALSA_PCM unset) or to the ALSA device MIDIBN_ALSA_PCM names.
    //   --evbuf-measure [song seconds, default 2] [cap seconds, default 12] [ctrl-50k|notes-40k|all] [csv file]
    if (argc >= 2 && std::string(argv[1]) == "--evbuf-measure") {
        const double secs = argc >= 3 ? std::atof(argv[2]) : 2.0;
        const double cap = argc >= 4 ? std::atof(argv[3]) : 12.0;
        const std::string only = argc >= 5 && std::string(argv[4]) != "all" ? argv[4] : "";
        FILE* csv = argc >= 6 ? std::fopen(argv[5], "w") : nullptr;
        if (argc >= 6 && !csv) { std::printf("NOT MEASURED: %s cannot be written\n", argv[5]); return 2; }
        const bool simulated = std::getenv("MIDIBN_ALSA_PCM") == nullptr;
        const int rc = evbuf_checks::measure<SonivoxLinuxOutput>(secs, cap, only, csv, [simulated](SonivoxLinuxOutput& o) {
            if (simulated) o.sink().set_device_factory([] { return std::unique_ptr<PcmDevice>(new SimulatedPcmDevice()); });
        });
        if (csv) std::fclose(csv);
        return rc;
    }
    if (argc >= 2 && std::string(argv[1]) == "--song") {
        const double seconds = argc >= 3 ? std::atof(argv[2]) : 20.0;
        const SongResult r = play_song(seconds, true);
        if (!r.opened) { std::printf("The synth could not be opened.\n"); return 1; }
        std::printf("SONG %.0f s: sent %llu messages, received %llu; Dropped %llu, Late messages %llu (worst %.1f ms), Sound gaps %llu, Clipped blocks %u, most voices %u; render time now %.1f %% (worst %.1f %%); heard peak %.2f rms %.3f; ran %.1f s\n",
            seconds, (unsigned long long)r.sent, (unsigned long long)r.received, (unsigned long long)r.dropped, (unsigned long long)r.late, r.worst_late_ms,
            (unsigned long long)r.underruns, r.clipped, r.max_voices, r.render_now, r.render_worst, r.heard_peak, r.heard_rms, r.seconds);
        return (r.dropped == 0 && r.late == 0 && r.underruns == 0 && r.heard_rms > 0.01) ? 0 : 1;
    }
    if (argc >= 2) { std::printf("NOT RUN: unknown option or missing value: %s\n", argv[1]); return 2; }   //
    test_message_conversion();
    group_checks::run();   //
    test_ini();
    test_ini_kept();
    test_sonivox_sim();
    test_sonivox_overflow();
    svlite_settings_checks<SonivoxLinuxOutput>(); svlite_render_checks<SonivoxLinuxOutput>();   //
    std::printf("Sonivox notes never stuck\n"); test_sonivox_notes_never_stuck();   //
    test_sonivox_settings();
    std::printf("Sonivox: Mono chosen during an open on another thread\n"); test_sonivox_speed_during_open();
    test_clip_math();
    test_sink_loop();
    std::printf("Sonivox: the automatic sound buffer\n"); test_automatic_buffer();
    std::printf("Sonivox: held notes and a lost sound device\n"); test_lost_device_notes();
    test_song();
    test_limit_flow();
    test_clip_flow();
    std::printf("live notes skip the song's queue\n");
    live_skip_checks::run<SonivoxLinuxOutput>();
    std::printf("Sonivox: voice count past 255 voices\n");
    voice_count_checks::run<SonivoxLinuxOutput>();   //
    std::printf("event buffer\n");
    evbuf_checks::run_integration_checks<SonivoxLinuxOutput, IniFile>();
    std::printf("stop all sound while sending\n");
    evbuf_checks::stop_all_sound_while_sending<SonivoxLinuxOutput>();
    std::printf("stop all sound silences an idle synth\n");
    evbuf_checks::stop_all_sound_silences_idle<SonivoxLinuxOutput>();
    std::printf("Wait line held at the size\n");
    evbuf_checks::wait_line_held_at_the_size<SonivoxLinuxOutput>();   //
    std::printf("%d checks, %d failures", g_checks, g_fail);
    if (g_not_run) std::printf(", %d not run (the PC was too busy)", g_not_run);
    if (!g_absent.empty()) std::printf("; NOT RUN here: %s", g_absent.c_str());
    std::printf("\n");
    return g_fail ? 1 : g_not_run ? 2 : 0;
}
