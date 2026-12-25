// The Track routing editor's window (v1 TrackRoutingForm): control ids and the
// test-only messages the dialog answers. show_track_routing_dialog() is declared in
// companion.h.
#pragma once

#include "companion.h"

namespace midibn {
namespace ui {

const wchar_t kRoutingDialogClass[] = L"MidiBnRoutingDialog";

// Control ids (Apply is IDOK, Cancel is IDCANCEL).
enum RoutingDialogControlId {
    RdCapacity = 102, RdCapacitySpin = 103,
    RdPercussion = 104,             // the "Keep channel 10 for drums" tick box (ticked = percussion index 0)
    RdMoreChoices = 105,            // the "More choices" fold button
    RdUsableFirst = 110,            // ... 110 + 15
    RdLanes = 130, RdPreview = 132, RdStatus = 133, RdConfirm = 134, RdOriginal = 135,
    RdDetails = 136,                // the "Full plan details" fold button
    RdProgress = 137,               // the moving bar in the banner while Calculating
    RdTierFirst = 140,              // ... 142: the three "what may change" choices (radio buttons)
    RdFixFirst = 150,               // ... 157: the banner's fix buttons
    RdFilterFirst = 160,            // ... 163: All, Changed, Left out, Problems
    RdPlaysOn = 170                 // the in-row "Plays on" drop-down
};

// Test-only messages (posted/sent by a driving thread; a normal session never uses them).
const UINT WM_ROUTING_STATE = WM_APP + 40;       // returns: bit 0 plan pending, 1 Apply enabled, 2 confirmation visible, 3 plan failed, 4 closed
const UINT WM_ROUTING_SCREENSHOT = WM_APP + 41;  // lParam = const wchar_t* BMP path; returns 1 when written
const UINT WM_ROUTING_ROWS = WM_APP + 42;        // returns the number of lane rows shown
const UINT WM_ROUTING_EDIT = WM_APP + 43;        // wParam = shown row: opens its "Plays on" drop-down (RdPlaysOn); returns 1 when shown
const UINT WM_ROUTING_BANNER = WM_APP + 44;      // returns the banner state (RoutingBannerState) | fix-button count << 8

} // namespace ui
} // namespace midibn
