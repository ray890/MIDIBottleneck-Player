#include "midibn/app/statistics_tips.h"

namespace midibn {
namespace app {

std::string statistics_cell_tooltip(const StatisticsText& t, int cell)
{
    std::string text;
    if (cell == 5)
        text = t.per_note_gate
            ? "How fast the song is being played compared with real time. 100 percent means on time; lower means the song is falling behind, for example because the output is blocked. The gate only moves forward after each frame and its output calls finish. Current measurement window: " + t.speed_window_description + ". Right-click to change it."
            : "How fast the song is being played compared with real time. 100 percent means on time; lower means the song is falling behind. Current measurement window: " + t.speed_window_description + ". Right-click to change it.";
    else if (cell == 0)
        text = "Where the song is now, and the position of the last MIDI event that was sent out. If the two drift apart, playback is running late.";
    else if (cell == 1)
        text = "How many events are waiting in the queue now, and the most it has held. A number that stays high or keeps growing means the output cannot take events fast enough.";
    else if (cell == 2)
        text = t.per_note_gate
            ? "One frame is one gate interval. Each of the 128 pitches can start or stop one note per frame, and different pitches can do so together. Other MIDI messages are not limited by this, so it is not the total speed limit."
            : "The most events per second sent so far, averaged over up to one second, since the statistics were reset. It is what was seen, not what the hardware could do. With a rate model it shows the configured maximum instead.";
    else if (cell == 3)
        text = "How many events per second are being sent out right now. If it sits at the maximum rate and the queue grows, the output is the limit.";
    else if (cell == 4)
        text = "Sent is how many events went out. Dropped is how many were removed on purpose by the queue limit or the rate model; above zero means some notes were not played. With None, nothing is really sent anywhere.";
    else if (cell == 6 || cell == 7)
        text = t.per_note_gate
            ? "How late the last event went out compared with its time in the file. Waiting for a gate frame, the scheduler, or a slow output adds to it. Lag that keeps growing means the output or synthesizer cannot keep up. It does not include the synthesizer's own sound delay."
            : "How late the last event went out compared with its time in the file. Lag that keeps growing means the output or synthesizer cannot keep up. It does not include the synthesizer's own sound delay.";
    return text;
}

} // namespace app
} // namespace midibn
