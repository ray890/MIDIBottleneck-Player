// The shared-memory protocol between the KDMAPI bridge (MBSynthBridge32/64.dll, loaded by any KDMAPI program) and the portable
// Windows synth app (MIDIBottleneckSynth.exe). Design: internal design notes (private), prototype and
// measurements: v2/synths/kdmapi-bridge-proto/.
//
// One control section (Local\<prefix>-control) made by the app: instance id, heartbeat, policy, 16 client slots, the app's folder and a
// small status block. One ring section per slot (Local\<prefix>-<instance>-ring-<n>, 65 536 entries of 16 bytes): single producer (the
// client program, through the bridge), single consumer (the app's pump thread). Fixed-width types only, so a 32-bit program and a 64-bit
// app see the same bytes (static_asserts below).
//
// Header-only, kernel32 only: the bridge DLL includes it (static runtime, nothing in DllMain), and so do the app and the tests.
// The producer never blocks for long: Wait spins at most `waitMs` and only while the app's heartbeat moves; after one timeout it behaves
// like Drop until there is room again. Drop never leaves a note stuck: a note-off that does not fit is kept in a bit map and written first
// when room returns; a refused note-on is remembered so that its note-off is not sent either. Every loss is counted.
#pragma once
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>
#include <intrin.h>
#include <memory>

namespace mbsynth {

const uint32_t kMagic = 0x4E53424Du;      // "MBSN"
const uint32_t kVersion = 1;
const uint32_t kMaxClients = 16;
const uint32_t kRingEntries = 1u << 16;   // 1 MiB per client; address space only until touched
const uint32_t kReserve = kRingEntries / 16;   // Drop: the last 1/16 is kept for everything except note-ons
const uint32_t kParkMax = 4160;           // Ring::park; at most 1 reset, 2048 note-offs, 2048 controllers and 48 other values wait
const uint32_t kMaxSysExBytes = 32768;    // a longer SysEx is refused as a whole (counted)
const uint32_t kDeadAppMs = 250;          // no heartbeat for this long = the app is frozen or gone
const uint32_t kGoneAppMs = 2000;         // a connected client gives its slot up after this long without a heartbeat (the app crashed or hangs)
const wchar_t kDefaultPrefix[] = L"Local\\MIDIBottleneckSynth";
// Text kept inside the bridge DLL so the player (and the app's copy button) can tell our bridge from a real OmniMIDI.dll by reading the
// file, never by loading it.
// The checkers (the copy button, the player) never hold the whole text: they build it at run time from "#" MBSYNTH_BRIDGE_MARKER_TAIL,
// so only the bridge DLL itself contains it.
#define MBSYNTH_BRIDGE_MARKER_TAIL "IDIBottleneck synth bridge for KDMAPI (MBSynthBridge) v1"
#define MBSYNTH_BRIDGE_MARKER "M" MBSYNTH_BRIDGE_MARKER_TAIL

enum Kind { kShort = 1, kSysEx = 2, kSysExData = 3, kReset = 4 };
enum Policy { kWait = 0, kDrop = 1, kBusy = 2 };
enum SlotState { kFree = 0, kClaiming = 1, kClaimed = 2, kClosing = 3,
                 kSealed = 0x5EA1 /* a closing app holds every free slot; clients must not claim it */ };
// the app's "When full" choice as the ring must follow it (Control::dropRule). kRuleProtect: an older app, or Wait or
// "answer not ready": the bridge keeps every note whole as before. The two events choices drop whatever message meets a full ring and keep
// no record of notes (stuck notes are the accepted trade-off of those choices, project decision of 11-09); the two notes choices keep notes whole. The
// two "oldest" choices are applied by the app's reader (RingHost::trim_oldest): it throws away the ring's oldest messages before the ring
// is full, so the bridge's own rule (newest) is only the last resort when the reader falls behind by a whole ring.
enum DropRule { kRuleProtect = 0, kRuleNewestEvents = 1, kRuleOldestEvents = 2, kRuleNewestNotes = 3, kRuleOldestNotes = 4 };
inline bool rule_is_events(uint32_t rule) { return rule - 1u < 2u; }
enum Result { kOk = 0, kDropped = 1, kRefused = 2, kTooLong = 3, kNotConnected = 4 };

struct Entry {            // 16 bytes
    uint64_t ts;          // QueryPerformanceCounter ticks at the moment of the call (kSysExData: raw bytes instead)
    uint32_t msg;         // kShort: the packed short message; kSysEx: the byte count (the bytes follow in kSysExData entries)
    uint32_t kind;
};

struct Slot {             // 128 bytes
    volatile LONG state;  // SlotState
    uint32_t pid;
    uint32_t bits;        // 32 or 64
    uint32_t generation;  // increments on every claim
    uint64_t claimQpc;
    char exe[104];        // file name of the client program (UTF-8, cut to fit)
};

struct Status {           // written by the app about four times a second (GetDriverDebugInfo, the player's provider dialog)
    uint32_t renderPermille;   // render time / audio time of the last half second, in thousandths
    uint32_t voices;
    uint32_t delayUs;          // the fixed delay every event gets
    uint32_t sonivox;          // 1 = Sonivox mode
};

struct Control {
    // line 0: constants (written once by the app)
    uint32_t magic, version, maxClients, ringEntries;
    uint64_t qpcFreq;
    uint8_t pad0[40];
    // line 1: changes only when an app instance starts or settings change
    volatile uint64_t instance;     // non-zero while an app owns the section; a new app writes a new value (clients re-attach)
    volatile uint32_t policy;       // Policy
    volatile uint32_t waitMs;
    // (new; an older bridge ignores it, an older app leaves it zero): which Drop choice the app has (DropRule), 0 outside
    // the Drop choices. The bridge reads it with every message (the same line as `instance`, which every send reads already).
    volatile uint32_t dropRule;
    uint8_t pad1[44];
    // line 2: the heartbeat (the app's pump increments it about every millisecond)
    volatile uint32_t heartbeat;
    volatile uint32_t beatTick;     // GetTickCount() at the last heartbeat (the same clock in every process)
    uint8_t pad2[56];
    // line 3: status
    Status status;
    // written by clients (new; an older app ignores them, an older client leaves them zero): connect attempts refused because every slot
    // was in use, and GetTickCount() at the last one, so the app can say that more programs want the synth than it has slots.
    volatile LONG fullRefusals;
    volatile uint32_t fullTick;
    uint8_t pad3[40];
    wchar_t appFolder[260];         // the folder of the running app (UTF-16), so the player can find the bridge beside it
    Slot slots[kMaxClients];
};

struct Ring {
    uint32_t magic, entries, slot, generation;
    // line 0, written by the client (new in this version; an older app ignores them, an older bridge leaves them zero)
    uint64_t waitedCalls;           // Wait: calls that had to wait for room (the program was held)
    uint64_t waitedUs;              // Wait: the total time those calls were held, in microseconds
    // what this client can do, written at every claim before the slot is marked claimed (an older bridge never writes it;
    // the app clears it whenever a slot becomes free, so an older bridge in a slot a newer one used reads as 0). kFeatureWake: this client
    // sets the app's wake event when its ring reaches the mark the resting reader asked for (wakeAt below).
    uint32_t clientFeatures;
    uint32_t pad0a;
    // controllers, program changes, channel pressure and pitch bend that found the ring completely full and waited in the
    // bridge for room (sent later as the channel's latest value, not lost; a value replaced by a newer one while waiting is counted in
    // droppedFull). An older bridge leaves it zero; the app clears it whenever a slot becomes free.
    uint64_t deferredState;
    // (Wait): a client held for room writes roomAt (the tail it needs) and then roomWait = 1, and sleeps on the app's room
    // event for its slot (room_name) instead of spinning; the app, each time it gives room back, clears roomWait and sets the event once
    // the tail has reached roomAt. An older app has no room event (the client then spins as before); an older bridge never sets roomWait.
    volatile uint32_t roomAt;
    volatile uint32_t roomWait;
    // what waits in the bridge for room (a reset, note-offs, channel state) is left in `park` when the bridge's helper thread
    // ends because the app shows no sign of life. An app that goes on after all plays it once the ring is empty; before, the program's
    // notes went on until it sent again. The client writes park and parkCount, then parkSeq (never 0). Whoever swaps parkSeq to 0 has the
    // messages: the app (they are played before anything later), or the client, which takes them back before it writes to the ring again.
    // The app offers this with parkRoom (line 2): an older app leaves that 0 and has no park; an older bridge never sets parkSeq.
    volatile LONG parkSeq;
    uint32_t parkCount;
    // line 1: written by the client only
    volatile uint32_t head;
    uint32_t stalled;               // 1 while the client has given up waiting (shown by the app)
    uint64_t attempts;              // every message the program handed to the bridge (SysEx counts as one)
    uint64_t droppedNoteOn;         // note-ons refused because the ring was nearly full
    uint64_t droppedFull;           // other messages lost because the ring was full (incl. Wait time-outs)
    uint64_t refused;               // Busy: returned to the program as "not ready"
    uint64_t droppedSysEx;          // SysEx refused (too long or no room for the whole message)
    uint64_t skippedNoteOff;        // note-offs not sent because their note-on had been refused (not a loss: that note never sounded)
    uint64_t deferredNoteOff;       // note-offs that had to wait for room (sent later, not lost)
    // line 2: written by the app only
    volatile uint32_t tail;
    // written by the app: while `sleeping` is 1 the reader rests and wants the wake event set as soon as head reaches
    // wakeAt (a quarter of the ring past its tail). A client with kFeatureWake checks this after publishing; an older bridge never
    // looks (the reader then keeps its own timing for that client, as before).
    volatile uint32_t wakeAt;
    volatile uint32_t sleeping;
    uint32_t parkRoom;              // kParkMax when this section has the park area behind the ring; written once by the app
    uint8_t pad2[48];
    Entry ring[kRingEntries];
    uint32_t park[kParkMax];        // short messages in the order to play them; 0 = the program's reset
};

static_assert(sizeof(Entry) == 16, "entry layout");
static_assert(sizeof(Slot) == 128, "slot layout");
static_assert(offsetof(Control, instance) == 64 && offsetof(Control, heartbeat) == 128 && offsetof(Control, status) == 192,
              "control layout must be the same in 32- and 64-bit code");
static_assert(offsetof(Control, dropRule) == 80, "dropRule sits in line 1");
static_assert(offsetof(Ring, head) == 64 && offsetof(Ring, tail) == 128 && offsetof(Ring, ring) == 192, "ring layout");
static_assert(offsetof(Ring, parkSeq) == 56 && offsetof(Ring, parkRoom) == 140 && offsetof(Ring, park) == 192 + 16 * kRingEntries, "park layout");

// The ordering a single-producer / single-consumer ring needs between "write the entry" and "publish head" (and between "read tail" and
// "reuse the entry"). x86 and x64 never reorder stores with stores or loads with loads (or a load with a later store), so only the
// compiler must be kept from reordering: no locked instruction per event. Everywhere else (ARM) a real fence.
#if defined(_M_IX86) || defined(_M_X64)
inline void ring_fence() { _ReadWriteBarrier(); }
#else
inline void ring_fence() { MemoryBarrier(); }
#endif

inline uint64_t qpc_now() { LARGE_INTEGER v; QueryPerformanceCounter(&v); return static_cast<uint64_t>(v.QuadPart); }
inline uint64_t qpc_freq() { LARGE_INTEGER v; QueryPerformanceFrequency(&v); return static_cast<uint64_t>(v.QuadPart); }

inline bool is_note_on(uint32_t m) { return (m & 0xF0u) == 0x90u && ((m >> 16) & 0x7Fu) != 0; }
inline bool is_note_off(uint32_t m) { return (m & 0xF0u) == 0x80u || ((m & 0xF0u) == 0x90u && ((m >> 16) & 0x7Fu) == 0); }

const uint32_t kFeatureWake = 1u;            // Ring::clientFeatures bit
const uint32_t kWakeFill = kRingEntries / 4;  // a resting reader is woken when a ring holds this many more entries
inline void wake_name(const wchar_t* prefix, uint64_t instance, wchar_t* out, size_t n)
{
    _snwprintf_s(out, n, _TRUNCATE, L"%s-%016I64x-wake", prefix, instance);
}
// the app's room event for one slot (auto-reset; set when a client held for room in Wait may go on)
inline void room_name(const wchar_t* prefix, uint64_t instance, uint32_t slot, wchar_t* out, size_t n)
{
    _snwprintf_s(out, n, _TRUNCATE, L"%s-%016I64x-room-%u", prefix, instance, slot);
}
inline void control_name(const wchar_t* prefix, wchar_t* out, size_t n) { _snwprintf_s(out, n, _TRUNCATE, L"%s-control", prefix); }
inline void ring_name(const wchar_t* prefix, uint64_t instance, uint32_t slot, wchar_t* out, size_t n)
{
    _snwprintf_s(out, n, _TRUNCATE, L"%s-%016I64x-ring-%u", prefix, instance, slot);
}

// ---- the producer: one per client program (the bridge), used under the bridge's own small lock ------------------------------------
class Producer {
public:
    Ring* r = nullptr;
    const Control* c = nullptr;    // heartbeat and policy (may be null in tests: then Wait never sees a heartbeat and gives up at once)
    uint32_t policy = kWait;
    uint32_t waitMs = 20;

    void attach(Ring* ring, const Control* control)
    {
        r = ring;
        c = control;
        head_ = pubHead_ = r->head;
        attempts_ = pubAttempts_ = r->attempts;
        deferredState_ = pubDeferredState_ = r->deferredState;
        tail_ = r->tail;
        stalled_ = false;
        light_ = unsure_ = false;
        runTs_ = 0; run_ = 0;
        memset(refusedOn_, 0, sizeof refusedOn_);
        memset(sounding_, 0, sizeof sounding_);
        memset(pendingOff_, 0, sizeof pendingOff_);
        clear_state();
        anyPending_ = pendingReset_ = false;
        parked_ = false;
        if (c) { policy = c->policy; waitMs = c->waitMs; }
    }

    // `allowRefuse`: the call has a result the program can see, so under the Busy policy it is answered "not ready" instead of being
    // dropped silently. A note-off is never refused: it is kept and sent when there is room (a refused note-off could leave a note stuck).
    int send_short(uint32_t msg, uint64_t ts, bool allowRefuse)
    {
        const int res = short_body(msg, ts, allowRefuse);
        publish_now();
        return res;
    }

    // (fix 2): send_short for the bridge's one-message calls (SendDirectData from any program). A message that is not part
    // of a run of more than 16 with the same time stamp is published at once, exactly as send_short does (a chord, a slow stream, the
    // first 16 of any burst). Inside a longer run (a flood: the bridge reuses one stamp for under a microsecond of messages) the mark
    // and count are published every 16 messages, so at most 15 wait; the caller must make sure they are published soon after the run
    // ends (the bridge's helper thread does within about 2 to 4 ms) and before anything that reads them (statistics, close). A full ring
    // publishes before looking for room, so the app can always make room.
    // a run is a chain of messages whose stamps are at most kRunGapUs apart, not only equal stamps. The bridge reuses a
    // stamp for under a microsecond of messages, and a program calling SendDirectData in a tight loop spends about 100 ns per call, so a
    // flood's equal-stamp runs were about 7 messages long: every message was published (a store to the line the app's reader polls and
    // a read of its wake request), which halved the one-message path against the group path (10.6 against 24.2 million per second on
    // the Nuker 2 window, mbthru 12-13). Stamps, order and the rules for a full ring are unchanged; a slow stream (messages more than
    // kRunGapUs apart) is still published message by message, and the last at most 15 of a flood still go out with the program's next
    // message after a pause or the bridge's helper thread, as before for a run of equal stamps.
    int send_short_lazy(uint32_t msg, uint64_t ts, bool allowRefuse)
    {
        if (!runGap_) { const uint64_t f = qpc_freq(); runGap_ = f >= 1000000u / kRunGapUs ? f * kRunGapUs / 1000000u : 1; }
        if (run_ && ts - runTs_ <= runGap_) ++run_;   // stamps never go backwards (a smaller one wraps to a large difference: a new run)
        else run_ = 1;
        runTs_ = ts;
        const int res = short_body(msg, ts, allowRefuse);
        if (run_ <= 16 || attempts_ - pubAttempts_ >= 16) publish_now();
        return res;
    }

    // (fix 1): a group of short messages from one call (our player's send group, at most 64 there). Each message is
    // decided exactly as send_short decides it (same order, same Drop/Wait/Busy rules, same record of sounding notes, same counters);
    // only the "written up to here" mark and the attempt count are published once, after the last one (and before any wait for room,
    // so the app can always make room). Returns how many were answered kOk, as send_short would have answered them one by one.
    uint32_t send_shorts(const uint32_t* msgs, uint32_t count, uint64_t ts, bool allowRefuse)
    {
        uint32_t taken = 0;
        for (uint32_t i = 0; i < count; ++i)
            if (short_body(msgs[i], ts, allowRefuse) == kOk) ++taken;
        publish_now();
        return taken;
    }

    // Makes everything written so far visible to the app, with the attempt count. Cheap when there is nothing new.
    void publish_now()
    {
        if (head_ != pubHead_) {
            ring_fence(); r->head = pubHead_ = head_;
            // a resting reader asked to be woken once this ring reaches wakeAt. Costs one read of the app's line per publish;
            // the event is set once per rest (the flag is cleared first). Without a full fence, a rest that begins just after this check
            // is seen at the next publish (16 to 64 messages later); a reader whose ring stops filling wakes by its own timer.
            if (wake && r->sleeping && static_cast<int32_t>(head_ - r->wakeAt) >= 0) { r->sleeping = 0; SetEvent(wake); }
            if (deferredState_ != pubDeferredState_) r->deferredState = pubDeferredState_ = deferredState_;
        }
        if (attempts_ != pubAttempts_) r->attempts = pubAttempts_ = attempts_;
    }
    HANDLE wake = nullptr;   // the app's wake event (null: never set, as with an older bridge)
    HANDLE roomEvent = nullptr;   // the app's room event for this slot (null: an older app; Wait spins as before)
    uint32_t roomSleeps = 0;      // waits that slept on the room event (read by tests)
    // True while messages were written (or counted) but not yet published.
    bool has_unpublished() const { return head_ != pubHead_ || attempts_ != pubAttempts_; }

private:
    // send_short without publishing (see send_shorts).
    // always inlined. The waiting rules made it a little longer, and the compiler then stopped putting it
    // into send_shorts' loop (a call per message, the producer's fields reloaded each time): the bridge alone raised the flood's max lag
    // by about 30 to 100 ms (measured one change at a time, quiet7-1128.md).
    __forceinline int short_body(uint32_t msg, uint64_t ts, bool allowRefuse)
    {
        ++attempts_;   // kept in the producer and only stored when published (no read-modify-write of shared memory)
        msg &= 0x00FFFFFFu;
        // an events Drop choice (and nothing still waiting from a notes rule): the message is written if the ring has room
        // and dropped if not, whatever it is; no record of notes or state (the cheapest path, and what the user chose).
        if (c && rule_is_events(c->dropRule) && !anyPending_) {
            light_ = true;
            if ((msg & 0xF0u) >= 0xB0u) remember(msg);   //
            if (head_ - tail_ < kRingEntries || light_room()) { write(ts, msg, kShort); return kOk; }
            if (is_note_on(msg)) r->droppedNoteOn++;
            else r->droppedFull++;
            return kDropped;
        }
        if (light_) leave_light();
        // Waiting note-offs and state first. While any still waits the ring counts as full for this message too: the
        // reader can free room between the two looks, and a message written then would overtake them (an older waiting value of the same
        // controller would then replace a newer one); it also saves the second look at the shared tail while the ring is full.
        const bool full = anyPending_ && !flush_pending(ts);
        if (is_note_off(msg)) {
            const uint32_t ch = msg & 0x0Fu, note = (msg >> 8) & 0x7Fu;
            // Skipped only when its note-on was refused AND the key is not sounding at all; a key still sounding (an earlier note-on was
            // written) always gets its note-off, so a note struck again during a flood cannot be left stuck.
            if (!test(sounding_, ch, note) && test(refusedOn_, ch, note)) { clear(refusedOn_, ch, note); r->skippedNoteOff++; return kOk; }
            if (anyPending_ && test(pendingOff_, ch, note)) return kOk;   // already waiting
            clear(sounding_, ch, note);
            if (full || !room(1, false)) {
                set(pendingOff_, ch, note); anyPending_ = true; r->deferredNoteOff++;
                return kOk;
            }
            write(ts, msg, kShort);
            return kOk;
        }
        const bool on = is_note_on(msg);
        if (!on) remember(msg);   // a dropped or waiting value too (it is what the program asked for)
        if (full || !room(1, on)) {
            if (on && !test(sounding_, msg & 0x0Fu, (msg >> 8) & 0x7Fu)) set(refusedOn_, msg & 0x0Fu, (msg >> 8) & 0x7Fu);
            if (allowRefuse && policy == kBusy) { r->refused++; return kRefused; }
            if (!on && defer_state(msg)) return kOk;   // channel state waits for room (latest value), like a note-off
            if (on) r->droppedNoteOn++;
            else r->droppedFull++;
            return kDropped;
        }
        if (on) {
            const uint32_t ch = msg & 0x0Fu, note = (msg >> 8) & 0x7Fu;
            clear(refusedOn_, ch, note);   // a fresh note-on that sounds: its note-off must go through
            set(sounding_, ch, note);
        }
        write(ts, msg, kShort);
        return kOk;
    }

public:
    // A whole SysEx message (F0 ... F7) as one atomic record, or nothing.
    int send_sysex(const uint8_t* bytes, uint32_t length, uint64_t ts, bool allowRefuse)
    {
        ++attempts_;
        remember_sysex(bytes, length);   //
        publish_now();   // the messages before it and the attempt count (only stored: no read-modify-write of shared memory)
        if (length == 0 || length > kMaxSysExBytes) { r->droppedSysEx++; return kTooLong; }
        const bool full = anyPending_ && !flush_pending(ts);   // as in short_body: nothing overtakes what still waits
        const uint32_t n = 1 + (length + 15) / 16;
        if (full || !room(n, false)) {
            if (allowRefuse && policy == kBusy) { r->refused++; return kRefused; }
            r->droppedSysEx++;
            return kDropped;
        }
        Entry& h = r->ring[head_ & (kRingEntries - 1)];
        h.ts = ts; h.msg = length; h.kind = kSysEx;
        for (uint32_t i = 0; i < n - 1; ++i) {
            Entry& d = r->ring[(head_ + 1 + i) & (kRingEntries - 1)];
            const uint32_t off = i * 16, take = length - off < 16 ? length - off : 16;
            memset(&d, 0, sizeof d);
            memcpy(&d, bytes + off, take);
        }
        publish(n);
        return kOk;
    }

    // The program asked for a reset: the app releases this program's notes. Never refused and never lost: with a full ring it waits here,
    // like a note-off, and is written before anything else once there is room (it used to be dropped, so a program stopped
    // while the synth was behind could leave its notes sounding for good). What waited before it is not needed any more.
    int send_reset(uint64_t ts)
    {
        ++attempts_;
        if (parked_) take_back();   //
        remember_reset();   //
        publish_now();   // the messages before it and the attempt count
        memset(refusedOn_, 0, sizeof refusedOn_);
        memset(sounding_, 0, sizeof sounding_);
        unsure_ = false;
        memset(pendingOff_, 0, sizeof pendingOff_);
        r->droppedFull += clear_state();   // channel state still waiting was sent before the reset: lost, as before
        anyPending_ = false;
        pendingReset_ = false;
        if (!room(1, false)) { pendingReset_ = anyPending_ = true; return kOk; }
        write(ts, 0, kReset);
        publish_now();
        return kOk;
    }

    // what the program last set on each channel (instrument and bank, controllers, bend and its range, channel pressure), kept
    // for as long as its stream is open. A synth app that starts late, or ends in the middle of a song and comes back, knows nothing of it:
    // the song went on with the wrong instruments and volumes. replay() sends it again when the program is connected (Connection::ensure).
    // In this program's own memory only: nothing in the shared memory changed, so any older app takes it (ordinary messages). Not kept:
    // notes, key pressure, System Exclusive, NRPNs and tunings. Costs a note one comparison, and that only under an events Drop choice.
    void remember(uint32_t msg)
    {
        const uint32_t st = msg & 0xF0u, ch = msg & 0x0Fu, d1 = (msg >> 8) & 0x7Fu;
        const uint8_t d2 = static_cast<uint8_t>((msg >> 16) & 0x7Fu);
        Memory& m = st_->mem;
        if (st == 0xE0u) { m.bend[ch] = static_cast<uint16_t>(d1 | (static_cast<uint32_t>(d2) << 7)); m.seen[ch] |= kStBend; }
        else if (st == 0xC0u) { m.prog[ch] = static_cast<uint8_t>(d1); m.seen[ch] = static_cast<uint8_t>((m.seen[ch] | kStProg) & ~kStBankAfterProg); }
        else if (st == 0xD0u) { m.press[ch] = static_cast<uint8_t>(d1); m.seen[ch] |= kStPress; }
        else if (st == 0xB0u) {
            if (d1 == 121) {   // reset all controllers (RP-015's list, as defer_state)
                clear(m.cc, ch, 1); clear(m.cc, ch, 11);
                for (uint32_t n = 64; n <= 67; ++n) clear(m.cc, ch, n);
                m.seen[ch] = static_cast<uint8_t>(m.seen[ch] & ~(kStPress | kStBend));
                clear(m.cc, ch, 100); clear(m.cc, ch, 101);
            } else if (d1 == 6) {   // data entry: only the pitch-bend range (RPN 0) is kept
                if (test(m.cc, ch, 100) && test(m.cc, ch, 101) && !m.val[ch][100] && !m.val[ch][101]) { m.range[ch] = d2; m.seen[ch] |= kStRange; }
            } else if (d1 == 98 || d1 == 99) { clear(m.cc, ch, 100); clear(m.cc, ch, 101); }   // an NRPN: data entry is not the bend range now
            else if (d1 < 120 && d1 != 38 && d1 != 96 && d1 != 97) {
                m.val[ch][d1] = d2; set(m.cc, ch, d1);
                if ((d1 == 0 || d1 == 32) && (m.seen[ch] & kStProg)) m.seen[ch] |= kStBankAfterProg;
            }
        }
    }
    void remember_reset() { st_->mem.sxCount = 0; for (uint32_t ch = 0; ch < 16; ++ch) clear(st_->mem.cc, ch, 64); }   // the app lets the sustain pedals up
    void remember_sysex(const uint8_t* b, uint32_t n)   // a reset may come in several buffers
    {
        for (uint32_t i = 0; i < n; ++i) {
            const uint8_t v = b[i];
            Memory& m = st_->mem;
            if (v >= 0xF8) continue;   // real-time bytes are allowed anywhere
            if (v == 0xF0) { m.sx[0] = v; m.sxCount = 1; continue; }
            if (!m.sxCount) continue;
            if ((v >= 0x80 && v != 0xF7) || m.sxCount == sizeof m.sx) { m.sxCount = 0; continue; }   // broken off, or longer than any reset
            m.sx[m.sxCount++] = v;
            if (v == 0xF7) { const uint32_t whole = m.sxCount; m.sxCount = 0; note_reset(m.sx, whole); }
        }
    }
    void note_reset(const uint8_t* b, uint32_t n)   // a GM, GS or XG reset sets every channel back
    {
        if (n < 6 || b[0] != 0xF0) return;
        const bool gm = n == 6 && b[1] == 0x7E && b[3] == 0x09 && b[4] >= 1 && b[4] <= 3;
        const bool gs = n == 11 && b[1] == 0x41 && b[3] == 0x42 && b[4] == 0x12 && (b[5] == 0x40 || b[5] == 0) && b[6] == 0 && b[7] == 0x7F;
        const bool xg = n == 9 && b[1] == 0x43 && b[3] == 0x4C && b[4] == 0 && b[5] == 0 && b[6] == 0x7E;
        if (gm || gs || xg) forget();
    }
    void forget() { st_->mem = Memory(); }   // the stream was opened or closed: a new song starts clean
    // Right after attach(), so the ring is empty and there is always room (at most about 130 messages a channel).
    void replay(uint64_t ts)
    {
        const Memory& m = st_->mem;
        if (head_ - tail_ > kRingEntries / 2) return;
        for (uint32_t ch = 0; ch < 16; ++ch) {
            const auto cc = [&](uint32_t n, uint32_t v) { write(ts, 0xB0u | ch | (n << 8) | (v << 16), kShort); };
            const auto prog = [&] { if (m.seen[ch] & kStProg) write(ts, 0xC0u | ch | (static_cast<uint32_t>(m.prog[ch]) << 8), kShort); };
            if (m.seen[ch] & kStRange) {
                cc(101, 0); cc(100, 0); cc(6, m.range[ch]);
                if (!test(m.cc, ch, 100)) cc(100, 127);
                if (!test(m.cc, ch, 101)) cc(101, 127);
            }
            if (m.seen[ch] & kStBankAfterProg) prog();
            if (test(m.cc, ch, 0)) cc(0, m.val[ch][0]);
            if (test(m.cc, ch, 32)) cc(32, m.val[ch][32]);
            if (!(m.seen[ch] & kStBankAfterProg)) prog();
            for (uint32_t n = 1; n < 120; ++n) if (n != 32 && test(m.cc, ch, n)) cc(n, m.val[ch][n]);
            if (m.seen[ch] & kStPress) write(ts, 0xD0u | ch | (static_cast<uint32_t>(m.press[ch]) << 8), kShort);
            if (m.seen[ch] & kStBend) write(ts, 0xE0u | ch | (static_cast<uint32_t>(m.bend[ch] & 0x7Fu) << 8) | (static_cast<uint32_t>(m.bend[ch] >> 7) << 16), kShort);
        }
        publish_now();
    }
    // The keys sounding now and the channels with the sustain pedal down (the driver: which of two opens owns them).
    // False: which keys is not known: no record is kept (an events Drop choice), or none was until a moment ago (leave_light).
    bool sounding_now(uint32_t (&keys)[16][4], uint16_t& pedals) const
    {
        const bool known = !light_ && !unsure_;
        if (known) memcpy(keys, sounding_, sizeof keys); else memset(keys, 0, sizeof keys);
        pedals = 0;
        for (uint32_t ch = 0; ch < 16; ++ch) if (test(st_->mem.cc, ch, 64) && st_->mem.val[ch][64] >= 64) pedals |= static_cast<uint16_t>(1u << ch);
        return known;
    }
    // lets these keys and sustain pedals go (the driver: the stop of one of two opens). Like send_reset never dropped and never
    // waiting here, whatever the "When full" choice: what finds no room is written first once there is some.
    void release(const uint32_t (&keys)[16][4], uint16_t pedals, uint64_t ts)
    {
        if (parked_) take_back();
        for (uint32_t ch = 0; ch < 16; ++ch) {
            for (uint32_t k = 0; k < 128; ++k) {
                if (!test(keys, ch, k)) continue;
                ++attempts_;
                clear(sounding_, ch, k);
                if (!anyPending_ && (head_ - tail_ < kRingEntries || light_room())) { write(ts, 0x80u | ch | (k << 8), kShort); continue; }
                if (!test(pendingOff_, ch, k)) { set(pendingOff_, ch, k); r->deferredNoteOff++; }
                anyPending_ = true;
            }
            if (!((pedals >> ch) & 1)) continue;
            const uint32_t up = 0xB0u | ch | (64u << 8);
            ++attempts_;
            remember(up);
            if (!anyPending_ && (head_ - tail_ < kRingEntries || light_room())) write(ts, up, kShort);
            else defer_state(up);
        }
        publish_now();
    }

    bool stalled() const { return stalled_; }
    bool has_waiting_noteoffs() const { return anyPending_; }
    uint64_t deferred_state() const { return deferredState_; }   // including the part not yet shown to the app
    // Sends the note-offs that had to wait for room, without ever waiting itself. True when none are left. The bridge calls this from a
    // small helper thread while note-offs are waiting, so a program that has gone quiet does not leave notes sounding.
    bool flush_deferred(uint64_t ts)
    {
        if (!anyPending_) return true;
        noWait_ = true;
        const bool done = flush_pending(ts);
        noWait_ = false;
        publish_now();
        return done;
    }
    // leaves what waits with the app (Ring::park; called when the app seems to be gone and no thread will offer it again). The
    // record here stays until take_back() has found out who has it.
    void park()
    {
        publish_now();
        if (!anyPending_ || parked_ || r->parkRoom < kParkMax) return;
        uint32_t n = 0;
        const auto put = [&](uint32_t msg) { if (n < kParkMax) r->park[n++] = msg; };
        if (pendingReset_) put(0);
        for (uint32_t ch = 0; ch < 16; ++ch)
            for (uint32_t k = 0; k < 128; ++k) if (test(pendingOff_, ch, k)) put(0x80u | ch | (k << 8));
        for (uint32_t ch = 0; anyState_ && ch < 16; ++ch) {   // the order of flush_state
            const uint8_t st = st_->stPend[ch];
            const auto cc = [&](uint32_t k) { if (test(st_->ccPend, ch, k)) put(0xB0u | ch | (k << 8) | (static_cast<uint32_t>(st_->ccVal[ch][k]) << 16)); };
            const auto prog = [&] { if (st & kStProg) put(0xC0u | ch | (static_cast<uint32_t>(st_->prog[ch]) << 8)); };
            for (uint32_t k = 120; k < 128; ++k) cc(k);
            if (st & kStBankAfterProg) prog();
            cc(0); cc(32);
            if (!(st & kStBankAfterProg)) prog();
            for (uint32_t k = 1; k < 120; ++k) if (k != 32) cc(k);
            if (st & kStPress) put(0xD0u | ch | (static_cast<uint32_t>(st_->press[ch]) << 8));
            if (st & kStBend) put(0xE0u | ch | (static_cast<uint32_t>(st_->bend[ch] & 0x7Fu) << 8) | (static_cast<uint32_t>(st_->bend[ch] >> 7) << 16));
        }
        r->parkCount = n;
        if (++parkSeq_ == 0) parkSeq_ = 1;
        parked_ = true;
        InterlockedExchange(&r->parkSeq, static_cast<LONG>(parkSeq_));
    }
    uint32_t used() const { return head_ - tail_; }
    // changes with every message offered (low half of the attempt count, read without the lock by the bridge's helper
    // thread to see whether the program is still sending).
    uint32_t activity() const { return *reinterpret_cast<const volatile uint32_t*>(&attempts_); }

private:
    static bool test(const uint32_t (&m)[16][4], uint32_t ch, uint32_t n) { return (m[ch][n >> 5] >> (n & 31)) & 1u; }
    static void set(uint32_t (&m)[16][4], uint32_t ch, uint32_t n) { m[ch][n >> 5] |= 1u << (n & 31); }
    static void clear(uint32_t (&m)[16][4], uint32_t ch, uint32_t n) { m[ch][n >> 5] &= ~(1u << (n & 31)); }

    void write(uint64_t ts, uint32_t msg, uint32_t kind)
    {
        Entry& e = r->ring[head_ & (kRingEntries - 1)];
        e.ts = ts; e.msg = msg; e.kind = kind;
        ++head_;   // published by publish_now (the caller decides when)
    }
    void publish(uint32_t n)
    {
        head_ += n;
        publish_now();
    }

    // signed difference. The app can write a newer beat between the caller reading the clock and this read of the beat; the
    // unsigned difference then wrapped to about 4 billion and a live app counted as dead (one refused message in a Wait send, at random).
    bool app_alive(DWORD now) const { return c && c->instance != 0 && static_cast<LONG>(now - c->beatTick) < static_cast<LONG>(kDeadAppMs); }

    // Room for n entries. Note-ons (isNoteOn) may not use the reserve. Only when the ring is full does the producer look at the policy
    // again (the app's setting can change while the program runs), so the normal path reads nothing but its own ring.
    // Wait: hold the caller (at most waitMs per call) while the app's heartbeat moves. Drop and Busy: never wait.
    bool room(uint32_t n, bool isNoteOn)
    {
        const uint32_t limit = isNoteOn ? kRingEntries - kReserve : kRingEntries;
        if (head_ - tail_ + n <= limit) { if (stalled_) { stalled_ = false; r->stalled = 0; } return true; }
        publish_now();   // the app can only make room for what it has been shown
        tail_ = r->tail;
        ring_fence();
        if (head_ - tail_ + n <= limit) { if (stalled_) { stalled_ = false; r->stalled = 0; } return true; }
        if (c) { policy = c->policy; waitMs = c->waitMs; }
        if (policy != kWait || stalled_ || noWait_) return false;
        // Wait policy: a note-on may use the reserve too, like everything else.
        const uint64_t q0 = qpc_now();
        if (!freq_) freq_ = qpc_freq();
        const uint64_t limitTicks = static_cast<uint64_t>(waitMs) * freq_ / 1000;
        bool got = false;
        for (uint32_t spins = 1;; ++spins) {
            // after a short spin (room that comes back within microseconds), a client whose app has a room event sleeps
            // on it instead of spinning: the app gives room back in steps of 4096 entries (about a millisecond at a synth's pace), and a
            // spinning program only took a processor away from the synth that makes the room. It asks for kReserve entries more than
            // this message needs, so it wakes about once per step instead of once per message. A missed or late set costs at most the
            // slice: after every wake the loop looks at the tail, the time limit and the heartbeat again.
            if (roomEvent && spins > 64) {
                const uint64_t spent = qpc_now() - q0;
                if (spent >= limitTicks || !app_alive(GetTickCount())) { stalled_ = true; r->stalled = 1; break; }
                uint64_t leftMs = (limitTicks - spent) * 1000 / freq_ + 1;
                if (leftMs > 50) leftMs = 50;   // the heartbeat is looked at again at least every 50 ms
                r->roomAt = head_ + n - kRingEntries + kReserve;
                InterlockedExchange(reinterpret_cast<volatile LONG*>(&r->roomWait), 1);   // full fence: the tail below is read after the request
                tail_ = r->tail;
                if (head_ - tail_ + n > kRingEntries) { ++roomSleeps; WaitForSingleObject(roomEvent, static_cast<DWORD>(leftMs)); }
                r->roomWait = 0;
            } else {
                YieldProcessor();
                if ((spins & 255) == 0) SwitchToThread();
            }
            tail_ = r->tail;
            ring_fence();
            if (head_ - tail_ + n <= kRingEntries) { got = true; break; }
            if (qpc_now() - q0 >= limitTicks || !app_alive(GetTickCount())) { stalled_ = true; r->stalled = 1; break; }
        }
        r->waitedCalls++;
        r->waitedUs += (qpc_now() - q0) * 1000000u / freq_;
        return got;
    }

    // the channel state that waits for room. When the ring is completely full (the reserve too), a controller, program
    // change, channel pressure or pitch bend used to be dropped (counted), so a channel could keep a wrong instrument or volume, and a lost
    // "sustain up" left its notes sounding. Now the latest value of each waits here and is sent, after the waiting note-offs, as soon as
    // there is room again, before any later message (anything later finds the ring full as well, so it cannot overtake). A value replaced
    // by a newer one while waiting never sounds and is counted in droppedFull. Not kept: RPN/NRPN numbers and data entry (CC 6, 38, 96-101,
    // whose meaning depends on their order) and key pressure: dropped and counted as before.
    // Sending order per channel: channel-mode messages (CC 120-127, so "reset all controllers" goes before the values set after it), bank
    // select and program change in the order they came, the other controllers, channel pressure, pitch bend. "Reset all controllers"
    // arriving while values wait replaces the waiting values it resets (modulation, expression, the pedals, channel pressure, pitch bend).
    enum : uint8_t { kStProg = 1, kStPress = 2, kStBend = 4, kStBankAfterProg = 8, kStRange = 16 /* Memory only */ };
    static bool keeps_order(uint32_t n) { return n == 6 || n == 38 || (n >= 96 && n <= 101); }
    uint64_t clear_state()   // returns how many values were waiting
    {
        uint64_t n = 0;
        for (uint32_t ch = 0; ch < 16; ++ch) {
            for (uint32_t w = 0; w < 4; ++w) { n += static_cast<uint64_t>(__popcnt(st_->ccPend[ch][w])); st_->ccPend[ch][w] = 0; }
            n += ((st_->stPend[ch] & kStProg) ? 1u : 0u) + ((st_->stPend[ch] & kStPress) ? 1u : 0u) + ((st_->stPend[ch] & kStBend) ? 1u : 0u);
            st_->stPend[ch] = 0;
        }
        anyState_ = false;
        return n;
    }
    void drop_cc(uint32_t ch, uint32_t n) { if (test(st_->ccPend, ch, n)) { clear(st_->ccPend, ch, n); r->droppedFull++; } }
    __declspec(noinline) bool defer_state(uint32_t msg)   // rare path, kept out of short_body
    {
        const uint32_t st = msg & 0xF0u, ch = msg & 0x0Fu, d1 = (msg >> 8) & 0x7Fu, d2 = (msg >> 16) & 0x7Fu;
        if (st == 0xB0u) {
            if (keeps_order(d1)) return false;
            if (d1 == 121) {   // reset all controllers: the waiting values it resets are replaced (RP-015's list)
                drop_cc(ch, 1); drop_cc(ch, 11);
                for (uint32_t n = 64; n <= 67; ++n) drop_cc(ch, n);
                if (st_->stPend[ch] & kStPress) { st_->stPend[ch] = static_cast<uint8_t>(st_->stPend[ch] & ~kStPress); r->droppedFull++; }
                if (st_->stPend[ch] & kStBend) { st_->stPend[ch] = static_cast<uint8_t>(st_->stPend[ch] & ~kStBend); r->droppedFull++; }
            }
            if (test(st_->ccPend, ch, d1)) r->droppedFull++;   // the older waiting value never sounds
            set(st_->ccPend, ch, d1);
            st_->ccVal[ch][d1] = static_cast<uint8_t>(d2);
            if ((d1 == 0 || d1 == 32) && (st_->stPend[ch] & kStProg)) st_->stPend[ch] |= kStBankAfterProg;
        } else if (st == 0xC0u) {
            if (st_->stPend[ch] & kStProg) r->droppedFull++;
            st_->stPend[ch] = static_cast<uint8_t>((st_->stPend[ch] | kStProg) & ~kStBankAfterProg);
            st_->prog[ch] = static_cast<uint8_t>(d1);
        } else if (st == 0xD0u) {
            if (st_->stPend[ch] & kStPress) r->droppedFull++;
            st_->stPend[ch] |= kStPress;
            st_->press[ch] = static_cast<uint8_t>(d1);
        } else if (st == 0xE0u) {
            if (st_->stPend[ch] & kStBend) r->droppedFull++;
            st_->stPend[ch] |= kStBend;
            st_->bend[ch] = static_cast<uint16_t>(d1 | (d2 << 7));
        } else {
            return false;
        }
        ++deferredState_;   // shown to the app at the next publish that moves the head (no write to the app-read line 0 while full)
        anyState_ = anyPending_ = true;
        return true;
    }
    // Writes one waiting controller (false: no room; it keeps waiting).
    bool flush_cc(uint64_t ts, uint32_t ch, uint32_t n)
    {
        if (!test(st_->ccPend, ch, n)) return true;
        if (!room(1, false)) return false;
        write(ts, 0xB0u | ch | (n << 8) | (static_cast<uint32_t>(st_->ccVal[ch][n]) << 16), kShort);
        clear(st_->ccPend, ch, n);
        return true;
    }
    // writes the waiting controllers of one word of st_->ccPend (32 controller numbers) that are in `mask`, lowest number
    // first, by bit-scan: the cost follows what waits, not the 128 numbers (false: no room; the rest keeps waiting).
    bool flush_ccword(uint64_t ts, uint32_t ch, uint32_t w, uint32_t mask)
    {
        for (uint32_t m; (m = st_->ccPend[ch][w] & mask) != 0;) {
            unsigned long bit;
            _BitScanForward(&bit, m);
            if (!room(1, false)) return false;
            const uint32_t n = w * 32 + bit;
            write(ts, 0xB0u | ch | (n << 8) | (static_cast<uint32_t>(st_->ccVal[ch][n]) << 16), kShort);
            st_->ccPend[ch][w] &= ~(1u << bit);
        }
        return true;
    }
    bool flush_prog(uint64_t ts, uint32_t ch)
    {
        if (!(st_->stPend[ch] & kStProg)) return true;
        if (!room(1, false)) return false;
        write(ts, 0xC0u | ch | (static_cast<uint32_t>(st_->prog[ch]) << 8), kShort);
        st_->stPend[ch] = static_cast<uint8_t>(st_->stPend[ch] & ~kStProg);
        return true;
    }
    bool flush_state(uint64_t ts)
    {
        for (uint32_t ch = 0; ch < 16; ++ch) {
            if (!st_->stPend[ch] && !(st_->ccPend[ch][0] | st_->ccPend[ch][1] | st_->ccPend[ch][2] | st_->ccPend[ch][3])) continue;
            if (!flush_ccword(ts, ch, 3, 0xFF000000u)) return false;   // CC 120-127
            if (st_->stPend[ch] & kStBankAfterProg) {
                if (!flush_prog(ts, ch) || !flush_cc(ts, ch, 0) || !flush_cc(ts, ch, 32)) return false;
            } else if (!flush_cc(ts, ch, 0) || !flush_cc(ts, ch, 32) || !flush_prog(ts, ch)) {
                return false;
            }
            st_->stPend[ch] = static_cast<uint8_t>(st_->stPend[ch] & ~kStBankAfterProg);
            // the other controllers in number order (0-119 without bank select 0 and 32)
            if (!flush_ccword(ts, ch, 0, ~1u) || !flush_ccword(ts, ch, 1, ~1u) || !flush_ccword(ts, ch, 2, ~0u) ||
                !flush_ccword(ts, ch, 3, 0x00FFFFFFu))
                return false;
            if (st_->stPend[ch] & kStPress) {
                if (!room(1, false)) return false;
                write(ts, 0xD0u | ch | (static_cast<uint32_t>(st_->press[ch]) << 8), kShort);
                st_->stPend[ch] = static_cast<uint8_t>(st_->stPend[ch] & ~kStPress);
            }
            if (st_->stPend[ch] & kStBend) {
                if (!room(1, false)) return false;
                write(ts, 0xE0u | ch | (static_cast<uint32_t>(st_->bend[ch] & 0x7Fu) << 8) | (static_cast<uint32_t>(st_->bend[ch] >> 7) << 16), kShort);
                st_->stPend[ch] = static_cast<uint8_t>(st_->stPend[ch] & ~kStBend);
            }
        }
        anyState_ = false;
        return true;
    }

    // before anything new is written: what waits is ours again, or the app has it already (it then plays it before what comes now).
    void take_back()
    {
        parked_ = false;
        if (InterlockedExchange(&r->parkSeq, 0) != 0) return;
        memset(pendingOff_, 0, sizeof pendingOff_);
        clear_state();
        anyPending_ = pendingReset_ = false;
    }

    __declspec(noinline) bool flush_pending(uint64_t ts)   // only while something waits; kept out of short_body
    {
        if (parked_) { take_back(); if (!anyPending_) return true; }
        if (!room(1, false)) return false;   // a full ring costs one look, not a walk over every key and channel
        if (pendingReset_) { write(ts, 0, kReset); pendingReset_ = false; }   // the program's reset, before what came after it
        for (uint32_t ch = 0; ch < 16; ++ch)
            for (uint32_t w = 0; w < 4; ++w)
                while (pendingOff_[ch][w]) {
                    unsigned long bit;
                    _BitScanForward(&bit, pendingOff_[ch][w]);
                    if (!room(1, false)) return false;
                    write(ts, 0x80u | ch | ((w * 32 + bit) << 8), kShort);
                    pendingOff_[ch][w] &= ~(1u << bit);
                }
        if (anyState_ && !flush_state(ts)) return false;   // then the waiting channel state (see defer_state)
        anyPending_ = false;
        return true;
    }

    uint32_t head_ = 0, tail_ = 0;
    uint32_t pubHead_ = 0;           // the head the app has been shown (r->head)
    uint64_t attempts_ = 0, freq_ = 0;
    uint64_t pubAttempts_ = 0;       // the attempt count the app has been shown (r->attempts)
    uint64_t deferredState_ = 0, pubDeferredState_ = 0;   // r->deferredState kept here, stored when the head moves
    uint64_t runTs_ = 0;             // (fix 2): the last stamp of the current run and the run's length (send_short_lazy)
    uint32_t run_ = 0;
    static const uint32_t kRunGapUs = 4;   // stamps at most this far apart continue a run
    uint64_t runGap_ = 0;            // kRunGapUs in performance-counter ticks (looked up at the first one-message send)
    bool noWait_ = false;
    bool stalled_ = false;
    bool light_ = false;             // the last message went the events path (no record of notes kept)
    bool unsure_ = false;            // sounding_ is a guess (leave_light) until the next reset
    // room for one entry in the whole ring (the events path has no reserve and never waits).
    __declspec(noinline) bool light_room()
    {
        publish_now();   // the app can only make room for what it has been shown
        tail_ = r->tail;
        ring_fence();
        if (head_ - tail_ < kRingEntries) { if (stalled_) { stalled_ = false; r->stalled = 0; } return true; }
        return false;
    }
    // back from the events path to a rule that keeps notes whole. Which keys sound is not known (nothing was recorded), so
    // every key counts as sounding: a refused note-on then never makes its note-off skipped (an extra note-off is harmless, a skipped one
    // could leave a note stuck); each key's record is right again after its next note-off.
    __declspec(noinline) void leave_light()
    {
        light_ = false;
        unsure_ = true;
        memset(sounding_, 0xFF, sizeof sounding_);
        memset(refusedOn_, 0, sizeof refusedOn_);
    }
    bool anyPending_ = false;
    bool pendingReset_ = false;   // a reset that found the ring full (send_reset)
    bool parked_ = false;         // what waits was left in Ring::park (park)
    uint32_t parkSeq_ = 0;
    uint32_t refusedOn_[16][4];
    uint32_t sounding_[16][4];   // keys whose note-on was written and whose note-off was not yet written or deferred
    uint32_t pendingOff_[16][4];
    // channel state waiting for room (defer_state)
    bool anyState_ = false;
    // the waiting state lives in its own block, allocated once with the producer, so the producer keeps its base
    // size and the fields after it (in Client) their base offsets; only the rare waiting paths reach it
    struct Memory {   // remember()
        uint32_t cc[16][4] = {};
        uint8_t val[16][128] = {};
        uint8_t seen[16] = {}, prog[16] = {}, press[16] = {}, range[16] = {};
        uint16_t bend[16] = {};
        uint8_t sx[12] = {}, sxCount = 0;   // the beginning of a System Exclusive message sent in parts
    };
    struct WaitState {
        Memory mem;
        uint32_t ccPend[16][4] = {};
        uint8_t ccVal[16][128] = {};
        uint8_t stPend[16] = {}, prog[16] = {}, press[16] = {};
        uint16_t bend[16] = {};
    };
    std::unique_ptr<WaitState> st_ = std::make_unique<WaitState>();
};

} // namespace mbsynth
