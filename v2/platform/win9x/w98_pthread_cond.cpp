// Windows 98 port only (never part of the main build): a replacement for the toolchain thread library's condition
// variable (winpthreads v11.0.1, src/cond.c), which std::condition_variable uses.
//
// Why: winpthreads' pthread_cond_wait / pthread_cond_timedwait / pthread_cond_destroy call TryEnterCriticalSection and,
// while it answers "no", yield and try again for ever (cond.c lines 270, 439, 503). On Windows 95/98/Me that kernel32
// export is an empty placeholder that always answers "no", so every such wait would hang (the probable cause of the
// trial-3 freeze on 3 MB songs). A blocking stand-in for TryEnterCriticalSection is no cure: the library takes its two
// internal locks in opposite orders in wait and signal and relies on the "try" to avoid a deadlock.
//
// How it replaces the library code: this file defines EVERY global symbol of winpthreads' cond.o (the list was taken with
// `i586-w64-mingw32-nm --defined-only libwinpthread.a` on 2026-11-19: the 13 pthread_cond* / pthread_condattr* functions,
// plus __pthread_clock_nanosleep, do_sema_b_wait_intern, cond_print, cond_print_set). An object given on the link line
// wins, and because nothing is left that only cond.o defines, the linker never loads cond.o (check C3: the link map
// must not list libwinpthread_la-cond.o). If a later toolchain adds a symbol to cond.o, the link fails with a duplicate
// symbol: add it here; never take this file out of the link.
//
// Design (main session decision of 2026-11-19, replacing the blueprint's one-semaphore design, which lost wake-ups: a
// thread that started waiting after a signal could take the token meant for the signalled thread):
// - Every waiting thread has its own auto-reset event and its own list entry (on its stack). The events come from a small
//   global pool and go back to it after the wait, always in the "not set" state, so no handle is ever leaked and no event
//   is made per wait once the pool has warmed up. The pool keeps at most kPoolMax spare events; beyond that they are closed.
// - The condition variable keeps its waiters in a first-in, first-out list. Every list change happens under the
//   variable's lock. signal takes the oldest waiter off the list and sets its event; broadcast does so for every waiter.
// - Who decides a waiter's fate: each list entry has a "claimed" flag changed only with InterlockedExchange. The signaller
//   (under the lock) claims an entry before it takes it off the list and sets its event. A waiter whose wait times out
//   claims its own entry: if it wins, it is still listed, takes the lock and removes itself (a real time-out); if it loses,
//   a signaller already took it off the list and set (or is just setting) its event, so it consumes that event with an
//   endless wait (which returns at once) and reports a wake, not a time-out. A waiter that was woken or lost the claim
//   never touches the condition variable again, so C++'s rule holds that a condition variable may be destroyed as soon as
//   every waiter has been notified, even before those waiters have returned.
// - A signaller that loses a claim (that waiter is timing out at this moment and will remove itself) skips that entry and
//   wakes the next one, so a signal is never spent on a thread that is leaving anyway.
// - The static initialiser value (PTHREAD_COND_INITIALIZER, which libstdc++ uses) is replaced by a real object on first
//   use under one global critical section made by a priority-102 constructor.
// - Timed waits take the absolute CLOCK_REALTIME time, converted with GetSystemTimeAsFileTime; never negative; one wait is
//   capped at 0x7FFFFFFE ms (a capped wait that ends is reported as a wake-up, because the deadline is not reached).
// - Extra wake-ups are allowed (every user in the core waits with a predicate or re-checks its condition).
// - destroy while threads still wait is undefined in POSIX: here it answers EBUSY and frees nothing (no crash; the small
//   object is then left alone for ever).
// Uses only functions Windows 95 has (CreateEventA, SetEvent, WaitForSingleObject, InterlockedExchange, critical
// sections, GetSystemTimeAsFileTime, Sleep).
#include <windows.h>

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

namespace {

struct Waiter {
    HANDLE event;            // auto-reset, "not set" when the entry is made
    volatile LONG claimed;   // 0 = still listed and nobody decided; 1 = a signaller or the waiter itself decided
    Waiter* prev;
    Waiter* next;
};

struct W98Cond {
    CRITICAL_SECTION lock;   // guards head / tail and every entry's prev / next
    Waiter* head;            // oldest waiter
    Waiter* tail;            // newest waiter
};

CRITICAL_SECTION g_static_init_lock;   // guards replacing PTHREAD_COND_INITIALIZER by a real object
CRITICAL_SECTION g_pool_lock;          // guards the spare-event pool

const int kPoolMax = 64;
HANDLE g_pool[kPoolMax];
int g_pool_count = 0;

__attribute__((constructor(102))) void w98_cond_module_init()
{
    InitializeCriticalSection(&g_static_init_lock);
    InitializeCriticalSection(&g_pool_lock);
}

HANDLE take_event()
{
    HANDLE e = nullptr;
    EnterCriticalSection(&g_pool_lock);
    if (g_pool_count > 0) e = g_pool[--g_pool_count];
    LeaveCriticalSection(&g_pool_lock);
    if (e == nullptr) e = CreateEventA(nullptr, FALSE, FALSE, nullptr);   // auto-reset, not set
    return e;
}

// The event must be in the "not set" state (every path below guarantees that).
void give_back_event(HANDLE e)
{
    bool kept = false;
    EnterCriticalSection(&g_pool_lock);
    if (g_pool_count < kPoolMax) {
        g_pool[g_pool_count++] = e;
        kept = true;
    }
    LeaveCriticalSection(&g_pool_lock);
    if (!kept) CloseHandle(e);
}

W98Cond* make_cond()
{
    W98Cond* c = static_cast<W98Cond*>(calloc(1, sizeof(W98Cond)));
    if (c == nullptr) return nullptr;
    InitializeCriticalSection(&c->lock);
    c->head = nullptr;
    c->tail = nullptr;
    return c;
}

// Returns the object behind *cv, making it first if *cv still holds the static initialiser value. Sets *error.
W98Cond* get_cond(pthread_cond_t* cv, int* error)
{
    *error = 0;
    if (cv == nullptr || *cv == 0) {
        *error = EINVAL;
        return nullptr;
    }
    if (*cv != PTHREAD_COND_INITIALIZER) return reinterpret_cast<W98Cond*>(*cv);
    EnterCriticalSection(&g_static_init_lock);
    if (*cv == PTHREAD_COND_INITIALIZER) {
        W98Cond* made = make_cond();
        if (made == nullptr) *error = ENOMEM;
        else *cv = reinterpret_cast<pthread_cond_t>(made);
    }
    LeaveCriticalSection(&g_static_init_lock);
    if (*error != 0) return nullptr;
    return reinterpret_cast<W98Cond*>(*cv);
}

// List helpers: call with c->lock held.
void append(W98Cond* c, Waiter* w)
{
    w->next = nullptr;
    w->prev = c->tail;
    if (c->tail != nullptr) c->tail->next = w;
    else c->head = w;
    c->tail = w;
}

void unlink(W98Cond* c, Waiter* w)
{
    if (w->prev != nullptr) w->prev->next = w->next;
    else c->head = w->next;
    if (w->next != nullptr) w->next->prev = w->prev;
    else c->tail = w->prev;
    w->prev = nullptr;
    w->next = nullptr;
}

// Wakes the oldest waiter (all == false) or every waiter (all == true). Call with c->lock held. An entry whose waiter has
// claimed itself (it is timing out right now) is left in the list; that waiter removes it under the lock.
void wake(W98Cond* c, bool all)
{
    Waiter* w = c->head;
    while (w != nullptr) {
        Waiter* next = w->next;   // read before the event is set: after that the entry may be gone (it lives on its waiter's stack)
        if (InterlockedExchange(&w->claimed, 1) == 0) {
            unlink(c, w);
            HANDLE e = w->event;
            SetEvent(e);
            if (!all) return;
        }
        w = next;
    }
}

// Ends a wait that did not end by its event (time-out, failed wait, or the caller's mutex could not be released).
// Returns true if this thread was still listed (it removed itself: a real time-out), false if a signaller took it
// (its event is or will be set; it has been consumed here).
bool leave_list(W98Cond* c, Waiter* w)
{
    if (InterlockedExchange(&w->claimed, 1) == 0) {
        EnterCriticalSection(&c->lock);
        unlink(c, w);
        LeaveCriticalSection(&c->lock);
        return true;
    }
    // A signaller claimed this entry: it has taken it off the list and sets the event (under its lock, right after the
    // claim). Consume the event so that it goes back to the pool "not set". Never touches c.
    WaitForSingleObject(w->event, INFINITE);
    return false;
}

// The common wait. timeout_ms = INFINITE for pthread_cond_wait. capped = the caller cut a longer wait down to the
// maximum: a time-out then is reported as an ordinary (extra) wake-up, because the caller's deadline is not reached.
int wait_on(pthread_cond_t* cv, pthread_mutex_t* mutex, DWORD timeout_ms, bool capped)
{
    int error = 0;
    W98Cond* c = get_cond(cv, &error);
    if (c == nullptr) return error;
    if (mutex == nullptr) return EINVAL;

    Waiter w;
    w.event = take_event();
    if (w.event == nullptr) return EAGAIN;
    w.claimed = 0;
    w.prev = nullptr;
    w.next = nullptr;

    EnterCriticalSection(&c->lock);
    append(c, &w);
    LeaveCriticalSection(&c->lock);

    int unlock_error = pthread_mutex_unlock(mutex);
    if (unlock_error != 0) {
        leave_list(c, &w);   // not waiting after all
        give_back_event(w.event);
        return unlock_error;
    }

    bool timed_out = false;
    DWORD r = WaitForSingleObject(w.event, timeout_ms);
    if (r != WAIT_OBJECT_0) timed_out = leave_list(c, &w);   // WAIT_TIMEOUT (a failed wait is treated the same)
    give_back_event(w.event);

    int lock_error = pthread_mutex_lock(mutex);
    if (lock_error != 0) return lock_error;
    return (timed_out && !capped) ? ETIMEDOUT : 0;
}

const DWORD kMaxWaitMs = 0x7FFFFFFE;

// Milliseconds from now until an absolute CLOCK_REALTIME time; never negative; rounded up so a wait never ends early.
DWORD ms_until_realtime(const struct timespec* abstime, bool* capped)
{
    *capped = false;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    unsigned long long now100ns = (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    const unsigned long long kEpochOffset100ns = 116444736000000000ULL;   // 1601-01-01 to 1970-01-01
    long long now_us = static_cast<long long>((now100ns - kEpochOffset100ns) / 10);
    long long target_us = static_cast<long long>(abstime->tv_sec) * 1000000LL + abstime->tv_nsec / 1000;
    if (abstime->tv_nsec % 1000 != 0) ++target_us;
    long long diff_us = target_us - now_us;
    if (diff_us <= 0) return 0;
    long long ms = (diff_us + 999) / 1000;
    if (ms > static_cast<long long>(kMaxWaitMs)) {
        *capped = true;
        return kMaxWaitMs;
    }
    return static_cast<DWORD>(ms);
}

DWORD ms_from_relative(const struct timespec* reltime, bool* capped)
{
    *capped = false;
    if (reltime->tv_sec < 0) return 0;
    long long ms = static_cast<long long>(reltime->tv_sec) * 1000LL + (reltime->tv_nsec + 999999) / 1000000;
    if (ms < 0) return 0;
    if (ms > static_cast<long long>(kMaxWaitMs)) {
        *capped = true;
        return kMaxWaitMs;
    }
    return static_cast<DWORD>(ms);
}

} // namespace

extern "C" {

int pthread_cond_init(pthread_cond_t* cv, const pthread_condattr_t* a)
{
    if (cv == nullptr) return EINVAL;
    if (a != nullptr && *a == PTHREAD_PROCESS_SHARED) return ENOSYS;
    W98Cond* c = make_cond();
    if (c == nullptr) return EAGAIN;
    *cv = reinterpret_cast<pthread_cond_t>(c);
    return 0;
}

int pthread_cond_destroy(pthread_cond_t* cv)
{
    if (cv == nullptr || *cv == 0) return EINVAL;
    if (*cv == PTHREAD_COND_INITIALIZER) {
        EnterCriticalSection(&g_static_init_lock);
        bool still_static = *cv == PTHREAD_COND_INITIALIZER;
        if (still_static) *cv = 0;
        LeaveCriticalSection(&g_static_init_lock);
        if (still_static) return 0;
    }
    W98Cond* c = reinterpret_cast<W98Cond*>(*cv);
    EnterCriticalSection(&c->lock);
    bool busy = c->head != nullptr;   // a thread still listed is still blocked on it (undefined in POSIX)
    LeaveCriticalSection(&c->lock);
    if (busy) return EBUSY;
    // Notified waiters that have not returned yet never touch c again (see the design notes), so freeing is safe here.
    *cv = 0;
    DeleteCriticalSection(&c->lock);
    free(c);
    return 0;
}

int pthread_cond_signal(pthread_cond_t* cv)
{
    if (cv == nullptr || *cv == 0) return EINVAL;
    if (*cv == PTHREAD_COND_INITIALIZER) return 0;   // never waited on: nobody to wake
    W98Cond* c = reinterpret_cast<W98Cond*>(*cv);
    EnterCriticalSection(&c->lock);
    wake(c, false);
    LeaveCriticalSection(&c->lock);
    return 0;
}

int pthread_cond_broadcast(pthread_cond_t* cv)
{
    if (cv == nullptr || *cv == 0) return EINVAL;
    if (*cv == PTHREAD_COND_INITIALIZER) return 0;
    W98Cond* c = reinterpret_cast<W98Cond*>(*cv);
    EnterCriticalSection(&c->lock);
    wake(c, true);
    LeaveCriticalSection(&c->lock);
    return 0;
}

int pthread_cond_wait(pthread_cond_t* cv, pthread_mutex_t* mutex)
{
    return wait_on(cv, mutex, INFINITE, false);
}

int pthread_cond_timedwait(pthread_cond_t* cv, pthread_mutex_t* mutex, const struct timespec* abstime)
{
    if (abstime == nullptr) return wait_on(cv, mutex, INFINITE, false);
    bool capped = false;
    DWORD ms = ms_until_realtime(abstime, &capped);
    return wait_on(cv, mutex, ms, capped);
}

int pthread_cond_timedwait_relative_np(pthread_cond_t* cv, pthread_mutex_t* mutex, const struct timespec* reltime)
{
    if (reltime == nullptr) return wait_on(cv, mutex, INFINITE, false);
    bool capped = false;
    DWORD ms = ms_from_relative(reltime, &capped);
    return wait_on(cv, mutex, ms, capped);
}

int pthread_condattr_destroy(pthread_condattr_t* a)
{
    if (a == nullptr) return EINVAL;
    *a = 0;
    return 0;
}

int pthread_condattr_init(pthread_condattr_t* a)
{
    if (a == nullptr) return EINVAL;
    *a = 0;
    return 0;
}

int pthread_condattr_getpshared(const pthread_condattr_t* a, int* s)
{
    if (a == nullptr || s == nullptr) return EINVAL;
    *s = *a;
    return 0;
}

int pthread_condattr_setpshared(pthread_condattr_t* a, int s)
{
    if (a == nullptr || (s != PTHREAD_PROCESS_SHARED && s != PTHREAD_PROCESS_PRIVATE)) return EINVAL;
    if (s == PTHREAD_PROCESS_SHARED) {
        *a = PTHREAD_PROCESS_PRIVATE;
        return ENOSYS;
    }
    *a = s;
    return 0;
}

int pthread_condattr_getclock(const pthread_condattr_t* a, clockid_t* clock_id)
{
    if (a == nullptr || clock_id == nullptr) return EINVAL;
    *clock_id = 0;
    return 0;
}

int pthread_condattr_setclock(pthread_condattr_t* a, clockid_t clock_id)
{
    if (a == nullptr || clock_id != 0) return EINVAL;
    return 0;
}

// Also defined in cond.o (so it must be here too, or the linker would load cond.o for it): sleep for a relative time, or
// until an absolute CLOCK_REALTIME time with TIMER_ABSTIME. Thread cancellation is not supported (the player never uses it).
int __pthread_clock_nanosleep(clockid_t clock_id, int flags, const struct timespec* rqtp, struct timespec* rmtp)
{
    if (clock_id != CLOCK_REALTIME && clock_id != CLOCK_MONOTONIC && clock_id != CLOCK_PROCESS_CPUTIME_ID) return EINVAL;
    if (rqtp == nullptr) return EINVAL;
    bool capped = false;
    if ((flags & TIMER_ABSTIME) != 0) {
        for (DWORD ms = ms_until_realtime(rqtp, &capped); ms != 0; ms = ms_until_realtime(rqtp, &capped))
            Sleep(ms > 99999 ? 99999 : ms);
    } else {
        for (DWORD left = ms_from_relative(rqtp, &capped); left != 0;) {
            DWORD part = left > 99999 ? 99999 : left;
            Sleep(part);
            left -= part;
        }
    }
    if (rmtp != nullptr) {
        rmtp->tv_sec = 0;
        rmtp->tv_nsec = 0;
    }
    return 0;
}

// Used by winpthreads' sem.o (POSIX semaphores; the player does not use them, but the symbol lives in cond.o). Same
// results as the library's version without the cancellation event: 0, ETIMEDOUT, EPERM (abandoned) or EINVAL.
int do_sema_b_wait_intern(HANDLE sema, int /*nointerrupt*/, DWORD timeout)
{
    DWORD res = WaitForSingleObject(sema, timeout);
    int r;
    switch (res) {
    case WAIT_OBJECT_0: r = 0; break;
    case WAIT_TIMEOUT: r = ETIMEDOUT; break;
    case WAIT_ABANDONED: r = EPERM; break;
    default: r = EINVAL; break;
    }
    if (r != 0 && r != EINVAL && WaitForSingleObject(sema, 0) == WAIT_OBJECT_0) r = 0;
    return r;
}

// Debug printing of the library's own build (WINPTHREAD_DBG): no-ops here.
void cond_print_set(int /*state*/, FILE* /*f*/) {}
void cond_print(volatile pthread_cond_t* /*c*/, char* /*txt*/) {}

} // extern "C"
