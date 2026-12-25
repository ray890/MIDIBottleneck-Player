#include "fm_core.h"
#include "fmsynth.h"
#include "fm_voice_keep.h"
#include "midibn/app/live_input.h"   // live_send_active(), live_skips_queue(), SharedOutputHub (self-test)
extern "C" int fm_altbank_select(int gm, int parts);   // fm_gm_hyb_private.c: the other sound sets' records on / off (always built)

#if defined(_MSC_VER)
#include <chrono>
#include <intrin.h>
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#include <cpuid.h>
#include <x86intrin.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

// (project decision of 11-30: FM is public): the private-only sound-set entries are compiled into private builds only, so a
// public player carries neither their names nor their data (fm.cmake builds no private bank file into it).
#ifndef FM_PRIVATE_GM_OPTS
#define FM_PRIVATE_GM_OPTS
#endif

// FM1's engine drop 2 in its PC profile (fm.cmake: FMSYNTH_PC_PROFILE=1). The PC profile's contract is "every call from
// one thread", so the sending thread never calls the engine: fm_deliver() appends the message to a list under a lock, and the sound
// thread (render callback) takes the whole list at each engine block's start and hands every message to fmsynth_event() /
// fmsynth_sysex() before that block is made. The engine has no message limit (it applies and refills its queue), and this list
// grows as needed, so nothing waits and nothing is dropped for lack of room: the only limit is the processor (project decision of 11-26:
// "There should be no artificial message limit"). The render callback asks the engine for the next block's length
// (fmsynth_block_frames) and makes exactly those pieces, so messages are only ever handed over at a block's start and none plays
// late. Restart = fresh start (fmsynth_shutdown on close, fmsynth_init on open). Volume: whole-number gain (fmsynth_render_s16_gain).
// the window's settings go through a list too (their own, given ahead of any backlog); with a fixed delay set, a message
// waits in the list until its time (as in the Windows 98 port); without one (the default) it goes into the next block as before.

namespace midibn {
namespace synths {

#ifdef MIDIBN_WIN98_BUILD
extern "C" int w98_cpu_family();   // w98_clock.cpp: 0 = no CPUID (most 486s), 3 = 386, 4 = 486, 5 = Pentium, ...
const char* fm_slow_cpu_name()
{
    const int f = w98_cpu_family();
    return f == 3 ? "386" : (f == 0 || f == 4) ? "486" : nullptr;
}
int fm_start_voices() { return fm_slow_cpu_name() ? 4 : 16; }
int fm_start_rate() { return fm_slow_cpu_name() ? 11025 : 22050; }   // this ONE place
#else
const char* fm_slow_cpu_name() { return nullptr; }
int fm_start_voices() { return FmCore::kDefaultVoices; }
#ifndef MIDIBN_FM_DEFAULT_RATE_HZ
#define MIDIBN_FM_DEFAULT_RATE_HZ 44100
#endif
int fm_start_rate() { return MIDIBN_FM_DEFAULT_RATE_HZ; }
#endif

namespace {
const uint8_t kPanicMark = 0xFF;   // list entry "all notes off": length 0 followed by this byte
const uint8_t kVoicesMark = 0xFE;  // list entry "voice limit": length 0, this byte, the limit (1..65,535: two bytes, low first)
const uint8_t kSetMark = 0xFD;     // list entry "setting": length 0, this byte, id (2), part (1, 0xFF = all), value (4)
const uint8_t kOrigMark = 0xFC;    // list entry "extra-bank selector": length 0, this byte, which (0 = GM, 1 = parts), on (1)
const uint8_t kDueMark = 0xFB;     // list entry "due": length 0, this byte, a double (fixed delay only, before its message)
const uint8_t kStampMark = 0xFA;   // list entry "arrived": length 0, this byte, a double (the messages after it arrived then)
size_t mark_size(uint8_t kind)     // a mark's whole size, its two length bytes included
{
    return kind == kVoicesMark ? 5 : kind == kSetMark ? 10 : kind == kOrigMark ? 5 : (kind == kDueMark || kind == kStampMark) ? 3 + sizeof(double) : 3;
}
#ifdef MIDIBN_WIN98_BUILD
const int kDefDelay = 200, kDefBuffer = 200;   // (project decision of 11-30): 200 ms sound buffer, 200 ms fixed delay on Windows 9x
#else
const int kDefDelay = 0, kDefBuffer = 60;
#endif
// the sample rate's start value (fm.cmake: MIDIBN_FM_RATE_HZ, 44,100 Hz = the FM-1's own rate, unchanged for everyone who
// leaves it) and the choices the window offers (the engine's presets above 16 kHz; WASAPI converts every one of them for the sound card)
#ifndef MIDIBN_FM_DEFAULT_RATE_HZ
#define MIDIBN_FM_DEFAULT_RATE_HZ 44100
#endif
const int kFmDefaultRateHz = MIDIBN_FM_DEFAULT_RATE_HZ;

int clamp_voices(int n)
{
    const int pool = static_cast<int>(fmsynth_voice_max());
    if (n < 1) n = 1;
    if (n > pool) n = pool;
    return n;
}
}

// ------------------------------------------------------------------------------------------------ the rows
const std::vector<const char*>& fm_group_names()
{
    static const std::vector<const char*> g = { "General MIDI", "Voices", "Reverb", "Delay", "Chorus",
                                                "Phaser", "Distortion", "Filter", "Output", "Advanced" };
    return g;
}

const std::vector<FmRow>& fm_rows()
{
    static std::vector<FmRow> rows;
    if (!rows.empty()) return rows;
    struct Opt { int v; const char* t; };
    auto add = [&](uint16_t id, const char* label, int kind, int lo, int hi, int def, int group, std::initializer_list<Opt> opts) {
        FmRow r;
        r.id = id; r.label = label; r.kind = kind; r.lo = lo; r.hi = hi; r.def = def; r.group = group;
        for (const Opt& o : opts) r.opts.push_back(std::make_pair(o.v, o.t));
        rows.push_back(r);
    };
    // General MIDI (group 0): General MIDI on, sounds = the Sonivox native FM bank (engine value 2), as on Windows 98.
    add(0x0C00, "General MIDI mode", 0, 0, 1, 1, 0, {});
    // (project decision): the private-only entries carry "(Private)"; FM1's DMXOPL keeps its name. Extra banks (values 4 and up, GM
    // sounds; 6 and up, parts): the engine gets its DMXOPL slot (1 / bank 2) and fm_altbank_select picks the extra bank's records.
    add(0x0C04, "General MIDI sounds", 2, 0, 3, 2, 0, { { 2, "Sonivox native FM sounds" }, { 0, "Sonivox sounds as DX7 voices" }, { 1, "DMXOPL" } FM_PRIVATE_GM_OPTS });
    // the private DMXOPL variants follow "DMXOPL" in the list: 4 = unmodified, 5 = DMXOPL pitches (test name, a placeholder).
    {
        FmRow& gr = rows.back();
        size_t at = 3;   // after "DMXOPL"
        // Apogee (6, always) and Freedoom (7, only when its private file is built in) follow the DMXOPL variants.
        gr.opts.insert(gr.opts.begin() + at++, std::make_pair(6, "Apogee Sound System")); gr.hi = 6;
        (void)at;
        gr.hi = kFmSetFromFile;   //
    }
    add(0x0C01, "Songs may switch General MIDI on and off", 0, 0, 1, 0, 0, {});
    add(0x0C03, "General MIDI reverb amount", 1, 0, 127, 40, 0, {});
    add(0x0C05, "Stereo drums (native sounds)", 0, 0, 1, 1, 0, {});
    // (project decision of 12-23): only the factory voices; the other entries repeated the General MIDI list without its
    // drums. Their saved values (1 to 9) are still accepted and carried over (carry_old_sounds), so the row's highest value stays 9.
    add(kFmPartBank, "Sounds when General MIDI is off", 2, 0, kFmPartFromFile, 0, 0, { { 0, "FM-1 factory DX7 voices" } });
    // Voices (1). 0x0400 = the player's voice limit (fm.voices; default FmCore::kDefaultVoices, up to 65,535, within the build's pool).
#ifdef MIDIBN_WIN98_BUILD
    add(0x0400, "Voice limit", 1, 1, 254, fm_start_voices(), 1, {});   // the 9x engine library is built with VOICE_MAX=254
#else
    add(0x0400, "Voice limit", 1, 1, FmCore::kMaxVoices, FmCore::kDefaultVoices, 1, {});
#endif
    // "Automatic voice limit", off by default (user: "a default-off tick box setting in all synths in all
    // platforms"). Since an earlier change it is the player's own row: the shared rule (midibn::AutoVoiceCap) runs over each sound callback and
    // lowers the voice pool's limit in force (auto_voices_step); the engine always gets 0x0401 = 0, so its own
    // governor never acts (design autovox-design-1210.md section 3: "two rules never fight"). Off: bit-identical to builds before it.
    // on, the engine also gets a load clock and starts new notes with 2 operators when a block is nearly full (auto_voices_begin).
    add(0x0401, "Automatic voice limit", 0, 0, 1, 0, 1, {});
    // Effects: the engine's own effect rows (0x0500 | effect << 4 | parameter)
    // reverb off by default (project decision of 12-06; project decision of 11-20: reverb OFF by
    // default in both synths). The engine's own table still starts it on; apply_all gives every row's value, so this default rules.
    add(0x0550, "Reverb on", 0, 0, 1, 0, 2, {});  add(0x0551, "Reverb time", 1, 0, 127, 64, 2, {});
    add(0x0552, "Reverb return", 1, 0, 127, 100, 2, {});  add(0x0553, "Reverb damping", 1, 0, 127, 64, 2, {});
    // delay off by default too (project decision of 12-15).
    add(0x0540, "Delay on", 0, 0, 1, 0, 3, {});  add(0x0541, "Delay time", 1, 0, 127, 20, 3, {});
    add(0x0542, "Delay feedback", 1, 0, 127, 50, 3, {});  add(0x0543, "Delay return", 1, 0, 127, 100, 3, {});
    add(0x0544, "Delay damping", 1, 0, 127, 64, 3, {});
    add(0x0530, "Chorus on", 0, 0, 1, 0, 4, {});  add(0x0531, "Chorus rate", 1, 0, 127, 50, 4, {});
    add(0x0532, "Chorus depth", 1, 0, 127, 60, 4, {});  add(0x0533, "Chorus mix", 1, 0, 127, 64, 4, {});
    add(0x0520, "Phaser on", 0, 0, 1, 0, 5, {});  add(0x0521, "Phaser rate", 1, 0, 127, 40, 5, {});
    add(0x0522, "Phaser depth", 1, 0, 127, 80, 5, {});  add(0x0523, "Phaser feedback", 1, 0, 127, 60, 5, {});
    add(0x0524, "Phaser mix", 1, 0, 127, 64, 5, {});
    add(0x0500, "Distortion on", 0, 0, 1, 0, 6, {});  add(0x0501, "Distortion drive", 1, 0, 127, 40, 6, {});
    add(0x0502, "Distortion tone", 1, 0, 127, 100, 6, {});  add(0x0503, "Distortion level", 1, 0, 127, 100, 6, {});
    add(0x0510, "Filter on", 0, 0, 1, 0, 7, {});
    add(0x0511, "Filter type", 2, 0, 2, 0, 7, { { 0, "Low pass" }, { 1, "Band pass" }, { 2, "High pass" } });
    add(0x0512, "Filter cutoff", 1, 0, 127, 127, 7, {});  add(0x0513, "Filter resonance", 1, 0, 127, 0, 7, {});
    // The player's own (group 8)
    add(kFmVolume, "Volume (percent)", 1, 0, 200, 100, 8, {});
    add(kFmDelayMs, "Fixed delay (ms)", 1, 0, 500, kDefDelay, 8, {});
    add(kFmBufferMs, "Sound buffer (ms)", 1, 20, 500, kDefBuffer, 8, {});
    add(kFmExactTiming, "Exact note timing", 0, 0, 1, 1, 8, {});   // (project decision, option 3: a setting, on by default)
#ifdef MIDIBN_WIN98_BUILD
    add(kFmRateHz, "Sample rate", 2, 8000, 48000, fm_start_rate(), 8,   // the rates a 9x sound card takes; 11,025 (the start on a 486 or 386) is offered
        { { 11025, "11,025 Hz" }, { 22050, "22,050 Hz" }, { 32000, "32,000 Hz" }, { 44100, "44,100 Hz" }, { 48000, "48,000 Hz" } });
#else
    add(kFmRateHz, "Sample rate", 2, 8000, 96000, kFmDefaultRateHz, 8,
        { { 22050, "22,050 Hz" }, { 32000, "32,000 Hz" }, { 44100, "44,100 Hz" }, { 48000, "48,000 Hz" }, { 88200, "88,200 Hz" }, { 96000, "96,000 Hz" } });
#endif
    // Advanced (9): engine rows checked against set_tab_fx.inc / set_tab_audio.inc / set_tab_part.inc (on Windows 98)
    add(0x0571, "Bypass all effects", 0, 0, 1, 0, 9, {});                       // SET_FX_BYPASS: the six effects skipped, settings kept
    add(0x0803, "FM gain (dB)", 1, -24, 12, 0, 9, {});                          // SET_AUDIO_FM_GAIN, whole dB, before the limiter
    add(0x0804, "Limiter", 0, 0, 1, 1, 9, {});                                  // SET_AUDIO_LIMITER
    add(0x0204, "Obey a song's master volume message", 0, 0, 1, 1, 9, {});     // SET_PART_MVOL_SYX: IGNORE | OBEY
    // (project decision of 12-15):
    // SET_AUDIO_OP_LIMIT, a test setting of the engine (FM1: not saved, cleared by every init or reset), so the player stores it
    // (key fm.operator_limit) and gives it again at every engine start (apply_all). Stored: 0 = off; 1..4 = a new note keeps at most 4/3/2/1 operators; 5 = at most 5 (unchanged by the import).
    // The name is provisional (FM1's is "OPERATOR LIMIT"; the user approves the wording).
    // (project decision of 12-17): 5 = at most 5 operators (set_wire.c's local change), listed after Off; "Off" says every operator plays.
    add(0x0809, "Operator limit", 2, 0, 5, 0, 9,
        { { 0, "Off (every operator)" }, { 5, "5 operators per note" }, { 1, "4 operators per note" }, { 2, "3 operators per note" }, { 3, "2 operators per note" }, { 4, "1 operator per note" } });
    // the STORED value keeps its old meaning (saved settings, fm.operator_limit in synth.ini): 0 = off, 1..4 = 4..1 operators, 5 = 5 operators.
    // FM1's row 0x0809 is OFF|5|4|3|2|1 (1..5 = 5..1 operators): apply_one translates (op_limit_engine_value) where the value goes to the engine.
    // (project decision of 12-15): SET_AUDIO_PERF_QUIET, also a test setting of the engine
    // (not saved, cleared by init or reset): 0 = off, 1 = an operator quieter than 72 dB is dropped, 2 = 60 dB (set_wire.c). Name provisional.
    add(0x0808, "Drop quiet operators sooner", 2, 0, 2, 0, 9,
        { { 0, "Off" }, { 1, "Below 72 dB" }, { 2, "Below 60 dB" } });
    return rows;
}

namespace fm_detail {
const FmRow* find_row(uint16_t id)
{
    const std::vector<FmRow>& rows = fm_rows();
    for (size_t i = 0; i < rows.size(); i++) if (rows[i].id == id) return &rows[i];
    return nullptr;
}
// The settings file keys: the three the output had before keep their names (fm.voices, fm.volume_percent, fm.ahead_ms).
std::string key_of(uint16_t id)
{
    switch (id) {
    case 0x0400: return "fm.voices";
    case kFmVolume: return "fm.volume_percent";
    case kFmBufferMs: return "fm.ahead_ms";
    case kFmDelayMs: return "fm.delay_ms";
    case kFmRateHz: return "fm.rate_hz";
    case kFmExactTiming: return "fm.exact_timing";
    // a new name, so the old row's saved "fm.s0401=1" (its old default, written by every save) does not turn it on
    case 0x0401: return "fm.auto_voice_limit";
    case 0x0809: return "fm.operator_limit";   //
    case 0x0808: return "fm.quiet_drop";       //
    default: break;
    }
    char b[24];
    std::snprintf(b, sizeof b, "fm.s%04x", static_cast<unsigned>(id));   // was wsprintfA (same text)
    return b;
}
// the Operator limit as stored by the player (0 = off, 1..4 = 4..1 operators, 5 = 5 operators; the meaning it has always had in
// saved settings) to FM1's row 0x0809 (0 = off, 1..5 = 5..1 operators).
int op_limit_engine_value(int stored) { return stored >= 1 && stored <= 4 ? stored + 1 : (stored == 5 ? 1 : 0); }
bool own_row(uint16_t id) { return id == kFmVolume || id == kFmDelayMs || id == kFmBufferMs || id == 0x0400 || id == kFmRateHz || id == kFmExactTiming; }
// a sample rate not in the row's list (an edited settings file) is the default
int valid_value(const FmRow& r, int v)
{
    if (r.id == kFmPartBank && v >= 0 && v <= 9) return v;   // an old choice, for carry_old_sounds
    if (r.id == kFmPartBank && v == kFmPartFromFile) return v;   //
    if (r.id == 0x0C04 && v == kFmSetFromFile) return v;     // not in the row's list (see fm_core.h)
    if (r.kind != 2 || r.opts.empty()) return v;   // every list row (was: the rate row only), as Linux load_settings checked
    for (size_t i = 0; i < r.opts.size(); i++) if (r.opts[i].first == v) return v;
    return r.def;
}
void put_u32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back(static_cast<uint8_t>(x >> (8 * i))); }
}
using namespace fm_detail;

// ------------------------------------------------------------------------------------------------ the list
// the window's settings (voice limit, engine settings, DMXOPL selector) have their own list (sets_), given to the engine at
// every block start ahead of any backlog of messages, so a change in the window applies at once even while FM is behind (decided:
// changes in the FM window apply at once). The song's own messages, its SysEx and General MIDI Reset stay in the message list, in order.
void FmCore::push_voice_limit(int n)
{
    std::lock_guard<std::mutex> g(lock_);
    sets_.push_back(0); sets_.push_back(0); sets_.push_back(kVoicesMark);
    sets_.push_back(static_cast<uint8_t>(n & 0xFF)); sets_.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
}

void FmCore::push_set(uint16_t id, int part, int32_t value)
{
    std::lock_guard<std::mutex> g(lock_);
    sets_.push_back(0); sets_.push_back(0); sets_.push_back(kSetMark);
    sets_.push_back(static_cast<uint8_t>(id & 0xFF)); sets_.push_back(static_cast<uint8_t>(id >> 8));
    sets_.push_back(part < 0 ? 0xFF : static_cast<uint8_t>(part));
    put_u32(sets_, static_cast<uint32_t>(value));
}

void FmCore::push_altbank(int which, int on)
{
    std::lock_guard<std::mutex> g(lock_);
    sets_.push_back(0); sets_.push_back(0); sets_.push_back(kOrigMark);
    sets_.push_back(static_cast<uint8_t>(which)); sets_.push_back(static_cast<uint8_t>(on < 0 ? 0 : (on > 5 ? 5 : on)));   // 0 = FM1's DMXOPL, 1 = unmodified, 2 = DMXOPL pitches, 3 = Apogee, 4 = Freedoom, 5 = from a file
}

// any thread. The sound thread takes the bank over at its next extra-bank entry (every start lists both selectors); the bank it
// replaces comes back into file_next_ and is freed here at the next call or with the output, never on the sound thread.
void FmCore::set_bank_file(std::shared_ptr<const FmBankFile> bank)
{
    {
        std::lock_guard<std::mutex> g(lock_);
        file_next_.swap(bank);
        file_new_ = true;
    }
    if (open_.load()) push_altbank(2, 0);
}

// see fm_core.h
bool FmCore::read_bank_bytes(const std::string& path, std::vector<uint8_t>& bytes) const
{
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    bytes.clear();
    size_t got = 1;
    while (got != 0 && bytes.size() <= kFmBankFileMax) {
        const size_t at = bytes.size(), want = std::min<size_t>(65536, kFmBankFileMax + 1 - at);
        bytes.resize(at + want);
        got = std::fread(&bytes[at], 1, want, f);
        bytes.resize(at + got);
    }
    const bool ok = std::ferror(f) == 0;   // (a folder opens on Linux, but cannot be read)
    std::fclose(f);
    return ok;
}

static bool syx_name(const std::string& path)
{
    std::string end = path.size() < 4 ? std::string() : path.substr(path.size() - 4);
    for (size_t i = 0; i < end.size(); i++) if (end[i] >= 'A' && end[i] <= 'Z') end[i] = static_cast<char>(end[i] + 32);
    return end == ".syx";
}

static std::string bank_name(const std::string& path)
{
    const size_t cut = path.find_last_of("/\\");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

std::shared_ptr<FmBankFile> FmCore::open_bank(const std::string& path, FmBankState& st) const
{
    st = FmBankState();
    st.path = path;
    st.name = bank_name(path);
    std::vector<uint8_t> bytes;
    if (!read_bank_bytes(path, bytes)) { st.error = "The file " + st.name + " could not be opened."; return nullptr; }
    std::shared_ptr<FmBankFile> bank = std::make_shared<FmBankFile>();
    if (!fm_bank_file_read(bytes.empty() ? nullptr : &bytes[0], bytes.size(), st.name, *bank, st.error)) return nullptr;
    st.dx7 = bank->kind == FmBankKind::Dx7;
    st.format = bank->format;
    st.notes = bank->notes;
    st.loaded = true;
    return bank;
}

bool FmCore::load_bank_file(const std::string& path, std::string& error)
{
    FmBankState st;
    const std::shared_ptr<FmBankFile> bank = open_bank(path, st);
    if (!bank) { error = st.error; return false; }
    { std::lock_guard<std::mutex> g(vals_lock_); bank_state_ = st; }
    set_bank_file(bank);
    if (st.dx7) {   // one row at a time names the file
        const bool again = file_choice() == 2;
        if (setting(0x0C04) == kFmSetFromFile) put_setting(0x0C04, find_row(0x0C04)->def);
        if (setting(0x0C00) != 0) put_setting(0x0C00, 0);
        put_setting(kFmPartBank, kFmPartFromFile);
        if (again) settings_changed();
        return true;
    }
    const bool there = setting(0x0C00) != 0 && setting(0x0C04) == kFmSetFromFile;
    if (setting(0x0C00) == 0) put_setting(0x0C00, 1);   // the mode first, then the set, as a page does for every other set
    put_setting(0x0C04, kFmSetFromFile);
    if (setting(kFmPartBank) == kFmPartFromFile) put_setting(kFmPartBank, 0);
    if (there) settings_changed();   // only the file is new: put_setting had nothing to save
    return true;
}

int FmCore::file_choice() const
{
    if (setting(0x0C00) == 0 && setting(kFmPartBank) == kFmPartFromFile) return 2;
    return setting(0x0C04) == kFmSetFromFile ? 1 : 0;
}

void FmCore::restore_bank_file(const std::string& path)
{
    const int want = file_choice();
    FmBankState st;
    std::shared_ptr<FmBankFile> bank;
    if (want != 0) {
        if (path.empty()) st.error = "No file is chosen.";
        else bank = open_bank(path, st);
        if (bank && st.dx7 != (want == 2)) {   // another file under the same name
            bank.reset();
            st.loaded = false; st.format.clear(); st.notes.clear();
            st.error = want == 2 ? "The file " + st.name + " no longer holds DX7 sounds." : "The file " + st.name + " now holds DX7 sounds. Choose it again to play them.";
        }
        if (!bank) { st.dx7 = want == 2; st.error += want == 2 ? " The FM-1 factory DX7 voices play instead." : " The default set plays instead."; }
    } else {
        if (path.empty()) return;   // settings without this entry: the file known so far stays in the list
        st.path = path;
        st.name = bank_name(path);
        st.dx7 = syx_name(path);
    }
    { std::lock_guard<std::mutex> g(vals_lock_); bank_state_ = st; }
    set_bank_file(bank);
}

FmBankState FmCore::bank_file() const
{
    std::lock_guard<std::mutex> g(vals_lock_);
    return bank_state_;
}

void FmCore::set_voice_limit(int n)
{
    n = clamp_voices(n);
    voices_ = n;
    if (open_.load()) push_voice_limit(n);   // applied by the sound thread at the next block's start, ahead of any backlog
}

// the engine's wide voice pool (VOICE_MAX 65,535, FM1 bigpool) reserves memory for the limit at once; -3 = the memory is
// not there and nothing changed: the old limit stays in force (keep_voices_, so fm_voice_keep does not retry every block) and the
// Statistics tab says so. Sound thread, between two render calls (or before the sound thread starts).
void FmCore::apply_voice_limit(int n, bool starting)
{
    const int r = (test_refuse_voices_above_ != 0 && n > test_refuse_voices_above_) ? -3 : fmsynth_set_voice_limit(static_cast<uint32_t>(n));   // (the first part: self-test only)
    if (r == -3) {
        voices_refused_at_ = n;
        voices_refused_.fetch_add(1, std::memory_order_relaxed);
        if (starting) {
            // a refused (re)start falls back to the limit that worked last, else the product default, not the
            // engine's own 32; the first one that fits stays.
            const int tries[2] = { last_good_voices_, fm_start_voices() };
            for (int t : tries)
                if (t > 0 && t != n && fmsynth_set_voice_limit(static_cast<uint32_t>(t)) == 0) { keep_voices_ = t; break; }
        } else {
            (void)fmsynth_set_voice_limit(static_cast<uint32_t>(keep_voices_));   // the old size is reserved already
        }
    } else if (r == 0) {
        keep_voices_ = n;
        last_good_voices_ = n;
        voices_refused_at_ = 0;
    }
    voices_in_force_ = keep_voices_;
}

FmCore::FmCore()
{
    const std::vector<FmRow>& rows = fm_rows();
    for (size_t i = 0; i < rows.size(); i++) vals_[rows[i].id] = rows[i].def;
    rate_ = static_cast<unsigned>(fm_start_rate());
    voices_ = keep_voices_ = fm_start_voices(); voices_in_force_ = keep_voices_;   // P21-9XFM: kDefaultVoices (as the member defaults), the processor's start value on Windows 9x
}
unsigned FmCore::default_rate() { return static_cast<unsigned>(fm_start_rate()); }
std::string FmCore::rate_note() const { std::lock_guard<std::mutex> g(note_lock_); return rate_note_; }

// the sender's clock read for due marks. A flood gives millions of messages a second, and a QueryPerformanceCounter
// per message cost messages. The processor's cycle counter is read instead (a few cycles); the clock is read again only when that
// counter moved on by 4096 cycles or more (about 1-4 us on any processor of 1 GHz or more): well under one sample (20.8 us at 48 kHz),
// so a due mark differs from a fresh read by less than one sample. Per thread (each sender keeps its own last read).
// only where the processor says its cycle counter is invariant (CPUID 0x80000007, EDX bit 8: it runs at one rate in
// every power and sleep state). Older processors (most before about 2008: Pentium 4, Pentium M, Core 2, Athlon 64) may stop the
// counter in deep sleep or slow it with SpeedStep / Cool'n'Quiet; there the first messages after the sender slept could get a due
// time from before the sleep (early, or skipped as late in the Drop choices). Those use the plain clock, as before. A processor
// without CPUID (386, early 486) never reaches CPUID or the cycle counter (32-bit builds test for CPUID first). A counter that went
// back (another core, a virtual machine) or jumped wraps to a large difference and reads the clock afresh.
// The decision alone (testable with made-up processors): CPUID must exist, its extended leaf 0x80000007 must exist, and EDX bit 8 must be set.
bool FmCore::cheap_clock_decide(bool has_cpuid, unsigned max_ext_leaf, unsigned edx_80000007)
{
    if (!has_cpuid) return false;                      // 386, early 486: no CPUID, no cycle counter
    if (max_ext_leaf < 0x80000007u) return false;     // the power-management leaf does not exist
    return (edx_80000007 & (1u << 8)) != 0;            // invariant cycle counter
}

bool FmCore::cheap_clock_probe()
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return [] {
        bool has_cpuid = true;
#if defined(_M_IX86)
        const unsigned f = __readeflags();   // CPUID exists when the ID flag (bit 21) can be changed
        __writeeflags(f ^ (1u << 21));
        has_cpuid = ((__readeflags() ^ f) & (1u << 21)) != 0;
        __writeeflags(f);
#endif
        unsigned max_leaf = 0, edx = 0;
        if (has_cpuid) {   // CPUID is never executed without the flag test saying it exists
            int r[4];
            __cpuid(r, static_cast<int>(0x80000000u));
            max_leaf = static_cast<unsigned>(r[0]);
            if (max_leaf >= 0x80000007u) { __cpuid(r, static_cast<int>(0x80000007u)); edx = static_cast<unsigned>(r[3]); }
        }
        return cheap_clock_decide(has_cpuid, max_leaf, edx);
    }();
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
    return [] {
        unsigned a = 0, b = 0, c = 0, d = 0;
        const unsigned max_leaf = __get_cpuid_max(0x80000000u, nullptr);   // 0 when there is no CPUID at all
        const bool has_cpuid = max_leaf != 0;
        if (has_cpuid && max_leaf >= 0x80000007u) __cpuid(0x80000007u, a, b, c, d);
        return cheap_clock_decide(has_cpuid, max_leaf, d);
    }();
#else
    return false;
#endif
}

bool FmCore::cheap_clock_usable()
{
    static const bool ok = cheap_clock_probe();   // asked once
    return ok;
}

double FmCore::now_frames_cheap()
{
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    if (test_cheap_off_ || !cheap_clock_usable()) return now_frames();
    static thread_local unsigned long long last_tsc = 0;
    static thread_local double last_frames = 0.0;
    const unsigned long long t = __rdtsc();
    if (last_tsc == 0 || t - last_tsc >= 4096ull) { last_tsc = t; last_frames = now_frames(); }
    return last_frames;
#else
    return now_frames();   // no cycle counter read here: the plain clock
#endif
}


void FmCore::push_entry(const uint8_t* bytes, size_t length, bool panic, double due)
{
    // the list is never grown past kChunkBytes under the lock (a flood used to copy up to about 1 GB here while the sound
    // thread waited for the lock): a full list moves whole into full_ and the writing goes on in a spare buffer, prepared outside the lock.
    std::vector<uint8_t> fresh, extra;   // freed (if unused) after the lock is let go
    std::unique_lock<std::mutex> g(lock_);
    push_entry_locked(g, fresh, extra, bytes, length, panic, due);
}

void FmCore::push_entry_locked(std::unique_lock<std::mutex>& g, std::vector<uint8_t>& fresh, std::vector<uint8_t>& extra, const uint8_t* bytes, size_t length, bool panic, double due)
{
    const size_t need = (panic ? 3 : 2 + length + (due > 0 ? 3 + sizeof(double) : 0)) + 3 + sizeof(double);
    while (!pending_.empty() && pending_.size() + need > kChunkBytes) {
        if (spare_.empty() && fresh.capacity() < kChunkBytes) {
            g.unlock();
            fresh.reserve(kChunkBytes);   // the only allocation, never under the lock
            g.lock();
            continue;   // the sound thread may have taken the list meanwhile
        }
        full_.emplace_back(std::move(pending_), pending_msgs_);
        pending_msgs_ = 0;
        last_mark_due_ = -1;   // a new list starts with its own due mark
        if (!spare_.empty()) { pending_ = std::move(spare_.back()); spare_.pop_back(); }
        else pending_ = std::move(fresh);
        pending_.clear();
        if (spare_.size() > kSpares) { extra = std::move(spare_.back()); spare_.pop_back(); }
        // at the door's size every list starts with its own arrival stamp (the same time the messages had: nothing heard
        // changes), so a list can be judged alone; then the door (it may let the lock go, as the allocation above does).
        if (door_chunks_ != 0 && full_.size() + 1 >= door_chunks_) { last_stamp_ = -1; door_locked(g); }
    }
    if (pending_.capacity() < need) pending_.reserve(kChunkBytes > need ? kChunkBytes : need);   // an empty list: nothing copied
    // due times never go back (as the engine's own offsets: an earlier one is moved up). The list is given in order, so a
    // message behind a later-due one waits for it anyway; before, it kept its own earlier time (the Fixed delay slider moved down, or
    // back to 0 while delayed messages waited), looked "too late" when it was finally reached, and the Drop choices skipped it, a
    // note-off too: a note left hanging. A message without a due time behind one still waiting gets that time too.
    if (!panic && (due > 0 || last_due_ > stamp_clock_.load(std::memory_order_relaxed))) {
        if (due < last_due_) due = last_due_;
        last_due_ = due;
    }
    if (!panic && due <= 0) {   // the arrival time (the sound thread's clock at its last callback start), once per callback
        const double now = stamp_clock_.load(std::memory_order_relaxed);
        if (now != last_stamp_) {
            last_stamp_ = now;
            last_mark_due_ = -1;   // a stamp mark ends the shared due mark
            pending_.push_back(0); pending_.push_back(0); pending_.push_back(kStampMark);
            uint8_t d[sizeof(double)];
            std::memcpy(d, &now, sizeof d);
            pending_.insert(pending_.end(), d, d + sizeof d);
        }
    } else if (!panic) last_stamp_ = -1;   // a due mark carries its own time; the next message without one writes a stamp again
    if (panic) {
        pending_.push_back(0); pending_.push_back(0); pending_.push_back(kPanicMark);
        last_mark_due_ = -1;   //
    } else {
        if (due > 0 && due != last_mark_due_) {   // a "due" mark before the message (unless the mark before it has this time)
            last_mark_due_ = due;
            pending_.push_back(0); pending_.push_back(0); pending_.push_back(kDueMark);
            uint8_t d[sizeof(double)];
            std::memcpy(d, &due, sizeof d);
            pending_.insert(pending_.end(), d, d + sizeof d);
        }
        pending_.push_back(static_cast<uint8_t>(length & 0xFF));
        pending_.push_back(static_cast<uint8_t>((length >> 8) & 0xFF));
        pending_.insert(pending_.end(), bytes, bytes + length);
        ++pending_msgs_;
        handed_.store(handed_.load(std::memory_order_relaxed) + 1, std::memory_order_release);   // (F2): under lock_, no locked add
    }
}

// (see fm_core.h and fm_door.h). lock_ held by `g`; let go while the oldest list is read. A message is touched only when
// the sound thread's last callback already found its time too late (the cut-off only moves forward, so the sound thread would skip it
// whenever it reached it); the first message in time ends the reading and everything from there stays as it is.
void FmCore::door_locked(std::unique_lock<std::mutex>& g)
{
    // one list for the one just filled; a second one while more than the door's size wait (after a time the door could not act)
    if (door_once(g) && full_.size() > door_chunks_) door_once(g);
}

bool FmCore::door_once(std::unique_lock<std::mutex>& g)
{
    if (door_chunks_ == 0 || door_hole_ || full_.size() < door_chunks_) return false;
    const int wf = wf_now();
    if (wf == static_cast<int>(output::WhenFull::Wait)) return false;
    const double cw = door_cut_wall_.load(std::memory_order_relaxed), cd = door_cut_due_.load(std::memory_order_relaxed);
    if (cw <= 0) return false;
    if (join_mark_ > done_.load(std::memory_order_acquire)) return false;   // joined live keys still listed: untouched
    const size_t h = static_cast<size_t>(door_at_ + 1);
    if (h + 1 >= full_.size()) return false;
    if (door_at_ >= 0 && full_[static_cast<size_t>(door_at_)].first.size() > kChunkBytes) return false;   // a digest this large (a flood of messages the rule plays in place) waits for the sound thread
    // 0: the list starts with no time of its own (it goes on with the time of the list before it), 1: starts too late, 2: starts in time
    auto lead = [&](const std::vector<uint8_t>& c) -> int {
        size_t i = 0;
        while (i + 3 <= c.size() && c[i] == 0 && c[i + 1] == 0 && c[i + 2] == kPanicMark) i += 3;
        if (i + 3 + sizeof(double) > c.size() || c[i] != 0 || c[i + 1] != 0) return 0;
        const uint8_t kind = c[i + 2];
        if (kind != kStampMark && kind != kDueMark) return 0;
        double t;
        std::memcpy(&t, &c[i + 3], sizeof t);
        return t < (kind == kStampMark ? cw : cd) ? 1 : 2;
    };
    // The first later list that starts with a time starts too late: everything before it is older (times in the list never go back),
    // so this list is late throughout. (Lists written below the door's size start with a time only when the time changed.)
    const int lead_h = lead(full_[h].first);
    if (lead_h == 2) return false;
    {
        size_t k = h + 1;
        int lk = 0;
        while (k < full_.size() && (lk = lead(full_[k].first)) == 0) ++k;
        if (lk != 1) return false;
    }
    const bool fresh_digest = door_at_ < 0;
    if (fresh_digest) door_ = FmDoorDigest();
    std::vector<uint8_t> work = std::move(full_[h].first);   // its place (and its count) stay in full_
    const uint64_t m = full_[h].second;
    const bool notes = wf == static_cast<int>(output::WhenFull::KeepNoteOffs) || wf == static_cast<int>(output::WhenFull::DropOldestNotes);
    const uint32_t epoch = door_epoch_;
    door_hole_ = true;
    g.unlock();

    const std::chrono::steady_clock::time_point door_t0 = std::chrono::steady_clock::now();   // twice per list of 256 KB (door_ns_)
    FmDoorDigest d = door_;
    std::vector<uint8_t> out;
    out.reserve(8192);
    out.resize(3 + sizeof(double));   // the digest's own arrival stamp (used when it starts a digest)
    uint64_t kept = 0, seen = 0;
    double newest = -1;
    bool timed = lead_h == 0;   // no time of its own: late as the list after it (above)
    size_t i = 0;
    const size_t n = work.size();
    for (;;) {
        if (i + 2 > n) { i = n; break; }
        const size_t l = static_cast<size_t>(work[i]) | (static_cast<size_t>(work[i + 1]) << 8);
        if (l == 0) {
            if (i + 3 > n) break;
            const uint8_t kind = work[i + 2];
            if (kind == kStampMark || kind == kDueMark) {
                if (i + 3 + sizeof(double) > n) break;
                double t;
                std::memcpy(&t, &work[i + 3], sizeof t);
                if (!(t < (kind == kStampMark ? cw : cd))) break;   // in time from here on
                newest = kind == kStampMark ? t : t - (cd - cw);   // on the wall clock
                timed = true;
                i += 3 + sizeof(double);
                continue;
            }
            if (kind != kPanicMark) break;
            kept += d.flush(out);   // "all notes off" keeps its place, the state before it first
            out.push_back(0); out.push_back(0); out.push_back(kPanicMark);
            i += 3;
            continue;
        }
        if (i + 2 + l > n || !timed) break;
        if (notes) kept += d.feed(&work[i + 2], l, out);   // events choices: only counted, nothing kept
        else if (tally_on_) tally_skipped(&work[i + 2], l);   // (test switch only; events choices: every one goes)
        ++seen;
        i += 2 + l;
    }
    const size_t body_end = out.size();
    const uint64_t tail_msgs = d.tail(out);
    const bool rest = i < n;   // not late (or not readable) from here: kept as it is, and the digest ends with this list
    if (rest) out.insert(out.end(), work.begin() + static_cast<std::ptrdiff_t>(i), work.end());
    if (newest < 0) newest = cw - 1;
    out[0] = 0; out[1] = 0; out[2] = kStampMark;
    std::memcpy(&out[3], &newest, sizeof newest);

    door_ns_.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - door_t0).count()), std::memory_order_relaxed);
    door_seen_.fetch_add(seen, std::memory_order_relaxed);
    g.lock();
    door_hole_ = false;
    if (epoch != door_epoch_) return false;   // the lists were thrown away meanwhile (Stop): this one went with them, counted there
    uint64_t before = m, after;
    if (!fresh_digest) {
        std::pair<std::vector<uint8_t>, uint64_t>& D = full_[static_cast<size_t>(door_at_)];
        before += D.second;
        D.first.resize(door_body_);
        D.first.insert(D.first.end(), out.begin() + 3 + sizeof(double), out.end());
        std::memcpy(&D.first[3], &newest, sizeof newest);
        door_body_ += body_end - (3 + sizeof(double));
        door_body_msgs_ += kept;
        D.second = after = door_body_msgs_ + tail_msgs + (m - seen);
        full_.erase(full_.begin() + static_cast<std::ptrdiff_t>(h));
        if (spare_.size() < kSpares) { work.clear(); spare_.push_back(std::move(work)); }
    } else {
        work.assign(out.begin(), out.end());
        full_[h].first = std::move(work);
        door_body_ = body_end;
        door_body_msgs_ = kept;
        full_[h].second = after = kept + tail_msgs + (m - seen);
        door_at_ = static_cast<int>(h);
    }
    if (rest) door_at_ = -1;
    door_ = d;
    const int64_t delta = static_cast<int64_t>(before) - static_cast<int64_t>(after);   // messages gone (the sound thread counts the kept-state messages when it skips them)
    // as fm_discard_queued: the list's count goes down with what left it, so "Behind now" (handed_ - done_) stays exact. No joined live
    // key is listed now (checked above), so join_mark_ (a count of handed_ that done_ has passed) moves down with it.
    handed_.store(handed_.load(std::memory_order_relaxed) - delta, std::memory_order_release);
    if (join_mark_ > handed_.load(std::memory_order_relaxed)) join_mark_ = handed_.load(std::memory_order_relaxed);
    door_debt_ += delta;
    if (door_debt_ > 0) {
        const uint64_t gone = static_cast<uint64_t>(door_debt_);
        door_debt_ = 0;
        add_dropped(gone);
        late_skipped_.fetch_add(gone, std::memory_order_relaxed);
        door_dropped_.fetch_add(gone, std::memory_order_relaxed);
    }
    return true;
}

// Caller holds lock_ (sound thread). When everything taken has been given, takes what came in since (the two lists swap buffers, so the
// sound thread does not allocate once they have grown). (R3): a buffer left large by a flood is marked to be made small
// again by the next writer (off the sound thread) once the backlog has cleared.
void FmCore::take_locked()
{
    if (taken_pos_ < taken_.size()) return;
    taken_.clear();
    taken_pos_ = 0;
    if (!full_.empty()) {   // the full lists first, in order (the emptied buffer becomes a spare: no allocation here)
        if (door_hole_) return;   // a sender is working on the front of the list; taken at the next block start
        if (door_at_ >= 0) --door_at_;   // the digest moves up, or (at the front) goes with this take
        if (spare_.size() < kSpares + 1 && taken_.capacity() != 0) spare_.push_back(std::move(taken_));
        taken_ = std::move(full_.front().first);
        taken_msgs_ = full_.front().second;
        full_.pop_front();
    } else {
        taken_.swap(pending_);
        taken_msgs_ = pending_msgs_;
        pending_msgs_ = 0;
        last_stamp_ = -1;   // the next message writes its arrival time again (the stamp before it went with this list)
        last_mark_due_ = -1;   // the due mark before it went with this list too
    }
    taken_total_ += taken_msgs_;   // (F2): sound thread only; nothing shared is written per list move
}

size_t FmCore::listed_bytes_locked() const
{
    size_t b = pending_.size();
    for (size_t k = 0; k < full_.size(); ++k) b += full_[k].first.size();
    return b;
}

// Sound thread: the window's settings taken at this block start, given to the engine in the order they were made.
void FmCore::apply_sets(bool replay_on_mode)
{
    const size_t n = sets_taken_.size();
    bool mode = false;   // the General MIDI mode was switched (put_setting lists it only when it changes)
    bool picked = false; // a part's bank was given
    bool file = false;   // the file, or the choice of it, was listed
    int bank[16];
    for (int p = 0; p < 16; ++p) bank[p] = -1;
    for (size_t i = 0; i + 3 <= n;) {
        const uint8_t kind = sets_taken_[i + 2];
        const size_t size = mark_size(kind);
        if (i + size > n) break;
        const uint8_t* s = &sets_taken_[i + 2];
        if (kind == kVoicesMark) apply_voice_limit(s[1] | (s[2] << 8));
        else if (kind == kSetMark) {
            const uint16_t id = static_cast<uint16_t>(s[1] | (s[2] << 8));
            const int part = s[3] == 0xFF ? -1 : static_cast<int>(s[3]);
            uint32_t v = 0;
            for (int k = 0; k < 4; k++) v |= static_cast<uint32_t>(s[4 + k]) << (8 * k);
            if (id == 0x0211 && part >= 0 && part < 16) { bank[part] = static_cast<int>(v); picked = true; }   // given below
            else (void)fmsynth_set(id, part, static_cast<int32_t>(v));
            if (id == 0x0C00 && part < 0) { mode = true; gm_on_ = v != 0; midibn_fm_parts_own(gm_on_ ? 0 : 1); }
        } else if (kind == kOrigMark) {
            if (s[1] < 2) (s[1] == 0 ? orig_gm_ : orig_parts_) = s[2];
            {
                std::lock_guard<std::mutex> g(lock_);
                if (file_new_) { file_now_.swap(file_next_); file_new_ = false; }
            }
            fm_altbank_file(file_now_ ? &file_now_->tables : nullptr);   //
            const std::vector<uint8_t>* dx7 = file_now_ && orig_parts_ == 5 && !file_now_->dx7.empty() ? &file_now_->dx7 : nullptr;   //
            fm_dx7_file(dx7 ? &(*dx7)[0] : nullptr, dx7 ? static_cast<unsigned>(dx7->size() / 128) : 0u);
            file = file || dx7 != nullptr || dx7_on_;
            dx7_on_ = dx7 != nullptr;
            (void)fm_altbank_select(orig_gm_, orig_parts_);
        } else break;   // not a mark this list writes
        i += size;
    }
    sets_taken_.clear();   // keeps its (small) capacity
    // switching the mode resets every channel in the engine (gm_set_mode: GM defaults, program 0 = piano). The song plays
    // on with its own programs, bank selects, controllers and pitch bend, given now, ahead of every waiting message (as a rate change).
    // the mode is in force first (midibn_fm_settle): the engine delivers it some blocks later when many settings are listed
    // with it (Defaults), and it then reset the channels given here once more: instruments, volumes and new notes were lost.
    // leaving the mode, the engine writes the bank and program every part had before the mode into the parts' rows
    // (gm_restore_fm_setup), over a bank picked together with the mode: so the banks are given once the mode has left. The song's
    // programs come back inside the picked bank (replay_shadow), all of it in force before the next message.
    auto give_banks = [&] { for (int p = 0; p < 16; ++p) if (bank[p] >= 0) (void)fmsynth_set(0x0211, p, bank[p]); };
    const bool left = mode && !gm_on_;
    if (!left) give_banks();
    if (mode) midibn_fm_settle();
    if (left) give_banks();
    if (picked && replay_on_mode) midibn_fm_settle();   // all 16 parts now (the engine takes 12 settings per block)
    if (picked && replay_on_mode) shadow_.see_pick();
    if (mode && replay_on_mode) replay_shadow();
    // the file's voices (or the factory's again) in every channel, also where the song sends no program after this
    if (!gm_on_ && file) fm_dx7_reload();
}

// the sound thread is not running (open, test_open, a rate change): the saved settings are listed, given and in force
// before the first block. Before, the engine took them 12 per block with the mode last, and what a song sent in the first blocks
// (notes, instruments, volumes) was silenced and reset by it.
void FmCore::start_settings()
{
    apply_all();   // every row, listed after any setting still waiting in sets_ (order kept)
    {
        std::lock_guard<std::mutex> g(lock_);
        sets_taken_.insert(sets_taken_.end(), sets_.begin(), sets_.end());
        sets_.clear();
    }
    apply_sets(false);
    midibn_fm_settle();
}

void FmCore::replay_shadow()
{
    // with General MIDI mode off, a program the song set before the bank was picked is a voice of the picked bank: as a
    // message the engine would take it from the factory bank (bank select 0). A program sent after the pick is given as the song sent it.
    bool rows = false;
    auto program = [this, &rows](int part, int prog) { if (gm_on_) return false; (void)fmsynth_set(0x0212, part, prog); rows = true; return true; };
    shadow_.replay_picked([this](const uint8_t* m, size_t len) {
        if (test_replay_) test_replay_->push_back(static_cast<uint32_t>(m[0]) << 16 | static_cast<uint32_t>(len > 1 ? m[1] : 0) << 8 | (len > 2 ? m[2] : 0u));
        if (m[0] == 0xF0) (void)fmsynth_sysex(m, static_cast<uint32_t>(len), 0);
        else (void)fmsynth_event(m[0], len > 1 ? m[1] : 0, len > 2 ? m[2] : 0, 0);
    }, program);
    if (rows) midibn_fm_settle();
}

// (test switch --fm-lag-trace only; see fm_core.h). given: the keys sounding (note-on with velocity, note-off or note-on 0,
// all notes / sound off, reset); skipped: counted by kind, and a note-off whose key is still sounding is counted as left sounding.
void FmCore::tally_given(const uint8_t* m, size_t len)
{
    const uint8_t st = m[0] & 0xF0, ch = m[0] & 0x0F;
    if (m[0] == 0xFF) { for (auto& c : tally_keys_) for (auto& k : c) k.store(0, std::memory_order_relaxed); return; }
    if (len < 3) return;
    if (st == 0x90 && m[2] != 0) tally_keys_[ch][m[1] & 0x7F].store(1, std::memory_order_relaxed);
    else if (st == 0x80 || st == 0x90) tally_keys_[ch][m[1] & 0x7F].store(0, std::memory_order_relaxed);
    else if (st == 0xB0 && (m[1] == 120 || m[1] == 123)) for (auto& k : tally_keys_[ch]) k.store(0, std::memory_order_relaxed);
}

void FmCore::tally_skipped(const uint8_t* m, size_t len)
{
    const uint8_t st = m[0] & 0xF0, ch = m[0] & 0x0F;
    if (len >= 3 && st == 0x90 && m[2] != 0) { tally_on_n_.fetch_add(1, std::memory_order_relaxed); return; }
    if (len >= 3 && (st == 0x80 || st == 0x90)) {
        tally_off_n_.fetch_add(1, std::memory_order_relaxed);
        if (tally_keys_[ch][m[1] & 0x7F].load(std::memory_order_relaxed)) tally_off_held_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    tally_other_n_.fetch_add(1, std::memory_order_relaxed);
}

FmCore::LagTally FmCore::lag_tally() const
{
    LagTally t;
    t.on = tally_on_n_.load(); t.off = tally_off_n_.load(); t.other = tally_other_n_.load(); t.off_held = tally_off_held_.load();
    for (const auto& c : tally_keys_) for (const auto& k : c) if (k.load(std::memory_order_relaxed)) ++t.held_now;
    return t;
}

// The check made every 64 entries of a callback (never before the first 64, so leftovers always move on).
bool FmCore::time_up(double deadline) const
{
    if (test_queued_ >= 0) return test_past_after_ != 0 && cb_count_ >= test_past_after_;   // self-test: the clock reads "past the limit" after K entries (0 = never), whatever the PC's load
    return now_frames() > deadline;
}

// (R1): the time (frames) a callback may spend giving messages: half of what is left of the sound still queued once this
// callback's own sound has been made, at least `min`. Before, half the buffer regardless of how long making the sound takes, so a PC
// whose sound-making alone took over half of real time still ran short (repeated gaps while behind).
double FmCore::budget_frames(double queued, double render_cost, double min)
{
    const double b = (queued - render_cost) / 2;
    return b > min ? b : min;
}

// Sound thread: one message to the engine (from the list, or a channel state sent again after a skip).
void FmCore::give(const uint8_t* m, size_t len)
{
    int r;
    if (m[0] == 0xF0) r = fmsynth_sysex(m, static_cast<uint32_t>(len), 0);
    else r = fmsynth_event(m[0], len > 1 ? m[1] : 0, len > 2 ? m[2] : 0, 0);
    shadow_.see(m, len);   // the channels' state, for a rate change
    late_.note_played(m, len);
    if (tally_on_) tally_given(m, len);   // (test switch only)
    ++test_given_;
    if (test_times_) test_times_->push_back(vclock_);   // (self-test only)
    if (test_log_) test_log_->push_back(static_cast<uint32_t>(m[0]) << 16 | static_cast<uint32_t>(len > 1 ? m[1] : 0) << 8 | (len > 2 ? m[2] : 0u));
    if (r != 0) add_dropped(1);   // malformed (the engine never refuses for lack of room)
}

// (Drop choices only; sound thread). From the entry at i, every message that arrived before late_cut_ is skipped instead of
// given late, by the synth apps' late-note rule (dsynth::LateSkipper: the notes choices play releases and System Exclusive in place and
// keep the last controller, program, pressure and bend a skipped message set, sent before the next message given; the events choices keep
// nothing and only count: project decision of 12-10). The skip ends
// at the first message in time, at an "all notes off" or setting mark (handled by the walk), or at the end of this list. Skipped
// messages count as dropped (and late_skipped_). True = this callback's time ran out (checked every 1,024 entries): the rest waits.
bool FmCore::skip_late_here(size_t& i, size_t n, double deadline)
{
    const int wf = wf_now();
    const bool notes = wf == static_cast<int>(output::WhenFull::KeepNoteOffs) || wf == static_cast<int>(output::WhenFull::DropOldestNotes);
    bool timeUp = false;
    uint32_t skip_n = 0;
    for (;;) {
        const dsynth::LateSkipper::Result r = late_.run(notes,
            [&](const uint8_t*& b, size_t& len) -> bool {
                for (;;) {
                    // the real clock only (a skip costs far less than giving; the self-test's entry clock counts what is given)
                    if (deadline > 0 && test_queued_ < 0 && (++skip_n & 1023u) == 0 && now_frames() > deadline) { timeUp = true; return false; }
                    if (i + 2 > n) return false;
                    const size_t l = static_cast<size_t>(taken_[i]) | (static_cast<size_t>(taken_[i + 1]) << 8);
                    if (l == 0) {
                        if (i + 3 > n) return false;
                        const uint8_t kind = taken_[i + 2];
                        if ((kind != kStampMark && kind != kDueMark) || i + 3 + sizeof(double) > n) return false;   // the walk handles it
                        double t;
                        std::memcpy(&t, &taken_[i + 3], sizeof t);
                        const double raw = t;
                        if (kind == kDueMark) t -= cb_lead_;   // on the wall clock, as in apply_pending
                        if (t >= late_cut_) return false;   // in time from here on (the walk reads the mark)
                        cur_stamp_ = t;
                        cur_due_ = kind == kDueMark ? raw : -1;   //
                        stamp_changed();   // P21-386PERF
                        i += 3 + sizeof(double);
                        continue;
                    }
                    if (i + 2 + l > n) return false;
                    b = &taken_[i + 2];
                    len = l;
                    i += 2 + l;
                    if (taken_msgs_) --taken_msgs_;
                    if (tally_on_ && !(notes && dsynth::late_is_release(b, len))) tally_skipped(b, len);   // (test switch only)
                    return true;
                }
            },
            [&](const uint8_t* b, size_t len) { give(b, len); });
        if (r.skipped) {
            add_dropped(r.skipped);
            late_skipped_.fetch_add(r.skipped, std::memory_order_relaxed);
        }
        if (!r.stopped || timeUp) break;   // stopped = the skipper's per-run limit of messages played in place: go on
    }
    return timeUp;
}

// sound thread only: the list handed over, given to the engine in order (offset 0: at this block). With a fixed delay a message not yet
// due stops the walk; it and everything after it wait for a later block, in order. so does everything left when the sound
// callback's time for messages is used up (deadline, frames of now_frames(); 0 = no limit). Before, one block took every message
// listed, however many: in a flood one block of Red Zone Giant Mode took 28 s, with no sound at all meanwhile.
void FmCore::apply_pending(const double& now, const double& deadline)
{
    {
        std::lock_guard<std::mutex> g(lock_);
        sets_taken_.swap(sets_);   // the window's settings: at once (sets_ gets the empty buffer back)
        if (!live_.empty()) live_taken_.swap(live_);   // played keys that skip the song's queue (live_ gets the empty buffer back)
        if (discard_gen_ != discard_seen_) {   // fm_discard_queued(): the messages still here go too, at no cost (R5)
            discard_seen_ = discard_gen_;
            stop_discarded_.fetch_add(taken_msgs_, std::memory_order_relaxed);   // counted ("skipped at Stop")
            taken_msgs_ = 0;
            taken_pos_ = taken_.size();
        }
        take_locked();
    }
    if (!sets_taken_.empty()) apply_sets();
    if (!live_taken_.empty()) {   // given first, in order, all of them (a keyboard's keys; the live engine limits them)
        size_t i = 0;
        const size_t n = live_taken_.size();
        while (i + 2 <= n) {
            const size_t len = static_cast<size_t>(live_taken_[i]) | (static_cast<size_t>(live_taken_[i + 1]) << 8);
            i += 2;
            if (len == 0 || i + len > n) break;
            give(&live_taken_[i], len);
            i += len;
        }
        live_taken_.clear();
    }
    uint32_t block_count = 0;
    bool retook = false;   // (F1)
    for (;;) {
        size_t i = taken_pos_;
        const size_t n = taken_.size();
        bool stopped = false;
        while (i + 2 <= n) {
            if (test_entry_cap_ != 0 && block_count++ >= test_entry_cap_) { cb_left_ = true; stopped = true; break; }   // self-test only
            if (deadline > 0 && cb_count_ != 0 && (cb_count_ & 63u) == 0 && time_up(deadline)) {   // time is up: the rest waits
                cb_left_ = true; stopped = true; break;
            }
            ++cb_count_;
            const size_t at = i;
            const size_t len = static_cast<size_t>(taken_[i]) | (static_cast<size_t>(taken_[i + 1]) << 8);
            i += 2;
            if (len == 0) {   // a mark (N2: a trailing zero length with nothing after it ends the walk)
                if (i >= n) { i = n; break; }
                const uint8_t kind = taken_[i];
                if (kind == kDueMark && i + 1 + sizeof(double) <= n) {
                    double due;
                    std::memcpy(&due, &taken_[i + 1], sizeof due);
                    if (due > now) { i = at; stopped = true; break; }   // fixed delay: not yet; this and the rest wait, in order
                    i += 1 + sizeof(double);
                    // a due time is on the sound's clock, ahead of the wall clock by cb_lead_: the late-note check
                    // compares wall-clock times (before, a delayed message was judged as if it had arrived at its due time)
                    cur_stamp_ = due - cb_lead_;
                    cur_due_ = due;   // messages after it that share it are judged on the callback they are given in
                    stamp_changed();   // P21-386PERF
                }
                else if (kind == kStampMark && i + 1 + sizeof(double) <= n) {   // when the messages after it arrived
                    std::memcpy(&cur_stamp_, &taken_[i + 1], sizeof cur_stamp_);
                    cur_due_ = -1;   //
                    stamp_changed();   // P21-386PERF
                    --cb_count_;   // not an entry for the time check or the test cap (the walk counts messages and the older marks)
                    if (test_entry_cap_ != 0) --block_count;
                    i += 1 + sizeof(double);
                }
                else if (kind == kPanicMark) { fmsynth_panic(); shadow_.see_panic(); ++i; }   // (B1): the shadow too
                else { i = n; break; }   // not a mark this list writes
                continue;
            }
            if (i + len > n) { i = n; break; }
            if (stamp_late_) {   // (Drop choices; P21-386PERF: late_cut_ > 0 && cur_stamp_ < late_cut_, kept up to date): too late to be useful: skipped, counted
                i = at;
                const bool timeUp = skip_late_here(i, n, deadline);
                if (timeUp) { stopped = true; break; }
                if (i != at) continue;
                i = at + 2;   // nothing skipped (cannot happen for a late message): given as usual below
            }
            if (taken_msgs_) --taken_msgs_;
            give(&taken_[i], len);
            i += len;
        }
        taken_pos_ = i;
        done_.store(static_cast<int64_t>(taken_total_ - taken_msgs_), std::memory_order_release);   // (F2): once per walk, not per message
        // N3: leftovers all given in time: what came in meanwhile goes into this same block (before, it waited one more block).
        // (F1): at most once more per block, and only when a batch has built up (read without the lock): re-taking the lock
        // for every few messages competed with the player, which needs it for every message, and raised its lag (lagmem-1201.md B).
        // Fewer messages wait for the next block start, about 3 ms. The silence fix (each callback's time limit, R1) is unchanged.
        if (stopped || taken_.empty() || retook) break;
        if (handed_.load(std::memory_order_acquire) - static_cast<int64_t>(taken_total_) < kRetakeMin) break;
        retook = true;
        std::lock_guard<std::mutex> g(lock_);
        if (pending_.empty() && full_.empty()) break;
        take_locked();
    }
}

void FmCore::render(int16_t* out, uint32_t frames)
{
    int64_t load_t0 = 0;   // the engine-load meter (this callback's time against its sound's length; the platform's clock)
    const int64_t load_f = load_ticks_per_s();
    const bool load_timed = load_f > 0 && load_ticks(load_t0);
    const uint32_t load_frames = frames;
    if (test_tid_ != 0 && thread_tag() != test_tid_) foreign_renders_.fetch_add(1, std::memory_order_relaxed);   // self-test only
    // the self-test's clock is the sound made so far, never the PC's (test_perf sets its own wall clock)
    const double wall = test_wall_ >= 0 ? test_wall_ : test_queued_ >= 0 ? vclock_ : now_frames();
    if (wall > vclock_) vclock_ = wall;
    cb_lead_ = vclock_ - wall;   // a due time minus this is on the wall clock (the late-note check below)
    if (cur_due_ >= 0) cur_stamp_ = cur_due_ - cb_lead_;   // as the next message's own (shared) due mark would read now
    const uint32_t gain = gain_q16_.load(std::memory_order_relaxed);
    const double rate = static_cast<double>(rate_.load(std::memory_order_relaxed));   // the clock is in 1/kClockHz s
    // the arrival time the sender writes from now on, and in the Drop choices the late cut-off: a message that has waited
    // longer than the allowance (the synth apps' rule, late_skip.h: 0 = two callbacks, at least 20 ms) is skipped, not given late. The
    // arrival time is this clock as it read at the callback before the message came, so one callback more is allowed for that.
    stamp_clock_.store(wall, std::memory_order_relaxed);
    if (resumed_.load(std::memory_order_relaxed) && resumed_.exchange(false)) {   // see restart_sink
        hold_ = !behind_.load(std::memory_order_relaxed);
        hold_cut_ = late_cut_;
        hold_from_ = wall;
    } else if (hold_ && (cur_stamp_ >= hold_from_ || waiting_now() <= 0 || wall > hold_from_ + kClockHz)) hold_ = false;
    late_cut_ = 0;
    if (wf_now() != static_cast<int>(output::WhenFull::Wait) && rate > 0) {
        const double block = frames * kClockHz / rate;
        const double allow = static_cast<double>(dsynth::late_allowance_ns(late_ms_.load(std::memory_order_relaxed), frames, static_cast<uint32_t>(rate))) * kClockHz / 1e9;
        const double cut = wall - allow - block;
        if (cut > 0) late_cut_ = hold_ ? std::min(cut, hold_cut_) : cut;   //
    }
    // the same cut-off for the sender (a due time is late when due - cb_lead_ < late_cut_, see apply_pending)
    stamp_changed();   // P21-386PERF: cur_stamp_ (above) and late_cut_ are set for this callback
    // the cut-off does not only move forward (a larger allowance or callback moves it back), so the door goes by the lower of
    // this callback's and the one before's: it never drops what the sound thread would still play (0 in either = none)
    {
        const double now_due = late_cut_ > 0 ? late_cut_ + cb_lead_ : 0.0;
        const double use_wall = (late_cut_ > 0 && door_prev_wall_ > 0) ? std::min(late_cut_, door_prev_wall_) : 0.0;
        const double use_due = (now_due > 0 && door_prev_due_ > 0) ? std::min(now_due, door_prev_due_) : 0.0;
        door_cut_wall_.store(use_wall, std::memory_order_relaxed);
        door_cut_due_.store(use_due, std::memory_order_relaxed);
        door_prev_wall_ = late_cut_;
        door_prev_due_ = now_due;
    }
    // (R1): the time this callback may spend giving messages to the engine: half of the sound still queued in
    // the device once this callback's own sound is made (its cost estimated from the callbacks before), at least 2 ms. A PC that
    // keeps up never reaches it (same sound as before); when it is reached the rest waits, in order, for the next callback: late
    // notes instead of silence, nothing dropped. At least 64 entries go each callback, so the leftovers always move on.
    const double queued = (test_queued_ >= 0 ? static_cast<double>(test_queued_) : static_cast<double>(sink_queued_frames())) * kClockHz / rate;
    const double deadline = wall + budget_frames(queued, cost_per_frame_ * frames, 2.0 * kClockHz / 1000.0);
    cb_count_ = 0;
    cb_left_ = false;
    double made = 0;   // frames of time spent making sound (not giving messages)
    // P21-386PERF: whole clock ticks per block when the platform offers them (the self-test's own clocks keep now_frames()), converted
    // once below; and a block's step of the sound clock worked out once per callback for the usual block length. Both were floating-point
    // work in every 32-frame block, which a PC without a maths chip (the 386) emulates in Windows.
    const int64_t tick_f = test_wall_ < 0 && test_queued_ < 0 ? clock_ticks_per_s() : 0;
    int64_t made_ticks = 0;
    uint32_t step_n = 0;
    double step = 0;
    auto_voices_begin();   // on / off, a restart
    const bool meter = meter_on_.load(std::memory_order_relaxed);   //
    fmsynth_meter(meter);
    while (frames) {
        uint32_t n = fmsynth_block_frames(nullptr);   // the rest of a block cut by the previous call, else a whole block
        if (!cut_) {
            apply_pending(vclock_, deadline);          // at a block's start: the window's settings, then everything due so far
            // the engine's limit goes back to 32 at any settings reset: put the player's limit back before this block is made
            // with the automatic voice limit's cap in force while it is lower; off: exactly fm_voice_keep(keep_voices_))
            if (fm_voice_keep_cap(keep_voices_, voices_cap_now())) voices_restored_.fetch_add(1, std::memory_order_relaxed);
            if (voices_cap_now() < keep_voices_) midibn_fm_pool_shed(static_cast<uint32_t>(voices_cap_now()), 16);   // the voices over a lowered limit end, a few per block
        }
        if (n > frames) { n = frames; cut_ = true; } else cut_ = false;
        if (test_silent_.load(std::memory_order_relaxed) && (test_wall_ >= 0 || test_queued_ >= 0)) {
            std::memset(out, 0, static_cast<size_t>(n) * 2u * sizeof(int16_t));   // P21-386FRZ2: scaled self-test: the sound is not made (see set_test_silent)
        } else if (tick_f > 0) {
            const int64_t t0 = clock_ticks();
            fmsynth_render_s16_gain(out, n, gain);
            made_ticks += clock_ticks() - t0;
        } else {
            const double t0 = now_frames();
            fmsynth_render_s16_gain(out, n, gain);
            made += now_frames() - t0;
        }
        if (meter) meter_block(gain);
        engine_counted_.store(true, std::memory_order_release);   
        // "Most" (the engine's own never falls). A reset between the two steps is harmless: these voices do sound now.
        const uint32_t voices_now = midibn_fm_pool_active();
        if (voices_now > voices_most_.load(std::memory_order_relaxed)) voices_most_.store(voices_now, std::memory_order_relaxed);
        out += 2u * n;
        frames -= n;
        if (n != step_n) { step_n = n; step = static_cast<double>(n) * kClockHz / rate; }
        vclock_ += step;   // exactly n at 44,100 Hz
        frames_.fetch_add(n, std::memory_order_relaxed);
    }
    if (tick_f > 0) made = static_cast<double>(made_ticks) * kClockHz / static_cast<double>(tick_f);
    lead_.store(vclock_ - wall, std::memory_order_relaxed);   // the sender's automatic delay (deliver)
    if (cb_left_) carried_.fetch_add(1, std::memory_order_relaxed);   // N1: once per callback, not per engine block
    behind_.store(cb_left_, std::memory_order_relaxed);
    if (sender_waits_.load(std::memory_order_relaxed)) wait_cv_.notify_all();   // (Wait): the sender may go on
    if (load_frames > 0) {   // the cost per frame of sound: a rise is taken at once, a fall slowly
        const double c = made / load_frames;
        cost_per_frame_ = c > cost_per_frame_ ? c : cost_per_frame_ * 0.9 + c * 0.1;
    }
    int64_t load_t1 = 0;
    if (load_timed && load_frames > 0 && load_ticks(load_t1)) {
        const double spent_s = static_cast<double>(load_t1 - load_t0) / static_cast<double>(load_f);
        const double length_s = static_cast<double>(load_frames) / rate;
        const uint32_t permille = static_cast<uint32_t>(std::min(9999.0, spent_s / length_s * 1000.0));
        uint32_t seen = busy_permille_max_.load(std::memory_order_relaxed);
        while (permille > seen && !busy_permille_max_.compare_exchange_weak(seen, permille, std::memory_order_relaxed)) {}
        seen = busy_permille_brief_.load(std::memory_order_relaxed);   // brief_reading's own peak
        while (permille > seen && !busy_permille_brief_.compare_exchange_weak(seen, permille, std::memory_order_relaxed)) {}
        load_count_.fetch_add(1, std::memory_order_release);   // after the peaks, so a reader that sees the count sees them
        // the automatic voice limit's step, on this callback's whole time against its sound (design: "Load: the permille")
        // not on the self-test's virtual clock (offline_render, test_queued_ >= 0) unless a test sets the load itself:
        // the PC's own speed would change what an offline render plays
        if (auto_was_on_ && (test_queued_ < 0 || test_load_permille_ >= 0)) auto_voices_step(static_cast<int64_t>(spent_s * 1e9), static_cast<int64_t>(length_s * 1e9));
    } else if (auto_was_on_ && test_load_permille_ >= 0 && load_frames > 0) {
        auto_voices_step(0, static_cast<int64_t>(static_cast<double>(load_frames) / rate * 1e9));   // self-test without a clock
    }
}

// sound thread, a callback's start. Off -> on, on -> off, Stop or an engine (re)start: the rule starts again from the
// user's limit (in force at once). Off: no step is taken and voices_cap_now() is the user's limit, exactly as before.
void FmCore::auto_voices_begin()
{
    const bool on = auto_on_.load(std::memory_order_relaxed);
    if (on != auto_was_on_ || (on && auto_restart_.exchange(false, std::memory_order_acq_rel))) {
        auto_cap_.reset(keep_voices_);
        auto_cap_pub_.store(keep_voices_, std::memory_order_relaxed);
    }
    auto_was_on_ = on;
    // below our limit the engine starts new notes with 2 operators when a block is nearly full, so far fewer voices have to end.
    // Off, and on a self-test's clock (an offline render), the engine gets neither: the sound is exactly as without the box.
    const bool simpler = on && load_ticks_per_s() > 0 && (test_queued_ < 0 || test_load_permille_ >= 0);
    fmsynth_set_load_clock(simpler ? &FmCore::engine_clock : nullptr, simpler ? this : nullptr);
    fmsynth_simpler_notes(simpler ? kSimplerPercent : 0);
    if (on && auto_cap_.user_limit() != keep_voices_) { auto_cap_.reset(keep_voices_); auto_cap_pub_.store(keep_voices_, std::memory_order_relaxed); }   // the user's limit changed
    auto_allowed_pub_.store(voices_cap_now(), std::memory_order_relaxed);
}

// The platform's clock for the engine's load measurements: 24,000,000 ticks a second, wrapping (fmsynth_set_load_clock).
uint32_t FmCore::engine_clock(void* self)
{
    const FmCore* const s = static_cast<const FmCore*>(self);
    const int64_t f = s->load_ticks_per_s();
    int64_t t = 0;
    if (f <= 0 || !s->load_ticks(t)) return 0;
    return static_cast<uint32_t>(static_cast<uint64_t>(t / f) * 24000000u + static_cast<uint64_t>(t % f) * 24000000u / static_cast<uint64_t>(f));
}

// sound thread, a callback's end: one step of the shared rule (midibn/auto_voice_cap.h). The user's limit is the one in
// force (keep_voices_: a limit refused for lack of memory is not counted). The new cap applies from the next engine block.
void FmCore::auto_voices_step(int64_t busy_ns, int64_t block_ns)
{
    if (test_load_permille_ >= 0) busy_ns = block_ns * test_load_permille_ / 1000;
    const int voices = static_cast<int>(midibn_fm_pool_active());
    const int before = auto_cap_.cap();
    const int after = auto_cap_.step(busy_ns, block_ns, voices, keep_voices_);
    auto_steps_.fetch_add(1, std::memory_order_relaxed);
    if (after < before) {
        auto_lowered_.fetch_add(1, std::memory_order_relaxed);
        const int above = std::min(voices, before) - after;
        if (above > 0) auto_faded_.fetch_add(static_cast<uint64_t>(above), std::memory_order_relaxed);
    }
    auto_cap_pub_.store(after, std::memory_order_relaxed);
    auto_allowed_pub_.store(voices_cap_now(), std::memory_order_relaxed);
}

FmCore::AutoVoiceReading FmCore::auto_voice_reading() const
{
    AutoVoiceReading r;
    r.enabled = auto_on_.load(std::memory_order_relaxed);
    const int in_force = voices_in_force_.load(std::memory_order_relaxed);
    const int cap = auto_cap_pub_.load(std::memory_order_relaxed), allowed = auto_allowed_pub_.load(std::memory_order_relaxed);
    r.cap = static_cast<unsigned>(r.enabled && cap > 0 ? cap : in_force);
    r.allowed = static_cast<unsigned>(r.enabled && allowed > 0 ? allowed : in_force);
    r.lowered = auto_lowered_.load(std::memory_order_relaxed);
    r.faded = auto_faded_.load(std::memory_order_relaxed);
    r.steps = auto_steps_.load(std::memory_order_relaxed);
    return r;
}

// ------------------------------------------------------------------------------------------------ settings
int FmCore::setting(uint16_t id) const
{
    if (id == 0x0400) return voices_.load();
    std::lock_guard<std::mutex> g(vals_lock_);
    std::map<uint16_t, int>::const_iterator it = vals_.find(id);
    return it == vals_.end() ? 0 : it->second;
}

// Lists one row's engine calls (or sets the player's own value). Any thread; the engine gets them at the next block's start.
void FmCore::apply_one(uint16_t id, int v)
{
    switch (id) {
    case kFmVolume:
        volume_percent_ = v;
        gain_q16_ = static_cast<uint32_t>((static_cast<uint64_t>(v) * 65536u) / 100u);   // whole numbers: 100 % = 65,536 (unchanged)
        break;
    case kFmDelayMs: delay_ms_ = v; break;
    case kFmExactTiming: exact_timing_ = v != 0 ? 1 : 0; break;   // from the next message given
    case kFmBufferMs: ahead_ms_ = v; break;   // used at the next sound start (put_setting restarts it)
    case kFmRateHz:   // while open, a live change (the engine restarts at the new rate); else used at the next open
        if (open_.load()) change_rate(static_cast<unsigned>(v));
        else rate_ = static_cast<unsigned>(v);
        break;
    case 0x0400: set_voice_limit(v); break;   // the earlier change's hand-over; fm_voice_keep keeps it after every engine reset
    case 0x0401:   // the player's own rule (auto_voices_begin); the engine's governor is always given 0 (off)
        auto_on_.store(v != 0, std::memory_order_relaxed);
        push_set(id, -1, 0);
        break;
    case 0x0809: push_set(id, -1, op_limit_engine_value(v)); break;   // the stored value's old meaning, FM1's row order
    case kFmPartBank:
        // while open with General MIDI mode on, stored only (put_setting lists it when the mode goes off): the engine
        // would take the parts out of General MIDI at once (Defaults or a loaded file changed the sound of a playing song)
        push_altbank(1, v == kFmPartFromFile ? 5 : 0);   // always the factory voices' bank (0); an old choice never gets here. 5 = the file's voices in it
        v = 0;
        for (int p = 0; p < 16; p++) push_set(0x0211, p, v);   // SET_PART_BANK of every part
        break;
    case 0x0C04:   // General MIDI sounds: our 4 = the unmodified DMXOPL, 5 = the DMXOPL-pitches bank (both the engine's 1, DMXOPL, with their records)
        // 6 = Apogee, 7 = Freedoom
        push_altbank(0, v == 4 ? 1 : (v == 5 ? 2 : (v == 6 ? 3 : (v == 7 ? 4 : (v == 8 ? 5 : 0)))));   // 8 = from a file (set_bank_file)
        push_set(id, -1, (v >= 4 && v <= 8) ? 1 : v);
        break;
    default: push_set(id, -1, v); break;
    }
}

// what a choice below the list's divider that is gone becomes: the same set above it (row 0x0C04's value), so with General MIDI
// on and with drums; -1 = no such set (0, and 5, the old "Example extended DX7 voices", are the factory voices).
int fm_old_part_bank(int v)
{
    static const int gm[10] = { -1, 0, 1, 2, 3, -1, 4, 5, 6, 7 };   // 1 as DX7 voices, 2 DMXOPL, 3 native, 4 The Fat Man, 6 and 7 other DMXOPLs, 8 Apogee, 9 Freedoom
    if (v < 0 || v > 9 || gm[v] < 0) return -1;
    const FmRow* r = find_row(0x0C04);
    return r ? valid_value(*r, gm[v]) : gm[v];   // a set this build lacks: the default set
}

// The settings as they were read become the present list's. With General MIDI on, the set that plays is kept; only the old choice is let go.
std::map<uint16_t, int> FmCore::carry_old_sounds()
{
    std::lock_guard<std::mutex> g(vals_lock_);
    int& part = vals_[kFmPartBank];
    if (part == kFmPartFromFile) return vals_;   //
    const int set = part == 0 ? -1 : fm_old_part_bank(part);
    part = 0;
    if (set >= 0 && vals_[0x0C00] == 0) { vals_[0x0C04] = set; vals_[0x0C00] = 1; }
    return vals_;
}

void FmCore::apply_all()
{
    (void)carry_old_sounds();
    // Order matters: the General MIDI sounds and options first, then the mode (the engine's own saved-settings order).
    static const uint16_t first[] = { 0x0C04, 0x0C05, 0x0C03, 0x0C01, kFmPartBank };
    const uint16_t* const first_end = first + sizeof first / sizeof first[0];
    std::map<uint16_t, int> v;
    { std::lock_guard<std::mutex> g(vals_lock_); v = vals_; }
    for (const uint16_t* p = first; p != first_end; ++p) apply_one(*p, v[*p]);
    const std::vector<FmRow>& rows = fm_rows();
    for (size_t i = 0; i < rows.size(); i++) {
        const uint16_t id = rows[i].id;
        if (id == 0x0C00 || own_row(id)) continue;   // the mode last; the player's own are already in force
        if (std::find(first, first_end, id) != first_end) continue;
        apply_one(id, v[id]);
    }
    apply_one(0x0C00, v[0x0C00]);
}

void FmCore::put_setting(uint16_t id, int value)
{
    const FmRow* row = find_row(id);
    if (!row) return;
    value = valid_value(*row, std::max(row->lo, std::min(row->hi, value)));
    if (id == 0x0400) value = clamp_voices(value);
    if (id == kFmPartBank && value != 0 && value != kFmPartFromFile) {   // a program that gives its saved values one by one (Android); the mode is given before it
        const int set = fm_old_part_bank(value);
        if (set >= 0 && setting(0x0C00) == 0) { put_setting(0x0C04, set); put_setting(0x0C00, 1); }
        value = 0;
    }
    {
        std::lock_guard<std::mutex> g(vals_lock_);
        // (project decision of 12-06: entering the Sound tab sent a GM Reset): a row given the value it has already changes nothing. The
        // engine takes General MIDI mode "on" while on as a GM reset (every channel to piano), and a page that sets its lists when it
        // opens, or Defaults, must not do that. The voice limit keeps its own path (its refusals are retried with the same value).
        std::map<uint16_t, int>::const_iterator it = vals_.find(id);
        if (id != 0x0400 && it != vals_.end() && it->second == value) return;
        vals_[id] = value;
    }
    if (id == 0x0C04 || id == 0x0C00 || id == kFmPartBank) {   // chosen by its value alone (saved values given one by one)
        const FmBankState st = bank_file();
        const int want = file_choice();
        if (want != 0 && (!st.loaded || st.dx7 != (want == 2)) && !st.path.empty()) restore_bank_file(st.path);
    }
    // the parts' bank is given while General MIDI mode is off, and again each time the mode goes off
    if (own_row(id) || (open_.load() && !(id == kFmPartBank && setting(0x0C00) != 0))) apply_one(id, value);   // engine rows wait for open() (apply_all) while closed
    if (id == 0x0C00 && value == 0 && open_.load()) apply_one(kFmPartBank, setting(kFmPartBank));
    if (id == kFmBufferMs && open_.load() && !test_engine_) {   // never a sound thread for the self-test's engine
        // the sound output restarts with the new buffer; the engine keeps its state
        std::lock_guard<std::recursive_mutex> sg(sink_lock_);
        std::string e, d;
        if (open_.load() && !sink_down_.load()) {
            stop_sink();
            if (!restart_sink(e, d)) sink_down_ = true;   // (R5): tried again by the reopen helper; the messages wait
        }
    }
    settings_changed();
}

void FmCore::reset_settings()
{
    const std::vector<FmRow>& rows = fm_rows();
    for (size_t i = 0; i < rows.size(); i++) put_setting(rows[i].id, rows[i].def);
}

void FmCore::send_gm_reset()
{
    if (!open_.load()) return;
    static const uint8_t gm_on[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    push_entry(gm_on, sizeof gm_on, false, 0);   // at the next block, as a song's own GM System On (fm_voice_keep keeps the limit)
}


// see the header. Whole numbers only on the sound thread (a PC without a maths chip).
void FmCore::meter_block(uint32_t gain)
{
    const uint32_t x = fmsynth_meter_take();   // before the limiter and the cut; 0 for the rest of a block already counted
    if (x == 0) return;
    const uint64_t v = (static_cast<uint64_t>(x) * gain) >> 16;
    const uint32_t lv = static_cast<uint32_t>(std::min<uint64_t>(0xFFFFFFFFu, x > kMeterFull ? std::max<uint64_t>(v, x) : v));
    for (std::atomic<uint32_t>* a : { &meter_level_, &meter_peak_ }) {
        uint32_t seen = a->load(std::memory_order_relaxed);
        while (lv > seen && !a->compare_exchange_weak(seen, lv, std::memory_order_relaxed)) {}
    }
    const int limited = fmsynth_meter_limited();   // -1 = the limiter is off
    if (limited < 0 ? lv > kMeterFull : limited != 0) meter_over_.fetch_add(1, std::memory_order_relaxed);
}
void FmCore::meter_watch(bool on)
{
    if (on && !meter_on_.load()) meter_reset();
    meter_on_.store(on);
}
void FmCore::meter_reset() { meter_level_.store(0); meter_peak_.store(0); meter_over_.store(0); }
FmCore::MeterReading FmCore::meter_reading(uint32_t now_ms)
{
    MeterReading r;
    r.limiter = limiter_acts();
    r.running = open_.load() && meter_on_.load();
    const uint32_t fresh = meter_level_.exchange(0), dt = std::min<uint32_t>(now_ms - meter_ms_, 5000u);
    meter_ms_ = now_ms;
    if (!r.running) { meter_shown_ = 0; return r; }
    meter_shown_ = std::max(fresh, static_cast<uint32_t>(meter_shown_ * std::pow(10.0, -24.0 / 20.0 * dt / 1000.0)));
    r.level = meter_shown_;
    r.peak = meter_peak_.load();
    r.over = meter_over_.load();
    return r;
}
double FmCore::meter_db(uint32_t level) { return level == 0 ? -120.0 : std::max(-120.0, 20.0 * std::log10(level / static_cast<double>(kMeterFull))); }

FmCore::LoadReading FmCore::load_reading()
{
    LoadReading r;
    r.running = open_.load();
    const uint64_t count = load_count_.load(std::memory_order_acquire);
    r.fresh = count != load_seen_;
    load_seen_ = count;
    r.busy_pct = static_cast<int>((busy_permille_max_.exchange(0) + 5) / 10);
    r.voice_limit = static_cast<unsigned>(voices_.load());
    r.voice_in_force = voices_refused_at_.load() != 0 ? static_cast<unsigned>(voices_in_force_.load()) : 0u;   // only after a refusal
    fmsynth_stats_t s;
    if (r.running && fmsynth_stats(&s) == 0) { r.voices = s.voices; r.voices_peak = std::max(s.voices, voices_most_.load(std::memory_order_relaxed)); }
    return r;
}

// see the header.
void FmCore::reset_core_counts()
{
    late_skipped_ = 0;
    stop_discarded_ = 0;
    carried_ = 0;
    voices_restored_ = 0;
    auto_lowered_ = 0;
    auto_faded_ = 0;
    voices_most_ = 0;   // the next engine block sets it to the voices sounding then
    std::lock_guard<std::mutex> g(count_lock_);
    count_base_ = EngineCounts();
    fmsynth_stats_t s;
    if (open_.load() && engine_counted_.load(std::memory_order_acquire) && fmsynth_stats(&s) == 0) {
        count_base_.received = s.received; count_base_.refused = s.refused; count_base_.played = s.played; count_base_.late = s.late;
    }
}

bool FmCore::engine_counts(EngineCounts& c) const
{
    std::lock_guard<std::mutex> g(count_lock_);
    fmsynth_stats_t s;
    if (!open_.load()) return false;
    if (!engine_counted_.load(std::memory_order_acquire)) { c = EngineCounts(); return true; }   // nothing played yet
    if (fmsynth_stats(&s) != 0) return false;
    c.received = s.received - count_base_.received;   // unsigned: right also when the engine's 32-bit total has gone round
    c.refused = s.refused - count_base_.refused;
    c.played = s.played - count_base_.played;
    c.late = s.late - count_base_.late;
    c.voices = s.voices;
    c.most = std::max(s.voices, voices_most_.load(std::memory_order_relaxed));   // a reset just now: the sound thread has not counted yet
    return true;
}

// see the header. The load shown changes every 500 ms (the FM window's rule, refresh_meter), however often it is read.
FmCore::BriefReading FmCore::brief_reading(uint32_t now_ms, uint32_t hold_ms)
{
    BriefReading r;
    r.running = open_.load();
    const uint64_t count = load_count_.load(std::memory_order_acquire);
    const bool fresh = count != brief_seen_;
    brief_seen_ = count;
    brief_gather_ = std::max(brief_gather_, static_cast<int>((busy_permille_brief_.exchange(0) + 5) / 10));
    if (hold_ms == 0 ? (fresh || !brief_started_) : (!brief_started_ || now_ms - brief_tick_ >= hold_ms)) {
        brief_shown_ = brief_gather_;
        brief_gather_ = 0;
        brief_tick_ = now_ms;
        brief_started_ = true;
    }
    if (!r.running) { brief_started_ = false; brief_gather_ = brief_shown_ = 0; return r; }
    r.busy_pct = brief_shown_;
    const AutoVoiceReading al = auto_voice_reading();
    r.limit = (al.enabled && al.allowed > 0) ? al.allowed : static_cast<unsigned>(voices_.load());
    fmsynth_stats_t s;
    if (fmsynth_stats(&s) == 0) r.voices = s.voices;
    r.queued = behind_now();
    r.late = late_skipped();
    return r;
}


// Sound thread not running: the lists start empty (open, test_open).
void FmCore::reset_lists()
{
    {
        std::lock_guard<std::mutex> g(lock_);
        pending_.clear();
        sets_.clear();
        pending_msgs_ = 0;
        full_.clear();
        ++door_epoch_; door_at_ = -1; door_debt_ = 0; door_cut_wall_ = 0; door_cut_due_ = 0;   //
        spare_.reserve(kSpares + 1);   // so the sound thread's hand-back never allocates
        stamp_clock_.store(now_frames());   // messages before the first callback arrive "now"
        last_stamp_ = -1;
        last_due_ = 0;   //
        last_mark_due_ = -1;   //
        live_.clear();   //
    }
    cur_stamp_ = 0;
    cur_due_ = -1;   //
    late_cut_ = 0;
    resumed_ = false; hold_ = false;   //
    late_ = dsynth::LateSkipper();     // the banks of the song before do not belong to a fresh engine
    stamp_late_ = false;   // P21-386PERF
    behind_ = false;
    taken_.clear();
    taken_pos_ = 0;
    taken_msgs_ = 0;
    sets_taken_.clear();
    handed_ = 0;
    done_ = 0;
    taken_total_ = 0;
    join_mark_ = 0;   //
    live_taken_.clear();
    cost_per_frame_ = 0;
    meter_reset();   // the highest level and the count start again with the engine
}

// (R3): after close (the sound thread has ended) the lists give their memory back, however large a flood made them.
void FmCore::free_lists()
{
    std::vector<uint8_t> a, b;
    std::deque<std::pair<std::vector<uint8_t>, uint64_t>> c;
    std::vector<std::vector<uint8_t>> d;
    {
        std::lock_guard<std::mutex> g(lock_);
        a.swap(pending_);
        b.swap(sets_);
        std::vector<uint8_t>().swap(live_);   //
        c.swap(full_);
        d.swap(spare_);
        pending_msgs_ = 0;
        ++door_epoch_; door_at_ = -1; door_debt_ = 0;   //
    }
    std::vector<uint8_t>().swap(taken_);
    taken_pos_ = 0;
    taken_msgs_ = 0;
    handed_ = 0;
    done_ = 0;
    taken_total_ = 0;
    join_mark_ = 0;   //
    live_taken_.clear();
}

// The engine's start (open): fresh engine, the lists empty, the saved settings listed, the sound output started (start_sink). Under
// sink_lock_ (the shell holds it too). 0 = open; 1 = the engine refused to start (error); 2 = the sound output refused (error, detail).
int FmCore::fm_open(std::string& error, std::string& detail)
{
    std::lock_guard<std::recursive_mutex> sg(sink_lock_);
    if (open_.load()) return 0;
    sink_down_ = false;
    { std::lock_guard<std::mutex> g(count_lock_); count_base_ = EngineCounts(); engine_counted_ = false; }   // a new engine counts from 0
    voices_most_ = 0;
    const int r = fmsynth_init(rate_.load());   // a fresh start every time (close() shuts the engine down)
    auto_restart_ = true;   // the automatic voice limit starts again from the user's limit
    if (r != 0) {
        error = "The built-in synth (FM) could not be started (engine code " + std::to_string(r) + ").";
        return 1;
    }
    reset_lists();
    // the sound thread has not started yet, so this call is still "one thread" (PC profile); the engine starts at its own 32
    keep_voices_ = 32;   // the engine's start value (fmsynth_init); kept if the limit's memory is refused
    apply_voice_limit(clamp_voices(voices_.load()), true);
    voices_restored_ = 0;
    cut_ = false;
    vclock_ = 0;
    lead_ = 0; cb_lead_ = 0;   //
    orig_gm_ = orig_parts_ = 0;
    shadow_.clear();
    { std::lock_guard<std::mutex> g(note_lock_); rate_note_.clear(); }
    released_ = false;
    start_settings();   // the saved settings, in force before the first block
    if (!start_sink(error, detail)) {
        fmsynth_set_load_clock(nullptr, nullptr); fmsynth_shutdown();
        return 2;
    }
    reset_output_counters();   // the shell's messages in / dropped
    late_skipped_ = 0;
    stop_discarded_ = 0;
    frames_ = 0;
    open_ = true;
    reopen_ticks_ = 0;
    return 0;
}


// see the header. The same start as open(), without the sound thread.
bool FmCore::test_open()
{
    if (open_.load()) return false;
    { std::lock_guard<std::mutex> g(count_lock_); count_base_ = EngineCounts(); engine_counted_ = false; }   //
    voices_most_ = 0;
    if (fmsynth_init(rate_.load()) != 0) return false;
    shadow_.clear();
    reset_lists();
    keep_voices_ = 32;   // the engine's start value (fmsynth_init); kept if the limit's memory is refused
    apply_voice_limit(clamp_voices(voices_.load()), true);
    cut_ = false;
    vclock_ = 0;
    lead_ = 0; cb_lead_ = 0;   //
    orig_gm_ = orig_parts_ = 0;
    released_ = false;
    start_settings();
    auto_restart_ = true;   //
    test_engine_ = true;
    open_ = true;
    return true;
}
// self-test (engine without a sound card, test_open): with the box off no step is taken and the engine's 0x0401 stays 0;
// on, a forced overload (the load the rule sees set to 150 %) lowers the limit in force, and new notes started then do not raise
// the voices sounding (each steals an old one); calm (10 %) raises it back to the user's limit. "" = passed.
std::string FmCore::test_auto_voices()
{
    const int on0 = setting(0x0401);
    if (on0) put_setting(0x0401, 0);
    if (!test_open()) { put_setting(0x0401, on0); return "automatic voice limit test: the engine did not start"; }
    std::string bad;
    test_queued_ = 0;
    test_tid_ = thread_tag();
    const uint32_t blk = fmsynth_block_frames(nullptr);
    const unsigned rate = rate_.load();
    auto send = [&](uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] = { a, b, c }; push_entry(m, 3, false); };
    auto pump = [&](int blocks) { for (int b = 0; b < blocks; b++) test_pump(blk); };
    const uint64_t steps_start = auto_steps_.load(), lowered_start = auto_lowered_.load();
    do {
        // the engine hands test_open's settings over a few per block, and one of them ends every voice then sounding (seen on Linux:
        // notes started in the first blocks were gone at the 5th), so the chord starts only after 64 blocks (about 0.2 s)
        pump(64);
        const int user = keep_voices_;
        if (user < 16) { bad = "automatic voice limit test: the voice limit is below 16 (" + std::to_string(user) + ")"; break; }
        // a held organ chord on four channels: more voices than the lowered limit will allow
        for (uint8_t ch = 0; ch < 4; ch++) { send(static_cast<uint8_t>(0xC0 | ch), 19, 0); for (uint8_t k = 0; k < 6; k++) send(static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(40 + ch * 7 + k * 3), 100); }
        test_load_permille_ = 1500;
        pump(20);
        const uint64_t steps0 = auto_steps_.load();
        if (steps0 != steps_start) { bad = "automatic voice limit test: off, yet the rule took " + std::to_string(steps0 - steps_start) + " steps"; break; }
        if (auto_voice_reading().allowed != static_cast<unsigned>(user)) { bad = "automatic voice limit test: off, yet the limit in force is not the user's"; break; }
        const uint32_t sounding = midibn_fm_pool_active();
        if (sounding < 12) {
            fmsynth_stats_t es; const bool got = fmsynth_stats(&es) == 0;
            bad = "automatic voice limit test: only " + std::to_string(sounding) + " voices sounding (engine: " + (got ? "voices " + std::to_string(es.voices) + ", most " + std::to_string(es.voices_peak) + ", received " + std::to_string(es.received) + ", played " + std::to_string(es.played) : std::string("no statistics")) + "; limit " + std::to_string(user) + ")";
            break;
        }
        put_setting(0x0401, 1);
        pump(static_cast<int>(rate * 15u / 100u / blk) + 1);   // 150 ms at 150 %: 24 ms behind after 48 ms
        const AutoVoiceReading low = auto_voice_reading();
        if (test_get(0x0401, -1) != 0) { bad = "automatic voice limit test: the engine's own governor (0x0401) was switched on"; break; }
        if (!low.enabled || low.lowered <= lowered_start || low.allowed >= sounding || low.allowed < 4) { bad = "automatic voice limit test: a forced overload did not lower the limit (in force " + std::to_string(low.allowed) + ", " + std::to_string(sounding) + " voices, lowered " + std::to_string(low.lowered) + " times)"; break; }
        // new notes at the lowered limit: each takes the place of an old voice (the pool steals the oldest, with its fade), so the
        // count never grows. The voices over the limit end too, a few per block (below);
        // with the user's limit in force these 24 notes would add 24 voices.
        for (uint8_t k = 0; k < 24; k++) send(0x94, static_cast<uint8_t>(60 + k), 100);
        pump(4);
        const uint32_t after = midibn_fm_pool_active();
        if (after > sounding) { bad = "automatic voice limit test: 24 new notes at the lowered limit " + std::to_string(auto_voice_reading().allowed) + " raised the voices sounding from " + std::to_string(sounding) + " to " + std::to_string(after); break; }
        test_load_permille_ = 100;
        pump(30);   // the voices over the lowered limit have ended (each fades 3 ms)
        const uint32_t left = midibn_fm_pool_active(), room = auto_voice_reading().allowed;
        if (left > room) { bad = "automatic voice limit test: " + std::to_string(left) + " voices still sound at the lowered limit " + std::to_string(room); break; }
        for (int s = 0; s < 300 && auto_voice_reading().allowed != static_cast<unsigned>(user); s++) pump(static_cast<int>(rate / 10u / blk) + 1);   // calm sound, up to 30 s
        if (auto_voice_reading().allowed != static_cast<unsigned>(user)) { bad = "automatic voice limit test: calm did not raise the limit back to " + std::to_string(user) + " (" + std::to_string(auto_voice_reading().allowed) + ")"; break; }
        put_setting(0x0401, 0);
        pump(2);
        const uint64_t steps1 = auto_steps_.load();
        test_load_permille_ = 1500;
        pump(20);
        if (auto_steps_.load() != steps1 || auto_voice_reading().allowed != static_cast<unsigned>(user)) { bad = "automatic voice limit test: switched off, the rule still acted"; break; }
        std::printf("  automatic voice limit (FM): %u voices, forced overload: limit in force %u (lowered %llu times), calm: back to %d\n", sounding, low.allowed, static_cast<unsigned long long>(low.lowered), user);
    } while (false);
    test_load_permille_ = -1;
    send(0xB0, 120, 0); send(0xB4, 120, 0);
    test_close();
    test_queued_ = -1;
    test_tid_ = 0;
    put_setting(0x0401, on0);
    return bad;
}

// self-test (engine without a sound card): the row is off by default (and the engine's 0x0809 reads 0 at the start); a value
// put while closed is stored, listed at the start and read back from the engine; a live change reaches the engine; after an engine restart
// (restart_engine: shutdown + init, which clear the engine's own value) the stored value is given again; back to off reaches the engine.
// The user's own value is put back at the end. "" = passed.
std::string FmCore::test_op_limit()
{
    const FmRow* row = find_row(0x0809);
    if (!row) return "operator limit test: the row is missing";
    if (row->def != 0 || row->lo != 0 || row->hi != 5) return "operator limit test: the row is not 0 (off) by default with the range 0 to 5";
    if (key_of(0x0809) != "fm.operator_limit") return "operator limit test: the settings key is " + key_of(0x0809);
    const FmRow* qrow = find_row(0x0808);   // "Drop quiet operators sooner": the same checks, with the values 2, 1, 2 (its range is 0 to 2)
    if (!qrow) return "operator limit test: the quiet-operators row (0x0808) is missing";
    if (qrow->def != 0 || qrow->lo != 0 || qrow->hi != 2) return "operator limit test: the quiet-operators row is not 0 (off) by default with the range 0 to 2";
    if (key_of(0x0808) != "fm.quiet_drop") return "operator limit test: the quiet-operators settings key is " + key_of(0x0808);
    const int user = setting(0x0809), quser = setting(0x0808);
    if (user != 0) put_setting(0x0809, 0);   // closed: stored only
    if (quser != 0) put_setting(0x0808, 0);
    put_setting(0x0809, 3);
    put_setting(0x0808, 2);
    auto restore = [&] { put_setting(0x0809, user); put_setting(0x0808, quser); };
    if (setting(0x0809) != 3 || setting(0x0808) != 2) { restore(); return "operator limit test: a value put while closed was not stored"; }
    if (!test_open()) { restore(); return "operator limit test: the engine did not start"; }
    std::string bad;
    test_queued_ = 0;
    test_tid_ = thread_tag();
    const uint32_t blk = fmsynth_block_frames(nullptr);
    auto pump = [&](int blocks) { for (int b = 0; b < blocks; b++) test_pump(blk); };
    do {
        pump(200);   // the settings listed by test_open reach the engine a few per block
        if (test_get(0x0809, -1) != 4) { bad = "operator limit test: the stored value 3 (2 operators, as always) did not reach the engine as FM1's row value 4 (reads " + std::to_string(test_get(0x0809, -1)) + ")"; break; }
        if (test_get(0x0808, -1) != 2) { bad = "operator limit test: the stored quiet-operators value 2 did not reach the engine (reads " + std::to_string(test_get(0x0808, -1)) + ")"; break; }
        put_setting(0x0808, 1);
        put_setting(0x0809, 1);
        pump(8);
        if (test_get(0x0808, -1) != 1) { bad = "operator limit test: a live change of the quiet-operators value to 1 did not reach the engine (reads " + std::to_string(test_get(0x0808, -1)) + ")"; break; }
        if (test_get(0x0809, -1) != 2) { bad = "operator limit test: a live change to the stored value 1 (4 operators) did not reach the engine as FM1's row value 2 (reads " + std::to_string(test_get(0x0809, -1)) + ")"; break; }
        put_setting(0x0809, 5);   // 5 (five operators): the engine's own row clamped it to 4 before an earlier change
        put_setting(0x0808, 2);
        pump(8);
        if (!restart_engine(rate_.load())) { bad = "operator limit test: the engine did not restart"; break; }
        if (setting(0x0809) != 5 || setting(0x0808) != 2) { bad = "operator limit test: a restart changed the stored value"; break; }
        pump(200);
        if (test_get(0x0808, -1) != 2) { bad = "operator limit test: after an engine restart the quiet-operators value 2 was not given again (reads " + std::to_string(test_get(0x0808, -1)) + ")"; break; }
        if (test_get(0x0809, -1) != 1) { bad = "operator limit test: after an engine restart the stored value 5 (5 operators) was not given again as FM1's row value 1 (reads " + std::to_string(test_get(0x0809, -1)) + ")"; break; }
        put_setting(0x0809, 0);
        put_setting(0x0808, 0);
        pump(8);
        if (test_get(0x0808, -1) != 0) { bad = "operator limit test: back to off did not reach the engine for the quiet-operators value (reads " + std::to_string(test_get(0x0808, -1)) + ")"; break; }
        if (test_get(0x0809, -1) != 0) { bad = "operator limit test: back to off did not reach the engine (reads " + std::to_string(test_get(0x0809, -1)) + ")"; break; }
        {   // a value saved before the import (fm.operator_limit in a settings file) keeps its number of operators:
            // stored 0 = off, 1..4 = 4..1 operators, 5 = 5 operators; the engine's row (FM1) value e = 6 - operators, 0 = off
            static const int k_old_operators[6] = { 0, 4, 3, 2, 1, 5 };
            for (int stored = 1; stored <= 6; stored++) {
                const int s = stored == 6 ? 0 : stored;
                put_setting(0x0809, s);
                pump(8);
                const int e = test_get(0x0809, -1);
                const int ops = e == 0 ? 0 : 6 - e;
                if (ops != k_old_operators[s]) { bad = "operator limit test: the saved value " + std::to_string(s) + " gives " + std::to_string(ops) + " operators in the engine (engine row " + std::to_string(e) + "), it gave " + std::to_string(k_old_operators[s]) + " before the import"; break; }
            }
            if (!bad.empty()) break;
        }
        std::printf("  operator limit (FM): default off, stored, reached the engine (3, 1, 4 after a restart, off); every saved value 0..5 keeps its old number of operators (0 off, 4, 3, 2, 1, 5)\n");
    } while (false);
    test_close();
    test_queued_ = -1;
    test_tid_ = 0;
    restore();
    return bad;
}

void FmCore::test_pump(uint32_t frames)
{
    if (test_tick_ && !test_stopped_.load() && !test_tick_(test_tick_ctx_)) test_stopped_.store(true);   // P21-386FRZ: see set_test_tick
    if (test_stopped_.load()) return;
    std::vector<int16_t> buf(static_cast<size_t>(frames) * 2u + 16u);
    test_frames_ += frames;
    render(buf.data(), frames);
}
int FmCore::test_get(uint16_t id, int part) const { return static_cast<int>(fmsynth_get(id, part)); }
// (self-test only): the carried-over list. Returns "" when all is well. Checks: leftovers wait in order and a
// window setting made during the backlog applies at once; the real time check (the clock hook reads "past the limit" after K entries)
// stops at the next 64-entry check, counted once per callback over several blocks; newer messages and a song's SysEx stay behind the
// leftovers, in order; a discard drops the leftovers (Behind now goes to 0); a fixed-delay due mark holds a message back until its
// time; the time budget; the lists give memory back after a flood.
// P21-386FRZ3 (project decision of 12-13: a test "properly scaled down" for the 386): `lighter` (> 1) makes the memory flood of step 7 a part as long (400,000 / lighter notes, the time limit 5,000 / lighter entries per callback: the same 80 callbacks); each message costs about 0.7 ms on the 386.
std::string FmCore::test_carry(unsigned lighter)
{
    if (lighter < 1) lighter = 1;
    if (!test_open()) return "carry test: the engine did not start";
    struct KeepMode { FmCore& o; int old; bool ov; ~KeepMode() { o.when_full_.store(old); o.wf_override_ = ov; } } keep_mode{ *this, when_full_.load(), wf_override_ };
    wf_override_ = true;   // the check sets the mode itself (the player's choice is not followed meanwhile)
    when_full_.store(static_cast<int>(output::WhenFull::Wait));   // these checks expect nothing skipped (Wait; no sound thread, so it never waits)
    std::string bad;
    const uint32_t blk = fmsynth_block_frames(nullptr);   // one engine block per pump: one block start
    std::vector<uint32_t> log;
    test_log_ = &log;
    test_queued_ = 0;
    test_tid_ = thread_tag();
    foreign_renders_ = 0;
    auto recv = [&]() { return static_cast<long>(test_given_); };   // messages given to the engine so far
    auto note = [&](uint8_t key, uint8_t vel) { const uint8_t m[3] = {0x90, key, vel}; push_entry(m, 3, false); };
    do {
        test_pump(blk);   // the settings listed by test_open go first
        // 1. one entry per block start; the window's settings during the backlog apply at once
        test_entry_cap_ = 1;
        const long r0 = recv();
        note(60, 100); note(62, 100); note(64, 100);
        test_pump(blk);
        if (recv() != r0 + 1) { bad = "carry: the first block did not give exactly the first note (got " + std::to_string(recv() - r0) + ")"; break; }
        const int g0 = test_get(0x0803), s0 = test_get(0x0C03), s1 = s0 == 77 ? 78 : 77;
        push_voice_limit(7); push_set(0x0803, -1, g0 == -6 ? -5 : -6); push_set(0x0C03, -1, s1);   // two settings in a row
        test_pump(blk);
        if (keep_voices_ != 7 || test_get(0x0803) == g0) { bad = "carry: a window setting waited behind the backlog"; break; }
        if (test_get(0x0C03) != s1) { bad = "carry: the second of two window settings in a row was misread"; break; }
        if (recv() != r0 + 2) { bad = "carry: the second note did not follow in order"; break; }
        test_pump(blk);
        if (recv() != r0 + 3 || behind_now() != 0) { bad = "carry: the third note was lost"; break; }
        push_set(0x0803, -1, g0); push_set(0x0C03, -1, s0); push_voice_limit(clamp_voices(voices_.load()));
        test_entry_cap_ = 0;
        test_pump(blk);
        // 2. the real time check: past the limit after 100 entries -> stops at entry 128 (the next 64-entry check), once per callback
        test_past_after_ = 100;
        log.clear();
        const long r1 = recv();
        const uint64_t c1 = carried_.load();
        for (int k = 0; k < 300; k++) note(static_cast<uint8_t>(k & 127), 1);
        test_pump(blk * 4);   // several blocks in one callback
        if (recv() != r1 + 128) { bad = "time check: the first callback gave " + std::to_string(recv() - r1) + " messages, not 128"; break; }
        if (carried_.load() != c1 + 1) { bad = "time check: counted " + std::to_string(carried_.load() - c1) + " times in one callback"; break; }
        if (behind_now() != 172) { bad = "time check: Behind now " + std::to_string(behind_now()) + ", not 172"; break; }
        // 3. newer messages and a song's own SysEx (GM System On) stay behind the leftovers
        static const uint8_t gm_on[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
        push_entry(gm_on, sizeof gm_on, false);
        for (int k = 0; k < 20; k++) note(static_cast<uint8_t>(k), 2);
        for (int k = 0; k < 20 && recv() < r1 + 321; k++) test_pump(blk * 4);
        if (recv() != r1 + 321 || log.size() != 321) { bad = "order: " + std::to_string(recv() - r1) + " of 321 given"; break; }
        bool order_ok = true;
        for (size_t k = 0; k < 321; k++) {
            const uint32_t want = k < 300 ? (0x90u << 16 | static_cast<uint32_t>(k & 127) << 8 | 1u) : k == 300 ? (0xF0u << 16 | 0x7Eu << 8 | 0x7Fu) : (0x90u << 16 | static_cast<uint32_t>(k - 301) << 8 | 2u);
            if (log[k] != want) { order_ok = false; break; }
        }
        if (!order_ok) { bad = "order: newer messages or the SysEx overtook the leftovers"; break; }
        test_past_after_ = 0;
        // 4. discard with leftovers: the notes go, Behind now goes to 0
        test_entry_cap_ = 1;
        const long r2 = recv();
        note(60, 100); note(62, 100); note(64, 100);
        test_pump(blk);
        fm_discard_queued();
        test_entry_cap_ = 0;
        test_pump(blk);
        if (recv() != r2 + 1) { bad = "discard: notes still queued were given to the engine (" + std::to_string(recv() - r2) + ")"; break; }
        if (behind_now() != 0) { bad = "discard: Behind now " + std::to_string(behind_now()) + " after the discard"; break; }
        // 5. fixed delay: due mark before a message, held until its time, then given
        const long r3 = recv();
        const uint8_t on3[3] = {0x90, 64, 100};
        push_entry(on3, 3, false, vclock_ + 3.0 * blk);
        test_pump(blk);
        if (recv() != r3) { bad = "due: a message not yet due was given early"; break; }
        for (int k = 0; k < 8; k++) test_pump(blk);
        if (recv() != r3 + 1) { bad = "due: a message past its time was not given"; break; }
        // 6. the time budget: half of the queued sound left after this callback's own, at least the minimum
        if (budget_frames(1000, 200, 50) != 400 || budget_frames(100, 300, 50) != 50) { bad = "budget: wrong time limit"; break; }
        // 7. memory after a flood: 400,000 notes (2 MB), all given, then both lists small again
        // the time limit in the test's own clock (5,000 entries per callback, about 80 callbacks), so a busy PC gives the same
        // result; Behind now must read 0 exactly when nothing waits (not before), and the flood must stay in one list
        test_log_ = nullptr;
        test_past_after_ = lighter > 1 ? (5000 / lighter) / 64 * 64 - 32 : 5000;   // P21-386FRZ3: the flood is 400,000 / lighter notes, still about 80 callbacks (the time check stops at a multiple of 64 entries)
        const size_t before_flood = pending_.capacity();
        for (int k = 0; k < 400000 / static_cast<int>(lighter); k++) note(static_cast<uint8_t>(k & 127), 0);
        if (listed_bytes_locked() < 2000000u / lighter * 9u / 10u || pending_.capacity() > kChunkBytes) { bad = "flood: the flood was not all listed, or a list grew past its size (" + std::to_string(listed_bytes_locked()) + " bytes listed, list was " + std::to_string(before_flood) + " bytes)"; break; }
        int pumps = 0;
        for (; pumps < 4000 && behind_now() != 0; pumps++) test_pump(blk);
        if (behind_now() != 0) { bad = "flood: the backlog did not clear"; break; }
        if (taken_pos_ != taken_.size() || !pending_.empty() || !full_.empty() || waiting_now() != 0 || taken_msgs_ != 0) { bad = "flood: Behind now read 0 while messages still waited (" + std::to_string(taken_.size() - taken_pos_) + " bytes left, " + std::to_string(waiting_now()) + " counted)"; break; }
        if (pumps < 79 || pumps > 82) { bad = "flood: " + std::to_string(pumps) + " callbacks, not about 80"; break; }
        test_past_after_ = 0;
        for (int k = 0; k < 3; k++) { note(60, 0); test_pump(blk); }
        if (taken_.capacity() > kKeepBytes || pending_.capacity() > kKeepBytes) { bad = "flood: the lists kept their memory (" + std::to_string(taken_.capacity()) + ", " + std::to_string(pending_.capacity()) + " bytes)"; break; }
    } while (false);
    if (bad.empty() && foreign_renders_.load() != 0) bad = "another thread made sound with this output during the test (" + std::to_string(foreign_renders_.load()) + " times)";
    else if (foreign_renders_.load() != 0) bad += "; another thread made sound with this output during the test";
    test_tid_ = 0;
    test_entry_cap_ = 0;
    test_past_after_ = 0;
    test_queued_ = -1;
    test_log_ = nullptr;
    test_close();
    return bad;
}

// the engine has no "change rate" call: a change is fmsynth_shutdown + fmsynth_init(r), a fresh start. With no sound thread
// running (this thread is the engine's only one: the PC profile's rule), the new engine gets the window's settings, the voice limit and
// the channels' state as the song left them (FmChannelShadow) before anything else. The lists of waiting messages are not touched, so
// none is lost or reordered; due times and the clock are in 1/kClockHz s and need no change. False = the engine refused r (none runs).
bool FmCore::restart_engine(unsigned r)
{
    {
        std::lock_guard<std::mutex> g(count_lock_);   // a reset or a reading meets the old engine or the new one, never half
        fmsynth_set_load_clock(nullptr, nullptr); fmsynth_shutdown();
        count_base_ = EngineCounts();
        engine_counted_ = false;
        voices_most_ = 0;
        if (r == test_refuse_rate_[0] || r == test_refuse_rate_[1]) return false;   // self-test only (0 is never a rate)
        if (fmsynth_init(r) != 0) return false;
    }
    rate_ = r;
    keep_voices_ = 32;   // the engine's start value (fmsynth_init); kept if the limit's memory is refused
    apply_voice_limit(clamp_voices(voices_.load()), true);
    cut_ = false;                // the new engine starts at a block's start
    orig_gm_ = orig_parts_ = 0;  // apply_all lists the DMXOPL selector again
    cost_per_frame_ = 0;         // the cost of a frame changes with the rate: measured afresh
    busy_permille_max_ = 0;
    busy_permille_brief_ = 0;
    auto_restart_ = true;       // the automatic voice limit starts again from the user's limit
    start_settings();            // in force now, ahead of the channels' state and of every message waiting (replayed once, here)
    replay_shadow();
    if (fm_voice_keep(keep_voices_)) voices_restored_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// Window thread, while open. The sound stops (the sound thread ends and is joined), the engine restarts at r, the sound starts again
// at r. Only sound already made for the old buffer is lost, never a message. If r cannot be used, back to the previous rate, and the
// statistics say so (rate_note).
// under sink_lock_ (R6). After a refusal the stored rate is the one in force (R4: the window's list follows it). If the
// old rate fails too (R5): with the engine running at the old rate but no sound output, the output stays open, the messages wait and
// the reopen helper tries the sound output again about once a second (the main window says so, as for a lost playback device); if
// the engine itself cannot start again, the output is closed and the statistics say so. Either way the stored rate is the old one.
void FmCore::change_rate(unsigned r)
{
    bool closing = false;
    {
        std::lock_guard<std::recursive_mutex> sg(sink_lock_);
        closing = change_rate_locked(r);
    }
    if (closing) { close_output(); settings_changed(); }   // outside sink_lock_: close() first stops the reopen helper, which takes that lock
}
bool FmCore::change_rate_locked(unsigned r)
{
    const unsigned old = rate_.load();
    if (r == old || !open_.load()) { if (!open_.load()) rate_ = r; return false; }
    const bool sound = !test_engine_;   // never a sound thread for the self-test's engine
    if (sound) stop_sink();
    std::string why, e, d;
    bool ok = restart_engine(r);
    if (!ok) why = "the synth refused it";
    else if (sound && !restart_sink(e, d)) { ok = false; why = "the sound output refused it (" + e + ")"; }
    std::string note;
    if (ok) sink_down_ = false;
    else {
        stop_sink();
        rate_ = old;
        { std::lock_guard<std::mutex> g(vals_lock_); vals_[kFmRateHz] = static_cast<int>(old); }
        if (!restart_engine(old)) {
            note = "The sample rate " + std::to_string(r) + " Hz could not be used (" + why + ") and the synth could not start again at " +
                   std::to_string(old) + " Hz: the built-in synth (FM) was closed. Choose the output again or restart playback to reopen it.";
            { std::lock_guard<std::mutex> g(note_lock_); rate_note_ = note; }
            return true;   // the caller closes
        }
        if (sound && !restart_sink(e, d)) {
            sink_down_ = true;   // the reopen helper tries again; nothing is dropped meanwhile
            note = "The sample rate " + std::to_string(r) + " Hz could not be used (" + why + "), and the sound output did not start again at " +
                   std::to_string(old) + " Hz (" + e + "). " + reopen_sentence();
        } else {
            note = "The sample rate " + std::to_string(r) + " Hz could not be used (" + why + "); back to " + std::to_string(old) + " Hz.";
        }
    }
    { std::lock_guard<std::mutex> g(note_lock_); rate_note_ = note; }
    if (!ok) settings_changed();
    return false;
}

// (R5): the reopen helper's thread, every SinkReopener::kPeriodMs. Only after a rate change left no sound output: about
// once a second the sound output is started again at the rate in force.
void FmCore::reopen_tick()
{
    note_sink_lost(sink_down_.load());
    if (!sink_down_.load() || ++reopen_ticks_ % 4 != 0) return;
    std::lock_guard<std::recursive_mutex> sg(sink_lock_);
    if (!open_.load() || !sink_down_.load()) return;
    // in the Drop choices what waited longer than the late-note allowance is skipped, a note's release too: every note is let go
    // behind it, before the sound returns (as the other synths do), so none hangs. Wait gives every message and needs no release.
    if (wf_now() != static_cast<int>(output::WhenFull::Wait)) push_entry(nullptr, 0, true);
    std::string e, d;
    if (!start_sink(e, d)) return;
    sink_down_ = false;
    note_sink_lost(false);
    { std::lock_guard<std::mutex> g(note_lock_); rate_note_ = "The sound output started again at " + std::to_string(rate_.load()) + " Hz."; }
}

// (self-test only): a rate change in the middle of a backlog. Returns "" when all is well. Checks: the messages waiting stay,
// all of them and in order; the song's program, channel volume, bend range (RPN 0) and pitch bend are given to the new engine, before
// any waiting message (the engine's part settings are not changed by MIDI messages, so this checks what restart_engine gives it); the
// saved value follows; a value not in the list is the default; back at the start rate.
std::string FmCore::test_rate()
{
    if (!test_open()) return "rate test: the engine did not start";
    struct KeepMode { FmCore& o; int old; bool ov; ~KeepMode() { o.when_full_.store(old); o.wf_override_ = ov; } } keep_mode{ *this, when_full_.load(), wf_override_ };
    wf_override_ = true;   // the check sets the mode itself (the player's choice is not followed meanwhile)
    when_full_.store(static_cast<int>(output::WhenFull::Wait));   // nothing skipped in this check
    std::string bad;
    std::vector<uint32_t> log, replay;
    test_queued_ = 0;
    test_tid_ = thread_tag();
    foreign_renders_ = 0;
    const unsigned r0 = rate_.load();
    const unsigned r1 = r0 == 22050u ? 44100u : 22050u;
    do {
        test_pump(fmsynth_block_frames(nullptr));   // the settings listed by test_open
        const uint8_t pc[2] = { 0xC2, 40 };
        push_entry(pc, 2, false);
        const uint8_t setup[][3] = { { 0xB2, 7, 90 }, { 0xB2, 101, 0 }, { 0xB2, 100, 0 }, { 0xB2, 6, 5 }, { 0xE2, 0, 80 } };
        for (size_t k = 0; k < sizeof setup / sizeof setup[0]; k++) push_entry(setup[k], 3, false);
        test_pump(fmsynth_block_frames(nullptr));
        test_entry_cap_ = 1;   // one entry per block start: a backlog
        test_log_ = &log;
        for (uint8_t k = 0; k < 6; k++) { const uint8_t m[3] = { 0x90, static_cast<uint8_t>(60 + k), 100 }; push_entry(m, 3, false); }
        test_pump(fmsynth_block_frames(nullptr));
        test_pump(fmsynth_block_frames(nullptr));
        if (log.size() != 2 || behind_now() != 4) { bad = "rate: the backlog was not as set up (" + std::to_string(log.size()) + " given)"; break; }
        const size_t given_before = log.size();
        test_replay_ = &replay;
        put_setting(kFmRateHz, static_cast<int>(r1));
        test_replay_ = nullptr;
        if (rate_.load() != r1 || setting(kFmRateHz) != static_cast<int>(r1) || !rate_note().empty()) { bad = "rate: the change to " + std::to_string(r1) + " Hz did not take (" + rate_note() + ")"; break; }
        if (behind_now() != 4) { bad = "rate: messages waiting were lost by the change (" + std::to_string(behind_now()) + " of 4 left)"; break; }
        if (log.size() != given_before) { bad = "rate: a waiting message was given during the change"; break; }
        // channel 3 as the song set it: program 40, volume 90, RPN 0 (bend range) = 5 semitones, the selection left on RPN 0, bend 80 << 7
        // in the order the song last set each (the selection RPN 0 before its data entry)
        const uint32_t want[] = { 0xC22800u, 0xB2075Au, 0xB26500u, 0xB26400u, 0xB26500u, 0xB26400u, 0xB20605u, 0xE20050u };
        bool same = replay.size() == sizeof want / sizeof want[0];
        for (size_t k = 0; same && k < replay.size(); k++) same = replay[k] == want[k];
        if (!same) {
            std::string got;
            for (size_t k = 0; k < replay.size() && k < 12; k++) { char b[12]; std::snprintf(b, sizeof b, " %06X", static_cast<unsigned>(replay[k])); got += b; }
            bad = "rate: the channel's state was not put back as the song set it (" + std::to_string(replay.size()) + " messages:" + got + ")";
            break;
        }
        test_entry_cap_ = 0;
        test_pump(fmsynth_block_frames(nullptr));
        bool order = log.size() == 6 && behind_now() == 0;
        for (size_t k = 0; order && k < 6; k++) order = log[k] == (0x900000u | static_cast<uint32_t>(60 + k) << 8 | 100u);
        if (!order) { bad = "rate: the waiting messages were not all given, in order, after the change (" + std::to_string(log.size()) + " of 6)"; break; }
        put_setting(kFmRateHz, 12345);
        if (setting(kFmRateHz) != static_cast<int>(default_rate()) || rate_.load() != default_rate()) { bad = "rate: a value not in the list did not give the default rate"; break; }
        // (R7): the later steps each change to the other rate (ra / rb), so every change really happens
        // the block size is read at each pump: at a rate other than the one read before it differs (22,050 Hz: 64 frames, 44,100 Hz: 128), and a pump of the old size leaves the new block cut, so the next messages would not be given at its start (found on the Win98 Pentium, start rate 22,050 Hz)
        auto other = [&]() { return rate_.load() == 22050u ? 44100u : 22050u; };
        auto packed = [](uint8_t a, uint8_t b, uint8_t c) { return static_cast<uint32_t>(a) << 16 | static_cast<uint32_t>(b) << 8 | c; };
        auto find = [&](uint32_t v) { for (size_t k = 0; k < replay.size(); k++) if (replay[k] == v) return static_cast<long>(k); return -1L; };
        auto change = [&](unsigned to) { replay.clear(); test_replay_ = &replay; put_setting(kFmRateHz, static_cast<int>(to)); test_replay_ = nullptr; test_pump(fmsynth_block_frames(nullptr)); };
        // B1: the sustain pedal held, then the panic of Stop or a seek, then a rate change: the pedal is not put back
        { const uint8_t sus[3] = { 0xB4, 64, 127 }; push_entry(sus, 3, false); }
        push_entry(nullptr, 0, true);
        test_pump(fmsynth_block_frames(nullptr));
        { const unsigned to = other(); change(to); if (rate_.load() != to) { bad = "rate: the change to " + std::to_string(to) + " Hz did not take"; break; } }
        if (find(packed(0xB4, 64, 127)) >= 0 || find(packed(0xB4, 64, 0)) < 0) { bad = "rate: the sustain pedal released by the panic was put back by the change"; break; }
        // R1: a SysEx sent after a program change, and a bank select sent after it, come back in that order
        { const uint8_t pc[2] = { 0xC5, 0x10 }; push_entry(pc, 2, false); }
        { const uint8_t xg[9] = { 0xF0, 0x43, 0x10, 0x4C, 0x08, 0x05, 0x07, 0x01, 0xF7 }; push_entry(xg, 9, false); }
        { const uint8_t bank[3] = { 0xB5, 0, 3 }; push_entry(bank, 3, false); }
        test_pump(fmsynth_block_frames(nullptr));
        change(other());
        const long at_pc = find(packed(0xC5, 0x10, 0)), at_sx = find(packed(0xF0, 0x43, 0x10)), at_bank = find(packed(0xB5, 0, 3));
        if (at_pc < 0 || at_sx < at_pc || at_bank < at_sx) { bad = "rate: the program change, part SysEx and bank select did not come back in the song's order"; break; }
        // R2: a GM System On in the song, replayed after the window's settings, leaves them as the window shows them
        const int rev = setting(0x0C03) == 77 ? 78 : 77;
        put_setting(0x0C03, rev);
        { const uint8_t gm[6] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 }; push_entry(gm, 6, false); }
        test_pump(fmsynth_block_frames(nullptr));
        change(other());
        test_pump(fmsynth_block_frames(nullptr));
        if (find(packed(0xF0, 0x7E, 0x7F)) < 0 || test_get(0x0C03) != rev || test_get(0x0C00) != setting(0x0C00) || test_get(0x0400) != voices_.load()) { bad = "rate: a replayed GM System On changed the window's settings"; break; }
        // a fixed delay across a change: a message not yet due stays waiting (its due time is in 1/44,100 s at every rate)
        put_setting(kFmDelayMs, 2000);
        { const uint8_t n[3] = { 0x97, 70, 90 }; fm_deliver(n, 3); }
        log.clear();
        change(other());
        const bool held = log.empty() && behind_now() == 1;
        put_setting(kFmDelayMs, 0);
        fm_discard_queued();
        test_pump(fmsynth_block_frames(nullptr));
        if (!held) { bad = "rate: a message not yet due under a fixed delay was given early after the change"; break; }
        // a refused voice limit. While playing: the old limit stays. At a (re)start: the limit that worked last, else 64
        // (not the engine's 32), and the window's Performance tab is told (voice_in_force in load_reading).
        {
            const int vkeep = voices_.load();
#ifdef MIDIBN_WIN98_BUILD
            const int kRefuseAbove = 200, kGoodVoices = 100, kRefusedVoices = 254;   // P21-9XFM: the 9x pool is 254 (clamp_voices cuts anything larger), so the good limit is below the refuse threshold, the refused one above it, and 100 differs from the start value (16 or 4)
#else
            const int kRefuseAbove = 1000, kGoodVoices = 500, kRefusedVoices = 60000;
#endif
            test_refuse_voices_above_ = kRefuseAbove;
            put_setting(0x0400, kGoodVoices);
            test_pump(fmsynth_block_frames(nullptr));
            put_setting(0x0400, kRefusedVoices);
            test_pump(fmsynth_block_frames(nullptr));
            if (voices_in_force_.load() != kGoodVoices || voices_refused_at_.load() != kRefusedVoices || load_reading().voice_in_force != kGoodVoices) { bad = "voices: a refused limit did not keep the one in force, or the window was not told"; break; }
            change(other());   // a restart with the 60,000 still refused: back to the limit that worked last
            if (!open_.load() || voices_in_force_.load() != kGoodVoices) { bad = "voices: a refused limit at a restart did not fall back to the one that worked last"; break; }
            last_good_voices_ = 0;
            change(other());
            if (!open_.load() || voices_in_force_.load() != fm_start_voices()) { bad = "voices: a refused limit at a restart with none that worked did not fall back to the start value"; break; }
            test_refuse_voices_above_ = 0;
            put_setting(0x0400, vkeep);
            test_pump(fmsynth_block_frames(nullptr));
            if (voices_in_force_.load() != vkeep || voices_refused_at_.load() != 0 || load_reading().voice_in_force != 0) { bad = "voices: the limit was not applied again once memory was there"; break; }
        }
        // R4: a refused rate: the rate in force and the stored rate stay the old one (the window's list shows it), and the statistics say so
        const unsigned keep = rate_.load(), ra = other();
        test_refuse_rate_[0] = ra;
        put_setting(kFmRateHz, static_cast<int>(ra));
        if (!open_.load() || rate_.load() != keep || setting(kFmRateHz) != static_cast<int>(keep) || rate_note().find("could not be used") == std::string::npos) { bad = "rate: a refused rate was not reported, or the old rate was not kept"; break; }
        // R5: the old rate fails too: the output is closed with a clear note, and the stored rate is the last one that worked
        test_refuse_rate_[1] = keep;
        put_setting(kFmRateHz, static_cast<int>(ra));
        test_refuse_rate_[0] = test_refuse_rate_[1] = 0;
        if (open_.load() || setting(kFmRateHz) != static_cast<int>(keep) || rate_.load() != keep || rate_note().find("could not start again") == std::string::npos) { bad = "rate: a double failure was not reported, or the stored rate is not the last working one"; break; }
    } while (false);
    test_refuse_rate_[0] = test_refuse_rate_[1] = 0;
    if (bad.empty() && foreign_renders_.load() != 0) bad = "rate: another thread made sound with this output during the test";
    test_tid_ = 0;
    test_entry_cap_ = 0;
    test_queued_ = -1;
    test_log_ = nullptr;
    test_replay_ = nullptr;
    test_close();
    put_setting(kFmRateHz, static_cast<int>(r0));
    return bad;
}

// (self-test only; project decision of 12-06). Returns "" when all is well. With programs and controllers set on three channels: (1) a page giving rows the values they
// already have (as the Sound tab's lists do when it opens, or Defaults) lists nothing for the engine, and a note sounds exactly as
// before; (2) switching General MIDI mode off and on again (which resets every channel in the engine) gives the song's programs and
// controllers back, so the note sounds exactly as before the switch, and not as a piano (program 0) does.
std::string FmCore::test_mode_keep()
{
    const int gm0 = setting(0x0C00);
    if (gm0 == 0) put_setting(0x0C00, 1);   // closed: stored only, given at test_open
    if (!test_open()) { put_setting(0x0C00, gm0); return "mode test: the engine did not start"; }
    struct KeepMode { FmCore& o; int old; bool ov; ~KeepMode() { o.when_full_.store(old); o.wf_override_ = ov; } } keep_mode{ *this, when_full_.load(), wf_override_ };
    wf_override_ = true;
    when_full_.store(static_cast<int>(output::WhenFull::Wait));
    std::string bad;
    std::vector<uint32_t> replay;
    test_queued_ = 0;
    test_tid_ = thread_tag();
    foreign_renders_ = 0;
    const uint32_t blk = fmsynth_block_frames(nullptr);
    std::vector<int16_t> buf(static_cast<size_t>(blk) * 2u + 16u);
    auto send = [&](uint8_t a, uint8_t b, uint8_t c, size_t len) { const uint8_t m[3] = { a, b, c }; push_entry(m, len, false); };
    // a note on channel 1 from silence: the loudness (sum of squares) of its first 16 blocks; then it stops and everything goes quiet again.
    // (Not a hash or a loudness comparison: the engine renders the same note differently each time, 7311 / 1794 / 2403 on three tries; the checks are the engine's listed messages.)
    auto note_loudness = [&]() -> double {
        double e = 0;
        send(0x90, 60, 100, 3);
        for (int b = 0; b < 16; b++) {
            render(buf.data(), blk);
            for (uint32_t k = 0; k < blk * 2u; k++) e += static_cast<double>(buf[k]) * buf[k];
        }
        send(0x80, 60, 0, 3);
        send(0xB0, 120, 0, 3);   // all sound off
        for (int b = 0; b < 200; b++) test_pump(blk);
        return e;
    };
    auto packed = [](uint8_t a, uint8_t b, uint8_t c) { return static_cast<uint32_t>(a) << 16 | static_cast<uint32_t>(b) << 8 | c; };
    auto has = [&](uint32_t v) { return std::find(replay.begin(), replay.end(), v) != replay.end(); };
    do {
        test_pump(blk);   // the settings listed by test_open
        // no reverb or chorus send on channel 1 (no tail carried from one note to the next); a violin, a trumpet, a quiet flute
        send(0xB0, 91, 0, 3); send(0xB0, 93, 0, 3); send(0xC0, 40, 0, 2);
        send(0xC1, 56, 0, 2);
        send(0xB2, 7, 50, 3); send(0xC2, 73, 0, 2);
        for (int b = 0; b < 4; b++) test_pump(blk);
        // (1) every row given the value it has: nothing listed for the engine
        const std::vector<FmRow>& rows = fm_rows();
        for (size_t i = 0; i < rows.size(); i++) if (rows[i].id != 0x0400) put_setting(rows[i].id, setting(rows[i].id));
        bool listed;
        { std::lock_guard<std::mutex> g(lock_); listed = !sets_.empty(); }
        if (listed) { bad = "mode: a row given the value it already has was listed for the engine"; break; }
        test_pump(blk);
        if (note_loudness() <= 0) { bad = "mode: a note made no sound"; break; }
        // (2) the mode off and on again: the song's state comes back
        replay.clear();
        test_replay_ = &replay;
        put_setting(0x0C00, 0);
        test_pump(blk);
        put_setting(0x0C00, 1);
        test_pump(blk);
        test_replay_ = nullptr;
        if (!has(packed(0xC0, 40, 0)) || !has(packed(0xC1, 56, 0)) || !has(packed(0xC2, 73, 0)) || !has(packed(0xB2, 7, 50)) || !has(packed(0xB0, 91, 0))) {
            bad = "mode: the song's programs and controllers were not given back after a mode change (" + std::to_string(replay.size()) + " messages)";
            break;
        }
        // (3) the old code's result is not what came back: program 0 (a piano) on channel 1 was not given
        if (has(packed(0xC0, 0, 0))) { bad = "mode: channel 1 was given program 0 after a mode change"; break; }
        for (int b = 0; b < 4; b++) test_pump(blk);
        if (note_loudness() <= 0) { bad = "mode: a note after a mode change made no sound"; break; }
    } while (false);
    if (bad.empty() && foreign_renders_.load() != 0) bad = "mode: another thread made sound with this output during the test";
    test_tid_ = 0;
    test_queued_ = -1;
    test_replay_ = nullptr;
    test_close();
    put_setting(0x0C00, gm0);
    return bad;
}

void FmCore::test_close()
{
    std::lock_guard<std::recursive_mutex> sg(sink_lock_);
    if (!open_.exchange(false)) { test_engine_ = false; return; }
    stop_sink();   // none should run (put_setting starts none for a test engine); never one left making sound on a shut-down engine
    test_engine_ = false;
    fmsynth_set_load_clock(nullptr, nullptr); fmsynth_shutdown();
    reset_input();
    free_lists();
}

// The engine's end (close), under sink_lock_ (the shell stops its reopen helper first). False = it was not open.
bool FmCore::fm_close()
{
    std::lock_guard<std::recursive_mutex> sg(sink_lock_);
    sink_down_ = false;
    if (!open_.exchange(false)) return false;
    stop_sink();           // the sound thread has ended: the engine may be shut down from here
    test_engine_ = false;
    // give the big voice pool back (the engine keeps it after a shutdown): a reset, then the start size. Best effort:
    // a refused shrink only leaves the memory reserved.
    (void)fmsynth_reset();
    (void)fmsynth_set_voice_limit(32);
    fmsynth_set_load_clock(nullptr, nullptr); fmsynth_shutdown();
    reset_input();
    free_lists();
    return true;
}

bool FmCore::fm_deliver(const uint8_t* bytes, size_t length)
{
    if (length == 0 || !(bytes[0] & 0x80) || length > 0xFFFF) return false;   // not a whole message (counted as dropped by the caller)
    if (!open_.load()) { refused_on_release(); return false; }
    if (test_engine_) ++test_delivers_;   // P21-386HANG3: self-test cost count
    // a played key (MIDI In) with "Live notes skip the song's queue" on goes to the live list (given first at the next engine
    // block), unless keys that joined the song's list while it was off are still waiting there (it then joins too and keeps its place).
    const bool live = app::live_send_active();
    if (live && app::live_skips_queue()) {
        std::lock_guard<std::mutex> g(lock_);
        if (done_.load(std::memory_order_acquire) >= join_mark_) {
            live_.push_back(static_cast<uint8_t>(length & 0xFF));
            live_.push_back(static_cast<uint8_t>((length >> 8) & 0xFF));
            live_.insert(live_.end(), bytes, bytes + length);
            return true;
        }
    }
    // Wait ("Wait means nothing is lost": backpressure only when needed, like OmniMIDI's DontMissNotes): while the engine is
    // behind (the last callback left messages) and more than wait_backlog_ messages wait, the sender waits for the sound thread. Stop or
    // Pause releases it (the player sends this message again later); no sound output (sink_down_) never waits. The Drop choices never wait.
    if (wf_now() == static_cast<int>(output::WhenFull::Wait) && (!test_engine_ || test_wait_)) {
        const auto wait_from = std::chrono::steady_clock::now();
        // without a sound output a dense song kept every message for as long as it lasted (memory without end); above
        // kLostBacklog the sender waits here too, until the sound is back, Stop or Pause.
        while (sink_down_.load() ? waiting_now() > kLostBacklog : waiting_now() > wait_backlog_ && behind_.load(std::memory_order_relaxed)) {
            if (released_.load() || !open_.load()) { refused_on_release(); return false; }
            // self-test only: a wait that never ends is reported by test_flood instead of hanging the player (386 VM, 12-12)
            if (test_engine_ && std::chrono::steady_clock::now() - wait_from > std::chrono::seconds(3)) { test_stuck_.store(true); break; }
            std::unique_lock<std::mutex> w(wait_lock_);
            sender_waits_.store(true, std::memory_order_relaxed);
            wait_cv_.wait_for(w, std::chrono::milliseconds(2));
            sender_waits_.store(false, std::memory_order_relaxed);
        }
    }
    // in the Drop choices, above the same number without a sound output, notes are dropped at once (counted by the caller): they
    // would be too late anyway, and reopen_tick lets every note go when the sound returns. The other messages are kept, so programs and volumes stay right.
    else if (sink_down_.load() && waiting_now() > kLostBacklog) {
        const uint8_t kind = bytes[0] & 0xF0;
        if (kind == 0x80 || kind == 0x90 || kind == 0xA0 || kind == 0xD0) return false;
    }
    // the Drop choices never wait: the list has no size limit; what waited too long is skipped by the sound thread (skip_late_here).
    push_entry(bytes, length, false, due_for_send());
    if (live) { std::lock_guard<std::mutex> g(lock_); join_mark_ = handed_.load(std::memory_order_relaxed); }   // joined
    return true;
}

double FmCore::due_for_send()
{
    const int d = delay_ms_.load();
    // the delay is at least how far the sound made runs ahead (about the Sound buffer). The sound for a callback is made
    // ahead of the clock; a message due earlier than the sound already made went into the next callback's first block, so with a
    // Sound buffer longer than the Fixed delay (or no delay, the default) every note moved to a callback's start (timing off by up to
    // a callback). Due that much later it lands at its own place in the sound, with the same delay the buffer already gave it on average.
    double after = d > 0 ? d * kClockHz / 1000.0 : 0.0;
    // (project decision): only with "Exact note timing" on (the default). Off: as before
    // a message without a Fixed delay gets no clock read and no due mark (into the next callback's first block); the
    // note-off fix (due times never go back, push_entry) and the late check on the wall clock stay in both.
    if (exact_timing_.load(std::memory_order_relaxed) && (!test_engine_ || test_wall_ >= 0)) { const double lead = lead_.load(std::memory_order_relaxed); if (lead > after) after = lead; }
    return after > 0 ? (test_now_ >= 0 ? test_now_ : now_frames_cheap()) + after : 0.0;
}

// see the header. In Wait a message waits while more than wait_backlog_ messages wait before it and the engine is behind
// (fm_deliver). Only this sender adds song messages, so when `count` more still fit under wait_backlog_ none of them could have waited,
// whatever the engine does meanwhile: they may be listed in one step. Otherwise (the backlog is near the limit) one by one, as before.
bool FmCore::fm_group_ready(size_t count) const
{
    if (!open_.load()) return false;
    if (sink_down_.load() && waiting_now() + static_cast<int64_t>(count) > kLostBacklog) return false;   // fm_deliver decides
    if (wf_now() == static_cast<int>(output::WhenFull::Wait) && (!test_engine_ || test_wait_)
        && waiting_now() + static_cast<int64_t>(count) > wait_backlog_) return false;
    return true;
}

// One due time for the group, read once at the hand-over (fm_deliver's rule, due_for_send), and one lock. The messages of a group were
// sent within the same few microseconds, and the clock read here is already shared by every message of about a microsecond
// (now_frames_cheap), so the due times are the ones the messages got one by one to within a small fraction of a sound frame; with the
// self-test's clock they are equal to the byte (midibn-fm-group-tests). Nothing waits here and nothing is refused: fm_group_ready decided.
size_t FmCore::fm_deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count)
{
    if (count == 0 || !open_.load()) return 0;
    const double due = due_for_send();
    size_t listed = 0;
    std::vector<uint8_t> fresh, extra;   // freed (if unused) after the lock is let go
    std::unique_lock<std::mutex> g(lock_);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* bytes = msgs[i].data;
        const size_t length = msgs[i].length;
        if (length == 0 || !(bytes[0] & 0x80) || length > 0xFFFF) continue;   // not a whole message (counted as dropped by the caller)
        push_entry_locked(g, fresh, extra, bytes, length, false, due);
        ++listed;
    }
    return listed;
}

void FmCore::fm_discard_queued()
{
    // the messages still listed are dropped (the window's settings are in their own list and stay); O(1) on both threads (R5)
    std::deque<std::pair<std::vector<uint8_t>, uint64_t>> gone;   // full lists, freed after the lock is let go
    {
        std::lock_guard<std::mutex> g(lock_);
        uint64_t msgs = pending_msgs_;
        for (size_t k = 0; k < full_.size(); ++k) msgs += full_[k].second;
        handed_.store(handed_.load(std::memory_order_relaxed) - static_cast<int64_t>(msgs), std::memory_order_release);
        stop_discarded_.fetch_add(msgs, std::memory_order_relaxed);   // counted ("skipped at Stop")
        while (!full_.empty() && spare_.size() < kSpares) { spare_.push_back(std::move(full_.front().first)); spare_.back().clear(); full_.pop_front(); }
        gone.swap(full_);
        ++door_epoch_; door_at_ = -1;   // a list a sender holds went with the rest (counted above)
        auto_restart_.store(true, std::memory_order_release);   // Stop or a jump: start again from the user's limit
        pending_msgs_ = 0;
        pending_.clear();
        last_stamp_ = -1;   // the next message writes a fresh arrival stamp (the old one belonged to the thrown-away backlog)
        last_due_ = 0;      // nothing delayed is left to wait behind
        last_mark_due_ = -1;   //
        if (join_mark_ > handed_.load(std::memory_order_relaxed)) join_mark_ = handed_.load(std::memory_order_relaxed);   // the joined keys not taken are gone
        ++discard_gen_;   // the sound thread drops the messages it still holds too (apply_pending)
    }
    push_entry(nullptr, 0, true);
}

uint64_t FmCore::behind_now() const
{
    const int64_t w = waiting_now();
    return w > 0 ? static_cast<uint64_t>(w) : 0;
}


// (self-test only): a flood faster than the engine takes it. Drop oldest events: 20,000 messages arrive per sound callback,
// the engine is given 2,000 (the test clock reads "past the limit" after that many entries); the backlog must stay bounded (about
// the late-note allowance's worth), every skipped message must be counted as dropped (in = given + too late + still waiting), and a
// discard (Stop) must count what still waited. Wait: a second thread makes the sound, the sender is slowed instead: every message is
// given, none dropped, and no more than wait_backlog_ (+1) ever wait.
// P21-386HANG: `lighter` (> 1) shortens both floods for a slow PC's in-app self-test: the Drop flood keeps 20,000 messages per callback
// for 120 / lighter rounds (at least 24: the backlog levels off near 140,000, and only after about 18 rounds is more than half of what
// was sent skipped, which the check asks; a list that never skips still fails), the Wait
// flood sends 1,000,000 / lighter messages (at least 60,000, past the 50,000 limit). The full flood takes about 0.9 s on a 2020s PC and,
// by that, an estimated 15 minutes or more on the Windows 95 386 VM (no FPU), where the player's window thread sat in it with no
// messages handled (t23l: stopped as stalled after 20 minutes, "This program is not responding" at shutdown). Checks and limits are the same.
std::string FmCore::test_flood(unsigned lighter)
{
    if (lighter < 1) lighter = 1;
    struct KeepMode { FmCore& o; int old; bool ov; ~KeepMode() { o.when_full_.store(old); o.wf_override_ = ov; } } keep_mode{ *this, when_full_.load(), wf_override_ };
    wf_override_ = true;   // the check sets the mode itself (the player's choice is not followed meanwhile)
    {   // with no override FM follows the player's choice (Wait -> Wait, Drop oldest -> Drop oldest); an override wins
        const std::atomic<int>* keep_follow = follow_;
        std::atomic<int> player{ static_cast<int>(output::WhenFull::Wait) };
        follow_ = &player; wf_override_ = false;
        const bool a = wf_now() == static_cast<int>(output::WhenFull::Wait);
        player.store(static_cast<int>(output::WhenFull::DropOldest));
        const bool b = wf_now() == static_cast<int>(output::WhenFull::DropOldest);
        player.store(-1);
        const bool c = wf_now() == static_cast<int>(output::WhenFull::DropOldest);   // unset: the default
        wf_override_ = true; when_full_.store(static_cast<int>(output::WhenFull::Drop)); player.store(static_cast<int>(output::WhenFull::Wait));
        const bool d = wf_now() == static_cast<int>(output::WhenFull::Drop);
        follow_ = keep_follow;
        if (!(a && b && c && d)) return std::string("flood test: FM does not follow the player's When full choice (") + (a ? "" : "Wait ") + (b ? "" : "Drop oldest ") + (c ? "" : "unset ") + (d ? "" : "override") + ")";
    }
    if (!test_open()) return "flood test: the engine did not start";
    std::string bad;
    const uint32_t blk = fmsynth_block_frames(nullptr);
    test_queued_ = 0;
    const uint64_t d0 = dropped_count(), l0 = late_skipped_.load(), s0 = stop_discarded_.load();
    uint64_t pushed = 0;
    const uint64_t per_round = 20000 / (lighter < 1 ? 1 : lighter);   // P21-386FRZ3: messages per round, the 1 : 10 ratio to the engine's share kept
    auto note = [&](uint64_t k) { const uint8_t m[3] = { 0x90, static_cast<uint8_t>(36 + (k / 2) % 48), static_cast<uint8_t>((k & 1) ? 0 : 100) }; fm_deliver(m, 3); ++pushed; };
    do {
        when_full_.store(static_cast<int>(output::WhenFull::DropOldest));
        test_pump(blk);   // the settings listed by test_open
        const uint64_t g0 = test_given_;
        test_past_after_ = per_round / 10;   // 2,000 of 20,000 (P21-386FRZ3: scaled with the round)
        uint64_t most = 0;
        size_t most_bytes = 0;
        const int rounds = 120 / static_cast<int>(lighter) < 24 ? 24 : 120 / static_cast<int>(lighter);   // P21-386HANG
        for (int round = 0; round < rounds; ++round) {
            for (int k = 0; k < static_cast<int>(per_round); ++k) note(pushed);
            test_pump(blk);
            if (behind_now() > most) most = behind_now();
            std::lock_guard<std::mutex> g(lock_);
            if (listed_bytes_locked() + taken_.capacity() > most_bytes) most_bytes = listed_bytes_locked() + taken_.capacity();
        }
        // allowance: 20 ms (882 frames) + one callback; at 20,000 a callback that is about 20,000 x (882 / blk + 2) messages
        const uint64_t bound = per_round * (882u / (blk ? blk : 1) + 4u);
        if (most > bound || pushed - (test_given_ - g0) - behind_now() < pushed / 2) { bad = "flood (Drop): the backlog was not bounded (" + std::to_string(most) + " waiting at most, bound " + std::to_string(bound) + ")"; break; }
        if (most_bytes > (bound * 5 + 2 * kChunkBytes) * 2) { bad = "flood (Drop): the lists' memory was not bounded (" + std::to_string(most_bytes) + " bytes)"; break; }
        const uint64_t late = late_skipped_.load() - l0;
        if (late == 0 || dropped_count() - d0 != late) { bad = "flood (Drop): skipped messages not counted as dropped (" + std::to_string(late) + " too late, " + std::to_string(dropped_count() - d0) + " dropped)"; break; }
        if ((test_given_ - g0) + late + behind_now() != pushed) { bad = "flood (Drop): messages unaccounted for (" + std::to_string(pushed) + " in, " + std::to_string(test_given_ - g0) + " given, " + std::to_string(late) + " too late, " + std::to_string(behind_now()) + " waiting)"; break; }
        const uint64_t left = behind_now();
        fm_discard_queued();
        {   // messages sent right after the discard, before the next callback, are in time (they got no arrival stamp before the fix)
            const uint64_t l1 = late_skipped_.load(), g2 = test_given_;
            for (int k = 0; k < 10; ++k) note(pushed);
            test_pump(blk);
            if (late_skipped_.load() != l1 || test_given_ - g2 != 10) { bad = "flood (Drop): after Stop the first messages were skipped as too late (" + std::to_string(late_skipped_.load() - l1) + " skipped, " + std::to_string(test_given_ - g2) + " of 10 given)"; break; }
        }
        test_pump(blk);
        if (behind_now() != 0 || stop_discarded_.load() - s0 != left) { bad = "flood (Drop): the backlog thrown away at Stop was not counted (" + std::to_string(stop_discarded_.load() - s0) + " counted, " + std::to_string(left) + " waited)"; break; }
        // Wait: nothing lost, the sender slowed
        when_full_.store(static_cast<int>(output::WhenFull::Wait));
        const int64_t keep_backlog = wait_backlog_;
        // the limit scales with `lighter`, so the shorter flood (62,500 messages at 16) passes it by a wide margin even if the
        // pumping thread drains a quarter of it meanwhile; else "the sender was slowed" could pass without ever being tested.
        // The floor was 10,000: on the 386 VM (t23o, 12-12) the sound thread drained so much of the 57,500-message flood that the backlog
        // peaked at 3,208, under half of 10,000, and the check failed as "not tested". At 16 the limit is now 50,000 / 16 = 3,125.
        const int64_t wlim = lighter > 1 ? (50000 / static_cast<int64_t>(lighter) < 2000 ? 2000 : 50000 / static_cast<int64_t>(lighter)) : 50000;
        wait_backlog_ = wlim;
        test_wait_ = true;
        test_pump(blk);
        // Wait slows the sender only while the engine is behind (the last callback left messages: behind_), by design. The flood
        // used to start with behind_ false and the second thread started right after, so on a loaded PC that thread's first callback came
        // after the sender had listed 80,000-550,000 messages and the check failed ("the sender was not slowed"; 5 of 8 runs under load).
        // Same cure as the group test: the engine gets its first callback with more than it takes before the flood goes
        // on, and only messages sent while it is behind, from a list within the limit, are judged (`armed`).
        test_past_after_ = 2000;
        const uint64_t g1 = test_given_, d1 = dropped_count();
        for (int k = 0; k < 5000; ++k) note(pushed);
        test_pump(blk);
        if (!behind_.load()) { test_wait_ = false; wait_backlog_ = keep_backlog; bad = "flood (Wait): the engine was not behind after 5000 messages and one callback (test setup)"; break; }
        std::atomic<bool> stop{false}, drain{false};
        // (test code only): the pumper takes nothing until the backlog has passed the limit once (or the flood is over), so the
        // sender always meets the limit, however fast either thread is. It used to drain from the start, with a 1 ms pause after each callback
        // and still won the race on the Pentium VM (12-24: the backlog peaked at 21,938 of 50,000, "never came near the limit").
        // What the check proves is unchanged: the sender is held at the limit, nothing is lost or dropped.
        std::thread pumper([&] {
            while (!stop.load()) {
                if (!drain.load() && waiting_now() > wlim) drain.store(true);
                if (drain.load()) test_pump(blk);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        int64_t wmost = 0;
        uint64_t armed = 0;
        const uint64_t n = (1000000u / lighter < 60000u ? 60000u : 1000000u / lighter) - 5000;   // P21-386HANG: see above
        // Once the backlog is at the limit, each further message waits for the sound thread (fm_deliver: 2 ms waits, which on Windows 9x
        // last a whole timer tick). On the 386 VM the rest of the flood then held the window thread for many minutes (t23p, 12-12: the
        // player looked hung). So the flood ends 200 messages after the limit was first reached: enough to see the sender held there.
        uint64_t sent = 0, after_limit = 0;
        test_stuck_.store(false);
        const auto flood_from = std::chrono::steady_clock::now();
        for (uint64_t k = 0; k < n; ++k) {
            const uint8_t m[3] = { 0x90, static_cast<uint8_t>(36 + (k / 2) % 48), static_cast<uint8_t>((k & 1) ? 0 : 100) };
            const bool behind_before = behind_.load(std::memory_order_relaxed);
            const int64_t w_before = waiting_now();
            fm_deliver(m, 3);
            ++sent;
            const int64_t w = waiting_now();
            if (behind_before && w_before <= wlim + 1 && behind_.load(std::memory_order_relaxed)) {
                ++armed;
                if (w > wmost) wmost = w;
            }
            if (wmost >= wlim && ++after_limit >= 200) break;
            if (test_stuck_.load() || std::chrono::steady_clock::now() - flood_from > std::chrono::seconds(60)) break;
        }
        drain.store(true);   // the limit may never have been reached: the list is emptied all the same
        const bool stuck = test_stuck_.exchange(false);
        const int64_t w_end = waiting_now();
        const bool behind_end = behind_.load();
        const double flood_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - flood_from).count();
        for (int t = 0; t < 30000 && behind_now() != 0; ++t) sleep_ms(1);
        stop = true;
        pumper.join();
        test_wait_ = false;
        wait_backlog_ = keep_backlog;
        // the 60 s limit only ends the flood (the 486 VM sent 664,184 messages in 60 s with the sound thread keeping up, t23r 12-13); a stuck wait fails
        if (stuck) { bad = "flood (Wait): one message waited over 3 s (" + std::to_string(sent) + " sent, " + std::to_string(w_end) + " waiting of limit " + std::to_string(wlim) + ", behind " + (behind_end ? "yes" : "no") + ", most " + std::to_string(wmost) + ", judged " + std::to_string(armed) + ", " + std::to_string(static_cast<int>(flood_s)) + " s)"; break; }
        if (test_given_ - g1 != sent + 5000 || dropped_count() != d1) { bad = "flood (Wait): " + std::to_string(test_given_ - g1) + " of " + std::to_string(sent + 5000) + " given, " + std::to_string(dropped_count() - d1) + " dropped"; break; }
        if (wmost > wlim + 1) { bad = "flood (Wait): the sender was not slowed (" + std::to_string(wmost) + " waiting at most)"; break; }
        if (wmost < wlim / 2) { bad = "flood (Wait): the backlog never came near the limit (" + std::to_string(wmost) + " of " + std::to_string(wlim) + "), so slowing was not tested (test setup)"; break; }
        if (armed < 100) { bad = "flood (Wait): too few messages judged (" + std::to_string(armed) + "): the engine was not behind long enough (test setup)"; break; }
    } while (false);
    test_past_after_ = 0;
    test_queued_ = -1;
    test_close();
    return bad;
}

// (self-test only). project decision of 12-01 A sound card in the test's own clock: every callback makes 4
// engine blocks, and the sound made runs 16 blocks ahead of the wall clock (the Sound buffer). Checks: (A) with no fixed delay, every
// message sounds the same time after it arrived, wherever in a callback it arrived (before: at the next callback's start, off by up to
// a callback); a fixed delay longer than the buffer still sets that time; (B) Drop oldest events, the delay moved between 300 ms and 0
// for every message: every message is given, in order, nothing skipped as too late (before: the note-offs behind a delayed note-on
// were skipped, notes left hanging); (C) the same without a sound card's lead: a message with no delay behind a delayed one.
std::string FmCore::test_perf(unsigned lighter)
{
    struct KeepMode { FmCore& o; int old; bool ov; ~KeepMode() { o.when_full_.store(old); o.wf_override_ = ov; } } keep_mode{ *this, when_full_.load(), wf_override_ };
    wf_override_ = true;
    when_full_.store(static_cast<int>(output::WhenFull::DropOldest));   // an events choice: a late note-off is skipped like anything else
    const int keep_delay = delay_ms_.load();
    const int keep_exact = setting(kFmExactTiming);   //
    if (!test_open()) return "perf test: the engine did not start";
    std::string bad;
    // the pumps are in the engine's frames (blk, cb); the clocks (wall, test_now_, due times, vclock_) are in 1/kClockHz s.
    // They are the same only at 44,100 Hz (the desktop); at the 9x rates (11,025 / 22,050) the sound clock moved 4 or 2 times faster
    // than this test's wall clock, so the lead grew every callback ("sounded 11376 to 20112 frames after it arrived (want 512)").
    const uint32_t blk = fmsynth_block_frames(nullptr);   // engine frames per block
    const uint32_t cb = 4 * blk;            // engine frames per callback
    const double per = rate_.load() > 0 ? kClockHz / static_cast<double>(rate_.load()) : 1.0;   // clock units per engine frame
    const double bc = blk * per;            // one engine block on the clock
    const double cbc = cb * per;            // one callback on the clock
    const double ahead = 16.0 * bc;         // the sound made ahead of the wall clock (on the clock)
    std::vector<uint32_t> log;
    std::vector<double> times;
    test_queued_ = 0;
    test_tid_ = thread_tag();
    put_setting(kFmDelayMs, 0);
    double wall = 0;
    auto callback = [&]() { wall += cbc; test_wall_ = wall; test_pump(cb); };
    do {
        test_wall_ = 0;
        test_pump(16u * blk);   // the device's first fill: the sound runs `ahead` in front from here on
        test_log_ = &log;
        test_times_ = &times;
        // (A) one message per callback, arriving at a different place in it each time
        std::vector<double> arrived;
        auto timing = [&](int n, double want, const char* what) -> bool {
            arrived.clear(); log.clear(); times.clear();
            for (int k = 0; k < n; ++k) {
                test_now_ = wall + (k % 4) * bc + bc / 2.0;   // between this callback and the next
                const uint8_t m[3] = { 0x90, 60, static_cast<uint8_t>((k & 1) ? 0 : 100) };
                fm_deliver(m, 3);
                arrived.push_back(test_now_);
                callback();
            }
            for (int k = 0; k < 200 && times.size() < arrived.size(); ++k) callback();
            if (times.size() != arrived.size()) { bad = std::string("perf (") + what + "): " + std::to_string(times.size()) + " of " + std::to_string(arrived.size()) + " messages given"; return false; }
            double lo = 1e18, hi = -1e18;
            for (size_t k = 0; k < arrived.size(); ++k) { const double w = times[k] - arrived[k]; if (w < lo) lo = w; if (w > hi) hi = w; }
            if (hi - lo >= bc || lo < want - 0.5) {
                bad = std::string("perf (") + what + "): a message sounded " + std::to_string(static_cast<long>(lo)) + " to " + std::to_string(static_cast<long>(hi)) + " frames of 44,100 Hz after it arrived (want " + std::to_string(static_cast<long>(want)) + ", within one engine block of " + std::to_string(static_cast<long>(bc)) + ")";
                return false;
            }
            return true;
        };
        // (project decision): "Exact note timing" is on by default; off is the path from
        // before an earlier change: a message without a fixed delay gets no due mark and is given at the start of the next callback's sound
        {
            const FmRow* er = find_row(kFmExactTiming);
            if (!er || er->def != 1 || er->kind != 0) { bad = "perf (exact timing): the setting is missing or not on by default"; break; }
            put_setting(kFmExactTiming, 0);
            if (exact_timing_.load() != 0) { bad = "perf (exact timing off): the setting did not take"; break; }
            log.clear(); times.clear();
            std::vector<double> starts;
            for (int k = 0; k < 24 && bad.empty(); ++k) {
                test_now_ = wall + (k % 4) * bc + bc / 2.0;   // between this callback and the next, as in (A)
                const uint8_t m[3] = { 0x90, 61, static_cast<uint8_t>((k & 1) ? 0 : 100) };
                fm_deliver(m, 3);
                { std::lock_guard<std::mutex> g(lock_); if (last_due_ != 0) bad = "perf (exact timing off): a message without a fixed delay got a due time"; }
                starts.push_back(vclock_);   // the sound clock the next callback starts from
                callback();
            }
            if (!bad.empty()) break;
            if (times.size() != starts.size()) { bad = "perf (exact timing off): " + std::to_string(times.size()) + " of " + std::to_string(starts.size()) + " messages given"; break; }
            for (size_t k = 0; k < starts.size() && bad.empty(); ++k) {
                const double off = times[k] - starts[k];
                if (off > 0.5 || off < -0.5) bad = "perf (exact timing off): message " + std::to_string(k) + " sounded " + std::to_string(static_cast<long>(off)) + " frames after its callback's start (want 0, the old behaviour)";
            }
            if (!bad.empty()) break;
            put_setting(kFmExactTiming, 1);   // on (the default): the checks below
            if (exact_timing_.load() != 1) { bad = "perf (exact timing on): the setting did not take"; break; }
        }
        if (!timing(24, ahead, "sound buffer longer than the delay")) break;
        const int longer_ms = static_cast<int>((ahead + cbc) * 1000.0 / kClockHz) + 20;   // a fixed delay longer than the lead
        put_setting(kFmDelayMs, longer_ms);
        if (!timing(24, longer_ms * kClockHz / 1000.0, "fixed delay longer than the buffer")) break;
        // (B) the delay moved up and down quickly while notes play
        log.clear(); times.clear();
        const uint64_t l0 = late_skipped_.load(), d0 = dropped_count();
        std::vector<uint32_t> sent;
        for (int k = 0; k < 40; ++k) {
            const uint8_t key = static_cast<uint8_t>(48 + k % 24);
            put_setting(kFmDelayMs, 300);
            test_now_ = wall + bc;
            const uint8_t on[3] = { 0x90, key, 100 };
            fm_deliver(on, 3);
            put_setting(kFmDelayMs, 0);
            test_now_ = wall + 2.0 * bc;
            const uint8_t off[3] = { 0x80, key, 0 };
            fm_deliver(off, 3);
            sent.push_back(0x90u << 16 | key << 8 | 100u);
            sent.push_back(0x80u << 16 | key << 8);
            callback();
        }
        for (int k = 0; k < 2000 && log.size() < sent.size(); ++k) callback();
        if (log != sent || late_skipped_.load() != l0 || dropped_count() != d0) {
            bad = "perf (delay moved): " + std::to_string(log.size()) + " of " + std::to_string(sent.size()) + " given" + (log.size() == sent.size() && log != sent ? " out of order" : "") + ", " + std::to_string(late_skipped_.load() - l0) + " skipped as too late";
            break;
        }
        // (C) no sound card lead (the self-test's own clock): a message with no delay behind a delayed one waits for it and is not late
        test_wall_ = -1; test_now_ = -1;
        log.clear();
        test_pump(cb);
        put_setting(kFmDelayMs, 300);
        { const uint8_t on[3] = { 0x91, 70, 100 }; test_now_ = vclock_; fm_deliver(on, 3); }
        put_setting(kFmDelayMs, 0);
        test_now_ = -1;
        { const uint8_t off[3] = { 0x81, 70, 0 }; fm_deliver(off, 3); }
        const uint64_t l1 = late_skipped_.load();
        for (int k = 0; k < 2000 && log.size() < 2; ++k) test_pump(cb);
        if (log.size() != 2 || log[1] != (0x81u << 16 | 70u << 8) || late_skipped_.load() != l1) { bad = "perf (no lead): the note-off behind a delayed note-on was " + std::string(late_skipped_.load() != l1 ? "skipped as too late" : "not given in order"); break; }
        // (D) a message due at the very time of the due mark just before it writes no mark of its own, and a new list
        // (full one moved on, or the sound thread took the list) always starts with its own due mark
        {
            auto count_marks = [&](size_t& msgs) {   // under lock_: due marks and messages in the list being written
                size_t i = 0, marks = 0; msgs = 0;
                while (i + 2 <= pending_.size()) {
                    const size_t len = pending_[i] | (static_cast<size_t>(pending_[i + 1]) << 8);
                    if (len == 0 && i + 3 <= pending_.size()) { const uint8_t kind = pending_[i + 2]; if (kind == kDueMark) ++marks; i += mark_size(kind); }
                    else { ++msgs; i += 2 + len; }
                }
                return marks;
            };
            auto starts_with_due_mark = [&]() { return pending_.size() >= 3 && pending_[0] == 0 && pending_[1] == 0 && pending_[2] == kDueMark; };
            const double D = 1.0e12;   // far in the future: nothing is given, the list is only written
            const uint8_t m[3] = { 0x90, 62, 100 };
            size_t msgs0 = 0, msgs1 = 0;
            push_entry(m, 3, false, D);   // writes the list's first mark
            { std::lock_guard<std::mutex> g(lock_); if (!starts_with_due_mark() && count_marks(msgs0) == 0) bad = "perf (shared due mark): a message with a due time wrote no due mark"; }
            if (!bad.empty()) break;
            size_t marks0; { std::lock_guard<std::mutex> g(lock_); marks0 = count_marks(msgs0); }
            for (int k = 0; k < 9; ++k) push_entry(m, 3, false, D);
            { std::lock_guard<std::mutex> g(lock_);
              const size_t marks1 = count_marks(msgs1);
              if (marks1 != marks0 || msgs1 != msgs0 + 9) bad = "perf (shared due mark): 9 more messages due at the same time wrote " + std::to_string(marks1 - marks0) + " more due marks (want 0) and " + std::to_string(msgs1 - msgs0) + " messages (want 9)"; }
            if (!bad.empty()) break;
            push_entry(m, 3, false, D + 5.0);
            { std::lock_guard<std::mutex> g(lock_);
              if (count_marks(msgs1) != marks0 + 1) bad = "perf (shared due mark): a message due at a later time did not write its own due mark"; }
            if (!bad.empty()) break;
            // a full list moves on: the list that follows starts with its own mark although the time is the same
            size_t full0; { std::lock_guard<std::mutex> g(lock_); full0 = full_.size(); }
            std::vector<uint8_t> fill_msg(lighter > 1 ? 1000u : 3u, 0);   // P21-386FRZ3: the list-fill below needs a full 256 KB list: 52,000 messages of 3 bytes cost minutes on the 386, 270 of 1,000 bytes the same list
            fill_msg[0] = 0x90; fill_msg[1] = 62; fill_msg[2] = 100;
            const size_t fill_len = fill_msg.size();
            for (int k = 0; k < 200000 && bad.empty(); ++k) {
                push_entry(fill_msg.data(), fill_len, false, D + 5.0);   // P21-386FRZ3: a longer message on a slow PC: the same list fills with fewer pushes
                std::lock_guard<std::mutex> g(lock_);
                if (full_.size() > full0) {
                    if (!starts_with_due_mark()) bad = "perf (shared due mark): a new list (the full one moved on) does not start with its own due mark";
                    break;
                }
                if (k == 199999) bad = "perf (shared due mark): the list never filled (self-test could not reach a new list)";
            }
            if (!bad.empty()) break;
            fm_discard_queued();   // drops the unfinished test messages
            push_entry(m, 3, false, D + 5.0);   // after a discard the list is empty: its first message writes its own mark again
            { std::lock_guard<std::mutex> g(lock_); if (count_marks(msgs1) != 1) bad = "perf (shared due mark): after a discard the new list (a panic mark, then the message) does not hold its own due mark"; }
            if (!bad.empty()) break;
            {   // a panic mark ends the sharing too: the message after it writes its own mark
                const uint8_t pn[3] = { 0xB0, 123, 0 };
                size_t mk0 = 0, mk1 = 0, ms = 0;
                { std::lock_guard<std::mutex> g(lock_); mk0 = count_marks(ms); }
                push_entry(pn, 3, true, 0.0);
                push_entry(m, 3, false, D + 5.0);
                { std::lock_guard<std::mutex> g(lock_); mk1 = count_marks(ms); }
                if (mk1 != mk0 + 1) bad = "perf (shared due mark): the message after a panic mark wrote " + std::to_string(mk1 - mk0) + " due marks (want 1)";
                if (!bad.empty()) break;
            }
            fm_discard_queued();
            // the sound thread took the list: the next message, due at the same time, starts the new list with its own mark
            for (int round = 0; round < 2 && bad.empty(); ++round) {
                log.clear(); times.clear();
                test_now_ = wall + bc / 2.0;
                const uint8_t a[3] = { 0x90, 63, 100 };
                fm_deliver(a, 3);
                for (int k = 0; k < 200 && times.empty(); ++k) callback();
                if (times.empty()) { bad = "perf (shared due mark): a message was not given"; break; }
                fm_deliver(a, 3);   // same arrival time, same due time as the message the sound thread just took
                std::lock_guard<std::mutex> g(lock_);
                if (!starts_with_due_mark()) bad = "perf (shared due mark): the list started after the sound thread took the old one does not begin with its own due mark";
            }
            test_now_ = -1;
            if (!bad.empty()) break;
        }
        // (E) a message given in a later callback than the due mark before it (the walk stopped after the mark) is judged
        // with that later callback's lead, not the one the mark was read with (render recomputes cur_stamp_ at its start). Callback 1 reads
        // the mark with a large lead; callback 2 has none. On time then; with the first callback's lead it would look late and be skipped.
        {
            fm_discard_queued();
            test_wall_ = 1.0e6; test_now_ = -1;
            test_pump(blk);   // the sound clock is at the wall clock or ahead; the late cut-off is set
            const double A = test_wall_ - late_cut_;   // the allowance plus a block (late_cut_ = wall - A)
            if (late_cut_ <= 0 || A <= bc) { bad = "perf (stamp recompute): the late cut-off is not set in this mode"; break; }
            const double V = vclock_;
            const double L1 = A + 4.0 * bc;
            log.clear(); times.clear();
            const uint64_t ls0 = late_skipped_.load();
            const uint8_t m[3] = { 0x90, 64, 100 };
            push_entry(m, 3, false, V);
            push_entry(m, 3, false, V);   // shares the due mark
            test_entry_cap_ = 1;          // one entry per callback: the mark, then each message
            test_wall_ = V - L1; test_pump(blk);   // callback 1: reads the mark, lead L1
            test_wall_ = V + bc; test_pump(blk);  // callback 2: no lead; the first message is given here
            const size_t after2 = log.size();
            test_wall_ = V + 2.0 * bc; test_pump(blk);
            test_entry_cap_ = 0;
            if (after2 != 1 || log.size() != 2 || late_skipped_.load() != ls0)
                bad = "perf (stamp recompute): messages after a shared due mark, given in a later callback, were judged with the earlier callback's lead (" + std::to_string(log.size()) + " of 2 given, " + std::to_string(late_skipped_.load() - ls0) + " skipped as late)";
            if (!bad.empty()) break;
        }
    } while (false);
    test_log_ = nullptr;
    test_times_ = nullptr;
    test_wall_ = -1;
    test_now_ = -1;
    test_queued_ = -1;
    test_tid_ = 0;
    put_setting(kFmDelayMs, keep_delay);
    put_setting(kFmExactTiming, keep_exact);   //
    test_close();
    // the sender's cheap clock (due marks of real sends) is the real clock within one sample and never goes back
    // the decision on made-up processors (each row names what it stands for)
    if (bad.empty()) {
        struct Row { bool cpuid; unsigned leaf, edx; bool want; const char* what; };
        const Row rows[] = {
            { true, 0x80000008u, 0x100u, true, "invariant counter (CPUID, leaf 0x80000007 there, EDX bit 8 set)" },
            { true, 0x80000007u, 0x100u, true, "invariant counter, 0x80000007 the highest leaf" },
            { true, 0x80000008u, 0x000u, false, "EDX bit 8 clear (counter stops in deep sleep or changes with SpeedStep)" },
            { true, 0x80000008u, 0xFFFFFEFFu, false, "every EDX bit but bit 8 set" },
            { true, 0x80000006u, 0x100u, false, "leaf 0x80000007 does not exist (older processor), even with a stray bit 8" },
            { true, 0u, 0x100u, false, "no extended leaves at all" },
            { false, 0x80000008u, 0x100u, false, "no CPUID (386, early 486), even with stray values" },
        };
        for (const Row& r : rows)
            if (cheap_clock_decide(r.cpuid, r.leaf, r.edx) != r.want) { bad = std::string("perf (cheap clock decision): wrong for ") + r.what; break; }
    }
    // what the program uses is what this processor says (a fresh question, not the cached answer)
    if (bad.empty() && cheap_clock_usable() != cheap_clock_probe()) bad = "perf (cheap clock decision): the cached answer differs from asking this processor again";
    // both ways: the cycle counter (where the processor's is invariant) and the plain clock (forced, as on older processors)
    for (int pass = 0; pass < 2 && bad.empty(); ++pass) {
        test_cheap_off_ = pass == 1;
        const std::string way = pass == 1 ? " (plain clock)" : cheap_clock_usable() ? " (cycle counter)" : " (plain clock: no invariant cycle counter)";
        double prev = 0;
        // P21-386PERF2: the loop below reads the clock 3 times per round, 1.2 million reads in both ways. On the 386 (no maths chip) a
        // read costs about 0.1 ms (the FM386 bench), so this loop alone was about 200 of perf's 231 s. `lighter` > 1 (a slow PC's
        // in-app self-test) runs 1/lighter of the rounds; every round makes the same two checks (never goes back; within one frame).
        const int rounds = lighter > 1 ? 200000 / static_cast<int>(lighter) : 200000;
        for (int i = 0; i < rounds && bad.empty(); ++i) {
            const double before = now_frames();
            const double c = now_frames_cheap();
            const double after = now_frames();
            if (c < prev) bad = "perf (cheap clock" + way + "): went back by " + std::to_string(prev - c) + " frames";
            else if (c > after || before - c > 1.0) bad = "perf (cheap clock" + way + "): " + std::to_string(before - c) + " frames behind the clock (at most 1)";
            prev = c;
        }
    }
    test_cheap_off_ = false;
    return bad;
}

// ------------------------------------------------------------------------------------------------ shared pieces
const std::vector<FmSoundChoice>& fm_sound_choices()
{
    static std::vector<FmSoundChoice> list;
    if (!list.empty()) return list;
    const std::vector<FmRow>& rows = fm_rows();
    const uint16_t order[2] = { 0x0C04, kFmPartBank };   // General MIDI sounds first, then the sounds when General MIDI is off
    for (int k = 0; k < 2; ++k) {
        const FmRow* r = find_row(order[k]);
        if (!r) continue;
        for (size_t i = 0; i < r->opts.size(); ++i) {
            FmSoundChoice c;
            c.gm_mode = k == 0 ? 1 : 0;
            c.row = r->id;
            c.value = r->opts[i].first;
            c.label = r->opts[i].second;
            list.push_back(c);
        }
    }
    (void)rows;
    return list;
}

// The probe of the move (synths/win-integrated/tests/fm_port_wav_probe.cpp) does the same, so its hashes and midibn-fm-port-wav-test's
// are equal on every platform.
std::vector<int16_t> FmCore::offline_render(const std::vector<FmTimedMessage>& events, uint64_t frames, uint32_t chunk)
{
    std::vector<int16_t> pcm;
    if (chunk == 0 || !test_open()) return pcm;
    test_queued_ = 0;   // the self-test's virtual clock: nothing depends on the PC's speed
    uint64_t at = 0;
    size_t k = 0;
    while (at < frames) {
        while (k < events.size() && events[k].frame <= at) {
            if (!events[k].bytes.empty()) (void)fm_deliver(events[k].bytes.data(), events[k].bytes.size());
            ++k;
        }
        uint64_t next = k < events.size() ? events[k].frame : frames;
        if (next > frames) next = frames;
        uint32_t n = static_cast<uint32_t>(next - at);
        if (n > chunk) n = chunk;
        const size_t base = pcm.size();
        pcm.resize(base + 2u * n);
        render(pcm.data() + base, n);
        at += n;
    }
    test_close();
    test_queued_ = -1;
    return pcm;
}

} // namespace synths
} // namespace midibn
