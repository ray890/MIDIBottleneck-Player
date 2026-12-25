// (decision 12 on Windows): the one-line status of a synth window ("Playing normally", "Held by
// the send limit", "Synth busy", "Synth too slow", "Sound gaps"), as on Android's synth tab. The rules are the shared ones
// (core/include/midibn/app/synth_status_line.h); this is only the window part: a band with the line's words in the state's
// colour over a faint fill of it, and a ring (amber or red) around each figure that explains the state, drawn on the synth window
// itself just outside the figure's label. Text only: no icons (the decided line has no pause icon). Windows XP and later.
#pragma once

#include "midibn/app/synth_status_line.h"

#include <windows.h>

namespace midibn {
namespace win32 {

struct SynthForm;

class SynthStatusBand {
public:
    // Creates the band as a child of the form at x, y, w, h (design units). It shows nothing until the song plays.
    void create(SynthForm& f, int x, int y, int w, int h);
    // The figure label that shows a box (nullptr or never set: the window has no such figure, so nothing is outlined for it).
    // (last: for a figure made of several labels the ring runs from `label` to `last`)
    void set_box(app::SynthStatusBox b, HWND label, HWND last = nullptr) { boxes_[static_cast<int>(b)] = label; boxes_end_[static_cast<int>(b)] = last; }
    // One refresh: the synth's figures and whether the song is playing (paused or stopped: no line). Redraws only what changed.
    void update(const app::SynthStatusReading& r, bool playing);
    // Draws the rings on the form; the form calls it from its WM_PAINT.
    void paint_rings(HDC dc) const;
    HWND hwnd() const { return hwnd_; }

    // What is shown now (for the self-test): the state's words ("" while there is no line) and each box's outline.
    const std::string& text() const { return text_; }
    app::SynthStatusOutline outline(app::SynthStatusBox b) const { return drawn_[static_cast<int>(b)]; }

    // The colours (Android's meter text shades, light theme: 4.5:1 or better on the band and on the window).
    static COLORREF text_colour(app::SynthStatusState s);
    static COLORREF fill_colour(app::SynthStatusState s);
    static COLORREF ring_colour(app::SynthStatusOutline o);

private:
    static LRESULT CALLBACK band_proc(HWND h, UINT m, WPARAM w, LPARAM l);
    bool ring_rect(int box, RECT& r, int& t) const;   // the ring around a box's label, in the form's client area, and its thickness
    void invalidate_ring(int box) const;
    int64_t now_ms();

    SynthForm* form_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND boxes_[app::kSynthStatusBoxCount] = {};
    HWND boxes_end_[app::kSynthStatusBoxCount] = {};
    app::SynthStatusLine line_;
    bool shown_ = false;                                   // a line is shown
    app::SynthStatusState state_ = app::SynthStatusState::Normal;
    std::string text_;
    app::SynthStatusOutline drawn_[app::kSynthStatusBoxCount] = {};
    uint64_t changes_ = static_cast<uint64_t>(-1);
    DWORD last_tick_ = 0;
    int64_t clock_ms_ = 0;                                 // GetTickCount carried on past its wrap (XP has no GetTickCount64)
    bool clock_started_ = false;
};

} // namespace win32
} // namespace midibn
