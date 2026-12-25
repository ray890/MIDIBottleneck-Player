// The Track routing editor (v1 TrackRoutingForm, redesigned in P19): a modal, resizable dialog that
// edits a session-only route and hands the result to the controller. All decisions live in
// app::RoutingDialogModel and every word comes from the shared plain view (routing_plain_view.h);
// this file is windows, layout and the planner's worker thread.
//
// Layout (routedesign/design.md 3.8): the intro line; two questions side by side ("How many
// channels can your output use?" with "More choices" folded, and "When parts don't fit, what may
// change?" with three choices); the coloured result banner full width with its fix buttons; "Parts
// of the song" with four filters and the list (the "Plays on" cell opens a drop-down); "Full plan
// details" folded under it; the bottom bar (tick box or note, Turn routing off, Apply, Cancel).
//
// The plan is computed on a worker thread (platform services) so the window stays responsive on
// big songs. One job runs at a time; when a setting changes while a job runs, the finished result
// is discarded (generation counter) and a job for the newest settings starts. While a plan is
// pending the banner shows "Working out the plan" with a moving bar and the seconds so far.
#include "routing_dialog.h"
#include "stay_in_back.h"   //

#include "lane_grid.h"
#include "controls.h"

#include "midibn/app/help_text.h"
#include "midibn/app/routing_dialog_model.h"
#include "midibn/app/routing_plain_view.h"

#include <commctrl.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace midibn {
namespace ui {

namespace {

using app::RoutingWords;

const UINT WM_PLAN_DONE = WM_APP + 30;
const UINT_PTR kCapacityTimer = 0x7411;
const UINT_PTR kBannerTimer = 0x7412;
const UINT_PTR kTurnOffTool = 0x5151;   // the tooltip tool over "Turn routing off" (a disabled button gets no mouse)
const int kFixButtons = 8;

std::wstring w16(const std::u16string& text)
{
    return std::wstring(reinterpret_cast<const wchar_t*>(text.data()), text.size());
}

std::wstring w16(const char16_t* text)
{
    return text ? std::wstring(reinterpret_cast<const wchar_t*>(text)) : std::wstring();
}

// The planner thread's hand-off to the window.
struct Mailbox {
    std::mutex mutex;
    bool has = false;
    bool closed = false;
    uint64_t generation = 0;
    std::shared_ptr<const routing::CompiledTrackRoute> route;
    bool failed = false;
    std::string message;
};

struct Dialog {
    CompanionHost* host = nullptr;
    UiContext* ctx = nullptr;
    std::shared_ptr<const Song> song;
    std::unique_ptr<app::RoutingDialogModel> model;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    bool running = false;

    HWND window = nullptr;
    HWND intro = nullptr;
    // question 1
    HWND q1 = nullptr, capacity_label = nullptr, capacity = nullptr, spin = nullptr, drums = nullptr, summary = nullptr;
    HWND more = nullptr, usable_label = nullptr, usable[16] = {};
    int named[16] = {};                 // the screen reader name each channel box has: 0 none, 1 "Channel N", 2 with "used by this plan"
    // question 2
    HWND q2 = nullptr, tier[3] = {}, tier_note[3] = {};
    // banner
    HWND progress = nullptr, fix[kFixButtons] = {};
    // parts
    HWND parts_heading = nullptr, filter_button[4] = {};
    LaneGrid grid;
    HWND editor = nullptr;
    int editor_row = -1;            // the model row the open drop-down edits
    HWND details = nullptr, preview = nullptr;
    // bottom bar
    HWND confirm = nullptr, note = nullptr, original = nullptr, apply = nullptr, cancel = nullptr;
    TooltipHost tips;
    std::wstring turn_off_tip;
    HFONT mono = nullptr;
    int combo_h = 0;

    bool syncing = false;
    bool done = false;
    bool apply_requested = false;
    bool more_open = false;
    bool details_open = false;
    app::RoutingFilter filter = app::RoutingFilter::All;
    std::vector<app::RoutingPartRow> parts;
    app::RoutingBanner banner;
    RECT banner_rect = {};
    bool was_pending = false;
    DWORD pending_since = 0;   // GetTickCount: GetTickCount64 does not exist on Windows XP
    int min_width = 0, min_height = 0;
    int base_min_width = 0;   // the scaled v1 floor; min_width also covers what the controls need
    int spin_w = 0;           // the channel-count arrows' real width
};

bool g_class_registered = false;

HFONT make_mono_font(UiContext& ctx)
{
    // v1 UiScaleFont.CreateMonospace(8.5F): Consolas (Lucida Console below 100%), 8.5 pt at the scale.
    double points = 8.5 * ctx.scale_percent() / 100.0;
    if (ctx.scale_percent() == 50) points = std::max(points, 6.0);
    else if (ctx.scale_percent() == 75) points = std::max(points, 7.0);
    const wchar_t* face = ctx.scale_percent() < 100 ? L"Lucida Console" : L"Consolas";
    if (!UiContext::font_exists(face)) face = UiContext::font_exists(L"Consolas") ? L"Consolas" : L"Courier New";
    LOGFONTW logfont = {};
    wcsncpy_s(logfont.lfFaceName, face, _TRUNCATE);
    logfont.lfHeight = -static_cast<LONG>(points * ctx.dpi() / 72.0 + 0.5);
    logfont.lfWeight = FW_NORMAL;
    logfont.lfCharSet = DEFAULT_CHARSET;
    logfont.lfQuality = CLEARTYPE_QUALITY;
    apply_pixel_font(logfont, ctx.scale_percent(), ctx.dpi());   // 50 %: the pixel font
    return CreateFontIndirectW(&logfont);
}

int measure_wrapped(HFONT font, const std::wstring& text, int width)
{
    if (text.empty()) return 0;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    RECT rect = { 0, 0, std::max(1, width), 0 };
    midibn::ui::draw_text(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return rect.bottom - rect.top;
}

bool high_contrast()
{
    HIGHCONTRASTW contrast = { sizeof(contrast) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

HWND make_child(Dialog& d, const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD exStyle = 0)
{
    HWND window = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, d.window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(d.ctx->ui_font()), TRUE);
    attach_scaled_button(window, d.ctx);   // check boxes draw at the Application scale (no-op for other controls)
    return window;
}

HWND make_label(Dialog& d, const std::wstring& text, bool bold = false, DWORD extra = 0)
{
    HWND label = make_child(d, L"STATIC", text.c_str(), SS_LEFT | SS_NOPREFIX | extra, -1);
    if (bold) SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(d.ctx->ui_bold_font()), TRUE);
    return label;
}

// (project decision of 12-17: resizing the window's width "causes the grey text to leave behind garbage pixels instead
// of word-wrapping properly"): a STATIC whose width changes repaints only the strip that became uncovered, so the text wrapped
// anew was drawn over the old wrap. A wrapped label is repainted whole after every move.
void move_wrapped(HWND label, int x, int y, int w, int h)
{
    MoveWindow(label, x, y, w, h, TRUE);
    InvalidateRect(label, nullptr, TRUE);
}

std::wstring fold_text(int scalePercent, bool open, const char16_t* words)
{
    return std::wstring(open ? label_triangle_down(scalePercent) : label_triangle_right(scalePercent)) + L" " + w16(words);
}

void layout(Dialog& d);

// ------------------------------------------------------------------ view updates

// The list shows the rows that match the filter; each keeps its model row index in `source`.
void refresh_grid(Dialog& d)
{
    std::array<int32_t, 4> counts = app::routing_filter_counts(d.parts);
    for (int i = 0; i < 4; ++i) {
        SetWindowTextW(d.filter_button[i], w16(app::routing_filter_label(static_cast<app::RoutingFilter>(i), counts[static_cast<size_t>(i)])).c_str());
        SendMessageW(d.filter_button[i], BM_SETCHECK, static_cast<int>(d.filter) == i ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    std::vector<LaneGridRow> rows;
    rows.reserve(d.parts.size());
    int selected = -1;
    for (size_t i = 0; i < d.parts.size(); ++i) {
        const app::RoutingPartRow& source = d.parts[i];
        if (!app::routing_row_matches(source, d.filter)) continue;
        LaneGridRow row;
        row.cells[0] = w16(source.part);
        row.cells[1] = w16(source.instrument);
        row.cells[2] = w16(source.notes);
        row.cells[3] = w16(source.plays_on);
        row.cells[4] = w16(source.what_happens);
        row.tips[1] = w16(source.instrument_tip);
        row.tips[2] = w16(source.notes_tip);
        row.tips[4] = w16(source.what_happens_tip);
        row.style = static_cast<int>(source.style);
        row.source = static_cast<int>(i);
        if (row.source == d.model->selected_row()) selected = static_cast<int>(rows.size());
        rows.push_back(std::move(row));
    }
    bool wasSyncing = d.syncing;
    d.syncing = true;
    d.grid.set_rows(std::move(rows), selected);
    d.syncing = wasSyncing;
    layout(d);   // the filter labels' widths follow the counts
}

// The banner: state, words and fix buttons. `relayout` false only for the once-a-second refresh of the seconds.
void refresh_banner(Dialog& d, bool relayout)
{
    const app::RoutingDialogModel& model = *d.model;
    int64_t elapsed = model.plan_pending() ? static_cast<int64_t>((GetTickCount() - d.pending_since) / 1000) : 0;
    d.banner = app::routing_banner(model, elapsed);
    bool calculating = d.banner.state == app::RoutingBannerState::Calculating;
    if (!relayout) {
        InvalidateRect(d.window, &d.banner_rect, FALSE);
        return;
    }
    for (int i = 0; i < kFixButtons; ++i) {
        bool shown = i < static_cast<int>(d.banner.fixes.size());
        if (shown) SetWindowTextW(d.fix[i], w16(d.banner.fixes[static_cast<size_t>(i)].label).c_str());
        ShowWindow(d.fix[i], shown ? SW_SHOWNA : SW_HIDE);
    }
    ShowWindow(d.progress, calculating ? SW_SHOWNA : SW_HIDE);
    SendMessageW(d.progress, PBM_SETMARQUEE, calculating ? TRUE : FALSE, 30);
    if (calculating) SetTimer(d.window, kBannerTimer, 1000, nullptr);
    else KillTimer(d.window, kBannerTimer);
    layout(d);
}

// Everything that follows from the model's current state and not from a new plan: the intro and
// channel lines, the banner, the tick box or note, Apply and "Turn routing off".
void refresh_state(Dialog& d)
{
    const app::RoutingDialogModel& model = *d.model;
    bool wasSyncing = d.syncing;
    d.syncing = true;
    if (model.plan_pending() && !d.was_pending) d.pending_since = GetTickCount();
    d.was_pending = model.plan_pending();
    SetWindowTextW(d.intro, w16(app::routing_intro(model)).c_str());
    SetWindowTextW(d.summary, w16(app::routing_channels_summary(model)).c_str());
    bool visible = model.lossy_confirmation_visible();
    SetWindowTextW(d.confirm, w16(app::routing_confirmation_text(model)).c_str());
    ShowWindow(d.confirm, visible ? SW_SHOW : SW_HIDE);
    EnableWindow(d.confirm, visible);
    SendMessageW(d.confirm, BM_SETCHECK, model.lossy_confirmation_checked() ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(d.note, w16(app::routing_apply_note(model)).c_str());
    ShowWindow(d.note, visible ? SW_HIDE : SW_SHOW);
    EnableWindow(d.apply, model.apply_enabled());
    EnableWindow(d.original, model.original_enabled());
    d.syncing = wasSyncing;
    refresh_banner(d, true);
}

void refresh_option_controls(Dialog& d)
{
    const app::RoutingDialogModel& model = *d.model;
    d.syncing = true;
    for (int i = 0; i < 3; ++i) SendMessageW(d.tier[i], BM_SETCHECK, model.tier_index() == i ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d.drums, BM_SETCHECK, model.percussion_index() == 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d.spin, UDM_SETPOS32, 0, model.capacity());
    for (int channel = 0; channel < 16; ++channel)
        SendMessageW(d.usable[channel], BM_SETCHECK, model.usable()[static_cast<size_t>(channel)] ? BST_CHECKED : BST_UNCHECKED, 0);
    d.syncing = false;
}

// a screen reader said only "5" for a channel's box, and nothing of the dot and the bold type of a channel in use.
void name_channel_box(Dialog& d, int channel, bool used)
{
    int& now = d.named[channel];
    if (now == (used ? 2 : 1)) return;
    now = used ? 2 : 1;
    set_screen_reader_name(d.usable[channel], L"Channel " + std::to_wstring(channel + 1) + (used ? L", used by this plan" : L""));
}

// A new plan (or failure) arrived: rows, details, the bold "used" channel boxes.
void refresh_plan(Dialog& d)
{
    const app::RoutingDialogModel& model = *d.model;
    d.parts = app::routing_part_rows(model);
    d.syncing = true;
    SetWindowTextW(d.preview, w16(model.preview()).c_str());
    for (int channel = 0; channel < 16; ++channel) {
        bool used = model.used()[static_cast<size_t>(channel)];
        wchar_t label[16];
        swprintf_s(label, used ? L"%d •" : L"%d", channel + 1);
        SetWindowTextW(d.usable[channel], label);
        name_channel_box(d, channel, used);
        SendMessageW(d.usable[channel], WM_SETFONT, reinterpret_cast<WPARAM>(used ? d.ctx->ui_bold_font() : d.ctx->ui_font()), TRUE);
    }
    d.syncing = false;
    refresh_grid(d);
    refresh_state(d);
}

// ------------------------------------------------------------------ planner thread

void deliver(Mailbox& box, uint64_t generation, std::shared_ptr<const routing::CompiledTrackRoute> route, bool failed,
    const std::string& message, HWND window)
{
    std::lock_guard<std::mutex> lock(box.mutex);
    box.generation = generation;
    box.route = std::move(route);
    box.failed = failed;
    box.message = message;
    box.has = true;
    if (!box.closed) PostMessageW(window, WM_PLAN_DONE, 0, 0);
}

void plan_job(Mailbox& box, const routing::RoutingSong& song, const routing::TrackRoutingSettings& settings, uint64_t generation,
    HWND window)
{
    try {
        deliver(box, generation, routing::compile_route(song, settings), false, std::string(), window);
    }
    catch (const models::ModelException& exception) {
        deliver(box, generation, nullptr, true, exception.message, window);
    }
    catch (const std::bad_alloc&) {
        deliver(box, generation, nullptr, true, "There is not enough memory to calculate the routing plan.", window);
    }
    catch (...) {
        deliver(box, generation, nullptr, true, "The routing plan could not be calculated.", window);
    }
}

void handle_plan_done(Dialog& d);

void start_job(Dialog& d)
{
    if (d.running || !d.model->plan_pending()) return;
    uint64_t generation = d.model->generation();
    routing::RoutingSong song = d.model->song();
    routing::TrackRoutingSettings settings = d.model->settings();
    std::shared_ptr<Mailbox> box = d.mailbox;
    std::shared_ptr<const Song> keep = d.song;   // the planner reads this song's store
    HWND window = d.window;
    auto body = [box, keep, song, settings, generation, window]() { plan_job(*box, song, settings, generation, window); };
    platform::PlatformError error;
    std::unique_ptr<platform::Thread> thread;
    if (d.host->controller->services())
        thread = d.host->controller->services()->start_thread(body, platform::ThreadPriority::Normal, "Track routing planner", error);
    if (thread) {
        d.running = true;
        thread->detach();   // the job owns what it uses; closing the dialog never waits for it
        return;
    }
    // No worker thread available: compute here, with the wait cursor.
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    d.running = true;
    body();
    SetCursor(old);
    handle_plan_done(d);
}

void handle_plan_done(Dialog& d)
{
    uint64_t generation = 0;
    std::shared_ptr<const routing::CompiledTrackRoute> route;
    bool failed = false, has = false;
    std::string message;
    {
        std::lock_guard<std::mutex> lock(d.mailbox->mutex);
        has = d.mailbox->has;
        if (has) {
            generation = d.mailbox->generation;
            route = std::move(d.mailbox->route);
            failed = d.mailbox->failed;
            message = d.mailbox->message;
            d.mailbox->has = false;
        }
    }
    if (!has) return;
    d.running = false;
    bool changed = failed ? d.model->plan_failed(generation, message) : d.model->plan_ready(generation, route);
    if (changed) refresh_plan(d);
    if (d.model->plan_pending()) start_job(d);   // the settings changed again while this one ran
}

// A setting changed: show the pending state and plan again.
void after_change(Dialog& d)
{
    refresh_state(d);
    start_job(d);
}

// ------------------------------------------------------------------ capacity field

void commit_capacity(Dialog& d)
{
    KillTimer(d.window, kCapacityTimer);
    wchar_t text[16] = {};
    GetWindowTextW(d.capacity, text, 15);
    wchar_t* end = nullptr;
    long value = text[0] ? wcstol(text, &end, 10) : 0;
    bool valid = text[0] != 0 && end != nullptr && *end == 0;
    if (!valid) value = d.model->capacity();
    value = std::max(1L, std::min(16L, value));
    wchar_t shown[16];
    swprintf_s(shown, L"%ld", value);
    if (wcscmp(shown, text) != 0) {
        d.syncing = true;
        SetWindowTextW(d.capacity, shown);
        d.syncing = false;
    }
    int before = d.model->capacity();
    d.model->set_capacity(static_cast<int>(value));
    if (d.model->capacity() != before) after_change(d);
}

// ------------------------------------------------------------------ the banner

struct BannerColours {
    COLORREF fill, edge, text;
};

BannerColours banner_colours(app::RoutingBannerState state)
{
    if (high_contrast()) return { GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOWTEXT) };
    const COLORREF text = RGB(0x1d, 0x22, 0x28);
    switch (state) {
    case app::RoutingBannerState::FitsExact: return { RGB(0xe3, 0xf4, 0xe6), RGB(0x2e, 0x8a, 0x43), text };
    case app::RoutingBannerState::FitsChanged: return { RGB(0xff, 0xf4, 0xd6), RGB(0xb9, 0x8a, 0x00), text };
    case app::RoutingBannerState::FitsLossy: return { RGB(0xff, 0xe8, 0xd9), RGB(0xc8, 0x64, 0x1e), text };
    case app::RoutingBannerState::CannotFit:
    case app::RoutingBannerState::Failed: return { RGB(0xfd, 0xe3, 0xe3), RGB(0xc4, 0x34, 0x34), text };
    default: return { RGB(0xec, 0xee, 0xf1), RGB(0x8a, 0x92, 0x9c), text };
    }
}

// Places the banner's own controls (moving bar, fix buttons) when `place`; returns its height.
int banner_layout(Dialog& d, int left, int top, int width, bool place)
{
    UiContext& x = *d.ctx;
    const int inner = x.px(8), stripe = x.px(4);
    const int textX = left + stripe + x.px(10), textW = std::max(x.px(40), left + width - inner - textX);
    int y = top + inner;
    y += measure_wrapped(x.ui_bold_font(), w16(d.banner.headline), textW);
    if (!d.banner.text.empty()) y += x.px(2) + measure_wrapped(x.ui_font(), w16(d.banner.text), textW);
    if (d.banner.state == app::RoutingBannerState::Calculating) {
        y += x.px(6);
        if (place) MoveWindow(d.progress, textX, y, std::min(textW, x.px(240)), x.px(8), TRUE);
        y += x.px(8);
    }
    int count = std::min(kFixButtons, static_cast<int>(d.banner.fixes.size()));
    if (count > 0) {
        const int bh = x.font_height() + x.button_padding(10), gap = x.px(6);
        y += x.px(8);
        int bx = textX;
        for (int i = 0; i < count; ++i) {
            int bw = x.text_width(x.ui_font(), w16(d.banner.fixes[static_cast<size_t>(i)].label)) + x.px(24);
            if (bx > textX && bx + bw > textX + textW) { bx = textX; y += bh + gap; }
            if (place) MoveWindow(d.fix[i], bx, y, bw, bh, TRUE);
            bx += bw + gap;
        }
        y += bh;
    }
    return y + inner - top;
}

void paint_banner(Dialog& d, HDC dc)
{
    UiContext& x = *d.ctx;
    RECT r = d.banner_rect;
    if (r.right <= r.left) return;
    BannerColours colours = banner_colours(d.banner.state);
    HBRUSH fill = CreateSolidBrush(colours.fill), edge = CreateSolidBrush(colours.edge);
    FillRect(dc, &r, fill);
    FrameRect(dc, &r, edge);
    RECT stripe = { r.left, r.top, r.left + x.px(4), r.bottom };
    FillRect(dc, &stripe, edge);
    DeleteObject(fill);
    DeleteObject(edge);
    const int inner = x.px(8);
    RECT text = { r.left + x.px(4) + x.px(10), r.top + inner, r.right - inner, r.bottom - inner };
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, colours.text);
    HGDIOBJ old = SelectObject(dc, x.ui_bold_font());
    std::wstring headline = w16(d.banner.headline), body = w16(d.banner.text);
    RECT measured = text;
    midibn::ui::draw_text(dc, headline.c_str(), static_cast<int>(headline.size()), &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    midibn::ui::draw_text(dc, headline.c_str(), static_cast<int>(headline.size()), &text, DT_WORDBREAK | DT_NOPREFIX);
    if (!body.empty()) {
        SelectObject(dc, x.ui_font());
        text.top = measured.bottom + x.px(2);
        midibn::ui::draw_text(dc, body.c_str(), static_cast<int>(body.size()), &text, DT_WORDBREAK | DT_NOPREFIX);
    }
    SelectObject(dc, old);
}

// ------------------------------------------------------------------ layout

void layout(Dialog& d)
{
    if (!d.window || !d.grid.hwnd() || !d.cancel) return;
    UiContext& x = *d.ctx;
    RECT c;
    GetClientRect(d.window, &c);
    const int W = c.right, H = c.bottom;
    const int pad = x.px(10), fh = x.font_height();
    const int w = std::max(10, W - 2 * pad);
    const int lineH = fh + x.px(4);
    const int bh = fh + x.button_padding(10);   // DD-099
    const int boxH = std::max(fh + 2, x.px(18));
    const int boxSpace = x.check_box_space();
    // the pixel font (50 %) draws its descenders ("g", "y") a pixel or two below the measured line
    // height, and the last line of a wrapped label lost them at its bottom edge ("Large songs may not fit.")
    const int inkPad = std::max(2, x.px(2));
    const int capLabelW = x.text_width(x.ui_font(), w16(RoutingWords::channels_label())) + x.px(8);
    // the channel-count field: the arrows sit inside its right edge (UDS_ALIGNRIGHT), so it is "16" + edges + arrows
    // (px(52) alone left one digit at 50 %)
    const int fieldW = std::max(x.px(52), x.text_width(x.ui_font(), L"16") + 4 * GetSystemMetrics(SM_CXEDGE) + x.px(8) + d.spin_w);
    const int colGap = x.px(24);
    const int moreW = x.text_width(x.ui_font(), fold_text(x.scale_percent(), true, RoutingWords::more_choices())) + x.px(24);
    auto buttonWidth = [&](const std::wstring& text) { return std::max(x.px(75), x.text_width(x.ui_font(), text) + x.px(24)); };
    int originalW = buttonWidth(w16(RoutingWords::turn_off())), applyW = buttonWidth(w16(RoutingWords::apply()));
    int cancelW = buttonWidth(w16(RoutingWords::cancel()));
    int buttonGap = x.px(6);
    int buttonsW = originalW + applyW + cancelW + 2 * buttonGap;
    const int headingW = x.text_width(x.ui_bold_font(), w16(RoutingWords::parts_heading())) + x.px(16);
    int filterW[4] = {};
    for (int i = 0; i < 4; ++i) {
        wchar_t text[64] = {};
        GetWindowTextW(d.filter_button[i], text, 63);
        filterW[i] = x.text_width(x.ui_font(), text) + x.px(20);
    }
    {   // (project decision of 12-17, Track routing at 50 %): the narrowest width keeps every heading, row
        // label, option name, filter and button whole (the scaled 760 alone cut the column headings, the filters and
        // the channel count at 50 %); the scaled 760 stays the floor. Wrapped text (the intro, the notes) may wrap.
        int colNeed = std::max(x.text_width(x.ui_bold_font(), w16(RoutingWords::channels_question())),
                               x.text_width(x.ui_bold_font(), w16(RoutingWords::fit_question())));
        colNeed = std::max(colNeed, capLabelW + fieldW);
        colNeed = std::max(colNeed, boxSpace + x.text_width(x.ui_font(), w16(RoutingWords::keep_drums())) + x.px(4));
        colNeed = std::max(colNeed, moreW);
        for (int i = 0; i < 3; ++i) colNeed = std::max(colNeed, boxSpace + x.text_width(x.ui_font(), w16(RoutingWords::fit_choice(i))) + x.px(4));
        int need = 2 * colNeed + colGap + 1;
        int filtersNeed = headingW;
        for (int i = 0; i < 4; ++i) filtersNeed += filterW[i] + x.px(4);
        need = std::max(need, filtersNeed);
        need = std::max(need, buttonsW + x.px(120) + x.px(16));
        const int needClient = need + 2 * pad;
        RECT frame = { 0, 0, needClient, 100 };
        AdjustWindowRectEx(&frame, static_cast<DWORD>(GetWindowLongPtrW(d.window, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongPtrW(d.window, GWL_EXSTYLE)));
        d.min_width = std::max(d.base_min_width, static_cast<int>(frame.right - frame.left));
        if (W < needClient && !IsZoomed(d.window)) {   // widen; the WM_SIZE this sends lays it out again
            RECT wr;
            GetWindowRect(d.window, &wr);
            SetWindowPos(d.window, nullptr, 0, 0, wr.right - wr.left + (needClient - W), wr.bottom - wr.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            GetClientRect(d.window, &c);
            if (c.right >= needClient) return;
        }
    }
    int y = pad;

    // the intro line
    std::wstring introText = w16(app::routing_intro(*d.model));
    int introH = measure_wrapped(x.ui_font(), introText, w) + inkPad;
    move_wrapped(d.intro, pad, y, w, introH);
    y += introH + x.px(10);

    // two questions side by side
    const int leftW = (w - colGap) / 2, rightX = pad + leftW + colGap, rightW = w - leftW - colGap;
    int ly = y;
    MoveWindow(d.q1, pad, ly, leftW, lineH, TRUE);
    ly += lineH + x.px(4);
    int comboH = d.combo_h;
    MoveWindow(d.capacity_label, pad, ly + (comboH - fh) / 2, capLabelW, fh + 2, TRUE);
    MoveWindow(d.capacity, pad + capLabelW, ly, fieldW, comboH, TRUE);
    SendMessageW(d.spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(d.capacity), 0);   // re-attach: the spin follows the field
    ly += comboH + x.px(6);
    MoveWindow(d.drums, pad, ly, leftW, boxH, TRUE);
    ly += boxH + x.px(4);
    int summaryH = measure_wrapped(x.ui_font(), w16(app::routing_channels_summary(*d.model)), leftW) + inkPad;
    move_wrapped(d.summary, pad, ly, leftW, summaryH);
    ly += summaryH + x.px(6);
    MoveWindow(d.more, pad, ly, moreW, bh, TRUE);
    ly += bh;
    ShowWindow(d.usable_label, d.more_open ? SW_SHOWNA : SW_HIDE);
    for (int channel = 0; channel < 16; ++channel) ShowWindow(d.usable[channel], d.more_open ? SW_SHOWNA : SW_HIDE);
    if (d.more_open) {
        ly += x.px(6);
        MoveWindow(d.usable_label, pad, ly, leftW, fh + 2, TRUE);
        ly += fh + x.px(4);
        int boxW = x.text_width(x.ui_bold_font(), L"16 •") + boxSpace + x.px(6);   // DD-099
        int bx = 0;
        for (int channel = 0; channel < 16; ++channel) {
            if (bx + boxW > leftW && bx > 0) { bx = 0; ly += boxH + x.px(2); }
            MoveWindow(d.usable[channel], pad + bx, ly, boxW, boxH, TRUE);
            bx += boxW;
        }
        ly += boxH;
    }

    int ry = y;
    MoveWindow(d.q2, rightX, ry, rightW, lineH, TRUE);
    ry += lineH + x.px(4);
    for (int i = 0; i < 3; ++i) {
        MoveWindow(d.tier[i], rightX, ry, rightW, boxH, TRUE);
        ry += boxH;
        int noteH = measure_wrapped(x.ui_font(), w16(RoutingWords::fit_explanation(i)), rightW - boxSpace) + inkPad;
        move_wrapped(d.tier_note[i], rightX + boxSpace, ry, rightW - boxSpace, noteH);
        ry += noteH + x.px(6);
    }
    y = std::max(ly, ry) + x.px(10);

    // the result banner, full width
    int bannerH = banner_layout(d, pad, y, w, true);
    RECT oldBanner = d.banner_rect;
    d.banner_rect = { pad, y, pad + w, y + bannerH };
    InvalidateRect(d.window, &oldBanner, TRUE);
    InvalidateRect(d.window, &d.banner_rect, FALSE);
    y += bannerH + x.px(10);

    // the bottom bar, pinned: the tick box (or the note), then Turn routing off, Apply, Cancel
    int confirmW = std::max(x.px(120), w - buttonsW - x.px(16));
    bool confirmShown = d.model->lossy_confirmation_visible();
    int confirmH = confirmShown ? measure_wrapped(x.ui_font(), w16(app::routing_confirmation_text(*d.model)), confirmW - boxSpace) + x.px(4)
                                : measure_wrapped(x.ui_font(), w16(app::routing_apply_note(*d.model)), confirmW);
    int rowH = std::max(bh, confirmH);
    int bottomY = H - pad - rowH;
    MoveWindow(d.confirm, pad, bottomY, confirmW, rowH, TRUE);
    MoveWindow(d.note, pad, bottomY + (rowH - confirmH) / 2, confirmW, std::max(confirmH, fh + 2), TRUE);
    int bxr = pad + w - cancelW;
    int buttonY = bottomY + (rowH - bh) / 2;
    MoveWindow(d.cancel, bxr, buttonY, cancelW, bh, TRUE);
    bxr -= buttonGap + applyW;
    MoveWindow(d.apply, bxr, buttonY, applyW, bh, TRUE);
    bxr -= buttonGap + originalW;
    MoveWindow(d.original, bxr, buttonY, originalW, bh, TRUE);
    TOOLINFOW tool = { sizeof(tool) };
    tool.hwnd = d.window;
    tool.uId = kTurnOffTool;
    tool.rect = { bxr, buttonY, bxr + originalW, buttonY + bh };
    SendMessageW(d.tips.window(), TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&tool));

    // "Parts of the song" with its filters
    MoveWindow(d.parts_heading, pad, y + (bh - fh) / 2, headingW, fh + 2, TRUE);
    int fx = pad + headingW;
    for (int i = 0; i < 4; ++i) {
        MoveWindow(d.filter_button[i], fx, y, filterW[i], bh, TRUE);
        fx += filterW[i] + x.px(4);
    }
    y += bh + x.px(4);

    // the list, then "Full plan details" (folded) above the bottom bar
    int detailsY = bottomY - x.px(10) - bh;
    int previewH = 0;
    if (d.details_open) {
        previewH = std::max(x.px(80), (detailsY - y) * 2 / 5);
        detailsY -= previewH + x.px(4);
    }
    int detailsW = x.text_width(x.ui_font(), fold_text(x.scale_percent(), true, RoutingWords::details_heading())) + x.px(24);
    int gridH = std::max(x.px(60), detailsY - x.px(6) - y);
    MoveWindow(d.grid.hwnd(), pad, y, w, gridH, TRUE);
    d.grid.fit_columns();
    MoveWindow(d.details, pad, detailsY, detailsW, bh, TRUE);
    ShowWindow(d.preview, d.details_open ? SW_SHOWNA : SW_HIDE);
    if (d.details_open) MoveWindow(d.preview, pad, detailsY + bh + x.px(4), w, previewH, TRUE);
    if (d.editor_row >= 0) ShowWindow(d.editor, SW_HIDE), d.editor_row = -1;
    // every control except the grid is repainted whole after a layout. The resize check (as left by a width
    // change against a full repaint) found old pixels at 50 % in the bottom note, the channel-count field and its arrows and
    // under the wrapped notes, which Windows had repainted only where they became uncovered. The grid repaints itself.
    for (HWND c = GetWindow(d.window, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        if (c != d.grid.hwnd()) InvalidateRect(c, nullptr, TRUE);
    InvalidateRect(d.window, nullptr, TRUE);
}

// ------------------------------------------------------------------ test hooks

bool render_to_bmp(HWND window, const wchar_t* path)
{
    RECT r;
    GetClientRect(window, &r);
    int w = r.right, h = r.bottom;
    if (w <= 0 || h <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    // Render from the window's own paint code (never the screen): the background, then every
    // visible child from the bottom of the z-order up.
    RECT whole = { 0, 0, w, h };
    FillRect(dc, &whole, GetSysColorBrush(COLOR_BTNFACE));
    SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
    for (HWND child = GetWindow(GetWindow(window, GW_CHILD), GW_HWNDLAST); child; child = GetWindow(child, GW_HWNDPREV)) {
        if (!(GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT cr;
        GetWindowRect(child, &cr);
        POINT origin = { cr.left, cr.top };
        ScreenToClient(window, &origin);
        SetViewportOrgEx(dc, origin.x, origin.y, nullptr);
        SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        SetViewportOrgEx(dc, 0, 0, nullptr);
    }
    BITMAPFILEHEADER header = {};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(w) * static_cast<DWORD>(h) * 4;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written;
        ok = WriteFile(file, &header, sizeof(header), &written, nullptr) &&
            WriteFile(file, &info.bmiHeader, sizeof(BITMAPINFOHEADER), &written, nullptr) &&
            WriteFile(file, bits, static_cast<DWORD>(w) * static_cast<DWORD>(h) * 4, &written, nullptr);
        CloseHandle(file);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

// ------------------------------------------------------------------ the window

// ------------------------------------------------------------------ the in-row "Plays on" drop-down

void close_editor(Dialog& d, bool focusList)
{
    if (d.editor_row < 0) return;
    d.editor_row = -1;
    SendMessageW(d.editor, CB_SHOWDROPDOWN, FALSE, 0);
    // back below the list in the z-order, so the tab order is unchanged
    SetWindowPos(d.editor, d.grid.hwnd(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
    if (focusList) SetFocus(d.grid.hwnd());
}

// Opens the drop-down over the "Plays on" cell of a shown row.
bool open_editor(Dialog& d, int viewRow, bool dropDown)
{
    const LaneGridRow* row = d.grid.row(viewRow);
    if (!row || row->source < 0 || row->source >= static_cast<int>(d.parts.size())) return false;
    ListView_EnsureVisible(d.grid.hwnd(), viewRow, FALSE);
    RECT cell;
    if (!d.grid.plays_on_rect(viewRow, cell)) return false;
    const app::RoutingPartRow& part = d.parts[static_cast<size_t>(row->source)];
    d.syncing = true;
    SendMessageW(d.editor, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i <= 16; ++i) {
        std::wstring item = i == 0 && part.plays_on_index == 0 ? w16(part.plays_on) : w16(RoutingWords::plays_on_item(i));
        SendMessageW(d.editor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
    }
    SendMessageW(d.editor, CB_SETCURSEL, static_cast<WPARAM>(part.plays_on_index), 0);
    d.syncing = false;
    d.editor_row = row->source;
    int width = std::max(static_cast<int>(cell.right - cell.left), d.ctx->px(150));
    SetWindowPos(d.editor, HWND_TOP, cell.left, cell.top, width, d.combo_h + d.ctx->px(240), SWP_SHOWWINDOW);
    SetFocus(d.editor);
    if (dropDown) SendMessageW(d.editor, CB_SHOWDROPDOWN, TRUE, 0);
    return true;
}

void after_change(Dialog& d);

void commit_editor(Dialog& d)
{
    if (d.editor_row < 0) return;
    int source = d.editor_row;
    int choice = static_cast<int>(SendMessageW(d.editor, CB_GETCURSEL, 0, 0));
    close_editor(d, true);
    if (choice < 0 || choice == d.parts[static_cast<size_t>(source)].plays_on_index) return;
    d.model->set_row_destination(source, choice);
    after_change(d);
}

// ------------------------------------------------------------------ the window

void create_controls(Dialog& d)
{
    d.mono = make_mono_font(*d.ctx);
    d.tips.create(d.window);

    d.intro = make_label(d, w16(app::routing_intro(*d.model)));

    d.q1 = make_label(d, w16(RoutingWords::channels_question()), true);
    d.capacity_label = make_label(d, w16(RoutingWords::channels_label()));
    d.capacity = make_child(d, L"EDIT", L"16", ES_AUTOHSCROLL | ES_NUMBER | WS_TABSTOP | WS_GROUP, RdCapacity, WS_EX_CLIENTEDGE);
    d.spin = CreateWindowExW(0, UPDOWN_CLASSW, L"", WS_CHILD | WS_VISIBLE | UDS_ALIGNRIGHT | UDS_SETBUDDYINT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
        0, 0, 0, 0, d.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(RdCapacitySpin)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(d.spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(d.capacity), 0);
    SendMessageW(d.spin, UDM_SETRANGE32, 1, 16);
    SendMessageW(d.capacity, EM_LIMITTEXT, 2, 0);
    {
        RECT sr;
        GetWindowRect(d.spin, &sr);
        d.spin_w = std::max(static_cast<int>(sr.right - sr.left), GetSystemMetrics(SM_CXVSCROLL) / 2);
    }
    d.drums = make_child(d, L"BUTTON", w16(RoutingWords::keep_drums()).c_str(), BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, RdPercussion);
    d.summary = make_label(d, L"");
    d.more = make_child(d, L"BUTTON", fold_text(d.ctx->scale_percent(), false, RoutingWords::more_choices()).c_str(), BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, RdMoreChoices);
    d.usable_label = make_label(d, w16(RoutingWords::usable_label()));
    for (int channel = 0; channel < 16; ++channel) {
        wchar_t label[8];
        swprintf_s(label, L"%d", channel + 1);
        d.usable[channel] = make_child(d, L"BUTTON", label, BS_AUTOCHECKBOX | WS_TABSTOP, RdUsableFirst + channel);
        name_channel_box(d, channel, false);
    }

    d.q2 = make_label(d, w16(RoutingWords::fit_question()), true, WS_GROUP);
    for (int i = 0; i < 3; ++i)
        d.tier[i] = make_child(d, L"BUTTON", w16(RoutingWords::fit_choice(i)).c_str(), BS_AUTORADIOBUTTON | WS_TABSTOP | (i == 0 ? WS_GROUP : 0),
            RdTierFirst + i);
    for (int i = 0; i < 3; ++i) d.tier_note[i] = make_label(d, w16(RoutingWords::fit_explanation(i)), false, i == 0 ? WS_GROUP : 0);

    d.progress = make_child(d, PROGRESS_CLASSW, L"", PBS_MARQUEE, RdProgress);
    for (int i = 0; i < kFixButtons; ++i)
        d.fix[i] = make_child(d, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP | (i == 0 ? WS_GROUP : 0), RdFixFirst + i);

    d.parts_heading = make_label(d, w16(RoutingWords::parts_heading()), true, WS_GROUP);
    for (int i = 0; i < 4; ++i)
        d.filter_button[i] = make_child(d, L"BUTTON", w16(RoutingWords::filter_name(i)).c_str(),
            BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_TABSTOP | (i == 0 ? WS_GROUP : 0), RdFilterFirst + i);
    d.grid.create(d.window, RdLanes, d.ctx, d.tips.window());
    SetWindowLongW(d.grid.hwnd(), GWL_STYLE, GetWindowLongW(d.grid.hwnd(), GWL_STYLE) | WS_GROUP | WS_TABSTOP | WS_CLIPSIBLINGS);
    std::wstring headings[5];
    for (int i = 0; i < 5; ++i) headings[i] = w16(RoutingWords::column(i));
    d.grid.set_headings(headings);
    d.grid.set_selection_callback([&d](int viewRow) {
        if (d.syncing) return;
        const LaneGridRow* row = d.grid.row(viewRow);
        d.model->select_row(row ? row->source : -1);
    });
    d.grid.set_edit_callback([&d](int viewRow) { open_editor(d, viewRow, true); });
    d.editor = make_child(d, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, RdPlaysOn);
    ShowWindow(d.editor, SW_HIDE);

    d.details = make_child(d, L"BUTTON", fold_text(d.ctx->scale_percent(), false, RoutingWords::details_heading()).c_str(), BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, RdDetails);
    d.preview = make_child(d, L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
        RdPreview, WS_EX_CLIENTEDGE);
    SendMessageW(d.preview, WM_SETFONT, reinterpret_cast<WPARAM>(d.mono), TRUE);
    SendMessageW(d.preview, EM_SETLIMITTEXT, 0, 0);
    // these had no name for a screen reader (the moving bar was read as the explanation above it)
    set_screen_reader_name(d.grid.hwnd(), w16(RoutingWords::parts_heading()));
    set_screen_reader_name(d.editor, w16(RoutingWords::column(3)));   // "Plays on"
    set_screen_reader_name(d.preview, w16(RoutingWords::details_heading()));
    set_screen_reader_name(d.progress, L"Calculating");

    d.confirm = make_child(d, L"BUTTON", L"", BS_AUTOCHECKBOX | BS_MULTILINE | BS_VCENTER | WS_TABSTOP | WS_GROUP, RdConfirm);
    d.note = make_child(d, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, RdStatus);
    d.original = make_child(d, L"BUTTON", w16(RoutingWords::turn_off()).c_str(), BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, RdOriginal);
    d.apply = make_child(d, L"BUTTON", w16(RoutingWords::apply()).c_str(), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
    d.cancel = make_child(d, L"BUTTON", w16(RoutingWords::cancel()).c_str(), BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);

    // Tips: the list's cells; "Turn routing off" while it is disabled (a rectangle on the dialog, since a disabled
    // button gets no mouse messages).
    d.tips.add_control(d.grid.hwnd());
    d.turn_off_tip = w16(RoutingWords::turn_off_disabled_tip());
    TOOLINFOW tool = { sizeof(tool) };
    tool.uFlags = TTF_SUBCLASS;
    tool.hwnd = d.window;
    tool.uId = kTurnOffTool;
    tool.lpszText = LPSTR_TEXTCALLBACKW;
    SendMessageW(d.tips.window(), TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));

    RECT closed;
    GetWindowRect(d.editor, &closed);
    d.combo_h = closed.bottom - closed.top;
    // A native drop-down list reports its closed height once created with the font; keep it sane.
    d.combo_h = std::max(d.combo_h, d.ctx->font_height() + d.ctx->px(8));
    d.combo_h = std::min(d.combo_h, d.ctx->font_height() + d.ctx->px(16));
}

void handle_fix(Dialog& d, int index)
{
    if (index < 0 || index >= static_cast<int>(d.banner.fixes.size())) return;
    app::RoutingFixButton fix = d.banner.fixes[static_cast<size_t>(index)];
    if (app::apply_routing_fix(*d.model, fix)) {
        refresh_option_controls(d);
        after_change(d);
    }
    else if (fix.fix == app::RoutingFix::OpenMoreChoices) {
        d.more_open = true;
        SetWindowTextW(d.more, fold_text(d.ctx->scale_percent(), true, RoutingWords::more_choices()).c_str());
        layout(d);
        SetFocus(d.usable[0]);
    }
    else if (fix.fix == app::RoutingFix::ShowProblems) {
        d.filter = app::RoutingFilter::Problems;
        refresh_grid(d);
        SetFocus(d.grid.hwnd());
    }
    HWND focus = GetFocus();
    if (!focus || !IsWindowVisible(focus)) SetFocus(d.capacity);
}

LRESULT CALLBACK dialog_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    Dialog* d = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!d || !d->model || !d->grid.hwnd() || !d->cancel) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) layout(*d);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = d->min_width;
        info->ptMinTrackSize.y = d->min_height;
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        paint_banner(*d, dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint_banner(*d, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_PLAN_DONE:
        handle_plan_done(*d);
        return 0;
    case DM_GETDEFID:
        if (d->model->apply_enabled()) return MAKELRESULT(IDOK, DC_HASDEFID);
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        if (d->syncing) return 0;
        if (id >= RdTierFirst && id < RdTierFirst + 3 && code == BN_CLICKED) {
            if (d->model->tier_index() != id - RdTierFirst) {
                d->model->set_tier(id - RdTierFirst);
                after_change(*d);
            }
        }
        else if (id == RdPercussion && code == BN_CLICKED) {
            d->model->set_percussion(SendMessageW(d->drums, BM_GETCHECK, 0, 0) == BST_CHECKED ? 0 : 1);
            after_change(*d);
        }
        else if (id == RdCapacity && code == EN_CHANGE) SetTimer(window, kCapacityTimer, 400, nullptr);
        else if (id == RdCapacity && code == EN_KILLFOCUS) commit_capacity(*d);
        else if (id >= RdUsableFirst && id < RdUsableFirst + 16 && code == BN_CLICKED) {
            int channel = id - RdUsableFirst;
            d->model->set_usable(channel, SendMessageW(d->usable[channel], BM_GETCHECK, 0, 0) == BST_CHECKED);
            after_change(*d);
        }
        else if (id == RdMoreChoices && code == BN_CLICKED) {
            d->more_open = !d->more_open;
            SetWindowTextW(d->more, fold_text(d->ctx->scale_percent(), d->more_open, RoutingWords::more_choices()).c_str());
            layout(*d);
        }
        else if (id == RdDetails && code == BN_CLICKED) {
            d->details_open = !d->details_open;
            SetWindowTextW(d->details, fold_text(d->ctx->scale_percent(), d->details_open, RoutingWords::details_heading()).c_str());
            layout(*d);
        }
        else if (id >= RdFixFirst && id < RdFixFirst + kFixButtons && code == BN_CLICKED) handle_fix(*d, id - RdFixFirst);
        else if (id >= RdFilterFirst && id < RdFilterFirst + 4 && code == BN_CLICKED) {
            d->filter = static_cast<app::RoutingFilter>(id - RdFilterFirst);
            refresh_grid(*d);
        }
        else if (id == RdPlaysOn) {
            if (code == CBN_CLOSEUP) commit_editor(*d);
            else if (code == CBN_SELCHANGE && !SendMessageW(d->editor, CB_GETDROPPEDSTATE, 0, 0)) commit_editor(*d);
            else if (code == CBN_KILLFOCUS) close_editor(*d, false);
        }
        else if (id == RdConfirm && code == BN_CLICKED) {
            d->model->set_lossy_confirmed(SendMessageW(d->confirm, BM_GETCHECK, 0, 0) == BST_CHECKED);
            refresh_state(*d);
        }
        else if (id == RdOriginal && code == BN_CLICKED) {
            if (d->model->use_original()) d->done = true;
        }
        else if (id == IDOK) {
            // A capacity typed a moment ago is committed first; that starts a new plan, so Apply waits for it.
            // with the count unchanged Enter applies, as from any other control (the window opens with the keyboard in
            // this field, and Enter there did nothing at all).
            const int before = d->model->capacity();
            if (GetFocus() == d->capacity) commit_capacity(*d);
            if (d->model->capacity() == before && d->model->apply()) { d->apply_requested = true; d->done = true; }
        }
        else if (id == IDCANCEL) {
            if (d->editor_row >= 0) close_editor(*d, true);   // Esc on the closed drop-down leaves the row as it was
            else d->done = true;
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == kCapacityTimer) { commit_capacity(*d); return 0; }
        if (wParam == kBannerTimer) { refresh_banner(*d, false); return 0; }
        break;
    case WM_NOTIFY: {
        NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
        LRESULT result = 0;
        if (header->idFrom == RdLanes && d->grid.handle_notify(header, &result)) return result;
        if (header->idFrom == RdCapacitySpin && header->code == UDN_DELTAPOS) {
            NMUPDOWN* delta = reinterpret_cast<NMUPDOWN*>(lParam);
            int target = std::max(1, std::min(16, delta->iPos + delta->iDelta));
            int before = d->model->capacity();
            d->model->set_capacity(target);
            if (d->model->capacity() != before) after_change(*d);
            return 0;
        }
        if (header->hwndFrom == d->tips.window() && header->idFrom == kTurnOffTool && header->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW* info = reinterpret_cast<NMTTDISPINFOW*>(lParam);
            info->lpszText = const_cast<wchar_t*>(d->model->original_enabled() ? L"" : d->turn_off_tip.c_str());
            return 0;
        }
        if (d->tips.handle_notify(header, [d](HWND control) -> std::wstring {
                if (control == d->grid.hwnd()) return d->grid.hover_text();
                return std::wstring();
            }))
            return 0;
        break;
    }
    case WM_CTLCOLORSTATIC: {
        HWND control = reinterpret_cast<HWND>(lParam);
        HDC dc = reinterpret_cast<HDC>(wParam);
        if (control == d->preview) {
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        if (control == d->tier_note[0] || control == d->tier_note[1] || control == d->tier_note[2] || control == d->summary) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        break;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && d->model->plan_pending()) {
            SetCursor(LoadCursorW(nullptr, IDC_APPSTARTING));   // arrow with the busy indicator: the window still works
            return TRUE;
        }
        break;
    case WM_CLOSE:
        d->done = true;
        return 0;
    case WM_ROUTING_STATE: {
        LRESULT bits = 0;
        if (d->model->plan_pending()) bits |= 1;
        if (d->model->apply_enabled()) bits |= 2;
        if (d->model->lossy_confirmation_visible()) bits |= 4;
        if (d->model->plan_has_failed()) bits |= 8;
        if (d->done) bits |= 16;
        return bits;
    }
    case WM_ROUTING_ROWS:
        return d->grid.row_count();
    case WM_ROUTING_EDIT:
        return open_editor(*d, static_cast<int>(wParam), lParam == 0) ? 1 : 0;
    case WM_ROUTING_BANNER:
        return static_cast<LRESULT>(d->banner.state) | (static_cast<LRESULT>(d->banner.fixes.size()) << 8);
    case WM_ROUTING_SCREENSHOT:
        return render_to_bmp(window, reinterpret_cast<const wchar_t*>(lParam)) ? 1 : 0;
    case WM_DESTROY:
        KillTimer(window, kCapacityTimer);
        KillTimer(window, kBannerTimer);
        for (HWND box : d->usable) set_screen_reader_name(box, L"");
        for (HWND named : { d->grid.hwnd(), d->editor, d->preview, d->progress }) set_screen_reader_name(named, L"");
        {
            std::lock_guard<std::mutex> lock(d->mailbox->mutex);
            d->mailbox->closed = true;
        }
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void register_class()
{
    if (g_class_registered) return;
    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_UPDOWN_CLASS | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES |
        ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&controls);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpfnWndProc = dialog_proc;
    wc.lpszClassName = kRoutingDialogClass;
    wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    g_class_registered = true;
}

} // namespace

void show_track_routing_dialog(CompanionHost& host)
{
    app::PlayerController& controller = *host.controller;
    std::shared_ptr<const Song> song = controller.song();
    if (!song || !controller.track_routing_available()) return;
    register_class();

    Dialog d;
    d.host = &host;
    d.ctx = host.ctx;
    d.song = song;
    UiContext& ctx = *host.ctx;
    d.model.reset(new app::RoutingDialogModel(controller.routing_song(), controller.track_routing_settings(),
        controller.track_route() != nullptr, controller.culture()));

    // v1: client min(1050, max(720, work width - 80)); P19 redesign: height min(760, max(560, work height - 80)), scaled. v1 measured the
    // PRIMARY monitor's work area; v2 measures the main window's monitor, where the dialog opens (DD-098).
    HWND owner = host.main_window;
    RECT work = monitor_work_area(owner);
    int clientW = std::min(ctx.px(1050), std::max(ctx.px(720), static_cast<int>(work.right - work.left) - ctx.px(80)));
    int clientH = std::min(ctx.px(760), std::max(ctx.px(560), static_cast<int>(work.bottom - work.top) - ctx.px(80)));
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    RECT frame = { 0, 0, clientW, clientH };
    AdjustWindowRectEx(&frame, style, FALSE, 0);
    int outerW = frame.right - frame.left, outerH = frame.bottom - frame.top;
    d.base_min_width = d.min_width = std::min(ctx.px(760), outerW);
    d.min_height = std::min(ctx.px(560), outerH);

    // v1 CenterParent: centred over the main window, inside the work area of the main window's monitor (DD-098; it
    // was kept inside the primary monitor's work area, which moved it onto the primary monitor).
    POINT at = centre_on_owner(owner, outerW, outerH);
    d.window = CreateWindowExW(0, kRoutingDialogClass, w16(app::RoutingDialogTexts::title()).c_str(), style, at.x, at.y, outerW, outerH, owner,
        nullptr, GetModuleHandleW(nullptr), &d);
    if (!d.window) return;
    create_controls(d);
    refresh_option_controls(d);
    refresh_state(d);
    layout(d);

    bool ownerWasEnabled = owner && IsWindowEnabled(owner);
    if (owner) EnableWindow(owner, FALSE);
    ::midibn::back::show(d.window, SW_SHOW);   // (stay_in_back.h)
    SetFocus(d.capacity);
    start_job(d);
    MSG message;
    while (!d.done) {
        BOOL got = GetMessageW(&message, nullptr, 0, 0);
        if (got <= 0) { if (got == 0) PostQuitMessage(static_cast<int>(message.wParam)); break; }
        if (message.message == WM_KEYDOWN && message.wParam == VK_F1 && owner && GetAncestor(message.hwnd, GA_ROOT) == d.window) {
            // F1: Help on the topic that covers Track routing ("File and output"); the main window opens it
            PostMessageW(owner, WM_MIDIBN_HELP, static_cast<WPARAM>(app::HelpTopic::FileAndOutput), 0);
            continue;
        }
        if (!IsDialogMessageW(d.window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (owner && ownerWasEnabled) EnableWindow(owner, TRUE);
    app::RoutingDialogOutcome outcome = d.model->outcome();
    DestroyWindow(d.window);
    d.window = nullptr;
    if (d.mono) { DeleteObject(d.mono); d.mono = nullptr; }   // R12FIX: was leaked
    if (owner) ::midibn::back::bring_to_front(owner);

    // Hand the result to the controller (v1 ShowTrackRoutingDialog / ApplyTrackRoute).
    if (outcome.kind == app::RoutingDialogOutcome::None) return;
    std::string error;
    HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    bool ok = outcome.kind == app::RoutingDialogOutcome::UseOriginal
        ? controller.apply_track_route(nullptr, false, nullptr, error)
        : controller.apply_track_route(outcome.route, outcome.explicitly_confirmed, &outcome.settings, error);
    SetCursor(oldCursor);
    if (!ok) show_message(owner, "Track routing", app::join_error_text(app::explain_error(error, "The track routing could not be applied.")), 2);
}

} // namespace ui
} // namespace midibn
