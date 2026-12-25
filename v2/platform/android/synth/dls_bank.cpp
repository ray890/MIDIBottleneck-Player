#include "dls_bank.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

#include <sys/types.h>
#include <unistd.h>
#ifdef __GLIBC__
#include <malloc.h>   // malloc_trim
#endif
#ifdef __ANDROID__
#include <dlfcn.h>
#include <malloc.h>   // M_PURGE
#endif

#include "eas.h"   // Sonivox public header: result numbers, handles

#if defined(__ANDROID__) || defined(MIDIBN_MAP_LARGE_BLOCKS)
extern "C" void MIDIBN_HWGiveBack(void);   // eas_hostmm.c: waits until freed large blocks are back with the system
#endif

// The player's own DLS functions in sonivox_midi_stream.c (compiled with the Sonivox library).

namespace midibn {
namespace android {

namespace {

// ---- readers handed to Sonivox's parser. The parser reads a few bytes at a time, so a file is read through a window. -----

struct FdReader {
    int fd;
    int size;
    std::vector<uint8_t> window;
    int64_t window_at;
    int window_len;
    FdReader(int f, int s) : fd(f), size(s), window(256 * 1024), window_at(-1), window_len(0) {}
};

int fd_size(void* handle) { return static_cast<FdReader*>(handle)->size; }

int fd_read(void* handle, void* buffer, int offset, int count)
{
    FdReader* r = static_cast<FdReader*>(handle);
    if (offset < 0 || count < 0 || offset >= r->size) return 0;
    if (count > r->size - offset) count = r->size - offset;
    uint8_t* out = static_cast<uint8_t*>(buffer);
    int done = 0;
    while (done < count) {
        const int64_t at = static_cast<int64_t>(offset) + done;
        if (r->window_at < 0 || at < r->window_at || at >= r->window_at + r->window_len) {
            int64_t start = at;
            ssize_t n;
            do { n = pread(r->fd, r->window.data(), r->window.size(), static_cast<off_t>(start)); } while (n < 0 && errno == EINTR);
            if (n <= 0) { r->window_at = -1; r->window_len = 0; break; }
            r->window_at = start;
            r->window_len = static_cast<int>(n);
        }
        const int in_window = static_cast<int>(at - r->window_at);
        const int n = std::min(count - done, r->window_len - in_window);
        std::memcpy(out + done, r->window.data() + in_window, static_cast<size_t>(n));
        done += n;
    }
    return done;
}

struct MemReader {
    const uint8_t* data;
    int size;
};

int mem_size(void* handle) { return static_cast<MemReader*>(handle)->size; }

int mem_read(void* handle, void* buffer, int offset, int count)
{
    MemReader* r = static_cast<MemReader*>(handle);
    if (offset < 0 || count < 0 || offset >= r->size) return 0;
    if (count > r->size - offset) count = r->size - offset;
    std::memcpy(buffer, r->data + offset, static_cast<size_t>(count));
    return count;
}

// "RIFF" .... "DLS " ?
bool looks_like_dls(int (*read)(void*, void*, int, int), void* handle)
{
    uint8_t head[12];
    return read(handle, head, 0, 12) == 12 && std::memcmp(head, "RIFF", 4) == 0 && std::memcmp(head + 8, "DLS ", 4) == 0;
}

const char* const kNotDls = "This file is not a DLS sound bank.";
const char* const kTooLarge = "This sound bank is too large for the built-in synthesizer: it is over 2 GB, the most the synthesizer can hold.";
const char* const kUnsupported = "The built-in synth cannot use this DLS bank (it has more sounds, larger samples or features than the synth supports).";

// names the memory the bank needs (about its size: Sonivox holds the samples once).
std::string no_memory_text(uint64_t bank_bytes)
{
    char b[64];
    std::snprintf(b, sizeof(b), " (it needs about %llu MB).", static_cast<unsigned long long>((bank_bytes + (1u << 20) - 1) >> 20));
    return std::string(DlsBank::kNoMemory) + b;
}

// a DLS file that was cut off (an unfinished download) says so; its first line holds the length it should have. A few programs
// write that length without taking off the 8 bytes before it, so 8 bytes more than the file are not counted as missing.
std::string error_text(EAS_RESULT result, uint64_t bank_bytes, int (*read)(void*, void*, int, int), void* handle)
{
    if (result == EAS_ERROR_MALLOC_FAILED) return no_memory_text(bank_bytes);
    uint8_t h[8];
    if (read(handle, h, 0, 8) == 8) {
        const uint64_t whole = 8 + static_cast<uint64_t>(h[4] | (h[5] << 8) | (h[6] << 16) | (static_cast<uint32_t>(h[7]) << 24));
        if (whole > bank_bytes + 8) {
            char b[200];
            std::snprintf(b, sizeof(b), "This DLS sound bank is incomplete: the file has %llu of the %llu bytes it should have (an unfinished download or copy, for example).",
                          static_cast<unsigned long long>(bank_bytes), static_cast<unsigned long long>(whole));
            return b;
        }
    }
    return kUnsupported;
}

// The memory of a released bank goes back to the system before the free memory is asked for: Linux's C library keeps freed blocks of up to
// 32 MB for itself, which counted as taken, so the next soundfont was loaded in part although it fitted. Android keeps freed blocks too
// (measured on Android 9: a released bank of 984 MB still counted as the program's). There the bank itself comes straight from the system
// (eas_hostmm.c) and only has to be on its way back; the call below is for the smaller memory of the conversion. That call exists from
// Android 9 (mallopt itself from Android 8, so it is looked up by name).
void give_back_memory()
{
#if defined(__ANDROID__) || defined(MIDIBN_MAP_LARGE_BLOCKS)
    MIDIBN_HWGiveBack();
#endif
#ifdef __GLIBC__
    malloc_trim(0);
#elif defined(__ANDROID__)
    typedef int (*MalloptFn)(int, int);
    static const MalloptFn set = reinterpret_cast<MalloptFn>(dlsym(RTLD_DEFAULT, "mallopt"));
    if (set) set(M_PURGE, 0);
#endif
}

// a DLS bank of this size cannot fit in the memory free now. Asked because Linux and Android hand out memory they do not
// have, so the parser's own request succeeds and the system may end the program later.
bool surely_too_big(uint64_t bank_bytes)
{
    give_back_memory();
    const uint64_t available = sf2::available_memory();
    return available != 0 && bank_bytes > available;
}

bool is_no_memory(const std::string& error) { return error.rfind(DlsBank::kNoMemory, 0) == 0; }

// An out-of-memory exception on the way (an SFZ instrument is built in memory first) counts as "does not fit".
bool try_load(const std::function<bool(std::string&)>& load, std::string& error)
{
    try {
        return load(error);
    } catch (const std::bad_alloc&) {
        error = std::string(DlsBank::kNoMemory) + ".";
        return false;
    } catch (const std::length_error&) {   // asked for more than a block can be (32-bit programs)
        error = std::string(DlsBank::kNoMemory) + ".";
        return false;
    }
}

int image_size(void* handle) { return static_cast<int>(static_cast<sf2::ImageReader*>(handle)->size()); }
int image_read(void* handle, void* buffer, int offset, int count)
{
    sf2::ImageReader* r = static_cast<sf2::ImageReader*>(handle);
    const uint64_t size = r->size();
    if (offset < 0 || count < 0 || static_cast<uint64_t>(offset) >= size) return 0;
    if (static_cast<uint64_t>(count) > size - offset) count = static_cast<int>(size - offset);
    return r->read(static_cast<uint64_t>(offset), buffer, static_cast<size_t>(count)) ? count : 0;
}

} // namespace

const char* const DlsBank::kNoMemory = "There is not enough free memory to load this sound bank";

bool DlsBank::load_image(const sf2::DlsImage& image, const sf2::ReadAtFn& source, const std::string& name, std::string& error, LoadMode mode)
{
    return load_image_noted(image, source, name, std::string(), error, mode);
}

bool DlsBank::load_image_noted(const sf2::DlsImage& image, const sf2::ReadAtFn& source, const std::string& name, const std::string& notice,
                               std::string& error, LoadMode mode)
{
    error.clear();
    if (image.size > kMaxFileBytes) { error = kTooLarge; return false; }
    sf2::ImageReader reader(image, source);   // serves Sonivox's tiny requests without going to the source for each
    if (image.size < 12 || !looks_like_dls(image_read, &reader)) { error = kNotDls; return false; }
    if (mode == kOnlyWhole && surely_too_big(image.size)) { error = no_memory_text(image.size); return false; }
    EAS_RESULT result = EAS_SUCCESS;
    const MIDIBN_SvLib* lib;
    { std::lock_guard<std::mutex> guard(lock_); lib = lib_; }
    void* bank = lib->ParseDLS(image_read, image_size, &reader, &result);
    if (!bank) { error = error_text(result, image.size, image_read, &reader); return false; }
    publish(bank, name, lib, notice);
    return true;
}

DlsBank::DlsBank() : generation_(0), generation_loaded_(false) { holding_.reserve(16); }

DlsBank::~DlsBank()
{
    std::lock_guard<std::mutex> guard(lock_);
    if (bank_) bank_lib_->ReleaseDLS(bank_);
    bank_ = nullptr;
}

bool DlsBank::publish(void* bank, const std::string& name, const MIDIBN_SvLib* lib, const std::string& notice)
{
    void* old;
    {
        std::lock_guard<std::mutex> guard(lock_);
        old = bank_;
        if (old) bank_lib_->ReleaseDLS(old);
        bank_ = bank;
        bank_lib_ = lib;
        notice_ = notice;
        name_ = bank ? name : std::string();   // the holder's reference; a synth that still shows the old bank keeps its own until it swaps
        generation_loaded_.store(bank != nullptr, std::memory_order_release);
        generation_.fetch_add(1, std::memory_order_release);
    }
    return true;
}

DlsBank::LoadResult DlsBank::load_fd(int fd, const std::string& name, std::string& error, LoadMode mode)
{
    error.clear();
    const off_t end = lseek(fd, 0, SEEK_END);   // a pipe (document providers) cannot seek
    if (end < 0) return kNotSeekable;
    if (lseek(fd, 0, SEEK_SET) < 0) return kNotSeekable;
    if (static_cast<uint64_t>(end) > kMaxFileBytes) { error = kTooLarge; return kFailed; }
    if (end < 12) { error = kNotDls; return kFailed; }
    FdReader reader(fd, static_cast<int>(end));
    uint8_t probe;
    if (pread(fd, &probe, 1, 0) < 0) return kNotSeekable;
    if (!looks_like_dls(fd_read, &reader)) { error = kNotDls; return kFailed; }
    if (mode == kOnlyWhole && surely_too_big(static_cast<uint64_t>(end))) { error = no_memory_text(static_cast<uint64_t>(end)); return kFailed; }
    EAS_RESULT result = EAS_SUCCESS;
    const MIDIBN_SvLib* lib;
    { std::lock_guard<std::mutex> guard(lock_); lib = lib_; }
    void* bank = lib->ParseDLS(fd_read, fd_size, &reader, &result);
    if (!bank) { error = error_text(result, static_cast<uint64_t>(end), fd_read, &reader); return kFailed; }
    publish(bank, name, lib);
    return kLoaded;
}

bool DlsBank::load_memory(const uint8_t* data, size_t length, const std::string& name, std::string& error)
{
    error.clear();
    if (length > kMaxFileBytes) { error = kTooLarge; return false; }
    MemReader reader = {data, static_cast<int>(length)};
    if (length < 12 || !looks_like_dls(mem_read, &reader)) { error = kNotDls; return false; }
    EAS_RESULT result = EAS_SUCCESS;
    const MIDIBN_SvLib* lib;
    { std::lock_guard<std::mutex> guard(lock_); lib = lib_; }
    void* bank = lib->ParseDLS(mem_read, mem_size, &reader, &result);
    if (!bank) { error = error_text(result, length, mem_read, &reader); return false; }
    publish(bank, name, lib);
    return true;
}

void DlsBank::clear()
{
    { std::lock_guard<std::mutex> guard(lock_); ++clears_; }
    publish(nullptr, std::string(), &midibn_sv_lib_std);
}

void DlsBank::let_go()
{
    publish(nullptr, std::string(), &midibn_sv_lib_std);
    // A playing synth gives its reference back before its next buffer (install). One that is open but not rendering keeps it: after
    // about 2 s the load goes on with the memory there is, as before this change.
    for (int waits = 0; waits < 400; ++waits) {
        { std::lock_guard<std::mutex> guard(lock_); if (holding_.empty()) return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

const char* DlsBank::room_text(RoomResult result)
{
    if (result == kOldBack) return "The sound bank used before was loaded again.";
    if (result == kOldLost) return "The sound bank used before could not be loaded again either, so the built-in sounds are used for now.";
    return "";
}

bool DlsBank::load_making_room(const LoadNewFn& load_new, const ReloadOldFn& reload_old, std::string& error, RoomResult* result)
{
    std::lock_guard<std::mutex> one(room_);
    RoomResult ignored;
    RoomResult& r = result ? *result : ignored;
    r = kNoRoomNeeded;
    if (!loaded()) return try_load([&](std::string& e) { return load_new(kWhatFits, e); }, error);
    uint32_t clears;
    { std::lock_guard<std::mutex> guard(lock_); clears = clears_; }
    if (try_load([&](std::string& e) { return load_new(kOnlyWhole, e); }, error)) return true;
    if (!is_no_memory(error)) return false;

    const auto built_in_chosen = [&]() -> bool {
        { std::lock_guard<std::mutex> guard(lock_); if (clears_ == clears) return false; }
        publish(nullptr, std::string(), &midibn_sv_lib_std);   // whatever a load put in after the user's choice
        error = "Built-in sounds were chosen while the bank was loading, so they stay in use.";
        r = kBuiltInChosen;
        return true;
    };
    if (built_in_chosen()) return false;
    let_go();
    if (built_in_chosen()) return false;
    const bool loaded_new = try_load([&](std::string& e) { return load_new(kWhatFits, e); }, error);
    if (built_in_chosen()) return false;
    if (loaded_new) { r = kRoomMade; return true; }
    std::string old_error;
    const bool back = reload_old && try_load(reload_old, old_error) && loaded();
    if (built_in_chosen()) return false;
    r = back ? kOldBack : kOldLost;
    return false;
}

std::string DlsBank::notice() const
{
    std::lock_guard<std::mutex> guard(lock_);
    return notice_;
}

bool DlsBank::load_sf2(const sf2::ReadAtFn& source, uint64_t length, const std::string& name, std::string& error, uint64_t budget_override,
                       LoadMode mode)
{
    // The budget is read from the free memory now. If Sonivox still cannot get the memory (the estimate was too generous, or another
    // program took memory meanwhile), try again with a smaller budget, down to about 4 MB of sounds.
    // Such a smaller try keeps kRoomLeft free for the rest of the program: it would otherwise take whatever the system still gives, and the
    // window's next small request then ended the program.
    const size_t kRoomLeft = 32u << 20;
    give_back_memory();
    uint64_t budget = budget_override ? budget_override : sf2::available_sound_budget(), whole = length;
    for (int attempt = 0; attempt < 6; ++attempt) {
        std::unique_ptr<char[]> room(attempt ? new (std::nothrow) char[kRoomLeft] : nullptr);
        if (attempt && !room) { error = no_memory_text(whole); return false; }
        sf2::DlsImage img;
        sf2::ConvertStats st;
        if (!sf2::convert_file_to_image(source, length, img, error, &st, budget)) return false;
        // parts left out for want of memory (a budget at Sonivox's own 2 GB ceiling is not that: more memory changes nothing)
        if (mode == kOnlyWhole && st.partial() && budget < sf2::kMaxImageBytes) { error = std::string(kNoMemory) + "."; return false; }
        if (attempt == 0 && !st.partial()) whole = img.size;
        // the notice is published with the bank: set afterwards, a page could show the bank without it, and the built-in sounds
        // chosen in between kept it.
        if (load_image_noted(img, source, name, sf2::partial_notice(st, name), error, mode)) return true;
        if (error.rfind(kNoMemory, 0) != 0 || mode == kOnlyWhole) return false;
        error = no_memory_text(whole);   // the size of the soundfont, not of the last smaller try
        const uint64_t tried = img.size;
        budget = tried / 10 * 6;
        if (budget < (4ull << 20)) return false;
    }
    return false;
}

std::string DlsBank::name() const
{
    std::lock_guard<std::mutex> guard(lock_);
    return name_;
}

uint32_t DlsBank::install(void* eas, void* stream, const MIDIBN_SvLib* lib)
{
    std::lock_guard<std::mutex> guard(lock_);
    void* bank = bank_lib_ == lib ? bank_ : nullptr;   // another build's bank is not installed (see the header)
    if (bank) lib->AddRefDLS(bank);
    if (lib->SetStreamDLS(static_cast<EAS_DATA_HANDLE>(eas), static_cast<EAS_HANDLE>(stream), bank) != EAS_SUCCESS && bank) {
        lib->ReleaseDLS(bank);
        bank = nullptr;
    }
    note_holder(stream, bank != nullptr);
    return generation_.load(std::memory_order_acquire);
}

void DlsBank::set_library(const MIDIBN_SvLib* lib)
{
    std::lock_guard<std::mutex> guard(lock_);
    lib_ = lib ? lib : &midibn_sv_lib_std;
}

bool DlsBank::parsed_by_other(const MIDIBN_SvLib* lib) const
{
    std::lock_guard<std::mutex> guard(lock_);
    return bank_ != nullptr && bank_lib_ != lib;
}

void DlsBank::uninstall(void* eas, void* stream, const MIDIBN_SvLib* lib)
{
    std::lock_guard<std::mutex> guard(lock_);
    lib->SetStreamDLS(static_cast<EAS_DATA_HANDLE>(eas), static_cast<EAS_HANDLE>(stream), nullptr);
    note_holder(stream, false);
}

void DlsBank::note_holder(void* stream, bool holds)
{
    const std::vector<void*>::iterator at = std::find(holding_.begin(), holding_.end(), stream);
    if (holds && at == holding_.end()) holding_.push_back(stream);
    else if (!holds && at != holding_.end()) holding_.erase(at);
}

} // namespace android
} // namespace midibn
