// SFZ instruments for the built-in synthesizer (Sonivox), plan steps 1 and 2 of sf2/BASSMIDI-COMPARISON.md
// ("SFZ: what it would need and a plan"). Our own SFZ reader (written from the SFZ format's public opcode descriptions, no
// third-party code) turns an .sfz text file and the WAV samples it names into an SF2 soundfont image in memory. That image then
// goes through the existing SF2 -> DLS converter (sf2_to_dls.h) and Sonivox's own DLS reader, so every SF2 mapping choice and
// check is shared and the engine is not changed.
//
// Kept: <control> (default_path), <global>, <master>, <group>, <region>, #define, #include; key and velocity ranges (note
// names too), root key, tune, transpose, pitch_keytrack, volume, amplitude, pan, offset, end, loops (from the WAV's own loop
// or loop_start / loop_end, modes no_loop, loop_continuous, loop_sustain), the volume envelope, one low-pass filter (cutoff,
// resonance) with its envelope, the pitch envelope when there is no filter envelope, mute groups where group = off_by.
// Approximated: one_shot (no loop, with a 100-second release so the sample plays to its end after note-off); other low-pass
// types play as the engine's one 2-pole low-pass; a stereo sample plays as two voices panned hard left and right.
// Left out (counted in ConvertStats, the region still plays unless said): release triggers and round robin (plan step 3:
// release-trigger regions are skipped, of a round-robin or random set only the first sound is kept), key switches and
// CC-chosen sounds (plan step 4: a region whose key switch is not the default one is skipped), other filter types (played
// unfiltered), positive volume (played at 0 dB), OGG samples (regions skipped; no decoder in the project). FLAC samples play (dr_flac).
// The instrument plays as bank 0, program 0 (Acoustic Grand Piano's place); other programs keep the built-in sounds.
// No platform classes here: the caller gives a function that reads a file, so it builds and is tested on every host.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace sfz {

struct ConvertStats {
    uint32_t regions = 0;             // regions written (a stereo region counts once)
    uint32_t samples = 0;             // sample files read
    uint32_t regions_skipped = 0;     // all skipped regions (the counts below, plus empty ranges, unreadable or built-in samples)
    uint32_t release_triggers = 0;    // trigger=release / release_key regions skipped (plan step 3)
    uint32_t round_robin = 0;         // regions kept with round robin or random selection (not skipped any more)
    uint32_t key_switch = 0;          // regions skipped because their key switch is not the default one (plan step 4)
    uint32_t compressed = 0;          // regions skipped because their sample is OGG
    uint32_t opcodes_ignored = 0;     // opcode uses with no translation (each use counted)
    std::vector<std::string> ignored_names;   // the first 16 distinct ignored opcode names, for messages and tests
    // how much of the limits below the instrument used (v2/tools/readfuzz/limits.cpp prints it for real instruments).
    uint64_t text = 0, define_text = 0, define_work = 0, defines = 0, includes = 0, sample_names = 0, unusable = 0, longest_path = 0;
};

// Reads a whole file (path as written by the caller, UTF-8, '/' separators). False with one plain sentence in `error`.
typedef std::function<bool(const std::string& path, std::vector<uint8_t>& out, std::string& error)> ReadFileFn;

// called once for each sound file that was read and holds no sound the converter can use (damaged, or no WAV or FLAC file); its
// regions are left out. Not for OGG files (ConvertStats::compressed counts their regions) and not for a sound of no length, where nothing is wrong.
typedef std::function<void(const std::string& path)> UnusableFn;

// Largest total of sample data (16-bit, after conversion) and largest single .sfz text accepted.
const uint64_t kMaxSampleBytes = 192ull * 1024 * 1024;
const size_t kMaxTextBytes = 16u * 1024 * 1024;

// limits on the converter's work, against instruments made to look harmless and unfold into endless work or memory. Far above
// what real instruments need (READFUZZ.md has the measured figures); those with `text` grow with the text's size.
inline uint64_t max_define_text(uint64_t text) { return (4ull << 20) + 16 * text; }      // characters that #define names write into the text
inline uint64_t max_define_work(uint64_t text) { return (1ull << 26) + 32 * text; }      // for each $ sign, 1 for each length that a #define name has
const size_t kMaxDefineName = 256, kMaxPath = 4096;                                      // characters
const uint64_t kMaxIncludes = 4096, kMaxSampleNames = 65535;                             // files; an SF2 image holds 65,535 samples
const uint64_t kMaxUnusable = 1ull << 30;   // spent on sample files that cannot be used: a quarter of their size, and what was decoded of them

// True when the name ends in .sfz (any letter case). SFZ files are plain text with no signature, so the name decides.
bool is_sfz_name(const std::string& name);

// Converts the SFZ text `text` (the file at `sfz_path`, whose folder is the base for sample paths and #include) to an SF2
// image. On failure returns false with one plain sentence in `error`; `sf2` is then empty.
bool convert_to_sf2(const std::string& text, const std::string& sfz_path, const ReadFileFn& read_file, std::vector<uint8_t>& sf2,
                    std::string& error, ConvertStats* stats = nullptr, const UnusableFn& unusable = UnusableFn());

// Reads one WAV file into 16-bit samples (exposed for tests). channels is 1 or 2 (interleaved); loop_end is the last frame of
// the loop (inclusive, as in the WAV 'smpl' chunk); has_loop false when the file has none; root_key -1 when not given.
struct Wave {
    uint32_t rate = 0, channels = 0, frames = 0;
    std::vector<int16_t> pcm;
    bool has_loop = false;
    uint32_t loop_start = 0, loop_end = 0;
    int root_key = -1;
};
bool read_wav(const std::vector<uint8_t>& file, Wave& out, std::string& error);

// the same for a FLAC file (dr_flac, from memory): 1 or 2 channels, any bit depth the format allows, the sample rate
// kept; 16-bit values are the top 16 bits of the file's samples exactly as read_wav keeps them. has_loop is false, root_key -1.
bool read_flac(const std::vector<uint8_t>& file, Wave& out, std::string& error);

} // namespace sfz
} // namespace midibn
