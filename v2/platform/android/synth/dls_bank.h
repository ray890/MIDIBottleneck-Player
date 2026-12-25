// A DLS sound bank for the built-in synthesizer (Sonivox): loaded from a file descriptor or from memory on any thread,
// used by the render thread. No Android classes here, so the tests run on any host.
//
// Why a holder and not a direct call. Sonivox is not thread-safe, and loading a bank means reading and converting the whole
// file (seconds for a big one). So the parsing happens on the caller's thread into memory of its own (Sonivox's parser only
// needs its own temporary host data), and the finished bank is then *handed to the render thread*: the render thread notices
// the new generation number before its next buffer and installs the bank itself (brief: it frees the sounding notes, swaps
// one pointer and looks every channel's instrument up again). Rendering is never paused and never waits for the file. The
// only lock is a mutex taken for those few microseconds by the loader (swap the pointer) and by the render thread (install);
// it protects Sonivox's reference count, which is not atomic. Nothing is saved: the bank lives in memory for as long as the
// process (or the DlsBank object, in tests) and is gone with it.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "sv_lib_table.h"
#include "sf2_to_dls.h"   // SF2 files are converted to a DLS image before load_memory

namespace midibn {
namespace android {

class DlsBank {
public:
    // Largest file accepted (bytes). The bank is held in memory in Sonivox's own format, about as large as the file.
    // was 192 MB, which refused SGM-V2.01 (247 MB) in every player. Now Sonivox's own ceiling (it counts
    // positions in signed 32 bits); whether a bank fits in memory is decided by the memory itself (kNoMemory below).
    static const uint64_t kMaxFileBytes = 0x7FFFFFFFull;
    // the start of the message when Sonivox could not get the memory for a bank (callers keep it unprefixed).
    static const char* const kNoMemory;

    DlsBank();
    ~DlsBank();
    DlsBank(const DlsBank&) = delete;
    DlsBank& operator=(const DlsBank&) = delete;

    // ---- loader side (any thread, one at a time is enough) --------------------------------------------------------
    enum LoadResult { kLoaded, kNotSeekable, kFailed };
    // kOnlyWhole = the first try of load_making_room: a bank that fits only in part, or not at all, in the memory
    // free now is refused (a message that starts with kNoMemory) and the current bank stays.
    enum LoadMode { kWhatFits, kOnlyWhole };
    // Reads a bank from an open, seekable file (pread; the descriptor is not closed and its position is not changed).
    // `name` is shown on the page. On kFailed `error` is one plain sentence and the previous bank stays in use.
    // kNotSeekable: the descriptor cannot be read at an offset (a pipe from a document provider); copy it to a file first.
    LoadResult load_fd(int fd, const std::string& name, std::string& error, LoadMode mode = kWhatFits);
    // Same from memory (tests).
    bool load_memory(const uint8_t* data, size_t length, const std::string& name, std::string& error);
    // loads a DLS image whose sample bytes are read from `source` while Sonivox copies them (sf2_to_dls.h).
    bool load_image(const sf2::DlsImage& image, const sf2::ReadAtFn& source, const std::string& name, std::string& error, LoadMode mode = kWhatFits);
    // loads an SF2 soundfont read through `source` (length bytes). When the whole soundfont does not fit in
    // the memory free now, the instruments that fit are loaded (sf2_to_dls.h) and notice() says which were left out. A soundfont that
    // fits loads exactly as before and has an empty notice. `budget_override` != 0 replaces the measured free memory (tests).
    bool load_sf2(const sf2::ReadAtFn& source, uint64_t length, const std::string& name, std::string& error, uint64_t budget_override = 0,
                  LoadMode mode = kWhatFits);
    // a load that replaces the current bank. `load_new` loads the new bank into this object with one of the calls
    // above, in the mode it is given; it can be called twice. With no bank loaded it is called once, kWhatFits: as before.
    //   1. kOnlyWhole. A bank that fits whole beside the old one replaces it as before. A failure that is not about memory is returned as
    //      before; the old bank was never touched.
    //   2. It does not fit: the old bank is let go. The built-in sounds play meanwhile (what "Built-in sounds" does: the render thread
    //      cuts the sounding notes and looks every instrument up again). Waits, about 2 s at most, until every open synth has given the
    //      old bank back, so its memory is really free; then load_new(kWhatFits).
    //   3. That fails: `reload_old` (may be empty: nothing to go back to) loads the old bank again. Without it the built-in sounds stay.
    // clear() during steps 2 and 3 (the user chose the built-in sounds) wins: nothing is loaded over it. One call at a time (a second waits).
    enum RoomResult { kNoRoomNeeded, kRoomMade, kOldBack, kOldLost, kBuiltInChosen };
    typedef std::function<bool(LoadMode mode, std::string& error)> LoadNewFn;
    typedef std::function<bool(std::string& error)> ReloadOldFn;
    bool load_making_room(const LoadNewFn& load_new, const ReloadOldFn& reload_old, std::string& error, RoomResult* result = nullptr);
    // The sentence added to the reason when the old bank had to be let go and the new one still failed; empty for the other results.
    static const char* room_text(RoomResult result);
    // Back to the built-in sounds (the user's choice).
    void clear();

    // ---- readers ---------------------------------------------------------------------------------------------------
    bool loaded() const { return generation_loaded_.load(std::memory_order_acquire); }
    std::string name() const;
    // plain words about a partial load of the current bank; empty when the bank was loaded whole (or none is loaded).
    std::string notice() const;
    // Changes whenever the bank changes (load or clear). Cheap; the render thread compares it before every buffer.
    uint32_t generation() const { return generation_.load(std::memory_order_acquire); }

    // ---- render thread ---------------------------------------------------------------------------------------------
    // Installs the current bank into a Sonivox stream (or the built-in sounds when none). eas = EAS_DATA_HANDLE,
    // stream = EAS_HANDLE. Takes the mutex; returns the generation that was installed.
    // lib = the synth's library build. A bank parsed by another build (its values depend on the build's rate) is not
    // installed: the built-in sounds play until the bank is loaded again (set_library first; the outputs reload it when the synth starts).
    uint32_t install(void* eas, void* stream, const MIDIBN_SvLib* lib);
    // Takes the bank out of the stream before the stream is closed, so the reference count is touched under the mutex.
    void uninstall(void* eas, void* stream, const MIDIBN_SvLib* lib);
    // the library build that parses the next load (the synth's; the standard build until set).
    void set_library(const MIDIBN_SvLib* lib);
    // True when a bank is loaded but was parsed by another build than lib (it must be loaded again to be heard).
    bool parsed_by_other(const MIDIBN_SvLib* lib) const;

private:
    void let_go();                                // step 2 above
    void note_holder(void* stream, bool holds);   // lock_ held
    bool publish(void* bank, const std::string& name, const MIDIBN_SvLib* lib, const std::string& notice = std::string());
    bool load_image_noted(const sf2::DlsImage& image, const sf2::ReadAtFn& source, const std::string& name, const std::string& notice,
                          std::string& error, LoadMode mode);   // load_image with the notice of a load in part
    const MIDIBN_SvLib* lib_ = &midibn_sv_lib_std;        // parses the next load
    const MIDIBN_SvLib* bank_lib_ = &midibn_sv_lib_std;   // parsed bank_

    mutable std::mutex lock_;
    void* bank_ = nullptr;          // the holder's own reference (Sonivox S_DLS*)
    std::string name_;
    std::string notice_;
    std::atomic<uint32_t> generation_;
    std::atomic<bool> generation_loaded_;
    // the open synth streams that have a bank installed (each holds its own reference, so its memory is not free yet).
    std::vector<void*> holding_;
    uint32_t clears_ = 0;             // clear() calls; both under lock_
    std::mutex room_;                 // one load_making_room at a time
};

} // namespace android
} // namespace midibn
