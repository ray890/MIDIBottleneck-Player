// Port of v1.0.44 MidiFileContent.cs, DirectCompactMidiParser.cs,
// MidiLargeFilePreflight.cs, and MidiTrackMetadata.DecodeDisplayText.
// Results and messages are v1's except where the improvement register says otherwise
// (v2/docs/DIFFERENCES_FROM_V1.md: DD-001, DD-003, DD-012, DD-020 to DD-024); v2/harness measures the difference.
#include "midibn/midi_loader.h"
#include "midibn/tempo_clock.h"
#include "midibn/user_messages.h"
#if MIDIBN_VECTOR_PATHS
#include "simd/note_run.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace {

using platform::ByteSource;

// ------------------------------------------------------------ failures

struct LoadFailure {
    std::string type;
    std::string message;
};

[[noreturn]] void fail(const char* type, const std::string& message) { throw LoadFailure{ type, message }; }
[[noreturn]] void invalid(const std::string& message) { fail("InvalidDataException", message); }
[[noreturn]] void end_of_stream(const std::string& message) { fail("EndOfStreamException", message); }

const char* const kReadBeyondEnd = messages::header_ends_early();   // v1: .NET's "Unable to read beyond the end of the stream." (DD-012)
const char kTrackEnded[] = "The MIDI track ended unexpectedly.";
const char kEventLimit[] = "The MIDI exceeds the supported 2,147,483,647-event indexed-store limit.";
const int64_t kProgressScale = 10000;

// ------------------------------------------------------------ progress

// A helper thread's progress reports and cancellation checkpoints for one track, in order, so that the loading
// thread can replay them to the monitor exactly as if it had parsed the track itself (prompt 019).
struct ReportEntry {
    int64_t overall_completed, overall_total, stage_completed, stage_total;
    int32_t completed_tracks, total_tracks, stage;   // stage: index into ReportLog::stages; -1 = a cancellation check
};
struct ReportLog {
    std::mutex mutex;   // the helper adds entries while the loading thread already replays the earlier ones
    std::vector<std::string> stages;
    std::vector<ReportEntry> entries;
};

// Progress reports and cancellation checkpoints, placed exactly where v1
// reports and calls ThrowIfCancellationRequested. On a helper thread it records into a log instead (the monitor is
// only ever called from the loading thread), and stops early when the loading thread gives the work up.
class Reporter {
public:
    explicit Reporter(LoadMonitor* monitor) : monitor_(monitor) {}
    Reporter(ReportLog* log, const std::atomic<bool>* abandoned) : log_(log), abandoned_(abandoned) {}
    bool active() const { return monitor_ != nullptr || log_ != nullptr; }
    void check()
    {
        if (abandoned_ && abandoned_->load(std::memory_order_relaxed)) fail(kCancellationType, kCancellationMessage);
        if (log_) {
            std::lock_guard<std::mutex> lock(log_->mutex);
            log_->entries.push_back(ReportEntry{ 0, 0, 0, 0, 0, 0, -1 });
        }
        else if (monitor_ && monitor_->cancellation_requested()) fail(kCancellationType, kCancellationMessage);
    }
    void report(const std::string& stage, int completedTracks, int totalTracks, int64_t overallCompleted,
        int64_t overallTotal, int64_t stageCompleted, int64_t stageTotal)
    {
        if (log_) {
            std::lock_guard<std::mutex> lock(log_->mutex);
            if (log_->stages.empty() || log_->stages.back() != stage) log_->stages.push_back(stage);
            log_->entries.push_back(ReportEntry{ overallCompleted, overallTotal, stageCompleted, stageTotal,
                completedTracks, totalTracks, static_cast<int32_t>(log_->stages.size() - 1) });
        }
        else if (monitor_)
            monitor_->progress(LoadProgress(stage, completedTracks, totalTracks, overallCompleted, overallTotal,
                stageCompleted, stageTotal));
    }
    // Plays a helper thread's log to this (live) reporter from entry `from` on; the helper may still be adding
    // entries. Returns how many entries have been played in all.
    size_t replay(ReportLog& log, size_t from)
    {
        std::vector<ReportEntry> entries;
        std::vector<std::string> stages;
        {
            std::lock_guard<std::mutex> lock(log.mutex);
            if (from >= log.entries.size()) return from;
            entries.assign(log.entries.begin() + static_cast<std::ptrdiff_t>(from), log.entries.end());
            stages = log.stages;
        }
        for (const ReportEntry& e : entries) {
            if (e.stage < 0) check();
            else report(stages[static_cast<size_t>(e.stage)], e.completed_tracks, e.total_tracks,
                e.overall_completed, e.overall_total, e.stage_completed, e.stage_total);
        }
        return from + entries.size();
    }
    // v1 DirectCompactMidiParser.Report: overall progress out of 10,000.
    void report(const std::string& stage, int completedTracks, int totalTracks, int64_t overallCompleted,
        int64_t stageCompleted, int64_t stageTotal)
    {
        report(stage, completedTracks, totalTracks, overallCompleted, kProgressScale, stageCompleted, stageTotal);
    }

private:
    LoadMonitor* monitor_ = nullptr;
    ReportLog* log_ = nullptr;
    const std::atomic<bool>* abandoned_ = nullptr;
};

// floor(completed * scale / total) for 0 < completed < total: v1 computes it
// in decimal and truncates, which is exact for these magnitudes.
int64_t scale_progress(int64_t completed, int64_t total, int64_t scale)
{
    if (completed <= 0 || total <= 0) return 0;
    if (completed >= total) return scale;
    if (completed <= INT64_MAX / scale) return completed * scale / total;
    // 128-bit product, then binary long division (quotient < scale).
    uint64_t a = static_cast<uint64_t>(completed), b = static_cast<uint64_t>(scale);
    uint64_t lo = (a & 0xFFFFFFFFu) * b;
    uint64_t hi = (a >> 32) * b + (lo >> 32);
    lo = (lo & 0xFFFFFFFFu) | (hi << 32);
    hi >>= 32;
    uint64_t divisor = static_cast<uint64_t>(total), remainder = 0, quotient = 0;
    for (int bit = 127; bit >= 0; --bit) {
        uint64_t next = bit >= 64 ? (hi >> (bit - 64)) & 1u : (lo >> bit) & 1u;
        bool carry = (remainder >> 63) != 0;
        remainder = (remainder << 1) | next;
        quotient <<= 1;
        if (carry || remainder >= divisor) { remainder -= divisor; quotient |= 1u; }
    }
    return static_cast<int64_t>(quotient);
}

std::string parsing_stage(int trackIndex, int trackCount)
{
    return "Parsing track " + std::to_string(trackIndex + 1) + " of " + std::to_string(trackCount);
}

const char kInspectingStage[] = "Inspecting large MIDI";

std::string hex2(int value)
{
    static const char kHex[] = "0123456789ABCDEF";
    std::string s;
    s.push_back(kHex[(value >> 4) & 0xF]);
    s.push_back(kHex[value & 0xF]);
    return s;
}

// ------------------------------------------------------------ container

struct Container {
    int64_t start;
    int64_t length;
    bool rmid;
};

bool matches(const uint8_t* bytes, const char* text)
{
    return bytes[0] == static_cast<uint8_t>(text[0]) && bytes[1] == static_cast<uint8_t>(text[1]) &&
        bytes[2] == static_cast<uint8_t>(text[2]) && bytes[3] == static_cast<uint8_t>(text[3]);
}

void read_exactly(ByteSource& source, int64_t offset, uint8_t* buffer, size_t count, const char* error)
{
    size_t done = 0;
    while (done < count) {
        size_t read = source.read_at(offset + static_cast<int64_t>(done), buffer + done, count - done);
        if (read == 0) invalid(error);
        done += read;
    }
}

uint32_t le32(const uint8_t* b)
{
    return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
        (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
}

// Going over chunks reads a few bytes each: Cancel is asked about once per this many of them.
const int kChunksPerCheck = 1024;

// `reporter` (may be null) is only asked about Cancel, in a file of very many chunks.
Container open_container(ByteSource& source, Reporter* reporter = nullptr)
{
    const int64_t length = source.size();
    if (length < 4) return Container{ 0, length, false };
    uint8_t id[4];
    read_exactly(source, 0, id, 4, "The MIDI file header ended unexpectedly.");
    if (!matches(id, "RIFF")) return Container{ 0, length, false };

    if (length < 12) invalid("The RIFF/RMID header is truncated.");
    uint8_t word[4];
    read_exactly(source, 4, word, 4, "The RIFF/RMID chunk length is truncated.");
    uint32_t riffSize = le32(word);
    uint8_t type[4];
    read_exactly(source, 8, type, 4, "The RIFF/RMID type is truncated.");
    if (!matches(type, "RMID")) invalid("The RIFF file is not an RMID MIDI container.");
    if (riffSize < 4) invalid("The RIFF/RMID size is shorter than its form type.");
    int64_t riffEnd = 8 + static_cast<int64_t>(riffSize);
    if (riffEnd > length) invalid("The RIFF/RMID container extends beyond the source file.");

    int64_t position = 12;
    int passed = 0;
    while (position < riffEnd) {
        if (reporter && ++passed % kChunksPerCheck == 0) reporter->check();
        if (riffEnd - position < 8) invalid("The RIFF/RMID chunk header is truncated.");
        uint8_t chunkId[4];
        read_exactly(source, position, chunkId, 4, "The RIFF/RMID chunk header is truncated.");
        read_exactly(source, position + 4, word, 4, "The RIFF/RMID chunk length is truncated.");
        uint32_t chunkLength = le32(word);
        int64_t dataStart = position + 8;
        int64_t dataEnd = dataStart + chunkLength;
        int64_t paddedEnd = dataEnd + (chunkLength & 1u);
        if (paddedEnd > riffEnd) invalid("A RIFF/RMID chunk extends beyond the declared container.");
        if (matches(chunkId, "data")) {
            if (chunkLength == 0) invalid("The RIFF/RMID data chunk is empty.");
            return Container{ dataStart, chunkLength, true };
        }
        position = paddedEnd;
    }
    invalid("The RIFF/RMID container has no MIDI data chunk.");
}

// Sequential view of the SMF payload (v1 BoundedReadStream).
class PayloadStream {
public:
    PayloadStream(ByteSource& source, const Container& c) : source_(source), start_(c.start), length_(c.length) {}
    int64_t length() const { return length_; }
    int64_t position() const { return position_; }
    void seek(int64_t position) { position_ = position; }
    // Reads at a position without moving the stream (the track pre-scan of the parallel parse).
    size_t peek(int64_t position, uint8_t* buffer, size_t count)
    {
        int64_t remaining = length_ - position;
        if (remaining <= 0) return 0;
        return source_.read_at(start_ + position, buffer, static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count), remaining)));
    }
    size_t read(uint8_t* buffer, size_t count)
    {
        int64_t remaining = length_ - position_;
        if (remaining <= 0) return 0;
        size_t requested = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count), remaining));
        size_t read = source_.read_at(start_ + position_, buffer, requested);
        position_ += static_cast<int64_t>(read);
        return read;
    }

private:
    ByteSource& source_;
    int64_t start_;
    int64_t length_;
    int64_t position_ = 0;

public:
    // real_track_end's last search: from where, and what it found.
    int64_t end_searched_from = -1;
    int64_t end_found = -1;
};

// A track's bytes already in memory (read ahead by the loading thread for a helper thread).
class SpanSource : public ByteSource {
public:
    SpanSource(const uint8_t* data, size_t size) : data_(data), size_(size) {}
    int64_t size() const override { return static_cast<int64_t>(size_); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= static_cast<int64_t>(size_)) return 0;
        const size_t n = std::min(count, size_ - static_cast<size_t>(offset));
        std::memcpy(buffer, data_ + offset, n);
        return n;
    }

private:
    const uint8_t* data_;
    size_t size_;
};

// v1 header access through System.IO.BinaryReader.
void require_chunk(PayloadStream& stream, const char* expected)
{
    uint8_t id[4];
    size_t got = 0;
    while (got < 4) {
        size_t n = stream.read(id + got, 4 - got);
        if (n == 0) break;
        got += n;
    }
    if (got != 4 || !matches(id, expected)) invalid(std::string("Expected MIDI chunk ") + expected + ".");
}

uint8_t header_byte(PayloadStream& stream)
{
    uint8_t value;
    if (stream.read(&value, 1) != 1) end_of_stream(kReadBeyondEnd);
    return value;
}

int read_u16be(PayloadStream& stream)
{
    int a = header_byte(stream);
    int b = header_byte(stream);
    return (a << 8) | b;
}

uint32_t read_u32be(PayloadStream& stream)
{
    uint32_t a = header_byte(stream), b = header_byte(stream), c = header_byte(stream), d = header_byte(stream);
    return (a << 24) | (b << 16) | (c << 8) | d;
}

void skip_stream(PayloadStream& stream, uint32_t length, Reporter& reporter)
{
    uint8_t buffer[4096];
    int64_t remaining = length;
    while (remaining > 0) {
        reporter.check();
        size_t read = stream.read(buffer, static_cast<size_t>(std::min<int64_t>(sizeof(buffer), remaining)));
        if (read == 0) end_of_stream("The MIDI header ended unexpectedly.");
        remaining -= static_cast<int64_t>(read);
    }
}

struct Header {
    int format;
    int track_count;
    int division;
};

// read_header's refusal of a format 2 file; the loading functions then open one of its songs (open_sequences).
const char kFormat2Refusal[] = "Format 2 MIDI files contain independent sequences and are not supported in this version.";

// `sequences`: format 2 is accepted (find_sequences).
Header read_header(PayloadStream& stream, Reporter& reporter, bool sequences = false)
{
    require_chunk(stream, "MThd");
    uint32_t headerLength = read_u32be(stream);
    if (headerLength < 6) invalid("The MIDI header is shorter than 6 bytes.");
    Header h;
    h.format = read_u16be(stream);
    h.track_count = read_u16be(stream);
    h.division = read_u16be(stream);
    if (h.format < 0 || h.format > 2)
        invalid("Unsupported Standard MIDI File format " + std::to_string(h.format) + ".");
    if (h.format == 2 && !sequences) invalid(kFormat2Refusal);
    if ((h.division & 0x8000) != 0)
        invalid("SMPTE time division is not supported; this version requires PPQN timing.");
    if (h.division == 0) invalid("The MIDI file declares zero ticks per quarter note.");
    if (h.track_count <= 0) invalid("The MIDI file contains no tracks.");
    if (headerLength > 6) skip_stream(stream, headerLength - 6, reporter);
    return h;
}

// ------------------------------------------------------------ track reader

// v1 TrackReader.Fill checks cancellation before each buffer refill and
// reports progress after it, with the bytes consumed so far.
class FillHook {
public:
    virtual void before_fill() = 0;
    virtual void after_fill(int64_t consumed) = 0;

protected:
    ~FillHook() {}
};

class TrackReader {
public:
    TrackReader(PayloadStream& stream, uint32_t length, uint8_t* buffer, size_t capacity, FillHook& hook)
        : stream_(stream), buffer_(buffer), capacity_(capacity), remaining_(length), hook_(hook) {}

    // The strict reading (v1's rules); LenientReader below is the repairing one (DD-566).
    static constexpr bool kLenient = false;
    bool at_end() const { return position_ == count_ && remaining_ == 0; }
    int64_t consumed() const { return consumed_; }
    bool end_marker() { return false; }
    void require(uint32_t) {}
    void note_loose_end() {}
    void note_value_limited() {}
    void data_ended() {}
    bool interrupting() const { return false; }
    void unread_status() {}
    void note_message_dropped() {}
    bool stop_at_damage(const LoadFailure&) { return false; }
    // the cut is reached; the rest of the track is skipped (the stream ends up after the track, as
    // after a whole reading). True: parse_events stops here.
    bool stop_early()
    {
        position_ = count_;
        if (remaining_ > 0) stream_.seek(stream_.position() + remaining_);
        remaining_ = 0;
        return true;
    }
    // The bytes read but not consumed (the vector note-run path), and consuming `n` of them.
    const uint8_t* window(size_t& available) const { available = count_ - position_; return buffer_ + position_; }
    void advance(size_t n) { position_ += n; consumed_ += static_cast<int64_t>(n); }

    uint8_t read_byte()
    {
        if (position_ == count_) fill();
        ++consumed_;
        return buffer_[position_++];
    }

    uint32_t read_vlq()
    {
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            uint8_t current = read_byte();
            value = (value << 7) | (current & 0x7Fu);
            if ((current & 0x80) == 0) return value;
        }
        invalid("A MIDI variable-length quantity exceeds four bytes.");
    }

    void skip(uint32_t length)
    {
        int64_t remaining = length;
        while (remaining > 0) {
            if (position_ == count_) fill();
            size_t take = static_cast<size_t>(std::min<int64_t>(remaining, static_cast<int64_t>(count_ - position_)));
            position_ += take;
            consumed_ += static_cast<int64_t>(take);
            remaining -= static_cast<int64_t>(take);
        }
    }

    void copy_payload(PayloadSegments& destination, uint32_t length)
    {
        int64_t remaining = length;
        while (remaining > 0) {
            if (position_ == count_) fill();
            size_t take = static_cast<size_t>(std::min<int64_t>(remaining, static_cast<int64_t>(count_ - position_)));
            destination.append(buffer_ + position_, take);
            position_ += take;
            consumed_ += static_cast<int64_t>(take);
            remaining -= static_cast<int64_t>(take);
        }
    }

private:
    void fill()
    {
        hook_.before_fill();
        if (remaining_ <= 0) end_of_stream(kTrackEnded);
        size_t requested = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(capacity_), remaining_));
        count_ = stream_.read(buffer_, requested);
        position_ = 0;
        if (count_ == 0) end_of_stream(kTrackEnded);
        remaining_ -= static_cast<int64_t>(count_);
        hook_.after_fill(consumed_);
    }

    PayloadStream& stream_;
    uint8_t* buffer_;
    size_t capacity_;
    int64_t remaining_;
    FillHook& hook_;
    size_t position_ = 0;
    size_t count_ = 0;
    int64_t consumed_ = 0;
};

// ------------------------------------------------------------ repairing reader (DD-566)
//
// A file the strict reading refuses is read once more, on the loading thread, with LenientReader. It repairs only
// harmless damage, each kind chosen from the user's files:
// - a track whose data ends inside an event (the file is cut off, or its last event is damaged, for example an end
//   marker "FF 2F FF 00" with a length running past the end of the file): the complete events are kept, the
//   incomplete one is dropped;
// - a track's stated length is wrong: the track ends at its end marker when the next track (or the end of the
//   file) follows it, and a track whose stated end falls inside an event or not before a chunk reads on until its
//   end marker, the next track or the end of the file; such a track must not run into a following "MTrk";
// - up to kLooseBytes stray bytes between a track's end marker and its stated end, or a lone delta time at the end
//   of a track, are ignored (the most common damage: a track ending "FF 2F 00 00");
// - a data byte of 128 or more inside a channel message is read as the value 127 (generators that wrote a velocity
//   or controller value above 127; the following events stay in step, which a status byte would not);
// - bytes before the header (a MacBinary header, for example: "MThd" at offset 128) are skipped when "MThd"
//   appears within the first kHeaderSearchBytes bytes; chunks that are not tracks are skipped (the SMF
//   specification asks readers to); a file with fewer tracks than its header names keeps the tracks it has;
// - a file once copied as text (a 0D put before every 0A, or a 0A after every 0D) is read without the added bytes, when
//   the strict reading then accepts all of it (undo_text_copy);
// - a chunk whose name is "MTrk" with one wrong letter is a track when it reads as one and the header names more tracks
//   than the file otherwise has (damaged_track_name);
// - a file a copy has taken every 0D out of: the 0D missing from the header or from a track's length is put back where
//   exactly one place makes the file fit; a header whose format number has one wrong byte (restore_header).
// Still refused: a missing or incomplete header, SMPTE timing (not supported), overlong
// variable-length numbers, data bytes without a running status (beyond v1's repair after metadata), unknown
// system messages, a track that runs into the next one, other bytes where a chunk should start, and no tracks.
// A track these rules still refuse is read again, each try from the track's start, and only that track
// changes:
// 2. a status byte inside a channel message ends that message instead (the incomplete message is dropped and the
//    status byte starts the next event, as on a MIDI cable); chosen from a user file whose drum track holds one
//    note-on cut short by a program change: read this way the track ends exactly at its end marker, in step with
//    the other tracks;
// 3. if that fails too, and the track's stated length ends at the next track (or the file's end), the track keeps
//    its events up to the first damaged byte and the rest of its stated length is skipped (a user file whose
//    generator wrote channel numbers above 16 into the status bytes). A track that runs past its stated length or
//    has no sound stated length is still refused, unless
// 4. an end marker directly before the next "MTrk" (or at the end of the file) shows where the track really ends: then
//    it is cut as in 3 and ends there (user files whose copies lost bytes, so that the stated lengths of
//    the damaged tracks are too long and all others are sound; not for a file's only track). Retry 3 can be switched off (kCutTracksAtDamage below): the user
//    decides whether truly broken tracks may be cut; off, such files keep the strict reading's error.

const bool kCutTracksAtDamage = true;   // retry 3 on (true) or off (false): the one line to change
std::atomic<bool> g_cut_tracks_at_damage{ kCutTracksAtDamage };

const int64_t kLooseBytes = 8;
const int64_t kHeaderSearchBytes = 4096;
const int64_t kZeroTailBytes = 65536;   // a file may end in up to this many zero bytes after its last real track

// Thrown by LenientReader when a track's data ends inside an event (at the end of the file).
struct TrackDataEnded {};

struct TrackRepairs {
    bool cut_short = false;
    bool length_corrected = false;
    bool loose_end = false;
    int64_t values_limited = 0;
    int64_t messages_dropped = 0;
    bool cut_at_damage = false;
};

// How LenientReader reads a track: the first try, then the retries described above.
enum class LenientTry { Limit, Interrupt, CutAtDamage };

// A refusal caused by the track's bytes (not cancelling, memory or the event limit): the retries may try again.
bool track_damage(const LoadFailure& failure)
{
    return failure.type == "InvalidDataException" && failure.message != kEventLimit &&
        failure.message.compare(0, 24, "Memory allocation failed") != 0;
}

bool peek_exactly(PayloadStream& stream, int64_t position, uint8_t* buffer, size_t count)
{
    if (position < 0 || position + static_cast<int64_t>(count) > stream.length()) return false;
    size_t done = 0;
    while (done < count) {
        size_t n = stream.peek(position + static_cast<int64_t>(done), buffer + done, count - done);
        if (n == 0) return false;
        done += n;
    }
    return true;
}

bool printable_id(const uint8_t* id)
{
    for (int i = 0; i < 4; ++i)
        if (id[i] < 0x20 || id[i] > 0x7E) return false;
    return true;
}

bool track_chunk_at(PayloadStream& stream, int64_t position)
{
    uint8_t id[4];
    return peek_exactly(stream, position, id, 4) && matches(id, "MTrk");
}

// Only zero bytes (at most kZeroTailBytes of them) from `position` to the end of the file.
bool zero_tail_at(PayloadStream& stream, int64_t position)
{
    const int64_t remaining = stream.length() - position;
    if (remaining <= 0) return true;
    if (remaining > kZeroTailBytes) return false;
    uint8_t buffer[4096];
    for (int64_t at = position; at < stream.length();) {
        size_t n = static_cast<size_t>(std::min<int64_t>(sizeof(buffer), stream.length() - at));
        if (!peek_exactly(stream, at, buffer, n)) return false;
        for (size_t i = 0; i < n; ++i)
            if (buffer[i] != 0) return false;
        at += static_cast<int64_t>(n);
    }
    return true;
}

// A place where a chunk (or the end of the file) begins: the end of the file, "MTrk", another chunk that fits
// in the file, or only zero bytes up to the end.
bool chunk_boundary_at(PayloadStream& stream, int64_t position)
{
    if (position >= stream.length() || track_chunk_at(stream, position)) return true;
    uint8_t header[8];
    if (peek_exactly(stream, position, header, 8) && printable_id(header)) {
        const uint32_t length = (static_cast<uint32_t>(header[4]) << 24) | (static_cast<uint32_t>(header[5]) << 16) |
            (static_cast<uint32_t>(header[6]) << 8) | header[7];
        if (static_cast<int64_t>(length) <= stream.length() - position - 8) return true;
    }
    return zero_tail_at(stream, position);
}

int64_t real_track_end(PayloadStream& stream, int64_t start);

class LenientReader {
public:
    static constexpr bool kLenient = true;
    // Reads the track whose data starts at the stream's position; `last`: the last track the header names (what
    // follows its stated end does not matter).
    LenientReader(PayloadStream& stream, uint32_t length, bool last, uint8_t* buffer, size_t capacity, FillHook& hook,
        LenientTry how = LenientTry::Limit)
        : stream_(stream), start_(stream.position()), declared_end_(stream.position() + static_cast<int64_t>(length)),
          file_end_(stream.length()), last_(last), buffer_(buffer), capacity_(capacity), hook_(hook),
          position_(stream.position()), window_start_(stream.position()), how_(how),
          bounded_(how == LenientTry::CutAtDamage) {}

    // Whether the last retry may be used: the stated length ends inside the file at the next track or chunk (or this
    // is the last track the header names), so the tracks after this one stay in step.
    bool can_cut_at_damage()
    {
        return declared_end_ <= file_end_ && (last_ || chunk_boundary_at(stream_, declared_end_));
    }

    bool at_end()
    {
        if (bounded_) return position_ >= declared_end_;
        if (position_ >= file_end_) return true;
        if (position_ == declared_end_) return last_ || chunk_boundary_at(stream_, position_);
        return position_ > declared_end_ && track_chunk_here();
    }
    int64_t consumed() const { return position_ - start_; }

    uint8_t read_byte()
    {
        if (bounded_ && position_ >= declared_end_) throw TrackDataEnded();
        if (position_ >= window_start_ + static_cast<int64_t>(window_count_)) fill();
        return buffer_[static_cast<size_t>(position_++ - window_start_)];
    }

    uint32_t read_vlq()
    {
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            uint8_t current = read_byte();
            value = (value << 7) | (current & 0x7Fu);
            if ((current & 0x80) == 0) return value;
        }
        invalid("A MIDI variable-length quantity exceeds four bytes.");
    }

    // The next `length` bytes must be in the file (else the event is incomplete).
    void require(uint32_t length)
    {
        if (static_cast<int64_t>(length) > (bounded_ ? declared_end_ : file_end_) - position_) throw TrackDataEnded();
    }

    // Retry 2: a status byte inside a channel message ends the message; the byte is read again as the next status.
    bool interrupting() const { return how_ == LenientTry::Interrupt; }
    // the cut is reached, but the repairing reading reads on (storing nothing) to find where the track
    // really ends and where the next one starts.
    bool stop_early() { return false; }
    void unread_status() { --position_; }
    void note_message_dropped() { ++repairs.messages_dropped; }
    // Retry 3: a damaged byte ends the track (its events so far are kept); false for other failures.
    bool stop_at_damage(const LoadFailure& failure)
    {
        if (!bounded_ || !track_damage(failure)) return false;
        repairs.cut_at_damage = true;
        next_ = declared_end_;
        return true;
    }
    void skip(uint32_t length)
    {
        require(length);
        position_ += length;
    }
    void copy_payload(PayloadSegments& destination, uint32_t length)
    {
        require(length);
        int64_t remaining = length;
        while (remaining > 0) {
            if (position_ >= window_start_ + static_cast<int64_t>(window_count_)) fill();
            const size_t offset = static_cast<size_t>(position_ - window_start_);
            const size_t take = static_cast<size_t>(std::min<int64_t>(remaining, static_cast<int64_t>(window_count_ - offset)));
            destination.append(buffer_ + offset, take);
            position_ += static_cast<int64_t>(take);
            remaining -= static_cast<int64_t>(take);
        }
    }

    // Called after an end-of-track marker: true when the track ends here.
    bool end_marker()
    {
        if (position_ == declared_end_) { next_ = position_; return true; }
        if (position_ >= file_end_ || track_chunk_here()) {
            repairs.length_corrected = true;
            next_ = position_;
            return true;
        }
        if (position_ < declared_end_ && declared_end_ - position_ <= kLooseBytes && declared_end_ <= file_end_) {
            repairs.loose_end = true;
            next_ = declared_end_;
            return true;
        }
        return false;   // more events follow before the stated end: read on, as the strict reading does
    }
    void note_loose_end() { repairs.loose_end = true; }
    void note_value_limited() { ++repairs.values_limited; }
    void data_ended()
    {
        if (bounded_) {
            repairs.cut_at_damage = true;
            next_ = declared_end_;
            return;
        }
        // An event that claims to go on past the end of the file, while the next track starts further on: the event is what
        // is damaged, and the tracks after it are not given up for it. Retry 3 or 4 cuts this track instead.
        if (cut_tracks_at_damage()) {
            const int64_t end = real_track_end(stream_, start_);
            if (end >= 0 && end < file_end_) end_of_event();
        }
        repairs.cut_short = true;
        next_ = file_end_;
    }

    // After the track: checks a track that ran past its stated length and returns where the next chunk starts.
    int64_t finish(int trackIndex)
    {
        if (next_ < 0) next_ = position_ > declared_end_ || position_ >= file_end_ ? position_ : declared_end_;
        const int64_t end = std::min(position_, file_end_);
        if (end > declared_end_) {
            repairs.length_corrected = true;
            if (track_chunk_between(declared_end_, end))
                invalid("Track " + std::to_string(trackIndex) + " runs into the next track.");
        }
        if (declared_end_ > file_end_) repairs.cut_short = true;
        return next_;
    }

    TrackRepairs repairs;

private:
    // track_chunk_at the position, from the bytes already read when they hold it: a track that runs far past its stated
    // length asks this before every event, and a read of the file each time took minutes for a large one.
    bool track_chunk_here()
    {
        const int64_t at = position_ - window_start_;
        if (at >= 0 && at + 4 <= static_cast<int64_t>(window_count_)) return matches(buffer_ + at, "MTrk");
        return track_chunk_at(stream_, position_);
    }
    // Whether an "MTrk" lies between the two positions. The track is read by now: its buffer serves the search.
    bool track_chunk_between(int64_t from, int64_t end)
    {
        window_start_ = position_;
        window_count_ = 0;
        for (int64_t at = from; at + 4 <= end;) {
            if (at > from) hook_.before_fill();   // Cancel
            const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(capacity_), end - at));
            if (!peek_exactly(stream_, at, buffer_, n)) return false;
            for (size_t i = 0; i + 4 <= n; ++i)
                if (matches(buffer_ + i, "MTrk")) return true;
            at += static_cast<int64_t>(n) - 3;
        }
        return false;
    }

    [[noreturn]] static void end_of_event() { invalid("The MIDI track ended unexpectedly."); }
    void fill()
    {
        hook_.before_fill();
        if (position_ >= file_end_) throw TrackDataEnded();
        window_start_ = position_;
        window_count_ = stream_.peek(position_, buffer_, capacity_);
        if (window_count_ == 0) throw TrackDataEnded();
        hook_.after_fill(consumed());
    }

    PayloadStream& stream_;
    const int64_t start_;
    const int64_t declared_end_;
    const int64_t file_end_;
    const bool last_;
    uint8_t* buffer_;
    size_t capacity_;
    FillHook& hook_;
    int64_t position_;
    int64_t window_start_;
    size_t window_count_ = 0;
    int64_t next_ = -1;
    const LenientTry how_;
    const bool bounded_;
};

// Load-time hook: v1 DirectCompactMidiParser.Load's TrackReader delegate.
class ParseFillHook : public FillHook {
public:
    ParseFillHook(Reporter& reporter, int trackIndex, int trackCount, int64_t priorBytes, int64_t fileLength,
        uint32_t length)
        : reporter_(reporter), track_index_(trackIndex), track_count_(trackCount), prior_bytes_(priorBytes),
          file_length_(fileLength), length_(length) {}
    void before_fill() override { reporter_.check(); }
    void after_fill(int64_t consumed) override
    {
        if (!reporter_.active()) return;
        reporter_.report(parsing_stage(track_index_, track_count_), track_index_, track_count_,
            scale_progress(prior_bytes_ + consumed, file_length_, 6000), consumed, std::max<int64_t>(1, length_));
    }

private:
    Reporter& reporter_;
    int track_index_;
    int track_count_;
    int64_t prior_bytes_;
    int64_t file_length_;
    uint32_t length_;
};

// Preflight hook: v1 MidiLargeFilePreflight.Scan's TrackReader delegate.
class ScanFillHook : public FillHook {
public:
    ScanFillHook(Reporter& reporter, int trackIndex, int trackCount, int64_t trackStart, int64_t fileLength,
        uint32_t length)
        : reporter_(reporter), track_index_(trackIndex), track_count_(trackCount), track_start_(trackStart),
          file_length_(fileLength), length_(length) {}
    void before_fill() override { reporter_.check(); }
    void after_fill(int64_t consumed) override
    {
        reporter_.report(kInspectingStage, track_index_, track_count_, track_start_ + consumed, file_length_,
            consumed, std::max<int64_t>(1, length_));
    }

private:
    Reporter& reporter_;
    int track_index_;
    int track_count_;
    int64_t track_start_;
    int64_t file_length_;
    uint32_t length_;
};

const size_t kTrackBufferSize = 65536;

// ------------------------------------------------------------ status helpers

int channel_data_length(uint8_t status)
{
    int high = status & 0xF0;
    return high == 0xC0 || high == 0xD0 ? 1 : 2;
}

int system_data_length(uint8_t status)
{
    switch (status) {
    case 0xF1: return 1;
    case 0xF2: return 2;
    case 0xF3: return 1;
    case 0xF6: case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: case 0xFE: return 0;
    default: invalid("Unsupported system status 0x" + hex2(status) + ".");
    }
}

bool can_repair_after_meta(uint8_t lastChannelStatus, bool immediatelyAfterMeta, uint8_t firstData)
{
    return immediatelyAfterMeta && firstData < 0x80 && lastChannelStatus >= 0x80 && lastChannelStatus < 0xF0;
}

// ------------------------------------------------------------ display text

// .NET Framework 4.8 Char.IsControl / Char.IsWhiteSpace for UTF-16 code units.
bool is_control(char16_t c) { return c < 0x20 || (c >= 0x7F && c <= 0x9F); }
bool is_white_space(char16_t c)
{
    if (c == 0x20 || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0) return true;
    if (c < 0x1680) return false;
    return c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
        c == 0x202F || c == 0x205F || c == 0x3000;
}

// Strict UTF-8 (UTF8Encoding(false, true)): false on any invalid sequence.
bool decode_utf8_strict(const uint8_t* b, size_t n, std::u16string& out)
{
    size_t i = 0;
    while (i < n) {
        uint32_t c = b[i];
        size_t extra;
        uint32_t lowLimit = 0x80, highLimit = 0xBF;
        if (c < 0x80) { out.push_back(static_cast<char16_t>(c)); ++i; continue; }
        if (c >= 0xC2 && c <= 0xDF) { extra = 1; c &= 0x1F; }
        else if (c >= 0xE0 && c <= 0xEF) {
            extra = 2; if (c == 0xE0) lowLimit = 0xA0; if (c == 0xED) highLimit = 0x9F; c &= 0x0F;
        }
        else if (c >= 0xF0 && c <= 0xF4) {
            extra = 3; if (c == 0xF0) lowLimit = 0x90; if (c == 0xF4) highLimit = 0x8F; c &= 0x07;
        }
        else return false;
        if (i + extra >= n) return false;  // truncated sequence
        for (size_t k = 1; k <= extra; ++k) {
            uint8_t t = b[i + k];
            uint32_t lo = k == 1 ? lowLimit : 0x80;
            uint32_t hi = k == 1 ? highLimit : 0xBF;
            if (t < lo || t > hi) return false;
            c = (c << 6) | (t & 0x3Fu);
        }
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
        }
        else out.push_back(static_cast<char16_t>(c));
        i += extra + 1;
    }
    return true;
}

const int kMaximumStoredBytes = 512;
const size_t kMaximumDisplayCharacters = 128;

std::u16string decode_display_text(const uint8_t* bytes, size_t count, bool& truncated)
{
    truncated = false;
    std::u16string decoded;
    if (!decode_utf8_strict(bytes, count, decoded)) {
        decoded.clear();
        for (size_t i = 0; i < count; ++i) decoded.push_back(static_cast<char16_t>(bytes[i]));
    }
    std::u16string clean;
    bool pendingSpace = false;
    for (char16_t value : decoded) {
        if (is_control(value) || is_white_space(value)) {
            if (!clean.empty()) pendingSpace = true;
            continue;
        }
        if (pendingSpace && clean.size() < kMaximumDisplayCharacters) clean.push_back(u' ');
        pendingSpace = false;
        if (clean.size() == kMaximumDisplayCharacters) {
            truncated = true;
            // DD-044: a character made of two UTF-16 units is cut whole, never in the middle (v1 could end the
            // name with half a character, which shows as a broken glyph).
            if (value >= 0xDC00 && value <= 0xDFFF && clean.back() >= 0xD800 && clean.back() <= 0xDBFF) clean.pop_back();
            break;
        }
        clean.push_back(value);
    }
    return clean;
}

template <class Reader>
std::u16string read_display_text(Reader& reader, uint32_t length, bool& truncated)
{
    uint32_t retained = std::min<uint32_t>(kMaximumStoredBytes, length);
    uint8_t bytes[kMaximumStoredBytes];
    reader.require(length);   // as the inspection: a text running past the end of the file is not read in part
    for (uint32_t i = 0; i < retained; ++i) bytes[i] = reader.read_byte();
    if (length > retained) reader.skip(length - retained);
    bool decodedTruncated;
    std::u16string result = decode_display_text(bytes, retained, decodedTruncated);
    truncated = decodedTruncated || length > retained;
    return result;
}

// ------------------------------------------------------------ track parse

// One track's events before the merge: stored records (micros unused until the merge),
// with the payloads of its long SysEx messages (4 bytes or more) in a per-track store.
struct ParsedTrack {
    EventRecords events;
    PayloadSegments payloads;
    int64_t end_tick = 0;
    TrackMetadata metadata;
    int64_t running_status_repairs = 0;
    bool cut_reached = false;   // read up to the cut only (its sounding notes ended there)
};

struct TrackProgress {
    Reporter& reporter;
    int track_count;
    int64_t prior_bytes;
    int64_t file_length;
    uint32_t declared_length;
    int64_t cut_tick = INT64_MAX;   // (LoadOptions::cut_tick)
};

// The parse state at an event boundary: where a part of a track starts (the split parse of a long track).
struct TrackCursor {
    int64_t offset = 0;          // track bytes before the event
    int64_t tick = 0;
    int64_t records = 0;         // stored events before it
    int64_t long_events = 0;     // stored events with a long payload before it
    int64_t payload_bytes = 0;   // their payload bytes
    int32_t order = 0;           // events (stored or not) before it
    uint8_t running_status = 0;
    uint8_t last_channel_status = 0;
    bool after_meta = false;
};

// What parse_events carries out of a part besides the events: the name and instrument found, the last complete time.
struct PartState {
    bool have_name = false;
    bool have_instrument = false;
    int64_t complete_tick = 0;
    bool cut_reached = false;   // an event at or after the cut was reached (nothing from it on is kept)
};

// Parses events from `start` until the reader's end (the whole track, or one part of it). Its progress reports use
// the reader's consumed() count and `start.order`, so a part reports exactly what the one-pass parse reports there.
template <class Reader>
void parse_events(Reader& reader, int trackIndex, ParsedTrack& out, std::vector<TempoRecord>& tempos,
    const TrackProgress& progress, const TrackCursor& start, PartState& state)
{
    int64_t tick = start.tick;
    uint8_t runningStatus = start.running_status;
    uint8_t lastChannelStatus = start.last_channel_status;
    bool immediatelyAfterMeta = start.after_meta;
    int32_t order = start.order;
    bool haveName = state.have_name, haveInstrument = state.have_instrument;
    const std::string trackText = std::to_string(trackIndex);
    Reporter& reporter = progress.reporter;
    const int64_t stageTotal = std::max<int64_t>(1, progress.declared_length);

    int64_t completeTick = state.complete_tick;   // the time of the last complete event
    // from the first event at or after the cut on nothing is stored; strict readers stop there, the
    // repairing one reads on to the track's real end.
    const int64_t cutTick = progress.cut_tick;
    bool cutReached = state.cut_reached;
#if MIDIBN_VECTOR_PATHS
    constexpr size_t kRunBatch = 256;
    simd::NoteRunEvent runBatch[kRunBatch];
    const simd::NoteParseFn parseRun = simd::kernels().parse;
#endif
    bool dropped = false, statusFollows = false;   // retry 2 (LenientReader only)
    try {
    while (!reader.at_end()) {
        if ((order & 4095) == 0) {
            reporter.check();
            if (reporter.active())
                reporter.report(parsing_stage(trackIndex, progress.track_count), trackIndex, progress.track_count,
                    scale_progress(progress.prior_bytes + reader.consumed(), progress.file_length, 6000),
                    reader.consumed(), stageTotal);
        }
#if MIDIBN_VECTOR_PATHS
        // a run of note events decoded by the vector kernel (strict readings only); it stops before any
        // other event, before the window's last 32 bytes and at the next progress check, so reports, fills, errors
        // and the records stay those of the code below (the reference; MIDIBN_SCALAR=1 uses it alone).
        if constexpr (!Reader::kLenient) {
            if (parseRun && tick <= INT64_MAX / 2) {
                size_t available;
                const uint8_t* bytes = reader.window(available);
                const int64_t room = std::min<int64_t>({ 4096 - (order & 4095), int64_t(kRunBatch),
                    INT32_MAX - out.events.count() });
                if (available >= 32 && room > 0) {
                    size_t produced = 0;
                    uint8_t run = runningStatus;
                    const size_t used = parseRun(bytes, available, run, static_cast<size_t>(room), runBatch, produced);
                    bool runFits = true;   // a run reaching the cut goes the one-event way below
                    if (cutTick != INT64_MAX) {
                        int64_t runEnd = tick;
                        for (size_t k = 0; k < produced; ++k) runEnd += runBatch[k].delta;
                        runFits = runEnd < cutTick;
                    }
                    if (produced > 0 && runFits) {
                        for (size_t k = 0; k < produced; ++k) {   // (a channel message's bytes are its stored word)
                            tick += runBatch[k].delta;
                            out.events.append_word(tick, 0, runBatch[k].packed, static_cast<uint16_t>(trackIndex));
                        }
                        reader.advance(used);
                        runningStatus = run;
                        lastChannelStatus = run;
                        immediatelyAfterMeta = false;
                        completeTick = tick;
                        order += static_cast<int32_t>(produced);
                        continue;
                    }
                }
            }
        }
#endif
        uint32_t delta = statusFollows ? 0 : reader.read_vlq();
        statusFollows = false;
        if (tick > INT64_MAX - static_cast<int64_t>(delta))
            fail("OverflowException", messages::event_time_too_large());
        tick += delta;
        if (tick >= cutTick && !cutReached) {   //
            cutReached = true;
            if (reader.stop_early()) break;
        }
        if (reader.at_end()) {
            if (!Reader::kLenient) invalid("Track " + trackText + " ends after a delta time.");
            reader.note_loose_end();   // DD-566: a lone delta time at the end is ignored
            break;
        }
        uint8_t first = reader.read_byte();
        uint8_t status;
        int firstData = -1;
        bool repaired = false;
        if (first < 0x80) {
            if (runningStatus < 0x80 || runningStatus >= 0xF0) {
                if (!can_repair_after_meta(lastChannelStatus, immediatelyAfterMeta, first))
                    invalid("Invalid running status in track " + trackText + ".");
                status = lastChannelStatus;
                runningStatus = status;
                repaired = true;
            }
            else status = runningStatus;
            firstData = first;
        }
        else {
            status = first;
            if (status < 0xF0) { runningStatus = status; lastChannelStatus = status; }
        }

        TimedRecord record;
        record.tick = tick;
        record.micros = 0;
        record.track = static_cast<uint16_t>(trackIndex);
        record.packed = 0;
        record.metadata = 0;
        if (status == 0xFF) {
            runningStatus = 0;
            uint8_t metaType = reader.read_byte();
            uint32_t length = reader.read_vlq();
            if (metaType == 0x51 && length == 3) {
                int32_t a = reader.read_byte();
                int32_t b = reader.read_byte();
                int32_t c = reader.read_byte();
                int32_t tempo = (a << 16) | (b << 8) | c;
                if (tempo > 0 && !cutReached) tempos.push_back(TempoRecord{ tick, tempo, trackIndex, order });
            }
            else if (!cutReached && ((metaType == 0x03 && !haveName) || (metaType == 0x04 && !haveInstrument))) {
                bool truncated;
                std::u16string text = read_display_text(reader, length, truncated);
                if (!text.empty()) {
                    if (metaType == 0x03) {
                        out.metadata.name = text; out.metadata.name_truncated = truncated; haveName = true;
                    }
                    else {
                        out.metadata.instrument = text; out.metadata.instrument_truncated = truncated; haveInstrument = true;
                    }
                }
            }
            else reader.skip(length);
            immediatelyAfterMeta = true;
            if (metaType == 0x2F && reader.end_marker()) { if (!cutReached) completeTick = tick; break; }   // DD-566 (strict: never)
        }
        else if (status == 0xF0 || status == 0xF7) {
            runningStatus = 0;
            immediatelyAfterMeta = false;
            uint32_t length = reader.read_vlq();
            int prefix = status == 0xF0 ? 1 : 0;
            const int64_t payloadLength = static_cast<int64_t>(length) + prefix;
            if (payloadLength <= 3) {
                // Up to three bytes stay in the record itself (F0 prefix included).
                uint32_t bytes = 0;
                int stored = 0;
                if (prefix != 0) { bytes = 0xF0; stored = 1; }
                for (; stored < payloadLength; ++stored)
                    bytes |= static_cast<uint32_t>(reader.read_byte()) << (8 * stored);
                if (!cutReached) {
                    if (out.events.count() == INT32_MAX) invalid(kEventLimit);
                    record.packed = bytes;
                    record.metadata = RecordMessage::make_metadata(EventKind::SystemExclusive, -1,
                        static_cast<int>(payloadLength), false, status == 0xF7);
                    out.events.append(record);
                }
            }
            else if (cutReached) reader.skip(length);
            else {
                if (prefix != 0) out.payloads.append(static_cast<uint8_t>(0xF0));
                reader.copy_payload(out.payloads, length);
                if (out.events.count() == INT32_MAX) invalid(kEventLimit);
                record.metadata = RecordMessage::make_metadata(EventKind::SystemExclusive, -1, 0, true, status == 0xF7);
                out.events.append_long(record, out.payloads.length());
            }
        }
        else if (status < 0xF0) {
            int dataLength = channel_data_length(status);
            uint8_t firstValue = 0, secondValue = 0;
            int dataOffset = 0;
            if (firstData >= 0) { firstValue = static_cast<uint8_t>(firstData); dataOffset = 1; }
            while (dataOffset < dataLength) {
                uint8_t value = reader.read_byte();
                if (value >= 0x80) {
                    if (!Reader::kLenient)
                        invalid("Unexpected status byte inside a channel message in track " + trackText + ".");
                    if (reader.interrupting()) { reader.unread_status(); dropped = true; break; }
                    value = 0x7F;   // DD-566: a value above 127 is read as 127
                    reader.note_value_limited();
                }
                if (dataOffset == 0) firstValue = value; else secondValue = value;
                ++dataOffset;
            }
            if (dropped) {   // retry 2: the incomplete message is dropped; the status byte follows with no delta time
                reader.note_message_dropped();
                dropped = false;
                statusFollows = true;
                continue;
            }
            if (!cutReached) {
                if (out.events.count() == INT32_MAX) invalid(kEventLimit);
                // Its bytes are its stored word, whose status gives the kind, channel and length again (kWordMetadata).
                out.events.append_word(tick, 0, static_cast<uint32_t>(status) | (static_cast<uint32_t>(firstValue) << 8) |
                    (static_cast<uint32_t>(secondValue) << 16), static_cast<uint16_t>(trackIndex));
                if (repaired) ++out.running_status_repairs;
            }
            immediatelyAfterMeta = false;
        }
        else {
            runningStatus = 0;
            immediatelyAfterMeta = false;
            int dataLength = system_data_length(status);
            uint8_t firstValue = dataLength > 0 ? reader.read_byte() : 0;
            uint8_t secondValue = dataLength > 1 ? reader.read_byte() : 0;
            if (!cutReached) {
                if (out.events.count() == INT32_MAX) invalid(kEventLimit);
                out.events.append_word(tick, 0, static_cast<uint32_t>(status) | (static_cast<uint32_t>(firstValue) << 8) |
                    (static_cast<uint32_t>(secondValue) << 16), static_cast<uint16_t>(trackIndex));
            }
        }
        if (!cutReached) completeTick = tick;
        ++order;
    }
    }
    catch (const TrackDataEnded&) { reader.data_ended(); }   // DD-566: the incomplete last event is dropped
    catch (const LoadFailure& failure) { if (!reader.stop_at_damage(failure)) throw; }   // retry 3
    state.have_name = haveName;
    state.have_instrument = haveInstrument;
    state.complete_tick = completeTick;
    state.cut_reached = cutReached;
}

// ends at `cutTick` the notes of a track cut there that are still sounding: per channel and note, the
// note-ons (velocity above 0) not yet ended by a note-off (or a note-on with velocity 0); a note-off with none
// sounding counts nothing. They are appended in channel order, then note order, each as "8n kk 40" (velocity 64).
// Must run before the track's list is trimmed (EventRecords: nothing may be appended to a trimmed partial segment).
void close_cut_notes(int trackIndex, ParsedTrack& out, int64_t cutTick)
{
    std::vector<int32_t> open(16 * 128, 0);
    const int64_t count = out.events.count();
    for (int64_t i = 0; i < count; ++i) {
        const RecordMessage m = out.events.message_at(i);
        const EventKind kind = m.kind();
        if ((kind != EventKind::NoteOn && kind != EventKind::NoteOff) || m.is_long()) continue;
        const int channel = static_cast<int>(m.packed & 0x0F);
        const int note = static_cast<int>((m.packed >> 8) & 0x7F);
        const int velocity = static_cast<int>((m.packed >> 16) & 0x7F);
        int32_t& sounding = open[static_cast<size_t>(channel * 128 + note)];
        if (kind == EventKind::NoteOn && velocity > 0) ++sounding;
        else if (sounding > 0) --sounding;
    }
    for (int channel = 0; channel < 16; ++channel) {
        const uint8_t status = static_cast<uint8_t>(0x80 | channel);
        for (int note = 0; note < 128; ++note) {
            const uint32_t word = static_cast<uint32_t>(status) | (static_cast<uint32_t>(note) << 8) | (uint32_t(64) << 16);
            for (int32_t k = open[static_cast<size_t>(channel * 128 + note)]; k > 0; --k) {
                if (out.events.count() == INT32_MAX) invalid(kEventLimit);
                out.events.append_word(cutTick, 0, word, static_cast<uint16_t>(trackIndex));
            }
        }
    }
    out.end_tick = cutTick;
    out.cut_reached = true;
}

// The end of a track's parse: its last progress report and its end time.
void finish_track(int trackIndex, ParsedTrack& out, const TrackProgress& progress, const PartState& state)
{
    Reporter& reporter = progress.reporter;
    const int64_t stageTotal = std::max<int64_t>(1, progress.declared_length);
    if (reporter.active())
        reporter.report(parsing_stage(trackIndex, progress.track_count), trackIndex + 1, progress.track_count,
            scale_progress(progress.prior_bytes + progress.declared_length, progress.file_length, 6000),
            progress.declared_length, stageTotal);
    out.end_tick = state.complete_tick;
    if (state.cut_reached) close_cut_notes(trackIndex, out, progress.cut_tick);   //
}

template <class Reader>
void parse_track(Reader& reader, int trackIndex, ParsedTrack& out, std::vector<TempoRecord>& tempos,
    const TrackProgress& progress)
{
    PartState state;
    parse_events(reader, trackIndex, out, tempos, progress, TrackCursor(), state);
    finish_track(trackIndex, out, progress, state);
}

// ------------------------------------------------------------ parallel track parsing (prompt 019)
//
// Tracks are independent until the merge, so helper threads parse them at the same time. Only the loading thread
// reads the file (a ByteSource need not allow reads from several threads); it reads a track's bytes ahead into
// memory and hands them to a helper, which parses them exactly as the loading thread would and records its progress
// reports and cancellation checks. The loading thread then takes the tracks in file order: it replays each track's
// records to the monitor, adds the track to the totals and its tempo changes to the tempo list, as before. So the
// song, every progress report, every cancellation check and every error are the same as parsing on one thread.
// Bounded memory: at most the read-ahead window of raw track bytes is held at once; a track longer than a quarter
// of the window is parsed on the loading thread straight from the file (a file with one large track uses no
// helper and no extra memory). If memory runs out on the way, the work from that track on is dropped and parsed
// again on the loading thread, as before.

struct ParseTotals {
    int64_t bytes = 0;
    int64_t events = 0;
    int64_t repairs = 0;
    int64_t end_tick = 0;
    bool cut = false;   // some track was read up to the cut only
    void add(const ParsedTrack& parsed, uint32_t length)
    {
        if (parsed.cut_reached) cut = true;
        bytes += length;
        events += parsed.events.count();
        repairs += parsed.running_status_repairs;
        if (events > INT32_MAX) invalid(kEventLimit);
        if (parsed.end_tick > end_tick) end_tick = parsed.end_tick;
    }
};

// One track handed to a helper (the parallel parse and, since an earlier change, the parallel inspection).
struct TrackJob {
    int track = 0;
    uint32_t length = 0;
    int64_t header = 0;        // stream position of the track's "MTrk"
    int64_t prior_bytes = 0;   // track bytes before this track
    std::unique_ptr<uint8_t[]> raw;
    size_t raw_size = 0;
    ReportLog log;
    std::exception_ptr error;
    bool out_of_memory = false;
    bool done = false;
};

struct ParseJob : TrackJob {
    std::vector<TempoRecord> tempos;
};

// The helper threads. `work(job, buffer, abandoned)` does one job with the helper's own track buffer (null when the
// helper could not get one); `abandoned` is set when the loading thread gives the work up.
template <class Job, class Work>
class TrackPool {
public:
    explicit TrackPool(Work work) : work_job_(work) {}
    ~TrackPool() { stop(); }
    TrackPool(const TrackPool&) = delete;
    TrackPool& operator=(const TrackPool&) = delete;

    // Starts the helpers through the platform layer (ARCHITECTURE.md §8). Returns how many started (fewer when the
    // system refuses more).
    int start(int count, platform::EngineServices& services)
    {
        try { threads_.reserve(static_cast<size_t>(count)); }   // so that keeping a started helper cannot fail
        catch (const std::bad_alloc&) { return 0; }
        for (int i = 0; i < count; ++i) {
            try {
                platform::PlatformError error;
                std::unique_ptr<platform::Thread> thread = services.start_thread([this]() { run(); },
                    platform::ThreadPriority::Normal, "MIDI loader track parser", error);
                if (!thread) break;
                threads_.push_back(std::move(thread));
            }
            catch (const std::bad_alloc&) { break; }
        }
        return static_cast<int>(threads_.size());
    }
    void submit(Job* job)
    {
        { std::lock_guard<std::mutex> lock(mutex_); queue_.push_back(job); }
        work_.notify_one();
    }
    // Waits until `job` is done. Meanwhile, every 50 ms, calls `meanwhile` (the loading thread plays the progress
    // recorded so far, which includes the cancellation checks), so Cancel and the progress display stay responsive
    // while a helper parses a big track.
    template <class Meanwhile>
    void wait(Job* job, Meanwhile meanwhile)
    {
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex_);
                if (done_.wait_for(lock, std::chrono::milliseconds(50), [job]() { return job->done; })) return;
            }
            meanwhile();
        }
    }
    // Gives up queued work, makes running work stop at its next check, and waits for every helper.
    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            queue_.clear();
        }
        abandoned_.store(true);
        work_.notify_all();
        for (std::unique_ptr<platform::Thread>& thread : threads_) thread->join();
        threads_.clear();
    }

private:
    void run()
    {
        std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[kTrackBufferSize]);
        for (;;) {
            Job* job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                work_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                job = queue_.front();
                queue_.pop_front();
            }
            try { work_job_(*job, buffer.get(), abandoned_); }
            catch (const std::bad_alloc&) { job->out_of_memory = true; }
            catch (...) { job->error = std::current_exception(); }
            job->raw.reset();
            { std::lock_guard<std::mutex> lock(mutex_); job->done = true; }
            done_.notify_all();
        }
    }

    Work work_job_;
    std::vector<std::unique_ptr<platform::Thread>> threads_;
    std::mutex mutex_;
    std::condition_variable work_;
    std::condition_variable done_;
    std::deque<Job*> queue_;
    bool stopping_ = false;
    std::atomic<bool> abandoned_{ false };
};

struct TrackSpan {
    int64_t header;     // stream position of the track's "MTrk"
    uint32_t length;
};

// The automatic helper count (parse_threads 0), shared by the parallel inspection, parse and merge: one helper per
// processor this program may use (so a PC or a program limited to one processor, as the few-processor setting counts
// them, starts none), at most 32. (It was at most 8; on a 12-thread PC, 12 helpers loaded the biggest test files 4 to
// 11 % faster with the same memory: internal design notes.)
int automatic_thread_count(const LoadOptions& options)
{
    return static_cast<int>(std::min<uint32_t>(options.threads->usable_processors(), 32u));
}

// Hands tracks from the stream's position on to helper threads, as described above. Stops at the first track whose
// chunk header is not a complete "MTrk" chunk inside the file (those go to the one-thread loop, which reports them as
// before). Returns how many tracks it did (0: nothing done); the stream is then at the next track's header.
// `work(job, buffer, abandoned)` does a job on a helper; `take(job)` uses a finished job on the loading thread, in
// file order (and rethrows its error); `here(t)` does track t on this thread, from the stream's position, exactly as
// the one-thread loop does; `give_up(t)` throws away a helper's work on track t after memory ran out.
template <class Job, class Work, class Take, class Here, class GiveUp>
int run_tracks_in_parallel(PayloadStream& stream, const LoadOptions& options, int trackCount, Reporter& reporter,
    Work work, Take take, Here here, GiveUp give_up)
{
    if (options.threads == nullptr) return 0;   // no thread starter: every track on this thread
    int threads = options.parse_threads;
    if (threads == 0) threads = automatic_thread_count(options);
    if (threads <= 1 || trackCount < 2) return 0;
    const int64_t window = options.parse_window_bytes > 0 ? options.parse_window_bytes
                                                          : (sizeof(void*) >= 8 ? 256 : 64) * (int64_t(1) << 20);
    const int64_t longTrack = std::max<int64_t>(1, window / 4);

    std::vector<TrackSpan> spans;
    std::vector<int64_t> prior;   // track bytes before each track: the progress figures of the one-thread loop
    int64_t position = stream.position();
    int64_t bytes = 0;
    int shareable = 0;
    try {
        while (static_cast<int>(spans.size()) < trackCount) {
            uint8_t header[8];
            if (stream.peek(position, header, 8) != 8 || !matches(header, "MTrk")) break;
            const uint32_t length = (static_cast<uint32_t>(header[4]) << 24) | (static_cast<uint32_t>(header[5]) << 16) |
                (static_cast<uint32_t>(header[6]) << 8) | header[7];
            if (static_cast<int64_t>(length) > stream.length() - position - 8) break;
            spans.push_back(TrackSpan{ position, length });
            prior.push_back(bytes);
            if (static_cast<int64_t>(length) <= longTrack) ++shareable;
            position += 8 + static_cast<int64_t>(length);
            bytes += length;
        }
    }
    catch (const std::bad_alloc&) { return 0; }
    if (shareable < 2) return 0;   // nothing to share out: no helper threads, no extra memory

    std::deque<std::unique_ptr<Job>> pending;   // tracks read ahead, in file order (outlives the pool)
    TrackPool<Job, Work> pool(work);
    if (pool.start(std::min(threads, shareable), *options.threads) == 0) return 0;

    size_t nextRead = 0, nextUse = 0;
    int64_t inFlight = 0;
    bool readAheadFailed = false;
    // The oldest track not yet taken: its progress records are played to the monitor as they come (the one-thread
    // loop's check before each track first), also while this thread reads further tracks ahead, so that Cancel and
    // the progress display stay responsive.
    bool frontChecked = false;
    size_t frontPlayed = 0;
    auto playFront = [&]() {
        if (pending.empty()) return;
        if (!frontChecked) { frontChecked = true; reporter.check(); }
        frontPlayed = reporter.replay(pending.front()->log, frontPlayed);
    };
    const size_t kReadSlice = size_t(4) << 20;
    while (nextUse < spans.size()) {
        while (!readAheadFailed && nextRead < spans.size()) {
            const TrackSpan& span = spans[nextRead];
            if (static_cast<int64_t>(span.length) > longTrack) break;
            if (inFlight > 0 && inFlight + span.length > window) break;
            // The track read now will be the oldest one: its check before the track comes first, as in the
            // one-thread loop, so a Cancel pressed while it is read ahead is seen at once.
            if (pending.empty() && !frontChecked) { frontChecked = true; reporter.check(); }
            try {
                std::unique_ptr<Job> job(new Job);
                job->raw.reset(new uint8_t[std::max<uint32_t>(1, span.length)]);
                stream.seek(span.header + 8);
                size_t got = 0;
                while (got < span.length) {
                    const size_t n = stream.read(job->raw.get() + got, std::min<size_t>(span.length - got, kReadSlice));
                    if (n == 0) break;
                    got += n;
                    playFront();
                }
                job->raw_size = got;
                job->track = static_cast<int>(nextRead);
                job->length = span.length;
                job->header = span.header;
                job->prior_bytes = prior[nextRead];
                pending.push_back(std::move(job));
            }
            catch (const std::bad_alloc&) { readAheadFailed = true; break; }
            pool.submit(pending.back().get());
            inFlight += span.length;
            ++nextRead;
        }
        if (nextUse == nextRead) {
            if (readAheadFailed) break;   // out of memory for reading ahead: the rest on this thread, as before
            stream.seek(spans[nextUse].header);   // a long track: parsed here, straight from the file
            here(static_cast<int>(nextUse));
            ++nextUse;
            ++nextRead;
            continue;
        }
        Job& job = *pending.front();
        pool.wait(&job, playFront);
        // Out of memory: from this track on again on this thread, as before. (Progress already shown for this track
        // is then shown once more; the song is unaffected.)
        if (job.out_of_memory) break;
        playFront();   // the rest of the track's records
        frontChecked = false;
        frontPlayed = 0;
        take(job);
        inFlight -= job.length;
        pending.pop_front();
        ++nextUse;
    }
    pool.stop();
    for (size_t t = nextUse; t < nextRead; ++t) give_up(static_cast<int>(t));   // after running out of memory
    pending.clear();
    stream.seek(nextUse < spans.size() ? spans[nextUse].header : position);
    return static_cast<int>(nextUse);
}

// The parallel parse: parse_track on the helpers. `parse_here(t)` parses track t on this thread, from the stream's
// position, exactly as the one-thread loop does.
template <class ParseHere>
int parse_tracks_in_parallel(PayloadStream& stream, const LoadOptions& options, int trackCount, int64_t fileLength,
    std::vector<ParsedTrack>& tracks, std::vector<TempoRecord>& tempos, Reporter& reporter, ParseTotals& totals,
    ParseHere parse_here)
{
    const bool logging = reporter.active();
    const int64_t cutTick = options.cut_tick;   //
    auto work = [&tracks, trackCount, fileLength, logging, cutTick](ParseJob& job, uint8_t* buffer,
                    const std::atomic<bool>& abandoned) {
        if (!buffer) throw std::bad_alloc();
        SpanSource span(job.raw.get(), job.raw_size);
        PayloadStream in(span, Container{ 0, job.length, false });
        Reporter helper(logging ? &job.log : nullptr, &abandoned);
        ParseFillHook hook(helper, job.track, trackCount, job.prior_bytes, fileLength, job.length);
        TrackReader reader(in, job.length, buffer, kTrackBufferSize, hook);
        ParsedTrack& out = tracks[static_cast<size_t>(job.track)];
        parse_track(reader, job.track, out, job.tempos,
            TrackProgress{ helper, trackCount, job.prior_bytes, fileLength, job.length, cutTick });
        out.events.trim();
        out.payloads.trim_last_segment();
    };
    auto take = [&](ParseJob& job) {
        if (job.error) std::rethrow_exception(job.error);
        tempos.insert(tempos.end(), job.tempos.begin(), job.tempos.end());
        totals.add(tracks[static_cast<size_t>(job.track)], job.length);
    };
    auto give_up = [&tracks](int t) { tracks[static_cast<size_t>(t)] = ParsedTrack(); };
    return run_tracks_in_parallel<ParseJob>(stream, options, trackCount, reporter, work, take, parse_here, give_up);
}

// ------------------------------------------------------------ split parse of a long track
//
// A long track used to be parsed on the loading thread alone. Now the loading thread reads it in parts of a few MB,
// walks each part's event lengths only (scan_track_events: no events built) to find where the next part starts and
// the parse state there (TrackCursor), and hands the parts to helper threads, which parse them exactly as the one-pass
// parse would (the same progress reports and cancellation checks, recorded and replayed in order). Parts end where
// the track's stored events fill whole segments, so the loading thread joins a part by taking over its memory, without
// copying. Anything the strict reading would refuse or that does not fit a part (a damaged byte, an overlong number,
// an event longer than a part, the end of the file) stops the splitting: the parts before it are joined and the rest
// of the track is parsed on the loading thread from there, as before, so the song, the errors and every report stay
// the same. Memory: at most a few parts of raw bytes are held at once (within the read-ahead window).

int parse_helper_threads(const LoadOptions& options)
{
    if (options.threads == nullptr) return 0;
    int threads = options.parse_threads;
    if (threads == 0) threads = automatic_thread_count(options);
    return threads;
}

int64_t parse_window(const LoadOptions& options)
{
    return options.parse_window_bytes > 0 ? options.parse_window_bytes : (sizeof(void*) >= 8 ? 256 : 64) * (int64_t(1) << 20);
}

// A track part read from memory or the stream, as TrackReader reads a whole track: `base` track bytes come before it,
// `remaining` bytes belong to it. Its buffer refills fall where the whole track's would (every kTrackBufferSize bytes
// of the track, and at the track's end), and only those call the hook, so its reports match the one-pass parse's.
class PartReader {
public:
    PartReader(PayloadStream& stream, int64_t base, int64_t remaining, int64_t trackLength, uint8_t* buffer,
        size_t capacity, FillHook& hook)
        : stream_(stream), buffer_(buffer), capacity_(capacity), remaining_(remaining), track_length_(trackLength),
          hook_(hook), consumed_(base) {}

    static constexpr bool kLenient = false;
    bool at_end() const { return position_ == count_ && remaining_ == 0; }
    int64_t consumed() const { return consumed_; }
    bool end_marker() { return false; }
    void require(uint32_t) {}
    void note_loose_end() {}
    void note_value_limited() {}
    void data_ended() {}
    bool interrupting() const { return false; }
    void unread_status() {}
    void note_message_dropped() {}
    bool stop_at_damage(const LoadFailure&) { return false; }
    // the cut is reached; the caller (parse_long_track) moves the stream past the track.
    bool stop_early() { return true; }
    // The bytes read but not consumed (the vector note-run path), and consuming `n` of them.
    const uint8_t* window(size_t& available) const { available = count_ - position_; return buffer_ + position_; }
    void advance(size_t n) { position_ += n; consumed_ += static_cast<int64_t>(n); }

    uint8_t read_byte()
    {
        if (position_ == count_) fill();
        ++consumed_;
        return buffer_[position_++];
    }
    uint32_t read_vlq()
    {
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            uint8_t current = read_byte();
            value = (value << 7) | (current & 0x7Fu);
            if ((current & 0x80) == 0) return value;
        }
        invalid("A MIDI variable-length quantity exceeds four bytes.");
    }
    void skip(uint32_t length)
    {
        int64_t remaining = length;
        while (remaining > 0) {
            if (position_ == count_) fill();
            size_t take = static_cast<size_t>(std::min<int64_t>(remaining, static_cast<int64_t>(count_ - position_)));
            position_ += take;
            consumed_ += static_cast<int64_t>(take);
            remaining -= static_cast<int64_t>(take);
        }
    }
    void copy_payload(PayloadSegments& destination, uint32_t length)
    {
        int64_t remaining = length;
        while (remaining > 0) {
            if (position_ == count_) fill();
            size_t take = static_cast<size_t>(std::min<int64_t>(remaining, static_cast<int64_t>(count_ - position_)));
            destination.append(buffer_ + position_, take);
            position_ += take;
            consumed_ += static_cast<int64_t>(take);
            remaining -= static_cast<int64_t>(take);
        }
    }

private:
    void fill()
    {
        const int64_t inBuffer = consumed_ % static_cast<int64_t>(capacity_);
        const bool reported = inBuffer == 0 || consumed_ >= track_length_;
        if (reported) hook_.before_fill();
        if (remaining_ <= 0) end_of_stream(kTrackEnded);
        size_t requested = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(capacity_) - inBuffer, remaining_));
        count_ = stream_.read(buffer_, requested);
        position_ = 0;
        if (count_ == 0) end_of_stream(kTrackEnded);
        remaining_ -= static_cast<int64_t>(count_);
        if (reported) hook_.after_fill(consumed_);
    }

    PayloadStream& stream_;
    uint8_t* buffer_;
    size_t capacity_;
    int64_t remaining_;
    int64_t track_length_;
    FillHook& hook_;
    size_t position_ = 0;
    size_t count_ = 0;
    int64_t consumed_;
};

enum class TrackScanStop {
    Stopped,     // at_boundary returned false
    DataEnd,     // the next event does not end inside the data
    Irregular    // the strict reading refuses the next event (or would stop at it): parse it the usual way
};

// 0: complete; 1: the data ends inside the number; 2: longer than four bytes.
inline int scan_vlq(const uint8_t* data, size_t size, size_t& at, uint32_t& value)
{
    value = 0;
    for (int i = 0; i < 4; ++i) {
        if (at >= size) return 1;
        const uint8_t b = data[at++];
        value = (value << 7) | (b & 0x7Fu);
        if ((b & 0x80) == 0) return 0;
    }
    return 2;
}

// The pre-scan of the split parse (reusable, for example by the inspection): walks the events of `data` (a track's
// bytes from `cursor.offset` on) by their lengths only, with the strict reading's rules (parse_events with
// TrackReader), keeping `cursor` at the next event. `at_boundary(cursor)` is called at each event boundary, the first
// included; returning false stops the walk there. `vector_group` (a power of two, or 0): at_boundary returns true at
// every boundary before the data's end whose record count is not a multiple of it, so the vector note-run path
// may walk such boundaries without calling it.
template <class AtBoundary>
TrackScanStop scan_track_events(const uint8_t* data, size_t size, TrackCursor& cursor, AtBoundary at_boundary,
    int64_t vector_group = 0)
{
    size_t p = 0;
#if MIDIBN_VECTOR_PATHS
    const simd::NoteParseFn parseRun = vector_group > 0 ? simd::kernels().parse : nullptr;
    simd::NoteRunEvent runBatch[256];
#else
    (void)vector_group;
#endif
    for (;;) {
        if (!at_boundary(static_cast<const TrackCursor&>(cursor))) return TrackScanStop::Stopped;
#if MIDIBN_VECTOR_PATHS
        if (parseRun && cursor.tick <= INT64_MAX / 2 && size - p >= 32) {
            // Up to the next record count that is a multiple of vector_group (at_boundary sees that one).
            const int64_t room = std::min<int64_t>({ vector_group - (cursor.records & (vector_group - 1)), int64_t(256),
                INT32_MAX - cursor.records });
            size_t produced = 0;
            uint8_t run = cursor.running_status;
            const size_t used = room > 0 ? parseRun(data + p, size - p, run, static_cast<size_t>(room), runBatch, produced) : 0;
            if (produced > 0) {
                int64_t tick = cursor.tick;
                for (size_t k = 0; k < produced; ++k) tick += runBatch[k].delta;
                cursor.offset += static_cast<int64_t>(used);
                cursor.tick = tick;
                cursor.records += static_cast<int64_t>(produced);
                cursor.order += static_cast<int32_t>(produced);
                cursor.running_status = run;
                cursor.last_channel_status = run;
                cursor.after_meta = false;
                p += used;
                continue;
            }
        }
#endif
        size_t q = p;
        uint32_t delta;
        int r = scan_vlq(data, size, q, delta);
        if (r != 0) return r == 1 ? TrackScanStop::DataEnd : TrackScanStop::Irregular;
        if (cursor.tick > INT64_MAX - static_cast<int64_t>(delta)) return TrackScanStop::Irregular;
        if (q >= size) return TrackScanStop::DataEnd;
        const uint8_t first = data[q++];
        uint8_t running = cursor.running_status, lastChannel = cursor.last_channel_status;
        bool afterMeta = cursor.after_meta;
        uint8_t status;
        int firstData = -1;
        if (first < 0x80) {
            if (running < 0x80 || running >= 0xF0) {
                if (!can_repair_after_meta(lastChannel, afterMeta, first)) return TrackScanStop::Irregular;
                status = lastChannel;
                running = status;
            }
            else status = running;
            firstData = first;
        }
        else {
            status = first;
            if (status < 0xF0) { running = status; lastChannel = status; }
        }
        int64_t records = cursor.records, longEvents = cursor.long_events, payloadBytes = cursor.payload_bytes;
        if (status == 0xFF) {
            running = 0;
            if (q >= size) return TrackScanStop::DataEnd;
            ++q;   // the meta type
            uint32_t length;
            r = scan_vlq(data, size, q, length);
            if (r != 0) return r == 1 ? TrackScanStop::DataEnd : TrackScanStop::Irregular;
            if (length > size - q) return TrackScanStop::DataEnd;
            q += length;
            afterMeta = true;
        }
        else if (status == 0xF0 || status == 0xF7) {
            running = 0;
            afterMeta = false;
            uint32_t length;
            r = scan_vlq(data, size, q, length);
            if (r != 0) return r == 1 ? TrackScanStop::DataEnd : TrackScanStop::Irregular;
            if (length > size - q) return TrackScanStop::DataEnd;
            q += length;
            if (records == INT32_MAX) return TrackScanStop::Irregular;
            ++records;
            const int64_t payloadLength = static_cast<int64_t>(length) + (status == 0xF0 ? 1 : 0);
            if (payloadLength > 3) { ++longEvents; payloadBytes += payloadLength; }
        }
        else if (status < 0xF0) {
            const size_t need = static_cast<size_t>(channel_data_length(status) - (firstData >= 0 ? 1 : 0));
            if (need > size - q) return TrackScanStop::DataEnd;
            for (size_t k = 0; k < need; ++k)
                if (data[q + k] >= 0x80) return TrackScanStop::Irregular;
            q += need;
            if (records == INT32_MAX) return TrackScanStop::Irregular;
            ++records;
            afterMeta = false;
        }
        else {
            running = 0;
            afterMeta = false;
            size_t need;
            switch (status) {
            case 0xF1: case 0xF3: need = 1; break;
            case 0xF2: need = 2; break;
            case 0xF6: case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: case 0xFE: need = 0; break;
            default: return TrackScanStop::Irregular;
            }
            if (need > size - q) return TrackScanStop::DataEnd;
            q += need;
            if (records == INT32_MAX) return TrackScanStop::Irregular;
            ++records;
        }
        cursor.offset += static_cast<int64_t>(q - p);
        cursor.tick += delta;
        cursor.records = records;
        cursor.long_events = longEvents;
        cursor.payload_bytes = payloadBytes;
        ++cursor.order;
        cursor.running_status = running;
        cursor.last_channel_status = lastChannel;
        cursor.after_meta = afterMeta;
        p = q;
    }
}

struct PartJob : TrackJob {
    TrackCursor start, end;
    ParsedTrack part;
    std::vector<TempoRecord> tempos;
    PartState state;
};

// Parses the long track whose data starts at the stream's position into `out` (its tempo changes added to `tempos`),
// as parse_track with a TrackReader would, using helper threads. Returns false, having changed nothing, when it does
// not apply (no helpers, a shorter track, a track running past the file's end); the stream is then unmoved.
bool parse_long_track(PayloadStream& stream, const LoadOptions& options, int trackIndex, int trackCount, uint32_t length,
    int64_t priorBytes, int64_t fileLength, Reporter& reporter, ParsedTrack& out, std::vector<TempoRecord>& tempos,
    uint8_t* buffer)
{
    const int threads = parse_helper_threads(options);
    if (threads <= 1) return false;
    const int64_t window = parse_window(options);
    const int64_t target = std::max<int64_t>(16384, std::min<int64_t>(window / 64, int64_t(4) << 20));
    const int64_t trackLength = static_cast<int64_t>(length);
    const int64_t dataStart = stream.position();
    if (trackLength < 4 * target || trackLength > stream.length() - dataStart) return false;
    const int64_t capacity = target + target / 4;
    const size_t maxPending = static_cast<size_t>(std::max<int64_t>(2,
        std::min<int64_t>(window / (2 * capacity), 2 * static_cast<int64_t>(threads) + 2)));

    std::vector<uint8_t> carry;   // read bytes after the last part handed out
    try { carry.reserve(static_cast<size_t>(capacity)); }
    catch (const std::bad_alloc&) { return false; }

    const bool logging = reporter.active();
    auto work = [=](PartJob& job, uint8_t* helperBuffer, const std::atomic<bool>& abandoned) {
        if (!helperBuffer) throw std::bad_alloc();
        SpanSource span(job.raw.get(), job.raw_size);
        PayloadStream in(span, Container{ 0, static_cast<int64_t>(job.raw_size), false });
        Reporter helper(logging ? &job.log : nullptr, &abandoned);
        ParseFillHook hook(helper, trackIndex, trackCount, priorBytes, fileLength, length);
        PartReader reader(in, job.start.offset, job.end.offset - job.start.offset, trackLength, helperBuffer,
            kTrackBufferSize, hook);
        job.part.events.set_long_base(job.start.long_events);
        parse_events(reader, trackIndex, job.part, job.tempos,
            TrackProgress{ helper, trackCount, priorBytes, fileLength, length }, job.start, job.state);
        job.part.events.trim();
    };
    std::deque<std::unique_ptr<PartJob>> pending;   // parts handed out, in order (outlives the pool)
    TrackPool<PartJob, decltype(work)> pool(work);
    if (pool.start(threads, *options.threads) == 0) return false;

    std::vector<TempoRecord> trackTempos;
    PartState state;
    TrackCursor cursor;        // where the next part starts
    int64_t readTo = 0;        // track bytes read from the stream
    bool here = false;         // the rest, from `cursor`, is parsed on this thread
    size_t frontPlayed = 0;
    auto playFront = [&]() {
        if (!pending.empty()) frontPlayed = reporter.replay(pending.front()->log, frontPlayed);
    };
    // Joins the oldest part (false: it must be parsed again, here: out of memory, or an unexpected count).
    auto join = [&](PartJob& job) -> bool {
        if (job.out_of_memory) return false;
        if (job.error) std::rethrow_exception(job.error);
        if (job.part.events.count() != job.end.records - job.start.records ||
            job.part.events.long_event_count() != job.end.long_events - job.start.long_events ||
            job.part.payloads.length() != job.end.payload_bytes - job.start.payload_bytes ||
            out.events.count() != job.start.records || out.payloads.length() != job.start.payload_bytes)
            return false;
        out.payloads.append(job.part.payloads);
        out.events.adopt(job.part.events, job.start.payload_bytes);
        trackTempos.insert(trackTempos.end(), job.tempos.begin(), job.tempos.end());
        if (!state.have_name && job.state.have_name) {
            out.metadata.name = job.part.metadata.name;
            out.metadata.name_truncated = job.part.metadata.name_truncated;
            state.have_name = true;
        }
        if (!state.have_instrument && job.state.have_instrument) {
            out.metadata.instrument = job.part.metadata.instrument;
            out.metadata.instrument_truncated = job.part.metadata.instrument_truncated;
            state.have_instrument = true;
        }
        out.running_status_repairs += job.part.running_status_repairs;
        state.complete_tick = job.state.complete_tick;
        if (options.split_statistics) ++options.split_statistics->parts;
        return true;
    };
    auto takeFront = [&]() {
        PartJob& job = *pending.front();
        pool.wait(&job, playFront);
        playFront();   // the rest of the part's records (then its error, if any)
        frontPlayed = 0;
        if (!join(job)) {
            // (Progress already shown for this part is shown once more; the song is unaffected.)
            cursor = job.start;
            here = true;
            pool.stop();
            pending.clear();
            return;
        }
        pending.pop_front();
    };
    const size_t kReadSlice = size_t(4) << 20;
    const int64_t kAligned = RecordSegments::kSegmentCapacity - 1;
    while (!here && cursor.offset < trackLength) {
        while (!here && pending.size() >= maxPending) takeFront();
        if (here) break;
        const int64_t want = std::min<int64_t>(capacity, trackLength - cursor.offset);
        std::unique_ptr<PartJob> job;
        try {
            job.reset(new PartJob);
            job->raw.reset(new uint8_t[static_cast<size_t>(want)]);
        }
        catch (const std::bad_alloc&) { here = true; break; }
        if (!carry.empty()) std::memcpy(job->raw.get(), carry.data(), carry.size());
        size_t got = carry.size();
        stream.seek(dataStart + readTo);
        bool shortRead = false;
        while (static_cast<int64_t>(got) < want) {
            const size_t n = stream.read(job->raw.get() + got, std::min<size_t>(static_cast<size_t>(want) - got, kReadSlice));
            if (n == 0) { shortRead = true; break; }
            got += n;
            readTo += static_cast<int64_t>(n);
            playFront();
        }
        const int64_t partStart = cursor.offset;
        TrackCursor walk = cursor, cut = cursor;
        const TrackScanStop stop = scan_track_events(job->raw.get(), got, walk, [&](const TrackCursor& at) {
            if (at.offset == trackLength) { cut = at; return false; }   // the track's end: the last part
            if (at.offset > partStart && (at.records & kAligned) == 0) {
                cut = at;
                if (at.offset - partStart >= target) return false;
            }
            return true;
        }, kAligned + 1);
        playFront();
        const bool dataEnded = shortRead || partStart + static_cast<int64_t>(got) == trackLength;
        // Split on: a part was found and the walk only ran out of data that will follow.
        const bool more = stop == TrackScanStop::Stopped || (stop == TrackScanStop::DataEnd && !dataEnded);
        // a part whose last event is at or after the cut is parsed here instead (its records end inside
        // a segment, and the cut track's closing note-offs are appended after them, which a joined part forbids).
        if (cut.offset > partStart && cut.tick < options.cut_tick) {
            job->start = cursor;
            job->end = cut;
            job->raw_size = got;
            job->track = trackIndex;
            job->length = length;
            try { pending.push_back(std::move(job)); }
            catch (const std::bad_alloc&) { here = true; break; }
            const uint8_t* raw = pending.back()->raw.get();
            carry.assign(raw + (cut.offset - partStart), raw + got);
            pool.submit(pending.back().get());
            cursor = cut;
        }
        else here = true;   // no part fits (an event longer than a part, or damage right here)
        if (!more) here = true;
    }
    while (!pending.empty()) takeFront();
    pool.stop();
    if (options.split_statistics) ++options.split_statistics->tracks;
    if (here && cursor.offset < trackLength) {   // the rest the usual way, on this thread
        if (options.split_statistics) ++options.split_statistics->rest_here;
        stream.seek(dataStart + cursor.offset);
        ParseFillHook hook(reporter, trackIndex, trackCount, priorBytes, fileLength, length);
        PartReader reader(stream, cursor.offset, trackLength - cursor.offset, trackLength, buffer, kTrackBufferSize, hook);
        parse_events(reader, trackIndex, out, trackTempos,
            TrackProgress{ reporter, trackCount, priorBytes, fileLength, length, options.cut_tick }, cursor, state);
    }
    tempos.insert(tempos.end(), trackTempos.begin(), trackTempos.end());
    finish_track(trackIndex, out, TrackProgress{ reporter, trackCount, priorBytes, fileLength, length, options.cut_tick },
        state);
    stream.seek(dataStart + trackLength);
    return true;
}


// ------------------------------------------------------------ merge

int64_t time_at(TempoClock& clock, int64_t tick)
{
    int64_t micros;
    if (!clock.time_at(tick, micros)) fail("OverflowException", messages::event_time_too_large());
    return micros;
}

// The merge's order is tick, then track. One key per track with events left holds both of its next event in one number
// (the tick above the track's 16 bits), so one comparison decides; a track never has two keys, so none are equal.
// Ticks from kMergeKeyTicks on do not fit (more than half a million of the longest pauses a file can hold, one after
// the other): the one-thread merge then takes the song in stretches of that many ticks.
const int64_t kMergeKeyTicks = int64_t(1) << 47;
const int kMergeKeyTrackBits = 16;   // a MIDI file has at most 65,535 tracks

inline uint64_t merge_key(int64_t tick, int32_t track)
{
    return static_cast<uint64_t>(tick) << kMergeKeyTrackBits | static_cast<uint32_t>(track);
}
inline int32_t merge_key_track(uint64_t key) { return static_cast<int32_t>(key & ((1u << kMergeKeyTrackBits) - 1)); }
inline int64_t merge_key_tick(uint64_t key) { return static_cast<int64_t>(key >> kMergeKeyTrackBits); }

void heap_push(std::vector<uint64_t>& heap, uint64_t key)
{
    size_t index = heap.size();
    heap.push_back(key);
    while (index > 0) {
        size_t parent = (index - 1) / 2;
        if (key >= heap[parent]) break;
        heap[index] = heap[parent];
        index = parent;
    }
    heap[index] = key;
}

// Puts `key` at the root and sifts it down (the root's track just advanced).
void heap_replace_top(std::vector<uint64_t>& heap, uint64_t key)
{
    uint64_t* const keys = heap.data();
    const size_t size = heap.size();
    size_t index = 0;
    for (;;) {
        size_t child = index * 2 + 1;
        if (child >= size) break;
        if (child + 1 < size) child += keys[child + 1] < keys[child];
        const uint64_t smaller = keys[child];
        if (smaller >= key) break;
        keys[index] = smaller;
        index = child;
    }
    keys[index] = key;
}

// Whether a track whose next event has `key` keeps supplying: it still sorts before every other track's next event
// (the smaller of the root's two children).
inline bool heap_top_stays(const std::vector<uint64_t>& heap, uint64_t key)
{
    const size_t size = heap.size();
    return size <= 1 || (key < heap[1] && (size == 2 || key < heap[2]));
}

void heap_pop(std::vector<uint64_t>& heap)
{
    const uint64_t last = heap.back();
    heap.pop_back();
    if (!heap.empty()) heap_replace_top(heap, last);
}

// What the merge needs to know of a stored message word (RecordMessage::stored_word), without decoding it. Only
// controller, program, pressure and pitch-bend messages enter the indexes (notes, polyphonic aftertouch, SysEx and
// system messages are ignored by both).
inline bool word_is_indexed(uint32_t word) { return (word & 0xFF) - 0xB0u < 0x40u; }
inline bool word_is_sounding_note(uint32_t word) { return (word & 0xF0) == 0x90 && (word & 0xFF0000) != 0; }   // a note-on, velocity above 0
inline bool word_is_long(uint32_t word) { return (word & 0xFF) == 0xF0 || (word & 0xFF) == 0xF7; }   // a SysEx of 4 bytes or more

// ------------------------------------------------------------ parallel merge (prompt 019)
//
// Big songs are merged in waves on several threads with exactly the one-thread result: the same records in the same
// order, the same index entries, and the same progress reports and cancellation checks (the loading thread makes
// them after each wave, in the one-thread order). A wave takes every event before a boundary (in the merge order
// they all come before the events after it), split into one range per thread. A boundary is a tick, estimated from a
// count of the ticks of a sample of the events (256 or more for each wave); when a wave turns out far bigger than planned (ticks holding millions of events),
// its range ends are found exactly by halving, inside a tick if needed (before the events at that tick of the tracks
// from a given track on), and the next wave is planned from where it really ended. Counting each track's events before each range's end gives every range its place in the
// store, so the threads merge their ranges at the same time, straight into store segments reserved for the wave. The
// loading thread then makes the index entries in order, copies the payloads of long SysEx messages in order, plays the
// progress reports, and hands the consumed track segments on to the store for the next wave, so memory grows by about
// one wave (mostly freed again at the end). A wave is a 128th of the song, but never so small that planning it costs
// more than its merge: at least 16,384 events, and 8 for each track. When a range fails (a time too large, out of memory), the
// ranges before it are kept and the rest of the wave is merged on the loading thread, which gives the one-thread
// result, errors included.

const int kMergeHistogramBuckets = 1 << 18;                // at most; a small song has one for every 8 events
const int64_t kMergeSampleStep = 256;                      // at most: every 256th event of each track counts its tick
const int64_t kMergeWaveSamples = 256;                     // at least so many samples for each wave
const int64_t kMergeSmallestWave = 16384;                  // events (about 200 KB)
const int64_t kMergeWaveEventsPerTrack = 8;                // each wave looks at every track with events left

struct CrewJob {
    virtual void work(int worker) = 0;   // must not throw
protected:
    ~CrewJob() = default;
};

// The merge's helper threads, started through the platform layer (ARCHITECTURE.md §8). run(job) has every worker
// call job.work(worker) once (the loading thread is worker 0) and returns when all have finished.
class MergeCrew {
public:
    MergeCrew() = default;
    ~MergeCrew() { stop(); }
    MergeCrew(const MergeCrew&) = delete;
    MergeCrew& operator=(const MergeCrew&) = delete;

    // Returns how many helpers started (fewer when the system refuses more).
    int start(int helpers, platform::EngineServices& services)
    {
        try { threads_.reserve(static_cast<size_t>(helpers)); }   // so that keeping a started helper cannot fail
        catch (const std::bad_alloc&) { return 0; }
        for (int i = 0; i < helpers; ++i) {
            try {
                platform::PlatformError error;
                const int worker = i + 1;
                std::unique_ptr<platform::Thread> thread = services.start_thread([this, worker]() { serve(worker); },
                    platform::ThreadPriority::Normal, "MIDI loader merge", error);
                if (!thread) break;
                threads_.push_back(std::move(thread));
            }
            catch (const std::bad_alloc&) { break; }
        }
        return static_cast<int>(threads_.size());
    }
    int workers() const { return static_cast<int>(threads_.size()) + 1; }
    void run(CrewJob& job)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            job_ = &job;
            ++generation_;
            pending_ = static_cast<int>(threads_.size());
        }
        work_.notify_all();
        job.work(0);
        std::unique_lock<std::mutex> lock(mutex_);
        done_.wait(lock, [this]() { return pending_ == 0; });
        job_ = nullptr;
    }
    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        work_.notify_all();
        for (std::unique_ptr<platform::Thread>& thread : threads_) thread->join();
        threads_.clear();
    }

private:
    void serve(int worker)
    {
        uint64_t seen = 0;
        for (;;) {
            CrewJob* job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                work_.wait(lock, [this, seen]() { return stopping_ || generation_ != seen; });
                if (stopping_) return;
                seen = generation_;
                job = job_;
            }
            job->work(worker);
            bool last;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last = --pending_ == 0;
            }
            if (last) done_.notify_one();
        }
    }

    std::vector<std::unique_ptr<platform::Thread>> threads_;
    std::mutex mutex_;
    std::condition_variable work_;
    std::condition_variable done_;
    CrewJob* job_ = nullptr;
    uint64_t generation_ = 0;
    int pending_ = 0;
    bool stopping_ = false;
};

// Position of the first event at or after `tick` in `events`, searching from `from` on (a track's ticks never
// decrease): a doubling step from `from`, then halving.
int64_t first_at_or_after(const EventRecords& events, int64_t from, int64_t tick)
{
    const int64_t count = events.count();
    if (from >= count || events.tick_at(from) >= tick) return from;
    int64_t low = from;   // the event at low is before `tick`
    int64_t step = 1;
    int64_t high = from + 1;
    while (high < count && events.tick_at(high) < tick) {
        low = high;
        step *= 2;
        high = low + step;
    }
    if (high > count) high = count;
    while (high - low > 1) {   // the event at low is before `tick`; high is the end or at or after it
        const int64_t middle = low + (high - low) / 2;
        if (events.tick_at(middle) < tick) low = middle;
        else high = middle;
    }
    return high;
}

// A long event of a parallel merge's range: its store position and its number in its track's long-payload table
// the store's record cannot hold that number until set_long gives it the store's).
struct MergeLong {
    int32_t position;
    uint32_t track_number;
};

// An event of a parallel merge's range that the loading thread writes (MergeWorker::lead).
struct MergeLead {
    int64_t tick;
    int64_t micros;   // (0 unless MIDIBN_STORED_MICROS)
    uint32_t word;
    uint16_t track;
};

// One worker of the parallel merge: it always takes range `worker` of a wave, so its ticks never decrease and its
// own tempo clock stays valid from wave to wave.
struct MergeWorker {
    MergeWorker(const std::vector<TempoRecord>& tempos, int division) : clock(tempos, division) {}
    TempoClock clock;
    std::vector<uint64_t> heap;
    std::vector<int64_t> at;           // per active track: its next event in this range
    std::vector<int64_t> low_at, high_at, middle_at;   // Refine: per active track, places in its events
    std::vector<uint32_t> histogram;   // events per tick bucket, from this worker's share of the tracks
    std::vector<int32_t> indexed;      // store positions of this range's events that enter the indexes, in order
    std::vector<MergeLong> longs;      // this range's long events, in order (payloads copied later)
    int64_t notes = 0;
    std::vector<MergeLead> lead;       // the range's records before direct_from, written by the loading thread
    int64_t direct_from = 0;           // the first segment start at or after the range's start
    bool redo = false;                 // this phase failed: the wave is merged on the loading thread from this range on
};

// The work of the parallel merge's phases. The loading thread sets the phase and its inputs, then runs the crew.
class WaveMerge : public CrewJob {
public:
    enum class Phase { Histogram, Search, Refine, Merge };

    WaveMerge(const std::vector<ParsedTrack>& tracks, EventRecords& store) : tracks_(tracks), store_(store) {}

    Phase phase = Phase::Histogram;
    std::vector<std::unique_ptr<MergeWorker>> crew;
    int64_t bucket_width = 1;
    int buckets = kMergeHistogramBuckets;
    int64_t sample_step = kMergeSampleStep;
    std::vector<int32_t> active;    // tracks with events left, in track order
    std::vector<int64_t> next;      // per active track: its next event
    // Per range, where it ends: before the events at tick bound_tick of tracks bound_track and later (so a range can
    // end inside a tick that holds very many events); bound_tick INT64_MAX: at the end of the song.
    std::vector<int64_t> bound_tick;
    std::vector<int32_t> bound_track;
    std::vector<int64_t> targets;   // Refine: per range, how many of the wave's events it should end after
    int64_t refine_low_tick = 0;    // Refine: every range end lies after this tick's events of no track...
    int64_t refine_high_tick = 0;   // ...and before the events after this tick
    std::vector<int64_t> ends;      // per range and active track: its first event at or after the range's end
    std::vector<int64_t> out;       // per range: where its first event goes in the store
    bool times_fit = true;          // every event's time fits an Int64 (else each range looks whether its own do)
    int fault_range = -1;           // tests (LoadOptions::merge_fault_range)

    void work(int worker) override
    {
        MergeWorker& me = *crew[static_cast<size_t>(worker)];
        me.redo = false;
        try {
            if (phase == Phase::Histogram) histogram(worker, me);
            else if (phase == Phase::Search) search(worker);
            else if (phase == Phase::Refine) refine(worker, me);
            else merge(worker, me);
        }
        catch (...) { me.redo = true; }
    }
    bool failed() const
    {
        for (const std::unique_ptr<MergeWorker>& worker : crew)
            if (worker->redo) return true;
        return false;
    }

private:
    void histogram(int worker, MergeWorker& me)
    {
        const size_t step = crew.size();
        for (size_t t = static_cast<size_t>(worker); t < tracks_.size(); t += step) {
            const EventRecords& events = tracks_[t].events;
            const int64_t count = events.count();
            if (count == 0) continue;
            // Each track starts sampling at its own offset: tracks that are alike (the same number of events per
            // tick) would otherwise all put their samples on the same few ticks, and the estimate would rise in
            // steps of 256 events times the track count, more than a wave on songs of thousands of tracks, so that
            // every wave had its range ends found exactly (measured on a generated song of 20,000 such tracks, 34
            // million events: merge 17-22 s -> 8-9 s, processor time 103-118 s -> 34-35 s). A sample stands for
            // sample_step events wherever it lies, and a track shorter than its offset has none: with the offsets
            // scattered evenly that is right on average. (The events before the offset once counted at the track's
            // first tick, which put most events of short tracks at the start of the song: with 5,000 tracks of 80
            // events half the waves had their range ends found exactly, at 16 times the one-thread merge's work.)
            const uint32_t spread = static_cast<uint32_t>(t) * 2654435761u;   // scattered evenly over the tracks
            for (int64_t i = static_cast<int64_t>(static_cast<uint64_t>(spread) * static_cast<uint64_t>(sample_step) >> 32);
                 i < count; i += sample_step) {
                const int64_t bucket = std::min<int64_t>(events.tick_at(i) / bucket_width, buckets - 1);
                me.histogram[static_cast<size_t>(bucket)] += static_cast<uint32_t>(sample_step);
            }
        }
    }
    // Track i's first event at or after the end (tick, track): its first event at or after `tick`, or after it for
    // the tracks before `track`.
    int64_t end_of(size_t i, int64_t tick, int32_t track) const
    {
        const EventRecords& events = tracks_[static_cast<size_t>(active[i])].events;
        if (tick == INT64_MAX) return events.count();
        return first_at_or_after(events, next[i], active[i] < track ? tick + 1 : tick);
    }
    void search(int range)
    {
        const size_t n = active.size();
        const int64_t tick = bound_tick[static_cast<size_t>(range)];
        const int32_t track = bound_track[static_cast<size_t>(range)];
        int64_t* end = ends.data() + static_cast<size_t>(range) * n;
        for (size_t i = 0; i < n; ++i) end[i] = end_of(i, tick, track);
    }
    // The earliest end after which `targets[range]` of the wave's events come: by halving, first the tick (the
    // smallest tick up to whose events enough come), then in one pass inside that tick the track. Each round looks only
    // between the places the rounds before left for each track (every round once searched all tracks from
    // the wave's start). Out of memory: the one-thread merge goes on.
    void refine(int range, MergeWorker& me)
    {
        const int64_t target = targets[static_cast<size_t>(range)];
        const size_t n = active.size();
        int64_t low = refine_low_tick;     // the events up to this tick may be short of the target
        int64_t high = refine_high_tick;   // the events up to this tick reach it
        me.low_at.assign(next.begin(), next.end());   // per track: its first event at or after tick `low`...
        me.high_at.resize(n);                         // ...and its first event after tick `high`
        me.middle_at.resize(n);
        for (size_t i = 0; i < n; ++i) me.high_at[i] = end_of(i, high + 1, 0);
        while (low < high) {
            const int64_t middle = low + (high - low) / 2;
            int64_t total = 0;
            for (size_t i = 0; i < n; ++i) {
                int64_t from = me.low_at[i], to = me.high_at[i];
                if (from < to) {
                    const EventRecords& events = tracks_[static_cast<size_t>(active[i])].events;
                    while (from < to) {   // its first event after tick `middle`
                        const int64_t half = from + (to - from) / 2;
                        if (events.tick_at(half) <= middle) from = half + 1;
                        else to = half;
                    }
                }
                me.middle_at[i] = from;
                total += from - next[i];
            }
            if (total >= target) {
                high = middle;
                me.high_at.swap(me.middle_at);
            }
            else {
                low = middle + 1;
                me.low_at.swap(me.middle_at);
            }
        }
        int64_t total = 0;
        for (size_t i = 0; i < n; ++i) total += me.low_at[i] - next[i];
        int64_t* end = ends.data() + static_cast<size_t>(range) * n;
        int32_t first = 0;   // the tracks before it end after the tick, the others before it
        for (size_t i = 0; i < n; ++i) {
            if (total < target) {
                total += me.high_at[i] - me.low_at[i];
                end[i] = me.high_at[i];
                first = active[i] + 1;
            }
            else end[i] = me.low_at[i];
        }
        bound_tick[static_cast<size_t>(range)] = high;
        bound_track[static_cast<size_t>(range)] = first;
    }
    void merge(int range, MergeWorker& me)
    {
        me.indexed.clear();
        me.longs.clear();
        me.notes = 0;
        const size_t n = active.size();
        const int64_t* start = range == 0 ? next.data() : ends.data() + static_cast<size_t>(range - 1) * n;
        const int64_t* end = ends.data() + static_cast<size_t>(range) * n;
        std::vector<uint64_t>& heap = me.heap;
        heap.clear();
        me.at.assign(start, start + n);   // (reserved: cannot fail)
        int64_t* const at = me.at.data();
        // The keys name the active list's entries, which are in track order, so ties still go to the lower track.
        for (size_t i = 0; i < n; ++i)
            if (start[i] < end[i]) heap_push(heap, merge_key(tracks_[static_cast<size_t>(active[i])].events.tick_at(start[i]), static_cast<int32_t>(i)));
        if (!times_fit) {   // a time too large in this range: the loading thread merges from here on and reports it
            int64_t last = 0, micros;
            for (size_t i = 0; i < n; ++i)
                if (start[i] < end[i]) last = std::max(last, tracks_[static_cast<size_t>(active[i])].events.tick_at(end[i] - 1));
            if (!store_.tempo_times().time_at(last, micros)) {
                me.redo = true;
                return;
            }
        }
        int64_t position = out[static_cast<size_t>(range)];
        me.lead.clear();
        me.direct_from = (position + RecordSegments::kSegmentCapacity - 1) & ~int64_t(RecordSegments::kSegmentCapacity - 1);
        while (!heap.empty()) {
            if (range == fault_range && position != out[static_cast<size_t>(range)]) throw std::bad_alloc();
            // As the one-thread merge (DD-056): the top track keeps supplying while it still sorts first.
            const int32_t entry = merge_key_track(heap[0]);
            int64_t tick = merge_key_tick(heap[0]);
            int64_t index = at[entry];
            const int32_t trackIndex = active[static_cast<size_t>(entry)];
            const EventRecords& events = tracks_[static_cast<size_t>(trackIndex)].events;
            const int64_t trackEnd = end[entry];
            for (;;) {
                const uint32_t word = events.word_at(index);   // copied into the store as it is
                int64_t intended = 0;
                if constexpr (MIDIBN_STORED_MICROS != 0) {
                    if (!me.clock.time_at(tick, intended)) {
                        me.redo = true;
                        return;
                    }
                }
                // A long event's track payload number is kept in `longs`; the loading thread copies the payloads in
                // order and gives the record the store's number.
                if (word_is_indexed(word)) me.indexed.push_back(static_cast<int32_t>(position));
                else if (word_is_sounding_note(word)) ++me.notes;
                else if (word_is_long(word))
                    me.longs.push_back(MergeLong{ static_cast<int32_t>(position), events.message_at(index).packed });
                // a segment's first record sets its times, so a thread writes only into segments that
                // start in its range; the records before the first of them (the end of a segment begun earlier)
                // wait in `lead` and the loading thread writes them, in order, after the crew. A record whose times
                // do not fit its segment's 32-bit offsets sends the rest of the wave to the loading thread, whose
                // merge makes the segment wide.
                const uint16_t track = static_cast<uint16_t>(trackIndex);
                if (position < me.direct_from) me.lead.push_back(MergeLead{ tick, intended, word, track });   // (reserved: cannot fail)
                else if (!store_.try_place_word(position, tick, intended, word, track)) {
                    me.redo = true;
                    return;
                }
                ++position;
                if (++index >= trackEnd) {
                    heap_pop(heap);
                    break;
                }
                tick = events.tick_at(index);
                const uint64_t following = merge_key(tick, entry);
                if (!heap_top_stays(heap, following)) {
                    at[entry] = index;
                    heap_replace_top(heap, following);
                    break;
                }
            }
        }
    }

    const std::vector<ParsedTrack>& tracks_;
    EventRecords& store_;
};

// For a look at a file before it is loaded (its repairs, the songs of a format 2 file): no progress is shown, but it can be cancelled.
// kLookUnasked: the look for repairs asks about Cancel only after this many checks (twice, as the look for a text copy counts its own: about 8 MB read), so that a small
// refused file asks exactly as often as the strict reading alone (the recorded comparison with v1 counts them).
const int kLookUnasked = 64;
class CancelOnlyMonitor : public LoadMonitor {
public:
    // The first `unasked` checks are answered without asking `inner`.
    explicit CancelOnlyMonitor(LoadMonitor* inner, int unasked = 0) : inner_(inner), unasked_(unasked) {}
    void progress(const LoadProgress&) override {}
    bool cancellation_requested() override
    {
        if (unasked_ > 0) { --unasked_; return false; }
        return inner_ && inner_->cancellation_requested();
    }

private:
    LoadMonitor* inner_;
    int unasked_;
};

// Keeps an inspection's reports and questions about Cancel, in order, to pass them on once it is known that they count.
class RecordingMonitor : public LoadMonitor {
public:
    LoadMonitor* asked = nullptr;   // answers about Cancel meanwhile
    void progress(const LoadProgress& p) override { entries_.push_back(Entry{ p, false }); }
    bool cancellation_requested() override
    {
        entries_.push_back(Entry{ LoadProgress(), true });
        return asked && asked->cancellation_requested();
    }
    void pass_on(LoadMonitor& monitor) const
    {
        for (const Entry& e : entries_) {
            if (!e.question) monitor.progress(e.report);
            else if (monitor.cancellation_requested()) fail(kCancellationType, kCancellationMessage);
        }
    }

private:
    struct Entry { LoadProgress report; bool question; };
    std::vector<Entry> entries_;
};

// ------------------------------------------------------------ repairing reading: chunks (DD-566)

// Both are defined after the inspection pass, whose strict reading they use.
std::unique_ptr<ByteSource> undo_text_copy(ByteSource& source, LoadRepairs& repairs, LoadMonitor* monitor);
std::unique_ptr<ByteSource> restore_header(ByteSource& source, LoadRepairs& repairs, LoadMonitor* monitor = nullptr, bool* no_returns = nullptr);
bool damaged_track_name(const PayloadStream& stream, int64_t position, const uint8_t* header, uint32_t length, int needed);

// The container for the repairing reading: as the strict one, except that a file not starting with "RIFF" or
// "MThd" is read from the first "MThd" within its first kHeaderSearchBytes bytes.
Container open_container_lenient(ByteSource& source, LoadRepairs& repairs, Reporter& reporter)
{
    const int64_t length = source.size();
    uint8_t head[4];
    if (length >= 4) {
        read_exactly(source, 0, head, 4, "The MIDI file header ended unexpectedly.");
        if (matches(head, "RIFF") || matches(head, "MThd")) return open_container(source, &reporter);
    }
    const size_t window = static_cast<size_t>(std::min<int64_t>(length, kHeaderSearchBytes + 4));
    std::vector<uint8_t> bytes(window);
    if (window > 0) read_exactly(source, 0, bytes.data(), window, "The MIDI file header ended unexpectedly.");
    for (size_t at = 1; at + 4 <= window; ++at)
        if (matches(bytes.data() + at, "MThd")) {
            repairs.leading_bytes = true;
            return Container{ static_cast<int64_t>(at), length - static_cast<int64_t>(at), false };
        }
    return open_container(source);   // no header: the strict reading's error
}

// Moves the stream to the next track chunk's data, skipping chunks that are not tracks; returns false when the file
// has no further track (its end, or only zero bytes). Anything else where a chunk should start is refused. `needed`: the
// tracks the header names that have not been read yet. `reporter` is only asked about Cancel, after very many skipped chunks.
bool next_track_chunk(PayloadStream& stream, uint32_t& length, int needed, LoadRepairs& repairs, Reporter& reporter)
{
    for (int skipped = 0;;) {
        const int64_t position = stream.position();
        uint8_t header[8];
        if (!peek_exactly(stream, position, header, 8)) {
            if (zero_tail_at(stream, position) || stream.length() - position < 8) return false;
            invalid("Expected MIDI chunk MTrk.");
        }
        const uint32_t chunkLength = (static_cast<uint32_t>(header[4]) << 24) | (static_cast<uint32_t>(header[5]) << 16) |
            (static_cast<uint32_t>(header[6]) << 8) | header[7];
        const bool corrected = damaged_track_name(stream, position, header, chunkLength, needed);
        if (corrected || matches(header, "MTrk")) {
            if (corrected) ++repairs.track_names_corrected;
            stream.seek(position + 8);
            length = chunkLength;
            return true;
        }
        if (printable_id(header) && static_cast<int64_t>(chunkLength) <= stream.length() - position - 8) {
            ++repairs.unknown_chunks;
            if (++skipped % kChunksPerCheck == 0) reporter.check();
            stream.seek(position + 8 + static_cast<int64_t>(chunkLength));
            continue;
        }
        if (zero_tail_at(stream, position)) return false;
        invalid("Expected MIDI chunk MTrk.");
    }
}

void add_track_repairs(LoadRepairs& repairs, const TrackRepairs& track)
{
    if (track.cut_short) ++repairs.tracks_cut_short;
    if (track.length_corrected) ++repairs.lengths_corrected;
    if (track.loose_end) ++repairs.loose_track_ends;
    repairs.values_limited += track.values_limited;
    repairs.messages_dropped += track.messages_dropped;
    if (track.cut_at_damage) ++repairs.tracks_cut_at_damage;
}

// Where the track whose data starts at the stream's position really ends: the first end marker "FF 2F 00" directly before
// an "MTrk", or at the end of the file; -1: none. A search can go past many tracks that have no end marker of their own, so
// the last one's answer serves every later start up to it: each byte of a file is looked at once however many tracks ask.
int64_t search_track_end(PayloadStream& stream, int64_t start);
int64_t real_track_end(PayloadStream& stream, int64_t start)
{
    if (stream.end_searched_from < 0 || start < stream.end_searched_from ||
        (stream.end_found >= 0 && start > stream.end_found - 3)) {
        stream.end_found = search_track_end(stream, start);
        stream.end_searched_from = start;
    }
    return stream.end_found;
}
int64_t search_track_end(PayloadStream& stream, int64_t start)
{
    static const uint8_t mark[7] = { 0xFF, 0x2F, 0x00, 'M', 'T', 'r', 'k' };
    std::vector<uint8_t> buffer(4096);
    const int64_t size = stream.length();
    for (int64_t at = start; at + 3 <= size; at += static_cast<int64_t>(buffer.size()) - 6) {
        const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(buffer.size()), size - at));
        if (!peek_exactly(stream, at, buffer.data(), n)) return -1;
        for (size_t i = 0; i + 7 <= n; ++i)
            if (buffer[i] == 0xFF && std::memcmp(buffer.data() + i, mark, 7) == 0) return at + static_cast<int64_t>(i) + 3;
        if (at + static_cast<int64_t>(n) == size) return std::memcmp(buffer.data() + n - 3, mark, 3) == 0 ? size : -1;
    }
    return -1;
}

// Reads the track whose chunk header was just read with LenientReader: the first try, then retries 2 to 4, each
// from the track's start. `body(reader)` reads the track; `undo()` throws away what a failed try
// left. Leaves the stream at the next chunk and returns the track's repairs; a track no try can read keeps the
// first try's error.
template <class Body, class Undo>
TrackRepairs read_track_leniently(PayloadStream& stream, uint32_t length, bool last, uint8_t* buffer, FillHook& hook,
    int trackIndex, Body body, Undo undo)
{
    const int64_t start = stream.position();
    LoadFailure first;
    for (LenientTry how : { LenientTry::Limit, LenientTry::Interrupt, LenientTry::CutAtDamage }) {
        stream.seek(start);
        uint32_t stated = length;
        if (how == LenientTry::CutAtDamage) {
            if (!cut_tracks_at_damage()) break;
            if (!LenientReader(stream, length, last, buffer, kTrackBufferSize, hook, how).can_cut_at_damage()) {
                if (trackIndex == 0 && last) break;   // the file's only track: too little of the song would be left (a user file: no note)
                const int64_t end = real_track_end(stream, start);   // retry 4
                if (end < 0 || end - start > INT64_C(0xFFFFFFFF)) break;
                uint8_t mark[2];                                     // more bytes than stated (a copy made as text, for example) stay
                if (end - start > static_cast<int64_t>(length) &&    // refused, unless an end marker with a wrong length is there
                    (length < 3 || !peek_exactly(stream, start + static_cast<int64_t>(length) - 3, mark, 2) || mark[0] != 0xFF || mark[1] != 0x2F)) break;
                uint8_t field[5];                                    // 0D 0A in the length itself: such a copy too
                if (!peek_exactly(stream, start - 4, field, 5)) break;
                bool copied = false;
                for (int i = 0; i < 4; ++i) copied = copied || (field[i] == 0x0D && field[i + 1] == 0x0A);
                if (copied) break;
                stated = static_cast<uint32_t>(end - start);
            }
        }
        LenientReader reader(stream, stated, last, buffer, kTrackBufferSize, hook, how);
        if (stated != length) reader.repairs.length_corrected = true;
        try {
            body(reader);
            stream.seek(reader.finish(trackIndex));
            return reader.repairs;
        }
        catch (const LoadFailure& failure) {
            if (!track_damage(failure)) throw;
            if (how == LenientTry::Limit) first = failure;
            undo();
        }
    }
    throw first;
}

// `input`: the file, or its restored view in the repairing reading (load_impl, below); every offset is into it.
// `file_size`: the size of the file itself.
void read_song(ByteSource& input, int64_t file_size, const LoadOptions& options, Song& song, bool lenient, LoadRepairs& repairs)
{
    Reporter reporter(options.monitor);
    Container container = lenient ? open_container_lenient(input, repairs, reporter) : open_container(input, &reporter);
    PayloadStream stream(input, container);
    Header header = read_header(stream, reporter);

    int trackCount = header.track_count;
    const int64_t fileLength = std::max<int64_t>(1, stream.length());
    std::vector<ParsedTrack> tracks(static_cast<size_t>(trackCount));
    std::vector<TempoRecord> tempos;
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[kTrackBufferSize]);
    ParseTotals totals;
    // One track on this thread, from the stream's position (the one-thread loop; also used by the parallel parse).
    auto parseHere = [&](int t) {
        reporter.check();
        require_chunk(stream, "MTrk");
        uint32_t length = read_u32be(stream);
        int64_t priorBytes = totals.bytes;
        ParseFillHook hook(reporter, t, trackCount, priorBytes, fileLength, length);
        TrackReader reader(stream, length, buffer.get(), kTrackBufferSize, hook);
        try {
            if (!parse_long_track(stream, options, t, trackCount, length, priorBytes, fileLength, reporter,
                    tracks[static_cast<size_t>(t)], tempos, buffer.get()))
                parse_track(reader, t, tracks[static_cast<size_t>(t)], tempos,
                    TrackProgress{ reporter, trackCount, priorBytes, fileLength, length, options.cut_tick });
            tracks[static_cast<size_t>(t)].events.trim();
            tracks[static_cast<size_t>(t)].payloads.trim_last_segment();
        }
        catch (const std::bad_alloc&) {
            invalid("Memory allocation failed while parsing compact track " + std::to_string(t + 1) +
                " of " + std::to_string(trackCount) + ".");
        }
        totals.add(tracks[static_cast<size_t>(t)], length);
    };
    if (!lenient) {
        for (int t = parse_tracks_in_parallel(stream, options, trackCount, fileLength, tracks, tempos, reporter, totals, parseHere);
             t < trackCount; ++t)
            parseHere(t);
    }
    else {
        // The repairing reading: one track after another on this thread (DD-566).
        int found = 0;
        for (; found < trackCount; ++found) {
            reporter.check();
            uint32_t length;
            if (!next_track_chunk(stream, length, trackCount - found, repairs, reporter)) break;
            const int t = found;
            int64_t priorBytes = totals.bytes;
            ParseFillHook hook(reporter, t, trackCount, priorBytes, fileLength, length);
            ParsedTrack& track = tracks[static_cast<size_t>(t)];
            const size_t temposBefore = tempos.size();   // this track's tempo changes come after them
            const TrackRepairs trackRepairs = read_track_leniently(stream, length, t == trackCount - 1, buffer.get(),
                hook, t,
                [&](LenientReader& reader) {
                    try {
                        parse_track(reader, t, track, tempos,
                            TrackProgress{ reporter, trackCount, priorBytes, fileLength, length, options.cut_tick });
                        track.events.trim();
                        track.payloads.trim_last_segment();
                    }
                    catch (const std::bad_alloc&) {
                        invalid("Memory allocation failed while parsing compact track " + std::to_string(t + 1) +
                            " of " + std::to_string(trackCount) + ".");
                    }
                },
                [&]() {
                    track = ParsedTrack();
                    tempos.erase(tempos.begin() + static_cast<std::ptrdiff_t>(temposBefore), tempos.end());
                });
            add_track_repairs(repairs, trackRepairs);
            totals.add(tracks[static_cast<size_t>(t)], length);
        }
        if (found == 0) invalid("Expected MIDI chunk MTrk.");
        if (found < trackCount) {
            repairs.missing_tracks = trackCount - found;
            trackCount = found;
            tracks.resize(static_cast<size_t>(found));
        }
    }
    const int64_t totalEvents = totals.events;
    const int64_t totalRepairs = totals.repairs;
    const int64_t endTick = totals.end_tick;

    reporter.check();
    reporter.report("Preparing tempo map", trackCount, trackCount, 6000, 0, std::max(1, trackCount));
    std::stable_sort(tempos.begin(), tempos.end(), [](const TempoRecord& a, const TempoRecord& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        if (a.track != b.track) return a.track < b.track;
        return a.order < b.order;
    });
    TempoClock clock(tempos, header.division);
    song.store.records.set_tempo_times(TempoTimes(tempos, header.division));   // the events' times
    const char kMergingStage[] = "Merging tracks and assigning timestamps";
    const int64_t mergeTotal = std::max<int64_t>(1, totalEvents);
    reporter.report(kMergingStage, trackCount, trackCount, 6500, 0, mergeTotal);

    EventStore& store = song.store;
    // The store takes over the tracks' record memory; each segment the merge consumes becomes one of the store's next
    // segments (see RecordSegments): the merge neither frees nor allocates per segment.
    {
        size_t reusable = 0;
        for (ParsedTrack& track : tracks) reusable += track.events.full_segment_count();
        store.records.reserve_reuse(reusable);   // out of memory: reported like any other in the merge
        for (ParsedTrack& track : tracks) track.events.hand_blocks_to(store.records);
    }
    std::vector<uint64_t> heap;
    heap.reserve(tracks.size());
    std::vector<int64_t> position(tracks.size(), 0);   // each track's next event (the parallel merge's waves move it)
    int64_t noteCount = 0;
    int64_t merged = 0;
    // Times never decrease as ticks grow, so the last event's time tells whether every event's time fits. If it does
    // not, the merge looks at each event's time and refuses the song at the first one too large, where it always did.
    int64_t lastTick = 0;   // the latest tick of any event
    for (const ParsedTrack& track : tracks)
        if (track.events.count() > 0) lastTick = std::max(lastTick, track.events.tick_at(track.events.count() - 1));
    int64_t lastEventTime = 0;
    const bool timesFit = totalEvents == 0 || store.records.tempo_times().time_at(lastTick, lastEventTime);
    std::vector<uint8_t> scratch(65536);
    // The one-thread merge, from the tracks' positions until `until` events are merged (the whole song, or the end of
    // a wave of the parallel merge, which every track's position then reaches).
    auto mergeHere = [&](int64_t until) {
        // The counts in locals (the compiler keeps them in registers), written back at the end.
        int64_t done = merged;
        int64_t notes = noteCount;
        // The next event at which the loop stops to report progress (every 16,384th) or to end: one comparison per
        // event, as with the report alone. When some event's time does not fit, it stops at every event to look.
        int64_t checkpoint = timesFit ? std::min(until, (done + 16383) & ~int64_t(16383)) : done;
        while (done < until) {   // (once, unless the song's ticks do not fit the keys: then once for each stretch)
        int64_t firstTick = 0;
        if (lastTick >= kMergeKeyTicks) {
            firstTick = INT64_MAX;
            for (size_t t = 0; t < tracks.size(); ++t)
                if (position[t] < tracks[t].events.count()) firstTick = std::min(firstTick, tracks[t].events.tick_at(position[t]));
        }
        heap.clear();
        for (size_t t = 0; t < tracks.size(); ++t) {
            if (position[t] >= tracks[t].events.count()) continue;
            const int64_t tick = tracks[t].events.tick_at(position[t]) - firstTick;
            if (tick < kMergeKeyTicks) heap_push(heap, merge_key(tick, static_cast<int32_t>(t)));
        }
        if (heap.empty()) break;   // (cannot happen: events are left)
        while (!heap.empty() && done < until) {
            // DD-056: the track at the top of the heap keeps supplying events while its next event still sorts before the
            // smallest next event of the other tracks (the smaller of the root's two children): the heap is touched only
            // when the order changes, not once per event. The order produced is exactly the heap's.
            const int32_t trackIndex = merge_key_track(heap[0]);
            int64_t tick = merge_key_tick(heap[0]) + firstTick;
            int64_t index = position[static_cast<size_t>(trackIndex)];
            ParsedTrack& track = tracks[static_cast<size_t>(trackIndex)];
            for (;;) {
                if (done == checkpoint) {
                    if (done == until) break;
                    if ((done & 16383) == 0) {
                        reporter.check();
                        reporter.report(kMergingStage, trackCount, trackCount, 6500 + scale_progress(done, totalEvents, 3000),
                            done, mergeTotal);
                    }
                    if (!timesFit) time_at(clock, tick);   // (refuses the song when it is too large)
                    checkpoint = std::min(until, timesFit ? done + 16384 : done + 1);
                }
                const uint32_t word = track.events.word_at(index);
                int64_t intended = 0;
                if constexpr (MIDIBN_STORED_MICROS != 0) intended = time_at(clock, tick);
                if (store.records.count() == INT32_MAX) invalid(kEventLimit);
                const int32_t eventIndex = static_cast<int32_t>(store.records.count());
                if (word_is_indexed(word)) {
                    const IndexInput indexInput = index_input(track.events.message_at(index));
                    song.source_index.add(indexInput, eventIndex);
                    song.chase_index.add(indexInput, eventIndex);
                }
                else if (word_is_sounding_note(word)) ++notes;
                if (word_is_long(word)) {
                    const RecordMessage provisional = track.events.message_at(index);
                    TimedRecord stored;
                    static_cast<RecordMessage&>(stored) = provisional;
                    stored.tick = tick;
                    stored.micros = intended;
                    int64_t offset;
                    int32_t length;
                    track.events.long_extent(provisional, offset, length);
                    for (int64_t copied = 0; copied < length;) {
                        const size_t chunk = static_cast<size_t>(std::min<int64_t>(length - copied, static_cast<int64_t>(scratch.size())));
                        track.payloads.copy_to(offset + copied, scratch.data(), chunk);
                        store.payloads.append(scratch.data(), chunk);
                        copied += static_cast<int64_t>(chunk);
                    }
                    store.records.append_long(stored, store.payloads.length());
                    track.payloads.release_before(offset + length);
                }
                else {
                    // Improvement DD-001 (v2/docs/DIFFERENCES_FROM_V1.md): a SysEx message of 1 to 3
                    // bytes keeps its bytes (v1 read them back as zeros); like every short message
                    // it lives in the record. Its stored word is copied as it is.
                    store.records.append_word(tick, intended, word, static_cast<uint16_t>(trackIndex));
                }
                track.events.pass_on_consumed_through(index, store.records);
                ++index;
                ++done;
                if (index >= track.events.count()) {
                    position[static_cast<size_t>(trackIndex)] = 0;   // (its events are gone: none are left)
                    heap_pop(heap);
                    track.events = EventRecords();
                    track.payloads = PayloadSegments();
                    break;
                }
                tick = track.events.tick_at(index);
                if (tick - firstTick >= kMergeKeyTicks) {   // the track waits for the next stretch
                    position[static_cast<size_t>(trackIndex)] = index;
                    heap_pop(heap);
                    break;
                }
                const uint64_t following = merge_key(tick - firstTick, trackIndex);
                if (!heap_top_stays(heap, following)) {
                    position[static_cast<size_t>(trackIndex)] = index;
                    heap_replace_top(heap, following);
                    break;
                }
            }
        }
        }
        merged = done;
        noteCount = notes;
    };

    // The parallel merge (see WaveMerge): with helper threads, for every song (DD-567; it once started at 32 million
    // events), and only while every event's position fits (beyond that the one-thread merge reports the limit).
    MergeStatistics statistics;
    int mergeWorkers = 1;
    if (options.threads != nullptr && totalEvents <= INT32_MAX && lastTick < kMergeKeyTicks && options.merge_wave_events >= 0) {   // DD-567: no minimum size
        mergeWorkers = options.parse_threads;
        if (mergeWorkers == 0) mergeWorkers = automatic_thread_count(options);
    }
    if (mergeWorkers > 1) {
        MergeCrew crew;
        WaveMerge wave(tracks, store.records);
        wave.fault_range = options.merge_fault_range;
        wave.times_fit = timesFit;
        // Waves of a 128th of the song: memory grows by under 1 percent (measured on a 6.6 GB test file: waves of a 64th
        // with ranges found exactly only beyond twice that grew it by 3 percent, waves of a 256th were slower). In
        // songs under 2 million events, or of very many tracks, that is so little that waking the threads and looking
        // at every track for each wave cost more than the merge (instructions on 4 threads against one:
        // 4 times for 32,000 events in 16 tracks, 16 times for 400,000 in 5,000 tracks).
        const int64_t waveEvents = options.merge_wave_events > 0 ? options.merge_wave_events
            : std::max({ totalEvents / 128, kMergeSmallestWave, kMergeWaveEventsPerTrack * static_cast<int64_t>(tracks.size()) });
        const int64_t waveLimit = waveEvents + waveEvents / 4;   // a wave above it has its range ends found exactly
        wave.sample_step = std::min(kMergeSampleStep, std::max<int64_t>(1, waveEvents / kMergeWaveSamples));
        wave.buckets = static_cast<int>(std::min<int64_t>(kMergeHistogramBuckets, std::max<int64_t>(1024, totalEvents / 8)));
        const int buckets = wave.buckets;
        std::vector<int64_t> cumulative;   // events below each tick bucket, estimated from the samples
        int workers = 0;
        try {
            workers = crew.start(mergeWorkers - 1, *options.threads) + 1;
            if (workers > 1) {
                wave.crew.reserve(static_cast<size_t>(workers));
                for (int w = 0; w < workers; ++w) {
                    wave.crew.emplace_back(new MergeWorker(tempos, header.division));
                    wave.crew.back()->heap.reserve(tracks.size());
                    wave.crew.back()->at.reserve(tracks.size());
                    wave.crew.back()->lead.reserve(static_cast<size_t>(RecordSegments::kSegmentCapacity));
                    wave.crew.back()->histogram.assign(static_cast<size_t>(buckets), 0);
                }
                wave.bound_tick.resize(static_cast<size_t>(workers));
                wave.bound_track.resize(static_cast<size_t>(workers));
                wave.targets.resize(static_cast<size_t>(workers));
                wave.out.resize(static_cast<size_t>(workers));
                wave.active.reserve(tracks.size());
                wave.next.reserve(tracks.size());
                wave.ends.reserve(tracks.size() * static_cast<size_t>(workers));
                cumulative.resize(static_cast<size_t>(buckets) + 1);
            }
        }
        catch (const std::bad_alloc&) { workers = 0; }   // the one-thread merge does it all
        if (workers > 1) {
            for (size_t t = 0; t < tracks.size(); ++t)
                if (tracks[t].events.count() > 0) wave.active.push_back(static_cast<int32_t>(t));
            wave.bucket_width = lastTick / buckets + 1;
            wave.phase = WaveMerge::Phase::Histogram;
            crew.run(wave);
            if (wave.failed()) workers = 0;   // (cannot happen: nothing in it allocates or throws)
            for (int b = 0; b < buckets; ++b) {
                int64_t sum = 0;
                for (const std::unique_ptr<MergeWorker>& worker : wave.crew) sum += worker->histogram[static_cast<size_t>(b)];
                cumulative[static_cast<size_t>(b) + 1] = cumulative[static_cast<size_t>(b)] + sum;
            }
            for (const std::unique_ptr<MergeWorker>& worker : wave.crew) std::vector<uint32_t>().swap(worker->histogram);
        }
        int bucket = 0;   // where the last wave ended
        if (workers > 1) statistics.workers = workers;
        while (workers > 1 && merged < totalEvents) {
            // The ranges share the planned events evenly; each ends at a bucket's first tick.
            const int startBucket = bucket;
            const int64_t base = cumulative[static_cast<size_t>(bucket)];
            const int64_t left = totalEvents - merged;
            const bool lastWave = left <= waveLimit;   // it takes all that is left
            const int64_t planned = lastWave ? left : waveEvents;
            int b = bucket;
            for (int r = 0; r < workers; ++r) {
                const int64_t target = base + std::max<int64_t>(1, planned * (r + 1) / workers);
                while (b < buckets && cumulative[static_cast<size_t>(b)] < target) ++b;
                wave.bound_tick[static_cast<size_t>(r)] = b >= buckets ? INT64_MAX : b * wave.bucket_width;
                wave.bound_track[static_cast<size_t>(r)] = 0;
            }
            if (lastWave) wave.bound_tick[static_cast<size_t>(workers) - 1] = INT64_MAX;
            bucket = std::min(b, buckets);
            const size_t n = wave.active.size();
            if (n == 0) break;   // (cannot happen while events are left)
            wave.next.resize(n);   // within the reserved room: cannot fail
            for (size_t i = 0; i < n; ++i) wave.next[i] = position[static_cast<size_t>(wave.active[i])];
            wave.ends.resize(n * static_cast<size_t>(workers));
            wave.phase = WaveMerge::Phase::Search;
            crew.run(wave);
            if (wave.failed()) break;   // (cannot happen, as above) the one-thread merge goes on
            // Where each range goes in the store; returns the wave's end.
            auto place = [&]() {
                int64_t at = merged;
                for (int r = 0; r < workers; ++r) {
                    wave.out[static_cast<size_t>(r)] = at;
                    const int64_t* start = r == 0 ? wave.next.data() : wave.ends.data() + static_cast<size_t>(r - 1) * n;
                    const int64_t* end = wave.ends.data() + static_cast<size_t>(r) * n;
                    for (size_t i = 0; i < n; ++i) at += end[i] - start[i];
                }
                return at;
            };
            int64_t waveEnd = place();
            if (waveEnd == merged) {   // no event below these ticks: the next wave reaches further
                bucket = std::max(bucket, std::min(startBucket + 1, buckets));   // (planning always moves it)
                continue;
            }
            if (waveEnd - merged > waveLimit) {
                // Far more events than planned (ticks with very many events: the tick estimate cannot split them):
                // each range end is found exactly, inside a tick if needed, so memory still grows by about a wave.
                int64_t firstTick = INT64_MAX;
                for (size_t i = 0; i < n; ++i)
                    firstTick = std::min(firstTick, tracks[static_cast<size_t>(wave.active[i])].events.tick_at(wave.next[i]));
                const int64_t waveEndTick = wave.bound_tick[static_cast<size_t>(workers) - 1];
                wave.refine_low_tick = firstTick;
                wave.refine_high_tick = waveEndTick == INT64_MAX ? lastTick : waveEndTick - 1;
                for (int r = 0; r < workers; ++r)
                    wave.targets[static_cast<size_t>(r)] = std::max<int64_t>(1, (r + 1) * waveEvents / workers);
                wave.phase = WaveMerge::Phase::Refine;
                crew.run(wave);
                if (wave.failed()) break;   // out of memory: the one-thread merge goes on
                waveEnd = place();
                ++statistics.refined_waves;
                // The next wave is planned from the bucket where this one really ended (review P2-1): planned from
                // the end it was cut back from, it would hold this wave's left-over on top of a full wave, be refined
                // again, and so on for the rest of the song. Never before this wave's start, so planning moves on.
                const int64_t refinedEndTick = wave.bound_tick[static_cast<size_t>(workers) - 1];
                const int endBucket = static_cast<int>(std::min<int64_t>(refinedEndTick / wave.bucket_width,
                    buckets - 1));
                bucket = std::max(startBucket, endBucket);
            }
            // A wave still far too big (one track with very many events on one tick) is merged here: the threads
            // would need memory for all of it ahead, the one-thread merge needs none.
            int failed = 0;   // the first range that failed (workers: none did)
            if (waveEnd - merged <= 2 * waveLimit) {
                try { store.records.reserve_slots(waveEnd); }
                catch (const std::bad_alloc&) { break; }   // the one-thread merge goes on (and reports it if it runs out)
                wave.phase = WaveMerge::Phase::Merge;
                crew.run(wave);
                while (failed < workers && !wave.crew[static_cast<size_t>(failed)]->redo) ++failed;
            }
            // The ranges before the failed one (all of them if none failed) are a valid start of the wave: what the
            // one-thread merge does per event is done for them in its order (the reports and cancellation checks of
            // every 16,384th event, the index entries, the long events' payloads, the counts), and the consumed
            // track segments become the store's next ones. The rest of the wave is then merged here.
            const int64_t keptEnd = failed < workers ? wave.out[static_cast<size_t>(failed)] : waveEnd;
            if (keptEnd > merged) {
                const int64_t* keptTo = wave.ends.data() + static_cast<size_t>(failed - 1) * n;   // (failed >= 1 here)
                for (int64_t m = (merged + 16383) & ~int64_t(16383); m < keptEnd; m += 16384) {
                    reporter.check();
                    reporter.report(kMergingStage, trackCount, trackCount, 6500 + scale_progress(m, totalEvents, 3000),
                        m, mergeTotal);
                }
                // Counted before the replay below (set_long and message_at need the count). If the replay runs out of
                // memory, the load fails with records counted whose long events have no table number yet
                // (harmless, because a song whose load failed is never read (load_song; every caller checked,
                // review P3-4, 11-19), only discarded).
                store.records.set_count(keptEnd);
                for (int r = 0; r < failed; ++r) {   // the ranges' leading records (see WaveMerge::merge), in order
                    const std::vector<MergeLead>& lead = wave.crew[static_cast<size_t>(r)]->lead;
                    for (size_t k = 0; k < lead.size(); ++k)
                        store.records.place_word(wave.out[static_cast<size_t>(r)] + static_cast<int64_t>(k), lead[k].tick,
                            lead[k].micros, lead[k].word, lead[k].track);
                }
                for (int r = 0; r < failed; ++r) {
                    const MergeWorker& worker = *wave.crew[static_cast<size_t>(r)];
                    for (int32_t eventIndex : worker.indexed) {
                        const IndexInput indexInput = index_input(store.records.message_at(eventIndex));
                        song.source_index.add(indexInput, eventIndex);
                        song.chase_index.add(indexInput, eventIndex);
                    }
                    for (const MergeLong& longEvent : worker.longs) {
                        // As mergeHere: the payload is appended to the song's, then the record gets its number.
                        const int32_t eventIndex = longEvent.position;
                        ParsedTrack& track = tracks[static_cast<size_t>(store.records.message_at(eventIndex).track)];
                        int64_t offset;
                        int32_t length;
                        track.events.long_number_extent(longEvent.track_number, offset, length);
                        for (int64_t copied = 0; copied < length;) {
                            const size_t chunk = static_cast<size_t>(std::min<int64_t>(length - copied, static_cast<int64_t>(scratch.size())));
                            track.payloads.copy_to(offset + copied, scratch.data(), chunk);
                            store.payloads.append(scratch.data(), chunk);
                            copied += static_cast<int64_t>(chunk);
                        }
                        store.records.set_long(eventIndex, store.payloads.length());
                        track.payloads.release_before(offset + length);
                    }
                    statistics.long_events += static_cast<int64_t>(worker.longs.size());
                    noteCount += worker.notes;
                }
                merged = keptEnd;
                // The consumed track segments become the store's next ones; finished tracks are released.
                for (size_t i = 0; i < n; ++i) {
                    const size_t t = static_cast<size_t>(wave.active[i]);
                    ParsedTrack& track = tracks[t];
                    const int64_t from = position[t];
                    const int64_t to = keptTo[i];
                    const int64_t count = track.events.count();
                    for (int64_t last = from | (RecordSegments::kSegmentCapacity - 1); from < to;
                         last += RecordSegments::kSegmentCapacity) {
                        const int64_t index = std::min(last, count - 1);
                        if (index >= to) break;
                        track.events.pass_on_consumed_through(index, store.records);
                        if (index == count - 1) break;
                    }
                    if (to == count) {
                        track.events = EventRecords();
                        track.payloads = PayloadSegments();
                    }
                    position[t] = to;
                }
            }
            if (failed == workers) ++statistics.waves;
            else {
                if (keptEnd > wave.out[0]) ++statistics.partly_redone_waves;
                else ++statistics.redone_waves;
                mergeHere(waveEnd);   // the one-thread result for the rest of the wave, errors included
            }
            const int64_t* reached = wave.ends.data() + static_cast<size_t>(workers - 1) * n;
            size_t kept = 0;
            for (size_t i = 0; i < n; ++i) {
                const size_t t = static_cast<size_t>(wave.active[i]);
                position[t] = reached[i];
                if (position[t] < tracks[t].events.count()) wave.active[kept++] = wave.active[i];
            }
            wave.active.resize(kept);
        }
    }
    mergeHere(totalEvents);   // the whole song, or whatever the waves left
    // Every track is consumed: the handed-on segments nobody took (the parallel merge leaves about one wave of them)
    // are freed as far as whole blocks can be (RecordSegments::release_spare). Spare segments in a block that stays
    // keep their memory until the song is freed, so the song may keep a little more than after the one-thread merge,
    // always less than one wave (under 1 percent of its records).
    statistics.released_segments = store.records.release_spare();
    if (options.merge_statistics != nullptr) *options.merge_statistics = statistics;

    int64_t duration = time_at(clock, endTick);
    if (lastEventTime > duration) duration = lastEventTime;
    reporter.check();
    reporter.report("Finalizing indexes", trackCount, trackCount, 9500, merged, std::max<int64_t>(1, merged));
    store.records.trim();
    store.payloads.trim_last_segment();
    CancellationCheck check = [&reporter]() { reporter.check(); };
    song.source_index.complete(check);
    song.chase_index.complete(check);

    song.file_size = file_size;
    song.format = header.format;
    song.track_count = trackCount;   // the header's count, or fewer when the file holds fewer (DD-566)
    song.division = header.division;
    song.note_count = noteCount;
    song.running_status_repairs = totalRepairs;
    song.repairs = repairs;
    song.duration_us = duration;
    song.partial = totals.cut;   // (full_duration_us: set by the flow, which counted the whole song)
    song.cut_tick = totals.cut ? options.cut_tick : 0;
    song.tracks.resize(tracks.size());
    for (size_t t = 0; t < tracks.size(); ++t) song.tracks[t] = std::move(tracks[t].metadata);

    if (options.collect_tempo_map) {
        TempoClock mapClock(tempos, header.division);
        song.tempo_map.reserve(tempos.size());
        for (const TempoRecord& change : tempos)
            song.tempo_map.push_back(TempoMapEntry{ change.tick, time_at(mapClock, change.tick),
                change.tempo, change.track, change.order });
    }
    reporter.report("Ready", trackCount, trackCount, kProgressScale, 1, 1);
}

// The strict reading takes the file itself; only the repairing one may read a restored view of it. The two are kept
// apart on purpose, here and in the two functions like this one below: with one pointer for both, empty in the strict
// reading, the NDK's clang 18 (r27d, arm64, -O3) set it to empty only after open_container, so a file refused there
// had its own source object deleted by the clean-up. Test: the parity run's err-riff-size-too-large.rmi on a phone.
void load_impl(ByteSource& source, const LoadOptions& options, Song& song, bool lenient)
{
    song = Song();
    LoadRepairs repairs;
    if (!lenient) {
        read_song(source, source.size(), options, song, false, repairs);
        return;
    }
    const std::unique_ptr<ByteSource> restored = undo_text_copy(source, repairs, options.monitor);
    read_song(restored ? *restored : source, source.size(), options, song, true, repairs);
}

// ------------------------------------------------------------ preflight

const int kSourceAttributeCount = 9;
enum Attribute { BankMsb = 0, BankLsb, Program, Volume, Expression, Pan, Sustain, PitchBend, Aftertouch };

int64_t checked_increment(int64_t value, const char* name)
{
    if (value == INT64_MAX) invalid(std::string("The MIDI contains too many ") + name + " records.");
    return value + 1;
}

int64_t checked_add(int64_t value, int64_t addition, const char* name)
{
    if (addition < 0 || value > INT64_MAX - addition) invalid(std::string("The MIDI contains too much ") + name + " data.");
    return value + addition;
}

void add_dispatchable(PreflightCounts& counts, int track)
{
    counts.dispatchable_events = checked_increment(counts.dispatchable_events, "dispatchable-event");
    if (counts.dispatchable_events > INT32_MAX) invalid(kEventLimit);
    counts.events_by_track[static_cast<size_t>(track)] =
        checked_increment(counts.events_by_track[static_cast<size_t>(track)], "track event");
}

void add_source(PreflightCounts& counts, int channel, Attribute attribute)
{
    size_t slot = static_cast<size_t>(channel * kSourceAttributeCount + attribute);
    counts.source_entries_by_slot[slot] = checked_increment(counts.source_entries_by_slot[slot], "source-value entry");
    counts.source_value_entries = checked_increment(counts.source_value_entries, "source-value entry");
}

void add_source_value_entries(PreflightCounts& counts, int channel, int high, uint8_t first)
{
    if (high == 0xB0 && first == 121) {
        add_source(counts, channel, Expression);
        add_source(counts, channel, Pan);
        add_source(counts, channel, Sustain);
        add_source(counts, channel, PitchBend);
        add_source(counts, channel, Aftertouch);
        return;
    }
    Attribute attribute;
    if (high == 0xC0) attribute = Program;
    else if (high == 0xD0) attribute = Aftertouch;
    else if (high == 0xE0) attribute = PitchBend;
    else if (high == 0xB0) {
        switch (first) {
        case 0: attribute = BankMsb; break;
        case 32: attribute = BankLsb; break;
        case 7: attribute = Volume; break;
        case 11: attribute = Expression; break;
        case 10: attribute = Pan; break;
        case 64: attribute = Sustain; break;
        default: return;
        }
    }
    else return;
    add_source(counts, channel, attribute);
}

void add_chase_entries(PreflightCounts& counts, int high, uint8_t first)
{
    if (high == 0xC0 || high == 0xD0 || high == 0xE0 || (high == 0xB0 && (first < 120 || first == 121)))
        counts.chase_state_entries = checked_increment(counts.chase_state_entries, "whole-state chase entry");
    if (high == 0xB0 && (first == 6 || first == 38 || first == 96 || first == 97))
        counts.chase_parameter_value_entries =
            checked_increment(counts.chase_parameter_value_entries, "parameter-state chase entry");
}

template <class Reader>
void scan_track(Reader& reader, int trackIndex, PreflightCounts& counts, std::vector<uint8_t>& laneSeen,
    Reporter& reporter, int64_t trackStart, int64_t fileLength, uint32_t declaredLength, int slot = -1)
{
    uint8_t runningStatus = 0;
    uint8_t lastChannelStatus = 0;
    bool immediatelyAfterMeta = false;
    int32_t order = 0;
    const std::string trackText = std::to_string(trackIndex);
    const size_t track = static_cast<size_t>(slot < 0 ? trackIndex : slot);   // where its counts go
    bool dropped = false, statusFollows = false;   // retry 2 (LenientReader only), as in parse_track
    try {
    while (!reader.at_end()) {
        if ((order & 4095) == 0) {
            reporter.check();
            reporter.report(kInspectingStage, trackIndex, counts.track_count, trackStart + reader.consumed(),
                fileLength, reader.consumed(), std::max<int64_t>(1, declaredLength));
        }
        if (!statusFollows) reader.read_vlq();
        statusFollows = false;
        if (reader.at_end()) {
            if (!Reader::kLenient) invalid("Track " + trackText + " ends after a delta time.");
            reader.note_loose_end();
            break;
        }
        uint8_t first = reader.read_byte();
        uint8_t status;
        int firstData = -1;
        bool repaired = false;
        if (first < 0x80) {
            if (runningStatus < 0x80 || runningStatus >= 0xF0) {
                if (!can_repair_after_meta(lastChannelStatus, immediatelyAfterMeta, first))
                    invalid("Invalid running status in track " + trackText + ".");
                status = lastChannelStatus;
                runningStatus = status;
                repaired = true;
            }
            else status = runningStatus;
            firstData = first;
        }
        else {
            status = first;
            if (status < 0xF0) { runningStatus = status; lastChannelStatus = status; }
        }

        if (status == 0xFF) {
            runningStatus = 0;
            uint8_t metaType = reader.read_byte();
            uint32_t length = reader.read_vlq();
            if (metaType == 0x51 && length == 3) {
                int32_t a = reader.read_byte();
                int32_t b = reader.read_byte();
                int32_t c = reader.read_byte();
                if (((a << 16) | (b << 8) | c) > 0) {
                    counts.tempo_changes = checked_increment(counts.tempo_changes, "tempo-change");
                    counts.tempo_changes_by_track[track] =
                        checked_increment(counts.tempo_changes_by_track[track], "track tempo-change");
                }
            }
            else reader.skip(length);
            immediatelyAfterMeta = true;
            if (metaType == 0x2F && reader.end_marker()) break;
        }
        else if (status == 0xF0 || status == 0xF7) {
            runningStatus = 0;
            immediatelyAfterMeta = false;
            uint32_t length = reader.read_vlq();
            int64_t payloadLength = static_cast<int64_t>(length) + (status == 0xF0 ? 1 : 0);
            add_dispatchable(counts, static_cast<int>(track));
            counts.provisional_payload_bytes = checked_add(counts.provisional_payload_bytes, payloadLength, "SysEx payload");
            counts.payload_bytes_by_track[track] =
                checked_add(counts.payload_bytes_by_track[track], payloadLength, "track SysEx payload");
            if (payloadLength > 3) {
                counts.final_long_payload_bytes = checked_add(counts.final_long_payload_bytes, payloadLength, "long payload");
                counts.final_long_payload_events = checked_increment(counts.final_long_payload_events, "long payload");
            }
            reader.skip(length);
        }
        else if (status < 0xF0) {
            int dataLength = channel_data_length(status);
            uint8_t firstValue = 0, secondValue = 0;
            int dataOffset = 0;
            if (firstData >= 0) { firstValue = static_cast<uint8_t>(firstData); dataOffset = 1; }
            while (dataOffset < dataLength) {
                uint8_t value = reader.read_byte();
                if (value >= 0x80) {
                    if (!Reader::kLenient)
                        invalid("Unexpected status byte inside a channel message in track " + trackText + ".");
                    if (reader.interrupting()) { reader.unread_status(); dropped = true; break; }
                    value = 0x7F;
                    reader.note_value_limited();
                }
                if (dataOffset == 0) firstValue = value; else secondValue = value;
                ++dataOffset;
            }
            if (dropped) {
                reader.note_message_dropped();
                dropped = false;
                statusFollows = true;
                continue;
            }
            add_dispatchable(counts, static_cast<int>(track));
            int high = status & 0xF0;
            int channel = status & 0x0F;
            if (high == 0x90 && secondValue != 0) {
                counts.note_ons = checked_increment(counts.note_ons, "NoteOn");
                size_t slot = track * 16 + static_cast<size_t>(channel);
                if (!laneSeen[slot]) {
                    laneSeen[slot] = 1;
                    counts.routing_lanes = checked_increment(counts.routing_lanes, "track-routing lane");
                    counts.routing_note_lanes_by_channel[static_cast<size_t>(channel)] = checked_increment(
                        counts.routing_note_lanes_by_channel[static_cast<size_t>(channel)], "track-routing channel lane");
                }
            }
            if (high == 0xC0 || (high == 0xB0 && (firstValue == 0 || firstValue == 32))) {
                counts.routing_patch_state_events =
                    checked_increment(counts.routing_patch_state_events, "track-routing patch-state event");
                counts.routing_patch_state_events_by_channel[static_cast<size_t>(channel)] = checked_increment(
                    counts.routing_patch_state_events_by_channel[static_cast<size_t>(channel)],
                    "track-routing channel patch-state event");
            }
            add_source_value_entries(counts, channel, high, firstValue);
            add_chase_entries(counts, high, firstValue);
            if (repaired)
                counts.running_status_repairs = checked_increment(counts.running_status_repairs, "running-status repair");
            immediatelyAfterMeta = false;
        }
        else {
            runningStatus = 0;
            immediatelyAfterMeta = false;
            int dataLength = system_data_length(status);
            if (dataLength > 0) reader.read_byte();
            if (dataLength > 1) reader.read_byte();
            add_dispatchable(counts, static_cast<int>(track));
        }
        ++order;
    }
    }
    catch (const TrackDataEnded&) { reader.data_ended(); }
    catch (const LoadFailure& failure) { if (!reader.stop_at_damage(failure)) throw; }   // retry 3
}

// ---- The lean strict count (the user's option B: "Keep exact figures, but make the separate
// first read count only what the warning needs"). Same counts, progress reports, cancellation checks and errors as
// scan_track with a TrackReader (kept as the reference: preflight_scan_reference), but the bytes are walked through
// a raw window held in registers, delta times are skipped without being decoded, the frequent totals are kept in
// locals and added to `counts` once per track (also when the track fails, so a helper's partial counts stay the
// same), and the overflow checks that can never fire are left out: every per-event total is bounded by the
// 2,147,483,647-event limit (checked at every event, as before) times at most 5 entries or 2^28 SysEx bytes per
// event, and the tempo count by the file size, all far below 2^63. The repairing reading keeps scan_track.
// Every PreflightCounts field is still filled: the fields the box does not use (per-slot source entries, repairs,
// SysEx bytes, tempo changes per track) are touched only by rare events, so leaving them out would save nothing.
class ScanWindow {
public:
    ScanWindow(PayloadStream& stream, uint32_t length, uint8_t* buffer, size_t capacity, FillHook& hook)
        : stream_(stream), buffer_(buffer), capacity_(capacity), remaining_(length), hook_(hook) {}
    const uint8_t* begin() const { return buffer_; }
    const uint8_t* end() const { return buffer_ + count_; }
    bool exhausted() const { return remaining_ == 0; }
    // Bytes consumed when the next byte to read is `at` (TrackReader::consumed).
    int64_t consumed(const uint8_t* at) const { return base_ + (at - buffer_); }
    // TrackReader::fill, called when the window is used up; returns the new window's start (its end is end()).
    const uint8_t* fill()
    {
        base_ += static_cast<int64_t>(count_);
        count_ = 0;
        hook_.before_fill();
        if (remaining_ <= 0) end_of_stream(kTrackEnded);
        size_t requested = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(capacity_), remaining_));
        count_ = stream_.read(buffer_, requested);
        if (count_ == 0) end_of_stream(kTrackEnded);
        remaining_ -= static_cast<int64_t>(count_);
        hook_.after_fill(base_);
        return buffer_;
    }

private:
    PayloadStream& stream_;
    uint8_t* buffer_;
    size_t capacity_;
    int64_t remaining_;
    FillHook& hook_;
    size_t count_ = 0;
    int64_t base_ = 0;
};

// The totals scan_track adds per event, kept in locals (see above).
struct LeanTotals {
    int64_t events = 0, track_events = 0, note_ons = 0, long_bytes = 0, long_events = 0, payload_bytes = 0, tempo = 0,
        source = 0, chase_state = 0, chase_parameter = 0, repairs = 0, lanes = 0, patch = 0;
};

void add_lean_totals(PreflightCounts& counts, size_t track, const LeanTotals& l)
{
    counts.dispatchable_events += l.events;
    counts.events_by_track[track] += l.track_events;
    counts.note_ons += l.note_ons;
    counts.final_long_payload_bytes += l.long_bytes;
    counts.final_long_payload_events += l.long_events;
    counts.provisional_payload_bytes += l.payload_bytes;
    counts.payload_bytes_by_track[track] += l.payload_bytes;
    counts.tempo_changes += l.tempo;
    counts.tempo_changes_by_track[track] += l.tempo;
    counts.source_value_entries += l.source;
    counts.chase_state_entries += l.chase_state;
    counts.chase_parameter_value_entries += l.chase_parameter;
    counts.running_status_repairs += l.repairs;
    counts.routing_lanes += l.lanes;
    counts.routing_patch_state_events += l.patch;
}

void lean_scan_track(ScanWindow& window, int trackIndex, PreflightCounts& counts, std::vector<uint8_t>& laneSeen,
    Reporter& reporter, int64_t trackStart, int64_t fileLength, uint32_t declaredLength, int slot = -1)
{
    const size_t track = static_cast<size_t>(slot < 0 ? trackIndex : slot);
    const int64_t eventRoom = INT32_MAX - counts.dispatchable_events;   // the event limit, as add_dispatchable checks it
    uint8_t* const lanes = laneSeen.data() + track * 16;
    int64_t* const sourceSlots = counts.source_entries_by_slot.data();
    int64_t* const noteLanes = counts.routing_note_lanes_by_channel.data();
    int64_t* const patchByChannel = counts.routing_patch_state_events_by_channel.data();
    LeanTotals l;
    const uint8_t* p = window.begin();
    const uint8_t* e = window.end();
    uint8_t runningStatus = 0;
    uint8_t lastChannelStatus = 0;
    bool immediatelyAfterMeta = false;
    int32_t order = 0;
    auto trackText = [trackIndex]() { return std::to_string(trackIndex); };
#if MIDIBN_VECTOR_PATHS
    const simd::NoteScanFn scanRun = simd::kernels().scan;
#endif
#define MIDIBN_LEAN_BYTE(out) do { if (p == e) { p = window.fill(); e = window.end(); } (out) = *p++; } while (0)
#define MIDIBN_LEAN_VLQ(out) do { uint8_t b_; uint32_t v_ = 0; int i_ = 0; \
        for (;; ++i_) { if (i_ == 4) invalid("A MIDI variable-length quantity exceeds four bytes."); \
            MIDIBN_LEAN_BYTE(b_); v_ = (v_ << 7) | (b_ & 0x7Fu); if ((b_ & 0x80) == 0) break; } \
        (out) = v_; } while (0)
#define MIDIBN_LEAN_SKIP(length) do { int64_t r_ = (length); while (r_ > 0) { \
            if (p == e) { p = window.fill(); e = window.end(); } \
            int64_t t_ = std::min<int64_t>(r_, static_cast<int64_t>(e - p)); p += static_cast<size_t>(t_); r_ -= t_; } } while (0)
    try {
    for (;;) {
        if (p == e && window.exhausted()) break;
        if ((order & 4095) == 0) {
            reporter.check();
            const int64_t consumed = window.consumed(p);
            reporter.report(kInspectingStage, trackIndex, counts.track_count, trackStart + consumed, fileLength,
                consumed, std::max<int64_t>(1, declaredLength));
        }
#if MIDIBN_VECTOR_PATHS
        // a run of note events walked by the vector kernel; it stops before any other event, before the
        // window's last 32 bytes, at the next progress check and at the event limit, so the code below (the
        // reference; MIDIBN_SCALAR=1 uses it alone) sees the same fills, reports and errors.
        if (scanRun) {
            const int64_t room = std::min<int64_t>(4096 - (order & 4095), eventRoom - l.events);
            if (room > 0 && e - p >= 32) {
                simd::NoteScanTotals t;
                uint8_t run = runningStatus;
                const size_t used = scanRun(p, static_cast<size_t>(e - p), run, room, t, lanes, noteLanes);
                if (t.events > 0) {
                    p += used;
                    l.events += t.events;
                    l.track_events += t.events;
                    l.note_ons += t.note_ons;
                    l.lanes += t.lanes;
                    runningStatus = run;
                    lastChannelStatus = run;
                    immediatelyAfterMeta = false;
                    order += static_cast<int32_t>(t.events);
                    continue;
                }
            }
        }
#endif
        // The delta time: only its length matters here.
        {
            uint8_t b;
            MIDIBN_LEAN_BYTE(b);
            if (b & 0x80) {
                MIDIBN_LEAN_BYTE(b);
                if (b & 0x80) {
                    MIDIBN_LEAN_BYTE(b);
                    if (b & 0x80) {
                        MIDIBN_LEAN_BYTE(b);
                        if (b & 0x80) invalid("A MIDI variable-length quantity exceeds four bytes.");
                    }
                }
            }
        }
        if (p == e && window.exhausted()) invalid("Track " + trackText() + " ends after a delta time.");
        uint8_t first;
        MIDIBN_LEAN_BYTE(first);
        uint8_t status;
        bool repaired = false;
        bool runningData = false;
        if (first < 0x80) {
            if (runningStatus < 0x80 || runningStatus >= 0xF0) {
                if (!can_repair_after_meta(lastChannelStatus, immediatelyAfterMeta, first))
                    invalid("Invalid running status in track " + trackText() + ".");
                status = lastChannelStatus;
                runningStatus = status;
                repaired = true;
            }
            else status = runningStatus;
            runningData = true;
        }
        else {
            status = first;
            if (status < 0xF0) { runningStatus = status; lastChannelStatus = status; }
        }

        if (status < 0xF0) {
            const int high = status & 0xF0;
            uint8_t firstValue, secondValue = 0;
            if (runningData) firstValue = first;
            else {
                MIDIBN_LEAN_BYTE(firstValue);
                if (firstValue >= 0x80)
                    invalid("Unexpected status byte inside a channel message in track " + trackText() + ".");
            }
            if (high != 0xC0 && high != 0xD0) {
                MIDIBN_LEAN_BYTE(secondValue);
                if (secondValue >= 0x80)
                    invalid("Unexpected status byte inside a channel message in track " + trackText() + ".");
            }
            if (++l.events > eventRoom) invalid(kEventLimit);
            ++l.track_events;
            const int channel = status & 0x0F;
            if (high == 0x90) {
                if (secondValue != 0) {
                    ++l.note_ons;
                    if (!lanes[channel]) { lanes[channel] = 1; ++l.lanes; ++noteLanes[channel]; }
                }
            }
            else if (high >= 0xB0) {
                int64_t* const slots = sourceSlots + channel * kSourceAttributeCount;
                ++l.chase_state;   // C0, D0, E0 always; B0 below unless it is 120 or 122 and up
                if (high == 0xB0) {
                    switch (firstValue) {
                    case 0: ++slots[BankMsb]; ++l.source; ++l.patch; ++patchByChannel[channel]; break;
                    case 32: ++slots[BankLsb]; ++l.source; ++l.patch; ++patchByChannel[channel]; break;
                    case 7: ++slots[Volume]; ++l.source; break;
                    case 11: ++slots[Expression]; ++l.source; break;
                    case 10: ++slots[Pan]; ++l.source; break;
                    case 64: ++slots[Sustain]; ++l.source; break;
                    case 121:
                        ++slots[Expression]; ++slots[Pan]; ++slots[Sustain]; ++slots[PitchBend]; ++slots[Aftertouch];
                        l.source += 5;
                        break;
                    case 6: case 38: case 96: case 97: ++l.chase_parameter; break;
                    default: break;
                    }
                    if (firstValue >= 120 && firstValue != 121) --l.chase_state;
                }
                else if (high == 0xC0) { ++slots[Program]; ++l.source; ++l.patch; ++patchByChannel[channel]; }
                else if (high == 0xD0) { ++slots[Aftertouch]; ++l.source; }
                else { ++slots[PitchBend]; ++l.source; }
            }
            if (repaired) ++l.repairs;
            immediatelyAfterMeta = false;
        }
        else if (status == 0xFF) {
            runningStatus = 0;
            uint8_t metaType;
            MIDIBN_LEAN_BYTE(metaType);
            uint32_t length;
            MIDIBN_LEAN_VLQ(length);
            if (metaType == 0x51 && length == 3) {
                uint8_t a, b, c;
                MIDIBN_LEAN_BYTE(a);
                MIDIBN_LEAN_BYTE(b);
                MIDIBN_LEAN_BYTE(c);
                if ((a | b | c) != 0) ++l.tempo;
            }
            else MIDIBN_LEAN_SKIP(length);
            immediatelyAfterMeta = true;   // the strict reading reads on after an end marker, as scan_track
        }
        else if (status == 0xF0 || status == 0xF7) {
            runningStatus = 0;
            immediatelyAfterMeta = false;
            uint32_t length;
            MIDIBN_LEAN_VLQ(length);
            const int64_t payloadLength = static_cast<int64_t>(length) + (status == 0xF0 ? 1 : 0);
            if (++l.events > eventRoom) invalid(kEventLimit);
            ++l.track_events;
            l.payload_bytes += payloadLength;
            if (payloadLength > 3) { l.long_bytes += payloadLength; ++l.long_events; }
            MIDIBN_LEAN_SKIP(length);
        }
        else {
            runningStatus = 0;
            immediatelyAfterMeta = false;
            const int dataLength = system_data_length(status);
            uint8_t ignored = 0;
            if (dataLength > 0) MIDIBN_LEAN_BYTE(ignored);
            if (dataLength > 1) MIDIBN_LEAN_BYTE(ignored);
            (void)ignored;
            if (++l.events > eventRoom) invalid(kEventLimit);
            ++l.track_events;
        }
        ++order;
    }
    }
    catch (...) {
        // As add_dispatchable: past the limit the total has the event, the track's own count does not.
        add_lean_totals(counts, track, l);
        throw;
    }
#undef MIDIBN_LEAN_SKIP
#undef MIDIBN_LEAN_VLQ
#undef MIDIBN_LEAN_BYTE
    add_lean_totals(counts, track, l);
}

int64_t sat_add(int64_t left, int64_t right) { return left >= INT64_MAX - right ? INT64_MAX : left + right; }
int64_t sat_mul(int64_t left, int64_t right)
{
    return left == 0 || right == 0 ? 0 : left > INT64_MAX / right ? INT64_MAX : left * right;
}
int64_t warning_threshold(int ps, int64_t overrideBytes = 0)
{
    if (overrideBytes > 0) return overrideBytes;
    return ps == 8 ? 4LL * 1024 * 1024 * 1024 : 1024LL * 1024 * 1024;
}
int64_t divide_round_up(int64_t value, int64_t divisor) { return value == 0 ? 0 : 1 + (value - 1) / divisor; }
int64_t align(int64_t value, int alignment)
{
    int64_t remainder = value % alignment;
    return remainder == 0 ? value : sat_add(value, alignment - remainder);
}

// ---- v2 memory footprint (improvement DD-024). Every size is what this program stores, not what the .NET
// runtime of v1 would have used. `ps` is the pointer size of the build being estimated (4 or 8).
const int64_t kStoredRecordBytes = kStoredEventBytes;   // a stored event (RecordGroup: 10, or 14 with MIDIBN_STORED_MICROS;
                                                        // 24 before an earlier change, 16 before an earlier change, 14 before an earlier change)
const int64_t kTempoTimesBytes = 40;             // the song's tempo map (TempoTimes) per tempo change
const int64_t kLongTableEntryBytes = 8;          // one end offset per SysEx of 4 bytes or more
const int64_t kAllocationOverheadBytes = 16;     // per segment allocation
const int64_t kIndexEntryBytes = 8;
const int64_t kIndexSegmentBytes = 4096 * kIndexEntryBytes;
const int64_t kTempoRecordBytes = 24;
const int64_t kReaderBufferBytes = 65536;
const int64_t kFixedWorkspaceBytes = 1024 * 1024;
const int kRecordSegmentCapacity = 2048;
const int kPayloadSegmentSize = 1024 * 1024;
const int64_t kMaximumActiveAttacks = 1000000;

int64_t record_bytes(int64_t events)
{
    return sat_add(sat_mul(events, kStoredRecordBytes),
        sat_mul(divide_round_up(events, kRecordSegmentCapacity), kAllocationOverheadBytes));
}

// ---- The parallel inspection (the user's): the strict reading's tracks are counted on the
// parse helpers (run_tracks_in_parallel, with the same guards: a thread starter and more than one usable processor,
// at least two tracks that fit the read-ahead window, out of memory = the rest on this thread). Each helper counts
// one track into its own record; the loading thread adds the records in file order, so every count, every progress
// report and cancellation check, and every error are the same as counting on one thread. The repairing reading
// (DD-566) stays on one thread, as in the load.
struct ScanJob : TrackJob {
    PreflightCounts counts;       // this track's counts (its per-track lists have one entry)
    std::vector<uint8_t> lanes;   // this track's 16 channel flags
};

// Adds one track's counts (`part`, counted alone at slot 0) to the totals as track `t`.
void add_track_counts(PreflightCounts& counts, std::vector<uint8_t>& laneSeen, int t, const PreflightCounts& part,
    const std::vector<uint8_t>& lanes)
{
    const size_t track = static_cast<size_t>(t);
    counts.dispatchable_events = checked_add(counts.dispatchable_events, part.dispatchable_events, "dispatchable-event");
    counts.note_ons = checked_add(counts.note_ons, part.note_ons, "NoteOn");
    counts.final_long_payload_bytes =
        checked_add(counts.final_long_payload_bytes, part.final_long_payload_bytes, "long payload");
    counts.final_long_payload_events =
        checked_add(counts.final_long_payload_events, part.final_long_payload_events, "long payload");
    counts.provisional_payload_bytes =
        checked_add(counts.provisional_payload_bytes, part.provisional_payload_bytes, "SysEx payload");
    counts.tempo_changes = checked_add(counts.tempo_changes, part.tempo_changes, "tempo-change");
    counts.source_value_entries = checked_add(counts.source_value_entries, part.source_value_entries, "source-value entry");
    counts.chase_state_entries =
        checked_add(counts.chase_state_entries, part.chase_state_entries, "whole-state chase entry");
    counts.chase_parameter_value_entries = checked_add(counts.chase_parameter_value_entries,
        part.chase_parameter_value_entries, "parameter-state chase entry");
    counts.running_status_repairs =
        checked_add(counts.running_status_repairs, part.running_status_repairs, "running-status repair");
    counts.routing_lanes = checked_add(counts.routing_lanes, part.routing_lanes, "track-routing lane");
    counts.routing_patch_state_events = checked_add(counts.routing_patch_state_events,
        part.routing_patch_state_events, "track-routing patch-state event");
    for (size_t i = 0; i < counts.source_entries_by_slot.size(); ++i)
        counts.source_entries_by_slot[i] =
            checked_add(counts.source_entries_by_slot[i], part.source_entries_by_slot[i], "source-value entry");
    for (size_t c = 0; c < 16; ++c) {
        counts.routing_note_lanes_by_channel[c] = checked_add(counts.routing_note_lanes_by_channel[c],
            part.routing_note_lanes_by_channel[c], "track-routing channel lane");
        counts.routing_patch_state_events_by_channel[c] = checked_add(counts.routing_patch_state_events_by_channel[c],
            part.routing_patch_state_events_by_channel[c], "track-routing channel patch-state event");
    }
    counts.events_by_track[track] = part.events_by_track[0];
    counts.payload_bytes_by_track[track] = part.payload_bytes_by_track[0];
    counts.tempo_changes_by_track[track] = part.tempo_changes_by_track[0];
    std::copy_n(lanes.begin(), 16, laneSeen.begin() + static_cast<std::ptrdiff_t>(track * 16));
}

// Counts tracks from the stream's position on with the helpers; returns how many it counted (see
// run_tracks_in_parallel). `scan_here(t)` counts track t on this thread, exactly as the one-thread loop does.
template <class ScanHere>
int scan_tracks_in_parallel(PayloadStream& stream, const LoadOptions& options, int trackCount, int64_t fileLength,
    PreflightCounts& counts, std::vector<uint8_t>& laneSeen, Reporter& reporter, ScanHere scan_here, bool reference)
{
    const bool logging = reporter.active();
    auto work = [trackCount, fileLength, logging, reference](ScanJob& job, uint8_t* buffer,
        const std::atomic<bool>& abandoned) {
        if (!buffer) throw std::bad_alloc();
        job.counts.track_count = trackCount;   // as the one-thread loop's progress reports show it
        job.counts.events_by_track.assign(1, 0);
        job.counts.payload_bytes_by_track.assign(1, 0);
        job.counts.tempo_changes_by_track.assign(1, 0);
        job.lanes.assign(16, 0);
        SpanSource span(job.raw.get(), job.raw_size);
        PayloadStream in(span, Container{ 0, job.length, false });
        Reporter helper(logging ? &job.log : nullptr, &abandoned);
        const int64_t trackStart = job.header + 8;
        ScanFillHook hook(helper, job.track, trackCount, trackStart, fileLength, job.length);
        if (!reference) {
            ScanWindow window(in, job.length, buffer, kTrackBufferSize, hook);
            lean_scan_track(window, job.track, job.counts, job.lanes, helper, trackStart, fileLength, job.length, 0);
            return;
        }
        TrackReader reader(in, job.length, buffer, kTrackBufferSize, hook);
        scan_track(reader, job.track, job.counts, job.lanes, helper, trackStart, fileLength, job.length, 0);
    };
    auto take = [&](ScanJob& job) {
        // The one-thread loop stops at the event limit as soon as the running total passes it, also when the track
        // has an error further on: the track's counts up to its error say whether it passed it first.
        if (counts.dispatchable_events > INT32_MAX - job.counts.dispatchable_events) invalid(kEventLimit);
        if (job.error) std::rethrow_exception(job.error);
        add_track_counts(counts, laneSeen, job.track, job.counts, job.lanes);
    };
    auto give_up = [](int) {};   // nothing was added for a track not taken
    return run_tracks_in_parallel<ScanJob>(stream, options, trackCount, reporter, work, take, scan_here, give_up);
}

// `input` and `file_size`: as in read_song.
void inspect_song(ByteSource& input, int64_t file_size, PreflightCounts& counts, LoadMonitor* monitor, bool lenient,
    LoadRepairs& repairs, const LoadOptions* parallel, bool reference)
{
    Reporter reporter(monitor);
    Container container = lenient ? open_container_lenient(input, repairs, reporter) : open_container(input, &reporter);
    PayloadStream stream(input, container);
    const int64_t fileLength = std::max<int64_t>(1, stream.length());
    reporter.report(kInspectingStage, 0, 0, 0, fileLength, 0, fileLength);
    Header header = read_header(stream, reporter);
    counts = PreflightCounts();
    counts.file_size = file_size;
    counts.format = header.format;
    counts.track_count = header.track_count;
    counts.division = header.division;
    counts.events_by_track.assign(static_cast<size_t>(header.track_count), 0);
    counts.payload_bytes_by_track.assign(static_cast<size_t>(header.track_count), 0);
    counts.tempo_changes_by_track.assign(static_cast<size_t>(header.track_count), 0);
    std::vector<uint8_t> laneSeen(static_cast<size_t>(header.track_count) * 16, 0);
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[kTrackBufferSize]);
    // One track of the strict reading on this thread, from the stream's position (also used by the parallel count).
    auto scanHere = [&](int t) {
        reporter.check();
        require_chunk(stream, "MTrk");
        uint32_t length = read_u32be(stream);
        int64_t trackStart = stream.position();
        ScanFillHook hook(reporter, t, header.track_count, trackStart, fileLength, length);
        if (!reference) {
            ScanWindow window(stream, length, buffer.get(), kTrackBufferSize, hook);
            lean_scan_track(window, t, counts, laneSeen, reporter, trackStart, fileLength, length);
            return;
        }
        TrackReader reader(stream, length, buffer.get(), kTrackBufferSize, hook);
        scan_track(reader, t, counts, laneSeen, reporter, trackStart, fileLength, length);
    };
    int first = 0;
    if (!lenient && parallel)
        first = scan_tracks_in_parallel(stream, *parallel, header.track_count, fileLength, counts, laneSeen, reporter,
            scanHere, reference);
    for (int t = first; t < header.track_count; ++t) {
        if (!lenient) { scanHere(t); continue; }
        reporter.check();
        uint32_t length;
        {
            // The repairing reading (DD-566), as in load_impl.
            if (!next_track_chunk(stream, length, header.track_count - t, repairs, reporter)) {
                if (t == 0) invalid("Expected MIDI chunk MTrk.");
                counts.track_count = t;
                counts.events_by_track.resize(static_cast<size_t>(t));
                counts.payload_bytes_by_track.resize(static_cast<size_t>(t));
                counts.tempo_changes_by_track.resize(static_cast<size_t>(t));
                break;
            }
            int64_t trackStart = stream.position();
            ScanFillHook hook(reporter, t, header.track_count, trackStart, fileLength, length);
            // What a failed try leaves is undone: the totals (the per-track lists set aside while copying) and this
            // track's entries.
            const size_t track = static_cast<size_t>(t);
            PreflightCounts before;
            {
                std::vector<int64_t> events, payloads, tempoChanges;
                events.swap(counts.events_by_track);
                payloads.swap(counts.payload_bytes_by_track);
                tempoChanges.swap(counts.tempo_changes_by_track);
                before = counts;
                events.swap(counts.events_by_track);
                payloads.swap(counts.payload_bytes_by_track);
                tempoChanges.swap(counts.tempo_changes_by_track);
            }
            const int64_t eventsBefore = counts.events_by_track[track];
            const int64_t payloadsBefore = counts.payload_bytes_by_track[track];
            const int64_t tempoChangesBefore = counts.tempo_changes_by_track[track];
            uint8_t lanesBefore[16];
            std::copy_n(laneSeen.begin() + static_cast<std::ptrdiff_t>(track * 16), 16, lanesBefore);
            read_track_leniently(stream, length, t == header.track_count - 1, buffer.get(), hook, t,
                [&](LenientReader& reader) {
                    scan_track(reader, t, counts, laneSeen, reporter, trackStart, fileLength, length);
                },
                [&]() {
                    std::vector<int64_t> events, payloads, tempoChanges;
                    events.swap(counts.events_by_track);
                    payloads.swap(counts.payload_bytes_by_track);
                    tempoChanges.swap(counts.tempo_changes_by_track);
                    counts = before;   // `before` holds no lists
                    events.swap(counts.events_by_track);
                    payloads.swap(counts.payload_bytes_by_track);
                    tempoChanges.swap(counts.tempo_changes_by_track);
                    counts.events_by_track[track] = eventsBefore;
                    counts.payload_bytes_by_track[track] = payloadsBefore;
                    counts.tempo_changes_by_track[track] = tempoChangesBefore;
                    std::copy_n(lanesBefore, 16, laneSeen.begin() + static_cast<std::ptrdiff_t>(track * 16));
                });
        }
    }
    for (size_t channel = 0; channel < 16; ++channel)
        counts.routing_patch_timeline_upper_bound = sat_add(counts.routing_patch_timeline_upper_bound,
            sat_mul(counts.routing_note_lanes_by_channel[channel], counts.routing_patch_state_events_by_channel[channel]));
    counts.routing_generated_state_upper_bound =
        sat_mul(3, sat_add(counts.note_ons, counts.routing_patch_state_events));
    reporter.check();
    reporter.report(kInspectingStage, header.track_count, header.track_count, fileLength, fileLength, 1, 1);
}

void preflight_impl(ByteSource& source, PreflightCounts& counts, LoadMonitor* monitor, bool lenient,
    const LoadOptions* parallel = nullptr, bool reference = false)
{
    LoadRepairs repairs;
    if (!lenient) {   // apart from the repairing reading: see load_impl
        inspect_song(source, source.size(), counts, monitor, false, repairs, parallel, reference);
        return;
    }
    const std::unique_ptr<ByteSource> restored = undo_text_copy(source, repairs, monitor);
    inspect_song(restored ? *restored : source, source.size(), counts, monitor, true, repairs, parallel, reference);
}

// The error's texts get their room first: once memory has run out there may be none left for the text that says so, and
// that second failure would leave this function and end the program.
template <typename F>
bool guarded(LoadError& error, F body)
{
    try {
        error.type.reserve(32);
        error.message.reserve(128);
        body();
        return true;
    }
    catch (const LoadFailure& failure) {
        error.type = failure.type;
        error.message = failure.message;
    }
    catch (const std::bad_alloc&) {
        error.type = "OutOfMemoryException";
        error.message = messages::out_of_memory();
    }
    return false;
}

// ------------------------------------------------------------ repairing reading:

// A file that was once copied as text instead of as data, read without the bytes that copy added: a 0D before every 0A
// (spare 0x0D), or a 0A after every 0D (spare 0x0A). A view: nothing is copied but one block at a time, so a large
// file costs no memory worth naming (8 bytes per 64 KB of it).
class TextCopyView : public ByteSource {
public:
    TextCopyView(ByteSource& source, uint8_t spare)
        : source_(source), spare_(spare), raw_(new uint8_t[kBlock + 2]), block_(new uint8_t[kBlock]) {}

    // Reads the whole file once. False when it has no spare byte, or a 0A without a 0D before it (or a 0D without a 0A
    // after it): such a copy leaves none. In nearly every other file the first few hundred bytes show that.
    bool find_spare_bytes(LoadMonitor& monitor)
    {
        const int64_t raw = source_.size();
        for (int64_t start = 0; start < raw; start += static_cast<int64_t>(kBlock)) {
            if (monitor.cancellation_requested()) fail(kCancellationType, kCancellationMessage);
            starts_.push_back(size_);
            if (!load_block(starts_.size() - 1)) return false;
            size_ += static_cast<int64_t>(count_);
        }
        return size_ < raw;
    }
    int64_t spare_bytes() const { return source_.size() - size_; }

    int64_t size() const override { return size_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size_ || count == 0) return 0;
        // The last block starting at or before the offset (a block of spare bytes only is empty: the next one starts
        // at the same offset and is the one found).
        const size_t index = static_cast<size_t>(std::upper_bound(starts_.begin(), starts_.end(), offset) - starts_.begin()) - 1;
        if (index != loaded_) load_block(index);
        const size_t at = static_cast<size_t>(offset - starts_[index]);
        const size_t n = std::min(count, count_ - at);
        std::memcpy(buffer, block_.get() + at, n);
        return n;
    }

private:
    static constexpr size_t kBlock = 65536;

    // Fills block_ with the bytes kept of the file's block; false at a 0A or 0D the text copy would not have left so.
    bool load_block(size_t index)
    {
        const int64_t start = static_cast<int64_t>(index) * static_cast<int64_t>(kBlock);
        const int64_t from = std::max<int64_t>(0, start - 1);   // with the byte before and the byte after the block
        const int64_t end = std::min<int64_t>(source_.size(), start + static_cast<int64_t>(kBlock));
        const int64_t to = std::min<int64_t>(source_.size(), end + 1);
        read_exactly(source_, from, raw_.get(), static_cast<size_t>(to - from), "The MIDI track ended unexpectedly.");
        const uint8_t* const b = raw_.get();
        count_ = 0;
        loaded_ = index;
        for (size_t i = static_cast<size_t>(start - from), n = static_cast<size_t>(end - from); i < n; ++i) {
            const bool afterReturn = i > 0 && b[i - 1] == 0x0D;
            const bool beforeFeed = from + static_cast<int64_t>(i) + 1 < to && b[i + 1] == 0x0A;
            if (spare_ == 0x0D ? b[i] == 0x0A && !afterReturn : b[i] == 0x0D && !beforeFeed) return false;
            if (b[i] == spare_ && (spare_ == 0x0D ? beforeFeed : afterReturn)) continue;
            block_[count_++] = b[i];
        }
        return true;
    }

    ByteSource& source_;
    const uint8_t spare_;
    std::unique_ptr<uint8_t[]> raw_;
    std::unique_ptr<uint8_t[]> block_;   // the bytes kept of block loaded_, count_ of them
    size_t count_ = 0;
    size_t loaded_ = SIZE_MAX;
    std::vector<int64_t> starts_;        // where each block of the file begins in the view
    int64_t size_ = 0;
};

// The bytes left after the tracks the header names, in a file the strict reading accepts.
int64_t bytes_after_tracks(ByteSource& source, int tracks)
{
    PayloadStream stream(source, open_container(source));
    uint8_t header[8];
    int64_t at = 0;
    for (int chunk = 0; chunk <= tracks && peek_exactly(stream, at, header, 8); ++chunk)   // "MThd", then the tracks
        at += 8 + ((static_cast<int64_t>(header[4]) << 24) | (header[5] << 16) | (header[6] << 8) | header[7]);
    return stream.length() - at;
}

// The file without the bytes a text copy added, or null when it is not such a file. Only a file that the strict reading
// then accepts whole is read this way; anything else stays as it is. When every 0A follows a 0D and every 0D precedes a
// 0A, either byte could be the added one: the strict reading refuses most wrong guesses, and of two it accepts, the one
// that leaves fewer bytes after the header's last track is taken (a user file names 13 tracks, or 10 with the wrong byte
// taken out), else the usual kind (0D added). A RIFF/RMID file is treated the same
// (its own lengths fit again too). Runs only in the repairing reading, so a sound file never gets here; each pass over
// a file decides by itself and, from the same bytes, alike. Too little memory is reported as such.
// `monitor` (may be null) is only asked about Cancel.
std::unique_ptr<ByteSource> undo_text_copy(ByteSource& source, LoadRepairs& repairs, LoadMonitor* monitor)
{
    CancelOnlyMonitor quiet(monitor, kLookUnasked);
    std::unique_ptr<TextCopyView> best;
    int64_t bestLeft = 0;
    uint8_t head[4];
    if (source.size() < 4) return nullptr;
    read_exactly(source, 0, head, 4, "The MIDI file header ended unexpectedly.");
    if (!matches(head, "MThd") && !matches(head, "RIFF")) return nullptr;
    // A file without a single 0D is no text copy of either kind, and restore_header reads all of it to know that: one
    // reading then answers both. In any other file it stops at the first 0D.
    bool noReturns = false;
    std::unique_ptr<ByteSource> lost = restore_header(source, repairs, &quiet, &noReturns);
    if (noReturns) return lost;
    for (const uint8_t spare : { uint8_t(0x0D), uint8_t(0x0A) }) {
        std::unique_ptr<TextCopyView> view(new TextCopyView(source, spare));
        if (!view->find_spare_bytes(quiet)) continue;
        LoadError refused;
        PreflightCounts counts;
        if (guarded(refused, [&]() { preflight_impl(*view, counts, &quiet, false); })) {
            const int64_t left = bytes_after_tracks(*view, counts.track_count);
            if (!best || left < bestLeft) {
                best = std::move(view);
                bestLeft = left;
            }
            if (bestLeft == 0) break;
        }
        else if (refused.type == "OutOfMemoryException") throw std::bad_alloc();
        else if (is_cancellation(refused)) fail(kCancellationType, kCancellationMessage);
    }
    if (!best) return restore_header(source, repairs);
    repairs.spare_bytes = best->spare_bytes();
    return best;
}

// Whether the chunk at the position is a track whose name "MTrk" has one wrong letter. A harmless chunk of another kind must
// not become a track, nor push a real one out, so all of this must hold:
// - exactly one letter differs, and the chunk fits in the file;
// - its data ends with an end marker exactly at its stated end, and the strict reading accepts all of it;
// - fewer real "MTrk" chunks follow than the header still wants (needed), so a track would be missing otherwise.
bool damaged_track_name(const PayloadStream& stream, int64_t position, const uint8_t* header, uint32_t length, int needed)
{
    int same = 0;
    for (int i = 0; i < 4; ++i) same += header[i] == static_cast<uint8_t>("MTrk"[i]);
    if (same != 3 || length < 4 || static_cast<int64_t>(length) > stream.length() - position - 8) return false;
    PayloadStream data = stream;   // the caller's position stays
    const int64_t start = position + 8;
    uint8_t next[8];
    if (!peek_exactly(data, start + length - 3, next, 3) || next[0] != 0xFF || next[1] != 0x2F || next[2] != 0) return false;
    int64_t at = start + length;
    const int kChunksLooked = 4096;   // a file with more chunks than this ahead is left as it is
    for (int looked = 0, tracks = 0; peek_exactly(data, at, next, 8); ++looked) {
        if (matches(next, "MTrk")) ++tracks;
        else if (!printable_id(next)) break;
        if (tracks >= needed || looked >= kChunksLooked) return false;
        at += 8 + ((static_cast<int64_t>(next[4]) << 24) | (next[5] << 16) | (next[6] << 8) | next[7]);
    }
    LoadError refused;
    return guarded(refused, [&]() {
        Reporter silent(nullptr);
        std::unique_ptr<uint8_t[]> buffer(new uint8_t[kTrackBufferSize]);
        PreflightCounts counts;
        counts.track_count = 1;
        counts.events_by_track.assign(1, 0);
        counts.payload_bytes_by_track.assign(1, 0);
        counts.tempo_changes_by_track.assign(1, 0);
        std::vector<uint8_t> lanes(16, 0);
        data.seek(start);
        ScanFillHook hook(silent, 0, 1, start, data.length(), length);
        TrackReader reader(data, length, buffer.get(), kTrackBufferSize, hook);
        scan_track(reader, 0, counts, lanes, silent, start, data.length(), length);
    });
}

// Rescales progress from an inner stage into a share of the whole flow, as
// the delegates in v1 MidiFileParser.LoadWithPreflight do.
class ScaledMonitor : public LoadMonitor {
public:
    ScaledMonitor(LoadMonitor* inner, int64_t base, int64_t share) : inner_(inner), base_(base), share_(share) {}
    void progress(const LoadProgress& p) override
    {
        if (!inner_) return;
        inner_->progress(LoadProgress(p.stage, p.completed_tracks, p.total_tracks,
            base_ + p.overall_completed * share_ / p.overall_total, kProgressScale, p.stage_completed, p.stage_total));
    }
    bool cancellation_requested() override { return inner_ && inner_->cancellation_requested(); }

private:
    LoadMonitor* inner_;
    int64_t base_;
    int64_t share_;
};

// passes every report on unchanged and remembers the furthest overall progress sent, so that the
// partial load's stages after a failed load (the inspection, the counting pass, each cut load) continue the bar from
// there instead of taking it back.
class HighWaterMonitor : public LoadMonitor {
public:
    explicit HighWaterMonitor(LoadMonitor* inner) : inner_(inner) {}
    void progress(const LoadProgress& p) override
    {
        if (!inner_) return;
        if (p.overall_total > 0) reached_ = std::max(reached_, p.overall_completed * kProgressScale / p.overall_total);
        inner_->progress(p);
    }
    bool cancellation_requested() override { return inner_ && inner_->cancellation_requested(); }
    int64_t reached() const { return std::min<int64_t>(reached_, kProgressScale); }

private:
    LoadMonitor* inner_;
    int64_t reached_ = 0;
};
// a file with a 0D put back at a few places, or with one byte read as zero. A view: nothing is copied.
class RestoredView : public ByteSource {
public:
    RestoredView(ByteSource& source, std::vector<int64_t> returns, int64_t zeroed)
        : source_(source), returns_(std::move(returns)), zeroed_(zeroed) {}
    int64_t size() const override { return source_.size() + static_cast<int64_t>(returns_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size() || count == 0) return 0;
        size_t low = 0, high = returns_.size();   // low: how many of the bytes put back come before the offset
        while (low < high) {
            const size_t middle = low + (high - low) / 2;
            if (returns_[middle] + static_cast<int64_t>(middle) < offset) low = middle + 1; else high = middle;
        }
        const int64_t next = low < returns_.size() ? returns_[low] + static_cast<int64_t>(low) : size();
        if (next == offset) { buffer[0] = 0x0D; return 1; }
        const int64_t from = offset - static_cast<int64_t>(low);
        const size_t n = source_.read_at(from, buffer, static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count), next - offset)));
        if (zeroed_ >= from && zeroed_ < from + static_cast<int64_t>(n)) buffer[zeroed_ - from] = 0;
        return n;
    }

private:
    ByteSource& source_;
    const std::vector<int64_t> returns_;   // places in the file, ascending: a 0D comes before the byte there
    const int64_t zeroed_;                 // -1: none
};

uint32_t be32(const uint8_t* b)
{
    return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) | (static_cast<uint32_t>(b[2]) << 8) | b[3];
}

// Two kinds of damage in a file's structure that can be undone with certainty (both from user files); null: neither.
// - The format number has a wrong first byte (it is 0 in every MIDI file), while the header names exactly the tracks that
//   follow it, each starting where the one before it ends.
// - The file has no 0D at all, because a copy took every one out. In the header (then five bytes instead of six) it is put
//   back when exactly one place gives a usable header that names exactly the tracks in the file; in a track's length, when
//   it then is exactly the distance to the track's real end. Bytes lost inside a track's events are not guessed at.
// `no_returns`: only the second kind is looked for, and it is set once the whole file is known to have no 0D; `monitor` is
// asked about Cancel meanwhile.
std::unique_ptr<ByteSource> restore_header(ByteSource& source, LoadRepairs& repairs, LoadMonitor* monitor, bool* no_returns)
{
    static const uint8_t start[8] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6 };
    const int64_t size = source.size();
    uint8_t head[18];
    if (size < 26) return nullptr;
    read_exactly(source, 0, head, sizeof(head), "The MIDI file header ended unexpectedly.");
    if (std::memcmp(head, start, 8) != 0) return nullptr;
    const auto u16 = [](const uint8_t* b) { return (b[0] << 8) | b[1]; };
    const bool shortHeader = matches(head + 13, "MTrk");
    if (!shortHeader && !matches(head + 14, "MTrk")) return nullptr;
    if (!shortHeader && head[8] != 0 && head[9] <= 1) {
        if (no_returns) return nullptr;
        int64_t at = 14;
        int tracks = 0;
        uint8_t chunk[8];
        for (; at + 8 <= size && tracks < 65536; ++tracks) {
            read_exactly(source, at, chunk, 8, "The MIDI file header ended unexpectedly.");
            if (!matches(chunk, "MTrk")) break;
            at += 8 + static_cast<int64_t>(be32(chunk + 4));
        }
        if (tracks != u16(head + 10) || at > size || (head[9] == 0 && tracks != 1)) return nullptr;
        repairs.header_corrected = true;
        return std::unique_ptr<ByteSource>(new RestoredView(source, std::vector<int64_t>(), 8));
    }
    // Where the tracks start: the first one, and every "MTrk" directly after an end marker.
    std::vector<int64_t> tracks(1, shortHeader ? 13 : 14);
    std::unique_ptr<uint8_t[]> block(new uint8_t[65536]);
    bool ended = false;
    for (int64_t at = 0;; at += 65536 - 6) {
        if (monitor && monitor->cancellation_requested()) fail(kCancellationType, kCancellationMessage);
        const size_t n = static_cast<size_t>(std::min<int64_t>(65536, size - at));
        read_exactly(source, at, block.get(), n, "The MIDI track ended unexpectedly.");
        if (std::memchr(block.get(), 0x0D, n)) return nullptr;
        for (size_t i = 0; i + 7 <= n; ++i)
            if (block[i] == 0xFF && block[i + 1] == 0x2F && block[i + 2] == 0 && matches(block.get() + i + 3, "MTrk")) {
                if (tracks.size() >= 65535) return nullptr;
                tracks.push_back(at + static_cast<int64_t>(i) + 3);
            }
        if (at + static_cast<int64_t>(n) == size) {
            ended = block[n - 3] == 0xFF && block[n - 2] == 0x2F && block[n - 1] == 0;
            break;
        }
    }
    if (no_returns) *no_returns = true;
    std::vector<int64_t> returns;
    if (shortHeader) {
        for (int place = 0; place < 6; ++place) {
            uint8_t full[6];
            for (int i = 0; i < 6; ++i) full[i] = i == place ? 0x0D : head[8 + i - (i > place ? 1 : 0)];
            if (u16(full) > 1 || u16(full + 4) == 0 || (full[4] & 0x80) != 0 || u16(full + 2) != static_cast<int>(tracks.size())) continue;
            if (!returns.empty()) return nullptr;   // two places fit: not certain
            returns.push_back(8 + place);
        }
        if (returns.empty()) return nullptr;
    }
    for (size_t t = 0; t < tracks.size(); ++t) {
        const int64_t length = tracks[t] + 4;
        if (t + 1 == tracks.size() && !ended) break;
        const int64_t end = t + 1 < tracks.size() ? tracks[t + 1] : size;
        uint8_t stated[4];
        if (end - length < 4) continue;
        read_exactly(source, length, stated, 4, "The MIDI track ended unexpectedly.");
        if (length + 4 + static_cast<int64_t>(be32(stated)) == end) continue;
        for (int place = 0; place < 4; ++place) {
            uint8_t full[4];
            for (int i = 0; i < 4; ++i) full[i] = i == place ? 0x0D : stated[i - (i > place ? 1 : 0)];
            if (length + 3 + static_cast<int64_t>(be32(full)) != end) continue;
            if (place == 3) {   // any track of 12 bytes with a wrong length would fit: the first event has to begin at the fourth byte
                uint8_t next = 0;
                read_exactly(source, length + 4, &next, 1, "The MIDI track ended unexpectedly.");
                if (stated[3] != 0 || next < 0x80) break;
            }
            returns.push_back(length + place);
            break;
        }
    }
    if (returns.empty()) return nullptr;
    repairs.lost_bytes = static_cast<int64_t>(returns.size());
    return std::unique_ptr<ByteSource>(new RestoredView(source, std::move(returns), -1));
}

// ---- PARTLOAD.md recommendation 1): the partial load of the 32-bit players.

// Out of memory, as the loader reports it: a failed allocation, or the compact parse's refusal for lack of memory.
bool is_memory_failure(const LoadError& error)
{
    return error.type == "OutOfMemoryException" ||
        (error.type == "InvalidDataException" && error.message.compare(0, 24, "Memory allocation failed") == 0);
}

// The counting pass (project decision of 12-20: a separate pass, run only when a song needs a cut, shown as part of the
// inspection stage): how many bytes the loader stores for the events of each slice of the song's time, the song's
// tempo changes and its last tick. Slices start one tick wide and double in width whenever a later tick does not fit,
// so the counts are exact and the cut can be placed within 1/2048 of the song's length.
const size_t kTimeSlices = 4096;

struct TimeCounts {
    int64_t width = 1;              // ticks per slice
    std::vector<int64_t> bytes;     // kTimeSlices entries: stored bytes of the events whose tick falls in the slice
    int64_t total = 0;
    std::vector<TempoRecord> tempos;
    int64_t end_tick = 0;           // the largest track end (the tick of its last event)
    int division = 0;
    int64_t estimated_bytes = 0;    // of `total`, bytes estimated (the rest of a track the walk could not read)
};

void add_time_bytes(TimeCounts& c, int64_t tick, int64_t bytes)
{
    while (tick / c.width >= static_cast<int64_t>(kTimeSlices)) {
        for (size_t i = 0; i < kTimeSlices / 2; ++i) c.bytes[i] = c.bytes[2 * i] + c.bytes[2 * i + 1];
        std::fill(c.bytes.begin() + static_cast<std::ptrdiff_t>(kTimeSlices / 2), c.bytes.end(), int64_t(0));
        c.width *= 2;
    }
    c.bytes[static_cast<size_t>(tick / c.width)] = sat_add(c.bytes[static_cast<size_t>(tick / c.width)], bytes);
    c.total = sat_add(c.total, bytes);
}

// The counting pass at an event longer than its whole buffer `data` (which starts at it): moves `cursor` past it, as
// scan_track_events would with all its bytes there. Only a SysEx or a meta event can be that long. False, with nothing
// changed: it does not end within the track.
bool pass_long_event(const uint8_t* data, size_t size, int64_t trackLength, TrackCursor& cursor)
{
    size_t q = 0;
    uint32_t delta, length;
    if (scan_vlq(data, size, q, delta) != 0 || q + 2 > size) return false;
    const uint8_t status = data[q++];
    if (status == 0xFF) ++q;   // the meta type
    else if (status != 0xF0 && status != 0xF7) return false;
    if (scan_vlq(data, size, q, length) != 0) return false;
    const int64_t end = cursor.offset + static_cast<int64_t>(q) + static_cast<int64_t>(length);
    if (end > trackLength || cursor.tick > INT64_MAX - static_cast<int64_t>(delta)) return false;
    if (status != 0xFF) {
        ++cursor.records;
        ++cursor.long_events;
        cursor.payload_bytes += static_cast<int64_t>(length) + (status == 0xF0 ? 1 : 0);
    }
    cursor.offset = end;
    cursor.tick += delta;
    ++cursor.order;
    cursor.running_status = 0;
    cursor.after_meta = status == 0xFF;
    return true;
}

// The events of one track as the repairing load stores them (parse_events with a LenientReader, which this follows
// event by event), added to the counts; `c.end_tick` as finish_track would set it for the whole track.
void count_track_leniently(LenientReader& reader, int trackIndex, TimeCounts& c)
{
    uint8_t runningStatus = 0, lastChannelStatus = 0;
    bool immediatelyAfterMeta = false, statusFollows = false;
    int32_t order = 0;
    int64_t tick = 0, completeTick = 0;
    try {
        while (!reader.at_end()) {
            const uint32_t delta = statusFollows ? 0 : reader.read_vlq();
            statusFollows = false;
            if (tick > INT64_MAX - static_cast<int64_t>(delta)) fail("OverflowException", messages::event_time_too_large());
            tick += delta;
            if (reader.at_end()) {
                reader.note_loose_end();
                break;
            }
            const uint8_t first = reader.read_byte();
            uint8_t status = first;
            int have = 0;
            if (first < 0x80) {
                if (runningStatus < 0x80 || runningStatus >= 0xF0) {
                    if (!can_repair_after_meta(lastChannelStatus, immediatelyAfterMeta, first))
                        invalid("Invalid running status in track " + std::to_string(trackIndex) + ".");
                    runningStatus = lastChannelStatus;
                }
                status = runningStatus;
                have = 1;
            }
            else if (status < 0xF0) runningStatus = lastChannelStatus = status;
            if (status == 0xFF) {
                runningStatus = 0;
                const uint8_t type = reader.read_byte();
                const uint32_t length = reader.read_vlq();
                if (type == 0x51 && length == 3) {
                    int32_t tempo = 0;
                    for (int i = 0; i < 3; ++i) tempo = (tempo << 8) | reader.read_byte();
                    if (tempo > 0) c.tempos.push_back(TempoRecord{ tick, tempo, trackIndex, order });
                }
                else reader.skip(length);
                immediatelyAfterMeta = true;
                if (type == 0x2F && reader.end_marker()) { completeTick = tick; break; }
            }
            else if (status >= 0xF0) {
                runningStatus = 0;
                immediatelyAfterMeta = false;
                int64_t payload = 0;
                if (status == 0xF0 || status == 0xF7) {
                    const uint32_t length = reader.read_vlq();
                    reader.skip(length);
                    payload = static_cast<int64_t>(length) + (status == 0xF0 ? 1 : 0);
                    if (payload <= 3) payload = 0;   // kept in the record itself
                }
                else for (int need = system_data_length(status); need > 0; --need) reader.read_byte();
                add_time_bytes(c, tick, kStoredRecordBytes + payload);
            }
            else {
                bool dropped = false;
                for (const int need = channel_data_length(status); have < need && !dropped; ++have) {
                    if (reader.read_byte() < 0x80) continue;
                    if (reader.interrupting()) { reader.unread_status(); dropped = true; }
                    else reader.note_value_limited();
                }
                if (dropped) {
                    reader.note_message_dropped();
                    statusFollows = true;
                    continue;
                }
                add_time_bytes(c, tick, kStoredRecordBytes);
                immediatelyAfterMeta = false;
            }
            completeTick = tick;
            ++order;
        }
    }
    catch (const TrackDataEnded&) { reader.data_ended(); }
    catch (const LoadFailure& failure) { if (!reader.stop_at_damage(failure)) throw; }
    if (completeTick > c.end_tick) c.end_tick = completeTick;
}

// Walks every track, reading the container and the chunks as the load will. The strict reading: with the split parse's
// pre-scan (scan_track_events, a call at every event); an event it refuses (the load refuses it too) ends that track's
// walk, the rest counted as the most events its bytes could hold (two bytes each), all at that time. The repairing
// reading (`lenient`): with the load's own reader and retries, because a damaged file's lengths cannot be trusted: with
// the pre-scan a wrong one ended the pass, and the song was refused for lack of memory instead of loading in part.
// `input`: as in read_song.
void count_input_by_time(ByteSource& input, bool lenient, LoadMonitor* monitor, TimeCounts& c, LoadRepairs& repairs)
{
    Reporter reporter(monitor);
    Container container = lenient ? open_container_lenient(input, repairs, reporter) : open_container(input, &reporter);
    PayloadStream stream(input, container);
    const int64_t fileLength = std::max<int64_t>(1, stream.length());
    reporter.report(kInspectingStage, 0, 0, 0, fileLength, 0, fileLength);
    Header header = read_header(stream, reporter);
    c = TimeCounts();
    c.bytes.assign(kTimeSlices, 0);
    c.division = header.division;
    const size_t kChunk = lenient ? kTrackBufferSize : size_t(4) << 20;
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[kChunk]);
    uint8_t* const buf = buffer.get();
    std::vector<int64_t> bytesBefore;
    for (int t = 0; t < header.track_count; ++t) {
        reporter.check();
        uint32_t length;
        if (lenient) {
            if (!next_track_chunk(stream, length, header.track_count - t, repairs, reporter)) break;
            ScanFillHook hook(reporter, t, header.track_count, stream.position(), fileLength, length);
            bytesBefore = c.bytes;
            const size_t temposBefore = c.tempos.size();
            const int64_t widthBefore = c.width, totalBefore = c.total, endBefore = c.end_tick;
            read_track_leniently(stream, length, t == header.track_count - 1, buf, hook, t,
                [&](LenientReader& reader) { count_track_leniently(reader, t, c); },
                [&]() {
                    c.bytes = bytesBefore;
                    c.tempos.erase(c.tempos.begin() + static_cast<std::ptrdiff_t>(temposBefore), c.tempos.end());
                    c.width = widthBefore;
                    c.total = totalBefore;
                    c.end_tick = endBefore;
                });
            continue;
        }
        require_chunk(stream, "MTrk");
        length = read_u32be(stream);
        const int64_t dataStart = stream.position();
        const int64_t trackLength = length;
        TrackCursor cursor;
        int64_t bufStart = 0, have = 0, readTo = 0;   // the buffer holds track bytes [bufStart, bufStart + have)
        int64_t prevRecords = 0, prevPayload = 0, lastTempo = -1;
        bool dataEnded = false;
        for (;;) {
            // Keep the bytes from the cursor on, then fill the rest of the buffer.
            const int64_t keep = bufStart + have - cursor.offset;
            if (keep > 0 && cursor.offset > bufStart) std::memmove(buf, buf + (cursor.offset - bufStart), static_cast<size_t>(keep));
            bufStart = cursor.offset;
            have = std::max<int64_t>(0, keep);
            stream.seek(dataStart + readTo);
            while (!dataEnded && have < static_cast<int64_t>(kChunk) && readTo < trackLength) {
                const size_t want = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(kChunk) - have, trackLength - readTo));
                const size_t n = stream.read(buf + have, want);
                if (n == 0) { dataEnded = true; break; }
                have += static_cast<int64_t>(n);
                readTo += static_cast<int64_t>(n);
            }
            if (readTo >= trackLength) dataEnded = true;
            reporter.check();
            reporter.report(kInspectingStage, t, header.track_count, std::min<int64_t>(fileLength, dataStart + readTo),
                fileLength, readTo, std::max<int64_t>(1, trackLength));
            const TrackScanStop stop = scan_track_events(buf, static_cast<size_t>(have), cursor, [&](const TrackCursor& at) {
                if (at.records != prevRecords || at.payload_bytes != prevPayload) {   // the event before `at`, at at.tick
                    add_time_bytes(c, at.tick, sat_add(sat_mul(at.records - prevRecords, kStoredRecordBytes),
                        at.payload_bytes - prevPayload));
                    prevRecords = at.records;
                    prevPayload = at.payload_bytes;
                }
                // The next event a tempo change? (Its bytes must all be here; otherwise the walk stops before it and
                // sees it again after the next fill, where `lastTempo` keeps it from being taken twice.)
                size_t q = static_cast<size_t>(at.offset - bufStart);
                uint32_t delta;
                if (at.offset > lastTempo && scan_vlq(buf, static_cast<size_t>(have), q, delta) == 0 &&
                    q + 6 <= static_cast<size_t>(have) && buf[q] == 0xFF && buf[q + 1] == 0x51 && buf[q + 2] == 0x03) {
                    const int32_t tempo = (int32_t(buf[q + 3]) << 16) | (int32_t(buf[q + 4]) << 8) | int32_t(buf[q + 5]);
                    if (tempo > 0 && at.tick <= INT64_MAX - static_cast<int64_t>(delta))
                        c.tempos.push_back(TempoRecord{ at.tick + delta, tempo, t, at.order });
                    lastTempo = at.offset;
                }
                return true;
            }, 0);
            if (stop == TrackScanStop::DataEnd && !dataEnded) {   // the next event continues in the next fill
                // An event that fills the whole buffer and goes on would never fit: without this the pass never ended.
                if (cursor.offset == bufStart && have == static_cast<int64_t>(kChunk)) {
                    if (!pass_long_event(buf, kChunk, trackLength, cursor)) break;
                    readTo = std::max(readTo, cursor.offset);
                }
                continue;
            }
            if (stop == TrackScanStop::Irregular) {
                const int64_t rest = trackLength - cursor.offset;
                const int64_t events = (rest + 1) / 2;
                add_time_bytes(c, cursor.tick, sat_mul(events, kStoredRecordBytes));
                c.estimated_bytes = sat_add(c.estimated_bytes, sat_mul(events, kStoredRecordBytes));
            }
            break;
        }
        if (cursor.tick > c.end_tick) c.end_tick = cursor.tick;
        stream.seek(dataStart + trackLength);
    }
    std::stable_sort(c.tempos.begin(), c.tempos.end(), [](const TempoRecord& a, const TempoRecord& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        if (a.track != b.track) return a.track < b.track;
        return a.order < b.order;
    });
}

void count_by_time(ByteSource& source, bool lenient, LoadMonitor* monitor, TimeCounts& c)
{
    LoadRepairs repairs;
    if (!lenient) {   // apart from the repairing reading: see load_impl
        count_input_by_time(source, false, monitor, c, repairs);
        return;
    }
    const std::unique_ptr<ByteSource> restored = undo_text_copy(source, repairs, monitor);
    count_input_by_time(restored ? *restored : source, true, monitor, c, repairs);
}

// The latest slice boundary T at which the events before T hold at most `share` of the song's stored bytes; 0 when
// not even the first slice fits.
int64_t choose_cut(const TimeCounts& c, double share)
{
    const double target = share * static_cast<double>(c.total);
    double sum = 0;
    size_t k = 0;
    while (k < kTimeSlices && sum + static_cast<double>(c.bytes[k]) <= target) sum += static_cast<double>(c.bytes[k++]);
    if (k == kTimeSlices) return INT64_MAX;   // everything fits
    return static_cast<int64_t>(k) * c.width;
}

int64_t full_duration(const TimeCounts& c)
{
    TempoClock clock(c.tempos, c.division);
    int64_t micros = 0;
    return clock.time_at(c.end_tick, micros) ? micros : 0;
}

} // namespace

// margin study (PARTMIDI.md, generated songs, xp-ia32 build, large-address-aware
// on 64-bit Windows): the memory a load needs is close to kPartialLoadFixedBytes + share x peak_high (the inspection's
// highest estimate, without routing); the margin is the part of the free memory (free_memory_for_loading) that the
// largest cut that still loaded did not use by that estimate, rounded up. A cut that is still too big runs out of
// memory and is retried earlier (load_partial).
// Measured: a 420-million-event song with 4,223,156,224 bytes free loaded when cut where the estimate was 0.922 of
// the free memory (margin 0.078) and ran out of memory at 0.949 (0.051); 0.10 is 0.078 plus about two points for
// the player's different address-space layout (a judgement; a miss is caught by the retries).
const double kPartialLoadMargin = 0.10;
// The part of a load that does not shrink with the cut (helper threads' buffers, reader and parse windows): the
// largest measured, 19.6 MiB of a 272 KB song's load, rounded up.
const int64_t kPartialLoadFixedBytes = int64_t(20) << 20;

const char kCancellationType[] = "OperationCanceledException";
const char kCancellationMessage[] = "The operation was canceled.";

LoadProgress::LoadProgress(const std::string& stage_, int completed_tracks_, int total_tracks_,
    int64_t overall_completed_, int64_t overall_total_, int64_t stage_completed_, int64_t stage_total_)
    : stage(stage_), completed_tracks(completed_tracks_), total_tracks(total_tracks_)
{
    overall_completed = std::max<int64_t>(0, std::min<int64_t>(std::max<int64_t>(1, overall_total_), overall_completed_));
    overall_total = std::max<int64_t>(1, overall_total_);
    stage_completed = std::max<int64_t>(0, std::min<int64_t>(std::max<int64_t>(1, stage_total_), stage_completed_));
    stage_total = std::max<int64_t>(1, stage_total_);
}

int LoadProgress::overall_permille() const
{ return static_cast<int>(std::min<int64_t>(1000, overall_completed * 1000 / overall_total)); }
int LoadProgress::stage_permille() const
{ return static_cast<int>(std::min<int64_t>(1000, stage_completed * 1000 / stage_total)); }

bool is_cancellation(const LoadError& error) { return error.type == kCancellationType; }

bool cut_tracks_at_damage() { return g_cut_tracks_at_damage.load(); }
void set_cut_tracks_at_damage(bool on) { g_cut_tracks_at_damage.store(on); }

namespace {
// ------------------------------------------------------------ format 2

// Every track of a format 2 file is a song of its own, with its own time from tick 0. One of them is loaded, through a
// view that looks like a file holding only that track, so everything above reads it exactly as it reads any one-track
// file and nothing of the other songs can get into it. Files of the other formats never get here: read_header's
// refusal of format 2 is what leads to this code.

// "MThd" (format 0, one track, the file's division), then the track's chunk; its data is read from the file in place.
class SequenceView : public ByteSource {
public:
    // `stated`: the chunk's length as the loader shall see it (more than `available` when the file ends inside it).
    SequenceView(ByteSource& file, int division, int64_t start, uint32_t stated, int64_t available)
        : file_(file), start_(start), available_(available)
    {
        const uint8_t head[kHead] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1,
            static_cast<uint8_t>(division >> 8), static_cast<uint8_t>(division), 'M', 'T', 'r', 'k',
            static_cast<uint8_t>(stated >> 24), static_cast<uint8_t>(stated >> 16), static_cast<uint8_t>(stated >> 8),
            static_cast<uint8_t>(stated) };
        std::memcpy(head_, head, kHead);
    }
    int64_t size() const override { return static_cast<int64_t>(kHead) + available_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size() || count == 0) return 0;
        size_t done = 0;
        if (offset < static_cast<int64_t>(kHead)) {
            done = std::min(count, kHead - static_cast<size_t>(offset));
            std::memcpy(buffer, head_ + offset, done);
            if (done == count) return done;
        }
        const int64_t at = offset + static_cast<int64_t>(done) - static_cast<int64_t>(kHead);
        const size_t wanted = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count - done), available_ - at));
        return wanted == 0 ? done : done + file_.read_at(start_ + at, buffer + done, wanted);
    }
    static constexpr size_t kHead = 22;

private:
    ByteSource& file_;
    const int64_t start_;
    const int64_t available_;
    uint8_t head_[kHead];
};

struct SequencePlace {
    int64_t start = 0;       // of the track's data, in the file
    uint32_t stated = 0;
    int64_t available = 0;
};

// A format 2 file taken apart: where its songs are and which one is loaded.
struct SequenceFile {
    std::unique_ptr<ByteSource> restored;   // the file without a text copy's added bytes, when it is such a file
    int division = 0;
    LoadRepairs repairs;                    // of the file around the songs
    std::vector<SequencePlace> places;      // every track
    bool exact = false;                     // the file is these tracks and nothing else, each as long as it says
    std::vector<SequenceInfo> playable;     // the tracks that hold notes ...
    std::vector<size_t> playable_places;    // ... and their indexes in `places`
    size_t chosen = 0;                      // the index in `places` of the one to load
    int chosen_playable = -1;

    SequenceView view(ByteSource& source, size_t index) const
    {
        const SequencePlace& p = places[index];
        return SequenceView(restored ? *restored : source, division, p.start, p.stated, p.available);
    }
};

// The next "MTrk" at or after `from`, or -1.
int64_t find_track_chunk(PayloadStream& stream, int64_t from, Reporter& reporter)
{
    std::vector<uint8_t> block(kTrackBufferSize);
    for (int64_t at = from; at + 8 <= stream.length();) {
        reporter.check();
        const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(block.size()), stream.length() - at));
        if (!peek_exactly(stream, at, block.data(), n)) return -1;
        for (size_t i = 0; i + 4 <= n; ++i)
            if (matches(block.data() + i, "MTrk")) return at + static_cast<int64_t>(i);
        if (n < block.size()) return -1;
        at += static_cast<int64_t>(n - 3);
    }
    return -1;
}

// Finds the tracks of a format 2 file, with the repairs the repairing reading makes around tracks: other chunks are
// skipped, a track whose stated length is wrong ends where the next one begins, and the last one may be cut short.
void find_sequences(ByteSource& input, SequenceFile& file, Reporter& reporter)
{
    file.places.clear();
    file.repairs = LoadRepairs();
    const Container container = open_container_lenient(input, file.repairs, reporter);
    PayloadStream stream(input, container);
    const Header header = read_header(stream, reporter, true);
    file.division = header.division;
    int found = 0;
    for (; found < header.track_count; ++found) {
        reporter.check();
        uint32_t length = 0;
        if (!next_track_chunk(stream, length, header.track_count - found, file.repairs, reporter)) break;
        SequencePlace place;
        const int64_t start = stream.position();
        place.start = container.start + start;
        place.stated = length;
        int64_t end = start + static_cast<int64_t>(length);
        const bool last = found + 1 == header.track_count;
        bool lost = false;   // the stated length leads nowhere and no further track is there either
        if (last ? end > stream.length() : !chunk_boundary_at(stream, end) || end > stream.length()) {
            const int64_t next = find_track_chunk(stream, start, reporter);
            if (next >= 0) {
                end = next;
                place.stated = static_cast<uint32_t>(end - start);
                ++file.repairs.lengths_corrected;
            }
            else lost = true;
        }
        place.available = std::min(end, stream.length()) - start;
        file.places.push_back(place);
        stream.seek(std::min(end, stream.length()));
        if (lost) { ++found; break; }
    }
    file.repairs.missing_tracks += header.track_count - found;
    if (file.places.empty()) invalid("The MIDI file contains no tracks.");
    file.exact = !file.repairs.any() && stream.position() == stream.length();
}

class CancelFillHook : public FillHook {
public:
    explicit CancelFillHook(Reporter& reporter) : reporter_(reporter) {}
    void before_fill() override { reporter_.check(); }
    void after_fill(int64_t) override {}

private:
    Reporter& reporter_;
};

// The song's track name as the loader takes it (the first one that is not empty), looked for up to its first note.
// Damage ends the search; only cancelling and lack of memory are passed on.
std::u16string sequence_name(ByteSource& view, Reporter& reporter)
{
    PayloadStream stream(view, Container{ 0, view.size(), false });
    stream.seek(static_cast<int64_t>(SequenceView::kHead));
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[kTrackBufferSize]);
    CancelFillHook hook(reporter);
    TrackReader reader(stream, static_cast<uint32_t>(view.size() - static_cast<int64_t>(SequenceView::kHead)), buffer.get(),
        kTrackBufferSize, hook);
    try {
        uint8_t running = 0;
        while (!reader.at_end()) {
            reader.read_vlq();
            uint8_t status = reader.read_byte();
            if (status == 0xFF) {
                const uint8_t type = reader.read_byte();
                const uint32_t length = reader.read_vlq();
                if (type == 0x2F) break;
                if (type == 0x03) {
                    bool truncated;
                    const std::u16string text = read_display_text(reader, length, truncated);
                    if (!text.empty()) return text;
                }
                else reader.skip(length);
                running = 0;
            }
            else if (status == 0xF0 || status == 0xF7) {
                reader.skip(reader.read_vlq());
                running = 0;
            }
            else {
                int needed = 0;
                if (status >= 0x80) needed = status < 0xF0 ? channel_data_length(status) : system_data_length(status);
                else {
                    if (running == 0) break;
                    status = running;
                    needed = channel_data_length(status) - 1;
                }
                running = status < 0xF0 ? status : uint8_t(0);
                if ((status & 0xF0) == 0x90) break;   // the first note
                reader.skip(static_cast<uint32_t>(needed));
            }
        }
    }
    catch (const LoadFailure& failure) {
        if (failure.type == kCancellationType) throw;
    }
    return std::u16string();
}

template <typename F>
bool guarded_with_repairs(ByteSource& source, LoadMonitor* monitor, LoadError& error, F body, bool* repaired = nullptr,
    bool memory_stops = false, PreflightCounts* inspected = nullptr, RecordingMonitor* record = nullptr);
bool inspect_with_repairs(ByteSource& source, LoadMonitor* cancel, LoadMonitor* monitor, PreflightCounts& counts, LoadError& error,
    const LoadOptions* parallel, bool reference = false, bool* repaired = nullptr);

// Finds the songs of a format 2 file and which one to load: `wanted` among those that hold notes, else the first of
// them, else (no notes anywhere) the first that can be read. A file with one track needs no look at it.
bool open_sequences(ByteSource& source, int wanted, LoadMonitor* monitor, const LoadOptions* parallel, SequenceFile& file,
    LoadError& error)
{
    CancelOnlyMonitor quiet(monitor);
    if (!guarded(error, [&]() {
            Reporter reporter(&quiet);
            find_sequences(source, file, reporter);
            if (file.exact) return;
            // A file once copied as text, as undo_text_copy: taken when all of it then fits exactly.
            for (const uint8_t spare : { uint8_t(0x0D), uint8_t(0x0A) }) {
                std::unique_ptr<TextCopyView> text(new TextCopyView(source, spare));
                if (!text->find_spare_bytes(quiet)) continue;
                SequenceFile clean;
                LoadError refused;
                const bool fits = guarded(refused, [&]() {
                    find_sequences(*text, clean, reporter);
                    for (size_t i = 0; clean.exact && i < clean.places.size(); ++i) {
                        SequenceView view = clean.view(*text, i);
                        PreflightCounts counts;
                        preflight_impl(view, counts, &quiet, false);
                    }
                });
                if (is_cancellation(refused)) fail(refused.type.c_str(), refused.message);
                if (refused.type == "OutOfMemoryException") throw std::bad_alloc();
                if (!fits || !clean.exact) continue;
                clean.repairs.spare_bytes = text->spare_bytes();
                clean.restored = std::move(text);
                file = std::move(clean);
                return;
            }
        }))
        return false;
    if (file.places.size() == 1) return true;

    LoadError first;
    size_t readable = file.places.size();
    for (size_t i = 0; i < file.places.size(); ++i) {
        SequenceView view = file.view(source, i);
        PreflightCounts counts;
        LoadError refused;
        SequenceInfo info;
        const bool ok = inspect_with_repairs(view, &quiet, &quiet, counts, refused, parallel);
        if (ok && counts.note_ons > 0) {
            if (!guarded(refused, [&]() { Reporter reporter(&quiet); info.name = sequence_name(view, reporter); })) { error = refused; return false; }
            info.notes = counts.note_ons;
            file.playable.push_back(info);
            file.playable_places.push_back(i);
        }
        else if (!ok) {
            if (is_cancellation(refused) || refused.type == "OutOfMemoryException") { error = refused; return false; }
            if (first.type.empty()) first = refused;
            ++file.repairs.missing_tracks;   // damaged beyond repair: the file's other songs still open
        }
        if (ok && readable == file.places.size()) readable = i;
    }
    if (readable == file.places.size()) { error = first; return false; }
    file.chosen = readable;
    if (!file.playable.empty()) {
        file.chosen_playable = wanted >= 0 && static_cast<size_t>(wanted) < file.playable.size() ? wanted : 0;
        file.chosen = file.playable_places[static_cast<size_t>(file.chosen_playable)];
    }
    return true;
}

// What the loaded Song says about the file it came from.
void finish_sequence(const SequenceFile& file, int64_t file_size, Song& song)
{
    song.file_size = file_size;
    song.format = 2;
    song.repairs.leading_bytes = file.repairs.leading_bytes;
    song.repairs.unknown_chunks += file.repairs.unknown_chunks;
    song.repairs.missing_tracks += file.repairs.missing_tracks;
    song.repairs.lengths_corrected += file.repairs.lengths_corrected;
    song.repairs.spare_bytes += file.repairs.spare_bytes;
    song.repairs.track_names_corrected += file.repairs.track_names_corrected;
    if (file.playable.size() > 1) {
        song.sequences = file.playable;
        song.sequence_index = file.chosen_playable;
    }
}

bool is_format2(const LoadError& error) { return error.message == kFormat2Refusal; }

// DD-566: the strict reading first (v1's rules, so every file v1 loads is read exactly as before); when it refuses the
// file, the repairing reading once more. When that refuses it too, the strict reading's error is reported (unless
// the second reading was cancelled or ran out of memory). Sets *repaired when the second reading succeeded.
// Before the second reading, a silent repairing inspection (no progress reports) decides whether the file can be repaired
// at all, so a file that stays refused gives exactly v1's reports and error. It asks `monitor` (may be null) about
// Cancel, because it reads all of a large file.
// `memory_stops` (the partial load): the compact parse's refusal for lack of memory also ends it at once,
// so the flow can cut the song instead of reading it all once more with repairs.
// `inspected` (inspect_with_repairs): `body` is itself an inspection, so the silent one's counts are the result and the file
// is not read a third time.
template <typename F>
bool guarded_with_repairs(ByteSource& source, LoadMonitor* monitor, LoadError& error, F body, bool* repaired, bool memory_stops,
    PreflightCounts* inspected, RecordingMonitor* record)
{
    if (guarded(error, [&]() { body(false); })) return true;
    if (is_format2(error)) return false;   // not damage; the caller opens one of the file's songs
    if (is_cancellation(error) || error.type == "OutOfMemoryException") return false;
    if (memory_stops && is_memory_failure(error)) return false;
    LoadError probe;
    PreflightCounts counts;
    CancelOnlyMonitor quiet(monitor, kLookUnasked);
    if (record) record->asked = &quiet;
    if (!guarded(probe, [&]() { preflight_impl(source, counts, record ? static_cast<LoadMonitor*>(record) : &quiet, true); })) {
        if (probe.type == "OutOfMemoryException" || is_cancellation(probe) || is_format2(probe)) error = probe;   // format 2 after leading bytes
        return false;
    }
    if (inspected) {
        *inspected = std::move(counts);
        error = LoadError();
        if (repaired) *repaired = true;
        return true;
    }
    // (project decision, replaces the earlier change's refusal): repairs that leave nothing to play
    // (every track cut at its first event, missing track data) still load, as a song with no events, so Analysis and
    // the file information can show its details; the player greys Play and says "Nothing to play".
    LoadError second;
    if (guarded(second, [&]() { body(true); })) {
        error = LoadError();
        if (repaired) *repaired = true;
        return true;
    }
    if (is_cancellation(second) || is_memory_failure(second))
        error = second;
    return false;
}

// The inspection with the repairing reading behind it. A damaged file is read up to the damage, then once with repairs;
// `monitor` gets the reports (the repairing reading's when it has succeeded), `cancel` is asked about Cancel; both may be null.
bool inspect_with_repairs(ByteSource& source, LoadMonitor* cancel, LoadMonitor* monitor, PreflightCounts& counts, LoadError& error,
    const LoadOptions* parallel, bool reference, bool* repaired)
{
    bool again = false;
    RecordingMonitor record;
    if (!guarded_with_repairs(source, cancel, error,
            [&](bool lenient) { preflight_impl(source, counts, monitor, lenient, parallel, reference); }, &again, false, &counts, monitor ? &record : nullptr))
        return false;
    if (!again) return true;
    if (repaired) *repaired = true;
    return !monitor || guarded(error, [&]() { record.pass_on(*monitor); });
}

// after a load that ran out of memory (`error`; `song` is cleared here), or at once when `up_front`
// (the inspection's lowest estimate exceeds the free memory): counts the song by time, then loads its first part,
// the latest that fits the free memory less kPartialLoadMargin; when memory still runs out, again with an earlier cut,
// at most kPartialRetries times. `projection`: the inspection's (none for small files: it is counted here then).
// Returns Loaded with song.partial set, or Failed with the first memory error (or a later non-memory one).
LoadFlowResult load_partial(ByteSource& source, int pointer_size, const LoadFlowOptions& options, LoadOptions load,
    const MemoryProjection* projection, bool lenient, bool up_front, const HighWaterMonitor& reached, Song& song,
    LoadError& error)
{
    const LoadError first = error;
    song = Song();   // a failed load leaves memory in song.store
    // the bar continues from where it is; the inspection and the counting pass each take a quarter
    // of what is left, each cut load the rest.
    auto quarterLeft = [&]() { return (kProgressScale - reached.reached()) / 4; };
    MemoryProjection counted;
    if (!projection) {
        PreflightCounts counts;
        LoadError scanError;
        ScaledMonitor inspection(options.monitor, reached.reached(), quarterLeft());
        if (!inspect_with_repairs(source, options.monitor, options.monitor ? &inspection : nullptr, counts, scanError, &load, false,
                &lenient)) {
            if (is_cancellation(scanError) || error.type.empty()) error = scanError;   // empty: cut at once, nothing failed before
            return LoadFlowResult::Failed;
        }
        counted = preflight_estimate(counts, pointer_size, options.warning_threshold);
        projection = &counted;
    }
    TimeCounts counts;
    {
        LoadError countError;
        ScaledMonitor inspection(options.monitor, reached.reached(), quarterLeft());
        if (!guarded(countError, [&]() { count_by_time(source, lenient, options.monitor ? &inspection : nullptr, counts); })) {
            if (is_cancellation(countError) || error.type.empty()) error = countError;
            return LoadFlowResult::Failed;
        }
    }
    const int64_t fullDuration = full_duration(counts);
    // the load's own highest estimate, without Track routing: routing is built only when the user
    // applies a route to a loaded, stopped song (PlayerController::apply_track_route), never while loading, and the
    // routing figure was 6.6 to 7 times the real load's memory in the margin study. The part of a load that does not
    // shrink with the cut (kPartialLoadFixedBytes) is taken off the free memory first.
    const double need = static_cast<double>(std::max<int64_t>(1, projection->peak_high));
    double share = 1.0;   // of the song's stored bytes, last tried (1: the whole song)
    for (int attempt = 0; attempt <= kPartialRetries; ++attempt) {
        if (attempt == 0 && !up_front) continue;   // the full load was the first try
        const int64_t free = options.free_memory ? options.free_memory() : 0;
        double next = free > 0 ? std::min(1.0, (static_cast<double>(free) * (1.0 - kPartialLoadMargin) -
            static_cast<double>(kPartialLoadFixedBytes)) / need) : 1.0;
        if (next <= 0) break;   // not even the fixed part fits
        // After a failed whole-song load the estimate's own cut is tried first (the 0.75 step would cut a song that
        // fits 87 % to 75 %); after a failed cut, or when the estimate keeps the whole song, the cut moves earlier.
        const bool afterWhole = attempt == 1 && !up_front;
        if (attempt > 0 && !(afterWhole && next < 1.0)) next = std::min(next, 0.75 * share);
        share = next;
        const int64_t cut = choose_cut(counts, share);
        if (cut <= 0) break;   // not even the song's first slice fits
        load.cut_tick = cut;
        song = Song();
        error = LoadError();
        ScaledMonitor loading(options.monitor, reached.reached(), kProgressScale - reached.reached());
        load.monitor = options.monitor ? &loading : nullptr;
        bool ok;
        if (lenient) ok = guarded(error, [&]() { load_impl(source, load, song, true); });
        else ok = guarded_with_repairs(source, options.monitor, error, [&](bool repairing) { load_impl(source, load, song, repairing); },
            nullptr, true);
        if (ok) {
            if (song.partial) song.full_duration_us = std::max(fullDuration, song.duration_us);
            return LoadFlowResult::Loaded;
        }
        if (!is_memory_failure(error)) return LoadFlowResult::Failed;   // cancelled, or refused for another reason
    }
    song = Song();
    error = first;
    // a cut taken at once (`up_front`) has no earlier failure to report; when not even the song's
    // first slice or the fixed part fits, the user gets the plain out-of-memory message, not an empty error.
    if (error.type.empty()) {
        error.type = "OutOfMemoryException";
        error.message = messages::out_of_memory();
    }
    return LoadFlowResult::Failed;
}
} // namespace

namespace {
// every way into the loader goes through here. An allocation can fail between the guarded parts too (a copied
// error, a list of songs), and the players' loading threads have nothing that would catch it. `release` gives back what
// was loaded, so that there is room for the text; the short text needs none on any of our compilers.
template <typename R, typename F, typename G>
R without_escape(LoadError& error, R refused, F body, G release)
{
    try {
        return body();
    }
    catch (const std::bad_alloc&) {}
    try {
        release();
    }
    catch (const std::bad_alloc&) {}
    try {
        error.type = "OutOfMemoryException";
        error.message = messages::out_of_memory();
    }
    catch (const std::bad_alloc&) {
        if (error.type != "OutOfMemoryException") error.type.clear();
        error.message = "Out of memory.";
    }
    return refused;
}

// load_song for a file that is one song; a format 2 file is refused (is_format2).
bool load_one(ByteSource& source, const LoadOptions& options, Song& song, LoadError& error)
{ return guarded_with_repairs(source, options.monitor, error, [&](bool lenient) { load_impl(source, options, song, lenient); }); }
} // namespace

namespace {
bool load_song_file(ByteSource& source, const LoadOptions& options, Song& song, LoadError& error)
{
    if (load_one(source, options, song, error)) return true;
    if (!is_format2(error)) return false;
    SequenceFile file;
    error = LoadError();
    if (!open_sequences(source, options.sequence, options.monitor, &options, file, error)) return false;
    SequenceView view = file.view(source, file.chosen);
    if (!load_one(view, options, song, error)) return false;
    finish_sequence(file, source.size(), song);
    return true;
}
} // namespace

bool load_song(ByteSource& source, const LoadOptions& options, Song& song, LoadError& error)
{ return without_escape(error, false, [&]() { return load_song_file(source, options, song, error); }, [&]() { song = Song(); }); }

bool probe_container(ByteSource& source, bool& is_rmid, LoadError& error)
{
    return guarded(error, [&]() { is_rmid = open_container(source).rmid; });
}

namespace {
bool scan_file(ByteSource& source, PreflightCounts& counts, LoadError& error, LoadMonitor* monitor, const LoadOptions* parallel,
    bool reference)
{
    if (inspect_with_repairs(source, monitor, monitor, counts, error, parallel, reference)) return true;
    if (!is_format2(error)) return false;
    SequenceFile file;
    error = LoadError();
    if (!open_sequences(source, parallel ? parallel->sequence : -1, monitor, parallel, file, error)) return false;
    SequenceView view = file.view(source, file.chosen);
    if (!inspect_with_repairs(view, monitor, monitor, counts, error, parallel, reference)) return false;
    counts.file_size = source.size();
    counts.format = 2;
    return true;
}
} // namespace

bool preflight_scan(ByteSource& source, PreflightCounts& counts, LoadError& error, LoadMonitor* monitor,
    const LoadOptions* parallel)
{ return without_escape(error, false, [&]() { return scan_file(source, counts, error, monitor, parallel, false); }, [&]() { counts = PreflightCounts(); }); }

bool preflight_scan_reference(ByteSource& source, PreflightCounts& counts, LoadError& error, LoadMonitor* monitor,
    const LoadOptions* parallel)
{ return without_escape(error, false, [&]() { return scan_file(source, counts, error, monitor, parallel, true); }, [&]() { counts = PreflightCounts(); }); }

namespace {
// load_with_preflight for one song: a whole file, or one song of a format 2 file.
LoadFlowResult load_flow(ByteSource& source, int pointer_size, const LoadFlowOptions& given, Song& song, LoadError& error)
{
    // every report passes through `reached` unchanged, so a partial load after a failed one can
    // continue the bar from where it got to.
    HighWaterMonitor reached(given.monitor);
    LoadFlowOptions options = given;
    if (given.monitor) options.monitor = &reached;
    LoadOptions load;
    load.collect_tempo_map = options.collect_tempo_map;
    load.threads = options.threads;
    load.parse_threads = options.parse_threads;
    load.parse_window_bytes = options.parse_window_bytes;
    load.merge_wave_events = options.merge_wave_events;
    load.cut_tick = options.cut_tick;
    load.split_statistics = options.split_statistics;
    // the partial load replaces the failure only for a whole-song load that ran out of memory.
    const bool partial = options.partial_load && options.cut_tick == INT64_MAX;
    if (!options.force_preflight && !preflight_required(source.size(), pointer_size, options.warning_threshold)) {
        load.monitor = options.monitor;
        if (!partial) return load_one(source, load, song, error) ? LoadFlowResult::Loaded : LoadFlowResult::Failed;
        bool repaired = false;
        if (guarded_with_repairs(source, options.monitor, error, [&](bool lenient) { load_impl(source, load, song, lenient); }, &repaired, true))
            return LoadFlowResult::Loaded;
        if (!is_memory_failure(error)) return LoadFlowResult::Failed;
        return load_partial(source, pointer_size, options, load, nullptr, false, false, reached, song, error);
    }

    PreflightCounts counts;
    MemoryProjection projection;
    bool accepted = true;
    bool lenient = false;   // DD-566: the inspection needed the repairing reading, so the load uses it at once
    ScaledMonitor inspection(options.monitor, 0, 2500);
    if (!inspect_with_repairs(source, options.monitor, options.monitor ? &inspection : nullptr, counts, error, &load, false, &lenient))
        return LoadFlowResult::Failed;
    bool ok = guarded(error, [&]() {
        projection = preflight_estimate(counts, pointer_size, options.warning_threshold);
        Reporter reporter(options.monitor);
        reporter.check();
        if (options.force_warning || preflight_requires_warning(projection)) {
            reporter.report("Waiting for confirmation", counts.track_count, counts.track_count, 2500, kProgressScale, 1, 1);
            if (!options.decision || !options.decision(counts, projection)) { accepted = false; return; }
        }
        reporter.check();
    });
    if (!ok) return LoadFlowResult::Failed;
    if (!accepted) return LoadFlowResult::Declined;
    ScaledMonitor loading(options.monitor, 2500, 7500);
    load.monitor = options.monitor ? &loading : nullptr;
    if (!partial) {
        if (lenient)
            return guarded(error, [&]() { load_impl(source, load, song, true); }) ? LoadFlowResult::Loaded : LoadFlowResult::Failed;
        return load_one(source, load, song, error) ? LoadFlowResult::Loaded : LoadFlowResult::Failed;
    }
    // cut at once when not even the lowest estimate fits the free memory; otherwise try the whole song.
    const int64_t free = options.free_memory ? options.free_memory() : 0;
    if (free > 0 && projection.peak_low > free)
        return load_partial(source, pointer_size, options, load, &projection, lenient, true, reached, song, error);
    bool loaded;
    if (lenient) loaded = guarded(error, [&]() { load_impl(source, load, song, true); });
    else loaded = guarded_with_repairs(source, options.monitor, error, [&](bool repairing) { load_impl(source, load, song, repairing); }, nullptr, true);
    if (loaded) return LoadFlowResult::Loaded;
    if (!is_memory_failure(error)) return LoadFlowResult::Failed;
    return load_partial(source, pointer_size, options, load, &projection, lenient, false, reached, song, error);
}

LoadFlowResult load_file_flow(ByteSource& source, int pointer_size, const LoadFlowOptions& options, Song& song,
    LoadError& error)
{
    const LoadFlowResult result = load_flow(source, pointer_size, options, song, error);
    if (result != LoadFlowResult::Failed || !is_format2(error)) return result;
    SequenceFile file;
    LoadOptions parallel;
    parallel.threads = options.threads;
    parallel.parse_threads = options.parse_threads;
    parallel.parse_window_bytes = options.parse_window_bytes;
    error = LoadError();
    if (!open_sequences(source, options.sequence, options.monitor, &parallel, file, error)) return LoadFlowResult::Failed;
    SequenceView view = file.view(source, file.chosen);
    const LoadFlowResult loaded = load_flow(view, pointer_size, options, song, error);
    if (loaded == LoadFlowResult::Loaded) finish_sequence(file, source.size(), song);
    return loaded;
}
} // namespace

LoadFlowResult load_with_preflight(ByteSource& source, int pointer_size, const LoadFlowOptions& options, Song& song,
    LoadError& error)
{
    return without_escape(error, LoadFlowResult::Failed,
        [&]() { return load_file_flow(source, pointer_size, options, song, error); }, [&]() { song = Song(); });
}

int64_t half_address_space_warning_threshold(uint64_t maximumApplicationAddress)
{
    if (maximumApplicationAddress == 0) return 0;
    const uint64_t unit = 64ULL * 1024 * 1024;
    uint64_t span = maximumApplicationAddress + 1;
    uint64_t rounded = (span + unit / 2) / unit * unit;
    if (rounded == 0) rounded = unit;
    return static_cast<int64_t>(rounded / 2);
}

MemoryProjection preflight_estimate(const PreflightCounts& counts, int ps, int64_t warningOverride)
{
    const bool wide = ps == 8;
    const int64_t indexSeriesBytes = wide ? 56 : 28;
    const int64_t parameterSeriesBytes = wide ? 176 : 96;  // series, ordered-map node while building, result entry
    const int64_t trackObjectBytes = wide ? 192 : 120;     // a track's provisional lists and metadata
    const int64_t trackMetadataBytes = wide ? 80 : 56;
    const int64_t displayTextBytes = 2 * (128 * 2 + 16);   // track name and instrument name, up to 128 UTF-16 units each

    // What the loader keeps once the song is loaded.
    int64_t names = sat_mul(counts.track_count, sat_add(trackMetadataBytes, displayTextBytes));
    int64_t storeCore = sat_add(record_bytes(counts.dispatchable_events),
        sat_add(sat_mul(counts.final_long_payload_events, kLongTableEntryBytes), counts.final_long_payload_bytes));
    int64_t retainedCore = sat_add(sat_add(storeCore, names), sat_mul(counts.tempo_changes, kTempoTimesBytes));

    int64_t indexEntries = sat_add(counts.source_value_entries,
        sat_add(counts.chase_state_entries, counts.chase_parameter_value_entries));
    int64_t parameterSeries = std::min<int64_t>(counts.chase_parameter_value_entries, 16LL * 32768LL);
    int64_t fixedSeries = 16LL * 123 + 32 + 16LL * 9;
    int64_t indexBytes = sat_add(sat_mul(indexEntries, kIndexEntryBytes), sat_add(sat_mul(fixedSeries, indexSeriesBytes),
        sat_mul(parameterSeries, parameterSeriesBytes)));
    int64_t retained = sat_add(retainedCore, indexBytes);

    // What the per-track lists hold before the merge consumes them (payload bytes are an upper bound: the
    // preflight counts short SysEx bytes too, which the loader keeps in the records).
    int64_t provisional = sat_add(sat_mul(counts.tempo_changes, kTempoRecordBytes),
        sat_mul(counts.final_long_payload_events, kLongTableEntryBytes));
    int64_t releaseGranularity = 0;
    for (int track = 0; track < counts.track_count; ++track) {
        size_t t = static_cast<size_t>(track);
        provisional = sat_add(provisional, sat_add(record_bytes(counts.events_by_track[t]), counts.payload_bytes_by_track[t]));
        provisional = sat_add(provisional, trackObjectBytes);
        // Segments are freed whole, so each track holds back up to one record segment and one payload segment.
        releaseGranularity = sat_add(releaseGranularity, std::min<int64_t>(sat_mul(counts.events_by_track[t], kStoredRecordBytes),
            kRecordSegmentCapacity * kStoredRecordBytes));
        releaseGranularity = sat_add(releaseGranularity, std::min<int64_t>(counts.payload_bytes_by_track[t], kPayloadSegmentSize));
    }

    int64_t workspace = sat_add(sat_mul(counts.track_count, 32), sat_add(kReaderBufferBytes, kFixedWorkspaceBytes));

    // The merge frees provisional records as it fills the store, so the two together stay near one copy; the
    // indexes grow on top of that. Index series start small and grow by doubling, so a series may briefly hold
    // up to twice its entries; the last 4,096-entry segment of a big series is allocated whole.
    int64_t lower = sat_add(sat_add(std::max(sat_add(provisional, names), retainedCore), indexBytes), workspace);
    int64_t indexSlack = std::min<int64_t>(indexBytes,
        sat_mul(sat_add(fixedSeries, parameterSeries), kIndexSegmentBytes));
    int64_t upper = sat_add(sat_add(lower, releaseGranularity), indexSlack);

    // Track routing (compile_route and the routed view), sized from the structures it builds.
    // Improvement DD-027: the generated Bank/Program events are kept as 12-byte groups (at most one group per
    // note start or patch-state event, three events at most per group) and the routed view is one int32 per
    // routed event, so a worst case that generates a group at every note start still costs little.
    const int64_t generatedGroupBytes = 12;
    const int64_t routedViewEntryBytes = 4;
    int64_t routedEventUpperBound = sat_add(counts.dispatchable_events, counts.routing_generated_state_upper_bound);
    int64_t generatedGroupUpperBound = sat_add(counts.note_ons, counts.routing_patch_state_events);
    int64_t routingRetained = counts.dispatchable_events;  // one destination byte per event
    routingRetained = sat_add(routingRetained, sat_mul(routedEventUpperBound, routedViewEntryBytes));
    routingRetained = sat_add(routingRetained, sat_mul(counts.note_ons, 44));  // sounding interval + sorted end index
    routingRetained = sat_add(routingRetained, sat_mul(counts.routing_patch_timeline_upper_bound, 16));
    routingRetained = sat_add(routingRetained, sat_mul(counts.routing_lanes, wide ? 1024 : 768));
    routingRetained = sat_add(routingRetained, sat_mul(generatedGroupUpperBound, generatedGroupBytes));
    int64_t routingWorkspace = sat_mul(std::min(counts.note_ons, kMaximumActiveAttacks), wide ? 64 : 44);
    routingWorkspace = sat_add(routingWorkspace, sat_mul(counts.note_ons, 22));  // interval lists while they grow
    routingWorkspace = sat_add(routingWorkspace, sat_mul(counts.routing_patch_timeline_upper_bound, 8));
    // The group list grows by doubling: the old and the new array exist together for a moment.
    routingWorkspace = sat_add(routingWorkspace, sat_mul(generatedGroupUpperBound, 2 * generatedGroupBytes));
    int64_t routingPeak = sat_add(routingRetained, routingWorkspace);
    int64_t warning = warning_threshold(ps, warningOverride);

    MemoryProjection p;
    p.retained = retained;
    p.peak_low = lower;
    p.peak_high = upper;
    p.provisional = provisional;
    p.merge_workspace = workspace;
    p.retained_names = names;
    p.routing_retained = routingRetained;
    p.routing_peak = routingPeak;
    p.retained_with_routing = sat_add(retained, routingRetained);
    p.routing_peak_total = sat_add(retained, routingPeak);
    p.pointer_size = ps;
    p.warning_threshold = warning;
    p.architecture_risk = ps == 4 && (upper >= warning || sat_add(retained, routingPeak) >= warning);
    return p;
}

bool preflight_requires_warning(const MemoryProjection& p)
{
    return p.peak_high >= p.warning_threshold || p.retained >= p.warning_threshold ||
        p.retained_with_routing >= p.warning_threshold || p.routing_peak_total >= p.warning_threshold;
}

bool preflight_required(int64_t file_size, int ps, int64_t warningOverride)
{
    const int64_t fixedExpansion = 64LL * 1024 * 1024;
    int64_t threshold = std::max<int64_t>(1024LL * 1024, (warning_threshold(ps, warningOverride) - fixedExpansion) / 64);
    return file_size >= threshold;
}

} // namespace midibn
