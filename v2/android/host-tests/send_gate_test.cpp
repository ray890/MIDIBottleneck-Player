// Host test of the player's tight-backpressure gate (send_gate.h).
// Build and run (any C++11 compiler with threads, no Android needed):
//   g++ -std=c++11 -Wall -Wextra -pthread -I ../../platform/android/route send_gate_test.cpp -o send_gate_test && ./send_gate_test
#include "send_gate.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using midibn::android::SendGate;
typedef std::chrono::steady_clock Clock;

static int g_checks = 0, g_failures = 0;

static void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); }
}

static double ms_since(Clock::time_point t0)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

int main()
{
    SendGate& g = SendGate::get();

    // Not armed: writes never wait, they are only counted.
    g.before_write(1000);
    check(g.sent() == 1000, "counted while not armed");
    check(g.waits() == 0 && g.backlog() == 0, "no wait, no backlog while not armed");

    // Armed with limit 0 (Drop mode): counts, tracks the largest backlog, never waits.
    g.arm(0, 500);   // the companion has applied 500; the backlog is taken as 0 now
    check(g.backlog() == 0, "backlog starts at 0 after arm");
    g.before_write(300);
    check(g.backlog() == 300 && g.peak_backlog() == 300, "backlog counts what is written and not applied");
    g.set_applied(700);
    check(g.backlog() == 100, "backlog shrinks when the companion applies");
    g.before_write(50);
    check(g.peak_backlog() == 300 && g.waits() == 0, "peak is kept; limit 0 never waits");
    check(g.write_cap_bytes(1000) == 1000, "normal write size when the limit is 0");

    // Armed with a limit: a write is held while the backlog is over the limit, and goes on when the companion catches up.
    g.arm(100, 700);   // 150 written, 700 applied: backlog 0 from here
    check(g.write_cap_bytes(1000) == 300, "write size follows the limit (3 bytes per message)");
    g.arm(2, 0);
    check(g.write_cap_bytes(1000) == 12, "write size never below 4 messages");
    g.arm(100, 700);
    g.before_write(150);   // backlog 150 > limit 100 afterwards; this write itself was allowed (it started under the limit)
    check(g.backlog() == 150, "backlog 150");
    std::thread companion([&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); g.set_applied(700 + 100); });
    Clock::time_point t0 = Clock::now();
    g.before_write(10);   // must wait for the companion (backlog 50 afterwards is under the limit)
    double took = ms_since(t0);
    companion.join();
    check(took >= 40.0 && took < 400.0, "held until the companion applied enough");
    check(g.waits() == 1 && g.timeouts() == 0, "one wait, no timeout");
    check(g.backlog() == 60, "backlog after the held write");
    check(!g.holding(), "not holding once the write went on");
    check(g.longest_wait_ms() >= 40 && g.longest_wait_ms() < 400, "the longest single hold is kept");

    // holding() is true while a write is held, and a re-arm clears the longest hold.
    {
        g.arm(10, 0);
        g.before_write(50);   // backlog 50 > 10
        std::atomic<bool> saw(false);
        std::thread watcher([&] {
            for (int i = 0; i < 200 && !saw.load(); ++i) { if (g.holding()) saw.store(true); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
            g.set_applied(g.sent());   // the companion catches up
        });
        g.before_write(1);
        watcher.join();
        check(saw.load(), "holding() is true while a write is held");
        check(!g.holding(), "holding() is false after it");
        g.arm(10, 0);
        check(g.longest_wait_ms() == 0, "a re-arm starts the longest hold again");
    }

    // Release: a held write goes on at once.
    g.arm(10, 0);
    g.before_write(50);   // backlog 50 > 10
    std::thread stopper([&] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); g.release(); });
    t0 = Clock::now();
    g.before_write(1);
    took = ms_since(t0);
    stopper.join();
    check(took >= 30.0 && took < 300.0, "Stop (release) ends the wait at once");

    // The default limit (kMaxWaitMs, 0.5 s: used for an older companion that sends no Wait limit of its own) ends a wait and counts
    // it as a timeout. A companion that goes quiet is covered by the 1 s silence test below (with no limit it is the only way out).
    g.arm(10, 0);
    g.before_write(50);
    t0 = Clock::now();
    const int64_t timeouts_before = g.timeouts();
    g.before_write(1);
    took = ms_since(t0);
    check(took >= 400.0 && took < 900.0, "a wait ends after kMaxWaitMs");
    check(g.timeouts() == timeouts_before + 1, "the timeout is counted");

    // no limit (0) never gives up by itself; only release_until_resume() ends the wait.
    g.arm(10, 0);
    g.set_max_wait_ms(0);
    g.before_write(50);   // backlog 50 > 10
    {
        std::atomic<bool> returned(false), keep(true);
        const int64_t to0 = g.timeouts();
        std::thread writer([&] { g.before_write(1); returned.store(true); });
        std::thread fresh([&] { while (keep.load()) { g.set_applied(0); std::this_thread::sleep_for(std::chrono::milliseconds(50)); } });
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        check(!returned.load(), "no limit: still waiting after 700 ms (longer than kMaxWaitMs)");
        g.release_until_resume();
        writer.join();
        keep.store(false);
        fresh.join();
        check(returned.load() && g.timeouts() == to0, "no limit: release_until_resume ends the wait, no timeout counted");
    }
    // Released: a write goes through at once and no wait is counted; after resume() it holds again.
    {
        const int64_t w0 = g.waits();
        t0 = Clock::now();
        g.before_write(1);
        check(ms_since(t0) < 50.0 && g.waits() == w0, "released: a write returns at once, no wait counted");
        g.resume();
        check(!g.released(), "resume clears released");
        g.set_max_wait_ms(100);
        g.arm(10, 0);
        g.before_write(50);
        const int64_t to1 = g.timeouts();
        t0 = Clock::now();
        g.before_write(1);
        took = ms_since(t0);
        check(took >= 80.0 && took < 400.0, "limit 100 ms: the wait ends after about 100 ms");
        check(g.timeouts() == to1 + 1, "limit 100 ms: the timeout is counted");
        g.release_until_resume();
        const int64_t w1 = g.waits();
        t0 = Clock::now();
        g.before_write(1);
        check(ms_since(t0) < 50.0 && g.waits() == w1, "after release_until_resume a write returns at once");
        g.resume();
        t0 = Clock::now();
        g.before_write(1);
        check(ms_since(t0) >= 80.0, "after resume() the gate holds again");
    }
    // no limit, and the companion falls silent (it died: no status messages at all). The 1 s silence safety (kStaleMs)
    // ends the wait; it is counted as a wait, not as a timeout.
    {
        g.set_max_wait_ms(0);
        g.arm(10, 0);          // the last status is "now"; none follows
        g.before_write(50);    // backlog 50 > 10
        const int64_t w0 = g.waits(), to0 = g.timeouts();
        t0 = Clock::now();
        g.before_write(1);
        took = ms_since(t0);
        check(took >= 900.0 && took < 1600.0, "no limit, companion silent: the wait ends after about 1 s");
        check(g.waits() == w0 + 1 && g.timeouts() == to0, "no limit, companion silent: counted as a wait, not a timeout");
    }
    g.set_max_wait_ms(SendGate::kMaxWaitMs);
    g.resume();

    // the 3-argument arm. base = the companion's finished figure, applied = its handled figure (late messages not
    // subtracted from base). The backlog right after the arm is base - applied; it never goes below the true in-flight count.
    g.disarm();
    g.arm(0, 2000, 1900);   // 100 late messages wait in the companion
    check(g.backlog() == 100, "3-argument arm: backlog = late messages right after the arm");
    g.before_write(30);
    check(g.backlog() == 130, "3-argument arm: new writes add to the late pile");
    g.set_applied(1960);
    check(g.backlog() == 70, "3-argument arm: the pile plays down (40 late + 30 new)");
    g.set_applied(2000);
    check(g.backlog() == 30, "3-argument arm: pile played, only the 30 new messages count");
    g.set_applied(2030);
    check(g.backlog() == 0, "3-argument arm: everything played, backlog 0, never negative");
    g.set_applied(2100);
    check(g.backlog() == 0, "3-argument arm: never negative");
    g.arm(0, 1000, 1500);   // a base below the applied figure is raised to it
    check(g.backlog() == 0, "3-argument arm: base below applied counts as no late messages");
    g.arm(0, 700, 700);
    check(g.backlog() == 0, "3-argument arm: base == applied equals the 2-argument arm");

    // Disarm: counting continues, nothing waits, the backlog reads 0.
    g.disarm();
    check(g.backlog() == 0, "disarmed: no backlog");
    t0 = Clock::now();
    g.before_write(5000);
    check(ms_since(t0) < 50.0, "disarmed: no wait");

    std::printf("send_gate_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
