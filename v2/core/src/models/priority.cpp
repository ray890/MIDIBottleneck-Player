#include "midibn/models/priority.h"

#include <algorithm>

namespace midibn {
namespace models {

int32_t MusicalNotePrioritySelector::select_least_important(const MusicalNotePriorityCandidate* candidates,
    int32_t capacity, int32_t count, int32_t fairnessCursor)
{
    if (candidates == nullptr) throw_argument_null("candidates");
    if (count <= 0 || count > capacity) throw_argument_out_of_range("count");
    if (static_cast<int32_t>(annotations_.size()) < count) annotations_.resize(static_cast<size_t>(count));
    lane_counts_.clear();
    tonal_chord_ranges_.clear();

    for (int32_t index = 0; index < count; index++) {
        const MusicalNotePriorityCandidate& candidate = candidates[index];
        lane_counts_[lane(candidate.track, candidate.channel)] += 1;
        // Zero-based channel 9 is percussion: excluded from the tonal range.
        if (candidate.channel == 9) continue;
        auto found = tonal_chord_ranges_.find(candidate.intended_microseconds);
        if (found == tonal_chord_ranges_.end())
            tonal_chord_ranges_[candidate.intended_microseconds] = PitchRange{ candidate.pitch, candidate.pitch };
        else {
            if (candidate.pitch < found->second.minimum) found->second.minimum = candidate.pitch;
            if (candidate.pitch > found->second.maximum) found->second.maximum = candidate.pitch;
        }
    }

    for (int32_t index = 0; index < count; index++) {
        const MusicalNotePriorityCandidate& candidate = candidates[index];
        bool boundary = false;
        if (candidate.channel != 9) {
            auto found = tonal_chord_ranges_.find(candidate.intended_microseconds);
            boundary = found != tonal_chord_ranges_.end() &&
                (candidate.pitch == found->second.minimum || candidate.pitch == found->second.maximum);
        }
        Annotation annotation;
        annotation.lane_representation = lane_counts_[lane(candidate.track, candidate.channel)];
        annotation.identity = identity(candidate.track, candidate.channel);
        annotation.chord_boundary = boundary;
        annotations_[static_cast<size_t>(index)] = annotation;
    }

    int32_t victim = 0;
    for (int32_t index = 1; index < count; index++)
        if (is_less_important(candidates[index], annotations_[static_cast<size_t>(index)], candidates[victim],
                annotations_[static_cast<size_t>(victim)], fairnessCursor)) victim = index;
    return victim;
}

int32_t MusicalNotePrioritySelector::next_fairness_cursor(const MusicalNotePriorityCandidate& candidate) const
{
    int32_t id = identity(candidate.track, candidate.channel);
    return id == kInt32Max ? 0 : id + 1;
}

bool MusicalNotePrioritySelector::is_less_important(const MusicalNotePriorityCandidate& candidate,
    const Annotation& candidateAnnotation, const MusicalNotePriorityCandidate& current,
    const Annotation& currentAnnotation, int32_t fairnessCursor)
{
    if (candidateAnnotation.chord_boundary != currentAnnotation.chord_boundary)
        return !candidateAnnotation.chord_boundary;
    if (candidate.velocity != current.velocity) return candidate.velocity < current.velocity;
    if (candidate.duration_microseconds != current.duration_microseconds)
        return candidate.duration_microseconds < current.duration_microseconds;
    if (candidateAnnotation.lane_representation != currentAnnotation.lane_representation)
        return candidateAnnotation.lane_representation > currentAnnotation.lane_representation;
    int64_t candidateDistance = fairness_distance(candidateAnnotation.identity, fairnessCursor);
    int64_t currentDistance = fairness_distance(currentAnnotation.identity, fairnessCursor);
    if (candidateDistance != currentDistance) return candidateDistance < currentDistance;
    return candidate.source_order > current.source_order;
}

int64_t MusicalNotePrioritySelector::lane(int32_t track, int32_t channel)
{
    // ((long)track << 8) ^ (uint)(channel + 1)
    int64_t shifted = static_cast<int64_t>(static_cast<uint64_t>(static_cast<int64_t>(track)) << 8);
    int64_t low = static_cast<int64_t>(static_cast<uint32_t>(static_cast<int32_t>(
        static_cast<uint32_t>(channel) + 1u)));
    return shifted ^ low;
}

int32_t MusicalNotePrioritySelector::identity(int32_t track, int32_t channel)
{
    // unchecked(track * 397 ^ (channel < 0 ? 0 : channel)) & Int32.MaxValue
    return (wrap_mul32(track, 397) ^ (channel < 0 ? 0 : channel)) & kInt32Max;
}

int64_t MusicalNotePrioritySelector::fairness_distance(int32_t identityValue, int32_t cursor)
{
    const int64_t range = static_cast<int64_t>(kInt32Max) + 1;
    int64_t distance = static_cast<int64_t>(identityValue) - static_cast<int64_t>(cursor);
    return distance < 0 ? distance + range : distance;
}

bool LeastImportantPicker::suits(const MusicalNotePriorityCandidate* candidates, int32_t count)
{
    if (count < kWorthwhileCount) return false;
    for (int32_t index = 1; index < count; index++)
        if (candidates[index].intended_microseconds != candidates[0].intended_microseconds ||
            candidates[index].duration_microseconds != candidates[0].duration_microseconds) return false;
    return true;
}

bool LeastImportantPicker::boundary(int32_t index) const
{
    const MusicalNotePriorityCandidate& candidate = candidates_[index];
    return candidate.channel != 9 && (candidate.pitch == minimum_ || candidate.pitch == maximum_);
}

// The notes at the lowest and highest tonal pitch are the last to go, so those two pitches stay as they are until only such
// notes are left; from then on every note left is at the lowest or the highest pitch of those left. So the order by
// (boundary, velocity) is fixed from the start. Inside one velocity the choice depends on what went before (how many notes
// each lane has left, and the fairness cursor): that part is kept in lanes_.
void LeastImportantPicker::begin(const MusicalNotePriorityCandidate* candidates, int32_t count)
{
    candidates_ = candidates;
    lanes_.clear();
    lane_counts_.clear();
    next_group_ = 0;
    bool tonal = false;
    order_.resize(static_cast<size_t>(count));
    for (int32_t index = 0; index < count; index++) {
        const MusicalNotePriorityCandidate& candidate = candidates[index];
        order_[static_cast<size_t>(index)] = index;
        lane_counts_[MusicalNotePrioritySelector::lane(candidate.track, candidate.channel)] += 1;
        if (candidate.channel == 9) continue;
        if (!tonal || candidate.pitch < minimum_) minimum_ = candidate.pitch;
        if (!tonal || candidate.pitch > maximum_) maximum_ = candidate.pitch;
        tonal = true;
    }
    std::sort(order_.begin(), order_.end(), [this](int32_t left, int32_t right) {
        const MusicalNotePriorityCandidate& l = candidates_[left];
        const MusicalNotePriorityCandidate& r = candidates_[right];
        const bool leftBoundary = boundary(left), rightBoundary = boundary(right);
        if (leftBoundary != rightBoundary) return !leftBoundary;
        if (l.velocity != r.velocity) return l.velocity < r.velocity;
        const int64_t leftLane = MusicalNotePrioritySelector::lane(l.track, l.channel);
        const int64_t rightLane = MusicalNotePrioritySelector::lane(r.track, r.channel);
        if (leftLane != rightLane) return leftLane < rightLane;
        return l.source_order > r.source_order;
    });
}

void LeastImportantPicker::put(Lane lane)
{
    lane.count = *lane.lane_count;
    lane.source_order = candidates_[order_[lane.first]].source_order;
    lanes_.insert(lane);
}

int32_t LeastImportantPicker::next(int32_t fairnessCursor)
{
    if (lanes_.empty()) {   // the next velocity
        if (next_group_ >= order_.size()) throw_invalid_operation("No note is left to choose.");
        const int32_t velocity = candidates_[order_[next_group_]].velocity;
        const bool isBoundary = boundary(order_[next_group_]);
        while (next_group_ < order_.size() && candidates_[order_[next_group_]].velocity == velocity &&
            boundary(order_[next_group_]) == isBoundary) {
            const MusicalNotePriorityCandidate& head = candidates_[order_[next_group_]];
            const int64_t key = MusicalNotePrioritySelector::lane(head.track, head.channel);
            Lane lane;
            lane.identity = MusicalNotePrioritySelector::identity(head.track, head.channel);
            lane.lane_count = &lane_counts_[key];   // (an unordered_map's values stay where they are)
            lane.first = next_group_;
            for (; next_group_ < order_.size(); next_group_++) {
                const MusicalNotePriorityCandidate& candidate = candidates_[order_[next_group_]];
                if (candidate.velocity != velocity || boundary(order_[next_group_]) != isBoundary ||
                    MusicalNotePrioritySelector::lane(candidate.track, candidate.channel) != key) break;
            }
            lane.last = next_group_;
            put(lane);
        }
    }
    // Among the lanes with the most notes left: the first identity from the cursor on, going round at the end.
    Lane from;
    from.count = lanes_.begin()->count;
    from.identity = fairnessCursor;
    from.source_order = kInt32Max;
    auto found = lanes_.lower_bound(from);
    if (found == lanes_.end() || found->count != from.count) found = lanes_.begin();
    Lane lane = *found;
    lanes_.erase(found);
    const int32_t victim = order_[lane.first++];
    *lane.lane_count -= 1;
    if (lane.first < lane.last) put(lane);
    return victim;
}

} // namespace models
} // namespace midibn
