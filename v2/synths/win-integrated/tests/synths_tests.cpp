// Offline tests of the two private integrated synths (no window, no sound card needed). Run: midibn-synths-tests [folder with bass.dll]
//   midibn-synths-tests --smoke sonivox|bassmidi   plays a short phrase through the real default playback device (audible).
//
// What is checked: every MIDI message of a simulated session is placed at the same distance from its arrival (constant delay,
// whatever the callback size) and none is lost or hidden: counts of received, played, late, dropped match what was sent.
#include "sonivox_win_output.h"
#include "win_audio_sink.h"   // says which outputs this build has (MIDIBN_HAVE_WASAPI_SINK / MIDIBN_HAVE_WAVEOUT_SINK)
#ifdef MIDIBN_HAVE_WASAPI_SINK
#include "wasapi_sink.h"
#include <memory>
#endif

#include <windows.h>
#include <psapi.h>
#ifdef MIDIBN_HAVE_WASAPI_SINK
#include <audioclient.h>   // the AUDCLNT_E_ codes for the fake stream
#ifndef AUDCLNT_E_RESOURCES_INVALIDATED   // not in the XP builds' Windows 7.1 SDK (value from the Windows 10 SDK)
#define AUDCLNT_E_RESOURCES_INVALIDATED MAKE_HRESULT(SEVERITY_ERROR, FACILITY_AUDCLNT, 0x026)
#endif
#endif
#include "sfz_to_sf2.h"   // the damaged-input test
#include "flac_test_writer.h"   // FLAC files made here for the render comparison
#include "sf2_to_dls.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <chrono>

using namespace midibn;
using namespace midibn::synths;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)
#define CHECK_MSG(cond, ...) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL line %d: %s -- ", __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static int64_t g_now = 0;   // the simulated clock, microseconds
// the parts that could not run here; the last line names them, so a PASS never hides them.
static std::string g_not_run;
static void not_run(const char* part) { if (!g_not_run.empty()) g_not_run += "; "; g_not_run += part; }

// how long the PC kept this program waiting. A thread sleeps 2 ms at a time and adds up what a sleep lasts beyond 20 ms (an
// ordinary sleep ends within one 15.6 ms tick). A time limit below is lengthened by the delays measured meanwhile, so a busy or stopped PC
// does not fail it; a slow program does, because its own slowness does not delay this thread.
class SystemDelays {
public:
    static long long total_ms() { static SystemDelays one; const long long late = now() - one.since_.load() - 20; return one.lost_.load() + (late > 0 ? late : 0); }
private:
    static long long now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    SystemDelays() : since_(now())
    {
        std::thread([this] {   // ends with the program
            while (true) {
                Sleep(2);
                const long long t = now(), late = t - since_.load() - 20;
                if (late > 0) lost_ += late;
                since_ = t;
            }
        }).detach();
    }
    std::atomic<long long> since_, lost_{0};
};
struct Allow {   // Allow a; ... CHECK(ms < a(300))
    long long at = SystemDelays::total_ms();
    long long operator()(long long limit) const
    {
        const long long more = SystemDelays::total_ms() - at;
        if (more > 0) std::printf("  (the PC held this program up for %lld ms: the limit of %lld ms is lengthened by that)\n", more, limit);
        return limit + more;
    }
};

// tests that write files of fixed names in %TEMP% take turns with another run of this program.
struct TempFilesTurn {
    HANDLE m = CreateMutexW(nullptr, FALSE, L"Local\\midibn-synths-tests-temp-files");
    bool got = false;
    TempFilesTurn() { const DWORD w = m ? WaitForSingleObject(m, 300000) : WAIT_FAILED; got = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED; CHECK_MSG(got, "another run kept the temporary files for 5 minutes"); }
    ~TempFilesTurn() { if (got) ReleaseMutex(m); if (m) CloseHandle(m); }
};

#include "../../../tests/synth_event_stage_checks.h"   // needs CHECK / CHECK_MSG above
#include "../../../tests/live_skip_checks.h"          // needs CHECK / CHECK_MSG above
#include "../../../tests/synth_group_checks.h"        // needs CHECK above
#include "../../../tests/voice_count_checks.h"        // needs CHECK / CHECK_MSG above
using midibn::output::WhenFull;
using midibn::output::EventThreadMode;

namespace {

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
    bool released = false;   // refuse as a sender released by Stop/Pause would be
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
    r.send_short(0x000040B0 | (64 << 8));   // CC 64 = 64 ... packed: status B0, data1 0x40, data2 0
    r.send_short(0x00000000);   // not a message: ignored
    CHECK(r.got.size() == 3);
    CHECK(r.got.size() >= 2 && r.got[1].size() == 2 && r.got[1][0] == 0xC1);
    CHECK(r.got.size() >= 1 && r.got[0].size() == 3 && r.got[0][1] == 60 && r.got[0][2] == 127);
    // SysEx in two fragments becomes one message.
    const uint8_t a[] = { 0xF0, 0x7E, 0x7F, 0x09 }, b2[] = { 0x01, 0xF7 };
    output::SystemExclusiveEvent e1, e2;
    e1.status = 0xF0; e1.data = a; e1.length = 4;
    e2.status = 0xF7; e2.data = b2; e2.length = 2;
    r.send_long(e1);
    CHECK(r.got.size() == 3);
    r.send_long(e2);
    CHECK(r.got.size() == 4 && r.got.back().size() == 6 && r.got.back().front() == 0xF0 && r.got.back().back() == 0xF7);
    // A refused message is counted, not hidden.
    r.accept = false;
    const uint64_t before = r.messages_dropped();
    r.send_short(0x007F3C90);
    CHECK(r.messages_dropped() == before + 1);
    CHECK(r.messages_in() == 5);   // 3 short + 1 SysEx + the refused one; the empty message is not counted
    // panic sends 48 messages; reset discards queued ones.
    r.accept = true;
    r.got.clear();
    r.panic();
    CHECK(r.got.size() == 48);
    r.reset();
    CHECK(r.got.empty());
    {   // an array of the player's send group is delivered, counted and refused as its messages are one by one
        CHECK(r.takes_short_groups());
        const uint32_t words[5] = { 0x007F3C90, 0x00003C80, 0x000005C0, 0x007F4091, 0x00004081 };
        platform::OutputStatus f;
        uint32_t done = 0;
        const uint64_t in0 = r.messages_in(), dr0 = r.messages_dropped();
        CHECK(r.try_send_short_group(words, 5, done, f) && done == 5 && f.ok() && !r.take_refused_on_release());
        CHECK(r.got.size() == 5 && r.messages_in() == in0 + 5 && r.messages_dropped() == dr0);
        r.released = true;   // Stop released the sender: the call stops at the first message, marked refused, nothing counted
        done = 0;
        CHECK(r.try_send_short_group(words, 5, done, f) && done == 1 && r.take_refused_on_release());
        CHECK(r.got.size() == 5 && r.messages_in() == in0 + 5 && r.messages_dropped() == dr0);
        r.released = false;
        r.got.clear();
    }
    // a message refused because Stop or Pause released the sender is neither received nor dropped (the player
    // sends it again in Wait mode), and a System Exclusive message split over two events whose LAST fragment was refused that way
    // is complete when that fragment is sent again (without a reset: a Wait-mode restart on the same output keeps the synth's state).
    const uint64_t inBefore = r.messages_in(), droppedBefore = r.messages_dropped();
    r.released = true;
    r.send_short(0x007F3C90);
    CHECK(r.take_refused_on_release());
    CHECK(r.messages_in() == inBefore && r.messages_dropped() == droppedBefore);
    r.released = false;
    r.send_long(e1);
    r.released = true;
    r.send_long(e2);
    CHECK(r.take_refused_on_release() && r.got.empty());
    CHECK(r.messages_in() == inBefore && r.messages_dropped() == droppedBefore);
    r.released = false;
    r.send_long(e2);   // the player sends the refused last fragment again
    CHECK(r.got.size() == 1 && r.got.back().size() == 6 && r.got.back().front() == 0xF0 && r.got.back().back() == 0xF7);
    CHECK(r.messages_in() == inBefore + 1 && r.messages_dropped() == droppedBefore);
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
    TempFilesTurn turn;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring path = std::wstring(tmp) + L"midibn-synths-test.ini";
    IniFile ini;
    ini.set("a", "1"); ini.set_int("b", 22); ini.set("c", "x=y z");
    CHECK(ini.save(path));
    IniFile back;
    CHECK(back.load(path));
    CHECK(back.get("a") == "1" && back.get_int("b", 0, 0, 100) == 22 && back.get("c") == "x=y z");
    CHECK(back.get_int("missing", 7, 0, 9) == 7 && back.get_int("b", 0, 0, 5) == 5);
    DeleteFileW(path.c_str());
}

// First frame (index into `left`) at or after `from` where |sample| > threshold, or -1.
long first_sound(const std::vector<float>& left, size_t from, size_t to, float threshold)
{
    for (size_t i = from; i < to && i < left.size(); ++i) if (std::fabs(left[i]) > threshold) return static_cast<long>(i);
    return -1;
}

struct Spread { double min_ms = 1e9, max_ms = -1e9, mean_ms = 0; int n = 0; double spread() const { return max_ms - min_ms; } };

// ---------------------------------------------------------------- Sonivox
void test_sonivox_sim()
{
    SonivoxWinOutput out;
    android::SonivoxSynth& s = out.synth();
    s.set_time_source([] { return static_cast<uint64_t>(g_now); });
    std::string err;
    CHECK(s.init(err));
    std::fprintf(stderr, "init done\n");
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
        // messages that arrive in the interval before this callback
        if (k > 0 && k % spacing_cb == 1 && static_cast<int>(arrival_us.size()) < notes) {
            const int64_t a = t_prev + static_cast<int64_t>(rng() % 19000);   // anywhere inside the 20 ms
            g_now = a;
            const uint8_t on[3] = { 0x90, 60, 100 };
            CHECK(s.push(on, 3));
            pushed_bytes += 3;
            arrival_us.push_back(a);
            const uint8_t off[3] = { 0x80, 60, 0 };
            g_now = a + 100000;   // note off 100 ms later: arrives in a later interval; pushed at the callback after it
            (void)off;
        } else if (k > 0 && (k % spacing_cb == 7)) {
            g_now = t_prev + 500;
            const uint8_t off[3] = { 0xB0, 120, 0 };   // all sound off: silence before the next note, so the next onset is clean
            CHECK(s.push(off, 3));
            pushed_bytes += 3;
        }
        g_now = static_cast<int64_t>(k) * 20000;
        if (k < 2) std::fprintf(stderr, "render %d\n", k);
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

// the automatic voice limit inside the engine, on a forced load (set_load_override: no dependence on the machine's speed).
// Off: no step is taken and the user's limit is in force. On: an overrun lowers the limit in force, calm raises it back to the
// user's limit (never above), a Stop/jump/new song (the panic marker) starts again from the user's limit, off restores it at once.
void sonivox_auto_voice_engine()
{
    android::SonivoxSynth s;
    s.set_timed_events(false);
    s.settings().set_evbuf_same_thread(true);
    std::string err;
    CHECK(s.init(err));
    s.settings().set_voice_limit(64);
    std::vector<int16_t> pcm(2 * 256);
    std::vector<uint8_t> bytes = {0xC0, 19};   // an organ: the notes sound as long as they are held
    for (int n = 30; n < 70; ++n) { bytes.push_back(0x90); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
    s.push(bytes.data(), bytes.size());
    s.set_load_override(1.5);   // overloaded
    for (int i = 0; i < 10; ++i) s.render(pcm.data(), 256);
    CHECK(s.auto_cap_steps_for_test() == 0 && s.stats().voice_limit == 64 && s.stats().voices >= 30 && !s.stats().auto_voices_on);   // off
    s.settings().set_auto_voices(true);
    for (int i = 0; i < 3; ++i) s.render(pcm.data(), 256);
    CHECK(s.auto_cap_steps_for_test() == 3 && s.stats().voice_limit == 64);   // 17 ms behind: not yet
    for (int i = 0; i < 6; ++i) s.render(pcm.data(), 256);   // the 5th call is over 24 ms behind; the limit is put in force at the start of the next call
    const android::SynthStats low = s.stats();
    std::printf("  automatic voice limit, forced overload: limit in force %u, voices %u, lowered %llu times\n", low.voice_limit, low.voices,
        (unsigned long long)low.auto_voice_lowered);
    CHECK(low.auto_voices_on && low.voice_limit >= 4 && low.voice_limit < 40 && low.auto_voice_lowered == 1);
    for (int i = 0; i < 60; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit == 4);   // never under the floor
    s.set_load_override(0.1);          // headroom: raised step by step, back to the user's limit and never above
    for (int i = 0; i < 40; ++i) s.render(pcm.data(), 256);
    const uint32_t rising = s.stats().voice_limit;
    CHECK(rising > 4 && rising < 64);
    for (int i = 0; i < 3000; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit == 64);
    s.set_load_override(1.5);
    for (int i = 0; i < 14; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit < 64);
    s.set_load_override(0.7);          // hold: only the reset can bring the limit back now
    s.discard_pending();                // the Android route's Stop / jump / new song: a reset, then the panic as plain messages
    for (int i = 0; i < 3; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit == 64);
    s.set_load_override(1.5);
    for (int i = 0; i < 14; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit < 64);
    s.set_load_override(0.7);
    s.silence_all_channels_for_test();  // the Stop / jump / new song marker
    for (int i = 0; i < 3; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit == 64);
    s.set_load_override(1.5);
    for (int i = 0; i < 5; ++i) s.render(pcm.data(), 256);   // (no voices sound now: nothing is lowered)
    s.settings().set_auto_voices(false);
    const uint64_t steps = s.auto_cap_steps_for_test();
    for (int i = 0; i < 5; ++i) s.render(pcm.data(), 256);
    CHECK(s.stats().voice_limit == 64 && s.auto_cap_steps_for_test() == steps);   // off: the user's limit, no step
    s.shutdown();
}

// (project decision of 12-13): calls of
// one Sonivox block (128 frames, 5.8 ms: what the Android AAudio sink asks for) at 20 % load with one slow call in 16 (300 %: a
// 17 ms wait of the sound thread) average about 37 %, which Sonivox keeps up with easily. The automatic voice limit must then shed
// nothing, and the sound with the limit on must be the same, sample for sample, as with it off.
static std::vector<int16_t> sonivox_auto_low_load_run(bool auto_on, android::SynthStats& st)
{
    android::SonivoxSynth s;
    s.set_timed_events(false);
    s.settings().set_evbuf_same_thread(true);
    s.settings().set_overload_relief_on(false);   // the other feature ("Keep up under heavy load") is not under test
    std::string err;
    CHECK(s.init(err));
    s.settings().set_voice_limit(64);
    s.settings().set_auto_voices(auto_on);
    std::vector<uint8_t> bytes = {0xC0, 19};   // an organ: the notes sound as long as they are held
    for (int n = 30; n < 70; ++n) { bytes.push_back(0x90); bytes.push_back(static_cast<uint8_t>(n)); bytes.push_back(100); }
    s.push(bytes.data(), bytes.size());
    const int calls = 800, frames = 128;
    std::vector<int16_t> all(static_cast<size_t>(calls) * frames * 2);
    for (int i = 0; i < calls; ++i) {
        s.set_load_override(i % 16 == 15 ? 3.0 : 0.2);
        s.render(all.data() + static_cast<size_t>(i) * frames * 2, frames);
        if (i == 400) {   // new notes on top while the first ones still sound
            std::vector<uint8_t> more;
            for (int n = 72; n < 84; ++n) { more.push_back(0x90); more.push_back(static_cast<uint8_t>(n)); more.push_back(90); }
            s.push(more.data(), more.size());
        }
    }
    st = s.stats();
    s.shutdown();
    return all;
}

void sonivox_auto_voice_low_load()
{
    android::SynthStats off, on;
    const std::vector<int16_t> a = sonivox_auto_low_load_run(false, off);
    const std::vector<int16_t> b = sonivox_auto_low_load_run(true, on);
    size_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) ++diff;
    std::printf("  automatic voice limit at low load (20 %%, one 300 %% call in 16): lowered %llu times, limit in force %u of 64, voices %u (off: %u), samples different %zu\n",
        (unsigned long long)on.auto_voice_lowered, on.voice_limit, on.voices, off.voices, diff);
    CHECK(on.auto_voices_on && on.auto_voice_lowered == 0 && on.voice_limit == 64);
    CHECK(off.voices >= 40 && on.voices == off.voices);
    CHECK(diff == 0);
}

// (project decision of 12-13): timed events, a dense song (20 note-on/off pairs a callback), a
// 300 ms stall of the sound thread while the song keeps coming, the event buffer's size 64. With the catch-up (25 %) the messages it
// moves later on purpose are not overdue: no "When full" rule may drop them, and every callback while it catches up plays notes.
struct SvCatchRun { uint64_t dropped = 0, rendered = 0, pushed = 0; int silent_callbacks = 0, catchup_callbacks = 0; int64_t lag_peak_us = 0, lag_end_us = 0; uint64_t hash = 1469598103934665603ull; };
static SvCatchRun sonivox_catchup_stall_run(int when_full, int catch_pct, int late_ms, std::vector<uint8_t>* tap_out = nullptr)
{
    SvCatchRun r;
    android::SonivoxSynth s;
    s.set_time_source([] { return static_cast<uint64_t>(g_now); });
    s.set_timed_events(true);
    s.set_handover_time_limit(false);   // the hand-over time limit reads the real clock; the size rule is under test here
    s.settings().set_queue_messages(64);
    s.settings().set_evbuf_size(5000);
    s.settings().set_evbuf_when_full(when_full);
    s.settings().set_evbuf_intake(1);
    s.settings().set_late_drop_ms(late_ms);
    s.settings().set_smooth_catchup(catch_pct, android::SynthSettings::kSmoothMaxMsDefault);
    std::vector<uint8_t> tap;
    s.set_render_tap_for_test(&tap);
    std::string err;
    CHECK(s.init(err));
    s.set_event_delay_frames(256);
    std::vector<int16_t> pcm(256 * 2);
    g_now = 5000000;
    s.render(pcm.data(), 256);   // callback 0 anchors the audio clock
    int key = 0;
    auto song = [&](int64_t interval_us) {   // 20 pairs spread over the interval before the next callback, as a player sends them
        for (int i = 0; i < 20; ++i) {
            g_now += interval_us / 20;
            const uint8_t k = static_cast<uint8_t>(36 + key++ % 48);
            const uint8_t on[3] = {0x90, k, 100}, off[3] = {0x80, k, 0};
            CHECK(s.push(on, 3)); CHECK(s.push(off, 3));
            r.pushed += 6;
        }
    };
    auto note_ons = [&](size_t from) { int n = 0; for (size_t i = from; i + 2 < tap.size(); i += 3) if ((tap[i] & 0xF0) == 0x90 && tap[i + 2] != 0) ++n; return n; };
    for (int k = 0; k < 20; ++k) { song(11610); s.render(pcm.data(), 256); }
    for (int k = 0; k < 26; ++k) song(11610);   // the stall: about 300 ms of song arrives, the sound thread does not run
    for (int k = 0; k < 200; ++k) {
        song(11610);
        const size_t before = tap.size();
        s.render(pcm.data(), 256);
        for (int16_t v : pcm) r.hash = (r.hash ^ static_cast<uint16_t>(v)) * 1099511628211ull;   // the sound, for the render comparison
        if (s.smooth_lag().lag_us > 0) ++r.catchup_callbacks;
        if (k < 120 && note_ons(before) == 0) ++r.silent_callbacks;   // during the catch-up (300 ms at 25 %: about 1.2 s = 103 callbacks)
    }
    for (int k = 0; k < 10; ++k) { g_now += 11610; s.render(pcm.data(), 256); }   // the end of the song: everything due plays
    const android::SynthStats st = s.stats();
    r.dropped = st.queue_dropped() + st.evbuf.dropped;
    r.rendered = st.bytes_rendered;
    r.lag_peak_us = s.smooth_lag().lag_peak_us;
    r.lag_end_us = s.smooth_lag().lag_us;
    for (uint8_t b : tap) r.hash = (r.hash ^ b) * 1099511628211ull;   // and every byte handed to Sonivox
    s.shutdown();
    if (tap_out) *tap_out = tap;
    return r;
}
void sonivox_catchup_keeps_playing()
{
    static const char* names[] = {"Drop newest", "Wait", "Drop oldest events", "Drop but keep note-offs", "Drop oldest notes"};
    for (int mode = 0; mode < 5; ++mode) {
        const SvCatchRun r = sonivox_catchup_stall_run(mode, 25, 0);
        std::printf("  catch-up 25 %%, 300 ms stall, size 64, %s: dropped %llu, rendered %llu of %llu bytes, silent callbacks %d, lag peak %lld us, callbacks catching up %d\n",
            names[mode], (unsigned long long)r.dropped, (unsigned long long)r.rendered, (unsigned long long)r.pushed, r.silent_callbacks,
            (long long)r.lag_peak_us, r.catchup_callbacks);
        CHECK(r.lag_peak_us >= 250000 && r.catchup_callbacks >= 60);   // the catch-up did work
        CHECK(r.dropped == 0 && r.rendered == r.pushed);              // nothing it moved later was dropped as overdue
        CHECK(r.silent_callbacks == 0);                               // notes kept sounding while it caught up
        CHECK(r.lag_end_us == 0);                                     // and it got back on time
    }
    {   // the lateness limit (prototype, off by default) measures against the moved place too: 100 ms, Drop newest
        const SvCatchRun r = sonivox_catchup_stall_run(0, 25, 100);
        std::printf("  catch-up 25 %% with the lateness limit 100 ms: dropped %llu, silent callbacks %d\n", (unsigned long long)r.dropped, r.silent_callbacks);
        CHECK(r.dropped == 0 && r.silent_callbacks == 0);
    }
    {   // catch-up off: the rules work as before (the excess over the size is dropped; Wait keeps everything)
        const SvCatchRun d = sonivox_catchup_stall_run(0, 0, 0), w = sonivox_catchup_stall_run(1, 0, 0);
        std::printf("  catch-up off, 300 ms stall: Drop newest dropped %llu; Wait dropped %llu\n", (unsigned long long)d.dropped, (unsigned long long)w.dropped);
        CHECK(d.dropped > 0 && d.lag_peak_us == 0 && w.dropped == 0 && w.rendered == w.pushed);
    }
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
    {   // a sound that fades by itself would leave 0 voices whatever the rule does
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
    for (int ms = 0; ms < 30000 && !done.load() && (whenFull == 1 ? s.stats().evbuf.fill < 4095 : s.stats().evbuf.refused() == 0); ++ms) Sleep(1);
    if (whenFull == 1) Sleep(100);   // the sender reaches the wait
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (!done.load() && std::chrono::steady_clock::now() < until) s.render(pcm.data(), 128);
    if (!done.load()) {   // nothing would let the sender go: say so instead of hanging
        std::printf("FAIL: the flood was not taken within 120 s (when full %d, box %d)\n", whenFull, box ? 1 : 0);
        std::fflush(stdout); TerminateProcess(GetCurrentProcess(), 1);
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
            CHECK_MSG(st.peak_voices > 1, "%s: the flood's notes sounded (most at once %u)", r.name, st.peak_voices);
            CHECK_MSG(r.code == 1 ? dropped == 0 && st.evbuf.waited > 0 : dropped > 0, "%s: the event buffer was full (dropped %llu, waited %llu)", r.name, dropped, (unsigned long long)st.evbuf.waited);
            CHECK_MSG(left == 0, "%s (box %s): %u voices stuck", r.name, box ? "on" : "off", left);
        }
    }
}

// the player's "Reset statistics" (reset_counters) clears the event buffer's counts too, so the page's Dropped total,
// which is built from them, reads 0 again (DECIDED 11-02 "Reset statistics clears the synth counters").
void test_sonivox_reset_clears_dropped()
{
    SonivoxWinOutput a;
    a.set_event_buffer(evbuf_checks::make(4, WhenFull::Drop, EventThreadMode::SameAsAudio));
    std::string err;
    CHECK(a.open_offline(err));
    for (int i = 0; i < 20; ++i) a.send_short(evbuf_checks::note_on(i));   // nothing renders: the 4-slot buffer refuses the rest
    SonivoxWinOutput::Live l = a.live();
    CHECK_MSG(l.dropped > 0 && l.dropped == l.dropped_evbuf, "dropped %llu", (unsigned long long)l.dropped);
    a.reset_counters();
    l = a.live();
    CHECK_MSG(l.dropped == 0 && l.event_buffer.refused() == 0, "after the reset: dropped %llu", (unsigned long long)l.dropped);
    a.close();
}

// the player's own path for "Voice cutting" end to end, offline. A settings text with sonivox.steal_rule=N (what
// --synth-set puts into the settings, 9x trial 21) is read by SonivoxWinOutput::load_settings, the synth plays the same stealing stream, and
// the audio differs between rule 0 (Least audible) and rule 1 (Sonivox original). Also: the same text twice gives the same audio, and no key
// gives the audio of rule 0. "Cheaper voice cutting when behind" is off so the audio does not depend on the machine's speed.
static uint32_t steal_ini_run(const char* rule_text)
{
    IniFile ini;
    ini.set("sonivox.voices", "4");
    ini.set("sonivox.burst_cheap_steal", "0");
    if (rule_text) ini.set("sonivox.steal_rule", rule_text);
    SonivoxWinOutput a;
    a.load_settings(ini);
    a.set_event_buffer(evbuf_checks::make(4096, WhenFull::Drop, EventThreadMode::SameAsAudio));
    a.synth().set_timed_events(false);   // notes play when handed over (the render here is not in real time)
    std::string err;
    CHECK(a.open_offline(err));
    uint32_t rng = 777;
    auto next = [&rng]() { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    std::vector<uint32_t> offs[200];
    uint32_t hash = 2166136261u;
    int peak = 0;
    std::vector<int16_t> out(256 * 2);
    for (int b = 0; b < 160; ++b) {
        if (b == 0) for (uint32_t ch = 0; ch < 3; ++ch) a.send_short(0xC0u | ch | ((ch * 20) << 8));
        for (uint32_t m : offs[b]) a.send_short(m);
        if (b < 100)
            for (int k = 0; k < 2; ++k) {
                const uint32_t ch = next() % 3, note = 36 + next() % 48, vel = 20 + next() % 100;
                a.send_short(0x90u | ch | (note << 8) | (vel << 16));
                if (next() % 3 != 0) offs[b + 8 + next() % 12].push_back(0x80u | ch | (note << 8));
            }
        a.render_offline(out.data(), 256);
        for (size_t k = 0; k < out.size(); ++k) { hash ^= static_cast<uint16_t>(out[k]); hash *= 16777619u; peak = std::max<int>(peak, std::abs(out[k])); }
    }
    a.close();
    CHECK(peak > 1000);   // the stream made sound (a silent run would make every rule look the same)
    return hash;
}

void test_sonivox_steal_rule_from_settings_text()
{
    const uint32_t r0 = steal_ini_run("0"), r1 = steal_ini_run("1"), r1b = steal_ini_run("1"), none = steal_ini_run(nullptr);
    std::printf("  steal rule from the settings text: rule 0 %08x, rule 1 %08x, rule 1 again %08x, no key %08x\n", r0, r1, r1b, none);
    CHECK(r1 == r1b);   // the same text, the same audio (the run is repeatable)
    CHECK(none == r0);  // no key = Least audible
    CHECK(r0 != r1);    // the setting changes the cutting
}

// (SYN-E): "Reset all settings" puts every tuning setting back to the value a fresh output starts with and keeps the bank choice.
void test_sonivox_reset_settings()
{
    SonivoxWinOutput a;
    a.settings().set_volume_percent(63);
    a.settings().set_voice_limit(1000);
    a.settings().set_reverb_on(true);
    a.settings().set_reverb_preset(2);
    a.settings().set_reverb_amount(30);
    a.settings().set_limiter_on(false);   // on is the default
    std::string err;
    a.set_ahead_ms(100, err);
    a.set_delay_ms(30, err);
    a.set_keep_up(false, err);
    a.settings().set_stop_cut(false);   // Reset puts Cut at once back
    a.settings().set_same_key_limit(5); // Reset puts no limit back
    a.set_queue_messages(5000);
    {   // "Keep each audio block on time" reaches the synth itself (the page, the start and Reset), and is saved
        CHECK(a.settings().keep_block_on_time == output::kKeepBlockOnTimeDefault);   // the default
        auto kb = a.event_buffer();
        kb.when_full = WhenFull::Wait;
        kb.keep_block_on_time = true;
        a.set_event_buffer(kb);
        CHECK(a.settings().keep_block_on_time);
        IniFile saved;
        a.save_settings(saved);
        CHECK(saved.get("sonivox.event_buffer_keep_block") == "1");
        SonivoxWinOutput b;
        b.load_settings(saved);
        CHECK(b.event_buffer().keep_block_on_time && b.settings().keep_block_on_time);   // at the start, from the saved file
        kb.keep_block_on_time = false;   // an "off" is saved as 0 and stays off whatever the default
        a.set_event_buffer(kb);
        IniFile off;
        a.save_settings(off);
        CHECK(off.get("sonivox.event_buffer_keep_block") == "0");
        SonivoxWinOutput c;
        c.load_settings(off);
        CHECK(!c.event_buffer().keep_block_on_time && !c.settings().keep_block_on_time);
    }
    a.set_event_buffer(evbuf_checks::make(64, WhenFull::Drop, EventThreadMode::SameAsAudio));
    {   // Reset puts the default back (also in the synth)
        auto kb = a.event_buffer();
        kb.keep_block_on_time = !output::kKeepBlockOnTimeDefault;
        a.set_event_buffer(kb);
    }
    CHECK(a.select_builtin());
    a.settings().set_cheap_steal_when_behind(false);   // Reset puts it back on
    a.settings().set_steal_rule(2);
    a.set_auto_buffer(true);   //
    IniFile changed;
    a.save_settings(changed);
    CHECK(a.reset_settings(err));
    CHECK(a.settings().cheap_steal_when_behind.load());
    {   // off is saved as 0 and read back; no key = on
        SonivoxWinOutput o; o.settings().set_cheap_steal_when_behind(false); IniFile t; o.save_settings(t); CHECK(t.get("sonivox.burst_cheap_steal") == "0");
        SonivoxWinOutput r; r.load_settings(t); CHECK(!r.settings().cheap_steal_when_behind.load());
        IniFile none; SonivoxWinOutput n; n.load_settings(none); CHECK(n.settings().cheap_steal_when_behind.load());
    }
    {   // "Automatic voice limit": off by default and with no key; on is saved as 1 and read back; Reset turns it off
        IniFile none; SonivoxWinOutput n; n.load_settings(none); CHECK(!n.settings().auto_voices.load());
        IniFile t0; n.save_settings(t0); CHECK(t0.get("sonivox.auto_voices") == "0");
        SonivoxWinOutput o; o.settings().set_auto_voices(true); IniFile t; o.save_settings(t); CHECK(t.get("sonivox.auto_voices") == "1");
        SonivoxWinOutput r; r.load_settings(t); CHECK(r.settings().auto_voices.load());
        std::string e2; CHECK(r.reset_settings(e2)); CHECK(!r.settings().auto_voices.load());
    }
    {   // "Voice cutting": 0 (Least audible) by default and with no key; each choice is saved as its number and read back; Reset puts back 0
        IniFile none; SonivoxWinOutput n; n.load_settings(none); CHECK(n.settings().steal_rule.load() == 0);
        IniFile t0; n.save_settings(t0); CHECK(t0.get("sonivox.steal_rule") == "0");
        for (int rule = 1; rule <= 3; ++rule) {
            SonivoxWinOutput o; o.settings().set_steal_rule(rule); IniFile t; o.save_settings(t); CHECK(t.get("sonivox.steal_rule") == std::to_string(rule));
            SonivoxWinOutput r; r.load_settings(t); CHECK(r.settings().steal_rule.load() == rule);
            std::string e2; CHECK(r.reset_settings(e2)); CHECK(r.settings().steal_rule.load() == 0);
        }
        IniFile bad; bad.set_int("sonivox.steal_rule", 9); SonivoxWinOutput b; b.load_settings(bad); CHECK(b.settings().steal_rule.load() == 3);
    }
    sonivox_auto_voice_engine();
    sonivox_auto_voice_low_load();
    sonivox_catchup_keeps_playing();   //
    CHECK(a.event_buffer().keep_block_on_time == output::kKeepBlockOnTimeDefault && a.settings().keep_block_on_time == output::kKeepBlockOnTimeDefault);   //
    SonivoxWinOutput fresh;
    IniFile x, y;
    a.save_settings(x);
    fresh.save_settings(y);
    static const char* const keys[] = { "sonivox.volume", "sonivox.voices", "sonivox.reverb", "sonivox.reverb_preset", "sonivox.reverb_amount", "sonivox.limiter",
        "sonivox.buffer_ms", "sonivox.auto_buffer", "sonivox.delay_ms", "sonivox.keep_up", "sonivox.stopfade", "sonivox.samekey", "sonivox.burst_cheap_steal", "sonivox.steal_rule", "sonivox.synth_queue_messages", "sonivox.bank_mode", "sonivox.bank_path" };
    for (const char* k : keys) CHECK_MSG(x.get(k) == y.get(k), "%s: %s, a fresh output has %s", k, x.get(k).c_str(), y.get(k).c_str());
    for (const char* k : keys) if (std::strncmp(k, "sonivox.bank_", 13) != 0)   // a key that is not saved, or was never changed, would prove nothing
        CHECK_MSG(!y.get(k).empty() && changed.get(k) != y.get(k), "%s: changed before the reset (it had %s, a fresh output has %s)", k, changed.get(k).c_str(), y.get(k).c_str());
    if (SonivoxWinOutput::windows_gm_available()) {   // the bank choice stays (with the built-in sounds nothing showed it)
        SonivoxWinOutput g; std::string ge;
        CHECK(g.select_windows_gm(ge) && g.reset_settings(ge) && g.bank_mode() == SonivoxWinOutput::kWindowsGm);
    }
    CHECK(a.event_buffer().size == fresh.event_buffer().size && a.event_buffer().when_full == fresh.event_buffer().when_full);
    CHECK(a.keep_up() && a.delay_ms() == 0 && a.ahead_ms() == 40);
}

// The public Windows player's settings: the 65535 voice maximum, the saved keys, the recent banks, the new defaults.
void test_sonivox_public_settings()
{
    TempFilesTurn turn;
    CHECK(SonivoxWinOutput::max_voices() == 65535);   //
    SonivoxWinOutput a;
    CHECK(a.keep_up() && a.delay_ms() == 0 && a.ahead_ms() == 40 && a.settings().voice_limit.load() == 1024);   // defaults (DD-648)
    CHECK(a.settings().stop_cut.load());   // Cut at once by default
    a.settings().set_stop_cut(false);      // Let notes fade out: saved, read back, and the synth's own setting (read at every block)
    CHECK(a.settings().same_key_limit.load() == 0);   // DD-648: no limit by default
    { SonivoxWinOutput o; o.settings().set_same_key_limit(2); IniFile t; o.save_settings(t); SonivoxWinOutput w; w.load_settings(t); CHECK(w.settings().same_key_limit.load() == 2); }   // a saved value stays
    a.settings().set_voice_limit(16384);
    a.settings().set_volume_percent(63);
    a.settings().set_reverb_on(true);
    a.settings().set_reverb_preset(2);
    a.settings().set_limiter_on(true);
    std::string err;
    a.set_ahead_ms(60, err);
    a.set_delay_ms(30, err);
    a.set_keep_up(false, err);
    const std::wstring gm = SonivoxWinOutput::windows_gm_path();
    const bool have_gm = SonivoxWinOutput::windows_gm_available();
    CHECK(have_gm == (GetFileAttributesW(gm.c_str()) != INVALID_FILE_ATTRIBUTES));
    if (have_gm) {
        CHECK(a.select_dls_file(gm, err));
        CHECK(a.recent_banks().size() == 1 && a.recent_banks()[0] == gm);
        CHECK(a.select_dls_file(gm, err));            // the same file again: still one entry
        CHECK(a.recent_banks().size() == 1);
        CHECK(a.bank_mode() == SonivoxWinOutput::kDlsFile);
    }
    {   // the window's bank choice loads on a thread of its own and says when it is done; a file that is
        // not a bank is refused the same way; Sonivox is opened off the window thread while a bank file is chosen
        SonivoxWinOutput b;
        CHECK(!b.open_may_block() && !b.bank_loading());   // built-in sounds: the open stays where it was
        CHECK(!b.begin_bank_load(SonivoxWinOutput::kBuiltIn, std::wstring(), nullptr));   // nothing to load
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        const std::wstring junk = std::wstring(tmp) + L"midibn-winui2-junk.dls";
        HANDLE h = CreateFileW(junk.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD w = 0; if (h != INVALID_HANDLE_VALUE) { WriteFile(h, "not a bank", 10, &w, nullptr); CloseHandle(h); }
        CHECK(b.begin_bank_load(SonivoxWinOutput::kDlsFile, junk, [ev] { SetEvent(ev); }));
        CHECK(WaitForSingleObject(ev, 30000) == WAIT_OBJECT_0);
        SonivoxWinOutput::BankLoadResult r = b.bank_load_result();
        CHECK(!r.ok && r.error == "This file is neither a DLS sound bank (.dls) nor an SF2 soundfont (.sf2)." && r.path == junk);
        CHECK(b.bank_mode() == SonivoxWinOutput::kBuiltIn && b.recent_banks().empty() && !b.open_may_block());
        DeleteFileW(junk.c_str());
        if (have_gm) {
            ResetEvent(ev);
            CHECK(b.begin_bank_load(SonivoxWinOutput::kDlsFile, gm, [ev] { SetEvent(ev); }));
            CHECK(WaitForSingleObject(ev, 30000) == WAIT_OBJECT_0);
            r = b.bank_load_result();
            CHECK(r.ok && r.error.empty() && r.mode == SonivoxWinOutput::kDlsFile);
            CHECK(b.bank_mode() == SonivoxWinOutput::kDlsFile && b.recent_banks().size() == 1 && b.recent_banks()[0] == gm);
            CHECK(b.open_may_block());   // a bank file loads in open(): the player opens Sonivox on a thread of its own
            ResetEvent(ev);
            CHECK(b.begin_bank_load(SonivoxWinOutput::kWindowsGm, std::wstring(), [ev] { SetEvent(ev); }));
            CHECK(WaitForSingleObject(ev, 30000) == WAIT_OBJECT_0);
            CHECK(b.bank_load_result().ok && b.bank_mode() == SonivoxWinOutput::kWindowsGm);
            b.select_builtin();
            CHECK(b.bank_mode() == SonivoxWinOutput::kBuiltIn && !b.open_may_block());
        }
        CloseHandle(ev);
    }
    {   // "Mono", "16,000 Hz" and "Reset all settings" restart the synth (and load the bank again) on the
        // same thread; closed, nothing restarts; a second start while one runs is refused and changes nothing
        SonivoxWinOutput c;
        std::string restart_err;
        const int flip = c.settings().mono_on() ? 0 : 1;
        CHECK(c.begin_speed_change(flip, -1, nullptr) == SonivoxWinOutput::kRestartNotNeeded);   // closed
        CHECK(c.settings().mono.load() == flip && !c.bank_loading());
        CHECK(c.begin_reset(restart_err, nullptr) == SonivoxWinOutput::kRestartNotNeeded && restart_err.empty());
        CHECK(c.settings().mono.load() == -1);   // back to automatic
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        CHECK(c.open_offline(restart_err));
        CHECK(c.begin_speed_change(flip, -1, [ev] { SetEvent(ev); }) == SonivoxWinOutput::kRestartStarted);   // another build: restarts
        CHECK(WaitForSingleObject(ev, 30000) == WAIT_OBJECT_0);
        c.wait_for_job();
        const SonivoxWinOutput::BankLoadResult r = c.bank_load_result();
        CHECK(r.job == SonivoxWinOutput::kSpeedJob && !c.bank_loading() && c.settings().mono.load() == flip);
        // (r.ok depends on a sound device for open(); when it opened, the build that plays is the chosen one)
        CHECK(!r.ok || c.synth().library() == android::SonivoxSynth::library_for(c.settings().mono_on(), c.settings().rate16k_on()));
        CHECK(c.begin_speed_change(flip, -1, nullptr) == SonivoxWinOutput::kRestartNotNeeded);   // the same build again: no restart
        CloseHandle(ev);
    }
    {   // the bank choice takes .dls and .sf2; a file that is neither, or a damaged SF2, is refused with a message naming it
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        const std::wstring junk = std::wstring(tmp) + L"midibn-sf2d-junk.dls", bad_sf2 = std::wstring(tmp) + L"midibn-sf2d-bad.sf2";
        auto write = [](const std::wstring& p, const char* bytes, DWORD n) {
            HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            DWORD w = 0; if (h != INVALID_HANDLE_VALUE) { WriteFile(h, bytes, n, &w, nullptr); CloseHandle(h); }
        };
        write(junk, "this is not a sound bank at all", 31);
        write(bad_sf2, "RIFF\x0c\0\0\0sfbkLIST\0\0\0\0", 20);   // an SF2 header with no sample or preset section
        SonivoxWinOutput c;
        std::string e1, e2;
        CHECK(!c.select_dls_file(junk, e1) && e1 == "This file is neither a DLS sound bank (.dls) nor an SF2 soundfont (.sf2).");
        CHECK(!c.select_dls_file(bad_sf2, e2) && e2.find("SF2") != std::string::npos && e2 != e1);
        CHECK(c.bank_mode() == SonivoxWinOutput::kBuiltIn && c.recent_banks().empty());   // a refused file changes nothing
        DeleteFileW(junk.c_str()); DeleteFileW(bad_sf2.c_str());
        // a small SFZ instrument of our own (samples made here: a looped 16-bit mono sine, a 24-bit stereo saw) loads
        // through the .sfz name; a missing sample is refused naming the file. The folder stays in %TEMP% for midibn-sv-bench renders.
        const std::wstring dir = std::wstring(tmp) + L"midibn-sfz1-test\\";
        CreateDirectoryW(dir.c_str(), nullptr); CreateDirectoryW((dir + L"samples").c_str(), nullptr);
        auto wav = [&](const std::wstring& p, int bits, int ch, int frames, bool loop) {
            std::vector<uint8_t> b; auto u = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) b.push_back((v >> (8 * i)) & 255); };
            const int bps = bits / 8, data = frames * bps * ch;
            b.insert(b.end(), {'R','I','F','F'}); u(4 + 24 + 8 + data + (loop ? 8 + 60 : 0), 4); b.insert(b.end(), {'W','A','V','E','f','m','t',' '});
            u(16, 4); u(1, 2); u(ch, 2); u(22050, 4); u(22050 * bps * ch, 4); u(bps * ch, 2); u(bits, 2);
            b.insert(b.end(), {'d','a','t','a'}); u(data, 4);
            for (int i = 0; i < frames; ++i) for (int c = 0; c < ch; ++c) {
                const double x = loop ? std::sin(2 * 3.14159265358979 * 441.0 * i / 22050.0) : ((i % 50) / 25.0 - 1.0) * (c ? -1 : 1);
                const int32_t v = static_cast<int32_t>(x * 0.5 * ((1 << (bits - 1)) - 1)); u(static_cast<uint32_t>(v), bps);
            }
            if (loop) { b.insert(b.end(), {'s','m','p','l'}); u(60, 4); for (int z = 0; z < 3; ++z) u(0, 4); u(69, 4); for (int z = 0; z < 3; ++z) u(0, 4); u(1, 4); u(0, 4); u(0, 4); u(0, 4); u(0, 4); u(frames - 1, 4); u(0, 4); u(0, 4); }
            write(p, reinterpret_cast<const char*>(b.data()), static_cast<DWORD>(b.size()));
        };
        wav(dir + L"samples\\sine.wav", 16, 1, 2205, true);
        wav(dir + L"samples\\saw st.wav", 24, 2, 2000, false);
        const char* sfz_text =
            "// MIDIBottleneck SFZ test instrument\n#define $VOL -6\n<control> default_path=samples/\n"
            "<global> ampeg_release=0.3 /* block\ncomment */\n<group> volume=$VOL ampeg_attack=0.01 ampeg_sustain=50\n"
            "<region> sample=sine.wav lokey=c3 hikey=b4 pitch_keycenter=a4 tune=-5 pan=-30 cutoff=3000 resonance=3\n"
            "<region> sample=saw st.wav lokey=c5 hikey=127 lovel=1 hivel=90 loop_mode=one_shot transpose=12\n"
            "<region> sample=saw st.wav key=72 lovel=91 trigger=release\n";
        write(dir + L"test.sfz", sfz_text, static_cast<DWORD>(std::strlen(sfz_text)));
        write(dir + L"missing.sfz", "<region> sample=nothere.wav\n", 28);
        std::string e3, e4;
        CHECK(c.select_dls_file(dir + L"test.sfz", e3));
        CHECK(c.bank_mode() == SonivoxWinOutput::kDlsFile && c.recent_banks().size() == 1);
        CHECK(!c.select_dls_file(dir + L"missing.sfz", e4) && e4.find("nothere.wav") != std::string::npos);
        if (!e3.empty() || e4.empty()) std::printf("  sfz messages: '%s' / '%s'\n", e3.c_str(), e4.c_str());
        DeleteFileW((dir + L"missing.sfz").c_str());
        {   // with SOME of its sound files missing it loads and names the first and how many more (a file named by two regions counts once)
            const std::string some = "<control> default_path=samples/\n<region> sample=sine.wav key=60\n<region> sample=no1.wav key=61\n<region> sample=no1.wav key=62\n<region> sample=no2.wav key=63\n";
            write(dir + L"some.sfz", some.data(), static_cast<DWORD>(some.size()));
            { const bool some_loaded = c.select_dls_file(dir + L"some.sfz", e4); CHECK_MSG(some_loaded, "with some missing: %s", e4.c_str()); }
            const std::string says = c.live().note;
            CHECK_MSG(says == "This SFZ names \"no1.wav\" and 1 more sound file, which were not found; their sounds are silent.", "a part missing: '%s'", says.c_str());
            // OGG sounds are left out and said too, alone and beside missing ones
            write(dir + L"samples\\o.ogg", "OggS\0\2\0\0\0\0\0\0\0\0", 14);
            const std::string ogg = "<control> default_path=samples/\n<region> sample=sine.wav key=60\n<region> sample=o.ogg key=61\n<region> sample=o.ogg key=62\n";
            const char* ogg_says = "1 of the sound files this SFZ names is an OGG file, which the built-in synthesizer cannot read yet; its sounds are silent.";
            write(dir + L"some.sfz", ogg.data(), static_cast<DWORD>(ogg.size()));
            CHECK(c.select_dls_file(dir + L"some.sfz", e4));
            CHECK_MSG(c.live().note == ogg_says, "an OGG sound: '%s'", c.live().note.c_str());
            const std::string both = some + "<region> sample=o.ogg key=64\n";
            write(dir + L"some.sfz", both.data(), static_cast<DWORD>(both.size()));
            CHECK(c.select_dls_file(dir + L"some.sfz", e4));
            CHECK_MSG(c.live().note == says + " " + ogg_says, "missing and OGG: '%s'", c.live().note.c_str());
            {   // one missing file; several OGG files; a file that is there and that another program holds
                const auto note_of = [&](const std::string& more) {
                    const std::string t = "<control> default_path=samples/\n<region> sample=sine.wav key=60\n" + more;
                    write(dir + L"some.sfz", t.data(), static_cast<DWORD>(t.size()));
                    CHECK(c.select_dls_file(dir + L"some.sfz", e4)); return c.live().note; };
                std::string n1 = note_of("<region> sample=drums\\no1.wav key=61\n");
                CHECK_MSG(n1 == "This SFZ names the sound file \"no1.wav\", which was not found; its sounds are silent.", "one missing: '%s'", n1.c_str());
                write(dir + L"samples\\p.ogg", "OggS\0\2\0\0\0\0\0\0\0\0", 14);
                n1 = note_of("<region> sample=o.ogg key=61\n<region> sample=p.ogg key=62\n");
                CHECK_MSG(n1 == "2 of the sound files this SFZ names are OGG files, which the built-in synthesizer cannot read yet; their sounds are silent.", "two OGG sounds: '%s'", n1.c_str());
                DeleteFileW((dir + L"samples\\p.ogg").c_str());
                HANDLE held = CreateFileW((dir + L"samples\\saw st.wav").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                CHECK(held != INVALID_HANDLE_VALUE);
                n1 = note_of("<region> sample=saw st.wav key=61\n");
                CloseHandle(held);
                CHECK_MSG(n1 == "This SFZ names the sound file \"saw st.wav\", which could not be read; its sounds are silent.", "one held: '%s'", n1.c_str());
                // files that open and hold no sound we can read: a WAV that ends early, a text file named .wav, a damaged FLAC
                write(dir + L"samples\\bad.wav", "RIFF\x24\0\0\0WAVEfmt ", 16);
                write(dir + L"samples\\text.wav", "this is no sound file", 21);
                write(dir + L"samples\\bad.flac", "fLaC\0\0\0\0\0\0\0\0", 12);
                wav(dir + L"samples\\none.wav", 16, 1, 0, false);
                const auto same = [&](const char* what, const std::string& regions, const std::string& want) { const std::string got = note_of(regions); CHECK_MSG(got == want, "%s: '%s'", what, got.c_str()); };
                const std::string bad_alone = "This SFZ names the sound file \"bad.wav\", which could not be read; its sounds are silent.", bad_twice = "<region> sample=bad.wav key=61\n<region> sample=bad.wav key=62\n";
                same("a damaged WAV that two regions name", bad_twice, bad_alone);
                same("a text file named .wav", "<region> sample=text.wav key=61\n", "This SFZ names the sound file \"text.wav\", which could not be read; its sounds are silent.");
                same("a damaged FLAC", "<region> sample=bad.flac key=61\n", "This SFZ names the sound file \"bad.flac\", which could not be read; its sounds are silent.");
                same("missing, damaged and text", "<region> sample=no1.wav key=63\n" + bad_twice + "<region> sample=text.wav key=64\n", "This SFZ names \"no1.wav\" and 2 more sound files, which could not be read; their sounds are silent.");
                same("damaged, then missing", bad_twice + "<region> sample=no1.wav key=63\n", "This SFZ names \"bad.wav\" and 1 more sound file, which could not be read; their sounds are silent.");
                same("damaged and OGG", bad_twice + "<region> sample=o.ogg key=63\n", bad_alone + " " + ogg_says);
                same("a sound of no length", "<region> sample=none.wav key=61\n", "");
                for (const wchar_t* n : { L"bad.wav", L"text.wav", L"bad.flac", L"none.wav" }) DeleteFileW((dir + L"samples\\" + n).c_str());
            }
            DeleteFileW((dir + L"samples\\o.ogg").c_str());
            DeleteFileW((dir + L"some.sfz").c_str());
            CHECK(c.select_dls_file(dir + L"test.sfz", e4) && c.live().note.empty());
        }

        // damaged input is refused with a message (or played as far as it is whole), never a crash: truncated
        // texts and WAVs, bad numbers, missing samples and includes, huge counts. What is accepted must also convert to DLS.
        {
            namespace z = midibn::sfz;
            std::map<std::string, std::vector<uint8_t>> files;   // in memory; the .sfz is "d/t.sfz", so paths start "d/"
            const z::ReadFileFn rd = [&](const std::string& p, std::vector<uint8_t>& out, std::string& e) -> bool {
                auto it = files.find(p); if (it == files.end()) { e = "it was not found"; return false; } out = it->second; return true; };
            auto slurp = [](const std::wstring& p) { std::vector<uint8_t> v; FILE* f = _wfopen(p.c_str(), L"rb");
                if (f) { int ch; while ((ch = std::fgetc(f)) != EOF) v.push_back(static_cast<uint8_t>(ch)); std::fclose(f); } return v; };
            const std::vector<uint8_t> sine = slurp(dir + L"samples\\sine.wav"), saw = slurp(dir + L"samples\\saw st.wav");
            CHECK(sine.size() > 4000 && saw.size() > 4000);
            files["d/samples/sine.wav"] = sine; files["d/samples/saw st.wav"] = saw;
            int accepted = 0, refused = 0, bad = 0;
            auto attempt = [&](const std::string& text) -> bool {
                std::vector<uint8_t> img; std::string e; z::ConvertStats st;
                if (!z::convert_to_sf2(text, "d/t.sfz", rd, img, e, &st)) { refused++; if (e.empty() || !img.empty()) bad++; return false; }
                std::vector<uint8_t> dls; std::string e2;
                if (!midibn::sf2::convert_to_dls(img.data(), img.size(), dls, e2)) { refused++; if (e2.empty()) bad++; return false; }
                accepted++; return true;
            };
            // 1. truncated WAVs: cut at every length through the headers, then every 97 bytes (chunk sizes run past the end)
            for (const std::vector<uint8_t>* src : {&sine, &saw})
                for (size_t n = 0; n <= src->size(); n += (n < 200 ? 1 : 97)) {
                    files["d/cut.wav"].assign(src->begin(), src->begin() + n); attempt("<region> sample=cut.wav\n");
                }
            // 2. damaged WAV fields (sizes, format, channels, rate, block size, bits, the smpl loop count and points)
            const size_t sb = sine.size() - 60;   // the smpl chunk's body (60 bytes, last in the file)
            const struct { size_t at; uint32_t v; int n; } patches[] = {
                {4, 0xFFFFFFFFu, 4}, {16, 0xFFFFFFFFu, 4}, {16, 0, 4}, {20, 0xFFFE, 2}, {20, 3, 2}, {22, 0, 2}, {22, 65535, 2},
                {24, 0, 4}, {24, 0xFFFFFFFFu, 4}, {32, 0, 2}, {32, 65535, 2}, {34, 0, 2}, {34, 12, 2}, {40, 0xFFFFFFFFu, 4}, {40, 1, 4},
                {sb - 4, 0xFFFFFFFFu, 4}, {sb + 12, 0xFFFFFFFFu, 4}, {sb + 28, 0xFFFFFFFFu, 4}, {sb + 44, 0xFFFFFFFFu, 4},
                {sb + 48, 0xFFFFFFFFu, 4}, {sb + 44, 5000, 4}};
            for (const auto& p : patches) {
                std::vector<uint8_t> b = sine;
                for (int i = 0; i < p.n; ++i) b[p.at + i] = static_cast<uint8_t>((p.v >> (8 * i)) & 255);
                files["d/p.wav"] = b; attempt("<region> sample=p.wav loop_mode=loop_continuous\n");
            }
            std::mt19937 rng(1217);   // random damage: 1-8 bytes, half the time inside the first 64 bytes (the headers)
            for (int it = 0; it < 1500; ++it) {
                std::vector<uint8_t> b = (it & 1) ? saw : sine;
                const int k = 1 + static_cast<int>(rng() % 8);
                for (int i = 0; i < k; ++i) b[(it & 2) ? rng() % 64 : rng() % b.size()] = static_cast<uint8_t>(rng());
                files["d/r.wav"] = b; attempt("<region> sample=r.wav\n");
            }
            // 3. bad numbers in the opcodes the converter reads (each falls back, is clamped or skips its region)
            const std::string bad_nums =
                "<control> default_path=samples/\n"
                "<region> sample=sine.wav lokey=abc hikey=1e999 key=c999999999999 lovel=-5 hivel=99999 pitch_keycenter=zz\n"
                "<region> sample=sine.wav offset=1e300 end=1e300 loop_start=-5 loop_end=1e20 tune=nan transpose=1e30 pitch_keytrack=-1e9\n"
                "<region> sample=sine.wav volume=-inf amplitude=-1e308 pan=99999999 ampeg_attack=1e308 ampeg_decay=-1 ampeg_sustain=1e9 ampeg_release=inf\n"
                "<region> sample=sine.wav cutoff=-1 resonance=1e300 fil_type=lpf_2p fileg_depth=1e300 fileg_attack=nan pitcheg_depth=-1e300 group=1e40 off_by=1e40\n"
                "<region> sample=saw st.wav offset=99999999999 end=-1 loop_mode=loop_sustain loop_start=4294967295 loop_end=4294967296 seq_length=1e300 seq_position=nan lorand=-1\n"
                "<region> sample=sine.wav end=0\n<region> sample=sine.wav lokey=127 hikey=0\n<region> sample=\n<region> sample=*sine\n"
                "<region> sample=sine.wav key=-5 transpose=-1e30 tune=-1e30 pan=-1e30 cutoff=1e30 amplitude=1e30\n";
            CHECK(attempt(bad_nums));
            write(dir + L"badnums.sfz", bad_nums.data(), static_cast<DWORD>(bad_nums.size()));   // and through the player's path
            std::string e5;
            CHECK(c.select_dls_file(dir + L"badnums.sfz", e5));
            DeleteFileW((dir + L"badnums.sfz").c_str());
            // 4. missing samples and includes, endless includes, unclosed headers and comments, empty text, a NUL byte
            files["d/self.sfz"] = std::vector<uint8_t>({'#','i','n','c','l','u','d','e',' ','"','s','e','l','f','.','s','f','z','"','\n',
                                                        '#','i','n','c','l','u','d','e',' ','"','s','e','l','f','.','s','f','z','"','\n'});
            const int r4 = refused;
            CHECK(!attempt("<region> sample=nothere.wav\n"));
            CHECK(!attempt("#include \"nothere.sfz\"\n<region> sample=samples/sine.wav\n"));
            CHECK(!attempt("#include \"self.sfz\"\n<region> sample=samples/sine.wav\n"));
            CHECK(!attempt("")); CHECK(!attempt("<region")); CHECK(!attempt("/* never closed\n<region> sample=samples/sine.wav\n"));
            CHECK(refused == r4 + 6);
            attempt("<region> sample=samples/sine.wav\n#define\n#define $\n#include \"\n#include\n<\n=\n==x\n");
            attempt(std::string("<region> sample=samples/sine.wav\0 lokey=60\n", 44));
            // 5. huge counts: 70,000 sounds (more than an SF2 image holds), a text over the 16 MB limit, 2,000 #defines
            { std::string t; for (int i = 0; i < 70000; ++i) t += "<region> sample=samples/sine.wav\n";
              std::vector<uint8_t> img; std::string e;
              CHECK(!z::convert_to_sf2(t, "d/t.sfz", rd, img, e) && e.find("more sounds") != std::string::npos); }
            { std::string t(z::kMaxTextBytes + 10, ' '); t += "<region> sample=samples/sine.wav\n";
              std::vector<uint8_t> img; std::string e;
              CHECK(!z::convert_to_sf2(t, "d/t.sfz", rd, img, e) && e.find("too large") != std::string::npos); }
            { std::string t; for (int i = 0; i < 2000; ++i) t += "#define $V" + std::to_string(i) + " $V" + std::to_string(i + 1) + "\n";
              t += "<region> sample=samples/sine.wav volume=$V0\n"; CHECK(attempt(t)); }
            CHECK(bad == 0 && accepted > 100 && refused > 100);
            std::printf("  sfz damaged input: %d accepted, %d refused with a message, %d refused without one\n", accepted, refused, bad);
        }

        // a measurement instrument and song for midibn-sv-bench, made here (no user files): a seamless looped sine
        // (441 Hz, 44 periods, root A4), one key per behaviour; the song plays each key for 1 s, one every 2 s, velocity 127.
        // Keys: 60 attack 0.2 s / release 0.5 s; 62 volume -6 dB; 64 reference; 65 pan -100; 67 pan 100; 69 no loop (0.1 s
        // sample); 71 decay 0.3 s to sustain 25 %; 72 volume -12 dB.
        wav(dir + L"samples\\msine.wav", 16, 1, 2200, true);
        const char* measure_text =
            "<control> default_path=samples/\n<group> sample=msine.wav pitch_keycenter=69\n"
            "<region> key=60 pitch_keycenter=69 ampeg_attack=0.2 ampeg_release=0.5\n<region> key=62 pitch_keycenter=69 volume=-6\n"
            "<region> key=64 pitch_keycenter=69\n<region> key=65 pitch_keycenter=69 pan=-100\n<region> key=67 pitch_keycenter=69 pan=100\n"
            "<region> key=69 loop_mode=no_loop\n<region> key=71 pitch_keycenter=69 ampeg_decay=0.3 ampeg_sustain=25\n"
            "<region> key=72 pitch_keycenter=69 volume=-12\n";
        write(dir + L"measure.sfz", measure_text, static_cast<DWORD>(std::strlen(measure_text)));
        {
            std::vector<uint8_t> t;
            auto vlq = [&](uint32_t v) { uint8_t s[5]; int n = 0; do { s[n++] = v & 127; v >>= 7; } while (v);
                                         while (n--) t.push_back(static_cast<uint8_t>(s[n] | (n ? 128 : 0))); };
            const uint8_t keys[] = {60, 62, 64, 65, 67, 69, 71, 72};
            uint32_t last = 0;
            for (int i = 0; i < 8; ++i) {   // 480 ticks per beat at the default 120 beats per minute: 960 ticks per second
                const uint32_t on = i * 1920u, off = on + 960u;
                vlq(on - last); t.insert(t.end(), {0x90, keys[i], 127}); vlq(off - on); t.insert(t.end(), {0x80, keys[i], 0}); last = off;
            }
            vlq(1920); t.insert(t.end(), {0xFF, 0x2F, 0x00});
            std::vector<uint8_t> m = {'M','T','h','d',0,0,0,6,0,0,0,1,0x01,0xE0,'M','T','r','k'};
            for (int i = 3; i >= 0; --i) m.push_back(static_cast<uint8_t>((t.size() >> (8 * i)) & 255));
            m.insert(m.end(), t.begin(), t.end());
            write(dir + L"measure.mid", reinterpret_cast<const char*>(m.data()), static_cast<DWORD>(m.size()));
        }
        std::string e6;
        CHECK(c.select_dls_file(dir + L"measure.sfz", e6));

        // round robin and random selection. Key 60: seq_length=2, position 1 at 0 dB, position 2 at -20 dB, so the
        // notes alternate loud, quiet. Key 62: lorand/hirand split at 0.5 between the same two levels, so each note is exactly
        // one of them and both happen. Before the second region of each pair was left out (every note loud).
        const char* rr_text =
            "<control> default_path=samples/\n<group> sample=msine.wav pitch_keycenter=69\n"
            "<region> key=60 seq_length=2 seq_position=1\n<region> key=60 seq_length=2 seq_position=2 volume=-20\n"
            "<region> key=62 hirand=0.5\n<region> key=62 lorand=0.5 volume=-20\n";
        write(dir + L"rr.sfz", rr_text, static_cast<DWORD>(std::strlen(rr_text)));
        SonivoxWinOutput o;
        std::string e7;
        CHECK(o.select_dls_file(dir + L"rr.sfz", e7));
        android::SonivoxSynth& s = o.synth();
        s.set_timed_events(false);
        CHECK(s.init(e7));
        // this runs through the player's own library (the 22,050 Hz stereo build the desktop player uses by default).
        // An earlier midibn-sv-bench measurement that seemed to show wrong round robin at 22,050/44,100 Hz was the measurement:
        // sv-bench starts a note at the start of its 128-frame block (up to 5.8 ms early), so fixed 0.5 s slots caught the start
        // of the next note; with slots 10 ms earlier every build plays 1,2,3 / loud, quiet / 27 loud, 13 quiet as here.
        CHECK(s.library() == android::SonivoxSynth::library_for(false, false));
        auto note_peak = [&](uint8_t key) {
            const uint8_t on[3] = {0x90, key, 127}, off[3] = {0x80, key, 0};
            std::vector<int16_t> pcm(2 * 4410), gap(2 * 4410);
            s.push(on, 3); s.render(pcm.data(), 4410); s.push(off, 3); s.render(gap.data(), 4410);
            int p = 0; for (int16_t v : pcm) p = std::max(p, std::abs(static_cast<int>(v)));
            return p;
        };
        std::vector<int> seq, rnd;
        for (int i = 0; i < 6; ++i) seq.push_back(note_peak(60));
        for (int i = 0; i < 40; ++i) rnd.push_back(note_peak(62));
        s.shutdown();
        const int loud = seq[0];
        CHECK(loud > 1000);
        int seq_ok = 0, rnd_loud = 0, rnd_quiet = 0, rnd_other = 0;
        for (size_t i = 0; i < seq.size(); ++i)   // even notes loud, odd notes about 20 dB down (a tenth, with room for rounding)
            seq_ok += (i % 2 == 0) ? (seq[i] > loud * 9 / 10) : (seq[i] > loud / 14 && seq[i] < loud / 7);
        for (int p : rnd) { if (p > loud * 9 / 10 && p < loud * 11 / 10) rnd_loud++; else if (p > loud / 14 && p < loud / 7) rnd_quiet++; else rnd_other++; }
        std::printf("round robin peaks: %d %d %d %d %d %d; random: %d loud, %d quiet, %d other\n",
                    seq[0], seq[1], seq[2], seq[3], seq[4], seq[5], rnd_loud, rnd_quiet, rnd_other);
        CHECK(seq_ok == 6);
        CHECK(rnd_other == 0 && rnd_loud >= 5 && rnd_quiet >= 5);

        // an SFZ whose samples are FLAC renders bit for bit like the same SFZ with WAV samples. Both folders hold a file
        // named x.flac (WAV data in one, FLAC data in the other: the loader tells them apart by their first bytes), so the sample
        // names inside the converted image are the same too. Our own generated audio only.
        {
            std::vector<int32_t> aud(2 * 2200);
            for (int i = 0; i < 2200; ++i) { aud[2 * i] = static_cast<int32_t>(14000 * std::sin(2 * 3.14159265358979 * 441.0 * i / 22050.0)); aud[2 * i + 1] = ((i * 37) % 2000) - 1000; }
            std::vector<uint8_t> w; auto u = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) w.push_back((v >> (8 * i)) & 255); };
            w.insert(w.end(), {'R','I','F','F'}); u(4 + 24 + 8 + 2200 * 4, 4); w.insert(w.end(), {'W','A','V','E','f','m','t',' '});
            u(16, 4); u(1, 2); u(2, 2); u(22050, 4); u(22050 * 4, 4); u(4, 2); u(16, 2); w.insert(w.end(), {'d','a','t','a'}); u(2200 * 4, 4);
            for (int32_t v : aud) u(static_cast<uint32_t>(v) & 0xFFFF, 2);
            const std::vector<uint8_t> fl = flacw::make(16, 2, 22050, aud, flacw::kMidSide);
            const char* ftext = "<region> sample=x.flac key=60 pitch_keycenter=69 loop_mode=loop_continuous loop_start=0 loop_end=2199 ampeg_release=0.2\n";
            std::vector<int16_t> out[2];
            for (int k = 0; k < 2; ++k) {
                const std::wstring d = dir + (k == 0 ? L"fl-wav\\" : L"fl-flac\\");
                CreateDirectoryW(d.c_str(), nullptr);
                const std::vector<uint8_t>& data = k == 0 ? w : fl;
                write(d + L"x.flac", reinterpret_cast<const char*>(data.data()), static_cast<DWORD>(data.size()));
                write(d + L"t.sfz", ftext, static_cast<DWORD>(std::strlen(ftext)));
                SonivoxWinOutput fo; std::string fe;
                CHECK(fo.select_dls_file(d + L"t.sfz", fe));
                android::SonivoxSynth& fs = fo.synth();
                fs.set_timed_events(false);
                CHECK(fs.init(fe));
                const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
                out[k].assign(2 * 11025, 0);
                fs.push(on, 3); fs.render(out[k].data(), 6000); fs.push(off, 3); fs.render(out[k].data() + 2 * 6000, 5025);
                fs.shutdown();
                DeleteFileW((d + L"x.flac").c_str()); DeleteFileW((d + L"t.sfz").c_str()); RemoveDirectoryW(d.c_str());
            }
            int peak = 0; for (int16_t v : out[0]) peak = std::max(peak, std::abs(static_cast<int>(v)));
            std::printf("render: WAV and FLAC samples %s (%zu values, peak %d)\n", out[0] == out[1] ? "bit-identical" : "DIFFERENT", out[0].size(), peak);
            CHECK(peak > 1000);
            CHECK(out[0] == out[1]);
        }

        // release triggers (Sonivox README change 21). Key 60: an attack sound at 0 dB and a release sound at -20 dB
        // (no loop, the 0.1 s sample plays to its end). Key 62: only a trigger=release sound; key 64: only trigger=release_key.
        // Before release regions were left out (nothing after note-off).
        const char* rel_text =
            "<control> default_path=samples/\n<group> sample=msine.wav\n"   // each key at its own centre: the sample lasts 0.1 s
            "<region> key=60 pitch_keycenter=60\n<region> key=60 pitch_keycenter=60 trigger=release volume=-20 loop_mode=no_loop\n"
            "<region> key=62 pitch_keycenter=62 trigger=release loop_mode=no_loop\n"
            "<region> key=64 pitch_keycenter=64 trigger=release_key loop_mode=no_loop\n";
        write(dir + L"rel.sfz", rel_text, static_cast<DWORD>(std::strlen(rel_text)));
        SonivoxWinOutput ro;
        std::string e8;
        CHECK(ro.select_dls_file(dir + L"rel.sfz", e8));
        android::SonivoxSynth& rs = ro.synth();
        rs.set_timed_events(false);
        CHECK(rs.init(e8));
        // Sends one message, renders 0.1 s and returns the peak from 10 ms on (past the attack sound's own short release).
        auto msg_peak = [&](uint8_t st, uint8_t d1, uint8_t d2) {
            const uint8_t m[3] = {st, d1, d2};
            std::vector<int16_t> pcm(2 * 4410);
            rs.push(m, 3); rs.render(pcm.data(), 4410);
            int p = 0; for (size_t i = 2 * 441; i < pcm.size(); ++i) p = std::max(p, std::abs(static_cast<int>(pcm[i])));
            return p;
        };
        const int r_on = msg_peak(0x90, 60, 127);        // attack sound only
        const int r_off = msg_peak(0x80, 60, 0);         // release sound, about 20 dB below
        const int r_stray = msg_peak(0x80, 60, 0);       // a second note-off with no note-on: nothing
        const int p_on = msg_peak(0x90, 62, 127);        // a release-only key sounds nothing at note-on
        msg_peak(0xB0, 64, 127);                         // pedal down
        const int p_off = msg_peak(0x80, 62, 0);         // trigger=release waits for the pedal
        const int p_up = msg_peak(0xB0, 64, 0);          // pedal up: now it sounds
        const int k_on = msg_peak(0x90, 64, 127);
        msg_peak(0xB0, 64, 127);
        const int k_off = msg_peak(0x80, 64, 0);         // trigger=release_key sounds at note-off, pedal or not
        msg_peak(0xB0, 64, 0);
        rs.shutdown();
        std::printf("release triggers: on %d, off %d, stray off %d; release key: on %d, off with pedal %d, pedal up %d; "
                    "release_key: on %d, off with pedal %d\n", r_on, r_off, r_stray, p_on, p_off, p_up, k_on, k_off);
        CHECK(r_on > 1000);
        CHECK(r_off > r_on / 14 && r_off < r_on / 7);
        CHECK(r_stray == 0 && p_on == 0 && p_off == 0 && k_on == 0);
        CHECK(p_up > r_on * 9 / 10 && k_off > r_on * 9 / 10);
    }
    IniFile ini;
    a.save_settings(ini);
    SonivoxWinOutput b;
    b.load_settings(ini);
    CHECK(b.settings().voice_limit.load() == 16384 && b.settings().volume_percent.load() == 63);
    CHECK(b.settings().reverb_on.load() && b.settings().reverb_preset.load() == 2 && b.settings().limiter_on.load());
    CHECK(b.ahead_ms() == 60 && b.delay_ms() == 30 && !b.keep_up());
    CHECK(!b.settings().stop_cut.load() && ini.get("sonivox.stopfade") == "1");   //
    {   // "Catch up evenly when behind": off by default (no key = off), the box sets 25 % per second, saved as
        // sonivox.smooth_catchup and read back; the Trial 20 test values (10 %, 500 ms) still load through the same keys; Reset (or an empty file) turns it off
        IniFile none; SonivoxWinOutput d; d.load_settings(none);
        CHECK(!d.settings().smooth_catchup_on() && d.settings().smooth_catchup_pct.load() == 0 && d.settings().smooth_max_ms.load() == 1000);
        IniFile z; d.save_settings(z); CHECK(z.get("sonivox.smooth_catchup") == "0" && z.get("sonivox.smooth_max_ms") == "1000");
        SonivoxWinOutput o; o.settings().set_smooth_catchup_on(true); CHECK(o.settings().smooth_catchup_pct.load() == 25);
        IniFile t; o.save_settings(t); CHECK(t.get("sonivox.smooth_catchup") == "25");
        SonivoxWinOutput r; r.load_settings(t); CHECK(r.settings().smooth_catchup_on() && r.settings().smooth_catchup_pct.load() == 25 && r.settings().smooth_max_ms.load() == 1000);
        IniFile old; old.set("sonivox.smooth_catchup", "10"); old.set("sonivox.smooth_max_ms", "500");
        SonivoxWinOutput q; q.load_settings(old); CHECK(q.settings().smooth_catchup_pct.load() == 10 && q.settings().smooth_max_ms.load() == 500 && q.settings().smooth_catchup_on());
        IniFile big; big.set("sonivox.smooth_catchup", "400"); big.set("sonivox.smooth_max_ms", "99999");
        SonivoxWinOutput g; g.load_settings(big); CHECK(g.settings().smooth_catchup_pct.load() == 100 && g.settings().smooth_max_ms.load() == 5000);   // out of range: held at the limits
        std::string e; CHECK(r.reset_settings(e)); CHECK(!r.settings().smooth_catchup_on());
        r.settings().set_smooth_catchup_on(false); CHECK(r.settings().smooth_catchup_pct.load() == 0);
        {   // the hand-written sonivox.smooth_catchup_on_pct key is the percentage the box applies; default 25, held at 1..100, never written unless it was there
            IniFile k; k.set("sonivox.smooth_catchup_on_pct", "40");
            SonivoxWinOutput c; c.load_settings(k); c.settings().set_smooth_catchup_on(true); CHECK(c.settings().smooth_on_pct.load() == 40 && c.settings().smooth_catchup_pct.load() == 40 && c.settings().smooth_catchup_on());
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
    for (int v : { 1, 2, 4, 65535 }) { a.settings().set_same_key_limit(v); IniFile t; a.save_settings(t); SonivoxWinOutput w; w.load_settings(t); CHECK(w.settings().same_key_limit.load() == v); }
    { IniFile none; SonivoxWinOutput w; w.load_settings(none); CHECK(w.settings().same_key_limit.load() == 0 && w.settings().voice_limit.load() == 1024); }   // nothing stored: the starting values (DD-648)
    if (have_gm) CHECK(b.recent_banks().size() == 1 && b.bank_mode() == SonivoxWinOutput::kDlsFile);
    // Above the maximum is clamped, never trusted.
    IniFile bad;
    bad.set_int("sonivox.voices", 99999);
    bad.set_int("sonivox.delay_ms", 9999);
    bad.set_int("sonivox.samekey", 99999999);
    SonivoxWinOutput c;
    c.load_settings(bad);
    CHECK(c.settings().voice_limit.load() == SonivoxWinOutput::max_voices() && c.delay_ms() == 500);
    CHECK(c.settings().same_key_limit.load() == 65535);   
    // No sound has played: CLIP has nothing to act on and says so plainly.
    CHECK(!a.clip_tap().empty());
    CHECK(a.clip_normalize().find("not enough sound") != std::string::npos);
    CHECK(!a.live().open);
}

// What the voice maximum (65535 since an earlier change) costs in memory, and that all of them can sound. Prints numbers (run with --memory).
int memory_report(int limit)   // limit > 0 = that voice limit (for example 64, the default) instead of the build maximum
{
    PROCESS_MEMORY_COUNTERS_EX before = {}, after_init = {}, after_notes = {};
    before.cb = after_init.cb = after_notes.cb = sizeof(before);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&before), sizeof(before));
    SonivoxWinOutput out;
    out.settings().set_voice_limit(limit > 0 ? limit : SonivoxWinOutput::max_voices());
    out.settings().set_same_key_limit(0);      // its default (2 of one key) and the default Drop oldest events kept the voices far below the maximum
    out.settings().set_evbuf_when_full(0);     // a full buffer refuses, so the loop below renders and sends the note again
    out.settings().set_keep_block_on_time(false);   // all waiting notes start as soon as they can
    android::SonivoxSynth& s = out.synth();
    std::string err;
    s.set_timed_events(false);   // render faster than real time: apply each message at the start of the next buffer
    LARGE_INTEGER qf, qi0, qi1;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qi0);
    if (!s.init(err)) { std::printf("init failed: %s\n", err.c_str()); return 1; }
    QueryPerformanceCounter(&qi1);
    std::printf("MEMORY start time (init): %.2f ms\n", 1000.0 * static_cast<double>(qi1.QuadPart - qi0.QuadPart) / static_cast<double>(qf.QuadPart));   //
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&after_init), sizeof(after_init));
    std::vector<int16_t> pcm(2 * 2048);
    s.render(pcm.data(), 2048);   // lets the synth apply the voice limit
    const int total = SonivoxWinOutput::max_voices();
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
        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        const int blocks = 100;
        LARGE_INTEGER b0 = t0, b1; int64_t fastest = INT64_MAX;   // the fastest block too: a busy PC raises the mean, hardly this one
        for (int k = 0; k < blocks; ++k) { s.render(pcm.data(), 128); QueryPerformanceCounter(&b1); fastest = std::min<int64_t>(fastest, b1.QuadPart - b0.QuadPart); b0 = b1; }
        QueryPerformanceCounter(&t1);
        std::printf("MEMORY fastest block: %.2f ms\n", 1000.0 * static_cast<double>(fastest) / static_cast<double>(f.QuadPart));
        const double ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart) / blocks;
        std::printf("MEMORY render time with %u voices sounding: %.2f ms per 5.80 ms block (%.0f %% of real time, one core)\n", s.stats().voices, ms, 100.0 * ms / 5.805);
    }
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&after_notes), sizeof(after_notes));
    const double mib = 1024.0 * 1024.0;
    const long long init_bytes = static_cast<long long>(after_init.PrivateUsage) - static_cast<long long>(before.PrivateUsage);
    const long long notes_bytes = static_cast<long long>(after_notes.PrivateUsage) - static_cast<long long>(after_init.PrivateUsage);
    std::printf("MEMORY max_voices=%d pointer_bytes=%d\n", total, static_cast<int>(sizeof(void*)));
    std::printf("MEMORY after init: %.2f MiB private (%.0f bytes per allowed voice)\n", init_bytes / mib, static_cast<double>(init_bytes) / total);
    std::printf("MEMORY after %d note-ons and 40 blocks: voices sounding %u (limit %u, most %u, stolen %llu, not started %llu); further %.2f MiB private\n",
        total, st.voices, st.voice_limit, st.peak_voices, static_cast<unsigned long long>(st.notes_stolen), static_cast<unsigned long long>(st.notes_dropped), notes_bytes / mib);
    std::printf("MEMORY working set at the end: %.2f MiB\n", after_notes.WorkingSetSize / mib);
    s.shutdown();
    const unsigned wanted = static_cast<unsigned>(limit > 0 ? std::min(limit, total) : total);
    if (st.voices != wanted) { std::printf("NOT MEASURED: %u of %u voices sounded\n", st.voices, wanted); return 2; }   //
    return 0;
}

// a sound bank that cannot be loaded at start is not erased from the saved settings: the built-in sounds play for now,
// the display says so, and the next start tries the bank again.
void test_sonivox_bank_failure_keeps_choice()
{
    IniFile ini;
    ini.set_int("sonivox.bank_mode", 1);
    ini.set("sonivox.bank_path", "Z:/no such folder/missing bank.dls");
    SonivoxWinOutput o;
    o.load_settings(ini);
    CHECK(o.bank_mode() == SonivoxWinOutput::kDlsFile);
    (void)o.open(0);   // the bank is tried before the sound output starts, so the outcome of the output itself does not matter here
    CHECK(o.bank_mode() == SonivoxWinOutput::kDlsFile);
    CHECK(o.bank_name() == "Built-in sounds (the chosen bank could not be loaded)");
    IniFile saved;
    o.save_settings(saved);
    CHECK(saved.get_int("sonivox.bank_mode", 0, 0, 2) == 1);
    CHECK(saved.get("sonivox.bank_path") == "Z:/no such folder/missing bank.dls");
    (void)o.close();
    CHECK(o.select_builtin());   // a new choice clears the notice
    CHECK(o.bank_name() == "Built-in sounds");
}

// Windows' own GM sounds, read in place: loads, sounds, and differs from the built-in sounds.
void test_sonivox_gm_dls()
{
    SonivoxWinOutput out;
    std::string err;
    const std::wstring gm = SonivoxWinOutput::windows_gm_path();
    if (GetFileAttributesW(gm.c_str()) == INVALID_FILE_ATTRIBUTES) { std::printf("gm.dls not on this PC: test skipped\n"); not_run("Windows' own gm.dls"); return; }
    auto render_note = [&](bool use_gm) {
        SonivoxWinOutput o;
        std::string e;
        if (use_gm) CHECK(o.select_windows_gm(e));
        CHECK(o.bank_name() == (use_gm ? "Windows' own gm.dls" : "Built-in sounds"));
        android::SonivoxSynth& s = o.synth();
        s.set_timed_events(false);
        CHECK(s.init(e));
        const uint8_t pc[2] = { 0xC0, 40 };   // violin
        const uint8_t on[3] = { 0x90, 64, 100 };
        s.push(pc, 2); s.push(on, 3);
        std::vector<int16_t> pcm(2 * 22050);
        s.render(pcm.data(), 22050);
        s.shutdown();
        return pcm;
    };
    const std::vector<int16_t> a = render_note(false), b = render_note(true);
    double ea = 0, eb = 0;
    size_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) { ea += std::fabs(a[i]); eb += std::fabs(b[i]); if (a[i] != b[i]) ++diff; }
    std::printf("gm.dls: built-in energy %.0f, gm.dls energy %.0f, %zu of %zu samples differ\n", ea, eb, diff, a.size());
    CHECK(ea > 1000 && eb > 1000);
    CHECK(diff > a.size() / 4);
    // The file is only read: its size and time are untouched (we never open it for writing; checked by attributes).
    CHECK((GetFileAttributesW(gm.c_str()) & FILE_ATTRIBUTE_DIRECTORY) == 0);
    // Settings round trip.
    SonivoxWinOutput o;
    std::string e;
    CHECK(o.select_windows_gm(e));
    o.settings().set_volume_percent(70);
    o.settings().set_reverb_on(true);
    o.settings().set_limiter_on(true);
    IniFile ini;
    o.save_settings(ini);
    SonivoxWinOutput o2;
    o2.load_settings(ini);
    CHECK(o2.settings().volume_percent.load() == 70 && o2.settings().reverb_on.load() && o2.settings().limiter_on.load());
    CHECK(o2.bank_mode() == SonivoxWinOutput::kWindowsGm);
}


// ---------------------------------------------------------------- audible smoke test
int smoke(const std::string& which, const std::wstring& bass_folder)
{
    SynthMidiOutput* o = nullptr;
    SonivoxWinOutput sv;
    std::wstring fontPath;
    if (which == "sonivox") o = &sv;
    else {
        (void)bass_folder;
        std::printf("only Sonivox is built into this program\n");
        return 2;
    }
    platform::OutputStatus st = o->open(0);
    if (!st.ok()) { std::printf("open failed: %s %s\n", st.message.c_str(), st.inner.c_str()); return 2; }
    const int keys[] = { 60, 64, 67, 72, 67, 64, 60 };
    for (int k : keys) {
        o->send_short(0x90 | (k << 8) | (90 << 16));
        Sleep(220);
        o->send_short(0x80 | (k << 8));
        Sleep(30);
    }
    Sleep(400);
    SynthTextStats s = o->statistics();
    for (const std::string& l : s.lines) std::printf("%s\n", l.c_str());
    o->close();
    if (!fontPath.empty()) DeleteFileW(fontPath.c_str());
    return 0;
}

#ifdef MIDIBN_HAVE_WASAPI_SINK
// ---- (audit): the sound device goes away ----------------------------------------------------------------------
// A fake WASAPI stream: 48 kHz, a 100 ms device buffer, 10 ms "played" per signalled wait (which takes 2 ms). Once `fail_code` is
// set, the calls fail with it; a failing GetCurrentPadding also makes the wait time out, as Windows no longer signals the event of a
// removed device. `fail_count` > 0: only that many failures, then it works again (a passing hiccup).
// Waits (at most 30 s) for the thing the next check asserts, so a busy PC cannot make the check fail or pass untested.
template <class F> static bool eventually(F done)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (!done() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30)) Sleep(2);
    return done();
}

static bool wasapi_here()
{
#ifdef MIDIBN_HAVE_WAVEOUT_SINK
    return wasapi_usable_here();
#else
    return true;
#endif
}

struct FakeStreamControl {
    std::atomic<long> fail_code{0};
    std::atomic<int> fail_count{-1};
    std::atomic<bool> fail_in_get_buffer{false};   // the failure comes from GetBuffer after a signalled wake-up
    std::atomic<bool> open_fails{false};           // no device to open (for reopen)
    std::atomic<bool> dry{false};                  // the device has played all it had (read once)
    std::atomic<int> opens{0};
    std::atomic<bool> default_changed{false};      // Windows chose another default device (read once)
    std::atomic<int> device_no{0};                 // 0: "Fake device", N: "Fake device N"
    std::function<void()> on_open;                 // called in every successful open (set before the device works)
};

class FakeStream : public WasapiStream {
public:
    explicit FakeStream(std::shared_ptr<FakeStreamControl> c) : c_(std::move(c)) {}
    bool open(int, bool is_float, int, Opened& opened, std::string& error, std::string& detail) override
    {
        if (c_->open_fails.load()) { error = "There is no sound output device to play through."; detail = "fake: no device"; return false; }
        ++c_->opens;
        if (c_->on_open) c_->on_open();
        opened.device = c_->device_no.load() ? "Fake device " + std::to_string(c_->device_no.load()) : std::string("Fake device");
        opened.buffer_frames = 4800;
        opened.period_us = 10000;
        buf_.assign(static_cast<size_t>(4800) * (is_float ? 8 : 4), 0);
        return true;
    }
    bool wait(uint32_t ms) override
    {
        if (failing() && !c_->fail_in_get_buffer.load()) { Sleep(ms); return false; }
        Sleep(2);
        held_ -= std::min<uint32_t>(held_, 480);
        return true;
    }
    long padding(uint32_t& frames) override
    {
        if (failing() && !c_->fail_in_get_buffer.load()) return take_failure();
        if (c_->dry.exchange(false)) held_ = 0;
        frames = held_;
        return S_OK;
    }
    long get_buffer(uint32_t frames, uint8_t*& data) override
    {
        if (failing() && c_->fail_in_get_buffer.load()) return take_failure();
        if (frames > 4800 - held_) return AUDCLNT_E_BUFFER_TOO_LARGE;
        data = buf_.data();
        return S_OK;
    }
    long release_buffer(uint32_t frames) override { held_ += frames; return S_OK; }
    long start() override { return S_OK; }
    void stop() override {}
    bool default_changed() override { return c_->default_changed.exchange(false); }

private:
    bool failing() const { return c_->fail_code.load() != 0 && c_->fail_count.load() != 0; }
    long take_failure()
    {
        const long code = c_->fail_code.load();
        if (c_->fail_count.load() > 0) --c_->fail_count;
        return code;
    }
    std::shared_ptr<FakeStreamControl> c_;
    std::vector<uint8_t> buf_;
    uint32_t held_ = 0;
};

struct FakeSinkRig {
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    std::atomic<uint64_t> calls{0};
    WasapiSink sink;
    bool start()
    {
        std::shared_ptr<FakeStreamControl> ctl = c;
        sink.set_stream_factory([ctl]() { return std::unique_ptr<WasapiStream>(new FakeStream(ctl)); });
        std::string e, d;
        return sink.start(48000, true, 40, [this](void* out, uint32_t frames) { std::memset(out, 0, static_cast<size_t>(frames) * 8); ++calls; }, e, d);
    }
    // Milliseconds until ended_unexpectedly() (gives up after 30 s and returns 30000+).
    long long wait_ended()
    {
        const auto t0 = std::chrono::steady_clock::now();
        while (!sink.ended_unexpectedly() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30)) Sleep(1);
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    }
};

void test_wasapi_device_lost()
{
    struct Case { long code; bool in_get_buffer; const char* name; const char* detail_has; };
    const Case cases[] = {
        { AUDCLNT_E_DEVICE_INVALIDATED, false, "device removed (GetCurrentPadding)", "removed or changed" },
        { AUDCLNT_E_DEVICE_INVALIDATED, true, "device removed (GetBuffer)", "removed or changed" },
        { AUDCLNT_E_SERVICE_NOT_RUNNING, false, "audio service stopped", "audio service" },
        { AUDCLNT_E_RESOURCES_INVALIDATED, false, "resources taken away", "resources" },
        { E_FAIL, false, "other failure, repeated (GetCurrentPadding)", "3 wake-ups in a row" },
        { E_FAIL, true, "other failure, repeated (GetBuffer)", "3 wake-ups in a row" },
    };
    for (const Case& k : cases) {
        FakeSinkRig r;
        CHECK_MSG(r.start(), "%s: the fake output starts", k.name);
        eventually([&] { return r.calls.load() > 2; });
        CHECK_MSG(r.calls.load() > 2 && !r.sink.ended_unexpectedly(), "%s: it plays (%llu render calls)", k.name, static_cast<unsigned long long>(r.calls.load()));
        r.c->fail_in_get_buffer = k.in_get_buffer;
        r.c->fail_code = k.code;
        const Allow lim;
        const long long ms = r.wait_ended();
        std::printf("  %s: ended after %lld ms (%s)\n", k.name, ms, r.sink.end_detail().c_str());
        CHECK_MSG(r.sink.ended_unexpectedly() && ms <= lim(300), "%s: the output ends within 300 ms (took %lld ms)", k.name, ms);
        CHECK_MSG(r.sink.end_detail().find(k.detail_has) != std::string::npos, "%s: the detail says why: %s", k.name, r.sink.end_detail().c_str());
        Sleep(20);   // the thread may still be on its way out
        const uint64_t calls = r.calls.load();
        Sleep(150);
        CHECK_MSG(r.calls.load() == calls, "%s: no more rendering after the end (the thread has returned)", k.name);
        const Allow lim2;
        const auto t0 = std::chrono::steady_clock::now();
        r.sink.stop();   // what the player's Stop does: must not hang
        const long long stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK_MSG(stopMs < lim2(50), "%s: stop() returns at once after the end (took %lld ms)", k.name, stopMs);
        CHECK_MSG(r.sink.ended_unexpectedly(), "%s: stop() keeps the flag until the next start", k.name);
    }
    {   // a passing hiccup (2 failures, then it works) does not end the output
        FakeSinkRig r;
        CHECK(r.start());
        eventually([&] { return r.calls.load() > 0; });
        r.c->fail_count = 2;
        r.c->fail_code = E_FAIL;
        CHECK(eventually([&] { return r.c->fail_count.load() == 0; }));   // both failing wake-ups have happened
        const uint64_t calls = r.calls.load();
        eventually([&] { return r.calls.load() > calls; });
        CHECK_MSG(!r.sink.ended_unexpectedly() && r.calls.load() > calls, "two failed wake-ups do not end the output (calls %llu -> %llu)", static_cast<unsigned long long>(calls), static_cast<unsigned long long>(r.calls.load()));
        r.sink.stop();
        CHECK(!r.sink.ended_unexpectedly() && r.sink.end_detail().empty());
    }
    {   // stopping a healthy output is not an unexpected end
        FakeSinkRig r;
        CHECK(r.start());
        eventually([&] { return r.calls.load() > 0; });
        r.sink.stop();
        CHECK(!r.sink.ended_unexpectedly() && !r.sink.reopen_due(0) && r.sink.end_detail().empty());
    }
}

void test_wasapi_reopen()
{
    {   // before start(): nothing to reopen
        WasapiSink s;
        std::string e, d;
        CHECK(!s.reopen(e, d) && !e.empty());
    }
    FakeSinkRig r;
    CHECK(r.start());
    std::string e, d;
    CHECK(r.sink.reopen(e, d) && r.c->opens.load() == 1);   // while it plays: nothing is done
    eventually([&] { return r.calls.load() > 0; });
    r.c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    { const Allow lim; CHECK(r.wait_ended() <= lim(300)); }
    const uint64_t framesBefore = r.sink.frames_written();
    CHECK(!r.sink.reopen_due(1000) && r.sink.reopen_due(0));   // due about once a second, counted from the start or the last try
    // no device yet: the attempt fails, the flag and the line stay
    r.c->open_fails = true;
    e.clear();
    CHECK(!r.sink.reopen(e, d));
    CHECK_MSG(e == "There is no sound output device to play through.", "failed reopen: the plain sentence (%s)", e.c_str());
    CHECK(r.sink.ended_unexpectedly() && !r.sink.running() && r.sink.reopen_attempts() == 1 && r.sink.reopened() == 0);
    CHECK(!r.sink.reopen_due(1000) && r.sink.reopen_due(0));   // counted again from this attempt
    // a device again (Windows switched to another one)
    r.c->open_fails = false;
    r.c->fail_code = 0;
    const uint64_t callsBefore = r.calls.load();
    CHECK(r.sink.reopen(e, d));
    CHECK(!r.sink.ended_unexpectedly() && r.sink.running() && r.sink.end_detail().empty() && !r.sink.reopen_due(0));
    CHECK(r.sink.reopen_attempts() == 0 && r.sink.reopened() == 1 && r.c->opens.load() == 2);
    eventually([&] { return r.calls.load() > callsBefore && r.sink.frames_written() > framesBefore; });
    CHECK_MSG(r.calls.load() > callsBefore && r.sink.frames_written() > framesBefore, "reopened: it renders again, the counts go on");
    CHECK(r.sink.info().device == "Fake device");
    // and it can end and be reopened again
    r.c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    { const Allow lim; CHECK(r.wait_ended() <= lim(300)); }
    r.c->fail_code = 0;
    CHECK(r.sink.reopen(e, d) && r.sink.reopened() == 2 && !r.sink.ended_unexpectedly());
    r.sink.stop();
    // a fresh start() clears the counts
    CHECK(r.start() && r.sink.reopened() == 0 && r.sink.reopen_attempts() == 0);
    r.sink.stop();
}

// (backlog P1-2, second half): the built-in synth's helper thread opens the output again once a device works again; with no
// device it keeps trying without hanging anything; Drop counts what it throws away as "no sound output"; Wait loses nothing and
// plays what it held after the reopen; Stop (closing the output) returns at once while it keeps failing.
static long long ms_until(const std::function<bool()>& done, int limit_ms)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (!done() && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(limit_ms)) Sleep(2);
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

// the "Automatic" box beside Sound buffer: a device that runs dry every two seconds, with the box off, then on.
void test_sonivox_automatic_buffer()
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    std::atomic<int> changes{0}, raised{0};
    out.set_change_callback([&] { ++changes; });
    out.set_buffer_raised_callback([&] { ++raised; });
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    CHECK_MSG(!out.auto_buffer() && out.ahead_ms() == 40, "the automatic sound buffer is off at first, the buffer %d ms", out.ahead_ms());
    CHECK_MSG(out.open(0).ok(), "it opens on the fake device");
    out.send_short(0x000013C0u);   // an organ: the note goes on until its release
    out.send_short(0x00643C90u);
    const auto gaps = [&](int n) { for (int i = 0; i < n; ++i) { Sleep(2000); c->dry = true; } Sleep(2000); };
    Sleep(500);
    gaps(4);
    CHECK_MSG(out.live().underruns == 4 && out.live().s.voices > 0, "the gaps are counted while a note sounds (%llu, %d voices)", static_cast<unsigned long long>(out.live().underruns), static_cast<int>(out.live().s.voices));
    CHECK_MSG(out.ahead_ms() == 40 && c->opens.load() == 1 && changes.load() == 0 && raised.load() == 0, "with the box off nothing changes (%d ms, %d openings, %d changes)", out.ahead_ms(), c->opens.load(), changes.load());
    const int delay = out.delay_ms();
    out.set_auto_buffer(true);
    Sleep(500);
    gaps(5);
    CHECK_MSG(out.ahead_ms() == 60 && c->opens.load() == 2, "with the box on the buffer is raised one step and the sound started again once (%d ms, %d openings)", out.ahead_ms(), c->opens.load());
    CHECK_MSG(raised.load() == 1 && changes.load() == 2, "and the program is told (%d, %d)", raised.load(), changes.load());
    CHECK_MSG(out.live().s.voices > 0 && !out.live().ended && out.delay_ms() == delay, "the note plays on, the fixed delay is as it was (%d ms)", out.delay_ms());
    IniFile ini;
    out.save_settings(ini);
    CHECK_MSG(ini.get_int("sonivox.buffer_ms", 0, 0, 500) == 60 && ini.get_int("sonivox.auto_buffer", 0, 0, 1) == 1, "the settings file has the value and the box");
    SonivoxWinOutput again;
    again.load_settings(ini);
    CHECK_MSG(again.auto_buffer() && again.ahead_ms() == 60, "and they are read back");
    out.close();
}

void test_sonivox_reopen_after_loss(WhenFull mode, const char* name)
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    out.set_event_buffer(evbuf_checks::make(64, mode, EventThreadMode::SameAsAudio));
    CHECK_MSG(out.open(0).ok(), "%s: opens on the fake device", name);
    eventually([&] { return out.sink_for_tests().frames_written() > 0; });
    // the device goes away, and no other device can be opened
    c->open_fails = true;
    const auto lostAt = std::chrono::steady_clock::now();
    const Allow lost_lim;
    c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    const long long lost_ms = ms_until([&] { return midibn::synths::SinkReopener::any_lost(); }, 30000);
    CHECK_MSG(lost_ms < lost_lim(600), "%s: the main window's line appears %lld ms after the loss (limit 600)", name, lost_ms);
    // messages sent during the gap: 40 note-ons (the buffer holds 64, so Wait takes them all without waiting)
    int accepted = 0;
    for (int i = 0; i < 40; ++i) if (out.send_short(0x00400090u | (static_cast<uint32_t>(40 + i) << 8)).ok()) ++accepted;
    SonivoxWinOutput::Live l = out.live();
    if (mode == WhenFull::Wait) {
        CHECK_MSG(accepted == 40 && l.dropped_no_output == 0 && l.dropped == 0, "%s: Wait holds all 40 (accepted %d, no output %llu, dropped %llu)",
            name, accepted, (unsigned long long)l.dropped_no_output, (unsigned long long)l.dropped);
    } else {
        CHECK_MSG(l.dropped_no_output == 40 && l.dropped_evbuf == 0, "%s: all 40 counted as no sound output (%llu; event buffer %llu)",
            name, (unsigned long long)l.dropped_no_output, (unsigned long long)l.dropped_evbuf);
    }
    // no device: it keeps trying about once a second, nothing hangs
    ms_until([&] { return out.sink_for_tests().reopen_attempts() >= 2; }, 30000);
    const long long t_tries = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lostAt).count();   // from the loss
    CHECK_MSG(out.sink_for_tests().reopen_attempts() >= 2 && t_tries > 900, "%s: still no device: %u attempts in %lld ms (about 1 per second)",
        name, out.sink_for_tests().reopen_attempts(), t_tries);
    CHECK_MSG(out.sink_for_tests().ended_unexpectedly() && midibn::synths::SinkReopener::any_lost(), "%s: the line stays while there is no device", name);
    // a device appears: the sound returns within about a second, by itself
    c->fail_code = 0;
    c->open_fails = false;
    const Allow back_lim; const long long back_ms = ms_until([&] { return !out.sink_for_tests().ended_unexpectedly(); }, 30000);
    CHECK_MSG(!out.sink_for_tests().ended_unexpectedly() && back_ms < back_lim(1600), "%s: the sound returns %lld ms after a device appears (limit 1600)", name, back_ms);
    const long long gone_ms = ms_until([&] { return !midibn::synths::SinkReopener::any_lost(); }, 30000);
    CHECK_MSG(!midibn::synths::SinkReopener::any_lost(), "%s: the main window's line goes (%lld ms)", name, gone_ms);
    if (mode == WhenFull::Wait) {   // what Wait held is played after the reopen
        const long long drained = ms_until([&] { return out.event_stage().stats().fill == 0; }, 30000);
        CHECK_MSG(out.event_stage().stats().fill == 0 && out.live().dropped == 0, "%s: the 40 held messages were handed to the synth after the reopen (%lld ms), none lost", name, drained);
    }
    // lost again, and Stop (closing the output) while it keeps failing returns at once
    c->open_fails = true;
    c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    ms_until([&] { return out.sink_for_tests().ended_unexpectedly(); }, 30000);
    eventually([&] { return out.sink_for_tests().reopen_attempts() >= 1; });
    CHECK_MSG(out.sink_for_tests().reopen_attempts() >= 1, "%s: the retries are running when it is closed", name);
    // nothing renders now, so the figures stand still: a seek starts the worst render time again with the other counts
    CHECK_MSG(out.live().render_worst_percent > 0, "%s: a worst render time was measured", name);
    out.restart_statistics();
    CHECK_MSG(out.live().render_worst_percent == 0, "%s: a seek starts the worst render time again (%.1f %%)", name, out.live().render_worst_percent);
    const Allow close_lim;
    const auto t0 = std::chrono::steady_clock::now();
    out.close();
    const long long close_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK_MSG(close_ms < close_lim(300) && !midibn::synths::SinkReopener::any_lost(), "%s: closing during the retries took %lld ms (limit 300); line gone", name, close_ms);
}

// the synth app's run hand-over (deliver_run_at) while the sound output is lost decides every message as
// deliver_at(…, &kept) does: Drop counts each as "no sound output" and takes none; Wait holds what fits and keeps the rest for the caller
// (returns the index of the first kept one); with the output back a run is taken whole.
void test_sonivox_run_during_loss(WhenFull mode, const char* name)
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    out.set_event_buffer(evbuf_checks::make(64, mode, EventThreadMode::SameAsAudio));
    CHECK_MSG(out.open(0).ok(), "%s: opens on the fake device", name);
    eventually([&] { return out.sink_for_tests().frames_written() > 0; });
    uint8_t bytes[3 * 48];
    output::SynthEventBuffer::BatchMessage msgs[48];
    uint32_t stamps[48] = {};
    uint8_t taken[48];
    auto run = [&](size_t n, uint8_t status, uint8_t first) {
        for (size_t i = 0; i < n; ++i) {
            bytes[3 * i] = status; bytes[3 * i + 1] = static_cast<uint8_t>(first + i); bytes[3 * i + 2] = 0x40;
            msgs[i] = { bytes + 3 * i, 3 };
        }
        std::memset(taken, 0xEE, sizeof taken);
        return out.deliver_run_at(msgs, stamps, n, taken);
    };
    auto count_taken = [&](size_t n) { size_t k = 0; for (size_t i = 0; i < n; ++i) k += taken[i] == 1; return k; };
    // healthy: a run of 24 is taken whole
    size_t done = run(24, 0x90, 40);
    CHECK_MSG(done == 24 && count_taken(24) == 24, "%s: healthy run taken whole (%zu, taken %zu)", name, done, count_taken(24));
    run(24, 0x80, 40);   // and released
    ms_until([&] { return out.event_stage().stats().fill == 0; }, 30000);
    const SonivoxWinOutput::Live before = out.live();
    // the device goes away, and no other device can be opened
    c->open_fails = true;
    c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    ms_until([&] { return out.sink_for_tests().ended_unexpectedly(); }, 30000);
    CHECK_MSG(out.sink_for_tests().ended_unexpectedly(), "%s: the fake device ends", name);
    done = run(40, 0x90, 40);
    SonivoxWinOutput::Live l = out.live();
    if (mode == WhenFull::Wait) {
        CHECK_MSG(done == 40 && count_taken(40) == 40 && l.dropped_no_output == before.dropped_no_output && l.dropped == before.dropped,
            "%s: Wait holds a run of 40 in the gap (done %zu, taken %zu, dropped %llu)", name, done, count_taken(40), (unsigned long long)(l.dropped - before.dropped));
        done = run(40, 0x90, 80);   // only about 24 more fit in the buffer of 64: the first that finds no room and the rest are kept by the caller, not counted
        l = out.live();
        CHECK_MSG(done > 0 && done < 40 && count_taken(done) == done && taken[done] == 0 && l.dropped == before.dropped,
            "%s: Wait, full in the gap: %zu taken, the next one not taken (%u) and kept, none counted lost", name, done, done < 40 ? taken[done] : 0u);
    } else {
        CHECK_MSG(done == 40 && count_taken(40) == 0 && l.dropped_no_output - before.dropped_no_output == 40,
            "%s: Drop counts a run of 40 in the gap as no sound output (done %zu, taken %zu, no output %llu)", name, done, count_taken(40),
            (unsigned long long)(l.dropped_no_output - before.dropped_no_output));
    }
    // a device appears: the sound returns, the held messages play, and a run is taken whole again
    c->fail_code = 0;
    c->open_fails = false;
    const long long back_ms = ms_until([&] { return !out.sink_for_tests().ended_unexpectedly(); }, 30000);
    CHECK_MSG(!out.sink_for_tests().ended_unexpectedly(), "%s: the sound returns (%lld ms)", name, back_ms);
    ms_until([&] { return out.event_stage().stats().fill == 0; }, 30000);
    done = run(24, 0x80, 40);
    CHECK_MSG(done == 24 && count_taken(24) == 24, "%s: after the reopen a run is taken whole (%zu)", name, done);
    out.close();
}

// Wait with a full buffer during the gap: the sender waits (Wait limit "no limit" would wait until Stop); Stop releases it at once.
void test_sonivox_wait_stop_during_loss()
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    out.set_event_buffer(evbuf_checks::make(8, WhenFull::Wait, EventThreadMode::SameAsAudio));
    CHECK(out.open(0).ok());
    eventually([&] { return out.sink_for_tests().frames_written() > 0; });
    c->open_fails = true;
    c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    ms_until([&] { return out.sink_for_tests().ended_unexpectedly(); }, 30000);
    std::atomic<int> sent{0};
    std::thread sender([&] { for (int i = 0; i < 20; ++i) { out.send_short(0x00400090u | (static_cast<uint32_t>(40 + i) << 8)); ++sent; } });
    eventually([&] { return sent.load() >= 7; });   // the buffer of 8 holds 7: the sender has reached the full buffer
    Sleep(300);
    const int before = sent.load();
    CHECK_MSG(before >= 7, "Wait, buffer full during the gap: the sender got as far as the full buffer (%d of 20 sent)", before);
    CHECK_MSG(before <= 9, "Wait, buffer full during the gap: the sender waits (%d of 20 sent)", before);
    const Allow close_lim;
    const auto t0 = std::chrono::steady_clock::now();
    out.close();   // releases the waiting sender, then stops the retries
    sender.join();
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK_MSG(ms < close_lim(300), "Wait: Stop during the gap releases the sender and returns in %lld ms (limit 300)", ms);
}

// (review P2-1): a setting that restarts the sound output (the buffer size here; the fixed delay, "Keep up" and "Reset all
// settings" restart it the same way) while the device is missing. The restart fails; the output must stay "lost" (the line stays, Drop
// counts "no sound output") and the retries must go on, so the sound returns by itself once a device works again. Before the fix the
// failed restart cleared the flag: the retries stopped for good and the line went away although there was still no sound.
// "Mono", "16,000 Hz" or "Reset all settings" chosen while the player opens Sonivox on a thread of its own
// (open_may_block). The fake device's on_open runs inside open(), after the synth has started with the build chosen at that moment and
// before the open ends: the window's choice made there must be the build that plays when the open ends (before an earlier change it was
// only stored, and the synth kept the build from before the tick while the box showed the new choice).
void test_sonivox_speed_during_open()
{
    CHECK_MSG(android::SonivoxSynth::library_for(true, false) != android::SonivoxSynth::library_for(false, false),
              "speed during open: this build has a separate mono Sonivox build (else the checks below prove nothing)");
    for (int kind = 0; kind < 2; ++kind) {   // 0: a box ticked; 1: Reset all settings (Mono back to automatic)
        std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
        SonivoxWinOutput out;
        out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
        std::string err;
        const int flip = out.settings().mono_on() ? 0 : 1;
        if (kind == 1) CHECK(out.set_speed(flip, -1, err));   // closed: only stored; the reset during the open puts it back
        HANDLE inOpen = CreateEventW(nullptr, TRUE, FALSE, nullptr), release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE jobDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<int> pauses{0};
        c->on_open = [&] { if (pauses++ == 0) { SetEvent(inOpen); WaitForSingleObject(release, 30000); } };
        platform::OutputStatus st;
        std::thread opener([&] { st = out.open(0); });   // the player's open thread
        CHECK_MSG(WaitForSingleObject(inOpen, 30000) == WAIT_OBJECT_0, "speed during open (%d): the open reached the sound device", kind);
        const SonivoxWinOutput::RestartStart r = kind == 0 ? out.begin_speed_change(flip, -1, [jobDone] { SetEvent(jobDone); })
                                                           : out.begin_reset(err, [jobDone] { SetEvent(jobDone); });
        SetEvent(release);
        opener.join();
        if (r == SonivoxWinOutput::kRestartStarted) CHECK(WaitForSingleObject(jobDone, 30000) == WAIT_OBJECT_0);
        out.wait_for_job();
        CHECK_MSG(st.ok() && out.is_open(), "speed during open (%d): the open worked (%s)", kind, st.message.c_str());
        CHECK(out.settings().mono.load() == (kind == 0 ? flip : -1));
        CHECK_MSG(out.synth().library() == android::SonivoxSynth::library_for(out.settings().mono_on(), out.settings().rate16k_on()),
                  "speed during open (%d): the build that plays is the newest choice (Mono %s now; start result %d)", kind,
                  out.settings().mono_on() ? "on" : "off", static_cast<int>(r));
        out.close();
        c->on_open = nullptr;
        CloseHandle(inOpen); CloseHandle(release); CloseHandle(jobDone);
    }
    {   // stress: the box ticked at varied moments of opens on another thread (the fake device opens in about a millisecond)
        std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
        SonivoxWinOutput out;
        out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
        int wrong = 0, busy = 0;
        for (int i = 0; i < 40; ++i) {
            const int want = (i & 1) ? 1 : 0;
            std::thread opener([&] { out.open(0); });
            if (i % 4) Sleep(static_cast<DWORD>(i % 4) - 1);
            if (out.begin_speed_change(want, -1, nullptr) == SonivoxWinOutput::kRestartBusy) ++busy;
            opener.join();
            out.wait_for_job();
            if (out.synth().library() != android::SonivoxSynth::library_for(out.settings().mono_on(), out.settings().rate16k_on())) ++wrong;
            out.close();
        }
        CHECK_MSG(wrong == 0 && busy == 0, "speed during open, stress: %d of 40 opens kept a build other than the newest choice (%d refused as busy)", wrong, busy);
    }
    {   // the player closing Sonivox (another output chosen) while a Mono restart runs: how long the window thread waits
        std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
        SonivoxWinOutput out;
        out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
        CHECK(out.open(0).ok());
        std::atomic<bool> holdOpen{false}, inHold{false};   // a restart whose open is held until the test lets it go (at most 20 s)
        c->on_open = [&] {
            if (!holdOpen.load()) return;
            inHold = true;
            const auto h0 = std::chrono::steady_clock::now();
            while (holdOpen.load() && std::chrono::steady_clock::now() - h0 < std::chrono::seconds(20)) Sleep(2);
        };
        holdOpen = true;
        const int flip = out.settings().mono_on() ? 0 : 1;
        CHECK(out.begin_speed_change(flip, -1, nullptr) == SonivoxWinOutput::kRestartStarted);
        eventually([&] { return inHold.load(); });
        CHECK_MSG(inHold.load(), "close during a Mono restart: the restart is opening the sound device");
        const Allow close_lim;
        const auto t0 = std::chrono::steady_clock::now();
        out.close();
        const long long close_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        holdOpen = false;
        out.wait_for_job();
        std::printf("  close() during a Mono restart waited %lld ms (restart's open held until close() returned); open afterwards: %s\n", close_ms, out.is_open() ? "yes" : "no");
        // the window thread must not wait for the restart's bank load, and the close still happens
        CHECK_MSG(close_ms < close_lim(100), "close during a Mono restart: returns at once (took %lld ms, limit 100; the restart's open is held)", close_ms);
        CHECK_MSG(!out.is_open(), "close during a Mono restart: the synth is closed once the restart ends");
        // closed and chosen again during the restart: it stays open, with the new build
        CHECK(out.open(0).ok());
        inHold = false;
        holdOpen = true;
        CHECK(out.begin_speed_change(flip ? 0 : 1, -1, nullptr) == SonivoxWinOutput::kRestartStarted);
        eventually([&] { return inHold.load(); });
        CHECK_MSG(inHold.load(), "close then open during a Mono restart: the restart is opening the sound device");
        const Allow close2_lim;
        const auto t1 = std::chrono::steady_clock::now();
        out.close();
        const long long close2_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
        const long long close2_limit = close2_lim(100);
        std::thread reopen([&] { out.open(0); });   // the player's open thread (open_may_block: a restart runs)
        Sleep(50);   // the open thread gets going while the restart is still held
        holdOpen = false;
        reopen.join();
        out.wait_for_job();
        CHECK_MSG(close2_ms < close2_limit && out.is_open(), "close then open during a Mono restart: close took %lld ms (limit 100), open afterwards: %s",
                  close2_ms, out.is_open() ? "yes" : "no");
        CHECK_MSG(out.synth().library() == android::SonivoxSynth::library_for(out.settings().mono_on(), out.settings().rate16k_on()),
                  "close then open during a Mono restart: the build that plays is the newest choice");
        c->on_open = nullptr;
        out.close();
        CHECK_MSG(!out.is_open(), "close after the restarts: closed");
    }
}

void test_sonivox_setting_during_loss()
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    out.set_event_buffer(evbuf_checks::make(64, WhenFull::Drop, EventThreadMode::SameAsAudio));
    CHECK(out.open(0).ok());
    eventually([&] { return out.sink_for_tests().frames_written() > 0; });
    c->open_fails = true;
    c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;
    ms_until([&] { return midibn::synths::SinkReopener::any_lost(); }, 30000);
    std::string err;
    CHECK_MSG(!out.set_ahead_ms(60, err) && !err.empty(), "the restart fails while there is no device (%s)", err.c_str());
    const auto tried = out.sink_for_tests().reopen_attempts();
    eventually([&] { return out.sink_for_tests().reopen_attempts() > tried; });   // the helper thread has tried again after the failed restart
    CHECK_MSG(out.sink_for_tests().ended_unexpectedly() && midibn::synths::SinkReopener::any_lost() && out.live().ended,
        "after the failed restart the output still counts as lost (the line stays)");
    out.send_short(0x00403C90u);
    CHECK_MSG(out.live().dropped_no_output == 1, "Drop still counts it as no sound output (%llu)", (unsigned long long)out.live().dropped_no_output);
    // review P3-1: the statistics keep the last device's name and rate while it is lost (they read ", 0 Hz" before)
    CHECK_MSG(out.live().device == "Fake device" && out.live().rate == midibn::android::SonivoxSynth::kSampleRate, "while lost: %s, %d Hz",
        out.live().device.c_str(), out.live().rate);
    // review P2-3: the synth app's own note releases while lost (Drop) are covered by the owed release of every note, not counted
    const uint8_t off[3] = { 0x80, 60, 0 };
    for (int i = 0; i < 100; ++i) CHECK(out.deliver_release_at(off, 3, 0));
    CHECK_MSG(out.live().dropped_no_output == 1, "the app's own releases are not counted as dropped (%llu)", (unsigned long long)out.live().dropped_no_output);
    const long long t_tries = ms_until([&] { return out.sink_for_tests().reopen_attempts() >= 1; }, 30000);
    CHECK_MSG(out.sink_for_tests().reopen_attempts() >= 1, "the retries go on after the failed restart (%lld ms)", t_tries);
    c->fail_code = 0;
    c->open_fails = false;
    const Allow back_lim; const long long back_ms = ms_until([&] { return !out.sink_for_tests().ended_unexpectedly(); }, 30000);
    CHECK_MSG(!out.sink_for_tests().ended_unexpectedly() && out.sink_for_tests().running() && back_ms < back_lim(1600),
        "the sound returns %lld ms after a device appears (limit 1600)", back_ms);
    CHECK_MSG(out.sink_for_tests().info().ahead_frames == static_cast<uint32_t>(60 * midibn::android::SonivoxSynth::kSampleRate / 1000),
        "it reopens with the new buffer size (%u frames)", out.sink_for_tests().info().ahead_frames);
    ms_until([&] { return !midibn::synths::SinkReopener::any_lost(); }, 30000);
    CHECK(!midibn::synths::SinkReopener::any_lost());
    // A restart that fails while the device still works (it went away at that moment) also leaves the output lost and retried.
    c->open_fails = true;
    CHECK(!out.set_ahead_ms(80, err));
    CHECK(out.sink_for_tests().ended_unexpectedly());
    c->open_fails = false;
    ms_until([&] { return !out.sink_for_tests().ended_unexpectedly(); }, 30000);
    CHECK_MSG(!out.sink_for_tests().ended_unexpectedly() && out.sink_for_tests().running(), "and the sound returns by itself");
    out.close();
    CHECK(!midibn::synths::SinkReopener::any_lost());
}


// (review P2-5): Windows chooses another default playback device while the old one still works (headphones plugged back
// in). The output moves to the new default by itself, on the same thread: it never counts as lost and it keeps rendering. If the new
// device cannot be opened, the output ends as for a lost device, and the retries bring it back.
void test_wasapi_default_device_change()
{
    FakeSinkRig r;
    CHECK(r.start());
    eventually([&] { return r.calls.load() > 0; });
    r.c->device_no = 2;
    const Allow lim;
    r.c->default_changed = true;
    const long long ms = ms_until([&] { return r.sink.device_switches() >= 1; }, 30000);
    std::printf("  moved to the new default device after %lld ms\n", ms);
    CHECK_MSG(r.sink.device_switches() == 1 && ms < lim(300), "moves to the new default (%lld ms)", ms);
    const uint64_t calls = r.calls.load();
    eventually([&] { return r.calls.load() > calls; });
    CHECK_MSG(r.calls.load() > calls && !r.sink.ended_unexpectedly() && r.sink.running(), "it plays on, never counted as lost");
    CHECK(r.c->opens.load() == 2 && r.sink.info().device == "Fake device 2");
    // the new default cannot be opened: an unexpected end, then the usual reopen
    r.c->open_fails = true;
    r.c->default_changed = true;
    { const Allow lim; CHECK(r.wait_ended() <= lim(300)); }
    CHECK_MSG(r.sink.end_detail().find("new default") != std::string::npos, "the detail says why: %s", r.sink.end_detail().c_str());
    r.c->open_fails = false;
    std::string e, d;
    CHECK(r.sink.reopen(e, d) && r.sink.running() && !r.sink.ended_unexpectedly());
    r.sink.stop();
    CHECK(!r.sink.ended_unexpectedly());
}
#endif

#ifdef MIDIBN_HAVE_WAVEOUT_SINK
// (review P2-6): the XP builds' waveOut output on this PC's real default device (it plays silence), with the faults a lost
// device can cause put in by the test: a failed write ends the output; a driver that stops finishing buffers ends it within about a
// second (the new watchdog; it waited for good before); a failed start counts as lost; a device that opens but refuses the first write
// is not a successful reopen; and each time reopen() brings it back.
void test_waveout_device_lost()
{
    WaveOutSink s;
    std::atomic<uint64_t> calls{0};
    std::string e, d;
    auto render = [&calls](void* out, uint32_t frames) { std::memset(out, 0, static_cast<size_t>(frames) * 4); ++calls; };
    if (!s.start(22050, false, 80, render, e, d)) { std::printf("  no waveOut device here (%s): skipped\n", d.c_str()); not_run("the waveOut output"); return; }
    auto until = [&s](bool ended, int limit_ms) {
        const auto t0 = std::chrono::steady_clock::now();
        while (s.ended_unexpectedly() != ended && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(limit_ms)) Sleep(2);
        return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    };
    const WaveOutSink::Info info = s.info();
    CHECK(s.running() && !s.ended_unexpectedly() && info.rate == 22050);
    // 1. a write fails
    s.set_fault_for_tests(WaveOutSink::kFaultWrite);
    const Allow lim1;
    const long long t1 = until(true, 30000);
    CHECK_MSG(s.ended_unexpectedly() && t1 < lim1(500) && s.end_detail().find("waveOutWrite") != std::string::npos, "write failure ends it (%lld ms: %s)", t1, s.end_detail().c_str());
    CHECK_MSG(s.info().rate == 22050, "the last device stays shown while lost");
    CHECK(s.reopen_due(0));
    // the device opens but refuses the first write: not a successful reopen
    CHECK(!s.reopen(e, d) && s.ended_unexpectedly() && s.reopened() == 0 && s.reopen_attempts() == 1);
    s.set_fault_for_tests(0);
    CHECK(s.reopen(e, d) && s.running() && !s.ended_unexpectedly() && s.reopened() == 1);
    // 2. the driver stops finishing buffers (no error at all)
    s.set_fault_for_tests(WaveOutSink::kFaultStall);
    const Allow lim2;
    const long long t2 = until(true, 30000);
    CHECK_MSG(s.ended_unexpectedly() && t2 >= 800 && t2 < lim2(1600) && s.end_detail().find("no sound buffer finished") != std::string::npos,
        "a silent stall ends it after about a second (%lld ms: %s)", t2, s.end_detail().c_str());
    s.set_fault_for_tests(0);
    CHECK(s.reopen(e, d) && !s.ended_unexpectedly() && s.reopened() == 2);
    // 3. a restart (a setting) while the device is missing: the failed start counts as lost (review P2-1), the retries can bring it back
    s.set_fault_for_tests(WaveOutSink::kFaultOpen);
    CHECK(!s.start(22050, false, 120, render, e, d) && s.ended_unexpectedly() && s.reopen_due(0));
    s.set_fault_for_tests(0);
    CHECK(s.reopen(e, d) && s.running() && !s.ended_unexpectedly());
    const uint64_t c0 = calls.load();
    for (int w = 0; w < 15000 && calls.load() <= c0; ++w) Sleep(2);   // at most 30 s
    CHECK_MSG(calls.load() > c0, "it renders again after the reopen");
    s.stop();
}
#endif

#if defined(MIDIBN_HAVE_WASAPI_SINK) && defined(MIDIBN_HAVE_WAVEOUT_SINK)
// (project decision): the XP builds' output picks WASAPI on Windows 7 and later and waveOut on XP and Vista. Here: the pick
// follows the Windows version; with the test switch MIDIBN_TEST_XP_PATHS it picks waveOut, takes no float, and Sonivox plays through it.
void test_chosen_sink()
{
    unsigned major = 0, minor = 0;
    windows_version(major, minor);
    const bool win7 = major > 6 || (major == 6 && minor >= 1);
    {
        ChosenSink s;
        CHECK_MSG(wasapi_usable_here() == win7 && s.uses_wasapi() == win7 && s.takes_float() == win7,
            "Windows %u.%u: WASAPI %s", major, minor, s.uses_wasapi() ? "chosen" : "not chosen");
    }
    SetEnvironmentVariableW(L"MIDIBN_TEST_XP_PATHS", L"1");
    {
        ChosenSink s;
        CHECK_MSG(!wasapi_usable_here() && !s.uses_wasapi() && !s.takes_float(), "the test switch picks waveOut, 16-bit");
        SonivoxWinOutput out;
        if (!out.open(0).ok()) {
            std::printf("  no waveOut device here: Sonivox on waveOut skipped\n"); not_run("Sonivox on waveOut");
        } else {
            CHECK_MSG(!out.sink_for_tests().uses_wasapi(), "Sonivox's output is waveOut with the switch");
            out.send_short(0x00403C90u);
            eventually([&] { return out.sink_for_tests().frames_written() > 0; });
            const SinkInfo info = out.sink_for_tests().info();
            CHECK_MSG(out.sink_for_tests().running() && !info.is_float && !info.device.empty() && out.sink_for_tests().frames_written() > 0,
                "Sonivox plays on waveOut (16-bit %d, device \"%s\", %llu frames written)", info.is_float ? 0 : 1, info.device.c_str(),
                static_cast<unsigned long long>(out.sink_for_tests().frames_written()));
            out.send_short(0x00003C80u);
        }
    }
    SetEnvironmentVariableW(L"MIDIBN_TEST_XP_PATHS", nullptr);
    CHECK_MSG(wasapi_usable_here() == win7, "the switch removed: the pick follows Windows again");
}

#endif

} // namespace

// On a crash, print the addresses (as offsets in this program, to be looked up in the linker map) instead of just dying.
static LONG WINAPI crash_filter(EXCEPTION_POINTERS* p)
{
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    std::fprintf(stderr, "CRASH code %08lX at +0x%llX, address touched 0x%llX\n", p->ExceptionRecord->ExceptionCode,
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p->ExceptionRecord->ExceptionAddress) - base),
        p->ExceptionRecord->NumberParameters > 1 ? static_cast<unsigned long long>(p->ExceptionRecord->ExceptionInformation[1]) : 0ull);
    void* frames[24];
    typedef USHORT(WINAPI * CaptureFn)(ULONG, ULONG, PVOID*, PULONG);   // found at run time: the Windows XP SDK headers do not declare it
    CaptureFn capture = reinterpret_cast<CaptureFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "RtlCaptureStackBackTrace")));
    const USHORT n = capture ? capture(0, 24, frames, nullptr) : 0;
    for (USHORT i = 0; i < n; ++i) std::fprintf(stderr, "  frame %u +0x%llX\n", i, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i]) - base));
    return EXCEPTION_EXECUTE_HANDLER;
}

// how fast the CALLER's send call returns on the real integrated synth (sound on, default device), per event-buffer
// setting. `--sendrate sonivox|bassmidi [seconds per row, default 1.5] [bass folder]`. Measurement only; no product code.
static void sendrate_ready(SonivoxWinOutput&) {}
template <class Out, class Setup>
static bool sendrate_rows(const char* synthName, double secs, Setup setup)
{
    using namespace midibn::output;
    struct Row { uint32_t size; WhenFull full; IntakeMode intake; const char* label; };
    const Row rows[] = {
        { 4096, WhenFull::Drop, IntakeMode::Immediately, "size 4096, Drop newest events, own thread" },
        { 4096, WhenFull::Wait, IntakeMode::Immediately, "size 4096, Wait, own thread" },
        { 1000000, WhenFull::Drop, IntakeMode::Immediately, "size 1,000,000, Drop newest, own thread" },
        { 1000000, WhenFull::Wait, IntakeMode::Immediately, "size 1,000,000, Wait, own thread" },
        { 2, WhenFull::Drop, IntakeMode::PerBlock, "size 2, Drop newest, taken once per audio block (buffer nearly always full: pure drop path)" },
        { 4096, WhenFull::Drop, IntakeMode::PerBlock, "size 4096, Drop newest, once per audio block" },
        { 4096, WhenFull::DropOldest, IntakeMode::Immediately, "default: size 4096, Drop oldest events, own thread" },
        { 4096, WhenFull::DropOldestNotes, IntakeMode::Immediately, "size 4096, Drop oldest notes, own thread" },
    };
    for (int kind = 0; kind < 2; ++kind) {
        std::printf("--- %s, messages: %s\n", synthName, kind == 0 ? "controller changes (almost no synth work)" : "note on / note off pairs, 16 channels");
        for (const Row& r : rows) {
            struct TraceEnd { ~TraceEnd() { if (std::getenv("MIDIBN_TRACE")) std::printf("    [destroyed]\n"); } } trace_end;
            if (std::getenv("MIDIBN_TRACE")) std::printf("    [construct]\n");
            Out out; setup(out);
            if (std::getenv("MIDIBN_TRACE")) std::printf("    [constructed]\n");
            EventBufferSettings s; s.size = r.size; s.when_full = r.full; s.intake = r.intake; s.wait_limit_ms = 0;
            out.set_event_buffer(s);
            if (std::getenv("MIDIBN_TRACE")) std::printf("    [configured]\n");
            if (std::getenv("MIDIBN_TRACE")) std::printf("    [open]\n");
            if (!out.open(0).ok()) { std::printf("open failed: NOT MEASURED\n"); return false; }
            if (std::getenv("MIDIBN_TRACE")) std::printf("    [ready]\n");
            sendrate_ready(out);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            const auto t0 = std::chrono::steady_clock::now();
            uint64_t n = 0;
            double elapsed = 0;
            for (;;) {
                for (int k = 0; k < 256; ++k, ++n) {
                    const uint32_t ch = static_cast<uint32_t>(n % 16), key = static_cast<uint32_t>((n >> 1) % 100) + 10;
                    const uint32_t m = kind == 0 ? (0xB0u | ch | (21u << 8) | (static_cast<uint32_t>(n % 128) << 16))
                                                 : ((n & 1) ? (0x80u | ch | (key << 8)) : (0x90u | ch | (key << 8) | (100u << 16)));
                    out.send_short(m);
                }
                elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                if (elapsed >= secs) break;
            }
            const auto st = out.event_stage().stats();
            std::printf("  %-98s calls %12.0f/s (%6.1f ns each)  queued %11.0f/s  dropped %5.1f%%  waited %llu\n", r.label, n / elapsed, elapsed * 1e9 / n,
                st.queued / elapsed, n ? 100.0 * st.dropped / n : 0.0, (unsigned long long)st.waited);
            const bool tr = std::getenv("MIDIBN_TRACE") != nullptr;   // hang hunting: say which step is running
            if (tr) std::printf("    [reset]\n");
            out.reset();
            if (tr) std::printf("    [panic]\n");
            out.panic();
            if (tr) std::printf("    [close]\n");
            out.close();
            if (tr) std::printf("    [closed]\n");
        }
    }
    return true;
}

#define MIXALL_EXPECT_ON 0xd7a2242887608efdULL
#define MIXALL_EXPECT_OFF 0x9c09a0c3dbd133b1ULL
// the final mix's shortcuts (a silent block written as silence at once; no per-frame division while the volume is steady) must give
// exactly the same audio as before. One hash over silence, 4 steady voices, a steady 70 % volume, a ramp to 40 %, silence again, with the limiter
// on and off; the expected values were taken with the code before the change.
static uint64_t mixall_run(bool limiter, bool bench, double* silence_x, double* voices_x)
{
    SonivoxWinOutput out;
    android::SonivoxSynth& s = out.synth();
    s.set_time_source([] { return static_cast<uint64_t>(g_now); });
    s.settings().set_limiter_on(limiter);
    s.settings().set_voice_limit(256); s.settings().set_same_key_limit(2);   // DD-648: the sums were recorded with these, the starting values then
    std::string err;
    if (!s.init(err) || !s.is_ready()) { std::printf("Sonivox did not start: %s\n", err.c_str()); return 0; }
    const int cb = 441;
    std::vector<int16_t> pcm(static_cast<size_t>(cb) * 2);
    uint64_t h = 1469598103934665603ULL;
    int64_t k = 0;
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    auto stretch = [&](int blocks, double* x) {
        QueryPerformanceCounter(&a);
        for (int i = 0; i < blocks; ++i, ++k) {
            g_now = k * 20000;
            s.render(pcm.data(), cb);
            for (int16_t v : pcm) { h ^= static_cast<uint16_t>(v); h *= 1099511628211ULL; }
        }
        QueryPerformanceCounter(&b);
        // cost of rendering one second of audio, in milliseconds (a block is 20 ms)
        if (x) *x = (static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart) / (blocks * 0.02);
    };
    const int n = bench ? 1500 : 60;
    stretch(n, silence_x);
    for (int key : { 60, 64, 67, 72 }) { const uint8_t on[3] = { 0x90, static_cast<uint8_t>(key), 100 }; g_now = k * 20000; s.push(on, 3); }
    stretch(n, voices_x);
    s.settings().set_volume_percent(70);
    stretch(n, nullptr);
    s.settings().set_volume_percent(40);
    stretch(n, nullptr);
    for (int key : { 60, 64, 67, 72 }) { const uint8_t off[3] = { 0x80, static_cast<uint8_t>(key), 0 }; g_now = k * 20000; s.push(off, 3); }
    stretch(n * 2, nullptr);
    const uint8_t aso[3] = { 0xB0, 120, 0 }; g_now = k * 20000; s.push(aso, 3);
    stretch(n, nullptr);
    return h;
}
// a sound bank whose path has 260 characters or more opens (its samples beside it too), and the statistics name it whole
// (its name is 612 bytes long in UTF-8; the line was cut at 399, in the middle of a character).
void test_sonivox_long_bank_path()
{
    TempFilesTurn turn;
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = L"\\\\?\\" + std::wstring(tmp) + L"midibn-revfm5-" + std::wstring(180, L'd');
    const std::wstring name = std::wstring(200, static_cast<wchar_t>(0x97F3));
    const std::wstring sfz_path = dir + L"\\" + name + L".sfz", wav_path = dir + L"\\tone.wav";
    auto write = [](const std::wstring& p, const void* bytes, DWORD n) {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD w = 0; if (h != INVALID_HANDLE_VALUE) { WriteFile(h, bytes, n, &w, nullptr); CloseHandle(h); } return w == n && n != 0; };
    CreateDirectoryW(dir.c_str(), nullptr);
    std::vector<uint8_t> wav;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) wav.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    auto u16 = [&](uint32_t v) { wav.push_back(static_cast<uint8_t>(v)); wav.push_back(static_cast<uint8_t>(v >> 8)); };
    auto tag = [&](const char* t) { for (int i = 0; i < 4; ++i) wav.push_back(static_cast<uint8_t>(t[i])); };
    const uint32_t samples = 4000;
    tag("RIFF"); u32(36 + samples * 2); tag("WAVE"); tag("fmt "); u32(16); u16(1); u16(1); u32(22050); u32(44100); u16(2); u16(16); tag("data"); u32(samples * 2);
    for (uint32_t i = 0; i < samples; ++i) u16(static_cast<uint32_t>(static_cast<int>((i % 100) * 200) - 10000) & 0xFFFFu);
    const char text[] = "<region> sample=tone.wav key=60\n";
    CHECK(write(wav_path, wav.data(), static_cast<DWORD>(wav.size())) && write(sfz_path, text, sizeof(text) - 1));
    const std::wstring plain = sfz_path.substr(4);   // as the file dialog and synth.ini give it
    CHECK(plain.size() >= 400);
    SonivoxWinOutput o;
    std::string error;
    const bool loaded = o.select_dls_file(plain, error);
    CHECK_MSG(loaded, "a bank with a path of %u characters loads (%s)", static_cast<unsigned>(plain.size()), error.c_str());
    if (!loaded) o.select_dls_file(sfz_path, error);   // the unrepaired program: the second check still runs
    CHECK(o.open_offline(error));
    bool whole = false;
    std::string want;
    for (int i = 0; i < 200; ++i) want += "\xE9\x9F\xB3";
    want = "Sounds: " + want + ".sfz";
    for (const std::string& line : o.statistics().lines) if (line.size() >= want.size() && line.compare(line.size() - want.size(), want.size(), want) == 0) whole = true;
    CHECK_MSG(whole, "the statistics give the bank's whole name");
    o.close();
    DeleteFileW(sfz_path.c_str()); DeleteFileW(wav_path.c_str());
    CHECK(RemoveDirectoryW(dir.c_str()) != 0);
}

// right-click CLIP with the volume at its highest: the sentence no longer says the loudest part reaches full scale.
void test_sonivox_normalize_at_the_highest_volume()
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    out.set_volume(200);
    CHECK(out.open(0).ok());
    out.send_short(0x001E3C90u);
    eventually([&] { return out.live().peak_db > -29.0; });
    const double peak = out.live().peak_db;
    CHECK_MSG(peak > -29.0 && peak < -1.0, "one note at 200 %% measures %.1f dB (wanted: between -29 and -1)", peak);
    const std::string said = out.clip_normalize();
    CHECK_MSG(out.settings().volume_percent.load() == 200 && said.find("the highest there is") != std::string::npos && said.find("just under full scale") == std::string::npos,
        "at the highest volume it says so (\"%s\")", said.c_str());
    // once it is silent, a new playback, a jump and Reset statistics start the highest level again (it stayed after a jump)
    out.send_short(0x001E3C90u);
    eventually([&] { return out.live().peak_db > -60; });
    CHECK_MSG(out.live().peak_db > -60, "an old highest level is there (%.1f dB)", out.live().peak_db);
    out.send_short(0x000078B0u);   // all sound off
    eventually([&] { out.restart_statistics(); return out.live().peak_db <= -90; });
    CHECK_MSG(out.live().peak_db <= -90, "the highest level starts again with the other figures (%.1f dB)", out.live().peak_db);
    out.close();
}

// Windows refuses the thread that opens a lost sound output again (seen for threads on Windows 98): start() returns, and
// the synth plays on without that thread. The refusal is real: no 1 MB stretch of address space is left for a stack meanwhile.
// a lost device is tried again at once (it took a second), then about once a second; so is a device that opens and fails again.
void test_first_try_at_once()
{
    std::shared_ptr<FakeStreamControl> c = std::make_shared<FakeStreamControl>();
    SonivoxWinOutput out;
    out.sink_for_tests().set_stream_factory([c]() { return std::unique_ptr<WasapiStream>(new FakeStream(c)); });
    CHECK(out.open(0).ok());
    eventually([&] { return out.sink_for_tests().frames_written() > 0; });
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));   // it has played for longer than the wait between two tries
    const Allow lim;
    c->fail_code = AUDCLNT_E_DEVICE_INVALIDATED;   // opening still works, but the sound ends again each time
    const long long first_ms = ms_until([&] { return c->opens.load() >= 2; }, 30000);
    CHECK_MSG(first_ms < lim(700), "the first try comes %lld ms after the loss (limit 700)", first_ms);
    const int from = c->opens.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(3300));
    const int tries = c->opens.load() - from;
    CHECK_MSG(tries >= 1 && tries <= 4, "a device that fails every time is tried about once a second (%d in 3.3 s)", tries);
    c->fail_code = 0;
    const long long back_ms = ms_until([&] { return !out.sink_for_tests().ended_unexpectedly(); }, 30000);
    CHECK_MSG(!out.sink_for_tests().ended_unexpectedly(), "the sound returns (%lld ms)", back_ms);
    out.close();
}

void test_reopener_thread_refused()
{
    if (sizeof(void*) != 4) { std::printf("reopen thread refused: NOT RUN (32-bit builds only: filling a 64-bit address space may slow the whole PC)\n"); not_run("the refused reopen thread (32-bit builds only)"); return; }
    std::vector<void*> held;
    held.reserve(100000);
    midibn::synths::SinkReopener r;
    for (size_t size = static_cast<size_t>(1) << 30; size >= (1u << 16) && held.size() < held.capacity();) {
        void* p = VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
        if (p) held.push_back(p); else size /= 2;
    }
    bool thrown = false, refused = false, threw_out = false;
    try { std::thread t([] {}); t.join(); } catch (const std::system_error&) { refused = true; }
    try { r.start([] {}); } catch (const std::system_error&) { threw_out = true; }
    thrown = threw_out;
    const bool running = r.running();
    for (void* p : held) VirtualFree(p, 0, MEM_RELEASE);
    CHECK_MSG(refused, "Windows refuses a thread in this test");
    CHECK_MSG(!thrown && !running, "the refused reopen thread does not stop the synth's start");
    r.stop();
    std::atomic<int> ticks{0};
    r.start([&] { ++ticks; }, 1);
    eventually([&] { return ticks.load() > 0; });
    CHECK_MSG(ticks.load() > 0, "later the thread runs again");
    r.stop();
}

static void test_sonivox_mixall()
{
    const uint64_t on = mixall_run(true, false, nullptr, nullptr), off = mixall_run(false, false, nullptr, nullptr);
    std::printf("mix hash limiter on %016llx off %016llx\n", (unsigned long long)on, (unsigned long long)off);
    CHECK(on == MIXALL_EXPECT_ON && off == MIXALL_EXPECT_OFF);
}
static bool bench_sonivox_mixall()
{
    for (int limiter = 1; limiter >= 0; --limiter) {
        double sil = 0, vox = 0;
        if (mixall_run(limiter != 0, true, &sil, &vox) == 0) { std::printf("NOT MEASURED\n"); return false; }
        std::printf("limiter %s: render ms per second of audio: silence %.4f, 4 voices %.4f\n", limiter ? "on" : "off", sil, vox);
    }
    return true;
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

// Windows: Reset all settings puts "Mono" and "16,000 Hz" back to automatic, and the synth restarts when that is another Sonivox build.
static void svlite_reset_check()
{
    SonivoxWinOutput a;
#ifdef MIDIBN_HAVE_WASAPI_SINK
    std::shared_ptr<FakeStreamControl> fake = std::make_shared<FakeStreamControl>();
    a.sink_for_tests().set_stream_factory([fake]() { return std::unique_ptr<WasapiStream>(new FakeStream(fake)); });
    const bool must_restart = wasapi_here();   //
#else
    const bool must_restart = false;
#endif
    std::string err;
    CHECK(a.open_offline(err));
    const MIDIBN_SvLib* std_lib = android::SonivoxSynth::library_for(false, false);   // the desktop's automatic = class 5 = both off
    CHECK(a.synth().library() == std_lib);
    a.settings().set_mono(1);
    a.settings().set_rate16k(1);
    CHECK(a.settings().mono.load() == 1 && a.settings().rate16k.load() == 1);
    const bool ok = a.reset_settings(err);   // restarts through the real sound output when the build differs; a missing device is reported, not a failure of the check
    CHECK(a.settings().mono.load() == -1 && a.settings().rate16k.load() == -1);
    CHECK_MSG(ok || !must_restart, "the reset restarts the synth: %s", err.c_str());
    if (ok) CHECK(a.synth().library() == std_lib);
    else std::printf("svlite_reset_check: restart reported: %s\n", err.c_str());
    a.close();
#ifdef MIDIBN_HAVE_WASAPI_SINK
    if (must_restart) {   // open_offline() above does not count as open, so nothing restarted there
        SonivoxWinOutput b;
        b.sink_for_tests().set_stream_factory([fake]() { return std::unique_ptr<WasapiStream>(new FakeStream(fake)); });
        b.settings().set_mono(1);
        CHECK(b.open(0).ok() && b.synth().library() == android::SonivoxSynth::library_for(true, false) && b.synth().library() != std_lib);
        CHECK_MSG(b.reset_settings(err), "the reset restarts the open synth: %s", err.c_str());
        CHECK(b.is_open() && b.synth().library() == std_lib);
        b.close();
    }
#endif
}

void test_sonivox_long_bank_path(); void test_first_try_at_once(); void test_reopener_thread_refused(); void test_sonivox_normalize_at_the_highest_volume();
int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "autobuf") { test_sonivox_automatic_buffer(); std::printf("%d checks, %d failures\n", g_checks, g_fail); return g_fail ? 1 : 0; }
    if (argc >= 2 && std::string(argv[1]) == "--first-try") {   // these tests alone
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        test_first_try_at_once(); test_sonivox_reopen_after_loss(WhenFull::Wait, "Wait"); test_sonivox_reopen_after_loss(WhenFull::Drop, "Drop");
        std::printf("%d checks, %d failures\n", g_checks, g_fail); return g_fail == 0 ? 0 : 1; }
    if (argc >= 2 && std::string(argv[1]) == "--revfm5") {   // these tests alone
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::printf("long path\n"); test_sonivox_long_bank_path(); std::printf("thread refused\n"); test_reopener_thread_refused();
        std::printf("highest volume\n"); test_sonivox_normalize_at_the_highest_volume(); std::printf("seek\n");
        test_sonivox_reopen_after_loss(WhenFull::Wait, "Wait");
        std::printf("%d checks, %d failures\n", g_checks, g_fail); return g_fail == 0 ? 0 : 1; }
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(crash_filter);
    // The queue-count, device-loss and priority checks are timing-sensitive; a run beside a build at Idle priority failed them at random. A higher
    // priority class for this program (no sleep added, no check weakened) makes the run independent of machine load.
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    if (argc >= 2 && std::string(argv[1]) == "--svcatch") {   // this test alone, and the catch-up-off render hashes (before/after comparison)
        sonivox_catchup_keeps_playing();
        for (int mode = 0; mode < 5; ++mode) for (int late = 0; late <= 100; late += 100) {
            const SvCatchRun r = sonivox_catchup_stall_run(mode, 0, late);
            std::printf("  catch-up off, when full %d, lateness limit %d: render hash %016llx, dropped %llu\n", mode, late, (unsigned long long)r.hash, (unsigned long long)r.dropped);
        }
        std::printf("%d checks, %d failed\n", g_checks, g_fail);
        return g_fail ? 1 : 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--bench-mix") return bench_sonivox_mixall() ? 0 : 2;   //
    if (argc >= 2 && std::string(argv[1]) == "--memory") return memory_report(argc >= 3 ? std::atoi(argv[2]) : 0);
    std::wstring folder;
    // the slowdown of the event buffer on the real built-in synth (sound on, default playback device).
    //   --evbuf-measure [song seconds, default 2] [cap seconds, default 12] [ctrl-50k|notes-40k|all] [csv file]
    if (argc >= 2 && std::string(argv[1]) == "--evbuf-measure") {
        const double secs = argc >= 3 ? std::atof(argv[2]) : 2.0;
        const double cap = argc >= 4 ? std::atof(argv[3]) : 12.0;
        const std::string only = argc >= 5 && std::string(argv[4]) != "all" ? argv[4] : "";
        FILE* csv = argc >= 6 ? std::fopen(argv[5], "w") : nullptr;
        if (argc >= 6 && !csv) { std::printf("NOT MEASURED: %s cannot be written\n", argv[5]); return 2; }
        timeBeginPeriod(1);   // 1 ms sleeps, as the player itself holds during playback (OmniMIDI's timing relies on it, as OmniMIDI does)
        const int rc = evbuf_checks::measure<SonivoxWinOutput>(secs, cap, only, csv, [](SonivoxWinOutput&) {});
        timeEndPeriod(1);
        if (csv) std::fclose(csv);
        return rc;
    }
    if (argc >= 3 && std::string(argv[1]) == "--sendrate") {
        const double secs = argc >= 4 ? std::atof(argv[3]) : 1.5;
        bool measured = false;
        const std::string which = argv[2];
        const bool known = which == "sonivox";   // BASSMIDI is not in this build
        if (!known || !(secs > 0)) { std::printf("NOT MEASURED: wanted --sendrate sonivox|bassmidi (private build only) [seconds per row] [bass folder]\n"); return 2; }
        timeBeginPeriod(1);
        if (std::string(argv[2]) == "sonivox") measured = sendrate_rows<SonivoxWinOutput>("Sonivox", secs, [](SonivoxWinOutput&) {});
        timeEndPeriod(1);
        return measured ? 0 : 2;
    }
    // the event buffer's thread-choice check alone, N times (a stress run under load; reports a stall instead of hanging).
    if (argc >= 3 && std::string(argv[1]) == "--thread-choice") {
        const int runs = std::atoi(argv[2]);
        if (runs < 1) { std::printf("NOT RUN: %s is not a number of runs\n", argv[2]); return 2; }
        for (int r = 0; r < runs; ++r) {
            const int before = g_fail;
            const auto t0 = std::chrono::steady_clock::now();
            evbuf_checks::thread_choice_while_waiting<SonivoxWinOutput>(true);
            std::printf("run %d: %s, %lld ms\n", r + 1, g_fail == before ? "ok" : "FAILED", (long long)evbuf_checks::ms_since(t0));
        }
        std::printf("%s: %d checks, %d failures\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
        return g_fail ? 1 : 0;
    }
    if (argc >= 3 && std::string(argv[1]) == "--smoke") {
        if (argc >= 4) { int n = MultiByteToWideChar(CP_ACP, 0, argv[3], -1, nullptr, 0); folder.assign(static_cast<size_t>(n), L'\0'); MultiByteToWideChar(CP_ACP, 0, argv[3], -1, &folder[0], n); folder.resize(static_cast<size_t>(n) - 1); }
        return smoke(argv[2], folder);
    }
    if (argc >= 2 && std::strncmp(argv[1], "--", 2) == 0) { std::printf("NOT RUN: unknown option or missing value: %s\n", argv[1]); return 2; }   // it was taken for the BASS folder
    if (argc >= 2) { int n = MultiByteToWideChar(CP_ACP, 0, argv[1], -1, nullptr, 0); folder.assign(static_cast<size_t>(n), L'\0'); MultiByteToWideChar(CP_ACP, 0, argv[1], -1, &folder[0], n); folder.resize(static_cast<size_t>(n) - 1); }
    // the WASAPI checks run where this build has the WASAPI output and Windows can use it (the XP builds on XP and Vista
    // print SKIPPED); the waveOut checks run where this build has the waveOut output.
#if defined(MIDIBN_HAVE_WASAPI_SINK) && defined(MIDIBN_HAVE_WAVEOUT_SINK)
    std::printf("XP builds' output: WASAPI on Windows 7 and later, waveOut otherwise\n"); test_chosen_sink();
    const bool wasapiHere = wasapi_usable_here();
#elif defined(MIDIBN_HAVE_WASAPI_SINK)
    const bool wasapiHere = true;
#endif
#ifdef MIDIBN_HAVE_WASAPI_SINK
    if (!wasapiHere) { std::printf("SKIPPED: the WASAPI output checks (this Windows is older than Windows 7, or MIDIBN_TEST_XP_PATHS is set)\n"); not_run("the WASAPI output"); }
    else {
    std::printf("WASAPI output: the sound device goes away\n"); test_wasapi_device_lost();
    std::printf("WASAPI output: opening again\n"); test_wasapi_reopen();
    std::printf("Sonivox: automatic sound buffer\n"); test_sonivox_automatic_buffer();
    std::printf("Sonivox: sound output lost and opened again (Drop newest events)\n"); test_sonivox_reopen_after_loss(WhenFull::Drop, "Drop");
    std::printf("Sonivox: sound output lost and opened again (Wait)\n"); test_sonivox_reopen_after_loss(WhenFull::Wait, "Wait");
    std::printf("Sonivox: the synth app's run hand-over while the sound output is lost (Drop newest events)\n"); test_sonivox_run_during_loss(WhenFull::Drop, "Drop");
    std::printf("Sonivox: the synth app's run hand-over while the sound output is lost (Wait)\n"); test_sonivox_run_during_loss(WhenFull::Wait, "Wait");
    std::printf("Sonivox: Stop while Wait waits in the gap\n"); test_sonivox_wait_stop_during_loss();
    std::printf("Sonivox: a setting restarts the output while the device is missing\n"); test_sonivox_setting_during_loss();
    std::printf("Sonivox: Mono / 16,000 Hz / Reset chosen during an open on another thread\n"); test_sonivox_speed_during_open();
    std::printf("WASAPI output: a new default playback device\n"); test_wasapi_default_device_change();
    }
#endif
#ifdef MIDIBN_HAVE_WAVEOUT_SINK
    std::printf("waveOut output (XP): the sound device goes away\n"); test_waveout_device_lost();
    std::printf("waveOut output (XP): at least 200 ms queued on Windows Vista, 60 ms on Windows 7 (P21-SND1217, P21-W7START2)\n");
    CHECK(waveout_ahead_floor_ms(6, 0) == 200);   // Vista
    CHECK(waveout_ahead_floor_ms(5, 1) == 0);     // XP
    CHECK(waveout_ahead_floor_ms(5, 2) == 0);     // XP x64 / Server 2003
    CHECK(waveout_ahead_floor_ms(6, 1) == 60);    // Windows 7
    CHECK(waveout_ahead_floor_ms(6, 2) == 0);     // Windows 8
    CHECK(waveout_ahead_floor_ms(6, 3) == 0);     // Windows 8.1
    CHECK(waveout_ahead_floor_ms(10, 0) == 0);    // Windows 10
    CHECK(waveout_ahead_floor_ms(4, 10) == 0);    // Windows 98
#endif
    std::printf("message conversion\n"); test_message_conversion();
    std::printf("send-group collection\n"); group_checks::run();   //
    std::printf("settings file\n"); test_ini();
    std::printf("Sonivox timing\n"); test_sonivox_sim();
    std::printf("Sonivox final mix: identical audio\n"); test_sonivox_mixall();   //
    std::printf("Sonivox overflow\n"); test_sonivox_overflow();
    std::printf("Sonivox notes never stuck\n"); test_sonivox_notes_never_stuck();   //
    std::printf("Sonivox reset clears Dropped\n"); test_sonivox_reset_clears_dropped();
    std::printf("Sonivox reset all settings\n"); test_sonivox_reset_settings();
    std::printf("Sonivox Voice cutting from the settings text\n"); test_sonivox_steal_rule_from_settings_text();   //
    std::printf("Sonivox mono / 16,000 Hz settings\n"); svlite_settings_checks<SonivoxWinOutput>(); svlite_render_checks<SonivoxWinOutput>(); svlite_reset_check();   //
    std::printf("Sonivox: live notes skip the song's queue\n"); live_skip_checks::run<SonivoxWinOutput>();
    std::printf("Sonivox: voice count past 255 voices\n"); voice_count_checks::run<SonivoxWinOutput>();   //
    std::printf("Sonivox gm.dls\n"); test_sonivox_gm_dls();
    std::printf("First try after a loss\n"); test_first_try_at_once();
    std::printf("REVFM5\n"); test_sonivox_long_bank_path(); test_reopener_thread_refused(); test_sonivox_normalize_at_the_highest_volume();
    std::printf("Sonivox failed bank keeps the choice\n"); test_sonivox_bank_failure_keeps_choice();
    std::printf("Sonivox public settings\n"); test_sonivox_public_settings();
    std::printf("Sonivox: stop all sound while sending\n"); evbuf_checks::stop_all_sound_while_sending<SonivoxWinOutput>();
    std::printf("Sonivox: stop all sound silences an idle synth\n"); evbuf_checks::stop_all_sound_silences_idle<SonivoxWinOutput>();
    std::printf("Sonivox: Wait line held at the size\n"); evbuf_checks::wait_line_held_at_the_size<SonivoxWinOutput>();   //
    std::printf("Sonivox event buffer\n"); evbuf_checks::run_integration_checks<SonivoxWinOutput, IniFile>();
    std::printf("%s: %d checks, %d failures%s%s\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail, g_not_run.empty() ? "" : "; NOT RUN here: ", g_not_run.c_str());
    return g_fail ? 1 : 0;
}
