// KDMAPI MIDI output (port of v1 KdmApiMidiOutput.cs): the provider's DLL is loaded
// at run time with LoadLibrary, after a PE-architecture check: the file the user chose, else
// OmniMIDI.dll beside the program, in a registered driver's folder or in the system directory, else
// the first of kdmapi_found_providers. Nothing is loaded until open() (or create_with_provider).
// XP-compatible: only kernel32 APIs present on Windows XP SP3 are used.
#pragma once

#include "midi_driver_discovery.h"
#include "midibn/midi_output.h"
#include "winmm_midi_output.h"   // DriverModulePin

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace win32 {

struct LongBuffer;

// v1 IKdmApiNative: the provider's entry points (headers are MIDIHDR pointers
// passed as void*). The dynamic implementation loads the DLL; tests supply a
// fake so no provider is ever loaded.
class KdmApiNative {
public:
    virtual ~KdmApiNative() {}
    virtual bool is_available() = 0;
    virtual bool initialize_stream() = 0;
    virtual bool terminate_stream() = 0;
    virtual void reset_stream() = 0;
    virtual void send_short(uint32_t message) = 0;
    virtual uint32_t prepare_long(void* header, uint32_t headerSize) = 0;
    virtual uint32_t send_long(void* header, uint32_t headerSize) = 0;
    virtual uint32_t unprepare_long(void* header, uint32_t headerSize) = 0;
    virtual std::string version() const = 0;
    virtual std::string provider_path() const = 0;
    virtual bool supports_long_messages() const = 0;
    virtual std::string long_message_status() const = 0;
    // the MIDIBottleneck Synth bridge's optional group entry point (MBSynth_SendDirectDataGroup): `count`
    // short messages in one call, in order, each handled as send_short handles it. Only a provider that exports it says true; the
    // default (OmniMIDI, an older bridge) sends them one by one.
    virtual bool supports_short_group() const { return false; }
    // the provider's own SendDirectData entry point, when calling it directly is the same as send_short (the loaded
    // DLL); null for test fakes. The output calls it without the virtual call in between.
    typedef void(__stdcall* ShortMessageEntry)(unsigned long message);
    virtual ShortMessageEntry short_message_entry() const { return nullptr; }
    virtual void send_short_group(const uint32_t* messages, uint32_t count) { for (uint32_t i = 0; i < count; ++i) send_short(messages[i]); }
    // (option 1; project decision of 12-13): SVMS's native session next to the KDMAPI stream
    // (SVMS_GetInterface; the same engine), opened after the stream only when the provider has it with exact QPC time stamps
    // (SVMS_CAP_EXACT_QPC_TIMESTAMPS); false for every other provider, with no setting. send_short_at: one short message to sound
    // at `stamp`, an absolute reading of timed_clock (QueryPerformanceCounter ticks for SVMS on Windows).
    virtual bool open_timed_session() { return false; }
    virtual void close_timed_session() {}
    // Returns false when the provider refused the message (svmsapi.h: SVMS_Result, 0 = OK; BUSY, NO_RESOURCES ... = not queued);
    // the caller then sends it untimed.
    virtual bool send_short_at(uint32_t message, uint64_t /*stamp*/) { send_short(message); return true; }
    virtual bool timed_clock(uint64_t& /*now*/, uint64_t& /*frequency*/) { return false; }
};

// Where v1 ResolveProviderPath looks (file existence only; nothing is loaded).
struct KdmApiProviderCandidate {
    std::string description;   // "application directory" / "registered driver folder" / "system directory"
    std::string path;          // UTF-8
    bool exists = false;
};
// Search order: the application directory, then the folder of each user-mode MIDI driver registered under
// Drivers32 (where an installed OmniMIDI lives, e.g. System32\OmniMIDI; the same registry view and system-folder
// resolution as Direct mode), then the system directory.
std::vector<KdmApiProviderCandidate> kdmapi_provider_candidates();
// The folders (registry order, no duplicates, the system directory itself left out because it is searched last) that
// hold the user-mode MIDI drivers listed in `entries`. Pure.
std::vector<std::wstring> kdmapi_registered_driver_folders(const std::vector<DriverEntry>& entries, const std::wstring& systemDirectory);
// The same for this PC's Drivers32 list (read only; no driver file is opened).
std::vector<std::wstring> kdmapi_installed_driver_folders();

// ---- every KDMAPI provider this player could use, and the user's choice among them ----
// A provider is a DLL with the KDMAPI entry points: OmniMIDI.dll (beside the player, in a registered driver folder, in the system
// folder), the bridge of the MIDIBottleneck Synth app (MBSynthBridge64.dll / MBSynthBridge32.dll beside the player, beside the running
// synth app or in its install folder, or a copy of it named OmniMIDI.dll), or any other DLL beside the player that exports KDMAPI
// Files are only checked and read, never loaded.
struct KdmApiProvider {
    std::string path;          // UTF-8 full path
    std::string description;   // plain words: where it is and what it is
    bool is_bridge = false;    // the MIDIBottleneck Synth bridge
};
// Existing files built for this program's architecture, no duplicates, in the default order (the first is what KDMAPI uses when the user
// has not chosen). `candidates`: (path, plain place) pairs in search order. a file not named OmniMIDI.dll or as a bridge is
// kept only when kdmapi_file_exports_kdmapi; each is named by its product name (else its file name), with the file name added when two
// entries would read the same.
std::vector<KdmApiProvider> kdmapi_providers_from(const std::vector<std::pair<std::wstring, std::string> >& candidates);
// The same for this PC, in kdmapi_provider_search_list's order: the player's folder, the registered driver folders, the system folder,
// the running synth app's folder, then the installed synth's.
std::vector<KdmApiProvider> kdmapi_found_providers();
// The file contains the bridge's marker text (read, never loaded; files over 4 MB are not the bridge).
bool kdmapi_file_is_bridge(const std::wstring& path);
// The folder of the running MIDIBottleneck Synth app (read from its shared status block), or empty.
std::wstring kdmapi_running_synth_folder();
// (project decision of 12-13 item 1): the live figures the player's Statistics group shows while the output
// is MIDIBottleneck Synth through its bridge (this process has the bridge loaded): what the app writes to its status block (render
// time, voices) and what the bridge counted for this program ("Lost in the sending programs", the app's own sum: note-ons refused,
// other messages lost, SysEx refused). False when no bridge is loaded in this process (OmniMIDI, no KDMAPI).
struct KdmApiCompanionLive {
    bool app_running = false;     // the synth app owns its status block
    double render_percent = 0;    // last half second, share of the audio time
    uint64_t voices = 0;
    uint64_t lost_in_programs = 0;
};
bool kdmapi_companion_live(KdmApiCompanionLive& out);
// the synth app's install folder(s) from its Windows "Uninstall" entry (InstallLocation; both registry views; read only).
std::vector<std::wstring> kdmapi_installed_synth_folders();
// Pure: the (path, place) list kdmapi_found_providers searches, in order. The installed synth's bridge comes last, so the running copy
// keeps its "running now" entry when it is the same file.
// `otherBesidePlayer` (kdmapi_other_dlls_in of the player's folder) follow the bridge beside the player.
std::vector<std::pair<std::wstring, std::string> > kdmapi_provider_search_list(const std::wstring& app,
    const std::vector<std::wstring>& driverFolders, const std::wstring& systemDir, const std::wstring& runningSynth,
    const std::vector<std::wstring>& installedSynthFolders,
    const std::vector<std::wstring>& otherBesidePlayer = std::vector<std::wstring>());
// (project decision of 12-11):
// true when the file is a DLL built for this program's architecture whose PE export table names all five entry points
// DynamicKdmApiNative::load requires. Read as data (never loaded); any malformed or truncated table is simply false.
bool kdmapi_file_exports_kdmapi(const std::wstring& path);
// The *.dll files in `folder` other than OmniMIDI.dll and the bridges (those are searched by name), sorted by name. At most
// kKdmApiScanMaxFiles are looked at and files over kKdmApiScanMaxBytes are left out, so a folder full of DLLs cannot slow the start.
// Only names and sizes are read here; kdmapi_providers_from keeps those that export KDMAPI.
const size_t kKdmApiScanMaxFiles = 64;
const uint64_t kKdmApiScanMaxBytes = 64ull << 20;
std::vector<std::wstring> kdmapi_other_dlls_in(const std::wstring& folder);
// The sentence shown when a provider says its output is unavailable (for the synth's bridge: start the synth or turn on its auto-start).
std::string kdmapi_unavailable_message(const std::string& providerPath);
// Process-wide choice (the window remembers it): empty = the default search order. Used by DynamicKdmApiNative::load("").
void set_kdmapi_provider_choice(const std::wstring& path);
std::wstring kdmapi_provider_choice();
// A short fingerprint of a provider list (which files were found), so the window can tell when the set changed.
std::string kdmapi_provider_set_key(const std::vector<KdmApiProvider>& providers);

// v1 DynamicKdmApiNative static helpers (ported for direct testing).
class DynamicKdmApiNative : public KdmApiNative {
public:
    // v1 constructor DynamicKdmApiNative(string explicitProviderPath): resolve,
    // check the PE architecture, LoadLibrary, bind the exports, query the
    // version. `explicitPath` empty means search. Returns null and sets
    // `status` on failure. THIS LOADS THE PROVIDER DLL.
    static std::unique_ptr<DynamicKdmApiNative> load(const std::wstring& explicitPath, platform::OutputStatus& status);

    // v1 ResolveProviderPath (explicit path, else application directory, else system directory).
    static platform::OutputStatus resolve_provider_path(const std::wstring& explicitPath,
        const std::wstring& applicationDirectory, const std::wstring& systemDirectory, std::wstring& resolved);
    // The same with the registered-driver folders searched between the application and the system directory.
    static platform::OutputStatus resolve_provider_path(const std::wstring& explicitPath,
        const std::wstring& applicationDirectory, const std::vector<std::wstring>& registeredFolders,
        const std::wstring& systemDirectory, std::wstring& resolved);
    // v1 ReadPeMachine: opens the file and reads its IMAGE_FILE_HEADER Machine
    // field (the file is read, never loaded).
    static platform::OutputStatus read_pe_machine(const std::wstring& path, uint16_t& machine);
    // v1 ValidateProviderArchitecture against this process (x64 0x8664, x86 0x014C).
    static platform::OutputStatus validate_provider_architecture(const std::wstring& path);

    ~DynamicKdmApiNative() override;
    bool is_available() override;
    bool initialize_stream() override;
    bool terminate_stream() override;
    void reset_stream() override;
    void send_short(uint32_t message) override;
    uint32_t prepare_long(void* header, uint32_t headerSize) override;
    uint32_t send_long(void* header, uint32_t headerSize) override;
    uint32_t unprepare_long(void* header, uint32_t headerSize) override;
    std::string version() const override { return version_; }
    std::string provider_path() const override { return providerPath_; }
    bool supports_long_messages() const override { return prepareLong_ && sendLong_ && unprepareLong_; }
    std::string long_message_status() const override { return longMessageStatus_; }
    bool supports_short_group() const override { return sendShortGroup_ != nullptr; }
    ShortMessageEntry short_message_entry() const override { return sendShort_; }
    void send_short_group(const uint32_t* messages, uint32_t count) override;
    bool open_timed_session() override;
    void close_timed_session() override;
    bool send_short_at(uint32_t message, uint64_t stamp) override;
    bool timed_clock(uint64_t& now, uint64_t& frequency) override;

private:
    DynamicKdmApiNative() {}
    typedef int(__stdcall* BoolCall)();
    typedef void(__stdcall* VoidCall)();
    typedef ShortMessageEntry ShortMessageCall;
    typedef unsigned long(__stdcall* LongMessageCall)(void* header, unsigned long headerSize);
    typedef int(__stdcall* VersionCall)(unsigned long* major, unsigned long* minor, unsigned long* build,
        unsigned long* revision);

    void* module_ = nullptr;
    BoolCall isAvailable_ = nullptr;
    BoolCall initialize_ = nullptr;
    BoolCall terminate_ = nullptr;
    VoidCall reset_ = nullptr;
    ShortMessageCall sendShort_ = nullptr;
    LongMessageCall prepareLong_ = nullptr;
    LongMessageCall sendLong_ = nullptr;
    LongMessageCall unprepareLong_ = nullptr;
    VersionCall returnVersion_ = nullptr;
    typedef unsigned int(__stdcall* ShortGroupCall)(const unsigned long* messages, unsigned int count);
    ShortGroupCall sendShortGroup_ = nullptr;   // only our bridge exports it (null for OmniMIDI and older bridges)
    // SVMS_GetInterface (only SVMS exports it) and, while a session is open, the entries used (svmsapi.h, __cdecl).
    typedef int(__cdecl* SvmsGetInterfaceCall)(uint32_t abi, uint32_t tableSize, void* table);
    typedef int(__cdecl* SvmsSessionCall)(uint64_t session);
    typedef int(__cdecl* SvmsSendAtCall)(uint64_t session, uint32_t message, uint64_t stamp);
    typedef int(__cdecl* SvmsClockCall)(uint64_t* now, uint64_t* frequency);
    SvmsGetInterfaceCall svmsGetInterface_ = nullptr;
    SvmsSessionCall svmsDestroy_ = nullptr;
    SvmsSendAtCall svmsSendAt_ = nullptr;
    SvmsClockCall svmsClock_ = nullptr;
    uint64_t svmsSession_ = 0;
    bool svmsOpen_ = false;
    std::string version_;
    std::string longMessageStatus_;
    std::string providerPath_;
};

class KdmApiMidiOutput : public platform::MidiOutput {
public:
    // v1 KdmApiMidiOutput(): the provider is resolved and loaded by open().
    KdmApiMidiOutput();
    // v1 KdmApiMidiOutput(IKdmApiNative native, bool ownsNative): a borrowed native
    // survives close(); an owned one is released by close(), as v1 does.
    explicit KdmApiMidiOutput(KdmApiNative* borrowed);
    explicit KdmApiMidiOutput(std::unique_ptr<KdmApiNative> owned);
    // v1 KdmApiMidiOutput(string providerPath): loads immediately. THIS LOADS THE PROVIDER DLL.
    static std::unique_ptr<KdmApiMidiOutput> create_with_provider(const std::wstring& providerPath,
        platform::OutputStatus& status);
    ~KdmApiMidiOutput() override;
    KdmApiMidiOutput(const KdmApiMidiOutput&) = delete;
    KdmApiMidiOutput& operator=(const KdmApiMidiOutput&) = delete;

    const char* backend_name() const override { return "KDMAPI"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return std::vector<platform::OutputDeviceInfo>(); }
    platform::OutputStatus open(uint32_t deviceId) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_; }
    bool open_may_block() const override { return true; }   // the provider may load its SoundFont here (seconds)
    platform::OutputStatus send_short(uint32_t packed) override;
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override;   // no status object on success
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override;
    platform::OutputStatus reset() override;
    platform::OutputStatus panic() override;
    bool sysex_supported() const override { return native_ == nullptr || native_->supports_long_messages(); }
    std::string sysex_disabled_reason() const override;
    void set_source_file(const std::string& path_utf8) override { sourceFile_ = path_utf8; }
    // inside the player's send group (DD-110) short messages are collected and handed to a provider with
    // the group entry point (our bridge) in groups of up to 64; handed over when full, at the end of the send group, before the
    // player pauses, and before any other kind of call (SysEx, reset, panic, close). Never collected: sends outside a send group
    // (live input; MIDI In's shared view never opens a send group) and providers without the entry point (OmniMIDI, an older bridge).
    // whether the provider has the entry point is decided once at open (groupCapable_), so with OmniMIDI the per-message
    // path is the one from before an earlier change (one state test, then the provider) and the per-group hooks only test a flag.
    // (groupCapable_ is false while closed, so a closed output never starts collecting.)
    void begin_send_batch() override { if (groupCapable_ && sendMode_ != kSendCollect) sendMode_ = kSendCollect; }
    // (option 1): while the provider's timed session is open (SVMS; groupCapable_ is then false and direct_short_entry
    // null), the player's channel messages go to it with their due times. A stamp is never later than the clock now (nothing is
    // left waiting in the synth beyond what an arrival stamp leaves), never more than kMaxEarlyUs before it (SVMS drops a note-on
    // stamped more than its device buffer in the past, src/events/FrameClock.h IsObsoleteNoteOn), and never before an earlier
    // stamp or an untimed send (a SysEx, a reset, a panic, a message without a due time), so the synth keeps the order sent.
    bool takes_due_times() const override { return sendMode_ == kSendTimed; }
    bool try_send_short_due(uint32_t packed, int64_t dueClockTicks, platform::OutputStatus& failure) override;
    static const int64_t kMaxEarlyUs = 2000;
    bool timed_session_open() const { return timed_; }       // tests
    uint64_t last_stamp() const { return lastStamp_; }        // tests
    uint64_t untimed_fallbacks() const { return untimedFallbacks_; }   // timed sends the provider refused, sent untimed instead
    // the provider's SendDirectData when try_send_short would do nothing else (open, not collecting, no SysEx buffer
    // waiting to be reclaimed); the engine then skips this object's virtual call and tests per message.
    DirectShortEntry direct_short_entry() const override
    {
        return sendMode_ == kSendDirect && longBuffers_.empty() ? reinterpret_cast<DirectShortEntry>(directShort_) : nullptr;
    }
    void end_send_batch() override { if (sendMode_ == kSendCollect) { sendMode_ = open_mode(); flush_group(); } }
    void flush_send_batch() override { if (groupCount_) flush_group(); }
    // (project decision of 12-10): while collecting for our
    // bridge the player's send groups are taken as arrays (asked after begin_send_batch, so only then): the same messages go into the
    // same collection and to the bridge in the same groups of up to 64 at the same moments, without a call per message.
    bool takes_short_groups() const override { return sendMode_ == kSendCollect; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override;
    size_t collected_short_messages() const { return groupCount_; }   // tests

    // v1 ProviderPath (empty before a provider is loaded).
    std::string provider_path() const { return native_ ? native_->provider_path() : std::string(); }
    size_t outstanding_long_messages() const { return longBuffers_.size(); }
    // open() calls that kept the still-open stream (no terminate and initialise); the termination's time limit.
    int kept_open_count() const { return keptOpenCount_; }
    void set_close_wait_milliseconds(int milliseconds) { closeWaitMilliseconds_ = milliseconds; }

private:
    platform::OutputStatus close_stream(bool reportFailure);
    platform::OutputStatus give_provider_up(const char* call, int limitMilliseconds);
    platform::OutputStatus send_long_packet(const output::SystemExclusivePacket& packet,
        const output::SystemExclusiveEvent& finalEvent);
    platform::OutputStatus long_error(uint32_t code, const char* operation, const output::SystemExclusivePacket& packet,
        const output::SystemExclusiveEvent& finalEvent, const void* headerCopy) const;
    void reclaim_completed_long_messages();
    void reclaim_all_long_messages();
    void release_owned_native();
    std::string unsupported_long_message() const;

    void flush_group();
    bool try_send_short_slow(uint32_t packed, platform::OutputStatus& failure);
    static const uint32_t kGroupMax = 64;
    // kSendClosed while not open; kSendDirect = open, one by one; kSendCollect = inside a send group with a provider
    // that has the group entry point. Sending thread only. Messages are collected only in kSendCollect and every way out of it hands
    // them over first (end_send_batch, close_stream), so outside it nothing is waiting and the direct path needs no second test.
    // kSendDirect = open, one by one, straight to the provider's entry point (directShort_); kSendThroughNative =
    // open, one by one through native_->send_short (a provider object without an entry point: test fakes).
    // kSendTimed = open with the provider's timed session (every short message through it, stamped).
    enum : uint8_t { kSendClosed = 0, kSendDirect = 1, kSendCollect = 2, kSendThroughNative = 3, kSendTimed = 4 };
    uint8_t open_mode() const { return timed_ ? kSendTimed : directShort_ != nullptr ? kSendDirect : kSendThroughNative; }
    void send_stamped(uint32_t packed, int64_t dueClockTicks, bool hasDue);
    void mark_untimed_send();

    // the fields every short message reads (sendMode_, directShort_, longBuffers_) come first, next to each other at
    // the start of the object, so the per-message path touches one cache line, as before an earlier change.
    uint8_t sendMode_ = kSendClosed;
    bool open_ = false;
    bool groupCapable_ = false;     // set at open from native_->supports_short_group()
    bool failedSinceOpen_ = false;   // a SysEx send failed since the stream was opened: the next open() starts it again
    uint32_t groupCount_ = 0;
    KdmApiNative::ShortMessageEntry directShort_ = nullptr;   // set at open from native_->short_message_entry()
    KdmApiNative* native_ = nullptr;
    std::vector<LongBuffer*> longBuffers_;
    // the collection array is its own allocation, made at the first open with a provider that has the group entry
    // point (our bridge); with OmniMIDI it is never allocated and the output object stays as small as before an earlier change.
    std::unique_ptr<uint32_t[]> group_;
    std::unique_ptr<KdmApiNative> owned_;
    int keptOpenCount_ = 0;
    int closeWaitMilliseconds_ = 5000;
    bool timed_ = false;          // the provider's timed session is open
    uint64_t untimedFallbacks_ = 0;   // timed sends the provider refused (sent untimed)
    uint64_t lastStamp_ = 0;      // the latest stamp given, or the clock at the latest untimed send
    uint64_t maxEarlyTicks_ = 0;  // kMaxEarlyUs in the provider's clock
    DriverModulePin pin_;            // libraries the provider loads stay loaded (see winmm_midi_output.h)
    std::string givenUp_;            // what to tell the user once the provider was given up (a jump plays on into it)
    std::string sourceFile_;
    output::SystemExclusiveAssembler assembler_;
};

} // namespace win32
} // namespace midibn
