// "regular SGM now loads, but loading it takes a long time rather than being instant"): the Linux twin of
// synths/win-integrated/buffered_file_reader.h. A reader by position over an open file descriptor that serves small reads from a
// window of the file. Sonivox's DLS parser reads the sound samples about 32 bytes at a time (on Windows, SGM-V2.01.sf2 took 7,735,848
// reads); through the window they are memory copies instead of one pread() each. The bytes handed back are the file's own, so the bank,
// and the sound, are the same. One user at a time (not thread-safe).
// only requests under 4 KB go through the window (64 KB). The samples now come in larger requests (sf2::ImageReader), and each
// jump from one sample to the next filled a whole 1 MB window: SGM-V2.01.sf2 read 1,376 MB from the file for its 236 MB of samples.
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <vector>

#include <unistd.h>

namespace midibn {
namespace synths {

class BufferedFdReader {
public:
    BufferedFdReader(int fd, uint64_t file_size, size_t window_bytes = 1u << 16)
        : fd_(fd), size_(file_size), window_(window_bytes) {}

    bool read(uint64_t offset, void* buffer, size_t count)
    {
        if (offset > size_ || count > size_ - offset) return false;
        uint8_t* out = static_cast<uint8_t*>(buffer);
        if (count >= 4096 || count >= window_.size()) return read_file(offset, out, count);   // large: no copy through the window
        if (!(has_ && offset >= at_ && offset + count <= at_ + held_)) {
            const size_t want = static_cast<size_t>(std::min<uint64_t>(window_.size(), size_ - offset));
            has_ = false;
            if (!read_file(offset, window_.data(), want)) return false;
            at_ = offset; held_ = want; has_ = true;
        }
        std::memcpy(out, window_.data() + (offset - at_), count);
        return true;
    }

    // The plain reader the player used before (one pread per read; measurement tools compare the two).
    static bool read_direct(int fd, uint64_t offset, void* buffer, size_t count)
    {
        uint8_t* out = static_cast<uint8_t*>(buffer);
        while (count) {
            ssize_t got;
            do { got = pread(fd, out, count, static_cast<off_t>(offset)); } while (got < 0 && errno == EINTR);
            if (got <= 0) return false;
            out += got; offset += static_cast<uint64_t>(got); count -= static_cast<size_t>(got);
        }
        return true;
    }

private:
    bool read_file(uint64_t offset, uint8_t* out, size_t count) { return read_direct(fd_, offset, out, count); }

    int fd_;
    uint64_t size_;
    std::vector<uint8_t> window_;
    uint64_t at_ = 0;
    size_t held_ = 0;
    bool has_ = false;
};

} // namespace synths
} // namespace midibn
