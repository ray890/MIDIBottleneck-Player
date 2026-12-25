// The Linux player's one display adapter (step 3 of internal design notes).
//
// Source: project decision of 12-07 The rule and its feeder are shared code
// (midibn/app/display_tier.h, display_adapter.h); this header only holds the player's single adapter where every live element
// of the process can reach it: the main window's live update (main_window.cpp) and the synth pages (synth_page.cpp,
// fm_page.cpp).
//
// Source: project decision of 12-07 So the pages no longer have timers of their own (10 and 2 per
// second): a page registers a LivePage and is updated in the main window's live update itself (MainWindow::refresh_tick ->
// update_pages), at the screen's rate, capped by the same tier, its time inside the update's measured cost. While the main
// window's live updates are not running (nothing is playing; the synths still sound live input and test notes) the page's own
// frame clock updates it at the screen's rate, and nothing is measured, as for every other element.
#pragma once

#include <gtk/gtk.h>

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

#include "midibn/app/display_adapter.h"

namespace midibn {
namespace gtkui {

// A page with live elements (a synth's settings window). `update(data, statistics)` sets what changed: the moving elements
// (meters) every time, the statistics-type text only when `statistics` is true (every update, or every second one on a tier
// that halves the statistics, as the main window does with its own statistics block). The page reports the time it spent on
// the statistics text with LiveDisplay::page_statistics_cost.
struct LivePage {
    GtkWidget* window = nullptr;
    void (*update)(void* data, bool statistics) = nullptr;
    void* data = nullptr;
    guint tick = 0;            // the page window's own frame-clock callback
    int64_t updated_us = 0;    // the last update
    unsigned phase = 0;
};

struct LiveDisplay {
    app::DisplayAdapter adapter;   // times in microseconds (g_get_monotonic_time)
    bool running = false;          // the main window's live updates are running: only then is anything measured or slowed
    std::vector<LivePage*> pages;
    int64_t pages_driven_us = 0;   // the last time the main window's live update updated the pages
    int64_t statistics_us = 0;     // statistics time reported by the page being updated
    int64_t page_updates = 0;      // page updates so far (the scripted checks read it)

    // Time a page spent painting its window, or updating outside the main window's update; it follows the tier's rate, so it
    // is "moving" cost.
    void element_cost(int64_t us)
    {
        if (running && us > 0) adapter.add_cost(app::DisplayCost::Moving, us);
    }
    void page_statistics_cost(int64_t us) { if (us > 0) statistics_us += us; }

    // Shown, and not minimized: a hidden page is not updated at all.
    static bool page_visible(const LivePage& p)
    {
        if (!p.window || !gtk_widget_get_mapped(p.window)) return false;
        GdkWindow* w = gtk_widget_get_window(p.window);
        return !w || (gdk_window_get_state(w) & (GDK_WINDOW_STATE_ICONIFIED | GDK_WINDOW_STATE_WITHDRAWN)) == 0;
    }
    void update_page(LivePage& p, int64_t now)
    {
        const bool statistics = !(running && adapter.half_statistics()) || (p.phase++ & 1u) == 0;
        p.updated_us = now;
        ++page_updates;
        if (p.update) p.update(p.data, statistics);
    }
    // Called inside the main window's live update (its time is part of DisplayCost::Update): every visible page, on exactly
    // the frames the main window's own live elements are updated on.
    void update_pages(int64_t now)
    {
        pages_driven_us = now;
        for (size_t i = 0; i < pages.size(); ++i) {
            LivePage* p = pages[i];
            if (!page_visible(*p)) continue;
            statistics_us = 0;
            update_page(*p, now);
            if (statistics_us > 0) adapter.add_cost(app::DisplayCost::StatisticsInUpdate, statistics_us);
            statistics_us = 0;
        }
    }
    // The page's own frame clock (it stops with the window hidden). It has nothing to do while the main window's live update
    // is updating the pages. Otherwise (nothing playing, or the main window is not being drawn, minimized for example) it
    // updates the page itself at the screen's rate; while the tier is being measured, no faster than the tier's rate and with
    // its time counted.
    void page_frame(LivePage& p, int64_t now)
    {
        if (running && now - pages_driven_us < 250000) return;
        if (!page_visible(p)) return;
        if (running) {
            const int cap = adapter.rate_cap_hz();
            if (cap > 0 && now - p.updated_us < 1000000 / cap * 85 / 100) return;
        }
        statistics_us = 0;
        const int64_t t0 = g_get_monotonic_time();
        update_page(p, now);
        const int64_t all = g_get_monotonic_time() - t0;
        if (running) {
            const int64_t st = statistics_us < all ? statistics_us : all;
            adapter.add_cost(app::DisplayCost::Statistics, st);
            adapter.add_cost(app::DisplayCost::Moving, all - st);
        }
        statistics_us = 0;
    }
    inline void attach_page(LivePage& p);
    void detach_page(LivePage& p)
    {
        for (size_t i = 0; i < pages.size(); ++i)
            if (pages[i] == &p) { pages.erase(pages.begin() + static_cast<long>(i)); break; }
        if (p.tick != 0 && p.window) gtk_widget_remove_tick_callback(p.window, p.tick);
        p.tick = 0;
        if (g_getenv("MIDIBN_LIVE_PAGE_LOG")) g_printerr("LIVE-PAGE closed after %lld updates (all pages so far)\n", static_cast<long long>(page_updates));   // for the scripted checks
    }
};

inline LiveDisplay& live_display()
{
    static LiveDisplay d;
    return d;
}

inline void LiveDisplay::attach_page(LivePage& p)
{
    pages.push_back(&p);
    p.tick = gtk_widget_add_tick_callback(p.window, +[](GtkWidget*, GdkFrameClock*, gpointer d) -> gboolean {
        live_display().page_frame(*static_cast<LivePage*>(d), g_get_monotonic_time());
        return G_SOURCE_CONTINUE;
    }, &p, nullptr);
}

// The highest value of the last `window_us` microseconds. A meter that showed "the highest since the last refresh" (the FM
// page's load meter: 0.5 s at 2 per second) keeps reading the same span of time now that it is updated at the screen's rate;
// a reading taken 60 or more times a second would otherwise jump between audio blocks. (The Synth page's audio level meter
// does not use it since an earlier change: it shows the level right now, as on Windows and Android.)
struct HeldMax {
    std::deque<std::pair<int64_t, double>> q;   // times rising, values falling
    double push(int64_t now, double value, int64_t window_us)
    {
        while (!q.empty() && q.back().second <= value) q.pop_back();
        q.emplace_back(now, value);
        while (q.front().first + window_us < now) q.pop_front();
        return q.front().second;
    }
};

// Counts the painting of a page's own window (shown and realized) into the adapter, the way the main window counts its own:
// from the frame clock's layout phase to after-paint. Each top-level window has its own frame clock; it ends with the window.
inline void count_window_paint(GtkWidget* window)
{
    GdkFrameClock* clock = window ? gtk_widget_get_frame_clock(window) : nullptr;
    if (!clock) return;
    int64_t* mark = g_new0(int64_t, 1);
    g_signal_connect_data(clock, "layout", G_CALLBACK(+[](GdkFrameClock*, gpointer d) { *static_cast<int64_t*>(d) = g_get_monotonic_time(); }),
        mark, nullptr, static_cast<GConnectFlags>(0));
    g_signal_connect_data(clock, "after-paint", G_CALLBACK(+[](GdkFrameClock*, gpointer d) {
        int64_t* m = static_cast<int64_t*>(d);
        if (*m != 0) live_display().element_cost(g_get_monotonic_time() - *m);
        *m = 0;
    }), mark, +[](gpointer d, GClosure*) { g_free(d); }, static_cast<GConnectFlags>(0));
}

}   // namespace gtkui
}   // namespace midibn
