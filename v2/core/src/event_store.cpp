#include "midibn/event_store.h"

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <utility>

namespace midibn {

const char* event_kind_name(EventKind kind)
{
    switch (kind) {
    case EventKind::NoteOff: return "NoteOff";
    case EventKind::NoteOn: return "NoteOn";
    case EventKind::PolyphonicAftertouch: return "PolyphonicAftertouch";
    case EventKind::ControlChange: return "ControlChange";
    case EventKind::ProgramChange: return "ProgramChange";
    case EventKind::ChannelAftertouch: return "ChannelAftertouch";
    case EventKind::PitchBend: return "PitchBend";
    case EventKind::SystemExclusive: return "SystemExclusive";
    case EventKind::SystemMessage: return "SystemMessage";
    }
    return "Unknown";
}

void RecordSegments::add_segment()
{
    times_.push_back(SegmentTimes());   // (first: if it fails, nothing changed)
    try { segments_.push_back(nullptr); }
    catch (...) {
        times_.pop_back();
        throw;
    }
    if (!spare_.empty()) {   // a consumed segment handed on by the loader's merge
        segments_.back() = spare_.back();
        spare_.pop_back();
        return;
    }
    if (group_left_ == 0) {
        try {
            // A list's first segment gets a block of its own: most tracks of many-track files hold fewer than
            // 2,048 events, and a 1.5 MB block for each of them made such files load about twice as slowly.
            const int size = segments_.size() == 1 ? 1 : kGroupSegments;
            Block block{ std::unique_ptr<RecordGroup[]>(new RecordGroup[static_cast<size_t>(kSegmentGroups) * size]), size };
            blocks_.push_back(std::move(block));
            group_size_ = size;
        }
        catch (...) {
            segments_.pop_back();
            times_.pop_back();
            throw;
        }
        group_left_ = group_size_;
        group_index_ = blocks_.size() - 1;
    }
    segments_.back() = blocks_[group_index_].memory.get() + static_cast<size_t>(group_size_ - group_left_) * kSegmentGroups;
    --group_left_;
}

void RecordSegments::place_wide(int64_t index, int64_t tick, int64_t micros, uint32_t word, uint16_t track)
{
    const size_t segment = static_cast<size_t>(index >> kSegmentShift);
    const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
    SegmentTimes& times = times_[segment];
    RecordGroup* const groups = segments_[segment];
    if (times.wide == nullptr) {
        // The segment's records so far (all before `offset`: a segment is written in order) move to a side table.
        wide_.reserve(wide_.size() + 1);   // (first: if anything fails, nothing changed)
        std::unique_ptr<TimePair[]> table(new TimePair[kSegmentCapacity]);
        for (int i = 0; i < offset; ++i) {
            RecordGroup& group = groups[i >> RecordGroup::kShift];
            const int k = i & (RecordGroup::kSize - 1);
            table[i].tick = times.tick + group.tick_offset[k];
            group.tick_offset[k] = 0;
#if MIDIBN_STORED_MICROS
            table[i].micros = times.micros + group.micros_offset[k];
            group.micros_offset[k] = 0;
#endif
        }
        times.wide = table.get();
        wide_.push_back(std::move(table));
    }
    times.wide[offset].tick = tick;
    RecordGroup& group = groups[offset >> RecordGroup::kShift];
    const int k = offset & (RecordGroup::kSize - 1);
    group.tick_offset[k] = 0;
#if MIDIBN_STORED_MICROS
    times.wide[offset].micros = micros;
    group.micros_offset[k] = 0;
#else
    static_cast<void>(micros);   // (not stored)
#endif
    group.word[k] = word;
    group.track[k] = track;
}

void RecordSegments::set_long_number(int64_t index, int64_t number)
{
    const size_t segment = static_cast<size_t>(index >> kSegmentShift);
    const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
    SegmentTimes& times = times_[segment];
    if (times.long_base < 0) times.long_base = number;
    const int64_t relative = number - times.long_base;
    if (relative < 0 || relative > 0xFFFFFF || number > UINT32_MAX)
        throw std::logic_error("RecordSegments::set_long_number: a segment's long events must be numbered in order");
    uint32_t& word = segments_[segment][offset >> RecordGroup::kShift].word[offset & (RecordGroup::kSize - 1)];
    word = (word & 0xFF) | (static_cast<uint32_t>(relative) << 8);
}

void RecordSegments::trim_last_segment()
{
    if (segments_.empty()) return;
    const int usedInLast = static_cast<int>(count_ & (kSegmentCapacity - 1));
    RecordGroup* const lastStart = segments_.back();
    if (usedInLast != 0 && lastStart != tail_.get()) {
        // Columns of 32 records: the tail is the segment's first groups, the last one partly used.
        const int groups = (usedInLast + RecordGroup::kSize - 1) >> RecordGroup::kShift;
        std::unique_ptr<RecordGroup[]> tail(new RecordGroup[groups]);
        std::memcpy(tail.get(), lastStart, sizeof(RecordGroup) * groups);
        tail_ = std::move(tail);
        segments_.back() = tail_.get();
    }
    if (group_index_ != SIZE_MAX) {
        // Segments of the newest block still in use: those handed out, less the one just moved to the tail.
        RecordGroup* const base = blocks_[group_index_].memory.get();
        size_t used = static_cast<size_t>(group_size_ - group_left_);
        if (usedInLast != 0 && lastStart == base + (used - 1) * kSegmentGroups) --used;
        if (used == 0) {
            blocks_.erase(blocks_.begin() + static_cast<std::ptrdiff_t>(group_index_));
        }
        else if (used < static_cast<size_t>(group_size_)) {
            std::unique_ptr<RecordGroup[]> smaller(new RecordGroup[used * kSegmentGroups]);
            std::memcpy(smaller.get(), base, sizeof(RecordGroup) * used * kSegmentGroups);
            const uintptr_t first = reinterpret_cast<uintptr_t>(base);
            const uintptr_t end = reinterpret_cast<uintptr_t>(base + used * kSegmentGroups);
            for (RecordGroup*& start : segments_) {
                const uintptr_t at = reinterpret_cast<uintptr_t>(start);
                if (at >= first && at < end) start = smaller.get() + (start - base);
            }
            blocks_[group_index_] = Block{ std::move(smaller), static_cast<int>(used) };
        }
        group_index_ = SIZE_MAX;
        group_left_ = 0;
    }
}

void RecordSegments::hand_blocks_to(RecordSegments& owner)
{
    owner.blocks_.reserve(owner.blocks_.size() + blocks_.size());
    for (Block& block : blocks_) owner.blocks_.push_back(std::move(block));
    blocks_.clear();
    group_index_ = SIZE_MAX;
    group_left_ = 0;
}

void RecordSegments::pass_on_segment_of(int64_t index, RecordSegments& owner)
{
    if (index < 0 || index >= count_) return;
    RecordGroup*& start = segments_[static_cast<size_t>(index >> kSegmentShift)];
    if (start == tail_.get()) tail_.reset();
    else if (start != nullptr) owner.spare_.push_back(start);   // room reserved by reserve_reuse: cannot fail
    start = nullptr;
}

int64_t RecordSegments::release_spare()
{
    if (spare_.empty()) return 0;
    const size_t blockCount = blocks_.size();
    const size_t spareCount = spare_.size();
    if (blockCount >= UINT32_MAX) return 0;
    std::vector<std::pair<uintptr_t, uint32_t>> starts;   // each block's start address and number, by address
    std::vector<uint32_t> blockOf;  // per segment of this list: its block (blockCount: none, e.g. the tail)
    std::vector<int32_t> used;      // per block: how many of this list's segments it holds
    std::vector<int32_t> spare;     // per block: how many spare segments it holds
    std::vector<uint8_t> freeing;   // per block: 1 = to be freed
    std::vector<size_t> candidates; // blocks that could be freed
    std::vector<size_t> sources;    // this list's segments (their numbers) in blocks to be freed
    std::vector<RecordGroup*> targets;   // spare segments in blocks that stay
    try {
        starts.reserve(blockCount);
        blockOf.resize(segments_.size());
        used.assign(blockCount, 0);
        spare.assign(blockCount, 0);
        freeing.assign(blockCount, 0);
        candidates.reserve(blockCount);
    }
    catch (const std::bad_alloc&) { return 0; }
    for (size_t b = 0; b < blockCount; ++b)
        starts.emplace_back(reinterpret_cast<uintptr_t>(blocks_[b].memory.get()), static_cast<uint32_t>(b));
    std::sort(starts.begin(), starts.end());
    const uintptr_t segmentBytes = sizeof(RecordGroup) * kSegmentGroups;
    // The block holding the segment at `start` (blockCount: none, e.g. the tail). Neighbouring segments are mostly
    // in the same block, so the last one found is tried first.
    size_t last = blockCount;
    uintptr_t lastFirst = 0;
    uintptr_t lastEnd = 0;
    auto block_of = [&](const RecordGroup* start) {
        const uintptr_t at = reinterpret_cast<uintptr_t>(start);
        if (at >= lastFirst && at < lastEnd) return last;
        std::vector<std::pair<uintptr_t, uint32_t>>::const_iterator it =
            std::upper_bound(starts.cbegin(), starts.cend(), std::make_pair(at, static_cast<uint32_t>(UINT32_MAX)));
        if (it == starts.cbegin()) return blockCount;
        --it;
        const uintptr_t end = it->first + static_cast<uintptr_t>(blocks_[it->second].segments) * segmentBytes;
        if (at >= end) return blockCount;
        last = it->second;
        lastFirst = it->first;
        lastEnd = end;
        return last;
    };
    for (size_t i = 0; i < segments_.size(); ++i) {
        const size_t b = block_of(segments_[i]);
        blockOf[i] = static_cast<uint32_t>(b);
        if (b < blockCount) ++used[b];
    }
    for (RecordGroup* start : spare_) {
        const size_t b = block_of(start);
        if (b == blockCount) return 0;   // (cannot happen: spare segments are carved out of blocks)
        ++spare[b];
    }
    // Blocks all of whose segments are this list's or spare (not the newest block, which trim_last_segment handles),
    // fewest records to move first, while the spare segments of the blocks that stay can take the moved records.
    for (size_t b = 0; b < blockCount; ++b)
        if (b != group_index_ && used[b] + spare[b] == blocks_[b].segments) candidates.push_back(b);
    std::stable_sort(candidates.begin(), candidates.end(), [&](size_t a, size_t b) { return used[a] < used[b]; });
    size_t moving = 0;
    size_t spareFreed = 0;
    for (size_t b : candidates) {
        if (moving + static_cast<size_t>(used[b]) + spareFreed + static_cast<size_t>(spare[b]) > spareCount) continue;
        freeing[b] = 1;
        moving += static_cast<size_t>(used[b]);
        spareFreed += static_cast<size_t>(spare[b]);
    }
    try {
        sources.reserve(moving);
        targets.reserve(spareCount - spareFreed);
    }
    catch (const std::bad_alloc&) { return 0; }
    for (size_t i = 0; i < segments_.size(); ++i)
        if (blockOf[i] < blockCount && freeing[blockOf[i]]) sources.push_back(i);
    for (RecordGroup* start : spare_)
        if (!freeing[block_of(start)]) targets.push_back(start);
    // Nothing can fail from here on.
    for (size_t k = 0; k < sources.size(); ++k) {
        std::memcpy(targets[k], segments_[sources[k]], sizeof(RecordGroup) * kSegmentGroups);
        segments_[sources[k]] = targets[k];
    }
    int64_t freed = 0;
    size_t kept = 0;
    size_t group = SIZE_MAX;
    for (size_t b = 0; b < blockCount; ++b) {
        if (freeing[b]) {
            freed += blocks_[b].segments;
            continue;
        }
        if (b == group_index_) group = kept;
        if (kept != b) blocks_[kept] = std::move(blocks_[b]);
        ++kept;
    }
    blocks_.erase(blocks_.begin() + static_cast<std::ptrdiff_t>(kept), blocks_.end());
    group_index_ = group;
    std::vector<RecordGroup*>().swap(spare_);
    return freed;
}

int64_t EventRecords::lower_bound_micros(int64_t micros) const
{
    int64_t low = 0, high = count();
#if MIDIBN_STORED_MICROS
    while (low < high) {
        const int64_t middle = low + ((high - low) >> 1);
        if (micros_at(middle) < micros) low = middle + 1;
        else high = middle;
    }
#else
    // An event's time is at least `micros` exactly when its tick is at least the first such tick (times never
    // decrease as ticks grow), so the search reads ticks only.
    int64_t tick;
    if (!tempo_.first_tick_at_or_after(micros, tick)) return high;
    while (low < high) {
        const int64_t middle = low + ((high - low) >> 1);
        if (segments_.tick_at(middle) < tick) low = middle + 1;
        else high = middle;
    }
#endif
    return low;
}

void EventRecords::trim()
{
    segments_.trim_last_segment();
    long_ends_.shrink_to_fit();
}

void PayloadSegments::append(uint8_t value)
{
    int64_t offset = length_ % kSegmentSize;
    if (offset == 0) segments_.push_back(std::unique_ptr<uint8_t[]>(new uint8_t[static_cast<size_t>(kSegmentSize)]));   // owned first: the list may have no memory to grow
    segments_.back()[static_cast<size_t>(offset)] = value;
    ++length_;
}

void PayloadSegments::append(const uint8_t* data, size_t count)
{
    while (count > 0) {
        int64_t offset = length_ % kSegmentSize;
        if (offset == 0) segments_.push_back(std::unique_ptr<uint8_t[]>(new uint8_t[static_cast<size_t>(kSegmentSize)]));   // owned first: the list may have no memory to grow
        size_t take = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count), kSegmentSize - offset));
        std::memcpy(segments_.back().get() + offset, data, take);
        data += take;
        count -= take;
        length_ += static_cast<int64_t>(take);
    }
}

void PayloadSegments::copy_to(int64_t offset, uint8_t* destination, size_t count) const
{
    while (count > 0) {
        size_t segment = static_cast<size_t>(offset / kSegmentSize);
        int64_t inner = offset % kSegmentSize;
        size_t take = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count), kSegmentSize - inner));
        std::memcpy(destination, segments_[segment].get() + inner, take);
        destination += take;
        offset += static_cast<int64_t>(take);
        count -= take;
    }
}

void PayloadSegments::release_before(int64_t offset_exclusive)
{
    if (offset_exclusive <= 0) return;
    size_t complete = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(segments_.size()),
        offset_exclusive / kSegmentSize));
    for (size_t i = 0; i < complete; ++i) segments_[i].reset();
}

void PayloadSegments::trim_last_segment()
{
    int64_t used = length_ % kSegmentSize;
    if (segments_.empty() || used == 0) return;
    std::unique_ptr<uint8_t[]> trimmed(new uint8_t[static_cast<size_t>(used)]);
    std::memcpy(trimmed.get(), segments_.back().get(), static_cast<size_t>(used));
    segments_.back() = std::move(trimmed);
    last_size_ = used;
}

void PayloadSegments::append(const PayloadSegments& other)
{
    for (int64_t offset = 0; offset < other.length_;) {
        const size_t segment = static_cast<size_t>(offset / kSegmentSize);
        const size_t take = static_cast<size_t>(std::min<int64_t>(kSegmentSize, other.length_ - offset));
        append(other.segments_[segment].get(), take);
        offset += static_cast<int64_t>(take);
    }
}

void RecordSegments::adopt(RecordSegments& part)
{
    if ((count_ & (kSegmentCapacity - 1)) != 0 || tail_ || group_index_ != SIZE_MAX || part.group_index_ != SIZE_MAX ||
        !part.spare_.empty() || !spare_.empty())
        throw std::logic_error("RecordSegments::adopt: a list is not trimmed or this list ends in a partial segment");
    segments_.reserve(segments_.size() + part.segments_.size());   // all reserved first: a failure changes nothing
    times_.reserve(times_.size() + part.times_.size());
    blocks_.reserve(blocks_.size() + part.blocks_.size());
    wide_.reserve(wide_.size() + part.wide_.size());
    for (RecordGroup* start : part.segments_) segments_.push_back(start);
    for (const SegmentTimes& times : part.times_) times_.push_back(times);
    for (Block& block : part.blocks_) blocks_.push_back(std::move(block));
    for (std::unique_ptr<TimePair[]>& table : part.wide_) wide_.push_back(std::move(table));
    tail_ = std::move(part.tail_);
    count_ += part.count_;
    part.segments_.clear();
    part.times_.clear();
    part.blocks_.clear();
    part.wide_.clear();
    part.count_ = 0;
}

void EventRecords::adopt(EventRecords& part, int64_t payload_base)
{
    long_ends_.reserve(long_ends_.size() + part.long_ends_.size());
    segments_.adopt(part.segments_);
    for (int64_t end : part.long_ends_) long_ends_.push_back(end + payload_base);
    std::vector<int64_t>().swap(part.long_ends_);
}

} // namespace midibn
