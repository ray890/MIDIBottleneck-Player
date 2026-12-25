// the "Synth..." window of "Built-in synth (FM)", design A of internal design notes (user
// "Design question: A."; "Keep changes apply at once with close button."; live engine-load meter "3. Yes."): a Control
// Panel style property sheet after Windows 98's Multimedia Properties and the AWE Control Panel, tabs Sound / Effects / Performance /
// Advanced, 600 x 420 (fits 640 x 480 with the taskbar). Win32 standard and common controls only (Windows 98). Every control changes
// one named setting of FmWinOutput (fm_rows(): the engine's settings.h ids or the player's own), stored, saved and applied at once.
// Not modal (project decision). The two mode names are PROVISIONAL (the
// user's to decide). Included by synth_page.cpp inside MIDIBN_FM_OUTPUT (x64, x86, XP: rows 1-254 notes) (needs st(), widen(), SynthForm, tool_form_*).

static std::unique_ptr<SynthForm> g_fm_form;   // replaced only at the next opening, never while its window handles a message

namespace fmpage {
const int kTabs = 5;
const int kStatLabels = 11;                        // the statistics tab's text lines (FmWinOutput::statistics(); fewer are blank). 11 (voices, sound gaps)
struct Page {
    HWND tab = nullptr;
    std::vector<HWND> pages[kTabs];
    int cur = 0;                                   // the tab controls are being added to while building
    int list_at = -1;                              // the sound list's line before this one: the way the arrow keys go
    HWND sound_set = nullptr, set_note = nullptr, drums = nullptr, file_line = nullptr, gm_reset = nullptr;
    HWND meter = nullptr, meter_text = nullptr, voices_text = nullptr;
    HWND stat_line[kStatLabels] = {};              // the statistics tab's lines
    HWND stat_group = nullptr;                     // their box (the lines are stacked inside it by measured height)
    HWND rate_combo = nullptr;                     // (R4): kept showing the rate in force
    bool file_bad = false; std::wstring file_error, file_info;           // a refused file (until the next choice or another tab); what is said of the file in force
    std::wstring (*ask_file)(HWND) = nullptr;     // the self-test's stand-in for Windows' file box
    int64_t test_gaps = -1;                       // self-test: this figure instead of the sound gaps counted
    std::vector<synths::FmSoundChoice> items;      // one entry per list line; the divider line has row 0
    std::vector<std::pair<uint16_t, HWND>> checks; // tick boxes by setting (Reverb and Chorus are on two tabs: kept in step)
    HWND voice_ud = nullptr, voices_warn = nullptr;   // the voice box's arrows; the "not enough memory" line
    int voice_pending = -1; DWORD voice_tick = 0; bool voice_arrow = false; unsigned ticks = 0;   // a typed limit waits 400 ms after the last key
    int default_marks = 0;                        // lines of the sound list marked "(default)" (a closed list hides the mark); for the self-test
    HWND auto_buffer = nullptr;                   // "Automatic" beside the Sound buffer
    HWND buffer_box = nullptr;                    // the Sound buffer box (applies once, at the end of a drag)
    // the load figure is the highest load of a half second (FmCore::load_reading gives the highest since the last
    // reading). The page is now refreshed up to once per screen refresh, so the readings of a half second are gathered here and the
    // figure changes every 500 ms by the clock, as it did with the 500 ms timer.
    int busy_gather = 0, busy_shown = 0, meter_pos = -1;
    DWORD busy_tick = 0; bool busy_started = false;
    bool building = true;   // until show_fm_page has laid the window out (refresh_meter leaves the statistics' layout to it)
    DWORD last_active = 0;                        // LivePages::recent: when a figure last changed
    // (project decision; "re-work the window's layout to remove
    // that dependency"): each tab is built the first time it is shown (the tab the window opens on at opening). The window's size no
    // longer comes from every tab's controls: fm_predict_right works out the 50 % width from every tab's measured rows before any tab
    // is built (at 100 % and up the design size, as before).
    std::function<void(int)> build;              // builds tab N's controls (show_fm_page's builders)
    bool built[kTabs] = {};
    HWND restore = nullptr, close = nullptr;      // the bottom buttons (kept after every tab's controls in the keyboard order)
    bool grew_late = false;                       // a tab built after opening needed a larger window (the self-test fails on it)
    int pred[kTabs] = {};                         // fm_predict_right's edge per tab (0 without the pixel font)
    int pre_dx = 0;                               // how much wider the window was made before any tab was built (pixels)
    std::string late_note;                        // which tab grew the window after opening, and by how much
    // (project decision of 12-23): the Sound
    // tab's level meter, with the Sonivox page's words. The reading is FmCore's (fm_core.h, meter_reading).
    HWND level_text = nullptr, level_bar = nullptr, peak_text = nullptr, over_text = nullptr, gaps_text = nullptr, level_light = nullptr;
    sfi::DrawnCtl bar_ctl, light_ctl;
    FmWinOutput::MeterReading level;              // what is shown
    bool limiter_shown = true, bright = false;
    uint64_t over_seen = 0;
    DWORD lit_since = 0; bool lit = false;        // the lighter red for a second after the count grew
    int bar_drawn = -2, mark_drawn = -2, light_drawn = -1;
    int64_t test_contrast = -1;                   // self-test: 0 or 1 instead of the system's high contrast setting
};
void ensure_tab(int t);

// Sets a text only when it differs (a refresh per screen refresh must not repaint what did not change); true when it did.
bool set_text_changed(HWND h, const wchar_t* text)
{
    if (!h) return false;   // its tab is not built yet (this counted as a change at every look, so the page never stopped following the display)
    wchar_t cur[512] = {};
    GetWindowTextW(h, cur, 511);
    if (lstrcmpW(cur, text) == 0) return false;
    SetWindowTextW(h, text);
    return true;
}
std::unique_ptr<Page> g_page;
int g_last_tab = 0;                                // reopened on the tab last shown (also after Restore Defaults)

const synths::FmRow* row_of(uint16_t id)
{
    for (const synths::FmRow& r : synths::fm_rows()) if (r.id == id) return &r;
    return nullptr;
}
// ASCII-only text: wsprintfA (present and working on Windows 95) then widened; wsprintfW is a stub on Windows 95 (P21-9XFM).
static const wchar_t* wfmt_widen(wchar_t* o, const char* s)
{
    wchar_t* r = o;
    while ((*o++ = static_cast<wchar_t>(static_cast<unsigned char>(*s++))) != 0) {}
    return r;
}
#define WFMT(out, ...) do { char wf_t[200]; wsprintfA(wf_t, __VA_ARGS__); wfmt_widen((out), wf_t); } while (0)
std::wstring value_text(uint16_t id, int v)
{
    wchar_t b[48];
    if (id == synths::kFmVolume) WFMT(b, "%d %%", v);
    else if (id == synths::kFmDelayMs || id == synths::kFmBufferMs) WFMT(b, "%d ms", v);
    else if (id == 0x0803) WFMT(b, v > 0 ? "+%d dB" : "%d dB", v);
    else WFMT(b, "%d", v);
    return b;
}
std::wstring default_text(uint16_t id)
{
    const synths::FmRow* r = row_of(id);
    if (!r) return std::wstring();
    if (r->kind == 0) return r->def ? L"on" : L"off";
    if (r->kind == 2) { for (size_t i = 0; i < r->opts.size(); i++) if (r->opts[i].first == r->def) return widen(r->opts[i].second); }
    return value_text(id, r->def);
}
std::wstring tip_text(uint16_t id, const wchar_t* what)
{
    return std::wstring(what) + L" Default: " + default_text(id) + L".";
}

// (project decision): one list, General MIDI banks first, a divider, the other banks below; the pick sets the mode.
const wchar_t kDivider[] = L"------ Not General MIDI (no drum channel) ------";

bool level_contrast();
const uint16_t kOpenFileRow = 0xFFFF;   // Page::items' row for "From a file..."

// the line under the sound list. It stands in the place of Stereo drums, which is only for the native sounds: a refused file, or
// what is to be said of the file that plays. Whole sentences, as many as two rows hold; the tooltip has all of them.
void place_file_line()
{
    Page& p = *g_page;
    if (!p.file_line) return;
    const std::wstring& all = p.file_error.empty() ? p.file_info : p.file_error;
    std::wstring shown = all;
    RECT box;
    GetClientRect(p.file_line, &box);
    if (HDC dc = GetDC(p.sound_set)) {
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(p.sound_set, WM_GETFONT, 0, 0)));
        for (;;) {
            RECT r = { 0, 0, box.right - box.left, 0 };
            DrawTextW(dc, shown.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            if (r.bottom <= box.bottom - box.top + 1) break;
            const size_t cut = shown.size() > 6 ? shown.rfind(L". ", shown.size() - 6) : std::wstring::npos;
            if (cut == std::wstring::npos) break;
            shown = shown.substr(0, cut + 1) + L" ...";
        }
        SelectObject(dc, old);
        ReleaseDC(p.sound_set, dc);
    }
    set_text_changed(p.file_line, shown.c_str());
    if (g_fm_form) {
        g_fm_form->tip(p.file_line, all.c_str());
        g_fm_form->colors[p.file_line] = (!p.file_error.empty() || p.file_bad) && !level_contrast() ? sfi::kBad : GetSysColor(COLOR_WINDOWTEXT);
        InvalidateRect(p.file_line, nullptr, TRUE);
    }
    if (g_last_tab != 0) return;
    ShowWindow(p.file_line, all.empty() ? SW_HIDE : SW_SHOW);
    ShowWindow(p.drums, all.empty() ? SW_SHOW : SW_HIDE);
}

void show_tab(int t)
{
    Page& p = *g_page;
    ensure_tab(t);   // built the first time it is shown
    for (int i = 0; i < kTabs; i++)
        for (HWND c : p.pages[i]) ShowWindow(c, i == t ? SW_SHOW : SW_HIDE);
    g_last_tab = t;
    if (t != 0) p.file_error.clear();
    place_file_line();   // the line or Stereo drums, never both
    // the tooltips' places follow (a hidden control's place is empty). Before, every tab's places stayed after the
    // first showing, so a label on the Sound tab showed the tooltip of the Effects slider hidden under it ("0 to 127. Default: 60").
    if (g_fm_form) synth_form_update_tips(*g_fm_form);
}

// The sound list: every General MIDI bank, a divider line, every other bank (fm_sound_choices() order); the line in force is selected.
void fill_sound_set(FmWinOutput& fm)
{
    Page& p = *g_page;
    const bool gm = fm.setting(0x0C00) != 0;
    p.items.clear();
    p.default_marks = 0;
    // (project decision): filling the list took 50-100 ms of the opening;
    // the two bank settings are read once (not twice per line) and the list is not redrawn per line. The same lines and selection.
    SendMessageW(p.sound_set, WM_SETREDRAW, FALSE, 0);
    SendMessageW(p.sound_set, CB_RESETCONTENT, 0, 0);
    std::map<uint16_t, int> bank_now;
    for (const synths::FmSoundChoice& c : synths::fm_sound_choices())
        if (!bank_now.count(c.row)) bank_now[c.row] = fm.setting(c.row);
    int sel = 0;
    bool div_done = false;
    // the last choices above the divider: the remembered file, and the box to choose one
    const synths::FmBankState file = fm.bank_file();
    // a file of DX7 voices is not General MIDI, so its line is the last one below the divider
    auto file_line = [&](bool dx7) {
        const bool in_force = dx7 ? fm.file_choice() == 2 : gm && bank_now[0x0C04] == synths::kFmSetFromFile;
        if (in_force) sel = static_cast<int>(p.items.size());
        if (!file.path.empty() && file.dx7 == dx7) {
            synths::FmSoundChoice c = { 1, 0x0C04, synths::kFmSetFromFile, "(file)" };
            if (dx7) { c.gm_mode = 0; c.row = synths::kFmPartBank; c.value = synths::kFmPartFromFile; }
            p.items.push_back(c);
            SendMessageW(p.sound_set, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>((widen(file.name) + L" (file)").c_str()));
        }
        return in_force;
    };
    auto file_lines = [&] {
        const bool in_force = file_line(false) || fm.file_choice() == 2;
        const synths::FmSoundChoice o = { 1, kOpenFileRow, 0, "From a file..." };
        p.items.push_back(o);
        SendMessageW(p.sound_set, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"From a file..."));
        p.file_info.clear();
        p.file_bad = in_force && !file.error.empty();
        if (!in_force) return;
        p.file_info = widen(file.error);
        if (!file.error.empty()) return;
        p.file_info = widen(file.format + ".");
        for (const std::string& n : file.notes) p.file_info += L" " + widen(n);
    };
    for (const synths::FmSoundChoice& c : synths::fm_sound_choices()) {
        if (c.gm_mode == 0 && !div_done) {
            file_lines();
            synths::FmSoundChoice d = { 0, 0, 0, nullptr };
            p.items.push_back(d);
            SendMessageW(p.sound_set, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(kDivider));
            div_done = true;
        }
        const synths::FmRow* r = row_of(c.row);
        std::wstring t = widen(c.label);
        const synths::FmRow* mode = row_of(0x0C00);
        if (r && mode && c.value == r->def && (c.gm_mode != 0) == (mode->def != 0)) { t += L" (default)"; ++p.default_marks; }   // one default: that of the default mode
        SendMessageW(p.sound_set, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t.c_str()));
        if ((c.gm_mode != 0) == gm && c.value == bank_now[c.row]) sel = static_cast<int>(p.items.size());
        p.items.push_back(c);
    }
    (void)file_line(true);
    SendMessageW(p.sound_set, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
    p.list_at = static_cast<int>(sel);
    SendMessageW(p.sound_set, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(p.sound_set, nullptr, TRUE);
    SetWindowTextW(p.set_note, gm ? L"General MIDI" : L"no drum channel");
    EnableWindow(p.drums, gm);
    EnableWindow(p.gm_reset, gm);
    place_file_line();
}

// the user's file. Refused: its sentence is shown and the set that played goes on.
void choose_bank_file(FmWinOutput& fm, const std::string& path)
{
    std::string error;
    const bool ok = fm.load_bank_file(path, error);
    if (!g_page) return;
    g_page->file_error = ok ? std::wstring() : widen(error) + L" The sound set was not changed.";
    fill_sound_set(fm);
}
std::wstring ask_bank_file(HWND owner)
{
    return synth_open_file_dialog(owner, L"Open a bank of FM sounds",
        L"FM sound banks (*.wopl;*.opli;*.op2;*.tmb;*.ibk;*.sbi;*.bnk;*.ad;*.opl;*.syx)\0*.wopl;*.opli;*.op2;*.tmb;*.ibk;*.sbi;*.bnk;*.ad;*.opl;*.syx\0All files\0*.*\0");
}
FmWinOutput* g_ask_fm = nullptr;
void CALLBACK ask_when_closed(HWND h, UINT, UINT_PTR id, DWORD);
// "From a file...". Moving through the open list with the arrow keys passes this line: the box opens when the list has closed on it.
void open_bank_file(FmWinOutput& fm)
{
    if (SendMessageW(g_page->sound_set, CB_GETDROPPEDSTATE, 0, 0)) {
        g_ask_fm = &fm;
        SetTimer(g_page->sound_set, 0x4642, 50, ask_when_closed);
        return;
    }
    const std::wstring w = (g_page->ask_file ? g_page->ask_file : ask_bank_file)(g_fm_form->hwnd);
    if (!g_page) return;   // the window was closed meanwhile
    if (w.empty()) { fill_sound_set(fm); return; }
    std::string path(w.size() * 3 + 1, '\0');
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &path[0], static_cast<int>(path.size()), nullptr, nullptr);
    path.resize(n > 0 ? static_cast<size_t>(n) : 0);
    choose_bank_file(fm, path);
}
void CALLBACK ask_when_closed(HWND h, UINT, UINT_PTR id, DWORD)
{
    if (g_page && g_page->sound_set == h && SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0)) return;
    KillTimer(h, id);
    if (!g_page || g_page->sound_set != h || !g_ask_fm) return;
    const LRESULT i = SendMessageW(h, CB_GETCURSEL, 0, 0);
    if (i >= 0 && i < static_cast<LRESULT>(g_page->items.size()) && g_page->items[static_cast<size_t>(i)].row == kOpenFileRow) open_bank_file(*g_ask_fm);
}

// Refreshes the load meter, the voices line and the statistics lines; true when something shown changed.
// `halfSecond`: this call is the 500 ms look (the timer's, or the first one), so the load figure is published now; otherwise
// (a refresh per screen refresh) it is published when 500 ms have passed by the clock.
// (project decision of 12-17): the
// statistics lines were placed on fixed rows 26 units apart, one text row high; a line longer than the box wrapped into the next one
// (at 50 % "Blocks that left messages / for the next" ran into "Sound gaps"). Each line now gets its measured height at the box's
// inner width (wrapped lines get two rows), and the lines are stacked from those heights. Blank lines take no room.
int text_height_at(SynthForm& f, HWND c, int width)
{
    wchar_t text[512] = {};
    GetWindowTextW(c, text, 511);
    if (!text[0]) return 0;
    HDC dc = GetDC(f.hwnd);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(c, WM_GETFONT, 0, 0)));
    RECT r = { 0, 0, width, 0 };
    DrawTextW(dc, text, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
    SelectObject(dc, old);
    ReleaseDC(f.hwnd, dc);
    return std::max<int>(f.ctx->font_height(), r.bottom);
}

void layout_stats(SynthForm& f, Page& p)
{
    if (!p.stat_group) return;
    RECT g; GetWindowRect(p.stat_group, &g); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&g), 2);
    if (p.tab) {   // the box as wide as the tab page, the left margin kept on the right (only ever wider). At 50 % the
        // window grows past its design width but the box kept 564 units, and "Engine resets: 0" wrapped its "0" onto the next line.
        RECT d; GetWindowRect(p.tab, &d); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&d), 2);
        TabCtrl_AdjustRect(p.tab, FALSE, &d);
        const int right = static_cast<int>(d.right) - static_cast<int>(g.left - d.left);
        if (right > g.right) {
            SetWindowPos(p.stat_group, nullptr, 0, 0, right - g.left, g.bottom - g.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            g.right = right;
        }
    }
    const int fh = f.ctx->font_height();
    const int x = g.left + f.px(12), w = g.right - f.px(12) - x;
    int y = g.top + std::max(f.px(20), fh + f.px(6));   // below the box's title
    const int gap = std::max(f.px(8), fh / 3);
    for (int i = 0; i < kStatLabels; i++) {
        HWND c = p.stat_line[i];
        if (!c) continue;
        const int h = text_height_at(f, c, w);
        RECT r; GetWindowRect(c, &r); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&r), 2);
        if (r.left != x || r.top != y || r.right - r.left != w || r.bottom - r.top != std::max(h, 1))
            SetWindowPos(c, nullptr, x, y, w, std::max(h, 1), SWP_NOZORDER | SWP_NOACTIVATE);
        if (h) y += h + gap;
    }
    const int need_bottom = y + f.px(8);
    if (need_bottom > g.bottom) SetWindowPos(p.stat_group, nullptr, 0, 0, g.right - g.left, need_bottom - g.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// at 50 % the pixel font is taller than half the design font, and the fixed design rows (18 to 30 units) were lower
// than the text: group titles ran into their first rows and rows into each other. The form is laid out at the scale where the design
// rows fit the measured font height (never below 50 % or above 100 %); the font stays the pixel font. Other scales: 0 (unchanged).
int fm_layout_scale(ui::UiContext* ctx)
{
    if (!ctx || !ui::pixel_font_on(ctx->scale_percent())) return 0;
    // CreateFontIndirectW, not CreateFontW: the 95/98 build maps the former (w98_wapi_ui.cpp); CreateFontW is a failing stub there.
    LOGFONTW designFont = {};
    designFont.lfHeight = -MulDiv(9, ctx->dpi(), 72);
    designFont.lfWeight = FW_NORMAL;
    designFont.lfCharSet = DEFAULT_CHARSET;
    designFont.lfOutPrecision = OUT_DEFAULT_PRECIS;
    designFont.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    designFont.lfQuality = DEFAULT_QUALITY;
    designFont.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
    wcsncpy_s(designFont.lfFaceName, L"Segoe UI", _TRUNCATE);   // the 100 % UI font
    HFONT design = CreateFontIndirectW(&designFont);
    const int h100 = design ? ctx->measure_font_height(design) : 0;
    if (design) DeleteObject(design);
    if (h100 <= 0) return 0;
    // Two pixels of leading: the pixel font fills its whole cell, and at the bare height ratio group titles still touched their first
    // rows. (Not the width ratio: the pixel font is nearly as wide as the 100 % font, which made the 50 % window as large as at 100 %,
    // 616x459 against 483x320 (the earlier change's first try); widths are handled by the form's per-control widening, and the window's
    // width by fm_predict_right before any tab is built.)
    return std::min(100, std::max(50, (100 * (ctx->font_height() + 2) + h100 - 1) / h100));
}

// with the pixel font (50 %) the labels of one column get one width, the column's widest caption (other scales: the
// designed width). Used by the Effects and Advanced tabs and by fm_predict_right.
int fm_col_lw(SynthForm& f, int lw, std::initializer_list<const wchar_t*> captions)
{
    if (!ui::pixel_font_on(f.ctx->scale_percent())) return lw;
    int need = 0;
    for (const wchar_t* c : captions) need = std::max(need, f.ctx->text_width(std::wstring(c)) + f.px(8));   // as SynthForm::text_need
    while (f.px(lw) < need) lw++;
    return lw;
}

// after building, on every tab: a paragraph (a label of more than one text row) grows to its measured height and the
// controls below it on its tab move down by as much (the Sound tab's "Sends General MIDI System On ..." lost its last line at 50 %);
// then a group box grows to the right to hold every control that starts inside it ("Songs may switch the mode (...)" ran past the box).
void fit_tabs(SynthForm& f, Page& p, int first = 0, int last = kTabs - 1)   // tabs first..last (one tab when it is built)
{
    const int fh = f.ctx->font_height();
    auto rect_of = [&f](HWND c) { RECT r; GetWindowRect(c, &r); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&r), 2); return r; };
    for (int t = first; t <= last; t++) {
        for (HWND c : p.pages[t]) {
            wchar_t cls[16] = {};
            GetClassNameW(c, cls, 15);
            if (_wcsicmp(cls, L"STATIC") != 0) continue;
            const RECT r = rect_of(c);
            if (r.bottom - r.top < fh * 3 / 2) continue;   // one-row labels are widened by the form itself
            const int need = text_height_at(f, c, r.right - r.left);
            const int extra = need - (r.bottom - r.top);
            if (extra <= 0) continue;
            for (HWND o : p.pages[t]) {
                if (o == c) continue;
                const RECT orr = rect_of(o);
                if (orr.top >= r.bottom - 1) SetWindowPos(o, nullptr, orr.left, orr.top + extra, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            SetWindowPos(c, nullptr, 0, 0, r.right - r.left, need, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        // (HANDOVER-4 item 1, from fm1-50 and fm2-50): (a) a one-row label whose text is wider than its place (a slider's
        // value, "60 ms", gets its text after the form's own widening) grows to its text; (b) each group box grows to the right around the
        // controls that start inside it (labels by their text); (c) a box that started at or right of a widened box's old right edge and
        // shares rows with it moves right by the overlap, with every control inside it (the Effects tab's right column: Delay's box ran
        // into Distortion, Reverb's into Phaser); (d) the boxes that reached the tab's right edge in the design end at one right edge again.
        auto is_box = [](HWND c) {
            wchar_t cls[16] = {};
            GetClassNameW(c, cls, 15);
            return _wcsicmp(cls, L"BUTTON") == 0 && (GetWindowLongW(c, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX;
        };
        auto text_right = [&](HWND o, const RECT& orr) -> LONG {
            wchar_t cls[16] = {};
            GetClassNameW(o, cls, 15);
            if (_wcsicmp(cls, L"STATIC") != 0 || orr.bottom - orr.top >= fh * 3 / 2) return orr.right;
            wchar_t text[256] = {};
            GetWindowTextW(o, text, 255);
            if (!text[0]) return orr.right;
            HDC dc = GetDC(f.hwnd);
            HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(o, WM_GETFONT, 0, 0)));
            RECT m = { 0, 0, 0, 0 };
            DrawTextW(dc, text, -1, &m, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, old);
            ReleaseDC(f.hwnd, dc);
            const LONG need = orr.left + m.right + f.px(2);
            if (need > orr.right) SetWindowPos(o, nullptr, 0, 0, need - orr.left, orr.bottom - orr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);   // (a)
            return std::max<LONG>(orr.right, need);
        };
        struct Box { HWND h; RECT r; LONG design_right; };
        std::vector<Box> boxes;
        LONG design_edge = 0;
        for (HWND gb : p.pages[t]) if (is_box(gb)) { const RECT g = rect_of(gb); boxes.push_back({ gb, g, g.right }); design_edge = std::max<LONG>(design_edge, g.right); }
        std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.r.left < b.r.left; });
        const int gap = f.px(6);
        // which box each control belongs to, from the places before anything moves (a control outside every box belongs to none)
        std::vector<std::pair<HWND, int>> owner;
        for (HWND o : p.pages[t]) {
            if (is_box(o)) continue;
            const RECT orr = rect_of(o);
            for (size_t i = 0; i < boxes.size(); i++)
                if (orr.left >= boxes[i].r.left && orr.left < boxes[i].r.right && orr.top >= boxes[i].r.top && orr.top < boxes[i].r.bottom) { owner.push_back({ o, static_cast<int>(i) }); break; }
        }
        for (size_t i = 0; i < boxes.size(); i++) {   // (b) every box around its own controls
            Box& b = boxes[i];
            LONG right = b.r.right;
            for (const auto& ow : owner) if (ow.second == static_cast<int>(i)) right = std::max<LONG>(right, text_right(ow.first, rect_of(ow.first)) + f.px(10));
            if (right <= b.r.right) continue;
            b.r.right = right;
            SetWindowPos(b.h, nullptr, 0, 0, b.r.right - b.r.left, b.r.bottom - b.r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        // (c) columns: boxes with the same left edge in the design; each column (left to right) starts past the widest box of the columns
        // to its left, and its boxes move with their controls
        LONG prev_right = LONG_MIN;
        for (size_t i = 0; i < boxes.size();) {
            size_t j = i;
            LONG col_right = LONG_MIN;
            while (j < boxes.size() && boxes[j].r.left <= boxes[i].r.left + f.px(2)) j++;
            const LONG dx = (prev_right == LONG_MIN) ? 0 : std::max<LONG>(0, prev_right + gap - boxes[i].r.left);
            for (size_t k = i; k < j; k++) {
                Box& c = boxes[k];
                if (dx > 0) {
                    for (const auto& ow : owner) {
                        if (ow.second != static_cast<int>(k)) continue;
                        const RECT orr = rect_of(ow.first);
                        SetWindowPos(ow.first, nullptr, orr.left + dx, orr.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    }
                    OffsetRect(&c.r, dx, 0);
                    c.design_right += dx;   // so (d) still knows it as a box at the design's right edge
                    SetWindowPos(c.h, nullptr, c.r.left, c.r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
                col_right = std::max<LONG>(col_right, c.r.right);
            }
            prev_right = std::max<LONG>(prev_right, col_right);
            i = j;
        }
        design_edge = 0;
        for (const Box& b : boxes) design_edge = std::max<LONG>(design_edge, b.design_right);
        LONG edge = 0;
        for (const Box& b : boxes) if (b.design_right >= design_edge - f.px(4)) edge = std::max<LONG>(edge, b.r.right);
        for (Box& b : boxes)   // (d)
            if (b.design_right >= design_edge - f.px(4) && b.r.right < edge)
                SetWindowPos(b.h, nullptr, 0, 0, edge - b.r.left, b.r.bottom - b.r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// (lead, 2:13 PM 12-17: "Make every line a short label: value pair as statistics panels do ..., with the detail in the
// tooltip or help text if needed"): what the figures of a Statistics line count, by the line's first label (FmWinOutput::statistics()).
const wchar_t* fm_stat_tip(const std::wstring& line)
{
    static const struct { const wchar_t* start; const wchar_t* tip; } kTips[] = {
        { L"Sample rate:", L"The rate the synth makes its sound at." },
        { L"Voice limit:", L"Voice limit: the most notes that can sound at once now. Maximum: the highest limit this engine takes. Voices reserved: "
                           L"the voices the engine has memory set aside for now. Engine resets: how many times the engine's settings went back to "
                           L"their defaults and the player put its voice limit back." },
        { L"Refused voice limit:", L"A voice limit the engine could not reserve memory for, and how many times that happened; the limit before it stays." },
        { L"Received:", L"Received: MIDI messages that reached the synth. Dropped: messages it threw away (\"too late\": of those, the ones that "
                        L"came too late to play). Skipped at Stop: messages still waiting when playback stopped." },
        { L"Queued:", L"Queued: messages received but not yet given to the engine, now. Blocks carried over: pieces of sound that ended with "
                      L"messages still queued, which then went into the next piece." },
        { L"Given to engine:", L"The engine's own counts: messages given to it, refused by it, played, and played late." },
        { L"Voices playing:", L"Notes sounding now, and the most at once since the statistics were last reset." },
        { L"Automatic voice limit:", L"Cap: the most voices the automatic voice limit allows. Allowed now: what it allows at this moment. Faded out: "
                                     L"notes it faded out early to keep up." },
        { L"Sound gaps:", L"How many times the sound output ran out of sound (an audio dropout), since the statistics were last reset." },
    };
    for (const auto& t : kTips)
        if (line.compare(0, wcslen(t.start), t.start) == 0) return t.tip;
    return L"";
}

// ---- the level meter
bool level_contrast()
{
    if (g_page && g_page->test_contrast >= 0) return g_page->test_contrast != 0;
    HIGHCONTRASTA hc = {};   // (the A call: Windows 95 and 98 have only that one)
    hc.cbSize = sizeof(hc);
    return SystemParametersInfoA(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}
// Measured while the window is open and not minimised (no cost otherwise). Not only on the Sound tab: turning it on starts the
// highest level and the count again, and FM gain and the Limiter, which act on them, are on the Advanced tab.
void level_watch(FmWinOutput& fm) { fm.meter_watch(g_fm_form && g_fm_form->hwnd && !IsIconic(g_fm_form->hwnd)); }
double level_part(double db) { return std::max(0.0, std::min(1.0, (db - sfi::kBarMinDb) / (0.0 - sfi::kBarMinDb))); }
void level_paint_bar(Page& p, HDC dc, const RECT& rc)
{
    const bool hc = level_contrast();
    auto fill = [dc](const RECT& r, COLORREF c, bool frame = false) { HBRUSH b = ui::paint_brush(c); if (frame) FrameRect(dc, &r, b); else FillRect(dc, &r, b); ui::paint_brush_release(b); };
    fill(rc, GetSysColor(COLOR_WINDOW));
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (p.level.running) {
        const int n = static_cast<int>(level_part(FmWinOutput::meter_db(p.level.level)) * (w - 2));
        if (hc) { if (n > 0) { const RECT r = { 1, 1, 1 + n, h - 1 }; fill(r, GetSysColor(COLOR_HIGHLIGHT)); } }
        else for (int x = 0; x < n; ++x) {
            const RECT col = { 1 + x, 1, 2 + x, h - 1 };
            fill(col, sfi::bar_colour(sfi::kBarMinDb + (0.0 - sfi::kBarMinDb) * x / static_cast<double>(std::max(1, w - 3))));
        }
        const double peak = FmWinOutput::meter_db(p.level.peak);
        if (peak > sfi::kBarMinDb) {   // a thin mark at the highest level reached
            const int x = 1 + static_cast<int>(level_part(peak) * (w - 4));
            const RECT mark = { x, 1, x + 2, h - 1 };
            fill(mark, hc ? GetSysColor(COLOR_WINDOWTEXT) : peak > 0.05 ? sfi::kBad : RGB(60, 60, 60));
        }
    }
    fill(rc, GetSysColor(hc ? COLOR_WINDOWTEXT : COLOR_3DSHADOW), true);
}
// 1 = the count grew at this refresh, 2 = less than a second ago, 4 = something is counted, 8 = the limiter is on, 16 = high contrast
int level_light_state(const Page& p) { return (p.bright ? 1 : 0) | (p.lit ? 2 : 0) | (p.level.over > 0 ? 4 : 0) | (p.level.limiter ? 8 : 0) | (level_contrast() ? 16 : 0); }
void level_paint_light(Page& p, HDC dc, const RECT& rc)
{
    const int s = level_light_state(p);
    const bool hc = (s & 16) != 0, full = (s & 1) != 0 || (hc && (s & 2) != 0), counted = (s & 7) != 0;
    const COLORREF face = GetSysColor(COLOR_BTNFACE), on = hc ? GetSysColor(COLOR_HIGHLIGHT) : sfi::kBad;
    auto brush = [dc](const RECT& r, COLORREF c, bool frame) { HBRUSH b = ui::paint_brush(c); if (frame) FrameRect(dc, &r, b); else FillRect(dc, &r, b); ui::paint_brush_release(b); };
    brush(rc, full ? on : (s & 2) ? sfi::blend(face, sfi::kBad, 0.25) : face, false);
    const COLORREF edge = hc ? GetSysColor(COLOR_BTNTEXT) : counted ? sfi::kBad : GetSysColor(COLOR_3DSHADOW);
    brush(rc, edge, true);
    if (counted && !full) { RECT in = rc; InflateRect(&in, -1, -1); brush(in, edge, true); }   // two pixels while something is counted
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, full ? (hc ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255)) : counted && !hc ? sfi::kBad : GetSysColor(COLOR_BTNTEXT));
    HGDIOBJ old = SelectObject(dc, g_fm_form->ctx->ui_bold_font());
    RECT t = rc;
    ui::draw_text(dc, (s & 8) ? L"LIMIT" : L"CLIP", -1, &t, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    SelectObject(dc, old);
}
// the light can be reached with Tab (it shows, it has no click); a screen reader says what it shows
void level_light_name(const Page& p)
{
    // (given outright: Windows would take the label before it, "Sound gaps 0", for the name)
    const wchar_t* name = p.level.limiter ? (p.level.over > 0 ? L"LIMIT light: the limiter turned loud passages down" : L"LIMIT light: off")
                                               : (p.level.over > 0 ? L"CLIP light: the sound was too loud and got cut" : L"CLIP light: off");
    if (set_text_changed(p.level_light, name)) ui::set_screen_reader_name(p.level_light, name);
}
void level_tips(bool limiter)
{
    if (!g_fm_form || !g_page || !g_page->level_light) return;
    g_fm_form->tip(g_page->level_light, limiter
        ? L"Lights up when the limiter turns a loud passage down. To stop that, lower FM gain on the Advanced tab; Volume makes everything quieter but does not change it."
        : L"Lights up when the sound is too loud and gets cut (clipped), which distorts it. To stop that, lower FM gain or turn on the Limiter, both on the Advanced tab.");
    g_fm_form->tip(g_page->over_text, limiter
        ? L"How many short pieces of sound (blocks) the limiter turned down."
        : L"How many short pieces of sound (blocks) were too loud and got cut.");
}
// The Sound tab's meter; true when something shown changed.
bool refresh_level(FmWinOutput& fm)
{
    Page& p = *g_page;
    if (!p.level_bar || !g_fm_form || g_last_tab != 0) return false;
    const DWORD now = GetTickCount();
    if (fm.limiter_acts() != p.limiter_shown) {   // the count changes its meaning: it starts again
        p.limiter_shown = fm.limiter_acts();
        fm.meter_reset();
        level_tips(p.limiter_shown);
    }
    p.level = fm.meter_reading(now);
    p.level.level = std::min(p.level.level, p.level.peak);   // (after a reset the level is still falling: never above the highest)
    const FmWinOutput::MeterReading& m = p.level;
    p.bright = m.over > p.over_seen;
    p.over_seen = m.over;
    if (p.bright) { p.lit = true; p.lit_since = now; }
    else if (m.over == 0 || now - p.lit_since >= 1000) p.lit = false;
    const double level = FmWinOutput::meter_db(m.level), peak = FmWinOutput::meter_db(m.peak);
    bool changed = set_text_changed(p.level_text, (L"LEVEL " + (m.running ? sfi::db_text(level) : std::wstring(L"-"))).c_str());
    changed |= set_text_changed(p.peak_text, (L"PEAK " + (m.running ? sfi::db_text(peak) : std::wstring(L"-"))).c_str());
    changed |= set_text_changed(p.over_text, (synth_word(m.limiter ? app::UiWord::LimitedBlocks : app::UiWord::ClippedBlocks, L" ") + widen(synths::format_count(m.over))).c_str());
    const uint64_t gaps = p.test_gaps >= 0 ? static_cast<uint64_t>(p.test_gaps) : fm.sound_dropouts();   // (project decision of 12-23): the Statistics tab's word and figure
    changed |= set_text_changed(p.gaps_text, (L"Sound gaps " + widen(synths::format_count(gaps))).c_str());
    const bool hc = level_contrast();
    auto colour = [&](HWND h, bool over) {
        const COLORREF c = over && !hc ? sfi::kBad : GetSysColor(COLOR_WINDOWTEXT);
        std::map<HWND, COLORREF>::iterator it = g_fm_form->colors.find(h);
        if (it != g_fm_form->colors.end() ? it->second == c : c == GetSysColor(COLOR_WINDOWTEXT)) return;
        g_fm_form->colors[h] = c;
        InvalidateRect(h, nullptr, TRUE);
    };
    colour(p.level_text, m.running && level > 0.05);
    colour(p.peak_text, m.running && peak > 0.05);
    colour(p.over_text, m.over > 0);
    colour(p.gaps_text, gaps > 0);
    RECT rc;
    GetClientRect(p.level_bar, &rc);
    const int w = rc.right - rc.left;
    const int bar = m.running ? static_cast<int>(level_part(level) * (w - 2)) : 0;
    const int mark = m.running && peak > sfi::kBarMinDb ? static_cast<int>(level_part(peak) * (w - 4)) * 2 + (peak > 0.05 ? 1 : 0) : -1;
    if (bar != p.bar_drawn || mark != p.mark_drawn) { p.bar_drawn = bar; p.mark_drawn = mark; InvalidateRect(p.level_bar, nullptr, FALSE); changed = true; }
    const int light = level_light_state(p);
    if (light != p.light_drawn) { p.light_drawn = light; level_light_name(p); InvalidateRect(p.level_light, nullptr, FALSE); changed = true; }
    return changed;
}

bool refresh_meter(FmWinOutput& fm, bool halfSecond = true)
{
    Page& p = *g_page;
    bool changed = refresh_level(fm);
    FmWinOutput::LoadReading r = fm.load_reading();
    const DWORD tick = GetTickCount();
    // (project decision; "fixed slow timers
    // ... go"): the load of the callbacks since the previous refresh, at every refresh; kept while no callback came. Was: the highest
    // of each half second by the clock.
    (void)halfSecond;
    if (r.fresh || !r.running || !p.busy_started) {
        p.busy_shown = r.running ? r.busy_pct : 0;
        p.busy_gather = 0;
        p.busy_tick = tick;
        p.busy_started = true;
    }
    r.busy_pct = p.busy_shown;
    const int pos = r.running ? std::min(100, r.busy_pct) : 0;
    if (pos != p.meter_pos) { p.meter_pos = pos; SendMessageW(p.meter, PBM_SETPOS, static_cast<WPARAM>(pos), 0); changed = true; }
    wchar_t b[160];
    // (project decision of 12-17 so far" wording after 'most' (or restructure the "Voices playing:" line to
    // how a UI is supposed to present it), and let the limit number automatically update based on how the limit changes with automatic
    // voice limit"): "Voices playing: N of LIMIT    Most: N", LIMIT = the voices the automatic voice limit allows now while it is on.
    const synths::FmCore::AutoVoiceReading al = fm.auto_voice_reading();
    const unsigned limit_now = (r.running && al.enabled && al.allowed > 0) ? al.allowed : r.voice_limit;
    if (!r.running) {
        changed |= set_text_changed(p.meter_text, L"not playing");
        WFMT(b, "Voices playing: - of %u", limit_now);
    } else {
        WFMT(b, r.busy_pct > 100 ? "%d %%  (too slow)" : "%d %%", r.busy_pct);
        changed |= set_text_changed(p.meter_text, b);
        WFMT(b, "Voices playing: %u of %u    Most: %u", r.voices, limit_now, r.voices_peak);
    }
    changed |= set_text_changed(p.voices_text, b);
    if (p.voices_warn) {   // the refusal is shown here too, not only on the Statistics tab
        wchar_t w[200] = {};
        if (r.running && r.voice_in_force != 0 && r.voice_in_force != r.voice_limit)
            WFMT(w, "Not enough memory for %u notes at once: the limit in force is %u.", r.voice_limit, r.voice_in_force);
        changed |= set_text_changed(p.voices_warn, w);
    }
    if (p.rate_combo && !SendMessageW(p.rate_combo, CB_GETDROPPEDSTATE, 0, 0)) {   // (R4): after a refused rate, the rate in force
        const synths::FmRow* rr = row_of(synths::kFmRateHz);
        for (size_t i = 0; rr && i < rr->opts.size(); i++)
            if (rr->opts[i].first == fm.setting(synths::kFmRateHz) && SendMessageW(p.rate_combo, CB_GETCURSEL, 0, 0) != static_cast<LRESULT>(i))
                SendMessageW(p.rate_combo, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
    }
    // the synth's own statistics text (as the other synths' pages show theirs), "Behind now" among it; only changed lines are set
    const synths::SynthTextStats t = fm.statistics();
    bool stats_changed = false;
    for (int i = 0; i < kStatLabels; i++) {
        if (!p.stat_line[i]) continue;
        const std::wstring w = static_cast<size_t>(i) < t.lines.size() ? widen(t.lines[static_cast<size_t>(i)]) : std::wstring();
        wchar_t cur[512] = {};
        GetWindowTextW(p.stat_line[i], cur, 511);
        if (w != cur) {
            SetWindowTextW(p.stat_line[i], w.c_str());
            changed = stats_changed = true;
            const std::wstring tip = fm_stat_tip(w);   // the line's explanation (lines move between rows as some come and go)
            if (g_fm_form && (!tip.empty() || g_fm_form->tip_texts.count(p.stat_line[i]))) g_fm_form->tip(p.stat_line[i], tip, nullptr);
        }
    }
    // (project decision: the opening "is doing unnecessary extra work"): not while the window is being built, which lays the
    // statistics out itself after filling them (the first fill here measured every line once more for nothing)
    if (stats_changed && g_fm_form && !p.building) {
        layout_stats(*g_fm_form, p);   // a line that now wraps (or no longer does) moves the ones below
        synth_form_update_tips(*g_fm_form);   // the tooltips' places follow the lines
    }
    return changed;
}

// on a themed Windows (XP and later) the tab control's page is lighter than the form's grey, and every label, tick box
// and group box sat on the darker grey. The form paints the tab page's own theme background behind them (what a dialog page does with
// EnableThemeDialogTexture), and labels leave their background to it. uxtheme.dll is loaded at run time: Windows 98 and 2000 have none,
// nothing is installed there, and the window stays as it was.
typedef void* (WINAPI* OpenThemeDataFn)(HWND, LPCWSTR);
typedef HRESULT (WINAPI* CloseThemeDataFn)(void*);
typedef HRESULT (WINAPI* DrawThemeBackgroundFn)(void*, HDC, int, int, const RECT*, const RECT*);
typedef HRESULT (WINAPI* DrawThemeParentBackgroundFn)(HWND, HDC, const RECT*);
typedef BOOL (WINAPI* IsThemeActiveFn)();
typedef void* (WINAPI* GetWindowThemeFn)(HWND);
struct TabTheme {
    HMODULE module = nullptr;
    OpenThemeDataFn open = nullptr;
    CloseThemeDataFn close = nullptr;
    DrawThemeBackgroundFn draw = nullptr;
    DrawThemeParentBackgroundFn draw_parent = nullptr;
    IsThemeActiveFn active = nullptr;
    GetWindowThemeFn window_theme = nullptr;   // the tab control's own theme (none = classic controls)
    void* theme = nullptr;
    HWND tab = nullptr;
    WNDPROC old_proc = nullptr;
    HBRUSH pane_brush = nullptr;   // the tab page's colour as one solid brush (for group boxes, tick boxes and track bars)
};
TabTheme g_tt;

// whether the tab control comes from the version 6 common controls (the themed ones): the version of the module that holds
// the tab control's class procedure. GetWindowTheme(tab) is always empty on Windows 10 (the control opens its theme
// without naming its window), so the page colour was never painted and every label, tick box and group box kept the form's grey on the
// white page. VirtualQuery and DllGetVersion exist on every Windows; an ANSI program (the Windows 98 build) gets a call handle instead of
// the procedure from GetClassLongPtrW, which is no module, and older common controls answer below 6, so those stay classic as before.
struct TabDllVersion { DWORD size, major, minor, build, platform; };
typedef HRESULT (CALLBACK* TabDllGetVersionFn)(TabDllVersion*);
bool tab_is_v6(HWND tab)
{
    if (!tab) return false;
    const void* proc = reinterpret_cast<const void*>(GetClassLongPtrW(tab, GCLP_WNDPROC));
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!proc || VirtualQuery(proc, &mbi, sizeof(mbi)) != sizeof(mbi) || !mbi.AllocationBase || mbi.Type != MEM_IMAGE) return false;
    const TabDllGetVersionFn get = reinterpret_cast<TabDllGetVersionFn>(GetProcAddress(static_cast<HMODULE>(mbi.AllocationBase), "DllGetVersion"));
    TabDllVersion v = { sizeof(TabDllVersion), 0, 0, 0, 0 };
    return get && SUCCEEDED(get(&v)) && v.major >= 6;
}
void tab_theme_open()
{
    if (g_tt.theme && g_tt.close) g_tt.close(g_tt.theme);
    // only when the tab control draws itself themed. A program without the version 6 common controls (the Windows 98
    // build) has classic controls even on a themed Windows; the themed page colour then showed as white boxes around the labels.
    // checked with tab_is_v6; GetWindowTheme(tab) is empty on Windows 10 even for a themed tab control.
    const bool themed_tab = tab_is_v6(g_tt.tab);
    g_tt.theme = (themed_tab && g_tt.active && g_tt.active() && g_tt.open) ? g_tt.open(g_tt.tab, L"TAB") : nullptr;
    if (g_tt.pane_brush) { DeleteObject(g_tt.pane_brush); g_tt.pane_brush = nullptr; }
    if (g_tt.theme && g_tt.draw) {
        HDC sdc = GetDC(nullptr);
        HDC mdc = CreateCompatibleDC(sdc);
        // a page-sized piece, sampled in its middle (well inside the pane's border)
        HBITMAP bmp = CreateCompatibleBitmap(sdc, 200, 200);
        HGDIOBJ oldbmp = SelectObject(mdc, bmp);
        RECT all = { 0, 0, 200, 200 };
        g_tt.draw(g_tt.theme, mdc, 9, 0, &all, &all);
        const COLORREF px = GetPixel(mdc, 100, 100);
        SelectObject(mdc, oldbmp);
        DeleteObject(bmp);
        DeleteDC(mdc);
        ReleaseDC(nullptr, sdc);
        g_tt.pane_brush = CreateSolidBrush(px);
    }
}
void tab_pane_rect(HWND form, RECT* pane)   // the tab page's rectangle in the form's client coordinates
{
    RECT tr, disp;
    GetWindowRect(g_tt.tab, &tr);
    MapWindowPoints(nullptr, form, reinterpret_cast<POINT*>(&tr), 2);
    disp = tr;
    OffsetRect(&disp, -tr.left, -tr.top);
    SendMessageW(g_tt.tab, TCM_ADJUSTRECT, FALSE, reinterpret_cast<LPARAM>(&disp));
    *pane = tr;
    pane->top = tr.top + disp.top - 2;
}
HWND g_tab_paint_form = nullptr;   // the FM form whose drawn labels the tab control paints (tab_paint_install)
// the drawn labels inside group boxes, painted on the form's background (`dc` the form's, `cb` its clip box). A group box
// lies over the tab control, whose painting is clipped away under it, so a label inside one shows only what the form paints there (a
// themed group box asks its parent for its inside; a classic one leaves the form's erase). Only the parts inside visible group boxes are
// painted here: everything else is the tab control's (tab_paint_proc), so no label is painted twice. All drawn labels lie on the tab.
void paint_group_labels(HDC dc, HWND form, const RECT& cb)
{
    if (g_tab_paint_form != form || !g_fm_form || !g_fm_form->ctx) return;
    for (HWND c = GetWindow(form, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        wchar_t cls[16] = {};
        GetClassNameW(c, cls, 16);
        if (!IsWindowVisible(c) || lstrcmpiW(cls, L"Button") != 0 || (GetWindowLongW(c, GWL_STYLE) & BS_TYPEMASK) != BS_GROUPBOX) continue;
        RECT g, r;
        GetWindowRect(c, &g);
        MapWindowPoints(nullptr, form, reinterpret_cast<POINT*>(&g), 2);
        if (!IntersectRect(&r, &g, &cb)) continue;
        const int s = SaveDC(dc);
        vl::paint(dc, form, r, g_fm_form->ctx->ui_font(), g_fm_form->colors);
        RestoreDC(dc, s);
    }
}
LRESULT CALLBACK tab_theme_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const WNDPROC old = g_tt.old_proc;
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
        if (g_tt.theme && g_tt.close) g_tt.close(g_tt.theme);
        if (g_tt.pane_brush) { DeleteObject(g_tt.pane_brush); g_tt.pane_brush = nullptr; }
        g_tt.theme = nullptr; g_tt.tab = nullptr; g_tt.old_proc = nullptr;
        return CallWindowProcW(old, h, m, w, l);
    }
    if (m == 0x031A) {   // WM_THEMECHANGED
        const LRESULT r = CallWindowProcW(old, h, m, w, l);
        tab_theme_open();
        InvalidateRect(h, nullptr, TRUE);
        return r;
    }
    // (look check item 3): a themed group box or label asks for its parent's background with DrawThemeParentBackground, which
    // sends WM_PRINTCLIENT as well as WM_ERASEBKGND; WM_PRINTCLIENT got the form's grey, so the inside of every group box was darker than
    // the tab page around it. Both now paint the page.
    if ((m == WM_ERASEBKGND || m == WM_PRINTCLIENT) && g_tt.theme && g_tt.draw && g_tt.tab && IsWindow(g_tt.tab)) {
        CallWindowProcW(old, h, WM_ERASEBKGND, w, 0);   // the form's own grey first (outside the tab)
        RECT pane;
        tab_pane_rect(h, &pane);
        RECT cb = {};
        GetClipBox(reinterpret_cast<HDC>(w), &cb);   // (a themed control's request arrives clipped to the control; the theme call itself ignores a context's clip, so the box is passed)
        g_tt.draw(g_tt.theme, reinterpret_cast<HDC>(w), 9 /* TABP_PANE */, 0, &pane, &cb);
        // a group box lies over the tab control (whose painting is clipped away under it) and fills its inside with this
        // background, so the drawn labels inside a group box are painted here, on the page background, before the group box's frame.
        paint_group_labels(reinterpret_cast<HDC>(w), h, cb);   // only inside group boxes; the tab control paints the rest)
        return 1;
    }
    if (m == WM_CTLCOLORSTATIC && g_tt.theme && g_tt.pane_brush) {
        wchar_t cls[24] = {};
        GetClassNameW(reinterpret_cast<HWND>(l), cls, 24);
        // a scrub box (a read-only edit asks this way too) keeps its own field colour, as on the pages without tabs
        if (lstrcmpiW(cls, L"Edit") == 0 && (GetWindowLongW(reinterpret_cast<HWND>(l), GWL_STYLE) & ES_READONLY))
            return CallWindowProcW(old, h, m, w, l);
        // a group box, tick box or track bar: the page's colour as a brush (a track bar keeps the brush it got when it was made, so the
        // form is set up before the controls)
        if (lstrcmpiW(cls, L"Static") != 0) {
            SetBkMode(reinterpret_cast<HDC>(w), TRANSPARENT);
            return reinterpret_cast<LRESULT>(g_tt.pane_brush);
        }
    }
    if (m == WM_CTLCOLORSTATIC && g_tt.theme && g_tt.draw && g_tt.tab && IsWindow(g_tt.tab)) {
        // a label: its own background is the tab page's, drawn clipped to the label (the page's rectangle moved to the label's origin)
        HDC dc = reinterpret_cast<HDC>(w);
        HWND c = reinterpret_cast<HWND>(l);
        if (g_fm_form) {   // a text colour the page set (the level above 0 dB); it was lost on the themed page
            std::map<HWND, COLORREF>::const_iterator col = g_fm_form->colors.find(c);
            if (col != g_fm_form->colors.end()) SetTextColor(dc, col->second);
        }
        RECT pane, cr;
        tab_pane_rect(h, &pane);
        POINT o = { 0, 0 };
        RECT lr;
        if (vl::painting(c, &lr)) {   // a drawn label being printed: its own place on the form, as the separate label's
            o.x = lr.left; o.y = lr.top;
            cr = { 0, 0, lr.right - lr.left, lr.bottom - lr.top };
        } else {
            ClientToScreen(c, &o);
            ScreenToClient(h, &o);
            GetClientRect(c, &cr);
        }
        OffsetRect(&pane, -o.x, -o.y);
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, 0, 0, cr.right, cr.bottom);
        g_tt.draw(g_tt.theme, dc, 9 /* TABP_PANE */, 0, &pane, &cr);
        RestoreDC(dc, saved);
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
    }
    return CallWindowProcW(old, h, m, w, l);
}
void tab_theme_install(HWND form, HWND tab)
{
    if (!g_tt.module) {
        g_tt.module = LoadLibraryW(L"uxtheme.dll");   // absent on Windows 98 and 2000
        if (!g_tt.module) return;
        g_tt.open = reinterpret_cast<OpenThemeDataFn>(GetProcAddress(g_tt.module, "OpenThemeData"));
        g_tt.close = reinterpret_cast<CloseThemeDataFn>(GetProcAddress(g_tt.module, "CloseThemeData"));
        g_tt.draw = reinterpret_cast<DrawThemeBackgroundFn>(GetProcAddress(g_tt.module, "DrawThemeBackground"));
        g_tt.draw_parent = reinterpret_cast<DrawThemeParentBackgroundFn>(GetProcAddress(g_tt.module, "DrawThemeParentBackground"));
        g_tt.active = reinterpret_cast<IsThemeActiveFn>(GetProcAddress(g_tt.module, "IsThemeActive"));
        g_tt.window_theme = reinterpret_cast<GetWindowThemeFn>(GetProcAddress(g_tt.module, "GetWindowTheme"));
    }
    if (!g_tt.module || !g_tt.open || !g_tt.draw || !g_tt.draw_parent || !g_tt.active || !g_tt.window_theme || g_tt.old_proc) return;
    g_tt.tab = tab;
    tab_theme_open();
    if (!g_tt.theme) return;
    g_tt.old_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(form, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(tab_theme_proc)));
    if (!g_tt.old_proc) { g_tt.close(g_tt.theme); g_tt.theme = nullptr; }
}
// the tab pages' plain text labels are drawn, not separate controls (not with --no-window-labels). They belong
// to the form (places, colour question, screen readers, tooltips, as before), but the tab control lies over the form and paints over
// whatever the form paints, so the tab control paints them into its own window after its own painting (vl::set_painter sends their
// repaints here). The tab control is at the bottom of the window order with WS_CLIPSIBLINGS, so the controls stay above the labels, as
// they were above the separate labels' backgrounds.
WNDPROC g_tab_paint_old = nullptr;
void tab_paint_labels(HWND tab, HDC dc, const RECT& clip_tab)
{
    if (!g_tab_paint_form || !g_fm_form || !g_fm_form->ctx) return;
    POINT o = { 0, 0 };
    MapWindowPoints(tab, g_tab_paint_form, &o, 1);   // the tab control's origin in the form's client pixels
    POINT prev = { 0, 0 };
    SetViewportOrgEx(dc, -o.x, -o.y, &prev);          // (the old origin back below; drawing in the form's pixels from here)
    SetViewportOrgEx(dc, prev.x - o.x, prev.y - o.y, nullptr);
    RECT clip = clip_tab;
    OffsetRect(&clip, o.x, o.y);
    vl::paint(dc, g_tab_paint_form, clip, g_fm_form->ctx->ui_font(), g_fm_form->colors);
    SetViewportOrgEx(dc, prev.x, prev.y, nullptr);
}
LRESULT CALLBACK tab_paint_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const WNDPROC old = g_tab_paint_old;
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
        g_tab_paint_old = nullptr;
        g_tab_paint_form = nullptr;
        return CallWindowProcW(old, h, m, w, l);
    }
    if (m == WM_PAINT && !w) {   // the tab control paints itself, then the labels over the same area (its own window's clip: the
        RECT u = {};             // controls above it stay out)
        const BOOL any = GetUpdateRect(h, &u, FALSE);
        const LRESULT r = CallWindowProcW(old, h, m, w, l);
        if (any) {
            HDC dc = GetDC(h);
            if (dc) { IntersectClipRect(dc, u.left, u.top, u.right, u.bottom); tab_paint_labels(h, dc, u); ReleaseDC(h, dc); }
        }
        return r;
    }
    if (m == WM_PRINTCLIENT && w) {   // a picture of the window (PrintWindow): the labels as well
        const LRESULT r = CallWindowProcW(old, h, m, w, l);
        RECT all = {};
        GetClientRect(h, &all);   // (vlabels.h's redirect: the real call for the tab control)
        const int saved = SaveDC(reinterpret_cast<HDC>(w));
        tab_paint_labels(h, reinterpret_cast<HDC>(w), all);
        RestoreDC(reinterpret_cast<HDC>(w), saved);
        return r;
    }
    return CallWindowProcW(old, h, m, w, l);
}
// without a visual style (Windows 98/2000, the classic theme; tab_theme_proc is then not installed or passes the erase on)
// the form's own erase is the background of the group boxes' insides: the drawn labels there are painted after it.
WNDPROC g_form_labels_old = nullptr;
LRESULT CALLBACK form_labels_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const WNDPROC old = g_form_labels_old;
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
        g_form_labels_old = nullptr;
        return CallWindowProcW(old, h, m, w, l);
    }
    if (m == WM_ERASEBKGND && w && !g_tt.theme) {
        const LRESULT r = CallWindowProcW(old, h, m, w, l);
        RECT cb = {};
        GetClipBox(reinterpret_cast<HDC>(w), &cb);
        paint_group_labels(reinterpret_cast<HDC>(w), h, cb);
        return r;
    }
    return CallWindowProcW(old, h, m, w, l);
}
std::string g_fm_label_note;     // labels_drawn_choice's reason, for the --open-timing mark in show_fm_page
bool g_fm_label_chosen = false;  // what labels_drawn_choice said (before the tab-page checks below)
void tab_paint_install(SynthForm& f, HWND tab)
{
    f.vlabels = sfi::labels_drawn_choice(f.hwnd, &g_fm_label_note);   // (as the Sonivox page; without oleacc only while no screen reader runs)
    g_fm_label_chosen = f.vlabels;
    // where Windows' own label cannot paint into the window (the stamp; possibly Windows 95), the player's own drawing fills
    // a label with the window grey, which differs from a themed tab page: separate labels there. (Classic pages are that grey.)
    if (f.vlabels && g_tt.theme && f.ctx && !vl::stamp_ready(f.ctx->ui_font())) f.vlabels = false;
    if (!f.vlabels || g_tab_paint_old || g_form_labels_old) { f.vlabels = false; return; }
    g_tab_paint_form = f.hwnd;
    g_tab_paint_old = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(tab, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(tab_paint_proc)));
    if (!g_tab_paint_old) { g_tab_paint_form = nullptr; f.vlabels = false; return; }
    g_form_labels_old = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(f.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(form_labels_proc)));
    if (!g_form_labels_old) {   // (no classic painter: separate labels, the tab control's subclass taken off again)
        SetWindowLongPtrW(tab, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_tab_paint_old));
        g_tab_paint_old = nullptr; g_tab_paint_form = nullptr; f.vlabels = false; return;
    }
    f.vlabel_host = f.hwnd;
    vl::set_painter(f.hwnd, tab);
}
// every slider returns to its default with a double-click on it or a click on its name (the name's label passes the
// mouse to the form, so the form looks the click up). Subclassed with SetWindowLongPtr (SetWindowSubclass needs comctl32 5.80;
// Windows 98 has 4.72). A track bar without double-click messages gets its second press counted here.
struct SliderReset { WNDPROC old = nullptr; HWND label = nullptr; std::function<void()> reset; DWORD last_down = 0; POINT last_pt = { -9999, -9999 }; };
std::map<HWND, SliderReset> g_sliders;
WNDPROC g_form_click_old = nullptr;
LRESULT CALLBACK slider_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    std::map<HWND, SliderReset>::iterator it = g_sliders.find(h);
    if (it == g_sliders.end()) return DefWindowProcW(h, m, w, l);
    const WNDPROC old = it->second.old;
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
        g_sliders.erase(it);
        return CallWindowProcW(old, h, m, w, l);
    }
    if (m == WM_LBUTTONDBLCLK) { std::function<void()> r = it->second.reset; if (r) r(); return 0; }
    if (m == WM_LBUTTONDOWN) {
        const DWORD now = static_cast<DWORD>(GetMessageTime());
        const POINT pt = { static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l)) };
        SliderReset& s = it->second;
        const bool twice = now - s.last_down <= GetDoubleClickTime() && std::abs(pt.x - s.last_pt.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2
                           && std::abs(pt.y - s.last_pt.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
        s.last_down = now; s.last_pt = pt;
        if (twice) { s.last_down = 0; std::function<void()> r = s.reset; SetFocus(h); if (r) r(); return 0; }
    }
    return CallWindowProcW(old, h, m, w, l);
}
LRESULT CALLBACK form_click_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const WNDPROC old = g_form_click_old;
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
        g_form_click_old = nullptr;
        return CallWindowProcW(old, h, m, w, l);
    }
    if (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) {
        POINT pt = { static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l)) };
        ClientToScreen(h, &pt);
        for (std::map<HWND, SliderReset>::iterator it = g_sliders.begin(); it != g_sliders.end(); ++it) {
            RECT r;
            if (!it->second.label || !IsWindowVisible(it->second.label) || !IsWindowVisible(it->first)) continue;
            GetWindowRect(it->second.label, &r);
            if (PtInRect(&r, pt)) { std::function<void()> fn = it->second.reset; if (fn) fn(); return 0; }
        }
    }
    return CallWindowProcW(old, h, m, w, l);
}
void slider_reset_install(HWND form, HWND track, HWND label, std::function<void()> reset)
{
    SliderReset& s = g_sliders[track];
    s.label = label;
    s.reset = reset;
    s.old = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(track, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(slider_proc)));
    if (!s.old) { g_sliders.erase(track); return; }
    if (!g_form_click_old) g_form_click_old = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(form, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(form_click_proc)));
}

// (project decision): the farthest right edge (client pixels) any tab's controls will reach, worked out before any tab is built, from the measured
// text of every row and the same rules the form and fit_tabs apply when the tabs are built: a one-line text control widens to its text
// (SynthForm::make / text_need, combo), later controls of its row move right by as much (SynthForm::shift_for), a group box grows around
// the controls that start inside it and a column of boxes starts past the column to its left (fit_tabs (b), (c)). The window is sized
// from it at opening, so the tabs can be built the first time they are shown (grow_to_fit stays as a safety; the self-test fails when a
// tab built after opening still needs a larger window). Controls widen only with the pixel font (50 %); the boxes' padding applies at
// every scale. Keep it in step with show_fm_page's builders.
struct FmPredict {
    SynthForm& f;
    FmWinOutput& fm;
    struct Wid { int y, h, right, extra; };
    struct Piece { int left, top, right; };
    struct Box { int left, top, right, bottom; };
    std::vector<Wid> wid;
    std::vector<Piece> pieces;
    std::vector<Box> boxes;
    int floor = 0;   // as SynthForm::shift_floor
    FmPredict(SynthForm& form, FmWinOutput& out) : f(form), fm(out) {}
    int text(const std::wstring& t) const { return t.empty() ? 0 : f.ctx->text_width(t); }
    // as SynthForm::make + shift_for: the control's left edge (pixels) moved by the widened controls before it in its row
    int place(int x, int y, int w, int h, int need, bool box = false)
    {
        int shift = 0;
        const int hh = std::min(h, 24);
        for (const Wid& e : wid) if (e.right <= x && e.right > floor && e.y < y + hh && y < e.y + std::min(e.h, 24)) shift += e.extra;
        const int left = f.px(x) + shift;
        int width = f.px(w);
        if (!ui::pixel_font_on(f.ctx->scale_percent())) need = 0;   // (the form widens only with the pixel font)
        if (need > width) { wid.push_back({ y, h, x + w, need - width }); width = need; }
        if (box) boxes.push_back({ left, f.px(y), left + width, f.px(y) + f.px(h) });
        else pieces.push_back({ left, f.px(y), left + width });
        return left + width;
    }
    void label(const std::wstring& t, int x, int y, int w, int h = 18) { place(x, y, w, h, (!t.empty() && h <= 24) ? text(t) + f.px(8) : 0); }
    void check(const wchar_t* t, int x, int y, int w) { place(x, y, w, 20, text(t) + f.ctx->check_box_space() + f.px(12)); }
    void button(const wchar_t* t, int x, int y, int w, int h = 26) { place(x, y, w, h, text(t) + 2 * f.ctx->button_padding() + f.px(4)); }
    void plain(int x, int y, int w, int h) { place(x, y, w, h, 0); }
    void group(int x, int y, int w, int h) { place(x, y, w, h, 0, true); }
    void combo(const std::vector<std::wstring>& items, int x, int y, int w)   // as SynthForm::combo (its make has no text; then the lines)
    {
        int widest = 0;
        for (const std::wstring& s : items) widest = std::max(widest, text(s));
        place(x, y, w, 24, widest + GetSystemMetrics(SM_CXVSCROLL) + f.px(10));
    }
    void slider(uint16_t id, const wchar_t* t, int x, int y, int lw, int tw, int vw = 64)
    {
        label(t, x, y + 3, lw);
        plain(x + lw, y, tw, 24);
        label(value_text(id, fm.setting(id)), x + lw + tw + 4, y + 3, vw);
    }
    void combo_row(uint16_t id, const wchar_t* t, int x, int y, int lw, int cw)
    {
        label(t, x, y + 3, lw);
        std::vector<std::wstring> items;
        if (const synths::FmRow* r = row_of(id))
            for (size_t i = 0; i < r->opts.size(); i++) items.push_back(widen(r->opts[i].second) + (r->opts[i].first == r->def ? L" (default)" : L""));
        combo(items, x + lw, y, cw);
    }
    // fit_tabs (b) and (c) on the tab placed so far; returns its farthest right edge and starts the next tab
    int finish()
    {
        std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.left < b.left; });
        std::vector<int> owner(pieces.size(), -1);
        for (size_t k = 0; k < pieces.size(); k++)
            for (size_t i = 0; i < boxes.size(); i++)
                if (pieces[k].left >= boxes[i].left && pieces[k].left < boxes[i].right && pieces[k].top >= boxes[i].top && pieces[k].top < boxes[i].bottom) { owner[k] = static_cast<int>(i); break; }
        for (size_t k = 0; k < pieces.size(); k++)   // (b)
            if (owner[k] >= 0) boxes[static_cast<size_t>(owner[k])].right = std::max(boxes[static_cast<size_t>(owner[k])].right, pieces[k].right + f.px(10));
        int prev_right = INT_MIN;
        for (size_t i = 0; i < boxes.size();) {   // (c)
            size_t j = i;
            int col_right = INT_MIN;
            while (j < boxes.size() && boxes[j].left <= boxes[i].left + f.px(2)) j++;
            const int dx = (prev_right == INT_MIN) ? 0 : std::max(0, prev_right + f.px(6) - boxes[i].left);
            for (size_t k = i; k < j; k++) {
                if (dx > 0) {
                    for (size_t q = 0; q < pieces.size(); q++) if (owner[q] == static_cast<int>(k)) pieces[q].right += dx;
                    boxes[k].left += dx; boxes[k].right += dx;
                }
                col_right = std::max(col_right, boxes[k].right);
            }
            prev_right = std::max(prev_right, col_right);
            i = j;
        }
        int right = 0;
        for (const Piece& pc : pieces) right = std::max(right, pc.right);
        for (const Box& b : boxes) right = std::max(right, b.right);
        wid.clear(); pieces.clear(); boxes.clear(); floor = 0;
        return right;
    }
};
// Each tab's farthest right edge (pixels) into right[]. The rows are show_fm_page's, in its order. At every scale: without the pixel font
// nothing widens, but fit_tabs (b) still keeps 10 units inside a box past its controls (Performance's load figure ends at 575 of 582, so
// its Output box reaches 585: the window was 1 px wider whenever Performance was built, the earlier change's self-test at 100 %).
void fm_predict_right(SynthForm& f, FmWinOutput& fm, int right[kTabs])
{
    for (int t = 0; t < kTabs; t++) right[t] = 0;
    FmPredict s(f, fm);
    // Sound
    s.label(L"Sound set:", 18, 44, 88);
    s.combo(std::vector<std::wstring>(), 110, 40, 330);   // (filled after it is made: not widened)
    s.label(L"", 448, 44, 134);
    s.check(L"Stereo drums (Sonivox native sounds)", 110, 72, 400);
    s.label(L"", 110, 66, 472, 32);   // the line about the file
    s.slider(synths::kFmVolume, L"Volume:", 18, 100, 122, 330);
    s.label(L"LEVEL -00.0 dB", 18, 129, 118);
    s.plain(140, 128, 330, 18);
    s.label(L"PEAK +00.0 dB", 18, 154, 118);
    s.label(synth_word(app::UiWord::LimitedBlocks, L" 000,000"), 140, 154, 166);
    s.label(L"Sound gaps 000,000", 316, 154, 154);
    s.plain(478, 127, 60, 20);
    s.button(L"Reset counters", 478, 151, 104, 24);
    s.group(18, 184, 564, 84);
    s.check(L"Reverb", 30, 206, 100);
    s.slider(0x0C03, L"Reverb send for new songs:", 140, 202, 150, 200);
    s.check(L"Chorus", 30, 236, 100);
    s.button(L"General MIDI Reset", 18, 282, 150);
    s.label(L"Sets all 16 channels back to their starting values, as a song can do itself (General MIDI System On).", 178, 280, 400, 32);
#ifdef MIDIBN_WIN98_BUILD
    if (const char* slow = synths::fm_slow_cpu_name()) {
        wchar_t warn[200];
        WFMT(warn, "This PC has a %s processor: the built-in FM synth may stutter. Its note limit started at 4 (Performance tab).", slow);
        s.label(warn, 18, 326, 560);
    } else
#endif
    s.label(L"Every change applies at once, also while a song plays.", 18, 326, 560);
    right[0] = s.finish();
    // Effects
    {
        const int lw_left = fm_col_lw(f, 74, { L"Time:", L"Return:", L"Damping:", L"Feedback:", L"Rate:", L"Depth:", L"Mix:" });
        const int lw_right = fm_col_lw(f, 74, { L"Rate:", L"Depth:", L"Feedback:", L"Mix:", L"Drive:", L"Tone:", L"Level:", L"Type:", L"Cutoff:", L"Resonance:" });
        auto fx_box = [&](int x, int y, const wchar_t* name, std::initializer_list<std::pair<int, const wchar_t*>> rows) {
            const int lw = x < 302 ? lw_left : lw_right;
            const int h = 20 + static_cast<int>(rows.size()) * 22 + 4;
            s.group(x, y, 280, h);
            s.check(name, x + 8, y, 96);
            int ry = y + 20;
            for (const std::pair<int, const wchar_t*>& r : rows) {
                if (r.first == 0x0511) s.combo_row(static_cast<uint16_t>(r.first), r.second, x + 10, ry - 1, lw, 150);
                else s.slider(static_cast<uint16_t>(r.first), r.second, x + 10, ry - 2, lw, 150, 30);
                ry += 22;
            }
            return y + h + 6;
        };
        int y = 34;
        y = fx_box(18, y, L"Reverb", { { 0x0551, L"Time:" }, { 0x0552, L"Return:" }, { 0x0553, L"Damping:" } });
        y = fx_box(18, y, L"Delay", { { 0x0541, L"Time:" }, { 0x0542, L"Feedback:" }, { 0x0543, L"Return:" }, { 0x0544, L"Damping:" } });
        y = fx_box(18, y, L"Chorus", { { 0x0531, L"Rate:" }, { 0x0532, L"Depth:" }, { 0x0533, L"Mix:" } });
        y = 34;
        s.floor = 302;
        y = fx_box(302, y, L"Phaser", { { 0x0521, L"Rate:" }, { 0x0522, L"Depth:" }, { 0x0523, L"Feedback:" }, { 0x0524, L"Mix:" } });
        y = fx_box(302, y, L"Distortion", { { 0x0501, L"Drive:" }, { 0x0502, L"Tone:" }, { 0x0503, L"Level:" } });
        y = fx_box(302, y, L"Filter", { { 0x0511, L"Type:" }, { 0x0512, L"Cutoff:" }, { 0x0513, L"Resonance:" } });
        s.floor = 0;
        s.check(L"Bypass all effects (their settings are kept)", 18, 346, 400);
        right[1] = s.finish();
    }
    // Performance
    {
        const synths::FmRow* vr = row_of(0x0400);
        s.group(18, 36, 564, 74);
        s.label(L"Maximum notes at once:", 30, 58, 150);
        s.plain(184, 55, 64, 22);   // the notes box (an edit box is not widened)
        wchar_t range[40];
        WFMT(range, "(%d to %d)", vr ? vr->lo : 1, vr ? vr->hi : 32);
        s.label(range, 256, 58, 100);
#ifdef MIDIBN_WIN98_BUILD
        if (const char* slow = synths::fm_slow_cpu_name()) {
            wchar_t warn[120];
            WFMT(warn, "%s processor: FM may stutter", slow);
            s.label(warn, 350, 58, 220);
        }
#endif
        s.check(L"Automatic voice limit", 30, 84, 520);
        s.group(18, 118, 564, 104);
        s.label(L"Sound buffer:", 30, 139, 110);
        s.plain(140, 136, 110, 22);   // the scrub-or-type box
        s.check(L"Automatic", 262, 138, 134);
        s.slider(synths::kFmDelayMs, L"Fixed delay:", 30, 164, 110, 330);
        s.check(L"Exact note timing", 30, 194, 520);
        s.group(18, 230, 564, 104);
        s.combo_row(synths::kFmRateHz, L"Sample rate:", 30, 247, 110, 130);
        s.label(L"Engine load:", 30, 278, 100);
        s.plain(135, 276, 260, 18);
        s.label(L"", 405, 278, 170);
        s.label(L"", 30, 304, 540);
        s.label(L"", 18, 342, 564);
        right[2] = s.finish();
    }
    // Advanced
    {
        s.group(18, 36, 564, 74);
        s.check(L"Songs may switch the mode (General MIDI System On and Off messages)", 30, 56, 540);
        s.check(L"Obey a song's master volume message", 30, 82, 540);
        s.group(18, 118, 564, 78);
        s.slider(0x0803, L"FM gain:", 30, 136, 110, 330);
        s.check(L"Limiter (prevents clipping)", 30, 166, 400);
        s.group(18, 204, 564, 86);
        const int lw_cpu = fm_col_lw(f, 180, { L"Drop quiet operators sooner:", L"Operator limit:" });
        s.combo_row(0x0808, L"Drop quiet operators sooner:", 30, 256, lw_cpu, 160);
        s.combo_row(0x0809, L"Operator limit:", 30, 226, lw_cpu, 220);
        right[3] = s.finish();
    }
    // Statistics: its lines wrap to the box, which layout_stats makes as wide as the tab page
    s.group(18, 36, 564, 312);
    right[4] = s.finish();
}

// (project decision of 12-17): a safety
// since an earlier change: if a built tab's controls reach past the tab page, the tab control and the window grow (only ever grow) so they
// fit; the controls below the tab control (Restore Defaults, Close) move with the corner. With the width of fm_predict_right it is a
// no-op at 50 %, 100 % and 150 % (the self-test fails when a tab built after opening needs it). True when the window grew.
// predicted_right: an edge to make room for (fm_predict_right's, at opening before any tab is built).
bool grow_to_fit(SynthForm& f, Page& p, int predicted_right = 0)
{
    bool grew = false;
    RECT tr; GetWindowRect(p.tab, &tr); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&tr), 2);
    RECT disp = tr; TabCtrl_AdjustRect(p.tab, FALSE, &disp);
    int need_r = predicted_right, need_b = 0;   // fm_predict_right's edge, before any tab is built
    std::vector<HWND> below;
    for (HWND c = GetWindow(f.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        if (c == p.tab) continue;
        RECT r; GetWindowRect(c, &r); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&r), 2);
        if (r.top >= tr.bottom) { below.push_back(c); continue; }
        need_r = std::max<int>(need_r, r.right); need_b = std::max<int>(need_b, r.bottom);
    }
    int heads = 0;   // the tab headers in one row, without the scroll arrows
    for (int i = 0; i < kTabs; i++) { RECT ir; if (TabCtrl_GetItemRect(p.tab, i, &ir)) heads += ir.right - ir.left; }
    need_r = std::max<int>(need_r, tr.left + heads + f.px(8));
    const int dx = std::max<int>(0, need_r + static_cast<int>(tr.right - disp.right) + f.px(4) - static_cast<int>(tr.right));
    const int dy = std::max<int>(0, need_b + static_cast<int>(tr.bottom - disp.bottom) + f.px(4) - static_cast<int>(tr.bottom));
    if (dx || dy) {
        grew = true;
        RECT wr; GetWindowRect(f.hwnd, &wr);
        SetWindowPos(f.hwnd, nullptr, 0, 0, wr.right - wr.left + dx, wr.bottom - wr.top + dy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(p.tab, nullptr, 0, 0, tr.right - tr.left + dx, tr.bottom - tr.top + dy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        for (HWND c : below) {
            RECT r; GetWindowRect(c, &r); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&r), 2);
            SetWindowPos(c, nullptr, r.left + dx, r.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    // the bottom buttons too (at 50 % the widened "Restore Defaults" moved Close past the window's right edge)
    RECT cr; GetClientRect(f.hwnd, &cr);
    int below_r = 0;
    for (HWND c : below) { RECT r; GetWindowRect(c, &r); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&r), 2); below_r = std::max<int>(below_r, r.right); }
    const int bx = below_r + f.px(8) - static_cast<int>(cr.right);
    if (bx > 0) {
        grew = true;
        RECT wr; GetWindowRect(f.hwnd, &wr);
        SetWindowPos(f.hwnd, nullptr, 0, 0, wr.right - wr.left + bx, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT t2; GetWindowRect(p.tab, &t2);
        SetWindowPos(p.tab, nullptr, 0, 0, t2.right - t2.left + bx, t2.bottom - t2.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    layout_stats(f, p);   // the statistics box and lines to the grown tab page's width
    return grew;
}

// (project decision of 12-24): above 100 % the help bubbles are written as large as the page (they kept Windows' size, half
// the page's at 200 %). At 100 % and below they stay Windows' own. The font is a copy: the page's own is deleted when the scale changes,
// while this window can still be open. Returned for the caller to delete, nullptr when nothing is changed.
HFONT scale_tips(HWND tips, const ui::UiContext& ctx)
{
    if (!tips || ctx.scale_percent() <= 100) return nullptr;
    // The first Windows 95's bubbles (COMCTL32 4.00) cannot wrap and answer 0 here: larger, their one line would show even less of the text.
    if (SendMessageW(tips, TTM_GETMAXTIPWIDTH, 0, 0) <= 0) return nullptr;
    LOGFONTW page = {}, own = {};
    if (GetObjectW(ctx.ui_font(), sizeof(page), &page) != sizeof(page)) return nullptr;
    const HFONT before = reinterpret_cast<HFONT>(SendMessageW(tips, WM_GETFONT, 0, 0));
    if (before && GetObjectW(before, sizeof(own), &own) == sizeof(own) && std::abs(own.lfHeight) >= std::abs(page.lfHeight)) return nullptr;   // Windows' text set larger still
    const HFONT font = CreateFontIndirectW(&page);
    if (!font) return nullptr;
    SendMessageW(tips, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    int width = ctx.px(420);   // as SynthForm::tip, but never wider than the screen
    if (GetMonitorInfoW(MonitorFromWindow(GetWindow(tips, GW_OWNER), MONITOR_DEFAULTTONEAREST), &mi))
        width = std::max(1, std::min(width, static_cast<int>(mi.rcWork.right - mi.rcWork.left) - ctx.px(16)));
    SendMessageW(tips, TTM_SETMAXTIPWIDTH, 0, width);
    return font;
}
HFONT g_tip_font = nullptr;   // the open window's; deleted after it is gone (close_fm_page)
void scale_page_tips()        // the bubbles' window is made with the first bubble: called where one can have been made
{
    if (!g_tip_font && g_fm_form && g_fm_form->ctx) g_tip_font = scale_tips(g_fm_form->tips, *g_fm_form->ctx);
}
void drop_tip_font()
{
    if (g_tip_font) DeleteObject(g_tip_font);
    g_tip_font = nullptr;
}

// builds tab t if it is not built yet: its controls (show_fm_page's builders), its figures (Performance, Statistics),
// its fitting (fit_tabs on that tab only). After opening the window is not redrawn until the tab is complete, and the bottom buttons and
// the tab control are put back after the new controls in the keyboard order (as when every tab was built before them).
void ensure_tab(int t)
{
    if (!g_page || !g_fm_form || t < 0 || t >= kTabs || g_page->built[t] || !g_page->build) return;
    Page& p = *g_page;
    SynthForm& f = *g_fm_form;
    p.built[t] = true;
    const bool on_screen = !p.building && IsWindowVisible(f.hwnd);   // (WM_SETREDRAW TRUE would show a hidden window)
    if (on_screen) SendMessageW(f.hwnd, WM_SETREDRAW, FALSE, 0);
    p.cur = t;
    f.shift_group = t;   // each tab's widenings move only its own rows
    f.vlabel_make = true;   // the tab page's plain text labels are drawn (when f.vlabels)
    p.build(t);
    f.vlabel_make = false;
    if (f.vlabels) vl::acc::name_controls(f.hwnd);   // the controls named after a drawn label get that name for screen readers
    p.cur = 0;
    f.shift_group = -1;
    if (t == 2) p.meter_pos = -1;   // the meter is new: set its position at the next look
    if (t == 2 || t == 4) refresh_meter(st().fm);   // the meter, voices line and statistics get their text before the fitting
    scale_page_tips();
    fit_tabs(f, p, t, t);
    if (t == 4) layout_stats(f, p);
    if (!p.building) {
        if (p.restore) SetWindowPos(p.restore, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (p.close) SetWindowPos(p.close, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(p.tab, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        RECT w0; GetWindowRect(f.hwnd, &w0);
        if (grow_to_fit(f, p)) {
            RECT w1; GetWindowRect(f.hwnd, &w1);
            p.grew_late = true;   // (what the self-test names: which tab and how much)
            p.late_note = "tab " + std::to_string(t) + " needed " + std::to_string((w1.right - w1.left) - (w0.right - w0.left)) + " px more width and "
                        + std::to_string((w1.bottom - w1.top) - (w0.bottom - w0.top)) + " px more height";
        }
    }
    if (on_screen) {
        SendMessageW(f.hwnd, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(f.hwnd, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}
} // namespace fmpage

static void close_fm_page()
{
    if (!g_fm_form || !g_fm_form->hwnd) return;
    const HWND h = g_fm_form->hwnd;
    g_fm_form->hwnd = nullptr;
    st().fm.meter_watch(false);   // no measuring without the window
    LivePages::instance().remove(h);   //
    tool_form_keyboard(h, false);
    if (IsWindow(h)) DestroyWindow(h);
    fmpage::drop_tip_font();   // the bubbles' window went with it
}
static void show_fm_page(HWND owner, ui::UiContext* ctx)
{
    using namespace fmpage;
    if (g_fm_form && g_fm_form->hwnd && IsWindow(g_fm_form->hwnd)) {
        ShowWindow(g_fm_form->hwnd, SW_SHOWNORMAL);
        ::midibn::back::bring_to_front(g_fm_form->hwnd);
        return;
    }
    sfi::open_mark("start");   // test (--open-timing)
    drop_tip_font();   // (left over when the last window went without close_fm_page)
    g_fm_form.reset(new SynthForm());
    g_page.reset(new Page());
    SynthForm& f = *g_fm_form;
    Page& p = *g_page;
    f.on_close = [] { if (g_fm_form && g_fm_form->hwnd) PostMessageW(g_fm_form->hwnd, WM_APP + 1, 0, 0); };
    f.on_close_page = [] { close_fm_page(); };
    f.on_rebuild_page = [owner, ctx](HWND) { close_fm_page(); show_fm_page(owner, ctx); };
    f.layout_scale = fm_layout_scale(ctx);   // 50 % only (0 elsewhere)
    if (!tool_form_create(owner, ctx, L"Built-in synth (FM)", 600, 420, &f, true)) return;   // hidden until built (shown at the end)
    FmWinOutput& fm = st().fm;
    sfi::open_mark("FM: window made");
    sfi::register_drawn_class();   // the level bar and its light
    p.limiter_shown = fm.limiter_acts();
    level_watch(fm);

    p.tab = f.make(WC_TABCONTROLW, L"", WS_CLIPSIBLINGS | WS_TABSTOP, 8, 8, 584, 368);
    // installed before any control exists: a track bar asks its parent for its background once, when it is made, and keeps
    // that colour; installed at the end (as before), every track bar kept the form's grey.
    tab_theme_install(f.hwnd, p.tab);
    tab_paint_install(f, p.tab);   
    // the choice, in the --open-timing file (the 9x labels smoke test reads it; nothing is written without --open-timing)
    if (f.vlabels) sfi::open_mark(("FM: labels drawn by the window" + g_fm_label_note).c_str());
    else if (!g_fm_label_chosen) sfi::open_mark(("FM: separate labels" + g_fm_label_note).c_str());   // --no-window-labels, or no oleacc and a reader
    else sfi::open_mark("FM: separate labels (the labels cannot paint into the themed tab page, or the painter could not be installed)");
    sfi::open_mark("FM: tab control and theme");
    {
        static const wchar_t* names[kTabs] = { L"Sound", L"Effects", L"Performance", L"Advanced", L"Statistics" };
        for (int i = 0; i < kTabs; i++) {
            TCITEMW it = {};
            it.mask = TCIF_TEXT;
            it.pszText = const_cast<wchar_t*>(names[i]);
            SendMessageW(p.tab, TCM_INSERTITEMW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&it));
        }
    }
    {   // the window's width from every tab's measured rows, before any tab is built (fm_predict_right)
        RECT c0; GetClientRect(f.hwnd, &c0);
        fm_predict_right(f, fm, p.pred);
        int r = 0;
        for (int t = 0; t < kTabs; t++) r = std::max(r, p.pred[t]);
        if (r > 0) grow_to_fit(f, p, r);
        RECT c1; GetClientRect(f.hwnd, &c1);
        p.pre_dx = static_cast<int>(c1.right - c0.right);
    }
    sfi::open_mark("FM: width worked out");
    // the tabs' builders, kept by the page and run for one tab at a time (ensure_tab): the tab the window opens on now,
    // every other tab the first time it is shown. The form, page and synth outlive the builder (the page is replaced only at the next opening).
    SynthForm* fp = &f;
    Page* pp = &p;
    FmWinOutput* fmp = &fm;
    p.build = [fp, pp, fmp](int tab) {
    SynthForm& f = *fp;
    Page& p = *pp;
    FmWinOutput& fm = *fmp;
    // every control below belongs to the tab being built (p.cur)
    auto put = [&p](HWND c) { p.pages[p.cur].push_back(c); return c; };
    auto label = [&](const wchar_t* t, int x, int y, int w, int h = 18) { return put(f.label(t, x, y, w, h)); };
    auto group = [&](const wchar_t* t, int x, int y, int w, int h) { return put(f.make(L"BUTTON", t, BS_GROUPBOX, x, y, w, h)); };
    auto check = [&](uint16_t id, const wchar_t* text, int x, int y, int w, const wchar_t* what) {
        HWND c = put(f.check(text, x, y, w, fm.setting(id) != 0, [&fm, id](bool on) {
            fm.put_setting(id, on ? 1 : 0);
            if (g_page) for (const std::pair<uint16_t, HWND>& k : g_page->checks)
                if (k.first == id && IsWindow(k.second) && (SendMessageW(k.second, BM_GETCHECK, 0, 0) == BST_CHECKED) != on)
                    SendMessageW(k.second, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
        }));
        p.checks.push_back(std::make_pair(id, c));
        f.tip(c, tip_text(id, what));
        return c;
    };
    // a trackbar with its value beside it
    auto slider = [&](uint16_t id, const wchar_t* text, int x, int y, int lw, int tw, const wchar_t* what, int vw = 64) {
        const synths::FmRow* r = row_of(id);
        HWND l = label(text, x, y + 3, lw);
        int cid;
        HWND t = put(f.make(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS | TBS_BOTH, x + lw, y, tw, 24, &cid));
        SendMessageW(t, TBM_SETRANGEMIN, FALSE, r ? r->lo : 0);
        SendMessageW(t, TBM_SETRANGEMAX, FALSE, r ? r->hi : 127);
        SendMessageW(t, TBM_SETPAGESIZE, 0, r && r->hi - r->lo > 40 ? 10 : 1);
        const int v = fm.setting(id);
        // (project decision): a new track bar's position is already 0, and TBM_SETPOS to the position
        // it holds does not place the thumb in the new range (FM gain: -24 to +12, 0 sat at the left end). Another value first, then v.
        SendMessageW(t, TBM_SETPOS, FALSE, v != (r ? r->lo : 0) ? (r ? r->lo : 0) : (r ? r->hi : 127));
        SendMessageW(t, TBM_SETPOS, TRUE, v);
        HWND vt = label(value_text(id, v).c_str(), x + lw + tw + 4, y + 3, vw);
        f.tip(t, tip_text(id, what) + L" Double-click the slider or click its name to return to the default.", l);
        f.on_scroll[cid] = [&fm, id, t, vt] {
            const int nv = static_cast<int>(SendMessageW(t, TBM_GETPOS, 0, 0));
            SetWindowTextW(vt, value_text(id, nv).c_str());
            if (nv != fm.setting(id)) fm.put_setting(id, nv);
        };
        slider_reset_install(f.hwnd, t, l, [&f, cid, t, id] {
            const synths::FmRow* rr = row_of(id);
            if (!rr) return;
            SendMessageW(t, TBM_SETPOS, TRUE, rr->def);
            std::map<int, std::function<void()>>::iterator s = f.on_scroll.find(cid);
            if (s != f.on_scroll.end()) s->second();
        });
        return t;
    };
    auto combo_row = [&](uint16_t id, const wchar_t* text, int x, int y, int lw, int cw, const wchar_t* what) {
        const synths::FmRow* r = row_of(id);
        HWND l = label(text, x, y + 3, lw);
        std::vector<std::wstring> items;
        int sel = 0;
        const std::vector<std::pair<int, const char*>> opts = r ? r->opts : std::vector<std::pair<int, const char*>>();
        for (size_t i = 0; i < opts.size(); i++) {
            items.push_back(widen(opts[i].second) + (opts[i].first == r->def ? L" (default)" : L""));
            if (opts[i].first == fm.setting(id)) sel = static_cast<int>(i);
        }
        HWND c = put(f.combo(items, sel, x + lw, y, cw, [&fm, id, opts](int i) { if (i >= 0 && i < static_cast<int>(opts.size())) fm.put_setting(id, opts[static_cast<size_t>(i)].first); }));
        f.tip(c, tip_text(id, what), l);
        return c;
    };

    // "At 50% scale, the some elements within both synth windows are clipped."; HANDOVER-10 item 3): with the
    // pixel font (50 %) the labels of one column get one width, the column's widest caption, so every row's control starts at the same x
    // (a widened "Feedback:" moved only its own row: Delay's box grew past its column, and "Drop quiet operators sooner:" put its box right
    // of "Operator limit:"'s). Other scales: the designed width, unchanged.
    auto col_lw = [&f](int lw, std::initializer_list<const wchar_t*> captions) { return fm_col_lw(f, lw, captions); };

    // ---- Sound
    if (tab == 0) {
        HWND sl = label(L"Sound set:", 18, 44, 88);
        p.sound_set = put(f.combo(std::vector<std::wstring>(), 0, 110, 40, 330, [&fm](int i) {
            if (!g_page || i < 0 || i >= static_cast<int>(g_page->items.size())) return;
            // the arrow keys in the open list go over the divider; it sent them back to the line in force, so the lines below were out of reach
            if (g_page->items[static_cast<size_t>(i)].row == 0 && SendMessageW(g_page->sound_set, CB_GETDROPPEDSTATE, 0, 0)) {
                const int next = g_page->list_at > i ? i - 1 : i + 1;
                if (next >= 0 && next < static_cast<int>(g_page->items.size())) { i = next; SendMessageW(g_page->sound_set, CB_SETCURSEL, static_cast<WPARAM>(i), 0); }
            }
            g_page->list_at = i;
            const synths::FmSoundChoice c = g_page->items[static_cast<size_t>(i)];
            if (c.row == kOpenFileRow) { open_bank_file(fm); return; }   //
            if ((c.row == 0x0C04 && c.value == synths::kFmSetFromFile) || (c.row == synths::kFmPartBank && c.value == synths::kFmPartFromFile)) { choose_bank_file(fm, fm.bank_file().path); return; }   // read again: it may be back or changed
            g_page->file_error.clear();
            if (c.row == 0) { fill_sound_set(fm); return; }   // the divider line is not a choice: back to the line in force
            if ((fm.setting(0x0C00) != 0) != (c.gm_mode != 0)) fm.put_setting(0x0C00, c.gm_mode);   // the mode first, then the bank
            fm.put_setting(c.row, c.value);
            fill_sound_set(fm);
        }));
        sfi::open_mark("FM: sound list made");
        p.set_note = label(L"", 448, 44, 134);
        f.tip(p.sound_set, L"The sounds the synth plays. The banks above the divider are General MIDI banks: every channel plays the instrument its program names and channel 10 is drums, as a MIDI file expects. \"From a file...\" plays a bank of FM sounds that was made for the Sound Blaster's FM chip (WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL), or the voices of a Yamaha DX7 (SYX). The sets below the divider are not General MIDI: the FM-1 factory DX7 voices, and a DX7 file once you have chosen one. There each channel plays one of these voices by its program number, and there is no drum channel (channel 10 plays an ordinary voice). Picking a bank sets the mode, silences the notes and resets all 16 channels. Default: Sonivox native FM sounds (General MIDI).", sl);
        p.drums = check(0x0C05, L"Stereo drums (Sonivox native sounds)", 110, 72, 400, L"Spreads the drums of the Sonivox native sounds left and right (General MIDI mode).");
        p.file_line = label(L"", 110, 66, 472, 32);   // in the place of Stereo drums while there is something to say

        sfi::open_mark("FM: first check box");
        slider(synths::kFmVolume, L"Volume:", 18, 100, 122, 330, L"How loud the synth plays, from 0 to 200 percent.");
        sfi::open_mark("FM: first slider");

        // the level meter, its bar in line with the Volume slider. The light only shows: a click that set the volume, as on
        // the Sonivox page, would not end the distortion here (the Volume comes after it).
        p.level_text = label(L"LEVEL -00.0 dB", 18, 129, 118);   // (the widest text, for the width at 50 %)
        p.level_bar = put(f.make(L"MidiBnSynthDrawn", L"", 0, 140, 128, 330, 18));
        p.peak_text = label(L"PEAK +00.0 dB", 18, 154, 118);   // under LEVEL, so that both counts fit under the bar
        p.over_text = label(synth_word(app::UiWord::LimitedBlocks, L" 000,000").c_str(), 140, 154, 166);
        p.gaps_text = label(L"Sound gaps 000,000", 316, 154, 154);
        p.level_light = put(f.make(L"MidiBnSynthDrawn", L"", WS_TABSTOP, 478, 127, 60, 20));
        level_light_name(p);
        p.bar_ctl.paint = [&p](HDC dc, const RECT& rc) { level_paint_bar(p, dc, rc); };
        p.light_ctl.paint = [&p](HDC dc, const RECT& rc) { level_paint_light(p, dc, rc); };
        SetWindowLongPtrW(p.level_bar, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&p.bar_ctl));
        SetWindowLongPtrW(p.level_light, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&p.light_ctl));
        HWND rc_button = put(f.button(L"Reset counters", 478, 151, 104, [&fm] { fm.reset_counters(); if (g_page) refresh_meter(fm); }, 24));
        f.tip(p.level_bar, L"How loud the sound is now. Above 0 dB, in red, is how much too loud it is before the limiter turns it down or, with the limiter off, before it is cut.", p.level_text);
        f.tip(p.peak_text, L"The highest level since this window was opened, a new song started, the position in the song was changed or the counters were reset.");
        f.tip(p.gaps_text, L"How many times the sound stopped for a moment because the next piece was not ready in time. If this grows, raise the Sound buffer or lower the Voice limit. Counted since the counters were last reset.");
        f.tip(rc_button, L"Puts PEAK, both counts beside it and the counts on the Statistics tab back to zero.");
        level_tips(p.limiter_shown);

        group(L"Reverb and chorus", 18, 184, 564, 84);
        check(0x0550, L"Reverb", 30, 206, 100, L"Adds the sound of a room (reverb). Its settings are on the Effects tab.");
        slider(0x0C03, L"Reverb send for new songs:", 140, 202, 150, 200, L"How much reverb every channel starts with (controller 91). A change counts from the next General MIDI reset, which many songs send at their start.");
        check(0x0530, L"Chorus", 30, 236, 100, L"Makes the sound wider and fuller (chorus). Its settings are on the Effects tab.");

        p.gm_reset = put(f.button(L"General MIDI Reset", 18, 282, 150, [&fm] { fm.send_gm_reset(); }));
        label(L"Sets all 16 channels back to their starting values, as a song can do itself (General MIDI System On).", 178, 280, 400, 32);
        f.tip(p.gm_reset, L"Sets all 16 channels back to their General MIDI starting values: volume, pan, reverb send, bend range and program. Works only with the General MIDI sounds.");
#ifdef MIDIBN_WIN98_BUILD
        if (const char* slow = synths::fm_slow_cpu_name()) {   // FM stays available on a 486 or 386, with a warning
            wchar_t warn[200];
            WFMT(warn, "This PC has a %s processor: the built-in FM synth may stutter. Its note limit started at 4 (Performance tab).", slow);
            label(warn, 18, 326, 560);
        } else
#endif
        label(L"Every change applies at once, also while a song plays.", 18, 326, 560);
        sfi::open_mark("FM: Sound tab controls");
        fill_sound_set(fm);
    }
    sfi::open_mark("FM: Sound tab built");

    // ---- Effects: one box per effect, its tick box in the box's top line, two columns of three
    if (tab == 1) {
        const int lw_left = col_lw(74, { L"Time:", L"Return:", L"Damping:", L"Feedback:", L"Rate:", L"Depth:", L"Mix:" });
        const int lw_right = col_lw(74, { L"Rate:", L"Depth:", L"Feedback:", L"Mix:", L"Drive:", L"Tone:", L"Level:", L"Type:", L"Cutoff:", L"Resonance:" });
        auto fx_box = [&](int x, int y, const wchar_t* name, uint16_t on_id, const wchar_t* what, std::initializer_list<std::pair<int, const wchar_t*>> rows) {
            const int lw = x < 302 ? lw_left : lw_right;
            const int h = 20 + static_cast<int>(rows.size()) * 22 + 4;
            HWND box = group(L"", x, y, 280, h);
            check(on_id, name, x + 8, y, 96, what);
            int ry = y + 20, extra = 0;
            for (const std::pair<int, const wchar_t*>& rr : rows) { const std::pair<uint16_t, const wchar_t*> r(static_cast<uint16_t>(rr.first), rr.second);
                if (r.first == 0x0511) {
                    HWND list = combo_row(r.first, r.second, x + 10, ry - 1, lw, 150, L"Which part of the sound the filter lets through.");
                    {   // the closed list is taller than its row; the rows below it move down (from 100 % up too, where the box has room for it)
                        RECT lr;
                        GetWindowRect(list, &lr);
                        extra = std::max(0, static_cast<int>(((lr.bottom - lr.top) * 100 + f.px(100) - 1) / f.px(100)) - 20);
                        ry += extra;
                    }
                }
                else slider(r.first, r.second, x + 10, ry - 2, lw, 150, L"0 to 127.", 30);
                ry += 22;
            }
            if (!f.letters_grow()) extra = 0;
            if (extra) {
                RECT br;
                GetWindowRect(box, &br);
                SetWindowPos(box, nullptr, 0, 0, br.right - br.left, f.px(h + extra), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return y + h + extra + 6;
        };
        int y = 34;
        y = fx_box(18, y, L"Reverb", 0x0550, L"Adds the sound of a room.", { { 0x0551, L"Time:" }, { 0x0552, L"Return:" }, { 0x0553, L"Damping:" } });
        y = fx_box(18, y, L"Delay", 0x0540, L"Repeats the sound as an echo.", { { 0x0541, L"Time:" }, { 0x0542, L"Feedback:" }, { 0x0543, L"Return:" }, { 0x0544, L"Damping:" } });
        y = fx_box(18, y, L"Chorus", 0x0530, L"Makes the sound wider and fuller.", { { 0x0531, L"Rate:" }, { 0x0532, L"Depth:" }, { 0x0533, L"Mix:" } });
        y = 34;
        // (HANDOVER-5 item 1): the right column is built as if alone (the left column's widened labels would move each of
        // its rows by a different amount, since the columns' rows do not line up); fit_tabs (c) then moves the whole column past the left one
        f.shift_floor = 302;
        y = fx_box(302, y, L"Phaser", 0x0520, L"Adds a slow, swirling change to the sound.", { { 0x0521, L"Rate:" }, { 0x0522, L"Depth:" }, { 0x0523, L"Feedback:" }, { 0x0524, L"Mix:" } });
        y = fx_box(302, y, L"Distortion", 0x0500, L"Makes the sound rough, like an overdriven amplifier.", { { 0x0501, L"Drive:" }, { 0x0502, L"Tone:" }, { 0x0503, L"Level:" } });
        y = fx_box(302, y, L"Filter", 0x0510, L"Lets only the low, the middle or the high part of the sound through.", { { 0x0511, L"Type:" }, { 0x0512, L"Cutoff:" }, { 0x0513, L"Resonance:" } });
        f.shift_floor = 0;
        check(0x0571, L"Bypass all effects (their settings are kept)", 18, std::max(346, y - 3), 400, L"Skips the six effects above without changing their settings.");
    }
    sfi::open_mark("FM: Effects tab built");

    // ---- Performance
    if (tab == 2) {
        const synths::FmRow* vr = row_of(0x0400);
        group(L"Voices", 18, 36, 564, 74);
        HWND vl = label(L"Maximum notes at once:", 30, 58, 150);
        int eid;
        HWND e = put(f.make(L"EDIT", value_text(0x0400, fm.setting(0x0400)).c_str(), WS_TABSTOP | ES_NUMBER, 184, 55, 64, 22, &eid, WS_EX_CLIENTEDGE));
        HWND ud = put(CreateWindowExW(0, UPDOWN_CLASSW, L"", WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, 0, 0, 0, 0, f.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr));
        SendMessageW(ud, UDM_SETBUDDY, reinterpret_cast<WPARAM>(e), 0);
        SendMessageW(ud, UDM_SETRANGE32, vr ? vr->lo : 1, vr ? vr->hi : 32);
#ifdef MIDIBN_WIN98_BUILD
        SendMessageW(ud, UDM_SETPOS, 0, MAKELPARAM(fm.setting(0x0400), 0));   // (UDM_SETPOS32 needs comctl32 5.80; Windows 98 has 4.72; its limit is 254)
#else
        SendMessageW(ud, UDM_SETPOS32, 0, fm.setting(0x0400));   // UDM_SETPOS is signed 16 bit: 32,768 to 65,535 showed "1"
#endif
        g_page->voice_ud = ud;
        // below 100 % the arrows leave too little for the largest number: the box is made wider, and what follows moves by as much
        int wider = 0;
        {
            RECT er, room = {}, ur;
            SendMessageW(e, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&room));
            const int lack = f.ctx->text_width(L"65535") + 2 - static_cast<int>(room.right - room.left);
            if (lack > 0) {
                wider = (lack * 100 + f.px(100) - 1) / f.px(100);
                const int by = f.px(wider);
                GetWindowRect(e, &er);
                GetWindowRect(ud, &ur);
                MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&ur), 2);
                SetWindowPos(e, nullptr, 0, 0, er.right - er.left + by, er.bottom - er.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                SetWindowPos(ud, nullptr, ur.left + by, ur.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        wchar_t range[40];
        WFMT(range, "(%d to %d)", vr ? vr->lo : 1, vr ? vr->hi : 32);
        label(range, 256 + wider, 58, 100);
#ifdef MIDIBN_WIN98_BUILD
        if (const char* slow = synths::fm_slow_cpu_name()) {   //
            wchar_t warn[120];
            WFMT(warn, "%s processor: FM may stutter", slow);
            label(warn, 350 + wider, 58, 220);
        }
#endif
        f.tip(e, tip_text(0x0400, L"The most notes the synth plays at once; more notes need a faster PC. It stays the same after a reset."), vl);
        // a typed number is applied when the box loses focus or 400 ms after the last key (typing 65535 no longer applies
        // 6, 65, 655 and 6553 on the way: each cut the sounding notes and moved the voice memory); an arrow click applies at once.
        // (My own judgement: 400 ms is short enough to feel immediate; the user's wish is that settings apply at once.)
        // the typed number is orange above 2,048 (the rule is in extreme_values.h), as the Sonivox voice box above 16,384
        auto voice_colour = [&f, e](int v) { f.colors[e] = app::is_extreme(app::ExtremeBox::PcFmVoiceLimit, v) ? RGB(0x9C, 0x44, 0x00) : GetSysColor(COLOR_WINDOWTEXT); InvalidateRect(e, nullptr, TRUE); };
        voice_colour(fm.setting(0x0400));
        f.on_command[eid] = [&fm, e, vr, voice_colour](int code) {
            if (!g_page || (code != EN_CHANGE && code != EN_KILLFOCUS)) return;
            wchar_t b[16] = {};
            GetWindowTextW(e, b, 16);
            const int v = _wtoi(b);
            voice_colour(v);
            if (!(vr && v >= vr->lo && v <= vr->hi && v != fm.setting(0x0400))) { if (code == EN_KILLFOCUS) g_page->voice_pending = -1; return; }
            if (code == EN_KILLFOCUS || g_page->voice_arrow) {
                g_page->voice_arrow = false;
                g_page->voice_pending = -1;
                fm.put_setting(0x0400, v);
            } else {
                g_page->voice_pending = v;
                g_page->voice_tick = GetTickCount();
            }
        };
        // the label is the lead's recommended wording (the user's wording question is open): change it here, in gtk/fm_page.cpp
        // and in Android's FmSettingsActivity together.
        check(0x0401, L"Automatic voice limit", 30, 84, 520, L"Off by default. On: when making the sound takes nearly all the time there is, new notes start in a simpler form; while the PC cannot make the sound in time (for longer than a moment), the synth fades some notes out early; when there is less to do, it allows more again. Off: every note plays in full, up to Maximum notes at once.");

        group(L"Timing", 18, 118, 564, 104);
        {   // the scrub-or-type box with the list of common values (a change restarts the sound, so a drag applies at its end)
            const synths::FmRow* r = row_of(synths::kFmBufferMs);
            HWND l = label(L"Sound buffer:", 30, 139, 110);
            p.buffer_box = put(f.ms_box([&fm] { return fm.setting(synths::kFmBufferMs); }, r ? r->lo : 20, r ? r->hi : 500, r ? r->def : 40, 0, 140, 136, 110,
                                        [&fm](int ms) { fm.put_setting(synths::kFmBufferMs, ms); return true; }));
            f.tip(p.buffer_box, tip_text(synths::kFmBufferMs, L"The sound card's buffer: larger is safer on a slow PC, smaller answers faster. A change restarts the sound.")
                                    + L" Drag to change, click to type, double-click for common values.", l);
            p.auto_buffer = put(f.check(L"Automatic", 262, 138, 134, fm.auto_buffer(), [&fm](bool on) { fm.set_auto_buffer(on); }));
            ui::set_screen_reader_name(p.auto_buffer, L"Automatic sound buffer");
            f.tip(p.auto_buffer, L"Raises the Sound buffer by itself when the sound keeps breaking up, one step at a time up to 300 ms. Each step stops the sound for a moment. It never lowers the value; you can always set it yourself.");
        }
        slider(synths::kFmDelayMs, L"Fixed delay:", 30, 164, 110, 330, L"How much later the notes sound, so that each one can be placed at its exact time.");
        // (project decision: a setting, on by default; the name is provisional)
        check(synths::kFmExactTiming, L"Exact note timing", 30, 194, 520, L"On: each note plays at its exact place, even with a long Sound buffer. At very high message rates this costs some speed. Off: when the Sound buffer is longer than the Fixed delay, notes may play up to about 10 ms early or late.");

        group(L"Output", 18, 230, 564, 104);
        // (project decision): changed while playing
        g_page->rate_combo = combo_row(synths::kFmRateHz, L"Sample rate:", 30, 247, 110, 130, L"The rate the synth makes its sound at. A change restarts the sound: notes that are sounding stop, and play on from the next note.");
        HWND ml = label(L"Engine load:", 30, 278, 100);
        p.meter = put(f.make(PROGRESS_CLASSW, L"", PBS_SMOOTH, 135, 276, 260, 18));
        SendMessageW(p.meter, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        p.meter_text = label(L"", 405, 278, 170);
        p.voices_text = label(L"", 30, 304, 540);
        p.voices_warn = label(L"", 18, 342, 564);
        f.tip(p.meter, L"How much of the available time the PC needs to make the sound. Near 100 % the sound starts to break up.", ml);
    }
    sfi::open_mark("FM: Performance tab built");

    // ---- Advanced
    if (tab == 3) {
        group(L"Songs", 18, 36, 564, 74);
        check(0x0C01, L"Songs may switch the mode (General MIDI System On and Off messages)", 30, 56, 540, L"On: a song can change between the General MIDI sounds and the other sounds. Off: it cannot; its General MIDI On message still resets the channels while General MIDI sounds are chosen.");
        check(0x0204, L"Obey a song's master volume message", 30, 82, 540, L"On: a song can change the synth's volume with a Master Volume message.");
        group(L"Output level", 18, 118, 564, 78);
        slider(0x0803, L"FM gain:", 30, 136, 110, 330, L"Sets how loud the sound goes into the limiter, from -24 to +12 dB. Higher makes quiet passages louder, and the limiter turns loud ones down more often. Lower it if LIMIT or CLIP on the Sound tab lights up often.");
        check(0x0804, L"Limiter (prevents clipping)", 30, 166, 400, L"On: loud passages are turned down smoothly, to just under full level, instead of being cut, which distorts them. Quieter sound is not changed. Off: whatever is too loud is cut.");
        // (project decision of 12-15): the name is provisional (the user approves it); change it here, in gtk/fm_page.cpp and in Android's FmSettingsActivity together.
        group(L"Processor use", 18, 204, 564, 86);
        const int lw_cpu = col_lw(180, { L"Drop quiet operators sooner:", L"Operator limit:" });   // both boxes at one x
        combo_row(0x0808, L"Drop quiet operators sooner:", 30, 256, lw_cpu, 160,L"Off by default. An operator that has become very quiet (below 72 dB or 60 dB) is dropped sooner, which takes less processor time and can cut the end of a fading note short.");   // (project decision of 12-15); name provisional
        combo_row(0x0809, L"Operator limit:", 30, 226, lw_cpu, 220,L"Off by default (every operator plays). A note started from now on plays with at most 5, 4, 3, 2 or 1 of its operators, which takes less processor time and changes the sound. Banks with six operators per note (such as the DX7 banks) change at every choice; banks with four (such as DMXOPL) change only from 3 operators down. Notes already sounding are not changed.");   // "the DX7 mode banks have 6 operators")
    }
    sfi::open_mark("FM: Advanced tab built");
    // ---- Statistics (these figures were produced by the engine but shown nowhere)
    if (tab == 4) {
        p.stat_group = group(L"Synth statistics", 18, 36, 564, 312);
        for (int i = 0; i < kStatLabels; i++) p.stat_line[i] = label(L"", 30, 56 + i * 26, 540, 24);   // 11 one-line figures
        sfi::open_mark("FM: Statistics tab built");
    }
    };   // p.build
    ensure_tab(g_last_tab);   // only the tab the window opens on
    sfi::open_mark("FM: opening tab built");
    f.shift_group = -1;   // the bottom buttons: no tab's widenings move them

    // the bottom buttons belong to no tab
    p.restore = f.button(L"Restore Defaults", 370, 386, 120, [&fm, &f] { fm.reset_settings(); PostMessageW(f.hwnd, WM_APP + 2, 0, 0); });
    p.close = f.button(L"Close", 500, 386, 90, [&f] { PostMessageW(f.hwnd, WM_APP + 1, 0, 0); });
    if (p.pre_dx > 0)   // they keep their place at the window's right corner (as when the window grew after building)
        for (HWND b : { p.restore, p.close }) {
            RECT r; GetWindowRect(b, &r); MapWindowPoints(nullptr, f.hwnd, reinterpret_cast<POINT*>(&r), 2);
            SetWindowPos(b, nullptr, r.left + p.pre_dx, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    SetWindowPos(p.tab, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    f.on_notify = [](NMHDR* n) {
        if (g_page && n && n->hwndFrom == g_page->tab && n->code == TCN_SELCHANGE)
            show_tab(static_cast<int>(SendMessageW(g_page->tab, TCM_GETCURSEL, 0, 0)));
        if (g_page && n && g_page->voice_ud && n->hwndFrom == g_page->voice_ud && n->code == UDN_DELTAPOS) g_page->voice_arrow = true;   // the box changes next
    };
    f.on_timer = [&fm] {
        if (!g_page) return;
        if (g_page->voice_pending >= 0 && GetTickCount() - g_page->voice_tick >= 400) {   // typed number, no key for 400 ms
            const int v = g_page->voice_pending;
            g_page->voice_pending = -1;
            if (v != fm.setting(0x0400)) fm.put_setting(0x0400, v);
        }
        level_watch(fm);   // off while the window is minimised
        if (++g_page->ticks & 1) return;   // the timer runs every 250 ms; the meter is refreshed every 500 ms
        if (g_fm_form) for (const auto& follow : g_fm_form->follows) follow();   // the Sound buffer box
        // the 500 ms look draws only while the page is on screen and nothing faster draws it (the main window's live
        // update, or the page following the display pacer); it starts the following when a figure changed.
        // off screen the load is still read and thrown away, as the timer did before, so the first figure after the
        // window comes back is the highest load of the last half second and not of the whole time it was hidden.)
        if (!g_fm_form || !LivePages::shown(g_fm_form->hwnd)) { fm.load_reading(); g_page->busy_gather = 0; return; }
        LivePages& live = LivePages::instance();
        if (live.main_update_running() || live.following(g_fm_form->hwnd)) return;
        live.follow(g_fm_form->hwnd, LivePages::recent(g_page->last_active, refresh_meter(fm)));
    };
    // (project decision of 12-07): the
    // meter, the voices line and the statistics are refreshed once per screen refresh under the shared drawing rule (live_pages.h)
    // while they change, by the main window's live update while a song plays; the 250 ms timer stays for the typed voice limit, the
    // Sound buffer box's following and the slow look. The load figure still changes every 500 ms (refresh_meter).
    LivePages::instance().add(f.hwnd, [&fm](int) {
        if (!g_page) return false;
        return LivePages::recent(g_page->last_active, refresh_meter(fm, false));
    }, true);
    f.on_pace = [](WPARAM token) { if (g_fm_form && g_fm_form->hwnd) LivePages::instance().on_pace(g_fm_form->hwnd, token); };
    SendMessageW(p.tab, TCM_SETCURSEL, static_cast<WPARAM>(g_last_tab), 0);
    sfi::open_mark("FM: buttons and handlers");
    show_tab(g_last_tab);
    sfi::open_mark("FM: show_tab");
    refresh_meter(fm);
    sfi::open_mark("FM: refresh_meter");
    SetTimer(f.hwnd, 1, 250, nullptr);
    tool_form_keyboard(f.hwnd, true);
    fit_tabs(f, p);       // paragraphs to their measured height, group boxes around their controls
    sfi::open_mark("FM: fit_tabs");
    layout_stats(f, p);   // the statistics lines by measured height (filled by refresh_meter above)
    sfi::open_mark("FM: layout_stats");
    // (project decision of 12-17): grow the
    // window and the tab control (only ever grow) if the opening tab or the bottom buttons need more room; since an earlier change the width
    // is worked out before building, so this is a safety (the same code as for a tab built later, grow_to_fit)
    grow_to_fit(f, p);
    sfi::open_mark("FM: grown to fit, layout_stats again");
    // the window was made hidden; shown once, built and on its last tab (without activation while the
    // program stays in the back, stay_in_back.h)
    synth_form_update_tips(f);   // (refresh_meter's own call is skipped while building)
    p.building = false;
    sfi::open_before_show(f.hwnd);
    ::midibn::back::show(f.hwnd, SW_SHOWNORMAL);
    sfi::open_mark("FM: shown");
}
