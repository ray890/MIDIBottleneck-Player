/* Test of Sonivox's large blocks (host_src/eas_hostmm.c, MIDIBN_MAP_LARGE_BLOCKS): from 1 MB up they come straight from the system and go
 * straight back; every block is freed the way it was got. The source file itself is included, and its mmap, munmap, madvise, malloc and
 * free calls are counted here. Runs on Windows (stand-ins for the system calls), Linux and Android (the real ones, memory read back).
 * Build: see large_block_run.js. Exit code: 0 OK, 1 FAIL. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <time.h>
#include <pthread.h>    /* the stand-in of the Windows build: pthread_key_t only */
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef HANDLE pthread_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define PTHREAD_COND_INITIALIZER CONDITION_VARIABLE_INIT
#define pthread_mutex_lock(m) AcquireSRWLockExclusive(m)
#define pthread_mutex_unlock(m) ReleaseSRWLockExclusive(m)
#define pthread_cond_signal(c) WakeConditionVariable(c)
#define pthread_cond_broadcast(c) WakeAllConditionVariable(c)
#define pthread_cond_wait(c, m) SleepConditionVariableSRW(c, m, INFINITE, 0)
#define pthread_cond_timedwait(c, m, t) (SleepConditionVariableSRW(c, m, 10000, 0) ? 0 : 1)
#define pthread_detach(t) CloseHandle(t)
struct w_start { void *(*f)(void *); void *a; };
static DWORD WINAPI w_run(LPVOID p) { struct w_start s = *(struct w_start *) p; free(p); s.f(s.a); return 0; }
static int pthread_create(pthread_t *t, void *attr, void *(*f)(void *), void *a)
{
    struct w_start *s = (struct w_start *) malloc(sizeof *s);
    (void) attr; s->f = f; s->a = a;
    *t = CreateThread(NULL, 0, w_run, s, 0, NULL);
    return *t ? 0 : 1;
}
#define pthread_join(t, r) (WaitForSingleObject(t, 60000), CloseHandle(t))
#define CLOCK_REALTIME 0
#define clock_gettime(c, t) ((t)->tv_sec = 0, (t)->tv_nsec = 0)
#define _SC_PAGESIZE 0
#define sysconf(x) 4096
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_PRIVATE 1
#define MAP_ANONYMOUS 2
#define MAP_FAILED ((void *) -1)
#define MADV_DONTNEED 4
#define THREAD_ID() ((uintptr_t) GetCurrentThreadId())
#else
#include <unistd.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <limits.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#define THREAD_ID() ((uintptr_t) pthread_self())
#endif

static int g_checks, g_fails;
#define CHECK(x, what) do { ++g_checks; if (!(x)) { ++g_fails; printf("FAIL line %d: %s\n", __LINE__, what); } } while (0)

/* ---- counted stand-ins, called by the included source ---- */
#define T_MAX 1024    /* more than all blocks of the four threads together: freed ones may still wait to go back */
static pthread_mutex_t t_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char *p; size_t bytes; } t_maps[T_MAX], t_blocks[T_MAX];
static int t_map_calls, t_map_now, t_unmap_calls, t_malloc_calls, t_free_calls, t_wrong_free, t_wrong_unmap, t_fail_map, t_fail_malloc, t_fail_thread;
static size_t t_advised;
static uintptr_t t_unmap_thread;

static void *t_mmap(void *hint, size_t bytes, int prot, int flags, int fd, long off)
{
    void *p; int i;
    pthread_mutex_lock(&t_lock);
    ++t_map_calls;
    if (t_fail_map) { pthread_mutex_unlock(&t_lock); return MAP_FAILED; }
#ifdef _WIN32
    (void) hint; (void) prot; (void) flags; (void) fd; (void) off;
    p = VirtualAlloc(NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) p = MAP_FAILED;
#else
    p = mmap(hint, bytes, prot, flags, fd, off);
#endif
    if (p != MAP_FAILED) {
        for (i = 0; i < T_MAX && t_maps[i].p; ++i) {}
        if (i == T_MAX) { printf("RESULT ERROR the table of mappings is too small\n"); exit(2); }
        { t_maps[i].p = (char *) p; t_maps[i].bytes = bytes; ++t_map_now; }
    }
    pthread_mutex_unlock(&t_lock);
    return p;
}
static int t_munmap(void *p, size_t bytes)
{
    int i, found = 0;
    pthread_mutex_lock(&t_lock);
    ++t_unmap_calls;
    t_unmap_thread = THREAD_ID();
    for (i = 0; i < T_MAX; ++i) if (t_maps[i].p == (char *) p && p && t_maps[i].bytes == bytes) { t_maps[i].p = NULL; --t_map_now; found = 1; break; }
    if (!found) ++t_wrong_unmap;
#ifdef _WIN32
    if (found) VirtualFree(p, 0, MEM_RELEASE);
#else
    if (found) munmap(p, bytes);
#endif
    pthread_mutex_unlock(&t_lock);
    return found ? 0 : -1;
}
static int t_madvise(void *p, size_t bytes, int what)
{
    (void) what;
    pthread_mutex_lock(&t_lock); t_advised += bytes; pthread_mutex_unlock(&t_lock);
#ifdef _WIN32
    (void) p;
    Sleep(20);   /* giving back takes a moment, as on a phone */
    return 0;
#else
    return madvise(p, bytes, what);
#endif
}
static void *t_malloc(size_t bytes)
{
    void *p; int i;
    if (t_fail_malloc) return NULL;
    p = malloc(bytes);
    pthread_mutex_lock(&t_lock);
    ++t_malloc_calls;
    for (i = 0; i < T_MAX && t_blocks[i].p; ++i) {}
    if (i < T_MAX) { t_blocks[i].p = (char *) p; t_blocks[i].bytes = bytes; }
    pthread_mutex_unlock(&t_lock);
    return p;
}
static void t_free(void *p)
{
    int i, found = p == NULL;
    pthread_mutex_lock(&t_lock);
    ++t_free_calls;
    for (i = 0; i < T_MAX && !found; ++i) if (t_blocks[i].p == (char *) p) { t_blocks[i].p = NULL; found = 1; }
    if (!found) ++t_wrong_free;
    pthread_mutex_unlock(&t_lock);
    if (found) free(p);
}
static int t_thread(pthread_t *t, void *attr, void *(*f)(void *), void *a) { (void) attr; return t_fail_thread ? 1 : pthread_create(t, NULL, f, a); }

#define mmap t_mmap
#define munmap t_munmap
#define madvise t_madvise
#define malloc t_malloc
#define free t_free
#define pthread_create t_thread
#ifndef HOSTMM
#define HOSTMM "../../../../android/third_party/sonivox/host_src/eas_hostmm.c"
#endif
#include HOSTMM
#undef mmap
#undef munmap
#undef madvise
#undef malloc
#undef free
#undef pthread_create

/* eas_hostmm.c reports through this; not used here */
void EAS_ReportEx(int severity, unsigned long hashCode, int serialNum, ...) { (void) severity; (void) hashCode; (void) serialNum; }

#define MB (1 << 20)
static int blocks_known(size_t bytes, const void *p)   /* 1: p was got by malloc with this size */
{
    int i;
    for (i = 0; i < T_MAX; ++i) if (t_blocks[i].p == (const char *) p && p) return t_blocks[i].bytes == bytes;
    return 0;
}
static int map_holds(const void *p, size_t bytes)      /* 1: a mapping holds the block from first to last byte */
{
    int i;
    for (i = 0; i < T_MAX; ++i)
        if (t_maps[i].p && (const char *) p >= t_maps[i].p && (const char *) p + bytes <= t_maps[i].p + t_maps[i].bytes) return 1;
    return 0;
}
static long resident_mb(void)
{
#ifdef _WIN32
    return -1;
#else
    long total = 0, res = 0; FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return -1;
    if (fscanf(f, "%ld %ld", &total, &res) != 2) res = -1;
    fclose(f);
    return res < 0 ? -1 : (long) (res * (sysconf(_SC_PAGESIZE) / 1024) / 1024);
#endif
}
static void *stress(void *arg)
{
    unsigned seed = (unsigned) (uintptr_t) arg; int i; char *held[4] = {0};
    int bad = 0;
    for (i = 0; i < 60; ++i) {
        const int k = i % 4; EAS_I32 size;
        if (held[k]) { if (held[k][0] != (char) k) bad = 1; EAS_HWFree(NULL, held[k]); }
        seed = seed * 1103515245u + 12345u;
        size = (seed >> 16) % 3 ? (EAS_I32) (MB + (seed >> 8) % MB) : 5000;
        held[k] = (char *) EAS_HWMalloc(NULL, size);
        if (!held[k]) { bad = 1; continue; }
        held[k][0] = (char) k; held[k][size - 1] = 1;
    }
    for (i = 0; i < 4; ++i) EAS_HWFree(NULL, held[i]);
    return (void *) (uintptr_t) bad;
}

int main(void)
{
    char *a, *b, *c; int i, before; long r0, r1, r2;

    /* no helper thread to be had: the ordinary way */
    t_fail_thread = 1;
    a = (char *) EAS_HWMalloc(NULL, 2 * MB);
    CHECK(a && blocks_known(2 * MB, a) && t_map_now == 0, "without the helper thread a large block comes from malloc");
    EAS_HWFree(NULL, a);
    CHECK(t_free_calls == 1 && t_wrong_free == 0, "and is freed with free");
    t_fail_thread = 0;

    /* the limit */
    a = (char *) EAS_HWMalloc(NULL, MB - 1);
    CHECK(a && blocks_known(MB - 1, a) && t_map_calls == 0, "just under 1 MB: malloc");
    b = (char *) EAS_HWMalloc(NULL, MB);
    CHECK(b && !blocks_known(MB, b) && t_map_now == 1, "1 MB: from the system");
    CHECK(map_holds(b, MB), "the mapping holds the whole block");
    CHECK(((uintptr_t) b & 15) == 0, "aligned as malloc does");
    if (map_holds(b, MB)) { b[0] = 1; b[MB - 1] = 2; }
    EAS_HWFree(NULL, a);
    CHECK(t_wrong_free == 0 && t_unmap_calls == 0, "the small one with free");
    before = t_free_calls;
    EAS_HWFree(NULL, b);
    MIDIBN_HWGiveBack();
    CHECK(t_unmap_calls == 1 && t_map_now == 0 && t_wrong_unmap == 0 && t_free_calls == before, "the large one back to the system, whole, not with free");
    CHECK(t_unmap_thread != THREAD_ID(), "not on the thread that freed it");
    EAS_HWFree(NULL, NULL);
    CHECK(t_wrong_free == 0, "freeing nothing is fine");
    CHECK(EAS_HWMalloc(NULL, 0) == NULL && EAS_HWMalloc(NULL, -5) == NULL, "sizes of 0 and less are refused, as before");

    /* the system refuses: the ordinary way, and out of memory only when that fails too */
    t_fail_map = 1;
    a = (char *) EAS_HWMalloc(NULL, 3 * MB);
    CHECK(a && blocks_known(3 * MB, a), "refused by the system: malloc");
    t_fail_malloc = 1;
    CHECK(EAS_HWMalloc(NULL, 3 * MB) == NULL, "both refused: out of memory is reported");
    t_fail_malloc = t_fail_map = 0;
    before = t_unmap_calls;
    EAS_HWFree(NULL, a);
    MIDIBN_HWGiveBack();
    CHECK(t_unmap_calls == before && t_wrong_free == 0, "that block goes back with free");

    /* several at once, freed out of order */
    a = (char *) EAS_HWMalloc(NULL, 40 * MB); b = (char *) EAS_HWMalloc(NULL, 5 * MB + 3); c = (char *) EAS_HWMalloc(NULL, 2 * MB);
    CHECK(a && b && c && t_map_now == 3, "three large blocks");
    CHECK(map_holds(a, 40 * MB) && map_holds(b, 5 * MB + 3) && map_holds(c, 2 * MB), "each whole");
    if (map_holds(a, 40 * MB)) for (i = 0; i < 40; ++i) a[(size_t) i * MB] = (char) i;
    EAS_HWFree(NULL, b); EAS_HWFree(NULL, a);
    MIDIBN_HWGiveBack();
    CHECK(t_map_now == 1 && t_wrong_unmap == 0, "after the wait both are back, the third is still there");
    if (g_fails == 0) { c[0] = 7; c[2 * MB - 1] = 8; CHECK(c[0] == 7 && c[2 * MB - 1] == 8, "and still usable"); }
    EAS_HWFree(NULL, c);
    MIDIBN_HWGiveBack();
    CHECK(t_map_now == 0, "all back");

    /* the memory really leaves the program (Linux and Android) */
    r0 = resident_mb();
    a = (char *) EAS_HWMalloc(NULL, 200 * MB);
    if (a && map_holds(a, 200 * MB)) memset(a, 1, (size_t) 200 * MB);
    r1 = resident_mb();
    EAS_HWFree(NULL, a);
    MIDIBN_HWGiveBack();
    r2 = resident_mb();
    if (r0 < 0) printf("NOT RUN: the program's memory is not read on this system\n");
    else { printf("memory: before %ld, with 200 MB %ld, after %ld MB\n", r0, r1, r2); CHECK(r1 - r0 >= 190 && r2 - r0 <= 10, "the memory is back at once"); }

    /* four threads together */
    if (g_fails == 0) {
        pthread_t t[4];
        for (i = 0; i < 4; ++i) CHECK(pthread_create(&t[i], NULL, stress, (void *) (uintptr_t) (i + 1)) == 0, "a thread starts");
        for (i = 0; i < 4; ++i) pthread_join(t[i], NULL);
        MIDIBN_HWGiveBack();
        CHECK(t_map_now == 0 && t_wrong_free == 0 && t_wrong_unmap == 0, "four threads: every block back the way it came");
        for (before = i = 0; i < T_MAX; ++i) before += t_blocks[i].p != NULL;
        CHECK(before == 0, "nothing left from malloc");
    }
    printf("RESULT %s %d checks, %d failed\n", g_fails ? "FAIL" : "OK", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
