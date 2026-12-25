// See live_pages.h.
#include "live_pages.h"

#include "display_pacer.h"
#include "midibn/app/display_adapter.h"

#include <vector>

namespace midibn {
namespace win32 {

struct LivePages::Impl {
    struct Page {
        HWND window = nullptr;
        std::function<bool(int)> draw;
        bool in_main = false;
        int token = 0;   // the pacer subscription (0: not following)
    };
    std::vector<Page> pages;
    app::DisplayAdapter adapter;
    app::DisplayAdapterOptions options;
    bool configured = false;
    DWORD last_main = 0;       // GetTickCount of the main window's last live update (0: none yet)
    unsigned phase = 0;        // which half of the statistics the next half-statistics update draws
    bool drawing = false;      // inside a page's draw (a pacer message that arrives then is only answered)

    Page* find(HWND window)
    {
        for (size_t i = 0; i < pages.size(); ++i) if (pages[i].window == window) return &pages[i];
        return nullptr;
    }
    int following_count() const
    {
        int n = 0;
        for (size_t i = 0; i < pages.size(); ++i) if (pages[i].token) ++n;
        return n;
    }
    static int64_t now()
    {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    void configure()
    {
        if (configured) return;
        LARGE_INTEGER frequency;
        options.ticks_per_second = QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 1 ? frequency.QuadPart : 1000000;
        options.processors = 0;   // as the main window counts them: the processors this program may use
        DWORD_PTR processMask = 0, systemMask = 0;
        if (GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask))
            for (; processMask; processMask &= processMask - 1) ++options.processors;
        adapter.configure(options);
        configured = true;
    }
    // Draws one page and paints what that made invalid at once, so the painting is inside the measured time.
    void draw_page(HWND window, int half, bool mayStop)
    {
        Page* p = find(window);
        if (!p || !p->draw) return;
        const std::function<bool(int)> draw = p->draw;   // (a copy: the page may be removed while it draws)
        drawing = true;
        const bool keep = draw(half);
        drawing = false;
        if (!IsWindow(window)) return;
        RedrawWindow(window, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
        if (mayStop && !keep) stop(window);
    }
    void stop(HWND window)
    {
        Page* p = find(window);
        if (!p || !p->token) return;
        ui::DisplayPacer::instance().unsubscribe(p->token);
        p->token = 0;
    }
};

LivePages::LivePages() : impl_(new Impl()) {}

LivePages& LivePages::instance()
{
    static LivePages pages;
    return pages;
}

void LivePages::set_test_options(int budgetPermille, int fixedTier, bool adaptive)
{
    impl_->options.budget_permille = budgetPermille;
    impl_->options.fixed_tier = fixedTier;
    impl_->options.adaptive = adaptive;
    impl_->configured = false;
}

bool LivePages::shown(HWND window) { return window && IsWindowVisible(window) && !IsIconic(window); }

bool LivePages::recent(DWORD& lastActive, bool changedNow)
{
    // (| 1u: never 0, 0 means "nothing seen yet". It can put the time 1 ms ahead of the clock, so the difference is read as a
    // signed number: as an unsigned one it was 4,294,967,295 until the clock moved on, and a page with a figure that had just
    // changed was taken as quiet and stopped following.)
    if (changedNow) lastActive = GetTickCount() | 1u;
    return lastActive != 0 && static_cast<LONG>(GetTickCount() - lastActive) < 1000;
}

void LivePages::add(HWND window, std::function<bool(int half)> draw, bool inMainUpdate)
{
    if (!window) return;
    remove(window);
    Impl::Page p;
    p.window = window;
    p.draw = std::move(draw);
    p.in_main = inMainUpdate;
    impl_->pages.push_back(std::move(p));
}

void LivePages::remove(HWND window)
{
    impl_->stop(window);
    for (size_t i = 0; i < impl_->pages.size(); ++i)
        if (impl_->pages[i].window == window) { impl_->pages.erase(impl_->pages.begin() + static_cast<std::ptrdiff_t>(i)); break; }
}

void LivePages::follow(HWND window, bool on)
{
    Impl::Page* p = impl_->find(window);
    if (!p) return;
    if (!on) { impl_->stop(window); return; }
    if (p->token) return;
    if (impl_->following_count() == 0) {   // a new run of live updates (the main window's update_refresh_timer does the same)
        impl_->configure();
        impl_->adapter.begin_run(Impl::now());
    }
    p->token = ui::DisplayPacer::instance().subscribe(window);
}

bool LivePages::following(HWND window) const
{
    const Impl::Page* p = impl_->find(window);
    return p && p->token != 0;
}

int LivePages::stop_others(HWND window)
{
    int stopped = 0;
    for (size_t i = 0; i < impl_->pages.size(); ++i)
        if (impl_->pages[i].window != window && impl_->pages[i].token) { impl_->stop(impl_->pages[i].window); ++stopped; }
    return stopped;
}

bool LivePages::main_update_running() const { return impl_->last_main != 0 && static_cast<LONG>(GetTickCount() - impl_->last_main) < 300; }

int LivePages::rate_cap_hz() const { return impl_->configured ? impl_->adapter.rate_cap_hz() : 0; }

int LivePages::windows_closed() const { return impl_->configured ? impl_->adapter.windows() : 0; }
int LivePages::tier() const { return impl_->configured ? impl_->adapter.tier() : 0; }

int64_t LivePages::cost_per_update_us() const
{
    if (!impl_->configured) return 0;
    const app::DisplaySample& s = impl_->adapter.last_sample();
    return s.updates > 0 ? (s.moving_us + s.statistics_us + s.fixed_us) / s.updates : 0;
}

bool LivePages::settled() const
{
    if (!impl_->configured || impl_->adapter.windows() <= 0) return false;
    const app::DisplaySample& s = impl_->adapter.last_sample();
    if (s.updates <= 0) return false;
    if (impl_->adapter.tier() >= impl_->adapter.ladder().count - 1) return true;
    return app::display_busy_share(s) <= impl_->adapter.params().budget;
}

void LivePages::main_update(int half)
{
    impl_->last_main = GetTickCount() | 1u;
    std::vector<HWND> windows;
    for (size_t i = 0; i < impl_->pages.size(); ++i) if (impl_->pages[i].in_main) windows.push_back(impl_->pages[i].window);
    for (size_t i = 0; i < windows.size(); ++i) if (shown(windows[i])) impl_->draw_page(windows[i], half, false);
}

void LivePages::on_pace(HWND window, WPARAM token)
{
    Impl& m = *impl_;
    const int tokenNow = static_cast<int>(token);
    // Every following page gets the pacer's message; the first of them in the list draws them all, so one screen refresh is one
    // update for the adapter. A message posted just before a subscription ended is only answered.
    HWND first = nullptr;
    for (size_t i = 0; i < m.pages.size() && !first; ++i) if (m.pages[i].token) first = m.pages[i].window;
    const Impl::Page* p = m.find(window);
    if (p && p->token == tokenNow && window == first && !m.drawing && !main_update_running()) {
        m.configure();
        const int64_t start = Impl::now();
        m.adapter.set_screen_rate(ui::DisplayPacer::instance().native_hz());
        if (m.adapter.frame(start)) {
            const int half = m.adapter.half_statistics() ? static_cast<int>(m.phase & 1u) : -1;
            m.phase ^= 1u;
            std::vector<HWND> windows;
            for (size_t i = 0; i < m.pages.size(); ++i) if (m.pages[i].token) windows.push_back(m.pages[i].window);
            for (size_t i = 0; i < windows.size(); ++i) {
                if (!shown(windows[i])) { m.stop(windows[i]); continue; }   // hidden or minimised: its slow look starts it again
                m.draw_page(windows[i], half, true);
            }
            const int64_t end = Impl::now();
            m.adapter.add_cost(app::DisplayCost::Update, end - start);
            m.adapter.end_update(end, 0);
        }
        else m.adapter.idle(start, 0);
    }
    ui::DisplayPacer::instance().finished(tokenNow);
}

} // namespace win32
} // namespace midibn
