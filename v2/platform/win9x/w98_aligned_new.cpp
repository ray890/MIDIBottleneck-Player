// Sonivox step S2: C++17 over-aligned new/delete without msvcrt's _aligned_malloc/_aligned_free (DENIED: Windows 98's msvcrt.dll does
// not have them). libstdc++'s own versions (new_opa.o, del_opa.o) import them; defining every variant here keeps those members out
// of the link. Plain malloc, the block's start rounded up to the alignment, the original pointer stored just before it.
#include <cstdint>
#include <cstdlib>
#include <new>

namespace {
void* w98_aligned_alloc(std::size_t size, std::size_t align)
{
    if (align < sizeof(void*)) align = sizeof(void*);
    void* raw = std::malloc(size + align + sizeof(void*));
    if (!raw) return nullptr;
    std::uintptr_t p = (reinterpret_cast<std::uintptr_t>(raw) + sizeof(void*) + align - 1) & ~(static_cast<std::uintptr_t>(align) - 1);
    reinterpret_cast<void**>(p)[-1] = raw;
    return reinterpret_cast<void*>(p);
}
void w98_aligned_free(void* p)
{
    if (p) std::free(reinterpret_cast<void**>(p)[-1]);
}
void* must(std::size_t size, std::align_val_t a)
{
    void* p = w98_aligned_alloc(size, static_cast<std::size_t>(a));
    if (!p) throw std::bad_alloc();
    return p;
}
} // namespace

void* operator new(std::size_t size, std::align_val_t a) { return must(size, a); }
void* operator new[](std::size_t size, std::align_val_t a) { return must(size, a); }
void* operator new(std::size_t size, std::align_val_t a, const std::nothrow_t&) noexcept { return w98_aligned_alloc(size, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t size, std::align_val_t a, const std::nothrow_t&) noexcept { return w98_aligned_alloc(size, static_cast<std::size_t>(a)); }
void operator delete(void* p, std::align_val_t) noexcept { w98_aligned_free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { w98_aligned_free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { w98_aligned_free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { w98_aligned_free(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { w98_aligned_free(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { w98_aligned_free(p); }
