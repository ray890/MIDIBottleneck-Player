/* Windows 9x program that also runs on a 386: forced first header (-include) for every C and C++ file of the
   386-compatible build (our code, Sonivox, the FM library), together with -fno-inline-atomics. winpthreads is built with it
   too, for every build, into the build's own folder (build-386compat.sh, P21-9XONE4; before that the toolchain's copy, built
   once with the first version of this header, called w386_atomic.cpp for every atomic in its locks).
   -fno-inline-atomics makes every __atomic operation a call to w386_atomic.cpp, which on a 386 takes one lock and on a 486 or
   later uses the usual lock-free instructions (chosen at start, silently). Not used for w386_atomic.cpp and w98_atomic64.cpp.

   P21-9XONE (project decision of 12-14; the v2 contract: never weaker than the
   earlier 486 program): those calls made the one program 2.5 (Pentium) and 3.2 (486) times slower on the atomics benchmark
   and 7-10 % slower on engine playback (VM run 9xrel3vm, 12-14). So the 1-, 2- and 4-byte operations are written out here:
     - loads: a plain read between compiler barriers on both ways (what w386_atomic.cpp did; the 486 program's MOV);
     - every write (store, exchange, compare-exchange, fetch-and-op, test-and-set, clear, the __sync forms): when
       w386_atomics_way is 4 (486 or later, chosen at start) the instruction the 486 program inlines (MOV, XCHG, LOCK
       CMPXCHG, LOCK XADD); otherwise (386 way, or not yet chosen) the unchanged call, which takes the lock on a 386. So on
       a 386 every write still goes through the lock, and the 486 instructions sit behind the test and never run there.
     - 8 bytes and more: the unchanged calls (w98_atomic64.cpp), as in the 486 program.
   C files get the loads, the non-seq_cst stores (the FM engine's queues) and, for 4 bytes, the exchange, compare-exchange and
   add/subtract forms winpthreads' locks use (P21-9XONE4, see the C part below); their other operations stay calls. */
#ifndef MIDIBN_W386_FORCE_H
#define MIDIBN_W386_FORCE_H
#define MIDIBN_W386_COMPAT 1

#ifdef __cplusplus
extern "C" int w386_atomics_way;   /* w386_atomic.cpp: 0 not yet chosen, 3 = 386 way (lock), 4 = 486 or later (lock-free) */
/* P21-9XONE5: libstdc++'s reference counts (shared_ptr, std::locale) inline, as in the 486 program. The i386 toolchain's
   c++config.h leaves _GLIBCXX_ATOMIC_BUILTINS unset (built for the 386), so ext/atomicity.h, its only user, declared the count
   functions out of line: a call per count change (1,839 call sites in the player). Set here, atomicity.h writes
   __atomic_fetch_add, which the macros below make LOCK XADD on the 486-or-later way and the call (the lock) on the 386 way.
   libstdc++'s own compiled code still calls the out-of-line functions, which w386_atomic.cpp defines the same way with the
   same lock, so every count uses one way. The shared_ptr lock policy (_GLIBCXX_HAVE_ATOMIC_LOCK_POLICY) is left as it is: it
   changes types the library was compiled with. */
#define _GLIBCXX_ATOMIC_BUILTINS 1

namespace w386_inline {
template <class T> struct bare { typedef T t; };
template <class T> struct bare<const T> { typedef T t; };
template <class T> struct bare<volatile T> { typedef T t; };
template <class T> struct bare<const volatile T> { typedef T t; };
template <int N> struct bits;
template <> struct bits<1> { typedef unsigned char t; };
template <> struct bits<2> { typedef unsigned short t; };
template <> struct bits<4> { typedef unsigned int t; };
#define W386_AI inline __attribute__((always_inline))
W386_AI bool fast() { return __builtin_expect(w386_atomics_way == 4, 1); }
template <class U, class V> W386_AI U as(V v) { U u; __builtin_memcpy(&u, &v, sizeof u); return u; }

/* 8 bytes and more: the compiler's own builtins (defined before the macros below), i.e. the calls, as before. */
template <class T, bool Small = (sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4)> struct ops {
    typedef typename bare<T>::t U;
    static W386_AI U load(T* p, int o) { return __atomic_load_n(p, o); }
    static W386_AI void store(T* p, U v, int o) { __atomic_store_n(p, v, o); }
    static W386_AI U exchange(T* p, U v, int o) { return __atomic_exchange_n(p, v, o); }
    static W386_AI bool cas(T* p, U* e, U d, bool w, int s, int f) { return __atomic_compare_exchange_n(p, e, d, w, s, f); }
    template <class V> static W386_AI U fetch_add(T* p, V v, int o) { return __atomic_fetch_add(p, v, o); }
    template <class V> static W386_AI U fetch_sub(T* p, V v, int o) { return __atomic_fetch_sub(p, v, o); }
    template <class V> static W386_AI U fetch_and(T* p, V v, int o) { return __atomic_fetch_and(p, v, o); }
    template <class V> static W386_AI U fetch_or(T* p, V v, int o) { return __atomic_fetch_or(p, v, o); }
    template <class V> static W386_AI U fetch_xor(T* p, V v, int o) { return __atomic_fetch_xor(p, v, o); }
    template <class V> static W386_AI U fetch_nand(T* p, V v, int o) { return __atomic_fetch_nand(p, v, o); }
    template <class V> static W386_AI U add_fetch(T* p, V v, int o) { return __atomic_add_fetch(p, v, o); }
    template <class V> static W386_AI U sub_fetch(T* p, V v, int o) { return __atomic_sub_fetch(p, v, o); }
    template <class V> static W386_AI U and_fetch(T* p, V v, int o) { return __atomic_and_fetch(p, v, o); }
    template <class V> static W386_AI U or_fetch(T* p, V v, int o) { return __atomic_or_fetch(p, v, o); }
    template <class V> static W386_AI U xor_fetch(T* p, V v, int o) { return __atomic_xor_fetch(p, v, o); }
    template <class V> static W386_AI U nand_fetch(T* p, V v, int o) { return __atomic_nand_fetch(p, v, o); }
    template <class R> static W386_AI void gload(T* p, R* r, int o) { __atomic_load(p, r, o); }
    template <class V> static W386_AI void gstore(T* p, V* v, int o) { __atomic_store(p, v, o); }
    template <class V, class R> static W386_AI void gexchange(T* p, V* v, R* r, int o) { __atomic_exchange(p, v, r, o); }
    template <class E, class D> static W386_AI bool gcas(T* p, E* e, D* d, bool w, int s, int f) { return __atomic_compare_exchange(p, e, d, w, s, f); }
};

/* 1, 2 and 4 bytes: the 486 instruction behind the test, else the call. */
template <class T> struct ops<T, true> {
    typedef typename bare<T>::t U;
    typedef typename bits<sizeof(T)>::t B;
    static W386_AI volatile B* q(T* p) { return reinterpret_cast<volatile B*>(const_cast<U*>(p)); }
    static W386_AI U load(T* p, int)
    {
        __asm__ __volatile__("" : : : "memory");
        B b = *q(p);
        __asm__ __volatile__("" : : : "memory");
        return as<U>(b);
    }
    static W386_AI void store(T* p, U v, int o)
    {
        if (fast()) {
            B b = as<B>(v);
            if (o == __ATOMIC_SEQ_CST) { __asm__ __volatile__("xchg %0, %1" : "+q"(b), "+m"(*q(p)) : : "memory"); return; }
            __asm__ __volatile__("" : : : "memory");
            *q(p) = b;
            __asm__ __volatile__("" : : : "memory");
            return;
        }
        __atomic_store_n(p, v, o);
    }
    static W386_AI U exchange(T* p, U v, int o)
    {
        if (fast()) { B b = as<B>(v); __asm__ __volatile__("xchg %0, %1" : "+q"(b), "+m"(*q(p)) : : "memory"); return as<U>(b); }
        return __atomic_exchange_n(p, v, o);
    }
    static W386_AI B cas_b(T* p, B expected, B desired, bool& ok)
    {
        B prev;
        __asm__ __volatile__("lock; cmpxchg %3, %1" : "=a"(prev), "+m"(*q(p)), "=@ccz"(ok) : "q"(desired), "0"(expected) : "memory");
        return prev;
    }
    static W386_AI bool cas(T* p, U* e, U d, bool w, int s, int f)
    {
        if (fast()) { bool ok; B prev = cas_b(p, as<B>(*e), as<B>(d), ok); if (!ok) *e = as<U>(prev); return ok; }
        return __atomic_compare_exchange_n(p, e, d, w, s, f);
    }
    static W386_AI B xadd_b(T* p, B v) { __asm__ __volatile__("lock; xadd %0, %1" : "+q"(v), "+m"(*q(p)) : : "memory", "cc"); return v; }
    template <class F> static W386_AI B loop_b(T* p, B v, F f)   /* fetch-and-op by compare-exchange, as GCC inlines it */
    {
        B o = *q(p);
        for (;;) { bool ok; B prev = cas_b(p, o, f(o, v), ok); if (ok) return o; o = prev; }
    }
    static W386_AI B f_and(B a, B b) { return static_cast<B>(a & b); }
    static W386_AI B f_or(B a, B b) { return static_cast<B>(a | b); }
    static W386_AI B f_xor(B a, B b) { return static_cast<B>(a ^ b); }
    static W386_AI B f_nand(B a, B b) { return static_cast<B>(~(a & b)); }
    static W386_AI B neg(B v) { return static_cast<B>(0 - v); }
    /* Integers and pointers; a pointer's step is in bytes, as the builtins do it. */
    template <class V> static W386_AI U fetch_add(T* p, V v, int o) { if (fast()) return as<U>(xadd_b(p, static_cast<B>(v))); return __atomic_fetch_add(p, v, o); }
    template <class V> static W386_AI U fetch_sub(T* p, V v, int o) { if (fast()) return as<U>(xadd_b(p, neg(static_cast<B>(v)))); return __atomic_fetch_sub(p, v, o); }
    template <class V> static W386_AI U fetch_and(T* p, V v, int o) { if (fast()) return as<U>(loop_b(p, static_cast<B>(v), f_and)); return __atomic_fetch_and(p, v, o); }
    template <class V> static W386_AI U fetch_or(T* p, V v, int o) { if (fast()) return as<U>(loop_b(p, static_cast<B>(v), f_or)); return __atomic_fetch_or(p, v, o); }
    template <class V> static W386_AI U fetch_xor(T* p, V v, int o) { if (fast()) return as<U>(loop_b(p, static_cast<B>(v), f_xor)); return __atomic_fetch_xor(p, v, o); }
    template <class V> static W386_AI U fetch_nand(T* p, V v, int o) { if (fast()) return as<U>(loop_b(p, static_cast<B>(v), f_nand)); return __atomic_fetch_nand(p, v, o); }
    template <class V> static W386_AI U add_fetch(T* p, V v, int o) { if (fast()) return as<U>(static_cast<B>(xadd_b(p, static_cast<B>(v)) + static_cast<B>(v))); return __atomic_add_fetch(p, v, o); }
    template <class V> static W386_AI U sub_fetch(T* p, V v, int o) { if (fast()) return as<U>(static_cast<B>(xadd_b(p, neg(static_cast<B>(v))) - static_cast<B>(v))); return __atomic_sub_fetch(p, v, o); }
    template <class V> static W386_AI U and_fetch(T* p, V v, int o) { if (fast()) return as<U>(f_and(loop_b(p, static_cast<B>(v), f_and), static_cast<B>(v))); return __atomic_and_fetch(p, v, o); }
    template <class V> static W386_AI U or_fetch(T* p, V v, int o) { if (fast()) return as<U>(f_or(loop_b(p, static_cast<B>(v), f_or), static_cast<B>(v))); return __atomic_or_fetch(p, v, o); }
    template <class V> static W386_AI U xor_fetch(T* p, V v, int o) { if (fast()) return as<U>(f_xor(loop_b(p, static_cast<B>(v), f_xor), static_cast<B>(v))); return __atomic_xor_fetch(p, v, o); }
    template <class V> static W386_AI U nand_fetch(T* p, V v, int o) { if (fast()) return as<U>(f_nand(loop_b(p, static_cast<B>(v), f_nand), static_cast<B>(v))); return __atomic_nand_fetch(p, v, o); }
    /* The generic forms (std::atomic of an enum, a float or a small struct), through a copy of the bytes. */
    template <class R> static W386_AI void gload(T* p, R* r, int o) { *r = load(p, o); }
    template <class V> static W386_AI void gstore(T* p, V* v, int o) { store(p, *v, o); }
    template <class V, class R> static W386_AI void gexchange(T* p, V* v, R* r, int o) { *r = exchange(p, *v, o); }
    template <class E, class D> static W386_AI bool gcas(T* p, E* e, D* d, bool w, int s, int f) { return cas(p, e, *d, w, s, f); }
};

/* std::atomic_flag */
template <class P> W386_AI bool test_and_set(P* p, int o)
{
    if (fast()) { unsigned char b = 1; __asm__ __volatile__("xchgb %0, %1" : "+q"(b), "+m"(*(volatile unsigned char*)p) : : "memory"); return b != 0; }
    return __atomic_test_and_set(p, o);
}
template <class P> W386_AI void clear(P* p, int o)
{
    if (fast()) {
        unsigned char b = 0;
        if (o == __ATOMIC_SEQ_CST) { __asm__ __volatile__("xchgb %0, %1" : "+q"(b), "+m"(*(volatile unsigned char*)p) : : "memory"); return; }
        __asm__ __volatile__("" : : : "memory");
        *(volatile unsigned char*)p = 0;
        __asm__ __volatile__("" : : : "memory");
        return;
    }
    __atomic_clear(p, o);
}
/* __sync_val_compare_and_swap returns the previous value; __sync_bool_compare_and_swap whether it swapped. */
template <class T> W386_AI typename bare<T>::t val_cas(T* p, typename bare<T>::t e, typename bare<T>::t d)
{
    ops<T>::cas(p, &e, d, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return e;
}
template <class T> W386_AI bool bool_cas(T* p, typename bare<T>::t e, typename bare<T>::t d)
{
    return ops<T>::cas(p, &e, d, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
}  // namespace w386_inline

#define W386_OPS(p) ::w386_inline::ops<__typeof__(*(p))>
#define __atomic_load_n(p, o) (W386_OPS(p)::load((p), (o)))
#define __atomic_store_n(p, v, o) (W386_OPS(p)::store((p), (v), (o)))
#define __atomic_exchange_n(p, v, o) (W386_OPS(p)::exchange((p), (v), (o)))
#define __atomic_compare_exchange_n(p, e, d, w, s, f) (W386_OPS(p)::cas((p), (e), (d), (w), (s), (f)))
#define __atomic_fetch_add(p, v, o) (W386_OPS(p)::fetch_add((p), (v), (o)))
#define __atomic_fetch_sub(p, v, o) (W386_OPS(p)::fetch_sub((p), (v), (o)))
#define __atomic_fetch_and(p, v, o) (W386_OPS(p)::fetch_and((p), (v), (o)))
#define __atomic_fetch_or(p, v, o) (W386_OPS(p)::fetch_or((p), (v), (o)))
#define __atomic_fetch_xor(p, v, o) (W386_OPS(p)::fetch_xor((p), (v), (o)))
#define __atomic_fetch_nand(p, v, o) (W386_OPS(p)::fetch_nand((p), (v), (o)))
#define __atomic_add_fetch(p, v, o) (W386_OPS(p)::add_fetch((p), (v), (o)))
#define __atomic_sub_fetch(p, v, o) (W386_OPS(p)::sub_fetch((p), (v), (o)))
#define __atomic_and_fetch(p, v, o) (W386_OPS(p)::and_fetch((p), (v), (o)))
#define __atomic_or_fetch(p, v, o) (W386_OPS(p)::or_fetch((p), (v), (o)))
#define __atomic_xor_fetch(p, v, o) (W386_OPS(p)::xor_fetch((p), (v), (o)))
#define __atomic_nand_fetch(p, v, o) (W386_OPS(p)::nand_fetch((p), (v), (o)))
#define __atomic_load(p, r, o) (W386_OPS(p)::gload((p), (r), (o)))
#define __atomic_store(p, v, o) (W386_OPS(p)::gstore((p), (v), (o)))
#define __atomic_exchange(p, v, r, o) (W386_OPS(p)::gexchange((p), (v), (r), (o)))
#define __atomic_compare_exchange(p, e, d, w, s, f) (W386_OPS(p)::gcas((p), (e), (d), (w), (s), (f)))
#define __atomic_test_and_set(p, o) (::w386_inline::test_and_set((p), (o)))
#define __atomic_clear(p, o) (::w386_inline::clear((p), (o)))
#define __sync_fetch_and_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __sync_fetch_and_sub(p, v) __atomic_fetch_sub((p), (v), __ATOMIC_SEQ_CST)
#define __sync_fetch_and_and(p, v) __atomic_fetch_and((p), (v), __ATOMIC_SEQ_CST)
#define __sync_fetch_and_or(p, v) __atomic_fetch_or((p), (v), __ATOMIC_SEQ_CST)
#define __sync_fetch_and_xor(p, v) __atomic_fetch_xor((p), (v), __ATOMIC_SEQ_CST)
#define __sync_add_and_fetch(p, v) __atomic_add_fetch((p), (v), __ATOMIC_SEQ_CST)
#define __sync_sub_and_fetch(p, v) __atomic_sub_fetch((p), (v), __ATOMIC_SEQ_CST)
#define __sync_and_and_fetch(p, v) __atomic_and_fetch((p), (v), __ATOMIC_SEQ_CST)
#define __sync_or_and_fetch(p, v) __atomic_or_fetch((p), (v), __ATOMIC_SEQ_CST)
#define __sync_xor_and_fetch(p, v) __atomic_xor_fetch((p), (v), __ATOMIC_SEQ_CST)
#define __sync_val_compare_and_swap(p, e, d) (::w386_inline::val_cas((p), (e), (d)))
#define __sync_bool_compare_and_swap(p, e, d) (::w386_inline::bool_cas((p), (e), (d)))
#define __sync_lock_test_and_set(p, v) __atomic_exchange_n((p), (v), __ATOMIC_ACQUIRE)
#define __sync_lock_release(p) __atomic_store_n((p), 0, __ATOMIC_RELEASE)

#elif !defined(__ASSEMBLER__)  /* C (not assembler files: winpthreads has one, dll_dependency.S) */
extern int w386_atomics_way;
/* P21-9XONE4: winpthreads (pthread_mutex_lock, trylock, unlock, the spin locks) is C and is now built with this header by
   build-386compat.sh for every build (its own copy, not the toolchain's). Its lock code uses __sync_lock_test_and_set and
   __sync_bool_compare_and_swap, and the Interlocked functions of mingw-w64's intrin-impl.h use __sync_add_and_fetch,
   __sync_sub_and_fetch, __sync_fetch_and_add and __sync_val_compare_and_swap: for 4-byte objects these are written out here
   the same way as in C++ above (XCHG, LOCK CMPXCHG, LOCK XADD when w386_atomics_way is 4, else the unchanged call). 1, 2 and 8
   bytes stay calls. W386_U and the cast back carry integers, enums and pointers through 4 bytes (all that C code uses here). */
#define W386_C4(p) (sizeof(*(p)) == 4 && __builtin_expect(w386_atomics_way == 4, 1))
#define W386_U(v) ((unsigned int)(__UINTPTR_TYPE__)(v))
#define W386_T(p, u) ((__typeof__(*(p)))(__UINTPTR_TYPE__)(u))
/* The three instructions as statement expressions, not static functions: mingw-w64's Interlocked functions are non-static
   inline functions, which may not call static ones. */
#define w386_xchg4(p, u) __extension__ ({ unsigned int w386_xv_ = (u);                                                       \
    __asm__ __volatile__("xchgl %0, %1" : "+r"(w386_xv_), "+m"(*(volatile unsigned int*)(p)) : : "memory"); w386_xv_; })
#define w386_cas4(p, e, d) __extension__ ({ unsigned int w386_ce_ = (e), w386_cd_ = (d), w386_cprev_;                         \
    __asm__ __volatile__("lock; cmpxchgl %2, %1" : "=a"(w386_cprev_), "+m"(*(volatile unsigned int*)(p)) : "r"(w386_cd_), "0"(w386_ce_) \
                         : "memory", "cc"); w386_cprev_; })
#define w386_xadd4(p, u) __extension__ ({ unsigned int w386_av2_ = (u);                                                      \
    __asm__ __volatile__("lock; xaddl %0, %1" : "+r"(w386_av2_), "+m"(*(volatile unsigned int*)(p)) : : "memory", "cc"); w386_av2_; })
#define __atomic_exchange_n(p, v, o) __extension__ ({ __typeof__(&*(p)) w386_xp_ = (p);                                       \
    W386_C4(w386_xp_) ? W386_T(w386_xp_, w386_xchg4(w386_xp_, W386_U(v))) : __atomic_exchange_n(w386_xp_, (v), (o)); })
#define __sync_val_compare_and_swap(p, e, d) __extension__ ({ __typeof__(&*(p)) w386_cp_ = (p);                                \
    W386_C4(w386_cp_) ? W386_T(w386_cp_, w386_cas4(w386_cp_, W386_U(e), W386_U(d))) : __sync_val_compare_and_swap(w386_cp_, (e), (d)); })
#define __sync_bool_compare_and_swap(p, e, d) __extension__ ({ __typeof__(&*(p)) w386_bp_ = (p); _Bool w386_br_;              \
    if (W386_C4(w386_bp_)) { unsigned int w386_be_ = W386_U(e); w386_br_ = w386_cas4(w386_bp_, w386_be_, W386_U(d)) == w386_be_; } \
    else w386_br_ = __sync_bool_compare_and_swap(w386_bp_, (e), (d)); w386_br_; })
#define __sync_fetch_and_add(p, v) __extension__ ({ __typeof__(&*(p)) w386_ap_ = (p);                                          \
    W386_C4(w386_ap_) ? W386_T(w386_ap_, w386_xadd4(w386_ap_, W386_U(v))) : __sync_fetch_and_add(w386_ap_, (v)); })
#define __sync_fetch_and_sub(p, v) __extension__ ({ __typeof__(&*(p)) w386_sp2_ = (p);                                         \
    W386_C4(w386_sp2_) ? W386_T(w386_sp2_, w386_xadd4(w386_sp2_, 0u - W386_U(v))) : __sync_fetch_and_sub(w386_sp2_, (v)); })
#define __sync_add_and_fetch(p, v) __extension__ ({ __typeof__(&*(p)) w386_ap2_ = (p);                                         \
    W386_C4(w386_ap2_) ? __extension__ ({ unsigned int w386_av_ = W386_U(v); W386_T(w386_ap2_, w386_xadd4(w386_ap2_, w386_av_) + w386_av_); }) \
                       : __sync_add_and_fetch(w386_ap2_, (v)); })
#define __sync_sub_and_fetch(p, v) __extension__ ({ __typeof__(&*(p)) w386_sp3_ = (p);                                         \
    W386_C4(w386_sp3_) ? __extension__ ({ unsigned int w386_sv_ = W386_U(v); W386_T(w386_sp3_, w386_xadd4(w386_sp3_, 0u - w386_sv_) - w386_sv_); }) \
                       : __sync_sub_and_fetch(w386_sp3_, (v)); })
#define __atomic_load_n(p, o) __extension__ ({ __typeof__(&*(p)) w386_lp_ = (p); __asm__ __volatile__("" : : : "memory");       \
    __typeof__(*w386_lp_) w386_lv_ = sizeof(*w386_lp_) <= 4 ? *(volatile __typeof__(*w386_lp_)*)w386_lp_ : __atomic_load_n(w386_lp_, (o)); \
    __asm__ __volatile__("" : : : "memory"); w386_lv_; })
#define __atomic_store_n(p, v, o) __extension__ ({ __typeof__(&*(p)) w386_sp_ = (p);                                           \
    if (sizeof(*w386_sp_) <= 4 && w386_atomics_way == 4 && (o) != __ATOMIC_SEQ_CST) { __asm__ __volatile__("" : : : "memory");   \
        *(volatile __typeof__(*w386_sp_)*)w386_sp_ = (v); __asm__ __volatile__("" : : : "memory"); }                            \
    else __atomic_store_n(w386_sp_, (v), (o)); (void)0; })
#define __sync_lock_test_and_set(p, v) __atomic_exchange_n((p), (v), __ATOMIC_ACQUIRE)
#define __sync_lock_release(p) __atomic_store_n((p), 0, __ATOMIC_RELEASE)
#endif
#endif
