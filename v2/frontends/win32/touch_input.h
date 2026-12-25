// Touch helpers shared by the Win32 windows (header only, no state of its own).
//
// A finger on a touch screen reaches a classic window as ordinary mouse messages (Windows "promotes" the touch). Two
// things differ from a real mouse and are handled here:
//
//  1. A mouse message that came from a finger or a pen carries a signature in GetMessageExtraInfo(). That is how the
//     code tells a finger from a mouse, because a finger has no pointer that can be moved from the program.
//  2. The "scrub" gestures (the Channels cells and the number boxes) are relative: v1 keeps the pointer in place by
//     setting it back to where the drag started after every step and applies only the distance moved since then.
//     A finger cannot be set back. Setting the (hidden) cursor back changes nothing for the finger, so the next
//     movement report still says "the finger is that far from the start" and the same distance would be applied again
//     and again: the value ran to its minimum or maximum as soon as the finger left the touch point. `ScrubPointer`
//     turns a finger's absolute positions into the same sequence of positions a warped mouse would have reported, so
//     the same distance maps to the same value change with mouse and finger.
//
// Gestures (Analysis chart): `configure_graph_gestures` keeps the system from taking a one-finger drag away from the
// chart as a "pan gesture" (the chart pans itself with the same code as a mouse drag) and leaves the pinch (zoom)
// gesture on.
#pragma once

#include <windows.h>

#include <cmath>
#include <cstdint>

namespace midibn {
namespace ui {
namespace touch {

// Windows marks mouse messages made from touch or pen input with 0xFF5157xx in the extra information (the low byte
// 0x80 marks touch, 0x00 pen; both have no movable pointer).
inline bool extra_info_is_touch_or_pen(LPARAM extra)
{
    return (static_cast<uint32_t>(static_cast<uintptr_t>(extra)) & 0xFFFFFF00u) == 0xFF515700u;
}

// True while the mouse message being handled was made from a finger or a pen.
inline bool message_from_touch_or_pen() { return extra_info_is_touch_or_pen(GetMessageExtraInfo()); }

// Turns the absolute positions of a finger into the positions a mouse would have reported if it had been set back to
// the anchor after every step (the warping scrub). Pure arithmetic; no Windows calls.
class ScrubPointer {
public:
    // The finger position at the moment the scrub starts: the anchor (where a mouse would be held).
    void start(POINT pointer)
    {
        anchor_ = pointer;
        last_ = pointer;
    }
    // The finger is now at `pointer`. Returns anchor + (movement since the previous call).
    POINT relative_position(POINT pointer)
    {
        POINT result = { anchor_.x + (pointer.x - last_.x), anchor_.y + (pointer.y - last_.y) };
        last_ = pointer;
        return result;
    }
    // The movement since the previous call (the same pixels as the pointer position); also advances.
    POINT step(POINT pointer)
    {
        POINT result = { pointer.x - last_.x, pointer.y - last_.y };
        last_ = pointer;
        return result;
    }
    POINT anchor() const { return anchor_; }

private:
    POINT anchor_ = {};
    POINT last_ = {};
};

// ---- gesture configuration (Windows 7 and later; loaded at run time, nothing happens on XP and Vista) -----------

struct GestureConfigLocal {   // the layout of GESTURECONFIG
    DWORD id;
    DWORD want;
    DWORD block;
};
typedef BOOL(WINAPI* SetGestureConfigFn)(HWND, DWORD, UINT, GestureConfigLocal*, UINT);

const DWORD kGidZoom = 3, kGidPan = 4, kGidRotate = 5;
const DWORD kGcZoom = 0x1;
const DWORD kGcPanAll = 0x1 | 0x2 | 0x4 | 0x8 | 0x10;   // pan, single-finger vertical / horizontal, gutter, inertia
const DWORD kGcRotate = 0x1;

// The chart wants the pinch and nothing else: pan (one or two fingers, with inertia) and rotate are blocked, so the
// system does not take a one-finger drag over as a gesture, and the drag arrives as mouse messages like a mouse drag.
inline void configure_graph_gestures(HWND window)
{
    HMODULE user = GetModuleHandleW(L"user32.dll");
    if (!user) return;
    SetGestureConfigFn set = reinterpret_cast<SetGestureConfigFn>(GetProcAddress(user, "SetGestureConfig"));
    if (!set) return;
    GestureConfigLocal config[3] = { { kGidZoom, kGcZoom, 0 }, { kGidPan, 0, kGcPanAll }, { kGidRotate, 0, kGcRotate } };
    set(window, 0, 3, config, sizeof(GestureConfigLocal));
}

// ---- pointer messages (Windows 8 and later): the chart reads its fingers directly ---------------------------------------
//
// Prompt 016 step 3.4. Windows turns a finger into mouse messages only when the program passes the pointer message to
// DefWindowProc, and it does so with its own rules: it decides when a drag is a "pan", merges and delays reports, and
// differs between touch drivers (a precision touch pad digitizer such as the laptop's ELAN, an infrared overlay such as
// the CVTouch, a pen). A program that handles WM_POINTERDOWN / UPDATE / UP itself gets every finger report with its
// own position, whatever the driver, and no mouse messages are made from them. The chart does that for fingers and pens
// (type PT_TOUCH, PT_PEN); mouse and touchpad pointers still go to DefWindowProc and arrive as ordinary mouse messages.

const UINT kWmPointerUpdate = 0x0245, kWmPointerDown = 0x0246, kWmPointerUp = 0x0247, kWmPointerCaptureChanged = 0x024C;
const UINT kPtTouch = 2, kPtPen = 3;

// What a program may ask Windows about a pointer. The real functions are loaded at run time (the XP build never has
// them); the tests replace them with a script.
struct PointerApi {
    // The type (kPtTouch ...) of the pointer; false when unknown.
    bool (*type_of)(UINT id, UINT* type) = nullptr;
    // The screen position of the pointer and whether it is in contact; false when unknown.
    bool (*position_of)(UINT id, POINT* screen, bool* in_contact) = nullptr;
};

struct PointerInfoLocal {   // the layout of POINTER_INFO (winuser.h)
    UINT pointerType;
    UINT32 pointerId;
    UINT32 frameId;
    UINT32 pointerFlags;
    HANDLE sourceDevice;
    HWND hwndTarget;
    POINT ptPixelLocation;
    POINT ptHimetricLocation;
    POINT ptPixelLocationRaw;
    POINT ptHimetricLocationRaw;
    DWORD dwTime;
    UINT32 historyCount;
    INT32 inputData;
    DWORD dwKeyStates;
    UINT64 performanceCount;
    UINT buttonChangeType;
};
const UINT32 kPointerFlagInContact = 0x00000004;

namespace detail {
typedef BOOL(WINAPI* GetPointerTypeFn)(UINT32, UINT*);
typedef BOOL(WINAPI* GetPointerInfoFn)(UINT32, PointerInfoLocal*);
inline GetPointerTypeFn& type_fn() { static GetPointerTypeFn f = nullptr; return f; }
inline GetPointerInfoFn& info_fn() { static GetPointerInfoFn f = nullptr; return f; }
inline bool load_pointer_functions()
{
    static bool tried = false;
    if (!tried) {
        tried = true;
        HMODULE user = GetModuleHandleW(L"user32.dll");
        if (user) {
            type_fn() = reinterpret_cast<GetPointerTypeFn>(GetProcAddress(user, "GetPointerType"));
            info_fn() = reinterpret_cast<GetPointerInfoFn>(GetProcAddress(user, "GetPointerInfo"));
        }
    }
    return type_fn() != nullptr && info_fn() != nullptr;
}
inline bool system_type_of(UINT id, UINT* type) { return load_pointer_functions() && type_fn()(id, type) != FALSE; }
inline bool system_position_of(UINT id, POINT* screen, bool* inContact)
{
    PointerInfoLocal info = {};
    if (!load_pointer_functions() || info_fn()(id, &info) == FALSE) return false;
    *screen = info.ptPixelLocation;
    *inContact = (info.pointerFlags & kPointerFlagInContact) != 0;
    return true;
}
} // namespace detail

// The functions in use (the system's unless a test replaced them).
inline PointerApi& pointer_api()
{
    static PointerApi api = { detail::system_type_of, detail::system_position_of };
    return api;
}

inline bool is_pointer_message(UINT message)
{
    return message == kWmPointerDown || message == kWmPointerUpdate || message == kWmPointerUp || message == kWmPointerCaptureChanged;
}

// For windows whose finger handling is written for mouse messages marked as touch (the Channels grid, the number boxes:
// their scrub code reads GetMessageExtraInfo and the position of the message). Windows made those messages itself from
// the finger and mixed them with unmarked, wrongly placed mouse messages (a real test with an injected touch point showed
// extra-info values 0xFF5157B2, 0xB2, 0xFF515700 and 0 in one drag, and positions that were not the finger's), which fed
// the scrub with false distances. Here the finger is read from the pointer message and handed to the window as the
// mouse messages it understands (marked as touch, positioned at the finger); the pointer message is not passed on, so
// Windows makes no mouse messages of its own from it. One finger at a time; a second finger and mouse or touchpad
// pointers are left alone (returns false). Returns true when the message was handled (the caller returns 0).
inline bool forward_pointer_as_mouse(HWND window, UINT message, WPARAM wParam)
{
    if (!is_pointer_message(message)) return false;
    PointerApi& api = pointer_api();
    const UINT id = LOWORD(wParam);
    UINT type = 0;
    if (!api.type_of || !api.position_of || !api.type_of(id, &type) || (type != kPtTouch && type != kPtPen)) return false;
    static const wchar_t kProp[] = L"MidiBnTouchPointer";
    const INT_PTR current = reinterpret_cast<INT_PTR>(GetPropW(window, kProp));   // id + 1 of the finger in use, 0 = none
    const bool mine = current == static_cast<INT_PTR>(id) + 1;
    POINT point = {};
    bool contact = false;
    if (message == kWmPointerCaptureChanged) {
        if (mine) {
            RemovePropW(window, kProp);
            SetMessageExtraInfo(static_cast<LPARAM>(0xFF515780u));
            SendMessageW(window, WM_CAPTURECHANGED, 0, 0);
            SetMessageExtraInfo(0);
        }
        return mine;
    }
    if (!api.position_of(id, &point, &contact)) return false;
    ScreenToClient(window, &point);
    const LPARAM position = MAKELPARAM(static_cast<WORD>(point.x), static_cast<WORD>(point.y));
    UINT mouse = 0;
    WPARAM keys = 0;
    if (message == kWmPointerDown) {
        if (current != 0) return true;   // a second finger is ignored
        SetPropW(window, kProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(id) + 1));
        mouse = WM_LBUTTONDOWN;
        keys = MK_LBUTTON;
    } else {
        if (!mine) return false;   // a pen hovering above the screen, or a finger already ignored
        if (message == kWmPointerUp || !contact) {
            RemovePropW(window, kProp);
            mouse = WM_LBUTTONUP;
        } else {
            mouse = WM_MOUSEMOVE;
            keys = MK_LBUTTON;
        }
    }
    SetMessageExtraInfo(static_cast<LPARAM>(0xFF515780u));
    SendMessageW(window, mouse, keys, position);
    SetMessageExtraInfo(0);
    return true;
}

// True while a finger started through forward_pointer_as_mouse is down on the window. During that time the window gets
// the finger's marked mouse messages, and also the real mouse's (a real mouse that moves, or the system moving its
// pointer, sends unmarked messages with other positions to a window that holds the capture); those must not reach the
// gesture. `ignore_stray_mouse` is true for a mouse message of that kind: the caller drops it.
inline bool finger_in_use(HWND window) { return GetPropW(window, L"MidiBnTouchPointer") != nullptr; }
inline bool ignore_stray_mouse(HWND window, UINT message)
{
    if (message != WM_MOUSEMOVE && message != WM_LBUTTONDOWN && message != WM_LBUTTONDBLCLK && message != WM_LBUTTONUP) return false;
    if (!finger_in_use(window) || message_from_touch_or_pen()) return false;
    // A real mouse click is a real person using the mouse: it ends any finger state that was left behind (a lift that never arrived).
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        RemovePropW(window, L"MidiBnTouchPointer");
        return false;
    }
    return true;
}

// What the chart does with fingers, as a sink the window-independent tracker below calls.
class ChartTouchSink {
public:
    virtual ~ChartTouchSink() {}
    virtual void touch_down(int x, int y) = 0;      // one finger starts a drag (the model's mouse down)
    virtual void touch_move(int x, int y) = 0;      // the finger moves (pan)
    virtual void touch_up(int x, int y) = 0;        // the finger lifts after a drag or a tap (pins on a tap)
    virtual void touch_abort() = 0;                 // the drag ends without pinning (second finger, cancelled touch)
    virtual void touch_double_tap(int x, int y) = 0;
    // Two fingers: `distance` apart (pixels), centred at (x, y); `begin` on the first report of a pinch.
    virtual void touch_pinch(unsigned distance, bool begin, int x, int y) = 0;
};

// Follows up to two fingers on the chart and turns them into: one finger = drag (pan) or tap (pin), two taps in a row =
// seek, two fingers = pinch. Pure logic (no Windows calls, times in milliseconds), so a test can run any finger script.
class ChartTouchTracker {
public:
    ChartTouchTracker(ChartTouchSink& sink, int doubleTapMs, int doubleTapSlop, int tapSlop)
        : sink_(sink), double_ms_(doubleTapMs), double_slop_(doubleTapSlop), tap_slop_(tapSlop) {}

    bool active() const { return count_ > 0; }
    bool has(unsigned id) const { return find(id) >= 0; }
    int finger_count() const { return count_; }

    void down(unsigned id, int x, int y, unsigned timeMs)
    {
        if (find(id) >= 0) return;
        if (count_ >= 2) return;   // a third finger is ignored
        Finger& f = fingers_[count_++];
        f = Finger{ id, x, y, x, y, timeMs, false };
        if (count_ == 1) {
            ignoring_ = false;
            moved_ = false;
            if (have_tap_ && timeMs - tap_time_ <= static_cast<unsigned>(double_ms_) && close_to(x, y, tap_x_, tap_y_, double_slop_)) {
                have_tap_ = false;
                double_tapped_ = true;
                sink_.touch_double_tap(x, y);
            } else {
                double_tapped_ = false;
                sink_.touch_down(x, y);
            }
        } else {
            // the second finger: the one-finger drag ends without a pin, the pinch begins
            if (!double_tapped_ && !ignoring_) sink_.touch_abort();
            have_tap_ = false;
            pinching_ = true;
            ignoring_ = true;
            pinch(true);
        }
    }

    void move(unsigned id, int x, int y)
    {
        int i = find(id);
        if (i < 0) return;
        fingers_[i].x = x;
        fingers_[i].y = y;
        if (pinching_ && count_ == 2) { pinch(false); return; }
        if (ignoring_ || double_tapped_) return;
        if (!close_to(x, y, fingers_[i].start_x, fingers_[i].start_y, tap_slop_)) moved_ = true;
        sink_.touch_move(x, y);
    }

    void up(unsigned id, int x, int y, unsigned timeMs)
    {
        int i = find(id);
        if (i < 0) return;
        bool single = count_ == 1;
        // The system may merge finger reports: the lift carries the last position, so the chart is moved there first.
        if (single && !ignoring_ && !double_tapped_ && (x != fingers_[i].x || y != fingers_[i].y)) {
            if (!close_to(x, y, fingers_[i].start_x, fingers_[i].start_y, tap_slop_)) moved_ = true;
            sink_.touch_move(x, y);
        }
        fingers_[i].x = x;
        fingers_[i].y = y;
        if (single && !ignoring_ && !double_tapped_) {
            sink_.touch_up(x, y);
            if (!moved_ && close_to(x, y, fingers_[i].start_x, fingers_[i].start_y, tap_slop_)) {
                have_tap_ = true;
                tap_time_ = timeMs;
                tap_x_ = x;
                tap_y_ = y;
            } else {
                have_tap_ = false;
            }
        } else if (single && double_tapped_) {
            sink_.touch_up(-100000, -100000);   // the model's mouse is not down after a double tap: nothing happens
        }
        remove(i);
        if (count_ < 2) pinching_ = false;
        // the finger left after a pinch does not start a drag: ignoring_ stays until every finger is up
        if (count_ == 0) { ignoring_ = false; double_tapped_ = false; }
    }

    // The system cancelled a pointer (the touch was interrupted).
    void cancel(unsigned id)
    {
        int i = find(id);
        if (i < 0) return;
        if (count_ == 1 && !ignoring_) sink_.touch_abort();
        have_tap_ = false;
        remove(i);
        if (count_ < 2) pinching_ = false;
        if (count_ == 0) { ignoring_ = false; double_tapped_ = false; }
        else ignoring_ = true;
    }

private:
    struct Finger {
        unsigned id;
        int x, y, start_x, start_y;
        unsigned time;
        bool unused;
    };
    static bool close_to(int x, int y, int px, int py, int slop)
    {
        int dx = x - px, dy = y - py;
        return dx * dx + dy * dy <= slop * slop;
    }
    int find(unsigned id) const
    {
        for (int i = 0; i < count_; ++i) if (fingers_[i].id == id) return i;
        return -1;
    }
    void remove(int i)
    {
        for (int k = i; k + 1 < count_; ++k) fingers_[k] = fingers_[k + 1];
        --count_;
    }
    void pinch(bool begin)
    {
        int dx = fingers_[0].x - fingers_[1].x, dy = fingers_[0].y - fingers_[1].y;
        unsigned distance = static_cast<unsigned>(std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dy) * dy) + 0.5);
        sink_.touch_pinch(distance, begin, (fingers_[0].x + fingers_[1].x) / 2, (fingers_[0].y + fingers_[1].y) / 2);
    }

    ChartTouchSink& sink_;
    int double_ms_, double_slop_, tap_slop_;
    Finger fingers_[2] = {};
    int count_ = 0;
    bool moved_ = false, pinching_ = false, ignoring_ = false, double_tapped_ = false, have_tap_ = false;
    unsigned tap_time_ = 0;
    int tap_x_ = 0, tap_y_ = 0;
};

} // namespace touch
} // namespace ui
} // namespace midibn
