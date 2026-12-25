#include "lockstep_scheduler.h"

#include "midibn/user_messages.h"

#include <algorithm>
#include <chrono>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

namespace midibn {
namespace harness {

namespace {

// The ThreadRecord of the calling thread when it was started by the scheduler.
thread_local void* t_record = nullptr;

typedef std::chrono::steady_clock RealClock;

// Processor time (user + kernel, microseconds) a thread has used so far; -1 when it cannot be read. `handle` is a
// Windows thread handle (THREAD_QUERY_INFORMATION) or a pthread_t.
int64_t cpu_time_of(uintptr_t handle)
{
    if (handle == 0) return -1;
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(reinterpret_cast<HANDLE>(handle), &created, &exited, &kernel, &user)) return -1;
    ULARGE_INTEGER k, u;
    k.LowPart = kernel.dwLowDateTime; k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
    return static_cast<int64_t>((k.QuadPart + u.QuadPart) / 10);   // 100 ns units
#else
    clockid_t clock;
    if (pthread_getcpuclockid((pthread_t)handle, &clock) != 0) return -1;
    timespec ts;
    if (clock_gettime(clock, &ts) != 0) return -1;
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
#endif
}

// A handle for cpu_time_of() that stays valid for the calling thread (Windows: GetCurrentThread() is only a
// pseudo-handle for the caller, so it is duplicated). 0 when not available.
uintptr_t current_thread_cpu_handle()
{
#ifdef _WIN32
    HANDLE real = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &real, THREAD_QUERY_INFORMATION,
            FALSE, 0)) return 0;
    return reinterpret_cast<uintptr_t>(real);
#else
    return (uintptr_t)pthread_self();
#endif
}

void close_cpu_handle(uintptr_t handle)
{
#ifdef _WIN32
    if (handle != 0) CloseHandle(reinterpret_cast<HANDLE>(handle));
#else
    (void)handle;
#endif
}

int64_t saturating_add(int64_t a, int64_t b)
{
    return a > INT64_MAX - b ? INT64_MAX : a + b;
}

void append_number(std::string& text, int64_t value)
{
    char buffer[24];
    int n = 0;
    bool negative = value < 0;
    uint64_t v = negative ? (~static_cast<uint64_t>(value) + 1) : static_cast<uint64_t>(value);
    do {
        buffer[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v != 0);
    if (negative) text.push_back('-');
    while (n > 0) text.push_back(buffer[--n]);
}

engine::EngineError timeout_error(const std::string& protocolText)
{
    return engine::EngineError::make("TimeoutException", "LockStepScheduler: " + protocolText);
}

} // namespace

// ---------------------------------------------------------------- clock

class LockStepClock : public platform::Clock {
public:
    explicit LockStepClock(LockStepScheduler& owner) : owner_(owner) {}
    // v1 Stopwatch.GetTimestamp: the virtual clock, with the livelock guard.
    int64_t now_ticks() const override
    {
        int64_t now = owner_.now();
        owner_.clock_read(now);
        return now;
    }
    int64_t frequency() const override { return 1000000; }

private:
    LockStepScheduler& owner_;
};

// ---------------------------------------------------------------- events

// The shadow EventWaitHandle of EventWaitHandleShadow.cs: the state is an
// ordinary flag (guarded by the scheduler's gate); only the two blocking waits
// are routed to the scheduler.
class LockStepEvent : public platform::WakeEvent {
public:
    LockStepEvent(LockStepScheduler& owner, bool initiallySet, bool autoReset)
        : owner_(owner), set_(initiallySet), auto_reset_(autoReset) {}

    void set() override
    {
        {
            std::lock_guard<std::mutex> lock(owner_.gate_);
            set_ = true;
        }
        owner_.notify();
    }
    void reset() override
    {
        std::lock_guard<std::mutex> lock(owner_.gate_);
        set_ = false;
    }
    bool poll() override
    {
        std::lock_guard<std::mutex> lock(owner_.gate_);
        return poll_locked();
    }
    bool wait(int32_t timeoutMilliseconds) override
    {
        if (timeoutMilliseconds < -1) throw engine::EngineError::make("ArgumentOutOfRangeException", "millisecondsTimeout");
        if (timeoutMilliseconds == 0) return poll();
        if (owner_.is_worker_thread()) return owner_.wait_from_worker(*this, timeoutMilliseconds);
        if (timeoutMilliseconds < 0)
            throw engine::EngineError::make("InvalidOperationException",
                "Untimed EventWaitHandle wait on a non-worker thread would block the lock-step schedule.");
        return owner_.wait_from_control(*this, timeoutMilliseconds);
    }

    // PollSignaled (consumes the signal of an auto-reset event).
    bool poll_locked()
    {
        bool was = set_;
        if (was && auto_reset_) set_ = false;
        return was;
    }
    bool is_set_locked() const { return set_; }
    bool auto_reset() const { return auto_reset_; }
    void consume_locked() { if (auto_reset_) set_ = false; }

private:
    LockStepScheduler& owner_;
    bool set_;
    bool auto_reset_;
};

// ---------------------------------------------------------------- waiter

// HighResolutionWaiter of VirtualClockShims.cs. Construction (registering the
// worker, and the start gate) happens in create_waiter.
class LockStepWaiter : public platform::Waiter {
public:
    LockStepWaiter(LockStepScheduler& owner, LockStepEvent& wake) : owner_(owner), wake_(wake) {}
    ~LockStepWaiter() override { owner_.worker_waiter_disposed(); }

    platform::WaitResult wait(int64_t microseconds, platform::PlatformError& error) override
    {
        if (microseconds <= 0) return platform::WaitResult::Elapsed;
        if (wake_.poll()) return platform::WaitResult::Woken;
        // Keep v1's overflow behaviour for absurd waits (checked coarse*10).
        int64_t coarse = microseconds - 200;
        if (coarse > 0 && coarse > INT64_MAX / 10) {
            error.type = "OverflowException";
            error.message = messages::wait_too_long();
            return platform::WaitResult::Failed;
        }
        try {
            return owner_.park(&wake_, microseconds, "PARK") ? platform::WaitResult::Elapsed : platform::WaitResult::Woken;
        }
        catch (const engine::EngineError& failure) {
            error.type = failure.type;
            error.message = failure.message;
            return platform::WaitResult::Failed;
        }
    }

    // v1's SpinWait shim: each spin is one virtual microsecond.
    void spin_once() override
    {
        owner_.spin_count.fetch_add(1);
        owner_.advance(1);
        owner_.check_spin_run();
    }

private:
    LockStepScheduler& owner_;
    LockStepEvent& wake_;
};

// ---------------------------------------------------------------- thread

class LockStepThread : public platform::Thread {
public:
    LockStepThread(LockStepScheduler& owner, std::shared_ptr<LockStepScheduler::ThreadRecord> record)
        : owner_(owner), record_(std::move(record)) {}

    void join() override
    {
        wait_until_ended();
    }
    bool join(int32_t timeoutMilliseconds) override
    {
        // Thread.Join(ms) with a timeout is a real-time wait, as in the spike. (An untimed join, or -1, waits for the
        // thread as long as it makes progress.)
        if (timeoutMilliseconds < 0) return wait_until_ended();
        std::unique_lock<std::mutex> lock(owner_.gate_);
        return owner_.cv_.wait_for(lock, std::chrono::milliseconds(timeoutMilliseconds),
            [&] { return !record_->alive.load(); });
    }
    bool is_alive() const override { return record_->alive.load(); }
    bool is_current() const override { return t_record == record_.get(); }
    void detach() override
    {
        std::lock_guard<std::mutex> lock(owner_.gate_);
        record_->detached = true;
    }

private:
    // True when the thread ended; false when it made no progress for the whole hang limit.
    bool wait_until_ended()
    {
        LockStepScheduler::StallWatch watch;
        std::unique_lock<std::mutex> lock(owner_.gate_);
        while (record_->alive.load()) {
            if (owner_.stalled(watch, LockStepScheduler::Watched::Worker)) return false;
            owner_.cv_.wait_for(lock, std::chrono::milliseconds(2));
        }
        return true;
    }

    LockStepScheduler& owner_;
    std::shared_ptr<LockStepScheduler::ThreadRecord> record_;
};

// ---------------------------------------------------------------- scheduler

LockStepScheduler::LockStepScheduler(int hangMilliseconds)
    : hang_ms_(hangMilliseconds), clock_(new LockStepClock(*this))
{
    cpu_cap_ms_ = static_cast<int64_t>(120000.0 * speed_factor());
}

void LockStepScheduler::notify()
{
    cv_.notify_all();
}

void LockStepScheduler::wait_slice(std::unique_lock<std::mutex>& lock, int milliseconds)
{
    cv_.wait_for(lock, std::chrono::milliseconds(milliseconds));
}

int64_t LockStepScheduler::thread_cpu_microseconds(Watched who)
{
    if (who == Watched::Harness) return cpu_time_of(harness_thread_);
    ThreadRecord* record = latest_thread_.load();
    if (record == nullptr || !record->alive.load()) return -1;
#ifdef MIDIBN_WIN98_BUILD
    return cpu_time_of((uintptr_t)pthread_gethandle(record->thread.native_handle()));   // winpthreads: native_handle() is a pthread_t, not a HANDLE
#else
    return cpu_time_of((uintptr_t)record->thread.native_handle());
#endif   // a HANDLE (pointer) on Windows, a pthread_t on Linux
}

int LockStepScheduler::stalled(StallWatch& watch, Watched who)
{
    std::chrono::steady_clock::time_point now = RealClock::now();
    uint64_t progress = progress_.load(std::memory_order_relaxed);
    int64_t cpu = thread_cpu_microseconds(who);
    bool moved = !watch.started || progress != watch.seen || (cpu >= 0 && cpu != watch.cpu_seen);
    if (!watch.started) watch.cpu_begin = cpu;
    if (moved) {
        watch.started = true;
        watch.seen = progress;
        watch.cpu_seen = cpu;
        watch.since = now;
    }
    int64_t stallMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - watch.since).count();
    int64_t waitMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - watch.begun).count();
    if (stallMs > longest_stall_ms.load(std::memory_order_relaxed)) longest_stall_ms.store(stallMs, std::memory_order_relaxed);
    if (waitMs > longest_wait_ms.load(std::memory_order_relaxed)) longest_wait_ms.store(waitMs, std::memory_order_relaxed);
    if (stallMs > hang_ms_) return 1;
    if (cpu >= 0 && watch.cpu_begin >= 0 && (cpu - watch.cpu_begin) / 1000 > cpu_cap_ms_) return 2;
    return 0;
}

// How many times slower than the development PC (a 2020s desktop) this PC runs a fixed mix of 64-bit integer and
// floating-point work, measured once. A Pentium 75 to 300 MHz PC gives a factor of tens to hundreds.
double LockStepScheduler::speed_factor()
{
    static const double factor = [] {
        const double referenceMilliseconds = 14.0;   // measured on the development PC (x64 and IA32 builds alike)
        double best = 1e18;
        for (int round = 0; round < 3; round++) {
            RealClock::time_point started = RealClock::now();
            uint64_t a = 88172645463325252ULL;
            double d = 1.0;
            for (int i = 0; i < 3000000; i++) {
                a ^= a << 13; a ^= a >> 7; a ^= a << 17;
                d = d * 1.0000001 + static_cast<double>(a % 1000) * 1e-9;
                if ((i & 1023) == 0) a = a / 3 + static_cast<uint64_t>(i);
            }
            volatile uint64_t sink = a + static_cast<uint64_t>(d);
            (void)sink;
            double ms = std::chrono::duration<double, std::milli>(RealClock::now() - started).count();
            best = std::min(best, ms);
        }
        return std::max(1.0, best / referenceMilliseconds);
    }();
    return factor;
}

// A worker that spins (one virtual microsecond per spin) forever would count as progress; a legitimate spin phase is
// about 200 virtual microseconds.
void LockStepScheduler::check_spin_run()
{
    if (++spin_run_ < kMaximumConsecutiveSpins) return;
    spin_run_ = 0;
    raise_timeout("worker spun " + std::to_string(kMaximumConsecutiveSpins) + " times without parking (busy-spin livelock)");
}

LockStepScheduler::~LockStepScheduler()
{
    abort_and_join();
    close_cpu_handle(harness_thread_);
}

void LockStepScheduler::abort_and_join()
{
    abort();
    std::vector<std::shared_ptr<ThreadRecord>> threads;
    {
        std::lock_guard<std::mutex> lock(gate_);
        threads = threads_;
    }
    for (std::shared_ptr<ThreadRecord>& record : threads) {
        if (!record->thread.joinable()) continue;
        // The last owner may be an engine core released on its own worker
        // thread: that thread cannot join itself.
        if (t_record == record.get()) record->thread.detach();
        else record->thread.join();
    }
}

void LockStepScheduler::abort()
{
    {
        std::lock_guard<std::mutex> lock(gate_);
        aborted_ = true;
    }
    notify();
}

platform::Clock& LockStepScheduler::clock()
{
    return *clock_;
}

std::unique_ptr<platform::WakeEvent> LockStepScheduler::create_wake_event(platform::WakeEventRole, bool initiallySet,
    bool autoReset)
{
    return std::unique_ptr<platform::WakeEvent>(new LockStepEvent(*this, initiallySet, autoReset));
}

std::unique_ptr<platform::Waiter> LockStepScheduler::create_waiter(platform::WakeEvent& wake, platform::PlatformError& error)
{
    if (!register_worker(error)) return nullptr;
    return std::unique_ptr<platform::Waiter>(new LockStepWaiter(*this, static_cast<LockStepEvent&>(wake)));
}

std::unique_ptr<platform::Thread> LockStepScheduler::start_thread(std::function<void()> body, platform::ThreadPriority,
    const char*, platform::PlatformError&)
{
    std::shared_ptr<ThreadRecord> record = std::make_shared<ThreadRecord>();
    {
        std::lock_guard<std::mutex> lock(gate_);
        threads_.push_back(record);
    }
    record->thread = std::thread([this, record, body]() mutable {
        t_record = record.get();
        try { body(); }
        catch (...) {}
        // The body owns the engine core: destroy it on this thread, then end.
        body = std::function<void()>();
        {
            std::lock_guard<std::mutex> lock(gate_);
            record->alive.store(false);
        }
        notify();
    });
    latest_thread_.store(record.get());
    return std::unique_ptr<platform::Thread>(new LockStepThread(*this, record));
}

bool LockStepScheduler::is_worker_thread() const
{
    void* current = t_record;
    return current != nullptr && current == static_cast<void*>(worker_.load());
}

void LockStepScheduler::trace_line(const char* kind, int64_t t, bool hasUntil, int64_t until, bool untilNone)
{
    trace_ += kind;
    trace_ += " t=";
    append_number(trace_, t);
    if (hasUntil) {
        trace_ += " until=";
        if (untilNone) trace_ += "none";
        else append_number(trace_, until);
    }
    trace_.push_back('\n');
}

void LockStepScheduler::raise_timeout(const std::string& text)
{
    {
        std::lock_guard<std::mutex> lock(gate_);
        protocol_error = text;
    }
    throw timeout_error(text);
}

void LockStepScheduler::raise_hang_locked(const std::string& text)
{
    parked_ = false;
    protocol_error = text;
    throw timeout_error(text);
}

// ---- worker side ---------------------------------------------------------

// Start gate and worker registration (the HighResolutionWaiter constructor in
// the spike). A harness command that creates a worker and then keeps running
// engine code must not overlap that worker: while a command is active a newly
// started worker waits here, before it has done anything.
bool LockStepScheduler::register_worker(platform::PlatformError& error)
{
    StallWatch watch;
    std::unique_lock<std::mutex> lock(gate_);
    while (command_active_ && !aborted_) {
        if (stalled(watch, Watched::Harness)) {
            protocol_error = "new worker held for " + std::to_string(hang_ms_) + " ms without progress while a command was active";
            error.type = "TimeoutException";
            error.message = "LockStepScheduler: " + protocol_error;
            return false;
        }
        cv_.wait_for(lock, std::chrono::milliseconds(5));
    }
    if (aborted_) {
        error.type = "TimeoutException";
        error.message = "LockStepScheduler: aborted";
        return false;
    }
    worker_ = static_cast<ThreadRecord*>(t_record);
    note_progress();
    worker_generation_++;
    trace_ += "WORKER-START gen=";
    append_number(trace_, worker_generation_);
    trace_ += " t=";
    append_number(trace_, now());
    trace_.push_back('\n');
    notify();
    return true;
}

void LockStepScheduler::begin_command()
{
    // The harness thread runs every command; its processor time shows that a command (a seek, a start) is working.
    if (harness_thread_ == 0) harness_thread_ = current_thread_cpu_handle();
    std::lock_guard<std::mutex> lock(gate_);
    command_active_ = true;
}

void LockStepScheduler::end_command()
{
    {
        std::lock_guard<std::mutex> lock(gate_);
        command_active_ = false;
    }
    notify();
}

// Clock-polling livelock guard (spike: LockStepScheduler.ClockRead). A worker
// that reads the virtual clock over and over while the virtual time cannot
// move is failed with a TimeoutException after MaximumIdleReads reads at one
// virtual time, instead of hanging.
void LockStepScheduler::clock_read(int64_t now)
{
    note_progress();
    void* current = t_record;
    if (current == nullptr || current != static_cast<void*>(worker_.load())) return;
    if (now != idle_read_time_) { idle_read_time_ = now; idle_reads_ = 0; return; }
    if (++idle_reads_ < kMaximumIdleReads) return;
    idle_reads_ = 0;
    raise_timeout("worker polled the clock " + std::to_string(kMaximumIdleReads) + " times at virtual time " +
        std::to_string(now) + " (busy-poll livelock)");
}

void LockStepScheduler::worker_waiter_disposed()
{
    std::lock_guard<std::mutex> lock(gate_);
    trace_line("WORKER-WAITER-DISPOSE", now(), false, 0, false);
}

// Second rendezvous kind: after each completed output send, if a scripted
// command is due, the worker yields with deadline = now so the harness can
// apply the command "during" the worker's dispatch run. The yield is released
// by the engine's wake generation (SignalWake increments it before Set).
// Yields only while the engine is Playing: Stop/Pause/Seek set Stopped before
// SignalWake and then Join, so a worker draining after them must not block.
void LockStepScheduler::send_boundary()
{
    note_progress();
    if (!is_worker_thread()) return;
    if (now() < next_command_time.load()) return;
    if (!engine_wake_generation || !engine_playing || !engine_playing()) return;
    send_yields++;
    park(nullptr, 0, "YIELD");
}

// Returns true when the wait ran its course (v1 WaitMicroseconds returning true).
bool LockStepScheduler::park(LockStepEvent* wake, int64_t microseconds, const char* kind)
{
    int outcome = park_core(wake, microseconds, kind);
    if (outcome == 1) return false;
    return wake == nullptr || !wake->poll();
}

// Worker side of the shadow EventWaitHandle: v1's blocking wait on an event.
// Untimed (milliseconds < 0) is a park with no deadline that only Set
// releases. Returns true when the event was signalled.
bool LockStepScheduler::wait_from_worker(LockStepEvent& handle, int32_t milliseconds)
{
    if (handle.poll()) return true;
    bool untimed = milliseconds < 0;
    int64_t micro = untimed ? INT64_MAX : static_cast<int64_t>(milliseconds) * 1000;
    event_waits++;
    return park_core(&handle, micro, untimed ? "WAIT" : "WAITT") == 1;
}

// Returns 1 when released by the wake handle, 0 when released by the harness
// (the go signal) at the deadline.
int LockStepScheduler::park_core(LockStepEvent* wake, int64_t microseconds, const char* kind)
{
    int64_t now = this->now();
    idle_read_time_ = -1;
    spin_run_ = 0;
    note_progress();
    int64_t deadline = now > INT64_MAX - microseconds ? INT64_MAX : now + microseconds;
    int32_t generation = engine_wake_generation ? engine_wake_generation() : 0;
    std::unique_lock<std::mutex> lock(gate_);
    parked_ = true;
    park_deadline_ = deadline;
    park_generation_ = generation;
    park_seq_++;
    parks++;
    trace_line(kind, now, true, deadline, microseconds == INT64_MAX);
    notify();

    bool woken = false;
    StallWatch watch;
    for (;;) {
        if (go_) { go_ = false; woken = false; break; }           // WaitAny: _go first
        if (wake != nullptr) {
            if (wake->is_set_locked()) { wake->consume_locked(); woken = true; break; }
        }
        else if (engine_wake_generation() != generation) { woken = true; break; }
        if (aborted_) raise_hang_locked("aborted");
        // While the harness works (a command such as a seek or a start takes seconds on a slow PC) the park does not
        // time out; the harness must show progress (scheduler calls or processor time) within the limit.
        if (stalled(watch, Watched::Harness))
            raise_hang_locked("worker parked for " + std::to_string(hang_ms_) + " ms real time while the harness made no progress");
        wait_slice(lock, 1);
    }
    parked_ = false;
    notify();
    if (woken) {
        wake_resumes++;
        trace_line("RESUME-WAKE", this->now(), false, 0, false);
        if (go_) { go_ = false; protocol_error = "go and wake were both pending"; }
        return 1;
    }
    go_resumes++;
    trace_line("RESUME-GO", this->now(), false, 0, false);
    return 0;
}

// ---- harness side --------------------------------------------------------

int LockStepScheduler::worker_generation()
{
    std::lock_guard<std::mutex> lock(gate_);
    return worker_generation_;
}

int64_t LockStepScheduler::park_seq()
{
    std::lock_guard<std::mutex> lock(gate_);
    return park_seq_;
}

void LockStepScheduler::wait_for_worker_generation(int generation)
{
    StallWatch watch;
    std::unique_lock<std::mutex> lock(gate_);
    while (!(worker_generation_ >= generation || aborted_)) {
        if (stalled(watch, Watched::Worker)) {
            protocol_error = "worker never started";
            throw timeout_error("worker never started");
        }
        cv_.wait_for(lock, std::chrono::milliseconds(2));
    }
}

bool LockStepScheduler::wait_quiescent(int64_t seenSeq, int64_t& deadline, int64_t& parkSeqOut)
{
    StallWatch watch;
    std::unique_lock<std::mutex> lock(gate_);
    for (;;) {
        if (parked_ && park_seq_ > seenSeq) {
            deadline = park_deadline_;
            parkSeqOut = park_seq_;
            return true;
        }
        ThreadRecord* worker = worker_.load();
        if (worker == nullptr || !worker->alive.load()) break;
        if (aborted_) throw timeout_error("aborted");
        if (int stall = stalled(watch, Watched::Worker)) {
            const std::string text = stall == 2
                ? "worker used " + std::to_string(cpu_cap_ms_ / 1000) + " s of processor time without parking or exiting (runaway)"
                : std::string("worker neither parked nor exited (hang)");
            protocol_error = text;
            throw timeout_error(text);
        }
        wait_slice(lock, 2);
    }
    deadline = 0;
    parkSeqOut = park_seq_;
    return false;
}

// After a harness command ran while the worker was parked at parkSeq: did the
// command release the worker (SignalWake moved the wake generation) or has the
// worker left that park / exited?
bool LockStepScheduler::command_released_worker(int64_t parkSeqValue, int32_t wakeGenerationBefore)
{
    if (engine_wake_generation() != wakeGenerationBefore) return true;
    std::lock_guard<std::mutex> lock(gate_);
    return !(parked_ && park_seq_ == parkSeqValue);
}

// Control-thread side of the shadow EventWaitHandle: a wait with a timeout in
// virtual milliseconds (v1: _pauseAcknowledged.WaitOne in Pause, called from
// inside a harness command). The control thread does not block the schedule;
// it lends the token to the worker:
//  - the worker still leaving a park that the command's wake signal releases,
//    or running toward its next park: wait for it (real time only);
//  - the worker parked for good with the handle still clear: if that park's
//    deadline is within the control deadline, advance virtual time to it and
//    release the worker; otherwise virtual time moves to the control deadline
//    and the wait times out;
//  - the handle set, at any point: return true.
bool LockStepScheduler::wait_from_control(LockStepEvent& handle, int32_t milliseconds)
{
    int64_t controlDeadline = milliseconds < 0 ? INT64_MAX : saturating_add(now(), static_cast<int64_t>(milliseconds) * 1000);
    StallWatch watch;
    control_waits++;
    int64_t releasedSeq = -1;
    for (;;) {
        bool parked, alive;
        int64_t deadline, seq;
        int32_t generation;
        {
            std::lock_guard<std::mutex> lock(gate_);
            parked = parked_;
            deadline = park_deadline_;
            seq = park_seq_;
            generation = park_generation_;
            ThreadRecord* w = worker_.load();
            alive = w != nullptr && w->alive.load();
        }
        bool stuck = parked && seq != releasedSeq &&
            (seq > command_seen_seq.load() || engine_wake_generation() == generation);
        if (stuck) {
            if (handle.poll()) return true;
            if (controlDeadline == INT64_MAX && deadline == INT64_MAX)
                throw engine::EngineError::make("InvalidOperationException",
                    "LockStepScheduler: control wait and worker park both have no deadline");
            if (deadline != INT64_MAX && deadline <= controlDeadline) {
                note("CONTROL-WAIT-RELEASE t=" + std::to_string(now()) + " until=" + std::to_string(deadline));
                command_seen_seq.store(seq);
                releasedSeq = seq;
                release_to_deadline(deadline);
                watch = StallWatch();
                continue;
            }
            return control_timeout(controlDeadline);
        }
        if (!parked && !alive) {
            if (handle.poll()) return true;
            return control_timeout(controlDeadline);
        }
        if (handle.poll()) return true;
        if (aborted_) throw timeout_error("aborted");
        if (stalled(watch, Watched::Worker)) {
            raise_timeout("control wait: worker neither signalled nor parked within " + std::to_string(hang_ms_) +
                " ms real time without progress");
        }
        std::unique_lock<std::mutex> lock(gate_);
        wait_slice(lock, 1);
    }
}

bool LockStepScheduler::control_timeout(int64_t controlDeadline)
{
    if (controlDeadline != INT64_MAX && now() < controlDeadline) set_time(controlDeadline);
    control_timeouts++;
    note("CONTROL-WAIT-TIMEOUT t=" + std::to_string(now()));
    return false;
}

void LockStepScheduler::release_to_deadline(int64_t deadline)
{
    if (now() < deadline) set_time(deadline);
    {
        std::lock_guard<std::mutex> lock(gate_);
        go_ = true;
    }
    notify();
}

void LockStepScheduler::note(const std::string& line)
{
    std::lock_guard<std::mutex> lock(gate_);
    trace_ += line;
    trace_.push_back('\n');
}

} // namespace harness
} // namespace midibn
