// Remembered settings (prompt 013, Step 4): the few options the player keeps between runs, their plain-text file format,
// and a small store that loads them once and saves them atomically when one changes. Portable: the file operations come
// from a SettingsIo the frontend supplies (Win32 and GTK each have one; tests use a fake).
//
// Not remembered, by design: window position and size, the loaded file, the playback / bottleneck values on the main
// window (queue limit, overflow, rate model, processing values), and everything in Analysis, Channels and Track routing.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace app {

constexpr int kSettingsFormatVersion = 1;

// The largest settings file the parser accepts (channel presets can take about 1.7 KB each). Every reader reads up to
// this plus one byte, so a file that is really too big is still seen as too big and a file at the limit is read whole.
// The limit counts the whole file, an editor's byte order mark included, and the program never writes a bigger file.
constexpr size_t kMaximumSettingsFileBytes = 256 * 1024;

// (owner, 12-10: "Accept recommendation." to "Should the default allowance for 'Output-paced timeline' change from None to
// a small value such as 5 ms, so the song waits only when the output is really behind? I recommend yes, with None still selectable."):
// the allowance a new user starts with, in microseconds. A settings file that holds a value (also 0 = None) keeps it.
// (owner, 7:35 PM 12-10: "Add 125ms to the allowance choices, and make it the default"): 125 ms replaces the 5 ms of
// that morning; 5 ms and None stay in the list, and a stored value (also 0 or 5000) is kept as before.
constexpr int64_t kDefaultOutputPacedAllowanceUs = 125000;

// (project decision of 12-14): how the
// playback thread waits for each step on Windows (win32 WaitLeadPolicy). The values are kept in the settings file as words.
//   Steady     option B: an earlier start of the final spin in dense stretches, within a tenth of a thread per second.
//   Light      capped option A: the earlier start everywhere, at most a quarter of the time since the step before.
//   Precise    option A: the earlier start everywhere, no cap (the most exact, the most processor time).
//   Original   the old player's fixed 200 us everywhere.
enum class TimerMode { Steady = 0, Light = 1, Precise = 2, Original = 3 };
// The mode a user who never chose one gets: Light on processor (capped A). project decision of 12-14, B1214-C2-04: "1. Light on
// processor." (it was Steady until then; a stored choice is always kept).
constexpr TimerMode kDefaultTimerMode = TimerMode::Light;
// "steady", "light", "precise", "original" (the settings file and --timer-mode); false for anything else.
bool timer_mode_from_word(const std::string& word, TimerMode& mode);
const char* timer_mode_word(TimerMode mode);
// The stored value (-1 = not chosen) to the mode in force.
inline TimerMode timer_mode_effective(int stored)
{
    return stored >= 0 && stored <= 3 ? static_cast<TimerMode>(stored) : kDefaultTimerMode;
}

struct RememberedSettings {
    // Output: the MIDI device by name ("None" for no output). Empty = nothing chosen yet: the normal default.
    std::string output_name;
    bool kdmapi = false;
    bool direct_winmm = false;
    // System menu options (the controller's part)
    bool chase_midi_state = true;
    bool preserve_queue = false;
    bool output_paced = false;
    int64_t output_paced_allowance_us = kDefaultOutputPacedAllowanceUs;   // 0 = None (the song pauses during every send), up to 1 s; 125 ms at first
    bool apply_queue_limit = false;
    bool queue_age_limit = false;
    bool scale_note_interval = false;
    int64_t speed_window_us = 250000;   // Effective speed window (0 = instantaneous, else 25 ms .. 10 s)
    // System menu options (the frontend's part)
    bool always_on_top = false;
    bool borderless = false;
    int borderless_style = 0;           // 0 classic strip, 1 integrated header, 2 auto-hide overlay, 3 retro title bar, 4 bevelled strip, 5 classic strip at the system title-bar size
    bool show_processing = true;
    bool show_statistics = true;
    int scale_percent = 100;            // 50, 75, 100, 125, 150, 200
    // "Let other programs run while playback is behind": -1 not chosen yet (the automatic default applies), 0 off, 1 on
    int few_cpu_yield = -1;
    // Playback > Timer mode (Windows). -1 not chosen yet (kDefaultTimerMode applies), else a TimerMode value.
    int timer_mode = -1;
    // MIDI In (DD-231): the input devices the user ticked, by name (the choice is kept even while a device is
    // absent). Whether MIDI In itself is on is NOT remembered: it is off at every start.
    std::vector<std::string> midi_in_names;
    // "Live notes skip the song's queue" (MIDI In window). On by default, as on Android. Changes only the built-in synth.
    bool live_skips_queue = true;
    std::string kdmapi_provider;       // the KDMAPI provider file chosen among several (empty: the usual search order)
    std::string kdmapi_providers_seen;  // fingerprint of the providers found when it was chosen (the question comes back when they change)
    // Channel presets (item 2): what the user explicitly saves. Mode 0 = release other forced values first (default), 1 = add on top.
    int channel_preset_mode = 0;
    std::vector<std::string> channel_presets;   // one serialized preset per entry (app/channel_presets.h); a list is full at 64, up to 100 are read

    bool operator==(const RememberedSettings& o) const;
    bool operator!=(const RememberedSettings& o) const { return !(*this == o); }
};

enum class SettingsLoadState {
    Missing,      // no file: all defaults, nothing to say
    Ok,           // read; every key was understood or unknown (lines with unknown keys are kept, see unknown_lines)
    Damaged,      // not our format, or some values were wrong: defaults were used for those keys
    Unreadable,   // the file exists but could not be read; it is never overwritten before it has been read
    Newer         // written by a newer version: known keys used, the file is never overwritten
};

struct SettingsLoad {
    RememberedSettings settings;
    SettingsLoadState state = SettingsLoadState::Missing;
    int bad_items = 0;   // wrong or unreadable lines/values
    bool has_format = false;                  // the file has its "format=" line
    std::vector<std::string> unknown_lines;   // lines whose key this version does not know, as they stand in the file
};

// Parses the bytes of a settings file. Never fails: whatever cannot be understood falls back to the default of that key.
SettingsLoad parse_settings(const std::string& bytes);
// Puts into `target` what was changed between `before` and `now`, and leaves everything else of it alone. Of the two lists
// (MIDI In devices, channel presets) only the entries added or removed count; a preset replaces the one of the same name.
void carry_changed_settings(const RememberedSettings& before, const RememberedSettings& now, RememberedSettings& target);
// UTF-8 text: a comment line, "format=1", then one "key=value" per line, then the lines another version wrote (unknown_lines).
std::string serialize_settings(const RememberedSettings& settings, const std::vector<std::string>& unknown_lines = std::vector<std::string>());
// The name for the copy of a damaged settings file, beside it: ".../settings.ini" gives ".../settings (damaged copy).ini", from number 2
// on ".../settings (damaged copy 2).ini". For SettingsIo::keep_copy, which takes the first number whose file is not there yet.
std::string damaged_settings_copy_name(const std::string& path, int number);

// The few-processor option: on by default when exactly one logical processor is usable by the process, or when the PC
// has one physical core (onePhysicalCore; a Hyper-Threaded single core such as a Pentium 4 counts; decided 2026-10-30).
// A stored explicit choice (0 or 1) wins over the automatic default.
bool few_cpu_default_on(uint32_t usableLogicalProcessors, bool onePhysicalCore = false);
bool few_cpu_effective(int stored, uint32_t usableLogicalProcessors, bool onePhysicalCore = false);

// What the user is told, in plain language, once, without a box. `detail` is shown below "Details:" in the tooltip.
struct SettingsNote {
    std::string text;
    std::string detail;
    bool empty() const { return text.empty(); }
};

// The file operations. read() returns Missing when there is no file, Failed when it exists but cannot be read.
class SettingsIo {
public:
    enum class ReadResult { Ok, Missing, Failed };
    virtual ~SettingsIo() {}
    virtual ReadResult read(std::string& bytes, std::string& detail) = 0;
    // Writes the whole file so that a crash or a full disk leaves the old file intact (temp file, then replace).
    virtual bool write_atomic(const std::string& bytes, std::string& detail) = 0;
    // held around a read and the write that follows, so a second Player's save waits (or does nothing: one program only).
    virtual void lock() {}
    virtual void unlock() {}
    // a front end that can copy the file aside says true here and copies the whole file in keep_copy, under a name that is
    // still free (damaged_settings_copy_name). `where` = the copy's full path. False = no copy (detail says why): the damaged file is then
    // not replaced.
    virtual bool keeps_copies() const { return false; }
    virtual bool keep_copy(std::string& where, std::string& detail) { where.clear(); detail.clear(); return false; }
};

class SettingsStore {
public:
    explicit SettingsStore(std::unique_ptr<SettingsIo> io) : io_(std::move(io)) {}
    // settings whose saving was refused are tried once more when the program closes.
    ~SettingsStore();
    SettingsStore(const SettingsStore&) = delete;
    SettingsStore& operator=(const SettingsStore&) = delete;
    // Reads the file once. The loaded values count as "already saved": nothing is written until a setting changes.
    SettingsLoad load();
    // Writes `current` when it differs from what was loaded or last saved. A failed write is reported once through note().
    // Returns true when a write happened and succeeded. The file is read again first, and only what was changed in this run goes
    // into it (a second Player may have saved its own changes meanwhile). There but not readable, it is left alone (the change
    // holds for this run); written by a newer version since, the same with the usual note; gone or empty, it is written whole.
    bool save_if_changed(const RememberedSettings& current);
    // The note to show (empty when there is none). Set by load() and by the first failed write.
    const SettingsNote& note() const { return note_; }
    // set once a damaged file was copied aside and replaced: what happened, and where the copy is (else empty).
    const SettingsNote& copy_note() const { return copy_note_; }
    bool enabled() const { return io_ != nullptr; }
    bool read_only() const { return read_only_; }
    int write_count() const { return writes_; }

private:
    void note_newer_file();
    void note_write_failure(const std::string& detail);
    std::unique_ptr<SettingsIo> io_;
    RememberedSettings saved_;   // this run's settings when they were last read or saved: what differs from them is a change of this run
    bool read_only_ = false;
    bool write_failed_ = false;
    // a file that could not be read at the start is never replaced by this run's standard values.
    bool unread_ = false;                          // not read yet: it is read again before the first write
    std::unique_ptr<RememberedSettings> refused_;  // the settings whose saving failed last (not tried again on every refresh)
    bool good_ = false;                            // this run has read or written the whole file
    int writes_ = 0;
    SettingsNote note_, copy_note_;
    std::vector<std::string> unknown_lines_;       // the file's lines this version does not know, when it was last read or written
    std::string copied_to_, copied_bytes_;         // a damaged file already copied aside whose replacing was refused, and what it held
};

} // namespace app
} // namespace midibn
