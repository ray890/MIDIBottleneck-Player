// see zip_archive.h. Our own decoder; every size and offset of the archive is checked before it is used.
#include "midibn/zip_archive.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace midibn {
namespace zip {

const char kZipErrorType[] = "ZipException";

namespace {

using platform::ByteSource;

struct Fail {
    std::string message;
};
struct Cancelled {};

[[noreturn]] void damaged(const char* detail) { throw Fail{ std::string("The ZIP file is damaged (") + detail + ")." }; }

uint16_t u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }
uint64_t u64(const uint8_t* p) { return static_cast<uint64_t>(u32(p)) | (static_cast<uint64_t>(u32(p + 4)) << 32); }

const size_t kBlock = 1u << 20;   // the unit of reading and of writing

void read_all(ByteSource& source, int64_t offset, uint8_t* buffer, size_t count, const char* detail)
{
    size_t done = 0;
    while (done < count) {
        size_t got = source.read_at(offset + static_cast<int64_t>(done), buffer + done, count - done);
        if (got == 0) damaged(detail);
        done += got;
    }
}

// ------------------------------------------------------------------------------------------------ CRC-32

struct CrcTables {
    uint32_t t[8][256];
    CrcTables()
    {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[0][i] = c;
        }
        for (uint32_t i = 0; i < 256; ++i)
            for (int s = 1; s < 8; ++s) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xFF];
    }
};
const CrcTables kCrc;

// ------------------------------------------------------------------------------------------------ destinations

class Sink {
public:
    virtual ~Sink() {}
    virtual void write(const uint8_t* data, size_t count) = 0;   // throws Fail
};

// An unpacked file held in memory in blocks (no single large allocation).
class MemoryFile : public ByteSource, public Sink {
public:
    static const size_t kChunk = 4u << 20;
    int64_t size() const override { return size_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size_ || count == 0) return 0;
        if (static_cast<int64_t>(count) > size_ - offset) count = static_cast<size_t>(size_ - offset);
        size_t done = 0;
        while (done < count) {
            const uint64_t at = static_cast<uint64_t>(offset) + done;
            const size_t chunk = static_cast<size_t>(at / kChunk), inside = static_cast<size_t>(at % kChunk);
            const size_t n = std::min(count - done, kChunk - inside);
            std::memcpy(buffer + done, chunks_[chunk].get() + inside, n);
            done += n;
        }
        return count;
    }
    void write(const uint8_t* data, size_t count) override
    {
        try {
            size_t done = 0;
            while (done < count) {
                const size_t inside = static_cast<size_t>(size_ % static_cast<int64_t>(kChunk));
                if (inside == 0) chunks_.push_back(std::unique_ptr<uint8_t[]>(new uint8_t[kChunk]));
                const size_t n = std::min(count - done, kChunk - inside);
                std::memcpy(chunks_.back().get() + inside, data + done, n);
                done += n;
                size_ += static_cast<int64_t>(n);
            }
        }
        catch (const std::bad_alloc&) {
            throw Fail{ "There is not enough memory to unpack the MIDI file from the ZIP file." };
        }
    }

private:
    std::vector<std::unique_ptr<uint8_t[]>> chunks_;
    int64_t size_ = 0;
};

class ScratchSink : public Sink {
public:
    explicit ScratchSink(platform::ScratchFile& file) : file_(file) {}
    void write(const uint8_t* data, size_t count) override
    {
        std::string error;
        if (!file_.append(data, count, error)) throw Fail{ error.empty() ? std::string("The MIDI file could not be unpacked to a temporary file.") : error };
    }

private:
    platform::ScratchFile& file_;
};

// The stored entry, read in place: a window of the archive.
class SliceSource : public ByteSource {
public:
    SliceSource(std::unique_ptr<ByteSource> base, int64_t offset, int64_t length) : base_(std::move(base)), offset_(offset), length_(length) {}
    int64_t size() const override { return length_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= length_ || count == 0) return 0;
        if (static_cast<int64_t>(count) > length_ - offset) count = static_cast<size_t>(length_ - offset);
        return base_->read_at(offset_ + offset, buffer, count);
    }

private:
    std::unique_ptr<ByteSource> base_;
    int64_t offset_, length_;
};

// A temporary file kept together with nothing else; reads go to the file.
class ScratchSource : public ByteSource {
public:
    explicit ScratchSource(std::unique_ptr<platform::ScratchFile> file) : file_(std::move(file)) {}
    int64_t size() const override { return file_->size(); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override { return file_->read_at(offset, buffer, count); }

private:
    std::unique_ptr<platform::ScratchFile> file_;
};

// ------------------------------------------------------------------------------------------------ progress

class Progress {
public:
    Progress(LoadMonitor* monitor, int64_t total) : monitor_(monitor), total_(total > 0 ? total : 1) {}
    void check() { if (monitor_ && monitor_->cancellation_requested()) throw Cancelled(); }
    void report(int64_t done)
    {
        if (!monitor_) return;
        check();
        if (done > total_) done = total_;
        monitor_->progress(LoadProgress("Unpacking the ZIP file", 0, 0, done, total_, done, total_));
    }

private:
    LoadMonitor* monitor_;
    int64_t total_;
};

// ------------------------------------------------------------------------------------------------ inflate

struct Huffman {
    static const int kFastBits = 10;
    uint16_t fast[1 << kFastBits];   // (length << 9) | symbol for codes of up to kFastBits bits; 0: take the slow path
    uint16_t count[16];
    uint16_t symbol[320];
    int fast_bits;

    // `lengths[0..n)`; false when the lengths oversubscribe the code, or leave it incomplete (one code is allowed).
    bool build(const uint8_t* lengths, int n, int fastBits)
    {
        fast_bits = fastBits;
        std::memset(count, 0, sizeof count);
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        std::memset(fast, 0, sizeof(uint16_t) * (static_cast<size_t>(1) << fastBits));
        if (count[0] == n) return true;   // no codes: a block with no distances
        int left = 1;
        for (int len = 1; len <= 15; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        uint16_t offsets[16];
        offsets[1] = 0;
        for (int len = 1; len < 15; ++len) offsets[len + 1] = static_cast<uint16_t>(offsets[len] + count[len]);
        uint32_t next[16];
        uint32_t code = 0;
        next[0] = 0;
        for (int len = 1; len <= 15; ++len) {
            code = (code + (len > 1 ? count[len - 1] : 0)) << 1;   // count[0] (the unused symbols) is not a code length
            next[len] = code;
        }
        next[0] = 0;
        for (int sym = 0; sym < n; ++sym) {
            const int len = lengths[sym];
            if (len == 0) continue;
            symbol[offsets[len]++] = static_cast<uint16_t>(sym);
            const uint32_t c = next[len]++;
            if (len <= fastBits) {
                uint32_t rev = 0;
                for (int b = 0; b < len; ++b) rev |= ((c >> b) & 1u) << (len - 1 - b);
                for (uint32_t j = rev; j < (1u << fastBits); j += (1u << len)) fast[j] = static_cast<uint16_t>((len << 9) | sym);
            }
        }
        // `count[0]` is not used by the slow path
        const int codes = n - count[0];
        return left == 0 || codes == 1;
    }
};

const uint16_t kLenBase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
const uint8_t kLenExtra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
const uint16_t kDistBase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
const uint8_t kDistExtra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

class Inflater {
public:
    Inflater(ByteSource& archive, int64_t offset, int64_t length, uint64_t expected_size, uint32_t expected_crc, Sink& sink, Progress& progress)
        : archive_(archive), pos_(offset), end_(offset + length), expected_size_(expected_size), expected_crc_(expected_crc), sink_(sink),
          progress_(progress), input_(kBlock), window_(kFlushAt + 32768 + 300)
    {
    }

    void run()
    {
        for (;;) {
            check_input();
            refill();
            const int final_block = take(1);
            const int type = take(2);
            if (type == 0) stored_block();
            else if (type == 1) fixed_block();
            else if (type == 2) dynamic_block();
            else damaged("an invalid deflate block");
            if (final_block) break;
        }
        flush();
        check_input();
        if (total_ != expected_size_) damaged("the unpacked size differs from the recorded size");
        if (crc_ != expected_crc_) throw Fail{ "The ZIP file is damaged (the checksum of the MIDI file does not match)." };
    }

private:
    static const size_t kFlushAt = kBlock;

    // ---- input bits
    bool fill_input()
    {
        if (pos_ >= end_) return false;
        progress_.check();   // data made of blocks that unpack to nothing never gets to a report
        const size_t want = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(input_.size()), end_ - pos_));
        size_t got = archive_.read_at(pos_, input_.data(), want);
        if (got == 0) damaged("the file ends inside the compressed data");
        pos_ += static_cast<int64_t>(got);
        in_pos_ = 0;
        in_len_ = got;
        return true;
    }
    void refill()
    {
        if (bit_count_ > 56) return;
        if (in_pos_ + 8 <= in_len_) {
            uint64_t word;
            std::memcpy(&word, input_.data() + in_pos_, 8);   // little-endian targets only (x86, x64, ARM)
            bits_ |= word << bit_count_;
            const int take_bytes = (64 - bit_count_) >> 3;
            in_pos_ += static_cast<size_t>(take_bytes);
            bit_count_ += take_bytes * 8;
            if (bit_count_ < 64) bits_ &= (static_cast<uint64_t>(1) << bit_count_) - 1;
            return;
        }
        while (bit_count_ <= 56) {
            uint8_t b = 0;
            if (in_pos_ < in_len_ || fill_input()) b = input_[in_pos_++];
            else pad_bits_ += 8;
            bits_ |= static_cast<uint64_t>(b) << bit_count_;
            bit_count_ += 8;
        }
    }
    void check_input() const
    {
        if (bit_count_ < pad_bits_) damaged("the compressed data ends too early");
    }
    uint32_t take(int n)   // n <= 32; the caller has made sure the bits are there
    {
        const uint32_t v = static_cast<uint32_t>(bits_ & ((static_cast<uint64_t>(1) << n) - 1));
        bits_ >>= n;
        bit_count_ -= n;
        return v;
    }

    // ---- output
    void flush()
    {
        if (out_pos_ > kept_) {
            const size_t fresh = out_pos_ - kept_;
            if (total_ + fresh > expected_size_) damaged("more data than the recorded size");
            crc_ = crc32_update(crc_, window_.data() + kept_, fresh);
            sink_.write(window_.data() + kept_, fresh);
            total_ += fresh;
            progress_.report(static_cast<int64_t>(total_));
        }
        check_input();
        // keep the last 32 KiB as the history for back references
        const size_t keep = std::min<size_t>(out_pos_, 32768);
        std::memmove(window_.data(), window_.data() + out_pos_ - keep, keep);
        out_pos_ = kept_ = keep;
    }

    // ---- blocks
    void stored_block()
    {
        take(bit_count_ & 7);
        if (bit_count_ < 32) refill();
        const uint32_t len = take(16), nlen = take(16);
        if ((len ^ 0xFFFFu) != nlen) damaged("a stored block with a wrong length");
        for (uint32_t i = 0; i < len; ++i) {
            if (out_pos_ >= kFlushAt) flush();
            if (bit_count_ < 8) refill();
            window_[out_pos_++] = static_cast<uint8_t>(take(8));
        }
    }
    void fixed_block()
    {
        if (!fixed_built_) {
            uint8_t lengths[288];
            for (int i = 0; i < 144; ++i) lengths[i] = 8;
            for (int i = 144; i < 256; ++i) lengths[i] = 9;
            for (int i = 256; i < 280; ++i) lengths[i] = 7;
            for (int i = 280; i < 288; ++i) lengths[i] = 8;
            fixed_lit_.build(lengths, 288, Huffman::kFastBits);
            uint8_t distances[30];
            for (int i = 0; i < 30; ++i) distances[i] = 5;
            fixed_dist_.build(distances, 30, 5);
            fixed_built_ = true;
        }
        codes(fixed_lit_, fixed_dist_);
    }
    void dynamic_block()
    {
        static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        refill();
        const int nlen = static_cast<int>(take(5)) + 257, ndist = static_cast<int>(take(5)) + 1, ncode = static_cast<int>(take(4)) + 4;
        if (nlen > 286 || ndist > 30) damaged("a block with too many codes");
        uint8_t lengths[320];
        std::memset(lengths, 0, sizeof lengths);
        for (int i = 0; i < ncode; ++i) {
            if (bit_count_ < 3) refill();
            lengths[order[i]] = static_cast<uint8_t>(take(3));
        }
        Huffman& lencode = lengthcode_;
        if (!lencode.build(lengths, 19, 7)) damaged("an invalid code-length table");
        uint8_t all[320];
        std::memset(all, 0, sizeof all);
        int index = 0;
        while (index < nlen + ndist) {
            if (bit_count_ < 24) refill();
            const int sym = decode(lencode);
            if (sym < 16) { all[index++] = static_cast<uint8_t>(sym); continue; }
            int repeat, value = 0;
            if (sym == 16) {
                if (index == 0) damaged("a repeat with nothing to repeat");
                value = all[index - 1];
                repeat = 3 + static_cast<int>(take(2));
            }
            else if (sym == 17) repeat = 3 + static_cast<int>(take(3));
            else repeat = 11 + static_cast<int>(take(7));
            if (index + repeat > nlen + ndist) damaged("a code-length table that is too long");
            while (repeat--) all[index++] = static_cast<uint8_t>(value);
        }
        if (all[256] == 0) damaged("a block without an end code");
        if (!lit_.build(all, nlen, Huffman::kFastBits)) damaged("an invalid literal/length table");
        if (!dist_.build(all + nlen, ndist, 8)) damaged("an invalid distance table");
        codes(lit_, dist_);
    }

    int decode_slow(const Huffman& h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= static_cast<int>((bits_ >> (len - 1)) & 1);
            const int count = h.count[len];
            if (code - count < first) {
                const uint64_t used = static_cast<uint64_t>(len);
                bits_ >>= used;
                bit_count_ -= len;
                return h.symbol[index + (code - first)];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        damaged("an invalid Huffman code");
    }
    int decode(const Huffman& h)
    {
        const uint16_t e = h.fast[bits_ & ((1u << h.fast_bits) - 1)];
        if (e) {
            const int len = e >> 9;
            bits_ >>= len;
            bit_count_ -= len;
            return e & 511;
        }
        return decode_slow(h);
    }

    void codes(const Huffman& lit, const Huffman& dist)
    {
        for (;;) {
            if (out_pos_ >= kFlushAt) flush();
            if (bit_count_ < 56) refill();   // enough for one whole symbol: 15 + 5 + 15 + 13 bits
            int sym = decode(lit);
            if (sym < 256) { window_[out_pos_++] = static_cast<uint8_t>(sym); continue; }
            if (sym == 256) return;
            sym -= 257;
            if (sym >= 29) damaged("an invalid length code");
            const int length = kLenBase[sym] + static_cast<int>(take(kLenExtra[sym]));
            const int dsym = decode(dist);
            if (dsym >= 30) damaged("an invalid distance code");
            const size_t distance = kDistBase[dsym] + take(kDistExtra[dsym]);
            if (distance > out_pos_) damaged("a reference to data before the start");
            uint8_t* to = window_.data() + out_pos_;
            const uint8_t* from = to - distance;
            if (distance >= static_cast<size_t>(length)) std::memcpy(to, from, static_cast<size_t>(length));
            else for (int i = 0; i < length; ++i) to[i] = from[i];
            out_pos_ += static_cast<size_t>(length);
        }
    }

    ByteSource& archive_;
    int64_t pos_, end_;
    uint64_t expected_size_;
    uint32_t expected_crc_;
    Sink& sink_;
    Progress& progress_;
    std::vector<uint8_t> input_;
    size_t in_pos_ = 0, in_len_ = 0;
    uint64_t bits_ = 0;
    int bit_count_ = 0;
    int64_t pad_bits_ = 0;   // zero bits appended after the end of the data (to be consumed only by mistake)
    std::vector<uint8_t> window_;
    size_t out_pos_ = 0, kept_ = 0;   // window_[0, kept_) is history already written; the fresh bytes follow to out_pos_
    uint64_t total_ = 0;
    uint32_t crc_ = 0;
    Huffman lit_, dist_, lengthcode_, fixed_lit_, fixed_dist_;
    bool fixed_built_ = false;
};

// ------------------------------------------------------------------------------------------------ directory

void find_end_record(ByteSource& archive, int64_t& end_position, std::vector<uint8_t>& tail, int64_t& tail_start)
{
    const int64_t size = archive.size();
    if (size < 22) damaged("it is too short");
    const int64_t want = std::min<int64_t>(size, 22 + 65535);
    tail.resize(static_cast<size_t>(want));
    tail_start = size - want;
    read_all(archive, tail_start, tail.data(), tail.size(), "the end of the file cannot be read");
    for (int64_t i = want - 22; i >= 0; --i) {
        const uint8_t* p = tail.data() + i;
        if (u32(p) != 0x06054B50u) continue;
        if (i + 22 + u16(p + 20) > want) continue;   // a comment that would run past the end of the file
        end_position = tail_start + i;
        return;
    }
    damaged("the end-of-archive record is missing");
}

bool parse_directory(ByteSource& archive, std::vector<ZipEntry>& entries)
{
    int64_t end_position = 0, tail_start = 0;
    std::vector<uint8_t> tail;
    find_end_record(archive, end_position, tail, tail_start);
    const uint8_t* e = tail.data() + (end_position - tail_start);
    const uint16_t disk = u16(e + 4), cd_disk = u16(e + 6);
    uint64_t count = u16(e + 10), cd_size = u32(e + 12), cd_offset = u32(e + 16);
    int64_t shift = 0;
    if (disk != 0 || cd_disk != 0) throw Fail{ "This ZIP file is split into several parts, which is not supported." };
    const bool wants_zip64 = count == 0xFFFF || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu;
    bool is_zip64 = false;
    if (end_position >= 20) {
        uint8_t locator[20];
        read_all(archive, end_position - 20, locator, 20, "the end of the file cannot be read");
        if (u32(locator) == 0x07064B50u) {
            const uint64_t record_offset = u64(locator + 8);
            if (record_offset > static_cast<uint64_t>(end_position) || record_offset + 56 > static_cast<uint64_t>(end_position)) damaged("a bad ZIP64 record");
            uint8_t record[56];
            read_all(archive, static_cast<int64_t>(record_offset), record, 56, "the ZIP64 record cannot be read");
            if (u32(record) != 0x06064B50u) damaged("a bad ZIP64 record");
            if (u32(record + 16) != 0 || u32(record + 20) != 0) throw Fail{ "This ZIP file is split into several parts, which is not supported." };
            count = u64(record + 32);
            cd_size = u64(record + 40);
            cd_offset = u64(record + 48);
            is_zip64 = true;
        }
    }
    if (wants_zip64 && !is_zip64 && (cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu)) damaged("the ZIP64 record is missing");
    const uint64_t limit = static_cast<uint64_t>(end_position);
    if (cd_size > limit || cd_offset > limit - cd_size) damaged("the file list lies outside the file");
    if (!is_zip64) shift = static_cast<int64_t>(limit - cd_size - cd_offset);   // data in front of the archive (a self-extractor)
    if (cd_size > (static_cast<uint64_t>(512) << 20)) damaged("the file list is too large");
    if (count > cd_size / 46) damaged("the file list is shorter than the entry count");
    std::vector<uint8_t> dir(static_cast<size_t>(cd_size));
    read_all(archive, static_cast<int64_t>(cd_offset) + shift, dir.data(), dir.size(), "the file list cannot be read");
    size_t at = 0;
    for (uint64_t n = 0; n < count; ++n) {
        if (at + 46 > dir.size() || u32(dir.data() + at) != 0x02014B50u) damaged("a bad file list entry");
        const uint8_t* h = dir.data() + at;
        ZipEntry entry;
        entry.flags = u16(h + 8);
        entry.method = u16(h + 10);
        entry.crc32 = u32(h + 16);
        entry.compressed_size = u32(h + 20);
        entry.uncompressed_size = u32(h + 24);
        const size_t name_length = u16(h + 28), extra_length = u16(h + 30), comment_length = u16(h + 32);
        entry.local_header_offset = u32(h + 42);
        if (at + 46 + name_length + extra_length + comment_length > dir.size()) damaged("a bad file list entry");
        entry.name.assign(reinterpret_cast<const char*>(h + 46), name_length);
        const uint8_t* extra = h + 46 + name_length;
        for (size_t x = 0; x + 4 <= extra_length;) {
            const uint16_t id = u16(extra + x), size = u16(extra + x + 2);
            if (x + 4 + size > extra_length) break;
            if (id == 1) {   // ZIP64 extended information: only the fields whose 32-bit value is 0xFFFFFFFF, in this order
                size_t y = x + 4;
                const size_t stop = x + 4 + size;
                if (entry.uncompressed_size == 0xFFFFFFFFu && y + 8 <= stop) { entry.uncompressed_size = u64(extra + y); y += 8; }
                if (entry.compressed_size == 0xFFFFFFFFu && y + 8 <= stop) { entry.compressed_size = u64(extra + y); y += 8; }
                if (entry.local_header_offset == 0xFFFFFFFFu && y + 8 <= stop) { entry.local_header_offset = u64(extra + y); y += 8; }
            }
            x += 4 + size;
        }
        if (entry.uncompressed_size == 0xFFFFFFFFu || entry.compressed_size == 0xFFFFFFFFu || entry.local_header_offset == 0xFFFFFFFFu) {
            if (is_midi_entry_name(entry.name)) damaged("a size or position is missing");
        }
        entry.local_header_offset += static_cast<uint64_t>(shift);
        entries.push_back(entry);
        at += 46 + name_length + extra_length + comment_length;
    }
    return true;
}

} // namespace

uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t count)
{
    uint32_t c = ~crc;
    while (count >= 8) {
        const uint32_t one = u32(data) ^ c, two = u32(data + 4);
        c = kCrc.t[7][one & 0xFF] ^ kCrc.t[6][(one >> 8) & 0xFF] ^ kCrc.t[5][(one >> 16) & 0xFF] ^ kCrc.t[4][one >> 24] ^
            kCrc.t[3][two & 0xFF] ^ kCrc.t[2][(two >> 8) & 0xFF] ^ kCrc.t[1][(two >> 16) & 0xFF] ^ kCrc.t[0][two >> 24];
        data += 8;
        count -= 8;
    }
    while (count--) c = kCrc.t[0][(c ^ *data++) & 0xFF] ^ (c >> 8);
    return ~c;
}

bool looks_like_zip(ByteSource& source)
{
    uint8_t head[4];
    if (source.size() < 22 || source.read_at(0, head, 4) != 4) return false;
    return head[0] == 'P' && head[1] == 'K' && ((head[2] == 3 && head[3] == 4) || (head[2] == 5 && head[3] == 6));
}

bool is_midi_entry_name(const std::string& name)
{
    if (name.empty() || name[name.size() - 1] == '/' || name[name.size() - 1] == '\\') return false;
    size_t slash = name.find_last_of("/\\");
    const std::string leaf = slash == std::string::npos ? name : name.substr(slash + 1);
    if (name.compare(0, 9, "__MACOSX/") == 0 || leaf.compare(0, 2, "._") == 0) return false;
    size_t dot = leaf.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = leaf.substr(dot);
    for (size_t i = 0; i < ext.size(); ++i) if (ext[i] >= 'A' && ext[i] <= 'Z') ext[i] = static_cast<char>(ext[i] + 32);
    return ext == ".mid" || ext == ".midi" || ext == ".kar" || ext == ".rmi";
}

// a text that says memory has run out needs memory itself; without any, the short one, which needs none.
static void say(std::string& error, const char* text)
{
    try { error = text; }
    catch (const std::bad_alloc&) { error = "Out of memory."; }
}

bool read_directory(ByteSource& archive, std::vector<ZipEntry>& entries, std::string& error)
{
    entries.clear();
    try {
        return parse_directory(archive, entries);
    }
    catch (Fail& f) {
        error.swap(f.message);
    }
    catch (const std::bad_alloc&) {
        entries.clear();
        say(error, "There is not enough memory to read the ZIP file's list of files.");
    }
    entries.clear();
    return false;
}

bool list_midi_members(ByteSource& archive, std::vector<MidiMember>& members, std::string& error)
{
    members.clear();
    std::vector<ZipEntry> entries;
    if (!read_directory(archive, entries, error)) return false;
    try {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (!is_midi_entry_name(entries[i].name)) continue;
            MidiMember m;
            m.name = entries[i].name;
            m.size = entries[i].uncompressed_size;
            members.push_back(m);
        }
    }
    catch (const std::bad_alloc&) {
        members.clear();
        say(error, "There is not enough memory to read the ZIP file's list of files.");
        return false;
    }
    return true;
}

int default_member_index(const std::vector<MidiMember>& members)
{
    // the largest by unpacked size (Kimrashi's rule; project decision of 12-13); a tie goes to the first in the archive
    if (members.empty()) return -1;
    size_t best = 0;
    for (size_t i = 1; i < members.size(); ++i) if (members[i].size > members[best].size) best = i;
    return static_cast<int>(best);
}

OpenResult open_midi_member(std::unique_ptr<ByteSource> archive, platform::FileSystem* files, const OpenOptions& options)
{
    OpenResult result;
    try {
        std::vector<ZipEntry> entries;
        parse_directory(*archive, entries);
        std::vector<const ZipEntry*> midi;
        for (size_t i = 0; i < entries.size(); ++i) if (is_midi_entry_name(entries[i].name)) midi.push_back(&entries[i]);
        result.midi_entries = static_cast<int>(midi.size());
        if (midi.empty()) throw Fail{ "The ZIP file does not contain a MIDI file (.mid, .midi, .kar or .rmi)." };
        for (size_t i = 0; i < midi.size(); ++i) {   // the list the player shows
            MidiMember m;
            m.name = midi[i]->name;
            m.size = midi[i]->uncompressed_size;
            result.midi_members.push_back(m);
        }
        int chosen = -1;
        if (options.member.empty()) chosen = default_member_index(result.midi_members);
        else {
            const size_t wanted = static_cast<size_t>(options.member_index);   // -1: larger than any
            if (wanted < midi.size() && midi[wanted]->name == options.member) chosen = options.member_index;
            for (size_t i = 0; i < midi.size() && chosen < 0; ++i) if (midi[i]->name == options.member) chosen = static_cast<int>(i);
            if (chosen < 0) throw Fail{ "The ZIP file no longer contains the MIDI file \"" + options.member + "\"." };
        }
        result.member_index = chosen;
        const ZipEntry& entry = *midi[static_cast<size_t>(chosen)];
        result.member = entry.name;
        const std::string quoted = "\"" + entry.name + "\"";
        if ((entry.flags & 1) || entry.method == 99) throw Fail{ "The MIDI file " + quoted + " in the ZIP file is password-protected (encrypted), which is not supported." };
        if (entry.method != 0 && entry.method != 8) {
            throw Fail{ "The MIDI file " + quoted + " in the ZIP file uses compression method " + std::to_string(entry.method) +
                ", which is not supported (only stored and deflate are)." };
        }
        // the local header gives where the data starts
        uint8_t local[30];
        if (entry.local_header_offset > static_cast<uint64_t>(archive->size()) || entry.local_header_offset + 30 > static_cast<uint64_t>(archive->size())) damaged("a file starts outside the file");
        read_all(*archive, static_cast<int64_t>(entry.local_header_offset), local, 30, "a file header cannot be read");
        if (u32(local) != 0x04034B50u) damaged("a file header is missing");
        const uint64_t data_start = entry.local_header_offset + 30 + u16(local + 26) + u16(local + 28);
        if (data_start > static_cast<uint64_t>(archive->size()) || entry.compressed_size > static_cast<uint64_t>(archive->size()) - data_start) damaged("the file ends inside the MIDI file's data");
        if (entry.uncompressed_size > static_cast<uint64_t>(INT64_MAX) / 2) damaged("an impossible size");
        if (entry.method == 0 && entry.compressed_size != entry.uncompressed_size) damaged("a stored file whose two sizes differ");
        if (entry.uncompressed_size == 0) throw Fail{ "The MIDI file " + quoted + " in the ZIP file is empty." };

        Progress progress(options.monitor, static_cast<int64_t>(entry.uncompressed_size));
        if (entry.method == 0) {
            // read in place; the checksum is verified first so that a damaged file is refused before any loading
            std::vector<uint8_t> buffer(kBlock);
            uint32_t crc = 0;
            for (uint64_t done = 0; done < entry.compressed_size;) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(buffer.size(), entry.compressed_size - done));
                read_all(*archive, static_cast<int64_t>(data_start + done), buffer.data(), n, "the file ends inside the MIDI file's data");
                crc = crc32_update(crc, buffer.data(), n);
                done += n;
                progress.report(static_cast<int64_t>(done));
            }
            if (crc != entry.crc32) throw Fail{ "The ZIP file is damaged (the checksum of the MIDI file does not match)." };
            result.source.reset(new SliceSource(std::move(archive), static_cast<int64_t>(data_start), static_cast<int64_t>(entry.uncompressed_size)));
            return result;
        }
        const int64_t limit = options.memory_limit > 0 ? options.memory_limit : (sizeof(void*) >= 8 ? (512ll << 20) : (64ll << 20));
        std::unique_ptr<platform::ScratchFile> scratch;
        if (files && static_cast<int64_t>(entry.uncompressed_size) > limit) {
            std::string scratchError;
            scratch = files->create_scratch(scratchError);   // null: no temporary file here, use memory
        }
        progress.report(0);
        if (scratch) {
            ScratchSink sink(*scratch);
            Inflater(*archive, static_cast<int64_t>(data_start), static_cast<int64_t>(entry.compressed_size), entry.uncompressed_size, entry.crc32, sink, progress).run();
            result.used_scratch = true;
            result.source.reset(new ScratchSource(std::move(scratch)));
        }
        else {
            std::unique_ptr<MemoryFile> memory(new MemoryFile());
            Inflater(*archive, static_cast<int64_t>(data_start), static_cast<int64_t>(entry.compressed_size), entry.uncompressed_size, entry.crc32, *memory, progress).run();
            result.source = std::move(memory);
        }
    }
    catch (Fail& f) {
        result.error.swap(f.message);
        result.source.reset();
    }
    catch (const Cancelled&) {
        result.cancelled = true;
        result.source.reset();
    }
    catch (const std::bad_alloc&) {
        result.source.reset();
        say(result.error, "There is not enough memory to unpack the MIDI file from the ZIP file.");
    }
    return result;
}

} // namespace zip
} // namespace midibn
