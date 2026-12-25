// SF2 soundfonts for the built-in synthesizer (Sonivox). Our own SF2 reader (written from the SoundFont 2.01/2.04
// specification, no third-party code) turns an SF2 file in memory into a DLS bank image in memory, which DlsBank::load_memory
// (Sonivox's own bounds-checked DLS reader) then loads. Design and what is kept / approximated / left out:
// sf2/DESIGN.md. No platform classes here, so it builds and is tested on every host.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace sf2 {

struct ConvertStats {
    uint32_t presets = 0;              // presets written as DLS instruments
    uint32_t regions = 0;              // playable sounds (preset zone x instrument zone) written
    uint32_t waves = 0;                // sample pieces written (a sample used with different offsets or loops counts once per use)
    uint32_t presets_skipped = 0;      // bank above 128 or program above 127, or no playable sound
    uint32_t regions_skipped = 0;      // all left out: never heard (below), ROM sample, sample rate outside 400-384,000 Hz, or a
                                       // sample piece shorter than 2 frames or over kMaxWaveBytes
    uint32_t regions_too_big = 0;      // of those: sample piece over kMaxWaveBytes (counted so the bench can report it)
    uint32_t regions_never_heard = 0;  // of those: preset and instrument zone key or velocity ranges do not overlap
    uint32_t modulators_ignored = 0;   // modulators with no Sonivox equivalent
    uint32_t key_groups_dropped = 0;   // exclusive classes beyond the 15 Sonivox has per instrument
    // partial load. presets_total = instruments the file could play; presets (above) = those written.
    uint32_t presets_total = 0;
    std::vector<std::string> left_out; // one text per instrument left out for the memory budget ("Name", or "Name (drum kit)")
    // how much of the limits below the file used (v2/tools/readfuzz/limits.cpp prints it for real soundfonts).
    uint64_t zone_work = 0, zone_work_limit = 0, sounds_limit = 0;
    bool partial() const { return !left_out.empty(); }
};

// a plain-words notice for a partial load ("Loaded 180 of 260 instruments ...; left out: A, B, C and 77 more."), empty when
// nothing was left out. `name` is the soundfont's file name.
std::string partial_notice(const ConvertStats& stats, const std::string& name);
// how many bytes of sounds a soundfont may take now: the free memory of this process (Windows: the smaller of the free
// address space and the free commit; Linux and Android: MemAvailable; 32-bit processes also capped by their address space) minus a
// margin of a quarter of it (at least 128 MB, for the player, the song and the synth's other buffers), at most kMaxImageBytes.
// 0 when the free memory cannot be read (then nothing is limited, as before).
uint64_t available_sound_budget();
// that free memory itself, without the margin; 0 when it cannot be read.
uint64_t available_memory();
// Tests only: a stand-in for the free memory reading (null = the real one), so a "full" machine needs no memory filled up.
typedef uint64_t (*AvailableMemoryFn)();
void set_available_memory_for_tests(AvailableMemoryFn fn);

// Largest counts Sonivox's DLS reader accepts in this build (eas_mdls.c, MIDIBN local modifications 12 and 19; was 16,383 each).
const uint32_t kMaxRegions = 1048575;
const uint32_t kMaxWaves = 65535;
const uint32_t kMaxInstruments = 4096;
const uint32_t kMaxWaveBytes = 16u * 1024 * 1024;

// limits on the converter's work, against files made to look harmless and unfold into endless work or memory (30,000 preset
// zones that each name an instrument of 30,000 zones). In proportion to the file, far above what real soundfonts need
// (READFUZZ.md has the measured figures). Work: 16 for each zone read, 1 for each generator, 16 for each modulator,
// counted again each time a preset zone uses the instrument. The number of sounds is also held to kMaxRegions below its own message.
inline uint64_t max_zone_work(uint64_t preset_bytes) { return (1ull << 23) + 16 * preset_bytes; }
inline uint64_t max_sounds(uint64_t file_bytes) { return 65536 + file_bytes / 8; }
const char* const kTooMuchWork = "The SF2 file's lists ask for far more sounds than a file of its size can hold, so it is not loaded.";

// private generators that only our SFZ converter writes into its in-memory SF2 image (SF2 2.01 ends its generator
// list at 60; these numbers are far past it, so real soundfonts do not carry them). Amounts are unsigned 16-bit: round-robin
// length and position (1-100, SFZ seq_length / seq_position) and the random window in 1/65535 steps (lorand / hirand). A zone
// with any of them becomes a DLS region with an "mbsz" chunk, which our Sonivox reads (Sonivox README change 20).
const uint16_t kGenMbSeqLength = 0x7D01, kGenMbSeqPosition = 0x7D02, kGenMbRandLow = 0x7D03, kGenMbRandHigh = 0x7D04;
// SFZ trigger: 1 = release, 2 = release_key (Sonivox README change 21: the region plays at note-off, not note-on).
const uint16_t kGenMbTrigger = 0x7D05;

// SF3 and other compressed soundfonts set this bit in a sample's type (sampleType 0x10); such files are refused.
const uint16_t kSampleCompressed = 0x10;
const char* const kSf3Refused = "This soundfont has compressed samples (an SF3 file), which the built-in synthesizer cannot play. "
                                "Choose an uncompressed SF2 soundfont instead.";

// True when the data starts like an SF2 file (RIFF form "sfbk").
bool is_sf2(const uint8_t* data, size_t length);

// Converts. On failure returns false with one plain sentence in `error`; `dls` is then empty. Never reads outside [data, data+length).
bool convert_to_dls(const uint8_t* data, size_t length, std::vector<uint8_t>& dls, std::string& error, ConvertStats* stats = nullptr);

// ---- SGM-V2.01, 247 MB, was refused by the 192 MB cap; soundfonts over 1 GB should load). ----------
// A DLS image whose sample bytes are not held: they stay in the soundfont (or DLS) file and are read from it, at the moment
// Sonivox copies them into its own memory. A load then holds about one copy of the samples (Sonivox's own), not the file, a
// DLS image and Sonivox's copy at once. The image's bytes are exactly those convert_to_dls produces (tested).
// Reads `count` bytes of the source at `offset`; false when they cannot all be read.
typedef std::function<bool(uint64_t offset, void* buffer, size_t count)> ReadAtFn;
// Sonivox counts file positions and its bank's size in signed 32 bits (eas_mdls.c), so an image can be at most this large.
const uint64_t kMaxImageBytes = 0x7FFFFFFFu;
const char* const kImageTooLarge = "This soundfont is too large for the built-in synthesizer: its sounds come to more than 2 GB, "
                                   "the most the synthesizer can hold.";
struct DlsImage {
    struct Piece { uint64_t image_at, head_at, source_at; uint32_t bytes; };   // image [image_at, +bytes) = source [source_at, +bytes)
    std::vector<uint8_t> head;      // every image byte that is not a sample byte, in order
    std::vector<Piece> pieces;      // the sample bytes, in image order; head_at = where they sit between head bytes
    uint64_t size = 0;              // the whole image
    bool read(const ReadAtFn& source, uint64_t at, void* out, size_t count) const;
    uint64_t sample_bytes() const { return size - head.size(); }
};
// reads an image the way Sonivox's DLS reader asks for it: header values one byte at a time, samples 32 bytes at a time
// (12.6 million requests for a 604 MB soundfont). DlsImage::read looks the place up and calls the source for each request. This reader
// remembers the stretch it is in: header bytes come straight from `head`, sample bytes from a window that is filled with one request to
// the source and never reaches past the sample. The bytes are those of DlsImage::read. For one thread; image and source must outlive it.
class ImageReader {
public:
    static const size_t kWindow = 128 * 1024;
    ImageReader(const DlsImage& image, const ReadAtFn& source) : image_(image), source_(source) {}
    ImageReader(const ImageReader&) = delete;
    ImageReader& operator=(const ImageReader&) = delete;
    uint64_t size() const { return image_.size; }
    bool read(uint64_t at, void* out, size_t count)
    {
        if (at >= from_ && at < to_ && count <= to_ - at) {
            const uint8_t* p = view_ + static_cast<size_t>(at - from_);
            if (count == 1) *static_cast<uint8_t*>(out) = *p; else std::memcpy(out, p, count);
            return true;
        }
        return read_on(at, static_cast<uint8_t*>(out), count);
    }
private:
    bool read_on(uint64_t at, uint8_t* out, size_t count);
    const DlsImage& image_;
    const ReadAtFn& source_;
    const uint8_t* view_ = nullptr;   // image bytes [from_, to_): in image_.head or in window_
    uint64_t from_ = 0, to_ = 0;
    std::vector<uint8_t> window_;     // taken at the first sample bytes
};
// The image of a whole DLS file (nothing converted: every byte is read from the file).
DlsImage whole_file_image(uint64_t file_size);
// A source over memory (the SF2 image of an SFZ instrument, tests).
ReadAtFn memory_source(const uint8_t* data, size_t length);
// Converts an SF2 file read through `read` (only its headers and preset section are read here; ReadAt is called again for the
// samples by DlsImage::read). Same errors as convert_to_dls, plus kImageTooLarge.
// budget_bytes != 0 = the most the sounds may take (see available_sound_budget); when the whole soundfont does not fit, the
// instruments that fit are written (standard drum kit, then the 128 standard instruments, then other drum kits, then variation banks;
// samples shared by several instruments count once) and stats->left_out lists the rest. A soundfont that fits is converted exactly as
// before (same image), and 0 keeps the old behaviour (errors instead of a partial load).
bool convert_file_to_image(const ReadAtFn& read, uint64_t file_size, DlsImage& image, std::string& error, ConvertStats* stats = nullptr,
                           uint64_t budget_bytes = 0);

} // namespace sf2
} // namespace midibn
