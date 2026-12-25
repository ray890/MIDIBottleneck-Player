#pragma once
// The checksum of a loaded song, for comparing two builds (midibn-load-flow --checksum, midibn-load-scan). The repair
// counts added by an earlier change (spare_bytes, track_names_corrected) are left out, so older builds still compare.
#include "midibn/midi_loader.h"

#include <cstdint>

namespace midibn {
// Test-only (--checksum): one hash of the whole loaded song (records, long payloads, tracks' names,
// counts, repairs and both indexes), to compare two builds' load results.
struct Hash {
    uint64_t h = 1469598103934665603ULL;
    void add(uint64_t v) { h = (h ^ v) * 1099511628211ULL; h ^= h >> 29; }
    void series(const IndexSeries& s)
    {
        add(static_cast<uint64_t>(s.count()));
        for (int32_t i = 0; i < s.count(); ++i)
            add((static_cast<uint64_t>(static_cast<uint32_t>(s[i].event_index)) << 32) ^ static_cast<uint32_t>(s[i].value));
    }
};

inline uint64_t song_checksum(const Song& song)
{
    Hash x;
    for (int64_t v : { song.store.count(), song.note_count, song.duration_us, song.running_status_repairs,
             int64_t(song.repairs.leading_bytes), song.repairs.unknown_chunks, song.repairs.missing_tracks,
             song.repairs.tracks_cut_short, song.repairs.lengths_corrected, song.repairs.loose_track_ends,
             song.repairs.values_limited, song.repairs.messages_dropped, song.repairs.tracks_cut_at_damage })
        x.add(static_cast<uint64_t>(v));
    for (const TrackMetadata& t : song.tracks) {
        for (char16_t c : t.name) x.add(c);
        for (char16_t c : t.instrument) x.add(c + 0x10000u);
        x.add(t.name_truncated * 2u + t.instrument_truncated);
    }
    for (int64_t i = 0; i < song.store.count(); ++i) {
        const RecordMessage p = song.store.records.message_at(i);
        x.add(static_cast<uint64_t>(song.store.records.tick_at(i))); x.add(static_cast<uint64_t>(song.store.records.micros_at(i)));
        x.add((static_cast<uint64_t>(p.packed) << 32) | (static_cast<uint64_t>(p.track) << 16) | p.metadata);
        if (!p.is_long()) continue;
        int64_t offset; int32_t length;
        song.store.records.long_extent(p, offset, length);
        x.add(static_cast<uint64_t>(offset)); x.add(static_cast<uint64_t>(length));
        for (int32_t k = 0; k < length; ++k) x.add(song.store.payloads.at(offset + k));
    }
    for (int s = 0; s < SourceValueIndex::kSlotCount; ++s) x.series(song.source_index.slot(s));
    for (int c = 0; c < 16; ++c) {
        for (int s = 0; s < ChaseIndex::kSlotsPerChannel; ++s) x.series(song.chase_index.state(c, s));
        x.series(song.chase_index.resets(c)); x.series(song.chase_index.selectors(c));
        for (const ChaseIndex::ParameterSeries& p : song.chase_index.parameters(c)) { x.add(static_cast<uint32_t>(p.key)); x.series(p.values); }
    }
    return x.h;
}
} // namespace midibn
