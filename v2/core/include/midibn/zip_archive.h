// opening a MIDI file inside a ZIP file. A small decoder of our own (no library): the central directory,
// ZIP64, stored (method 0) and deflate (method 8) entries, the CRC-32 check.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "midibn/load_progress.h"
#include "midibn/platform.h"

namespace midibn {
namespace zip {

// Type name of the load error that reports a ZIP problem (its message is a plain sentence for the user).
extern const char kZipErrorType[];

struct ZipEntry {
    std::string name;
    uint16_t flags = 0;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint64_t compressed_size = 0;
    uint64_t uncompressed_size = 0;
    uint64_t local_header_offset = 0;
};

// CRC-32 (the ZIP/zlib polynomial), continued from `crc` (0 to start).
uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t count);

// True when the first bytes are a ZIP file's ("PK" 03 04, or the end record of an empty one).
bool looks_like_zip(platform::ByteSource& source);

// Reads the central directory (ZIP64 included). False with a user-visible sentence in `error`.
bool read_directory(platform::ByteSource& archive, std::vector<ZipEntry>& entries, std::string& error);

// True for a name that is a MIDI file by its extension (.mid, .midi, .kar, .rmi) and not a folder or a macOS resource entry.
bool is_midi_entry_name(const std::string& name);

// one MIDI file in a ZIP file, as the "Songs in this zip" list shows it.
struct MidiMember {
    std::string name;            // the full name inside the archive ("folder/song.mid")
    uint64_t size = 0;           // unpacked size in bytes
};

// The MIDI files of the archive in archive order (is_midi_entry_name). False with a user-visible sentence in `error`.
bool list_midi_members(platform::ByteSource& archive, std::vector<MidiMember>& members, std::string& error);

// The index in `members` that opens by default: the largest by unpacked size, a tie going to the first; -1 when empty.
int default_member_index(const std::vector<MidiMember>& members);

struct OpenOptions {
    // the name of the MIDI file to open (as in MidiMember::name); empty: the default (the largest).
    std::string member;
    // Its index in OpenResult::midi_members, which tells files of one name apart; -1, or an index that no longer has that
    // name: the first file named `member`.
    int member_index = -1;
    // An entry larger than this is unpacked to a temporary file when the file system offers one (else to memory).
    // 0: 512 MiB in a 64-bit program, 64 MiB in a 32-bit one.
    int64_t memory_limit = 0;
    LoadMonitor* monitor = nullptr;   // progress ("Unpacking ...") and cancellation; may be null
};

struct OpenResult {
    std::unique_ptr<platform::ByteSource> source;   // the unpacked MIDI file; null on failure
    std::string error;                              // a user-visible sentence when `source` is null (empty when cancelled)
    bool cancelled = false;
    std::string member;                             // the name of the entry that was opened
    int midi_entries = 0;                           // how many MIDI files the archive holds (the largest is opened)
    bool used_scratch = false;                      // unpacked to a temporary file
    std::vector<MidiMember> midi_members;           // every MIDI file of the archive, in archive order
    int member_index = -1;                          // the index in midi_members of the one opened (or asked for)
};

// Opens options.member, or when that is empty the largest MIDI file (by unpacked size; a tie: the first in the archive) of
// the ZIP file `archive`. `files` supplies the temporary file; may be null.
// A stored entry is read in place from `archive` (which the result then keeps); a deflated one is unpacked.
OpenResult open_midi_member(std::unique_ptr<platform::ByteSource> archive, platform::FileSystem* files, const OpenOptions& options);

} // namespace zip
} // namespace midibn
