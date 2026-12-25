// Which channels of the Channels window are selected (channel overrides: "select several channels").
// Plain data, no drawing. The selection is never remembered and is cleared when another song is loaded.
//   Ctrl+click on a channel number   toggles that channel (and it becomes the anchor of a range)
//   Shift+click on a channel number  selects the range from the anchor to the clicked channel
//   click on the "Ch" heading        selects all; clicking again clears
// An edit of a selected channel applies to every selected channel (ChannelSession does the fan-out).
#pragma once

#include <cstdint>
#include <vector>

namespace midibn {
namespace app {

class ChannelSelection {
public:
    bool is_selected(int channel) const { return channel >= 0 && channel < 16 && ((mask_ >> channel) & 1u) != 0; }
    int count() const
    {
        int n = 0;
        for (int c = 0; c < 16; ++c) n += is_selected(c) ? 1 : 0;
        return n;
    }
    bool empty() const { return mask_ == 0; }
    bool all() const { return mask_ == 0xFFFFu; }
    uint16_t mask() const { return mask_; }
    int anchor() const { return anchor_; }
    std::vector<int> channels() const
    {
        std::vector<int> out;
        for (int c = 0; c < 16; ++c)
            if (is_selected(c)) out.push_back(c);
        return out;
    }

    // Each change returns the mask of channels whose selected state changed (the frontend repaints them).
    uint16_t toggle(int channel)
    {
        if (channel < 0 || channel >= 16) return 0;
        uint16_t before = mask_;
        mask_ = static_cast<uint16_t>(mask_ ^ (1u << channel));
        anchor_ = channel;
        return static_cast<uint16_t>(before ^ mask_);
    }
    // Shift+click: the range anchor..channel is added to the selection. Without an anchor the clicked
    // channel alone is selected and becomes the anchor.
    uint16_t select_range(int channel)
    {
        if (channel < 0 || channel >= 16) return 0;
        if (anchor_ < 0) return toggle(channel);
        uint16_t before = mask_;
        int lo = anchor_ < channel ? anchor_ : channel;
        int hi = anchor_ < channel ? channel : anchor_;
        for (int c = lo; c <= hi; ++c) mask_ = static_cast<uint16_t>(mask_ | (1u << c));
        return static_cast<uint16_t>(before ^ mask_);
    }
    uint16_t select_all()
    {
        uint16_t before = mask_;
        mask_ = 0xFFFFu;
        return static_cast<uint16_t>(before ^ mask_);
    }
    // The "Ch" heading: selects all, or clears when all are already selected.
    uint16_t toggle_all() { return all() ? clear() : select_all(); }
    uint16_t clear()
    {
        uint16_t before = mask_;
        mask_ = 0;
        anchor_ = -1;
        return before;
    }

private:
    uint16_t mask_ = 0;
    int anchor_ = -1;
};

} // namespace app
} // namespace midibn
