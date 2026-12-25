// Windows 98 SE fork only: sets the x87 precision to 53 bits (double), as MSVC's runtime does.
//
// Why: MinGW leaves the x87 at 64-bit extended precision, which changed the last bit of some doubles (the Analysis
// "average events per second"; parity tool: 1 model + 2 baseline checks differed from the XP build). With 53 bits parity passes.
// How: a start-up constructor sets the main thread's control word (the x87 control word is per thread), and the link line uses
// -Wl,--wrap=pthread_create so every thread made by std::thread (winpthreads) sets it too before running its function.
// Linked as a plain object file in every 98 program (player, trial, test programs, parity tool). Core is not touched.
#include <cstdlib>

extern "C" {
void w98_set_fp53() {
    unsigned short cw;
    __asm__ __volatile__("fnstcw %0" : "=m"(cw));
    cw = static_cast<unsigned short>((cw & ~0x0300) | 0x0200);  // precision control: 10b = 53-bit significand
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
}

__attribute__((constructor)) static void w98_fp53_at_startup() { w98_set_fp53(); }

struct pthread_attr_t;
int __real_pthread_create(void* thread, const void* attr, void* (*start)(void*), void* arg);

namespace {
struct W98Start { void* (*fn)(void*); void* arg; };
}

static void* w98_thread_trampoline(void* p) {
    W98Start s = *static_cast<W98Start*>(p);
    std::free(p);
    w98_set_fp53();
    return s.fn(s.arg);
}

int __wrap_pthread_create(void* thread, const void* attr, void* (*start)(void*), void* arg) {
    W98Start* s = static_cast<W98Start*>(std::malloc(sizeof(W98Start)));
    if (!s) return 12;  // ENOMEM
    s->fn = start; s->arg = arg;
    int r = __real_pthread_create(thread, attr, w98_thread_trampoline, s);
    if (r != 0) std::free(s);
    return r;
}
}
