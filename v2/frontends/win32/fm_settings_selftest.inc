// self-test of the FM "Synth..." window's wiring (included by synth_page.cpp after its anonymous namespace, inside
// MIDIBN_FM_OUTPUT). The window is opened hidden; its controls are driven with the messages a mouse click, a slider move, a typed
// number or a list pick sends; then the engine (started without a sound card, the test thread being its only thread) is asked what it
// holds after the sound thread's block start has applied the list. Also: saved to the settings file at once, reloaded, and every
// control inside the window.
static void shot_name(wchar_t* out, const wchar_t* base, const wchar_t* tag)   // P21-9XFM: "<base>-<tag>.bmp" by a plain loop (no wsprintfW / lstrcpyW / lstrcatW)
{
    for (const wchar_t* part : { base, L"-", tag, L".bmp" }) { while (*part) *out++ = *part++; }
    *out = 0;
}


bool synth_page_selftest_fm(std::string& why)
{
    State& s = st();
    if (!s.main || !s.ctx) { why = "no UI context"; return false; }
    if (s.fm.is_open()) { why = "the FM output is in use"; return false; }
    if (g_fm_form && g_fm_form->hwnd) { why = "the FM window is already open"; return false; }
    using namespace fmpage;
    FmWinOutput& fm = s.fm;
    const std::wstring saved_ini = s.ini_path;
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    s.ini_path = std::wstring(tmp) + L"midibn-fmwin-selftest-" + std::to_wstring(static_cast<unsigned long>(GetCurrentProcessId())) + L".ini";
    DeleteFileW(s.ini_path.c_str());
    IniFile orig;
    fm.save_settings(orig);   // put back at the end
    bool ok = false;
    bool engine = false;
    do {
        fm.reset_settings();
        if (!fm.test_open()) { why = "the engine did not start"; break; }
        engine = true;
        show_fm_page(s.main, s.ctx);
        if (!g_fm_form || !g_fm_form->hwnd || !g_page) { why = "the window did not open"; break; }
        const HWND form = g_fm_form->hwnd;
        ShowWindow(form, SW_HIDE);
        Page& p = *g_page;
        // the tabs are built the first time they are shown; the test builds them all, and fails when one built after
        // opening needed a larger window (the window's size is meant to be known before any other tab is built)
        for (int t = 0; t < kTabs; t++) ensure_tab(t);
        if (p.grew_late) { why = "a tab built after opening needed a larger window (" + p.late_note + ")"; break; }
        auto cls = [](HWND h) { wchar_t b[40] = {}; GetClassNameW(h, b, 40); return std::wstring(b); };
        auto text = [](HWND h) { wchar_t b[200] = {}; GetWindowTextW(h, b, 200); return std::wstring(b); };
        auto narrow = [](const std::wstring& w) { std::string s; for (wchar_t c : w) s += c < 128 ? static_cast<char>(c) : '?'; return s; };
        auto pump = [&]() { fm.test_pump(4096); };
        auto turn_to = [&](int tab) { SendMessageW(p.tab, TCM_SETCURSEL, static_cast<WPARAM>(tab), 0); show_tab(tab); };   // marked and shown, as after a click (pictures had another tab marked)
        auto find = [&](int tab, const wchar_t* klass, const wchar_t* t, int nth) -> HWND {
            int n = 0;
            for (HWND c : p.pages[tab]) {
                if (cls(c) != klass) continue;
                if (t && text(c) != t) continue;
                if (n++ == nth) return c;
            }
            return nullptr;
        };
        auto click = [&](HWND b) { SendMessageW(b, BM_SETCHECK, SendMessageW(b, BM_GETCHECK, 0, 0) == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED, 0);
                                   SendMessageW(form, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(b), BN_CLICKED), reinterpret_cast<LPARAM>(b)); };
        auto slide = [&](HWND t, int v) { SendMessageW(t, TBM_SETPOS, TRUE, v); SendMessageW(form, WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, v), reinterpret_cast<LPARAM>(t)); };
        auto pick = [&](HWND c, int i) { SendMessageW(c, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
                                         SendMessageW(form, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(c), CBN_SELCHANGE), reinterpret_cast<LPARAM>(c)); };
        auto fail = [&](const std::string& w) { why = w; return false; };
        // test pictures only (MIDIBN_FM_SOUNDSHOT=<base>): the Sound tab, with a General MIDI bank and with another bank picked
        auto snap = [&](const wchar_t* tag) {
            wchar_t base[MAX_PATH];
            if (GetEnvironmentVariableW(L"MIDIBN_FM_SOUNDSHOT", base, MAX_PATH - 16) == 0) return;
            wchar_t shot[MAX_PATH];
            shot_name(shot, base, tag);   /* P21-9XFM: wsprintfW is a stub and lstrcpyW/lstrcatW are not proven on Windows 95 */
            RECT wr;
            GetWindowRect(form, &wr);
            const int sw = wr.right - wr.left, sh = wr.bottom - wr.top;
            ShowWindow(form, SW_SHOWNOACTIVATE);
            for (int i = 0; i < 20; i++) { MSG m; while (PeekMessageW(&m, form, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Sleep(25); }
            HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = sw; bi.bmiHeader.biHeight = -sh; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            HBITMAP bm = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            HGDIOBJ oldbm = SelectObject(mdc, bm);
            PrintWindow(form, mdc, 0);
            BITMAPFILEHEADER bf = {};
            bf.bfType = 0x4D42; bf.bfOffBits = sizeof(bf) + sizeof(BITMAPINFOHEADER); bf.bfSize = bf.bfOffBits + sw * sh * 4;
            BITMAPINFOHEADER bh = bi.bmiHeader;
            HANDLE hf = CreateFileW(shot, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) { DWORD wn; WriteFile(hf, &bf, sizeof(bf), &wn, nullptr); WriteFile(hf, &bh, sizeof(bh), &wn, nullptr); WriteFile(hf, bits, sw * sh * 4, &wn, nullptr); CloseHandle(hf); }
            SelectObject(mdc, oldbm); DeleteObject(bm); DeleteDC(mdc); ReleaseDC(nullptr, sdc);
            ShowWindow(form, SW_HIDE);
        };
        // the list's lines: the label of a General MIDI bank / of another bank ("" for the other half and the divider)
        auto gmlbl = [&](size_t i) { return std::string(p.items[i].row != 0 && p.items[i].gm_mode != 0 && p.items[i].label ? p.items[i].label : ""); };
        auto pblbl = [&](size_t i) { return std::string(p.items[i].row != 0 && p.items[i].gm_mode == 0 && p.items[i].label ? p.items[i].label : ""); };
        auto step = [&]() -> bool {
            // 1. Sound tab: volume, reverb send, chorus tick box
            HWND vol = find(0, TRACKBAR_CLASSW, nullptr, 0), rsend = find(0, TRACKBAR_CLASSW, nullptr, 1), chorus = find(0, L"Button", L"Chorus", 0);
            if (!vol || !rsend || !chorus) return fail("the Sound tab lacks its volume slider, reverb send slider or Chorus box");
            slide(vol, 150);
            slide(rsend, 77);
            const int chorus_before = fm.setting(0x0530);
            click(chorus);
            // 2. Effects tab: Phaser tick box, Reverb time slider
            HWND phaser = find(1, L"Button", L"Phaser", 0);
            HWND rtime = find(1, TRACKBAR_CLASSW, nullptr, 0);   // the Reverb box's first slider is Time (0x0551)
            if (!phaser || !rtime) return fail("the Effects tab lacks its Phaser box or Reverb Time slider");
            for (int i = 0; i < 40; i++) {   // no slider covers the Filter list's lower edge
                HWND list = find(1, L"ComboBox", nullptr, 0), under = find(1, TRACKBAR_CLASSW, nullptr, i);
                RECT lr, ur, both;
                if (!list) return fail("the Effects tab lacks the Filter list");
                if (!under) break;
                GetWindowRect(list, &lr); GetWindowRect(under, &ur);
                if (IntersectRect(&both, &lr, &ur)) return fail("a slider covers the Filter list's lower edge by " + std::to_string(both.bottom - both.top) + " pixels");
            }
            const int phaser_before = fm.setting(0x0520);
            click(phaser);
            slide(rtime, 91);
            // 3. Performance tab: the voices box (typed number) and the sound buffer
            HWND edit = find(2, L"Edit", nullptr, 0);
            if (!edit) return fail("the Performance tab lacks the notes box");
            // a typed number waits (400 ms after the last key, or until the box loses focus), an arrow click applies at once
            const int voices_before = fm.setting(0x0400);
            auto lose_focus = [&] { SendMessageW(GetParent(edit), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(edit), EN_KILLFOCUS), reinterpret_cast<LPARAM>(edit)); };
            SetWindowTextW(edit, L"6");
            SetWindowTextW(edit, L"65");
            if (fm.setting(0x0400) != voices_before) return fail("a typed digit of the notes limit was applied at once");
            lose_focus();
            if (fm.setting(0x0400) != 65) return fail("the typed notes limit was not applied when the box lost focus");
#ifndef MIDIBN_WIN98_BUILD
            HWND ud = g_page->voice_ud;
            SendMessageW(ud, UDM_SETPOS32, 0, 40000);   // a limit above 32,767 must show as it is (UDM_SETPOS showed "1")
            if (text(edit) != L"40000") return fail("the notes box shows \"" + std::string(text(edit).begin(), text(edit).end()) + "\" for a limit of 40,000");
            lose_focus();
            if (fm.setting(0x0400) != 40000) return fail("a notes limit of 40,000 was not applied");
            g_page->voice_arrow = true;   // what the arrows' notification does: the next change applies at once
            SetWindowTextW(edit, L"41000");
            if (fm.setting(0x0400) != 41000) return fail("an arrow click did not apply the notes limit at once");
#endif
            wchar_t shotbase[MAX_PATH];
            if (GetEnvironmentVariableW(L"MIDIBN_FM_SHOT", shotbase, MAX_PATH - 16) > 0)   // test pictures only: the Performance tab at 2,048 / 2,049 / 4,096 (orange above 2,048) and 40,000
            for (const wchar_t* shotval : { L"2048", L"2049", L"4096", L"40000" }) {
                wchar_t shot[MAX_PATH];
                shot_name(shot, shotbase, shotval);
                SetWindowTextW(edit, shotval);
                lose_focus();
                turn_to(2);
                RECT wr;
                GetWindowRect(form, &wr);
                const int sw = wr.right - wr.left, sh = wr.bottom - wr.top;
                ShowWindow(form, SW_SHOWNOACTIVATE);
                for (int i = 0; i < 20; i++) { MSG m; while (PeekMessageW(&m, form, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Sleep(25); }
                HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = sw; bi.bmiHeader.biHeight = -sh; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                HBITMAP bm = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                HGDIOBJ oldbm = SelectObject(mdc, bm);
                PrintWindow(form, mdc, 0);
                BITMAPFILEHEADER bf = {};
                bf.bfType = 0x4D42; bf.bfOffBits = sizeof(bf) + sizeof(BITMAPINFOHEADER); bf.bfSize = bf.bfOffBits + sw * sh * 4;
                BITMAPINFOHEADER bh = bi.bmiHeader; bh.biHeight = -sh;
                HANDLE hf = CreateFileW(shot, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hf != INVALID_HANDLE_VALUE) { DWORD wn; WriteFile(hf, &bf, sizeof(bf), &wn, nullptr); WriteFile(hf, &bh, sizeof(bh), &wn, nullptr); WriteFile(hf, bits, sw * sh * 4, &wn, nullptr); CloseHandle(hf); }
                SelectObject(mdc, oldbm); DeleteObject(bm); DeleteDC(mdc); ReleaseDC(nullptr, sdc);
                ShowWindow(form, SW_HIDE);
            }
            SetWindowTextW(edit, L"100");
            lose_focus();
            {   // the largest number fits beside the arrows
                RECT room = {};
                SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&room));
                const int need = g_fm_form->ctx->text_width(L"65535");
                if (room.right - room.left < need) return fail("Maximum notes at once has " + std::to_string(room.right - room.left) + " pixels for its number, 65535 needs " + std::to_string(need));
            }
            {   // the bubble said "over 90 %", the rule before an earlier change, while the Help and the Linux page had the new one
                HWND box = find(2, L"Button", L"Automatic voice limit", 0);
                const auto given = g_fm_form->tip_texts.find(box);
                // Windows 95 hands back 79 characters, and only through the message our Windows 9x layer translates (not TTM_ENUMTOOLSW)
                std::vector<wchar_t> text(2048);
                TOOLINFOW ti = {};
                ti.cbSize = sizeof(ti);
                ti.hwnd = GetParent(box);
                ti.uId = reinterpret_cast<UINT_PTR>(box);
                ti.lpszText = &text[0];
                if (box) SendMessageW(g_fm_form->tips, TTM_GETTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
                if (!box || given == g_fm_form->tip_texts.end() || !text[0] || given->second.text.compare(0, 40, std::wstring(&text[0]).substr(0, 40)) != 0)
                    return fail("Automatic voice limit has no help bubble");
                const std::wstring& all = given->second.text;
                if (all.find(L"cannot make the sound in time") == std::wstring::npos || all.find(L"90 %") != std::wstring::npos)
                    return fail("the bubble of Automatic voice limit does not say what the rule does now");
            }
            if (g_fm_form->ctx->scale_percent() > 100 && g_tt.theme && g_tt.pane_brush)   // a tick box has the page's colour behind it, not the window's grey
                for (const wchar_t* words : { L"Automatic voice limit", L"Automatic", L"Exact note timing" }) {
                    HWND box = find(2, L"Button", words, 0);
                    if (!box) return fail("the Performance tab lacks the tick box " + narrow(words));
                    RECT br;
                    GetClientRect(box, &br);
                    LOGBRUSH page = {};
                    GetObjectW(g_tt.pane_brush, sizeof(page), &page);
                    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
                    HBITMAP bm = CreateCompatibleBitmap(sdc, br.right, br.bottom);
                    HGDIOBJ oldbm = SelectObject(mdc, bm);
                    SendMessageW(box, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(mdc), PRF_CLIENT);
                    const COLORREF got = GetPixel(mdc, br.right - 2, br.bottom / 2);
                    SelectObject(mdc, oldbm); DeleteObject(bm); DeleteDC(mdc); ReleaseDC(nullptr, sdc);
                    if (got != page.lbColor) return fail("a strip of another colour lies behind the tick box " + narrow(words));
                }
            {   // the Sound buffer box: typed; a drag applies once, at its end
                HWND buf = g_page->buffer_box;
                if (!buf) return fail("the Sound buffer box is missing");
                // A box that clips its siblings and lies under one of them (the Timing group box) has nowhere to draw: an empty space.
                if (GetWindowLongW(buf, GWL_STYLE) & WS_CLIPSIBLINGS) {
                    RECT br, sr, hit;
                    GetWindowRect(buf, &br);
                    for (HWND s = GetWindow(buf, GW_HWNDPREV); s; s = GetWindow(s, GW_HWNDPREV)) {
                        GetWindowRect(s, &sr);
                        if ((GetWindowLongW(s, GWL_STYLE) & WS_VISIBLE) && IntersectRect(&hit, &br, &sr))
                            return fail("the Sound buffer box cannot paint: it is clipped by a window above it");
                    }
                }
                const int before = fm.setting(synths::kFmBufferMs);
                SendMessageW(buf, WM_KEYDOWN, VK_RETURN, 0);
                SetWindowTextW(buf, L"70 ms");
                SendMessageW(buf, WM_KEYDOWN, VK_RETURN, 0);
                if (fm.setting(synths::kFmBufferMs) != 70) return fail("a typed Sound buffer was not applied");
                bool early = false;
                ui::scrub_field_test_drag(buf, { 90, 120 }, [&] { if (fm.setting(synths::kFmBufferMs) != 70) early = true; });
                if (early) return fail("the Sound buffer changed during a drag");
                if (fm.setting(synths::kFmBufferMs) != 120) return fail("the Sound buffer drag did not apply at its end");
                fm.put_setting(synths::kFmBufferMs, before);
                ui::scrub_field_set_value(buf, before);
                // "Automatic" beside it, with made-up sound gaps, one every 2 seconds
                const HWND box = g_page->auto_buffer;
                if (!box || SendMessageW(box, BM_GETCHECK, 0, 0) != BST_UNCHECKED || fm.auto_buffer()) return fail("Automatic beside the Sound buffer is missing or not off at first");
                fm.put_setting(synths::kFmBufferMs, 120);
                const auto gaps = [&fm](int64_t from, int n) {
                    AutoSoundBuffer::Reading r;
                    for (int i = 0; i < n * 8; ++i) {
                        r.now_ms = from + i * 250; r.audio_us = static_cast<uint64_t>(i) * 250000; r.busy_us = r.audio_us / 10;
                        r.gaps = static_cast<uint64_t>(i / 8); r.setting_ms = fm.setting(synths::kFmBufferMs); r.sounding = true;
                        fm.auto_buffer_step(r);
                    }
                };
                const auto shown = [&] { for (const auto& follow : g_fm_form->follows) follow(); return text(buf); };
                gaps(0, 10);
                if (fm.setting(synths::kFmBufferMs) != 120) return fail("sound gaps changed the Sound buffer although Automatic is off");
                click(box);
                if (!fm.auto_buffer()) return fail("a click on Automatic did not turn it on");
                gaps(100000, 6);
                if (fm.setting(synths::kFmBufferMs) != 180) return fail("Automatic did not raise the Sound buffer from 120 to 180 ms (" + std::to_string(fm.setting(synths::kFmBufferMs)) + ")");
                if (shown().find(L"180") != 0) return fail("the Sound buffer box does not show the raised value");
                IniFile kept;
                fm.save_settings(kept);
                fm.reset_settings();
                if (fm.auto_buffer() || fm.setting(synths::kFmBufferMs) == 180) return fail("Restore Defaults left Automatic or its Sound buffer");
                fm.load_settings(kept);
                if (!fm.auto_buffer() || fm.setting(synths::kFmBufferMs) != 180) return fail("Automatic and the raised Sound buffer are not read back from the settings file");
                click(box);
                if (fm.auto_buffer()) return fail("a second click on Automatic did not turn it off");
                fm.put_setting(synths::kFmBufferMs, before);
                (void)shown();
            }
            {   // one line of the sound list is the default
                #ifndef MIDIBN_WIN98_BUILD
                wchar_t base[MAX_PATH], name[MAX_PATH];
                COMBOBOXINFO info = { sizeof(COMBOBOXINFO) };
                if (GetEnvironmentVariableW(L"MIDIBN_FM_SOUNDSHOT", base, MAX_PATH - 16) > 0 && GetComboBoxInfo(p.sound_set, &info)) {   // test pictures only: the open list
                    shot_name(name, base, L"list");
                    turn_to(0);
                    ShowWindow(form, SW_SHOWNOACTIVATE);
                    SendMessageW(p.sound_set, CB_SHOWDROPDOWN, TRUE, 0);
                    for (int i = 0; i < 20; i++) { MSG m; while (PeekMessageW(&m, form, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Sleep(25); }
                    RECT wr;
                    GetWindowRect(info.hwndList, &wr);
                    const int sw = wr.right - wr.left, sh = wr.bottom - wr.top;
                    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
                    BITMAPINFO bi = {};
                    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = sw; bi.bmiHeader.biHeight = -sh; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
                    void* bits = nullptr;
                    HBITMAP bm = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                    HGDIOBJ oldbm = SelectObject(mdc, bm);
                    PrintWindow(info.hwndList, mdc, 0);
                    BITMAPFILEHEADER bf = {};
                    bf.bfType = 0x4D42; bf.bfOffBits = sizeof(bf) + sizeof(BITMAPINFOHEADER); bf.bfSize = bf.bfOffBits + sw * sh * 4;
                    HANDLE hf = CreateFileW(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (hf != INVALID_HANDLE_VALUE) { DWORD wn; WriteFile(hf, &bf, sizeof(bf), &wn, nullptr); WriteFile(hf, &bi.bmiHeader, sizeof(BITMAPINFOHEADER), &wn, nullptr); WriteFile(hf, bits, sw * sh * 4, &wn, nullptr); CloseHandle(hf); }
                    SelectObject(mdc, oldbm); DeleteObject(bm); DeleteDC(mdc); ReleaseDC(nullptr, sdc);
                    SendMessageW(p.sound_set, CB_SHOWDROPDOWN, FALSE, 0);
                    ShowWindow(form, SW_HIDE);
                }
#endif
                if (p.default_marks != 1) return fail("the sound list names " + std::to_string(p.default_marks) + " defaults, not one");
            }
            // 4. Sound set (General MIDI mode): the private DMXOPL entry
            int dmx = -1;
            const bool have_dmx = dmx >= 0;
            if (have_dmx) pick(p.sound_set, dmx);
            else pick(p.sound_set, 1);   // public-stand-in builds: the second entry
            pump();
            if (fm.setting(synths::kFmVolume) != 150 || fm.test_gain_q16() != 98304u) return fail("Volume 150 % did not reach the output's gain");
            if (fm.test_get(0x0C03) != 77) return fail("Reverb send 77 did not reach the engine (" + std::to_string(fm.test_get(0x0C03)) + ")");
            if (fm.test_get(0x0530) != (chorus_before ? 0 : 1)) return fail("the Chorus tick box did not reach the engine");
            if (fm.test_get(0x0520) != (phaser_before ? 0 : 1)) return fail("the Phaser tick box did not reach the engine");
            if (fm.test_get(0x0551) != 91) return fail("Reverb Time 91 did not reach the engine (" + std::to_string(fm.test_get(0x0551)) + ")");
            if (fm.test_get(0x0400) != 100) return fail("Maximum notes 100 did not reach the engine (" + std::to_string(fm.test_get(0x0400)) + ")");
            const int want = have_dmx ? 4 : p.items[1].value;
            if (fm.setting(0x0C04) != want) return fail("the sound set pick was not stored");
            if (have_dmx) {
                if (fm.test_get(0x0C04) != 1) return fail("the unmodified DMXOPL entry did not select the engine's DMXOPL bank");
                if (fm.test_altbank(0) != 1) return fail("the unmodified DMXOPL entry did not select the unmodified records");
                // the third private entry, when its bank file is built in; then back to the unmodified DMXOPL entry
                int dnp = -1;
                if (dnp >= 0) {
                    pick(p.sound_set, dnp);
                    pump();
                    if (fm.setting(0x0C04) != 5) return fail("the third private DMXOPL entry was not stored");
                    if (fm.test_get(0x0C04) != 1) return fail("the third private DMXOPL entry did not select the engine's DMXOPL bank");
                    if (fm.test_altbank(0) != 2) return fail("the third private DMXOPL entry did not select its records");
                    pick(p.sound_set, dmx);
                    pump();
                    if (fm.test_altbank(0) != 1) return fail("going back to the unmodified DMXOPL entry did not select the unmodified records");
                }
            } else if (fm.test_get(0x0C04) != want) return fail("the sound set did not reach the engine");
            // the Apogee entry (always) and the Freedoom entry (when its private file is built in): General MIDI list, then the part list
            {
                int apg = -1, frd = -1;
                for (size_t i = 0; i < p.items.size(); i++) {
                    if (gmlbl(i) == "Apogee Sound System") apg = static_cast<int>(i);
                }
                if (apg < 0) return fail("the sound set list lacks Apogee Sound System");
                pick(p.sound_set, apg);
                pump();
                if (fm.setting(0x0C04) != 6) return fail("the Apogee entry was not stored");
                if (fm.test_get(0x0C04) != 1) return fail("the Apogee entry did not select the engine's DMXOPL bank slot");
                if (fm.test_altbank(0) != 3) return fail("the Apogee entry did not select its records");
                (void)frd;
            }
            // 5. one list: General MIDI banks, a divider, the other banks; picking a part bank sets the mode
            int divi = -1;
            for (size_t i = 0; i < p.items.size(); i++) if (p.items[i].row == 0 && divi < 0) divi = static_cast<int>(i);
            if (divi < 1 || static_cast<size_t>(divi) + 2 != p.items.size()   /* the factory voices only */ || p.items[static_cast<size_t>(divi) + 1].gm_mode != 0) return fail("the sound list lacks its divider between the General MIDI banks and the others");
            if (find(0, L"Button", L"General MIDI (MIDI files)", 0)) return fail("the Sound tab still has the Mode buttons");
            {
                const int before = fm.setting(0x0C04);
                pick(p.sound_set, divi);
                pump();
                if (fm.setting(0x0C00) != 1 || fm.setting(0x0C04) != before) return fail("picking the divider changed something");
                if (SendMessageW(p.sound_set, CB_GETCURSEL, 0, 0) == divi) return fail("the divider stayed selected");
            }
            if (!IsWindowEnabled(p.drums) || !IsWindowEnabled(p.gm_reset)) return fail("Stereo drums or General MIDI Reset greyed in a General MIDI bank");
            turn_to(0);
            snap(L"sound-gm");
            if (const char* dump = getenv("MIDIBN_FM_SOUNDLIST")) { FILE* lf = fopen(dump, "w"); if (lf) { for (size_t i = 0; i < p.items.size(); i++) fprintf(lf, "%d gm=%d %s\n", static_cast<int>(i), p.items[i].gm_mode, p.items[i].row ? p.items[i].label : "-- divider --"); fclose(lf); } }
            pick(p.sound_set, divi + 1);
            pump();
            if (fm.setting(0x0C00) != 0 || fm.test_get(0x0C00) != 0) return fail("picking the factory voices did not set the mode on the engine");
            if (IsWindowEnabled(p.drums) || IsWindowEnabled(p.gm_reset)) return fail("Stereo drums or General MIDI Reset not greyed outside the General MIDI banks");
            snap(L"sound-other");
            const int bank = p.items[static_cast<size_t>(divi) + 1].value, eb = 0;
            if (fm.setting(synths::kFmPartBank) != bank) return fail("the part bank pick was not stored");
            for (int part = 0; part < 16; part += 5)
                if (fm.test_get(0x0211, part) != eb) return fail("the part bank did not reach part " + std::to_string(part) + " of the engine");
            return true;
        };
        if (!step()) break;
        // saved at once, to the settings file (the change callback), and reloaded
        IniFile on_disk;
        on_disk.load(s.ini_path);
        if (on_disk.get_int("fm.volume_percent", -1, -1, 1000) != 150) { why = "Volume was not saved to the settings file"; break; }
        if (on_disk.get_int("fm.voices", -1, -1, 1000) != 100) { why = "the notes limit was not saved to the settings file"; break; }
        if (on_disk.get_int("fm.s0551", -1, -1, 1000) != 91) { why = "Reverb Time was not saved to the settings file"; break; }
        if (on_disk.get_int("fm.s0c00", -1, -1, 1000) != 0) { why = "the mode was not saved to the settings file"; break; }
        const int bank_set = fm.setting(synths::kFmPartBank), sound_set = fm.setting(0x0C04);
        fm.reset_settings();
        pump();
        if (fm.test_get(0x0400) != synths::fm_start_voices() || fm.setting(0x0C00) != 1 || fm.test_get(0x0551) == 91) { why = "Restore Defaults did not reach the engine"; break; }
        fm.load_settings(on_disk);
        pump();
        if (fm.setting(synths::kFmVolume) != 150 || fm.setting(0x0400) != 100 || fm.setting(0x0551) != 91 || fm.setting(0x0C00) != 0
            || fm.setting(synths::kFmPartBank) != bank_set || fm.setting(0x0C04) != sound_set) { why = "the saved settings were not read back"; break; }
        if (fm.test_get(0x0400) != 100 || fm.test_get(0x0551) != 91 || fm.test_get(0x0C00) != 0) { why = "the reloaded settings did not reach the engine"; break; }
        {   // settings files with every old choice below the divider, General MIDI off and on
            for (int k = 0; k < 20 && why.empty(); ++k) {
                const int old = k % 10, mode = k / 10, set = old == 0 || old == 5 || mode ? -1 : synths::fm_old_part_bank(old);
                static const int named[10] = { 0, 0, 1, 2, 3, 0, 4, 5, 6, 7 };
                bool listed = false;
                for (const synths::FmSoundChoice& c : synths::fm_sound_choices()) if (c.gm_mode && c.value == named[old]) listed = true;
                IniFile f = on_disk;
                f.set_int("fm.s0c00", mode); f.set_int("fm.s0c04", 1); f.set_int("fm.sf004", old);
                fm.load_settings(f);
                pump();
                const int m = set >= 0 ? 1 : mode, b = set >= 0 ? (listed ? named[old] : 2) : 1;
                if (fm.setting(0x0C00) != m || fm.setting(0x0C04) != b || fm.setting(synths::kFmPartBank) != 0 || fm.test_get(0x0C00) != m)
                    why = "the old sound choice " + std::to_string(old) + ", General MIDI " + std::to_string(mode) + ", became " + std::to_string(fm.setting(0x0C00)) + "/" + std::to_string(fm.setting(0x0C04)) + "/" + std::to_string(fm.setting(synths::kFmPartBank));
            }
            if (!why.empty()) break;
            fm.load_settings(on_disk);
            pump();
        }
        // every control lies inside the window
        RECT cr;
        GetClientRect(form, &cr);
        bool inside = true;
        std::string where;
        for (int t = 0; t < kTabs && inside; t++)
            for (HWND c : p.pages[t]) {
                RECT r;
                GetWindowRect(c, &r);
                MapWindowPoints(nullptr, form, reinterpret_cast<POINT*>(&r), 2);
                if (r.left < 0 || r.top < 0 || r.right > cr.right || r.bottom > cr.bottom) { inside = false; where = "tab " + std::to_string(t) + " control \"" + std::string(text(c).begin(), text(c).end()) + "\""; break; }
            }
        if (!inside) { why = "a control lies outside the window: " + where; break; }
        // (the prove helper's check of an earlier change, live_pages.h): the window's figures under the shared drawing rule.
        // A figure's text is spoilt ("?"); every refresh of the page puts it right, so the times it was put right are refreshes.
        {
            LivePages& live = LivePages::instance();
            // what the second was like, for the messages: the pacer's ticks, this loop's passes and its longest pass
            int passes = 0; DWORD longest = 0; int64_t ticks = 0; int cpu_ms = -1;
            int timers = 0, paces = 0, aside = 0;   // the timer and display messages this window was handed; aside: other windows' timer messages thrown away
            // (the 386's Windows 95, 12-24, 0 refreshes in 5 of 6 runs): there a request for one window's messages hands out none of its
            // timer messages while a due timer of another window (a tooltip's, the main window's) stands before it. The page's timer starts the
            // following, so nothing was drawn: 0 timer messages in a second, and 5 as soon as the others' were taken out. The program itself takes
            // every window's messages (main.cpp) and got its 3 to 5. A timer comes again by itself, so nothing is lost by throwing one away.
            auto own = [&](HWND h) { return h == form || (h && IsChild(form, h)); };
            auto count = [&](const MSG& m) { if (m.hwnd == form) { timers += m.message == WM_TIMER; paces += m.message == ui::DisplayPacer::message(); } };
            auto clear_other_timers = [&] {
                MSG m;
                for (int i = 0; i < 50 && PeekMessageW(&m, nullptr, WM_TIMER, WM_TIMER, PM_NOREMOVE) && !own(m.hwnd); ++i) {
                    if (!PeekMessageW(&m, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE)) break;
                    if (own(m.hwnd)) { count(m); DispatchMessageW(&m); } else ++aside;   // (one that came between the two looks)
                }
            };
            // This thread's processor time in ms; -1 where Windows does not count it (95/98).
            auto thread_ms = [] {
                typedef BOOL (WINAPI* Fn)(HANDLE, FILETIME*, FILETIME*, FILETIME*, FILETIME*);
                static const Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadTimes")));
                FILETIME made = {}, ended = {}, kernel = {}, user = {};
                if (!fn || !fn(GetCurrentThread(), &made, &ended, &kernel, &user)) return -1;
                return static_cast<int>((kernel.dwLowDateTime + user.dwLowDateTime) / 10000u);   // (the low halves: 7 minutes of processor time)
            };
            auto pacer_ticks = [] { int64_t posted = 0, dropped = 0; ui::DisplayPacer::instance().counters(posted, dropped); return posted + dropped; };
            auto run = [&](DWORD ms, bool spoil) {
                int redrawn = 0;
                timers = 0; paces = 0; aside = 0; passes = 0; longest = 0; const int64_t ticks0 = pacer_ticks(); const int cpu0 = thread_ms();
                DWORD pass0 = GetTickCount();
                for (const DWORD t0 = GetTickCount(); GetTickCount() - t0 < ms; Sleep(1)) {
                    const DWORD pass1 = GetTickCount(); if (pass1 - pass0 > longest) longest = pass1 - pass0; pass0 = pass1; ++passes;
                    if (spoil && text(p.voices_text) != L"?") { ++redrawn; SetWindowTextW(p.voices_text, L"?"); }
                    // Only the FM window's own messages (its timer, the display pacer's message, its controls' paints). The main
                    // window's stay queued: its "file loaded" wake for the --open file would load the song here, and the checks
                    // that follow this one in selftest.cpp ("Play disabled with no file") need the program as it was started.
                    clear_other_timers();
                    MSG m; while (PeekMessageW(&m, form, 0, 0, PM_REMOVE)) { count(m); TranslateMessage(&m); DispatchMessageW(&m); }
                }
                ticks = pacer_ticks() - ticks0; const int cpu1 = thread_ms(); cpu_ms = cpu0 < 0 || cpu1 < cpu0 ? -1 : cpu1 - cpu0;
                return redrawn;
            };
            auto second_was = [&] { return "; pacer ticks " + std::to_string(static_cast<long>(ticks)) + " (" + ui::DisplayPacer::instance().description() + "), test loop passes " + std::to_string(passes) + ", longest " + std::to_string(static_cast<unsigned long>(longest)) + " ms, processor time " + std::to_string(cpu_ms) + " ms; the window: shown " + std::to_string(LivePages::shown(form)) + ", following " + std::to_string(live.following(form)) + ", handed " + std::to_string(timers) + " timer and " + std::to_string(paces) + " display messages, others' timer messages thrown away " + std::to_string(aside) + "; display followed by: " + ui::DisplayPacer::instance().followers(); };
            // the window is refreshed at most once per pass of this test's loop (Windows 10, 12-22: 44 to 60 refreshes with 49 to 65
            // passes, while the pacer ticked evenly). On a busy PC the loop itself was held up (19 passes in 1.7 s, one of 1.1 s) and the
            // window was blamed. So a second with few passes in which this thread hardly used the processor (it waited, it did not draw
            // slowly) asks for half its passes; a window that draws slowly uses the processor and keeps its floor.
            auto floor_for = [&](int hz) { const int half = std::max(1, passes / 2); return cpu_ms >= 0 && cpu_ms < 500 && half < hz ? half : hz; };
            ShowWindow(form, SW_HIDE);
            // One page's display message draws every page that follows (live_pages.cpp on_pace), and this test hands out only the FM window's
            // messages: with another page still following from an earlier check (the 386 of 12-24, 0 refreshes) nothing would be drawn.
            const int others = live.stop_others(form);
            run(50, true);
            const int hidden = run(1200, true);
            if (hidden != 0 || live.following(form)) { why = "live pages: the hidden FM window was refreshed " + std::to_string(hidden) + " times"; break; }
            ShowWindow(form, SW_SHOWNOACTIVATE);
            run(700, true);   // the 500 ms look finds a changed figure and starts following the display
            // P21-486LIVE (the 486 VM, 12-13: "refreshed only 5 / 8 / 13 times" with window cap 0/0 in three of four runs of one build; the
            // run that passed had the same refresh cost): the pages' adapter closes a window only 500 ms after the page starts following
            // and steps one rung per window (display_tier.h; the first rung below the start has no cap, the 30 rung is no help and the 15
            // and 10 rungs come on the third and fourth window), so a PC whose refresh costs 100 ms or more was measured 0.7 to 1.7 s after
            // the page was shown, before its rung had been reached, and judged against the floor of an uncapped page. Wait (up to 6 s,
            // more than the four steps need) until the adapter is settled: its last window within the budget, or the bottom rung.
            // A PC that never needs a step (every normal one) is settled with its first window, a few hundred ms later.
            for (const DWORD t0 = GetTickCount(); live.following(form) && !live.settled() && GetTickCount() - t0 < 6000;) run(250, true);
            const bool main = live.main_update_running();
            std::string shown_line;
            int64_t posted0 = 0, posted1 = 0, dropped = 0;
            ui::DisplayPacer::instance().counters(posted0, dropped);
            const bool followed = live.following(form);
            int pacerCap0 = ui::DisplayPacer::instance().rate_limit(), liveCap0 = live.rate_cap_hz();
            int shown = run(1000, true);
            ui::DisplayPacer::instance().counters(posted1, dropped);
            int pacerCap1 = ui::DisplayPacer::instance().rate_limit(), liveCap1 = live.rate_cap_hz();
            if (getenv("MIDIBN_N15_SHOW")) { shown_line = "live pages (asked for): hidden " + std::to_string(hidden) + ", shown " + std::to_string(shown) + " per second, main update " + std::to_string(main) + ", following " + std::to_string(followed) + "/" + std::to_string(live.following(form)) + ", pacer messages " + std::to_string(posted1 - posted0) + ", screen " + std::to_string(ui::DisplayPacer::instance().native_hz()) + " Hz" + second_was(); }
            // the floor follows the display's adaptive cap (the main window's tier ladder 60/30/15/10, display_tier.h): on a
            // PC slow enough for the 15 or 10 rung every window gets that many, and the check is that the FM window follows it. The 386
            // (Win95) run gave 11 with the old fixed 15. The cap and the screen rate are in the message.
            // P21-386DRAW: what one refresh of the window cost (its parts), in the message, so a slow PC's run shows where the time went
            auto refresh_cost = [] { std::string c = synth_window_refresh_report(); if (!c.empty() && c.back() == '\n') c.pop_back(); return c; };
            // P21-386FM: the cap is the one of the adapter that drives the window in that second. Without the main update (this
            // check: no song plays) that is LivePages' own adapter (live_pages.cpp on_pace skips the frames its tier does not allow)
            // and the pacer's cap (the main window's) stays 0, so the 386 was held to 15 while its shared rule had stepped to the
            // 15 or 10 rung (one refresh of the window costs it about 70 ms or more, far over 10 % of its one processor). The tier can
            // change inside the second, so the lower of its caps at the start and the end counts. A PC whose adapter stays at 60 or 30
            // (every normal PC) still needs 15.
            auto lowest = [](int a, int b) { return a <= 0 ? b : b <= 0 ? a : a < b ? a : b; };
            int cap = main ? lowest(pacerCap0, pacerCap1) : lowest(liveCap0, liveCap1);
            // P21-486LIVE: and never more than a third of what the measured cost of one update lets the PC do (display_tier.h live_page_floor_hz);
            // the cost is the pages' adapter's own reading of the update with its painting, from the last window it closed
            int64_t cost_us = live.cost_per_update_us();
            int floor_hz = floor_for(app::live_page_floor_hz(cap, cost_us, 15));
            // (test only): one fixed second on a PC busy with other work (two self-tests side by side) came up short now and
            // then ("refreshed only N times in a second"). A real slowdown of the window shows in every second; a busy moment in some. So
            // a second that falls short is followed by up to two more seconds, each judged against its own floor, and the check passes if
            // any one second reaches its floor; the floor itself is unchanged. The message below is of the last second measured.
            int slices = 1;
            for (; shown < floor_hz && slices < 3; ++slices) {
                ui::DisplayPacer::instance().counters(posted0, dropped);
                pacerCap0 = ui::DisplayPacer::instance().rate_limit(); liveCap0 = live.rate_cap_hz();
                shown = run(1000, true);
                ui::DisplayPacer::instance().counters(posted1, dropped);
                pacerCap1 = ui::DisplayPacer::instance().rate_limit(); liveCap1 = live.rate_cap_hz();
                cap = main ? lowest(pacerCap0, pacerCap1) : lowest(liveCap0, liveCap1);
                cost_us = live.cost_per_update_us();
                floor_hz = floor_for(app::live_page_floor_hz(cap, cost_us, 15));
            }
            // (refresh_cost() above is the Sonivox window's meter, not this window's: the FM window's own figures follow)
            const std::string own_cost = ", other pages stopped " + std::to_string(others) + ", second " + std::to_string(slices) + " of up to 3 tried, this window: tier " + std::to_string(live.tier()) + ", " + std::to_string(live.windows_closed()) + " windows closed, settled " + std::to_string(live.settled()) + ", " + std::to_string(static_cast<long>(cost_us)) + " us per update";
            if (shown < floor_hz) { why = "live pages: the FM window was refreshed only " + std::to_string(shown) + " times in a second (want " + std::to_string(floor_hz) + own_cost + "; main update " + std::to_string(main) + ", display cap " + std::to_string(pacerCap0) + "/" + std::to_string(pacerCap1) + ", window cap " + std::to_string(liveCap0) + "/" + std::to_string(liveCap1) + " per second, screen " + std::to_string(ui::DisplayPacer::instance().native_hz()) + " Hz" + second_was() + "; " + refresh_cost() + ")"; break; }
            if (!main && !live.following(form)) { why = "live pages: the FM window with changing figures does not follow the display"; break; }
            // the page stops following a second after its last change, and only a pacer tick can stop it. So the 1.7 s count
            // from the last change seen here (a load figure can still change by itself), whichever figure it was.
            auto figures = [&] { std::wstring all = text(p.meter_text) + L" / " + text(p.voices_text) + L" / " + text(p.level_text) + L" / " + text(p.peak_text); for (HWND h : p.stat_line) if (h) all += L" / " + text(h); return all; };
            std::wstring last = figures(); int changed = 0; int64_t end_ticks = 0;
            const DWORD end0 = GetTickCount(); DWORD last_change = end0; int looks = 0;   // looks: this loop's turns since the last change (a held-up loop gets its 40 too)
            while (live.following(form) && (GetTickCount() - last_change < 1700 || looks < 40) && GetTickCount() - end0 < 15000) {
                run(5, false); end_ticks += ticks; ++looks;
                const std::wstring now = figures();
                if (now != last) { last = now; last_change = GetTickCount(); ++changed; looks = 0; }
            }
            const std::string end_was = "after " + std::to_string(static_cast<unsigned long>(GetTickCount() - end0)) + " ms, " + std::to_string(static_cast<unsigned long>(GetTickCount() - last_change)) + " ms after the last of " + std::to_string(changed) + " changes, " + std::to_string(looks) + " looks, pacer ticks " + std::to_string(static_cast<long>(end_ticks));
            if (live.following(form)) { why = "live pages: the FM window still follows the display " + end_was; break; }
            if (getenv("MIDIBN_N15_SHOW")) { why = shown_line + "; following ended " + end_was; break; }
        }
        // the Sound tab's level meter: silence, a loud chord with the limiter on and off, the light, Reset counters, a new song
        auto meter = [&]() -> bool {
            fm.reset_settings();
            fm.put_setting(synths::kFmDelayMs, 0);   // on Windows 95/98 the fixed delay starts at 200 ms: the chord would not sound before the looks below
            if (fm.setting(0x0400) < 32) fm.put_setting(0x0400, 32);   // a 486 or 386 starts with 4 voices, a Pentium with 16: four notes of the chord gave -3.8 dB, under the limiter
            turn_to(0);
            if (!p.level_bar || !p.level_light || !p.level_text) return fail("the Sound tab lacks its level meter");
            level_watch(fm);
            for (int i = 0; i < 40; i++) pump();   // what still sounds fades out
            fm.reset_counters();
            refresh_level(fm);
            if (p.level.over != 0 || text(p.over_text) != L"Limited blocks 0") return fail("the level meter does not start at Limited blocks 0");
            auto chord = [&](int gain) {
                fm.put_setting(0x0803, gain);
                for (int c = 0; c < 4; c++) for (int k = 0; k < 8; k++) fm.send_short(static_cast<uint32_t>(0x7F0090 | c | ((36 + k * 5) << 8)));
                for (int i = 0; i < 6; i++) pump();
                refresh_level(fm);
            };
            auto quiet = [&] { for (int c = 0; c < 4; c++) fm.send_short(static_cast<uint32_t>(0x0078B0 | c)); for (int i = 0; i < 12; i++) pump(); };
            chord(12);
            const std::string on = narrow(text(p.level_text)) + ", " + narrow(text(p.peak_text)) + ", " + narrow(text(p.over_text));
            if (p.level.over == 0 || p.level.peak <= FmWinOutput::kMeterFull || !(p.light_drawn & 1) || !(p.light_drawn & 8)) return fail("a loud chord did not light LIMIT (" + on + ")");
            if (text(p.level_text).compare(0, 7, L"LEVEL +") != 0 || text(p.over_text).compare(0, 15, L"Limited blocks ") != 0) return fail("the level meter shows \"" + on + "\" for a loud chord");
            if (text(p.level_light) != L"LIMIT light: the limiter turned loud passages down") return fail("the lit LIMIT light is named \"" + narrow(text(p.level_light)) + "\"");
            if (!level_contrast()) {   // the reading above 0 dB is red: what the page answers a label that asks for its colour
                HDC mdc = CreateCompatibleDC(nullptr);
                SetTextColor(mdc, RGB(1, 2, 3));
                SendMessageW(form, WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(mdc), reinterpret_cast<LPARAM>(p.peak_text));
                const COLORREF got = GetTextColor(mdc);
                DeleteDC(mdc);
                if (got != sfi::kBad) return fail("PEAK above 0 dB is not red");
            }
            for (size_t a = 0; a < p.pages[0].size(); a++) for (size_t b = a + 1; b < p.pages[0].size(); b++) {   // nothing lies over anything else
                RECT ra, rb, both;
                bool box = false;
                for (HWND c : { p.pages[0][a], p.pages[0][b] }) box |= cls(c) == L"Button" && (GetWindowLongW(c, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX;
                if (box) continue;
                if ((p.pages[0][a] == p.drums && p.pages[0][b] == p.file_line) || (p.pages[0][a] == p.file_line && p.pages[0][b] == p.drums)) continue;   // one place, only one of them shown
                GetWindowRect(p.pages[0][a], &ra); GetWindowRect(p.pages[0][b], &rb);
                if (IntersectRect(&both, &ra, &rb) && both.right - both.left > 3 && both.bottom - both.top > 3) return fail("on the Sound tab \"" + narrow(text(p.pages[0][a])) + "\" and \"" + narrow(text(p.pages[0][b])) + "\" overlap");
            }
            snap(L"level-limit");
            p.test_contrast = 1; refresh_level(fm); snap(L"level-limit-contrast"); p.test_contrast = -1;
            const int was = p.over_seen > 0 ? 1 : 0;
            fm.put_setting(0x0804, 0);
            pump(); refresh_level(fm);
            if (!was || text(p.over_text).compare(0, 15, L"Clipped blocks ") != 0 || (p.light_drawn & 8)) return fail("the level meter does not say CLIP with the limiter off");
            chord(12);
            if (p.level.over == 0) return fail("a loud chord with the limiter off counted no clipped blocks");
            if (text(p.level_light) != L"CLIP light: the sound was too loud and got cut") return fail("the lit CLIP light is named \"" + narrow(text(p.level_light)) + "\"");
            snap(L"level-clip");
            quiet();
            HWND again = find(0, L"Button", L"Reset counters", 0);
            if (!again) return fail("the Sound tab lacks Reset counters");
            SendMessageW(form, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(again), BN_CLICKED), reinterpret_cast<LPARAM>(again));
            if (p.level.over != 0 || p.level.peak > FmWinOutput::kMeterFull) return fail("Reset counters left " + narrow(text(p.peak_text)) + ", " + narrow(text(p.over_text)));
            chord(12);
            quiet();
            fm.new_song_started();
            refresh_level(fm);
            if (p.level.over != 0 || p.level.peak > FmWinOutput::kMeterFull) return fail("a new song left the level meter's count or highest level");
            fm.put_setting(0x0804, 1);
            fm.put_setting(0x0803, 0);
            snap(L"level-rest");
            return true;
        };
        if (!meter()) break;
        // a bank from a file: chosen, cancelled, refused, remembered, gone, back; and the sound gaps' red
        static std::wstring bank_file;
        bank_file = s.ini_path + L".sbi";
        auto from_file = [&]() -> bool {
            fm.reset_settings();
            turn_to(0);
            fill_sound_set(fm);
            auto write = [&](size_t size, char mark) {
                char b[47] = { mark, 'B', 'I', 0x1A };
                const unsigned char regs[11] = { 0x21, 0x21, 0x10, 0x00, 0xF2, 0xF2, 0x55, 0x55, 0, 0, 0x06 };
                memcpy(b + 36, regs, 11);
                const HANDLE h = CreateFileW(bank_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD n = 0;
                const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, b, static_cast<DWORD>(size), &n, nullptr) && n == size;
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
                return ok;
            };
            auto line = [&](uint16_t row, int value) { for (size_t i = 0; i < p.items.size(); i++) if (p.items[i].row == row && p.items[i].value == value) return static_cast<int>(i); return -1; };
            auto open = [&](std::wstring (*box)(HWND)) { p.ask_file = box; pick(p.sound_set, line(kOpenFileRow, 0)); p.ask_file = nullptr; pump(); };
            auto chosen = [](HWND) { return bank_file; };
            auto cancel = [](HWND) { return std::wstring(); };
            auto shown = [&](bool file) { return IsWindowVisible(form) == 0 || ((IsWindowVisible(p.file_line) != 0) == file && (IsWindowVisible(p.drums) != 0) == !file); };
            auto has = [&](const wchar_t* t) { return (p.file_error.empty() ? p.file_info : p.file_error).find(t) != std::wstring::npos; };
            auto plays = [&](int set, int bank) { return fm.setting(0x0C04) == set && fm.test_altbank(0) == bank && SendMessageW(p.sound_set, CB_GETCURSEL, 0, 0) == line(0x0C04, set); };
            const int before = fm.setting(0x0C04), memory = synths::kFmSetFromFile;
            if (!write(47, 'S')) return fail("sounds from a file: the test file could not be written");
            open(cancel);
            if (!plays(before, 0) || !shown(false)) return fail("sounds from a file: Cancel changed something");
            DeleteFileW(bank_file.c_str());
            open(chosen);
            if (!plays(before, 0) || !shown(true) || !has(L"could not be opened")) return fail("sounds from a file: a missing file was not refused in words");
            if (!write(30, 'S')) return fail("sounds from a file: the test file could not be written");
            open(chosen);
            if (!plays(before, 0) || !shown(true) || !has(L"cut short") || !fm.bank_file().path.empty()) return fail("sounds from a file: a damaged file was not refused in words");
            snap(L"file-refused");
            if (!write(47, 'S')) return fail("sounds from a file: the test file could not be written");
            pick(p.sound_set, (static_cast<int>(line(synths::kFmPartBank, 0))));   // from the factory voices, so that the choice has to set the mode
            pump();
            open(chosen);
            if (!plays(memory, 5) || fm.setting(0x0C00) != 1 || fm.test_get(0x0C04) != 1 || !shown(true) || !has(L"SBI")) return fail("sounds from a file: the chosen file does not play");
            snap(L"file-chosen");
            turn_to(1); turn_to(0);
            if (!shown(true)) return fail("sounds from a file: another tab and back shows Stereo drums");
            if (!write(47, 'X')) return fail("sounds from a file: the test file could not be written");
            open(chosen);
            if (!plays(memory, 5) || !has(L"not changed") || !fm.bank_file().loaded) return fail("sounds from a file: a foreign file ended the one that plays");
            IniFile kept;
            fm.save_settings(kept);
            if (!write(47, 'S')) return fail("sounds from a file: the test file could not be written");
            fm.reset_settings(); fm.load_settings(kept); p.file_error.clear(); fill_sound_set(fm); pump();
            if (!plays(memory, 5) || !fm.bank_file().loaded || !has(L"SBI")) return fail("sounds from a file: the file was not remembered");
            DeleteFileW(bank_file.c_str());
            fm.load_settings(kept); fill_sound_set(fm); pump();
            if (!plays(memory, 5) || fm.bank_file().loaded || !has(L"default set plays instead") || fm.bank_file().path.empty()) return fail("sounds from a file: a remembered file that is gone is not told");
            snap(L"file-gone");
            pick(p.sound_set, line(0x0C04, before)); pump();
            if (!plays(before, 0) || !shown(false) || line(0x0C04, memory) < 0) return fail("sounds from a file: another set does not end it, or the file left the list");
            pick(p.sound_set, line(0x0C04, memory)); pump();
            if (!plays(before, 0) || !has(L"not changed")) return fail("sounds from a file: the remembered file that is gone was not refused");
            if (!write(47, 'S')) return fail("sounds from a file: the test file could not be written");
            pick(p.sound_set, line(0x0C04, memory)); pump();
            if (!plays(memory, 5) || !has(L"SBI")) return fail("sounds from a file: the remembered file that is back does not play");
            {   // a file of one DX7 voice: below the divider, General MIDI off; remembered; a General MIDI set ends it
                std::vector<char> b(163, 0);
                const unsigned char head[6] = { 0xF0, 0x43, 0, 0, 1, 0x1B };
                memcpy(&b[0], head, 6);
                b[162] = static_cast<char>(0xF7);
                const std::wstring sbi = bank_file;
                bank_file = s.ini_path + L".syx";
                const HANDLE h = CreateFileW(bank_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD n = 0;
                const bool made = h != INVALID_HANDLE_VALUE && WriteFile(h, &b[0], 163, &n, nullptr) && n == 163;
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
                auto dx7 = [&] { return fm.file_choice() == 2 && fm.setting(0x0C00) == 0 && fm.setting(0x0C04) != memory && fm.test_altbank(1) == 5 && shown(true) && has(L"one voice")
                    && line(0x0C04, memory) < 0 && SendMessageW(p.sound_set, CB_GETCURSEL, 0, 0) == static_cast<LRESULT>(p.items.size()) - 1 && line(synths::kFmPartBank, synths::kFmPartFromFile) == static_cast<int>(p.items.size()) - 1; };
                std::string why;
                if (made) open(chosen);
                if (!made || !dx7()) why = "sounds from a file: a DX7 file does not play as the last set below the divider";
                snap(L"file-dx7");
                IniFile dx;
                fm.save_settings(dx);
                fm.reset_settings(); fm.load_settings(dx); fill_sound_set(fm); pump();
                if (why.empty() && !dx7()) why = "sounds from a file: the DX7 file was not remembered";
                pick(p.sound_set, line(0x0C04, before)); pump();
                if (why.empty() && (!plays(before, 0) || fm.setting(0x0C00) != 1 || !shown(false))) why = "sounds from a file: a General MIDI set does not end the DX7 file";
                DeleteFileW(bank_file.c_str());
                bank_file = sbi;
                if (!why.empty()) return fail(why.c_str());
            }
            p.test_gaps = 0; p.test_contrast = 0; refresh_level(fm);
            const bool calm = !g_fm_form->colors.count(p.gaps_text) || g_fm_form->colors[p.gaps_text] != sfi::kBad;
            p.test_gaps = 3; refresh_level(fm);
            const bool red = g_fm_form->colors.count(p.gaps_text) && g_fm_form->colors[p.gaps_text] == sfi::kBad && text(p.gaps_text) == L"Sound gaps 3";
            snap(L"gaps");
            p.test_gaps = -1; p.test_contrast = -1; refresh_level(fm);
            if (!calm || !red) return fail("the sound gaps are not red above 0 only");
            return true;
        };
        const bool file_ok = from_file();
        p.ask_file = nullptr;
        DeleteFileW(bank_file.c_str());
        if (!file_ok) break;
        {   // the help bubbles are as large as the page above 100 % and Windows' own at 100 %
            HWND tips = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP, 0, 0, 0, 0, form, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!tips) { why = "no window for a help bubble"; break; }
            SendMessageW(tips, TTM_SETMAXTIPWIDTH, 0, 420);
            const LRESULT wraps = SendMessageW(tips, TTM_GETMAXTIPWIDTH, 0, 0), own = SendMessageW(tips, WM_GETFONT, 0, 0);
            ui::UiContext at;
            const HFONT none = scale_tips(tips, at);
            const bool kept = !none && SendMessageW(tips, WM_GETFONT, 0, 0) == own && SendMessageW(tips, TTM_GETMAXTIPWIDTH, 0, 0) == wraps;
            at.set_scale(200);
            LOGFONTW page = {}, was = {};
            GetObjectW(at.ui_font(), sizeof(page), &page);
            GetObjectW(reinterpret_cast<HFONT>(own), sizeof(was), &was);
            const HFONT large = scale_tips(tips, at);
            LOGFONTW now = {};
            GetObjectW(reinterpret_cast<HFONT>(SendMessageW(tips, WM_GETFONT, 0, 0)), sizeof(now), &now);
            const bool grew = wraps <= 0 || std::abs(was.lfHeight) >= std::abs(page.lfHeight) ? !large : large && now.lfHeight == page.lfHeight;
            DestroyWindow(tips);
            if (none) DeleteObject(none);
            if (large) DeleteObject(large);
            if (!kept) { why = "the help bubbles changed at 100 %"; break; }
            if (!grew) { why = "at 200 % the help bubbles' text is " + std::to_string(now.lfHeight) + " high, the page's " + std::to_string(page.lfHeight); break; }
        }
        ok = true;
    } while (false);
    close_fm_page();
    if (engine) fm.test_close();
    // P21-386HANG3: the engine tests below run on this (the window) thread with no messages handled. On the Windows 95 386 VM they
    // together took about 15 minutes of guest time with the picture unchanged (t23r 12-13: unchanged 11.7 host minutes, passed; t23s:
    // the same picture past the automation's 20-minute stall limit on a slower host, and the run was stopped). Each test now names
    // itself in the main window's title before it starts (the caption is drawn at once, by this thread), so the picture changes at
    // every test and a run's pictures show which one is running; the seconds each took are added to this check's line.
    // P21-386HANG4 (79278db5) ran them on a thread of their own while this thread waited in a message loop. On the Windows 95 VMs
    // (t23u, 12-13) the 386's taskbar clock then stood still for the 25 minutes of the tests (with the tests on this thread, t23r, it
    // kept going), and after the tests the 386 faulted in KRNL386 and the 486 with an illegal operation; t23r and t23s, without the
    // thread, did not fault. P21-386HANG5: back on this thread. Before each test its name goes into the title and the messages waiting
    // are handled (paints, input and the system's; timers and the program's own WM_APP messages stay queued, as at an earlier commit: the checks
    // after this one in selftest.cpp, "Play disabled with no file", need the program as it was started). Each test's start and its
    // seconds go into the result file at once (selftest_progress), so a crash or a stop still shows which test was running.
    wchar_t title_before[256] = {};
    GetWindowTextW(s.main, title_before, 256);
    std::string took;
    bool quit = false;
    auto handle_waiting = [&] {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, WM_TIMER - 1, PM_REMOVE) || PeekMessageW(&m, nullptr, WM_TIMER + 1, WM_USER - 1, PM_REMOVE)) {
            if (m.message == WM_QUIT) { quit = true; continue; }   // posted again after the tests
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    };
    // P21-386FRZ: each test's pumps tick (engine_test_tick in synth_page.cpp): seconds in the title, a progress line and a mark every
    // 30 s, and a limit by processor class (30 min on a 386, where the slowest test took 311 s in t23v; 10 min elsewhere, the 486's
    // slowest 81 s: my own judgement, about six times the slowest seen) past which the test is stopped and FAILS. The watchdog
    // thread only sleeps and reads `last`; it is alive only during these tests.
    std::string over_why;   // tests stopped at their limit: a failure, reported after all tests ran
    EngineTestTick tick;
    tick.owner = GetCurrentThreadId();
    tick.main = s.main;
    tick.limit_ms = midibn::android::SynthSettings::speed_cpu_class().load() <= 3 ? 1800000u : 600000u;
    tick.t0 = GetTickCount();
    InterlockedExchange(&tick.last, static_cast<LONG>(tick.t0));
    EngineWatchdog dog{ &tick, CreateEventW(nullptr, TRUE, FALSE, nullptr) };
    DWORD dog_id = 0;
    HANDLE dog_thread = dog.stop ? CreateThread(nullptr, 0, engine_watchdog, &dog, 0, &dog_id) : nullptr;
    if (!dog_thread) selftest_progress("(note) FM engine tests: no watchdog thread (a stuck test would not be ended)");
    fm.set_test_tick(engine_test_tick, &tick);
    // P21-386FRZ3 (the 386 results of 12-13: perf 286 s although the FM sound was not made, 52,000 messages cost under 40 s): every setting the engine tests
    // change (put_setting) called the player's save, which reads and writes the synth settings file on each change (about 90 times in perf). The
    // tests do not check the saving (the FM window step before them did), so the saves are held back and made once after the tests, as the final settings.
    volatile LONG held_saves = 0;
    fm.set_change_callback([&held_saves] { InterlockedIncrement(&held_saves); });
    // a 486 or 386 starts with 4 voices, and the window's newer checks end at the start values; some engine tests need 16 or more
    // (the 486 of 12-24). They run there with 100, the value an earlier check used to leave (all passed so on 12-22).
    const int own_voices = fm.setting(0x0400);
    if (own_voices < 16) fm.put_setting(0x0400, 100);
    // P21-386FRZ2 (the lead, 7:15 PM 12-13: a test "properly scaled down" for the 386): on a slow processor (class 3 = 386, main.cpp) the tests that
    // check messages, order and timing but never the made sound (carry, flood, perf: test_pump throws the samples away) run with the FM sound
    // not made (the sound clock and counters advance as before): 234 / 311 / 289 s on the Windows 95 386 (t23v), the cost is the FM rendering.
    // MIDIBN_SELFTEST_SCALE=1 forces it on any PC (to prove the tests pass that way). The result line says "scaled for this processor".
    const bool slow_cpu = midibn::android::SynthSettings::speed_cpu_class().load() <= 3;
    const bool scale_forced = GetEnvironmentVariableA("MIDIBN_SELFTEST_SCALE", nullptr, 0) != 0;
    const bool scale_on = slow_cpu || scale_forced;
    auto engine_test = [&](const char* name, auto&& run, bool silent_ok = false) {
        if (!ok) return;
        const std::string label = std::string("MIDIBottleneck Player - self-test: FM engine ") + name;
        SetWindowTextW(s.main, std::wstring(label.begin(), label.end()).c_str());   // drawn at once, by this thread
        handle_waiting();
        selftest_progress(std::string("(running) FM engine test: ") + name);
        selftest_mark("selftest FM engine " + engine_mark_name(name) + " start limit " + std::to_string(tick.limit_ms / 1000) + " s");
        const DWORD t0 = GetTickCount();
        tick.name = name; tick.t0 = t0; tick.shown_s = 0; tick.next_line_ms = t0 + 30000;
        InterlockedExchange(&tick.over, 0);
        InterlockedExchange(&tick.last, static_cast<LONG>(t0));
        fm.set_test_tick(engine_test_tick, &tick);   // clears the engine's stop from an earlier test
        const bool scaled = silent_ok && scale_on;
        fm.set_test_silent(scaled);
        std::string r = run();
        fm.set_test_silent(false);
        const DWORD ms = GetTickCount() - t0;
        if (tick.over) r = std::string(name) + ": stopped after " + std::to_string(ms / 1000) + " s, over its time limit of " + std::to_string(tick.limit_ms / 1000) +
                           " s on this processor (P21-386FRZ; the test's own result then: " + (r.empty() ? std::string("none") : r) + ")";
        const std::string secs = std::to_string((ms + 500) / 1000) + " s" + (scaled ? (slow_cpu ? " (scaled for this processor: class 3: the FM sound is not made and the message floods are shorter, every check the same)" : " (scaled: forced by MIDIBN_SELFTEST_SCALE: the FM sound is not made and the message floods are shorter)") : "");
        took += std::string(took.empty() ? "" : ", ") + name + " " + secs;
        selftest_progress(std::string("(done) FM engine test: ") + name + " " + secs + (r.empty() ? std::string() : ": " + r));
        selftest_mark("selftest FM engine " + engine_mark_name(name) + (r.empty() ? " done " : (tick.over ? " OVER LIMIT " : " FAIL ")) + std::to_string((ms + 500) / 1000) + " s");
        if (!r.empty() && tick.over) over_why += (over_why.empty() ? "" : "; ") + r;   // recorded; the next test still runs (the lead, 7:10 PM 12-13: "records the step and moves on")
        else if (!r.empty()) { why = r; ok = false; }
    };
    // P21-386HANG: on a 386 (processor class 3, main.cpp) the flood is 16 times shorter: the full one kept the window thread busy
    // for an estimated 15 minutes or more on the Windows 95 386 VM, with no messages handled ("not responding"; t23l stopped as stalled).
    const unsigned flood_lighter = scale_on ? 16u : 1u;
    engine_test("carry", [&] { return fm.test_carry(scale_on ? 6u : 1u); }, true);            // the carried-over list
    engine_test("rate", [&] { return fm.test_rate(); });                // a live rate change
    engine_test("mode keep", [&] { return fm.test_mode_keep(); });      // no GM reset from own values; a mode change keeps the song's programs
    engine_test("voices", [&] { return fm.test_auto_voices(); });       // the automatic voice limit (shared rule; engine governor off)
    engine_test("operator limit", [&] { return fm.test_op_limit(); });  // off by default, stored, given again after an engine restart
    engine_test("flood", [&] { return fm.test_flood(flood_lighter); }, true); // a flood faster than the engine
    engine_test("perf", [&] { return fm.test_perf(scale_on ? 16u : 1u); }, true);              // buffer longer than the delay; delay moved quickly
    engine_test("live", [&] { return fm.test_live(); });                // live notes skip the song's queue, on and off
    fm.set_test_tick(nullptr, nullptr);
    if (own_voices < 16) fm.put_setting(0x0400, own_voices);
    fm.set_change_callback([] { SynthUi::get().save(); });   // as synth_page.cpp sets it for every entry
    if (held_saves) SynthUi::get().save();
    if (!over_why.empty()) { why = why.empty() ? over_why : why + "; " + over_why; ok = false; }
    if (dog_thread) { SetEvent(dog.stop); WaitForSingleObject(dog_thread, 30000); CloseHandle(dog_thread); }
    if (dog.stop) CloseHandle(dog.stop);
    if (quit) PostQuitMessage(0);
    SetWindowTextW(s.main, title_before);
    if (!took.empty()) why += (why.empty() ? "" : " ") + std::string("(engine tests: ") + took + (held_saves ? "; " + std::to_string(static_cast<long>(held_saves)) + " settings file saves held back until they ended" : std::string()) + ")";
    fm.load_settings(orig);
    DeleteFileW(s.ini_path.c_str());
    s.ini_path = saved_ini;
    return ok;
}
