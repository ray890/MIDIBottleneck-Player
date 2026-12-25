// tests for the touch helpers of the Windows frontend (frontends/win32/touch_input.h) and for the scrub drag
// mapping of the Channels editor with a finger. No touch hardware and no window are needed: the finger is a list of
// positions, the mouse is simulated the way Windows reports a warped mouse, and the real portable editor (the one the
// Channels window uses) applies both. Exit code 0 when every check passes.
#include "touch_input.h"

#include "midibn/app/channel_editor.h"
#include "midibn/app/channel_grid.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace midibn;
using namespace midibn::app;
using namespace midibn::ui;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

class NullSink : public ChannelRequestSink {
public:
    int requests = 0;
    std::string request_override(int, ChannelAttribute, int) override { ++requests; return std::string(); }
    std::string request_historical_chase(int, ChannelAttribute) override { return std::string(); }
    std::string request_enabled(int, bool) override { return std::string(); }
};

// Physical pixels of a touch screen at a display scale -> the window's own (logical) pixels, which is what mouse
// messages and the editor use.
int logical(int physical, int scalePercent) { return physical * 100 / scalePercent; }

// A finger path: the finger goes down at x0 and moves in the given steps (each a movement in logical pixels).
struct Path {
    std::vector<int> steps;
};

// What the editor ends at when a MOUSE does the drag: the mouse is set back to the anchor after every applied step, as the
// Channels grid does with SetCursorPos, and the next movement starts from there.
int run_with_mouse(const Path& path, int startValue, int* requests)
{
    NullSink sink;
    ChannelGridModel model;
    ChannelEditor editor(model, sink, format::NumberCulture());
    editor.open(0, ChannelAttribute::Volume);
    (void)startValue;
    const int x0 = 1000, y0 = 500;
    editor.pointer_down(x0, y0);
    int cx = x0, cy = y0;
    for (size_t i = 0; i < path.steps.size(); ++i) {
        cx += path.steps[i];
        ChannelEditor::PointerResult r = editor.pointer_move(cx, cy, false, true);
        if (r.warp) {
            cx = r.warp_x;
            cy = r.warp_y;
        }
    }
    if (requests) *requests = sink.requests;
    return editor.value();
}

// The same drag by a FINGER with the new code: the finger's positions are absolute, nothing is set back, the editor is fed
// through ScrubPointer, exactly as ChannelGrid::gesture_move does.
int run_with_finger(const Path& path, int* requests)
{
    NullSink sink;
    ChannelGridModel model;
    ChannelEditor editor(model, sink, format::NumberCulture());
    editor.open(0, ChannelAttribute::Volume);
    const int x0 = 1000, y0 = 500;
    editor.pointer_down(x0, y0);
    touch::ScrubPointer scrub;
    int fx = x0, fy = y0;
    for (size_t i = 0; i < path.steps.size(); ++i) {
        fx += path.steps[i];
        POINT pointer = { fx, fy };
        POINT fed = pointer;
        if (editor.scrubbing()) fed = scrub.relative_position(pointer);
        else scrub.start(pointer);
        editor.pointer_move(fed.x, fed.y, false, true);   // the answer's "warp" is not done for a finger
    }
    if (requests) *requests = sink.requests;
    return editor.value();
}

// The same drag by a finger with the OLD code: the editor is given the finger's absolute position every time and the
// "warp" does nothing to a finger. Kept to show what the user saw (the value running away).
int run_with_finger_old(const Path& path)
{
    NullSink sink;
    ChannelGridModel model;
    ChannelEditor editor(model, sink, format::NumberCulture());
    editor.open(0, ChannelAttribute::Volume);
    const int x0 = 1000, y0 = 500;
    editor.pointer_down(x0, y0);
    int fx = x0;
    for (size_t i = 0; i < path.steps.size(); ++i) {
        fx += path.steps[i];
        editor.pointer_move(fx, y0, false, true);
    }
    return editor.value();
}

void test_signature()
{
    using touch::extra_info_is_touch_or_pen;
    check(extra_info_is_touch_or_pen(static_cast<LPARAM>(0xFF515780u)), "touch signature 0xFF515780");
    check(extra_info_is_touch_or_pen(static_cast<LPARAM>(0xFF515700u)), "pen signature 0xFF515700");
    check(!extra_info_is_touch_or_pen(0), "a mouse (extra info 0)");
    check(!extra_info_is_touch_or_pen(static_cast<LPARAM>(0xFF515600u)), "not the signature");
    check(!extra_info_is_touch_or_pen(static_cast<LPARAM>(0x00515780u)), "not the signature (high byte)");
    check(!extra_info_is_touch_or_pen(12345), "a program's own extra info");
    // the value Windows hands out is read through GetMessageExtraInfo
    LPARAM saved = GetMessageExtraInfo();
    SetMessageExtraInfo(static_cast<LPARAM>(0xFF515780u));
    check(touch::message_from_touch_or_pen(), "message_from_touch_or_pen reads GetMessageExtraInfo (touch)");
    SetMessageExtraInfo(0);
    check(!touch::message_from_touch_or_pen(), "message_from_touch_or_pen reads GetMessageExtraInfo (mouse)");
    SetMessageExtraInfo(saved);
}

void test_scrub_pointer()
{
    touch::ScrubPointer s;
    POINT p = { 700, 300 };
    s.start(p);
    POINT a = s.relative_position(POINT{ 710, 303 });
    check(a.x == 710 && a.y == 303, "first movement is anchor + movement");
    POINT b = s.relative_position(POINT{ 710, 303 });
    check(b.x == 700 && b.y == 300, "no movement gives the anchor itself (the editor ignores it)");
    POINT c = s.relative_position(POINT{ 690, 303 });
    check(c.x == 680 && c.y == 300, "moving back left is negative from the anchor");
    POINT d = s.step(POINT{ 695, 310 });
    check(d.x == 5 && d.y == 7, "step gives the movement since the previous report");
    POINT e = s.step(POINT{ 695, 310 });
    check(e.x == 0 && e.y == 0, "step without movement is zero");
    check(s.anchor().x == 700 && s.anchor().y == 300, "the anchor does not move");
}

void test_drag_matches_mouse()
{
    // The finger is reported in the physical pixels of the touch screen; Windows converts to the window's pixels before the
    // editor sees anything. A drag of a given size on screen is the same number of window pixels at every scale only when the
    // finger moves the same physical distance divided by the scale; the point here is that, for the SAME window-pixel path,
    // finger and mouse give the same value, and that cutting the path into more or fewer reports changes nothing.
    for (int scale : { 100, 125, 150, 200 }) {
        const int physicalPath[] = { 3, 5, 12, 40, 80, -30, 17, 64, -150, -250, 90, 260, 5, 5, 5 };
        Path path;
        for (size_t i = 0; i < sizeof(physicalPath) / sizeof(int); ++i) path.steps.push_back(logical(physicalPath[i], scale));
        int mouseRequests = 0, fingerRequests = 0;
        int viaMouse = run_with_mouse(path, 0, &mouseRequests);
        int viaFinger = run_with_finger(path, &fingerRequests);
        check(viaMouse == viaFinger, "scale " + std::to_string(scale) + ": the finger gives the mouse's value (" + std::to_string(viaMouse) +
            " vs " + std::to_string(viaFinger) + ")");
        check(mouseRequests == fingerRequests, "scale " + std::to_string(scale) + ": the same number of value requests");
    }
}

void test_drag_is_distance_not_speed()
{
    // 8 pixels per step of the value (the Volume attribute): a finger that goes 80 pixels right and then rests there must
    // change the value by exactly 10, however many reports it makes while resting.
    Path moveAndRest;
    moveAndRest.steps.push_back(10);   // starts scrubbing (more than the 3 pixel click threshold)
    for (int i = 0; i < 8; ++i) moveAndRest.steps.push_back(10);
    int atRest = run_with_finger(moveAndRest, nullptr);
    Path moveAndRestLong = moveAndRest;
    for (int i = 0; i < 200; ++i) moveAndRestLong.steps.push_back(0);   // 200 more reports with the finger standing still
    int atRestLong = run_with_finger(moveAndRestLong, nullptr);
    check(atRest == atRestLong, "resting the finger does not change the value any more (" + std::to_string(atRest) + ", " + std::to_string(atRestLong) + ")");

    // the user's report: left of the touch point ran to the minimum, right of it to the maximum
    Path leftOfStart;
    leftOfStart.steps.push_back(-10);
    for (int i = 0; i < 40; ++i) leftOfStart.steps.push_back(-1);
    int oldLeft = run_with_finger_old(leftOfStart);
    int newLeft = run_with_finger(leftOfStart, nullptr);
    int mouseLeft = run_with_mouse(leftOfStart, 0, nullptr);
    check(oldLeft == 0, "the old code ran to the minimum with the finger left of the touch point (" + std::to_string(oldLeft) + ")");
    check(newLeft == mouseLeft && newLeft > 0, "the new code follows the distance like the mouse (" + std::to_string(newLeft) + " vs " + std::to_string(mouseLeft) + ")");
    Path rightOfStart;
    rightOfStart.steps.push_back(10);
    for (int i = 0; i < 40; ++i) rightOfStart.steps.push_back(1);
    int oldRight = run_with_finger_old(rightOfStart);
    int newRight = run_with_finger(rightOfStart, nullptr);
    int mouseRight = run_with_mouse(rightOfStart, 0, nullptr);
    check(oldRight == 127, "the old code ran to the maximum with the finger right of the touch point (" + std::to_string(oldRight) + ")");
    check(newRight == mouseRight && newRight < 127, "the new code follows the distance like the mouse (" + std::to_string(newRight) + " vs " + std::to_string(mouseRight) + ")");
}

void test_back_to_start()
{
    // moving out and back to the touch point restores the value (the distance is what counts), for the mouse and the finger
    Path outAndBack;
    outAndBack.steps.push_back(16);
    for (int i = 0; i < 5; ++i) outAndBack.steps.push_back(8);
    for (int i = 0; i < 5; ++i) outAndBack.steps.push_back(-8);
    outAndBack.steps.push_back(-16);
    int finger = run_with_finger(outAndBack, nullptr);
    int mouse = run_with_mouse(outAndBack, 0, nullptr);
    check(finger == mouse, "out and back: finger and mouse agree (" + std::to_string(finger) + ", " + std::to_string(mouse) + ")");
}

// ---- the chart's finger tracker (prompt 016 step 3.4): a finger script in, the chart calls out ----------------------------

class Recorder : public touch::ChartTouchSink {
public:
    std::vector<std::string> calls;
    int last_x = 0;
    int pinches = 0;
    unsigned last_distance = 0;
    void touch_down(int x, int y) override { calls.push_back("down " + std::to_string(x) + "," + std::to_string(y)); }
    void touch_move(int x, int) override { calls.push_back("move"); last_x = x; }
    void touch_up(int x, int y) override { calls.push_back("up " + std::to_string(x) + "," + std::to_string(y)); }
    void touch_abort() override { calls.push_back("abort"); }
    void touch_double_tap(int x, int y) override { calls.push_back("double " + std::to_string(x) + "," + std::to_string(y)); }
    void touch_pinch(unsigned distance, bool begin, int, int) override
    {
        calls.push_back(begin ? "pinch-begin" : "pinch");
        ++pinches;
        last_distance = distance;
    }
    int count(const std::string& prefix) const
    {
        int n = 0;
        for (size_t i = 0; i < calls.size(); ++i) if (calls[i].compare(0, prefix.size(), prefix) == 0) ++n;
        return n;
    }
};

void test_chart_tracker()
{
    // a one-finger drag of 400 pixels in 1, 7 and 60 reports: every report is a move, the end is one "up", nothing else
    for (int reports : { 1, 7, 60 }) {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 100, 50, 1000);
        for (int i = 1; i <= reports; ++i) t.move(1, 100 + 400 * i / reports, 50);
        t.up(1, 500, 50, 1000 + 100);
        check(r.count("down") == 1 && r.count("move") == reports && r.count("up") == 1 && r.count("abort") == 0 && r.count("double") == 0,
            "drag in " + std::to_string(reports) + " reports: one down, " + std::to_string(reports) + " moves, one up");
        check(r.last_x == 500, "drag in " + std::to_string(reports) + " reports: the last move is where the finger is");
        check(!t.active(), "drag: no finger left");
    }
    // a tap then a second tap within the time and distance: the second is a double tap, not a second pin
    {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 200, 80, 1000);
        t.up(1, 200, 80, 1050);
        t.down(2, 204, 82, 1300);
        t.up(2, 204, 82, 1350);
        check(r.count("down") == 1 && r.count("double 204,82") == 1, "two quick taps: pin, then a double tap");
    }
    // too slow, or too far apart: two ordinary taps
    {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 200, 80, 1000);
        t.up(1, 200, 80, 1050);
        t.down(2, 200, 80, 1700);
        t.up(2, 200, 80, 1750);
        check(r.count("down") == 2 && r.count("double") == 0, "two slow taps are two taps");
        Recorder r2;
        touch::ChartTouchTracker t2(r2, 500, 24, 12);
        t2.down(1, 200, 80, 1000);
        t2.up(1, 200, 80, 1050);
        t2.down(2, 400, 80, 1200);
        t2.up(2, 400, 80, 1250);
        check(r2.count("down") == 2 && r2.count("double") == 0, "two taps far apart are two taps");
    }
    // a drag is never a tap for the double-tap rule
    {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 200, 80, 1000);
        t.move(1, 300, 80);
        t.up(1, 300, 80, 1100);
        t.down(2, 300, 80, 1200);
        t.up(2, 300, 80, 1250);
        check(r.count("double") == 0 && r.count("down") == 2, "a tap right after a drag is no double tap");
    }
    // two fingers: the drag is aborted (no pin), the pinch follows the distance, the finger left over does not drag
    {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 100, 100, 1000);
        t.move(1, 110, 100);
        t.down(2, 300, 100, 1050);
        check(r.count("abort") == 1 && r.count("pinch-begin") == 1, "second finger: drag aborted, pinch begins");
        t.move(2, 400, 100);
        check(r.count("pinch") == 2 && r.last_distance == 290, "pinch follows the distance (290 px)");
        int moves = r.count("move");
        t.up(2, 400, 100, 1200);
        t.move(1, 150, 100);
        t.up(1, 150, 100, 1300);
        check(r.count("move") == moves && r.count("up") == 0 && r.count("down") == 1, "the finger left after a pinch neither drags nor pins");
        t.down(3, 50, 50, 1900);
        check(r.count("down") == 2, "a new touch after the pinch drags again");
    }
    // a cancelled touch ends the drag without a pin
    {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 100, 100, 1000);
        t.move(1, 150, 100);
        t.cancel(1);
        check(r.count("abort") == 1 && r.count("up") == 0 && !t.active(), "cancelled touch: abort, no pin");
    }
    // a third finger is ignored; an unknown finger changes nothing
    {
        Recorder r;
        touch::ChartTouchTracker t(r, 500, 24, 12);
        t.down(1, 100, 100, 1000);
        t.down(2, 200, 100, 1010);
        t.down(3, 300, 100, 1020);
        t.move(9, 5, 5);
        t.up(9, 5, 5, 1030);
        check(t.finger_count() == 2 && !t.has(3) && !t.has(9), "a third and an unknown finger are ignored");
    }
}

// The system functions of the pointer API are loaded without crashing and refuse an unknown pointer (no hardware).
void test_pointer_api()
{
    touch::PointerApi& api = touch::pointer_api();
    check(api.type_of != nullptr && api.position_of != nullptr, "the pointer API is set");
    UINT type = 0;
    POINT p = {};
    bool contact = false;
    check(!api.type_of(0x7FFFFFF0u, &type), "an unknown pointer has no type");
    check(!api.position_of(0x7FFFFFF0u, &p, &contact), "an unknown pointer has no position");
}

} // namespace

int main()
{
    test_chart_tracker();
    test_pointer_api();
    test_signature();
    test_scrub_pointer();
    test_drag_matches_mouse();
    test_drag_is_distance_not_speed();
    test_back_to_start();
    std::printf("midibn-touch-tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
