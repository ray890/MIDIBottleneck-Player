// SFZ -> SF2 image. What is kept, approximated and left out: sfz_to_sf2.h. Written from the SFZ format's public
// opcode descriptions (sfzformat.com) and the SoundFont 2.01 specification; no third-party code.
#include "sfz_to_sf2.h"
#include "sf2_to_dls.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>

// FLAC samples are decoded with dr_flac (David Reid, public domain / MIT-0; v2/third_party/dr_libs/README.md), kept
// unchanged. No SIMD and no CPUID (DR_FLAC_NO_SIMD): the 32-bit builds for processors without SSE2 (XP-ia32, 9x, 386) must
// not carry SSE code, and decoding a sample at load time does not need it. Memory only: no stdio, no Ogg.
#define DR_FLAC_NO_SIMD
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_IMPLEMENTATION
#define DRFLAC_ASSERT(expression) ((void)0)   // no assert(): its msvcrt import (_assert) is not proven on Windows 95 (check-package-9x); input is validated by the checks below and the damaged-file tests
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>   // the XP toolset (v141_xp) declares __lzcnt here only; dr_flac compiles its lzcnt path but, with no CPUID, never runs it
#endif
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../../../third_party/dr_libs/dr_flac.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace midibn {
namespace sfz {
namespace {

typedef std::map<std::string, std::string> Opcodes;
const size_t kIgnoredNames = 16;

// SF2 generator numbers (SoundFont 2.01 section 8.1.2).
enum {
    G_startAddrsOffset = 0, G_endAddrsOffset = 1, G_startloopAddrsOffset = 2, G_endloopAddrsOffset = 3, G_startAddrsCoarse = 4,
    G_modEnvToPitch = 7, G_initialFilterFc = 8, G_initialFilterQ = 9, G_modEnvToFilterFc = 11, G_endAddrsCoarse = 12,
    G_pan = 17, G_delayModEnv = 25, G_attackModEnv = 26, G_holdModEnv = 27, G_decayModEnv = 28, G_sustainModEnv = 29,
    G_releaseModEnv = 30, G_delayVolEnv = 33, G_attackVolEnv = 34, G_holdVolEnv = 35, G_decayVolEnv = 36, G_sustainVolEnv = 37,
    G_releaseVolEnv = 38, G_instrument = 41, G_keyRange = 43, G_velRange = 44, G_startloopAddrsCoarse = 45,
    G_initialAttenuation = 48, G_endloopAddrsCoarse = 50, G_coarseTune = 51, G_fineTune = 52, G_sampleID = 53,
    G_sampleModes = 54, G_scaleTuning = 56, G_exclusiveClass = 57, G_overridingRootKey = 58
};

// ASCII-only character tests, own code: the 95/98 package check (check-package-9x) does not accept msvcrt's isspace, isalnum and
// tolower (not proven present on Windows 95). SFZ text is ASCII; same results as the "C" locale functions for every byte.
int ascii_space(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int ascii_alnum(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int ascii_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c; }

std::string lower(std::string s) { for (char& c : s) c = static_cast<char>(ascii_lower(static_cast<unsigned char>(c))); return s; }
std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && ascii_space(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && ascii_space(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
bool is_name_char(char c) { return ascii_alnum(static_cast<unsigned char>(c)) || c == '_'; }

// A number, or a note name (c4 = 60, c#4 / db4 = 61, from c-1 = 0). False when neither.
bool parse_note(const std::string& v0, int& out)
{
    const std::string v = lower(trim(v0));
    if (v.empty()) return false;
    char* e = nullptr;
    const long n = std::strtol(v.c_str(), &e, 10);
    if (e && *e == 0) { out = static_cast<int>(std::max(-1000L, std::min(1000L, n))); return true; }   // huge numbers stay sane
    static const int pc[7] = {9, 11, 0, 2, 4, 5, 7};   // a b c d e f g
    if (v[0] < 'a' || v[0] > 'g') return false;
    int note = pc[v[0] - 'a'];
    size_t i = 1;
    if (i < v.size() && v[i] == '#') { note++; i++; } else if (i < v.size() && v[i] == 'b' && i + 1 < v.size()) { note--; i++; }
    const long oct = std::strtol(v.c_str() + i, &e, 10);
    if (!e || *e != 0 || i == v.size() || oct < -2 || oct > 10) return false;   // no overflow on c999999999999
    out = static_cast<int>((oct + 1) * 12 + note);
    return true;
}
bool parse_num(const std::string& v, double& out)
{
    std::string t = trim(v);
    const size_t dot = t.find('.');
    if (dot != std::string::npos) {   // strtod wants the decimal sign of the program's language (GTK sets it), SFZ always a point
        char one[16] = {};
        std::snprintf(one, sizeof one, "%.1f", 1.5);
        const std::string sign(one + 1, std::strlen(one) > 2 ? std::strlen(one) - 2 : 0);
        if (!sign.empty() && sign != ".") t.replace(dot, 1, sign);
    }
    char* e = nullptr;
    out = std::strtod(t.c_str(), &e);
    return !t.empty() && e && *e == 0 && std::isfinite(out);
}
int clampi(double v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : static_cast<int>(std::lround(v)); }
int timecents(double seconds) { return seconds <= 0.001 ? -12000 : clampi(1200.0 * std::log2(seconds), -12000, 8000); }

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }

// ---- text: comments, #define, #include, headers and opcodes ------------------------------------------------------------

struct Parser {
    const ReadFileFn& read;
    std::string base;   // folder of the .sfz file, with a trailing '/', or empty
    // by length, the longest first, then by name: a long list of names is no longer gone through one by one.
    std::map<size_t, std::map<std::string, std::string>, std::greater<size_t>> defines;
    uint64_t define_names = 0;
    size_t total_text = 0;
    std::string error;                  // set when the instrument is refused: a file that cannot be read, or a limit (sfz_to_sf2.h)
    uint64_t define_text = 0, define_work = 0, includes = 0;
    // Events in file order: a header ("<region>") or an opcode.
    struct Item { bool header; std::string a, b; };
    std::vector<Item> items;

    explicit Parser(const ReadFileFn& r) : read(r) {}

    bool define_work_ok()   //
    {
        define_work += defines.size() + 1;
        if (define_work > max_define_work(total_text)) error = "The SFZ instrument has far too many $names to replace, so it is not loaded.";
        return error.empty();
    }

    // Sets `error` when a limit is passed.
    std::string substitute(const std::string& line)
    {
        if (line.find('$') == std::string::npos) return line;
        std::string out;
        for (size_t i = 0; i < line.size();) {
            bool done = false;
            if (line[i] == '$') {
                if (!define_work_ok()) return std::string();
                for (const auto& same_length : defines) {
                    if (same_length.first > line.size() - i) continue;
                    const auto d = same_length.second.find(line.substr(i, same_length.first));
                    if (d != same_length.second.end()) {
                        define_text += d->second.size();
                        if (define_text > max_define_text(total_text)) { error = "The SFZ instrument's #define lines unfold into far too much text, so it is not loaded."; return std::string(); }
                        out += d->second; i += d->first.size(); done = true; break;
                    }
                }
            }
            if (!done) out += line[i++];
        }
        return out;
    }

    void tokenize(const std::string& line)
    {
        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && ascii_space(static_cast<unsigned char>(line[i]))) ++i;
            if (i >= line.size()) break;
            if (line[i] == '<') {
                const size_t e = line.find('>', i);
                if (e == std::string::npos) return;
                items.push_back({true, lower(line.substr(i + 1, e - i - 1)), std::string()});
                i = e + 1;
                continue;
            }
            size_t n = i;
            while (n < line.size() && is_name_char(line[n])) ++n;
            if (n == i || n >= line.size() || line[n] != '=') {   // not an opcode: skip this word
                while (i < line.size() && !ascii_space(static_cast<unsigned char>(line[i]))) ++i;
                continue;
            }
            const std::string name = lower(line.substr(i, n - i));
            // The value runs to the next "name=" word, the next header or the end of the line, so sample paths may hold spaces.
            size_t v = n + 1, end = v;
            while (end < line.size()) {
                if (line[end] == '<') break;
                if (ascii_space(static_cast<unsigned char>(line[end]))) {
                    size_t k = end;
                    while (k < line.size() && ascii_space(static_cast<unsigned char>(line[k]))) ++k;
                    size_t m = k;
                    while (m < line.size() && is_name_char(line[m])) ++m;
                    if (k == line.size() || line[k] == '<' || (m > k && m < line.size() && line[m] == '=')) break;
                    end = k;   // the other spaces of this run lead to the same word; looking again for each took endless time
                    continue;
                }
                ++end;
            }
            items.push_back({false, name, trim(line.substr(v, end - v))});
            i = end;
        }
    }

    bool add_text(const std::string& text, int depth)
    {
        total_text += text.size();
        if (total_text > kMaxTextBytes) { error = "The SFZ instrument's text is too large."; return false; }
        bool in_block = false;
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t nl = text.find('\n', pos);
            if (nl == std::string::npos) nl = text.size();
            std::string raw = text.substr(pos, nl - pos), line;
            pos = nl + 1;
            for (size_t i = 0; i < raw.size(); ++i) {   // comments: // to the end of the line, and /* ... */
                if (in_block) { if (raw.compare(i, 2, "*/") == 0) { in_block = false; ++i; } continue; }
                if (raw.compare(i, 2, "/*") == 0) { in_block = true; ++i; continue; }
                if (raw.compare(i, 2, "//") == 0) break;
                line += raw[i] == '\r' ? ' ' : raw[i];
            }
            const std::string t = trim(line);
            if (t.compare(0, 7, "#define") == 0) {
                const std::string rest = trim(t.substr(7));
                size_t sp = 0;
                while (sp < rest.size() && !ascii_space(static_cast<unsigned char>(rest[sp]))) ++sp;
                const std::string name = rest.substr(0, sp), value = trim(rest.substr(sp));
                if (name.size() > 1 && name[0] == '$') {
                    if (name.size() > kMaxDefineName) { error = "The SFZ instrument has a #define name of more than 256 characters, so it is not loaded."; return false; }
                    const auto put = defines[name.size()].emplace(name, value);
                    if (put.second) ++define_names; else put.first->second = value;
                }
                continue;
            }
            if (t.compare(0, 8, "#include") == 0) {
                const std::string rest = substitute(trim(t.substr(8)));
                if (!error.empty()) return false;
                const size_t q0 = rest.find('"'), q1 = q0 == std::string::npos ? q0 : rest.find('"', q0 + 1);
                if (q1 == std::string::npos) continue;
                if (++includes > kMaxIncludes) { error = "The SFZ instrument includes more than 4,096 files, so it is not loaded."; return false; }
                if (depth >= 8) { error = "The SFZ instrument's #include files are nested too deeply."; return false; }
                std::vector<uint8_t> inc; std::string e;
                const std::string path = join(rest.substr(q0 + 1, q1 - q0 - 1));
                if (path.size() > kMaxPath) { error = "The SFZ instrument includes a file whose name is far too long."; return false; }
                if (!read(path, inc, e)) { error = "The SFZ instrument includes a file that could not be read (" + path + "). " + e; return false; }
                if (!add_text(std::string(inc.begin(), inc.end()), depth + 1)) return false;
                continue;
            }
            tokenize(substitute(line));
            if (!error.empty()) return false;
        }
        return true;
    }

    std::string join(std::string rel) const
    {
        std::replace(rel.begin(), rel.end(), '\\', '/');
        const bool absolute = (!rel.empty() && rel[0] == '/') || (rel.size() > 1 && rel[1] == ':');
        return absolute ? rel : base + rel;
    }
};

// ---- WAV ----------------------------------------------------------------------------------------------------------------

} // namespace

bool read_wav(const std::vector<uint8_t>& f, Wave& out, std::string& error)
{
    out = Wave();
    if (f.size() < 12 || std::memcmp(f.data(), "RIFF", 4) != 0 || std::memcmp(f.data() + 8, "WAVE", 4) != 0) {
        error = "it is not a WAV file"; return false;
    }
    // added up in 64 bits. A WAV written to a pipe says 0xFFFFFFFF for its length; 8 more wrapped round to 7 in 32-bit programs
    // and the file was refused as having no sample data.
    const size_t end = static_cast<size_t>(std::min<uint64_t>(f.size(), 8 + static_cast<uint64_t>(rd32(f.data() + 4))));
    const uint8_t* fmt = nullptr; uint32_t fmt_size = 0;
    const uint8_t* data = nullptr; uint32_t data_size = 0;
    for (size_t p = 12; p + 8 <= end;) {
        const uint32_t size = rd32(f.data() + p + 4);
        const uint8_t* body = f.data() + p + 8;
        const size_t avail = end - (p + 8);
        const uint32_t have = static_cast<uint32_t>(std::min<size_t>(size, avail));
        if (std::memcmp(f.data() + p, "fmt ", 4) == 0) { fmt = body; fmt_size = have; }
        else if (std::memcmp(f.data() + p, "data", 4) == 0) { data = body; data_size = have; }
        else if (std::memcmp(f.data() + p, "smpl", 4) == 0 && have >= 36) {
            const uint32_t unity = rd32(body + 12), loops = rd32(body + 28);
            if (unity <= 127) out.root_key = static_cast<int>(unity);
            if (loops >= 1 && have >= 36 + 24) {
                out.has_loop = true; out.loop_start = rd32(body + 36 + 8); out.loop_end = rd32(body + 36 + 12);
            }
        }
        if (size > avail) break;
        p += 8 + static_cast<size_t>(size) + (size & 1);
    }
    if (!fmt || fmt_size < 16 || !data) { error = "the WAV file has no format or no sample data"; return false; }
    uint16_t format = rd16(fmt);
    const uint16_t channels = rd16(fmt + 2), bits = rd16(fmt + 14), align = rd16(fmt + 12);
    const uint32_t rate = rd32(fmt + 4);
    if (format == 0xFFFE && fmt_size >= 26) format = rd16(fmt + 24);   // WAVE_FORMAT_EXTENSIBLE: the sub-format's first two bytes
    const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    const bool flt = format == 3 && (bits == 32 || bits == 64);
    if (!pcm && !flt) { error = "the WAV file's sample format is not supported (only 8-, 16-, 24- and 32-bit PCM or 32- and 64-bit float)"; return false; }
    if (channels < 1 || channels > 2) { error = "the WAV file has more than two channels"; return false; }
    if (rate < 400 || rate > 384000) { error = "the WAV file's sample rate is out of range"; return false; }
    const uint32_t bps = bits / 8;
    if (align != bps * channels) { error = "the WAV file's block size does not match its format"; return false; }
    const uint32_t frames = data_size / align;
    out.rate = rate; out.channels = channels; out.frames = frames;
    out.pcm.resize(static_cast<size_t>(frames) * channels);
    for (size_t i = 0; i < out.pcm.size(); ++i) {
        const uint8_t* s = data + i * bps;
        int32_t v = 0;
        if (flt) {
            double d;
            if (bits == 32) { float x; std::memcpy(&x, s, 4); d = x; } else std::memcpy(&d, s, 8);
            v = std::isfinite(d) ? clampi(d * 32768.0, -32768, 32767) : 0;
        } else if (bits == 8) v = (static_cast<int>(s[0]) - 128) << 8;
        else if (bits == 16) v = static_cast<int16_t>(rd16(s));
        else if (bits == 24) v = static_cast<int16_t>(rd16(s + 1));   // the top 16 bits (truncated; the engine plays 16-bit)
        else v = static_cast<int16_t>(rd16(s + 2));
        out.pcm[i] = static_cast<int16_t>(v);
    }
    if (out.has_loop && (out.loop_end >= frames || out.loop_start >= out.loop_end)) out.has_loop = false;
    return true;
}

// one FLAC file into the same 16-bit form as read_wav. The decoder gives each sample as a 32-bit number with the
// file's own bit depth shifted up to the top, so the top 16 bits are exactly what read_wav keeps of a WAV of the same depth
// (8-bit: the signed value times 256; 24- and 32-bit: truncated, not rounded). FLAC has no loop points, so has_loop stays false
// and the SFZ's loop_start / loop_end (or loop_mode) decide, as for a WAV with no 'smpl' chunk.
bool read_flac(const std::vector<uint8_t>& f, Wave& out, std::string& error)
{
    out = Wave();
    if (f.size() < 4 || std::memcmp(f.data(), "fLaC", 4) != 0) { error = "it is not a FLAC file"; return false; }
    drflac* fl = drflac_open_memory(f.data(), f.size(), nullptr);
    if (!fl) { error = "the FLAC file could not be opened (damaged or not a FLAC stream)"; return false; }
    struct Closer { drflac* p; ~Closer() { drflac_close(p); } } closer = { fl };
    const uint32_t channels = fl->channels, rate = fl->sampleRate;
    if (channels < 1 || channels > 2) { error = "the FLAC file has more than two channels"; return false; }
    if (rate < 400 || rate > 384000) { error = "the FLAC file's sample rate is out of range"; return false; }
    const uint64_t declared = fl->totalPCMFrameCount;   // 0 when the file does not say
    if (declared * channels * 2 > kMaxSampleBytes) { error = "the FLAC file is too large (more than 192 MB of 16-bit sound)"; return false; }
    const uint64_t cap = kMaxSampleBytes / 2 / channels;   // frames, when the length is not declared
    std::vector<int32_t> chunk(4096u * channels);
    out.rate = rate; out.channels = channels;
    uint64_t frames = 0;
    for (;;) {
        if (declared && frames >= declared) break;
        if (frames >= cap) { error = "the FLAC file is too large (more than 192 MB of 16-bit sound)"; return false; }
        const drflac_uint64 want = declared ? std::min<uint64_t>(4096, declared - frames) : 4096;
        const drflac_uint64 got = drflac_read_pcm_frames_s32(fl, want, chunk.data());
        if (got == 0) break;
        for (size_t i = 0; i < static_cast<size_t>(got) * channels; ++i) out.pcm.push_back(static_cast<int16_t>(chunk[i] >> 16));
        frames += got;
    }
    if (frames == 0) { error = "the FLAC file has no sample data"; return false; }
    out.frames = static_cast<uint32_t>(frames);
    return true;
}

namespace {

// ---- SF2 writing ----------------------------------------------------------------------------------------------------------

struct Riff {
    std::vector<uint8_t> b;
    void u16(uint32_t v) { b.push_back(v & 255); b.push_back((v >> 8) & 255); }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((v >> (8 * i)) & 255); }
    void id(const char* s) { b.insert(b.end(), s, s + 4); }
    void name20(const std::string& s) { for (size_t i = 0; i < 20; ++i) b.push_back(i < s.size() && i < 19 ? static_cast<uint8_t>(s[i]) : 0); }
    size_t open(const char* ck) { id(ck); u32(0); return b.size(); }
    void close(size_t at) { const uint32_t n = static_cast<uint32_t>(b.size() - at); for (int i = 0; i < 4; ++i) b[at - 4 + i] = (n >> (8 * i)) & 255; if (n & 1) b.push_back(0); }
};

struct Gen { uint16_t op; int16_t amount; };
struct ZoneOut { std::vector<Gen> gens; };   // keyRange first, velRange second, sampleID last (SF2 order rules)
struct SampleOut { std::string name; uint32_t start, end, loop_start, loop_end, rate; uint8_t root; uint16_t link, type; };

uint16_t range16(int lo, int hi) { return static_cast<uint16_t>((lo & 255) | ((hi & 255) << 8)); }

void remember_ignored(ConvertStats& st, const std::string& name)
{
    if (st.ignored_names.size() < kIgnoredNames && std::find(st.ignored_names.begin(), st.ignored_names.end(), name) == st.ignored_names.end())
        st.ignored_names.push_back(name);
}

void ignore(ConvertStats& st, const std::string& name)
{
    st.opcodes_ignored++;
    remember_ignored(st, name);
}

// Opcodes read by the translation below (others are counted as ignored). Aliases from SFZ version 1 are accepted too.
const char* const kKnown[] = {
    "sample", "key", "lokey", "hikey", "lovel", "hivel", "pitch_keycenter", "tune", "pitch", "transpose", "pitch_keytrack",
    "volume", "gain", "amplitude", "group_volume", "master_volume", "global_volume", "pan", "offset", "end", "loop_mode",
    "loopmode", "loop_start", "loopstart", "loop_end", "loopend", "ampeg_delay", "ampeg_attack", "ampeg_hold", "ampeg_decay",
    "ampeg_sustain", "ampeg_release", "fil_type", "filtype", "cutoff", "resonance", "fileg_delay", "fileg_attack", "fileg_hold",
    "fileg_decay", "fileg_sustain", "fileg_release", "fileg_depth", "pitcheg_delay", "pitcheg_attack", "pitcheg_hold",
    "pitcheg_decay", "pitcheg_sustain", "pitcheg_release", "pitcheg_depth", "group", "off_by", "trigger", "seq_length",
    "seq_position", "lorand", "hirand", "sw_last", "sw_default", "sw_lokey", "sw_hikey", "default_path"};

// The SF2 image counts its settings with 16 bits. Every sound has at least four, so this limits the sounds (to 16,383) as well.
const uint64_t kMaxSettings = 65535;
const char* const kTooManySettings = "The SFZ instrument has more sounds or settings than an SF2 image can hold.";

bool known(const std::string& n)
{
    for (const char* k : kKnown) if (n == k) return true;
    return false;
}

// a region's opcodes: its own, then those of the levels it inherits from, the nearest first.
struct Layers {
    const Opcodes* level[4];
    Layers(const Opcodes* region, const Opcodes* group, const Opcodes* master, const Opcodes* global) { level[0] = region; level[1] = group; level[2] = master; level[3] = global; }
    const std::string* find(const std::string& name) const
    {
        for (const Opcodes* o : level) { const auto it = o->find(name); if (it != o->end()) return &it->second; }
        return nullptr;
    }
};

const std::string* get(const Layers& o, const char* a, const char* b = nullptr)
{
    const std::string* v = o.find(a);
    return v || !b ? v : o.find(b);
}
double num(const Layers& o, const char* a, double def, const char* b = nullptr)
{
    const std::string* v = get(o, a, b);
    double d;
    return v && parse_num(*v, d) ? d : def;
}
int note(const Layers& o, const char* a, int def)
{
    const std::string* v = get(o, a);
    int n;
    return v && parse_note(*v, n) ? n : def;
}

} // namespace

bool is_sfz_name(const std::string& name)
{
    return name.size() >= 4 && lower(name.substr(name.size() - 4)) == ".sfz";
}

bool convert_to_sf2(const std::string& text, const std::string& sfz_path, const ReadFileFn& read_file, std::vector<uint8_t>& sf2,
                    std::string& error, ConvertStats* stats_out, const UnusableFn& unusable)
{
    sf2.clear();
    ConvertStats st;
    struct Report { ConvertStats& from; ConvertStats* to; ~Report() { if (to) *to = std::move(from); } } report = {st, stats_out};   // also when it is refused
    Parser ps(read_file);
    std::string path = sfz_path;
    std::replace(path.begin(), path.end(), '\\', '/');
    const size_t slash = path.rfind('/');
    ps.base = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    if (!ps.add_text(text, 0)) { error = ps.error; return false; }

    // <control> holds for the whole file, wherever it is written, so it is read first, with what stands under headers of other kinds.
    st.text = ps.total_text; st.define_text = ps.define_text; st.define_work = ps.define_work; st.defines = ps.define_names; st.includes = ps.includes;
    enum Level { kGlobal, kMaster, kGroup, kRegion, kLevels, kControl, kOther, kNone };   // the first four: each inherits from the ones before it
    const auto level_of = [](const std::string& header) {
        return header == "control" ? kControl : header == "global" ? kGlobal : header == "master" ? kMaster : header == "group" ? kGroup : header == "region" ? kRegion : kOther;
    };
    Opcodes control;
    {
        Level at = kNone;
        for (const auto& it : ps.items) {
            if (it.header) {
                at = level_of(it.a);
                if (at == kControl) control.clear();
                else if (at == kOther) ignore(st, "<" + it.a + ">");
            } else if (at == kControl) control[it.a] = it.b;
            else if (at == kOther || at == kNone) ignore(st, it.a);
        }
    }
    std::string default_path;
    for (const auto& kv : control) if (kv.first == "default_path") default_path = kv.second; else ignore(st, kv.first);

    // the regions are gone through one at a time, and each looks up what it inherits in the levels above it. Every region used
    // to get a copy of all it inherits: 0.9 MB of text, one long <global> and many short regions, took 366 MB.
    Opcodes own[kLevels];                    // what is written under the present <global>, <master>, <group> and <region>
    uint64_t unknown[kLevels] = {0, 0, 0, 0};   // of these, the opcodes with no translation that no level above has as well
    bool named = false;                      // the inherited ones among them are in ignored_names (or that list is full)
    size_t item = 0;
    Level level = kNone;
    const Layers r(&own[kRegion], &own[kGroup], &own[kMaster], &own[kGlobal]);
    const auto count_unknown = [&](int l) {
        unknown[l] = 0;
        for (const auto& kv : own[l]) {
            if (known(kv.first)) continue;
            bool above = false;
            for (int k = 0; k < l && !above; ++k) above = own[k].count(kv.first) != 0;
            if (!above) ++unknown[l];
        }
    };
    // key= means lokey, hikey and pitch_keycenter together. It is expanded at the header it is written in, so a lower level
    // overrides a higher one for each of the three, and inside one header the later opcode wins (as in our
    // other SFZ reader). An unreadable note value counts as 60, as before.
    const auto set = [](Opcodes& m, const Parser::Item& it) {
        if (it.a == "key") {
            int n; const std::string v = parse_note(it.b, n) ? it.b : std::string("60");
            m["lokey"] = v; m["hikey"] = v; m["pitch_keycenter"] = v;
        } else m[it.a] = it.b;
    };
    const auto next_region = [&]() -> bool {   // reads on to the end of the next <region>; false when there is none left
        while (item < ps.items.size()) {
            const Parser::Item& it = ps.items[item++];
            if (!it.header) { if (level < kRegion) set(own[level], it); continue; }
            if (level < kRegion) { count_unknown(level); named = false; }
            level = level_of(it.a);
            for (int l = level; l < kLevels; ++l) { own[l].clear(); unknown[l] = 0; }
            if (level != kRegion) continue;
            while (item < ps.items.size() && !ps.items[item].header) set(own[kRegion], ps.items[item++]);
            count_unknown(kRegion);
            return true;
        }
        return false;
    };

    // Samples: each file read once; a stereo file becomes a left and a right SF2 sample.
    struct Loaded { bool ok; std::string why; Wave w; int sf2_index; };   // sf2_index: left (or mono); right = +1
    std::map<std::string, Loaded> loaded;
    std::vector<int16_t> pcm;
    std::vector<SampleOut> samples;
    std::vector<ZoneOut> zones;
    std::string first_problem;
    bool playable = false;   // a region whose piece of sound the SF2 converter keeps

    uint64_t settings = 0;
    while (next_region()) {
        // refuse as soon as the sounds outgrow an SF2 image, before reading more samples (a huge region count).
        if (settings > kMaxSettings) { error = kTooManySettings; return false; }
        st.opcodes_ignored += static_cast<uint32_t>(unknown[kGlobal] + unknown[kMaster] + unknown[kGroup] + unknown[kRegion]);
        if (st.ignored_names.size() < kIgnoredNames) {
            std::set<std::string> names;
            for (int l = named ? kRegion : kGlobal; l < kLevels; ++l) for (const auto& kv : own[l]) if (!known(kv.first)) names.insert(kv.first);
            for (const std::string& n : names) remember_ignored(st, n);
            named = true;
        }
        const std::string* sample = get(r, "sample");
        if (!sample || sample->empty() || (*sample)[0] == '*') { st.regions_skipped++; continue; }   // *sine, *noise ...: built-in generators
        // release triggers are kept as a private generator; Sonivox plays them at note-off (README change 21).
        // rt_decay is not translated (counted as an ignored opcode).
        const std::string trigger = get(r, "trigger") ? lower(*get(r, "trigger")) : std::string("attack");
        const int trig = trigger == "release" ? 1 : trigger == "release_key" ? 2 : 0;
        if (trig) st.release_triggers++;
        // round robin (seq_length / seq_position, 1-100) and random selection (lorand / hirand, 0-1) are kept as
        // private generators (sf2_to_dls.h); Sonivox chooses at note-on. NaN and out-of-range numbers are clamped.
        std::vector<Gen> sel;
        {
            const auto c01 = [](double v) { return !(v > 0) ? 0.0 : v > 1 ? 1.0 : v; };
            const auto c100 = [](double v) { return !(v > 1) ? 1 : v > 100 ? 100 : static_cast<int>(v); };
            const int seq_len = c100(num(r, "seq_length", 1)), seq_pos = c100(num(r, "seq_position", 1));
            const int lo = static_cast<int>(c01(num(r, "lorand", 0)) * 65535 + 0.5), hi = static_cast<int>(c01(num(r, "hirand", 1)) * 65535 + 0.5);
            if (seq_len > 1) {
                sel.push_back({sf2::kGenMbSeqLength, static_cast<int16_t>(seq_len)});
                sel.push_back({sf2::kGenMbSeqPosition, static_cast<int16_t>(seq_pos)});
            }
            if (lo > 0 || hi < 65535) {
                sel.push_back({sf2::kGenMbRandLow, static_cast<int16_t>(static_cast<uint16_t>(lo))});
                sel.push_back({sf2::kGenMbRandHigh, static_cast<int16_t>(static_cast<uint16_t>(hi))});
            }
            if (!sel.empty()) st.round_robin++;
            if (trig) sel.push_back({sf2::kGenMbTrigger, static_cast<int16_t>(trig)});
        }
        // Plan step 4: key switches. The region of the default switch (sw_default, else any) plays.
        if (get(r, "sw_last") && get(r, "sw_default") && note(r, "sw_last", -1) != note(r, "sw_default", -2)) {
            st.key_switch++; st.regions_skipped++; continue;
        }
        int lokey = note(r, "lokey", 0), hikey = note(r, "hikey", 127), root = note(r, "pitch_keycenter", -1);
        // (key= was already expanded into lokey, hikey and pitch_keycenter where it was written; a region with neither a root key
        // nor a key keeps root -1, which becomes 60 below)
        const int lovel = note(r, "lovel", 1), hivel = note(r, "hivel", 127);
        lokey = std::max(lokey, 0); hikey = std::min(hikey, 127);
        if (lokey > hikey || std::max(lovel, 0) > std::min(hivel, 127)) { st.regions_skipped++; continue; }

        if (default_path.size() + sample->size() + ps.base.size() > kMaxPath) {   // no system opens it, and each region would keep its copy
            if (first_problem.empty()) first_problem = "the name of a sample file is far too long";
            st.regions_skipped++;
            continue;
        }
        std::string spath = default_path + *sample;
        spath = ps.join(spath);
        st.longest_path = std::max<uint64_t>(st.longest_path, spath.size());
        auto li = loaded.find(spath);
        if (li == loaded.end()) {
            if (++st.sample_names > kMaxSampleNames) { error = "The SFZ instrument has more sample files than an SF2 image can hold."; return false; }
            Loaded L; L.ok = false; L.sf2_index = -1;
            std::vector<uint8_t> bytes; std::string e;
            const std::string ext = lower(spath.size() >= 5 ? spath.substr(spath.size() - 5) : spath);
            if (!read_file(spath, bytes, e)) L.why = "the sample file " + spath + " could not be read (" + e + ")";
            else if (bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0) {
                L.why = "the sample file " + spath + " is an OGG file, which the built-in synthesizer cannot read yet";
                L.w.channels = 0;
            } else if (bytes.size() >= 4 && std::memcmp(bytes.data(), "fLaC", 4) == 0 ? !read_flac(bytes, L.w, e) : !read_wav(bytes, L.w, e)) {
                L.why = "the sample file " + spath + " could not be used: " + e;
                if (unusable) unusable(spath);
            }
            else if (L.w.frames < 2) L.why = "the sample file " + spath + " is empty";
            else if ((pcm.size() + uint64_t(L.w.frames + 46) * L.w.channels) * 2 > kMaxSampleBytes) {
                error = "The SFZ instrument's samples are too large for the built-in synthesizer (at most 192 MB of 16-bit sound).";
                return false;
            } else if (samples.size() + L.w.channels > 65535) {   // an SF2 sample number is 16 bits
                error = "The SFZ instrument has more sample files than an SF2 image can hold.";
                return false;
            } else {
                L.ok = true;
                L.sf2_index = static_cast<int>(samples.size());
                std::string nm = spath.substr(spath.rfind('/') == std::string::npos ? 0 : spath.rfind('/') + 1);
                for (uint32_t c = 0; c < L.w.channels; ++c) {
                    SampleOut so;
                    so.name = nm; so.start = static_cast<uint32_t>(pcm.size()); so.end = so.start + L.w.frames;
                    so.loop_start = so.start + (L.w.has_loop ? L.w.loop_start : 0);
                    so.loop_end = so.start + (L.w.has_loop ? L.w.loop_end + 1 : L.w.frames);   // SF2: first frame after the loop
                    so.rate = L.w.rate; so.root = static_cast<uint8_t>(L.w.root_key >= 0 ? L.w.root_key : 60);
                    so.type = L.w.channels == 1 ? 1 : (c == 0 ? 4 : 2);   // mono, left, right
                    so.link = L.w.channels == 1 ? 0 : static_cast<uint16_t>(samples.size() + (c == 0 ? 1 : -1));
                    for (uint32_t i = 0; i < L.w.frames; ++i) pcm.push_back(L.w.pcm[size_t(i) * L.w.channels + c]);
                    pcm.insert(pcm.end(), 46, 0);   // SF2: 46 zero frames after each sample
                    samples.push_back(so);
                }
                st.samples++;
                L.w.pcm.clear(); L.w.pcm.shrink_to_fit();
            }
            if (!L.ok) {   // the sound decoded so far is given back; the same large file under many names took endless time
                st.unusable += bytes.size() / 4 + 2 * static_cast<uint64_t>(L.w.pcm.size());
                std::vector<int16_t>().swap(L.w.pcm);
                if (st.unusable > kMaxUnusable) { error = "The SFZ instrument names too much sample data that the built-in synthesizer cannot use. First problem: " + (first_problem.empty() ? L.why : first_problem) + "."; return false; }
            }
            li = loaded.emplace(spath, std::move(L)).first;
        }
        const Loaded& L = li->second;
        if (!L.ok) {
            if (L.why.find("an OGG file") != std::string::npos) st.compressed++;
            if (first_problem.empty()) first_problem = L.why;
            st.regions_skipped++;
            continue;
        }

        // Generators shared by the region's zone(s).
        std::vector<Gen> g;
        auto put = [&](int op, int v) { g.push_back({static_cast<uint16_t>(op), static_cast<int16_t>(std::max(-32768, std::min(32767, v)))}); };
        const uint32_t frames = L.w.frames;
        // capped at the sample's length before the whole-number conversion (offset=1e300 was undefined behaviour).
        const double offset = std::min(static_cast<double>(frames), std::max(0.0, num(r, "offset", 0)));
        const double endv = num(r, "end", -1);
        auto offsets = [&](int fine, int coarse, int64_t delta) {   // SF2: fine + 32768 * coarse
            if (delta == 0) return;
            put(fine, static_cast<int>(delta % 32768)); put(coarse, static_cast<int>(delta / 32768));
        };
        int64_t start_d = std::min<int64_t>(static_cast<int64_t>(offset), frames - 2);
        int64_t end_d = endv > 0 && endv + 1 < frames ? static_cast<int64_t>(endv) + 1 - frames : 0;
        if (endv == 0) { st.regions_skipped++; continue; }   // end=0: a silent region
        offsets(G_startAddrsOffset, G_startAddrsCoarse, start_d);
        offsets(G_endAddrsOffset, G_endAddrsCoarse, end_d);
        // Loop: mode from loop_mode, else looped when the WAV has a loop or loop_start / loop_end are given.
        int64_t piece_end = static_cast<int64_t>(frames) + end_d;   // as the SF2 converter works it out
        std::string mode = get(r, "loop_mode", "loopmode") ? lower(*get(r, "loop_mode", "loopmode")) : std::string();
        const bool loop_given = get(r, "loop_start", "loopstart") || get(r, "loop_end", "loopend");
        if (mode.empty()) mode = (L.w.has_loop || loop_given) ? "loop_continuous" : "no_loop";
        int sample_mode = 0;
        if (mode == "loop_continuous" || mode == "loop_sustain") {
            const double ls = num(r, "loop_start", L.w.has_loop ? L.w.loop_start : 0, "loopstart");
            const double le = num(r, "loop_end", L.w.has_loop ? L.w.loop_end : frames - 1, "loopend");
            if (ls >= 0 && le > ls + 1 && le < frames) {
                sample_mode = mode == "loop_sustain" ? 3 : 1;
                if (static_cast<int64_t>(ls) >= start_d) piece_end = std::max(piece_end, static_cast<int64_t>(le) + 2);
                const int64_t base_ls = L.w.has_loop ? L.w.loop_start : 0, base_le = L.w.has_loop ? L.w.loop_end + 1 : frames;
                offsets(G_startloopAddrsOffset, G_startloopAddrsCoarse, static_cast<int64_t>(ls) - base_ls);
                offsets(G_endloopAddrsOffset, G_endloopAddrsCoarse, static_cast<int64_t>(le) + 1 - base_le);
            }
        } else if (mode == "one_shot") {
            put(G_releaseVolEnv, 8000);   // plays on after note-off: the sample's end stops it (approximation, see the header)
        } else if (mode != "no_loop") ignore(st, "loop_mode=" + mode);
        if (sample_mode) put(G_sampleModes, sample_mode);
        if (piece_end - start_d >= 2 && (piece_end - start_d) * 2 <= static_cast<int64_t>(sf2::kMaxWaveBytes)) playable = true;
        // Pitch.
        const std::string* pk = get(r, "pitch_keycenter");
        if (pk && lower(*pk) == "sample") root = L.w.root_key >= 0 ? L.w.root_key : 60;
        if (root < 0) root = 60;
        put(G_overridingRootKey, std::max(0, std::min(127, root)));
        const int tune = clampi(num(r, "tune", 0, "pitch"), -9600, 9600), transpose = clampi(num(r, "transpose", 0), -127, 127);
        if (tune) put(G_fineTune, tune);
        if (transpose) put(G_coarseTune, transpose);
        const double kt = num(r, "pitch_keytrack", 100);
        if (kt != 100) { if (kt < 0) ignore(st, "pitch_keytrack<0"); put(G_scaleTuning, clampi(kt, 0, 1200)); }
        // Volume in dB. SF2 attenuation is applied at 0.4 of its value by the SF2 converter (sf2_to_dls.cpp, the FluidSynth
        // rule), so the value written is 25 cB per dB to land on the SFZ level.
        double db = num(r, "volume", 0, "gain") + num(r, "group_volume", 0) + num(r, "master_volume", 0) + num(r, "global_volume", 0);
        const double amp = num(r, "amplitude", 100);
        db += amp > 0 ? 20.0 * std::log10(amp / 100.0) : -144.0;
        if (db > 0.05) ignore(st, "volume>0");
        if (db < -0.05) put(G_initialAttenuation, clampi(-db * 25.0, 0, 1440));
        const int pan = clampi(num(r, "pan", 0) * 5.0, -500, 500);
        // Volume envelope (seconds -> SF2 time cents; sustain in % of level -> attenuation in cB).
        if (get(r, "ampeg_delay")) put(G_delayVolEnv, timecents(num(r, "ampeg_delay", 0)));
        if (get(r, "ampeg_attack")) put(G_attackVolEnv, timecents(num(r, "ampeg_attack", 0)));
        if (get(r, "ampeg_hold")) put(G_holdVolEnv, timecents(num(r, "ampeg_hold", 0)));
        if (get(r, "ampeg_decay")) put(G_decayVolEnv, timecents(num(r, "ampeg_decay", 0)));
        if (get(r, "ampeg_sustain")) {
            const double s = num(r, "ampeg_sustain", 100);
            put(G_sustainVolEnv, s <= 0 ? 1440 : clampi(-200.0 * std::log10(std::min(s, 100.0) / 100.0), 0, 1440));
        }
        if (get(r, "ampeg_release") && mode != "one_shot") put(G_releaseVolEnv, timecents(num(r, "ampeg_release", 0)));
        // Filter: one low-pass (any lpf_* type); other types play unfiltered.
        const std::string ftype = get(r, "fil_type", "filtype") ? lower(*get(r, "fil_type", "filtype")) : std::string("lpf_2p");
        const bool lowpass = ftype.compare(0, 3, "lpf") == 0;
        const bool fileg = get(r, "fileg_depth") && num(r, "fileg_depth", 0) != 0;
        if (get(r, "cutoff")) {
            if (!lowpass) ignore(st, "fil_type=" + ftype);
            else {
                const double hz = num(r, "cutoff", 20000);
                put(G_initialFilterFc, hz > 0 ? clampi(1200.0 * std::log2(hz / 8.176), 1500, 13500) : 1500);
                if (get(r, "resonance")) put(G_initialFilterQ, clampi(num(r, "resonance", 0) * 10.0, 0, 960));
                if (fileg) put(G_modEnvToFilterFc, clampi(num(r, "fileg_depth", 0), -12000, 12000));
            }
        }
        // The SF2 modulation envelope serves both the filter and the pitch envelope: the filter's when both are given.
        const bool fil_env = get(r, "cutoff") && lowpass && fileg;
        const bool pitch_env = !fil_env && get(r, "pitcheg_depth") && num(r, "pitcheg_depth", 0) != 0;
        if (!fil_env && fileg) ignore(st, "fileg_depth");
        if (fil_env && get(r, "pitcheg_depth")) ignore(st, "pitcheg_depth");
        if (fil_env || pitch_env) {
            const char* p = fil_env ? "fileg_" : "pitcheg_";
            const std::string d = std::string(p) + "delay", a = std::string(p) + "attack", h = std::string(p) + "hold",
                              dc = std::string(p) + "decay", s = std::string(p) + "sustain", rl = std::string(p) + "release";
            if (get(r, d.c_str())) put(G_delayModEnv, timecents(num(r, d.c_str(), 0)));
            if (get(r, a.c_str())) put(G_attackModEnv, timecents(num(r, a.c_str(), 0)));
            if (get(r, h.c_str())) put(G_holdModEnv, timecents(num(r, h.c_str(), 0)));
            if (get(r, dc.c_str())) put(G_decayModEnv, timecents(num(r, dc.c_str(), 0)));
            put(G_sustainModEnv, clampi((100.0 - std::max(0.0, std::min(100.0, num(r, s.c_str(), 0)))) * 10.0, 0, 1000));
            if (get(r, rl.c_str())) put(G_releaseModEnv, timecents(num(r, rl.c_str(), 0)));
            if (pitch_env) put(G_modEnvToPitch, clampi(num(r, "pitcheg_depth", 0), -12000, 12000));
        }
        // Mute groups: SF2 exclusive classes cut notes of the same class, which is SFZ's group = off_by.
        if (get(r, "off_by")) {
            const double grp = num(r, "group", 0), off = num(r, "off_by", 0);
            if (grp > 0 && grp == off && grp < 32768) put(G_exclusiveClass, static_cast<int>(grp));
            else ignore(st, "off_by");
        }
        // One zone per channel: keyRange and velRange first, sampleID last.
        for (uint32_t c = 0; c < L.w.channels; ++c) {
            ZoneOut z;
            z.gens.push_back({G_keyRange, static_cast<int16_t>(range16(lokey, hikey))});
            z.gens.push_back({G_velRange, static_cast<int16_t>(range16(std::max(lovel, 0), std::min(hivel, 127)))});
            z.gens.insert(z.gens.end(), g.begin(), g.end());
            z.gens.insert(z.gens.end(), sel.begin(), sel.end());
            const int zp = L.w.channels == 1 ? pan : clampi((c == 0 ? -500 : 500) + pan, -500, 500);
            if (zp) z.gens.push_back({G_pan, static_cast<int16_t>(zp)});
            z.gens.push_back({G_sampleID, static_cast<int16_t>(L.sf2_index + static_cast<int>(c))});
            settings += z.gens.size();
            zones.push_back(std::move(z));
        }
        st.regions++;
    }
    if (zones.empty()) {
        error = first_problem.empty() ? "The SFZ instrument has no region the built-in synthesizer can play."
                                      : "The SFZ instrument has no region the built-in synthesizer can play: " + first_problem + ".";
        return false;
    }
    if (settings > kMaxSettings) { error = kTooManySettings; return false; }
    if (!playable) {   // said here, not by the SF2 converter, whose message names an SF2 soundfont the user never chose
        error = "The SFZ instrument has no region the built-in synthesizer can play: its sounds are shorter than 2 samples or longer than 8 million samples.";
        return false;
    }

    // ---- the SF2 image: INFO, sdta (smpl), pdta (one preset, bank 0 program 0, with one instrument) ----------------------
    std::string iname = path.substr(slash == std::string::npos ? 0 : slash + 1);
    if (iname.size() > 4) iname.resize(iname.size() - 4);
    Riff w;
    const size_t riff = w.open("RIFF"); w.id("sfbk");
    const size_t info = w.open("LIST"); w.id("INFO");
    { const size_t c = w.open("ifil"); w.u16(2); w.u16(1); w.close(c); }
    { const size_t c = w.open("isng"); const char s[8] = "EMU8000"; w.b.insert(w.b.end(), s, s + 8); w.close(c); }
    { const size_t c = w.open("INAM"); for (char ch : iname) w.b.push_back(static_cast<uint8_t>(ch)); w.b.push_back(0); w.close(c); }
    w.close(info);
    const size_t sdta = w.open("LIST"); w.id("sdta");
    { const size_t c = w.open("smpl"); for (int16_t v : pcm) w.u16(static_cast<uint16_t>(v)); w.close(c); }
    w.close(sdta);
    std::vector<int16_t>().swap(pcm);
    const size_t pdta = w.open("LIST"); w.id("pdta");
    { const size_t c = w.open("phdr"); w.name20(iname); w.u16(0); w.u16(0); w.u16(0); w.u32(0); w.u32(0); w.u32(0);
      w.name20("EOP"); w.u16(0); w.u16(0); w.u16(1); w.u32(0); w.u32(0); w.u32(0); w.close(c); }
    { const size_t c = w.open("pbag"); w.u16(0); w.u16(0); w.u16(1); w.u16(0); w.close(c); }
    { const size_t c = w.open("pmod"); for (int i = 0; i < 10; ++i) w.b.push_back(0); w.close(c); }
    { const size_t c = w.open("pgen"); w.u16(G_instrument); w.u16(0); w.u16(0); w.u16(0); w.close(c); }
    { const size_t c = w.open("inst"); w.name20(iname); w.u16(0); w.name20("EOI"); w.u16(static_cast<uint32_t>(zones.size())); w.close(c); }
    { const size_t c = w.open("ibag"); uint32_t gi = 0;
      for (const ZoneOut& z : zones) { w.u16(gi); w.u16(0); gi += static_cast<uint32_t>(z.gens.size()); }
      w.u16(gi); w.u16(0); w.close(c); }
    { const size_t c = w.open("imod"); for (int i = 0; i < 10; ++i) w.b.push_back(0); w.close(c); }
    { const size_t c = w.open("igen");
      for (const ZoneOut& z : zones) for (const Gen& ge : z.gens) { w.u16(ge.op); w.u16(static_cast<uint16_t>(ge.amount)); }
      w.u16(0); w.u16(0); w.close(c); }
    { const size_t c = w.open("shdr");
      for (const SampleOut& s : samples) {
          w.name20(s.name); w.u32(s.start); w.u32(s.end); w.u32(s.loop_start); w.u32(s.loop_end); w.u32(s.rate);
          w.b.push_back(s.root); w.b.push_back(0); w.u16(s.link); w.u16(s.type);
      }
      w.name20("EOS"); for (int i = 0; i < 5; ++i) w.u32(0); w.b.push_back(0); w.b.push_back(0); w.u16(0); w.u16(0);
      w.close(c); }
    w.close(pdta);
    w.close(riff);
    sf2.swap(w.b);
    return true;
}

} // namespace sfz
} // namespace midibn
