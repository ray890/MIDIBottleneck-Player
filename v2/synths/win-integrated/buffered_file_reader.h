// "regular SGM now loads, but loading it takes a long time rather than being instant"): a reader by position over
// an open Windows file that serves small reads from a window of the file. Sonivox's DLS parser reads the sound samples about 32
// bytes at a time (midibn-sf2-loadtime on SGM-V2.01.sf2: 7,735,848 reads for 236 MB, 12 to 13 s even with the file in Windows' cache,
// each read one SetFilePointer + ReadFile); through the window they are memory copies. The bytes handed back are the file's own, so the
// bank, and the sound, are the same. One user at a time (not thread-safe).
// only requests under 4 KB go through the window (64 KB). The samples now come in larger requests (sf2::ImageReader), and each
// jump from one sample to the next filled a whole 1 MB window: SGM-V2.01.sf2 read 1,376 MB from the file for its 236 MB of samples.
#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace midibn {
namespace synths {

class BufferedFileReader {
public:
    BufferedFileReader(HANDLE file, uint64_t file_size, size_t window_bytes = 1u << 16)
        : file_(file), size_(file_size), window_(window_bytes) {}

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

private:
    bool read_file(uint64_t offset, uint8_t* out, size_t count)
    {
        LONG high = static_cast<LONG>(offset >> 32);
        SetLastError(NO_ERROR);
        if (SetFilePointer(file_, static_cast<LONG>(offset & 0xFFFFFFFFu), &high, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR)
            return false;
        while (count) {
            DWORD got = 0;
            if (!ReadFile(file_, out, static_cast<DWORD>(std::min<size_t>(count, 1u << 24)), &got, nullptr) || got == 0) return false;
            out += got; count -= got;
        }
        return true;
    }

    HANDLE file_;
    uint64_t size_;
    std::vector<uint8_t> window_;
    uint64_t at_ = 0;
    size_t held_ = 0;
    bool has_ = false;
};

} // namespace synths
} // namespace midibn
