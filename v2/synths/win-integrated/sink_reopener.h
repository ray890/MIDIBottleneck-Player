// (backlog P1-2, second half): the helper thread that opens a synth's sound output again after the playback device was
// removed or changed (headphones unplugged, another default device chosen in Windows).
//
// Each Windows synth output that owns a sound output (the built-in Sonivox synth, the private integrated BASSMIDI player, the Windows
// synth app's BASSMIDI mode) starts one of these when it opens and stops it before it closes. Every `period_ms` it calls the owner's
// `tick`, which asks the sink whether a reopen is due (at the first tick after the loss, then about once a second while the output is lost) and, if so, calls reopen().
// It never runs on the window's thread: a reopen waits for Windows' audio system (normally a few milliseconds, at most 8 seconds
// if that system hangs), and the window must never freeze for it. stop() returns once a tick in progress has finished.
//
// any_lost(): how many synth outputs have lost their sound output right now, for the main window's line ("Sound output stopped,
// trying again"). The owners report it with note_lost(true/false); stop() clears its own report.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

namespace midibn {
namespace synths {

// The sentence that follows "The sound output stopped ..." on the synth pages and in the statistics (it replaces "Stop and start
// playback to open it again", which is no longer needed).
static const char* const kReopenSentence = "It is tried again on the current playback device about once a second; the sound comes back by itself.";

class SinkReopener {
public:
    static const uint32_t kPeriodMs = 250;   // how often the owner's tick runs (a reopen itself: at once after a loss, then about once a second)

    SinkReopener() {}
    ~SinkReopener() { stop(); }
    SinkReopener(const SinkReopener&) = delete;
    SinkReopener& operator=(const SinkReopener&) = delete;

    void start(std::function<void()> tick, uint32_t period_ms = kPeriodMs)
    {
        stop();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = false;
        }
        tick_ = std::move(tick);
        // a thread Windows refuses (seen on Windows 98) leaves the synth playing without this helper; the exception used to
        // leave open() with the synth already running.
        try {
        thread_ = std::thread([this, period_ms] {
            std::unique_lock<std::mutex> lock(mutex_);
            while (!stop_) {
                cv_.wait_for(lock, std::chrono::milliseconds(period_ms), [this] { return stop_; });
                if (stop_) break;
                lock.unlock();
                tick_();
                lock.lock();
            }
        });
        } catch (const std::system_error&) {}
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
        note_lost(false);
    }

    bool running() const { return thread_.joinable(); }

    // The owner's report: its sound output is lost (true) or plays / was closed (false). Counted once per owner.
    void note_lost(bool lost)
    {
        if (lost_.exchange(lost) != lost) lost_count().fetch_add(lost ? 1 : -1);
    }
    bool lost() const { return lost_.load(); }

    static bool any_lost() { return lost_count().load() > 0; }

private:
    static std::atomic<int>& lost_count() { static std::atomic<int> count{0}; return count; }
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = true;
    std::function<void()> tick_;
    std::atomic<bool> lost_{false};
};

} // namespace synths
} // namespace midibn
