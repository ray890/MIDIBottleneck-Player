// Remembered settings (prompt 013, Step 4): file format, damaged-file handling, store behaviour, the few-processor default.
// Portable; on Windows it also exercises the real file operations (atomic write, replace, a failing write) in a temp folder.
#include "midibn/app/settings_store.h"
#include "midibn/app/channel_presets.h"

#include <cstdio>
#include <string>

#ifdef _WIN32
#include "settings_file.h"
#include <windows.h>
#else
#include "settings_file.h"
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace midibn::app;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

RememberedSettings sample()
{
    RememberedSettings s;
    s.output_name = "Microsoft GS Wavetable Synth \xC3\xA4";   // UTF-8 name with a non-ASCII letter
    s.kdmapi = true;
    s.direct_winmm = true;
    s.chase_midi_state = false;
    s.preserve_queue = true;
    s.output_paced = true;
    s.apply_queue_limit = false;
    s.queue_age_limit = true;
    s.scale_note_interval = true;
    s.speed_window_us = 1000000;
    s.always_on_top = true;
    s.borderless = true;
    s.borderless_style = 2;
    s.show_processing = false;
    s.show_statistics = false;
    s.scale_percent = 150;
    s.few_cpu_yield = 0;
    return s;
}

class FakeIo : public SettingsIo {
public:
    ReadResult mode = ReadResult::Missing;
    std::string content;
    bool failWrite = false;
    int writes = 0;
    ReadResult read(std::string& bytes, std::string& detail) override
    {
        if (mode == ReadResult::Failed) detail = "Windows error 5 while opening x";
        bytes = mode == ReadResult::Ok ? content : std::string();
        return mode;
    }
    bool write_atomic(const std::string& bytes, std::string& detail) override
    {
        if (failWrite) { detail = "Windows error 112 while writing x"; return false; }   // the old content stays
        content = bytes;
        mode = ReadResult::Ok;
        ++writes;
        return true;
    }
};

// A FakeIo the test keeps a pointer to while the store owns it.
struct Harness {
    FakeIo* io;
    SettingsStore store;
    Harness(FakeIo* f) : io(f), store(std::unique_ptr<SettingsIo>(f)) {}
};

RememberedSettings settings_of_size(size_t target);

void test_defaults_and_round_trip()
{
    RememberedSettings d;
    check(d.output_name.empty() && !d.kdmapi && !d.direct_winmm && d.chase_midi_state && !d.preserve_queue && !d.output_paced &&
        !d.apply_queue_limit && !d.queue_age_limit && !d.scale_note_interval && d.speed_window_us == 250000 && !d.always_on_top &&
        !d.borderless && d.borderless_style == 0 && d.show_processing && d.show_statistics && d.scale_percent == 100 && d.few_cpu_yield == -1,
        "defaults are the program's start values");
    SettingsLoad l = parse_settings(serialize_settings(d));
    check(l.state == SettingsLoadState::Ok && l.bad_items == 0 && l.settings == d, "default values round-trip");
    {   // (owner, 12-10: "Add 125ms to the allowance choices, and make it the default"): the Output-paced timeline allowance starts at 125 ms; a stored value stays
        check(d.output_paced_allowance_us == 125000 && kDefaultOutputPacedAllowanceUs == 125000, "a fresh settings store gives an allowance of 125,000 us");
        check(serialize_settings(d).find("output_paced_allowance_us=125000\n") != std::string::npos, "the start value is written as 125000");
        RememberedSettings none;
        none.output_paced_allowance_us = 0;
        const std::string noneText = serialize_settings(none);
        check(noneText.find("output_paced_allowance_us=0\n") != std::string::npos, "None is written as 0");
        SettingsLoad n = parse_settings(noneText);
        check(n.state == SettingsLoadState::Ok && n.bad_items == 0 && n.settings.output_paced_allowance_us == 0, "a stored 0 (None) stays 0");
        std::string without = serialize_settings(d);
        const size_t at = without.find("output_paced_allowance_us=");
        if (at != std::string::npos) without.erase(at, without.find('\n', at) - at + 1);
        SettingsLoad w = parse_settings(without);
        check(at != std::string::npos && w.state == SettingsLoadState::Ok && w.settings.output_paced_allowance_us == 125000,
            "a file without the allowance line (written before the allowance existed) gives 125,000 us");
        RememberedSettings five;   // the start value of the morning of 12-10: whoever has it stored keeps it (no migration)
        five.output_paced_allowance_us = 5000;
        SettingsLoad f5 = parse_settings(serialize_settings(five));
        check(f5.state == SettingsLoadState::Ok && f5.bad_items == 0 && f5.settings.output_paced_allowance_us == 5000, "a stored 5,000 us (5 ms) stays 5,000");
    }
    RememberedSettings s = sample();
    l = parse_settings(serialize_settings(s));
    check(l.state == SettingsLoadState::Ok && l.bad_items == 0, "a full file reads without problems");
    check(l.settings == s, "every remembered value round-trips");
    RememberedSettings t = s;
    t.few_cpu_yield = 1;
    check(parse_settings(serialize_settings(t)).settings.few_cpu_yield == 1, "few-processor on round-trips");
    t.few_cpu_yield = -1;
    check(parse_settings(serialize_settings(t)).settings.few_cpu_yield == -1, "few-processor 'not chosen' round-trips");
    {   // channel presets (item 2): only what the user saved is written; nothing when there is none
        RememberedSettings p;
        check(serialize_settings(p).find("channel_preset") == std::string::npos, "no presets: no preset lines in the file");
        p.channel_preset_mode = 1;
        { ChannelPreset cp; cp.name = "Loud drums"; cp.set_value(9, midibn::ChannelAttribute::Volume, 90); p.channel_presets.push_back(serialize_channel_preset(cp)); }
        SettingsLoad q = parse_settings(serialize_settings(p));
        check(q.bad_items == 0 && q.settings.channel_preset_mode == 1 && q.settings.channel_presets == p.channel_presets, "preset mode and saved presets round-trip");
        q = parse_settings(std::string("format=1\nchannel_preset=garbage\nchannel_preset_mode=7\n"));
        check(q.settings.channel_presets.empty() && q.settings.channel_preset_mode == 0 && q.bad_items >= 1, "a bad preset line or mode is ignored and counted");
    }
    {   // Timer mode: not chosen at first (no line; the standard mode is Light on processor), each word round-trips
        RememberedSettings p;
        check(p.timer_mode == -1 && serialize_settings(p).find("timer_mode") == std::string::npos, "timer mode: not chosen at first, no line in the file");
        check(timer_mode_effective(-1) == TimerMode::Light && kDefaultTimerMode == TimerMode::Light, "timer mode: the standard mode is Light on processor (capped A)");
        const char* words[4] = { "steady", "light", "precise", "original" };
        for (int i = 0; i < 4; ++i) {
            p.timer_mode = i;
            const std::string file = serialize_settings(p);
            SettingsLoad q = parse_settings(file);
            check(file.find(std::string("timer_mode=") + words[i] + "\n") != std::string::npos && q.bad_items == 0 && q.settings.timer_mode == i &&
                  timer_mode_effective(q.settings.timer_mode) == static_cast<TimerMode>(i), std::string("timer mode: ") + words[i] + " round-trips");
        }
        SettingsLoad bad = parse_settings(std::string("format=1\ntimer_mode=turbo\n"));
        check(bad.bad_items >= 1 && bad.settings.timer_mode == -1, "timer mode: an unknown word is counted and the standard mode stays");
        RememberedSettings a, b;
        b.timer_mode = 1;
        check(a != b, "timer mode: a change counts as a change to save");
    }
    {   // "Live notes skip the song's queue": on at first, written only when switched off
        RememberedSettings p;
        check(p.live_skips_queue && serialize_settings(p).find("live_skips_queue") == std::string::npos, "live skip: on by default, no line in the file");
        p.live_skips_queue = false;
        SettingsLoad q = parse_settings(serialize_settings(p));
        check(q.bad_items == 0 && !q.settings.live_skips_queue, "live skip: off round-trips");
        check(parse_settings(std::string("format=1\n")).settings.live_skips_queue, "live skip: a file without the key means on");
        check(parse_settings(std::string("format=1\nlive_skips_queue=maybe\n")).bad_items >= 1, "live skip: a bad value is counted");
    }
}

void test_parse_cases()
{
    SettingsLoad l = parse_settings("");
    check(l.state == SettingsLoadState::Ok && l.settings == RememberedSettings(), "empty file: all defaults, no complaint");
    l = parse_settings("  \r\n\r\n");
    check(l.state == SettingsLoadState::Ok, "a file of blank lines counts as empty");
    l = parse_settings(std::string("\xEF\xBB\xBF") + "format=1\nkdmapi=1\n");
    check(l.state == SettingsLoadState::Ok && l.settings.kdmapi, "a byte order mark is accepted");
    l = parse_settings("format=1\r\nkdmapi=1\r\nscale_percent=75\r\n");
    check(l.state == SettingsLoadState::Ok && l.settings.kdmapi && l.settings.scale_percent == 75, "Windows line endings");
    l = parse_settings("format=1\rkdmapi=1\r");
    check(l.settings.kdmapi, "old Mac line endings");

    std::string garbage;
    for (int i = 0; i < 300; ++i) garbage += static_cast<char>((i * 37 + 11) & 0xFF);
    l = parse_settings(garbage);
    check(l.state == SettingsLoadState::Damaged && l.settings == RememberedSettings(), "garbage bytes: damaged, defaults");
    l = parse_settings(std::string("format=1\nkdmapi=1\n") + std::string(1, '\0') + "x");
    check(l.state == SettingsLoadState::Damaged && l.settings == RememberedSettings(), "a zero byte: damaged, defaults (not half-trusted)");
    l = parse_settings(std::string(100000, 'a'));
    check(l.state == SettingsLoadState::Damaged, "a huge file is damaged");

    l = parse_settings("kdmapi=1\nscale_percent=75\n");
    check(l.state == SettingsLoadState::Damaged, "no format line: not our file");
    l = parse_settings("format=1\nkdmapi=1\nscale_percent=7");
    check(l.state == SettingsLoadState::Damaged && l.settings.kdmapi && l.settings.scale_percent == 100, "truncated file: good keys kept, the cut one falls back to its default");
    l = parse_settings("format=1\nkdmapi=1\nscale_perc");
    check(l.state == SettingsLoadState::Damaged && l.settings.kdmapi, "truncated inside a key name: the rest is kept");
    l = parse_settings("format=0\nkdmapi=1\n");
    check(l.state == SettingsLoadState::Ok && l.settings.kdmapi, "an old format version is read");
    l = parse_settings("format=7\nkdmapi=1\nfuture_key=3\n");
    check(l.state == SettingsLoadState::Newer && l.settings.kdmapi, "a newer format: known keys read, state Newer");
    l = parse_settings("format=1\nsome_future_option=yes\nkdmapi=1\n");
    check(l.state == SettingsLoadState::Ok && l.settings.kdmapi, "unknown keys are ignored without complaint");
    l = parse_settings("# a comment\n; another\nformat=1\n\nkdmapi=1\n");
    check(l.state == SettingsLoadState::Ok && l.settings.kdmapi, "comments and blank lines");

    l = parse_settings("format=1\nscale_percent=130\nkdmapi=1\nborderless_style=9\nspeed_window_us=5\nchase_midi_state=maybe\n");
    check(l.state == SettingsLoadState::Damaged && l.bad_items == 4, "four wrong values counted");
    check(l.settings.scale_percent == 100 && l.settings.borderless_style == 0 && l.settings.speed_window_us == 250000 && l.settings.chase_midi_state &&
        l.settings.kdmapi, "wrong values fall back per key; the good key is kept");
    l = parse_settings("format=1\nspeed_window_us=0\n");
    check(l.settings.speed_window_us == 0 && l.state == SettingsLoadState::Ok, "instantaneous speed window is valid");
    l = parse_settings("format=1\nspeed_window_us=99999999\n");
    check(l.settings.speed_window_us == 250000 && l.state == SettingsLoadState::Damaged, "speed window over 10 s is rejected");
    l = parse_settings("format=1\nkdmapi = 1 \n  scale_percent =200\n");
    check(l.settings.kdmapi && l.settings.scale_percent == 200, "spaces around keys and values");
    l = parse_settings("format=1\nfew_cpu_yield=auto\n");
    check(l.settings.few_cpu_yield == -1 && l.state == SettingsLoadState::Ok, "few-processor 'auto'");
    l = parse_settings("format=1\nfew_cpu_yield=2\n");
    check(l.settings.few_cpu_yield == -1 && l.state == SettingsLoadState::Damaged, "few-processor wrong value: not chosen");
    l = parse_settings("format=1\napply_queue_limit=1\nqueue_age_limit=1\n");
    check(l.settings.queue_age_limit && !l.settings.apply_queue_limit, "the two exclusive queue options are never both on");
    l = parse_settings("format=1\noutput=\n");
    check(l.settings.output_name.empty() && l.state == SettingsLoadState::Damaged, "an empty output name is a wrong value");
    l = parse_settings("format=1\noutput=FM (Built-in)\n");
    check(l.settings.output_name == "Built-in synth (FM)" && l.state == SettingsLoadState::Ok, "the earlier Linux FM output name maps to Built-in synth (FM)");
    l = parse_settings("format=1\nformat=zzz\n");
    check(l.state == SettingsLoadState::Damaged && l.bad_items == 1, "a bad second format line only counts as one wrong value");
}

void test_few_cpu_default_rule()
{
    // Simulated counts of usable logical processors (process affinity at start).
    check(few_cpu_default_on(1), "1 usable logical processor: on by default");
    check(!few_cpu_default_on(2), "2 logical, not known as one physical core: off by default");
    check(few_cpu_default_on(2, true), "Hyper-Threaded single core (2 logical, one physical core): on by default");
    check(few_cpu_effective(-1, 2, true) && !few_cpu_effective(0, 2, true), "one physical core: on unless the user chose off");
    check(!few_cpu_default_on(4), "4 logical: off by default");
    check(!few_cpu_default_on(0), "0 (unknown): off by default");
    check(few_cpu_effective(-1, 1) && !few_cpu_effective(-1, 2), "not chosen: the automatic default applies");
    check(!few_cpu_effective(0, 1), "the user's 'off' wins over the automatic 'on'");
    check(few_cpu_effective(1, 2) && few_cpu_effective(1, 8), "the user's 'on' wins over the automatic 'off'");
}

void test_store()
{
    {   // no file: nothing said, nothing written at start
        Harness h(new FakeIo());
        SettingsLoad l = h.store.load();
        check(l.state == SettingsLoadState::Missing && h.store.note().empty(), "missing file: defaults, no note");
        check(!h.store.save_if_changed(l.settings) && h.io->writes == 0, "nothing is written while nothing changed");
        RememberedSettings s = l.settings;
        s.kdmapi = true;
        check(h.store.save_if_changed(s) && h.io->writes == 1, "a change writes once");
        check(!h.store.save_if_changed(s) && h.io->writes == 1, "the same state is not written again");
        s.scale_percent = 50;
        check(h.store.save_if_changed(s) && h.io->writes == 2, "the next change writes again");
        check(parse_settings(h.io->content).settings == s, "the written file reads back to the same settings");
    }
    {   // damaged file: a note, defaults, not rewritten at start, rewritten on a change
        FakeIo* f = new FakeIo();
        f->mode = SettingsIo::ReadResult::Ok;
        f->content = "format=1\nkdmapi=1\nscale_percent=oops\n";
        Harness h(f);
        SettingsLoad l = h.store.load();
        check(l.state == SettingsLoadState::Damaged && l.settings.kdmapi && l.settings.scale_percent == 100, "damaged file: good keys kept");
        check(!h.store.note().empty() && h.store.note().detail.find("1 entry") != std::string::npos, "damaged file: one note with detail");
        check(!h.store.save_if_changed(l.settings) && f->writes == 0, "damaged file is not rewritten at start");
        RememberedSettings s = l.settings;
        s.preserve_queue = true;
        check(h.store.save_if_changed(s), "damaged file is repaired by the next change");
        check(parse_settings(f->content).state == SettingsLoadState::Ok, "the repaired file is clean");
    }
    {   // garbage
        FakeIo* f = new FakeIo();
        f->mode = SettingsIo::ReadResult::Ok;
        f->content = std::string("\x01\x02\xFF\xFE garbage \x00\x00", 16);
        Harness h(f);
        SettingsLoad l = h.store.load();
        check(l.state == SettingsLoadState::Damaged && l.settings == RememberedSettings() && !h.store.note().empty(), "garbage file: defaults and a note");
    }
    {   // unreadable
        FakeIo* f = new FakeIo();
        f->mode = SettingsIo::ReadResult::Failed;
        Harness h(f);
        SettingsLoad l = h.store.load();
        check(l.state == SettingsLoadState::Unreadable && l.settings == RememberedSettings(), "unreadable file: defaults");
        check(!h.store.note().empty() && h.store.note().detail.find("Windows error 5") != std::string::npos, "unreadable file: note with the technical detail");
    }
    {   // newer file: never overwritten
        FakeIo* f = new FakeIo();
        f->mode = SettingsIo::ReadResult::Ok;
        f->content = "format=2\nkdmapi=1\nfuture=1\n";
        Harness h(f);
        SettingsLoad l = h.store.load();
        check(l.state == SettingsLoadState::Newer && l.settings.kdmapi && h.store.read_only() && !h.store.note().empty(), "newer file: read, note, read-only");
        RememberedSettings s = l.settings;
        s.scale_percent = 200;
        check(!h.store.save_if_changed(s) && f->writes == 0 && f->content.find("future=1") != std::string::npos, "newer file is left exactly as it was");
    }
    {   // failing writes (full disk, read-only folder): noted once, no retry storm, the old file survives
        FakeIo* f = new FakeIo();
        f->mode = SettingsIo::ReadResult::Ok;
        f->content = serialize_settings(RememberedSettings());
        const std::string before = f->content;
        Harness h(f);
        SettingsLoad l = h.store.load();
        check(h.store.note().empty(), "clean file: no note");
        f->failWrite = true;
        RememberedSettings s = l.settings;
        s.kdmapi = true;
        check(!h.store.save_if_changed(s), "failed write reports false");
        check(!h.store.note().empty() && h.store.note().detail.find("Windows error 112") != std::string::npos, "failed write: noted with detail");
        const std::string first = h.store.note().text;
        s.direct_winmm = true;
        h.store.save_if_changed(s);
        check(h.store.note().text == first, "failed write is noted once");
        check(f->content == before, "failed write leaves the old file intact");
        f->failWrite = false;
        s.scale_percent = 75;
        check(h.store.save_if_changed(s), "a later write succeeds when the problem is gone");
    }
    {   // settings at the size limit are written; one byte more is refused with the usual note, the old file kept
        FakeIo* f = new FakeIo();
        f->mode = SettingsIo::ReadResult::Ok;
        f->content = serialize_settings(RememberedSettings());
        Harness h(f);
        h.store.load();
        RememberedSettings full = settings_of_size(kMaximumSettingsFileBytes);
        check(h.store.save_if_changed(full) && f->content.size() == kMaximumSettingsFileBytes, "store: settings exactly at the limit are written");
        check(parse_settings(f->content).settings == full, "store: the file at the limit reads back equal");
        const std::string before = f->content;
        const int writes = f->writes;
        RememberedSettings over = settings_of_size(kMaximumSettingsFileBytes + 1);
        check(serialize_settings(over).size() == kMaximumSettingsFileBytes + 1, "store: the oversized test settings are one byte over");
        check(!h.store.save_if_changed(over), "store: settings over the limit are not written");
        check(f->writes == writes && f->content == before, "store: the old file is kept when the new one would be too big");
        check(!h.store.note().empty() && h.store.note().detail.find("larger than 256 KB") != std::string::npos, "store: the too-big save is noted with the reason");
        check(parse_settings(f->content).state == SettingsLoadState::Ok, "store: the kept file still reads cleanly");
    }
    {   // a store without a file (--no-settings is "no store" in the frontend; an empty store never writes)
        SettingsStore none((std::unique_ptr<SettingsIo>()));
        check(!none.enabled() && !none.save_if_changed(sample()) && none.load().state == SettingsLoadState::Missing, "no io: nothing read, nothing written");
    }
}

// settings whose file is exactly `target` bytes: 64 long hand-edited-style preset lines (each one valid,
// just under the 4,096-byte line maximum) and an output name that fills the remaining gap to the byte.
RememberedSettings settings_of_size(size_t target)
{
    RememberedSettings s;
    for (int n = 0; n < 64; ++n) {
        std::string items;
        for (int k = 0; k < 676; ++k) items += (k ? ",0.0=1" : "0.0=1");
        s.channel_presets.push_back("0001;0000;-;" + items + ";P" + std::to_string(n));
    }
    const size_t base = serialize_settings(s).size() + 8;   // "output=" and the line end
    if (base < target && target - base <= 512) s.output_name.assign(target - base, 'a');
    return s;
}

// 64 channel presets that each force every value on all 16 channels make a file well over 70,000 bytes; a real
// reader must give all of it back (up to the parser's limit), so no preset is lost at the next start.
void check_large_settings_file(SettingsIo& io, const std::string& what)
{
    RememberedSettings p;
    for (int n = 0; n < 64; ++n) {
        ChannelPreset cp;
        cp.name = "Preset " + std::to_string(n);
        for (int ch = 0; ch < 16; ++ch)
            for (int a = 0; a < midibn::kChannelAttributeCount; ++a)
                cp.set_value(ch, static_cast<midibn::ChannelAttribute>(a), 1 + (n + ch + a) % 100);
        p.channel_presets.push_back(serialize_channel_preset(cp));
    }
    const std::string text = serialize_settings(p);
    std::string bytes, detail;
    check(text.size() > 70000 && text.size() <= kMaximumSettingsFileBytes, what + ": the test file is over 70,000 bytes and within the limit");
    check(io.write_atomic(text, detail), what + ": large file written");
    check(io.read(bytes, detail) == SettingsIo::ReadResult::Ok && bytes == text, what + ": the large file is read back whole");
    SettingsLoad q = parse_settings(bytes);
    check(q.state == SettingsLoadState::Ok && q.bad_items == 0 && q.settings.channel_presets == p.channel_presets, what + ": all 64 presets survive the reload");

    // a file of exactly the limit, written by the store, comes back whole and equal.
    {
        const RememberedSettings full = settings_of_size(kMaximumSettingsFileBytes);
        check(serialize_settings(full).size() == kMaximumSettingsFileBytes, what + ": the test settings are exactly at the limit");
        check(io.write_atomic(serialize_settings(full), detail) && io.read(bytes, detail) == SettingsIo::ReadResult::Ok &&
            bytes.size() == kMaximumSettingsFileBytes, what + ": a file at the limit is read back whole");
        q = parse_settings(bytes);
        check(q.state == SettingsLoadState::Ok && q.bad_items == 0 && q.settings == full, what + ": a file at the limit round-trips");
    }
    // an editor's byte order mark in front of a file over the limit does not hide the size.
    {
        std::string big = "\xEF\xBB\xBF" "format=1\nkdmapi=1\n";
        while (big.size() <= kMaximumSettingsFileBytes + 16) big += "# padding line written by an editor, ignored by the program\n";
        check(io.write_atomic(big, detail), what + ": oversized file with a byte order mark written");
        check(io.read(bytes, detail) == SettingsIo::ReadResult::Ok, what + ": oversized file with a byte order mark read");
        q = parse_settings(bytes);
        check(q.state == SettingsLoadState::Damaged && !q.settings.kdmapi, what + ": an oversized file with a byte order mark is seen as too big");
        std::string at = "\xEF\xBB\xBF" "format=1\nkdmapi=1\n";
        while (at.size() < kMaximumSettingsFileBytes) at += "#";
        at.resize(kMaximumSettingsFileBytes);
        check(io.write_atomic(at, detail) && io.read(bytes, detail) == SettingsIo::ReadResult::Ok && bytes == at, what + ": a file at the limit with a mark is read whole");
        q = parse_settings(bytes);
        check(q.state == SettingsLoadState::Ok && q.settings.kdmapi, what + ": a file at the limit with a mark is accepted");
    }
}

#ifdef _WIN32
std::string slurp(const std::wstring& path)
{
    std::string out;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got) out.append(buf, got);
    CloseHandle(f);
    return out;
}

void test_windows_file_io()
{
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"midibn-settings-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::wstring file = folder + L"\\settings.ini";
    {
        auto io = midibn::win32::make_settings_io(file);
        std::string bytes, detail;
        check(io->read(bytes, detail) == SettingsIo::ReadResult::Missing, "real io: a missing file reads as Missing");
        check(io->write_atomic("format=1\nkdmapi=1\n", detail), "real io: first write");
        check(io->read(bytes, detail) == SettingsIo::ReadResult::Ok && bytes == "format=1\nkdmapi=1\n", "real io: reads back");
        check(io->write_atomic("format=1\nkdmapi=0\n", detail) && slurp(file) == "format=1\nkdmapi=0\n", "real io: replaces an existing file");
        check(GetFileAttributesW((file + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES, "real io: no temp file is left behind");
    }
    {   // a folder that cannot be created: the write fails with a detail and nothing else happens
        auto io = midibn::win32::make_settings_io(folder + L"\\no\\such\\folder\\settings.ini");
        std::string detail;
        check(!io->write_atomic("format=1\n", detail) && detail.find("Windows error") != std::string::npos, "real io: an impossible folder fails with a detail");
    }
    {   // the target is held open without sharing: the replace fails and the old content survives
        HANDLE hold = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        auto io = midibn::win32::make_settings_io(file);
        std::string detail;
        const bool ok = io->write_atomic("format=1\nkdmapi=1\n", detail);
        if (hold != INVALID_HANDLE_VALUE) CloseHandle(hold);
        check(!ok, "real io: a locked target makes the write fail");
        check(slurp(file) == "format=1\nkdmapi=0\n", "real io: the old file survives a failed replace");
        check(GetFileAttributesW((file + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES, "real io: a failed replace removes its temp file");
    }
    {   // a directory in the place of the file: unreadable, reported (not a crash)
        const std::wstring dirAsFile = folder + L"\\adir";
        CreateDirectoryW(dirAsFile.c_str(), nullptr);
        auto io = midibn::win32::make_settings_io(dirAsFile);
        std::string bytes, detail;
        check(io->read(bytes, detail) == SettingsIo::ReadResult::Failed && !detail.empty(), "real io: a folder where the file should be is Failed with a detail");
        RemoveDirectoryW(dirAsFile.c_str());
    }
    {
        auto io = midibn::win32::make_settings_io(file);
        check_large_settings_file(*io, "real io (Windows)");
    }
    DeleteFileW(file.c_str());
    RemoveDirectoryW(folder.c_str());
}
#else
std::string slurp(const std::string& path)
{
    std::string out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t got;
    while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, got);
    std::fclose(f);
    return out;
}

void touch(const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f) std::fclose(f);
}

// The Linux choice of the settings file: the portable file next to the program, else the XDG path (DD-184).
void test_linux_settings_path()
{
    char pattern[] = "/tmp/midibn-settings-path-XXXXXX";
    const char* made = mkdtemp(pattern);
    check(made != nullptr, "linux path: temporary folder");
    if (!made) return;
    const std::string base = made;
    const std::string program = base + "/program";
    const std::string config = base + "/config";
    mkdir(program.c_str(), 0700);
    mkdir(config.c_str(), 0700);
    setenv("XDG_CONFIG_HOME", config.c_str(), 1);
    bool portable = true;
    const std::string xdg = config + "/midibottleneck/settings.ini";

    check(midibn::gtkui::default_settings_path(program, &portable) == xdg && !portable, "linux path: no portable file gives the XDG path");
    check(midibn::gtkui::default_settings_path(std::string(), &portable) == xdg && !portable, "linux path: an unknown program folder gives the XDG path");
    const std::string portableFile = program + "/MIDIBottleneck Player.ini";
    touch(portableFile);
    check(midibn::gtkui::default_settings_path(program, &portable) == portableFile && portable, "linux path: the portable file next to the program wins");
    check(midibn::gtkui::default_settings_path(program, nullptr) == portableFile, "linux path: the portable flag is optional");
    unlink(portableFile.c_str());
    mkdir(portableFile.c_str(), 0700);   // a folder of that name is not a portable file
    check(midibn::gtkui::default_settings_path(program, &portable) == xdg && !portable, "linux path: a folder with that name is ignored");
    rmdir(portableFile.c_str());
    touch(program + "/midibottleneck player.ini");   // the name must match exactly
    check(midibn::gtkui::default_settings_path(program, &portable) == xdg && !portable, "linux path: a differently spelled file is ignored");
    unlink((program + "/midibottleneck player.ini").c_str());

    {   // the package layout: the program in a folder named "bin", the portable file in the main folder above it
        const std::string pkg = base + "/pkg";
        const std::string bin = pkg + "/bin";
        const std::string other = pkg + "/other";
        mkdir(pkg.c_str(), 0700);
        mkdir(bin.c_str(), 0700);
        mkdir(other.c_str(), 0700);
        const std::string top = pkg + "/MIDIBottleneck Player.ini";
        const std::string beside = bin + "/MIDIBottleneck Player.ini";
        touch(top);
        check(midibn::gtkui::default_settings_path(bin, &portable) == top && portable, "linux path: a file in the parent of the bin folder is found");
        check(midibn::gtkui::default_settings_path(other, &portable) == xdg && !portable, "linux path: a file in the parent of a folder not named bin is ignored");
        touch(beside);
        check(midibn::gtkui::default_settings_path(bin, &portable) == beside && portable, "linux path: a file next to the program wins over the one above");
        unlink(beside.c_str());
        unlink(top.c_str());
        check(midibn::gtkui::default_settings_path(bin, &portable) == xdg && !portable, "linux path: neither file gives the XDG path");
        rmdir(other.c_str());
        rmdir(bin.c_str());
        rmdir(pkg.c_str());
    }

    // HOME fallback and "nothing at all"
    unsetenv("XDG_CONFIG_HOME");
    setenv("HOME", base.c_str(), 1);
    check(midibn::gtkui::default_settings_path(program, &portable) == base + "/.config/midibottleneck/settings.ini", "linux path: HOME fallback");
    unsetenv("HOME");
    check(midibn::gtkui::default_settings_path(program, &portable).empty(), "linux path: no portable file, no XDG_CONFIG_HOME, no HOME gives no path");
    touch(portableFile);
    check(midibn::gtkui::default_settings_path(program, &portable) == portableFile, "linux path: the portable file works without HOME");

    // A write through the real file operations lands in the portable file, not in the XDG folder.
    {
        setenv("XDG_CONFIG_HOME", config.c_str(), 1);
        auto io = midibn::gtkui::make_settings_io(midibn::gtkui::default_settings_path(program, nullptr));
        std::string detail;
        check(io->write_atomic("format=1\nkdmapi=1\n", detail), "linux io: write into the portable file");
        check(slurp(portableFile) == "format=1\nkdmapi=1\n", "linux io: the portable file has the content");
        struct stat info;
        check(stat((config + "/midibottleneck").c_str(), &info) != 0, "linux io: nothing was written under the XDG folder");
        check(stat((portableFile + ".tmp").c_str(), &info) != 0, "linux io: no temp file is left behind");
    }

    {
        auto io = midibn::gtkui::make_settings_io(portableFile);
        check_large_settings_file(*io, "real io (Linux)");
    }

    check(!midibn::gtkui::program_folder().empty(), "linux path: the running program's folder is found");

    unlink(portableFile.c_str());
    rmdir(program.c_str());
    rmdir(config.c_str());
    rmdir(base.c_str());
}
#endif

} // namespace

// two Players open with 63 presets each save one more: the file then holds 65, and none may be lost when it is read.
void test_presets_of_two_players()
{
    auto line = [](const std::string& name) { ChannelPreset p; p.name = name; p.set_value(0, static_cast<midibn::ChannelAttribute>(0), 5); return serialize_channel_preset(p); };
    RememberedSettings before;
    for (int n = 0; n < 63; ++n) before.channel_presets.push_back(line("Preset " + std::to_string(n)));
    RememberedSettings disk = before, now = before;
    disk.channel_presets.push_back(line("From the first Player"));
    now.channel_presets.push_back(line("From the second Player"));
    carry_changed_settings(before, now, disk);
    const SettingsLoad l = parse_settings(serialize_settings(disk));
    check(l.settings.channel_presets.size() == 65 && l.settings.channel_presets == disk.channel_presets, "two Players, a full list of presets: the newest is still there at the next start");
    // a file made by hand has an end all the same: the menu has room for 100
    RememberedSettings many;
    for (int n = 0; n < 200; ++n) many.channel_presets.push_back(line("Preset " + std::to_string(n)));
    check(parse_settings(serialize_settings(many)).settings.channel_presets.size() <= 100, "a list made by hand stays within the menu's room");
}

int main()
{
    test_presets_of_two_players();
    test_defaults_and_round_trip();
    test_parse_cases();
    test_few_cpu_default_rule();
    test_store();
#ifdef _WIN32
    test_windows_file_io();
#else
    test_linux_settings_path();
#endif
    std::printf("settings tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
