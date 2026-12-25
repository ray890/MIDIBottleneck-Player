// v1 MusicalNotePriority.cs: deterministic ranking shared by queue
// overflow, the interval gates and the rate gates. Ported with group 2
// because the complete-note queues depend on it.
#pragma once

#include "midibn/models/model_base.h"

#include <set>
#include <unordered_map>
#include <vector>

namespace midibn {
namespace models {

struct MusicalNotePriorityCandidate {
    int32_t pitch = 0;
    int32_t velocity = 0;
    int32_t track = 0;
    int32_t channel = 0;
    int32_t source_order = 0;
    int64_t intended_microseconds = 0;
    int64_t duration_microseconds = 0;
};

class MusicalNotePrioritySelector {
public:
    // `capacity` is the length of v1's candidate array (count must not exceed it).
    int32_t select_least_important(const MusicalNotePriorityCandidate* candidates, int32_t capacity, int32_t count,
        int32_t fairnessCursor);
    int32_t next_fairness_cursor(const MusicalNotePriorityCandidate& candidate) const;

    static int64_t lane(int32_t track, int32_t channel);
    static int32_t identity(int32_t track, int32_t channel);
    static int64_t fairness_distance(int32_t identity, int32_t cursor);

private:
    struct Annotation {
        int32_t lane_representation = 0;
        int32_t identity = 0;
        bool chord_boundary = false;
    };
    struct PitchRange {
        int32_t minimum = 0;
        int32_t maximum = 0;
    };

    static bool is_less_important(const MusicalNotePriorityCandidate& candidate, const Annotation& candidateAnnotation,
        const MusicalNotePriorityCandidate& current, const Annotation& currentAnnotation, int32_t fairnessCursor);

    std::unordered_map<int64_t, int32_t> lane_counts_;
    std::unordered_map<int64_t, PitchRange> tonal_chord_ranges_;
    std::vector<Annotation> annotations_;
};

// gives, one after the other, the very notes that select_least_important() gives when each note it chose is
// taken away before the next call, without going over all remaining notes each time (that cost grew with the square of the
// notes that start together). For notes with one intended time, one duration and source orders that all differ.
class LeastImportantPicker {
public:
    static const int32_t kWorthwhileCount = 64;   // below it the plain choice is as quick and needs no memory

    static bool suits(const MusicalNotePriorityCandidate* candidates, int32_t count);
    void begin(const MusicalNotePriorityCandidate* candidates, int32_t count);   // the array must stay until the last next()
    int32_t next(int32_t fairnessCursor);   // at most `count` times

private:
    struct Lane {   // one lane's notes of the velocity in turn that are left: order_[first] .. order_[last - 1]
        int32_t count = 0;          // all notes of the lane still there, whatever their velocity
        int32_t identity = 0;
        int32_t source_order = 0;   // of order_[first], the latest of them
        size_t first = 0, last = 0;
        int32_t* lane_count = nullptr;
    };
    struct Before {
        bool operator()(const Lane& left, const Lane& right) const
        {
            if (left.count != right.count) return left.count > right.count;
            if (left.identity != right.identity) return left.identity < right.identity;
            return left.source_order > right.source_order;
        }
    };
    bool boundary(int32_t index) const;
    void put(Lane lane);

    const MusicalNotePriorityCandidate* candidates_ = nullptr;
    int32_t minimum_ = 0, maximum_ = 0;   // of the tonal notes' pitches
    std::vector<int32_t> order_;
    size_t next_group_ = 0;
    std::unordered_map<int64_t, int32_t> lane_counts_;
    std::set<Lane, Before> lanes_;
};

} // namespace models
} // namespace midibn
