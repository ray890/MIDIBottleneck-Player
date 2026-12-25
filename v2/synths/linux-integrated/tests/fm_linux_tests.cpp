// Offline tests of "Built-in synth (FM)" in the public Linux player. No window and no real sound card: the sound output is a
// SimulatedPcmDevice (a sound card that consumes sound at the real rate). The engine's own self-tests (FmCore::test_*: flood with no message
// lost, the late-note skip rule, a live rate change with the channels' state replayed, the voice limit with a refused reservation, exact
// timing, the carried-over list) run through this shell too; the WAV-identity check is midibn-fm-port-wav-test.
//   midibn-fm-linux-tests      all checks; exit 0 = every check passed
#include "fm_linux_output.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

using namespace midibn;
using namespace midibn::synths;

namespace midibn { namespace synths {
// Reaches FmCore's protected self-test switches (FmLinuxOutput's friend).
struct FmLinuxTestAccess {
    static void refuse_voices_above(FmLinuxOutput& o, int n) { o.test_refuse_voices_above_ = n; }
    static int in_force(FmLinuxOutput& o) { return o.voices_in_force_.load(); }
    static int refused_at(FmLinuxOutput& o) { return o.voices_refused_at_.load(); }
    static bool down(FmLinuxOutput& o) { return o.sink_down_.load(); }
    static bool wf_override(FmLinuxOutput& o) { return o.wf_override_; }
    static void set_wf_override(FmLinuxOutput& o, bool v) { o.wf_override_ = v; }
};
} }

static int g_checks = 0, g_fail = 0, g_not_run = 0;
#define CHECK(cond, msg) do { ++g_checks; if (!(cond)) { ++g_fail; std::printf("FAIL: %s  [%s:%d]\n", msg, __FILE__, __LINE__); } } while (0)
static void check_text(const std::string& bad, const char* name)
{
    ++g_checks;
    if (!bad.empty()) { ++g_fail; std::printf("FAIL: %s: %s\n", name, bad.c_str()); }
    else std::printf("ok   %s\n", name);
}

// A simulated sound card that records the loudest sample of what it was given, and can be made to fail like a removed device.
struct CardState {
    std::atomic<int> peak{0};            // loudest |sample| since the last reset
    std::atomic<uint64_t> frames{0};
    std::atomic<bool> fail{false};       // writable() reports -ENODEV
    std::atomic<int> opened{0};          // devices made
    std::atomic<int> rate{0};            // rate of the last device
    void reset_peak() { peak = 0; }
};
class ProbeCard : public SimulatedPcmDevice {
public:
    explicit ProbeCard(std::shared_ptr<CardState> s) : s_(std::move(s)) {}
    bool open(int rate, uint32_t b, uint32_t p, Params& out, std::string& e, std::string& d) override
    {
        s_->opened++;
        s_->rate = rate;
        return SimulatedPcmDevice::open(rate, b, p, out, e, d);
    }
    long writable() override { return s_->fail.load() ? -ENODEV : SimulatedPcmDevice::writable(); }
    long write(const int16_t* f, uint32_t n) override
    {
        const long w = s_->fail.load() ? -ENODEV : SimulatedPcmDevice::write(f, n);
        if (w > 0) {
            int pk = 0;
            for (long i = 0; i < w * 2; ++i) { const int v = f[i] < 0 ? -static_cast<int>(f[i]) : f[i]; if (v > pk) pk = v; }
            int cur = s_->peak.load();
            while (pk > cur && !s_->peak.compare_exchange_weak(cur, pk)) {}
            s_->frames += static_cast<uint64_t>(w);
        }
        return w;
    }
private:
    std::shared_ptr<CardState> s_;
};

static void attach(FmLinuxOutput& o, const std::shared_ptr<CardState>& st)
{
    o.set_device_factory([st] { return std::unique_ptr<PcmDevice>(new ProbeCard(st)); });
}
static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
template <class F> static bool wait_for(F f, int timeout_ms)
{
    for (int t = 0; t < timeout_ms; t += 5) { if (f()) return true; sleep_ms(5); }
    return f();
}
static uint32_t pack(uint8_t s, uint8_t a, uint8_t b) { return static_cast<uint32_t>(s) | static_cast<uint32_t>(a) << 8 | static_cast<uint32_t>(b) << 16; }

// ---------------------------------------------------------------- the checks
// valid_value checks every list row, not only the rate row
static void test_valid_value_lists()
{
    int lists = 0;
    for (const FmRow& r : fm_rows()) {
        if (r.kind != 2 || r.opts.empty()) continue;
        ++lists;
        for (const auto& o : r.opts) CHECK(fm_detail::valid_value(r, o.first) == o.first, "a listed choice is kept");
        int unlisted = r.hi + 1;
        for (bool again = true; again;) { again = false; for (const auto& o : r.opts) if (o.first == unlisted) { ++unlisted; again = true; } }
        CHECK(fm_detail::valid_value(r, unlisted) == r.def, "an unlisted choice gives the row's default");
    }
    CHECK(lists > 1, "more than the rate row is a list");
}

static void test_names_public_only()
{
    bool bad = false;
    for (const FmSoundChoice& c : fm_sound_choices()) {
        const std::string l = c.label;
        if (l.find("Private") != std::string::npos || l.find("Fat Man") != std::string::npos || l.find("Freedoom") != std::string::npos) { bad = true; std::printf("  private name: %s\n", c.label); }
    }
    for (const FmRow& r : fm_rows())
        for (const auto& o : r.opts) {
            const std::string l = o.second;
            if (l.find("Private") != std::string::npos || l.find("Fat Man") != std::string::npos || l.find("Freedoom") != std::string::npos) { bad = true; std::printf("  private name: %s\n", o.second); }
        }
    CHECK(!bad, "the sound lists hold no private bank names");
    CHECK(!fm_sound_choices().empty(), "the sound list is not empty");
    CHECK(std::string(FmLinuxOutput::output_name()) == "Built-in synth (FM)", "output name is Built-in synth (FM)");
}

static void test_engine_self_tests()
{
    FmLinuxOutput o;
    check_text(o.test_carry(), "engine self-test: carried-over list (test_carry)");
    check_text(o.test_rate(), "engine self-test: live rate change, replay, refused voice limit (test_rate)");
    check_text(o.test_mode_keep(), "engine self-test: own values change nothing, a mode change keeps the song's programs (test_mode_keep)");
    check_text(o.test_auto_voices(), "engine self-test: the automatic voice limit (off takes no step, a forced overload lowers the limit in force, calm raises it; test_auto_voices)");
    check_text(o.test_op_limit(), "engine self-test: the Operator limit is off by default, stored, given to the engine and given again after an engine restart (test_op_limit)");
    check_text(o.test_flood(),"engine self-test: flood, Drop counts / late skip, Wait loses nothing (test_flood)");
    check_text(o.test_flood(16), "engine self-test: the 386's shorter flood (lighter 16) passes the same checks (P21-386HANG)");
    check_text(o.test_perf(), "engine self-test: exact timing / fixed delay / note-off kept (test_perf)");
}

static void test_play_and_panic()
{
    FmLinuxOutput o;
    std::shared_ptr<CardState> st = std::make_shared<CardState>();
    attach(o, st);
    CHECK(!o.is_open(), "not open at first");
    CHECK(o.open(0).ok(), "open through the simulated card");
    CHECK(o.is_open(), "is_open after open");
    CHECK(st->rate.load() == static_cast<int>(o.sample_rate()), "the card runs at the engine's rate");
    sleep_ms(150);
    st->reset_peak();
    CHECK(o.send_short(pack(0xC0, 0, 0)).ok(), "program change accepted");
    for (int k = 0; k < 4; ++k) CHECK(o.send_short(pack(0x90, static_cast<uint8_t>(60 + 4 * k), 110)).ok(), "note on accepted");
    CHECK(wait_for([&] { return st->peak.load() > 200; }, 2000), "notes make sound");
    CHECK(o.messages_in() == 5, "five messages counted in");
    CHECK(o.messages_dropped() == 0, "none dropped");
    CHECK(o.panic().ok(), "panic accepted");
    sleep_ms(120);   // the sound still queued in the card plays out
    int quiet = 1 << 30;
    const uint64_t fed = st->frames.load();
    for (int tries = 0; tries < 20 && quiet != 0; ++tries) { st->reset_peak(); sleep_ms(100); quiet = st->peak.load(); }
    CHECK(quiet == 0, "after panic the output falls silent");
    CHECK(st->frames.load() > fed, "and the card is still fed (a stopped card would be silent too)");   //
    const SynthTextStats s = o.statistics();
    CHECK(!s.lines.empty() && s.lines[0].rfind("Sample rate: ", 0) == 0, "statistics start with the sample rate");
    bool gaps = false;
    for (const std::string& l : s.lines) gaps |= l.rfind("Sound gaps: ", 0) == 0;
    CHECK(gaps, "statistics show Sound gaps");
    CHECK(o.close().ok(), "close");
    CHECK(!o.is_open(), "closed");
    CHECK(o.open(0).ok() && o.close().ok(), "open and close again");
}

static void test_flood_no_message_lost()
{
    FmLinuxOutput o;
    std::shared_ptr<CardState> st = std::make_shared<CardState>();
    attach(o, st);
    FmLinuxTestAccess::set_wf_override(o, true);
    o.set_when_full(static_cast<int>(output::WhenFull::Wait));   // Wait: nothing is lost
    CHECK(o.open(0).ok(), "flood: open");
    const int kN = 40000;
    int sent = 0;
    for (int i = 0; i < kN; ++i) {
        const uint8_t n = static_cast<uint8_t>(36 + (i % 48));
        if (o.send_short(pack((i & 1) ? 0x80 : 0x90, n, (i & 1) ? 0 : 90)).ok()) ++sent;
    }
    CHECK(sent == kN, "flood: every send accepted");
    CHECK(wait_for([&] { return o.behind_now() == 0; }, 20000), "flood: the engine caught up");
    CHECK(o.messages_in() == static_cast<uint64_t>(kN), "flood: every message counted in");
    CHECK(o.messages_dropped() == 0 && o.late_skipped() == 0, "flood: none dropped or skipped as late (Wait)");
    o.close();
}

static void test_voice_limit()
{
    FmLinuxOutput o;
    std::shared_ptr<CardState> st = std::make_shared<CardState>();
    attach(o, st);
    CHECK(o.open(0).ok(), "voices: open");
    const int limits[] = { 1, 2, 64, 254, 1000, 65535 };
    for (int n : limits) {
        o.set_voice_limit(n);
        CHECK(wait_for([&] { return FmLinuxTestAccess::in_force(o) == n; }, 3000), ("voices: limit " + std::to_string(n) + " in force").c_str());
        CHECK(o.voice_limit() == n, "voices: voice_limit() returns it");
    }
    // a refused reservation keeps the limit in force and says so
    o.set_voice_limit(500);
    CHECK(wait_for([&] { return FmLinuxTestAccess::in_force(o) == 500; }, 3000), "voices: 500 in force");
    FmLinuxTestAccess::refuse_voices_above(o, 1000);
    o.set_voice_limit(60000);
    CHECK(wait_for([&] { return FmLinuxTestAccess::refused_at(o) == 60000; }, 3000), "voices: a refused reservation is reported");
    CHECK(FmLinuxTestAccess::in_force(o) == 500, "voices: the limit in force is unchanged after a refusal");
    FmLinuxTestAccess::refuse_voices_above(o, 0);
    o.close();
}

static void test_rate_change_live()
{
    FmLinuxOutput o;
    std::shared_ptr<CardState> st = std::make_shared<CardState>();
    attach(o, st);
    CHECK(o.open(0).ok(), "rate: open");
    const unsigned first = o.sample_rate();
    const unsigned other = first == 48000u ? 44100u : 48000u;
    o.send_short(pack(0xC0, 0, 0));
    o.send_short(pack(0xB0, 7, 100));
    o.put_setting(kFmRateHz, static_cast<int>(other));
    CHECK(o.sample_rate() == other, "rate: changed while playing");
    CHECK(o.is_open() && !FmLinuxTestAccess::down(o), "rate: still open with a sound output");
    CHECK(st->rate.load() == static_cast<int>(other), "rate: the card was opened at the new rate");
    st->reset_peak();
    o.send_short(pack(0x90, 64, 110));
    CHECK(wait_for([&] { return st->peak.load() > 200; }, 2000), "rate: notes sound at the new rate");
    o.put_setting(kFmRateHz, static_cast<int>(first));
    CHECK(o.sample_rate() == first, "rate: and back");
    o.close();
}

static void test_exact_timing_and_delay()
{
    FmLinuxOutput o;
    std::shared_ptr<CardState> st = std::make_shared<CardState>();
    attach(o, st);
    CHECK(o.setting(kFmExactTiming) == 1, "exact timing is on by default");
    o.put_setting(kFmExactTiming, 0);
    CHECK(o.setting(kFmExactTiming) == 0, "exact timing off is stored");
    o.put_setting(kFmExactTiming, 1);
    CHECK(o.setting(kFmExactTiming) == 1, "exact timing on is stored");
    o.put_setting(kFmDelayMs, 400);
    CHECK(o.open(0).ok(), "delay: open");
    // judged only when the look really came within the 400 ms (a busy PC can wake this thread later: then another key)
    bool judged = false;
    for (int turn = 0; turn < 5 && !judged; ++turn) {
        sleep_ms(150);
        CHECK(o.panic().ok(), "delay: quiet before the note");
        CHECK(wait_for([&] { st->reset_peak(); sleep_ms(100); return st->peak.load() == 0; }, 10000), "delay: it is quiet before the note");
        st->reset_peak();
        const auto t0 = std::chrono::steady_clock::now();
        o.send_short(pack(0x90, static_cast<uint8_t>(60 + turn), 120));
        sleep_ms(150);
        const int early = st->peak.load();
        judged = std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(380);
        if (judged) CHECK(early == 0, "delay: a note under a 400 ms Fixed delay is not heard early");
        CHECK(wait_for([&] { return st->peak.load() > 200; }, 3000), "delay: and is heard afterwards");
    }
    if (!judged) { ++g_not_run; std::printf("NOT RUN: Fixed delay: the PC was too busy five times\n"); }
    o.close();
}

// the shorter sound list: old choices with General MIDI off become the same General MIDI set, as on Windows
// (fm_core.cpp fm_old_part_bank), with General MIDI on the set that played stays; and a set from a file is remembered.
static void test_old_sounds_and_bank_file()
{
    static const struct { int old_value, set; } kOld[] = { { 1, 0 }, { 2, 1 }, { 3, 2 }, { 8, 6 } };
    for (const auto& k : kOld) for (int gm = 0; gm < 2; gm++) {
        IniFile ini;
        ini.set_int(fm_detail::key_of(0x0C00), gm);
        ini.set_int(fm_detail::key_of(0x0C04), 1);
        ini.set_int(fm_detail::key_of(kFmPartBank), k.old_value);
        FmLinuxOutput o;
        o.load_settings(ini);
        const int want = gm ? 1 : k.set;
        CHECK(o.setting(0x0C00) == 1 && o.setting(0x0C04) == want && o.setting(kFmPartBank) == 0,
              ("old sound choice " + std::to_string(k.old_value) + (gm ? " with" : " without") + " General MIDI: set " + std::to_string(o.setting(0x0C04)) + ", wanted " + std::to_string(want)).c_str());
    }
    {
        IniFile ini;
        ini.set_int(fm_detail::key_of(0x0C00), 0);
        FmLinuxOutput o;
        o.load_settings(ini);
        CHECK(o.setting(0x0C00) == 0 && o.setting(kFmPartBank) == 0, "the factory voices stay the factory voices");
    }
    char path[] = "/tmp/midibn-fm-bank-XXXXXX.sbi";
    const int fd = mkstemps(path, 4);
    CHECK(fd >= 0, "temp bank file");
    if (fd < 0) return;
    unsigned char sbi[52] = { 'S', 'B', 'I', 0x1A, 'T', 'e', 's', 't' };
    const unsigned char regs[11] = { 0x21, 0x21, 0x10, 0x00, 0xF0, 0xF0, 0x05, 0x05, 0, 0, 0 };
    for (int i = 0; i < 11; i++) sbi[36 + i] = regs[i];
    CHECK(write(fd, sbi, sizeof sbi) == static_cast<ssize_t>(sizeof sbi), "temp bank file written");
    close(fd);
    FmLinuxOutput a;
    std::string error;
    CHECK(a.load_bank_file(path, error), ("a bank file is taken: " + error).c_str());
    IniFile ini;
    a.save_settings(ini);
    CHECK(ini.get("fm.bankfile") == path, "its path is saved");
    { FmLinuxOutput b; b.load_settings(ini); CHECK(b.setting(0x0C04) == kFmSetFromFile && b.bank_file().loaded && b.bank_file().path == path, "it is in force again after loading"); }
    unlink(path);
    { FmLinuxOutput b; b.load_settings(ini); CHECK(b.setting(0x0C04) == kFmSetFromFile && !b.bank_file().loaded && !b.bank_file().error.empty(), "the file gone: the choice stays and it is said"); }
    FmLinuxOutput c;
    CHECK(!c.load_bank_file(path, error) && !error.empty() && c.setting(0x0C04) == 2 && c.bank_file().path.empty(), "a file that is not there is refused and nothing changes");
    IniFile none;
    c.save_settings(none);
    CHECK(none.get("fm.bankfile").empty(), "no file chosen: no entry");
}

static void test_settings_roundtrip()
{
    FmLinuxOutput a;
    a.put_setting(kFmVolume, 70);
    a.put_setting(kFmDelayMs, 25);
    a.put_setting(kFmExactTiming, 0);
    a.put_setting(kFmRateHz, 48000);
    a.set_late_ms(80);
    IniFile ini;
    a.save_settings(ini);
    char path[] = "/tmp/midibn-fm-linux-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0, "temp file");
    if (fd >= 0) close(fd);
    CHECK(ini.save(path), "settings file written");
    IniFile back;
    CHECK(back.load(path), "settings file read");
    unlink(path);
    FmLinuxOutput b;
    b.load_settings(back);
    bool same = true;
    for (const FmRow& r : fm_rows()) if (b.setting(r.id) != a.setting(r.id)) { same = false; std::printf("  row %04x: %d vs %d\n", r.id, b.setting(r.id), a.setting(r.id)); }
    CHECK(same, "every row comes back as saved");
    CHECK(b.late_ms() == 80, "late allowance comes back");
    CHECK(b.setting(kFmVolume) == 70 && b.setting(kFmExactTiming) == 0, "volume and exact timing came back");
    // a value that is not in a row's list (a private Windows build's bank) falls back to the default
    int tried = 0;
    for (const FmRow& r : fm_rows()) {
        if (r.kind != 2 || r.opts.empty()) continue;
        for (int v = r.lo; v <= r.hi; ++v) {
            bool listed = false;
            for (const auto& o : r.opts) if (o.first == v) listed = true;
            if (listed) continue;
            IniFile odd;
            odd.set_int(fm_detail::key_of(r.id), v);
            FmLinuxOutput c;
            c.load_settings(odd);
            ++tried;
            CHECK(c.setting(r.id) == r.def, ("a value not in the list of row " + std::to_string(r.id) + " gives the default").c_str());
            break;
        }
    }
    std::printf("     (%d list rows had a value outside their choices to try)\n", tried);
    // reset_settings
    a.reset_settings();
    bool defaults = true;
    for (const FmRow& r : fm_rows()) if (a.setting(r.id) != r.def) defaults = false;
    CHECK(defaults, "reset_settings puts every row back to its default");
}

// FM follows the player's "When full" choice (the player points it at the Sonivox output's queue_rule, as on Windows), all five
// values, also after load_settings; a hand-written fm.when_full key wins and is the only thing saved.
static void test_follows_player_when_full()
{
    std::atomic<int> player{ 1 };
    FmLinuxOutput o;
    o.follow_when_full(&player);
    IniFile none;
    o.load_settings(none);
    bool all = true;
    for (int v = 0; v <= 4; ++v) { player = v; all = all && o.when_full() == v; }
    CHECK(all, "follow: all five values reach FM");
    CHECK(!o.when_full_overridden(), "follow: no key, no override");
    IniFile saved;
    o.save_settings(saved);
    CHECK(saved.get("fm.when_full").empty(), "follow: nothing written when following");
    IniFile hand;
    hand.set_int("fm.when_full", 3);
    o.load_settings(hand);
    player = 1;
    CHECK(o.when_full_overridden() && o.when_full() == 3, "follow: a hand-written key wins");
    IniFile again;
    o.save_settings(again);
    CHECK(again.get_int("fm.when_full", -1, 0, 4) == 3, "follow: the key is kept");
}

static void test_lost_output_comes_back()
{
    FmLinuxOutput o;
    std::shared_ptr<CardState> st = std::make_shared<CardState>();
    attach(o, st);
    CHECK(o.open(0).ok(), "lost: open");
    sleep_ms(150);
    CHECK(st->opened.load() == 1, "lost: one card so far");
    st->fail = true;                                 // the playback device went away
    CHECK(wait_for([&] { return o.sound_output_lost(); }, 4000), "lost: the output notices it");
    bool stated = false;
    for (const std::string& l : o.statistics().lines) if (l.find("sound output stopped") != std::string::npos) stated = true;
    CHECK(stated, "lost: the statistics say so");
    o.send_short(pack(0x90, 60, 100));              // messages wait meanwhile, none is dropped
    CHECK(o.messages_dropped() == 0, "lost: nothing dropped while it is down");
    st->fail = false;                                // the device is back
    CHECK(wait_for([&] { return !o.sound_output_lost(); }, 6000), "lost: the sound output is opened again by itself");
    CHECK(st->opened.load() >= 2, "lost: a new card was opened");
    st->reset_peak();
    o.send_short(pack(0x90, 64, 110));
    CHECK(wait_for([&] { return st->peak.load() > 200; }, 2000), "lost: sound again");
    o.close();
}

// the level meter: measured only while watched; a new song, a jump or Reset statistics (restart_statistics) clears it
static void test_level_meter()
{
    const auto st = std::make_shared<CardState>();
    FmLinuxOutput o;
    attach(o, st);
    CHECK(o.open(0).ok(), "level: opens");
    CHECK(!o.meter_reading(0).running, "level: not measured until it is watched");
    o.put_setting(0x0803, 12);
    auto loud = [&] {
        for (uint8_t c = 0; c < 4; ++c) for (uint8_t k = 0; k < 8; ++k) o.send_short(pack(static_cast<uint8_t>(0x90 | c), static_cast<uint8_t>(36 + k * 5), 127));
        const bool over = wait_for([&] { return o.meter_reading(0).over > 0; }, 3000);
        for (uint8_t c = 0; c < 4; ++c) o.send_short(pack(static_cast<uint8_t>(0xB0 | c), 120, 0));
        sleep_ms(400);
        return over;
    };
    o.meter_watch(true);
    CHECK(loud() && o.meter_reading(0).peak > FmLinuxOutput::kMeterFull, "level: a loud chord is counted");
    o.new_song_started();
    CHECK(o.meter_reading(0).over == 0 && o.meter_reading(0).peak <= FmLinuxOutput::kMeterFull, "level: a new song clears it");
    CHECK(loud(), "level: counted again");
    o.restart_statistics();
    CHECK(o.meter_reading(0).over == 0 && o.meter_reading(0).peak <= FmLinuxOutput::kMeterFull, "level: a jump or Reset statistics clears it");
    o.meter_watch(false);
    o.close();
}

int main()
{
    test_names_public_only();
    test_valid_value_lists();
    test_engine_self_tests();
    test_play_and_panic();
    test_flood_no_message_lost();
    test_voice_limit();
    test_rate_change_live();
    test_exact_timing_and_delay();
    test_settings_roundtrip();
    test_old_sounds_and_bank_file();
    test_lost_output_comes_back();
    test_follows_player_when_full();
    test_level_meter();
    std::printf("%d checks, %d failed, %d not run\n", g_checks, g_fail, g_not_run);
    return g_fail ? 1 : g_not_run ? 2 : 0;
}
