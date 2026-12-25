// (draft, step 1 of the shared MIDI In engine; project decision): with "Live notes skip the song's
// queue" switched off, MIDI In notes are meant to enter the song's own engine (same queue, rate model, output and
// Statistics). This header holds the two engine-neutral pieces; the engine and session wiring is a later step (see
// internal design notes for the design and the open items).
//
// SharedLiveFeed: the hand-off from the MIDI In driver threads to the song engine's worker. A driver thread only takes
// one short lock to append (bounded: a full feed refuses, the caller counts the message as lost); it never waits for
// the worker. The worker takes everything waiting at the top of its loop and inserts it into the MergedLiveView. A
// closed feed refuses, so the caller plays the message on its own path (today's live engine); close() returns what was
// still waiting, in order, for that path.
//
// MergedLiveView: the song's events with live events inserted while the song plays, as one event list. Only the song
// engine's worker inserts (between its reads), so its own reads are always consistent. A live event is inserted after
// every event whose (timeline) time is at or before the insertion time, which the worker takes from its transport clock
// at the insertion, so every event it has already taken in (all due earlier) keeps its place; only events not yet due
// move up by one. Positions below the first insertion are the song's own indexes; song_index_at_or_after() gives the
// song's index for any position (for the song's chase and value indexes, and for a restart, which starts a new view).
// Readers on other threads see a consistent list as of some insertion (the count is published after the item).
#pragma once

#include "midibn/engine/engine_types.h"
#include "midibn/event_store.h"
#include "midibn/models/model_base.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace midibn {
namespace engine {

// The track number a live event carries in a merged view (no song track has it), so the engine's dispatch takes a
// live System Exclusive payload from the view (LivePayloadSource) instead of the song's payload store.
static constexpr int32_t kSharedLiveTrack = models::kLiveInputTrack;

class SharedLiveFeed {
public:
    struct Item {
        uint8_t status = 0, data1 = 0, data2 = 0;
        int source = 0;
        std::vector<uint8_t> sysex;   // a whole System Exclusive message (status 0xF0), else empty
    };
    enum class Push { Accepted, Refused, Full };
    static constexpr size_t kCapacity = 8192;

    // The song engine's run that may take from the feed (an abandoned worker of an earlier run can
    // neither take from nor close a later run's feed).
    using Owner = uint64_t;
    // Called by the closing engine with the run's owner. The MIDI In session installs it and closes the feed through
    // close_for() under its own lock, so what was still waiting reaches its own path before any later message (lock
    // order: closer lock -> the session's lock -> this feed's lock; the session calls push() under its own lock).
    using Closer = std::function<void(Owner)>;

    // `release`: a release of a key or pedal whose press this feed accepted; taken even while the run
    // is paused (set_paused_for), so it follows its press in the run's kept queue.
    Push push(Item item, bool release = false)
    {
        std::function<void()> wake;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!open_ || (paused_ && !release)) return Push::Refused;
            if (pending_.size() >= kCapacity) return Push::Full;
            pending_.push_back(std::move(item));
            wake = wake_;
        }
        if (wake) wake();
        return Push::Accepted;
    }
    bool is_open() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return open_;
    }
    // The engine: called after every accepted push (wakes its worker).
    void set_wake(std::function<void()> wake)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wake_ = std::move(wake);
    }
    // The engine's worker, when its run starts to play: the feed accepts from now on, for this run.
    void open_for(Owner owner)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        open_ = true;
        holding_ = false;
        paused_ = false;
        owner_ = owner;
        pending_.clear();
        returned_.clear();
    }
    // The worker of run `owner`: moves everything waiting into `out` (appended, in arrival order).
    void take_for(Owner owner, std::vector<Item>& out)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_ || holding_ || owner != owner_ || pending_.empty()) return;
        if (out.empty()) out.swap(pending_);
        else {
            for (Item& item : pending_) out.push_back(std::move(item));
            pending_.clear();
        }
    }
    // Refuses from now on when run `owner` is the open one; `leftovers` gets what had not been taken, in order. False
    // (nothing changed) when the feed is closed or belongs to another run.
    bool close_for(Owner owner, std::vector<Item>& leftovers)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_ || holding_ || owner != owner_) return false;
        open_ = false;
        paused_ = false;
        for (Item& item : pending_) leftovers.push_back(std::move(item));
        pending_.clear();
        return true;
    }
    // a Pause that keeps the run's queue ("Preserve playback queue on Pause and Seek") keeps the run but
    // takes no new keys while paused (they sound at once on MIDI In's own engine); releases of keys this feed took are
    // still taken (push with `release`), so a release never overtakes its press. Resume takes keys again.
    void set_paused_for(Owner owner, bool paused)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (open_ && owner == owner_) paused_ = paused;
    }
    bool is_paused() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return paused_;
    }
    // the worker of run `owner` puts messages it took but could not use back in front of what waits.
    void put_front_for(Owner owner, std::vector<Item>& items)
    {
        if (items.empty()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_ || owner != owner_) return;
        for (Item& item : pending_) items.push_back(std::move(item));
        pending_.swap(items);
        items.clear();
    }
    // (review F1): a control thread ending run `owner` (Stop, Pause, Seek, a restart) holds the feed
    // while it waits for the worker: messages still arrive (in order, behind what waits), nobody takes them and nobody
    // closes the feed, so the run's unsent messages can be handed back first (release_hold) and only then the rest.
    bool hold_for(Owner owner)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_ || owner != owner_) return false;
        holding_ = true;
        return true;
    }
    // Ends the hold; `first` (the run's messages it had taken but not sent, in order) goes ahead of what waits.
    void release_hold(Owner owner, std::vector<Item>& first)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_ || !holding_ || owner != owner_) return;
        holding_ = false;
        if (first.empty()) return;
        for (Item& item : pending_) first.push_back(std::move(item));
        pending_.swap(first);
        first.clear();
    }
    // (review N1): the closer gives back what it cannot play (MIDI In is off, its own engine stopped) but that
    // ends a note the closing run may have sent (releases, in order); the closing engine takes them right after close_run.
    void give_back(std::vector<Item>& items)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Item& item : items) returned_.push_back(std::move(item));
        items.clear();
    }
    void take_given_back(std::vector<Item>& out)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Item& item : returned_) out.push_back(std::move(item));
        returned_.clear();
    }
    size_t pending_count() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return pending_.size();
    }
    void set_closer(Closer closer)
    {
        std::lock_guard<std::mutex> lock(closer_mutex_);
        closer_ = std::move(closer);
    }
    // The engine: ends run `owner`'s sharing, through the closer when one is installed (else what waited is dropped).
    void close_run(Owner owner)
    {
        std::lock_guard<std::mutex> lock(closer_mutex_);
        if (closer_) closer_(owner);
        else {
            std::vector<Item> dropped;
            close_for(owner, dropped);
        }
    }
    // Step 1's names (unit test): run 0.
    void open() { open_for(0); }
    void take(std::vector<Item>& out) { take_for(0, out); }
    void close(std::vector<Item>& leftovers) { close_for(0, leftovers); }

private:
    mutable std::mutex mutex_;
    bool open_ = false;
    bool holding_ = false;   // see hold_for
    bool paused_ = false;    // see set_paused_for
    Owner owner_ = 0;
    std::vector<Item> pending_;
    std::vector<Item> returned_;   // see give_back
    std::function<void()> wake_;
    std::mutex closer_mutex_;
    Closer closer_;
};

class MergedLiveView : public models::EventViewStore, public LivePayloadSource {
public:
    static constexpr int32_t kSegmentItems = 4096;
    static constexpr int32_t kMaxSegments = 256;
    static constexpr int32_t kCapacity = kSegmentItems * kMaxSegments;   // live events per view (one engine run)

    // `song` is the engine's own source of the song, time map included (times are timeline times). It must outlive
    // the view; the song's event count is fixed.
    explicit MergedLiveView(const models::EventSource& song) : song_(song), song_count_(song.count())
    {
        for (auto& s : segments_) s.store(nullptr, std::memory_order_relaxed);
    }
    ~MergedLiveView() override
    {
        for (auto& s : segments_) delete s.load(std::memory_order_relaxed);
    }
    MergedLiveView(const MergedLiveView&) = delete;
    MergedLiveView& operator=(const MergedLiveView&) = delete;

    int32_t count() const override { return song_count_ + epoch_live_count(); }
    int32_t live_count() const { return live_.load(std::memory_order_acquire); }   // every live event of the run (live numbers)
    // the live events placed in the view now (since the last begin_epoch).
    int32_t epoch_live_count() const
    {
        const int32_t epoch = epoch_.load(std::memory_order_acquire);   // first: the live count read after it is never below it
        const int32_t live = live_.load(std::memory_order_acquire);
        return live > epoch ? live - epoch : 0;
    }
    // the worker only, at a playback-preserving Seek (the new generation reads the song from the
    // target): the live events placed so far leave the view (their live numbers, and System Exclusive payloads, stay),
    // so the view's positions are the song's indexes again and a later key is placed from the new position.
    void begin_epoch() { epoch_.store(live_.load(std::memory_order_relaxed), std::memory_order_release); }

    int32_t growth_room() const override { return kCapacity; }   //

    models::EventView at(int32_t position) const override
    {
        const int32_t live = live_count();
        int32_t ordinal = -1;
        const int32_t below = rank_below(position, live, ordinal);
        if (ordinal >= 0) return item(ordinal).view;
        int32_t index = position - below;
        if (index >= song_count_) index = song_count_ - 1;   // a reader racing begin_epoch never reads past the song
        if (index < 0) index = 0;
        return song_.at(index);
    }

    // True when `position` holds a live event.
    bool is_live(int32_t position) const
    {
        int32_t ordinal = -1;
        rank_below(position, live_count(), ordinal);
        return ordinal >= 0;
    }

    // The song's index of the event at `position`, or, for a live event, of the first song event after it (the song's
    // count when none follows).
    int32_t song_index_at_or_after(int32_t position) const
    {
        int32_t ordinal = -1;
        return position - rank_below(position, live_count(), ordinal);
    }

    // The worker only. Inserts after every event whose time is at or before `timelineMicros` (and after every earlier
    // live event); returns the position, or -1 when the view is full (the message is lost).
    int32_t insert(int64_t timelineMicros, const SharedLiveFeed::Item& source)
    {
        const int32_t live = live_.load(std::memory_order_relaxed);
        if (live >= kCapacity) return -1;
        const int32_t placed = live - epoch_.load(std::memory_order_relaxed);   // in the view now
        int32_t firstSong = 0;       // the song index right after the last live event
        int64_t micros = timelineMicros;
        int64_t tick = 0;
        if (placed > 0) {
            const Item& last = item(live - 1);
            firstSong = last.position + 1 - placed;
            micros = std::max(micros, last.view.micros);
            tick = last.view.tick;
        }
        // first song index at or after firstSong whose time is later than `micros` (look near the start first)
        int32_t low = firstSong, high = song_count_, probe = firstSong, step = 1;
        while (probe < high) {
            if (song_.micros_at(probe) > micros) { high = probe; break; }
            low = probe + 1;
            if (high - probe <= step) break;
            probe += step;
            step <<= 1;
        }
        while (low < high) {
            const int32_t middle = low + (high - low) / 2;
            if (song_.micros_at(middle) <= micros) low = middle + 1;
            else high = middle;
        }
        if (low > firstSong) tick = song_.at(low - 1).tick;
        const int32_t segmentIndex = live / kSegmentItems;
        Segment* segment = segments_[static_cast<size_t>(segmentIndex)].load(std::memory_order_relaxed);
        if (segment == nullptr) {
            segment = new Segment();
            segments_[static_cast<size_t>(segmentIndex)].store(segment, std::memory_order_release);
        }
        Item& target = segment->items[live % kSegmentItems];
        target.position = low + placed;
        target.view = make_view(tick, micros, source, live);
        if (target.sysex) retired_.push_back(std::move(target.sysex));   // an earlier run's (see reset)
        target.status = source.status; target.data1 = source.data1; target.data2 = source.data2; target.source = source.source;
        if (!source.sysex.empty()) target.sysex.reset(new std::vector<uint8_t>(source.sysex));
        live_.store(live + 1, std::memory_order_release);
        return target.position;
    }

    // The worker is stopped: the next run starts with the song alone. Readers on other threads may still hold an old
    // live number, so the memory stays (an earlier run's SysEx copies are kept until the view goes).
    void reset()
    {
        epoch_.store(0, std::memory_order_release);
        live_.store(0, std::memory_order_release);
    }

    // (review F1): the worker is stopped; appends every live message at `position` or later, in order
    // (the messages a Wait-mode run had taken but not sent).
    void collect_live_from(int32_t position, std::vector<SharedLiveFeed::Item>& out) const
    {
        const int32_t live = live_count();
        for (int32_t i = epoch_.load(std::memory_order_acquire); i < live; ++i) {   // placed ones
            const Item& it = item(i);
            if (it.position < position) continue;
            SharedLiveFeed::Item m;
            m.status = it.status; m.data1 = it.data1; m.data2 = it.data2; m.source = it.source;
            if (it.sysex) m.sysex = *it.sysex;
            out.push_back(std::move(m));
        }
    }

    // LivePayloadSource: `source_index` is the live event's number (its view's source_index).
    void copy_payload(int32_t sourceIndex, uint8_t* destination, size_t length) const override
    {
        if (sourceIndex < 0 || sourceIndex >= live_count()) return;
        const std::vector<uint8_t>* bytes = item(sourceIndex).sysex.get();
        if (bytes != nullptr) std::memcpy(destination, bytes->data(), std::min(length, bytes->size()));
    }

    static models::EventView make_view(int64_t tick, int64_t micros, const SharedLiveFeed::Item& m, int32_t ordinal)
    {
        using models::EventView;
        EventView v;
        if (!m.sysex.empty()) {
            const size_t n = m.sysex.size();
            v = EventView::create(tick, micros, kSharedLiveTrack, EventKind::SystemExclusive, -1, 0xF0, ordinal,
                n > 1 ? m.sysex[1] : 0, n > 2 ? m.sysex[2] : 0, static_cast<int>(std::min<size_t>(n, 3)));
            v.bytes[0] = 0xF0;
            v.data_length = static_cast<int32_t>(n);
        }
        else if (m.status >= 0xF0) {
            const int length = m.status == 0xF2 ? 3 : (m.status == 0xF1 || m.status == 0xF3) ? 2 : 1;
            v = EventView::create(tick, micros, kSharedLiveTrack, EventKind::SystemMessage, -1, m.status, ordinal, m.data1,
                m.data2, length);
        }
        else {
            const unsigned high = m.status & 0xF0u;
            const EventKind kind = high == 0x80 ? EventKind::NoteOff : high == 0x90 ? EventKind::NoteOn
                : high == 0xA0 ? EventKind::PolyphonicAftertouch : high == 0xB0 ? EventKind::ControlChange
                : high == 0xC0 ? EventKind::ProgramChange : high == 0xD0 ? EventKind::ChannelAftertouch : EventKind::PitchBend;
            const int length = (high == 0xC0 || high == 0xD0) ? 2 : 3;
            v = EventView::create(tick, micros, kSharedLiveTrack, kind, m.status & 0x0F, m.status, ordinal, m.data1, m.data2,
                length);
        }
        return v;
    }

private:
    struct Item {
        int32_t position = 0;
        models::EventView view{};
        uint8_t status = 0, data1 = 0, data2 = 0;   // the message as it arrived
        int source = 0;
        std::unique_ptr<std::vector<uint8_t>> sysex;
    };
    struct Segment {
        Item items[kSegmentItems];
    };
    const Item& item(int32_t ordinal) const
    {
        const Segment* s = segments_[static_cast<size_t>(ordinal / kSegmentItems)].load(std::memory_order_acquire);
        return s->items[ordinal % kSegmentItems];
    }
    // The number of live events before `position` among the first `live`; `ordinal` = the live event at `position`, or -1.
    int32_t rank_below(int32_t position, int32_t live, int32_t& ordinal) const
    {
        ordinal = -1;
        const int32_t epoch = std::min(epoch_.load(std::memory_order_acquire), live);   // placed ones only
        if (live == epoch) return 0;
        const int32_t lastPosition = item(live - 1).position;
        if (position > lastPosition) return live - epoch;   // the usual case: past every live event
        if (position == lastPosition) { ordinal = live - 1; return live - 1 - epoch; }
        int32_t low = epoch, high = live - 1;        // first live event at or after `position`
        while (low < high) {
            const int32_t middle = low + (high - low) / 2;
            if (item(middle).position < position) low = middle + 1;
            else high = middle;
        }
        if (item(low).position == position) ordinal = low;
        return low - epoch;
    }

    models::EventSource song_;
    int32_t song_count_ = 0;
    std::array<std::atomic<Segment*>, kMaxSegments> segments_;
    std::atomic<int32_t> live_{ 0 };
    std::atomic<int32_t> epoch_{ 0 };   // live events before this number are no longer placed
    std::vector<std::unique_ptr<std::vector<uint8_t>>> retired_;   // the worker only
};

} // namespace engine
} // namespace midibn
